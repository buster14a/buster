// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's front (#3743): the source's bytes in, windows of final tokens out. Included by c_tape.c alone.
// One pass over the bytes: 64 at a time are classified with AVX-512 into bit masks, comments are skipped by a vector
// scan, a block's token starts are found by mask arithmetic and their kinds stored with one compress, its identifiers
// interned by lookups that don't wait for each other, its plain decimal numbers converted without a branch. A
// directive's line cuts the text into segments, so a macro's definition is current before the next token is lexed; a
// name that stands for one final token is replaced by the lookup itself (its slot holds the token); every other macro
// is expanded when its segment is resolved into the tape, so the generator only ever sees final tokens.
//
// Layout (greppable names):
//   TapeFront                         the front's state, in Tape.front
//   front_heap, front_reserve         the front's memory: one span, text and tables, written densely from its start
//   front_lex_core                    the block lexer (front_lex_text: a segment of text; front_lex_line: a directive's line)
//   front_lex_literal, front_number   a string or character constant; a number the fast path doesn't take
//   front_skip                        an inactive group, by a scan for directive lines and comments alone
//   front_define, front_undefine      macro definitions; the slot's kind and word say what the lexer emits for a name
//   front_engine                      macro expansion as a machine with explicit stacks (contexts, frames): no recursion
//   front_resolve                     a segment's raw tokens into the tape: runs copied, hits expanded
//   front_evaluate                    #if's expression
//   front_directive, front_include    directives, the include search, guards
//   tape_front_open, tape_refill, tape_front_close   the entry points
//
// Invariants: every text the lexer reads has BUSTER_FRONT_TEXT_PAD zero bytes after its end and readable bytes before
// its start, so a vector load at any byte of it is safe and a NUL byte at `end` is the end of the text. Every text and
// table is at an offset of less than 4 GB from TapeFront.text, so a token's spelling is a 32-bit offset. A table may
// move when it grows: indices are kept across calls that may grow one, pointers are not.

#ifndef BUSTER_C_TAPE_FRONT_C
#define BUSTER_C_TAPE_FRONT_C

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "buster/compiler/c_tape_base.c"
#include "buster/compiler/c_tape.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>

// ---------------------------------------------------------------------------------------------------------------------
// Constants.

#define BUSTER_FRONT_TEXT_PAD 256u              // zero bytes after every text, and the gap before the next
#define BUSTER_FRONT_HUGE (UINT64_C(1) << 21)   // a huge page
#define BUSTER_FRONT_SPAN_BYTES (UINT64_C(1) << 30) // the front's span: the main file, then the heap (offsets fit 32 bits)
#define BUSTER_FRONT_MAPPED_BYTES (UINT64_C(1) << 16) // an included file this large is mapped, not read
#define BUSTER_FRONT_FILE_DEPTH 200u            // nested includes (clang's limit)
#define BUSTER_FRONT_CONDITIONALS 256u          // nested conditionals
#define BUSTER_FRONT_SKIP_DEPTH 64u             // nested conditionals inside a skipped group
#define BUSTER_FRONT_DIRECTORIES 256u
// (16,384, not 1,024: with the table below, sqlite3.c's compile is 0.4 ms of 14.4 shorter on the 9700X; the stages
// change places a sixteenth as often.)
#define BUSTER_FRONT_WINDOW_TOKENS 16384u       // new tokens a refill aims for
#define BUSTER_FRONT_SEGMENT_TOKENS 2048u       // raw tokens a segment stops at
#define BUSTER_FRONT_SLACK 192u                 // tokens past a budget a lexer step may write (a block's 64, a vector store's 64)
#define BUSTER_FRONT_SMALL_UNIT (UINT64_C(1) << 16) // a main file below this that includes nothing is a small unit
#define BUSTER_FRONT_PARAMETERS 127u            // a macro's parameters (clang takes more; the front leaves)
#define BUSTER_FRONT_NAME_BYTES 4096u           // a path's bytes

// The front's own kinds (TAPE_FRONT_FIRST and up): never in a window.
typedef enum TapeFrontKind
{
    TAPE_FRONT_MACRO = TAPE_FRONT_FIRST, // an identifier that names a macro the lookup doesn't replace: data its id
    TAPE_FRONT_HASH,                     // # in a directive's line
    TAPE_FRONT_PASTE,                    // ##
    TAPE_FRONT_PARAMETER,                // in a macro's body: data the parameter's index
    TAPE_FRONT_STRINGIFY,                // in a macro's body: # and its parameter, data the parameter's index
    TAPE_FRONT_PLACEMARKER,              // an empty operand of ##
    TAPE_FRONT_UNTAKEN,                  // a number or literal the front makes no token of (an invalid constant, a wide
                                         // literal): data its text. Harmless in a macro's body that is never used, or
                                         // as an operand of # or ##; the unit leaves when one would reach the tape.
    TAPE_FRONT_DYNAMIC                   // in a plan and in the trial that makes it: the token a ## makes of an argument
                                         // at each use; data its index among the plan's (FrontDynamic)
} TapeFrontKind;

// The codes the classification table gives a byte (one vpermi2b): 0 for white space, a punctuator's kind (all below
// 64), BUSTER_FRONT_CODE_LETTER and _DIGIT for an identifier's characters (bit 6), and a code with bit 7 for a byte
// that stops the block: an event. In a directive's line `#` is a punctuator (BUSTER_FRONT_CODE_HASH, which a doubled
// one turns into BUSTER_FRONT_CODE_PASTE) and a newline an event.
#define BUSTER_FRONT_CODE_LETTER 0x40u
#define BUSTER_FRONT_CODE_DIGIT 0x60u
#define BUSTER_FRONT_CODE_EVENT 0x80u
#define BUSTER_FRONT_CODE_HASH 1u
#define BUSTER_FRONT_CODE_PASTE 0u

// A slot's flags (TapeSlot.flags).
#define BUSTER_FRONT_SLOT_MACRO 1u    // the name is a macro (macro_of has it)
#define BUSTER_FRONT_SLOT_ALIASED 2u  // some macro's whole body is this name: defining it must look for them
#define BUSTER_FRONT_SLOT_CACHED 4u   // a kept expansion met the name as a macro or holds it as a token: defining or
                                      // undefining it ends the epoch (any other name's definition changes none of them)
#define BUSTER_FRONT_SLOT_WATCH 8u    // preamble snapshot capture: watches whether a leading local #define is read

// A macro's flags.
#define BUSTER_FRONT_MACRO_FUNCTION 1u
#define BUSTER_FRONT_MACRO_VARIADIC 2u
#define BUSTER_FRONT_MACRO_BUILTIN 4u   // body: its BUSTER_FRONT_BUILTIN_*
#define BUSTER_FRONT_MACRO_PASTES 8u    // its body has ## or #
#define BUSTER_FRONT_MACRO_DISABLED 16u // being expanded: its name is painted
#define BUSTER_FRONT_MACRO_SIMPLE 32u   // the lexer replaces it itself (the slot holds its one token)
#define BUSTER_FRONT_MACRO_NAMED_REST 64u // GNU's `name...`: the variadic parameter has a name
// A function-like macro whose #define line is read where the macro is first used (front_macro_use), not where it is
// defined: `body` is the line's offset in the text past `define`, `parameters` its file's info; until it is read it
// looks like a macro of no parameters and an empty body.
#define BUSTER_FRONT_MACRO_LAZY 128u

typedef enum FrontBuiltin
{
    FRONT_BUILTIN_FILE,
    FRONT_BUILTIN_LINE,
    FRONT_BUILTIN_COUNTER,
    FRONT_BUILTIN_DATE,
    FRONT_BUILTIN_TIME,
    FRONT_BUILTIN_BASE_FILE,
    FRONT_BUILTIN_FILE_NAME,
    FRONT_BUILTIN_INCLUDE_LEVEL,
    FRONT_BUILTIN_UNSUPPORTED,        // defined, but a use leaves the path (__TIMESTAMP__, __has_warning, ...)
    FRONT_BUILTIN_FIRST_FUNCTION,
    FRONT_BUILTIN_HAS_INCLUDE = FRONT_BUILTIN_FIRST_FUNCTION,
    FRONT_BUILTIN_HAS_INCLUDE_NEXT,
    FRONT_BUILTIN_PRAGMA,             // _Pragma
    FRONT_BUILTIN_QUERY               // and the CTapeQuery added to it
} FrontBuiltin;

typedef struct FrontMacro FrontMacro;
struct FrontMacro
{
    // Hot dispatch fields packed in the first 24 bytes so macro expansion touches a single cache line (#4592).
    uint32_t body_count;
    uint32_t cache_epoch;  // the epoch (TapeFront.epoch) the cache below was made in
    uint32_t cache_start;  // in the cache arrays: the macro's expansion, or its body with its macros expanded and its
    uint32_t cache_count;  // parameters left (front_macro_isolated, front_macro_planned); UINT32_MAX: it has none;
                           // BUSTER_FRONT_CACHE_SEEN: used once this epoch, nothing made yet
    uint32_t used;         // bit i: parameter i is used at all; all set past 31
    uint8_t flags;         // BUSTER_FRONT_MACRO_*
    uint8_t parameter_count;
    uint8_t copied;        // an object-like one's kept expansion was copied at a later use (front_kept_later)
    uint8_t saved_kind;    // the slot's kind before the definition (TAPE_IDENT or a keyword's)
    // Cold definition/planning fields.
    uint32_t ident;
    uint32_t body;         // its first token in the body arrays (a builtin: its FrontBuiltin)
    uint32_t parameters;   // its first parameter's name in TapeFront.parameter_ids
    uint32_t plain;        // bit i: parameter i is used outside # and ## (its argument is expanded first); all set past 31
    uint64_t cache_met;    // the macros a kept expansion met (bit m & 63 for macro m): it holds only where none of
                           // them is being expanded, since such a macro's name would be painted instead
};
_Static_assert(BUSTER_FRONT_PARAMETERS <= 255u, "a macro's parameters are counted in a byte");

// A macro's cache_count once the engine has expanded it this epoch with nothing made: what is kept for it is made at
// its next use. An object-like macro's expansion, where its body invokes a function-like macro and none of its kept
// expansions has been copied at a later use (front_kept_later): kept at its first use, an X-macro list used once
// between its X's #define and #undef was expanded twice, the first time by a trial, whose engine takes neither the
// inert runs nor the plans (the RAD Debugger's 66 object-like lists, DW_ExprOp_XList's 300 entries among them, #3743).
// A function-like macro's plan for its uses inside lists (front_engine_plan), where an invocation used once paid for
// a trial and the use.
#define BUSTER_FRONT_CACHE_SEEN (UINT32_MAX - 1u)

// A token in the expansion's lists. Its spelling is always in the text (the source, or what a paste, a stringification
// or a builtin wrote), so # and ## work on what was written, not on what the lexer made of it.
typedef struct FrontTok FrontTok;
// (Bit fields in two units, so that every read and write of a token is of its first 8 bytes or its last 4, as a
// copy of one is: a field written as a byte or as 4 bytes and then copied as 8 would wait for the store to retire.)
struct __attribute__((packed, aligned(4))) FrontTok
{
    uint64_t data : 32;
    uint64_t spell : 32;   // the offset of its spelling from TapeFront.text
    uint32_t kind : 8;
    uint32_t flags : 8;    // BUSTER_FRONT_TOK_*
    uint32_t pad : 16;
};
_Static_assert(sizeof(FrontTok) == 12, "a token is 12 bytes");

// A token a ## will make at each use of a plan (front_macro_planned): its two operands, each a token, a parameter's
// marker (TAPE_FRONT_PARAMETER) or an earlier one of these (TAPE_FRONT_DYNAMIC). Or a token each use makes of no
// paste: a # of a marker, a __LINE__ or a __FILE__ of the plan's expansion.
typedef struct FrontDynamic FrontDynamic;
struct FrontDynamic
{
    FrontTok left;
    FrontTok right;
    uint64_t active;       // the macros being expanded where the ## is (bit m & 63)
    uint32_t flags;        // BUSTER_FRONT_DYNAMIC_*
};

#define BUSTER_FRONT_DYNAMICS 16u          // a plan's pasted tokens
#define BUSTER_FRONT_DYNAMIC_OPERAND 1u    // a later ## takes it for an operand
#define BUSTER_FRONT_DYNAMIC_STRING 2u     // a # of `left`, one parameter's marker: its argument spelled (no `right`)
#define BUSTER_FRONT_DYNAMIC_LINE 4u       // __LINE__: the line of the use's `)` (no operands)
#define BUSTER_FRONT_DYNAMIC_FILE 8u       // __FILE__: the file the use is read in (no operands)
#define BUSTER_FRONT_DYNAMIC_MADE (BUSTER_FRONT_DYNAMIC_STRING | BUSTER_FRONT_DYNAMIC_LINE | BUSTER_FRONT_DYNAMIC_FILE)
#define BUSTER_FRONT_DYNAMIC_WORDS 6u      // a FrontDynamic in the cache arrays: each operand's (kind, data) and (0, spell); (flags, active's low half) and (0, its high half)

#define BUSTER_FRONT_TOK_SPACE 1u     // white space before it
#define BUSTER_FRONT_TOK_NOEXPAND 2u  // painted: its macro was being expanded when it was read
#define BUSTER_FRONT_TOK_SOURCE 4u    // read from the text where it lies (its spelling's place is its own place)

// What a block (or a lone token an event made) leaves for finding a token's place later: the text it started at, the
// bits of its token starts and its first token's index. A token's place is asked for rarely (a macro's argument, a
// directive's tokens), so the lexer stores these 16 bytes a block and no position a token.
typedef struct FrontRecord FrontRecord;
struct FrontRecord
{
    uint64_t starts;
    uint32_t text;
    uint32_t first;
};

// Where a lexer writes: the raw segment, a directive's line, a paste's text.
typedef struct FrontSink FrontSink;
struct FrontSink
{
    uint8_t* kinds;
    uint32_t* data;
    FrontRecord* records;
    uint32_t* hits;            // the tokens of the front's own kinds (a macro's name, a token only # takes), in order:
                               // what a segment's resolution must look at
    uint32_t count;
    uint32_t record_count;
    uint32_t hit_count;
    uint32_t capacity;         // tokens, BUSTER_FRONT_SLACK more are writable
    uint32_t record_capacity;
    uint32_t hit_capacity;
};

// Where a lexer reads. `comment_end` is the skip scanner's: where the last block comment it passed ended.
typedef struct FrontCursor FrontCursor;
struct FrontCursor
{
    const uint8_t* cur;
    const uint8_t* end;
    const uint8_t* start;
    const uint8_t* comment_end;
    // The text lexer's own: whether a token at `fresh_at`, where its last call stopped, would be its line's first.
    const uint8_t* fresh_at;
    bool fresh;
};

typedef enum FrontStop
{
    FRONT_STOP_BUDGET,     // the sink has its tokens
    FRONT_STOP_DIRECTIVE,  // the cursor is at a directive's #
    FRONT_STOP_END,        // the cursor is at the text's end
    FRONT_STOP_LINE,       // a directive's line: the cursor is at its newline (or the text's end)
    FRONT_STOP_BAIL
} FrontStop;

// A file the unit read, by the path it was opened with.
typedef struct FrontFileInfo FrontFileInfo;
struct FrontFileInfo
{
    uint32_t path;         // in TapeFront.names, NUL terminated
    uint32_t path_length;
    uint32_t text;         // its bytes' offset, kept for a second inclusion
    uint32_t text_length;
    uint32_t guard;        // the macro whose definition makes a second inclusion empty, or 0
    uint32_t directory;    // the search directory it was found in, or UINT32_MAX
    uint32_t name_offset;  // where the name as the directive spelled it starts in the path
    uint64_t device;
    uint64_t inode;
    uint8_t once;          // #pragma once
    uint8_t system;
    uint8_t loaded;
    uint8_t identified;    // device and inode are known
    uint32_t file_string;  // __FILE__'s string for it, + 1 (0: not made)
    uint32_t dependency;   // its record of the files the unit read (-MD), + 1 (0: none yet)
#if BUSTER_TAPE_DWARF
    uint32_t source_file;  // its place among the tape's files (Tape.files), + 1 (0: no token came from it yet)
#endif
};

// A file being read.
// -H's record of an entered file (#4251): its info and its depth (1: the main file's own include).
typedef struct FrontShown FrontShown;
struct FrontShown
{
    uint32_t info;
    uint32_t depth;
};

typedef struct FrontFile FrontFile;
struct FrontFile
{
    FrontCursor cursor;
    uint32_t info;
    uint32_t conditional_base;   // the conditional stack's depth when it was entered
    uint32_t guard_candidate;    // #ifndef's name when that was the file's first directive
    uint32_t guard_depth;
    uint8_t guard_state;         // BUSTER_FRONT_GUARD_*
    uint8_t system;
    uint8_t synthetic;           // the predefines, the command line's macros
    uint8_t raw_fn_misses;       // consecutive non-matching segments for front_try_raw_static_fns
    uint8_t observe;             // a file the command line names, read once it is the top file (-MD's record)
    uint8_t shown;               // -H's (#4251): 0 for a file outside the main file's includes, else its depth + 1
    const uint8_t* line_anchor;  // a place whose line number is known, for __LINE__
    uint32_t line_number;
    uint32_t presumed;           // #line's name for the file: its string + 1, or 0
    uint8_t line_fixed;          // #line set the anchor: a place before it has no line
#if BUSTER_TAPE_REPORT
    uint32_t inclusion;          // the reporting variant's: its place among the tape's inclusions (front_report_enter)
#endif
#if BUSTER_TAPE_DWARF
    // -g's own anchor, which only goes forward with the text the lexer has passed (__LINE__'s may be asked for a place
    // behind it), and the file its tokens are given: the file's own, or a #line's name's.
    const uint8_t* source_anchor;
    const uint8_t* source_known; // where the newlines of the next 64 bytes are known (source_ends): the anchor, or NULL
    uint64_t source_ends;
    uint32_t source_line;
    uint32_t source_file;        // in Tape.files, + 1 (0: none yet)
#endif
};

#define BUSTER_FRONT_GUARD_START 0u   // nothing but white space so far
#define BUSTER_FRONT_GUARD_OPEN 1u    // inside the #ifndef that was first
#define BUSTER_FRONT_GUARD_CLOSED 2u  // after its #endif: nothing may follow
#define BUSTER_FRONT_GUARD_NONE 3u

typedef struct FrontConditional FrontConditional;
struct FrontConditional
{
    uint8_t else_seen;
};

// An include the unit resolved: who asked (the including file for a quoted name or #include_next, 0 for an angled
// one), how, the name, and the file found.
typedef struct FrontIncludeEntry FrontIncludeEntry;
struct FrontIncludeEntry
{
    uint64_t hash;         // 0: empty
    uint32_t name;         // in TapeFront.names
    uint32_t name_length;
    uint32_t context;
    uint32_t file;         // FrontFileInfo index + 1; 0: the search found nothing
    uint32_t directory;    // the search directory that found it, or UINT32_MAX (the includer's, or an absolute name)
};

// -MD and its kin (#3820): a file the unit read, by its device and inode (four to a vector), and its record: the first
// path that read it and whether every reading of it was a system header's.
typedef struct FrontDependencyId FrontDependencyId;
struct FrontDependencyId
{
    uint64_t device;
    uint64_t inode;
};

// #pragma once (#4381): the files with it, by their device and inode, an open-addressing table with linear probing. The
// slot's info is the file's index plus one (0: empty); a table is at most half full.
typedef struct FrontOnceSlot FrontOnceSlot;
struct FrontOnceSlot
{
    uint64_t device;
    uint64_t inode;
    uint32_t info;
    uint32_t pad;
};

typedef struct FrontDependency FrontDependency;
struct FrontDependency
{
    uint32_t path;   // in TapeFront.names, NUL terminated
    uint32_t length;
    uint32_t system;
};

#define BUSTER_FRONT_CONTEXT_RAW 0u
#define BUSTER_FRONT_CONTEXT_LIST 1u
#define BUSTER_FRONT_CONTEXT_BARRIER 2u

// A source of tokens for the expansion: the raw segment (the bottom, outside a directive), a list (a macro's
// replacement, an argument, a directive's line), or a barrier under an argument's or a line's own tokens.
typedef struct FrontContext FrontContext;
struct FrontContext
{
    uint32_t cur;          // a list's next token in xbuf
    uint32_t end;
    uint32_t macro;        // the macro that is enabled again when the list is left, or 0
    uint32_t end_text;     // where the expansion that made the list ends in the text being read: __LINE__'s line
    uint8_t kind;
    uint8_t space;         // BUSTER_FRONT_FIRST_*: what the list's first token takes of the name's white space
    uint8_t tail_space;    // the token after the list takes a leading space (its last item was an empty argument's)
};

#define BUSTER_FRONT_FIRST_AS_IS 0u
#define BUSTER_FRONT_FIRST_CLEAR 1u
#define BUSTER_FRONT_FIRST_SPACE 2u

#define BUSTER_FRONT_FRAME_PEEK 0u      // a function-like macro's name was read: is the next token a parenthesis?
#define BUSTER_FRONT_FRAME_COLLECT 1u   // its arguments are being read
#define BUSTER_FRONT_FRAME_ARGUMENTS 2u // the next argument to expand, or the substitution
#define BUSTER_FRONT_FRAME_RUN 3u       // an argument's own expansion is running above a barrier
#define BUSTER_FRONT_FRAME_LINE 4u      // a directive's line is being expanded above a barrier

// A function-like macro's invocation in progress, or a directive's line being expanded.
typedef struct FrontFrame FrontFrame;
struct FrontFrame
{
    uint32_t macro;
    uint32_t ranges;       // its arguments' ranges in TapeFront.ranges: a (start, count) each as read, then each as expanded
    uint32_t next;         // the argument being expanded
    uint32_t out_base;     // obuf's top when the frame began
    uint32_t out_start;    // where the running argument's expansion starts in obuf
    uint32_t depth;        // parentheses open inside the arguments
    uint32_t argument;     // the argument being read
    uint32_t argument_start; // where it starts in xbuf
    uint32_t count;        // arguments read
    uint32_t end_text;     // where the invocation ends in the text being read (its name, then its parenthesis)
    FrontTok name;         // the name's token
    uint8_t state;
    uint8_t any;           // a token or a comma was read between the parentheses
};

typedef struct FrontMacroLog FrontMacroLog;
struct FrontMacroLog
{
    uint32_t id;
    uint32_t old_m;
    uint32_t new_m;
    uint32_t prev;             // previous 1-based log index for the same `id` (0 = none)
};

typedef struct FrontPredefSlot FrontPredefSlot;
struct FrontPredefSlot
{
    uint32_t hash;             // 0: empty, 1: consumed, else (h | 2u)
    uint32_t info;             // bits 0..23: byte offset from predef_base to name; bits 24..31: name length
};

#define BUSTER_FRONT_PREDEF_SLOTS 1024u
#define BUSTER_FRONT_PREDEF_MASK (BUSTER_FRONT_PREDEF_SLOTS - 1u)

typedef struct TapeFront TapeFront;
struct TapeFront
{
    Tape* tape;
    TapeArena* arena;
    const CTapeRequest* request;

    // The span: the main file's mapping at `text + main_offset`, then the heap.
    uint8_t* text;
    uint64_t heap_used;        // from text
    uint64_t heap_limit;       // the mapped files' floor: they are placed from the span's top down
    uint32_t main_offset;

    // Classification tables (front_tables).
    __m512i normal_low;
    __m512i normal_high;
    __m512i line_low;
    __m512i line_high;
    __m512i with_assign;       // a punctuator's kind when '=' follows, or 0
    __m512i doubled;           // a punctuator's kind when it is doubled, or 0
    uint8_t classes[256];      // the normal codes by byte, for the scalar paths

    // The raw segment, a directive's line, a paste's text.
    FrontSink raw;
    FrontSink line;
    FrontSink paste;
    uint32_t* name_places;     // a lexer call's names: each one's start and end in the text, a pair
    uint32_t* number_places;   // and its numbers'
    uint32_t* name_hashes;     // the names' hashes, in the same order (front_lex_core)
    uint32_t* word_tokens;     // the tokens of the names, in order,
    uint32_t* number_tokens;   // and of the numbers
    uint32_t word_capacity;    // the tokens a call may add that the lists have room for
    uint32_t word_bound;       // what the lexers' one test of their room reads: word_capacity, or 0 before the first
                               // call and once a name is poisoned (#4248), which sends each call to its rare way
    bool literal_retracted;    // the last literal took its prefix's identifier back
    uint32_t raw_pos;          // the next raw token to resolve
    uint32_t raw_start_pos;    // first raw token to resolve when direct-to-tape hit a macro mid-segment (#3743)
    uint32_t raw_hit;          // the next hit to look at
    uint32_t record_hint;      // the record the last position was found in
    uint8_t pending;           // what the last segment stopped at: FrontStop
    uint8_t raw_hits_prev;     // previous segment had macro hits (adaptive zero-copy direct-to-tape hysteresis, #3743)
    bool raw_direct_done;      // front_segment placed macro-free tokens directly into F->tape (skip front_resolve)
    bool raw_dry;              // an expansion asked for raw tokens and the unit had no more
    bool unit_done;
    bool bailed;

    // A directive's tokens (front_line_tokens).
    FrontTok* line_toks;
    uint32_t line_tok_count;
    uint32_t line_tok_capacity;
    // A lazy macro's line, read where it is used: maybe while a directive's own line (line, line_toks) is expanded.
    FrontSink lazy_line;
    FrontTok* lazy_toks;
    uint32_t lazy_tok_count;
    uint32_t lazy_tok_capacity;

    // Macros.
    FrontMacro* macros;        // index 0 is none
    uint32_t macro_count;
    uint32_t macro_capacity;
    uint32_t* macro_of;        // identifier id -> macro, or 0
    uint32_t macro_of_capacity;
    uint8_t* body_kinds;
    uint8_t* body_flags;
    uint32_t* body_data;
    uint32_t* body_spell;
    uint32_t body_count;
    uint32_t body_capacity;
    uint32_t* parameter_ids;
    uint32_t parameter_count;
    uint32_t parameter_capacity;
    // What a macro's uses share while no definition changes (the epoch): final tokens, copied at each use.
    uint8_t* cache_kinds;
    uint32_t* cache_data;
    uint32_t cache_count;
    uint32_t cache_capacity;
    uint32_t epoch;            // counts definitions and undefinitions, from 1
    uint32_t kept_wanted[4];   // object-like macros the engine substituted with no expansion kept this epoch, to keep
    uint32_t kept_wanted_count;
    uint32_t trial_barrier;    // a trial expansion's barrier: its context's index + 1
    uint64_t trial_met;        // the macros a trial has met
    bool trial;                // an expansion is being tried on its own: a failure is the trial's, not the unit's
    bool trial_failed;
    bool pragma_operator;      // the pragma being taken is a _Pragma's
    bool nonnull_open;         // a #pragma clang assume_nonnull region is open (front_pragma_nonnull)
    uint32_t poison_count;     // the names #pragma GCC poison poisoned (front_pragma_poison), read by front_poison_scan
    uint32_t poison[16];
    bool planning;             // the trial is of an invocation whose arguments are its parameters' markers
    bool plan_nested;          // and it read an invocation's arguments
    uint32_t substituting;     // the macro whose body front_substitute read last
    uint32_t dynamic_count;    // the tokens the trial's ## operators will make at each use
    FrontDynamic dynamics[BUSTER_FRONT_DYNAMICS];
    uint32_t* pushed;          // #pragma push_macro's stack: a name's id and the macro it had (0: none), a pair each
    uint32_t pushed_count;
    uint32_t pushed_capacity;
    FrontMacroLog* macro_log;  // append-only macro binding transitions, for on-demand raw-func lexing (#3743)
    uint32_t macro_log_count;
    uint32_t macro_log_capacity;
    uint32_t* macro_log_head;  // identifier id -> latest 1-based index in macro_log (0 = never a macro)
    uint32_t macro_log_head_capacity;
    uint32_t raw_func_text_offset; // 4096-byte NUL-padded scratch slice in F->text for tape_front_lex_raw_func
    bool in_raw_func;          // inside tape_front_lex_raw_func: skip DWARF line updates and SIMPLE shortcuts
    bool in_raw_hex_init;      // previous tape window ended inside a verified `= { 0xHH, ...` initializer (#3743)
    bool in_raw_hex_need_comma; // ... and its last token was TAPE_INT (comma must follow next)
    uint64_t* macro_bloom;     // 32K-bit L1D bloom filter of keywords + defined macros, allocated lazily on raw-func capture
    uint32_t macro_bloom_synced; // macro_log_count synced into macro_bloom so far
    uint32_t keyword_count;    // number of keyword ids at startup (1..keyword_count)
    bool macro_bloom_keywords_done;

    // The expansion's stacks.
    FrontTok* xbuf;            // lists: arguments as read, replacements, a directive's line
    uint32_t xbuf_count;
    uint32_t xbuf_capacity;
    FrontTok* obuf;            // what a run above a barrier gives: an argument's expansion, a line's
    uint32_t obuf_count;
    uint32_t obuf_capacity;
    FrontContext* contexts;
    uint32_t context_count;
    uint32_t context_capacity;
    FrontFrame* frames;
    uint32_t frame_count;
    uint32_t frame_capacity;
    uint32_t* ranges;
    uint32_t range_count;
    uint32_t range_capacity;
    uint32_t current_end;      // the end_text of the list the last token came from
    uint32_t defined_skip;     // `defined` was read in a directive's line: its operand is not expanded
    uint32_t diagnostic_depth; // #pragma diagnostic push without its pop
    bool in_line;              // a directive's line is being expanded
    bool pending_space;        // an expansion gave no token: the next token takes its name's leading space
    bool any_pragma;           // a test's knob (tape_front_window): a pragma the front doesn't know is passed over
    bool window_overridden;    // tape_front_window set explicit window/segment targets

    // Files (the stack itself is the state's last field).
    uint32_t file_depth;
    FrontFileInfo* infos;
    uint32_t info_count;
    uint32_t info_capacity;
    uint32_t* info_paths;       // the infos' indexes plus one by their paths' hashes (0: none), probed in turn
    uint32_t info_path_capacity; // a power of two, at least twice info_count
    uint8_t* names;            // paths and include names
    uint32_t names_used;
    uint32_t names_capacity;
    FrontIncludeEntry* includes;
    uint32_t include_count;
    uint32_t include_capacity; // a power of two
    const char* directories[BUSTER_FRONT_DIRECTORIES];
    uint32_t directory_lengths[BUSTER_FRONT_DIRECTORIES];
    int directory_fds[BUSTER_FRONT_DIRECTORIES]; // -2: not opened yet; -1: can't be
    uint8_t directory_system[BUSTER_FRONT_DIRECTORIES];
    // A directory's names once it has been listed (front_directory_list): their hashes, an open-addressing set.
    const uint64_t* directory_names[BUSTER_FRONT_DIRECTORIES];
    uint32_t directory_name_masks[BUSTER_FRONT_DIRECTORIES];
    uint8_t directory_listed[BUSTER_FRONT_DIRECTORIES]; // BUSTER_FRONT_LISTING_*
    uint8_t directory_misses[BUSTER_FRONT_DIRECTORIES];
    uint32_t directory_count;
    uint32_t angled_first;
    bool any_once;             // some file has #pragma once: a new file is identified by its device and inode
    uint32_t* once_infos;      // the files with #pragma once, by their infos' indices
    uint32_t once_count;
    uint32_t once_capacity;
    uint32_t once_hashed;      // the once_infos entered into once_table (or passed over: their device and inode unknown)
    uint32_t once_entries;     // the slots of once_table in use
    uint32_t once_slots;       // once_table's slot count, a power of two (0: none yet)
    FrontOnceSlot* once_table;
    uint64_t bytes_included;   // cumulative bytes of #include'd files, for dynamic huge-page promotion (#3743)
    bool small_base_pages;     // front_small_unit chose base pages for front_heap (do not lend a 2 MB huge-page tail)
    // -MD and its kin (#3820): the files the unit read, a record each in the order of their first reading, as the full
    // pipeline's pp_dependency_observe keeps them; the request takes them once the unit has compiled.
    bool collecting;
    FrontDependencyId* dependency_ids;
    FrontDependency* dependencies;
    uint32_t* dependency_table;   // an open-addressing table of the records by device and inode (record + 1; 0: empty)
    uint32_t dependency_table_capacity; // a power of two
    uint32_t dependency_count;
    uint32_t dependency_id_capacity;
    uint32_t dependency_capacity;
    uint32_t dependency_main;  // the main file's record + 1
    // -H's (#4251): the files the main file's #include lines entered, each its info and depth, in their order.
    FrontShown* shown;
    uint32_t shown_count;
    uint32_t shown_capacity;

    FrontConditional conditionals[BUSTER_FRONT_CONDITIONALS];
    uint32_t conditional_count;

    // Names the front knows by id.
    uint32_t id_defined;
    uint32_t id_va_args;
    uint32_t id_va_opt;

    // Lazy predefined macros (#3743): indexed in-place from predefines_text, activated on first identifier insert.
    FrontPredefSlot* predef_slots;
    const uint8_t* predef_src;
    uint32_t predef_src_len;
    uint32_t predef_flt_eval;
    uint32_t predef_info;
    uint32_t predef_active;
    uint64_t predef_bloom[64];

    uint32_t scratch;          // the next byte of the scratch text's chunk, and what the chunk has left
    uint32_t scratch_left;
    uint32_t counter;          // __COUNTER__
    uint32_t loc_macro_ids[64];  // lazily tracked macros whose body may read __COUNTER__/__LINE__/__FILE__/_Pragma
    uint8_t loc_macro_c0[64];    // first byte of each tracked macro's name (for fast AVX-512 prefilter)
    uint8_t loc_macro_c1[64];    // second byte (0 if length == 1)
    uint32_t loc_macro_count;    // > 64: overflow (disables system-header raw function deferral)
    uint32_t loc_checked_to;     // first F->macros[] index not yet scanned by front_loc_sync (0 = none scanned yet)
    uint8_t loc_lut_c0[64];      // AVX-512 vpermb 8-group mask by (c0 - 0x40) & 63 for up to 64 loc macros (#4592)
    uint8_t loc_lut_c1[64];      // AVX-512 vpermb 8-group mask by c1 & 63 (all bits set if len == 1)
    uint8_t loc_lut_c2[64];      // AVX-512 vpermb 8-group mask by c2 & 63 (all bits set if len <= 2)
    uint8_t loc_lut_fallback;    // nonzero if any loc macro starts outside [0x40..0x7F]
    uint64_t fill_tokens;      // Tape.tokens when the fill in progress began (#4718): with fill_kept, the global
    uint32_t fill_kept;        // sequence number of the next token the fill will write is the one plus the other's
    uint8_t sys_last;          // the system flag the last transition (or Tape.sys_initial) stands at
    uint32_t window_target;    // new tokens a refill aims for (a test knob: tape_front_window)
    uint32_t segment_target;
    uint32_t base_file_string; // __BASE_FILE__'s string + 1
    uint32_t date_string;
    uint32_t time_string;
    uint64_t segments;         // counts for reports
    uint64_t expansions;
    uint32_t pack;             // #pragma pack's alignment (0: none) and its push stack (front_pragma_pack)
    uint32_t pack_depth;
    uint8_t pack_stack[16];
    uint32_t raw_nodebug_ids[4]; // DEFAULT_FN_ATTRS* macros found to name nodebug, for front_try_raw_static_fns (#3743):
    uint32_t raw_nodebug_ms[4];  // the name, its macro and the macro it names nodebug through (0: itself), which must
    uint32_t raw_nodebug_through[4]; // still be its name's for the answer to stand (front_raw_nodebug_cached)
    uint8_t raw_nodebug_count;
#if BUSTER_TAPE_CACHE
    CTapeLaneCache* lane_cache;
    bool cache_dirs_borrowed;
    uint32_t info_to_cache[512]; // optional mapping info_index -> cache->files index + 1 (0: none)
#endif
#if BUSTER_TAPE_CACHE
    uint64_t snap_missing_bloom[2];
    uint32_t snap_watch_ids[4];
    uint32_t snap_watch_count;
    uint32_t snap_watch_hit_mask;
    bool snap_capturing;
    bool snap_tainted;
#endif
#if !BUSTER_TAPE_VARIANT
    bool hrec_active;
    uint64_t kw_macro_bits[4];
#if BUSTER_TAPE_CACHE
    uint64_t active_macro_bloom[64];   // 4096-bit monotonic L1D bloom filter of active macro name hashes
    uint64_t active_macro_bloom256[4]; // 256-bit AVX2 monotonic bloom filter for 1-instruction slice pre-filtering
    uint32_t depth_scanned_tok;        // prefix of current tape window already scanned for {}/() balance
    int32_t cur_brace_depth;
    int32_t cur_paren_depth;
#endif
#endif
#if BUSTER_TAPE_DWARF
    // -g's (front_source_*): the raw segment's tokens' lines, beside its kinds; the tokens of the tape that have their
    // line and file; and what the last of them was given, which a token made outside a segment's resolution takes.
    uint32_t* raw_lines;
    uint32_t raw_lines_capacity;
    uint32_t raw_lined;        // the raw sink's records whose tokens have their lines
    uint32_t tape_lined;
    uint32_t tape_filed;
    uint32_t source_last_line;
    uint16_t source_last_file;
    uint16_t source_segment_file; // the file the raw segment's tokens came from
    uint16_t* source_file_slots;  // newest file index plus one by exact name, once #line needs a larger table
    uint32_t source_slot_count;
#endif
#if BUSTER_TAPE_REPORT
    // The reporting variant's (front_report_*, #4403): the raw segment's tokens' places, beside its kinds; the raw
    // sink's records whose tokens have theirs; the tape's tokens that have a place, or are known to have none; the
    // inclusion the raw segment's text is; and the # of the #include whose file is being entered.
    uint32_t* raw_places;
    uint32_t raw_places_capacity;
    uint32_t raw_placed;
    uint32_t tape_placed;
    uint32_t report_inclusion;
    uint32_t report_include_at;
#endif
    // The files being read, last: an empty unit reads three, and the rest of the 19 KB stack stays untouched after
    // the fields every unit writes (#3820).
    FrontFile files[BUSTER_FRONT_FILE_DEPTH];
};

#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
static inline void front_active_macro_bloom_set(TapeFront* F, uint32_t hash)
{
    const uint32_t b0 = hash & 4095u;
    const uint32_t b1 = (hash >> 12) & 4095u;
    F->active_macro_bloom[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
    F->active_macro_bloom[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
    const uint32_t c0 = hash & 255u;
    const uint32_t c1 = (hash >> 8) & 255u;
    F->active_macro_bloom256[c0 >> 6] |= UINT64_C(1) << (c0 & 63u);
    F->active_macro_bloom256[c1 >> 6] |= UINT64_C(1) << (c1 & 63u);
}

static inline bool front_active_macro_bloom_has(const TapeFront* F, uint32_t hash)
{
    const uint32_t b0 = hash & 4095u;
    const uint32_t b1 = (hash >> 12) & 4095u;
    return (((F->active_macro_bloom[b0 >> 6] >> (b0 & 63u)) & (F->active_macro_bloom[b1 >> 6] >> (b1 & 63u))) & 1u) != 0;
}

// Branch-free 8-hash probe over the 512-byte L1D-resident active_macro_bloom[64]: replaces two microcoded
// AVX-512 vpgatherdq instructions per 8 hashes with 16 parallel L1D loads at 3 loads/cycle on Zen 5 (#4592).
static inline __attribute__((always_inline)) uint32_t front_active_macro_bloom_probe8(const uint64_t* bloom, const uint32_t* hashes)
{
    uint32_t m = 0;
#pragma clang loop unroll(full)
    for (uint32_t i = 0; i < 8u; i += 1u)
    {
        const uint32_t h = hashes[i];
        const uint32_t b0 = h & 4095u;
        const uint32_t b1 = (h >> 12) & 4095u;
        m |= (uint32_t)(((bloom[b0 >> 6] >> (b0 & 63u)) & (bloom[b1 >> 6] >> (b1 & 63u))) & 1u) << i;
    }
    return m;
}

static void front_update_depth_scan(TapeFront* F, uint32_t upto)
{
    const uint32_t start = F->depth_scanned_tok;
    if (upto > start)
    {
        const uint8_t* const kinds = F->tape->kinds;
        const __m512i v_lb = _mm512_set1_epi8((char)TAPE_LBRACE);
        const __m512i v_rb = _mm512_set1_epi8((char)TAPE_RBRACE);
        const __m512i v_lp = _mm512_set1_epi8((char)TAPE_LPAREN);
        const __m512i v_rp = _mm512_set1_epi8((char)TAPE_RPAREN);
        int32_t bd = F->cur_brace_depth;
        int32_t pd = F->cur_paren_depth;
        for (uint32_t i = start; i < upto; i += 64u)
        {
            const uint32_t rem = upto - i;
            const __mmask64 live = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
            const __m512i vk = rem >= 64u ? _mm512_loadu_si512(kinds + i) : _mm512_maskz_loadu_epi8(live, kinds + i);
            bd += (int32_t)_mm_popcnt_u64((uint64_t)(_mm512_cmpeq_epi8_mask(vk, v_lb) & live));
            bd -= (int32_t)_mm_popcnt_u64((uint64_t)(_mm512_cmpeq_epi8_mask(vk, v_rb) & live));
            pd += (int32_t)_mm_popcnt_u64((uint64_t)(_mm512_cmpeq_epi8_mask(vk, v_lp) & live));
            pd -= (int32_t)_mm_popcnt_u64((uint64_t)(_mm512_cmpeq_epi8_mask(vk, v_rp) & live));
        }
        F->cur_brace_depth = bd;
        F->cur_paren_depth = pd;
        F->depth_scanned_tok = upto;
    }
}

static inline bool front_at_file_scope_boundary(TapeFront* F)
{
    front_update_depth_scan(F, F->tape->count);
    bool at_scope = F->cur_brace_depth == 0 && F->cur_paren_depth == 0;
    if (at_scope && F->tape->count != 0)
    {
        const uint8_t pk = F->tape->kinds[F->tape->count - 1u];
        at_scope = pk == TAPE_SEMI || pk == TAPE_RBRACE || pk == TAPE_CACHE_DECL_REPLAY ||
                   pk == TAPE_CACHE_DECL_END || pk == TAPE_RAW_FUNC;
    }
    return at_scope;
}

static void front_hrec_taint(TapeFront* F, const char* why);
static void front_hrec_note_lexed_names(TapeFront* F, uint32_t name_tokens);
static void front_hrec_write(TapeFront* F, uint32_t id, uint32_t old_m, uint32_t new_m);
static void front_hrec_read_exact(TapeFront* F, uint32_t id, uint32_t m);
static void front_hrec_read_exist_id(TapeFront* F, uint32_t id, bool defined);
static void front_hrec_read_exist_str(TapeFront* F, const uint8_t* name, uint32_t len, uint32_t id, bool defined);
static void front_hrec_note_consumed(TapeFront* F, const FrontTok* tok);
#endif

// A measuring build's clock (BUSTER_FRONT_CLOCK): the time-stamp counter's ticks by what the front is doing, each
// tick charged to the innermost activity.
#define BUSTER_FRONT_CLOCK_OTHER 0u
#define BUSTER_FRONT_CLOCK_LEX 1u
#define BUSTER_FRONT_CLOCK_RESOLVE 2u
#define BUSTER_FRONT_CLOCK_ENGINE 3u
#define BUSTER_FRONT_CLOCK_DEFINE 4u
#define BUSTER_FRONT_CLOCK_CONDITION 5u
#define BUSTER_FRONT_CLOCK_SKIP 6u
#define BUSTER_FRONT_CLOCK_INCLUDE 7u
#define BUSTER_FRONT_CLOCK_DIRECTIVE 8u
#define BUSTER_FRONT_CLOCK_COUNT 9u
#ifdef BUSTER_FRONT_CLOCK
static uint64_t front_clock_ticks[BUSTER_FRONT_CLOCK_COUNT];
static uint64_t front_clock_last;
static uint32_t front_clock_current;
static inline uint32_t front_clock(uint32_t activity)
{
    const uint64_t now = __rdtsc();
    const uint32_t before = front_clock_current;
    front_clock_ticks[before] += now - front_clock_last;
    front_clock_last = now;
    front_clock_current = activity;
    return before;
}
#else
static inline uint32_t front_clock(uint32_t activity)
{
    (void)activity;
    return 0;
}
#endif

#ifdef BUSTER_FRONT_CENSUS
static uint64_t front_counts[40];
#define BUSTER_FRONT_COUNT(i, n) (front_counts[i] += (n))
#else
#define BUSTER_FRONT_COUNT(i, n) ((void)0)
#endif

static inline TapeFront* tape_front_of(Tape* tape)
{
    return (TapeFront*)tape->front;
}

// The unit leaves the path: the first reason stays.
static __attribute__((noinline, cold)) void front_bail(TapeFront* F, const char* reason)
{
    if (F->trial)
    {
        // An expansion tried on its own stops; the unit goes on and expands the macro where it is used.
        F->trial_failed = true;
        F->bailed = true;
    }
    else if (!F->bailed)
    {
        F->bailed = true;
#ifdef BUSTER_FRONT_DEBUG
        // A debugging build says where: the file being read and the text at its cursor.
        if (F->file_depth != 0)
        {
            const FrontFile* const file = F->files + (F->file_depth - 1u);
            const uint8_t* line_start = file->cursor.cur;
            uint32_t line = 1;
            for (const uint8_t* r = file->cursor.start; r < file->cursor.cur; r += 1) { line += *r == '\n'; }
            while (line_start > file->cursor.start && line_start[-1] != '\n') { line_start -= 1; }
            fprintf(stderr, "front_bail: %s\n  at %s:%u (the cursor's line): %.160s\n", reason, (const char*)(F->names + F->infos[file->info].path), line, (const char*)line_start);
        }
#endif
        if (F->tape->bail == NULL)
        {
            F->tape->bail = reason;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Memory: the heap after the main file, written from its start, in huge pages where the host gives them (a fresh base
// page costs the kernel 320 ns on the 9700X, a huge page 20 us: the price of 63 base pages).

static void* front_heap(TapeFront* F, uint64_t bytes, uint64_t align)
{
    const uint64_t start = (F->heap_used + align - 1u) & ~(align - 1u);
    void* result = NULL;
    if (bytes <= F->heap_limit && start <= F->heap_limit - bytes)
    {
        result = F->text + start;
        F->heap_used = start + bytes;
    }
    else
    {
        front_bail(F, "the front's memory is spent");
    }
    return result;
}

static void* front_heap_zero(TapeFront* F, uint64_t bytes, uint64_t align)
{
    void* const p = front_heap(F, bytes, align);
#if BUSTER_TAPE_CACHE
    if (p != NULL && F->lane_cache != NULL && bytes != 0)
    {
        memset(p, 0, bytes);
    }
#endif
    return p;
}

// Lend the unused zeroed tail of front_heap's current 2 MB huge page to TapeArena.small_base for small-unit packing
// (zero new page faults or syscalls for TapeCC / TapeCompiled / ELF write), or promote arena->huge for unity builds
// whose primed first window already #included >= 1.5 MB without finishing the unit (above Lua/musl, below RAD, #3743).
static void tape_front_lend_tail(Tape* tape, TapeArena* arena)
{
    TapeFront* const F = tape_front_of(tape);
    if (F != NULL && !arena->huge && !F->unit_done && F->bytes_included >= 1572864u && arena->huge_way != BUSTER_TAPE_HUGE_NONE)
    {
        arena->huge = true;
    }
    else if (F != NULL && !F->small_base_pages && arena->small_base == NULL && !arena->huge && F->unit_done
#if BUSTER_TAPE_CACHE
             && F->lane_cache == NULL
#endif
             )
    {
        const uint64_t used_in_huge = F->heap_used & (BUSTER_FRONT_HUGE - 1u);
        const uint64_t avail = used_in_huge != 0 && BUSTER_FRONT_HUGE - used_in_huge > 65536u ? ((BUSTER_FRONT_HUGE - used_in_huge) & ~UINT64_C(63)) : 0u;
        if (avail >= 65536u && F->heap_used + avail <= F->heap_limit)
        {
            uint8_t* const ptr = (uint8_t*)front_heap(F, avail, 64u);
            if (ptr != NULL)
            {
                arena->small_base = ptr;
                arena->small_size = avail;
                arena->small_used = 0;
            }
        }
    }
}

// Room for `wanted` elements in a table that holds `used`: a larger block and a copy when it has less. `field` is the
// address of the table's pointer. False (and a bail) when the heap is spent.
static bool front_reserve(TapeFront* F, void* field, uint32_t* capacity, uint32_t used, uint64_t wanted, uint32_t element, uint32_t slack)
{
    bool ok = true;
    if (wanted > *capacity)
    {
        uint64_t next = (uint64_t)*capacity * 2u;
        if (next < wanted + wanted / 2u)
        {
            next = wanted + wanted / 2u;
        }
        ok = next < (UINT64_C(1) << 31);
        void* const block = ok ? front_heap(F, (next + slack) * element, 64) : NULL;
        ok = block != NULL;
        if (ok)
        {
            void** const pointer = (void**)field;
            if (used != 0)
            {
                memcpy(block, *pointer, (uint64_t)used * element);
            }
            *pointer = block;
            *capacity = (uint32_t)next;
        }
        else
        {
            front_bail(F, "the front's memory is spent");
        }
    }
    return ok;
}

static bool front_reserve_zero(TapeFront* F, void* field, uint32_t* capacity, uint32_t used, uint64_t wanted, uint32_t element, uint32_t slack)
{
    const uint32_t prev_cap = *capacity;
    const bool ok = front_reserve(F, field, capacity, used, wanted, element, slack);
#if BUSTER_TAPE_CACHE
    if (ok && F->lane_cache != NULL && *capacity != prev_cap)
    {
        uint8_t* const block = *(uint8_t**)field;
        const uint64_t total = ((uint64_t)*capacity + slack) * element;
        const uint64_t kept = (uint64_t)used * element;
        if (total > kept)
        {
            memset(block + kept, 0, total - kept);
        }
    }
#else
    (void)prev_cap;
#endif
    return ok;
}

// A text of `bytes` in the heap, with its padding after it: its offset, or 0.
static uint32_t front_text_alloc(TapeFront* F, uint64_t bytes)
{
    uint8_t* const block = (uint8_t*)front_heap(F, bytes + 2u * BUSTER_FRONT_TEXT_PAD, 64);
#if BUSTER_TAPE_CACHE
    if (block != NULL && F->lane_cache != NULL)
    {
        memset(block, 0, BUSTER_FRONT_TEXT_PAD);
        memset(block + BUSTER_FRONT_TEXT_PAD + bytes, 0, BUSTER_FRONT_TEXT_PAD);
    }
#endif
    return block != NULL ? (uint32_t)(block + BUSTER_FRONT_TEXT_PAD - F->text) : 0;
}

static bool front_sink_init(TapeFront* F, FrontSink* sink, uint32_t capacity, bool hits)
{
    memset(sink, 0, sizeof(*sink));
    sink->kinds = (uint8_t*)front_heap(F, (uint64_t)capacity + BUSTER_FRONT_SLACK, 64);
    sink->data = (uint32_t*)front_heap(F, ((uint64_t)capacity + BUSTER_FRONT_SLACK) * 4u, 64);
    sink->records = (FrontRecord*)front_heap(F, ((uint64_t)capacity + BUSTER_FRONT_SLACK) * sizeof(FrontRecord), 64);
    sink->hits = hits ? (uint32_t*)front_heap(F, ((uint64_t)capacity + BUSTER_FRONT_SLACK) * 4u, 64) : NULL;
    sink->capacity = capacity;
    sink->record_capacity = capacity;
    sink->hit_capacity = hits ? capacity : 0;
    return sink->kinds != NULL && sink->data != NULL && sink->records != NULL && (!hits || sink->hits != NULL);
}

// The sink a paste's spelling and _Pragma's string are lexed into, made at its first use: most units have neither,
// and its 5 KB, nearly all slack for the lexer's stores, were a small unit's populated page it never wrote (#3820).
static bool front_paste_sink(TapeFront* F)
{
    return F->paste.kinds != NULL || front_sink_init(F, &F->paste, 64, false);
}

// A sink with room for `wanted` tokens (and as many records and hits: a token makes at most one of each).
static bool front_sink_reserve(TapeFront* F, FrontSink* sink, uint32_t wanted)
{
    bool ok = true;
    if (wanted > sink->capacity)
    {
        uint64_t next = (uint64_t)sink->capacity * 2u;
        if (next < (uint64_t)wanted + wanted / 2u)
        {
            next = (uint64_t)wanted + wanted / 2u;
        }
        ok = next < (UINT64_C(1) << 30);
        uint8_t* const kinds = ok ? (uint8_t*)front_heap(F, next + BUSTER_FRONT_SLACK, 64) : NULL;
        uint32_t* const data = ok ? (uint32_t*)front_heap(F, (next + BUSTER_FRONT_SLACK) * 4u, 64) : NULL;
        FrontRecord* const records = ok ? (FrontRecord*)front_heap(F, (next + BUSTER_FRONT_SLACK) * sizeof(FrontRecord), 64) : NULL;
        uint32_t* const hits = ok && sink->hits != NULL ? (uint32_t*)front_heap(F, (next + BUSTER_FRONT_SLACK) * 4u, 64) : NULL;
        ok = kinds != NULL && data != NULL && records != NULL && (sink->hits == NULL || hits != NULL);
        if (ok)
        {
            if (sink->kinds != NULL && sink->count != 0)
            {
                memcpy(kinds, sink->kinds, sink->count);
                memcpy(data, sink->data, (uint64_t)sink->count * 4u);
            }
            if (sink->records != NULL && sink->record_count != 0)
            {
                memcpy(records, sink->records, (uint64_t)sink->record_count * sizeof(FrontRecord));
            }
            if (hits != NULL && sink->hits != NULL)
            {
                if (sink->hit_count != 0)
                {
                    memcpy(hits, sink->hits, (uint64_t)sink->hit_count * 4u);
                }
                sink->hits = hits;
            }
            sink->kinds = kinds;
            sink->data = data;
            sink->records = records;
            sink->capacity = (uint32_t)next;
            sink->record_capacity = (uint32_t)next;
            sink->hit_capacity = hits != NULL ? (uint32_t)next : 0;
        }
        else
        {
            front_bail(F, "the front's memory is spent");
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Classification tables: compile-time baked 64-byte aligned constants (zero runtime construction per TU, #3743).

#define BUSTER_F_EV BUSTER_FRONT_CODE_EVENT
#define BUSTER_F_LT BUSTER_FRONT_CODE_LETTER
#define BUSTER_F_DG BUSTER_FRONT_CODE_DIGIT

static const uint8_t front_normal_table[256] __attribute__((aligned(64))) = {
    // 0x00 .. 0x1f
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, 0,           0,           0,           0,           0,           BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    // 0x20 .. 0x3f: ' ' ! " # $ % & ' ( ) * + , - . / 0..9 : ; < = > ?
    0,           TAPE_BANG,   BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_LT, TAPE_PERCENT, TAPE_AMP,   BUSTER_F_EV,
    TAPE_LPAREN, TAPE_RPAREN, TAPE_STAR,   TAPE_PLUS,   TAPE_COMMA,  TAPE_MINUS,   TAPE_DOT,   TAPE_SLASH,
    BUSTER_F_DG, BUSTER_F_DG, BUSTER_F_DG, BUSTER_F_DG, BUSTER_F_DG, BUSTER_F_DG,  BUSTER_F_DG, BUSTER_F_DG,
    BUSTER_F_DG, BUSTER_F_DG, TAPE_COLON,  TAPE_SEMI,   TAPE_LT,     TAPE_ASSIGN,  TAPE_GT,    TAPE_QUESTION,
    // 0x40 .. 0x5f: @ A..Z [ \ ] ^ _
    BUSTER_F_EV, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT,  BUSTER_F_LT, BUSTER_F_LT,
    BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT,  BUSTER_F_LT, BUSTER_F_LT,
    BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT,  BUSTER_F_LT, BUSTER_F_LT,
    BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, TAPE_LBRACKET, BUSTER_F_EV, TAPE_RBRACKET, TAPE_CARET, BUSTER_F_LT,
    // 0x60 .. 0x7f: ` a..z { | } ~ DEL
    BUSTER_F_EV, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT,  BUSTER_F_LT, BUSTER_F_LT,
    BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT,  BUSTER_F_LT, BUSTER_F_LT,
    BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT,  BUSTER_F_LT, BUSTER_F_LT,
    BUSTER_F_LT, BUSTER_F_LT, BUSTER_F_LT, TAPE_LBRACE, TAPE_PIPE,   TAPE_RBRACE,  TAPE_TILDE,  BUSTER_F_EV,
    // 0x80 .. 0xff
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
};

static const uint8_t front_line_low_table[64] __attribute__((aligned(64))) = {
    // 0x00 .. 0x1f (`\n` is BUSTER_F_EV)
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, 0,           BUSTER_F_EV, 0,           0,           0,           BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV, BUSTER_F_EV,
    // 0x20 .. 0x3f (`#` is BUSTER_FRONT_CODE_HASH)
    0,           TAPE_BANG,   BUSTER_F_EV, BUSTER_FRONT_CODE_HASH, BUSTER_F_LT, TAPE_PERCENT, TAPE_AMP, BUSTER_F_EV,
    TAPE_LPAREN, TAPE_RPAREN, TAPE_STAR,   TAPE_PLUS,   TAPE_COMMA,  TAPE_MINUS,   TAPE_DOT,   TAPE_SLASH,
    BUSTER_F_DG, BUSTER_F_DG, BUSTER_F_DG, BUSTER_F_DG, BUSTER_F_DG, BUSTER_F_DG,  BUSTER_F_DG, BUSTER_F_DG,
    BUSTER_F_DG, BUSTER_F_DG, TAPE_COLON,  TAPE_SEMI,   TAPE_LT,     TAPE_ASSIGN,  TAPE_GT,    TAPE_QUESTION,
};

static const uint8_t front_with_assign_table[64] __attribute__((aligned(64))) = {
    [TAPE_STAR] = TAPE_STAR_ASSIGN,
    [TAPE_SLASH] = TAPE_SLASH_ASSIGN,
    [TAPE_PERCENT] = TAPE_PERCENT_ASSIGN,
    [TAPE_PLUS] = TAPE_PLUS_ASSIGN,
    [TAPE_MINUS] = TAPE_MINUS_ASSIGN,
    [TAPE_AMP] = TAPE_AMP_ASSIGN,
    [TAPE_CARET] = TAPE_CARET_ASSIGN,
    [TAPE_PIPE] = TAPE_PIPE_ASSIGN,
    [TAPE_LT] = TAPE_LE,
    [TAPE_GT] = TAPE_GE,
    [TAPE_ASSIGN] = TAPE_EQ,
    [TAPE_BANG] = TAPE_NE,
};

static const uint8_t front_doubled_table[64] __attribute__((aligned(64))) = {
    [TAPE_PLUS] = TAPE_INC,
    [TAPE_MINUS] = TAPE_DEC,
    [TAPE_LT] = TAPE_SHL,
    [TAPE_GT] = TAPE_SHR,
    [TAPE_AMP] = TAPE_AMPAMP,
    [TAPE_PIPE] = TAPE_PIPEPIPE,
};

#undef BUSTER_F_EV
#undef BUSTER_F_LT
#undef BUSTER_F_DG

static void front_tables(TapeFront* F)
{
    F->normal_low = _mm512_load_si512(front_normal_table);
    F->normal_high = _mm512_load_si512(front_normal_table + 64);
    F->line_low = _mm512_load_si512(front_line_low_table);
    F->line_high = F->normal_high;
    F->with_assign = _mm512_load_si512(front_with_assign_table);
    F->doubled = _mm512_load_si512(front_doubled_table);
    memcpy(F->classes, front_normal_table, sizeof(F->classes));
}

static inline bool front_is_space(uint8_t byte)
{
    return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r' || byte == '\v' || byte == '\f';
}

static inline bool front_is_blank(uint8_t byte)
{
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\v' || byte == '\f';
}

static inline bool front_is_word(const TapeFront* F, uint8_t byte)
{
    return (F->classes[byte] & 0xc0u) == BUSTER_FRONT_CODE_LETTER;
}

static inline bool front_is_digit(uint8_t byte)
{
    return (uint8_t)(byte - '0') < 10u;
}

static inline bool front_kind_is_name(uint32_t kind)
{
    return kind == TAPE_IDENT || (kind >= TAPE_KW_FIRST && kind <= TAPE_KW_LAST);
}

// The bytes of the line splices that start at `s` (a backslash, a carriage return or none, a newline; any number).
static inline uint32_t front_splices_at(const uint8_t* s)
{
    uint32_t bytes = 0;
    bool more = true;
    while (more)
    {
        const uint8_t* const r = s + bytes;
        const uint32_t length = r[0] != '\\' ? 0u : r[1] == '\n' ? 2u : r[1] == '\r' && r[2] == '\n' ? 3u : 0u;
        bytes += length;
        more = length != 0;
    }
    return bytes;
}

// Whether the backslash at `q` has white space and then a newline after it: clang's splice still, not this front's.
static bool front_splice_apart(const uint8_t* q)
{
    const uint8_t* r = q + 1;
    while (front_is_blank(*r))
    {
        r += 1;
    }
    return r != q + 1 && *r == '\n';
}

// The first byte past the block comment whose text starts at `r` (after its opening), or NULL when the text ends first.
// (A `*` and a `/` with line splices between them close it too: looked at where a backslash follows a `*`.)
static inline const uint8_t* front_comment_close(const uint8_t* r, const uint8_t* end)
{
    const __m512i star = _mm512_set1_epi8('*');
    const __m512i slash = _mm512_set1_epi8('/');
    const __m512i backslash = _mm512_set1_epi8('\\');
    const uint8_t* result = NULL;
    while (r < end && result == NULL)
    {
        const __m512i next = _mm512_loadu_si512(r + 1);
        const uint64_t stars = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(r), star);
        uint64_t closes = stars & (_mm512_cmpeq_epi8_mask(next, slash) | _mm512_cmpeq_epi8_mask(next, backslash));
        while (closes != 0 && result == NULL)
        {
            const uint8_t* const after = r + _tzcnt_u64(closes) + 1;
            const uint8_t* const last = after + front_splices_at(after);
            closes &= closes - 1u;
            if (*last == '/')
            {
                result = last + 1;
            }
        }
        r += 64;
    }
    return result != NULL && result <= end ? result : NULL;
}

// The newline that ends the line comment at `r`, or the text's end: a backslash before a newline carries the comment on.
static inline const uint8_t* front_line_comment_end(const uint8_t* r, const uint8_t* end)
{
    const __m512i newline = _mm512_set1_epi8('\n');
    const uint8_t* result = NULL;
    bool odd = false;
    while (result == NULL)
    {
        if (r >= end)
        {
            result = end;
        }
        else
        {
            const uint64_t lines = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(r), newline);
            if (lines == 0)
            {
                r += 64;
            }
            else
            {
                const uint8_t* const at = r + _tzcnt_u64(lines);
                const uint8_t* before = at;
                while (front_is_blank(before[-1]))
                {
                    before -= 1;
                }
                const bool plain = before == at || (before + 1 == at && *before == '\r');
                if (at >= end)
                {
                    result = end;
                }
                else if (before[-1] != '\\')
                {
                    result = at;
                }
                else if (plain)
                {
                    r = at + 1;
                }
                else
                {
                    // White space between the backslash and its newline: clang's splice still, not this front's.
                    odd = true;
                    result = at;
                }
            }
        }
    }
    return odd ? NULL : result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Constants: numbers, characters, strings.

static bool front_numbers_reserve(TapeFront* F)
{
    Tape* const tape = F->tape;
    return front_reserve(F, &tape->numbers, &tape->number_capacity, tape->number_count, (uint64_t)tape->number_count + 1u, sizeof(TapeNumber), 0);
}

static uint32_t front_number_add(TapeFront* F, uint64_t bits, uint32_t type, uint32_t text)
{
    Tape* const tape = F->tape;
    uint32_t index = 0;
    if (front_numbers_reserve(F))
    {
        index = tape->number_count;
        tape->numbers[index] = (TapeNumber){ .bits = bits, .type = type, .text = text };
        tape->number_count = index + 1u;
    }
    return index;
}

// A string of `length` bytes in the string table (a NUL after them): its index. The bytes are the caller's to fill
// (at the returned entry's offset) when `bytes` is NULL.
static uint32_t front_string_add(TapeFront* F, const uint8_t* bytes, uint32_t length)
{
    Tape* const tape = F->tape;
    uint32_t index = 0;
    if (front_reserve(F, &tape->strings, &tape->string_capacity, tape->string_count, (uint64_t)tape->string_count + 1u, sizeof(TapeString), 0) &&
        front_reserve(F, &tape->string_bytes, &tape->string_bytes_capacity, tape->string_bytes_used, (uint64_t)tape->string_bytes_used + length + 1u, 1, 64))
    {
        index = tape->string_count;
        tape->strings[index] = (TapeString){ .offset = tape->string_bytes_used, .length = length };
        if (bytes != NULL)
        {
            memcpy(tape->string_bytes + tape->string_bytes_used, bytes, length);
        }
        tape->string_bytes[tape->string_bytes_used + length] = 0;
        tape->string_bytes_used += length + 1u;
        tape->string_count = index + 1u;
    }
    return index;
}

// Whether an escape whose backslash `c` follows is one clang refuses in a string it reads unevaluated (#3820): a numeric
// one (\x, octal) or GNU's \e (BUSTER_TAPE_STRING_NUMERIC).
static inline uint8_t front_escape_unevaluated_refused(uint8_t c)
{
    return (uint8_t)(c == 'x' || (uint8_t)(c - '0') < 8u || (c | 0x20u) == 'e');
}

// One escape sequence at `*cursor` (after its backslash), which it moves past: the value, or -1 for one the front
// doesn't take (clang warns of it or refuses it, or it needs a wide character).
static int32_t front_escape(const uint8_t** cursor, const uint8_t* end)
{
    const uint8_t* r = *cursor;
    int32_t value = -1;
    if (r < end)
    {
        const uint8_t c = *r;
        r += 1;
        switch (c)
        {
            case 'n': value = '\n'; break;
            case 't': value = '\t'; break;
            case 'r': value = '\r'; break;
            case 'a': value = '\a'; break;
            case 'b': value = '\b'; break;
            case 'f': value = '\f'; break;
            case 'v': value = '\v'; break;
            case '\\': value = '\\'; break;
            case '\'': value = '\''; break;
            case '"': value = '"'; break;
            case '?': value = '?'; break;
            // GNU's escape character (clang's -Wpedantic alone warns of it).
            case 'e': value = 0x1b; break;
            case 'E': value = 0x1b; break;
            case 'x':
            {
                uint32_t hex = 0;
                uint32_t digits = 0;
                bool more = true;
                while (more && r < end)
                {
                    const uint8_t h = *r;
                    const uint32_t d = front_is_digit(h) ? (uint32_t)(h - '0') : (uint8_t)((h | 0x20u) - 'a') < 6u ? (uint32_t)((h | 0x20u) - 'a') + 10u : 16u;
                    more = d < 16u;
                    if (more)
                    {
                        hex = hex < 0x1000u ? hex * 16u + d : 0x10000u;
                        digits += 1;
                        r += 1;
                    }
                }
                value = digits != 0 && hex <= 0xffu ? (int32_t)hex : -1;
                break;
            }
            default:
            {
                if (c >= '0' && c <= '7')
                {
                    uint32_t octal = (uint32_t)(c - '0');
                    uint32_t digits = 1;
                    while (digits < 3 && r < end && *r >= '0' && *r <= '7')
                    {
                        octal = octal * 8u + (uint32_t)(*r - '0');
                        digits += 1;
                        r += 1;
                    }
                    value = octal <= 0xffu ? (int32_t)octal : -1;
                }
                break;
            }
        }
    }
    *cursor = r;
    return value;
}

// One character of a wide or UTF literal's body at `*cursor` (not a spliced line's end), which it moves past: a
// character of the source (UTF-8), a universal character name, or an escape. The value, with `*unit` true for a
// numeric escape (one code unit as given) and false for a character (a code point, to be encoded); -1 for what
// clang refuses or the front doesn't model.
static int64_t front_wide_character(const uint8_t** cursor, const uint8_t* end, bool* unit)
{
    const uint8_t* r = *cursor;
    int64_t value = -1;
    *unit = false;
    if (r < end && *r == '\\' && r + 1 < end && (r[1] == 'u' || r[1] == 'U'))
    {
        const uint32_t digits = r[1] == 'u' ? 4u : 8u;
        uint32_t point = 0;
        uint32_t read = 0;
        r += 2;
        while (read < digits && r < end)
        {
            const uint8_t h = *r;
            const uint32_t d = front_is_digit(h) ? (uint32_t)(h - '0') : (uint8_t)((h | 0x20u) - 'a') < 6u ? (uint32_t)((h | 0x20u) - 'a') + 10u : 16u;
            if (d < 16u)
            {
                point = point * 16u + d;
                read += 1;
                r += 1;
            }
            else
            {
                read = digits + 1u;
            }
        }
        // C17 6.4.3: not below 0xA0 but for $, @ and `, not a surrogate, not past Unicode's last.
        const bool valid = read == digits && point <= 0x10ffffu && !(point >= 0xd800u && point <= 0xdfffu) && (point >= 0xa0u || point == 0x24u || point == 0x40u || point == 0x60u);
        value = valid ? (int64_t)point : -1;
    }
    else if (r < end && *r == '\\')
    {
        r += 1;
        if (r < end && *r == 'x')
        {
            uint64_t hex = 0;
            uint32_t digits = 0;
            bool more = true;
            r += 1;
            while (more && r < end)
            {
                const uint8_t h = *r;
                const uint32_t d = front_is_digit(h) ? (uint32_t)(h - '0') : (uint8_t)((h | 0x20u) - 'a') < 6u ? (uint32_t)((h | 0x20u) - 'a') + 10u : 16u;
                more = d < 16u;
                if (more)
                {
                    hex = hex <= 0xffffffffu ? hex * 16u + d : UINT64_C(0x100000000);
                    digits += 1;
                    r += 1;
                }
            }
            value = digits != 0 && hex <= 0xffffffffu ? (int64_t)hex : -1;
        }
        else
        {
            value = front_escape(&r, end);
        }
        *unit = true;
    }
    else if (r < end)
    {
        // One UTF-8 sequence: its shortest form only, no surrogate.
        const uint8_t c = *r;
        const uint32_t length = c < 0x80u ? 1u : (c & 0xe0u) == 0xc0u ? 2u : (c & 0xf0u) == 0xe0u ? 3u : (c & 0xf8u) == 0xf0u ? 4u : 0u;
        if (length != 0 && r + length <= end)
        {
            uint32_t point = length == 1 ? c : c & (0x7fu >> length);
            bool valid = true;
            for (uint32_t i = 1; i < length; i += 1)
            {
                valid = valid && (r[i] & 0xc0u) == 0x80u;
                point = (point << 6) | (r[i] & 0x3fu);
            }
            static const uint32_t least[5] = { 0, 0, 0x80u, 0x800u, 0x10000u };
            valid = valid && point >= least[length] && point <= 0x10ffffu && !(point >= 0xd800u && point <= 0xdfffu);
            value = valid ? (int64_t)point : -1;
            r += length;
        }
    }
    *cursor = r;
    return value;
}

// Whether the bytes from `r` to `end` are UTF-8 (#4693): each sequence in its shortest form, no surrogate, nothing
// past U+10FFFF. A narrow literal with a byte that isn't is clang's -Winvalid-source-encoding, which the full pipeline
// refuses. Only a literal with a byte past ASCII comes here (sqlite3.c has none, and a source's text in UTF-8 rarely
// has many), a sequence at a time: what the vector scan of the literal's body (front_lex_literal) found is a mask.
static __attribute__((noinline, cold)) bool front_utf8_valid(const uint8_t* r, const uint8_t* end)
{
    bool valid = true;
    while (valid && r < end)
    {
        const uint8_t c = *r;
        const uint32_t length = c < 0x80u ? 1u : (c & 0xe0u) == 0xc0u ? 2u : (c & 0xf0u) == 0xe0u ? 3u : (c & 0xf8u) == 0xf0u ? 4u : 0u;
        valid = length != 0 && r + length <= end;
        uint32_t point = length == 1u ? c : c & (0x7fu >> length);
        for (uint32_t i = 1; valid && i < length; i += 1)
        {
            valid = (r[i] & 0xc0u) == 0x80u;
            point = (point << 6) | (r[i] & 0x3fu);
        }
        static const uint32_t least[5] = { 0, 0, 0x80u, 0x800u, 0x10000u };
        valid = valid && point >= least[length] && point <= 0x10ffffu && !(point >= 0xd800u && point <= 0xdfffu);
        r += length;
    }
    return valid;
}

// Whether the `length` letters at `w`, right before a literal's `quote`, are its encoding prefix: L always; u and U
// from C11, and u8 before a string from C11 and before a character constant from C23, as clang reads them (#4715).
// Anything else is a word of its own before the literal.
static inline bool front_encoding_prefix(const TapeFront* F, const uint8_t* w, uint32_t length, uint8_t quote)
{
    const bool coded = !F->request->before_c11;
    const bool one = length == 1u && (w[0] == 'L' || (coded && (w[0] == 'u' || w[0] == 'U')));
    const bool utf8 = length == 2u && coded && w[0] == 'u' && w[1] == '8' && (quote == '"' || F->request->c23);
    return one || utf8;
}

// The last token the sink took, taken back (a literal's prefix that was lexed as an identifier).
static void front_sink_retract(TapeFront* F, FrontSink* sink)
{
    F->literal_retracted = true;
    sink->count -= 1;
    FrontRecord* const record = sink->records + (sink->record_count - 1u);
    record->starts &= ~(UINT64_C(1) << (63u - (uint32_t)_lzcnt_u64(record->starts)));
    if (record->starts == 0)
    {
        sink->record_count -= 1;
    }
}

// The string literal or character constant whose quote is at `q`: its token appended to the sink. One the front
// doesn't make a token of (a wide or UTF literal, an escape it doesn't decode) leaves the unit, or in a directive's
// line is TAPE_FRONT_UNTAKEN, which only leaves when it would reach the tape. The first byte past it, or NULL (the
// unit left).
static __attribute__((noinline)) const uint8_t* front_lex_literal(TapeFront* F, FrontSink* sink, const FrontCursor* cursor, const uint8_t* q, bool line_mode)
{
    const uint8_t quote = *q;
    const uint8_t* token_start = q;
    const uint8_t* result = NULL;
    const char* untaken = NULL;
    uint8_t prefix = 0;    // 'L', 'u' or 'U' for a wide or UTF literal
    uint8_t string_flags = 0;    // BUSTER_TAPE_STRING_*
    bool ok = true;
    if (q > cursor->start && (F->classes[q[-1]] & BUSTER_FRONT_CODE_LETTER) != 0)
    {
        // A word ends at the quote: an encoding prefix, or an identifier of its own before the literal.
        const uint8_t* w = q;
        while (w > cursor->start && (F->classes[w[-1]] & BUSTER_FRONT_CODE_LETTER) != 0)
        {
            w -= 1;
        }
        const uint32_t length = (uint32_t)(q - w);
        const bool prefixed = front_encoding_prefix(F, w, length, quote);
        const bool wide = prefixed && length == 1;
        const bool utf8 = prefixed && length == 2;
        const uint32_t raw = F->request->raw_strings;
        const bool raw_plain = raw != 0 && quote == '"' && ((length == 1 && w[0] == 'R') || (length == 2 && w[0] == 'L' && w[1] == 'R'));
        const bool raw_coded = raw > 1 && quote == '"' && ((length == 2 && (w[0] == 'u' || w[0] == 'U') && w[1] == 'R') || (length == 3 && w[0] == 'u' && w[1] == '8' && w[2] == 'R'));
        if (raw_plain || raw_coded)
        {
            // Where a raw string ends isn't where the scan below would stop.
            front_bail(F, "a raw string literal");
            ok = false;
        }
        else if (prefixed)
        {
            // The prefix is the literal's: the identifier the block lexed is taken back.
            front_sink_retract(F, sink);
            token_start = w;
            prefix = wide ? w[0] : 0;
            string_flags = (uint8_t)(utf8 * BUSTER_TAPE_STRING_U8);
            if ((quote == '\'' && (utf8 || prefix == 'u')))
            {
                // A character constant of a type the tape's numbers don't have (char8_t, char16_t).
                untaken = "a UTF character constant";
            }
        }
    }
    const __m512i quotes = _mm512_set1_epi8((char)quote);
    const __m512i backslashes = _mm512_set1_epi8('\\');
    const __m512i newlines = _mm512_set1_epi8('\n');
    const uint8_t* r = q + 1;
    const uint8_t* close = NULL;
    bool escapes = false;
    uint64_t high = 0;     // a byte past ASCII in the body (an escape's own character aside)
    while (ok && close == NULL)
    {
        const __m512i v = _mm512_loadu_si512(r);
        const uint64_t stops = _mm512_cmpeq_epi8_mask(v, quotes) | _mm512_cmpeq_epi8_mask(v, backslashes) | _mm512_cmpeq_epi8_mask(v, newlines) | _mm512_testn_epi8_mask(v, v);
        // (The bytes before the first stop: every one where there is none.)
        high |= _mm512_movepi8_mask(v) & (stops - 1u) & ~stops;
        if (stops == 0)
        {
            r += 64;
        }
        else
        {
            r += _tzcnt_u64(stops);
            if (*r == quote)
            {
                close = r;
            }
            else if (*r == '\\' && r[1] != 0)
            {
                // An escape, or a spliced line's end (which the decoding drops).
                escapes = true;
#if BUSTER_TAPE_WALL
                // GNU's \e, which -Wpedantic speaks of (#4648): the -Wall variant leaves, but in a system header's text.
                if ((r[1] | 0x20u) == 'e' && F->file_depth != 0 && (F->request->wall_families & BUSTER_C_TAPE_WALL_PEDANTIC) != 0 && F->files[F->file_depth - 1u].system == 0)
                {
                    front_bail(F, "GNU's \\e escape, which -Wpedantic speaks of");
                    ok = false;
                }
#endif
                r += r[1] == '\r' && r[2] == '\n' ? 3 : 2;
            }
            else
            {
                front_bail(F, "an unterminated literal");
                ok = false;
            }
        }
    }
    uint32_t kind = TAPE_INT;
    uint32_t data = 0;
    if (__builtin_expect(high != 0, 0) && ok && untaken == NULL && prefix == 0 && !front_utf8_valid(q + 1, close))
    {
        // A narrow or u8 literal's byte that isn't UTF-8: clang's -Winvalid-source-encoding, the full pipeline's error
        // (#4693). (A wide literal's characters are read as UTF-8 below, and one that isn't leaves there.)
        untaken = "a literal whose bytes aren't UTF-8 (-Winvalid-source-encoding)";
    }
    if (!ok || untaken != NULL)
    {
        // Nothing to decode.
    }
    else if (prefix != 0 && quote == '\'')
    {
        // L'x' is a wchar_t, an int; U'x' a char32_t, an unsigned int.
        const uint8_t* body = q + 1;
        bool unit = false;
        const int64_t value = body < close ? front_wide_character(&body, close, &unit) : -1;
        if (value < 0 || body != close)
        {
            untaken = "a character constant the front doesn't take";
        }
        else if (value == 0)
        {
            kind = TAPE_NUMBER;
            data = front_number_add(F, 0, prefix == 'L' ? TAPE_NUMBER_INT : TAPE_NUMBER_UINT, BUSTER_TAPE_NUMBER_NULL_CHAR);
            ok = !F->bailed;
        }
        else if (prefix == 'L' && (uint32_t)value <= 0x7fffffffu)
        {
            kind = TAPE_CHAR;
            data = (uint32_t)value;
        }
        else
        {
            kind = TAPE_NUMBER;
            data = front_number_add(F, prefix == 'L' ? (uint64_t)(int64_t)(int32_t)(uint32_t)value : (uint64_t)value, prefix == 'L' ? TAPE_NUMBER_INT : TAPE_NUMBER_UINT, BUSTER_TAPE_NUMBER_CHAR);
            ok = !F->bailed;
        }
    }
    else if (prefix != 0)
    {
        // A wide string: its code units, 4 bytes each (2 for u"...", UTF-16), in the target's order.
        const uint32_t width = prefix == 'u' ? 2u : 4u;
        const uint32_t span = (uint32_t)(close - (q + 1));
        kind = TAPE_STRING;
        data = front_string_add(F, NULL, (span + 1u) * 4u);
        ok = !F->bailed;
        if (ok)
        {
            uint8_t* const out = F->tape->string_bytes + F->tape->strings[data].offset;
            uint32_t length = 0;
            const uint8_t* body = q + 1;
            bool decoded = true;
            while (decoded && body < close)
            {
                if (*body == '\\' && (body[1] == '\n' || (body[1] == '\r' && body[2] == '\n')))
                {
                    body += body[1] == '\n' ? 2 : 3;
                }
                else
                {
                    bool unit = false;
                    string_flags |= (uint8_t)(*body == '\\' && front_escape_unevaluated_refused(body[1]));
                    const int64_t value = front_wide_character(&body, close, &unit);
                    decoded = value >= 0 && (width == 4u || value <= 0xffff || (!unit && value <= 0x10ffff));
                    if (decoded && width == 2u && value > 0xffff)
                    {
                        const uint16_t high = (uint16_t)(0xd800u + (((uint32_t)value - 0x10000u) >> 10));
                        const uint16_t low = (uint16_t)(0xdc00u + (((uint32_t)value - 0x10000u) & 0x3ffu));
                        memcpy(out + length, &high, 2);
                        memcpy(out + length + 2u, &low, 2);
                        length += 4;
                    }
                    else if (decoded)
                    {
                        const uint32_t unit_value = (uint32_t)value;
                        memcpy(out + length, &unit_value, width);
                        length += width;
                    }
                }
            }
            if (!decoded)
            {
                untaken = "a wide string the front doesn't take";
            }
            else
            {
                memset(out + length, 0, 4);
                F->tape->strings[data].length = length;
                F->tape->strings[data].prefix = prefix;
                F->tape->strings[data].flags = string_flags;
                F->tape->string_bytes_used = F->tape->strings[data].offset + length + 4u;
            }
        }
    }
    else if (quote == '\'')
    {
        const uint8_t* body = q + 1;
        int32_t value = -1;
        if (body < close)
        {
            if (*body == '\\')
            {
                body += 1;
                value = front_escape(&body, close);
            }
            else
            {
                value = *body;
                body += 1;
            }
        }
        if (value < 0 || body != close)
        {
            untaken = "a character constant the front doesn't take";
        }
        else
        {
            // Plain char is signed unless the request says otherwise.
            const int32_t as_char = F->request->unsigned_char ? value : (int32_t)(int8_t)value;
            if (as_char == 0)
            {
                kind = TAPE_NUMBER;
                data = front_number_add(F, 0, TAPE_NUMBER_INT, BUSTER_TAPE_NUMBER_NULL_CHAR);
                ok = !F->bailed;
            }
            else if (as_char > 0)
            {
                kind = TAPE_CHAR;
                data = (uint32_t)as_char;
            }
            else
            {
                kind = TAPE_NUMBER;
                data = front_number_add(F, (uint64_t)(int64_t)as_char, TAPE_NUMBER_INT, BUSTER_TAPE_NUMBER_CHAR);
                ok = !F->bailed;
            }
        }
    }
    else
    {
        const uint32_t span = (uint32_t)(close - (q + 1));
        kind = TAPE_STRING;
        data = front_string_add(F, escapes ? NULL : q + 1, span);
        ok = !F->bailed;
        // (A u8 literal is decoded too, for its flag.)
        if (ok && (escapes | (string_flags != 0)))
        {
            uint8_t* const out = F->tape->string_bytes + F->tape->strings[data].offset;
            uint32_t length = 0;
            const uint8_t* body = q + 1;
            bool decoded = true;
            while (decoded && body < close)
            {
                if (*body == '\\' && (body[1] == '\n' || (body[1] == '\r' && body[2] == '\n')))
                {
                    body += body[1] == '\n' ? 2 : 3;
                }
                else if (*body == '\\' && (body[1] == 'u' || body[1] == 'U'))
                {
                    // A universal character name: its UTF-8, never longer than its spelling.
                    bool unit = false;
                    const int64_t point = front_wide_character(&body, close, &unit);
                    decoded = point >= 0;
                    if (decoded && point < 0x80)
                    {
                        out[length] = (uint8_t)point;
                        length += 1;
                    }
                    else if (decoded && point < 0x800)
                    {
                        out[length] = (uint8_t)(0xc0 | (point >> 6));
                        out[length + 1u] = (uint8_t)(0x80 | (point & 0x3f));
                        length += 2;
                    }
                    else if (decoded && point < 0x10000)
                    {
                        out[length] = (uint8_t)(0xe0 | (point >> 12));
                        out[length + 1u] = (uint8_t)(0x80 | ((point >> 6) & 0x3f));
                        out[length + 2u] = (uint8_t)(0x80 | (point & 0x3f));
                        length += 3;
                    }
                    else if (decoded)
                    {
                        out[length] = (uint8_t)(0xf0 | (point >> 18));
                        out[length + 1u] = (uint8_t)(0x80 | ((point >> 12) & 0x3f));
                        out[length + 2u] = (uint8_t)(0x80 | ((point >> 6) & 0x3f));
                        out[length + 3u] = (uint8_t)(0x80 | (point & 0x3f));
                        length += 4;
                    }
                }
                else if (*body == '\\')
                {
                    body += 1;
                    string_flags |= front_escape_unevaluated_refused(*body);
                    const int32_t value = front_escape(&body, close);
                    decoded = value >= 0;
                    out[length] = (uint8_t)value;
                    length += 1;
                }
                else
                {
                    out[length] = *body;
                    body += 1;
                    length += 1;
                }
            }
            if (!decoded)
            {
                untaken = "an escape sequence the front doesn't take";
            }
            else
            {
                // The decoded bytes are fewer than the span reserved: the table keeps the shorter string.
                out[length] = 0;
                F->tape->strings[data].length = length;
                F->tape->strings[data].flags = string_flags;
                F->tape->string_bytes_used = F->tape->strings[data].offset + length + 1u;
            }
        }
    }
    if (ok && untaken != NULL)
    {
        if (line_mode)
        {
            kind = TAPE_FRONT_UNTAKEN;
            data = (uint32_t)(token_start - F->text);
        }
        else
        {
            front_bail(F, untaken);
            ok = false;
        }
    }
    if (ok)
    {
        // The sink has room past its budget for a block's tokens and this one (BUSTER_FRONT_SLACK).
        sink->kinds[sink->count] = (uint8_t)kind;
        sink->data[sink->count] = data;
        sink->records[sink->record_count] = (FrontRecord){ .starts = 1, .text = (uint32_t)(token_start - F->text), .first = sink->count };
        sink->record_count += 1;
        sink->count += 1;
        result = close + 1;
    }
    return result;
}

// Where the preprocessing number at `q` (a digit, or a '.' before one) ends.
static const uint8_t* front_number_end(const TapeFront* F, const uint8_t* q)
{
    const uint8_t* r = q;
    bool more = true;
    while (more)
    {
        const uint8_t c = *r;
        if ((F->classes[c] & BUSTER_FRONT_CODE_LETTER) != 0 || c == '.')
        {
            r += 1;
            if ((c == 'e' || c == 'E' || c == 'p' || c == 'P') && (*r == '+' || *r == '-'))
            {
                r += 1;
            }
        }
        else
        {
            more = false;
        }
    }
    return r;
}

// The floating constant of `length` bytes at `q`: its record's index, or UINT32_MAX for one clang refuses or warns
// of. Out of line: its copy and its conversion are a frame that no integer needs, and front_number is every number's.
//
// A long double's own value is not made here. Every unit's predefined macros spell the type's limits (__LDBL_MAX__,
// __LDBL_MIN__, __LDBL_DENORM_MIN__, __LDBL_NORM_MAX__), strtold takes 90 to 190 K instructions for each of them,
// and next to no unit uses one: the record keeps the constant's spelling, as a string of the tape's, and whoever
// compiles the constant converts it and judges its range (tape_cc_f80_literal).
static __attribute__((noinline)) uint32_t front_number_floating(TapeFront* F, const uint8_t* q, uint32_t length, bool hex)
{
    char copy[208];
    uint32_t digits = length;
    uint32_t type = TAPE_NUMBER_DOUBLE;
    const uint8_t last = q[length - 1u];
    if (length > 3 && (q[length - 3u] == 'f' || q[length - 3u] == 'F') && q[length - 2u] == '1' && last == '6' && !hex)
    {
        type = TAPE_NUMBER_FLOAT16;
        digits -= 3;
    }
    else if (last == 'f' || last == 'F')
    {
        type = TAPE_NUMBER_FLOAT;
        digits -= 1;
    }
    else if (last == 'l' || last == 'L')
    {
        type = TAPE_NUMBER_LDOUBLE;
        digits -= 1;
    }
    else if (last == 'q' || last == 'Q')
    {
        // GNU's __float128 (#4801): c_check_control_input.c's limits, 0x1p-16494Q and 0x1.ff...p16383Q.
        type = TAPE_NUMBER_FLOAT128;
        digits -= 1;
    }
    memcpy(copy, q, digits);
    copy[digits] = 0;
    char* parsed = copy;
    uint64_t bits = 0;
    errno = 0;
    if (type == TAPE_NUMBER_FLOAT)
    {
        const float value = strtof(copy, &parsed);
        uint32_t narrow;
        memcpy(&narrow, &value, 4);
        bits = narrow;
    }
    else
    {
        const double value = strtod(copy, &parsed);
        memcpy(&bits, &value, 8);
    }
    // A hexadecimal constant needs its exponent; a magnitude that rounds to zero or infinity is clang's warning (a
    // subnormal value is quiet).
    const bool ranged = errno == 0 || (bits << 1) != 0;
    const bool infinite = type == TAPE_NUMBER_FLOAT ? (bits & 0x7fffffffu) == 0x7f800000u : (bits & UINT64_C(0x7fffffffffffffff)) == UINT64_C(0x7ff0000000000000);
    // (A long double's range and a __float128's aren't a double's: their consumer judges them.)
    bool ok = digits != 0 && parsed == copy + digits && ((ranged && !infinite) || BUSTER_TAPE_NUMBER_SPELLED(type));
    if (ok && hex)
    {
        bool exponent = false;
        for (uint32_t i = 0; i < digits; i += 1)
        {
            exponent = exponent || copy[i] == 'p' || copy[i] == 'P';
        }
        ok = exponent;
    }
    uint32_t data = UINT32_MAX;
    if (ok && BUSTER_TAPE_NUMBER_SPELLED(type))
    {
        data = front_number_add(F, bits, type, front_string_add(F, (const uint8_t*)copy, digits));
    }
    else if (ok)
    {
        data = front_number_add(F, bits, type, (uint32_t)(q - F->text));
    }
    return data;
}

// The number at `q`, typed as C17 6.4.4 types it: its kind and word, and where it ends. One that clang refuses or
// warns of, or with a suffix the front doesn't model, is TAPE_FRONT_UNTAKEN.
static __attribute__((noinline)) const uint8_t* front_number(TapeFront* F, const uint8_t* q, uint8_t* out_kind, uint32_t* out_data)
{
    const uint8_t* const end = front_number_end(F, q);
    const uint32_t length = (uint32_t)(end - q);
    const bool hex = length > 1 && q[0] == '0' && (q[1] == 'x' || q[1] == 'X');
    const bool binary = length > 1 && q[0] == '0' && (q[1] == 'b' || q[1] == 'B');
    bool floating = false;
    for (uint32_t i = 0; i < length; i += 1)
    {
        const uint8_t c = q[i];
        floating = floating || c == '.' || (hex ? (c == 'p' || c == 'P') : (!binary && (c == 'e' || c == 'E')));
    }
    bool ok = length < 200u;
    uint32_t kind = TAPE_NUMBER;
    uint32_t data = 0;
    if (ok && floating)
    {
        data = front_number_floating(F, q, length, hex);
        ok = data != UINT32_MAX;
    }
    else if (ok)
    {
        const uint32_t base = hex ? 16u : binary ? 2u : q[0] == '0' ? 8u : 10u;
        uint32_t i = hex || binary ? 2u : 0u;
        uint64_t value = 0;
        uint32_t digits = 0;
        bool more = true;
        while (ok && more && i < length)
        {
            const uint8_t c = q[i];
            const uint32_t d = front_is_digit(c) ? (uint32_t)(c - '0') : (uint8_t)((c | 0x20u) - 'a') < 6u ? (uint32_t)((c | 0x20u) - 'a') + 10u : 99u;
            if (d < base)
            {
                ok = value <= (UINT64_MAX - d) / base;
                value = value * base + d;
                digits += 1;
                i += 1;
            }
            else
            {
                // An 8 or 9 in an octal constant is an error, not a suffix.
                ok = !(base == 8u && d < 10u);
                more = false;
            }
        }
        ok = ok && digits != 0;
        bool is_unsigned = false;
        uint32_t longs = 0;
        while (ok && i < length)
        {
            const uint8_t c = q[i];
            if ((c == 'u' || c == 'U') && !is_unsigned)
            {
                is_unsigned = true;
                i += 1;
            }
            else if ((c == 'l' || c == 'L') && longs == 0)
            {
                longs = i + 1u < length && q[i + 1u] == c ? 2u : 1u;
                i += longs;
            }
            else
            {
                ok = false;
            }
        }
        uint32_t type = TAPE_NUMBER_INT;
        if (ok)
        {
            const bool decimal = base == 10u;
            const bool fits_int = value <= 0x7fffffffu;
            const bool fits_uint = value <= 0xffffffffu;
            const bool fits_long = value <= UINT64_C(0x7fffffffffffffff);
            if (longs == 0 && !is_unsigned)
            {
                type = fits_int ? TAPE_NUMBER_INT : !decimal && fits_uint ? TAPE_NUMBER_UINT : fits_long ? TAPE_NUMBER_LONG : TAPE_NUMBER_ULONG;
                ok = !decimal || fits_long;
            }
            else if (longs == 0)
            {
                type = fits_uint ? TAPE_NUMBER_UINT : TAPE_NUMBER_ULONG;
            }
            else if (!is_unsigned)
            {
                type = fits_long ? (longs == 1 ? TAPE_NUMBER_LONG : TAPE_NUMBER_LLONG) : (longs == 1 ? TAPE_NUMBER_ULONG : TAPE_NUMBER_ULLONG);
                ok = !decimal || fits_long;
            }
            else
            {
                type = longs == 1 ? TAPE_NUMBER_ULONG : TAPE_NUMBER_ULLONG;
            }
        }
        // A hexadecimal, octal or binary constant is a bit pattern (BUSTER_TAPE_NUMBER_BIT_PATTERN): an int of one at a
        // narrower type's edge is a TAPE_INT_PATTERN, a long's or a long long's number says so. Only a signed one's mark
        // is read, and an unsigned one keeps its spelling's offset, which a directive's evaluation reads
        // (front_evaluate_unsigned). (A 0 is none: `p = 0L` is a null pointer constant, which no mark may make one an
        // operation made.)
        const bool pattern = base != 10u && value != 0 && (type == TAPE_NUMBER_INT || type == TAPE_NUMBER_LONG || type == TAPE_NUMBER_LLONG);
        if (ok && type == TAPE_NUMBER_INT)
        {
            kind = pattern && BUSTER_TAPE_BIT_PATTERN_EDGE(value) ? TAPE_INT_PATTERN : TAPE_INT;
            data = (uint32_t)value;
        }
        else if (ok)
        {
            data = front_number_add(F, value, type, pattern ? BUSTER_TAPE_NUMBER_BIT_PATTERN : (uint32_t)(q - F->text));
        }
    }
    *out_kind = ok ? (uint8_t)kind : TAPE_FRONT_UNTAKEN;
    *out_data = ok ? data : (uint32_t)(q - F->text);
    return end;
}

// ---------------------------------------------------------------------------------------------------------------------
// Identifiers.

static __attribute__((noinline, cold)) void front_predef_activate(TapeFront* F, uint32_t id, const uint8_t* text, uint32_t length);
static __attribute__((noinline, cold)) const TapeSlot* front_predef_find_or_activate(TapeFront* F, const uint8_t* text, uint32_t length);

static inline __attribute__((always_inline)) void front_predef_bloom_set(TapeFront* F, const uint8_t* text, uint32_t length)
{
    const uint32_t b0 = ((uint32_t)text[1] * 257u + (uint32_t)text[length - 1u] * 31u + length * 13u) & 4095u;
    const uint32_t b1 = ((uint32_t)text[length >> 1] * 131u + (uint32_t)text[length - 1u] * 73u + length * 41u) & 4095u;
    F->predef_bloom[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
    F->predef_bloom[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
}

static inline __attribute__((always_inline)) bool front_predef_may_exist(const TapeFront* F, const uint8_t* text, uint32_t length)
{
    bool may = false;
    if (__builtin_expect(text[0] == '_' && length >= 2u, 0))
    {
        const uint32_t b0 = ((uint32_t)text[1] * 257u + (uint32_t)text[length - 1u] * 31u + length * 13u) & 4095u;
        const uint32_t b1 = ((uint32_t)text[length >> 1] * 131u + (uint32_t)text[length - 1u] * 73u + length * 41u) & 4095u;
        may = (((F->predef_bloom[b0 >> 6] >> (b0 & 63u)) & (F->predef_bloom[b1 >> 6] >> (b1 & 63u))) & 1u) != 0;
    }
    return may;
}

static inline __attribute__((always_inline)) TapeSlot* front_intern_slot(TapeFront* F, const uint8_t* text, uint32_t length)
{
    TapeIdents* const idents = &F->tape->idents;
    const uint32_t prev = idents->count;
    TapeSlot* slot = tape_intern_slot(idents, text, length);
    if (__builtin_expect(slot != NULL && slot->id > prev && F->predef_active != 0 && length >= 2u && text[0] == '_' && front_predef_may_exist(F, text, length), 0))
    {
        const uint32_t id = slot->id;
        front_predef_activate(F, id, text, length);
        slot = idents->slots + idents->slot_of[id];
    }
    return slot;
}

#if BUSTER_TAPE_CACHE
static __attribute__((noinline, cold)) void front_snap_watch_mark(TapeFront* F, uint32_t id)
{
    for (uint32_t i = 0; i < F->snap_watch_count; i += 1u)
    {
        if (F->snap_watch_ids[i] == id)
        {
            F->snap_watch_hit_mask |= UINT32_C(1) << i;
        }
    }
}
#endif

// Read-only identifier lookup for #ifdef, non-guard #ifndef, #if, defined(X), and #undef: never inserts undefined
// non-predefine feature-test macros into TapeIdents (avoids table bloat and growth across headers, #3743).
static inline __attribute__((always_inline)) const TapeSlot* front_find_slot(TapeFront* F, const uint8_t* text, uint32_t length)
{
    const TapeSlot* slot = tape_ident_find_slot(&F->tape->idents, text, length);
    if (__builtin_expect(slot == NULL && F->predef_active != 0 && length >= 2u && text[0] == '_' && front_predef_may_exist(F, text, length), 0))
    {
        slot = front_predef_find_or_activate(F, text, length);
    }
#if BUSTER_TAPE_CACHE
    if (__builtin_expect(F->snap_capturing, 0))
    {
        if (slot == NULL)
        {
            tape_cache_bloom_set(F->snap_missing_bloom, text, length);
        }
        else if ((slot->flags & BUSTER_FRONT_SLOT_WATCH) != 0)
        {
            front_snap_watch_mark(F, slot->id);
        }
    }
#endif
    return slot;
}

static inline __attribute__((always_inline)) uint32_t front_intern_id(TapeFront* F, const uint8_t* text, uint32_t length)
{
    const TapeSlot* const slot = front_intern_slot(F, text, length);
    return slot != NULL ? slot->id : 0;
}

static inline __attribute__((always_inline)) uint32_t front_intern(TapeFront* F, const char* text, uint32_t length)
{
    uint32_t id = 0;
    if (length <= BUSTER_TAPE_IDENT_LENGTH_MAX)
    {
        const TapeSlot* const slot = front_intern_slot(F, (const uint8_t*)text, length);
        id = slot != NULL ? slot->id : 0;
    }
    return id;
}

static inline __attribute__((always_inline)) bool front_ident_rest_same(const uint8_t* q, uint32_t length, const uint8_t* bytes)
{
    const uint32_t rest = length - 16u;
    bool same;
    if (__builtin_expect(rest <= 32u, 1))
    {
        const __m256i m = _mm256_loadu_si256((const __m256i*)(tape_mask64 + 32u - rest));
        const __m256i diff = _mm256_and_si256(_mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(q + 16u)), _mm256_loadu_si256((const __m256i*)(bytes + 16u))), m);
        same = _mm256_testz_si256(diff, diff) != 0;
    }
    else
    {
        same = memcmp(q + 16u, bytes + 16u, rest) == 0;
    }
    return same;
}

// Slow path of front_lex_names_*: probes beyond the first pair or inserts a new identifier, activating any matching
// lazy predefined macro on first sight (#3743).
static __attribute__((noinline)) const TapeSlot* front_ident_slow(TapeFront* F, const uint8_t* q, uint32_t length)
{
    TapeIdents* const idents = &F->tape->idents;
    const uint32_t prev = idents->count;
    const TapeSlot* slot = tape_intern_slot(idents, q, length);
    if (slot == NULL)
    {
        front_bail(F, "the identifier table is full");
    }
    else if (__builtin_expect(slot->id > prev && F->predef_active != 0 && length >= 2u && q[0] == '_' && front_predef_may_exist(F, q, length), 0))
    {
        const uint32_t id = slot->id;
        front_predef_activate(F, id, q, length);
        slot = idents->slots + idents->slot_of[id];
    }
    return slot;
}

// The punctuators of a block whose pairs overlap (`+++`, `i++==0`): each token is the longest that starts where the
// last one ended. `kinds` holds the block's codes on entry and its tokens' kinds on return; the result is the bits a
// token covers past its first byte.
static __attribute__((noinline)) uint64_t front_punctuators_slow(const uint8_t* p, uint64_t punct, uint8_t* kinds, bool line_mode, uint32_t* over)
{
    uint64_t covered = 0;
    *over = 0;
    uint64_t left = punct;
    while (left != 0)
    {
        const uint32_t at = (uint32_t)_tzcnt_u64(left);
        const uint8_t a = p[at];
        const uint8_t b = p[at + 1u];
        const uint8_t c = p[at + 2u];
        uint32_t length = 1;
        uint8_t kind = kinds[at];
        if (a == '.' && b == '.' && c == '.')
        {
            kind = TAPE_ELLIPSIS;
            length = 3;
        }
        else if ((a == '<' || a == '>') && b == a && c == '=')
        {
            kind = a == '<' ? TAPE_SHL_ASSIGN : TAPE_SHR_ASSIGN;
            length = 3;
        }
        else if (a == '-' && b == '>')
        {
            kind = TAPE_ARROW;
            length = 2;
        }
        else if (b == a && (a == '+' || a == '-' || a == '<' || a == '>' || a == '&' || a == '|'))
        {
            kind = a == '+' ? TAPE_INC : a == '-' ? TAPE_DEC : a == '<' ? TAPE_SHL : a == '>' ? TAPE_SHR : a == '&' ? TAPE_AMPAMP : TAPE_PIPEPIPE;
            length = 2;
        }
        else if (line_mode && a == '#' && b == '#')
        {
            kind = BUSTER_FRONT_CODE_PASTE;
            length = 2;
        }
        else if (b == '=')
        {
            const uint8_t with = a == '*' ? TAPE_STAR_ASSIGN : a == '/' ? TAPE_SLASH_ASSIGN : a == '%' ? TAPE_PERCENT_ASSIGN : a == '+' ? TAPE_PLUS_ASSIGN :
                                 a == '-' ? TAPE_MINUS_ASSIGN : a == '&' ? TAPE_AMP_ASSIGN : a == '^' ? TAPE_CARET_ASSIGN : a == '|' ? TAPE_PIPE_ASSIGN :
                                 a == '<' ? TAPE_LE : a == '>' ? TAPE_GE : a == '=' ? TAPE_EQ : a == '!' ? TAPE_NE : 0;
            if (with != 0)
            {
                kind = with;
                length = 2;
            }
        }
        kinds[at] = kind;
        if (length > 1)
        {
            covered |= (length == 3 ? UINT64_C(6) : UINT64_C(2)) << at;
        }
        if (at + length > 64u)
        {
            *over = at + length - 64u;
        }
        // The bytes the token covers aren't starts; a start past the block's last byte is the next block's.
        left &= at + length < 64u ? ~UINT64_C(0) << (at + length) : 0;
    }
    return covered;
}

// Whether the bytes on the two sides of a spliced line's end could be one token's (the front leaves such a unit: its
// blocks read the text as it lies). White space on a side, or two bytes that start no token together, are fine.
static bool front_splice_joins(const TapeFront* F, uint8_t before, uint8_t after)
{
    const bool word_before = (F->classes[before] & BUSTER_FRONT_CODE_LETTER) != 0;
    const bool word_after = (F->classes[after] & BUSTER_FRONT_CODE_LETTER) != 0;
    bool joins = false;
    if (word_before)
    {
        joins = word_after || after == '.' || after == '"' || after == '\'' || after == '+' || after == '-';
    }
    else if (before == '.')
    {
        joins = word_after || after == '.';
    }
    else if (after == '=')
    {
        joins = before == '*' || before == '/' || before == '%' || before == '+' || before == '-' || before == '&' || before == '^' || before == '|' || before == '<' || before == '>' || before == '=' || before == '!';
    }
    else if (before == after)
    {
        joins = before == '+' || before == '-' || before == '<' || before == '>' || before == '&' || before == '|' || before == '#' || before == '/';
    }
    else
    {
        joins = (before == '-' && after == '>') || (before == '/' && after == '*') || before == '\\';
    }
    return joins;
}

// Whether one of the bytes `candidates` marks (each a ':' or a '%') is in a digraph: <: :> <% %> %:.
static __attribute__((noinline)) bool front_digraph(const uint8_t* p, uint64_t candidates)
{
    bool found = false;
    while (candidates != 0 && !found)
    {
        const uint32_t at = (uint32_t)_tzcnt_u64(candidates);
        const uint8_t* const q = p + at;
        const uint8_t c = q[0];
        found = q[-1] == '<' || (c == ':' && q[1] == '>') || (c == '%' && (q[1] == '>' || q[1] == ':'));
        candidates = _blsr_u64(candidates);
    }
    return found;
}

// Eight or fewer decimal digits at the low bytes of `word`: whether they are all digits, and their value.
static inline bool front_decimal(uint64_t word, uint32_t length, uint32_t* value)
{
    const uint32_t shift = (8u - length) * 8u;
    const uint64_t digits = (word << shift) ^ (UINT64_C(0x3030303030303030) << shift);
    const bool all = (((digits + UINT64_C(0x0606060606060606)) | digits) & UINT64_C(0xf0f0f0f0f0f0f0f0)) == 0;
    uint64_t v = digits;
    v = (v * 2561u) >> 8;
    v = ((v & UINT64_C(0x00ff00ff00ff00ff)) * 6553601u) >> 16;
    v = ((v & UINT64_C(0x0000ffff0000ffff)) * UINT64_C(42949672960001)) >> 32;
    *value = (uint32_t)v;
    return all;
}

// One to eight bytes after 0x in a complete preprocessing number. Only an unsuffixed int fits directly on the tape.
static inline bool front_hex_int(const uint8_t* text, uint32_t length, uint32_t* value)
{
    const __m128i bytes = _mm_loadu_si64(text);
    const __m128i decimal = _mm_sub_epi8(bytes, _mm_set1_epi8('0'));
    const __m128i letter = _mm_sub_epi8(_mm_or_si128(bytes, _mm_set1_epi8(0x20)), _mm_set1_epi8('a'));
    const __mmask16 letters = _mm_cmple_epu8_mask(letter, _mm_set1_epi8(5));
    const __mmask16 valid = letters | _mm_cmple_epu8_mask(decimal, _mm_set1_epi8(9));
    const __m128i nibbles = _mm_mask_add_epi8(decimal, letters, letter, _mm_set1_epi8(10));
    // Put the first digit at the high end, pack four bits per byte, then drop the bytes beyond this token.
    const uint64_t ordered = __builtin_bswap64((uint64_t)_mm_cvtsi128_si64(nibbles));
    *value = (uint32_t)_pext_u64(ordered, UINT64_C(0x0f0f0f0f0f0f0f0f)) >> ((8u - length) * 4u);
    return _bzhi_u32((uint32_t)~valid, length) == 0 && *value <= INT32_MAX;
}

// The block lexer already has the number's extent. A small hexadecimal int needs no further scan.
static __attribute__((noinline)) uint8_t front_lex_number(TapeFront* F, const uint8_t* q, uint32_t length, uint32_t* data)
{
    uint8_t kind = TAPE_INT;
    if (length >= 3u && length <= 10u && q[0] == '0' && (q[1] | 0x20u) == 'x' && front_hex_int(q + 2, length - 2u, data))
    {
        // (A bit pattern at a narrower type's edge: front_number's kind for it.)
        kind = BUSTER_TAPE_BIT_PATTERN_EDGE(*data) ? TAPE_INT_PATTERN : TAPE_INT;
    }
    else if (front_number(F, q, &kind, data) != q + length)
    {
        kind = TAPE_FRONT_UNTAKEN;
        *data = (uint32_t)(q - F->text);
    }
    return kind;
}

// The numbers a call of the lexer made, eight at a time: one gather reads each one's first eight bytes, and its value is
// made in its lane, as front_decimal makes a decimal int's (eight digits or fewer, no leading zero) and front_hex_int
// a hexadecimal one's (0x or 0X and one to six digits: its eight bytes hold them). Any other number (a suffix, a
// floating constant, an octal int, a longer one) is front_lex_number's, as before. raddbg_main.c's embedded files are
// 1.3 M ints like 0x0b, and each was some 70 instructions: the decimal test, then a call (#3743).
static __attribute__((noinline)) uint8_t front_lex_numbers(TapeFront* F, uint8_t* kinds, uint32_t* data, uint32_t number_tokens)
{
    uint8_t kinds_or = 0;
    const uint8_t* const text = F->text;
    const uint32_t* const numbers = F->number_places;
    const uint32_t* const tokens = F->number_tokens;
    // Each byte's place in its lane, and the shuffle that puts a lane's low byte in each of its bytes.
    const __m512i byte_places = _mm512_set1_epi64(0x0706050403020100);
    const __m512i low_bytes = _mm512_set_epi64(0x0808080808080808, 0, 0x0808080808080808, 0, 0x0808080808080808, 0, 0x0808080808080808, 0);
    for (uint32_t k = 0; k < number_tokens && !F->bailed; k += 8u)
    {
        const uint32_t n = number_tokens - k < 8u ? number_tokens - k : 8u;
        const __mmask8 lanes = (__mmask8)_bzhi_u32(0xffu, n);
        // (A place pair is a start and an end: one qword a number.)
        const __m512i places = _mm512_maskz_loadu_epi64(lanes, numbers + 2u * k);
        const __m512i starts = _mm512_and_si512(places, _mm512_set1_epi64(0xffffffff));
        const __m512i lengths = _mm512_sub_epi64(_mm512_srli_epi64(places, 32), starts);
        // Parallel 64-bit loads into a ZMM register avoid Zen 5's microcoded vpgatherqq (~30 ucode ops -> 0, #4592).
        uint64_t w0 = 0;
        uint64_t w1 = 0;
        uint64_t w2 = 0;
        uint64_t w3 = 0;
        uint64_t w4 = 0;
        uint64_t w5 = 0;
        uint64_t w6 = 0;
        uint64_t w7 = 0;
        if (__builtin_expect(n == 8u, 1))
        {
            memcpy(&w0, text + numbers[2u * k + 0u], 8);
            memcpy(&w1, text + numbers[2u * k + 2u], 8);
            memcpy(&w2, text + numbers[2u * k + 4u], 8);
            memcpy(&w3, text + numbers[2u * k + 6u], 8);
            memcpy(&w4, text + numbers[2u * k + 8u], 8);
            memcpy(&w5, text + numbers[2u * k + 10u], 8);
            memcpy(&w6, text + numbers[2u * k + 12u], 8);
            memcpy(&w7, text + numbers[2u * k + 14u], 8);
        }
        else
        {
            uint64_t tmp[8] = { 0 };
            for (uint32_t j = 0; j < n; j += 1u)
            {
                memcpy(tmp + j, text + numbers[2u * (k + j)], 8);
            }
            w0 = tmp[0];
            w1 = tmp[1];
            w2 = tmp[2];
            w3 = tmp[3];
            w4 = tmp[4];
            w5 = tmp[5];
            w6 = tmp[6];
            w7 = tmp[7];
        }
        const __m512i words = _mm512_setr_epi64((long long)w0, (long long)w1, (long long)w2, (long long)w3, (long long)w4, (long long)w5, (long long)w6, (long long)w7);
        const __m512i length_bytes = _mm512_shuffle_epi8(lengths, low_bytes);
        // A decimal int: its bytes all digits, at most eight of them, the first no 0 unless it is the only one.
        const __mmask64 inside = _mm512_cmplt_epu8_mask(byte_places, length_bytes);
        const __m512i digits = _mm512_sub_epi8(words, _mm512_set1_epi8('0'));
        const __mmask64 decimal_bytes = _mm512_cmplt_epu8_mask(digits, _mm512_set1_epi8(10));
        const __mmask8 all_decimal = _mm512_testn_epi64_mask(_mm512_movm_epi8(inside & ~decimal_bytes), _mm512_movm_epi8(inside & ~decimal_bytes));
        const __mmask8 short_enough = _mm512_cmple_epu64_mask(lengths, _mm512_set1_epi64(8));
        const __mmask8 leading_zero = _mm512_cmpeq_epi64_mask(_mm512_and_si512(words, _mm512_set1_epi64(0xff)), _mm512_set1_epi64('0')) & _mm512_cmpneq_epi64_mask(lengths, _mm512_set1_epi64(1));
        const __mmask8 decimal = lanes & short_enough & all_decimal & (__mmask8)~leading_zero;
        // Its value: the digits at the lane's top, then front_decimal's multiplications.
        __m512i value = _mm512_sllv_epi64(_mm512_maskz_mov_epi8(inside, digits), _mm512_slli_epi64(_mm512_sub_epi64(_mm512_set1_epi64(8), lengths), 3));
        value = _mm512_srli_epi64(_mm512_mullo_epi64(value, _mm512_set1_epi64(2561)), 8);
        value = _mm512_srli_epi64(_mm512_mullo_epi64(_mm512_and_si512(value, _mm512_set1_epi64(0x00ff00ff00ff00ff)), _mm512_set1_epi64(6553601)), 16);
        value = _mm512_srli_epi64(_mm512_mullo_epi64(_mm512_and_si512(value, _mm512_set1_epi64(0x0000ffff0000ffff)), _mm512_set1_epi64(42949672960001)), 32);
        // A hexadecimal int: 0x or 0X, then one to six digits.
        const __m512i tail = _mm512_srli_epi64(words, 16);
        const __m512i tail_digits = _mm512_sub_epi8(tail, _mm512_set1_epi8('0'));
        const __m512i tail_letters = _mm512_sub_epi8(_mm512_or_si512(tail, _mm512_set1_epi8(0x20)), _mm512_set1_epi8('a'));
        const __mmask64 letters = _mm512_cmplt_epu8_mask(tail_letters, _mm512_set1_epi8(6));
        const __mmask64 hexadecimal_bytes = letters | _mm512_cmplt_epu8_mask(tail_digits, _mm512_set1_epi8(10));
        const __mmask64 hex_inside = _mm512_cmplt_epu8_mask(byte_places, _mm512_sub_epi8(length_bytes, _mm512_set1_epi8(2)));
        const __mmask8 all_hexadecimal = _mm512_testn_epi64_mask(_mm512_movm_epi8(hex_inside & ~hexadecimal_bytes), _mm512_movm_epi8(hex_inside & ~hexadecimal_bytes));
        const __mmask8 prefixed = _mm512_cmpeq_epi64_mask(_mm512_and_si512(words, _mm512_set1_epi64(0xdfff)), _mm512_set1_epi64(0x5830));
        const __mmask8 hex_length = _mm512_cmple_epu64_mask(_mm512_sub_epi64(lengths, _mm512_set1_epi64(3)), _mm512_set1_epi64(5));
        const __mmask8 hexadecimal = lanes & prefixed & hex_length & all_hexadecimal;
        // Its value: the nibbles at the lane's top, two to a byte, two bytes to a word, two words to the int.
        __m512i hex = _mm512_mask_add_epi8(tail_digits, letters, tail_letters, _mm512_set1_epi8(10));
        hex = _mm512_sllv_epi64(_mm512_maskz_mov_epi8(hex_inside, hex), _mm512_slli_epi64(_mm512_sub_epi64(_mm512_set1_epi64(10), lengths), 3));
        hex = _mm512_maddubs_epi16(hex, _mm512_set1_epi16(0x0110));
        hex = _mm512_madd_epi16(hex, _mm512_set1_epi32(0x00010100));
        hex = _mm512_add_epi64(_mm512_slli_epi64(_mm512_and_si512(hex, _mm512_set1_epi64(0xffffffff)), 16), _mm512_srli_epi64(hex, 32));
        // One at a narrower type's edge, 0x80 to 0xff or 0x8000 to 0xffff, is a bit pattern's TAPE_INT_PATTERN
        // (BUSTER_TAPE_BIT_PATTERN_EDGE).
        const __m512i hex_value = _mm512_and_si512(hex, _mm512_set1_epi64(0xffffffff));
        const __mmask8 hex_edge = hexadecimal & (_mm512_cmpeq_epi64_mask(_mm512_srli_epi64(hex_value, 7), _mm512_set1_epi64(1)) |
                                                 _mm512_cmpeq_epi64_mask(_mm512_srli_epi64(hex_value, 15), _mm512_set1_epi64(1)));
        const __mmask8 taken = decimal | hexadecimal;
        uint32_t values[8];
        _mm256_storeu_si256((__m256i*)values, _mm512_cvtepi64_epi32(_mm512_mask_blend_epi64(hexadecimal, value, hex)));
        for (uint32_t j = 0; j < n; j += 1)
        {
            const uint32_t index = tokens[k + j];
            if (((taken >> j) & 1u) != 0)
            {
                kinds[index] = ((hex_edge >> j) & 1u) != 0 ? TAPE_INT_PATTERN : TAPE_INT;
                data[index] = values[j];
            }
            else if (!F->bailed)
            {
                const uint32_t place = numbers[2u * (k + j)];
                const uint8_t nk = front_lex_number(F, text + place, numbers[2u * (k + j) + 1u] - place, data + index);
                kinds[index] = nk;
                kinds_or |= nk;
            }
        }
    }
    return kinds_or;
}

// ---------------------------------------------------------------------------------------------------------------------
// The block lexer. It takes the text 64 bytes at a time, each block where the last one ended, so one block's
// classification doesn't wait for another's. One table lookup classifies a block's bytes. Block comments are a mask:
// the bits where one opens and where one closes, a prefix XOR of them (one carry-less multiply) and the state the last
// block left give the bytes inside comments, which count as white space; where the bits don't alternate as plain
// comments' do, the block is taken the slow way, a comment an event. Every other byte that needs more than mask
// arithmetic (a quote, a line comment, a `#`, a backslash, the text's end, a number with a point or an exponent's
// sign) is an event: the block's tokens before it are taken, then the event by scalar code, and the next block starts
// after it. A token that crosses into the next block is carried there as a bit: a word's rest, the second byte of a
// punctuator, a comment's inside.
//
// A block's tokens come out of masks: where words start and end, which punctuators pair up; each token start's kind
// is compressed into the sink, and the words' starts and ends into two lists of places, names' and numbers'. When the
// call stops, the names are interned in one loop over their list, lookups that don't wait for each other and a loop
// that the branch predictor sees end once a segment, not once a block; the numbers are converted in another.
//
// `line_mode` lexes a directive's line: it stops at the line's newline, `#` and `##` are tokens, and an identifier's
// token is its own name whatever macro it names (TAPE_IDENT or its keyword, and its id).

static const uint8_t front_iota[64] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
};

// The mask of the bytes inside block comments, from where comments open (`ups`), where they stop (`downs`) and
// whether one is open at the block's start (`inside`, 0 or 1): a subtraction. Between an up and the down after it
// the difference has ones, as a prefix XOR of the two would, and a borrow runs past the block's end from a comment
// that stays open; an up and a down at one place cancel. Where the two don't alternate (a `/*` inside a comment, a
// `*/` outside one) the mask is right below the first such place and that place is found from it as it is from a
// prefix XOR's, which is all its users rely on (400,000 random blocks agree, tape-path-3743's record). A prefix
// XOR by a carry-less multiply is not in host_isa.h's set, and by shifts it is twelve operations in a row.
static inline uint64_t front_comment_mask(uint64_t ups, uint64_t downs, uint64_t inside)
{
    return downs - ups - inside;
}

// The places of `mask`'s bits (`base` is the block's place) appended to a list of places: its new count. The list has
// room for 64 entries past its count.
static inline __attribute__((always_inline)) uint32_t front_places_append(uint32_t* places, uint32_t count, uint64_t mask, uint32_t base)
{
    const __m512i packed = _mm512_maskz_compress_epi8((__mmask64)mask, _mm512_loadu_si512(front_iota));
    const __m512i bases = _mm512_set1_epi32((int)base);
    const uint32_t n = (uint32_t)_mm_popcnt_u64(mask);
    _mm512_storeu_si512(places + count, _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_castsi512_si128(packed)), bases));
    if (__builtin_expect(n > 16u, 0))
    {
        _mm512_storeu_si512(places + count + 16u, _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(packed, 1)), bases));
        _mm512_storeu_si512(places + count + 32u, _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(packed, 2)), bases));
        _mm512_storeu_si512(places + count + 48u, _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(packed, 3)), bases));
    }
    return count + n;
}

// front_places_append's form for a plain block (front_lex_plain): takes hoisted `bases` and `iota` vectors to
// eliminate repeated vpbroadcastd, emitting one 64-byte store for <=16 places (the vast majority) and spilling upper
// chunks only when n > 16.
static inline __attribute__((always_inline)) uint32_t front_places_append32(uint32_t* places, uint64_t mask, __m512i bases, __m512i iota)
{
    const __m512i packed = _mm512_maskz_compress_epi8((__mmask64)mask, iota);
    const uint32_t n = (uint32_t)_mm_popcnt_u64(mask);
    _mm512_storeu_si512(places, _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_castsi512_si128(packed)), bases));
    if (__builtin_expect(n > 16u, 0))
    {
        _mm512_storeu_si512(places + 16u, _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(packed, 1)), bases));
        if (n > 32u)
        {
            _mm512_storeu_si512(places + 32u, _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(packed, 2)), bases));
            _mm512_storeu_si512(places + 48u, _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(packed, 3)), bases));
        }
    }
    return n;
}

// The points in a row right before the one at `q`: every three of them from the first are an ellipsis.
static uint32_t front_dots_before(const FrontCursor* cursor, const uint8_t* q)
{
    uint32_t dots = 0;
    while (q - dots > cursor->start && q[-(ptrdiff_t)dots - 1] == '.')
    {
        dots += 1;
    }
    return dots;
}

// What one block leaves for the next (all zero where a block ends at a token's edge outside every comment).
typedef struct FrontCarry FrontCarry;
struct FrontCarry
{
    uint64_t in_comment;   // all ones: a block comment is open at the block's start
    uint64_t comment_off;  // bits 0 and 1: where a comment whose `*/` reached the last block's end stops
    uint64_t comment_edge; // bit 0: the block's first byte is the `*` of the `/*` that opened the comment
    uint64_t line_comment; // bit 0: a line comment is open at the block's start (its line's newline ends it)
    uint64_t word;         // bit 0: the last block ended inside a word,
    uint64_t number;       // ...a number,
    uint64_t letter;       // and its last byte was a letter
    uint32_t cover;        // bytes of the block that the last block's last token covers
    uint64_t fresh;        // bit 0: only white space and comments lie between a line's start and the block
};

// The lists a lexer's words go to, with room for `tokens` new tokens' words.
static bool front_words_reserve(TapeFront* F, uint32_t tokens)
{
    bool ok = true;
    if ((uint64_t)tokens > F->word_capacity)
    {
        const uint64_t capacity = (uint64_t)tokens + tokens / 2u;
        F->name_places = (uint32_t*)front_heap(F, (capacity * 2u + 128u) * 4u, 64);
        F->number_places = (uint32_t*)front_heap(F, (capacity * 2u + 128u) * 4u, 64);
        F->word_tokens = (uint32_t*)front_heap(F, (capacity + 128u) * 4u, 64);
        F->name_hashes = (uint32_t*)front_heap(F, (capacity + 128u) * 4u, 64);
        F->number_tokens = (uint32_t*)front_heap(F, (capacity + 128u) * 4u, 64);
        ok = F->name_places != NULL && F->number_places != NULL && F->word_tokens != NULL && F->name_hashes != NULL && F->number_tokens != NULL && capacity < (UINT64_C(1) << 30);
        F->word_capacity = ok ? (uint32_t)capacity : 0;
        F->word_bound = F->word_bound != 0 ? F->word_capacity : 0u;
    }
    return ok;
}

// A carry settled by scalar code, so that the lexer can stop (or start a block the slow way) at a token's edge: an
// open comment's end found, a word's rest read and its end appended, a punctuator's covered bytes passed. The place
// to go on from, or NULL (a comment without its end: the unit left).
static __attribute__((noinline)) const uint8_t* front_lex_settle(TapeFront* F, const uint8_t* p, const uint8_t* end, FrontCarry* carry, uint32_t* name_count, uint32_t* number_count)
{
    const uint8_t* r = p;
    if (carry->line_comment != 0)
    {
        // A line comment goes on to its newline (nothing else is carried with it).
        r = front_line_comment_end(p, end);
        if (r == NULL)
        {
            front_bail(F, "a backslash and its newline apart");
        }
    }
    else if (carry->comment_off != 0)
    {
        r = p + (carry->comment_off >> 1);
    }
    else if (carry->in_comment != 0)
    {
        r = front_comment_close(p + carry->comment_edge, end);
        if (r == NULL)
        {
            front_bail(F, "an unterminated comment");
        }
    }
    if (r != NULL && carry->word != 0)
    {
        if (carry->number != 0)
        {
            // The whole preprocessing number from its start: a point or an exponent's sign may follow its word.
            r = front_number_end(F, F->text + F->number_places[*number_count - 1u]);
            F->number_places[*number_count] = (uint32_t)(r - F->text);
            *number_count += 1;
        }
        else
        {
            while ((F->classes[*r] & BUSTER_FRONT_CODE_LETTER) != 0)
            {
                r += 1;
            }
            F->name_places[*name_count] = (uint32_t)(r - F->text);
            *name_count += 1;
        }
    }
    if (r != NULL)
    {
        r += carry->cover;
    }
    // (A line is as fresh after a comment as before it; inside a word or a punctuator it wasn't.)
    const uint64_t fresh = carry->fresh;
    memset(carry, 0, sizeof(*carry));
    carry->fresh = fresh;
    return r;
}

// What a run of plain blocks reads and leaves: the lexer's places and counts, and its carry (front_lex_plain).
typedef struct FrontRun FrontRun;
struct FrontRun
{
    uint64_t word;          // FrontCarry's
    uint64_t number;
    uint64_t letter;
    uint64_t fresh;
    uint32_t cover;
    uint32_t at;            // the next block's place in the text
    uint32_t count;         // the sink's tokens
    uint32_t record_count;
    uint32_t name_count;    // places in F->name_places
    uint32_t number_count;  // places in F->number_places
    uint64_t line_comment;  // FrontCarry's: a line comment is open at the block's start
    uint64_t in_comment;    // FrontCarry's: a block comment is open at the block's start
    uint32_t end;           // the text's end, which a plain block doesn't reach
};

// Plain blocks from `run->at`, as many as follow each other until the sink has `budget` tokens: handles line comments
// and regular `/* ... */` block comments (both single-block and multi-line 128B/64B warp) inline without exiting to
// front_lex_core (#3743); stops on events outside comments, digraphs, extended numbers, or overlapping punctuators.
static __attribute__((noinline)) void front_lex_plain(const TapeFront* F, FrontSink* sink, FrontRun* run, uint32_t budget)
{
    const uint8_t* const text = F->text;
    uint8_t* const kinds = sink->kinds;
    // (Pointers where the block's records and places go, not counts: the loop keeps its state in registers.)
    FrontRecord* record_out = sink->records + run->record_count;
    uint32_t* name_out = F->name_places + run->name_count;
    uint32_t* number_out = F->number_places + run->number_count;
    const __m512i table_low = F->normal_low;
    const __m512i table_high = F->normal_high;
    const __m512i table_assign = F->with_assign;
    const __m512i table_doubled = F->doubled;
    const __m512i v_iota = _mm512_loadu_si512(front_iota);
    const __m512i v_step64 = _mm512_set1_epi32(64);
    uint32_t at = run->at;
    __m512i bases_v = _mm512_set1_epi32((int)at);
    uint32_t count = run->count;
    // Pack 8 bits of loop-carried state into 1 GP register: bit0=word, bit1=number, bit2=letter, bit3=fresh,
    // bit4=line_carry, bit5=prev_less (eliminates scalar p[-1] == '<' load), bits8..9=cover (#4592).
    uint32_t carry = (uint32_t)(run->word & 1u) |
                     ((uint32_t)(run->number & 1u) << 1) |
                     ((uint32_t)(run->letter & 1u) << 2) |
                     ((uint32_t)(run->fresh & 1u) << 3) |
                     ((uint32_t)(run->line_comment & 1u) << 4) |
                     ((uint32_t)(text[at - 1u] == '<') << 5) |
                     (run->cover << 8);
    uint64_t in_comment = 0;
    const uint32_t end = run->end;
    __m512i v = _mm512_loadu_si512(text + at);
    bool plain = true;
    while (plain && count < budget)
    {
        const uint8_t* const p = text + at;
        _mm_prefetch((const char*)(p + 1024), _MM_HINT_T0);
        // Single 64B load per block: derive v1 (p+1) and v2 (p+2) via valignd+vpalignr (0 cache-line splits, #4592).
        const __m512i v_next = _mm512_loadu_si512(p + 64);
        const __m512i v_s16 = _mm512_alignr_epi32(v_next, v, 4);
        const __m512i v1 = _mm512_alignr_epi8(v_s16, v, 1);
        const __m512i code = _mm512_permutex2var_epi8(table_low, v, table_high);
        const uint64_t slash = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/'));
        const uint64_t line_carry = (uint64_t)((carry >> 4) & 1u);
        uint64_t line_comment = 0;
        uint64_t block_comment = 0;
        bool comments_plain = true;
        if (__builtin_expect((slash | line_carry) != 0, 0))
        {
            const uint64_t next_slash = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('/'));
            const uint64_t opens = slash & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('*'));
            const uint64_t stars = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('*'));
            if (line_carry == 0 && opens != 0)
            {
                const uint64_t closes_raw = stars & next_slash & ~(opens << 1);
                const uint64_t spliced_stars = stars & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('\\'));
                const uint64_t toggles = opens ^ (closes_raw << 2);
                const uint64_t comment = front_comment_mask(opens, closes_raw << 2, 0);
                const uint64_t before = comment ^ toggles;
                const uint64_t irregular = (opens & before) | (closes_raw & ~before) | (spliced_stars & comment);
                const uint64_t line_outside = (slash & next_slash) & ~comment;
                comments_plain = (irregular | line_outside | (closes_raw >> 62) | (opens >> 63)) == 0 && end - at > 64u;
                block_comment = comment;
            }
            else
            {
                const uint64_t newlines = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
                const uint64_t line_starts = (slash & next_slash) | line_carry;
                const uint64_t line_events = line_starts | newlines;
                const uint64_t line_firsts = line_events & ~(line_events - ((newlines << 1) | 1u)) & line_starts;
                line_comment = (newlines - line_firsts) & ~newlines;
                const uint64_t blanks = _mm512_testn_epi8_mask(code, code) & ~newlines;
                const uint64_t backslashes = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\')) & line_comment;
                unsigned long long landings = 0;
                const unsigned char run_out = _addcarry_u64(0, backslashes << 1, blanks, &landings);
                const uint64_t splices = (uint64_t)landings & ~blanks & newlines;
                const uint64_t closes = stars & next_slash & ~line_comment;
                comments_plain = ((opens & ~line_comment) | closes | splices | (backslashes >> 63) | run_out) == 0 && end - at > 64u;
            }
        }
        const uint64_t commented = line_comment | block_comment;
        plain = comments_plain && ((uint64_t)_mm512_movepi8_mask(_mm512_or_si512(code, v)) & ~commented) == 0;
        if (plain)
        {
            const uint64_t blanks = _mm512_testn_epi8_mask(code, code);
            const uint64_t ident_all = _mm512_test_epi8_mask(code, _mm512_set1_epi8(BUSTER_FRONT_CODE_LETTER)) & ~commented;
            const uint64_t punct_all = ~(ident_all | blanks | commented);
            if (__builtin_expect((ident_all | punct_all | (uint64_t)(carry & 0x303u)) == 0, 0))
            {
                const uint64_t line_ends = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n')) & ~block_comment;
                BUSTER_FRONT_COUNT(0, 1);
                carry = (carry & 8u) | ((uint32_t)(line_ends != 0) << 3) | ((uint32_t)(line_comment >> 63) << 4);
                at += 64;
                v = v_next;
                bases_v = _mm512_add_epi32(bases_v, v_step64);
            }
            else
            {
                const uint64_t digit = _mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(BUSTER_FRONT_CODE_DIGIT));
                const uint64_t before_ident = (ident_all << 1) | (uint64_t)(carry & 1u);
                const uint64_t word_starts = ident_all & ~before_ident;
                const uint64_t word_ends = ~ident_all & before_ident;
                const uint64_t number_starts = word_starts & digit;
                const uint64_t number_in = (uint64_t)((carry >> 1) & 1u);
                unsigned long long number_sum = 0;
                const uint64_t number_carry = _addcarry_u64(0, ident_all, number_starts | (number_in & ident_all), &number_sum);
                const uint64_t number_ends = ((uint64_t)number_sum & ~ident_all) | (number_in & ~ident_all);
                const uint32_t names_new = front_places_append32(name_out, (word_starts & ~digit) | (word_ends & ~number_ends), bases_v, v_iota);
                const uint32_t numbers_new = front_places_append32(number_out, number_starts | number_ends, bases_v, v_iota);
                const __m512i v2 = _mm512_alignr_epi8(v_s16, v, 2);
                const __m512i kind_assign = _mm512_permutexvar_epi8(code, table_assign);
                const __m512i kind_doubled = _mm512_permutexvar_epi8(code, table_doubled);
                const uint64_t same = _mm512_cmpeq_epi8_mask(v, v1);
                const uint64_t pair_doubled = punct_all & same & _mm512_test_epi8_mask(kind_doubled, kind_doubled);
                const uint64_t less = _mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(TAPE_LT));
                const uint64_t greater = _mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(TAPE_GT));
                const uint64_t shift_assign = pair_doubled & _mm512_cmpeq_epi8_mask(v2, _mm512_set1_epi8('=')) & (less | greater);
                const uint64_t pair_assign = punct_all & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('=')) & _mm512_test_epi8_mask(kind_assign, kind_assign) & ~(shift_assign << 1);
                const uint64_t minus = _mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(TAPE_MINUS));
                const uint64_t next_greater = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('>'));
                const uint64_t arrow = punct_all & minus & next_greater;
                const uint64_t dot = punct_all & _mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(TAPE_DOT));
                const uint64_t ellipsis = dot & same & _mm512_cmpeq_epi8_mask(v2, _mm512_set1_epi8('.'));
                const uint64_t pairs = pair_assign | pair_doubled | arrow | ellipsis;
                const uint64_t triples = shift_assign | ellipsis;
                const uint64_t covered = (pairs << 1) | (triples << 2) | ((UINT64_C(1) << (carry >> 8)) - 1u);
                __m512i kind = code;
                kind = _mm512_mask_mov_epi8(kind, pair_assign, kind_assign);
                kind = _mm512_mask_mov_epi8(kind, pair_doubled, kind_doubled);
                kind = _mm512_mask_mov_epi8(kind, arrow, _mm512_set1_epi8(TAPE_ARROW));
                kind = _mm512_mask_add_epi8(kind, shift_assign, kind, _mm512_set1_epi8(TAPE_SHL_ASSIGN - TAPE_SHL));
                kind = _mm512_mask_mov_epi8(kind, ellipsis, _mm512_set1_epi8(TAPE_ELLIPSIS));
                const uint64_t starts = word_starts | (punct_all & ~covered);
                _mm512_storeu_si512(kinds + count, _mm512_maskz_compress_epi8((__mmask64)starts, kind));
                const uint64_t letter = ident_all & ~digit;
                const uint64_t sign = punct_all & (minus | _mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(TAPE_PLUS)));
                const uint64_t next_digit = _mm512_cmple_epu8_mask(_mm512_sub_epi8(v1, _mm512_set1_epi8('0')), _mm512_set1_epi8(9));
                const uint64_t number_more = (number_ends & (dot | (sign & ((letter << 1) | (uint64_t)((carry >> 2) & 1u))))) | (dot & next_digit);
                const uint64_t colon = _mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(TAPE_COLON));
                const uint64_t percent = _mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(TAPE_PERCENT));
                const uint64_t candidates = punct_all & (colon | percent);
                const uint64_t before_less = (less << 1) | (uint64_t)((carry >> 5) & 1u);
                const uint64_t digraphs = candidates & (before_less | next_greater | (percent & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8(':'))));
                plain = (number_more | (pairs & covered) | digraphs) == 0;
                if (plain)
                {
                    *record_out = (FrontRecord){ .starts = starts, .text = at, .first = count };
                    record_out += starts != 0;
                    count += (uint32_t)_mm_popcnt_u64(starts);
                    name_out += names_new;
                    number_out += numbers_new;
                    BUSTER_FRONT_COUNT(0, 1);
                    BUSTER_FRONT_COUNT(2, (uint64_t)_mm_popcnt_u64(starts));
                    const uint64_t line_ends = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n')) & ~block_comment;
                    unsigned long long fresh_sum = 0;
                    const uint64_t fresh_out = _addcarry_u64((unsigned char)((carry >> 3) & 1u), (blanks | commented) & ~line_ends, line_ends << 1, &fresh_sum);
                    const uint32_t next_cover = (uint32_t)((pairs >> 63) | ((triples >> 62) & 1u)) + (uint32_t)(triples >> 63);
                    carry = (uint32_t)(ident_all >> 63) |
                            ((uint32_t)number_carry << 1) |
                            ((uint32_t)(letter >> 63) << 2) |
                            ((uint32_t)(fresh_out | (line_ends >> 63)) << 3) |
                            ((uint32_t)(line_comment >> 63) << 4) |
                            ((uint32_t)(less >> 63) << 5) |
                            (next_cover << 8);
                    at += 64;
                    v = v_next;
                    bases_v = _mm512_add_epi32(bases_v, v_step64);
                }
            }
            if (plain && __builtin_expect((block_comment >> 63) != 0, 0))
            {
                // Multi-line `/* ... */` comment warp inline: avoids ZMM spills/vzeroupper on frequent banner comments (#3743).
                const __m512i star_v = _mm512_set1_epi8('*');
                const __m512i slash_v = _mm512_set1_epi8('/');
                const __m512i bslash_v = _mm512_set1_epi8('\\');
                bool closed = false;
                while (!closed && at + 64u < end)
                {
                    const uint8_t* const cp = text + at;
                    const uint64_t st = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(cp), star_v);
                    if (st != 0)
                    {
                        const __m512i nxt = _mm512_loadu_si512(cp + 1);
                        const uint64_t cl = st & _mm512_cmpeq_epi8_mask(nxt, slash_v);
                        const uint64_t sp = st & _mm512_cmpeq_epi8_mask(nxt, bslash_v);
                        if ((cl | sp) != 0)
                        {
                            if (sp == 0 || (cl != 0 && _tzcnt_u64(cl) < _tzcnt_u64(sp)))
                            {
                                at += (uint32_t)_tzcnt_u64(cl) + 2u;
                                bases_v = _mm512_set1_epi32((int)at);
                                v = _mm512_loadu_si512(text + at);
                                carry &= ~32u;
                                closed = true;
                            }
                            else
                            {
                                break;
                            }
                        }
                    }
                    if (!closed)
                    {
                        at += 64u;
                    }
                }
                if (!closed)
                {
                    in_comment = 1;
                    plain = false;
                }
            }
        }
    }
    run->at = at;
    run->count = count;
    run->record_count = (uint32_t)(record_out - sink->records);
    run->name_count = (uint32_t)(name_out - F->name_places);
    run->number_count = (uint32_t)(number_out - F->number_places);
    run->word = (uint64_t)(carry & 1u);
    run->number = (uint64_t)((carry >> 1) & 1u);
    run->letter = (uint64_t)((carry >> 2) & 1u);
    run->fresh = (uint64_t)((carry >> 3) & 1u);
    run->cover = carry >> 8;
    run->line_comment = (uint64_t)((carry >> 4) & 1u);
    run->in_comment = in_comment;
}

// Miss handler for front_lex_names_text: directly inserts into an empty pair slot or probes past the pair
// without re-checking pair[0..1], re-hashing, or re-probing on insertion (#3743). On a reused overflow hit,
// promotes the hit into its home 64-byte cache line (sound 2-way LRU under linear probing without deletions).
// preserve_most keeps front_lex_names_text's Loop 2 pointers/counts in GP registers with zero stack spills.
static __attribute__((noinline)) BUSTER_TAPE_PRESERVE_MOST const TapeSlot* front_lex_names_miss(TapeFront* F, const uint8_t* q, uint32_t length, uint32_t hash, __m128i key)
{
    TapeIdents* const idents = &F->tape->idents;
    TapeSlot* const slots = idents->slots;
    const uint8_t* const name_bytes = idents->bytes;
    const uint32_t slot_mask = idents->mask;
    const uint32_t pair_at = hash & (slot_mask & ~1u);
    TapeSlot* const pair = slots + pair_at;
    const TapeSlot* slot = NULL;
    if (__builtin_expect(length <= 48u, 1))
    {
        uint32_t empty_at = pair_at + (pair[0].id != 0 ? 1u : 0u);
        if (pair[0].id != 0 && pair[1].id != 0)
        {
            uint32_t near = (pair_at + 2u) & slot_mask;
            while (slots[near].id != 0)
            {
                TapeSlot* const s = slots + near;
                if (s->length == length && _mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)s->name)) == 0 &&
                    (length <= 16u || front_ident_rest_same(q, length, name_bytes + s->text)))
                {
                    const __m256i v_hit = _mm256_loadu_si256((const __m256i*)s);
                    const __m256i v_p1 = _mm256_loadu_si256((const __m256i*)(pair + 1u));
                    const uint32_t hit_id = s->id;
                    const uint32_t evict_id = pair[1].id;
                    if (pair[0].id <= F->keyword_count)
                    {
                        _mm256_storeu_si256((__m256i*)(pair + 1u), v_hit);
                        _mm256_storeu_si256((__m256i*)s, v_p1);
                        idents->slot_of[hit_id] = pair_at + 1u;
                        idents->slot_of[evict_id] = near;
                        slot = pair + 1u;
                    }
                    else
                    {
                        const __m256i v_p0 = _mm256_loadu_si256((const __m256i*)pair);
                        const uint32_t p0_id = pair[0].id;
                        _mm256_storeu_si256((__m256i*)pair, v_hit);
                        _mm256_storeu_si256((__m256i*)(pair + 1u), v_p0);
                        _mm256_storeu_si256((__m256i*)s, v_p1);
                        idents->slot_of[hit_id] = pair_at;
                        idents->slot_of[p0_id] = pair_at + 1u;
                        idents->slot_of[evict_id] = near;
                        slot = pair;
                    }
                    break;
                }
                near = (near + 1u) & slot_mask;
            }
            empty_at = near;
        }
        if (slot == NULL)
        {
            const uint32_t prev = idents->count;
            const uint32_t id = tape_ident_insert(idents, empty_at, key, q, length);
            if (id == 0)
            {
                front_bail(F, "the identifier table is full");
                slot = idents->slots;
            }
            else
            {
                if (__builtin_expect(id > prev && F->predef_active != 0 && length >= 2u && q[0] == '_' && front_predef_may_exist(F, q, length), 0))
                {
                    front_predef_activate(F, id, q, length);
                }
                slot = idents->slots + idents->slot_of[id];
            }
        }
    }
    else
    {
        slot = front_ident_slow(F, q, length);
        if (slot == NULL)
        {
            slot = idents->slots;
        }
    }
    return slot;
}

static inline __attribute__((always_inline)) uint8_t front_lex_names_text_impl(TapeFront* F, FrontSink* sink, uint32_t name_tokens, const bool record_hits)
{
    const uint8_t* const text = F->text;
    uint8_t* const kinds = sink->kinds;
    uint32_t* const data = sink->data;
    const uint32_t* const names = F->name_places;
    const uint32_t* const word_tokens = F->word_tokens;
    const TapeSlot* slots = F->tape->idents.slots;
    const uint8_t* const name_bytes = F->tape->idents.bytes;
    uint32_t pmask = F->tape->idents.mask & ~1u;
    uint32_t* const hits = sink->hits;
    uint32_t hit_count = record_hits ? sink->hit_count : 0u;
    uint8_t kinds_or = 0;
    _Alignas(16) __m128i tile_keys[128];
    _Alignas(16) uint64_t tile_hl[128];
    for (uint32_t base = 0; base < name_tokens; base += 128u)
    {
        const uint32_t rem = name_tokens - base < 128u ? name_tokens - base : 128u;
        const uint32_t* const bnames = names + base * 2u;
        const uint32_t* const bwords = word_tokens + base;
        for (uint32_t j = 0; j < rem; j += 1u)
        {
            const uint32_t s = bnames[j * 2u];
            const uint32_t l = bnames[j * 2u + 1u] - s;
            const __m256i v = tape_ident_first32_padded(text + s, l);
            tile_keys[j] = _mm256_castsi256_si128(v);
            const uint32_t h = tape_ident_name_hash(v, text + s, l);
            tile_hl[j] = ((uint64_t)l << 32) | h;
            _mm_prefetch((const char*)(slots + (h & pmask)), _MM_HINT_T0);
        }
        for (uint32_t j = 0; j < rem; j += 1u)
        {
            const __m128i key = tile_keys[j];
            const uint64_t hl = tile_hl[j];
            const uint32_t hash = (uint32_t)hl;
            const uint32_t length = (uint32_t)(hl >> 32);
            const TapeSlot* const pair = slots + (hash & pmask);
            const uint32_t differs_first = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[0].name)) | (pair[0].length ^ length);
            const uint32_t differs_second = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[1].name)) | (pair[1].length ^ length);
            const TapeSlot* slot = pair + (differs_first != 0);
            bool found = (differs_first == 0) | (differs_second == 0);
            if (__builtin_expect(length > 16u, 0))
            {
                if (__builtin_expect(length <= 48u && found, 1))
                {
                    const uint8_t* const q = text + bnames[j * 2u];
                    const uint32_t rest = length - 16u;
                    const __m256i m = _mm256_loadu_si256((const __m256i*)(tape_mask64 + 32u - rest));
                    const __m256i qtail = _mm256_loadu_si256((const __m256i*)(q + 16u));
                    const __m256i d0 = _mm256_xor_si256(qtail, _mm256_loadu_si256((const __m256i*)(name_bytes + slot->text + 16u)));
                    found = _mm256_testz_si256(d0, m) != 0;
                    if (!found && differs_first == 0 && differs_second == 0)
                    {
                        slot = pair + 1u;
                        const __m256i d1 = _mm256_xor_si256(qtail, _mm256_loadu_si256((const __m256i*)(name_bytes + slot->text + 16u)));
                        found = _mm256_testz_si256(d1, m) != 0;
                    }
                }
                else
                {
                    found = false;
                }
            }
            if (__builtin_expect(!found, 0))
            {
                slot = front_lex_names_miss(F, text + bnames[j * 2u], length, hash, key);
                slots = F->tape->idents.slots;
                pmask = F->tape->idents.mask & ~1u;
            }
            const uint32_t index = bwords[j];
            const uint8_t kind = slot->kind;
            kinds_or |= kind;
            kinds[index] = kind;
            data[index] = slot->data;
            if (record_hits)
            {
                hits[hit_count] = index;
                hit_count += (uint32_t)(kind >> 7);
            }
        }
    }
    if (record_hits)
    {
        sink->hit_count = hit_count;
    }
    return kinds_or;
}

// Unified TapeSlot lookup with 128-entry prefetch tile, 1-cache-line unmasked prefix load, 2-op hardware CRC32Q
// hashing, and branchless inline hits (#3743).
static __attribute__((noinline)) uint8_t front_lex_names_text(TapeFront* F, FrontSink* sink, uint32_t name_tokens, bool record_hits)
{
    uint8_t kinds_or = 0;
    if (__builtin_expect(record_hits, 1))
    {
        kinds_or = front_lex_names_text_impl(F, sink, name_tokens, true);
    }
    else
    {
        kinds_or = front_lex_names_text_impl(F, sink, name_tokens, false);
    }
    return kinds_or;
}

// Compact inline 2-slot TapeSlot lookup for preprocessor directive lines: zero function calls and zero meta/ids loads (#3743).
static __attribute__((noinline)) void front_lex_names_line(TapeFront* F, FrontSink* sink, uint32_t name_tokens)
{
    const uint8_t* const text = F->text;
    uint8_t* const kinds = sink->kinds;
    uint32_t* const data = sink->data;
    const uint32_t* const names = F->name_places;
    const uint32_t* const word_tokens = F->word_tokens;
    TapeIdents* const idents = &F->tape->idents;
    const TapeSlot* slots = idents->slots;
    const uint8_t* const name_bytes = idents->bytes;
    uint32_t slot_mask = idents->mask;
    for (uint32_t i = 0; i < name_tokens; i += 1u)
    {
        const uint32_t index = word_tokens[i];
        const uint32_t s = names[i * 2u];
        const uint32_t length = names[i * 2u + 1u] - s;
        const uint8_t* const q = text + s;
        const __m256i first32 = tape_ident_first32_padded(q, length);
        const __m128i key = _mm256_castsi256_si128(first32);
        const uint32_t hash = tape_ident_name_hash(first32, q, length);
        const TapeSlot* const pair = slots + (hash & slot_mask & ~1u);
        const uint32_t differs_first = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[0].name)) | (pair[0].length ^ length);
        const uint32_t differs_second = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[1].name)) | (pair[1].length ^ length);
        const TapeSlot* slot = pair + (differs_first != 0);
        bool found = (differs_first == 0) | (differs_second == 0);
        if (__builtin_expect(length > 16u, 0))
        {
            found = found && front_ident_rest_same(q, length, name_bytes + slot->text);
        }
        if (__builtin_expect(!found, 0))
        {
            slot = front_ident_slow(F, q, length);
            slots = idents->slots;
            slot_mask = idents->mask;
        }
        if (__builtin_expect(slot != NULL, 1))
        {
            const uint32_t id = slot->id;
#if BUSTER_TAPE_CACHE
            if (__builtin_expect((slot->flags & BUSTER_FRONT_SLOT_WATCH) != 0, 0))
            {
                front_snap_watch_mark(F, id);
            }
#endif
            kinds[index] = (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0 ? F->macros[F->macro_of[id]].saved_kind : slot->kind;
            data[index] = id;
        }
        else
        {
            kinds[index] = TAPE_IDENT;
            data[index] = 0;
        }
    }
}

#define BUSTER_FRONT_MARK_NAME BUSTER_FRONT_CODE_LETTER   // a name's token before its lookup
#define BUSTER_FRONT_MARK_NUMBER BUSTER_FRONT_CODE_DIGIT  // a number's before its conversion

// A text's `(`, `&&` and `||` have the data 0, which a macro's body's have as 1 (front_define_from, #3820): the lexer
// writes no punctuator's data, so the slot would keep what an earlier window's token left there (#4724: a system
// header's tokens made the unit's first `&&` a macro's, and -Wconstant-logical-operand and -Wparentheses-equality
// were lost). One masked store of zeros for each 16 of a block's 64 kinds.
static inline __attribute__((always_inline)) void front_text_marks_clear(uint32_t* data, __m512i kinds, uint64_t valid)
{
    const uint64_t marked = (_mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(TAPE_LPAREN)) |
                             _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(TAPE_AMPAMP)) |
                             _mm512_cmpeq_epi8_mask(kinds, _mm512_set1_epi8(TAPE_PIPEPIPE))) & valid;
    const __m512i zero = _mm512_setzero_si512();
    _mm512_mask_storeu_epi32(data, (__mmask16)marked, zero);
    _mm512_mask_storeu_epi32(data + 16, (__mmask16)(marked >> 16), zero);
    _mm512_mask_storeu_epi32(data + 32, (__mmask16)(marked >> 32), zero);
    _mm512_mask_storeu_epi32(data + 48, (__mmask16)(marked >> 48), zero);
}

static inline __attribute__((always_inline)) FrontStop front_lex_core(TapeFront* F, FrontSink* sink, FrontCursor* cursor, const bool line_mode, const uint32_t budget)
{
    const uint8_t* p = cursor->cur;
    const uint8_t* const end = cursor->end;
    const uint8_t* const text = F->text;
    uint8_t* const kinds = sink->kinds;
    uint32_t* const data = sink->data;
    FrontRecord* const records = sink->records;
    uint32_t* const names = F->name_places;
    uint32_t* const numbers = F->number_places;
    const uint32_t first = sink->count;
    uint32_t count = first;
    uint32_t record_count = sink->record_count;
    uint32_t name_count = 0;     // places: a start and an end for each name, in the text's order
    uint32_t number_count = 0;
    uint8_t front_kinds_or = 0;
    const __m512i table_low = line_mode ? F->line_low : F->normal_low;
    const __m512i table_high = line_mode ? F->line_high : F->normal_high;
    const __m512i table_assign = F->with_assign;
    const __m512i table_doubled = F->doubled;
    const __m512i code_letter = _mm512_set1_epi8(BUSTER_FRONT_CODE_LETTER);
    const __m512i code_digit = _mm512_set1_epi8(BUSTER_FRONT_CODE_DIGIT);
    const __m512i code_minus = _mm512_set1_epi8(TAPE_MINUS);
    const __m512i code_plus = _mm512_set1_epi8(TAPE_PLUS);
    const __m512i code_dot = _mm512_set1_epi8(TAPE_DOT);
    const __m512i code_lt = _mm512_set1_epi8(TAPE_LT);
    const __m512i code_gt = _mm512_set1_epi8(TAPE_GT);
    const __m512i byte_star = _mm512_set1_epi8('*');
    const __m512i byte_slash = _mm512_set1_epi8('/');
    const __m512i byte_equal = _mm512_set1_epi8('=');
    const __m512i byte_greater = _mm512_set1_epi8('>');
    const __m512i byte_dot = _mm512_set1_epi8('.');
    const __m512i byte_zero = _mm512_set1_epi8('0');
    const __m512i byte_nine = _mm512_set1_epi8(9);
    const __m512i byte_newline = _mm512_set1_epi8('\n');
    const __m512i byte_backslash = _mm512_set1_epi8('\\');
    FrontCarry carry = { 0 };
    // Where the last call stopped it knew; anywhere else a call starts at a line's first byte or at the newline before it.
    carry.fresh = line_mode ? 0u : cursor->fresh_at == p ? (uint64_t)cursor->fresh : (uint64_t)(p == cursor->start || p[-1] == '\n');
    bool masked = true;   // comments are a mask; false for the one block after their bits weren't plain
    FrontStop stop = FRONT_STOP_BUDGET;
    bool running = true;
    BUSTER_FRONT_COUNT(line_mode ? 16 : 15, 1);
    while (running)
    {
        if (!line_mode && count < budget && !F->bailed && (carry.in_comment | carry.comment_off | carry.comment_edge) == 0)
        {
            // A run of plain blocks from here, if this one may be: no event before its first `/` (line and regular
            // `/* ... */` block comments are handled inline by front_lex_plain, #3743).
            const __m512i v = _mm512_loadu_si512(p);
            const __m512i code = _mm512_permutex2var_epi8(table_low, v, table_high);
            const uint64_t events = (uint64_t)_mm512_movepi8_mask(_mm512_or_si512(code, v));
            const uint64_t slashes = _mm512_cmpeq_epi8_mask(v, byte_slash);
            if ((events & _blsmsk_u64(slashes)) == 0)
            {
                FrontRun run = {
                    .word = carry.word,
                    .number = carry.number,
                    .letter = carry.letter,
                    .fresh = carry.fresh,
                    .cover = carry.cover,
                    .at = (uint32_t)(p - text),
                    .count = count,
                    .record_count = record_count,
                    .name_count = name_count,
                    .number_count = number_count,
                    .line_comment = carry.line_comment,
                    .in_comment = 0,
                    .end = (uint32_t)(end - text),
                };
                front_lex_plain(F, sink, &run, budget);
                if (run.at != (uint32_t)(p - text))
                {
                    masked = true;
                }
                p = text + run.at;
                count = run.count;
                record_count = run.record_count;
                name_count = run.name_count;
                number_count = run.number_count;
                carry.word = run.word;
                carry.number = run.number;
                carry.letter = run.letter;
                carry.fresh = run.fresh;
                carry.cover = run.cover;
                carry.line_comment = run.line_comment;
                carry.in_comment = run.in_comment;
            }
        }
        if (count >= budget || F->bailed)
        {
            BUSTER_FRONT_COUNT(22, 1);
            // The budget: the call ends at a token's edge.
            if ((carry.in_comment | carry.line_comment | carry.word | carry.cover) != 0 && !F->bailed)
            {
                FrontCarry settled = carry;
                const uint8_t* const at = front_lex_settle(F, p, end, &settled, &name_count, &number_count);
                p = at != NULL ? at : p;
            }
            if (!F->bailed && (*p == '"' || *p == '\'') && p > cursor->start && (F->classes[p[-1]] & BUSTER_FRONT_CODE_LETTER) != 0)
            {
                // A word ends at a quote (#4677): the literal is this call's too, so that an encoding prefix is taken
                // back from this call's sink, never from the next call's (empty, or another segment's).
                sink->count = count;
                sink->record_count = record_count;
                F->literal_retracted = false;
                const uint8_t* const after = front_lex_literal(F, sink, cursor, p, line_mode);
                count = sink->count;
                record_count = sink->record_count;
                front_kinds_or |= kinds[count - 1u];
                name_count -= F->literal_retracted ? 2u : 0u;
                p = after != NULL ? after : p;
            }
            running = false;
        }
        else
        {
            const __m512i v = _mm512_loadu_si512(p);
            const __m512i v1 = _mm512_loadu_si512(p + 1);
            const uint64_t slash = _mm512_cmpeq_epi8_mask(v, byte_slash);
            const uint64_t next_star = _mm512_cmpeq_epi8_mask(v1, byte_star);
            const uint64_t next_slash = _mm512_cmpeq_epi8_mask(v1, byte_slash);
            const uint64_t opens = slash & next_star;
            const uint64_t stars = _mm512_cmpeq_epi8_mask(v, byte_star);
            const uint64_t closes_all = stars & next_slash & ~carry.comment_edge;
            // (A `*` before a backslash may close a comment through a line splice: scalar code's.)
            const uint64_t spliced_stars = stars & _mm512_cmpeq_epi8_mask(v1, byte_backslash);
            if (carry.in_comment != 0 && (closes_all | carry.comment_off | spliced_stars) == 0)
            {
                // Inside a comment that doesn't end in this block: scan forward at 64B/step until `*/`, `*\`, or end.
                BUSTER_FRONT_COUNT(6, 1);
                carry.comment_edge = 0;
                p += 64;
                while (p < end)
                {
                    const uint64_t st = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p), byte_star);
                    if (st != 0)
                    {
                        const __m512i nxt = _mm512_loadu_si512(p + 1);
                        const uint64_t cl = st & _mm512_cmpeq_epi8_mask(nxt, byte_slash);
                        const uint64_t sp = st & _mm512_cmpeq_epi8_mask(nxt, byte_backslash);
                        if ((cl | sp) != 0)
                        {
                            if (sp == 0 || (cl != 0 && _tzcnt_u64(cl) < _tzcnt_u64(sp)))
                            {
                                // Jump straight past `*/` with comment closed!
                                p += (uint32_t)_tzcnt_u64(cl) + 2u;
                                carry.in_comment = 0;
                            }
                            break;
                        }
                    }
                    BUSTER_FRONT_COUNT(6, 1);
                    p += 64;
                }
                if (p >= end && carry.in_comment != 0)
                {
                    front_bail(F, "an unterminated comment");
                }
            }
            else
            {
                const __m512i code = _mm512_permutex2var_epi8(table_low, v, table_high);
                // The comments' mask, and the first place where the opens and closes aren't a plain comment's.
                uint64_t comment = 0;
                uint64_t closes = 0;
                uint32_t irregular_at = 64;
                if (masked)
                {
                    closes = closes_all & ~(opens << 1);
                    const uint64_t toggles = opens ^ (closes << 2) ^ carry.comment_off;
                    comment = front_comment_mask(opens, (closes << 2) | carry.comment_off, carry.in_comment & 1u);
                    const uint64_t before = comment ^ toggles;
                    const uint64_t irregular = (opens & before) | (closes & ~before) | (spliced_stars & comment);
                    irregular_at = irregular != 0 ? (uint32_t)_tzcnt_u64(irregular) : 64u;
                }
                // Line comments are a mask too: from each line's first `//` outside the block comments to the line's
                // newline (or the text's end), and from the block's start when the last block ended inside one. A
                // segment's first event, of the `//`s and the newlines, is found by a subtraction from the segments'
                // starts, and the comments' bytes by one from the newlines. Where a comment isn't plain (a `/*` in
                // it, a backslash with only white space between it and its newline: a splice, or one the block's
                // end may hide) its `//` is an event as before, and an open one from the last block is settled the
                // scalar way. A Doxygen line was a block and a scan of its own: 97 cycles (#3743).
                uint64_t line_comment = 0;
                bool line_settle = false;
                const uint64_t line_opens = slash & next_slash & ~comment;
                if (masked && (line_opens | carry.line_comment) != 0)
                {
                    const uint64_t newlines = _mm512_cmpeq_epi8_mask(v, byte_newline);
                    const uint64_t stops = newlines | ((uint64_t)(end - p) < 64u ? UINT64_C(1) << (end - p) : 0u);
                    const uint64_t line_starts = line_opens | carry.line_comment;
                    const uint64_t line_events = line_starts | stops;
                    const uint64_t line_firsts = line_events & ~(line_events - ((stops << 1) | 1u)) & line_starts;
                    line_comment = (stops - line_firsts) & ~stops;
                    const uint64_t blanks = _mm512_testn_epi8_mask(code, code) & ~newlines;
                    const uint64_t backslashes = _mm512_cmpeq_epi8_mask(v, byte_backslash) & line_comment;
                    unsigned long long landings = 0;
                    const unsigned char run_out = _addcarry_u64(0, backslashes << 1, blanks, &landings);
                    const uint64_t splices = (uint64_t)landings & ~blanks & newlines;
                    if (((opens & line_comment) | splices | (backslashes >> 63) | run_out) != 0)
                    {
                        line_settle = carry.line_comment != 0;
                        line_comment = 0;
                    }
                }
                const uint64_t commented = comment | line_comment;
                const uint64_t ident_all = _mm512_test_epi8_mask(code, code_letter) & ~commented;
                const uint64_t space = _mm512_testn_epi8_mask(code, code) | commented;
                const uint64_t digit = _mm512_cmpeq_epi8_mask(code, code_digit);
                const uint64_t letter = _mm512_cmpeq_epi8_mask(code, code_letter) & ~commented;
                // A line's first token: a carry from each line's start runs through the white space and the comments
                // after it and stops at the token. A `#` there is a directive's.
                const uint64_t line_ends = line_mode ? 0 : _mm512_cmpeq_epi8_mask(v, byte_newline) & ~comment;
                const uint64_t transparent = space & ~line_ends;
                unsigned long long fresh_sum = 0;
                const uint64_t fresh_out = _addcarry_u64((unsigned char)carry.fresh, transparent, line_ends << 1, &fresh_sum);
                const uint64_t firsts = (uint64_t)fresh_sum & ~transparent;
                // Words: where one starts and where one has just ended, numbers apart (a carry runs from a number's
                // first digit to the bit after its last byte).
                const uint64_t before_ident = (ident_all << 1) | carry.word;
                const uint64_t word_starts = ident_all & ~before_ident;
                const uint64_t word_ends = ~ident_all & before_ident;
                const uint64_t number_starts = word_starts & digit;
                unsigned long long number_sum = 0;
                const uint64_t number_out = _addcarry_u64(0, ident_all, number_starts | (carry.number & ident_all), &number_sum);
                const uint64_t number_ends = ((uint64_t)number_sum & ~ident_all) | (carry.number & ~ident_all);
                // Punctuators: a byte's code is its kind alone; the tables give its kind with '=' after it and doubled.
                const uint64_t punct_all = ~(ident_all | space);
                const __m512i v2 = _mm512_loadu_si512(p + 2);
                const __m512i kind_assign = _mm512_permutexvar_epi8(code, table_assign);
                const __m512i kind_doubled = _mm512_permutexvar_epi8(code, table_doubled);
                const uint64_t same = _mm512_cmpeq_epi8_mask(v, v1);
                const uint64_t pair_doubled = punct_all & same & _mm512_test_epi8_mask(kind_doubled, kind_doubled);
                const uint64_t shift_assign = pair_doubled & _mm512_cmpeq_epi8_mask(v2, byte_equal) & (_mm512_cmpeq_epi8_mask(code, code_lt) | _mm512_cmpeq_epi8_mask(code, code_gt));
                const uint64_t pair_assign = punct_all & _mm512_cmpeq_epi8_mask(v1, byte_equal) & _mm512_test_epi8_mask(kind_assign, kind_assign) & ~(shift_assign << 1);
                const uint64_t minus = _mm512_cmpeq_epi8_mask(code, code_minus);
                const uint64_t arrow = punct_all & minus & _mm512_cmpeq_epi8_mask(v1, byte_greater);
                const uint64_t dot = punct_all & _mm512_cmpeq_epi8_mask(code, code_dot);
                const uint64_t ellipsis = dot & same & _mm512_cmpeq_epi8_mask(v2, byte_dot);
                const uint64_t hash_hash = line_mode ? punct_all & same & _mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(BUSTER_FRONT_CODE_HASH)) : 0;
                const uint64_t pairs = pair_assign | pair_doubled | arrow | hash_hash | ellipsis;
                uint64_t covered = (pairs << 1) | ((shift_assign | ellipsis) << 2) | ((UINT64_C(1) << carry.cover) - 1u);
                __m512i kind = code;
                kind = _mm512_mask_mov_epi8(kind, pair_assign, kind_assign);
                kind = _mm512_mask_mov_epi8(kind, pair_doubled, kind_doubled);
                kind = _mm512_mask_mov_epi8(kind, arrow, _mm512_set1_epi8(TAPE_ARROW));
                kind = _mm512_mask_add_epi8(kind, shift_assign, kind, _mm512_set1_epi8(TAPE_SHL_ASSIGN - TAPE_SHL));
                kind = _mm512_mask_mov_epi8(kind, ellipsis, _mm512_set1_epi8(TAPE_ELLIPSIS));
                kind = _mm512_mask_mov_epi8(kind, hash_hash, _mm512_set1_epi8(BUSTER_FRONT_CODE_PASTE));
                // The bytes past the block's last that its last token covers: a pair's second, a triple's second and third.
                uint32_t over = (uint32_t)((pairs >> 63) | (((shift_assign | ellipsis) >> 62) & 1u)) + (uint32_t)((shift_assign | ellipsis) >> 63);
                // A number that is more than its word: a point or an exponent's sign right after it, or a point before
                // its first digit. An event, at the point or the sign.
                const uint64_t sign = punct_all & (minus | _mm512_cmpeq_epi8_mask(code, code_plus));
                const uint64_t next_digit = _mm512_cmple_epu8_mask(_mm512_sub_epi8(v1, byte_zero), byte_nine);
                // (Whether an ellipsis before it covers such a point is the event's to say: the masks' pairs may overlap.)
                const uint64_t number_more = (number_ends & (dot | (sign & ((letter << 1) | carry.letter)))) | (dot & next_digit);
                // Events: the bytes whose codes say so, bytes past ASCII, a line comment; with the comments not a
                // mask, a block comment too.
                const uint64_t coded = ((uint64_t)_mm512_movepi8_mask(code) | (uint64_t)_mm512_movepi8_mask(v) | (slash & next_slash)) & ~commented;
                const uint64_t events = coded | number_more | (masked ? 0 : opens);
                const uint32_t limit = events != 0 ? (uint32_t)_tzcnt_u64(events) : 64u;
                if (__builtin_expect(irregular_at < limit || line_settle, 0))
                {
                    // Comments' bits that aren't plain (a `/*` inside a comment, a `*/` outside one, a line comment's
                    // from the last block): the block again from a token's edge, each comment an event.
                    FrontCarry settled = carry;
                    const uint8_t* const at = front_lex_settle(F, p, end, &settled, &name_count, &number_count);
                    BUSTER_FRONT_COUNT(8, 1);
                    carry = settled;
                    p = at != NULL ? at : p;
                    masked = false;
                }
                else
                {
                    const uint64_t below = _bzhi_u64(~UINT64_C(0), limit);
                    const uint64_t upto = _bzhi_u64(~UINT64_C(0), limit + 1u);
                    const uint64_t punct = punct_all & below;
                    // A digraph has a ':' or a '%': rare enough for a scalar look, and the unit leaves for one.
                    const uint64_t maybe_digraph = punct & (_mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(TAPE_COLON)) | _mm512_cmpeq_epi8_mask(code, _mm512_set1_epi8(TAPE_PERCENT)));
                    if (__builtin_expect(maybe_digraph != 0, 0) && front_digraph(p, maybe_digraph))
                    {
                        front_bail(F, "a digraph");
                    }
                    if (__builtin_expect((pairs & covered & below) != 0, 0))
                    {
                        // Pairs that overlap: the longest token from the left, by the scalar rule.
                        uint8_t block_kinds[64];
                        _mm512_storeu_si512(block_kinds, code);
                        covered = front_punctuators_slow(p, punct & ~((UINT64_C(1) << carry.cover) - 1u), block_kinds, line_mode, &over) | ((UINT64_C(1) << carry.cover) - 1u);
                        kind = _mm512_loadu_si512(block_kinds);
                    }
                    const uint64_t starts = ((word_starts & below) | (punct & ~covered));
                    _mm512_storeu_si512(kinds + count, _mm512_maskz_compress_epi8((__mmask64)starts, kind));
                    const uint32_t base = (uint32_t)(p - text);
                    name_count = front_places_append(names, name_count, (word_starts & ~digit & below) | (word_ends & ~number_ends & upto), base);
                    number_count = front_places_append(numbers, number_count, (number_starts & below) | (number_ends & upto), base);
                    records[record_count] = (FrontRecord){ .starts = starts, .text = base, .first = count };
                    record_count += starts != 0;
                    count += (uint32_t)_mm_popcnt_u64(starts);
                    BUSTER_FRONT_COUNT(line_mode ? 1 : 0, 1);
                    BUSTER_FRONT_COUNT(line_mode ? 3 : 2, (uint64_t)_mm_popcnt_u64(starts));
                    BUSTER_FRONT_COUNT(7, limit != 64u);
                    masked = true;
                    if (limit == 64u)
                    {
                        carry.in_comment = UINT64_C(0) - (comment >> 63);
                        carry.comment_off = closes >> 62;
                        carry.comment_edge = opens >> 63;
                        carry.line_comment = line_comment >> 63;
                        carry.word = ident_all >> 63;
                        carry.number = number_out;
                        carry.letter = letter >> 63;
                        carry.cover = over;
                        carry.fresh = fresh_out | (line_ends >> 63);
                        p += 64;
                    }
                    else
                    {
                        // The event at the limit; the next block starts clean after it.
                        const uint8_t* const q = p + limit;
                        const uint8_t byte = *q;
                        const uint64_t fresh_here = (firsts >> limit) & 1u;
                        BUSTER_FRONT_COUNT(((number_more >> limit) & 1u) != 0 ? 9 : byte == '/' ? 10 : byte == '"' || byte == '\'' ? 11 : byte == '\\' ? 12 : byte == '#' ? 13 : 14, 1);
                        memset(&carry, 0, sizeof(carry));
                        if (((number_more >> limit) & 1u) != 0)
                        {
                            if (((number_ends >> limit) & 1u) != 0)
                            {
                                // The number whose word ended here goes on: its end is its whole preprocessing number's.
                                // (Where the word was all of it after all, as 1u+2's, the next block starts at the sign.)
                                const uint8_t* const whole = front_number_end(F, text + numbers[number_count - 2u]);
                                numbers[number_count - 1u] = (uint32_t)(whole - text);
                                p = whole;
                            }
                            else if (front_dots_before(cursor, q) % 3u == 2u)
                            {
                                // The third point of an ellipsis: the digit after it starts the number.
                                p = q + 1;
                            }
                            else
                            {
                                // A point before a digit: a number of its own.
                                const uint8_t* const whole = front_number_end(F, q);
                                kinds[count] = BUSTER_FRONT_MARK_NUMBER;
                                records[record_count] = (FrontRecord){ .starts = 1, .text = (uint32_t)(q - text), .first = count };
                                record_count += 1;
                                numbers[number_count] = (uint32_t)(q - text);
                                numbers[number_count + 1u] = (uint32_t)(whole - text);
                                number_count += 2;
                                count += 1;
                                p = whole;
                            }
                        }
                        else if (byte == '/')
                        {
                            if (q[1] == '*')
                            {
                                const uint8_t* const close = front_comment_close(q + 2, end);
                                if (close == NULL)
                                {
                                    front_bail(F, "an unterminated comment");
                                }
                                else
                                {
                                    carry.fresh = fresh_here;
                                    p = close;
                                }
                            }
                            else
                            {
                                const uint8_t* const line_end = front_line_comment_end(q + 2, end);
                                if (line_end == NULL)
                                {
                                    front_bail(F, "a backslash and its newline apart");
                                }
                                else
                                {
                                    p = line_end;
                                }
                            }
                        }
                        else if (byte == '"' || byte == '\'')
                        {
                            sink->count = count;
                            sink->record_count = record_count;
                            F->literal_retracted = false;
                            const uint8_t* const after = front_lex_literal(F, sink, cursor, q, line_mode);
                            count = sink->count;
                            record_count = sink->record_count;
                            if (count != 0)
                            {
                                front_kinds_or |= kinds[count - 1u];
                            }
                            // A prefix taken back was the last name.
                            name_count -= F->literal_retracted ? 2u : 0u;
                            p = after != NULL ? after : q;
                        }
                        else if (byte == '\n')
                        {
                            // Only a directive's line stops at a newline.
                            p = q;
                            stop = FRONT_STOP_LINE;
                            running = false;
                        }
                        else if (byte == '#')
                        {
                            p = q;
                            if (fresh_here != 0)
                            {
                                carry.fresh = 1;
                                stop = FRONT_STOP_DIRECTIVE;
                                running = false;
                            }
                            else
                            {
                                // A # or ## in the text: a token only a macro's # can take (as an argument's).
                                const uint32_t length = q[1] == '#' ? 2 : 1;
                                kinds[count] = length == 2 ? TAPE_FRONT_PASTE : TAPE_FRONT_HASH;
                                front_kinds_or |= 0x80u;
                                data[count] = (uint32_t)(q - text);
                                records[record_count] = (FrontRecord){ .starts = 1, .text = (uint32_t)(q - text), .first = count };
                                record_count += 1;
                                count += 1;
                                p = q + length;
                            }
                        }
                        else if (byte == '\\' && (q[1] == '\n' || (q[1] == '\r' && q[2] == '\n')))
                        {
                            // (All the splices in a row: what they join is the byte before them and the byte after.)
                            const uint8_t* const after = q + front_splices_at(q);
                            if (q != cursor->start && after < end && front_splice_joins(F, q[-1], *after))
                            {
                                front_bail(F, "a line splice inside a token");
                            }
                            else
                            {
                                carry.fresh = fresh_here;
                                p = after;
                            }
                        }
                        else if (byte == 0 && q >= end)
                        {
                            p = end;
                            stop = line_mode ? FRONT_STOP_LINE : FRONT_STOP_END;
                            running = false;
                        }
                        else if (byte == '\\' && front_splice_apart(q))
                        {
                            front_bail(F, "a backslash and its newline apart");
                        }
                        else if (byte == '\\' && ((q[1] | 0x20u) == 'u' || q[1] == 'N'))
                        {
                            // A universal character name outside a literal: clang reads it where it stands, a #define's
                            // body's too, and refuses one that names a basic or a control character (#3820; wider:
                            // any, which the path would only take as an identifier's).
                            front_bail(F, "a universal character name outside a literal");
                        }
                        else if (byte > ' ' && byte < 0x7fu)
                        {
                            // A character that starts no token of C (@, `, a backslash): a token only # can take.
                            kinds[count] = TAPE_FRONT_UNTAKEN;
                            front_kinds_or |= 0x80u;
                            data[count] = (uint32_t)(q - text);
                            records[record_count] = (FrontRecord){ .starts = 1, .text = (uint32_t)(q - text), .first = count };
                            record_count += 1;
                            count += 1;
                            p = q + 1;
                        }
                        else
                        {
                            front_bail(F, "a character the front doesn't take");
                        }
                    }
                }
            }
        }
    }
    // The words the call lexed: each name's and each number's token is the next of its mark among the new kinds.
    uint32_t* const word_tokens = F->word_tokens;
    uint32_t name_tokens = 0;
    uint32_t number_tokens = 0;
    // (Both marks are found before any is replaced: a keyword's kind can have a mark's value.)
    uint32_t* const number_word_tokens = F->number_tokens;
    if (number_count != 0)
    {
        for (uint32_t i = first; i < count; i += 64)
        {
            const uint64_t valid = _bzhi_u64(~UINT64_C(0), count - i < 64u ? count - i : 64u);
            const __m512i chunk = _mm512_loadu_si512(kinds + i);
            name_tokens = front_places_append(word_tokens, name_tokens, _mm512_cmpeq_epi8_mask(chunk, code_letter) & valid, i);
            number_tokens = front_places_append(number_word_tokens, number_tokens, _mm512_cmpeq_epi8_mask(chunk, code_digit) & valid, i);
            front_text_marks_clear(data + i, chunk, valid);
        }
    }
    else
    {
        for (uint32_t i = first; i < count; i += 64)
        {
            const uint64_t valid = _bzhi_u64(~UINT64_C(0), count - i < 64u ? count - i : 64u);
            const __m512i chunk = _mm512_loadu_si512(kinds + i);
            name_tokens = front_places_append(word_tokens, name_tokens, _mm512_cmpeq_epi8_mask(chunk, code_letter) & valid, i);
            front_text_marks_clear(data + i, chunk, valid);
        }
    }
    BUSTER_FRONT_COUNT(4, name_tokens);
    BUSTER_FRONT_COUNT(5, number_tokens);
    const bool inline_hits = !line_mode && (front_kinds_or & 0x80u) == 0 && sink->hits != NULL;
    const uint32_t saved_hit_count = sink->hit_count;
    if (!F->bailed && name_tokens * 2u == name_count)
    {
        if (name_tokens != 0)
        {
            if (line_mode)
            {
                front_lex_names_line(F, sink, name_tokens);
            }
            else
            {
                front_kinds_or |= front_lex_names_text(F, sink, name_tokens, inline_hits);
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
                if (__builtin_expect(F->hrec_active, 0))
                {
                    front_hrec_note_lexed_names(F, name_tokens);
                }
#endif
            }
        }
    }
    else if (!F->bailed)
    {
        front_bail(F, "the lexer's names don't pair up");
    }
    if (!F->bailed && number_tokens * 2u != number_count)
    {
        front_bail(F, "the lexer's numbers don't pair up");
    }
    uint8_t num_kinds_or = 0;
    if (number_tokens >= 8u)
    {
        num_kinds_or |= front_lex_numbers(F, kinds, data, number_tokens);
    }
    else
    {
        // (A few numbers, as a directive's line has, one at a time: a group of eight with one in it waits on its gather.)
        for (uint32_t k = 0; k < number_tokens && !F->bailed; k += 1)
        {
            const uint8_t* const q = text + numbers[k * 2u];
            const uint32_t length = numbers[k * 2u + 1u] - numbers[k * 2u];
            const uint32_t index = number_word_tokens[k];
            uint64_t word;
            memcpy(&word, q, 8);
            uint32_t value = 0;
            const bool plain = length <= 8u && front_decimal(word, length, &value) && (q[0] != '0' || length == 1u);
            if (__builtin_expect(plain, 1))
            {
                kinds[index] = TAPE_INT;
                data[index] = value;
            }
            else
            {
                const uint8_t nk = front_lex_number(F, q, length, data + index);
                kinds[index] = nk;
                num_kinds_or |= nk;
            }
        }
    }
    front_kinds_or |= num_kinds_or;
    // The tokens the resolution must look at: already recorded inline by front_lex_names_text in the common case,
    // falling back to a full kinds[] scan only when a non-name front token (e.g. TAPE_FRONT_UNTAKEN) was emitted.
    if (!line_mode && (front_kinds_or & 0x80u) != 0 && (!inline_hits || (num_kinds_or & 0x80u) != 0))
    {
        uint32_t hit_count = inline_hits ? saved_hit_count : sink->hit_count;
        for (uint32_t i = first; i < count; i += 64)
        {
            const uint64_t valid = _bzhi_u64(~UINT64_C(0), count - i < 64u ? count - i : 64u);
            const uint64_t own = (uint64_t)_mm512_movepi8_mask(_mm512_loadu_si512(kinds + i)) & valid;
            hit_count = front_places_append(sink->hits, hit_count, own, i);
        }
        sink->hit_count = hit_count;
    }
    cursor->cur = p;
    if (!line_mode)
    {
        cursor->fresh_at = p;
        cursor->fresh = carry.fresh != 0;
    }
    sink->count = count;
    sink->record_count = record_count;
    return F->bailed ? FRONT_STOP_BAIL : stop;
}

// After a #pragma GCC poison (#4248), the names a file's text gave a sink from `first` on: one that the pragma poisoned
// is clang's error wherever it is read from a file (code, a directive's line, a macro's body or arguments, another
// pragma), though not where a macro defined before the pragma expands to it, whose body this doesn't read again.
static __attribute__((noinline, cold)) void front_poison_scan(TapeFront* F, const FrontSink* sink, uint32_t first)
{
    for (uint32_t i = first; i < sink->count && !F->bailed; i += 1)
    {
        const bool name = sink->kinds[i] == TAPE_IDENT || sink->kinds[i] == TAPE_FRONT_MACRO;
        for (uint32_t k = 0; k < F->poison_count && name; k += 1)
        {
            if (sink->data[i] == F->poison[k])
            {
                front_bail(F, "a name #pragma GCC poison poisoned, read from a file after the pragma (clang's error)");
            }
        }
    }
}

// The lexers' rare way (#4248): the word lists grown to the sink's room, the step lexed by a copy of the core of its
// own (no call back into the lexers: no recursion), and its tokens scanned where a name is poisoned. F->word_bound,
// the lexers' one test of that room, is the lists' capacity, or 0 before the first call and once a name is poisoned,
// so that every call comes here: no test on the common way for the poison.
static __attribute__((noinline, cold)) FrontStop front_lex_rare(TapeFront* F, FrontSink* sink, FrontCursor* cursor, bool line_mode, uint32_t budget)
{
    const uint32_t first = sink->count;
    FrontStop stop = FRONT_STOP_BAIL;
    if (front_words_reserve(F, sink->capacity + BUSTER_FRONT_SLACK))
    {
        F->word_bound = F->poison_count != 0 ? 0u : F->word_capacity;
        stop = front_lex_core(F, sink, cursor, line_mode, budget);
    }
    if (F->poison_count != 0)
    {
        front_poison_scan(F, sink, first);
    }
    return stop;
}

// A segment of text into an arbitrary sink (F->raw, or directly into F->tape for macro-free zero-copy segments, #3743).
// The word lists' room is tested against F->word_bound: a call past it, or every call once a name is poisoned, takes
// the rare way.
static __attribute__((noinline)) FrontStop front_lex_text_into(TapeFront* F, FrontSink* sink, FrontCursor* cursor, uint32_t budget)
{
    const uint32_t clock = front_clock(BUSTER_FRONT_CLOCK_LEX);
    const FrontStop stop = sink->capacity + BUSTER_FRONT_SLACK <= F->word_bound ? front_lex_core(F, sink, cursor, false, budget) : front_lex_rare(F, sink, cursor, false, budget);
    (void)front_clock(clock);
    return stop;
}

static inline FrontStop front_lex_text(TapeFront* F, FrontCursor* cursor, uint32_t budget)
{
    return front_lex_text_into(F, &F->raw, cursor, budget);
}

// The rest of a directive's line into the line sink (emptied first), whatever its length. The word lists' room is
// tested against F->word_bound, as front_lex_text_into's: a line that grows the sink grows them too, so that only a
// first step takes the rare way where no name is poisoned.
static __attribute__((noinline)) FrontStop front_lex_line(TapeFront* F, FrontSink* sink, FrontCursor* cursor)
{
    FrontStop stop = FRONT_STOP_BUDGET;
    sink->count = 0;
    sink->record_count = 0;
    sink->hit_count = 0;
    while (stop == FRONT_STOP_BUDGET)
    {
        stop = sink->capacity + BUSTER_FRONT_SLACK <= F->word_bound ? front_lex_core(F, sink, cursor, true, sink->capacity) : front_lex_rare(F, sink, cursor, true, sink->capacity);
        if (stop == FRONT_STOP_BUDGET && !(front_sink_reserve(F, sink, sink->capacity + 1u) && front_words_reserve(F, sink->capacity + BUSTER_FRONT_SLACK)))
        {
            stop = FRONT_STOP_BAIL;
        }
    }
    // The line's own punctuators' codes become their kinds.
    for (uint32_t i = 0; i < sink->count; i += 1)
    {
        const uint8_t kind = sink->kinds[i];
        sink->kinds[i] = kind == BUSTER_FRONT_CODE_HASH ? TAPE_FRONT_HASH : kind == BUSTER_FRONT_CODE_PASTE ? TAPE_FRONT_PASTE : kind;
    }
    return stop;
}

// The last record whose first token is at or before `index`: the hint's record or one of the two after it when the
// ask is rising (the common case), else a binary search over the records' firsts, so a backward ask costs log n.
static uint32_t front_record_of(const FrontSink* sink, uint32_t hint, uint32_t index)
{
    uint32_t lo = 0;
    uint32_t hi = sink->record_count;
    if (hint < sink->record_count && sink->records[hint].first > index)
    {
        hi = hint;
    }
    else if (hint < sink->record_count)
    {
        // A rising ask's record is the hint's or the next one: probe the next one before searching.
        const uint32_t next = hint + 1u;
        const bool has_next = next < sink->record_count;
        lo = has_next && sink->records[next].first <= index ? next : hint;
        hi = has_next && sink->records[next].first > index ? next : sink->record_count;
    }
    // Invariant: records[lo].first <= index (or lo is 0 with none before it) and hi is 0 or past the last such record.
    while (hi - lo > 1u)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (sink->records[mid].first <= index)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

// Where token `index` of a sink starts in the text. The hint is the record last found; a backward ask is a search.
static uint32_t front_position(const FrontSink* sink, uint32_t* hint, uint32_t index)
{
    const uint32_t r = front_record_of(sink, *hint, index);
    *hint = r;
    const FrontRecord* const record = sink->records + r;
    return record->text + (uint32_t)_tzcnt_u64(_pdep_u64(UINT64_C(1) << (index - record->first), record->starts));
}

// Whether white space (or a comment) lies before the token at `offset`.
static inline bool front_space_before(const TapeFront* F, uint32_t offset)
{
    const uint8_t* at = F->text + offset;
    // A spliced line's end is nothing: what lies before its backslash counts.
    while (at[-1] == '\n' && (at[-2] == '\\' || (at[-2] == '\r' && at[-3] == '\\')))
    {
        at -= at[-2] == '\\' ? 2 : 3;
    }
    return front_is_space(at[-1]) || (at[-1] == '/' && at[-2] == '*');
}

// A token's place for __LINE__: its first byte, or the backslash of a spliced line's end right before it (the token
// starts there for clang).
static inline uint32_t front_line_place(const TapeFront* F, uint32_t offset)
{
    const uint8_t* at = F->text + offset;
    while (at[-1] == '\n' && (at[-2] == '\\' || (at[-2] == '\r' && at[-3] == '\\')))
    {
        at -= at[-2] == '\\' ? 2 : 3;
    }
    return (uint32_t)(at - F->text);
}

// ---------------------------------------------------------------------------------------------------------------------
// A directive's tokens, with their places: the line sink's (or a paste's) as the expansion's lists have them.

static bool front_line_tokens_into(TapeFront* F, const FrontSink* sink, FrontTok** toks, uint32_t* capacity, uint32_t* count)
{
    const bool ok = front_reserve(F, toks, capacity, 0, sink->count, sizeof(FrontTok), 0);
    uint32_t n = 0;
    for (uint32_t r = 0; ok && r < sink->record_count; r += 1)
    {
        uint64_t starts = sink->records[r].starts;
        while (starts != 0)
        {
            const uint32_t offset = sink->records[r].text + (uint32_t)_tzcnt_u64(starts);
            (*toks)[n] = (FrontTok){ .data = sink->data[n], .spell = offset, .kind = sink->kinds[n], .flags = (uint8_t)(BUSTER_FRONT_TOK_SOURCE | (front_space_before(F, offset) ? BUSTER_FRONT_TOK_SPACE : 0)) };
            n += 1;
            starts = _blsr_u64(starts);
        }
    }
    *count = ok ? n : 0;
    return ok;
}

static bool front_line_tokens(TapeFront* F, const FrontSink* sink)
{
    return front_line_tokens_into(F, sink, &F->line_toks, &F->line_tok_capacity, &F->line_tok_count);
}

// ---------------------------------------------------------------------------------------------------------------------
// Spellings. A token's spelling is in the text at its `spell`: its length is read back from there, whatever the lexer
// made of the token (a name the lookup replaced is still spelled as it was written).

static uint32_t front_spelling_length(const TapeFront* F, uint32_t spell)
{
    const uint8_t* const q = F->text + spell;
    const uint8_t* r = q;
    const uint8_t c = *q;
    if ((F->classes[c] & 0xe0u) == BUSTER_FRONT_CODE_LETTER)
    {
        while ((F->classes[*r] & BUSTER_FRONT_CODE_LETTER) != 0)
        {
            r += 1;
        }
        // An encoding prefix and its literal are one token.
        const uint32_t word = (uint32_t)(r - q);
        const bool prefixed = (*r == '"' || *r == '\'') && front_encoding_prefix(F, q, word, *r);
        if (prefixed)
        {
            const uint8_t quote = *r;
            r += 1;
            while (*r != quote && *r != 0)
            {
                r += *r == '\\' ? 2 : 1;
            }
            r += 1;
        }
    }
    else if (front_is_digit(c) || (c == '.' && front_is_digit(q[1])))
    {
        r = front_number_end(F, q);
    }
    else if (c == '"' || c == '\'')
    {
        r += 1;
        while (*r != c && *r != 0)
        {
            r += *r == '\\' ? 2 : 1;
        }
        r += 1;
    }
    else
    {
        const uint8_t b = q[1];
        const uint8_t d = q[2];
        uint32_t length = 1;
        if ((c == '.' && b == '.' && d == '.') || ((c == '<' || c == '>') && b == c && d == '='))
        {
            length = 3;
        }
        else if ((c == '-' && b == '>') || (b == c && (c == '+' || c == '-' || c == '<' || c == '>' || c == '&' || c == '|' || c == '#')) ||
                 (b == '=' && (c == '*' || c == '/' || c == '%' || c == '+' || c == '-' || c == '&' || c == '^' || c == '|' || c == '<' || c == '>' || c == '=' || c == '!')))
        {
            length = 2;
        }
        r += length;
    }
    return (uint32_t)(r - q);
}

// Text the front writes itself (a paste's, a stringification's, a builtin's value): pieces of a chunk of the heap,
// each followed by zero bytes, so a piece can be lexed where it lies.
static uint8_t* front_scratch(TapeFront* F, uint32_t bytes)
{
    uint8_t* result = NULL;
    if ((uint64_t)bytes + BUSTER_FRONT_TEXT_PAD > F->scratch_left)
    {
        const uint32_t size = bytes + BUSTER_FRONT_TEXT_PAD > (UINT32_C(1) << 15) ? bytes + BUSTER_FRONT_TEXT_PAD : UINT32_C(1) << 15;
        const uint32_t offset = bytes < (UINT32_C(1) << 28) ? front_text_alloc(F, size) : 0;
#if BUSTER_TAPE_CACHE
        if (offset != 0 && F->lane_cache != NULL)
        {
            // A lane's heap holds an earlier unit's bytes (#4687): a piece is lexed up to the zero after it, so
            // __LINE__'s digits would run on into a stale number.
            memset(F->text + offset, 0, size);
        }
#endif
        F->scratch = offset;
        F->scratch_left = offset != 0 ? size : 0;
    }
    if (F->scratch != 0)
    {
        result = F->text + F->scratch;
        F->scratch += bytes + 2u;
        F->scratch_left -= bytes + 2u;
    }
    else
    {
        front_bail(F, "the front's memory is spent");
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Macros.

// The macro named `id`, or 0: a lazy one's body unread (front_macro_use reads it).
static inline uint32_t front_macro_of(const TapeFront* F, uint32_t id)
{
    return id < F->macro_of_capacity ? F->macro_of[id] : 0;
}

static inline TapeIdentMeta* front_meta(TapeFront* F, uint32_t id)
{
    return F->tape->idents.slots + F->tape->idents.slot_of[id];
}

static bool front_body_reserve(TapeFront* F, uint32_t extra)
{
    const uint64_t wanted = (uint64_t)F->body_count + extra;
    bool ok = true;
    if (wanted > F->body_capacity)
    {
        uint32_t capacity = F->body_capacity;
        ok = front_reserve(F, &F->body_kinds, &capacity, F->body_count, wanted, 1, 64);
        capacity = F->body_capacity;
        ok = ok && front_reserve(F, &F->body_flags, &capacity, F->body_count, wanted, 1, 64);
        capacity = F->body_capacity;
        ok = ok && front_reserve(F, &F->body_data, &capacity, F->body_count, wanted, 4, 16);
        capacity = F->body_capacity;
        ok = ok && front_reserve(F, &F->body_spell, &capacity, F->body_count, wanted, 4, 16);
        if (ok)
        {
            F->body_capacity = capacity;
        }
    }
    return ok;
}

static inline __attribute__((always_inline)) void front_macro_bloom_set(TapeFront* F, uint32_t hash)
{
    const uint32_t b0 = hash & 32767u;
    const uint32_t b1 = (hash >> 15) & 32767u;
    F->macro_bloom[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
    F->macro_bloom[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
}

static inline __attribute__((always_inline)) bool front_macro_bloom_may_have(const TapeFront* F, uint32_t hash)
{
    const uint32_t b0 = hash & 32767u;
    const uint32_t b1 = (hash >> 15) & 32767u;
    return (((F->macro_bloom[b0 >> 6] >> (b0 & 63u)) & (F->macro_bloom[b1 >> 6] >> (b1 & 63u))) & 1u) != 0;
}

static inline __attribute__((always_inline)) void front_macro_bloom_add_id(TapeFront* F, uint32_t id)
{
    const TapeIdents* const idents = &F->tape->idents;
    const TapeIdentMeta* const m = idents->slots + idents->slot_of[id];
    const uint32_t h = tape_ident_slot_hash(idents, m);
    front_macro_bloom_set(F, h);
}

static __attribute__((noinline, cold)) void front_macro_bloom_sync(TapeFront* F)
{
    if (F->macro_bloom == NULL)
    {
        F->macro_bloom = (uint64_t*)front_heap_zero(F, 512u * sizeof(uint64_t), 64);
    }
    if (F->macro_bloom != NULL)
    {
        if (!F->macro_bloom_keywords_done)
        {
            for (uint32_t kid = 1u; kid <= F->keyword_count; kid += 1u)
            {
                front_macro_bloom_add_id(F, kid);
            }
            for (uint32_t m = 1u; m < F->macro_count; m += 1u)
            {
                const uint32_t mid = F->macros[m].ident;
                if (mid != 0 && mid < F->macro_of_capacity && F->macro_of[mid] == m)
                {
                    front_macro_bloom_add_id(F, mid);
                }
            }
            F->macro_bloom_keywords_done = true;
        }
        for (uint32_t i = F->macro_bloom_synced; i < F->macro_log_count; i += 1u)
        {
            if (F->macro_log[i].new_m != 0)
            {
                front_macro_bloom_add_id(F, F->macro_log[i].id);
            }
        }
        F->macro_bloom_synced = F->macro_log_count;
    }
}

static __attribute__((noinline, cold)) bool front_macro_log_grow(TapeFront* F, uint32_t id)
{
    const uint32_t ids = F->tape->idents.count + 1u;
    const uint32_t want_head = ids > id + 1u ? ids : id + 1u;
    return (F->macro_log_count < F->macro_log_capacity || front_reserve(F, &F->macro_log, &F->macro_log_capacity, F->macro_log_count, (uint64_t)F->macro_log_count + 1u, sizeof(FrontMacroLog), 0)) &&
           (id < F->macro_log_head_capacity || front_reserve_zero(F, &F->macro_log_head, &F->macro_log_head_capacity, F->macro_log_head_capacity, want_head, 4, 0));
}

static inline __attribute__((always_inline)) void front_macro_log_push_ex(TapeFront* F, uint32_t id, uint32_t old_m, uint32_t new_m, bool has_hash, uint32_t name_hash)
{
#if !BUSTER_TAPE_VARIANT
    if (__builtin_expect(id <= F->keyword_count && id < 256u, 0))
    {
        const uint64_t bit = UINT64_C(1) << (id & 63u);
        if (new_m != 0)
        {
            F->kw_macro_bits[id >> 6] |= bit;
        }
        else
        {
            F->kw_macro_bits[id >> 6] &= ~bit;
        }
    }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    if (F->lane_cache != NULL && new_m != 0)
    {
        const uint32_t mh = has_hash ? name_hash : tape_ident_slot_hash(&F->tape->idents, F->tape->idents.slots + F->tape->idents.slot_of[id]);
        front_active_macro_bloom_set(F, mh);
    }
    if (__builtin_expect(F->hrec_active, 0))
    {
        front_hrec_write(F, id, old_m, new_m);
    }
#else
    (void)has_hash;
    (void)name_hash;
#endif
#else
    (void)has_hash;
    (void)name_hash;
#endif
    if (__builtin_expect(F->tape->raw_funcs_count != 0, 0))
    {
        if (__builtin_expect(F->macro_log_count < F->macro_log_capacity && id < F->macro_log_head_capacity, 1) || front_macro_log_grow(F, id))
        {
            const uint32_t idx = F->macro_log_count + 1u;
            const uint32_t prev = F->macro_log_head[id];
            F->macro_log[F->macro_log_count] = (FrontMacroLog){ .id = id, .old_m = old_m, .new_m = new_m, .prev = prev };
            F->macro_log_count = idx;
            F->macro_log_head[id] = idx;
        }
    }
}

static inline __attribute__((always_inline)) void front_macro_log_push(TapeFront* F, uint32_t id, uint32_t old_m, uint32_t new_m)
{
    front_macro_log_push_ex(F, id, old_m, new_m, false, 0u);
}

// A macro's record for `id`, defined: the slot says what the lexer emits for the name from now on. Inlined, so that the
// record is written where it stands: copied from the caller's struct, its 32-byte loads waited on the struct's own
// narrower stores (88% of the function's cycles in a unit of system headers, #3743).
// Direct TapeSlot variant of front_macro_add: avoids 3 redundant slot_of[id] -> slots[...] indirections (#3743).
static inline __attribute__((always_inline)) uint32_t front_macro_add_slot_ex(TapeFront* F, TapeSlot* slot, const FrontMacro* macro, bool has_hash, uint32_t name_hash)
{
    uint32_t index = 0;
    const uint32_t id = slot->id;
    const uint32_t ids = F->tape->idents.count + 1u;
    if (front_reserve(F, &F->macros, &F->macro_capacity, F->macro_count, (uint64_t)F->macro_count + 1u, sizeof(FrontMacro), 0) &&
        front_reserve_zero(F, &F->macro_of, &F->macro_of_capacity, F->macro_of_capacity, ids > id + 1u ? ids : id + 1u, 4, 0))
    {
        index = F->macro_count;
        F->macro_count += 1;
        F->macros[index] = *macro;
        F->macros[index].ident = id;
        F->macros[index].saved_kind = slot->kind;
        const uint32_t old_m = F->macro_of[id];
        F->macro_of[id] = index;
        front_macro_log_push_ex(F, id, old_m, index, has_hash, name_hash);
        F->epoch += (slot->flags & BUSTER_FRONT_SLOT_CACHED) != 0 ? 1u : 0u;
        slot->flags |= BUSTER_FRONT_SLOT_MACRO;
        slot->kind = TAPE_FRONT_MACRO;
        slot->data = id;
    }
    return index;
}

static inline __attribute__((always_inline)) uint32_t front_macro_add_slot(TapeFront* F, TapeSlot* slot, const FrontMacro* macro)
{
    return front_macro_add_slot_ex(F, slot, macro, false, 0u);
}

static inline __attribute__((always_inline)) uint32_t front_macro_add(TapeFront* F, uint32_t id, const FrontMacro* macro)
{
    return front_macro_add_slot(F, front_meta(F, id), macro);
}

static inline uint32_t front_predef_hash(const uint8_t* text, uint32_t length)
{
    uint64_t h = 0xcbf29ce484222325ULL ^ (uint64_t)length;
    if (__builtin_expect(length <= 32u, 1))
    {
        const __m256i v = _mm256_maskz_loadu_epi8((__mmask32)_bzhi_u32(UINT32_MAX, length), text);
        const __m128i lo = _mm256_castsi256_si128(v);
        const __m128i hi = _mm256_extracti128_si256(v, 1);
        h = _mm_crc32_u64(h, (uint64_t)_mm_cvtsi128_si64(lo));
        h = _mm_crc32_u64(h, (uint64_t)_mm_extract_epi64(lo, 1));
        h = _mm_crc32_u64(h, (uint64_t)_mm_cvtsi128_si64(hi));
        h = _mm_crc32_u64(h, (uint64_t)_mm_extract_epi64(hi, 1));
    }
    else
    {
        uint32_t i = 0;
        while (i + 8u <= length)
        {
            uint64_t w;
            memcpy(&w, text + i, 8);
            h = _mm_crc32_u64(h, w);
            i += 8u;
        }
        while (i < length)
        {
            h = _mm_crc32_u8((uint32_t)h, text[i]);
            i += 1u;
        }
    }
    return ((uint32_t)h * 0x9e3779b1u) | 2u;
}

static uint32_t front_info_add(TapeFront* F, const uint8_t* path, uint32_t length, uint32_t directory, uint32_t name_offset, bool system);
static void front_sys_note(TapeFront* F);

static void front_predef_bind_entry(TapeFront* F, uint32_t id, uint32_t rel_off, uint32_t name_len)
{
    const uint8_t* const line = F->predef_src + rel_off;
    const uint8_t* const src_end = F->predef_src + F->predef_src_len;
    const uint8_t* p = line + name_len;
    const bool is_func = *p == '(';
    bool simple_int = false;
    uint32_t int_val = 0;
    const uint8_t* val_ptr = NULL;
    uint32_t val_len = 0;
    if (!is_func && (*p == ' ' || *p == '\t'))
    {
        while (*p == ' ' || *p == '\t')
        {
            p += 1;
        }
        val_ptr = p;
        if (*p >= '0' && *p <= '9')
        {
            const uint8_t* q = p;
            uint64_t acc = 0;
            while (*q >= '0' && *q <= '9' && acc <= INT32_MAX)
            {
                acc = acc * 10u + (uint64_t)(*q - '0');
                q += 1;
            }
            const uint32_t dlen = (uint32_t)(q - p);
            while (*q == ' ' || *q == '\t')
            {
                q += 1;
            }
            if (*q == '\n' && dlen > 0 && dlen <= 10u && (p[0] != '0' || dlen == 1u) && acc <= (uint64_t)INT32_MAX)
            {
                simple_int = true;
                int_val = (uint32_t)acc;
                val_len = dlen;
            }
        }
    }
    const uint32_t ids = F->tape->idents.count + 1u;
    if (front_reserve(F, &F->macros, &F->macro_capacity, F->macro_count, (uint64_t)F->macro_count + 1u, sizeof(FrontMacro), 0) &&
        front_reserve_zero(F, &F->macro_of, &F->macro_of_capacity, F->macro_of_capacity, ids > id + 1u ? ids : id + 1u, 4, 0))
    {
        const uint32_t index = F->macro_count;
        F->macro_count += 1;
        TapeIdentMeta* const meta = front_meta(F, id);
        const uint8_t saved_kind = tape_ident_kind(&F->tape->idents, id);
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
        if (F->lane_cache != NULL)
        {
            // A header record's "must be undefined" is tested against the active macros' bloom (#4686): a predefined
            // name bound here, not through the macro log (`unix`, `linux`: no underscore, so no lazy flag), is one.
            front_active_macro_bloom_set(F, tape_ident_slot_hash(&F->tape->idents, F->tape->idents.slots + F->tape->idents.slot_of[id]));
        }
#endif
        if (simple_int && front_body_reserve(F, (uint64_t)F->body_count + 1u))
        {
            // Store spelling bytes in F->heap (or persistent lane cache text pool) so front_spelling_same works.
            uint8_t* sp = NULL;
#if BUSTER_TAPE_CACHE
            if (F->lane_cache != NULL && val_len <= 16u)
            {
                uint8_t tmp[24];
                memcpy(tmp, val_ptr, val_len);
                tmp[val_len] = ' ';
                tmp[val_len + 1u] = '\0';
                const uint32_t poff = tape_cache_text_pool_add(F->lane_cache, tmp, val_len + 2u);
                if (poff != 0)
                {
                    sp = F->text + poff;
                }
            }
#endif
            if (sp == NULL)
            {
                sp = (uint8_t*)front_heap(F, (uint64_t)val_len + 2u, 1);
                if (sp != NULL)
                {
                    memcpy(sp, val_ptr, val_len);
                    sp[val_len] = ' ';
                    sp[val_len + 1u] = '\0';
                }
            }
            if (sp != NULL)
            {
                const uint32_t b = F->body_count;
                F->body_count = b + 1u;
                F->body_kinds[b] = TAPE_INT;
                F->body_data[b] = int_val;
                F->body_spell[b] = (uint32_t)(sp - F->text);
                F->body_flags[b] = BUSTER_FRONT_TOK_SPACE;
                F->macros[index] = (FrontMacro){ .body = b, .body_count = 1, .ident = id, .saved_kind = saved_kind, .flags = BUSTER_FRONT_MACRO_SIMPLE };
                F->macro_of[id] = index;
                meta->flags |= BUSTER_FRONT_SLOT_MACRO;
                tape_ident_set_token(&F->tape->idents, id, TAPE_INT, int_val);
            }
        }
        else
        {
            // Copy just this one line (plus 64B zero padding) into F->heap (or persistent cache pool) so front_macro_read can lex it from F->text.
            const uint8_t* const nl = (const uint8_t*)memchr(line, '\n', (size_t)(src_end - line));
            const uint32_t line_len = nl != NULL ? (uint32_t)(nl - line) + 1u : (uint32_t)(src_end - line);
            uint8_t* lcopy = NULL;
#if BUSTER_TAPE_CACHE
            if (F->lane_cache != NULL && line_len <= 4096u)
            {
                const uint32_t poff = tape_cache_text_pool_add(F->lane_cache, line, line_len);
                if (poff != 0)
                {
                    lcopy = F->text + poff;
                }
            }
#endif
            if (lcopy == NULL)
            {
                lcopy = (uint8_t*)front_heap(F, (uint64_t)line_len + BUSTER_FRONT_TEXT_PAD, 16);
                if (lcopy != NULL)
                {
                    memcpy(lcopy, line, line_len);
                    memset(lcopy + line_len, 0, BUSTER_FRONT_TEXT_PAD);
                }
            }
            if (lcopy != NULL)
            {
                if (F->predef_info == UINT32_MAX)
                {
                    F->predef_info = front_info_add(F, (const uint8_t*)"<built-in>", 10, UINT32_MAX, 0, true);
                }
                if (F->predef_info != UINT32_MAX)
                {
                    // Set info span to cover all copied predef lines in F->heap.
                    const uint32_t loff = (uint32_t)(lcopy - F->text);
                    if (F->infos[F->predef_info].loaded == 0)
                    {
                        F->infos[F->predef_info].text = loff;
                        F->infos[F->predef_info].text_length = line_len;
                        F->infos[F->predef_info].loaded = 1;
                    }
                    else
                    {
                        const uint32_t end_off = loff + line_len;
                        if (end_off > F->infos[F->predef_info].text + F->infos[F->predef_info].text_length)
                        {
                            F->infos[F->predef_info].text_length = end_off - F->infos[F->predef_info].text;
                        }
                    }
                    F->macros[index] = (FrontMacro){ .body = loff, .parameters = F->predef_info, .ident = id, .saved_kind = saved_kind,
                                                     .flags = (uint8_t)((is_func ? BUSTER_FRONT_MACRO_FUNCTION : 0u) | BUSTER_FRONT_MACRO_LAZY) };
                    F->macro_of[id] = index;
                    meta->flags |= BUSTER_FRONT_SLOT_MACRO;
                    tape_ident_set_token(&F->tape->idents, id, TAPE_FRONT_MACRO, id);
                }
            }
        }
    }
}

static __attribute__((noinline, cold)) const TapeSlot* front_predef_find_or_activate(TapeFront* F, const uint8_t* text, uint32_t length)
{
    const TapeSlot* result = NULL;
    if (length == 19u && memcmp(text, "__FLT_EVAL_METHOD__", 19u) == 0 && F->predef_flt_eval != UINT32_MAX)
    {
        TapeSlot* const s = tape_intern_slot(&F->tape->idents, text, length);
        if (s != NULL)
        {
            const uint32_t id = s->id;
            front_predef_activate(F, id, text, length);
            result = F->tape->idents.slots + F->tape->idents.slot_of[id];
        }
    }
    else if (length <= 255u && F->predef_slots != NULL)
    {
        const uint32_t h = front_predef_hash(text, length);
        FrontPredefSlot* const slots = F->predef_slots;
        const uint8_t* const base = F->predef_src;
        uint32_t at = h & BUSTER_FRONT_PREDEF_MASK;
        bool probing = true;
        while (probing)
        {
            const uint32_t sh = slots[at].hash;
            if (sh == 0)
            {
                probing = false;
            }
            else if (sh == h && (slots[at].info >> 24) == length && memcmp(base + (slots[at].info & 0xffffffu), text, length) == 0)
            {
                const uint32_t rel_off = slots[at].info & 0xffffffu;
                TapeSlot* const s = tape_intern_slot(&F->tape->idents, text, length);
                if (s != NULL)
                {
                    const uint32_t id = s->id;
                    slots[at].hash = 1u;
                    front_predef_bind_entry(F, id, rel_off, length);
                    result = F->tape->idents.slots + F->tape->idents.slot_of[id];
                }
                probing = false;
            }
            else
            {
                at = (at + 1u) & BUSTER_FRONT_PREDEF_MASK;
            }
        }
    }
    return result;
}

static __attribute__((noinline, cold)) void front_predef_activate(TapeFront* F, uint32_t id, const uint8_t* text, uint32_t length)
{
    if (length == 19u && memcmp(text, "__FLT_EVAL_METHOD__", 19u) == 0 && F->predef_flt_eval != UINT32_MAX)
    {
        const uint32_t eval_val = F->predef_flt_eval;
        F->predef_flt_eval = UINT32_MAX;
        const uint32_t ids = F->tape->idents.count + 1u;
        if (front_reserve(F, &F->macros, &F->macro_capacity, F->macro_count, (uint64_t)F->macro_count + 1u, sizeof(FrontMacro), 0) &&
            front_reserve_zero(F, &F->macro_of, &F->macro_of_capacity, F->macro_of_capacity, ids > id + 1u ? ids : id + 1u, 4, 0) &&
            front_body_reserve(F, (uint64_t)F->body_count + 1u))
        {
            char buf[16];
            const int n = snprintf(buf, sizeof(buf), "%u ", eval_val);
            uint8_t* sp = NULL;
#if BUSTER_TAPE_CACHE
            if (n > 0 && F->lane_cache != NULL)
            {
                const uint32_t poff = tape_cache_text_pool_add(F->lane_cache, (const uint8_t*)buf, (uint32_t)n + 1u);
                if (poff != 0)
                {
                    sp = F->text + poff;
                }
            }
#endif
            if (sp == NULL && n > 0)
            {
                sp = (uint8_t*)front_heap(F, (uint64_t)n + 1u, 1);
                if (sp != NULL)
                {
                    memcpy(sp, buf, (size_t)n + 1u);
                }
            }
            if (sp != NULL)
            {
                const uint32_t index = F->macro_count;
                F->macro_count += 1;
                const uint32_t b = F->body_count;
                F->body_count = b + 1u;
                F->body_kinds[b] = TAPE_INT;
                F->body_data[b] = eval_val;
                F->body_spell[b] = (uint32_t)(sp - F->text);
                F->body_flags[b] = BUSTER_FRONT_TOK_SPACE;
                TapeIdentMeta* const meta = front_meta(F, id);
                const uint8_t saved_kind = tape_ident_kind(&F->tape->idents, id);
                F->macros[index] = (FrontMacro){ .body = b, .body_count = 1, .ident = id, .saved_kind = saved_kind, .flags = BUSTER_FRONT_MACRO_SIMPLE };
                F->macro_of[id] = index;
                meta->flags |= BUSTER_FRONT_SLOT_MACRO;
                tape_ident_set_token(&F->tape->idents, id, TAPE_INT, eval_val);
            }
        }
    }
    else if (length <= 255u && F->predef_slots != NULL)
    {
        const uint32_t h = front_predef_hash(text, length);
        FrontPredefSlot* const slots = F->predef_slots;
        const uint8_t* const base = F->predef_src;
        uint32_t at = h & BUSTER_FRONT_PREDEF_MASK;
        bool probing = true;
        while (probing)
        {
            const uint32_t sh = slots[at].hash;
            if (sh == 0)
            {
                probing = false;
            }
            else if (sh == h && (slots[at].info >> 24) == length && memcmp(base + (slots[at].info & 0xffffffu), text, length) == 0)
            {
                const uint32_t rel_off = slots[at].info & 0xffffffu;
                slots[at].hash = 1u;
                front_predef_bind_entry(F, id, rel_off, length);
                probing = false;
            }
            else
            {
                at = (at + 1u) & BUSTER_FRONT_PREDEF_MASK;
            }
        }
    }
}

// The macros whose whole body is the name `id`, which the lexer replaced by that name itself: `id` is becoming a
// macro, so their uses are expansions again.
static __attribute__((noinline, cold)) void front_unalias(TapeFront* F, uint32_t id)
{
    for (uint32_t m = 1; m < F->macro_count; m += 1)
    {
        FrontMacro* const macro = F->macros + m;
        if ((macro->flags & BUSTER_FRONT_MACRO_SIMPLE) != 0 && front_kind_is_name(F->body_kinds[macro->body]) && F->body_data[macro->body] == id && F->macro_of[macro->ident] == m)
        {
            macro->flags &= (uint8_t)~BUSTER_FRONT_MACRO_SIMPLE;
            tape_ident_set_token(&F->tape->idents, macro->ident, TAPE_FRONT_MACRO, macro->ident);
        }
    }
}

static bool front_spelling_same(const TapeFront* F, uint32_t a, uint32_t b)
{
    const uint32_t length = front_spelling_length(F, a);
    return length == front_spelling_length(F, b) && memcmp(F->text + a, F->text + b, length) == 0;
}

static void front_undefine(TapeFront* F, uint32_t id);

static inline bool front_loc_ident_cont(uint8_t c)
{
    return (uint8_t)((c | 0x20u) - 'a') < 26u || (uint8_t)(c - '0') < 10u || c == '_' || c == '$';
}

static inline bool front_loc_match_word(const uint8_t* base, const uint8_t* p, const uint8_t* limit, const char* word, uint32_t wlen)
{
    return p + wlen <= limit && memcmp(p, word, wlen) == 0 &&
           (p == base || !front_loc_ident_cont(p[-1])) &&
           (p + wlen == limit || !front_loc_ident_cont(p[wlen]));
}

static bool front_loc_is_builtin_word(const uint8_t* base, const uint8_t* p, const uint8_t* limit)
{
    return front_loc_match_word(base, p, limit, "__COUNTER__", 11) ||
           front_loc_match_word(base, p, limit, "__LINE__", 8) ||
           front_loc_match_word(base, p, limit, "__FILE__", 8) ||
           front_loc_match_word(base, p, limit, "__BASE_FILE__", 13) ||
           front_loc_match_word(base, p, limit, "__FILE_NAME__", 13) ||
           front_loc_match_word(base, p, limit, "__INCLUDE_LEVEL__", 17) ||
           front_loc_match_word(base, p, limit, "__TIMESTAMP__", 13) ||
           front_loc_match_word(base, p, limit, "__DATE__", 8) ||
           front_loc_match_word(base, p, limit, "__TIME__", 8) ||
           front_loc_match_word(base, p, limit, "_Pragma", 7);
}

static inline bool front_loc_is_in(const uint32_t* ids, uint32_t count, uint32_t id)
{
    bool found = false;
    for (uint32_t i = 0; i < count && !found; i += 1)
    {
        found = ids[i] == id;
    }
    return found;
}

static inline bool front_loc_is_builtin_macro(const TapeFront* F, uint32_t id)
{
    const uint32_t m = front_macro_of(F, id);
    return m != 0 && (F->macros[m].flags & BUSTER_FRONT_MACRO_BUILTIN) != 0 &&
           (F->macros[m].body <= FRONT_BUILTIN_UNSUPPORTED || F->macros[m].body == FRONT_BUILTIN_PRAGMA);
}

static inline void front_loc_record_meta(TapeFront* F, uint32_t idx, uint32_t mid)
{
    F->loc_macro_ids[idx] = mid;
    const char* const name = tape_ident_text(&F->tape->idents, mid);
    const uint32_t nlen = tape_ident_length(&F->tape->idents, mid);
    const uint8_t c0 = nlen >= 1u ? (uint8_t)name[0] : 0u;
    const uint8_t c1 = nlen >= 2u ? (uint8_t)name[1] : 0u;
    const uint8_t c2 = nlen >= 3u ? (uint8_t)name[2] : 0u;
    F->loc_macro_c0[idx] = c0;
    F->loc_macro_c1[idx] = c1;
    if (c0 < 0x40u || c0 >= 0x80u)
    {
        F->loc_lut_fallback = 1u;
    }
    else
    {
        const uint8_t gbit = (uint8_t)(1u << (idx & 7u));
        F->loc_lut_c0[c0 - 0x40u] |= gbit;
        if (nlen >= 2u)
        {
            F->loc_lut_c1[c1 & 63u] |= gbit;
        }
        else
        {
            _mm512_storeu_si512(F->loc_lut_c1, _mm512_or_si512(_mm512_loadu_si512(F->loc_lut_c1), _mm512_set1_epi8((char)gbit)));
        }
        if (nlen >= 3u)
        {
            F->loc_lut_c2[c2 & 63u] |= gbit;
        }
        else
        {
            _mm512_storeu_si512(F->loc_lut_c2, _mm512_or_si512(_mm512_loadu_si512(F->loc_lut_c2), _mm512_set1_epi8((char)gbit)));
        }
    }
}

static bool front_loc_macro_mentions_any(const TapeFront* F, const FrontMacro* mc, uint32_t n, bool check_builtins)
{
    bool hit = false;
    const uint32_t* const ids = F->loc_macro_ids;
    if ((mc->flags & BUSTER_FRONT_MACRO_LAZY) != 0)
    {
        const uint8_t* const ls = F->text + mc->body;
        const uint8_t* bs = ls;
        while (*bs == ' ' || *bs == '\t')
        {
            bs += 1;
        }
        while (front_loc_ident_cont(*bs))
        {
            bs += 1;
        }
        // Single-pass AVX-512 line scan over the replacement list (most #define lines fit in 1 chunk!).
        const __m512i v_nl = _mm512_set1_epi8('\n');
        const __m512i v_z = _mm512_setzero_si512();
        const __m512i v_bs = _mm512_set1_epi8('\\');
        const __m512i v_u = _mm512_set1_epi8('_');
        const __m512i v_A = _mm512_set1_epi8('A');
        const __m512i v_25 = _mm512_set1_epi8(25);
        const __m512i v_P = _mm512_set1_epi8('P');
        const uint8_t* p = bs;
        bool scanning = true;
        while (scanning && !hit)
        {
            const __m512i v0 = _mm512_loadu_si512(p);
            const __m512i v1 = _mm512_loadu_si512(p + 1);
            const uint64_t stops = _mm512_cmpeq_epi8_mask(v0, v_nl) | _mm512_cmpeq_epi8_mask(v0, v_z);
            const uint64_t spliced = (_mm512_cmpeq_epi8_mask(v0, v_bs) & _mm512_cmpeq_epi8_mask(v1, v_nl)) << 1;
            const uint64_t real_stop = stops & ~spliced;
            const uint32_t chunk_len = real_stop != 0 ? (uint32_t)_tzcnt_u64(real_stop) : 64u;
            const uint64_t vmask = chunk_len < 64u ? (UINT64_C(1) << chunk_len) - 1u : ~UINT64_C(0);
            const uint8_t* const lim = p + chunk_len;
            if (check_builtins)
            {
                const __m512i v2 = _mm512_loadu_si512(p + 2);
                const uint64_t u0 = _mm512_cmpeq_epi8_mask(v0, v_u);
                const uint64_t u1 = _mm512_cmpeq_epi8_mask(v1, v_u);
                const uint64_t up2 = _mm512_cmple_epu8_mask(_mm512_sub_epi8(v2, v_A), v_25);
                const uint64_t p1 = _mm512_cmpeq_epi8_mask(v1, v_P);
                uint64_t direct = ((u0 & u1 & up2) | (u0 & p1)) & vmask;
                while (direct != 0 && !hit)
                {
                    const uint32_t bit = (uint32_t)_tzcnt_u64(direct);
                    direct &= direct - 1u;
                    hit = front_loc_is_builtin_word(bs, p + bit, lim);
                }
            }
            for (uint32_t k = 0; k < n && !hit; k += 1u)
            {
                uint64_t m = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)F->loc_macro_c0[k])) & vmask;
                if (m != 0 && F->loc_macro_c1[k] != 0)
                {
                    m &= _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8((char)F->loc_macro_c1[k]));
                }
                if (m != 0)
                {
                    const uint32_t tid = ids[k];
                    const char* const word = tape_ident_text(&F->tape->idents, tid);
                    const uint32_t wlen = tape_ident_length(&F->tape->idents, tid);
                    while (m != 0 && !hit)
                    {
                        const uint32_t bit = (uint32_t)_tzcnt_u64(m);
                        m &= m - 1u;
                        hit = front_loc_match_word(bs, p + bit, lim, word, wlen);
                    }
                }
            }
            if (real_stop != 0)
            {
                scanning = false;
            }
            else
            {
                p += 64u;
            }
        }
    }
    else
    {
        for (uint32_t k = 0; k < mc->body_count && !hit; k += 1u)
        {
            if (front_kind_is_name(F->body_kinds[mc->body + k]))
            {
                const uint32_t tid = F->body_data[mc->body + k];
                hit = (check_builtins && front_loc_is_builtin_macro(F, tid)) || front_loc_is_in(ids, n, tid);
            }
        }
    }
    return hit;
}

// Incrementally scan only newly added F->macros[] entries on demand inside front_try_raw_static_fns (#3743).
// Zero instructions on #define outside system-header raw-fn runs; each macro is inspected at most once unless a new
// loc macro is discovered (rare: e.g. assert).
static __attribute__((noinline, cold)) void front_loc_sync(TapeFront* F)
{
    uint32_t start = F->loc_checked_to == 0 ? 1u : F->loc_checked_to;
    const uint32_t end = F->macro_count;
    F->loc_checked_to = end;
    uint32_t n = F->loc_macro_count;
    bool newly_added = false;
    for (uint32_t m = start; m < end && n <= 64u; m += 1u)
    {
        const FrontMacro* const mc = F->macros + m;
        const uint32_t mid = mc->ident;
        if (mid != 0 && F->macro_of[mid] == m && (mc->flags & BUSTER_FRONT_MACRO_BUILTIN) == 0 && !front_loc_is_in(F->loc_macro_ids, n < 64u ? n : 64u, mid))
        {
            if (front_loc_macro_mentions_any(F, mc, n < 64u ? n : 64u, true))
            {
                if (n < 64u)
                {
                    front_loc_record_meta(F, n, mid);
                }
                n += 1u;
                newly_added = true;
            }
        }
    }
    // Only when a brand-new loc macro was discovered, close transitively over earlier active macros (e.g. A->B->__COUNTER__).
    while (newly_added && n <= 64u)
    {
        newly_added = false;
        for (uint32_t m = 1u; m < end && n <= 64u; m += 1u)
        {
            const FrontMacro* const mc = F->macros + m;
            const uint32_t mid = mc->ident;
            if (mid != 0 && F->macro_of[mid] == m && (mc->flags & BUSTER_FRONT_MACRO_BUILTIN) == 0 && !front_loc_is_in(F->loc_macro_ids, n < 64u ? n : 64u, mid))
            {
                if (front_loc_macro_mentions_any(F, mc, n < 64u ? n : 64u, false))
                {
                    if (n < 64u)
                    {
                        front_loc_record_meta(F, n, mid);
                    }
                    n += 1u;
                    newly_added = true;
                }
            }
        }
    }
    F->loc_macro_count = n;
}

// A body of one token that no later definition can change the meaning of, or of one name that is no macro (watched:
// BUSTER_FRONT_SLOT_ALIASED), is what the lexer's lookup gives for the macro's name from now on.
static void front_macro_simplify(TapeFront* F, uint32_t m)
{
    FrontMacro* const macro = F->macros + m;
    const uint32_t id = macro->ident;
    macro->flags &= (uint8_t)~BUSTER_FRONT_MACRO_SIMPLE;
    if ((macro->flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_BUILTIN)) == 0 && macro->body_count == 1)
    {
        const uint8_t kind = F->body_kinds[macro->body];
        const uint32_t data = F->body_data[macro->body];
        const bool name = front_kind_is_name(kind);
        // Not a parenthesis or a comma: an invocation's reading counts those as written, in the raw tokens too.
        const bool constant = BUSTER_TAPE_KIND_INT(kind) || kind == TAPE_NUMBER || kind == TAPE_STRING ||
                              (kind >= TAPE_LPAREN && kind < TAPE_KW_FIRST && kind != TAPE_LPAREN && kind != TAPE_RPAREN && kind != TAPE_COMMA);
        if (constant || (name && (data == id || front_macro_of(F, data) == 0)))
        {
            tape_ident_set_token(&F->tape->idents, id, kind, data);
            macro->flags |= BUSTER_FRONT_MACRO_SIMPLE;
            if (name && data != id)
            {
                front_meta(F, data)->flags |= BUSTER_FRONT_SLOT_ALIASED;
            }
        }
    }
}

// #pragma push_macro("NAME") and pop_macro("NAME"): the name's definition (or its lack of one) kept and given back.
static void front_macro_push(TapeFront* F, uint32_t id)
{
    if (front_reserve(F, &F->pushed, &F->pushed_capacity, F->pushed_count, (uint64_t)F->pushed_count + 2u, 4, 0))
    {
        F->pushed[F->pushed_count] = id;
        F->pushed[F->pushed_count + 1u] = front_macro_of(F, id);
        F->pushed_count += 2;
    }
}

static void front_macro_pop(TapeFront* F, uint32_t id)
{
    uint32_t found = UINT32_MAX;
    for (uint32_t i = F->pushed_count; i >= 2 && found == UINT32_MAX; i -= 2)
    {
        found = F->pushed[i - 2u] == id ? i - 2u : UINT32_MAX;
    }
    if (found == UINT32_MAX)
    {
        front_bail(F, "#pragma pop_macro without its push_macro");
    }
    else
    {
        const uint32_t m = F->pushed[found + 1u];
        memmove(F->pushed + found, F->pushed + found + 2u, (uint64_t)(F->pushed_count - found - 2u) * 4u);
        F->pushed_count -= 2;
        const bool aliased = (front_meta(F, id)->flags & BUSTER_FRONT_SLOT_ALIASED) != 0;
        front_undefine(F, id);
        if (m != 0 && !F->bailed && id < F->macro_of_capacity)
        {
            TapeIdentMeta* const meta = front_meta(F, id);
            F->macro_of[id] = m;
            front_macro_log_push(F, id, 0, m);
            F->epoch += (meta->flags & BUSTER_FRONT_SLOT_CACHED) != 0 ? 1u : 0u;
            meta->flags |= BUSTER_FRONT_SLOT_MACRO;
            tape_ident_set_token(&F->tape->idents, id, TAPE_FRONT_MACRO, id);
            if (aliased)
            {
                front_unalias(F, id);
            }
            front_macro_simplify(F, m);
        }
    }
}

// A lazy object-like macro its read made simple (front_define_from): the raw tokens the lexer wrote since its #define
// name it as a macro, and become its one token, as the lexer writes a simple macro's name, so that a plan or a kept
// expansion takes them as it would have (#3743: math.h's _Mdouble_, defined anew for each precision, sent each
// __MATHCALL_VEC of its segment to the engine). A #define runs with the raw tokens before it resolved
// (front_resolve): those after raw_pos are all the lexer's since. Their hits stay listed; the resolution copies a hit
// that is no longer a macro's name with its run. Sixteen tokens a step.
static void front_raw_simplified(TapeFront* F, uint32_t id)
{
    const uint8_t val_kind = tape_ident_kind(&F->tape->idents, id);
    const uint32_t val_data = tape_ident_data(&F->tape->idents, id);
    uint8_t* const kinds = F->raw.kinds;
    uint32_t* const data = F->raw.data;
    const uint32_t end = F->raw.count;
    const __m512i want = _mm512_set1_epi32((int)id);
    const __m128i macro = _mm_set1_epi8((char)TAPE_FRONT_MACRO);
    for (uint32_t i = F->raw_pos; i < end; i += 16)
    {
        const __mmask16 live = end - i >= 16u ? (__mmask16)0xffffu : (__mmask16)((1u << (end - i)) - 1u);
        const __mmask16 named = _mm512_mask_cmpeq_epi32_mask(live, _mm512_maskz_loadu_epi32(live, data + i), want);
        uint32_t hits = (uint32_t)(named & _mm_mask_cmpeq_epi8_mask(live, _mm_maskz_loadu_epi8(live, kinds + i), macro));
        while (hits != 0)
        {
            const uint32_t at = i + (uint32_t)_tzcnt_u32(hits);
            kinds[at] = val_kind;
            data[at] = val_data;
            hits = _blsr_u32(hits);
        }
    }
}

// #define, from the line's tokens after the directive's name.
// A name's token as a directive's line has it: the name itself, also where it is a macro's.
static bool front_line_word(TapeFront* F, const uint8_t* word, uint32_t length, uint8_t* kind, uint32_t* data)
{
    const TapeSlot* const slot = front_intern_slot(F, word, length);
    if (slot != NULL)
    {
        const uint32_t id = slot->id;
        *data = id;
        *kind = (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0 ? F->macros[F->macro_of[id]].saved_kind : slot->kind;
    }
    return slot != NULL;
}

// The newline that ends a directive's line whose rest, at `q`, is nothing or one comment and then nothing: a block
// comment whose end is among its first 64 bytes with no newline and no backslash before it, or a line comment. NULL
// for any other rest (the line's lexer reads it).
static const uint8_t* front_line_rest(const FrontCursor* cursor, const uint8_t* q)
{
    bool ok = true;
    if (q[0] == '/' && q[1] == '*')
    {
        const __m512i v = _mm512_loadu_si512(q + 2);
        const uint64_t closes = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('*')) & _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(q + 3), _mm512_set1_epi8('/'));
        const uint64_t stops = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n')) | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\')) | _mm512_testn_epi8_mask(v, v);
        ok = closes != 0 && (_blsmsk_u64(closes) & stops) == 0;
        q += 4u + (uint32_t)_tzcnt_u64(closes | (UINT64_C(1) << 59));
        while (*q == ' ' || *q == '\t')
        {
            q += 1;
        }
    }
    else if (q[0] == '/' && q[1] == '/')
    {
        const uint8_t* const line_end = front_line_comment_end(q + 2, cursor->end);
        ok = line_end != NULL;
        q = ok ? line_end : q;
    }
    return ok && *q == '\n' && q < cursor->end ? q : NULL;
}

// A #define of the commonest shape, read without the block lexer: a name, then nothing or one name or number, then
// nothing or one comment that ends on the line. The line's tokens as its lexer would make them and the cursor at the
// line's end, or false with nothing changed (the line's lexer reads every other shape).
static bool front_define_simple(TapeFront* F, FrontCursor* cursor)
{
    const uint8_t* q = cursor->cur;
    while (*q == ' ' || *q == '\t')
    {
        q += 1;
    }
    const uint8_t* const name = q;
    while ((F->classes[*q] & BUSTER_FRONT_CODE_LETTER) != 0)
    {
        q += 1;
    }
    const uint32_t name_length = (uint32_t)(q - name);
    bool ok = name_length != 0 && name != cursor->cur && !front_is_digit(*name) && (*q == ' ' || *q == '\t' || *q == '\n');
    while (*q == ' ' || *q == '\t')
    {
        q += 1;
    }
    const uint8_t* const body = q;
    while ((F->classes[*q] & BUSTER_FRONT_CODE_LETTER) != 0)
    {
        q += 1;
    }
    const uint32_t body_length = (uint32_t)(q - body);
    while (*q == ' ' || *q == '\t')
    {
        q += 1;
    }
    q = ok ? front_line_rest(cursor, q) : NULL;
    ok = q != NULL && front_reserve(F, &F->line_toks, &F->line_tok_capacity, 0, 2, sizeof(FrontTok), 0);
    uint32_t count = 0;
    if (ok)
    {
        const uint8_t flags = BUSTER_FRONT_TOK_SOURCE | BUSTER_FRONT_TOK_SPACE;
        uint8_t body_kind = 0;
        uint32_t body_data = 0;
        if (body_length != 0 && front_is_digit(*body))
        {
            ok = front_number(F, body, &body_kind, &body_data) == body + body_length;
        }
        else if (body_length != 0)
        {
            ok = front_line_word(F, body, body_length, &body_kind, &body_data);
        }
        uint8_t name_kind = 0;
        uint32_t name_data = 0;
        ok = ok && front_line_word(F, name, name_length, &name_kind, &name_data);
        if (ok)
        {
            F->line_toks[0] = (FrontTok){ .data = name_data, .spell = (uint32_t)(name - F->text), .kind = name_kind, .flags = flags };
            F->line_toks[1] = (FrontTok){ .data = body_data, .spell = (uint32_t)(body - F->text), .kind = body_kind, .flags = flags };
            count = body_length != 0 ? 2 : 1;
        }
    }
    if (ok)
    {
        F->line_tok_count = count;
        cursor->cur = q;
    }
    return ok;
}

static uint32_t front_macro_use(TapeFront* F, uint32_t id);

// A macro the language defines (clang's isLanguageDefinedBuiltin, #4691): a `__STDC...` name or __FLT_EVAL_METHOD__ that
// is a macro, outside the predefines' own text, where clang's #define and #undef of it are -Wbuiltin-macro-redefined,
// which -w turns off (a name of the unit's own that starts so leaves too: the front doesn't know which file defined a
// macro).
static bool front_language_macro(TapeFront* F, uint32_t id)
{
    const TapeIdents* const idents = &F->tape->idents;
    const char* const name = tape_ident_text(idents, id);
    const uint32_t length = tape_ident_length(idents, id);
    const FrontFile* const file = F->files + (F->file_depth - 1u);
    const bool predefines = F->file_depth == 0 || (file->synthetic != 0 && file->system != 0);
    const bool language = (length >= 6u && memcmp(name, "__STDC", 6) == 0) || (length == 19u && memcmp(name, "__FLT_EVAL_METHOD__", 19) == 0);
    return language && !predefines && !F->request->quiet && front_macro_of(F, id) != 0;
}

// Whether white space (a blank, a comment) separates the `#` (or `%:`) whose spelling is at `spell` from its parameter
// (#4691): two definitions of a function-like macro that differ only there are clang's -Wmacro-redefined. A line splice
// there is no white space.
static bool front_stringify_spaced(const TapeFront* F, uint32_t spell)
{
    const uint8_t* q = F->text + spell + (F->text[spell] == '%' ? 2u : 1u);
    q += front_splices_at(q);
    return !((F->classes[*q] & BUSTER_FRONT_CODE_LETTER) != 0 || *q == '\\');
}

// A #define from its line's tokens (from the macro's name on). `existing`: the macro the name is now, its body read
// (front_define looks it up, so that nothing here reads a lazy line: this also fills one). `lazy`: 0, or the lazy macro
// whose line the tokens are, read where it is first used: its record is filled where it stands, as the #define would
// have made it then (it was defined where no other definition stood, so there is none to compare).
static void front_define_from(TapeFront* F, FrontTok* const* line, uint32_t n, uint32_t existing, uint32_t lazy)
{
    const FrontTok* toks = *line;
    uint32_t parameter_ids[BUSTER_FRONT_PARAMETERS + 1u];
    uint32_t parameter_count = 0;
    uint8_t flags = 0;
    bool ok = n != 0 && front_kind_is_name(toks[0].kind) && toks[0].data != F->id_defined;
    const uint32_t id = ok ? toks[0].data : 0;
    uint32_t i = 1;
    if (ok && n > 1 && toks[1].kind == TAPE_LPAREN && (toks[1].flags & BUSTER_FRONT_TOK_SPACE) == 0)
    {
        flags |= BUSTER_FRONT_MACRO_FUNCTION;
        i = 2;
        bool listing = !(i < n && toks[i].kind == TAPE_RPAREN);
        while (ok && listing)
        {
            if (i < n && toks[i].kind == TAPE_ELLIPSIS)
            {
                flags |= BUSTER_FRONT_MACRO_VARIADIC;
                parameter_ids[parameter_count] = F->id_va_args;
                parameter_count += 1;
                i += 1;
                listing = false;
            }
            else if (i < n && front_kind_is_name(toks[i].kind) && toks[i].data != F->id_va_args && parameter_count < BUSTER_FRONT_PARAMETERS)
            {
                for (uint32_t k = 0; k < parameter_count; k += 1)
                {
                    ok = ok && parameter_ids[k] != toks[i].data;
                }
                parameter_ids[parameter_count] = toks[i].data;
                parameter_count += 1;
                i += 1;
                if (i < n && toks[i].kind == TAPE_ELLIPSIS)
                {
                    flags |= BUSTER_FRONT_MACRO_VARIADIC | BUSTER_FRONT_MACRO_NAMED_REST;
                    i += 1;
                    listing = false;
                }
                else if (i < n && toks[i].kind == TAPE_COMMA)
                {
                    i += 1;
                }
                else
                {
                    listing = false;
                }
            }
            else
            {
                ok = false;
            }
        }
        ok = ok && i < n && toks[i].kind == TAPE_RPAREN;
        i += 1;
    }
    else if (ok && n > 1 && (toks[1].flags & BUSTER_FRONT_TOK_SPACE) == 0)
    {
        // An object-like macro's body that starts right after its name: C99 wants white space there, and clang says
        // so (-Wc99-extensions, #3820).
        front_bail(F, "an object-like macro's name without white space after it");
    }
    if (!ok)
    {
        front_bail(F, "a #define the front doesn't take");
    }
    else if (existing != 0 && (F->macros[existing].flags & BUSTER_FRONT_MACRO_BUILTIN) != 0)
    {
        front_bail(F, "a builtin macro redefined");
        ok = false;
    }
    else if (existing != 0 && front_language_macro(F, id))
    {
        front_bail(F, "a macro the language defines, redefined (-Wbuiltin-macro-redefined)");
        ok = false;
    }
    const uint32_t body = F->body_count;
    uint32_t count = 0;
    uint32_t plain = 0;
    uint32_t used = 0;
    ok = ok && front_body_reserve(F, n - i + 1u);
    // The tokens may have moved with the line's table; the body's are written past body_count and kept only at the end.
    toks = *line;
    const bool function = (flags & BUSTER_FRONT_MACRO_FUNCTION) != 0;
    while (ok && i < n)
    {
        FrontTok tok = toks[i];
        i += 1;
        if (front_kind_is_name(tok.kind))
        {
            uint32_t parameter = UINT32_MAX;
            for (uint32_t k = 0; k < parameter_count; k += 1)
            {
                parameter = parameter_ids[k] == tok.data ? k : parameter;
            }
            if (parameter != UINT32_MAX)
            {
                tok.kind = TAPE_FRONT_PARAMETER;
                tok.data = parameter;
            }
            else if (tok.data == F->id_va_args || tok.data == F->id_va_opt)
            {
                ok = false;
            }
        }
        else if (tok.kind == TAPE_FRONT_HASH && function)
        {
            // # and its parameter are one body token.
            uint32_t parameter = UINT32_MAX;
            if (i < n && front_kind_is_name(toks[i].kind))
            {
                for (uint32_t k = 0; k < parameter_count; k += 1)
                {
                    parameter = parameter_ids[k] == toks[i].data ? k : parameter;
                }
            }
            ok = parameter != UINT32_MAX;
            tok.kind = TAPE_FRONT_STRINGIFY;
            tok.data = parameter;
            i += 1;
        }
        F->body_kinds[body + count] = tok.kind;
        F->body_flags[body + count] = tok.flags & BUSTER_FRONT_TOK_SPACE;
        // A parenthesis a macro's body writes says so in its data, which a parenthesis in the text has as 0: clang
        // keeps quiet of an == such a parenthesis encloses as a condition (-Wparentheses-equality, #3820). So do && and
        // ||, for -Wconstant-logical-operand.
        F->body_data[body + count] = ((tok.kind == TAPE_LPAREN) | (tok.kind == TAPE_AMPAMP) | (tok.kind == TAPE_PIPEPIPE)) != 0 ? 1u : tok.data;
        F->body_spell[body + count] = tok.spell;
        count += 1;
    }
    ok = ok && (count == 0 || (F->body_kinds[body] != TAPE_FRONT_PASTE && F->body_kinds[body + count - 1u] != TAPE_FRONT_PASTE));
    for (uint32_t k = 0; ok && k < count; k += 1)
    {
        const uint8_t kind = F->body_kinds[body + k];
        if (kind == TAPE_FRONT_PASTE || kind == TAPE_FRONT_STRINGIFY)
        {
            flags |= BUSTER_FRONT_MACRO_PASTES;
        }
        if (kind == TAPE_FRONT_PARAMETER || kind == TAPE_FRONT_STRINGIFY)
        {
            const uint32_t parameter = F->body_data[body + k];
            const uint32_t bit = parameter < 32u ? UINT32_C(1) << parameter : UINT32_MAX;
            const bool pasted = (k != 0 && F->body_kinds[body + k - 1u] == TAPE_FRONT_PASTE) || (k + 1u < count && F->body_kinds[body + k + 1u] == TAPE_FRONT_PASTE);
            used |= bit;
            plain |= kind == TAPE_FRONT_PARAMETER && !pasted ? bit : 0;
        }
    }
    bool add = ok && existing == 0 && lazy == 0;
    if (!ok)
    {
        front_bail(F, "a macro's body the front doesn't take");
    }
    else if (lazy != 0)
    {
        // The lazy record filled: the line's parameters and body, kept as the #define would have kept them.
        if (front_reserve(F, &F->parameter_ids, &F->parameter_capacity, F->parameter_count, (uint64_t)F->parameter_count + parameter_count, 4, 0))
        {
            FrontMacro* const macro = F->macros + lazy;
            memcpy(F->parameter_ids + F->parameter_count, parameter_ids, (uint64_t)parameter_count * 4u);
            macro->body = body;
            macro->body_count = count;
            macro->parameters = F->parameter_count;
            macro->plain = plain;
            macro->used = used;
            macro->parameter_count = (uint8_t)parameter_count;
            macro->flags = (uint8_t)((macro->flags & BUSTER_FRONT_MACRO_DISABLED) | flags);
            F->parameter_count += parameter_count;
            F->body_count = body + count;
            // An object-like macro's one token is what the lexer gives for its name from here on, as its #define
            // would have made it: the body's name is watched from now (a macro defined before is one now too).
            if (!function && !F->in_raw_func)
            {
                front_macro_simplify(F, lazy);
                if ((macro->flags & BUSTER_FRONT_MACRO_SIMPLE) != 0)
                {
                    front_raw_simplified(F, macro->ident);
                }
            }
        }
    }
    else if (existing != 0)
    {
        // A redefinition must say the same: the same parameters, tokens, spellings and white space between them.
        const FrontMacro* const old = F->macros + existing;
        const uint8_t compared = BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_VARIADIC | BUSTER_FRONT_MACRO_NAMED_REST;
        bool same = (old->flags & compared) == (flags & compared) && old->parameter_count == parameter_count && old->body_count == count;
        for (uint32_t k = 0; same && k < parameter_count; k += 1)
        {
            same = F->parameter_ids[old->parameters + k] == parameter_ids[k];
        }
        for (uint32_t k = 0; same && k < count; k += 1)
        {
            const uint8_t kind = F->body_kinds[body + k];
            same = F->body_kinds[old->body + k] == kind && (k == 0 || ((F->body_flags[old->body + k] ^ F->body_flags[body + k]) & BUSTER_FRONT_TOK_SPACE) == 0) &&
                   (kind == TAPE_FRONT_PARAMETER || kind == TAPE_FRONT_STRINGIFY ? F->body_data[old->body + k] == F->body_data[body + k] : front_spelling_same(F, F->body_spell[old->body + k], F->body_spell[body + k])) &&
                   (kind != TAPE_FRONT_STRINGIFY || front_stringify_spaced(F, F->body_spell[old->body + k]) == front_stringify_spaced(F, F->body_spell[body + k]));
        }
        if (!same && F->files[F->file_depth - 1u].system != 0)
        {
            // In a system header another definition is quiet (clang doesn't compare there): the new one stands.
            front_undefine(F, id);
            add = true;
        }
        else if (!same)
        {
            front_bail(F, "a macro redefined");
        }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
        else if (__builtin_expect(F->hrec_active, 0))
        {
            // Identical redefinition of a pre-existing macro: require exact match at replay.
            front_hrec_read_exact(F, id, existing);
        }
#endif
    }
    if (add && front_reserve(F, &F->parameter_ids, &F->parameter_capacity, F->parameter_count, (uint64_t)F->parameter_count + parameter_count, 4, 0))
    {
        memcpy(F->parameter_ids + F->parameter_count, parameter_ids, (uint64_t)parameter_count * 4u);
        const FrontMacro macro = { .body = body, .body_count = count, .parameters = F->parameter_count, .plain = plain, .used = used, .parameter_count = (uint8_t)parameter_count, .flags = flags };
        F->parameter_count += parameter_count;
        F->body_count = body + count;
        const bool aliased = (front_meta(F, id)->flags & BUSTER_FRONT_SLOT_ALIASED) != 0;
        const uint32_t m = front_macro_add(F, id, &macro);
        if (m != 0 && aliased)
        {
            front_unalias(F, id);
        }
        if (m != 0)
        {
            front_macro_simplify(F, m);
        }
    }
}

static void front_define(TapeFront* F)
{
    const FrontTok* const toks = F->line_toks;
    const uint32_t n = F->line_tok_count;
    // The macro the name is now, a lazy one's line read: a redefinition is compared with it.
    const uint32_t existing = n != 0 && front_kind_is_name(toks[0].kind) && toks[0].data != F->id_defined ? front_macro_use(F, toks[0].data) : 0;
    front_define_from(F, &F->line_toks, n, existing, 0);
}

static const uint8_t* front_name_end(const uint8_t* q);

// Fast materialization of simple single-line lazy object-like macros (#define X, #define X 1, #define X Y) without
// calling front_lex_line / front_define_from (#3743). Returns true if materialized directly.
static bool front_macro_read_simple(TapeFront* F, uint32_t m, const FrontCursor* line_cursor)
{
    FrontMacro* const macro = F->macros + m;
    bool handled = false;
    if ((macro->flags & BUSTER_FRONT_MACRO_FUNCTION) == 0)
    {
        const uint8_t* q = line_cursor->cur;
        while (*q == ' ' || *q == '\t')
        {
            q += 1;
        }
        const uint8_t* const name_start = q;
        const bool lead_ok = (uint32_t)((*q | 0x20u) - 'a') < 26u || *q == '_';
        q = lead_ok ? front_name_end(q) : q;
        if (q > name_start && (*q == ' ' || *q == '\t' || *q == '\n'))
        {
            while (*q == ' ' || *q == '\t')
            {
                q += 1;
            }
            const uint8_t* const body = q;
            const uint8_t* after_body = body;
            uint8_t body_kind = 0;
            uint32_t body_data = 0;
            uint32_t body_count = 0;
            bool ok = false;
            if (*body == '\n' || (*body == '/' && (body[1] == '*' || body[1] == '/')))
            {
                const uint8_t* const rest = *body == '\n' && body[-1] == '\\' ? NULL : front_line_rest(line_cursor, body);
                ok = rest != NULL;
                body_count = 0;
            }
            else if ((uint32_t)(*body - '0') < 10u)
            {
                // Plain non-negative decimal integer fitting in int32 (0, 1, 64, 700, 200809, etc.; no leading 0 octal/hex).
                if (*body == '0' && (body[1] == ' ' || body[1] == '\t' || body[1] == '\n' || body[1] == '/'))
                {
                    after_body = body + 1;
                    body_kind = TAPE_INT;
                    body_data = 0;
                    body_count = 1;
                    ok = true;
                }
                else if (*body != '0')
                {
                    uint64_t val = 0;
                    const uint8_t* d = body;
                    while ((uint32_t)(*d - '0') < 10u && val <= (uint64_t)INT32_MAX)
                    {
                        val = val * 10u + (uint64_t)(*d - '0');
                        d += 1;
                    }
                    if (val <= (uint64_t)INT32_MAX && (*d == ' ' || *d == '\t' || *d == '\n' || *d == '/'))
                    {
                        after_body = d;
                        body_kind = TAPE_INT;
                        body_data = (uint32_t)val;
                        body_count = 1;
                        ok = true;
                    }
                }
                if (ok)
                {
                    const uint8_t* r = after_body;
                    while (*r == ' ' || *r == '\t')
                    {
                        r += 1;
                    }
                    const uint8_t* const rest = *r == '\n' && r[-1] == '\\' ? NULL : front_line_rest(line_cursor, r);
                    ok = rest != NULL;
                }
            }
            else if ((uint32_t)((*body | 0x20u) - 'a') < 26u || *body == '_')
            {
                after_body = front_name_end(body);
                const uint32_t blen = (uint32_t)(after_body - body);
                const uint8_t* r = after_body;
                while (*r == ' ' || *r == '\t')
                {
                    r += 1;
                }
                const uint8_t* const rest = blen <= BUSTER_TAPE_IDENT_LENGTH_MAX && (*r == '\n' && r[-1] == '\\' ? false : true) ? front_line_rest(line_cursor, r) : NULL;
                if (rest != NULL && front_line_word(F, body, blen, &body_kind, &body_data) && body_data != F->id_va_args && body_data != F->id_va_opt)
                {
                    body_count = 1;
                    ok = true;
                }
            }
            if (ok && (body_count == 0 || front_body_reserve(F, 1u)))
            {
                const uint32_t body_at = F->body_count;
                if (body_count != 0)
                {
                    F->body_kinds[body_at] = body_kind;
                    F->body_flags[body_at] = BUSTER_FRONT_TOK_SPACE;
                    F->body_data[body_at] = body_data;
                    F->body_spell[body_at] = (uint32_t)(body - F->text);
                    F->body_count = body_at + 1u;
                }
                FrontMacro* const dst = F->macros + m;
                dst->body = body_at;
                dst->body_count = body_count;
                dst->parameters = 0;
                dst->plain = 0;
                dst->used = 0;
                dst->parameter_count = 0;
                dst->flags = (uint8_t)(dst->flags & BUSTER_FRONT_MACRO_DISABLED);
                if (!F->in_raw_func)
                {
                    front_macro_simplify(F, m);
                    if ((dst->flags & BUSTER_FRONT_MACRO_SIMPLE) != 0)
                    {
                        front_raw_simplified(F, dst->ident);
                    }
                }
                handled = true;
            }
        }
    }
    return handled;
}

// A lazy macro's #define line read as its #define would have read it, from the same place in the same text: its
// record is a whole macro's from now on. The line is lexed into lazy_line, apart from the directive line that a use
// may be expanding. Where the front doesn't take the line, the unit leaves and the macro stays lazy, so that each use
// leaves again (a trial's ends, and the use outside it leaves).
static __attribute__((noinline, cold)) void front_macro_read(TapeFront* F, uint32_t m)
{
    const uint32_t clock = front_clock(BUSTER_FRONT_CLOCK_DEFINE);
    const FrontFileInfo* const info = F->infos + F->macros[m].parameters;
    FrontCursor cursor = { .cur = F->text + F->macros[m].body, .end = F->text + info->text + info->text_length, .start = F->text + info->text };
    if (!front_macro_read_simple(F, m, &cursor))
    {
        const bool ok = (F->lazy_line.kinds != NULL || front_sink_init(F, &F->lazy_line, 256, false)) && front_lex_line(F, &F->lazy_line, &cursor) == FRONT_STOP_LINE &&
                        front_line_tokens_into(F, &F->lazy_line, &F->lazy_toks, &F->lazy_tok_capacity, &F->lazy_tok_count);
        if (ok)
        {
            front_define_from(F, &F->lazy_toks, F->lazy_tok_count, 0, m);
        }
        else
        {
            front_bail(F, "a macro's #define line the front can't read again");
        }
    }
    (void)front_clock(clock);
}

// The macro named `id` where its body is wanted (to expand it, to plan it, to compare a redefinition with it): a lazy
// one's line read first. Where only whether a name is a macro matters, front_macro_of.
static uint32_t front_macro_use(TapeFront* F, uint32_t id)
{
    const uint32_t m = front_macro_of(F, id);
#if BUSTER_TAPE_CACHE
    if (__builtin_expect(F->snap_watch_count != 0 && m != 0, 0))
    {
        front_snap_watch_mark(F, id);
    }
#endif
    if (__builtin_expect(m != 0 && (F->macros[m].flags & BUSTER_FRONT_MACRO_LAZY) != 0, 0))
    {
        front_macro_read(F, m);
    }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    if (__builtin_expect(F->hrec_active && m != 0 && !F->bailed, 0))
    {
        front_hrec_read_exact(F, id, m);
    }
#endif
    return m;
}

// A function-like #define whose line can be read where the macro is first used, recorded without reading it: the
// cursor at the line's first byte past `define`. True with the macro defined and the cursor at the line's newline, or
// false with nothing changed (the line is read now, as before).
//
// Reading the line later gives the same macro, since a #define's tokens are its text's (no macro is expanded in a
// body); what a later read can't do is say something where the #define would have. So the line is taken only where
// nothing in it can be what the front or clang says something of: a name of ASCII letters, digits and underscores, a
// `(` right after it, parameters that are distinct such names (no `...`), and a body of such names, numbers, white
// space, spliced lines' ends and the punctuators `()[]{},;+-*<>=!&|^~.:?`. No `#` (a # or ## to check), no `%` (`%:`
// is one), no `/` but a block comment's that closes on the line (front_lazy_line_end), no quote except a final plain string of name bytes, no other backslash, no
// byte past ASCII, no `$`, no `__VA_`, and a newline at its end. And the name must be no macro yet (a redefinition is
// compared now) or a lazy one not read yet (whose line the new one replaces unread), and not `defined`. A number that
// the front doesn't take leaves the unit where the macro is used, and not at all if it isn't: clang says nothing of an
// unused body's numbers either.
// The bytes a lazy macro's line may have (front_define_lazy): ASCII letters, digits and underscores, a space or a
// tab, and the punctuators `()[]{},;+-*<>=!&|^~.:?`. A backslash and a newline are looked at apart.
static const uint8_t front_lazy_bytes[128] __attribute__((aligned(64))) = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0xff, 0xff, 0, 0, 0, 0, 0xff, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0, 0xff, 0xff, 0xff,
    0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0,
};

// Where a block comment that opens at `at` (its `/*`) ends, the byte past its `*/`, where it closes before its line's
// newline and holds only printable ASCII bytes and tabs, and no `/*` (clang says something of that, -Wcomment): NULL
// otherwise. 64 bytes a step (a text's padding is zeros, which end it).
static const uint8_t* front_lazy_comment_end(const uint8_t* at)
{
    const uint8_t* q = at + 2;
    const uint8_t* result = NULL;
    bool scanning = true;
    while (scanning)
    {
        const __m512i v0 = _mm512_loadu_si512(q);
        const __m512i v1 = _mm512_loadu_si512(q + 1);
        const uint64_t star0 = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('*'));
        const uint64_t slash0 = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('/'));
        const uint64_t star1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('*'));
        const uint64_t slash1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('/'));
        const uint64_t printable = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v0, _mm512_set1_epi8(0x20)), _mm512_set1_epi8(0x5f)) | _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('\t'));
        const uint64_t closes = star0 & slash1;
        const uint64_t stops = closes | (slash0 & star1) | ~printable;
        if (stops == 0)
        {
            q += 64;
        }
        else
        {
            const uint32_t at_stop = (uint32_t)_tzcnt_u64(stops);
            result = ((closes >> at_stop) & 1u) != 0 ? q + at_stop + 2u : NULL;
            scanning = false;
        }
    }
    return result;
}

static const uint8_t* front_name_end(const uint8_t* q);

// Where a lazy macro's line ends, from `p`: its first newline that no backslash splices. NULL where a byte before it
// is none of front_lazy_bytes, a backslash isn't a newline's, or `__VA_` is: 64 bytes a step. (A text's padding is
// zeros, which end the scan; the loads past a block read into it.) A block comment that closes on the line is passed
// (front_lazy_comment_end), and the scan goes on after it: a system header's constants have one after their value
// (glibc's elf.h, 3,102 #defines, and X11's keysymdef.h, 2,105: `#define XK_BackSpace 0xff08 /* Back space */`), and
// each was read where it stood (#3743).
static const uint8_t* front_lazy_line_end(const uint8_t* p, bool allow_splices)
{
    const __m512i table_low = _mm512_load_si512(front_lazy_bytes);
    const __m512i table_high = _mm512_load_si512(front_lazy_bytes + 64);
    const uint8_t* result = NULL;
    uint64_t spliced = 0;
    bool scanning = true;
    while (scanning)
    {
        const __m512i v0 = _mm512_loadu_si512(p);
        const __m512i v1 = _mm512_loadu_si512(p + 1);
        const uint64_t ascii = ~_mm512_movepi8_mask(v0);
        const uint64_t allowed = _mm512_test_epi8_mask(_mm512_permutex2var_epi8(table_low, v0, table_high), _mm512_set1_epi8(-1)) & ascii;
        const uint64_t newline = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('\n'));
        const uint64_t backslash = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('\\'));
        const uint64_t before_newline = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('\n'));
        const uint64_t va = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('_')) & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('_')) &
                            _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p + 2), _mm512_set1_epi8('V')) & _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p + 3), _mm512_set1_epi8('A')) &
                            _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p + 4), _mm512_set1_epi8('_'));
        const uint64_t splices = allow_splices ? backslash & before_newline : 0;
        // A newline a splice's backslash stands before (in this block, or as the last block's last byte) isn't the end.
        const uint64_t ends = newline & ~((splices << 1) | spliced);
        const uint64_t bad = (~allowed & ~newline & ~splices) | va;
        const uint64_t first = _blsmsk_u64(ends);
        const uint64_t stop = bad & first & ~ends;
        if (stop != 0)
        {
            // A comment can end before the newline. A final unprefixed string of name bytes is also
            // safe to read at first use (the predefined printf formats are nearly a hundred such lines).
            const uint8_t* const at = p + _tzcnt_u64(stop);
            const uint8_t* const after = at[0] == '/' && at[1] == '*' ? front_lazy_comment_end(at) : NULL;
            if (at[0] == '"' && (at[-1] == ' ' || at[-1] == '\t'))
            {
                const uint8_t* const close = front_name_end(at + 1);
                result = close[0] == '"' && close[1] == '\n' ? close + 1 : NULL;
            }
            scanning = after != NULL;
            p = after;
            spliced = 0;
        }
        else if (ends != 0)
        {
            result = p + _tzcnt_u64(ends);
            scanning = false;
        }
        else
        {
            spliced = splices >> 63;
            p += 64;
        }
    }
    return result;
}

// Where the name at `q` ends: its first byte that is no ASCII letter, digit or underscore, 64 bytes a step (a text's
// padding ends it).
static const uint8_t* front_name_end(const uint8_t* q)
{
    bool scanning = true;
    while (scanning)
    {
        const __m512i v = _mm512_loadu_si512(q);
        const __mmask64 letter = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(_mm512_or_si512(v, _mm512_set1_epi8(0x20)), _mm512_set1_epi8('a')), _mm512_set1_epi8(26));
        const __mmask64 digit = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8('0')), _mm512_set1_epi8(10));
        const uint64_t stops = ~(uint64_t)(letter | digit | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('_')));
        scanning = stops == 0;
        q += scanning ? 64u : (uint32_t)_tzcnt_u64(stops);
    }
    return q;
}

static bool front_define_lazy(TapeFront* F, FrontCursor* cursor)
{
    // Included headers share definitions across units that use different subsets. In a project header defer
    // only a single physical line: a splice can form a reserved name across the newline.
    // The name first, then `(` right after it (a function-like macro) or a space, a tab or
    // the newline (an object-like one, #3743: glext.h's 5,110 constants, which a unit seldom uses). A body right after
    // an object-like macro's name is clang's to warn of, and a splice there would join the name to the next line's
    // bytes: the line is read now then.
    const uint8_t* q = cursor->cur;
    const bool system = F->files[F->file_depth - 1u].system != 0;
    bool ok = system || F->file_depth > 1u;
    while (ok && (*q == ' ' || *q == '\t'))
    {
        q += 1;
    }
    const uint8_t* const name = q;
    ok = ok && ((uint8_t)((*q | 0x20u) - 'a') < 26u || *q == '_');
    const uint8_t* line_end = NULL;
    uint32_t name_length = 0;
    bool function = false;
    if (ok)
    {
        // Fused single 64-byte AVX-512 load: finds both name end and single-line body end in one load (#3743).
        const __m512i v = _mm512_loadu_si512(name);
        const __mmask64 let = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(_mm512_or_si512(v, _mm512_set1_epi8(0x20)), _mm512_set1_epi8('a')), _mm512_set1_epi8(26));
        const __mmask64 dig = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8('0')), _mm512_set1_epi8(10));
        const __mmask64 und = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('_'));
        const uint64_t stops = ~(uint64_t)(let | dig | und);
        q = stops != 0 ? name + (uint32_t)_tzcnt_u64(stops) : front_name_end(name + 64);
        name_length = (uint32_t)(q - name);
        function = *q == '(';
        ok = function || *q == ' ' || *q == '\t' || *q == '\n';
        if (ok && stops != 0)
        {
            const uint64_t nl = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
            if (nl != 0)
            {
                const uint32_t nl_pos = (uint32_t)_tzcnt_u64(nl);
                const uint64_t before_nl = _bzhi_u64(~UINT64_C(0), nl_pos);
                const __m512i tlo = _mm512_load_si512(front_lazy_bytes);
                const __m512i thi = _mm512_load_si512(front_lazy_bytes + 64);
                const uint64_t ascii = ~_mm512_movepi8_mask(v);
                const uint64_t allowed = _mm512_test_epi8_mask(_mm512_permutex2var_epi8(tlo, v, thi), _mm512_set1_epi8(-1)) & ascii;
                const uint64_t v_va = (uint64_t)und & ((uint64_t)und >> 1) & ((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('V')) >> 2);
                if ((((~allowed) | v_va) & before_nl) == 0)
                {
                    line_end = name + nl_pos;
                }
            }
        }
        q += ok && function ? 1u : 0u;
    }
    // Then the whole line's bytes, to its newline (fallback when >64 bytes, or has comment/splice/string).
    if (ok && line_end == NULL)
    {
        line_end = front_lazy_line_end(cursor->cur, system);
    }
    ok = line_end != NULL && line_end < cursor->end;
    // Then a function-like macro's parameters: distinct names to `)`.
    const uint8_t* parameters[BUSTER_FRONT_PARAMETERS];
    uint32_t lengths[BUSTER_FRONT_PARAMETERS];
    uint32_t count = 0;
    bool listing = ok && function;
    while (listing)
    {
        while (*q == ' ' || *q == '\t' || (*q == '\\' && q[1] == '\n'))
        {
            q += *q == '\\' ? 2u : 1u;
        }
        if (*q == ')' && count == 0)
        {
            q += 1;
            listing = false;
        }
        else
        {
            const uint8_t* const parameter = q;
            ok = (uint8_t)((*q | 0x20u) - 'a') < 26u || *q == '_';
            while (ok && ((uint8_t)((*q | 0x20u) - 'a') < 26u || *q == '_' || front_is_digit(*q)))
            {
                q += 1;
            }
            const uint32_t length = (uint32_t)(q - parameter);
            for (uint32_t k = 0; ok && k < count; k += 1)
            {
                ok = lengths[k] != length || memcmp(parameters[k], parameter, length) != 0;
            }
            ok = ok && count < BUSTER_FRONT_PARAMETERS;
            if (ok)
            {
                parameters[count] = parameter;
                lengths[count] = length;
                count += 1;
            }
            while (*q == ' ' || *q == '\t' || (*q == '\\' && q[1] == '\n'))
            {
                q += *q == '\\' ? 2u : 1u;
            }
            ok = ok && (*q == ',' || *q == ')');
            listing = ok && *q == ',';
            q += ok ? 1u : 0u;
        }
    }
    q = line_end;
    TapeSlot* slot = ok ? front_intern_slot(F, name, name_length) : NULL;
    const uint32_t id = slot != NULL ? slot->id : 0;
    // A project header must compare a redefinition even if the old macro has never been used. In a system
    // header the new definition stands quietly, so an unread old line can be replaced without reading it
    // (X11's keysymdef.h defines its 2,000 keys again where a unit includes it twice).
    const uint32_t existing = id != 0 && (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0 ? front_macro_of(F, id) : 0;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    const bool allow_replace = !F->hrec_active && system && (F->macros[existing].flags & BUSTER_FRONT_MACRO_LAZY) != 0;
#else
    const bool allow_replace = system && (F->macros[existing].flags & BUSTER_FRONT_MACRO_LAZY) != 0;
#endif
    ok = id != 0 && id != F->id_defined && (existing == 0 || allow_replace);
    if (ok && existing != 0)
    {
        front_undefine(F, id);
    }
    if (ok)
    {
        const FrontMacro macro = { .body = (uint32_t)(cursor->cur - F->text), .parameters = F->files[F->file_depth - 1u].info, .flags = (uint8_t)((function ? BUSTER_FRONT_MACRO_FUNCTION : 0u) | BUSTER_FRONT_MACRO_LAZY) };
        const bool aliased = (slot->flags & BUSTER_FRONT_SLOT_ALIASED) != 0;
        ok = front_macro_add_slot(F, slot, &macro) != 0;
        if (ok && aliased)
        {
            front_unalias(F, id);
        }
        cursor->cur = q;
    }
    return ok;
}

// Data-parallel 32-wide batched lazy #define processor for consecutive single-line object-like #defines in headers
// (<bits/syscall.h>, <errno.h>, <elf.h>, <keysymdef.h>, <glext.h>, SQLite/Lua/RAD headers): scans up to 32 lines in
// one AVX-512 pass, batch-hashes with 4-wide 512-bit VAESENC4, prefetches all 32 TapeSlot pairs into L1D simultaneously
// to hide L2/L3 latency behind Zen 5's MSHRs, reserves F->macros once, and writes directly through TapeSlot* (#3743).
static __attribute__((noinline)) bool front_define_lazy_batch(TapeFront* F, FrontCursor* cursor)
{
    const FrontFile* const file = F->files + (F->file_depth - 1u);
    const bool system = file->system != 0;
    bool handled = false;
    if (system || F->file_depth > 1u)
    {
        const uint8_t* const text = F->text;
        const uint8_t* const end = cursor->end;
        const uint32_t info = file->info;
        const __m512i tlo = _mm512_load_si512(front_lazy_bytes);
        const __m512i thi = _mm512_load_si512(front_lazy_bytes + 64);
        const __m512i v_sp = _mm512_set1_epi8(0x20);
        const __m512i v_a = _mm512_set1_epi8('a');
        const __m512i v_26 = _mm512_set1_epi8(26);
        const __m512i v_0 = _mm512_set1_epi8('0');
        const __m512i v_10 = _mm512_set1_epi8(10);
        const __m512i v_und = _mm512_set1_epi8('_');
        const __m512i v_nl = _mm512_set1_epi8('\n');
        const __m512i v_V = _mm512_set1_epi8('V');
        const __m512i v_neg1 = _mm512_set1_epi8(-1);
        const uint8_t* b_cur[32];
        const uint8_t* b_name[32];
        const uint8_t* b_end[32];
        uint32_t b_len[32];
        __m128i b_key[32];
        uint32_t b_hash[32];
        uint32_t n = 0;
        const uint8_t* cur = cursor->cur;
        bool collecting = true;
        while (collecting && n < 32u)
        {
            const uint8_t* q = cur;
            while (*q == ' ' || *q == '\t')
            {
                q += 1;
            }
            const uint8_t* const name = q;
            bool line_ok = ((uint8_t)((*q | 0x20u) - 'a') < 26u || *q == '_');
            const uint8_t* line_end = NULL;
            uint32_t name_len = 0;
            if (line_ok)
            {
                const __m512i v = _mm512_loadu_si512(name);
                const __mmask64 let = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(_mm512_or_si512(v, v_sp), v_a), v_26);
                const __mmask64 dig = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, v_0), v_10);
                const __mmask64 und = _mm512_cmpeq_epi8_mask(v, v_und);
                const uint64_t stops = ~(uint64_t)(let | dig | und);
                const uint64_t nl = _mm512_cmpeq_epi8_mask(v, v_nl);
                if (stops != 0 && nl != 0)
                {
                    name_len = (uint32_t)_tzcnt_u64(stops);
                    const uint8_t sep = name[name_len];
                    const uint32_t nl_pos = (uint32_t)_tzcnt_u64(nl);
                    if (sep == ' ' || sep == '\t' || sep == '\n')
                    {
                        const uint64_t before_nl = _bzhi_u64(~UINT64_C(0), nl_pos);
                        const uint64_t ascii = ~_mm512_movepi8_mask(v);
                        const uint64_t allowed = _mm512_test_epi8_mask(_mm512_permutex2var_epi8(tlo, v, thi), v_neg1) & ascii;
                        const uint64_t v_va = (uint64_t)und & ((uint64_t)und >> 1) & ((uint64_t)_mm512_cmpeq_epi8_mask(v, v_V) >> 2);
                        if ((((~allowed) | v_va) & before_nl) == 0 && name + nl_pos < end)
                        {
                            line_end = name + nl_pos;
                        }
                    }
                }
            }
            if (line_end != NULL)
            {
                b_cur[n] = cur;
                b_name[n] = name;
                b_end[n] = line_end;
                b_len[n] = name_len;
                n += 1u;
                // Peek next consecutive `#define ` / `# define ` line (catches indented glibc `# define` runs, #3743).
                const uint8_t* const nxt = line_end + 1u;
                if (nxt < end && nxt[0] == '#')
                {
                    const uint8_t* np = nxt + 1u;
                    while (*np == ' ' || *np == '\t')
                    {
                        np += 1u;
                    }
                    uint64_t w = 0;
                    memcpy(&w, np, sizeof(w));
                    const uint64_t w7 = w & UINT64_C(0x00ffffffffffffff);
                    if (w7 == UINT64_C(0x0020656e69666564) || w7 == UINT64_C(0x0009656e69666564))
                    {
                        cur = np + 6u;
                    }
                    else
                    {
                        collecting = false;
                    }
                }
                else
                {
                    collecting = false;
                }
            }
            else
            {
                collecting = false;
            }
        }
        if (n >= 2u)
        {
            TapeIdents* const idents = &F->tape->idents;
            TapeSlot* slots = idents->slots;
            const uint8_t* const name_bytes = idents->bytes;
            uint32_t slot_mask = idents->mask;
            const uint32_t pmask = slot_mask & ~1u;
            for (uint32_t j = 0; j < n; j += 1u)
            {
                const __m256i v = tape_ident_first32(b_name[j], b_len[j]);
                const __m128i k0 = _mm256_castsi256_si128(v);
                const uint32_t h = tape_ident_name_hash(v, b_name[j], b_len[j]);
                b_key[j] = k0;
                b_hash[j] = h;
                _mm_prefetch((const char*)(slots + (h & pmask)), _MM_HINT_T0);
            }
            const bool reserved_macros = front_reserve(F, &F->macros, &F->macro_capacity, F->macro_count, (uint64_t)F->macro_count + n, sizeof(FrontMacro), 0) &&
                                         front_reserve_zero(F, &F->macro_of, &F->macro_of_capacity, F->macro_of_capacity, (uint64_t)idents->count + n + 2u, 4, 0);
            const uint8_t predef_active = F->predef_active;
            bool running = reserved_macros;
            for (uint32_t i = 0; i < n && running; i += 1u)
            {
                const uint8_t* const name = b_name[i];
                const uint32_t length = b_len[i];
                const __m128i key = b_key[i];
                const uint32_t hash = b_hash[i];
                const uint32_t prev = idents->count;
                TapeSlot* const pair = slots + (hash & slot_mask & ~1u);
                const uint32_t d0 = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[0].name)) | (pair[0].length ^ length);
                const uint32_t d1 = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[1].name)) | (pair[1].length ^ length);
                TapeSlot* slot = NULL;
                if (d0 == 0 && (length <= 16u || memcmp(name_bytes + pair[0].text + 16u, name + 16u, length - 16u) == 0))
                {
                    slot = pair;
                }
                else if (d1 == 0 && (length <= 16u || memcmp(name_bytes + pair[1].text + 16u, name + 16u, length - 16u) == 0))
                {
                    slot = pair + 1u;
                }
                else
                {
                    slot = tape_intern_slot_slow(idents, hash & slot_mask & ~1u, key, name, length);
                    slots = idents->slots;
                    slot_mask = idents->mask;
                }
                if (__builtin_expect(slot != NULL && slot->id > prev && predef_active != 0 && length >= 2u && name[0] == '_' && front_predef_may_exist(F, name, length), 0))
                {
                    const uint32_t pid = slot->id;
                    front_predef_activate(F, pid, name, length);
                    slot = idents->slots + idents->slot_of[pid];
                    slots = idents->slots;
                    slot_mask = idents->mask;
                }
                const uint32_t id = slot != NULL ? slot->id : 0;
                const uint32_t existing = id != 0 && (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0 ? front_macro_of(F, id) : 0;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
                const bool item_replace = !F->hrec_active && system && (F->macros[existing].flags & BUSTER_FRONT_MACRO_LAZY) != 0;
#else
                const bool item_replace = system && (F->macros[existing].flags & BUSTER_FRONT_MACRO_LAZY) != 0;
#endif
                const bool item_ok = id != 0 && id != F->id_defined && (existing == 0 || item_replace);
                if (item_ok)
                {
                    if (existing != 0)
                    {
                        front_undefine(F, id);
                    }
                    const bool aliased = (slot->flags & BUSTER_FRONT_SLOT_ALIASED) != 0;
                    const uint32_t index = F->macro_count;
                    const bool room = index < F->macro_capacity && id < F->macro_of_capacity;
                    if (__builtin_expect(room, 1))
                    {
                        F->macro_count = index + 1u;
                        F->macros[index] = (FrontMacro){ .body = (uint32_t)(b_cur[i] - text), .parameters = info, .ident = id, .saved_kind = slot->kind, .flags = BUSTER_FRONT_MACRO_LAZY };
                        const uint32_t old_m = F->macro_of[id];
                        F->macro_of[id] = index;
                        front_macro_log_push_ex(F, id, old_m, index, true, hash);
                        F->epoch += (slot->flags & BUSTER_FRONT_SLOT_CACHED) != 0 ? 1u : 0u;
                        slot->flags |= BUSTER_FRONT_SLOT_MACRO;
                        slot->kind = TAPE_FRONT_MACRO;
                        slot->data = id;
                    }
                    else
                    {
                        const FrontMacro macro = { .body = (uint32_t)(b_cur[i] - text), .parameters = info, .flags = BUSTER_FRONT_MACRO_LAZY };
                        running = front_macro_add_slot_ex(F, slot, &macro, true, hash) != 0;
                    }
                    if (running && aliased)
                    {
                        front_unalias(F, id);
                    }
                    if (running)
                    {
                        cursor->cur = b_end[i];
                        handled = true;
                    }
                }
                else
                {
                    running = false;
                }
            }
        }
    }
    return handled;
}

static void front_undefine(TapeFront* F, uint32_t id)
{
    const uint32_t m = front_macro_of(F, id);
    if (m != 0 && (F->macros[m].flags & BUSTER_FRONT_MACRO_BUILTIN) != 0)
    {
        front_bail(F, "a builtin macro undefined");
    }
    else if (m != 0)
    {
        TapeIdentMeta* const meta = front_meta(F, id);
#if BUSTER_TAPE_CACHE
        if (__builtin_expect((meta->flags & BUSTER_FRONT_SLOT_WATCH) != 0, 0))
        {
            front_snap_watch_mark(F, id);
        }
#endif
        meta->flags &= (uint8_t)~BUSTER_FRONT_SLOT_MACRO;
        tape_ident_set_token(&F->tape->idents, id, F->macros[m].saved_kind, id);
        F->macro_of[id] = 0;
        front_macro_log_push(F, id, m, 0);
        F->epoch += (meta->flags & BUSTER_FRONT_SLOT_CACHED) != 0 ? 1u : 0u;
    }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    else if (__builtin_expect(F->hrec_active, 0))
    {
        // An #undef of a name that is no macro changes nothing here, and writes nothing a header's record replays: the
        // record holds only where the name is no macro either (#4686).
        front_hrec_read_exist_id(F, id, false);
    }
#endif
}

// A builtin macro, defined before the unit's first byte.
static bool front_builtin_add(TapeFront* F, const char* name, uint32_t builtin)
{
    const uint32_t id = tape_intern(&F->tape->idents, name, (uint32_t)strlen(name));
    const bool function = builtin >= FRONT_BUILTIN_FIRST_FUNCTION;
    const FrontMacro macro = { .body = builtin, .parameter_count = function ? 1 : 0, .plain = 0, .used = 1,
                               .flags = (uint8_t)(BUSTER_FRONT_MACRO_BUILTIN | (function ? BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_VARIADIC : 0)) };
    return id != 0 && front_macro_add(F, id, &macro) != 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// The expansion engine: the standard's rescanning as a machine with explicit stacks. Contexts are where tokens come
// from (the raw segment at the bottom, lists above it; a macro is disabled while its replacement's list is on the
// stack, and a name read while its macro is disabled is painted for good). Frames are function-like invocations in
// progress: looking for the parenthesis, reading arguments, expanding each argument that the body uses outside # and
// ## above a barrier of its own, then the substitution. Final tokens go to the tape when no frame is open and to obuf
// (an argument's expansion, a directive's line) when one is. When it needs raw tokens the segment doesn't have, the
// engine returns: its caller lexes more (running any directive in between) and calls again.

typedef enum FrontEngineStatus
{
    FRONT_ENGINE_DONE,
    FRONT_ENGINE_NEED_RAW
} FrontEngineStatus;

#define BUSTER_FRONT_RANGE_OBUF 0x80000000u  // an argument's range is in obuf (its expansion), not xbuf
#define BUSTER_FRONT_RANGE_ABSENT 0xffffffffu // the variadic argument wasn't given at all (its count)

static inline bool front_xbuf_reserve(TapeFront* F, uint32_t extra)
{
    return (uint64_t)F->xbuf_count + extra <= F->xbuf_capacity || front_reserve(F, &F->xbuf, &F->xbuf_capacity, F->xbuf_count, (uint64_t)F->xbuf_count + extra, sizeof(FrontTok), 0);
}

static inline bool front_obuf_reserve(TapeFront* F, uint32_t extra)
{
    return (uint64_t)F->obuf_count + extra <= F->obuf_capacity || front_reserve(F, &F->obuf, &F->obuf_capacity, F->obuf_count, (uint64_t)F->obuf_count + extra, sizeof(FrontTok), 0);
}

// The tape's arrays grown for `extra` more tokens: their copies, made rarely, apart from the test every write makes
// (front_tape_reserve, inlined where it's called).
static __attribute__((noinline, cold)) bool front_tape_grow(TapeFront* F, uint32_t extra)
{
    bool ok = false;
    if (F->in_raw_func)
    {
        front_bail(F, "a deferred function expands past its buffer");
    }
    else
    {
        Tape* const tape = F->tape;
        uint32_t capacity = tape->capacity;
        ok = front_reserve(F, &tape->kinds, &capacity, tape->count, (uint64_t)tape->count + extra, 1, BUSTER_FRONT_SLACK);
        capacity = tape->capacity;
        ok = ok && front_reserve(F, &tape->data, &capacity, tape->count, (uint64_t)tape->count + extra, 4, BUSTER_FRONT_SLACK);
#if BUSTER_TAPE_DWARF
        capacity = tape->capacity;
        ok = ok && front_reserve(F, &tape->lines, &capacity, tape->count, (uint64_t)tape->count + extra, 4, BUSTER_FRONT_SLACK);
        capacity = tape->capacity;
        ok = ok && front_reserve(F, &tape->line_files, &capacity, tape->count, (uint64_t)tape->count + extra, 2, BUSTER_FRONT_SLACK);
#endif
#if BUSTER_TAPE_REPORT
        capacity = tape->capacity;
        ok = ok && front_reserve(F, &tape->places, &capacity, tape->count, (uint64_t)tape->count + extra, 4, BUSTER_FRONT_SLACK);
        capacity = tape->capacity;
        ok = ok && front_reserve(F, &tape->origins, &capacity, tape->count, (uint64_t)tape->count + extra, 4, BUSTER_FRONT_SLACK);
#endif
        if (ok)
        {
            tape->capacity = capacity;
        }
    }
    return ok;
}

// The tape's room for `extra` more tokens past `count`: tape->count, or front_resolve's copy of it in a register
// (written through to tape->count, which front_tape_grow reads).
static inline __attribute__((always_inline)) bool front_tape_room(TapeFront* F, uint32_t count, uint32_t extra)
{
    return __builtin_expect((uint64_t)count + extra <= F->tape->capacity, 1) || front_tape_grow(F, extra);
}

static inline __attribute__((always_inline)) bool front_tape_reserve(TapeFront* F, uint32_t extra)
{
    return front_tape_room(F, F->tape->count, extra);
}

// Tokens copied 64 bytes a step, so past their end by less than a step: the tape's arrays, the sinks' and the cache's
// all have that room after what they hold, and every copy is to the tape's end. (A run between two macros is some 20
// tokens: a call of memcpy for each of its two arrays cost more than the copy.) Sixteen tokens or fewer, none
// included, are one store of each array: a table's arguments and runs (Zydis's `ZYDIS_NOTMIN(x)`, #3743), whose two
// loops' setup was most of a copy.
static inline __attribute__((always_inline)) void front_tokens_copy(uint8_t* kinds, uint32_t* data, const uint8_t* from_kinds, const uint32_t* from_data, uint32_t count)
{
    if (count <= 16u)
    {
        _mm_storeu_si128((__m128i*)kinds, _mm_loadu_si128((const __m128i*)from_kinds));
        _mm512_storeu_si512(data, _mm512_loadu_si512(from_data));
    }
    else
    {
        for (uint32_t i = 0; i < count; i += 64)
        {
            _mm512_storeu_si512(kinds + i, _mm512_loadu_si512(from_kinds + i));
        }
        for (uint32_t i = 0; i < count; i += 16)
        {
            _mm512_storeu_si512(data + i, _mm512_loadu_si512(from_data + i));
        }
    }
}

static bool front_context_push(TapeFront* F, uint8_t kind, uint32_t cur, uint32_t end, uint32_t macro, uint8_t space)
{
    const bool ok = front_reserve(F, &F->contexts, &F->context_capacity, F->context_count, (uint64_t)F->context_count + 1u, sizeof(FrontContext), 0);
    if (ok)
    {
        F->contexts[F->context_count] = (FrontContext){ .cur = cur, .end = end, .macro = macro, .end_text = F->current_end, .kind = kind, .space = space };
        F->context_count += 1;
    }
    return ok;
}

// A final token: to the tape, or to the run that is collecting.
static void front_emit(TapeFront* F, const FrontTok* tok)
{
    if (F->frame_count != 0)
    {
        if (front_obuf_reserve(F, 1))
        {
            F->obuf[F->obuf_count] = *tok;
            F->obuf_count += 1;
        }
    }
    else if (tok->kind >= TAPE_FRONT_FIRST)
    {
        front_bail(F, tok->kind == TAPE_FRONT_UNTAKEN ? "a number or literal the front doesn't take" : "a # or ## outside a macro's definition");
    }
    else if (front_tape_reserve(F, 1))
    {
        F->tape->kinds[F->tape->count] = tok->kind;
        F->tape->data[F->tape->count] = tok->data;
        F->tape->count += 1;
    }
}

// Whether the letters at `offset` are an encoding prefix of a literal (L, u, U or u8 before a quote or an apostrophe).
// Such a token is the literal, not a name the lexer's lookup may have replaced, whatever its kind is (#4347: a name
// whose macro's one token is a string literal is a letter-led token too).
static bool front_prefixed_literal(const TapeFront* F, uint32_t offset)
{
    const uint8_t* const q = F->text + offset;
    uint32_t length = 1;
    while ((F->classes[q[length]] & BUSTER_FRONT_CODE_LETTER) != 0)
    {
        length += 1;
    }
    const bool quoted = q[length] == '"' || q[length] == '\'';
    return quoted && front_encoding_prefix(F, q, length, q[length]);
}

// Raw token `index` as the lists have tokens: a macro's name as the name, its place, the white space before it.
static void front_raw_token(TapeFront* F, uint32_t index, FrontTok* tok)
{
    const uint32_t offset = front_position(&F->raw, &F->record_hint, index);
    uint32_t kind = F->raw.kinds[index];
    uint32_t data = F->raw.data[index];
    if (kind == TAPE_FRONT_MACRO)
    {
        const uint32_t m = front_macro_of(F, data);
        kind = m != 0 ? F->macros[m].saved_kind : tape_ident_kind(&F->tape->idents, data);
    }
    else if ((F->classes[F->text[offset]] & 0xe0u) == BUSTER_FRONT_CODE_LETTER && !front_prefixed_literal(F, offset))
    {
        // A name the lexer's lookup may have replaced by its macro's one token: in a list it is the name again, so
        // that # and ## see what was written and an expansion gives the token its body's spelling.
        const uint8_t* const q = F->text + offset;
        uint32_t length = 1;
        while ((F->classes[q[length]] & BUSTER_FRONT_CODE_LETTER) != 0)
        {
            length += 1;
        }
        const uint32_t id = front_intern_id(F, q, length);
        if (id != 0 && (front_meta(F, id)->flags & BUSTER_FRONT_SLOT_MACRO) != 0)
        {
            const uint32_t m = front_macro_of(F, id);
            if (m != 0 && (F->macros[m].flags & BUSTER_FRONT_MACRO_SIMPLE) != 0)
            {
                kind = F->macros[m].saved_kind;
                data = id;
            }
        }
    }
    *tok = (FrontTok){ .data = data, .spell = offset, .kind = (uint8_t)kind, .flags = (uint8_t)(BUSTER_FRONT_TOK_SOURCE | (front_space_before(F, offset) ? BUSTER_FRONT_TOK_SPACE : 0)) };
}

// The digits of a value in decimal, without a leading zero (zero has one digit).
static uint32_t front_decimal_length(uint32_t value)
{
    uint32_t length = 1;
    for (uint32_t rest = value; rest >= 10u; rest /= 10u)
    {
        length += 1u;
    }
    return length;
}

// The decimal digits of a value written into `at`, which holds exactly `length` bytes (see front_decimal_length).
static void front_decimal_write(uint8_t* at, uint32_t length, uint32_t value)
{
    uint32_t rest = value;
    for (uint32_t i = length; i != 0; i -= 1)
    {
        at[i - 1] = (uint8_t)('0' + rest % 10u);
        rest /= 10u;
    }
}

// An integer token whose spelling is the value's decimal digits, written into the scratch text: its offset.
static void front_int_token(TapeFront* F, uint32_t value, uint8_t flags, FrontTok* tok)
{
    const uint32_t length = front_decimal_length(value);
    uint8_t* const at = front_scratch(F, length);
    uint32_t offset = 0;
    if (at != NULL)
    {
        front_decimal_write(at, length, value);
        offset = (uint32_t)(at - F->text);
    }
    *tok = (FrontTok){ .data = value, .spell = offset, .kind = TAPE_INT, .flags = flags };
}

// A string literal made by the front: its entry in the string table and its spelling (quoted, with a backslash before
// each quote and backslash) in the scratch text.
static void front_string_token(TapeFront* F, const uint8_t* bytes, uint32_t length, uint8_t flags, FrontTok* tok)
{
    const uint32_t index = front_string_add(F, bytes, length);
    uint8_t* const at = front_scratch(F, length * 2u + 2u);
    uint32_t offset = 0;
    if (at != NULL)
    {
        uint32_t n = 0;
        at[n] = '"';
        n += 1;
        for (uint32_t i = 0; i < length; i += 1)
        {
            if (bytes[i] == '"' || bytes[i] == '\\')
            {
                at[n] = '\\';
                n += 1;
            }
            at[n] = bytes[i];
            n += 1;
        }
        at[n] = '"';
        offset = (uint32_t)(at - F->text);
    }
    *tok = (FrontTok){ .data = index, .spell = offset, .kind = TAPE_STRING, .flags = flags };
}

// An argument's tokens stringified (C17 6.10.3.2): the new literal's spelling is their spellings, one space where
// white space separated two, a backslash before each quote and backslash of a string literal's or character
// constant's spelling; its bytes are that spelling decoded as any literal's is (so a backslash that was no part of
// a literal starts an escape, or leaves the unit when it starts none).
static void front_stringify(TapeFront* F, uint32_t start, uint32_t count, uint8_t flags, FrontTok* tok)
{
    uint64_t bound = 4;
    for (uint32_t i = 0; i < count; i += 1)
    {
        bound += (uint64_t)front_spelling_length(F, F->xbuf[start + i].spell) * 2u + 1u;
    }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    for (uint32_t i = 0; i < count && __builtin_expect(F->hrec_active, 0); i += 1)
    {
        front_hrec_note_consumed(F, F->xbuf + start + i);
    }
#endif
    uint8_t* const spelled = bound < (UINT64_C(1) << 27) ? front_scratch(F, (uint32_t)bound) : NULL;
    bool ok = spelled != NULL;
    uint32_t n = 0;
    if (ok)
    {
        spelled[n] = '"';
        n += 1;
        for (uint32_t i = 0; i < count; i += 1)
        {
            const FrontTok* const item = F->xbuf + start + i;
            const uint32_t length = front_spelling_length(F, item->spell);
            const uint8_t* const text = F->text + item->spell;
            // A literal, with a prefix or not: its spelling ends at its closing quote.
            const bool literal = length >= 2 && (text[length - 1u] == '"' || text[length - 1u] == '\'');
            if (i != 0 && (item->flags & BUSTER_FRONT_TOK_SPACE) != 0)
            {
                spelled[n] = ' ';
                n += 1;
            }
            for (uint32_t b = 0; b < length; b += 1)
            {
                if (text[b] == '\\' && (text[b + 1u] == '\n' || (text[b + 1u] == '\r' && text[b + 2u] == '\n')))
                {
                    // A line's end spliced inside a literal isn't in its spelling.
                    b += text[b + 1u] == '\n' ? 1u : 2u;
                }
                else
                {
                    if (literal && (text[b] == '"' || text[b] == '\\'))
                    {
                        spelled[n] = '\\';
                        n += 1;
                    }
                    spelled[n] = text[b];
                    n += 1;
                }
            }
        }
        spelled[n] = '"';
        n += 1;
    }
    // The value: the body decoded; a quote in it that no backslash escapes ends the literal early (clang's error).
    uint32_t index = 0;
    if (ok)
    {
        index = front_string_add(F, NULL, n);
        ok = !F->bailed;
    }
    if (ok)
    {
        uint8_t* const out = F->tape->string_bytes + F->tape->strings[index].offset;
        const uint8_t* body = spelled + 1;
        const uint8_t* const close = spelled + n - 1u;
        uint32_t length = 0;
        uint8_t numeric = 0;
        uint8_t spelled_high = 0;
        while (ok && body < close)
        {
            if (*body == '\\')
            {
                body += 1;
                // (A stray backslash spelled as it stood can make one: #define S(x) #x, S(\x61).)
                numeric |= front_escape_unevaluated_refused(*body);
                const int32_t value = body < close ? front_escape(&body, close) : -1;
                ok = value >= 0;
                out[length] = (uint8_t)value;
            }
            else
            {
                ok = *body != '"';
                out[length] = *body;
                spelled_high |= *body;
                body += 1;
            }
            length += 1;
        }
        if (ok && (spelled_high & 0x80u) != 0 && !front_utf8_valid(out, out + length))
        {
            // The string a # spells holds the argument's bytes as written: one that isn't UTF-8 is clang's
            // -Winvalid-source-encoding there too (#4693).
            front_bail(F, "a literal whose bytes aren't UTF-8 (-Winvalid-source-encoding)");
            ok = false;
        }
        else if (ok)
        {
            out[length] = 0;
            F->tape->strings[index].length = length;
            F->tape->strings[index].flags = numeric;
            F->tape->string_bytes_used = F->tape->strings[index].offset + length + 1u;
            *tok = (FrontTok){ .data = index, .spell = (uint32_t)(spelled - F->text), .kind = TAPE_STRING, .flags = flags };
        }
    }
    if (!ok)
    {
        front_bail(F, "a stringification that makes no string literal");
    }
}

// A ## with a parameter's marker, or what an earlier ## made of one, for an operand (a plan's trial): its token is
// made at each use of the plan. Here it is one more marker, with the macros being expanded around it: where the
// token is a macro's name, that macro's kept expansion stands only if it met none of them.
static bool front_paste_later(TapeFront* F, const FrontTok* left, const FrontTok* right, FrontTok* result)
{
    // (A string a # makes at each use, or a __LINE__ or __FILE__, is no operand a plan takes: the use would paste its
    // spelling.)
    const bool strings = (left->kind == TAPE_FRONT_DYNAMIC && (F->dynamics[left->data].flags & BUSTER_FRONT_DYNAMIC_MADE) != 0) ||
                         (right->kind == TAPE_FRONT_DYNAMIC && (F->dynamics[right->data].flags & BUSTER_FRONT_DYNAMIC_MADE) != 0);
    const bool ok = F->dynamic_count < BUSTER_FRONT_DYNAMICS && !strings;
    if (ok)
    {
        uint64_t active = UINT64_C(1) << (F->substituting & 63u);
        for (uint32_t c = 0; c < F->context_count; c += 1)
        {
            if (F->contexts[c].kind == BUSTER_FRONT_CONTEXT_LIST && F->contexts[c].macro != 0)
            {
                active |= UINT64_C(1) << (F->contexts[c].macro & 63u);
            }
        }
        if (left->kind == TAPE_FRONT_DYNAMIC)
        {
            F->dynamics[left->data].flags |= BUSTER_FRONT_DYNAMIC_OPERAND;
        }
        if (right->kind == TAPE_FRONT_DYNAMIC)
        {
            F->dynamics[right->data].flags |= BUSTER_FRONT_DYNAMIC_OPERAND;
        }
        F->dynamics[F->dynamic_count] = (FrontDynamic){ .left = *left, .right = *right, .active = active, .flags = 0 };
        *result = (FrontTok){ .data = F->dynamic_count, .spell = 0, .kind = TAPE_FRONT_DYNAMIC, .flags = (uint8_t)(left->flags & BUSTER_FRONT_TOK_SPACE) };
        F->dynamic_count += 1;
    }
    else
    {
        front_bail(F, strings ? "a ## of a token each use makes in a plan's trial" : "a plan with more pasted tokens than it has room for");
    }
    return ok;
}

// A # of one parameter's marker, for a plan's trial: the string is made at each use from that argument's tokens,
// as front_stringify makes it from the argument's (a use's arguments hold no macro's name, so what the engine
// spells there is that argument as written, however many expansions it passed through: front_plan_use and
// front_plan_use_list check). Here it is one more marker, as a ## with a marker for an operand is. Any other # stops
// the trial.
static void front_stringify_later(TapeFront* F, uint32_t start, uint32_t count, uint8_t flags, FrontTok* tok)
{
    if (count == 1 && F->xbuf[start].kind == TAPE_FRONT_PARAMETER && F->dynamic_count < BUSTER_FRONT_DYNAMICS)
    {
        F->dynamics[F->dynamic_count] = (FrontDynamic){ .left = F->xbuf[start], .right = { 0 }, .active = 0, .flags = BUSTER_FRONT_DYNAMIC_STRING };
        *tok = (FrontTok){ .data = F->dynamic_count, .spell = 0, .kind = TAPE_FRONT_DYNAMIC, .flags = (uint8_t)(flags & BUSTER_FRONT_TOK_SPACE) };
        F->dynamic_count += 1;
    }
    else
    {
        front_bail(F, "a # in a plan's trial");
    }
}

static inline bool front_kind_is_marker(uint32_t kind)
{
    return kind == TAPE_FRONT_PARAMETER || kind == TAPE_FRONT_DYNAMIC;
}

// Two tokens pasted (##): their spellings side by side, lexed again; it must make one token.
static bool front_paste_spellings(TapeFront* F, const FrontTok* left, const FrontTok* right, FrontTok* result)
{
    const uint32_t left_length = front_spelling_length(F, left->spell);
    const uint32_t right_length = front_spelling_length(F, right->spell);
    uint8_t* const at = front_scratch(F, left_length + right_length);
    bool ok = at != NULL;
    if (ok)
    {
        const uint32_t length = left_length + right_length;
        memcpy(at, F->text + left->spell, left_length);
        memcpy(at + left_length, F->text + right->spell, right_length);
        // Most pastes make a name of a name and a name's characters: that one is the table's to find, as a
        // directive's line has a name (front_line_word), without the lexer.
        uint32_t letters = (F->classes[at[0]] & 0xe0u) == BUSTER_FRONT_CODE_LETTER ? 1u : 0u;
        while (letters != 0 && letters < length && (F->classes[at[letters]] & BUSTER_FRONT_CODE_LETTER) != 0)
        {
            letters += 1;
        }
        uint8_t kind = 0;
        uint32_t data = 0;
        if (letters == length && length != 0)
        {
            ok = front_line_word(F, at, length, &kind, &data);
            if (!ok)
            {
                front_bail(F, "the identifier table is full");
            }
        }
        else
        {
            FrontCursor cursor = { .cur = at, .end = at + length, .start = at, .comment_end = NULL };
            const FrontStop stop = front_paste_sink(F) ? front_lex_line(F, &F->paste, &cursor) : FRONT_STOP_BAIL;
            ok = stop == FRONT_STOP_LINE && F->paste.count == 1 && cursor.cur == cursor.end;
            if (ok)
            {
                kind = F->paste.kinds[0];
                data = F->paste.data[0];
            }
            else
            {
                front_bail(F, "a paste that makes no token");
            }
        }
        if (ok)
        {
            *result = (FrontTok){ .data = data, .spell = (uint32_t)(at - F->text), .kind = kind, .flags = (uint8_t)(left->flags & BUSTER_FRONT_TOK_SPACE) };
        }
    }
    return ok;
}

// Two names pasted, the commonest paste (an X-macro list's `E_##NAME`, #3743): each name's spelling is its text in the
// identifier table (the lexer interns a name's bytes as written, and leaves where a splice is inside one), so the
// lengths and the bytes are read there rather than found in the text a byte at a time; and the result, all of it a
// name's bytes, is a name for the table to find (front_paste_spellings' first way). Each name, of 63 bytes or fewer,
// is one store of 64 bytes, zeros past it: the scratch has BUSTER_FRONT_TEXT_PAD zero bytes past what it gives, and
// a spelling ends at the zeros after it.
static bool front_paste_names(TapeFront* F, const TapeIdentMeta* left_meta, const TapeIdentMeta* right_meta, uint8_t flags, FrontTok* result)
{
    const TapeIdents* const idents = &F->tape->idents;
    const uint32_t left_length = left_meta->length;
    const uint32_t right_length = right_meta->length;
    const uint8_t* const left_bytes = idents->bytes + left_meta->text;
    const uint8_t* const right_bytes = idents->bytes + right_meta->text;
    uint8_t* const at = front_scratch(F, left_length + right_length);
    bool ok = at != NULL;
    if (ok)
    {
        _mm512_storeu_si512(at, _mm512_maskz_loadu_epi8(_bzhi_u64(~UINT64_C(0), left_length), left_bytes));
        _mm512_storeu_si512(at + left_length, _mm512_maskz_loadu_epi8(_bzhi_u64(~UINT64_C(0), right_length), right_bytes));
        uint8_t kind = 0;
        uint32_t data = 0;
        ok = front_line_word(F, at, left_length + right_length, &kind, &data);
        if (ok)
        {
            *result = (FrontTok){ .data = data, .spell = (uint32_t)(at - F->text), .kind = kind, .flags = flags };
        }
        else
        {
            front_bail(F, "the identifier table is full");
        }
    }
    return ok;
}

// Two tokens pasted (##): two names by their table's text (front_paste_names), anything else by its spellings.
static bool front_paste(TapeFront* F, const FrontTok* left, const FrontTok* right, FrontTok* result)
{
    const TapeIdents* const idents = &F->tape->idents;
    const bool names = front_kind_is_name(left->kind) && front_kind_is_name(right->kind) && left->data != 0 && right->data != 0;
    const TapeIdentMeta* const left_meta = names ? idents->slots + idents->slot_of[left->data] : NULL;
    const TapeIdentMeta* const right_meta = names ? idents->slots + idents->slot_of[right->data] : NULL;
    const bool short_names = names && left_meta->length < 64u && right_meta->length < 64u;
    const bool ok = short_names ? front_paste_names(F, left_meta, right_meta, (uint8_t)(left->flags & BUSTER_FRONT_TOK_SPACE), result) : front_paste_spellings(F, left, right, result);
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    if (__builtin_expect(F->hrec_active && ok, 0))
    {
        front_hrec_note_consumed(F, left);
        front_hrec_note_consumed(F, right);
        front_hrec_note_consumed(F, result);
    }
#endif
    for (uint32_t k = 0; ok && k < F->poison_count; k += 1)
    {
        // A name a paste makes is read as a file's is (#4692): a poisoned one is clang's error.
        if ((result->kind == TAPE_IDENT || result->kind == TAPE_FRONT_MACRO) && result->data == F->poison[k])
        {
            front_bail(F, "a name #pragma GCC poison poisoned, made by ## after the pragma (clang's error)");
        }
    }
    return ok;
}

// The line `offset` is on in the file being read (the main file's line 1 is its first).
static uint32_t front_line_of(TapeFront* F, uint32_t offset)
{
    FrontFile* const file = F->files + (F->file_depth - 1u);
    const uint8_t* const target = F->text + offset;
    uint32_t line = 0;
    if (target >= file->cursor.start && target <= file->cursor.end)
    {
        if (target < file->line_anchor && file->line_fixed != 0)
        {
            front_bail(F, "__LINE__ before a #line");
        }
        else
        {
            if (target < file->line_anchor)
            {
                file->line_anchor = file->cursor.start;
                file->line_number = 1;
            }
            const __m512i newline = _mm512_set1_epi8('\n');
            const uint8_t* r = file->line_anchor;
            uint32_t lines = file->line_number;
            while (r + 64 <= target)
            {
                lines += (uint32_t)_mm_popcnt_u64(_mm512_cmpeq_epi8_mask(_mm512_loadu_si512(r), newline));
                r += 64;
            }
            lines += (uint32_t)_mm_popcnt_u64(_bzhi_u64(_mm512_cmpeq_epi8_mask(_mm512_loadu_si512(r), newline), (uint32_t)(target - r)));
            file->line_anchor = target;
            file->line_number = lines;
            line = lines;
        }
    }
    else
    {
        front_bail(F, "__LINE__ outside the file being read");
    }
    return line;
}

static const char* front_presumed_name(const TapeFront* F, const FrontFile* file, uint32_t* length)
{
    const FrontFileInfo* const info = F->infos + file->info;
    const char* name = (const char*)(F->names + info->path);
    *length = info->path_length;
    if (file->presumed != 0)
    {
        const TapeString string = F->tape->strings[file->presumed - 1u];
        name = (const char*)(F->tape->string_bytes + string.offset);
        *length = string.length;
    }
    return name;
}

// __FILE__'s token where the file being read is, or __FILE_NAME__'s (`name_only`: its name past the last '/').
static void front_file_token(TapeFront* F, bool name_only, uint8_t flags, FrontTok* tok)
{
    uint32_t length = 0;
    const char* path = front_presumed_name(F, F->files + (F->file_depth - 1u), &length);
    if (name_only)
    {
        for (uint32_t i = length; i > 0; i -= 1)
        {
            if (path[i - 1u] == '/')
            {
                path += i;
                length -= i;
                i = 1;
            }
        }
    }
    front_string_token(F, (const uint8_t*)path, length, flags, tok);
}

// A __LINE__ or __FILE__ of a macro's body, for a plan's trial: its token is made at each use (front_plan_use), as a
// # of a marker's is. Here it is one more marker.
static void front_builtin_later(TapeFront* F, uint32_t flag, uint8_t flags, FrontTok* tok)
{
    if (F->dynamic_count < BUSTER_FRONT_DYNAMICS)
    {
        F->dynamics[F->dynamic_count] = (FrontDynamic){ .left = { 0 }, .right = { 0 }, .active = 0, .flags = flag };
        *tok = (FrontTok){ .data = F->dynamic_count, .spell = 0, .kind = TAPE_FRONT_DYNAMIC, .flags = flags };
        F->dynamic_count += 1;
    }
    else
    {
        front_bail(F, "a plan with more made tokens than it has room for");
    }
}

// An object-like builtin's token.
static void front_builtin_object(TapeFront* F, const FrontMacro* macro, const FrontTok* name)
{
    FrontTok tok = { 0 };
    const uint8_t flags = (uint8_t)(name->flags & BUSTER_FRONT_TOK_SPACE);
    // A builtin's value is its use's: no expansion with one is shared, and a trial stops at it. A plan's trial takes a
    // __LINE__ or __FILE__ of a macro's body for a marker whose token each use makes: glibc's assert has both, and
    // Zydis's ZYAN_ASSERT, assert's, was the engine's at every one of its 475 uses in the RAD Debugger (#3743).
    const bool later = F->planning && (name->flags & BUSTER_FRONT_TOK_SOURCE) == 0 && (macro->body == FRONT_BUILTIN_LINE || macro->body == FRONT_BUILTIN_FILE);
    const uint32_t builtin = F->trial && !later ? FRONT_BUILTIN_UNSUPPORTED : macro->body;
    if (__builtin_expect(F->in_raw_func && builtin <= FRONT_BUILTIN_INCLUDE_LEVEL, 0))
    {
        front_bail(F, "a deferred system-header function read a location or counter builtin");
    }
#if BUSTER_TAPE_CACHE
    if (__builtin_expect(F->snap_capturing, 0))
    {
        if (builtin == FRONT_BUILTIN_COUNTER || builtin == FRONT_BUILTIN_DATE || builtin == FRONT_BUILTIN_TIME || builtin == FRONT_BUILTIN_BASE_FILE ||
            (F->file_depth <= 1u && (builtin == FRONT_BUILTIN_FILE || builtin == FRONT_BUILTIN_FILE_NAME || builtin == FRONT_BUILTIN_LINE)))
        {
            F->snap_tainted = true;
        }
    }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    if (__builtin_expect(F->hrec_active, 0))
    {
        front_hrec_taint(F, "builtin_obj");
    }
#endif
#endif
    switch (builtin)
    {
        case FRONT_BUILTIN_LINE:
        {
            if (later)
            {
                front_builtin_later(F, BUSTER_FRONT_DYNAMIC_LINE, flags, &tok);
            }
            else
            {
                // Written in the text being read: its own line. From a macro's body: the line its expansion ends on.
                front_int_token(F, front_line_of(F, (name->flags & BUSTER_FRONT_TOK_SOURCE) != 0 ? name->spell : F->current_end), flags, &tok);
            }
            break;
        }
        case FRONT_BUILTIN_COUNTER:
        {
            front_int_token(F, F->counter, flags, &tok);
            F->counter += 1;
            break;
        }
        case FRONT_BUILTIN_INCLUDE_LEVEL:
        {
            uint32_t level = 0;
            for (uint32_t i = 0; i < F->file_depth; i += 1)
            {
                level += F->files[i].synthetic == 0;
            }
            front_int_token(F, level != 0 ? level - 1u : 0, flags, &tok);
            break;
        }
        case FRONT_BUILTIN_FILE:
        case FRONT_BUILTIN_FILE_NAME:
        {
            if (later)
            {
                front_builtin_later(F, BUSTER_FRONT_DYNAMIC_FILE, flags, &tok);
            }
            else
            {
                front_file_token(F, macro->body == FRONT_BUILTIN_FILE_NAME, flags, &tok);
            }
            break;
        }
        case FRONT_BUILTIN_BASE_FILE:
        {
            const char* const main_name = tape_request_main_name(F->request);
            front_string_token(F, (const uint8_t*)main_name, (uint32_t)strlen(main_name), flags, &tok);
            break;
        }
        case FRONT_BUILTIN_DATE:
        case FRONT_BUILTIN_TIME:
        {
            // As clang spells them: "Mmm dd yyyy" with the day padded by a space, and "hh:mm:ss"; of SOURCE_DATE_EPOCH's
            // time in UTC where it is set (#4251, the driver checked it), else of the time of day in local time.
            static const char months[12][4] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
            const bool epoch = F->request->source_date_epoch_set != 0;
            const time_t now = epoch ? (time_t)F->request->source_date_epoch : time(NULL);
            struct tm parts;
            char text[32];
            int length = 0;
            if ((epoch ? gmtime_r(&now, &parts) : localtime_r(&now, &parts)) == NULL)
            {
                front_bail(F, "the time of day");
            }
            else if (macro->body == FRONT_BUILTIN_DATE)
            {
                length = snprintf(text, sizeof(text), "%s %2d %d", months[parts.tm_mon % 12], parts.tm_mday, parts.tm_year + 1900);
            }
            else
            {
                length = snprintf(text, sizeof(text), "%02d:%02d:%02d", parts.tm_hour, parts.tm_min, parts.tm_sec);
            }
            front_string_token(F, (const uint8_t*)text, (uint32_t)length, flags, &tok);
            break;
        }
        default:
        {
            front_bail(F, "a builtin macro the front doesn't expand");
            break;
        }
    }
    if (!F->bailed)
    {
        front_emit(F, &tok);
    }
}

static bool front_include_exists(TapeFront* F, const uint8_t* name, uint32_t length, bool angled, bool next);
static void front_pragma_text(TapeFront* F, const uint8_t* bytes, uint32_t length);

// A function-like builtin's value, from its argument as read (xbuf[start .. start + count)).
static void front_builtin_function(TapeFront* F, const FrontMacro* macro, const FrontTok* name, uint32_t start, uint32_t count)
{
    const FrontTok* const args = F->xbuf + start;
    const uint8_t flags = (uint8_t)(name->flags & BUSTER_FRONT_TOK_SPACE);
    uint32_t value = 0;
    bool emits = true;
    if (F->trial)
    {
        // A builtin's value is its use's, and _Pragma acts where it is used: no expansion with one is shared.
        emits = false;
        front_bail(F, "a builtin macro in a trial");
    }
    else if (macro->body == FRONT_BUILTIN_HAS_INCLUDE || macro->body == FRONT_BUILTIN_HAS_INCLUDE_NEXT)
    {
        // A header's name as the line spells it: a string, or everything between < and > with no blank.
        const uint8_t* name_text = NULL;
        uint32_t name_length = 0;
        bool angled = false;
        if (!F->in_line)
        {
            front_bail(F, "__has_include outside a directive");
        }
        else if (count == 1 && args[0].kind == TAPE_STRING && F->text[args[0].spell] == '"')
        {
            name_text = F->text + args[0].spell + 1u;
            name_length = front_spelling_length(F, args[0].spell) - 2u;
        }
        else if (count >= 3 && args[0].kind == TAPE_LT && args[count - 1u].kind == TAPE_GT && args[count - 1u].spell > args[0].spell)
        {
            angled = true;
            name_text = F->text + args[0].spell + 1u;
            name_length = args[count - 1u].spell - args[0].spell - 1u;
            for (uint32_t i = 0; i < name_length; i += 1)
            {
                if (front_is_space(name_text[i]) || name_text[i] == 0)
                {
                    name_text = NULL;
                    i = name_length;
                }
            }
        }
        if (name_text == NULL || name_length == 0)
        {
            front_bail(F, "a __has_include operand the front doesn't take");
        }
        else
        {
            value = front_include_exists(F, name_text, name_length, angled, macro->body == FRONT_BUILTIN_HAS_INCLUDE_NEXT) ? 1u : 0u;
        }
    }
    else if (macro->body == FRONT_BUILTIN_PRAGMA)
    {
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
        if (__builtin_expect(F->hrec_active, 0))
        {
            front_hrec_taint(F, "_Pragma");
        }
#endif
        emits = false;
        if (count == 1 && args[0].kind == TAPE_STRING)
        {
            const TapeString* const string = F->tape->strings + args[0].data;
            front_pragma_text(F, F->tape->string_bytes + string->offset, string->length);
        }
        else
        {
            front_bail(F, "a _Pragma the front doesn't take");
        }
    }
    else
    {
        // A feature query of one name as written, which the driver answers; a name that is a macro is refused, as the
        // older direct path refuses it.
        const uint32_t query = macro->body - FRONT_BUILTIN_QUERY;
        if (count != 1 || !front_kind_is_name(args[0].kind) || front_macro_of(F, args[0].data) != 0 || F->request->feature_query == NULL)
        {
            front_bail(F, "a feature query the front can't answer");
        }
        else
        {
            value = F->request->feature_query(F->request->feature_context, query, (const uint8_t*)tape_ident_text(&F->tape->idents, args[0].data), tape_ident_length(&F->tape->idents, args[0].data));
        }
    }
    if (emits && !F->bailed)
    {
        FrontTok tok;
        front_int_token(F, value, flags, &tok);
        front_emit(F, &tok);
    }
}

// A macro's replacement list pushed for rescanning, the macro disabled while it is read. `frame` has a function-like
// macro's arguments; an object-like macro's body is taken as it is. `end_text`: where the expansion ends in the text.
static void front_substitute(TapeFront* F, uint32_t m, const FrontTok* name, const FrontFrame* frame, uint32_t end_text)
{
    const FrontMacro* const macro = F->macros + m;
    const uint32_t body = macro->body;
    const uint32_t count = macro->body_count;
    const uint32_t out_start = F->xbuf_count;
    bool carry_space = false;   // an argument without tokens had white space before it: the next token takes it
    bool ok = true;
    F->substituting = m;
    if ((macro->flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_PASTES)) == 0)
    {
        ok = front_xbuf_reserve(F, count);
        for (uint32_t k = 0; ok && k < count; k += 1)
        {
            F->xbuf[out_start + k] = (FrontTok){ .data = F->body_data[body + k], .spell = F->body_spell[body + k], .kind = F->body_kinds[body + k], .flags = F->body_flags[body + k] };
        }
        F->xbuf_count += ok ? count : 0;
    }
    else
    {
        const uint32_t variadic = (macro->flags & BUSTER_FRONT_MACRO_VARIADIC) != 0 ? macro->parameter_count - 1u : UINT32_MAX;
        uint32_t pastes = 0;        // ## operators read whose right operand hasn't come
        bool left_empty = false;    // the last item was an argument without tokens before a ##: it takes that ## with it
        bool paste_left_empty = false; // the last ## had such a left operand: the item after it takes the white space it had
        for (uint32_t k = 0; ok && k < count; k += 1)
        {
            const uint8_t kind = F->body_kinds[body + k];
            const uint8_t flags = F->body_flags[body + k];
            const bool next_pastes = k + 1u < count && F->body_kinds[body + k + 1u] == TAPE_FRONT_PASTE;
            const bool pasted = next_pastes || (k != 0 && F->body_kinds[body + k - 1u] == TAPE_FRONT_PASTE);
            if (kind == TAPE_FRONT_PASTE)
            {
                pastes += left_empty ? 0u : 1u;
                paste_left_empty = left_empty;
                left_empty = false;
            }
            else if (kind < TAPE_FRONT_FIRST && pastes == 0 && !(k != 0 && F->body_kinds[body + k - 1u] == TAPE_FRONT_PASTE))
            {
                // A run of the body's tokens that are no parameter, no # and no ##'s right operand, copied as they are,
                // the first with the white space an empty argument before it left: most of a function-like macro's
                // body, whose tokens each went the general way below, a reservation and its tests each (#3743). (A
                // ##'s left operand is copied so there too: the ## takes it from the end of what was made.)
                uint32_t end = k + 1u;
                while (end < count && F->body_kinds[body + end] < TAPE_FRONT_FIRST)
                {
                    end += 1;
                }
                ok = !F->bailed && front_xbuf_reserve(F, end - k);
                if (ok)
                {
                    FrontTok* const out = F->xbuf + F->xbuf_count;
                    for (uint32_t r = k; r < end; r += 1)
                    {
                        out[r - k] = (FrontTok){ .data = F->body_data[body + r], .spell = F->body_spell[body + r], .kind = F->body_kinds[body + r], .flags = F->body_flags[body + r] };
                    }
                    out[0].flags = (uint8_t)(out[0].flags | (carry_space ? BUSTER_FRONT_TOK_SPACE : 0u));
                    carry_space = false;
                    F->xbuf_count += end - k;
                    k = end - 1u;
                }
            }
            else
            {
                // The item: its tokens' place and count. A ## operand is the argument as read, any other as expanded.
                const FrontTok* items = NULL;
                uint32_t item_count = 1;
                FrontTok single;
                uint32_t parameter = UINT32_MAX;
                bool absent = false;
                const bool takes_left_space = paste_left_empty;   // a placemarker on the left: its white space is the result's
                paste_left_empty = false;
                if (kind == TAPE_FRONT_PARAMETER)
                {
                    parameter = F->body_data[body + k];
                    const uint32_t* const range = F->ranges + frame->ranges + ((pasted ? 0u : macro->parameter_count) + parameter) * 2u;
                    absent = F->ranges[frame->ranges + parameter * 2u + 1u] == BUSTER_FRONT_RANGE_ABSENT;
                    item_count = range[1] == BUSTER_FRONT_RANGE_ABSENT ? 0 : range[1];
                }
                else if (kind == TAPE_FRONT_STRINGIFY)
                {
                    const uint32_t* const range = F->ranges + frame->ranges + F->body_data[body + k] * 2u;
                    single = (FrontTok){ 0 };
                    if (F->planning)
                    {
                        // What # gives is its argument's spelling, which a marker doesn't have: a marker alone is a
                        // string each use makes; anything else stops the plan.
                        front_stringify_later(F, range[0], range[1] == BUSTER_FRONT_RANGE_ABSENT ? 0 : range[1], flags, &single);
                    }
                    else
                    {
                        front_stringify(F, range[0], range[1] == BUSTER_FRONT_RANGE_ABSENT ? 0 : range[1], flags, &single);
                    }
                    items = &single;
                }
                else
                {
                    single = (FrontTok){ .data = F->body_data[body + k], .spell = F->body_spell[body + k], .kind = kind, .flags = flags };
                    items = &single;
                }
                ok = ok && !F->bailed && front_xbuf_reserve(F, item_count + 1u);
                if (ok && kind == TAPE_FRONT_PARAMETER)
                {
                    // After the reservation: xbuf, where an argument as read lies, may have moved.
                    const uint32_t* const range = F->ranges + frame->ranges + ((pasted ? 0u : macro->parameter_count) + parameter) * 2u;
                    items = (range[0] & BUSTER_FRONT_RANGE_OBUF) != 0 ? F->obuf + (range[0] & ~BUSTER_FRONT_RANGE_OBUF) : F->xbuf + range[0];
                }
                // GNU's `, ## __VA_ARGS__`: nothing is pasted. Without variable arguments at all the comma goes (in a
                // strict ISO mode only when the macro has a named parameter too); with them, empty or not, it stays.
                const bool comma = ok && pastes == 1 && parameter == variadic && k >= 2 && F->body_kinds[body + k - 1u] == TAPE_FRONT_PASTE && F->body_kinds[body + k - 2u] == TAPE_COMMA &&
                                   F->xbuf_count > out_start && F->xbuf[F->xbuf_count - 1u].kind == TAPE_COMMA;
                uint32_t from = 0;
                if (!ok)
                {
                    // Nothing more is made.
                }
                else if (comma)
                {
                    if (absent && (!F->request->strict_iso || macro->parameter_count >= 2u))
                    {
                        F->xbuf_count -= 1;
                    }
                    pastes = 0;
                }
                else if (item_count == 0)
                {
                    // A placemarker: it takes the ## after it with it, or else the one before it.
                    if (next_pastes)
                    {
                        left_empty = true;
                    }
                    else if (pastes != 0)
                    {
                        pastes -= 1;
                    }
                    // A placemarker on the right takes nothing: the left operand, which the result is, keeps its white space.
                    if (k == 0 || F->body_kinds[body + k - 1u] != TAPE_FRONT_PASTE)
                    {
                        carry_space = carry_space || (flags & BUSTER_FRONT_TOK_SPACE) != 0;
                    }
                }
                else if (pastes != 0)
                {
                    if (pastes > 1 || F->xbuf_count == out_start)
                    {
                        // A ## whose operand is a ## or nothing: clang's error, or a stray ## in its output.
                        front_bail(F, "a ## without its operands");
                        ok = false;
                    }
                    else
                    {
                        FrontTok joined;
                        const FrontTok* const left = F->xbuf + (F->xbuf_count - 1u);
                        ok = F->planning && (front_kind_is_marker(left->kind) || front_kind_is_marker(items->kind)) ? front_paste_later(F, left, items, &joined) : front_paste(F, left, items, &joined);
                        if (ok)
                        {
                            F->xbuf[F->xbuf_count - 1u] = joined;
                        }
                        from = 1;
                        pastes = 0;
                    }
                }
                if (ok && from < item_count)
                {
                    // The item's tokens in one copy; then its first one's white space.
                    FrontTok* const out = F->xbuf + F->xbuf_count;
                    memmove(out, items + from, (size_t)(item_count - from) * sizeof(FrontTok));
                    if (from == 0 && kind == TAPE_FRONT_PARAMETER && !comma)
                    {
                        // An argument's first token has the white space its parameter had in the body. GNU's comma
                        // keeps the argument's own (clang's, gcc's and --no-tape's): the body's space before it goes.
                        out[0].flags = (uint8_t)((out[0].flags & ~BUSTER_FRONT_TOK_SPACE) | (flags & BUSTER_FRONT_TOK_SPACE));
                    }
                    if (from == 0 && takes_left_space)
                    {
                        // A ## with an empty left operand: the result's white space is the placemarker's, not the right one's.
                        out[0].flags = (uint8_t)(out[0].flags & ~BUSTER_FRONT_TOK_SPACE);
                    }
                    out[0].flags = (uint8_t)(out[0].flags | (carry_space ? BUSTER_FRONT_TOK_SPACE : 0u));
                    carry_space = false;
                    F->xbuf_count += item_count - from;
                }
            }
        }
        if (ok && pastes != 0)
        {
            front_bail(F, "a ## without its operands");
            ok = false;
        }
    }
    F->current_end = end_text;
    if (ok && !F->bailed && front_context_push(F, BUSTER_FRONT_CONTEXT_LIST, out_start, F->xbuf_count, m, (name->flags & BUSTER_FRONT_TOK_SPACE) != 0 ? BUSTER_FRONT_FIRST_SPACE : BUSTER_FRONT_FIRST_CLEAR))
    {
        F->contexts[F->context_count - 1u].tail_space = carry_space ? 1 : 0;
        F->macros[m].flags |= BUSTER_FRONT_MACRO_DISABLED;
    }
}

// Whether the next token the contexts would give is a left parenthesis: 1, 0, or 2 when the raw segment must be
// extended to know.
static uint32_t front_peek_paren(TapeFront* F)
{
    uint32_t answer = 0;
    bool looking = true;
    uint32_t depth = F->context_count;
    while (looking && depth != 0)
    {
        const FrontContext* const context = F->contexts + (depth - 1u);
        if (context->kind == BUSTER_FRONT_CONTEXT_LIST)
        {
            if (context->cur < context->end)
            {
                const uint32_t kind = F->xbuf[context->cur].kind;
                if (F->planning && front_kind_is_marker(kind))
                {
                    // What a marker stands for could start with a parenthesis: the plan's trial doesn't know.
                    front_bail(F, "a function-like macro's name before a plan's marker");
                }
                answer = kind == TAPE_LPAREN ? 1 : 0;
                looking = false;
            }
        }
        else if (context->kind == BUSTER_FRONT_CONTEXT_BARRIER)
        {
            if (F->trial && depth == F->trial_barrier)
            {
                // Where the macro is used, a parenthesis could follow: the trial doesn't know.
                front_bail(F, "a function-like macro's name at a trial's end");
            }
            looking = false;
        }
        else if (F->raw_pos < F->raw.count)
        {
            answer = F->raw.kinds[F->raw_pos] == TAPE_LPAREN ? 1 : 0;
            looking = false;
        }
        else
        {
            answer = F->raw_dry ? 0 : 2;
            looking = false;
        }
        depth -= 1;
    }
    return answer;
}

#define BUSTER_FRONT_NEXT_TOKEN 0u
#define BUSTER_FRONT_NEXT_BARRIER 1u
#define BUSTER_FRONT_NEXT_RAW 2u   // the top context is the raw segment

// The next token from the contexts, lists that are spent left on the way (their macros enabled again). The raw
// segment's tokens are the caller's to take.
static uint32_t front_next(TapeFront* F, FrontTok* tok)
{
    uint32_t status = BUSTER_FRONT_NEXT_RAW;
    bool looking = true;
    while (looking)
    {
        FrontContext* const context = F->contexts + (F->context_count - 1u);
        if (context->kind == BUSTER_FRONT_CONTEXT_LIST)
        {
            if (context->cur < context->end)
            {
                *tok = F->xbuf[context->cur];
                context->cur += 1;
                if (context->space != BUSTER_FRONT_FIRST_AS_IS)
                {
                    // A replacement's first token has the white space its macro's name had, not its own.
                    tok->flags = (uint8_t)((tok->flags & ~BUSTER_FRONT_TOK_SPACE) | (context->space == BUSTER_FRONT_FIRST_SPACE ? BUSTER_FRONT_TOK_SPACE : 0));
                    context->space = BUSTER_FRONT_FIRST_AS_IS;
                }
                if (F->pending_space)
                {
                    tok->flags |= BUSTER_FRONT_TOK_SPACE;
                    F->pending_space = false;
                }
                F->current_end = context->end_text;
                status = BUSTER_FRONT_NEXT_TOKEN;
                looking = false;
            }
            else
            {
                if (context->macro != 0)
                {
                    F->macros[context->macro].flags &= (uint8_t)~BUSTER_FRONT_MACRO_DISABLED;
                }
                // A replacement without tokens: the next token has the name's leading space.
                F->pending_space = F->pending_space || context->space == BUSTER_FRONT_FIRST_SPACE || context->tail_space != 0;
                F->context_count -= 1;
            }
        }
        else
        {
            status = context->kind == BUSTER_FRONT_CONTEXT_BARRIER ? BUSTER_FRONT_NEXT_BARRIER : BUSTER_FRONT_NEXT_RAW;
            looking = false;
        }
    }
    return status;
}

static bool front_frame_push(TapeFront* F, uint32_t m, const FrontTok* name, uint8_t state)
{
    const bool ok = front_reserve(F, &F->frames, &F->frame_capacity, F->frame_count, (uint64_t)F->frame_count + 1u, sizeof(FrontFrame), 0);
    if (ok)
    {
        FrontFrame* const frame = F->frames + F->frame_count;
        memset(frame, 0, sizeof(*frame));
        frame->macro = m;
        frame->out_base = F->obuf_count;
        frame->out_start = F->obuf_count;
        frame->state = state;
        frame->ranges = F->range_count;
        if (name != NULL)
        {
            frame->name = *name;
        }
        F->frame_count += 1;
    }
    return ok;
}

#ifdef BUSTER_FRONT_CENSUS
static uint32_t front_census[65536];
#endif

// Whether an object-like macro's first use this epoch is the engine's, with nothing kept yet (BUSTER_FRONT_CACHE_SEEN):
// its body invokes a function-like macro, an expansion the engine makes from plans where it reads the list, and none of
// its kept expansions has been copied at a later use. A body that invokes nothing, as glibc's __THROW, and one whose
// expansion is used again, are kept at once: the engine's first expansion of each, epoch after epoch, cost the small
// units 0.4%.
static bool front_kept_later(const TapeFront* F, uint32_t m)
{
    const FrontMacro* const macro = F->macros + m;
    bool invokes = false;
    for (uint32_t k = 0; macro->copied == 0 && !invokes && k + 1u < macro->body_count; k += 1)
    {
        const uint32_t at = macro->body + k;
        const uint32_t inner = front_kind_is_name(F->body_kinds[at]) && F->body_kinds[at + 1u] == TAPE_LPAREN ? front_macro_of(F, F->body_data[at]) : 0;
        invokes = inner != 0 && (F->macros[inner].flags & BUSTER_FRONT_MACRO_FUNCTION) != 0;
    }
    return invokes;
}

// An object-like macro met where the engine's tokens go straight to the tape (no invocation is collecting them): the
// one token the lexer would have put for it, or the expansion kept for it this epoch when none of the macros that
// expansion met is being expanded now (such a macro's name would be painted here, and wasn't there). Nothing is
// made here, where the engine is at work: a kept expansion is the engine's own run above a barrier, made for a use in
// the text, or for one met here once the text's use is done. True when the macro's tokens are on the tape.
static bool front_engine_kept(TapeFront* F, uint32_t m)
{
    const FrontMacro* const macro = F->macros + m;
    Tape* const tape = F->tape;
    bool done = false;
    if ((macro->flags & BUSTER_FRONT_MACRO_SIMPLE) != 0)
    {
        if (front_tape_reserve(F, 1))
        {
            tape->kinds[tape->count] = tape_ident_kind(&F->tape->idents, macro->ident);
            tape->data[tape->count] = tape_ident_data(&F->tape->idents, macro->ident);
            tape->count += 1;
            done = true;
        }
    }
    else if ((macro->flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_BUILTIN)) == 0 && macro->cache_epoch != F->epoch && front_kept_later(F, m))
    {
        // Its first use this epoch, kept later: the engine substitutes it, and keeps nothing yet.
        F->macros[m].cache_epoch = F->epoch;
        F->macros[m].cache_count = BUSTER_FRONT_CACHE_SEEN;
    }
    else if ((macro->flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_BUILTIN)) == 0 && (macro->cache_epoch != F->epoch || macro->cache_count == BUSTER_FRONT_CACHE_SEEN))
    {
        // None kept this epoch, and used before: the engine substitutes it now, and its expansion is kept once the
        // engine is done with the text's use it is part of (front_expand_hit). A macro used only inside other macros,
        // as the RAD Debugger's rd_regs_lit_init_top is inside rd_cmd (55 uses of rd_regs() each), was substituted
        // every time.
        bool listed = false;
        for (uint32_t i = 0; i < F->kept_wanted_count; i += 1)
        {
            listed = listed || F->kept_wanted[i] == m;
        }
        if (!listed && F->kept_wanted_count < sizeof(F->kept_wanted) / sizeof(F->kept_wanted[0]))
        {
            F->kept_wanted[F->kept_wanted_count] = m;
            F->kept_wanted_count += 1;
        }
    }
    else if ((macro->flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_BUILTIN)) == 0 && macro->cache_count != UINT32_MAX)
    {
        uint64_t active = 0;
        for (uint32_t c = 0; c < F->context_count; c += 1)
        {
            if (F->contexts[c].kind == BUSTER_FRONT_CONTEXT_LIST && F->contexts[c].macro != 0)
            {
                active |= UINT64_C(1) << (F->contexts[c].macro & 63u);
            }
        }
        if ((macro->cache_met & active) == 0 && front_tape_reserve(F, macro->cache_count))
        {
            front_tokens_copy(tape->kinds + tape->count, tape->data + tape->count, F->cache_kinds + macro->cache_start, F->cache_data + macro->cache_start, macro->cache_count);
            tape->count += macro->cache_count;
            F->macros[m].copied = 1;
            done = true;
        }
    }
    return done;
}

// A name that is a macro, met by the engine.
static void front_engine_name(TapeFront* F, FrontTok* tok, uint32_t m)
{
    const FrontMacro* const macro = F->macros + m;
    F->expansions += 1;
    F->trial_met |= UINT64_C(1) << (m & 63u);
    if (F->trial)
    {
        front_meta(F, macro->ident)->flags |= BUSTER_FRONT_SLOT_CACHED;
    }
#ifdef BUSTER_FRONT_CENSUS
    front_census[m < 65536u ? m : 0] += 1;
#endif
    if ((macro->flags & BUSTER_FRONT_MACRO_DISABLED) != 0)
    {
        tok->flags |= BUSTER_FRONT_TOK_NOEXPAND;
        front_emit(F, tok);
    }
    else if (F->frame_count == 0 && !F->trial && front_engine_kept(F, m))
    {
        // (Its tokens went straight to the tape.)
    }
    else if ((macro->flags & BUSTER_FRONT_MACRO_FUNCTION) != 0)
    {
        if (front_frame_push(F, m, tok, BUSTER_FRONT_FRAME_PEEK))
        {
            F->frames[F->frame_count - 1u].end_text = (tok->flags & BUSTER_FRONT_TOK_SOURCE) != 0 ? front_line_place(F, tok->spell) : F->current_end;
        }
    }
    else if ((macro->flags & BUSTER_FRONT_MACRO_BUILTIN) != 0)
    {
        front_builtin_object(F, macro, tok);
    }
    else
    {
        front_substitute(F, m, tok, NULL, (tok->flags & BUSTER_FRONT_TOK_SOURCE) != 0 ? front_line_place(F, tok->spell) : F->current_end);
    }
}

static bool front_engine_plan(TapeFront* F);

// The engine's steps where no frame collects tokens, no trial or plan is being made and no directive's line is read
// (its caller's test): the tokens of the top list that nothing more is done to put on the tape together, a token
// that is no name of a macro (or a painted one) and of none of the front's own kinds going to the tape as it is, its
// white space no longer anyone's; or, where the first token is a name before a parenthesis, the invocation from its
// macro's plan (front_engine_plan). One step for a run, where each token took front_next, the run's tests and
// front_emit: an expansion's tokens are most of what the engine reads (#3743, the RAD Debugger's X-macro lists). True
// when tokens went to the tape.
static bool front_engine_fast(TapeFront* F)
{
    bool moved = false;
    if (F->context_count != 0)
    {
        // Spent lists left first, as front_next leaves them before the token after them: an X-macro list's next entry is
        // then the top list's, for the runs and the plans, where front_next read it for the engine at once.
        while (F->context_count > 1u && F->contexts[F->context_count - 1u].kind == BUSTER_FRONT_CONTEXT_LIST && F->contexts[F->context_count - 1u].cur >= F->contexts[F->context_count - 1u].end)
        {
            const FrontContext* const spent = F->contexts + (F->context_count - 1u);
            if (spent->macro != 0)
            {
                F->macros[spent->macro].flags &= (uint8_t)~BUSTER_FRONT_MACRO_DISABLED;
            }
            F->pending_space = F->pending_space || spent->space == BUSTER_FRONT_FIRST_SPACE || spent->tail_space != 0;
            F->context_count -= 1;
        }
        FrontContext* const context = F->contexts + (F->context_count - 1u);
        const uint32_t start = context->cur;
        uint32_t at = start;
        bool inert = context->kind == BUSTER_FRONT_CONTEXT_LIST;
        while (inert && at < context->end)
        {
            const FrontTok* const tok = F->xbuf + at;
            inert = tok->kind < TAPE_FRONT_FIRST && (!front_kind_is_name(tok->kind) || (tok->flags & BUSTER_FRONT_TOK_NOEXPAND) != 0 || front_macro_of(F, tok->data) == 0);
            at += inert ? 1u : 0u;
        }
        const uint32_t count = at - start;
        if (count != 0 && front_tape_reserve(F, count))
        {
            Tape* const tape = F->tape;
            for (uint32_t i = 0; i < count; i += 1)
            {
                tape->kinds[tape->count + i] = F->xbuf[start + i].kind;
                tape->data[tape->count + i] = F->xbuf[start + i].data;
            }
            tape->count += count;
            context->cur = at;
            context->space = BUSTER_FRONT_FIRST_AS_IS;
            F->pending_space = false;
            F->current_end = context->end_text;
            moved = true;
        }
        else if (count == 0 && context->kind == BUSTER_FRONT_CONTEXT_LIST && at + 1u < context->end && F->xbuf[at + 1u].kind == TAPE_LPAREN && front_kind_is_name(F->xbuf[at].kind))
        {
            moved = front_engine_plan(F);
        }
    }
    return moved;
}

static FrontEngineStatus front_engine(TapeFront* F)
{
    const uint32_t clock = front_clock(BUSTER_FRONT_CLOCK_ENGINE);
    FrontEngineStatus status = FRONT_ENGINE_DONE;
    bool running = true;
    while (running && !F->bailed)
    {
        FrontFrame* frame = F->frame_count != 0 ? F->frames + (F->frame_count - 1u) : NULL;
        if (frame != NULL && frame->state == BUSTER_FRONT_FRAME_PEEK)
        {
            const uint32_t paren = front_peek_paren(F);
            if (paren == 2)
            {
                status = FRONT_ENGINE_NEED_RAW;
                running = false;
            }
            else if (paren == 0)
            {
                // Not an invocation: the name is an identifier (a builtin's is clang's error).
                FrontTok name = frame->name;
                const bool builtin = (F->macros[frame->macro].flags & BUSTER_FRONT_MACRO_BUILTIN) != 0;
                F->frame_count -= 1;
                if (builtin)
                {
                    front_bail(F, "a builtin macro without its parentheses");
                }
                else
                {
                    front_emit(F, &name);
                }
            }
            else
            {
                // The parenthesis: lists that end before it are left, and their macros are enabled for the arguments.
                FrontTok paren_tok;
                const uint32_t next = front_next(F, &paren_tok);
                if (next == BUSTER_FRONT_NEXT_RAW)
                {
                    F->raw_pos += 1;
                }
                frame = F->frames + (F->frame_count - 1u);
                const uint32_t parameters = F->macros[frame->macro].parameter_count;
                if (front_reserve(F, &F->ranges, &F->range_capacity, F->range_count, (uint64_t)F->range_count + (uint64_t)parameters * 4u + 4u, 4, 0))
                {
                    frame->ranges = F->range_count;
                    F->range_count += parameters * 4u + 4u;
                    for (uint32_t i = 0; i < parameters * 4u + 4u; i += 1)
                    {
                        F->ranges[frame->ranges + i] = 0;
                    }
                    frame->state = BUSTER_FRONT_FRAME_COLLECT;
                    frame->argument = 0;
                    frame->argument_start = F->xbuf_count;
                    frame->depth = 0;
                    frame->any = 0;
                    F->plan_nested = true;
                }
            }
        }
        else if (frame != NULL && frame->state == BUSTER_FRONT_FRAME_COLLECT)
        {
            const FrontMacro* const macro = F->macros + frame->macro;
            const uint32_t parameters = macro->parameter_count;
            const bool variadic = (macro->flags & BUSTER_FRONT_MACRO_VARIADIC) != 0;
            bool collecting = true;
            while (collecting && !F->bailed)
            {
                FrontTok tok;
                const uint32_t next = front_next(F, &tok);
                if (next == BUSTER_FRONT_NEXT_BARRIER)
                {
                    front_bail(F, "a macro's arguments without their end");
                }
                else if (next == BUSTER_FRONT_NEXT_RAW && F->raw_pos >= F->raw.count)
                {
                    if (F->raw_dry)
                    {
                        front_bail(F, "a macro's arguments without their end");
                    }
                    else
                    {
                        status = FRONT_ENGINE_NEED_RAW;
                        running = false;
                    }
                    collecting = false;
                }
                else
                {
                    if (next == BUSTER_FRONT_NEXT_RAW)
                    {
                        front_raw_token(F, F->raw_pos, &tok);
                        F->raw_pos += 1;
                        if (F->pending_space)
                        {
                            tok.flags |= BUSTER_FRONT_TOK_SPACE;
                            F->pending_space = false;
                        }
                    }
                    frame = F->frames + (F->frame_count - 1u);
                    if (tok.kind == TAPE_RPAREN && frame->depth == 0)
                    {
                        if ((tok.flags & BUSTER_FRONT_TOK_SOURCE) != 0)
                        {
                            frame->end_text = front_line_place(F, tok.spell);
                        }
                        F->ranges[frame->ranges + frame->argument * 2u] = frame->argument_start;
                        F->ranges[frame->ranges + frame->argument * 2u + 1u] = F->xbuf_count - frame->argument_start;
                        frame->count = frame->argument + 1u;
                        collecting = false;
                        // The count: one empty argument is none for a macro without parameters; a variadic macro's
                        // variable arguments may be left out altogether.
                        bool counted = frame->count == parameters;
                        if (parameters == 0)
                        {
                            counted = frame->count == 1 && frame->any == 0;
                        }
                        else if (variadic && (frame->count + 1u == parameters || (parameters == 1 && frame->any == 0)))
                        {
                            // No variable arguments at all (not even an empty one after a comma).
                            F->ranges[frame->ranges + (parameters - 1u) * 2u] = F->xbuf_count;
                            F->ranges[frame->ranges + (parameters - 1u) * 2u + 1u] = BUSTER_FRONT_RANGE_ABSENT;
                            counted = true;
                        }
                        if (!counted)
                        {
                            front_bail(F, "a macro's invocation with the wrong number of arguments");
                        }
                        frame->state = BUSTER_FRONT_FRAME_ARGUMENTS;
                        frame->next = 0;
                    }
                    else if (tok.kind == TAPE_COMMA && frame->depth == 0 && !(variadic && frame->argument + 1u == parameters))
                    {
                        if (frame->argument + 1u >= parameters)
                        {
                            front_bail(F, "a macro's invocation with the wrong number of arguments");
                        }
                        else
                        {
                            F->ranges[frame->ranges + frame->argument * 2u] = frame->argument_start;
                            F->ranges[frame->ranges + frame->argument * 2u + 1u] = F->xbuf_count - frame->argument_start;
                            frame->argument += 1;
                            frame->argument_start = F->xbuf_count;
                            frame->any = 1;
                        }
                    }
                    else if (front_xbuf_reserve(F, 1))
                    {
                        frame->depth += tok.kind == TAPE_LPAREN;
                        frame->depth -= tok.kind == TAPE_RPAREN;
                        frame->any = 1;
                        // A name read while its macro is being expanded is painted, argument or not.
                        if (front_kind_is_name(tok.kind))
                        {
                            const uint32_t m = front_macro_of(F, tok.data);
                            if (m != 0 && (F->macros[m].flags & BUSTER_FRONT_MACRO_DISABLED) != 0)
                            {
                                tok.flags |= BUSTER_FRONT_TOK_NOEXPAND;
                            }
                        }
                        F->xbuf[F->xbuf_count] = tok;
                        F->xbuf_count += 1;
                    }
                }
            }
        }
        else if (frame != NULL && frame->state == BUSTER_FRONT_FRAME_ARGUMENTS)
        {
            const uint32_t m = frame->macro;
            const FrontMacro* const macro = F->macros + m;
            const uint32_t parameters = macro->parameter_count;
            if ((macro->flags & BUSTER_FRONT_MACRO_BUILTIN) != 0)
            {
                const FrontTok name = frame->name;
                const uint32_t start = F->ranges[frame->ranges];
                const uint32_t count = F->ranges[frame->ranges + 1u] == BUSTER_FRONT_RANGE_ABSENT ? 0 : F->ranges[frame->ranges + 1u];
                F->range_count = frame->ranges;
                F->obuf_count = frame->out_base;
                F->frame_count -= 1;
                front_builtin_function(F, macro, &name, start, count);
            }
            else
            {
                // The next argument whose parameter the body uses outside # and ##: expanded on its own, above a
                // barrier, unless it has no name that is a macro (then its expansion is itself).
                bool started = false;
                while (!started && frame->next < parameters)
                {
                    const uint32_t i = frame->next;
                    const uint32_t start = F->ranges[frame->ranges + i * 2u];
                    const uint32_t count = F->ranges[frame->ranges + i * 2u + 1u];
                    const bool wanted = i >= 32u || ((macro->plain >> i) & 1u) != 0;
                    bool has_macro = false;
                    if (wanted && count != BUSTER_FRONT_RANGE_ABSENT)
                    {
                        for (uint32_t t = 0; t < count && !has_macro; t += 1)
                        {
                            const FrontTok* const tok = F->xbuf + start + t;
                            has_macro = front_kind_is_name(tok->kind) && (tok->flags & BUSTER_FRONT_TOK_NOEXPAND) == 0 && front_macro_of(F, tok->data) != 0;
                            if (F->trial && front_kind_is_name(tok->kind))
                            {
                                // The argument is its own expansion while this name is no macro.
                                front_meta(F, tok->data)->flags |= BUSTER_FRONT_SLOT_CACHED;
                            }
                        }
                    }
                    F->ranges[frame->ranges + (parameters + i) * 2u] = start;
                    F->ranges[frame->ranges + (parameters + i) * 2u + 1u] = count;
                    if (has_macro)
                    {
                        F->current_end = frame->end_text;
                        (void)(front_context_push(F, BUSTER_FRONT_CONTEXT_BARRIER, 0, 0, 0, 0) && front_context_push(F, BUSTER_FRONT_CONTEXT_LIST, start, start + count, 0, 0));
                        frame = F->frames + (F->frame_count - 1u);
                        frame->state = BUSTER_FRONT_FRAME_RUN;
                        frame->out_start = F->obuf_count;
                        started = true;
                    }
                    else
                    {
                        frame->next += 1;
                    }
                }
                if (!started)
                {
                    // The frame is read where it lies, a field at a time (a copy of the whole of it, 44 bytes whose
                    // last fields were just written, waited for those stores): a substitution opens no frame and
                    // moves none, so it is the top one still when the substitution is done.
                    const uint32_t ranges = frame->ranges;
                    const uint32_t out_base = frame->out_base;
                    front_substitute(F, m, &frame->name, frame, frame->end_text);
                    F->range_count = ranges;
                    F->obuf_count = out_base;
                    F->frame_count -= 1;
                }
            }
        }
        else if (F->frame_count == 0 && !F->trial && !F->planning && F->defined_skip == 0 && front_engine_fast(F))
        {
            // (A run of the top list's tokens, or an invocation there from its macro's plan, went to the tape.)
        }
        else
        {
            // A run: the next token from the lists; a name that is a macro is expanded, anything else is final.
            FrontTok tok;
            const uint32_t next = front_next(F, &tok);
            if (next == BUSTER_FRONT_NEXT_BARRIER)
            {
                if (frame != NULL && frame->state == BUSTER_FRONT_FRAME_RUN)
                {
                    // An argument's expansion is whole: in obuf, from where the run began.
                    const uint32_t parameters = F->macros[frame->macro].parameter_count;
                    F->ranges[frame->ranges + (parameters + frame->next) * 2u] = frame->out_start | BUSTER_FRONT_RANGE_OBUF;
                    F->ranges[frame->ranges + (parameters + frame->next) * 2u + 1u] = F->obuf_count - frame->out_start;
                    F->context_count -= 1;
                    frame->next += 1;
                    frame->state = BUSTER_FRONT_FRAME_ARGUMENTS;
                }
                else
                {
                    // A directive's line is expanded.
                    running = false;
                }
            }
            else if (next == BUSTER_FRONT_NEXT_RAW)
            {
                running = false;
            }
            else if (F->defined_skip != 0)
            {
                // `defined`'s operand, in a directive's line: a name (in parentheses or not) that isn't expanded, and
                // after `(` and the name its `)`, before anything is expanded: `defined(A E)` with E a macro of nothing
                // is clang's error (#4691).
                if (F->defined_skip == 3 && tok.kind != TAPE_RPAREN)
                {
                    front_bail(F, "a defined( whose name no ) follows");
                }
                F->defined_skip = tok.kind == TAPE_LPAREN && F->defined_skip == 2 ? 1 : F->defined_skip == 1 && front_kind_is_name(tok.kind) ? 3 : 0;
                front_emit(F, &tok);
            }
            else if (front_kind_is_name(tok.kind) && (tok.flags & BUSTER_FRONT_TOK_NOEXPAND) == 0)
            {
                const uint32_t m = front_macro_use(F, tok.data);
                if (m != 0)
                {
                    front_engine_name(F, &tok, m);
                }
                else
                {
                    // `defined` among the tokens the directive's expression reads (not inside an argument's own
                    // expansion): its operand is taken as written.
                    if (F->in_line && tok.data == F->id_defined && frame != NULL && frame->state == BUSTER_FRONT_FRAME_LINE)
                    {
                        F->defined_skip = 2;
                    }
                    if (F->trial)
                    {
                        // What the trial gives holds while the name is no macro, whether or not the name is among
                        // its tokens (a ## may take it): its definition ends the epoch.
                        front_meta(F, tok.data)->flags |= BUSTER_FRONT_SLOT_CACHED;
                    }
                    front_emit(F, &tok);
                }
            }
            else
            {
                front_emit(F, &tok);
            }
        }
    }
    (void)front_clock(clock);
    return status;
}

// ---------------------------------------------------------------------------------------------------------------------
// #if's expression (C17 6.10.1): integer constants and operators over intmax_t and uintmax_t, an identifier that is
// left after expansion 0, `defined`. Operator precedence with two explicit stacks.

typedef struct FrontValue FrontValue;
struct FrontValue
{
    uint64_t bits;
    bool is_unsigned;
};

#define BUSTER_FRONT_EVALUATE_DEPTH 256u
#define BUSTER_FRONT_OP_GROUP 0xf0u     // an open parenthesis on the operator stack
#define BUSTER_FRONT_OP_UNARY 0x80u     // added to a unary operator's token kind
#define BUSTER_FRONT_OP_ELSE 0xf1u      // a conditional's ':' (its '?' is TAPE_QUESTION)

static uint32_t front_precedence(uint8_t op)
{
    uint32_t precedence = 0;
    switch (op)
    {
        case TAPE_STAR: case TAPE_SLASH: case TAPE_PERCENT: precedence = 11; break;
        case TAPE_PLUS: case TAPE_MINUS: precedence = 10; break;
        case TAPE_SHL: case TAPE_SHR: precedence = 9; break;
        case TAPE_LT: case TAPE_GT: case TAPE_LE: case TAPE_GE: precedence = 8; break;
        case TAPE_EQ: case TAPE_NE: precedence = 7; break;
        case TAPE_AMP: precedence = 6; break;
        case TAPE_CARET: precedence = 5; break;
        case TAPE_PIPE: precedence = 4; break;
        case TAPE_AMPAMP: precedence = 3; break;
        case TAPE_PIPEPIPE: precedence = 2; break;
        case TAPE_QUESTION: case BUSTER_FRONT_OP_ELSE: precedence = 1; break;
        default: precedence = (op & BUSTER_FRONT_OP_UNARY) != 0 && op != BUSTER_FRONT_OP_GROUP && op != BUSTER_FRONT_OP_ELSE ? 12 : 0; break;
    }
    return precedence;
}

// The operator on top of the stack applied to the values on top of theirs. False for an expression the front leaves
// the unit for (a division by zero, a shift out of range, an evaluated overflow warning, a stack that doesn't hold its operands).
static bool front_reduce(uint8_t op, FrontValue* values, uint32_t* value_count, bool dead, bool diagnose)
{
    bool ok = true;
    bool overflow = false;
    uint32_t n = *value_count;
    if ((op & BUSTER_FRONT_OP_UNARY) != 0 && op != BUSTER_FRONT_OP_ELSE)
    {
        ok = n >= 1;
        if (ok)
        {
            FrontValue* const v = values + (n - 1u);
            switch (op & 0x7fu)
            {
                case TAPE_MINUS:
                    overflow = !v->is_unsigned && v->bits == (uint64_t)INT64_MIN;
                    v->bits = 0u - v->bits;
                    break;
                case TAPE_TILDE: v->bits = ~v->bits; break;
                case TAPE_BANG: v->bits = v->bits == 0; v->is_unsigned = false; break;
                default: break;
            }
        }
    }
    else if (op == BUSTER_FRONT_OP_ELSE)
    {
        ok = n >= 3;
        if (ok)
        {
            const FrontValue c = values[n - 3u];
            const FrontValue a = values[n - 2u];
            const FrontValue b = values[n - 1u];
            values[n - 3u] = (FrontValue){ .bits = c.bits != 0 ? a.bits : b.bits, .is_unsigned = a.is_unsigned || b.is_unsigned };
            n -= 2;
        }
    }
    else
    {
        ok = n >= 2;
        if (ok)
        {
            const FrontValue a = values[n - 2u];
            const FrontValue b = values[n - 1u];
            const bool u = a.is_unsigned || b.is_unsigned;
            const int64_t sa = (int64_t)a.bits;
            const int64_t sb = (int64_t)b.bits;
            int64_t signed_bits = 0;
            FrontValue r = { .bits = 0, .is_unsigned = u };
            switch (op)
            {
                case TAPE_STAR:
                    overflow = __builtin_mul_overflow(sa, sb, &signed_bits) && !u;
                    r.bits = (uint64_t)signed_bits;
                    break;
                case TAPE_SLASH:
                case TAPE_PERCENT:
                {
                    const bool defined = b.bits != 0 && (u || !(sa == INT64_MIN && sb == -1));
                    ok = defined || dead;
                    if (!defined)
                    {
                        // An operand that isn't evaluated: any value will do.
                    }
                    else if (u)
                    {
                        r.bits = op == TAPE_SLASH ? a.bits / b.bits : a.bits % b.bits;
                    }
                    else
                    {
                        r.bits = (uint64_t)(op == TAPE_SLASH ? sa / sb : sa % sb);
                    }
                    break;
                }
                case TAPE_PLUS:
                    overflow = __builtin_add_overflow(sa, sb, &signed_bits) && !u;
                    r.bits = (uint64_t)signed_bits;
                    break;
                case TAPE_MINUS:
                    overflow = __builtin_sub_overflow(sa, sb, &signed_bits) && !u;
                    r.bits = (uint64_t)signed_bits;
                    break;
                case TAPE_SHL:
                case TAPE_SHR:
                {
                    const bool in_range = b.bits < 64u;
                    ok = in_range || dead;
                    r.is_unsigned = a.is_unsigned;
                    if (!in_range)
                    {
                        // As above.
                    }
                    else if (op == TAPE_SHL)
                    {
                        r.bits = a.bits << b.bits;
                        overflow = (a.is_unsigned ? r.bits >> b.bits : (uint64_t)((int64_t)r.bits >> b.bits)) != a.bits;
                    }
                    else
                    {
                        r.bits = a.is_unsigned ? a.bits >> b.bits : (uint64_t)(sa >> b.bits);
                    }
                    break;
                }
                case TAPE_LT: r.bits = u ? a.bits < b.bits : sa < sb; r.is_unsigned = false; break;
                case TAPE_GT: r.bits = u ? a.bits > b.bits : sa > sb; r.is_unsigned = false; break;
                case TAPE_LE: r.bits = u ? a.bits <= b.bits : sa <= sb; r.is_unsigned = false; break;
                case TAPE_GE: r.bits = u ? a.bits >= b.bits : sa >= sb; r.is_unsigned = false; break;
                case TAPE_EQ: r.bits = a.bits == b.bits; r.is_unsigned = false; break;
                case TAPE_NE: r.bits = a.bits != b.bits; r.is_unsigned = false; break;
                case TAPE_AMP: r.bits = a.bits & b.bits; break;
                case TAPE_CARET: r.bits = a.bits ^ b.bits; break;
                case TAPE_PIPE: r.bits = a.bits | b.bits; break;
                case TAPE_AMPAMP: r.bits = a.bits != 0 && b.bits != 0; r.is_unsigned = false; break;
                case TAPE_PIPEPIPE: r.bits = a.bits != 0 || b.bits != 0; r.is_unsigned = false; break;
                default: ok = false; break;
            }
            // A negative signed operand that the usual conversions make unsigned where it is evaluated: clang warns
            // (#3820). A shift's operands and the logical operators' aren't converted.
            if (__builtin_expect(u, 0))
            {
                const bool converted = op != TAPE_SHL && op != TAPE_SHR && op != TAPE_AMPAMP && op != TAPE_PIPEPIPE;
                ok = ok && !(converted && !dead && ((!a.is_unsigned && sa < 0) || (!b.is_unsigned && sb < 0)));
            }
            values[n - 2u] = r;
            n -= 1;
        }
    }
    *value_count = n;
    // The full preprocessor owns the warning and its macro/source context. Unsigned arithmetic wraps; a left shift
    // that loses bits warns even when unsigned. Dead operands and -w keep their value without leaving the path.
    ok = ok && !(overflow && !dead && diagnose);
    return ok;
}

// Whether a number is a uintmax_t in #if, where signed and unsigned integer types act as intmax_t and uintmax_t (C17
// 6.10.1, #4204): an integer constant with a `u` or `U` suffix or a value past INTMAX_MAX, and a char16_t's or
// char32_t's character constant. An unsuffixed hexadecimal or octal constant that fits unsigned int but not int (or
// unsigned long but not long) has an unsigned type outside #if and a signed one here. The lexer's type tells them apart
// but for a UINT past INT_MAX, `0x80000000` or `0x80000000u`, whose spelling says which: a constant's digits hold no u.
static bool front_evaluate_unsigned(const TapeFront* F, TapeNumber number)
{
    const bool unsigned_type = number.type == TAPE_NUMBER_UINT || number.type == TAPE_NUMBER_ULONG || number.type == TAPE_NUMBER_ULLONG;
    bool result = unsigned_type;
    if (__builtin_expect(number.type == TAPE_NUMBER_UINT && number.bits > UINT64_C(0x7fffffff) && number.text != BUSTER_TAPE_NUMBER_NULL_CHAR &&
                             number.text != BUSTER_TAPE_NUMBER_BIT_PATTERN && number.text != BUSTER_TAPE_NUMBER_CHAR,
                         0))
    {
        const uint8_t* const q = F->text + number.text;
        const uint8_t* const end = front_is_digit(*q) ? front_number_end(F, q) : q;
        result = !front_is_digit(*q);
        for (const uint8_t* r = q; r < end; r += 1)
        {
            result = result || (*r | 0x20u) == 'u';
        }
    }
    return result;
}

static bool front_evaluate(TapeFront* F, const FrontTok* toks, uint32_t count, bool* result)
{
    FrontValue values[BUSTER_FRONT_EVALUATE_DEPTH];
    uint8_t ops[BUSTER_FRONT_EVALUATE_DEPTH];
    uint8_t kills[BUSTER_FRONT_EVALUATE_DEPTH];   // the operator's right operand isn't evaluated (&&, ||, ?:)
    uint32_t value_count = 0;
    uint32_t op_count = 0;
    uint32_t dead = 0;     // operators on the stack whose operand being read isn't evaluated
    bool operand = true;   // an operand is expected next
    bool ok = count != 0;
    const bool diagnose = !F->request->quiet;
    uint32_t i = 0;
    while (ok && i < count)
    {
        const FrontTok tok = toks[i];
        i += 1;
        ok = value_count + 2u < BUSTER_FRONT_EVALUATE_DEPTH && op_count + 2u < BUSTER_FRONT_EVALUATE_DEPTH;
        if (!ok)
        {
            // Too deep for the stacks.
        }
        else if (operand)
        {
            if (BUSTER_TAPE_KIND_INT(tok.kind))
            {
                values[value_count] = (FrontValue){ .bits = tok.data, .is_unsigned = false };
                value_count += 1;
                operand = false;
            }
            else if (tok.kind == TAPE_NUMBER)
            {
                const TapeNumber number = F->tape->numbers[tok.data];
                ok = number.type <= TAPE_NUMBER_ULLONG;
                values[value_count] = (FrontValue){ .bits = number.bits, .is_unsigned = front_evaluate_unsigned(F, number) };
                value_count += 1;
                operand = false;
            }
            else if (front_kind_is_name(tok.kind) && tok.data == F->id_defined)
            {
                const bool parenthesized = i < count && toks[i].kind == TAPE_LPAREN;
                i += parenthesized ? 1u : 0u;
                ok = i < count && front_kind_is_name(toks[i].kind) && (!parenthesized || (i + 1u < count && toks[i + 1u].kind == TAPE_RPAREN));
                if (ok)
                {
                    const bool is_def = front_macro_of(F, toks[i].data) != 0;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
                    if (__builtin_expect(F->hrec_active, 0))
                    {
                        front_hrec_read_exist_id(F, toks[i].data, is_def);
                    }
#endif
                    values[value_count] = (FrontValue){ .bits = is_def, .is_unsigned = false };
                    value_count += 1;
                    i += parenthesized ? 2u : 1u;
                    operand = false;
                }
            }
            else if (front_kind_is_name(tok.kind))
            {
                // A name the expansion left: 0 (C23's true is 1).
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
                if (__builtin_expect(F->hrec_active && tok.data != 0, 0))
                {
                    front_hrec_read_exist_id(F, tok.data, false);
                }
#endif
                const bool is_true = F->request->c23 && tok.data != 0 && strcmp(tape_ident_text(&F->tape->idents, tok.data), "true") == 0;
                values[value_count] = (FrontValue){ .bits = is_true, .is_unsigned = false };
                value_count += 1;
                operand = false;
            }
            else if (tok.kind == TAPE_LPAREN)
            {
                ops[op_count] = BUSTER_FRONT_OP_GROUP;
                kills[op_count] = 0;
                op_count += 1;
            }
            else if (tok.kind == TAPE_PLUS || tok.kind == TAPE_MINUS || tok.kind == TAPE_TILDE || tok.kind == TAPE_BANG)
            {
                ops[op_count] = (uint8_t)(tok.kind | BUSTER_FRONT_OP_UNARY);
                kills[op_count] = 0;
                op_count += 1;
            }
            else
            {
                ok = false;
            }
        }
        else if (tok.kind == TAPE_RPAREN)
        {
            while (ok && op_count != 0 && ops[op_count - 1u] != BUSTER_FRONT_OP_GROUP)
            {
                dead -= kills[op_count - 1u];
                ok = ops[op_count - 1u] != TAPE_QUESTION && front_reduce(ops[op_count - 1u], values, &value_count, dead != 0, diagnose);
                op_count -= 1;
            }
            ok = ok && op_count != 0;
            op_count -= ok ? 1u : 0u;
        }
        else if (tok.kind == TAPE_COLON)
        {
            while (ok && op_count != 0 && ops[op_count - 1u] != TAPE_QUESTION && ops[op_count - 1u] != BUSTER_FRONT_OP_GROUP)
            {
                dead -= kills[op_count - 1u];
                ok = front_reduce(ops[op_count - 1u], values, &value_count, dead != 0, diagnose);
                op_count -= 1;
            }
            ok = ok && op_count != 0 && ops[op_count - 1u] == TAPE_QUESTION && value_count >= 2;
            if (ok)
            {
                // The second operand is read: the third isn't evaluated when the first is true.
                dead -= kills[op_count - 1u];
                ops[op_count - 1u] = BUSTER_FRONT_OP_ELSE;
                kills[op_count - 1u] = values[value_count - 2u].bits != 0;
                dead += kills[op_count - 1u];
                operand = true;
            }
        }
        else
        {
            const uint32_t precedence = front_precedence(tok.kind);
            ok = precedence != 0;
            // Left to right, but for the conditional, whose third operand takes a conditional after it.
            while (ok && op_count != 0 && ops[op_count - 1u] != BUSTER_FRONT_OP_GROUP && ops[op_count - 1u] != TAPE_QUESTION &&
                   (front_precedence(ops[op_count - 1u]) > precedence || (front_precedence(ops[op_count - 1u]) == precedence && precedence != 1)))
            {
                dead -= kills[op_count - 1u];
                ok = front_reduce(ops[op_count - 1u], values, &value_count, dead != 0, diagnose);
                op_count -= 1;
            }
            ok = ok && value_count != 0;
            if (ok)
            {
                // The left operand is whole: it decides whether the right one is evaluated.
                const bool left = values[value_count - 1u].bits != 0;
                ops[op_count] = tok.kind;
                kills[op_count] = (tok.kind == TAPE_AMPAMP && !left) || (tok.kind == TAPE_PIPEPIPE && left) || (tok.kind == TAPE_QUESTION && !left);
                dead += kills[op_count];
                op_count += 1;
                operand = true;
            }
        }
    }
    ok = ok && !operand;
    while (ok && op_count != 0)
    {
        dead -= kills[op_count - 1u];
        ok = ops[op_count - 1u] != BUSTER_FRONT_OP_GROUP && ops[op_count - 1u] != TAPE_QUESTION && front_reduce(ops[op_count - 1u], values, &value_count, dead != 0, diagnose);
        op_count -= 1;
    }
    ok = ok && value_count == 1;
    if (ok)
    {
        *result = values[0].bits != 0;
    }
    else
    {
        front_bail(F, "a directive's expression the front doesn't take");
    }
    return ok;
}

// The line's tokens (F->line_toks) expanded, above a barrier: where the result is in obuf. `saved` receives what
// front_line_expanded_end restores.
typedef struct FrontLineRun FrontLineRun;
struct FrontLineRun
{
    uint32_t xbuf_count;
    uint32_t obuf_count;
    uint32_t range_count;
    uint32_t current_end;
    uint32_t defined_skip;
    bool in_line;
    bool pending_space;
    uint32_t start;        // the expansion in obuf
    uint32_t count;
};

static bool front_line_expand(TapeFront* F, uint32_t directive_text, FrontLineRun* run)
{
    run->xbuf_count = F->xbuf_count;
    run->obuf_count = F->obuf_count;
    run->range_count = F->range_count;
    run->current_end = F->current_end;
    run->defined_skip = F->defined_skip;
    run->in_line = F->in_line;
    run->pending_space = F->pending_space;
    const uint32_t n = F->line_tok_count;
    bool ok = front_xbuf_reserve(F, n);
    if (ok)
    {
        memcpy(F->xbuf + F->xbuf_count, F->line_toks, (uint64_t)n * sizeof(FrontTok));
        const uint32_t start = F->xbuf_count;
        F->xbuf_count += n;
        ok = front_context_push(F, BUSTER_FRONT_CONTEXT_BARRIER, 0, 0, 0, 0) && front_context_push(F, BUSTER_FRONT_CONTEXT_LIST, start, start + n, 0, 0) &&
             front_frame_push(F, 0, NULL, BUSTER_FRONT_FRAME_LINE);
    }
    if (ok)
    {
        F->in_line = true;
        F->defined_skip = 0;
        F->pending_space = false;
        F->current_end = directive_text;
        const uint32_t frame_index = F->frame_count - 1u;
        (void)front_engine(F);
        ok = !F->bailed;
        if (ok)
        {
            run->start = F->frames[frame_index].out_start;
            run->count = F->obuf_count - run->start;
            F->context_count -= 1;
            F->frame_count -= 1;
        }
    }
    return ok;
}

static void front_line_expand_end(TapeFront* F, const FrontLineRun* run)
{
    F->xbuf_count = run->xbuf_count;
    F->obuf_count = run->obuf_count;
    F->range_count = run->range_count;
    F->current_end = run->current_end;
    F->defined_skip = run->defined_skip;
    F->in_line = run->in_line;
    F->pending_space = run->pending_space;
}

// Whether `defined` stands at `q` as a whole word (8 bytes read: a text is padded past its end).
static inline bool front_condition_defined(const uint8_t* q)
{
    uint64_t word = 0;
    memcpy(&word, q, sizeof(word));
    const uint32_t next = q[7];
    return (word & UINT64_C(0x00ffffffffffffff)) == UINT64_C(0x0064656e69666564) && !((uint32_t)((next | 0x20u) - 'a') < 26u || next - (uint32_t)'0' < 10u || next == '_');
}

// White space between tokens in #if / #elif, including physical line splices (`\\\n` or `\\\r\n`).
static inline const uint8_t* front_condition_ws(const uint8_t* q)
{
    while (front_is_blank(*q) || (*q == '\\' && (q[1] == '\n' || (q[1] == '\r' && q[2] == '\n'))))
    {
        q += *q == '\\' ? (q[1] == '\n' ? 2u : 3u) : 1u;
    }
    return q;
}

// An integer the simple condition reads in its line (front_condition_simple / front_condition_tokens): decimal,
// hexadecimal or octal digits and an `l`, `ll`, `u` suffix as C has them, of a value no more than INT64_MAX (no
// conversion then changes a comparison of two of them). NULL where it is anything else, for the line to be read as
// before.
static inline const uint8_t* front_condition_number_ex(const uint8_t* q, int64_t* value, bool* is_unsigned_out)
{
    const bool hex = q[0] == '0' && (q[1] | 0x20u) == 'x';
    const uint32_t base = hex ? 16u : q[0] == '0' ? 8u : 10u;
    q += hex ? 2u : 0u;
    uint64_t bits = 0;
    uint32_t digits = 0;
    bool ok = true;
    bool scanning = true;
    while (scanning)
    {
        const uint32_t c = *q;
        const uint32_t digit = c - '0' < 10u ? c - '0' : (c | 0x20u) - 'a' < 6u ? (c | 0x20u) - 'a' + 10u : 99u;
        scanning = digit < base;
        ok = ok && (!scanning || bits <= (UINT64_C(0x7fffffffffffffff) - digit) / base);
        bits = scanning ? bits * base + digit : bits;
        digits += scanning ? 1u : 0u;
        q += scanning ? 1u : 0u;
    }
    // The suffix: u or U, then l, L, ll or LL; or those the other way about.
    const bool unsigned_first = (*q | 0x20u) == 'u';
    q += unsigned_first ? 1u : 0u;
    const uint32_t longs = *q == 'l' ? (q[1] == 'l' ? 2u : 1u) : *q == 'L' ? (q[1] == 'L' ? 2u : 1u) : 0u;
    q += longs;
    const bool unsigned_second = !unsigned_first && (*q | 0x20u) == 'u';
    q += unsigned_second ? 1u : 0u;
    // No more of a pp-number (and no splice immediately glued to the number).
    const uint32_t next = *q;
    ok = ok && (digits != 0 || !hex) && !((next | 0x20u) - 'a' < 26u || next - '0' < 10u || next == '.' || next == '_' || next == '\'' || next == '\\' || next >= 0x80u);
    *value = (int64_t)bits;
    if (is_unsigned_out != NULL)
    {
        *is_unsigned_out = unsigned_first || unsigned_second;
    }
    return ok ? q : NULL;
}

static inline const uint8_t* front_condition_number(const uint8_t* q, int64_t* value)
{
    return front_condition_number_ex(q, value, NULL);
}

// Resolve an object-like identifier (following up to 8 single-identifier alias hops, e.g. __BYTE_ORDER -> __LITTLE_ENDIAN -> 1234)
// to one condition token (`TAPE_INT`, `TAPE_NUMBER`, or non-macro `0`/`true`). Rejects `defined` and complex/function-like macros.
static bool front_condition_resolve_id(TapeFront* F, uint32_t id, uint32_t spell, uint32_t disabled_id, FrontTok* tok)
{
    uint32_t seen[8];
    uint32_t seen_count = 0;
    if (disabled_id != 0)
    {
        seen[seen_count] = disabled_id;
        seen_count = 1u;
    }
    bool ok = id != F->id_defined;
    bool resolving = ok;
    while (resolving)
    {
        bool disabled = false;
        for (uint32_t k = 0; k < seen_count; k += 1u)
        {
            disabled = disabled || seen[k] == id;
        }
        const uint32_t m = disabled ? 0u : front_macro_use(F, id);
        if (F->bailed)
        {
            ok = false;
            resolving = false;
        }
        else if (m == 0)
        {
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
            if (__builtin_expect(!disabled && F->hrec_active, 0))
            {
                front_hrec_read_exist_id(F, id, false);
            }
#endif
            const bool is_true = F->request->c23 && strcmp(tape_ident_text(&F->tape->idents, id), "true") == 0;
            *tok = (FrontTok){ .data = is_true ? 1u : 0u, .spell = spell, .kind = TAPE_INT, .flags = 0 };
            resolving = false;
        }
        else
        {
            const FrontMacro* const macro = F->macros + m;
            if ((macro->flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_BUILTIN | BUSTER_FRONT_MACRO_LAZY)) == 0 && macro->body_count == 1u)
            {
                const uint8_t bk = F->body_kinds[macro->body];
                const uint32_t bd = F->body_data[macro->body];
                if (BUSTER_TAPE_KIND_INT(bk) || bk == TAPE_NUMBER)
                {
                    *tok = (FrontTok){ .data = bd, .spell = spell, .kind = bk, .flags = 0 };
                    resolving = false;
                }
                else if (front_kind_is_name(bk) && bd != F->id_defined && seen_count < 8u)
                {
                    seen[seen_count] = id;
                    seen_count += 1u;
                    id = bd;
                }
                else
                {
                    ok = false;
                    resolving = false;
                }
            }
            else
            {
                ok = false;
                resolving = false;
            }
        }
    }
    return ok;
}

// A name the simple condition reads in its line, at `q`: its value there (`defined` aside), with `*end` past it. False
// for the line to be read as before: a keyword (C23's true among them), a builtin, a function-like macro or one whose
// body isn't one integer (or alias to one), which the engine expands. A name that is no macro is 0; a lazy one's line
// is read, as the expansion would.
static inline bool front_condition_name(TapeFront* F, const uint8_t* q, const uint8_t** end, int64_t* value)
{
    const uint8_t* const after = front_name_end(q);
    const uint32_t length = (uint32_t)(after - q);
    bool ok = length != 0 && length <= BUSTER_TAPE_IDENT_LENGTH_MAX && *after != '\\';
    const TapeSlot* const slot = ok ? front_find_slot(F, q, length) : NULL;
    int64_t result = 0;
    if (ok && slot != NULL)
    {
        const uint32_t id = slot->id;
        ok = id != F->id_defined;
        const uint32_t m = ok && (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0 ? front_macro_of(F, id) : 0;
        ok = ok && (m != 0 || slot->kind == TAPE_IDENT);
        if (ok && m != 0)
        {
            FrontTok tok = { 0 };
            ok = front_condition_resolve_id(F, id, (uint32_t)(q - F->text), 0, &tok);
            if (ok && BUSTER_TAPE_KIND_INT(tok.kind))
            {
                result = (int64_t)tok.data;
            }
            else if (ok && tok.kind == TAPE_NUMBER)
            {
                const TapeNumber number = F->tape->numbers[tok.data];
                ok = number.type <= TAPE_NUMBER_ULLONG && number.bits <= UINT64_C(0x7fffffffffffffff);
                result = (int64_t)number.bits;
            }
            else
            {
                ok = false;
            }
        }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
        else if (__builtin_expect(ok && F->hrec_active, 0))
        {
            front_hrec_read_exist_id(F, id, false);
        }
#endif
    }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    else if (__builtin_expect(ok && F->hrec_active, 0))
    {
        front_hrec_read_exist_str(F, q, length, 0u, false);
    }
#endif
    *end = after;
    *value = result;
    return ok;
}

// #if's and #elif's condition read straight from the line where it is some terms joined by || and && (the commonest
// in headers: `defined(__linux__) || defined(__gnu_linux__)`, `OS_WINDOWS`, `_MSC_VER >= 1920`, `0`), each a name, an
// integer or `defined NAME` (or `defined (NAME)`), with `!` before it and a comparison with another after it, allowing
// physical line splices (`\\\n`) between tokens (#3743).
static bool front_condition_simple(TapeFront* F, FrontCursor* cursor, bool* value)
{
    const uint8_t* q = cursor->cur;
    bool ok = true;
    bool any = false;      // the terms joined by || so far
    bool all = true;       // the terms joined by && since the last ||
    bool more = true;
    while (ok && more)
    {
        q = front_condition_ws(q);
        uint32_t nots = 0;
        // (As many as the full evaluator's stack holds: past them, it decides, #4691.)
        while (*q == '!' && q[1] != '=' && nots < BUSTER_FRONT_EVALUATE_DEPTH)
        {
            nots += 1;
            q = front_condition_ws(q + 1);
        }
        int64_t term = 0;
        const bool letter = (uint32_t)((*q | 0x20u) - 'a') < 26u || *q == '_';
        const bool defined = letter && front_condition_defined(q);
        if (defined)
        {
            q = front_condition_ws(q + 7);
            const bool parenthesized = *q == '(';
            q = parenthesized ? front_condition_ws(q + 1) : q;
            ok = (uint32_t)((*q | 0x20u) - 'a') < 26u || *q == '_';
            const uint8_t* const after = ok ? front_name_end(q) : q;
            const uint32_t nlen = (uint32_t)(after - q);
            ok = ok && nlen <= BUSTER_TAPE_IDENT_LENGTH_MAX && *after != '\\';
            const TapeSlot* const slot = ok ? front_find_slot(F, q, nlen) : NULL;
            term = slot != NULL && (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0 ? 1 : 0;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
            if (__builtin_expect(ok && F->hrec_active, 0))
            {
                front_hrec_read_exist_str(F, q, nlen, slot != NULL ? slot->id : 0u, term != 0);
            }
#endif
            q = front_condition_ws(after);
            ok = ok && (!parenthesized || *q == ')');
            q += parenthesized ? 1u : 0u;
        }
        else if (letter)
        {
            ok = front_condition_name(F, q, &q, &term);
        }
        else if ((uint32_t)(*q - '0') < 10u)
        {
            q = front_condition_number(q, &term);
            ok = q != NULL;
        }
        else
        {
            ok = false;
        }
        // `!` makes 0 or 1 of its operand: `!!31` is 1, not 31.
        term = nots == 0 ? term : (nots & 1u) != 0 ? term == 0 : term != 0;
        if (ok)
        {
            q = front_condition_ws(q);
        }
        // A comparison with a name or an integer, both of them no more than INT64_MAX (no conversion changes it).
        const uint32_t compare = !ok ? 0u : q[0] == '=' && q[1] == '=' ? 1u : q[0] == '!' && q[1] == '=' ? 2u : q[0] == '<' && q[1] == '=' ? 3u :
                                 q[0] == '>' && q[1] == '=' ? 4u : q[0] == '<' && q[1] != '<' ? 5u : q[0] == '>' && q[1] != '>' ? 6u : 0u;
        if (compare != 0)
        {
            q = front_condition_ws(q + (compare <= 4u ? 2u : 1u));
            int64_t right = 0;
            if ((uint32_t)((*q | 0x20u) - 'a') < 26u || *q == '_')
            {
                ok = !front_condition_defined(q) && front_condition_name(F, q, &q, &right);
            }
            else if ((uint32_t)(*q - '0') < 10u)
            {
                q = front_condition_number(q, &right);
                ok = q != NULL;
            }
            else
            {
                ok = false;
            }
            term = compare == 1u ? term == right : compare == 2u ? term != right : compare == 3u ? term <= right : compare == 4u ? term >= right : compare == 5u ? term < right : term > right;
            if (ok)
            {
                q = front_condition_ws(q);
            }
        }
        all = all && term != 0;
        if (ok && q[0] == '&' && q[1] == '&')
        {
            q += 2;
        }
        else if (ok && q[0] == '|' && q[1] == '|')
        {
            any = any || all;
            all = true;
            q += 2;
        }
        else
        {
            more = false;
        }
    }
    ok = ok && !F->bailed && *q == '\n';
    if (ok)
    {
        *value = any || all;
        cursor->cur = q;
    }
    return ok;
}

#define BUSTER_FRONT_CONDITION_TOKENS 64u

// Whether a token kind is a punctuator accepted by front_evaluate.
static inline bool front_condition_kind_punct(uint8_t kind)
{
    return kind == TAPE_LPAREN || kind == TAPE_RPAREN || kind == TAPE_TILDE || kind == TAPE_QUESTION || kind == TAPE_COLON ||
           kind == TAPE_NE || kind == TAPE_BANG || kind == TAPE_EQ || kind == TAPE_SHL || kind == TAPE_LE || kind == TAPE_LT ||
           kind == TAPE_SHR || kind == TAPE_GE || kind == TAPE_GT || kind == TAPE_AMPAMP || kind == TAPE_AMP ||
           kind == TAPE_PIPEPIPE || kind == TAPE_PIPE || kind == TAPE_CARET || kind == TAPE_PLUS || kind == TAPE_MINUS ||
           kind == TAPE_STAR || kind == TAPE_SLASH || kind == TAPE_PERCENT;
}

// Evaluate a feature-query builtin (`__has_attribute`, `__has_builtin`, `__has_extension`, ...) on a single raw
// identifier argument inside `( ... )`. Advances `*q_io` past `)` on success.
static bool front_condition_feature_query(TapeFront* F, uint32_t query, const uint8_t** q_io, uint32_t spell, FrontTok* tok)
{
    const uint8_t* q = front_condition_ws(*q_io);
    bool ok = *q == '(' && F->request->feature_query != NULL;
    if (ok)
    {
        q = front_condition_ws(q + 1);
        const bool lead = (uint32_t)((*q | 0x20u) - 'a') < 26u || *q == '_';
        const uint8_t* const after = lead ? front_name_end(q) : q;
        const uint32_t len = (uint32_t)(after - q);
        ok = lead && len <= BUSTER_TAPE_IDENT_LENGTH_MAX && *after != '\\';
        if (ok)
        {
            const uint8_t* const close = front_condition_ws(after);
            const TapeSlot* const arg_slot = *close == ')' ? front_find_slot(F, q, len) : NULL;
            ok = *close == ')' && (arg_slot == NULL || (arg_slot->flags & BUSTER_FRONT_SLOT_MACRO) == 0);
            if (ok)
            {
                const uint32_t val = F->request->feature_query(F->request->feature_context, query, q, len);
                *tok = (FrontTok){ .data = val, .spell = spell, .kind = TAPE_INT, .flags = 0 };
                *q_io = close + 1;
            }
        }
    }
    return ok;
}

// Expand a name in a condition line into 1+ tokens in `toks[*count_io ..]` without invoking front_lex_line/front_engine:
// handles `defined`, undefined names, single-token integer/alias macros, multi-token constant object macros, builtin
// feature queries, 1-arg paste macros (`__GLIBC_USE(F)`), 1-arg query wrappers (`__glibc_has_attribute(a)`), and simple
// 0..4-arg non-pasting function-like macros (`__GNUC_PREREQ(M, m)`, `__glibc_clang_prereq(M, m)`). Returns false to fall
// back seamlessly to the full engine for anything else (#3743).
static bool front_condition_expand_name(TapeFront* F, const uint8_t* q, const uint8_t* after, bool raw, const uint8_t** q_out, FrontTok* toks, uint32_t* count_io)
{
    const uint32_t length = (uint32_t)(after - q);
    const uint32_t spell = (uint32_t)(q - F->text);
    uint32_t count = *count_io;
    bool ok = length != 0 && length <= BUSTER_TAPE_IDENT_LENGTH_MAX && *after != '\\' && count < BUSTER_FRONT_CONDITION_TOKENS;
    const TapeSlot* const slot = ok ? front_find_slot(F, q, length) : NULL;
    const uint8_t* next_q = after;
    if (ok && slot == NULL)
    {
        const uint32_t is_true = !raw && F->request->c23 && length == 4u && memcmp(q, "true", 4u) == 0;
        toks[count] = (FrontTok){ .data = is_true, .spell = spell, .kind = (uint8_t)(raw ? TAPE_IDENT : TAPE_INT), .flags = 0 };
        count += 1u;
    }
    else if (ok)
    {
        const uint32_t id = slot->id;
        const uint32_t m = (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0 ? front_macro_of(F, id) : 0;
        if (m == 0 || raw)
        {
            toks[count] = (FrontTok){ .data = id, .spell = spell, .kind = m != 0 ? F->macros[m].saved_kind : slot->kind, .flags = 0 };
            count += 1u;
        }
        else
        {
            (void)front_macro_use(F, id);
            const FrontMacro* const macro = F->macros + m;
            if (F->bailed || (macro->flags & BUSTER_FRONT_MACRO_LAZY) != 0)
            {
                ok = false;
            }
            else if ((macro->flags & BUSTER_FRONT_MACRO_BUILTIN) != 0)
            {
                ok = macro->body >= FRONT_BUILTIN_QUERY && front_condition_feature_query(F, macro->body - FRONT_BUILTIN_QUERY, &next_q, spell, toks + count);
                count += ok ? 1u : 0u;
            }
            else if ((macro->flags & BUSTER_FRONT_MACRO_FUNCTION) == 0)
            {
                if (macro->body_count == 1u)
                {
                    ok = front_condition_resolve_id(F, id, spell, 0, toks + count);
                    count += ok ? 1u : 0u;
                }
                else if (macro->body_count > 1u && count + macro->body_count <= BUSTER_FRONT_CONDITION_TOKENS)
                {
                    const uint32_t b = macro->body;
                    const uint32_t bc = macro->body_count;
                    for (uint32_t k = 0; ok && k < bc; k += 1u)
                    {
                        const uint8_t bk = F->body_kinds[b + k];
                        const uint32_t bd = F->body_data[b + k];
                        if (BUSTER_TAPE_KIND_INT(bk) || bk == TAPE_NUMBER || front_condition_kind_punct(bk))
                        {
                            toks[count] = (FrontTok){ .data = bd, .spell = spell, .kind = bk, .flags = 0 };
                            count += 1u;
                        }
                        else if (front_kind_is_name(bk))
                        {
                            ok = front_condition_resolve_id(F, bd, spell, id, toks + count);
                            count += ok ? 1u : 0u;
                        }
                        else
                        {
                            ok = false;
                        }
                    }
                }
                else
                {
                    ok = false;
                }
            }
            else if ((macro->flags & BUSTER_FRONT_MACRO_VARIADIC) == 0)
            {
                const uint8_t* p = front_condition_ws(after);
                if (*p != '(')
                {
                    // Function-like macro not followed by `(`: unexpanded identifier -> 0.
                    toks[count] = (FrontTok){ .data = 0, .spell = spell, .kind = TAPE_INT, .flags = 0 };
                    count += 1u;
                }
                else
                {
                    const uint32_t b = macro->body;
                    const uint32_t bc = macro->body_count;
                    const uint32_t pc = macro->parameter_count;
                    if (pc == 1u && bc == 3u && F->body_kinds[b + 1u] == TAPE_FRONT_PASTE &&
                        ((front_kind_is_name(F->body_kinds[b]) && F->body_kinds[b + 2u] == TAPE_FRONT_PARAMETER) ||
                         (F->body_kinds[b] == TAPE_FRONT_PARAMETER && front_kind_is_name(F->body_kinds[b + 2u]))))
                    {
                        // 1-arg token-pasting macro (`#define __GLIBC_USE(F) __GLIBC_USE_ ## F`).
                        const uint8_t* const a0 = front_condition_ws(p + 1);
                        const bool lead = (uint32_t)((*a0 | 0x20u) - 'a') < 26u || *a0 == '_';
                        const uint8_t* const a1 = lead ? front_name_end(a0) : a0;
                        const uint32_t alen = (uint32_t)(a1 - a0);
                        const uint8_t* const close = lead && *a1 != '\\' ? front_condition_ws(a1) : a1;
                        ok = lead && *a1 != '\\' && *close == ')';
                        if (ok)
                        {
                            const bool param_second = F->body_kinds[b + 2u] == TAPE_FRONT_PARAMETER;
                            const uint32_t fixed_id = F->body_data[b + (param_second ? 0u : 2u)];
                            const char* const fixed_txt = tape_ident_text(&F->tape->idents, fixed_id);
                            const uint32_t flen = tape_ident_length(&F->tape->idents, fixed_id);
                            const uint32_t total = flen + alen;
                            ok = total <= 128u;
                            if (ok)
                            {
                                uint8_t pasted[128];
                                if (param_second)
                                {
                                    memcpy(pasted, fixed_txt, flen);
                                    memcpy(pasted + flen, a0, alen);
                                }
                                else
                                {
                                    memcpy(pasted, a0, alen);
                                    memcpy(pasted + alen, fixed_txt, flen);
                                }
                                const TapeSlot* const pslot = front_find_slot(F, pasted, total);
                                if (pslot == NULL)
                                {
                                    const uint32_t is_true = F->request->c23 && total == 4u && memcmp(pasted, "true", 4u) == 0;
                                    toks[count] = (FrontTok){ .data = is_true, .spell = spell, .kind = TAPE_INT, .flags = 0 };
                                    count += 1u;
                                }
                                else
                                {
                                    ok = front_condition_resolve_id(F, pslot->id, spell, id, toks + count);
                                    count += ok ? 1u : 0u;
                                }
                                next_q = close + 1;
                            }
                        }
                    }
                    else if (pc == 1u && bc == 4u && front_kind_is_name(F->body_kinds[b]) && F->body_kinds[b + 1u] == TAPE_LPAREN &&
                             F->body_kinds[b + 2u] == TAPE_FRONT_PARAMETER && F->body_kinds[b + 3u] == TAPE_RPAREN &&
                             front_macro_of(F, F->body_data[b]) != 0 &&
                             (F->macros[front_macro_of(F, F->body_data[b])].flags & BUSTER_FRONT_MACRO_BUILTIN) != 0 &&
                             F->macros[front_macro_of(F, F->body_data[b])].body >= FRONT_BUILTIN_QUERY)
                    {
                        // 1-arg builtin feature-query wrapper (`#define __glibc_has_attribute(attr) __has_attribute(attr)`).
                        const uint32_t query = F->macros[front_macro_of(F, F->body_data[b])].body - FRONT_BUILTIN_QUERY;
                        next_q = p;
                        ok = front_condition_feature_query(F, query, &next_q, spell, toks + count);
                        count += ok ? 1u : 0u;
                    }
                    else if ((macro->flags & BUSTER_FRONT_MACRO_PASTES) == 0 && pc <= 4u && bc >= 1u && count + bc <= BUSTER_FRONT_CONDITION_TOKENS)
                    {
                        // Simple 0..4-arg non-pasting function-like macro (`__GNUC_PREREQ(M, m)`, `__glibc_clang_prereq(M, m)`, etc.).
                        FrontTok args[4];
                        const uint8_t* ap = front_condition_ws(p + 1);
                        for (uint32_t ai = 0; ok && ai < pc; ai += 1u)
                        {
                            if (ai != 0)
                            {
                                ok = *ap == ',';
                                ap = ok ? front_condition_ws(ap + 1) : ap;
                            }
                            if (ok)
                            {
                                const uint32_t ac = *ap;
                                if (ac - (uint32_t)'0' < 10u)
                                {
                                    int64_t aval = 0;
                                    bool auns = false;
                                    const uint8_t* const aend = front_condition_number_ex(ap, &aval, &auns);
                                    if (aend != NULL && !auns && aval <= INT32_MAX)
                                    {
                                        args[ai] = (FrontTok){ .data = (uint32_t)aval, .spell = (uint32_t)(ap - F->text), .kind = TAPE_INT, .flags = 0 };
                                        ap = front_condition_ws(aend);
                                    }
                                    else
                                    {
                                        uint8_t ak = 0;
                                        uint32_t ad = 0;
                                        const uint8_t* const aend2 = front_number(F, ap, &ak, &ad);
                                        ok = aend2 != NULL && ak != TAPE_FRONT_UNTAKEN && *aend2 != '\\';
                                        args[ai] = (FrontTok){ .data = ad, .spell = (uint32_t)(ap - F->text), .kind = ak, .flags = 0 };
                                        ap = ok ? front_condition_ws(aend2) : ap;
                                    }
                                }
                                else if ((uint32_t)((ac | 0x20u) - 'a') < 26u || ac == '_')
                                {
                                    const uint8_t* const aend = front_name_end(ap);
                                    const uint32_t alen = (uint32_t)(aend - ap);
                                    ok = alen <= BUSTER_TAPE_IDENT_LENGTH_MAX && *aend != '\\';
                                    if (ok)
                                    {
                                        const TapeSlot* const aslot = front_find_slot(F, ap, alen);
                                        if (aslot == NULL)
                                        {
                                            const uint32_t is_true = F->request->c23 && alen == 4u && memcmp(ap, "true", 4u) == 0;
                                            args[ai] = (FrontTok){ .data = is_true, .spell = (uint32_t)(ap - F->text), .kind = TAPE_INT, .flags = 0 };
                                        }
                                        else
                                        {
                                            ok = front_condition_resolve_id(F, aslot->id, (uint32_t)(ap - F->text), 0, args + ai);
                                        }
                                        ap = front_condition_ws(aend);
                                    }
                                }
                                else
                                {
                                    ok = false;
                                }
                            }
                        }
                        ok = ok && *ap == ')';
                        if (ok)
                        {
                            for (uint32_t k = 0; ok && k < bc; k += 1u)
                            {
                                const uint8_t bk = F->body_kinds[b + k];
                                const uint32_t bd = F->body_data[b + k];
                                if (bk == TAPE_FRONT_PARAMETER)
                                {
                                    toks[count] = args[bd];
                                    count += 1u;
                                }
                                else if (BUSTER_TAPE_KIND_INT(bk) || bk == TAPE_NUMBER || front_condition_kind_punct(bk))
                                {
                                    toks[count] = (FrontTok){ .data = bd, .spell = spell, .kind = bk, .flags = 0 };
                                    count += 1u;
                                }
                                else if (front_kind_is_name(bk))
                                {
                                    ok = front_condition_resolve_id(F, bd, spell, id, toks + count);
                                    count += ok ? 1u : 0u;
                                }
                                else
                                {
                                    ok = false;
                                }
                            }
                            next_q = ap + 1;
                        }
                    }
                    else
                    {
                        ok = false;
                    }
                }
            }
            else
            {
                ok = false;
            }
        }
    }
    *q_out = next_q;
    *count_io = count;
    return ok;
}

// The kind of the punctuator at `q` in a condition's line, and its length, where it is one front_evaluate takes and no
// longer punctuator starts there (`<<=`, `&=`, `->`, a digraph): 0 otherwise.
static uint32_t front_condition_punctuator(const uint8_t* q, uint32_t* length)
{
    const uint8_t a = q[0];
    const uint8_t b = q[1];
    const uint8_t c = q[2];
    uint32_t kind = 0;
    uint32_t size = 1;
    switch (a)
    {
        case '(': kind = TAPE_LPAREN; break;
        case ')': kind = TAPE_RPAREN; break;
        case '~': kind = TAPE_TILDE; break;
        case '?': kind = TAPE_QUESTION; break;
        case ':': kind = b == ':' || b == '>' ? 0u : TAPE_COLON; break;
        case '!': kind = b == '=' ? TAPE_NE : TAPE_BANG; size = b == '=' ? 2u : 1u; break;
        case '=': kind = b == '=' ? TAPE_EQ : 0u; size = 2; break;
        case '<': kind = b == '<' ? (c == '=' ? 0u : TAPE_SHL) : b == '=' ? TAPE_LE : b == ':' || b == '%' ? 0u : TAPE_LT; size = b == '<' || b == '=' ? 2u : 1u; break;
        case '>': kind = b == '>' ? (c == '=' ? 0u : TAPE_SHR) : b == '=' ? TAPE_GE : TAPE_GT; size = b == '>' || b == '=' ? 2u : 1u; break;
        case '&': kind = b == '&' ? TAPE_AMPAMP : b == '=' ? 0u : TAPE_AMP; size = b == '&' ? 2u : 1u; break;
        case '|': kind = b == '|' ? TAPE_PIPEPIPE : b == '=' ? 0u : TAPE_PIPE; size = b == '|' ? 2u : 1u; break;
        case '^': kind = b == '=' ? 0u : TAPE_CARET; break;
        case '+': kind = b == '+' || b == '=' ? 0u : TAPE_PLUS; break;
        case '-': kind = b == '-' || b == '=' || b == '>' ? 0u : TAPE_MINUS; break;
        case '*': kind = b == '=' ? 0u : TAPE_STAR; break;
        case '/': kind = b == '=' || b == '*' || b == '/' ? 0u : TAPE_SLASH; break;
        case '%': kind = b == '=' || b == '>' || b == ':' ? 0u : TAPE_PERCENT; break;
        default: break;
    }
    *length = size;
    return kind;
}

// #if's and #elif's condition where front_condition_simple doesn't read it: its tokens made straight from its text as the
// full path's expansion would give them, and evaluated by front_evaluate, which bails as the full path would (the full
// path lexed the line, expanded its tokens by the engine and evaluated them). Its tokens are numbers (by the lexer's own
// front_number), names (front_condition_token), `defined`, and the punctuators front_evaluate takes, parentheses among
// them (`defined(__cplusplus) && (__cplusplus >= 201103L)`), with C's white space, comments and splices between them.
// True when the line was read (`*value` its value, the cursor at its newline); false with nothing read where the full
// path must read it: a name the engine must expand, a literal or punctuator front_evaluate doesn't take, a number the
// front doesn't take, a splice beside a token, more than BUSTER_FRONT_CONDITION_TOKENS tokens. Twice the simple
// reading's instructions on its lines, half the full path's on the rest.
static __attribute__((noinline)) bool front_condition_tokens(TapeFront* F, FrontCursor* cursor, bool* value)
{
    FrontTok toks[BUSTER_FRONT_CONDITION_TOKENS];
    uint32_t count = 0;
    const uint8_t* q = cursor->cur;
    bool ok = true;
    bool reading = true;
    bool raw = false;      // the next name is `defined`'s operand
    while (ok && reading)
    {
        const uint32_t c = *q;
        if (front_is_blank((uint8_t)c))
        {
            q += 1;
        }
        else if (c == '\\')
        {
            // A splice, white space where neither side is a token's byte (one inside a token is no line the front takes).
            ok = q[1] == '\n' && (front_is_blank(q[-1]) || front_is_blank(q[2]) || q[2] == '\n');
            q += 2;
        }
        else if (c == '/' && q[1] == '*')
        {
            const uint8_t* close = q + 2;
            while (!(close[0] == '*' && close[1] == '/') && close[0] != 0)
            {
                close += 1;
            }
            ok = close[0] != 0;
            q = close + 2;
        }
        else if (c == '/' && q[1] == '/')
        {
            while (*q != '\n' && *q != 0 && *q != '\\')
            {
                q += 1;
            }
            ok = *q == '\n';
        }
        else if (c == '\n')
        {
            reading = false;
        }
        else if (count >= BUSTER_FRONT_CONDITION_TOKENS)
        {
            ok = false;
        }
        else if ((uint32_t)((c | 0x20u) - 'a') < 26u || c == '_')
        {
            const uint8_t* const after = front_name_end(q);
            const uint32_t before_count = count;
            const uint8_t* next_q = after;
            ok = front_condition_expand_name(F, q, after, raw, &next_q, toks, &count);
            raw = ok && count == before_count + 1u && toks[before_count].data == F->id_defined && front_kind_is_name(toks[before_count].kind);
            q = next_q;
        }
        else if (c - (uint32_t)'0' < 10u || (c == '.' && q[1] - (uint32_t)'0' < 10u))
        {
            int64_t ival = 0;
            bool iuns = false;
            const uint8_t* const fast_after = c != '.' ? front_condition_number_ex(q, &ival, &iuns) : NULL;
            if (fast_after != NULL && !iuns && ival <= INT32_MAX)
            {
                toks[count] = (FrontTok){ .data = (uint32_t)ival, .spell = (uint32_t)(q - F->text), .kind = TAPE_INT, .flags = 0 };
                count += 1;
                q = fast_after;
            }
            else
            {
                uint8_t kind = 0;
                uint32_t data = 0;
                const uint8_t* const after = front_number(F, q, &kind, &data);
                ok = after != NULL && kind != TAPE_FRONT_UNTAKEN;
                toks[count] = (FrontTok){ .data = data, .spell = (uint32_t)(q - F->text), .kind = kind, .flags = 0 };
                count += 1;
                q = ok ? after : q;
            }
        }
        else
        {
            // (`defined`'s operand may stand in parentheses.)
            uint32_t length = 0;
            const uint32_t punctuator = front_condition_punctuator(q, &length);
            ok = punctuator != 0;
            toks[count] = (FrontTok){ .data = 0, .spell = (uint32_t)(q - F->text), .kind = (uint8_t)punctuator, .flags = 0 };
            count += 1;
            raw = raw && punctuator == TAPE_LPAREN;
            q += length;
        }
    }
    ok = ok && !F->bailed;
    if (ok)
    {
        cursor->cur = q;
        (void)front_evaluate(F, toks, count, value);
    }
    return ok;
}

// #if's and #elif's condition, from the cursor (after the directive's name) to the line's end.
static bool front_condition(TapeFront* F, FrontCursor* cursor, uint32_t directive_text)
{
    const uint32_t clock = front_clock(BUSTER_FRONT_CLOCK_CONDITION);
    bool value = false;
    // Once a name is poisoned the line is lexed whole, for front_poison_scan to see its names.
    const bool fast_simple = F->poison_count == 0;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    const bool fast_tokens = F->poison_count == 0 && !F->hrec_active;
#else
    const bool fast_tokens = F->poison_count == 0;
#endif
    if ((fast_simple && front_condition_simple(F, cursor, &value)) || F->bailed || (fast_tokens && front_condition_tokens(F, cursor, &value)) || F->bailed)
    {
    }
    else if (front_lex_line(F, &F->line, cursor) == FRONT_STOP_LINE && front_line_tokens(F, &F->line))
    {
        FrontLineRun run;
        if (front_line_expand(F, directive_text, &run))
        {
            (void)front_evaluate(F, F->obuf + run.start, run.count, &value);
            front_line_expand_end(F, &run);
        }
    }
    (void)front_clock(clock);
    return value;
}

// ---------------------------------------------------------------------------------------------------------------------
// Directives.

typedef enum FrontDirective
{
    FRONT_DIRECTIVE_NULL,
    FRONT_DIRECTIVE_IF,
    FRONT_DIRECTIVE_IFDEF,
    FRONT_DIRECTIVE_IFNDEF,
    FRONT_DIRECTIVE_ELIF,
    FRONT_DIRECTIVE_ELSE,
    FRONT_DIRECTIVE_ENDIF,
    FRONT_DIRECTIVE_DEFINE,
    FRONT_DIRECTIVE_UNDEF,
    FRONT_DIRECTIVE_INCLUDE,
    FRONT_DIRECTIVE_INCLUDE_NEXT,
    FRONT_DIRECTIVE_PRAGMA,
    FRONT_DIRECTIVE_LINE,
    FRONT_DIRECTIVE_OTHER      // one the front leaves the unit for when it is in a group that is read
} FrontDirective;

// A directive's name by its first 8 bytes, zero past the name, (key * BUSTER_FRONT_DIRECTIVE_HASH) >> 60: the
// multiplier gives each of the 12 keys a slot of its own (`include_next` is `include_` and a tail of `next`). A name
// that is no directive's meets another's slot or an empty one, whose key or length differs.
#define BUSTER_FRONT_DIRECTIVE_HASH UINT64_C(0x43d87a9738b079e1)
typedef struct FrontDirectiveName FrontDirectiveName;
struct FrontDirectiveName
{
    uint64_t key;
    uint32_t tail;      // bytes 8 to 11 of a name of 12
    uint8_t length;
    uint8_t directive;
};
#define BUSTER_FRONT_DIRECTIVE_KEY(a, b, c, d, e, f, g, h) \
    ((uint64_t)(a) | (uint64_t)(b) << 8 | (uint64_t)(c) << 16 | (uint64_t)(d) << 24 | (uint64_t)(e) << 32 | (uint64_t)(f) << 40 | (uint64_t)(g) << 48 | (uint64_t)(h) << 56)
static const FrontDirectiveName front_directive_names[16] = {
    [1] = { BUSTER_FRONT_DIRECTIVE_KEY('i', 'f', 0, 0, 0, 0, 0, 0), 0, 2, FRONT_DIRECTIVE_IF },
    [3] = { BUSTER_FRONT_DIRECTIVE_KEY('i', 'f', 'd', 'e', 'f', 0, 0, 0), 0, 5, FRONT_DIRECTIVE_IFDEF },
    [8] = { BUSTER_FRONT_DIRECTIVE_KEY('i', 'f', 'n', 'd', 'e', 'f', 0, 0), 0, 6, FRONT_DIRECTIVE_IFNDEF },
    [10] = { BUSTER_FRONT_DIRECTIVE_KEY('e', 'l', 'i', 'f', 0, 0, 0, 0), 0, 4, FRONT_DIRECTIVE_ELIF },
    [13] = { BUSTER_FRONT_DIRECTIVE_KEY('e', 'l', 's', 'e', 0, 0, 0, 0), 0, 4, FRONT_DIRECTIVE_ELSE },
    [4] = { BUSTER_FRONT_DIRECTIVE_KEY('e', 'n', 'd', 'i', 'f', 0, 0, 0), 0, 5, FRONT_DIRECTIVE_ENDIF },
    [12] = { BUSTER_FRONT_DIRECTIVE_KEY('d', 'e', 'f', 'i', 'n', 'e', 0, 0), 0, 6, FRONT_DIRECTIVE_DEFINE },
    [2] = { BUSTER_FRONT_DIRECTIVE_KEY('u', 'n', 'd', 'e', 'f', 0, 0, 0), 0, 5, FRONT_DIRECTIVE_UNDEF },
    [15] = { BUSTER_FRONT_DIRECTIVE_KEY('i', 'n', 'c', 'l', 'u', 'd', 'e', 0), 0, 7, FRONT_DIRECTIVE_INCLUDE },
    [7] = { BUSTER_FRONT_DIRECTIVE_KEY('i', 'n', 'c', 'l', 'u', 'd', 'e', '_'), (uint32_t)'n' | (uint32_t)'e' << 8 | (uint32_t)'x' << 16 | (uint32_t)'t' << 24, 12, FRONT_DIRECTIVE_INCLUDE_NEXT },
    [6] = { BUSTER_FRONT_DIRECTIVE_KEY('p', 'r', 'a', 'g', 'm', 'a', 0, 0), 0, 6, FRONT_DIRECTIVE_PRAGMA },
    [11] = { BUSTER_FRONT_DIRECTIVE_KEY('l', 'i', 'n', 'e', 0, 0, 0, 0), 0, 4, FRONT_DIRECTIVE_LINE },
};

// The directive whose `#` is at `at`: its name's kind, and the first byte after the name.
static FrontDirective front_directive_name(const uint8_t* at, const uint8_t** after)
{
    const uint8_t* q = at + 1;
    if (__builtin_expect(front_is_blank(*q), 0))
    {
        const __m128i b = _mm_loadu_si128((const __m128i*)q);
        const uint32_t sp = (uint32_t)(_mm_cmpeq_epi8_mask(b, _mm_set1_epi8(' ')) | _mm_cmpeq_epi8_mask(b, _mm_set1_epi8('\t')));
        q += _tzcnt_u32(~sp);
        while (__builtin_expect(front_is_blank(*q), 0))
        {
            q += 1;
        }
    }
    const uint8_t* const word = q;
    // The name's lowercase letters and underscores, 16 bytes at once (a longer run is no directive's name, and a text's
    // padding is past its end).
    const __m128i v = _mm_loadu_si128((const __m128i*)word);
    const uint32_t named = (uint32_t)(_mm_cmplt_epu8_mask(_mm_sub_epi8(v, _mm_set1_epi8('a')), _mm_set1_epi8(26)) | _mm_cmpeq_epi8_mask(v, _mm_set1_epi8('_')));
    const uint32_t length = (uint32_t)_tzcnt_u32(~named);
    q = word + length;
    // Its first 8 bytes, those past the name zero, by a perfect hash (front_directive_names); and the 4 after them for
    // a name of 12.
    const uint64_t first = (uint64_t)_mm_cvtsi128_si64(v);
    const uint64_t key = length >= 8u ? first : first & ((UINT64_C(1) << (length * 8u)) - 1u);
    const FrontDirectiveName* const entry = front_directive_names + ((key * BUSTER_FRONT_DIRECTIVE_HASH) >> 60);
    const bool known = entry->key == key && entry->length == length && (length <= 8u || (uint32_t)_mm_extract_epi32(v, 2) == entry->tail);
    FrontDirective directive = FRONT_DIRECTIVE_OTHER;
    // A name is the whole word: `#ifdefx` is no directive the front knows.
    const bool whole = !((*q >= 'A' && *q <= 'Z') || front_is_digit(*q) || *q == '$');
    if (length == 0)
    {
        directive = *q == '\n' || *q == 0 ? FRONT_DIRECTIVE_NULL : FRONT_DIRECTIVE_OTHER;
    }
    else if (whole && known)
    {
        directive = (FrontDirective)entry->directive;
    }
    *after = q;
    return directive;
}

// After a #define's line, the next line's own `#define`, at its first byte and followed by a space or a tab: true with
// the cursor past `define`, where front_directive_name leaves it, or false with the cursor unchanged (the next line is
// anything else, or starts with white space, or the file ends): the segment's loop looks at it then. The cursor is at
// the line's newline (a line read lazily) or past it. (A file's text is padded past its end, so its 8 bytes can be
// read.)
static inline __attribute__((always_inline)) bool front_define_next(FrontCursor* cursor)
{
    const uint8_t* const q = cursor->cur + (*cursor->cur == '\n' ? 1u : 0u);
    bool next = false;
    if (q < cursor->end && q[-1] == '\n' && q[0] == '#')
    {
        const uint8_t* p = q + 1u;
        while (*p == ' ' || *p == '\t')
        {
            p += 1u;
        }
        uint64_t w = 0;
        memcpy(&w, p, sizeof(w));
        const uint64_t w7 = w & UINT64_C(0x00ffffffffffffff);
        next = w7 == UINT64_C(0x0020656e69666564) || w7 == UINT64_C(0x0009656e69666564);
        if (next)
        {
            cursor->cur = p + 6u;
        }
    }
    return next;
}

// The rest of a directive's line, which must hold no token (a comment may be there).
static bool front_line_empty(TapeFront* F, FrontCursor* cursor)
{
    // Most often the line just ends.
    const uint8_t* q = cursor->cur;
    while (front_is_blank(*q))
    {
        q += 1;
    }
    // (Or after one comment, as `#endif /* NAME */` does: 814 of sqlite3.c's lines.)
    const uint8_t* const rest = *q == '\n' && q[-1] == '\\' ? NULL : front_line_rest(cursor, q);
    bool empty = rest != NULL;
    if (empty)
    {
        cursor->cur = rest;
    }
    else
    {
        empty = front_lex_line(F, &F->line, cursor) == FRONT_STOP_LINE && F->line.count == 0;
    }
    if (!empty)
    {
        front_bail(F, "tokens after a directive");
    }
    return empty;
}

// #ifdef's, #ifndef's and #undef's name when the line is just the name (SIMD name end + read-only lookup when
// need_id is false so undefined feature-test names never bloat TapeIdents, #3743).
static bool front_line_name_query(TapeFront* F, FrontCursor* cursor, bool need_id, bool record_query, uint32_t* id_out, bool* defined_out)
{
    const uint8_t* q = cursor->cur;
    while (front_is_blank(*q))
    {
        q += 1;
    }
    const uint8_t* const word = q;
    const bool lead_ok = (uint32_t)((*word | 0x20u) - 'a') < 26u || *word == '_';
    q = lead_ok ? front_name_end(word) : word;
    const uint32_t length = (uint32_t)(q - word);
    while (front_is_blank(*q))
    {
        q += 1;
    }
    bool ok = false;
    uint32_t id = 0;
    bool defined = false;
    if (length != 0 && length <= BUSTER_TAPE_IDENT_LENGTH_MAX && *q == '\n' && q[-1] != '\\' && q < cursor->end)
    {
        if (need_id)
        {
            const TapeSlot* const slot = front_intern_slot(F, word, length);
            if (slot != NULL)
            {
                id = slot->id;
                defined = (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0;
                cursor->cur = q;
                ok = true;
            }
        }
        else
        {
            const TapeSlot* const slot = front_find_slot(F, word, length);
            id = slot != NULL ? slot->id : 0;
            defined = slot != NULL && (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0;
            cursor->cur = q;
            ok = true;
        }
    }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    if (__builtin_expect(ok && record_query && F->hrec_active, 0))
    {
        front_hrec_read_exist_str(F, word, length, id, defined);
    }
#else
    (void)record_query;
#endif
    *id_out = id;
    *defined_out = defined;
    return ok;
}

static void front_guard_closed(TapeFront* F, FrontFile* file)
{
    // The conditional that just closed was the file's first #ifndef: the guard holds if nothing follows it.
    if (file->guard_state == BUSTER_FRONT_GUARD_OPEN && F->conditional_count + 1u == file->guard_depth)
    {
        file->guard_state = BUSTER_FRONT_GUARD_CLOSED;
    }
}

// Whether `at`, in a skipped group, is outside every string literal, character constant and line comment of its line
// (so a `/*` there opens a comment), as clang reads a group it skips: a literal ends at its quote, one without its
// quote takes the rest of its line, and a backslash before a newline joins two lines into one. The line is read from
// its start, or from the last block comment's end.
static bool front_skip_plain_at(const FrontCursor* cursor, const uint8_t* at)
{
    const uint8_t* line = at;
    bool simple = true;   // nothing before it on its line could hold it
    bool looking = true;
    while (looking)
    {
        if (line <= cursor->start || line == cursor->comment_end)
        {
            looking = false;
        }
        else if (line[-1] == '\n')
        {
            const uint8_t* s = line - 1;
            if (s > cursor->start && s[-1] == '\r')
            {
                s -= 1;
            }
            if (s > cursor->start && s[-1] == '\\')
            {
                line = s - 1;
            }
            else
            {
                looking = false;
            }
        }
        else
        {
            line -= 1;
            simple = simple && *line != '"' && *line != '\'' && *line != '/';
        }
    }
    bool opens = true;
    const uint8_t* r = simple ? at : line;
    while (opens && r < at)
    {
        const uint8_t c = *r;
        if (c == '"' || c == '\'')
        {
            // (Splices go first, as translation's second phase does: in `\\` before a newline the second backslash is
            // the splice's, and the first escapes the next line's first character.)
            const uint8_t* s = r + 1 + front_splices_at(r + 1);
            while (*s != c && *s != '\n' && *s != 0)
            {
                if (*s == '\\')
                {
                    s += 1;
                    s += front_splices_at(s);
                    s += *s != '\n' && *s != 0 ? 1 : 0;
                }
                else
                {
                    s += 1;
                }
                s += front_splices_at(s);
            }
            opens = *s == c && s < at;
            r = s + 1;
        }
        else if (c == '/' && r[1] == '/')
        {
            opens = false;
        }
        else
        {
            r += 1;
        }
    }
    return opens;
}

// A `\u`, `\U` or `\N` in a skipped group, outside the comments (#3820). Where no literal and no line comment holds it,
// clang reads it as it lexes the group's lines, and refuses a universal character name below U+00A0 (a basic
// character's, `$`, `@` and a control character's too) or a surrogate's; one past U+10FFFF and one with too few
// digits it passes. A named one (`\N{`) and one a splice breaks leave (wider).
static __attribute__((noinline, cold)) void front_skip_name(TapeFront* F, const FrontCursor* cursor, const uint8_t* at)
{
    if (front_skip_plain_at(cursor, at))
    {
        const uint32_t digits = at[1] == 'u' ? 4u : 8u;
        uint32_t point = 0;
        uint32_t read = 0;
        bool spliced = false;
        while (read < digits && !spliced)
        {
            const uint8_t h = at[2u + read];
            const uint32_t d = front_is_digit(h) ? (uint32_t)(h - '0') : (uint8_t)((h | 0x20u) - 'a') < 6u ? (uint32_t)((h | 0x20u) - 'a') + 10u : 16u;
            spliced = h == '\\';
            point = d < 16u ? point * 16u + d : point;
            read = d < 16u ? read + 1u : digits + 1u;
        }
        if (at[1] == 'N' ? at[2] == '{' : spliced || (read == digits && (point < 0xa0u || (point >= 0xd800u && point <= 0xdfffu))))
        {
            front_bail(F, "a universal character name clang refuses, in a skipped group");
        }
    }
}

static void front_conditional_push(TapeFront* F, uint8_t else_seen)
{
    if (F->conditional_count >= BUSTER_FRONT_CONDITIONALS)
    {
        front_bail(F, "conditionals nested too deep");
    }
    else
    {
        F->conditionals[F->conditional_count].else_seen = else_seen;
        F->conditional_count += 1;
    }
}

// What one block of a skipped group leaves for the next.
typedef struct FrontSkipCarry FrontSkipCarry;
struct FrontSkipCarry
{
    uint64_t in_comment;   // all ones: a block comment is open at the block's start
    uint64_t comment_off;  // bits 0 and 1: where a comment whose `*/` reached the last block's end stops
    uint64_t comment_edge; // bit 0: the block's first byte is the `*` of the `/*` that opened the comment
    uint64_t fresh;        // bit 0: only white space and comments lie between a line's start and the block
    uint64_t danger;       // bit 0: a quote or a `//` came earlier on the block's first line
    uint64_t spliced;      // bit 0: the block's first byte is a newline that the last block's backslash splices
};

// The first mark of a skipped group at or after `q`, 64 bytes a step: a `#`, which a directive starts with; a `%:`,
// the digraph for one; a `\u`, `\U` or `\N`, which may start a universal character name clang refuses (#3820); with
// raw strings, an `R"` that may start one (after a word's letter it starts none, as in "INTEGER"; L, u, U and u8's 8
// are a raw string's prefixes). At `end` or past it: there is none.
static inline __attribute__((always_inline)) const uint8_t* front_skip_mark(const TapeFront* F, const FrontCursor* cursor, const uint8_t* q, const bool raw_strings)
{
    const __m512i byte_hash = _mm512_set1_epi8('#');
    const __m512i byte_percent = _mm512_set1_epi8('%');
    const __m512i byte_colon = _mm512_set1_epi8(':');
    const __m512i byte_r = _mm512_set1_epi8('R');
    const __m512i byte_double = _mm512_set1_epi8('"');
    const __m512i byte_backslash = _mm512_set1_epi8('\\');
    const __m512i byte_case = _mm512_set1_epi8(0x20);
    const __m512i byte_u = _mm512_set1_epi8('u');
    const __m512i byte_n = _mm512_set1_epi8('N');
    const uint8_t* const end = cursor->end;
    const uint8_t* mark = NULL;
    while (mark == NULL)
    {
        if (q >= end)
        {
            mark = end;
        }
        else if (!raw_strings)
        {
            // 256B/step (4x AVX-512) fast scan when >= 256B remain; falls back to 64B/step near marks or EOF (#3743).
            while (q + 256u <= end)
            {
                const __m512i v0 = _mm512_loadu_si512(q);
                const __m512i v1 = _mm512_loadu_si512(q + 64);
                const __m512i v2 = _mm512_loadu_si512(q + 128);
                const __m512i v3 = _mm512_loadu_si512(q + 192);
                const __mmask64 m0 = _kor_mask64(_kor_mask64(_mm512_cmpeq_epi8_mask(v0, byte_hash), _mm512_cmpeq_epi8_mask(v0, byte_percent)), _mm512_cmpeq_epi8_mask(v0, byte_backslash));
                const __mmask64 m1 = _kor_mask64(_kor_mask64(_mm512_cmpeq_epi8_mask(v1, byte_hash), _mm512_cmpeq_epi8_mask(v1, byte_percent)), _mm512_cmpeq_epi8_mask(v1, byte_backslash));
                const __mmask64 m2 = _kor_mask64(_kor_mask64(_mm512_cmpeq_epi8_mask(v2, byte_hash), _mm512_cmpeq_epi8_mask(v2, byte_percent)), _mm512_cmpeq_epi8_mask(v2, byte_backslash));
                const __mmask64 m3 = _kor_mask64(_kor_mask64(_mm512_cmpeq_epi8_mask(v3, byte_hash), _mm512_cmpeq_epi8_mask(v3, byte_percent)), _mm512_cmpeq_epi8_mask(v3, byte_backslash));
                if (_kortestz_mask64_u8(_kor_mask64(m0, m1), _kor_mask64(m2, m3)))
                {
                    q += 256;
                }
                else
                {
                    q += m0 != 0 ? 0u : (m1 != 0 ? 64u : (m2 != 0 ? 128u : 192u));
                    break;
                }
            }
            if (q >= end)
            {
                mark = end;
            }
            else
            {
                // Single-load 64B step: only loads q + 1 on the rare block that actually contains `%` or `\` (#3743).
                const __m512i v = _mm512_loadu_si512(q);
                const __mmask64 h = _mm512_cmpeq_epi8_mask(v, byte_hash);
                const __mmask64 pct = _mm512_cmpeq_epi8_mask(v, byte_percent);
                const __mmask64 bs = _mm512_cmpeq_epi8_mask(v, byte_backslash);
                if (_kortestz_mask64_u8(_kor_mask64(h, pct), bs))
                {
                    q += 64;
                }
                else
                {
                    __mmask64 lines = h;
                    if (!_kortestz_mask64_u8(pct, bs))
                    {
                        const __m512i v1 = _mm512_loadu_si512(q + 1);
                        const __mmask64 names = _kor_mask64(_mm512_mask_cmpeq_epi8_mask(bs, _mm512_or_si512(v1, byte_case), byte_u), _mm512_mask_cmpeq_epi8_mask(bs, v1, byte_n));
                        lines = _kor_mask64(lines, _kor_mask64(_mm512_mask_cmpeq_epi8_mask(pct, v1, byte_colon), names));
                    }
                    if (lines != 0)
                    {
                        mark = q + _tzcnt_u64((uint64_t)lines);
                    }
                    else
                    {
                        q += 64;
                    }
                }
            }
        }
        else
        {
            // Single-load fast scan: detects `#`, `%`, `\`, or `R"` (including `R` at byte 63) without a second 64B load (#3743).
            const __m512i v = _mm512_loadu_si512(q);
            const uint64_t h = _mm512_cmpeq_epi8_mask(v, byte_hash);
            const uint64_t pct = _mm512_cmpeq_epi8_mask(v, byte_percent);
            const uint64_t bs = _mm512_cmpeq_epi8_mask(v, byte_backslash);
            const uint64_t r = _mm512_cmpeq_epi8_mask(v, byte_r);
            const uint64_t dq = _mm512_cmpeq_epi8_mask(v, byte_double);
            const uint64_t maybe_raw = (r & (dq >> 1)) | (r & (UINT64_C(1) << 63));
            if (__builtin_expect((h | pct | bs | maybe_raw) == 0, 1))
            {
                q += 64;
            }
            else
            {
                const __m512i v1 = _mm512_loadu_si512(q + 1);
                const uint64_t names = bs != 0 ? (uint64_t)_kor_mask64(_mm512_mask_cmpeq_epi8_mask(bs, _mm512_or_si512(v1, byte_case), byte_u), _mm512_mask_cmpeq_epi8_mask(bs, v1, byte_n)) : 0u;
                const uint64_t lines = h | (pct != 0 ? (uint64_t)_mm512_mask_cmpeq_epi8_mask(pct, v1, byte_colon) : 0u) | names;
                const uint64_t raws = maybe_raw != 0 ? (uint64_t)_mm512_mask_cmpeq_epi8_mask(maybe_raw, v1, byte_double) : 0u;
                uint64_t marks = lines;
                uint64_t maybe = raws;
                while (maybe != 0)
                {
                    const uint8_t* const w = q + _tzcnt_u64(maybe);
                    const bool starts = w == cursor->start || (F->classes[w[-1]] & BUSTER_FRONT_CODE_LETTER) == 0 || w[-1] == 'L' || w[-1] == 'u' || w[-1] == 'U' || w[-1] == '8';
                    marks |= starts ? maybe & (0u - maybe) : 0u;
                    maybe &= maybe - 1u;
                }
                if (marks != 0)
                {
                    mark = q + _tzcnt_u64(marks);
                }
                else
                {
                    q += 64;
                }
            }
        }
    }
    return mark;
}

// The scan's state after a stretch of a skipped group that it passed without following (`from`, past the text's
// `start`, where no comment was open, to `at`): the start of a line at or before `at` that is a line's start for
// certain, the byte after a newline that no backslash splices, with no block comment open there. NULL when the bytes
// don't say (the scan then follows the stretch from `from` after all).
//
// The nearest comment edge before the line decides. After a `*/` no comment is open, whatever came before: one was
// open and ended there, or none was and none is; a string or a line comment that held the `*/` ends with its line.
// After a `/*` one may be open (not if a literal or a line comment holds it): the line asked about becomes that
// `/*`'s own, which the scan then reads. What the pairs' masks can't see says nothing: a `/` before a backslash
// (a splice may put a `*` after it), a `*/` whose `*` follows a `/` or a splice, a `*/` before a `*`.
static __attribute__((noinline)) const uint8_t* front_skip_line(const uint8_t* start, const uint8_t* from, const uint8_t* at)
{
    const __m512i byte_newline = _mm512_set1_epi8('\n');
    const __m512i byte_slash = _mm512_set1_epi8('/');
    const __m512i byte_star = _mm512_set1_epi8('*');
    const __m512i byte_backslash = _mm512_set1_epi8('\\');
    const uint8_t* target = at;
    const uint8_t* result = NULL;
    uint32_t tries = 8;
    while (tries != 0)
    {
        tries -= 1;
        // The line's start: after the last newline of the stretch before `target`. (Blocks from `from`: the scan
        // has loaded every one.)
        const uint8_t* line = NULL;
        if (target > from)
        {
            const uint8_t* base = from + ((uint64_t)(target - 1 - from) & ~UINT64_C(63));
            uint64_t keep = _bzhi_u64(~UINT64_C(0), (uint32_t)(target - base));
            bool searching = true;
            while (searching)
            {
                const uint64_t newline = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(base), byte_newline) & keep;
                if (newline != 0)
                {
                    line = base + (64u - (uint32_t)_lzcnt_u64(newline));
                    searching = false;
                }
                else if (base == from)
                {
                    searching = false;
                }
                else
                {
                    base -= 64;
                    keep = ~UINT64_C(0);
                }
            }
        }
        // Its newline ends a line unless a backslash is before it, with white space between them or none.
        const uint8_t* s = line != NULL ? line - 1 : start;
        while (s > start && front_is_blank(s[-1]))
        {
            s -= 1;
        }
        if (line == NULL)
        {
            tries = 0;
        }
        else if (s > start && s[-1] == '\\')
        {
            target = s - 1;
        }
        else
        {
            const uint8_t* base = from + ((uint64_t)(line - 1 - from) & ~UINT64_C(63));
            uint64_t keep = _bzhi_u64(~UINT64_C(0), (uint32_t)(line - base));
            uint32_t found = 0;   // 1: no comment is open at the line; 2: a `/*` at `target` may open one; 3: unknown
            while (found == 0)
            {
                const __m512i v = _mm512_loadu_si512(base);
                const __m512i v1 = _mm512_loadu_si512(base + 1);
                const uint64_t slash = _mm512_cmpeq_epi8_mask(v, byte_slash) & keep;
                const uint64_t star = _mm512_cmpeq_epi8_mask(v, byte_star) & keep;
                const uint64_t opens = slash & _mm512_cmpeq_epi8_mask(v1, byte_star);
                const uint64_t closes = star & _mm512_cmpeq_epi8_mask(v1, byte_slash);
                const uint64_t joints = slash & _mm512_cmpeq_epi8_mask(v1, byte_backslash);
                if ((opens | closes) == 0)
                {
                    if (joints != 0 || (base == from && from[-1] == '/' && from[0] == '\\'))
                    {
                        found = 3;
                    }
                    else if (base == from)
                    {
                        found = 1;
                    }
                    else
                    {
                        base -= 64;
                        keep = ~UINT64_C(0);
                    }
                }
                else
                {
                    const uint32_t last = 63u - (uint32_t)_lzcnt_u64(opens | closes);
                    const uint8_t* const edge = base + last;
                    if (((joints >> last) >> 1) != 0)
                    {
                        found = 3;
                    }
                    else if (((opens >> last) & 1u) != 0)
                    {
                        target = edge;
                        found = 2;
                    }
                    else if (edge[-1] == '/')
                    {
                        // `/*/`: the comment it opens or the one it ends.
                        target = edge - 1;
                        found = 2;
                    }
                    else
                    {
                        // A `*/`: no comment is open after it, unless a splice puts its `*` after a `/`.
                        const bool first = edge[-1] == '\n';
                        const uint8_t* r = edge - 1;
                        while (first && r > start && front_is_blank(r[-1]))
                        {
                            r -= 1;
                        }
                        found = first && r > start && r[-1] == '\\' ? 3 : 1;
                    }
                }
            }
            if (found == 1)
            {
                result = line;
            }
            tries = found == 2 ? tries : 0;
        }
    }
    return result;
}

// A group that isn't read, from the file's cursor: a scan for the lines that are directives and for the comments that
// could hide one, nothing else, 64 bytes a step. The comments are a mask (the prefix XOR of their opens and closes); a
// line's first token is where a carry from the line's start stops after the white space and comments it runs through;
// and a `/*` after a quote or a `//` on its line, which a literal or a line comment may hold, is looked at by scalar
// code, as is everything else that is rare (a splice next to a `/` or `*`, comments' bits that aren't plain).
// `taken`: a group of this conditional was read, so the scan goes to its #endif; otherwise it stops at the first
// #elif that is true or at #else, with the conditional pushed. `else_seen` is the conditional's so far.
typedef enum FrontSkipStop
{
    FRONT_SKIP_DONE = 0,   // finished cleanly (cursor->cur updated) or F->bailed
    FRONT_SKIP_ENDIF_SLOW, // outer #endif whose trailing line needs front_line_empty (cursor->cur = after)
    FRONT_SKIP_ELSE_SLOW,  // outer #else whose trailing line needs front_line_empty (cursor->cur = after)
    FRONT_SKIP_ELIF,       // outer #elif when !taken needs front_condition (cursor->cur = after, *at_out = at)
} FrontSkipStop;

// Leaf-only scanner for a skipped conditional group (never calls front_line_empty or front_condition, so the call
// graph stays strictly acyclic). Resolves plain #endif / #else via front_line_rest; returns a non-DONE stop only when
// an outer #endif/#else needs full line lexing or an outer #elif needs condition evaluation.
static __attribute__((noinline)) FrontSkipStop front_skip_scan(TapeFront* F, FrontFile* file, bool taken, uint64_t* else_bits_io, const uint8_t** at_out)
{
    FrontCursor* const cursor = &file->cursor;
    const uint8_t* const end = cursor->end;
    const __m512i byte_hash = _mm512_set1_epi8('#');
    const __m512i byte_slash = _mm512_set1_epi8('/');
    const __m512i byte_star = _mm512_set1_epi8('*');
    const __m512i byte_newline = _mm512_set1_epi8('\n');
    const __m512i byte_backslash = _mm512_set1_epi8('\\');
    const __m512i byte_space = _mm512_set1_epi8(' ');
    const __m512i byte_tab = _mm512_set1_epi8('\t');
    const __m512i byte_five = _mm512_set1_epi8(5);
    const __m512i byte_double = _mm512_set1_epi8('"');
    const __m512i byte_single = _mm512_set1_epi8('\'');
    const __m512i byte_percent = _mm512_set1_epi8('%');
    const __m512i byte_r = _mm512_set1_epi8('R');
    const __m512i byte_case = _mm512_set1_epi8(0x20);
    const __m512i byte_u = _mm512_set1_epi8('u');
    const __m512i byte_n = _mm512_set1_epi8('N');
    const bool raw_strings = F->request->raw_strings != 0;
    const uint32_t clock = front_clock(BUSTER_FRONT_CLOCK_SKIP);
    const uint8_t* q = cursor->cur;
    const uint8_t* const skip_from = q;
    uint64_t else_bits = *else_bits_io;
    uint32_t depth = 0;
    bool skipping = true;
    FrontSkipStop stop = FRONT_SKIP_DONE;
    FrontSkipCarry carry = { 0 };
    // The scan starts after a directive's line: at its newline, or at the next line's first byte.
    carry.fresh = q == cursor->start || q[-1] == '\n';
    const uint8_t* hold = cursor->start;   // the scan follows every block up to here
    while (skipping && !F->bailed)
    {
        if (q >= end)
        {
            front_bail(F, "a conditional without its #endif");
        }
        else
        {
            const __m512i v = _mm512_loadu_si512(q);
            const uint64_t hash = _mm512_cmpeq_epi8_mask(v, byte_hash);
            const uint64_t pct = _mm512_cmpeq_epi8_mask(v, byte_percent);
            const uint64_t dq_mask = _mm512_cmpeq_epi8_mask(v, byte_double);
            const uint64_t r_mask = raw_strings ? (uint64_t)_mm512_cmpeq_epi8_mask(v, byte_r) : 0u;
            const uint64_t maybe_raw = raw_strings ? ((r_mask & (dq_mask >> 1)) | (r_mask & (UINT64_C(1) << 63))) : 0u;
            bool jumped = false;
            // A quiet stretch: when the current 64 bytes have no `#`, `%`, or `R"` (or trailing `R`), skip straight
            // to the next mark via front_skip_mark without reloading `v` on short blocks that already contain `#` (#3743).
            // A `\u`, `\U` or `\N` in them is a mark too (#4688): the jump starts past these 64 bytes, and the
            // universal character name's check is the block's own.
            const uint64_t backslashes = _mm512_cmpeq_epi8_mask(v, byte_backslash);
            const uint64_t named = backslashes == 0 ? 0u : _mm512_mask_cmpeq_epi8_mask(backslashes, _mm512_or_si512(_mm512_loadu_si512(q + 1), byte_case), byte_u) |
                                                            _mm512_mask_cmpeq_epi8_mask(backslashes, _mm512_loadu_si512(q + 1), byte_n);
            if (q > hold && carry.in_comment == 0 && (hash | pct | maybe_raw | named) == 0)
            {
                const uint8_t* const mark = front_skip_mark(F, cursor, q + 64, raw_strings);
                const uint8_t* const line = mark < end ? front_skip_line(cursor->start, q, mark) : NULL;
                hold = mark < end ? mark : end;
                BUSTER_FRONT_COUNT(line != NULL ? 31 : 32, 1);
                BUSTER_FRONT_COUNT(33, (uint64_t)(mark - q) >> 6);
                if (line != NULL)
                {
                    q = line;
                    memset(&carry, 0, sizeof(carry));
                    carry.fresh = 1;
                    jumped = true;
                }
            }
            if (!jumped)
            {
                const __m512i v1 = _mm512_loadu_si512(q + 1);
                const uint64_t slash = _mm512_cmpeq_epi8_mask(v, byte_slash);
                const uint64_t star = _mm512_cmpeq_epi8_mask(v, byte_star);
                const uint64_t next_slash = _mm512_cmpeq_epi8_mask(v1, byte_slash);
                const uint64_t opens = slash & _mm512_cmpeq_epi8_mask(v1, byte_star);
                const uint64_t closes_all = star & next_slash & ~carry.comment_edge;
                // (A `*` before a backslash may close a comment through a line splice: scalar code's.)
                const uint64_t spliced_stars = star & _mm512_cmpeq_epi8_mask(v1, byte_backslash);
                BUSTER_FRONT_COUNT(19, 1);
                // What a block must have for the scan to care: a `#`, a quote, a backslash, a comment's edge, a `//`, a
                // digraph's `%`.
                // (An `R` before a quote, which a raw string may start with: also where the quote is the next block's first byte.)
                const uint64_t raws = maybe_raw != 0 ? (uint64_t)_mm512_mask_cmpeq_epi8_mask(maybe_raw, v1, byte_double) : 0u;
                const uint64_t special = dq_mask | _mm512_cmpeq_epi8_mask(v, byte_single) |
                                         _mm512_cmpeq_epi8_mask(v, byte_backslash) | pct | opens | closes_all | (slash & next_slash) | raws;
            const uint64_t marks = hash | special;
            if (carry.in_comment != 0 && (closes_all | carry.comment_off | spliced_stars) == 0)
            {
                // Inside a comment that doesn't end in this block.
                carry.comment_edge = 0;
                q += 64;
            }
            else if ((marks | carry.in_comment | carry.comment_off | carry.comment_edge | carry.spliced) == 0)
            {
                // Outside every comment, and none of those: no directive, no comment and no splice is here, so
                // the block only moves the two carries that follow a line.
                const uint64_t newline = _mm512_cmpeq_epi8_mask(v, byte_newline);
                // (A NUL is white space in a skipped group, as clang reads one, #4688.)
                const uint64_t solid = ~(_mm512_cmpeq_epi8_mask(v, byte_space) | _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, byte_tab), byte_five) | _mm512_testn_epi8_mask(v, v));
                const uint64_t after = newline != 0 ? solid >> (63u - (uint32_t)_lzcnt_u64(newline)) : solid;
                carry.fresh = (uint64_t)(after == 0) & (newline != 0 ? UINT64_C(1) : carry.fresh);
                carry.danger = newline != 0 ? 0 : carry.danger;
                q += 64;
            }
            else
            {
                const bool plain_hash = (special | carry.in_comment | carry.comment_off | carry.comment_edge | carry.spliced) == 0;
                uint64_t lines = 0;
                uint64_t fresh = 0;
                uint64_t fresh_out = 0;
                uint64_t line_ends = 0;
                uint64_t comment = 0;
                uint64_t closes = 0;
                uint64_t irregular = 0;
                uint64_t splices = 0;
                uint64_t danger_out = 0;
                uint32_t limit = 64u;
                if (plain_hash)
                {
                    // Plain `#`-only block (no comments, quotes, backslashes, or digraphs): skips CLMUL, splices, danger, and odd checks (#3743).
                    line_ends = _mm512_cmpeq_epi8_mask(v, byte_newline);
                    const uint64_t blank = _mm512_cmpeq_epi8_mask(v, byte_space) | _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, byte_tab), byte_five) | _mm512_testn_epi8_mask(v, v);
                    const uint64_t transparent = blank & ~line_ends;
                    const uint64_t starts = line_ends << 1;
                    unsigned long long fresh_sum = 0;
                    fresh_out = _addcarry_u64((unsigned char)carry.fresh, transparent, starts, &fresh_sum);
                    fresh = (((uint64_t)fresh_sum ^ transparent ^ starts) | starts);
                    lines = hash & fresh & ~transparent;
                    danger_out = line_ends != 0 ? 0 : carry.danger;
                }
                else
                {
                    closes = closes_all & ~(opens << 1);
                    const uint64_t toggles = opens ^ (closes << 2) ^ carry.comment_off;
                    comment = front_comment_mask(opens, (closes << 2) | carry.comment_off, carry.in_comment & 1u);
                    const uint64_t before = comment ^ toggles;
                    // (A comment that opens right where another ends is plain: their toggles at that place cancel.)
                    irregular = (opens & before & ~((closes << 2) | carry.comment_off)) | (closes & ~before);
                    // Lines: a newline outside the comments that no backslash splices ends one.
                    const uint64_t newline = _mm512_cmpeq_epi8_mask(v, byte_newline);
                    const uint64_t backslash = _mm512_cmpeq_epi8_mask(v, byte_backslash) & ~comment;
                    splices = backslash & _mm512_cmpeq_epi8_mask(v1, byte_newline);
                    line_ends = newline & ~comment & ~((splices << 1) | carry.spliced);
                    // A line's first token: where the carry from the line's start stops.
                    const uint64_t blank = _mm512_cmpeq_epi8_mask(v, byte_space) | _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, byte_tab), byte_five) | _mm512_testn_epi8_mask(v, v);
                    const uint64_t transparent = (blank | comment | splices) & ~line_ends;
                    const uint64_t starts = line_ends << 1;
                    unsigned long long fresh_sum = 0;
                    fresh_out = _addcarry_u64((unsigned char)carry.fresh, transparent, starts, &fresh_sum);
                    fresh = (((uint64_t)fresh_sum ^ transparent ^ starts) | starts);   // a token here would be its line's first
                    const uint64_t directives = hash & fresh & ~transparent;
                    // What a literal or a line comment may hold: the rest of a line after a quote or a `//`.
                    const uint64_t danger = (dq_mask | _mm512_cmpeq_epi8_mask(v, byte_single) | (slash & next_slash)) & ~comment;
                    const uint64_t through = ~line_ends;
                    unsigned long long danger_sum = 0;
                    danger_out = _addcarry_u64((unsigned char)carry.danger, through, danger, &danger_sum);
                    const uint64_t held = (((uint64_t)danger_sum ^ through) | danger) & through;
                    // What scalar code must look at: the first of these ends the block's masks.
                    const uint64_t next_blank = (_mm512_cmpeq_epi8_mask(v1, byte_space) | _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v1, byte_tab), byte_five)) & ~_mm512_cmpeq_epi8_mask(v1, byte_newline);
                    // (A `/` or `*` that was the last block's last byte is before this block's first.)
                    const uint64_t joint = (uint64_t)(q > cursor->start && (q[-1] == '/' || q[-1] == '*'));
                    // (A `\u`, `\U` or `\N` outside the comments: a universal character name, front_skip_name.)
                    const uint64_t names = backslash & (_mm512_cmpeq_epi8_mask(_mm512_or_si512(v1, byte_case), byte_u) | _mm512_cmpeq_epi8_mask(v1, byte_n));
                    const uint64_t odd = irregular | (opens & ~before & held) | (backslash & next_blank) | (splices & (((slash | star) << 1) | joint)) | (spliced_stars & comment) | names |
                                         (pct & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8(':')) & fresh & ~transparent) |
                                         (raws & ~comment);
                    limit = odd != 0 ? (uint32_t)_tzcnt_u64(odd) : 64u;
                    const uint64_t below = _bzhi_u64(~UINT64_C(0), limit);
                    // The last comment that ended before the limit: where a scalar look at a later line starts from.
                    const uint64_t ended = closes & below;
                    if (ended != 0)
                    {
                        cursor->comment_end = q + (63u - (uint32_t)_lzcnt_u64(ended)) + 2u;
                    }
                    lines = directives & below;
                }
                while (lines != 0 && skipping && !F->bailed)
                {
                    const uint8_t* const at = q + _tzcnt_u64(lines);
                    lines &= lines - 1u;
                    BUSTER_FRONT_COUNT(21, 1);
                    // Only a conditional's directive matters here, and its name starts with `i` or `e` (or after a
                    // splice): most of a skipped group's directives are #define, passed at their first letter.
                    const uint8_t* word = at + 1;
                    while (front_is_blank(*word))
                    {
                        word += 1;
                    }
                    const uint8_t* after = at;
                    const FrontDirective directive = *word == 'i' || *word == 'e' || *word == '\\' ? front_directive_name(at, &after) : FRONT_DIRECTIVE_NULL;
                    if (*after == '\\' && (after[1] == '\n' || after[1] == '\r'))
                    {
                        // (A name that goes on after a splice is clang's whole name.)
                        front_bail(F, "a line splice inside a token");
                    }
                    else if ((word[0] == '/' && word[1] == '*') || (*word == 0 && word < end))
                    {
                        // A comment or a NUL between the `#` and its name is white space (#4688): `#/**/else` is an #else.
                        front_bail(F, "a comment or a NUL after a skipped line's #");
                    }
                    else if (directive == FRONT_DIRECTIVE_IF || directive == FRONT_DIRECTIVE_IFDEF || directive == FRONT_DIRECTIVE_IFNDEF)
                    {
                        depth += 1;
                        if (depth >= BUSTER_FRONT_SKIP_DEPTH)
                        {
                            front_bail(F, "conditionals nested too deep");
                        }
                        else
                        {
                            else_bits &= ~(UINT64_C(1) << depth);
                        }
                    }
                    else if (directive == FRONT_DIRECTIVE_ENDIF)
                    {
                        if (depth != 0)
                        {
                            depth -= 1;
                        }
                        else
                        {
                            const uint8_t* r = after;
                            while (front_is_blank(*r))
                            {
                                r += 1;
                            }
                            const uint8_t* const rest = *r == '\n' && r[-1] == '\\' ? NULL : front_line_rest(cursor, r);
                            if (rest != NULL)
                            {
                                cursor->cur = rest;
                                front_guard_closed(F, file);
                            }
                            else
                            {
                                cursor->cur = after;
                                stop = FRONT_SKIP_ENDIF_SLOW;
                            }
                            skipping = false;
                        }
                    }
                    else if (directive == FRONT_DIRECTIVE_ELSE || directive == FRONT_DIRECTIVE_ELIF)
                    {
                        if (((else_bits >> depth) & 1u) != 0)
                        {
                            front_bail(F, "a directive after its conditional's #else");
                        }
                        else if (directive == FRONT_DIRECTIVE_ELSE)
                        {
                            else_bits |= UINT64_C(1) << depth;
                        }
                        if (depth == 0 && file->guard_state == BUSTER_FRONT_GUARD_OPEN && F->conditional_count + 1u == file->guard_depth)
                        {
                            file->guard_state = BUSTER_FRONT_GUARD_NONE;
                        }
                        if (depth == 0 && !taken && !F->bailed)
                        {
                            if (directive == FRONT_DIRECTIVE_ELSE)
                            {
                                const uint8_t* r = after;
                                while (front_is_blank(*r))
                                {
                                    r += 1;
                                }
                                const uint8_t* const rest = *r == '\n' && r[-1] == '\\' ? NULL : front_line_rest(cursor, r);
                                if (rest != NULL)
                                {
                                    cursor->cur = rest;
                                    front_conditional_push(F, 1);
                                }
                                else
                                {
                                    cursor->cur = after;
                                    stop = FRONT_SKIP_ELSE_SLOW;
                                }
                            }
                            else
                            {
                                cursor->cur = after;
                                *at_out = at;
                                stop = FRONT_SKIP_ELIF;
                            }
                            skipping = false;
                        }
                    }
                    else if (directive == FRONT_DIRECTIVE_OTHER && after - at >= 8 && (memcmp(after - 7, "elifdef", 7) == 0 || memcmp(after - 8, "elifndef", 8) == 0))
                    {
                        // (Nested too: before C23 clang warns of one wherever it is, #4688.)
                        front_bail(F, "#elifdef or #elifndef");
                    }
                }
                if (!skipping || F->bailed)
                {
                    q = cursor->cur;
                }
                else if (limit == 64u)
                {
                    carry.in_comment = UINT64_C(0) - (comment >> 63);
                    carry.comment_off = closes >> 62;
                    carry.comment_edge = opens >> 63;
                    carry.fresh = fresh_out | (line_ends >> 63);
                    carry.danger = danger_out;
                    carry.spliced = splices >> 63;
                    q += 64;
                }
                else
                {
                    // The odd place: scalar code decides, and the masks start again after it. (The rest of its line
                    // counts as after a quote, so that every later `/*` on it is looked at too.)
                    const uint8_t* const at = q + limit;
                    const uint64_t fresh_here = (fresh >> limit) & 1u;
                    const bool inside = (((irregular & opens) >> limit) & 1u) != 0;
                    // (A `/*` whose slash ends the comment it seems to be in, as in `*/*`: the comment just ends.)
                    const bool closing = ((((closes << 1) | (carry.comment_off >> 1)) >> limit) & 1u) != 0;
                    const bool within = !inside && (((spliced_stars & comment & ~opens) >> limit) & 1u) != 0;
                    // (The `*` of the comment's own `/*` closes nothing.)
                    const uint32_t own_star = (uint32_t)((((opens << 1) | carry.comment_edge) >> limit) & 1u);
                    BUSTER_FRONT_COUNT(20, 1);
                    memset(&carry, 0, sizeof(carry));
                    carry.danger = 1;
                    q = at + 1;
                    if (at >= end)
                    {
                        q = end;
                    }
                    else if (inside && closing)
                    {
                        cursor->comment_end = at + 1;
                        carry.fresh = fresh_here;
                    }
                    else if (inside || within || (at[0] == '/' && at[1] == '*' && front_skip_plain_at(cursor, at)))
                    {
                        // A comment: one that is open here already (a `/*` inside it, a `*` before a splice), or one
                        // that opens here.
                        const uint8_t* const close = front_comment_close(within ? at + own_star : inside ? at + 1 : at + 2, end);
                        if (close == NULL)
                        {
                            front_bail(F, "an unterminated comment");
                        }
                        else
                        {
                            cursor->comment_end = close;
                            carry.fresh = fresh_here;
                            q = close;
                        }
                    }
                    else if (at[0] == '\\' && ((at[1] | 0x20u) == 'u' || at[1] == 'N'))
                    {
                        front_skip_name(F, cursor, at);
                    }
                    else if (at[0] == '\\')
                    {
                        // A backslash before white space or after a `/` or `*`: a splice when a newline follows.
                        const uint8_t* r = at + 1;
                        while (front_is_blank(*r))
                        {
                            r += 1;
                        }
                        if (*r == '\n')
                        {
                            const bool plain = r == at + 1 || (r == at + 2 && at[1] == '\r');
                            const uint8_t* const next = r + 1 + front_splices_at(r + 1);
                            const bool joins = at > cursor->start && (at[-1] == '/' || at[-1] == '*') && (*next == '/' || *next == '*');
                            if (!plain)
                            {
                                front_bail(F, "a backslash and its newline apart");
                            }
                            else if (joins)
                            {
                                front_bail(F, "a line splice inside a token");
                            }
                            else
                            {
                                carry.fresh = fresh_here;
                                q = r + 1;
                            }
                        }
                    }
                    else if (at[0] == '%')
                    {
                        if (fresh_here != 0)
                        {
                            front_bail(F, "a digraph");
                        }
                    }
                    else if (at[0] == 'R' && at[1] == '"')
                    {
                        // R"...", LR"..." and (from C11) u8R, uR, UR: a raw string where a literal may start.
                        const uint8_t* w = at;
                        while (w > cursor->start && (F->classes[w[-1]] & BUSTER_FRONT_CODE_LETTER) != 0)
                        {
                            w -= 1;
                        }
                        const uint32_t prefix = (uint32_t)(at - w);
                        const bool raw = prefix == 0 || (prefix == 1 && w[0] == 'L') || (F->request->raw_strings > 1 && ((prefix == 1 && (w[0] == 'u' || w[0] == 'U')) || (prefix == 2 && w[0] == 'u' && w[1] == '8')));
                        if (raw && front_skip_plain_at(cursor, w))
                        {
                            front_bail(F, "a raw string literal in a skipped group");
                        }
                    }
                }
            }
            }
        }
    }
    cursor->cur = q;
    *else_bits_io = else_bits;
    BUSTER_FRONT_COUNT(23, (uint64_t)(q - skip_from));
    BUSTER_FRONT_COUNT(24, 1);
    (void)skip_from;
    (void)front_clock(clock);
    return stop;
}

static __attribute__((noinline)) void front_skip(TapeFront* F, FrontFile* file, bool taken, bool else_seen)
{
    FrontCursor* const cursor = &file->cursor;
    uint64_t else_bits = else_seen ? 1u : 0u;
    bool running = true;
    while (running && !F->bailed)
    {
        const uint8_t* at = NULL;
        const FrontSkipStop stop = front_skip_scan(F, file, taken, &else_bits, &at);
        if (stop == FRONT_SKIP_DONE || F->bailed)
        {
            running = false;
        }
        else if (stop == FRONT_SKIP_ENDIF_SLOW)
        {
            (void)front_line_empty(F, cursor);
            front_guard_closed(F, file);
            running = false;
        }
        else if (stop == FRONT_SKIP_ELSE_SLOW)
        {
            if (front_line_empty(F, cursor))
            {
                front_conditional_push(F, 1);
            }
            running = false;
        }
        else if (front_condition(F, cursor, (uint32_t)(at - F->text)))
        {
            front_conditional_push(F, 0);
            running = false;
        }
    }
}

static void front_include(TapeFront* F, FrontFile* file, const uint8_t* at, bool next, uint8_t prev_guard_state);

#if BUSTER_TAPE_REPORT
// ---------------------------------------------------------------------------------------------------------------------
// The reporting variant (#4403): where every token of the window was written (Tape.places, Tape.origins), for what
// the generator says of it (c_tape_report.c). As -g's lines (front_source_*): the lexer keeps a record a block, so a
// segment's tokens' places are made from the records once it is lexed, a compress a block; a segment's resolution
// copies the places of the tokens it copies, and every other token of the tape (a macro's expansion's, a
// directive's, whatever else puts one there) has none, which is what makes the variant leave a unit it can't speak
// of exactly.

// A file's lines or name are not its text's own from here on (a #line, a pragma that makes it a system header's):
// nothing is said of its tokens.
static void front_report_inexact(TapeFront* F, const FrontFile* file)
{
    Tape* const tape = F->tape;
    if (file->inclusion < tape->inclusion_count)
    {
        tape->inclusions[file->inclusion].exact = 0;
    }
}

// A file is entered: its inclusion, whose parent is the file whose #include entered it (F->report_include_at, the
// directive's #). A file the command line named is the main file where it is the first, and inexact otherwise (a
// forced include, the predefines: clang's place for them is no file's).
static void front_report_enter(TapeFront* F, FrontFile* file, const FrontFileInfo* info, bool synthetic)
{
    Tape* const tape = F->tape;
    file->inclusion = BUSTER_TAPE_INCLUSION_NONE;
    if (front_reserve(F, &tape->inclusions, &tape->inclusion_capacity, tape->inclusion_count, (uint64_t)tape->inclusion_count + 1u, sizeof(TapeInclusion), 0))
    {
        const bool included = F->report_include_at != BUSTER_TAPE_PLACE_NONE && F->file_depth != 0;
        const uint32_t parent = included ? F->files[F->file_depth - 1u].inclusion : BUSTER_TAPE_INCLUSION_NONE;
        tape->inclusions[tape->inclusion_count] = (TapeInclusion){
            .text = info->text,
            .text_length = info->text_length,
            .path = info->path,
            .path_length = info->path_length,
            .parent = parent,
            .parent_place = included ? F->report_include_at : BUSTER_TAPE_PLACE_NONE,
            .system = info->system,
            .exact = (uint8_t)(!synthetic && (included ? parent != BUSTER_TAPE_INCLUSION_NONE : F->file_depth == 0)),
        };
        file->inclusion = tape->inclusion_count;
        tape->inclusion_count += 1;
    }
}

// The tape's tokens that have no place yet have none.
static void front_report_fill(TapeFront* F)
{
    Tape* const tape = F->tape;
    const uint32_t from = F->tape_placed;
    const uint32_t to = tape->count;
    if (from < to && tape->places != NULL)
    {
        // (Past `to` by less than a store: the arrays have the tape's room after what they hold.)
        const __m512i none = _mm512_set1_epi32(-1);
        for (uint32_t i = from; i < to; i += 16)
        {
            _mm512_storeu_si512(tape->places + i, none);
            _mm512_storeu_si512(tape->origins + i, none);
        }
        F->tape_placed = to;
    }
}

// A run of raw tokens was copied to the tape's end (its count not yet raised): their places with them, in the
// segment's inclusion. What came onto the tape before the run without a place has none.
static inline void front_report_run(TapeFront* F, uint32_t raw_first, uint32_t run)
{
    Tape* const tape = F->tape;
    const uint32_t at = tape->count;
    front_report_fill(F);
    const __m512i origin = _mm512_set1_epi32((int)F->report_inclusion);
    for (uint32_t i = 0; i < run; i += 16)
    {
        _mm512_storeu_si512(tape->places + at + i, _mm512_loadu_si512(F->raw_places + raw_first + i));
        _mm512_storeu_si512(tape->origins + at + i, origin);
    }
    F->tape_placed = at + run;
}

// The places of the raw segment's tokens that have none yet: the records a lexer call just added, which are of
// `file`'s text. (The last record placed before is done again, as front_source_lines does it: a literal may have
// taken its prefix's identifier back and stand in its place.) A record is a block of 64 bytes and the bits of the
// tokens that start in it: their places are the block's place and the bits' indices, compressed together.
static void front_report_places(TapeFront* F, const FrontFile* file)
{
    const FrontSink* const raw = &F->raw;
    F->report_inclusion = file->inclusion;
    if (front_reserve(F, &F->raw_places, &F->raw_places_capacity, raw->capacity < F->raw_places_capacity ? raw->capacity : F->raw_places_capacity, raw->capacity, 4, BUSTER_FRONT_SLACK))
    {
        const __m512i indices = _mm512_set_epi64(0x3f3e3d3c3b3a3938ll, 0x3736353433323130ll, 0x2f2e2d2c2b2a2928ll, 0x2726252423222120ll, 0x1f1e1d1c1b1a1918ll, 0x1716151413121110ll, 0x0f0e0d0c0b0a0908ll,
                                                 0x0706050403020100ll);
        uint32_t* const raw_places = F->raw_places;
        const FrontRecord* const records = raw->records;
        for (uint32_t r = F->raw_placed != 0 ? F->raw_placed - 1u : 0; r < raw->record_count; r += 1)
        {
            const FrontRecord* const record = records + r;
            const uint64_t starts = record->starts;
            __m512i offsets = _mm512_maskz_compress_epi8((__mmask64)starts, indices);
            const __m512i base = _mm512_set1_epi32((int)record->text);
            const uint32_t count = (uint32_t)_mm_popcnt_u64(starts);
            uint32_t* const out = raw_places + record->first;
            _mm512_storeu_si512(out, _mm512_add_epi32(base, _mm512_cvtepu8_epi32(_mm512_castsi512_si128(offsets))));
            for (uint32_t i = 16; i < count; i += 16)
            {
                offsets = _mm512_alignr_epi32(_mm512_setzero_si512(), offsets, 4);
                _mm512_storeu_si512(out + i, _mm512_add_epi32(base, _mm512_cvtepu8_epi32(_mm512_castsi512_si128(offsets))));
            }
        }
        F->raw_placed = raw->record_count;
    }
}
#endif

// #pragma pack's forms the generator lays out: push, pop, a packing of 1 (as the packed attribute lays a record out), 2,
// 4, 8 or 16 (a cap on its members' alignment, #4248), or none (0 too). Each change is a TAPE_PRAGMA_PACK token with the
// packing from there on; any other form leaves the unit (another packing is clang's warning, which ignores it).
static __attribute__((noinline, cold)) void front_pragma_pack(TapeFront* F, const FrontSink* sink)
{
    const uint32_t n = sink->count;
    const TapeIdents* const idents = &F->tape->idents;
    const char* const verb = n >= 3 && front_kind_is_name(sink->kinds[2]) ? tape_ident_text(idents, sink->data[2]) : "";
    const bool push = strcmp(verb, "push") == 0;
    const bool pop = strcmp(verb, "pop") == 0;
    // The packing the line names: after `(`, or after `push ,`; UINT32_MAX for none named.
    uint32_t value = UINT32_MAX;
    bool ok = n >= 3 && sink->kinds[1] == TAPE_LPAREN && sink->kinds[n - 1u] == TAPE_RPAREN;
    if (ok && n == 4 && BUSTER_TAPE_KIND_INT(sink->kinds[2]))
    {
        value = sink->data[2];
    }
    else if (ok && n == 6 && push && sink->kinds[3] == TAPE_COMMA && BUSTER_TAPE_KIND_INT(sink->kinds[4]))
    {
        value = sink->data[4];
    }
    else
    {
        ok = ok && (n == 3 || (n == 4 && (push || pop)));
    }
    ok = ok && (value == UINT32_MAX || (value <= 16u && (value & (value - 1u)) == 0)) && !(push && F->pack_depth >= sizeof(F->pack_stack)) && !(pop && F->pack_depth == 0);
    if (!ok)
    {
        front_bail(F, "a #pragma pack the generator doesn't lay out (a packing but 1, 2, 4, 8 or 16)");
    }
    else
    {
        if (push)
        {
            F->pack_stack[F->pack_depth] = (uint8_t)F->pack;
            F->pack_depth += 1;
        }
        if (pop)
        {
            F->pack_depth -= 1;
            F->pack = F->pack_stack[F->pack_depth];
        }
        else if (value != UINT32_MAX || n == 3)
        {
            F->pack = value != UINT32_MAX ? value : 0u;
        }
        const FrontTok tok = { .kind = TAPE_PRAGMA_PACK, .data = F->pack };
        front_emit(F, &tok);
    }
}

// #pragma clang section (#4252, main.c's checker code): its settings, each KIND = "NAME" (adjacent literals aren't
// joined: the line leaves). text's names the section of the code of the functions defined after it ("" none), a
// TAPE_PRAGMA_SECTION token with its string's index from 1 (0 for none), which the generator reads at file scope. The
// objects' kinds (data, bss, rodata, relro) leave unless cleared, and a malformed line (clang's error) leaves too.
static __attribute__((noinline, cold)) void front_pragma_section(TapeFront* F, const FrontSink* sink)
{
    const uint32_t n = sink->count;
    const TapeIdents* const idents = &F->tape->idents;
    bool ok = n > 2u;
    uint32_t text = UINT32_MAX;
    for (uint32_t i = 2; ok && i < n; i += 3u)
    {
        const char* const kind = front_kind_is_name(sink->kinds[i]) ? tape_ident_text(idents, sink->data[i]) : "";
        ok = i + 2u < n && sink->kinds[i + 1u] == TAPE_ASSIGN && sink->kinds[i + 2u] == TAPE_STRING;
        const TapeString* const string = ok ? F->tape->strings + sink->data[i + 2u] : NULL;
        ok = ok && string->prefix == 0 && (string->flags & BUSTER_TAPE_STRING_U8) == 0;
        if (ok && strcmp(kind, "text") == 0)
        {
            text = string->length == 0 ? 0u : sink->data[i + 2u] + 1u;
        }
        else if (ok)
        {
            ok = (strcmp(kind, "data") == 0 || strcmp(kind, "bss") == 0 || strcmp(kind, "rodata") == 0 || strcmp(kind, "relro") == 0) && string->length == 0;
        }
    }
    if (!ok)
    {
        front_bail(F, "a #pragma clang section the path doesn't take (but text's, and the objects' kinds cleared)");
    }
    else if (text != UINT32_MAX)
    {
        const FrontTok tok = { .kind = TAPE_PRAGMA_SECTION, .data = text };
        front_emit(F, &tok);
    }
}

// #pragma weak NAME and #pragma weak ALIAS = TARGET (#4248): a TAPE_PRAGMA_WEAK token with the name (the alias's),
// and for an alias a TAPE_PRAGMA_WEAK_ALIAS token after it with the target; the generator applies them
// (tape_cc_pragma_weak). Each name is an identifier no macro names (clang reads the line expanded): any other form
// leaves the unit.
static __attribute__((noinline, cold)) void front_pragma_weak(TapeFront* F, const FrontSink* sink)
{
    const uint32_t n = sink->count;
    const bool name = n >= 2 && sink->kinds[1] == TAPE_IDENT && front_macro_of(F, sink->data[1]) == 0;
    const bool alias = n == 4 && sink->kinds[2] == TAPE_ASSIGN && sink->kinds[3] == TAPE_IDENT && front_macro_of(F, sink->data[3]) == 0;
    if (!name || !(n == 2 || alias))
    {
        front_bail(F, "a #pragma weak the path doesn't read");
    }
    else
    {
        const FrontTok tok = { .kind = TAPE_PRAGMA_WEAK, .data = sink->data[1] };
        front_emit(F, &tok);
        if (alias)
        {
            const FrontTok target = { .kind = TAPE_PRAGMA_WEAK_ALIAS, .data = sink->data[3] };
            front_emit(F, &target);
        }
    }
}

// clang's other loop hints (#4248), as the full pipeline reads them (c_check_loop_input.c's check_input_loop_unroll):
// `#pragma unroll` and `#pragma GCC unroll` (one hint, unroll's), `#pragma unroll_and_jam`, each with a count after
// it, alone or in parentheses, or none (a state, enable); `#pragma nounroll` and `#pragma nounroll_and_jam` (disable).
// A count is an int's integer literal, 0 among them, and unroll's 0 and 1 are its disable. A nounroll with tokens
// after it, and a count in parentheses with tokens after them, are dropped as clang drops them: no hint, and clang's
// warning (-Wignored-pragmas, on by default), so that such a unit leaves but under -w. A count with a `)` after it and
// no `(` is the count's hint and that warning (#4248). The hints are
// a TAPE_PRAGMA_LOOP token, as #pragma clang loop's, which the generator joins with the loop's others and checks for
// a loop after them; any other form leaves.
static __attribute__((noinline, cold)) void front_pragma_unroll(TapeFront* F, const FrontSink* sink, uint32_t start, bool counted, bool jam, bool disable)
{
    const uint32_t n = sink->count;
    const uint32_t rest = n - start;
    const uint32_t shift = jam ? 9u : 6u;
    const bool parenthesized = counted && rest >= 3 && sink->kinds[start] == TAPE_LPAREN && BUSTER_TAPE_KIND_INT(sink->kinds[start + 1u]) && sink->kinds[start + 2u] == TAPE_RPAREN;
    const bool stray = counted && rest == 2 && BUSTER_TAPE_KIND_INT(sink->kinds[start]) && sink->kinds[start + 1u] == TAPE_RPAREN;
    const bool plain = counted && (rest == 1 || stray) && BUSTER_TAPE_KIND_INT(sink->kinds[start]);
    const bool dropped = (!counted && rest != 0) || (parenthesized && rest > 3);
    const bool warned = dropped || stray;
    const uint32_t value = plain ? sink->data[start] : parenthesized ? sink->data[start + 1u] : 0u;
    uint32_t bits = 0;
    if (rest == 0)
    {
        bits = (disable ? 5u : 1u) << shift;
    }
    else if ((plain || parenthesized) && !dropped)
    {
        bits = (!jam && value <= 1u ? 5u : 2u) << shift;
    }
    if ((bits == 0 && !dropped) || (warned && !F->request->quiet))
    {
        front_bail(F, "a loop hint pragma the path doesn't read, or one clang drops with a warning");
    }
    else if (bits != 0)
    {
        const FrontTok tok = { .kind = TAPE_PRAGMA_LOOP, .data = bits };
        front_emit(F, &tok);
    }
}

// #pragma GCC poison NAME... (#4248), read unexpanded as clang reads it: each name a plain identifier no macro has
// (poisoning a macro is clang's warning), kept for front_poison_scan, which leaves the unit where a file's text names
// one again: the pragma holds F->word_bound at 0, so that the lexers take their rare ways, which scan what they read,
// and the directives' fast paths that read names without the lexer step aside meanwhile. A keyword, a name
// past 16 and any other token leave.
static __attribute__((noinline, cold)) void front_pragma_poison(TapeFront* F, const FrontSink* sink)
{
    bool ok = sink->count > 2u;
    for (uint32_t i = 2; i < sink->count && ok; i += 1)
    {
        const uint32_t id = sink->data[i];
        ok = sink->kinds[i] == TAPE_IDENT && id != 0 && front_macro_of(F, id) == 0;
        bool known = false;
        for (uint32_t k = 0; k < F->poison_count && ok; k += 1)
        {
            known = known || F->poison[k] == id;
        }
        ok = ok && (known || F->poison_count < sizeof(F->poison) / sizeof(F->poison[0]));
        if (ok && !known)
        {
            F->poison[F->poison_count] = id;
            F->poison_count += 1;
        }
    }
    F->word_bound = ok ? 0u : F->word_bound;
    if (!ok)
    {
        front_bail(F, "a #pragma GCC poison the path doesn't take (a keyword, a macro's name, past 16 names, another token)");
    }
}

// #pragma GCC visibility push(VISIBILITY) and pop (#4248), read unexpanded as clang reads them: default, hidden,
// internal (hidden in the object, as clang writes it) or protected, each a TAPE_PRAGMA_VISIBILITY token whose data is
// the pushed BUSTER_TAPE_VISIBILITY_*, 0 for a pop (tape_cc_pragma_visibility). An unknown visibility and tokens after
// the pragma (clang's warnings, which drop it) and any other form leave.
static __attribute__((noinline, cold)) void front_pragma_visibility(TapeFront* F, const FrontSink* sink)
{
    const TapeIdents* const idents = &F->tape->idents;
    const uint32_t n = sink->count;
    const char* const action = n >= 3 && front_kind_is_name(sink->kinds[2]) ? tape_ident_text(idents, sink->data[2]) : "";
    const bool shaped = n == 6 && sink->kinds[3] == TAPE_LPAREN && front_kind_is_name(sink->kinds[4]) && sink->kinds[5] == TAPE_RPAREN;
    const char* const word = shaped ? tape_ident_text(idents, sink->data[4]) : "";
    const uint32_t hidden = (uint32_t)(strcmp(word, "hidden") == 0 || strcmp(word, "internal") == 0) * BUSTER_TAPE_VISIBILITY_HIDDEN;
    const uint32_t visibility = strcmp(word, "default") == 0 ? BUSTER_TAPE_VISIBILITY_DEFAULT : (strcmp(word, "protected") == 0 ? BUSTER_TAPE_VISIBILITY_PROTECTED : hidden);
    const bool push = strcmp(action, "push") == 0 && visibility != 0;
    const bool pop = strcmp(action, "pop") == 0 && n == 3;
    if (!(push || pop))
    {
        front_bail(F, "a #pragma GCC visibility the path doesn't take (an unknown visibility, tokens after it, another form)");
    }
    else
    {
        const FrontTok tok = { .kind = TAPE_PRAGMA_VISIBILITY, .data = push ? visibility : 0u };
        front_emit(F, &tok);
    }
}

// #pragma clang assume_nonnull begin and end (#4248): a region in which clang takes a simple pointer of a declaration
// at file scope (an object's, a parameter's, a function's result, a member's) as _Nonnull. The full pipeline keeps
// the region's history alone (c_check_pragma_input.c), and clang's only default warnings that read the nullability
// are -Wnonnull's, of a null pointer constant passed as a parameter or returned as a result: the generator leaves the
// unit at a function's type or a typedef inside a region (TapeCC.nonnull). The region is the main file's, where
// clang checks no completeness: a region opened in another file, nested, ended where none is open, open at an
// #include or at the file's end (clang's errors), or a form other than these two leaves. The tokens are a
// TAPE_PRAGMA_NONNULL, its data 1 for begin.
static __attribute__((noinline, cold)) void front_pragma_nonnull(TapeFront* F, const FrontSink* sink)
{
    const char* const word = sink->count == 3 && front_kind_is_name(sink->kinds[2]) ? tape_ident_text(&F->tape->idents, sink->data[2]) : "";
    const bool begin = strcmp(word, "begin") == 0;
    const bool end = strcmp(word, "end") == 0;
    if (!((begin && !F->nonnull_open && F->file_depth == 1u) || (end && F->nonnull_open)))
    {
        front_bail(F, "a #pragma clang assume_nonnull the path doesn't take (another form, nested, unmatched, or outside the main file)");
    }
    else
    {
        F->nonnull_open = begin;
        const FrontTok tok = { .kind = TAPE_PRAGMA_NONNULL, .data = begin ? 1u : 0u };
        front_emit(F, &tok);
    }
}

// The floating-point pragmas (#4248), as the full pipeline reads them (c_check_fp_input.c): `STDC FENV_ACCESS`,
// `STDC FP_CONTRACT` and `STDC CX_LIMITED_RANGE` with ON, OFF or DEFAULT; `clang fp` with any of contract(on|off|fast),
// exceptions(ignore|strict), reassociate(off) and reciprocal(off), each once; `float_control` with push, pop, or except
// (on or off) or precise (on), each of those two with `, push` after it. Each is a TAPE_PRAGMA_FP token whose data says
// what it sets (BUSTER_TAPE_FP_*); the generator checks its place and applies it (tape_cc_pragma_fp). The complex range
// and precise's own settings change nothing the path writes (its complex arithmetic keeps the full range, as the full
// pipeline's does); a contraction's (and precise's) token marks contraction possible (BUSTER_TAPE_FP_CONTRACT, #4451).
// STDC's operand is read unexpanded (clang's LexOnOffSwitch), and a word other than the three, or none, drops the pragma
// with a warning clang gives by default ("expected 'ON' or 'OFF' or 'DEFAULT'"): no token under -w, else the unit
// leaves. clang fp's and float_control's words are read expanded, so a name a macro has leaves, but for eval_method's
// (source, double or extended, #4248), where an object-like macro whose body is one name gives that name. So does every
// other form: maytrap exceptions, reassociation, reciprocals, precise off, tokens after STDC's word, an option twice,
// and what clang refuses. After an evaluation method, __FLT_EVAL_METHOD__ is a builtin whose use leaves
// (front_flt_eval_refuse): its expansion where the method changed is clang's error.

// The name a word of a pragma is once expanded: itself where no macro has it; an object-like macro's one name; 0 for
// anything else.
static __attribute__((noinline, cold)) uint32_t front_pragma_word(TapeFront* F, uint32_t id)
{
    uint32_t word = id;
    const uint32_t m = front_macro_use(F, id);
    if (m != 0)
    {
        const FrontMacro* const macro = F->macros + m;
        const bool plain = (macro->flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_BUILTIN | BUSTER_FRONT_MACRO_LAZY)) == 0 && macro->body_count == 1u &&
                           front_kind_is_name(F->body_kinds[macro->body]);
        word = plain && front_macro_of(F, F->body_data[macro->body]) == 0 ? F->body_data[macro->body] : 0u;
    }
    return word;
}

// __FLT_EVAL_METHOD__ after #pragma clang fp eval_method: a builtin whose use leaves, as its expansion in a scope with
// the pragma is clang's error (err_illegal_use_of_flt_eval_macro), and the full pipeline's. Wider than clang, which
// expands it again past the end of a block that held the pragma. One the unit defined or undefined itself leaves here;
// an earlier pragma's builtin stays.
static __attribute__((noinline, cold)) void front_flt_eval_refuse(TapeFront* F)
{
    const uint32_t id = tape_intern(&F->tape->idents, "__FLT_EVAL_METHOD__", 19u);
    const uint32_t m = id != 0 ? front_macro_of(F, id) : 0u;
    const FrontMacro* const macro = F->macros + m;
    const bool refused = m != 0 && macro->flags == BUSTER_FRONT_MACRO_BUILTIN && macro->body == FRONT_BUILTIN_UNSUPPORTED;
    // Made a macro already: by a use, or by the unit's #define or #undef.
    if (!refused && F->predef_flt_eval == UINT32_MAX &&
        (m == 0 || (macro->flags & ~BUSTER_FRONT_MACRO_SIMPLE) != 0 || macro->body_count != 1u || F->body_kinds[macro->body] != TAPE_INT))
    {
        front_bail(F, "an evaluation method's #pragma after the unit defined or undefined __FLT_EVAL_METHOD__");
    }
    F->predef_flt_eval = UINT32_MAX;
    if (!refused && !F->bailed && (id == 0 || !front_builtin_add(F, "__FLT_EVAL_METHOD__", FRONT_BUILTIN_UNSUPPORTED)))
    {
        front_bail(F, "__FLT_EVAL_METHOD__'s builtin");
    }
}

static __attribute__((noinline, cold)) void front_pragma_fp(TapeFront* F, const FrontSink* sink, const char* first, const char* second)
{
    const TapeIdents* const idents = &F->tape->idents;
    const uint32_t n = sink->count;
    uint32_t data = 0;
    bool ok = true;
    bool dropped = false;
    if (strcmp(first, "STDC") == 0)
    {
        const char* const word = n == 3 && front_kind_is_name(sink->kinds[2]) ? tape_ident_text(idents, sink->data[2]) : "";
        const bool on = strcmp(word, "ON") == 0;
        const bool off = strcmp(word, "OFF") == 0 || strcmp(word, "DEFAULT") == 0;
        ok = n <= 3;
        dropped = !on && !off;
        data = strcmp(second, "FENV_ACCESS") == 0 ? BUSTER_TAPE_FP_SET_ENV | (on ? BUSTER_TAPE_FP_ENV : 0u) : 0u;
        data |= strcmp(second, "FP_CONTRACT") == 0 ? BUSTER_TAPE_FP_CONTRACT : 0u;
    }
    else if (strcmp(first, "clang") == 0)
    {
        // OPTION ( VALUE ) after `clang fp`, each option once.
        uint32_t seen = 0;
        ok = n >= 6 && (n - 2u) % 4u == 0;
        for (uint32_t i = 2; ok && i < n; i += 4)
        {
            const bool shaped = front_kind_is_name(sink->kinds[i]) && sink->kinds[i + 1u] == TAPE_LPAREN && front_kind_is_name(sink->kinds[i + 2u]) &&
                                sink->kinds[i + 3u] == TAPE_RPAREN && front_macro_of(F, sink->data[i]) == 0;
            const char* const option = shaped ? tape_ident_text(idents, sink->data[i]) : "";
            const bool evaluation = strcmp(option, "eval_method") == 0;
            // (An evaluation method's word may be a macro's; any other option's leaves.)
            const uint32_t word = !shaped ? 0u : (evaluation ? front_pragma_word(F, sink->data[i + 2u]) : (front_macro_of(F, sink->data[i + 2u]) == 0 ? sink->data[i + 2u] : 0u));
            const char* const value = word != 0 ? tape_ident_text(idents, word) : "";
            const bool contract = strcmp(option, "contract") == 0;
            const bool exceptions = strcmp(option, "exceptions") == 0;
            const bool relaxation = strcmp(option, "reassociate") == 0 || strcmp(option, "reciprocal") == 0;
            const uint32_t bit = contract ? 1u : (exceptions ? 2u : (evaluation ? 16u : (strcmp(option, "reassociate") == 0 ? 4u : 8u)));
            const bool strict = strcmp(value, "strict") == 0;
            const bool wide = strcmp(value, "double") == 0;
            const bool extended = strcmp(value, "extended") == 0;
            ok = (contract && (strcmp(value, "on") == 0 || strcmp(value, "off") == 0 || strcmp(value, "fast") == 0)) ||
                 (exceptions && (strict || strcmp(value, "ignore") == 0)) || (relaxation && strcmp(value, "off") == 0) ||
                 (evaluation && (wide || extended || strcmp(value, "source") == 0));
            ok = ok && (seen & bit) == 0;
            seen |= bit;
            data |= exceptions ? BUSTER_TAPE_FP_SET_STRICT | (strict ? BUSTER_TAPE_FP_STRICT : 0u) : 0u;
            data |= contract ? BUSTER_TAPE_FP_CONTRACT : 0u;
            data |= evaluation ? BUSTER_TAPE_FP_SET_EVAL | (wide ? BUSTER_TAPE_FP_EVAL_DOUBLE : 0u) | (extended ? BUSTER_TAPE_FP_EVAL_EXTENDED : 0u) : 0u;
        }
    }
    else
    {
        // float_control ( WORD [, WORD [, WORD]] ).
        const bool shaped = (n == 4 || n == 6 || n == 8) && sink->kinds[1] == TAPE_LPAREN && sink->kinds[n - 1u] == TAPE_RPAREN;
        const char* words[3] = { "", "", "" };
        for (uint32_t i = 0; shaped && 2u + 2u * i < n - 1u; i += 1)
        {
            const uint32_t at = 2u + 2u * i;
            const bool named = front_kind_is_name(sink->kinds[at]) && front_macro_of(F, sink->data[at]) == 0 && (i == 0 || sink->kinds[at - 1u] == TAPE_COMMA);
            words[i] = named ? tape_ident_text(idents, sink->data[at]) : "?";
        }
        const bool push = strcmp(words[0], "push") == 0;
        const bool pop = strcmp(words[0], "pop") == 0;
        const bool except = strcmp(words[0], "except") == 0;
        const bool precise = strcmp(words[0], "precise") == 0;
        const bool on = n == 4 || strcmp(words[1], "on") == 0 || (n == 6 && strcmp(words[1], "push") == 0);
        const bool off = strcmp(words[1], "off") == 0;
        const bool pushing = (n == 6 && strcmp(words[1], "push") == 0) || (n == 8 && strcmp(words[2], "push") == 0);
        ok = shaped && (((push || pop) && n == 4) || ((except || (precise && !off)) && (on || off) && (n != 8 || pushing)));
        data = (except ? BUSTER_TAPE_FP_SET_STRICT | (on ? BUSTER_TAPE_FP_STRICT : 0u) : 0u) | (push || pushing ? BUSTER_TAPE_FP_PUSH : 0u) | (pop ? BUSTER_TAPE_FP_POP : 0u) |
               (precise ? BUSTER_TAPE_FP_CONTRACT : 0u);
    }
    if (!ok)
    {
        front_bail(F, "a floating-point #pragma the path doesn't take (maytrap, reassociation, reciprocals, precise off, a macro's name, an option twice, or an error)");
    }
    else if (dropped && !F->request->quiet)
    {
        front_bail(F, "a STDC #pragma without ON, OFF or DEFAULT, which clang drops with a warning");
    }
    else if (!dropped)
    {
        if ((data & BUSTER_TAPE_FP_SET_EVAL) != 0)
        {
            front_flt_eval_refuse(F);
        }
        const FrontTok tok = { .kind = TAPE_PRAGMA_FP, .data = data };
        front_emit(F, &tok);
    }
}

// Whether a pragma is one clang and the full pipeline pass over in silence (#4248): a name no pragma handler of the
// preprocessor's (pp_pragma_kind) or the checker's (check_input_pragma_disposition) knows, without a namespace or in GCC's
// or clang's. -Wunknown-pragmas, which would speak of it, is off without a -W option, and a unit with one doesn't reach
// this path. STDC's unknown ones are clang's warning on by default, and the names clang reads that the full pipeline
// doesn't (unused, clang __debug, module, max_tokens_*) stay out: both leave.
static __attribute__((noinline, cold)) bool front_pragma_unknown(const char* first, const char* second, bool vendor)
{
    static const char* const plain[] = { "once", "mark", "region", "endregion", "push_macro", "pop_macro", "message", "omp", "pack", "weak", "redefine_extname",
                                         "ms_struct", "float_control", "unroll", "nounroll", "unroll_and_jam", "nounroll_and_jam", "acc", "align", "options",
                                         "comment", "unused", "fenv_access", "STDC" };
    static const char* const named[] = { "poison", "system_header", "dependency", "diagnostic", "warning", "error", "assume_nonnull", "arc_cf_code_audited",
                                         "unsafe_buffer_usage", "fp", "deprecated", "final", "restrict_expansion", "unroll", "visibility", "loop", "section",
                                         "optimize", "attribute", "__debug", "module", "max_tokens_here", "max_tokens_total", "riscv" };
    const char* const name = vendor ? second : first;
    const char* const* const list = vendor ? named : plain;
    const uint32_t count = vendor ? (uint32_t)(sizeof(named) / sizeof(named[0])) : (uint32_t)(sizeof(plain) / sizeof(plain[0]));
    bool known = false;
    for (uint32_t i = 0; i < count; i += 1)
    {
        known = known || strcmp(name, list[i]) == 0;
    }
    return !known;
}

// A #pragma's tokens (the line's after `pragma`, or _Pragma's string lexed): what changes no token and no meaning is
// taken, everything else leaves the unit.
static void front_pragma(TapeFront* F, const FrontSink* sink)
{
    FrontFile* const file = F->files + (F->file_depth - 1u);
    const TapeIdents* const idents = &F->tape->idents;
    const uint32_t n = sink->count;
    const char* const first = n >= 1 && front_kind_is_name(sink->kinds[0]) ? tape_ident_text(idents, sink->data[0]) : "";
    const char* const second = n >= 2 && front_kind_is_name(sink->kinds[1]) ? tape_ident_text(idents, sink->data[1]) : "";
    const bool compiler = strcmp(first, "GCC") == 0 || strcmp(first, "clang") == 0;
    const bool push = strcmp(first, "push_macro") == 0;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    if (__builtin_expect(F->hrec_active, 0))
    {
        const bool safe_once = strcmp(first, "once") == 0 && n == 1 && file->info != F->files[0].info;
        const bool safe_sys = compiler && strcmp(second, "system_header") == 0 && n == 2;
        const bool safe_diag = compiler && strcmp(second, "diagnostic") == 0;
        if (!safe_once && !safe_sys && !safe_diag)
        {
            front_hrec_taint(F, "pragma");
        }
    }
#endif
    if (strcmp(first, "once") == 0 && n == 1 && file->info == F->files[0].info)
    {
        // In the main file, the bottom of the stack: -Wpragma-once-outside-header (#4333). The full pipeline marks no
        // main file as read once, so a quiet unit marks nothing either.
        if (!F->request->quiet)
        {
            front_bail(F, "#pragma once in the main file (-Wpragma-once-outside-header)");
        }
    }
    else if (strcmp(first, "once") == 0 && n == 1)
    {
        if (F->infos[file->info].once == 0 && front_reserve(F, &F->once_infos, &F->once_capacity, F->once_count, (uint64_t)F->once_count + 1u, sizeof(uint32_t), 0))
        {
            F->once_infos[F->once_count] = file->info;
            F->once_count += 1;
        }
        F->infos[file->info].once = 1;
        F->any_once = true;
    }
    else if (compiler && strcmp(second, "system_header") == 0 && n == 2 && file->info == F->files[0].info)
    {
        // In the main file clang ignores it and says so (-Wpragma-system-header-outside-header, #4691): the main file
        // stays a user file.
        if (!F->request->quiet)
        {
            front_bail(F, "#pragma system_header in the main file (-Wpragma-system-header-outside-header)");
        }
    }
    else if (compiler && strcmp(second, "system_header") == 0 && n == 2)
    {
        file->system = 1;
        F->infos[file->info].system = 1;
        front_sys_note(F);
#if BUSTER_TAPE_REPORT
        // (Its tokens before the pragma were no system header's: the reporting variant says nothing of either part.)
        front_report_inexact(F, file);
#endif
    }
    else if (compiler && strcmp(second, "diagnostic") == 0)
    {
#if BUSTER_TAPE_REPORT
        F->tape->report_mapped = true;
#endif
        // Warnings are not this path's: a well-formed one changes nothing here; any other is clang's diagnostic.
        const char* const third = n >= 3 && front_kind_is_name(sink->kinds[2]) ? tape_ident_text(idents, sink->data[2]) : "";
        // (One that makes a warning an error would make this path, which gives no warnings, take what clang refuses;
        // one that turns a warning on, the many clang has off, would let the path miss what it then says, #3820.)
        const bool level = strcmp(third, "ignored") == 0;
        if (n == 3 && strcmp(third, "push") == 0)
        {
            F->diagnostic_depth += 1;
        }
        else if (n == 3 && strcmp(third, "pop") == 0 && F->diagnostic_depth != 0)
        {
            F->diagnostic_depth -= 1;
        }
        else if (n == 4 && level && sink->kinds[3] == TAPE_STRING && F->tape->strings[sink->data[3]].length > 2 &&
                 memcmp(F->tape->string_bytes + F->tape->strings[sink->data[3]].offset, "-W", 2) == 0)
        {
            // An unknown group is -Wunknown-warning-option's (#4333): the full pipeline's catalog answers (__has_warning's
            // query), as pp_pragma_diagnostic reads it, -Weverything known beside it. Without the query, none is known.
            const TapeString group = F->tape->strings[sink->data[3]];
            const uint8_t* const name = F->tape->string_bytes + group.offset;
            const bool everything = group.length == 12u && memcmp(name, "-Weverything", 12) == 0;
            if (!F->request->quiet && !everything &&
                (F->request->feature_query == NULL || F->request->feature_query(F->request->feature_context, C_TAPE_QUERY_HAS_WARNING, name, group.length) == 0))
            {
                front_bail(F, "a #pragma clang diagnostic of a warning group the full pipeline doesn't know (-Wunknown-warning-option)");
            }
        }
        else
        {
            front_bail(F, "a #pragma the front doesn't take");
        }
    }
    else if (strcmp(first, "clang") == 0 && strcmp(second, "loop") == 0 && n > 2)
    {
        // Loop hints change no meaning, but clang checks them (#3820): NAME(ARGUMENT) each, a state word its category
        // takes or a positive integer literal for a count (a name there is a constant the full pipeline doesn't read),
        // no category's state or count twice, no incompatible pair; and a loop follows, which the generator checks of
        // the TAPE_PRAGMA_LOOP token carrying the hints (one pragma's joined with the next's). vectorize_width's count
        // may have `, fixed` or `, scalable` after it, or be one of those words alone, a count without its number;
        // licm takes disable (#4248), as the full pipeline's table (c_check_loop_input.c) has them.
        static const char* const hints[] = { "vectorize", "interleave", "unroll", "unroll_count", "vectorize_width", "interleave_count", "distribute", "vectorize_predicate",
                                             "unroll_and_jam", "unroll_and_jam_count", "pipeline", "pipeline_initiation_interval", "licm" };
        static const uint8_t categories[] = { 0, 1, 2, 2, 0, 1, 4, 5, 3, 3, 6, 6, 7 };
        static const uint8_t counted[] = { 0, 0, 0, 1, 1, 1, 0, 0, 0, 1, 0, 1, 0 };
        // The state words each state hint takes: enable 1, disable 2, assume_safety 4, full 8.
        static const uint8_t words[] = { 7, 7, 11, 0, 0, 0, 3, 7, 11, 0, 2, 0, 2 };
        bool ok = true;
        bool refused = false;
        uint32_t mask = 0;
        uint32_t i = 2;
        while (ok && i < n)
        {
            const char* const hint = front_kind_is_name(sink->kinds[i]) ? tape_ident_text(idents, sink->data[i]) : "";
            uint32_t found = UINT32_MAX;
            for (uint32_t h = 0; h < sizeof(hints) / sizeof(hints[0]); h += 1)
            {
                found = strcmp(hint, hints[h]) == 0 ? h : found;
            }
            const bool width = found == 4u;
            const bool opened = found != UINT32_MAX && i + 3u < n && sink->kinds[i + 1u] == TAPE_LPAREN;
            const bool named = opened && front_kind_is_name(sink->kinds[i + 2u]);
            // vectorize_width's `fixed` or `scalable`, alone or after the count: a name no macro has.
            const uint32_t at = i + 2u + (uint32_t)(opened && BUSTER_TAPE_KIND_INT(sink->kinds[i + 2u]) && sink->kinds[i + 3u] == TAPE_COMMA) * 2u;
            const char* const kind_word = width && at + 1u < n && front_kind_is_name(sink->kinds[at]) && front_macro_of(F, sink->data[at]) == 0 ? tape_ident_text(idents, sink->data[at]) : "";
            const bool scalable = strcmp(kind_word, "fixed") == 0 || strcmp(kind_word, "scalable") == 0;
            const bool paired = scalable && at != i + 2u && sink->kinds[at + 1u] == TAPE_RPAREN;
            const uint32_t length = paired ? 6u : 4u;
            ok = opened && (paired || ((named || BUSTER_TAPE_KIND_INT(sink->kinds[i + 2u])) && sink->kinds[i + 3u] == TAPE_RPAREN));
            if (ok)
            {
                uint32_t word = 0;
                if (named)
                {
                    const char* const argument = tape_ident_text(idents, sink->data[i + 2u]);
                    word = strcmp(argument, "enable") == 0 ? 1u : (strcmp(argument, "disable") == 0 ? 2u : (strcmp(argument, "assume_safety") == 0 ? 4u : (strcmp(argument, "full") == 0 ? 8u : 0u)));
                }
                const uint32_t c = categories[found];
                const bool count = counted[found] != 0;
                ok = count ? (BUSTER_TAPE_KIND_INT(sink->kinds[i + 2u]) && sink->data[i + 2u] != 0) || (named && scalable) : (word & words[found]) != 0;
                const uint32_t bits = count ? 2u << (3u * c) : ((1u | (word == 2u ? 4u : 0u)) << (3u * c));
                mask = tape_loop_hints_combine(mask, bits, &refused);
            }
            i += length;
        }
        if (!ok || refused)
        {
            front_bail(F, "a #pragma clang loop the full pipeline refuses (an argument, a hint twice, two that don't combine)");
        }
        else
        {
            const FrontTok tok = { .kind = TAPE_PRAGMA_LOOP, .data = mask };
            front_emit(F, &tok);
        }
    }
    else if (strcmp(first, "clang") == 0 && strcmp(second, "optimize") == 0 && n == 3 && front_kind_is_name(sink->kinds[2]) &&
             (strcmp(tape_ident_text(idents, sink->data[2]), "on") == 0 || strcmp(tape_ident_text(idents, sink->data[2]), "off") == 0))
    {
        // Optimization is not this path's.
    }
    else if ((!BUSTER_TAPE_WALL || (F->request->wall_families & BUSTER_C_TAPE_WALL_UNKNOWN_PRAGMAS) == 0) && strcmp(first, "fenv_access") == 0 && n == 4 && sink->kinds[1] == TAPE_LPAREN && front_kind_is_name(sink->kinds[2]) && sink->kinds[3] == TAPE_RPAREN &&
             (strcmp(tape_ident_text(idents, sink->data[2]), "on") == 0 || strcmp(tape_ident_text(idents, sink->data[2]), "off") == 0))
    {
        // The floating-point environment's access (#3820): clang takes it quietly and makes the same code here. (Its
        // Linux mode registers no handler of the unqualified name, which -Wall's -Wunknown-pragmas speaks of: the -Wall
        // variant leaves where the command turns it on, #4250.)
    }
    else if ((push || strcmp(first, "pop_macro") == 0) && n == 4 && sink->kinds[1] == TAPE_LPAREN && sink->kinds[2] == TAPE_STRING && sink->kinds[3] == TAPE_RPAREN)
    {
        const TapeString string = F->tape->strings[sink->data[2]];
        const bool prefixed = string.prefix != 0 || (string.flags & BUSTER_TAPE_STRING_U8) != 0;
        const uint32_t id = prefixed ? 0u : front_intern(F, (const char*)(F->tape->string_bytes + string.offset), string.length);
        if (prefixed)
        {
            // A prefixed string is clang's error (#4332).
            front_bail(F, "a push_macro or pop_macro of a prefixed string");
        }
        else if (id == 0)
        {
            front_bail(F, "the identifier table is full");
        }
        else if (push)
        {
            front_macro_push(F, id);
        }
        else if (F->pragma_operator)
        {
            // The tokens after the _Pragma are lexed already, with the definitions they were read under.
            front_bail(F, "a _Pragma that changes a macro's definition");
        }
        else
        {
            front_macro_pop(F, id);
        }
    }
    else if ((strcmp(first, "STDC") == 0 && (strcmp(second, "FENV_ACCESS") == 0 || strcmp(second, "FP_CONTRACT") == 0 || strcmp(second, "CX_LIMITED_RANGE") == 0)) ||
             (strcmp(first, "clang") == 0 && strcmp(second, "fp") == 0) || strcmp(first, "float_control") == 0)
    {
        front_pragma_fp(F, sink, first, second);
    }
    else if (strcmp(first, "clang") == 0 && strcmp(second, "assume_nonnull") == 0)
    {
        front_pragma_nonnull(F, sink);
    }
    else if (strcmp(first, "clang") == 0 && strcmp(second, "section") == 0)
    {
        front_pragma_section(F, sink);
    }
    else if (strcmp(first, "GCC") == 0 && strcmp(second, "visibility") == 0)
    {
        front_pragma_visibility(F, sink);
    }
    else if (strcmp(first, "GCC") == 0 && strcmp(second, "poison") == 0 && F->pragma_operator)
    {
        // The tokens after the _Pragma are lexed already, unscanned for the names it poisons (#4692).
        front_bail(F, "a _Pragma that poisons a name");
    }
    else if (strcmp(first, "GCC") == 0 && strcmp(second, "poison") == 0)
    {
        front_pragma_poison(F, sink);
    }
    else if (strcmp(first, "pack") == 0)
    {
        front_pragma_pack(F, sink);
    }
    else if (strcmp(first, "weak") == 0)
    {
        front_pragma_weak(F, sink);
    }
    else if (strcmp(first, "unroll") == 0 || strcmp(first, "nounroll") == 0 || strcmp(first, "unroll_and_jam") == 0 || strcmp(first, "nounroll_and_jam") == 0)
    {
        const bool jam = strcmp(first, "unroll_and_jam") == 0 || strcmp(first, "nounroll_and_jam") == 0;
        const bool disable = first[0] == 'n';
        front_pragma_unroll(F, sink, 1, !disable, jam, disable);
    }
    else if (strcmp(first, "GCC") == 0 && strcmp(second, "unroll") == 0)
    {
        front_pragma_unroll(F, sink, 2, true, false, false);
    }
    else if (!F->any_pragma && !front_pragma_unknown(first, second, compiler))
    {
        // (A test's knob passes over every other pragma.)
        front_bail(F, "a #pragma the front doesn't take");
    }
    else if (BUSTER_TAPE_WALL && !F->any_pragma && (F->request->wall_families & BUSTER_C_TAPE_WALL_UNKNOWN_PRAGMAS) != 0)
    {
        // -Wall's -Wunknown-pragmas speaks of a pragma no handler knows (#4250): the -Wall variant leaves.
        front_bail(F, "a #pragma no handler knows, which -Wunknown-pragmas speaks of");
    }
}

// _Pragma's string: lexed where a copy of it lies, then as #pragma's line.
static void front_pragma_text(TapeFront* F, const uint8_t* bytes, uint32_t length)
{
    uint8_t* const at = front_scratch(F, length);
    if (at != NULL)
    {
        memcpy(at, bytes, length);
        FrontCursor cursor = { .cur = at, .end = at + length, .start = at, .comment_end = NULL };
        if (front_paste_sink(F) && front_lex_line(F, &F->paste, &cursor) == FRONT_STOP_LINE && cursor.cur == cursor.end)
        {
            F->pragma_operator = true;
            front_pragma(F, &F->paste);
            F->pragma_operator = false;
        }
        else
        {
            front_bail(F, "a _Pragma the front doesn't take");
        }
    }
}

// The directive at the top file's cursor. `inside`: an expansion is waiting for tokens (the directive lies between a
// macro's arguments), where only conditionals are taken.
#if BUSTER_TAPE_DWARF
static void front_source_renamed(TapeFront* F, FrontFile* file, uint32_t name);
#endif

static void front_directive(TapeFront* F, bool inside)
{
#if BUSTER_TAPE_WALL
    // A directive between a macro's arguments, which -Wpedantic's -Wembedded-directive speaks of (#4648): the -Wall
    // variant leaves (wider: clang is quiet on one a skipped group holds), but in a system header's text.
    if (inside && (F->request->wall_families & BUSTER_C_TAPE_WALL_PEDANTIC) != 0 && F->files[F->file_depth - 1u].system == 0)
    {
        front_bail(F, "a directive between a macro's arguments, which -Wembedded-directive speaks of");
    }
#endif
    FrontFile* const file = F->files + (F->file_depth - 1u);
    FrontCursor* const cursor = &file->cursor;
    const uint8_t* const at = cursor->cur;
    const uint8_t* after = at;
    const FrontDirective directive = front_directive_name(at, &after);
    const uint32_t clock = front_clock(directive == FRONT_DIRECTIVE_DEFINE ? BUSTER_FRONT_CLOCK_DEFINE : directive == FRONT_DIRECTIVE_INCLUDE || directive == FRONT_DIRECTIVE_INCLUDE_NEXT ? BUSTER_FRONT_CLOCK_INCLUDE : BUSTER_FRONT_CLOCK_DIRECTIVE);
    cursor->cur = after;
    // An include guard: #ifndef as the file's first directive, nothing before it and nothing after its #endif.
    const uint8_t prev_guard_state = file->guard_state;
    if (directive != FRONT_DIRECTIVE_NULL)
    {
        if (file->guard_state == BUSTER_FRONT_GUARD_CLOSED || (file->guard_state == BUSTER_FRONT_GUARD_START && directive != FRONT_DIRECTIVE_IFNDEF))
        {
            file->guard_state = BUSTER_FRONT_GUARD_NONE;
        }
    }
    switch (directive)
    {
        case FRONT_DIRECTIVE_NULL:
        {
            break;
        }
        case FRONT_DIRECTIVE_IFDEF:
        case FRONT_DIRECTIVE_IFNDEF:
        {
            const bool guard_start = directive == FRONT_DIRECTIVE_IFNDEF && file->guard_state == BUSTER_FRONT_GUARD_START;
            uint32_t id = 0;
            bool defined = false;
            bool got = F->poison_count == 0 && front_line_name_query(F, cursor, guard_start, true, &id, &defined);
            if (!got && front_lex_line(F, &F->line, cursor) == FRONT_STOP_LINE && F->line.count == 1 && front_kind_is_name(F->line.kinds[0]))
            {
                id = F->line.data[0];
                defined = id != 0 && front_macro_of(F, id) != 0;
                got = id != 0;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
                if (__builtin_expect(got && F->hrec_active, 0))
                {
                    front_hrec_read_exist_id(F, id, defined);
                }
#endif
            }
            if (!got)
            {
                front_bail(F, "an #ifdef the front doesn't take");
            }
            else
            {
                if (guard_start)
                {
                    file->guard_state = BUSTER_FRONT_GUARD_OPEN;
                    file->guard_candidate = id;
                    file->guard_depth = F->conditional_count + 1u;
                }
                if (defined == (directive == FRONT_DIRECTIVE_IFDEF))
                {
                    front_conditional_push(F, 0);
                }
                else
                {
                    front_skip(F, file, false, false);
                }
            }
            break;
        }
        case FRONT_DIRECTIVE_IF:
        {
            if (front_condition(F, cursor, (uint32_t)(at - F->text)))
            {
                front_conditional_push(F, 0);
            }
            else if (!F->bailed)
            {
                front_skip(F, file, false, false);
            }
            break;
        }
        case FRONT_DIRECTIVE_ELIF:
        case FRONT_DIRECTIVE_ELSE:
        {
            // The group that was read ends: the rest of its conditional isn't.
            if (F->conditional_count <= file->conditional_base || F->conditionals[F->conditional_count - 1u].else_seen != 0)
            {
                front_bail(F, "an #else without its conditional");
            }
            else
            {
                if (file->guard_state == BUSTER_FRONT_GUARD_OPEN && F->conditional_count == file->guard_depth)
                {
                    file->guard_state = BUSTER_FRONT_GUARD_NONE;
                }
                if (directive == FRONT_DIRECTIVE_ELSE)
                {
                    (void)front_line_empty(F, cursor);
                }
                else
                {
                    // Its condition is not evaluated, but its line is the directive's: a comment may open on it.
                    (void)front_lex_line(F, &F->line, cursor);
                }
                F->conditional_count -= 1;
                if (!F->bailed)
                {
                    front_skip(F, file, true, directive == FRONT_DIRECTIVE_ELSE);
                }
            }
            break;
        }
        case FRONT_DIRECTIVE_ENDIF:
        {
            if (F->conditional_count <= file->conditional_base)
            {
                front_bail(F, "an #endif without its conditional");
            }
            else if (front_line_empty(F, cursor))
            {
                F->conditional_count -= 1;
                front_guard_closed(F, file);
            }
            break;
        }
        case FRONT_DIRECTIVE_DEFINE:
        {
            // A run of #define lines, each next one found here (front_define_next) rather than by the segment's loop,
            // the directive's name and its dispatch between every two: a system header's thousands of constants, of
            // which those three were a quarter of each line's instructions (#3743). (The guard's state needs nothing
            // past the run's first: it left it open or none.)
            bool next = true;
            while (next)
            {
                if (inside)
                {
                    front_bail(F, "a #define between a macro's arguments");
                }
                else if (F->poison_count == 0 && (front_define_lazy_batch(F, cursor) || front_define_lazy(F, cursor)))
                {
                }
                else if ((F->poison_count == 0 && front_define_simple(F, cursor)) || (front_lex_line(F, &F->line, cursor) == FRONT_STOP_LINE && front_line_tokens(F, &F->line)))
                {
                    front_define(F);
                }
                next = !F->bailed && front_define_next(cursor);
            }
            break;
        }
        case FRONT_DIRECTIVE_UNDEF:
        {
            uint32_t name = 0;
            bool defined = false;
            // (`defined` is no macro's name: clang's error, #4332.) A header's record interns the name, so that an
            // #undef of no macro is a dependency of it (front_undefine, #4686).
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
            const bool intern = F->hrec_active;
#else
            const bool intern = false;
#endif
            if (!inside && F->poison_count == 0 && front_line_name_query(F, cursor, intern, false, &name, &defined))
            {
                if (__builtin_expect(name == F->id_defined, 0))
                {
                    front_bail(F, "an #undef the front doesn't take");
                }
                else if (name != 0 && front_language_macro(F, name))
                {
                    front_bail(F, "a macro the language defines, undefined (-Wbuiltin-macro-redefined)");
                }
                else if (name != 0)
                {
                    front_undefine(F, name);
                }
            }
            else if (inside || front_lex_line(F, &F->line, cursor) != FRONT_STOP_LINE || F->line.count != 1 || !front_kind_is_name(F->line.kinds[0]) ||
                     F->line.data[0] == F->id_defined)
            {
                front_bail(F, "an #undef the front doesn't take");
            }
            else if (front_language_macro(F, F->line.data[0]))
            {
                front_bail(F, "a macro the language defines, undefined (-Wbuiltin-macro-redefined)");
            }
            else
            {
                front_undefine(F, F->line.data[0]);
            }
            break;
        }
        case FRONT_DIRECTIVE_INCLUDE:
        case FRONT_DIRECTIVE_INCLUDE_NEXT:
        {
            if (inside)
            {
                front_bail(F, "an #include between a macro's arguments");
            }
            else
            {
                front_include(F, file, at, directive == FRONT_DIRECTIVE_INCLUDE_NEXT, prev_guard_state);
            }
            break;
        }
        case FRONT_DIRECTIVE_PRAGMA:
        {
            if (inside)
            {
                front_bail(F, "a #pragma between a macro's arguments");
            }
            else if (front_lex_line(F, &F->line, cursor) == FRONT_STOP_LINE)
            {
                front_pragma(F, &F->line);
            }
            break;
        }
        case FRONT_DIRECTIVE_LINE:
        {
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
            if (__builtin_expect(F->hrec_active, 0))
            {
                front_hrec_taint(F, "#line");
            }
#endif
            // #line NUMBER ["NAME"], after expansion: the next line's number, and the file's name from here on.
            FrontLineRun run;
            if (!inside && front_lex_line(F, &F->line, cursor) == FRONT_STOP_LINE && front_line_tokens(F, &F->line) && front_line_expand(F, (uint32_t)(at - F->text), &run))
            {
                const FrontTok* const toks = F->obuf + run.start;
                const bool named = run.count == 2 && toks[1].kind == TAPE_STRING && F->text[toks[1].spell] == '"';
                // The name is a string no escape may change (clang refuses a numeric one; none is simpler).
                const bool plain_name = !named || memchr(F->text + toks[1].spell, '\\', front_spelling_length(F, toks[1].spell)) == NULL;
                if ((run.count == 1 || named) && plain_name && toks[0].kind == TAPE_INT && toks[0].data != 0 && front_is_digit(F->text[toks[0].spell]) && F->text[toks[0].spell] != '0')
                {
                    // The line after the one the directive's # is on has the number, spliced or not.
                    const uint8_t* const line_end = (const uint8_t*)memchr(at, '\n', (size_t)(cursor->end - at));
                    file->line_anchor = line_end != NULL ? line_end + 1 : cursor->end;
                    file->line_number = toks[0].data;
                    file->line_fixed = 1;
                    if (named)
                    {
                        file->presumed = toks[1].data + 1u;
                    }
#if BUSTER_TAPE_DWARF
                    front_source_renamed(F, file, named ? toks[1].data : UINT32_MAX);
#endif
#if BUSTER_TAPE_REPORT
                    front_report_inexact(F, file);
#endif
                }
                else
                {
                    front_bail(F, "a #line the front doesn't take");
                }
                front_line_expand_end(F, &run);
            }
            else
            {
                front_bail(F, "a #line the front doesn't take");
            }
            break;
        }
        default:
        {
            front_bail(F, "a directive the front doesn't take");
            break;
        }
    }
    (void)front_clock(clock);
}

// ---------------------------------------------------------------------------------------------------------------------
// Files: reading, the include search, guards.

static uint32_t front_name_add(TapeFront* F, const uint8_t* bytes, uint32_t length)
{
    uint32_t offset = 0;
    if (front_reserve(F, &F->names, &F->names_capacity, F->names_used, (uint64_t)F->names_used + length + 1u, 1, 0))
    {
        offset = F->names_used;
        memcpy(F->names + offset, bytes, length);
        F->names[offset + length] = 0;
        F->names_used += length + 1u;
    }
    return offset;
}

static uint32_t front_path_hash(const uint8_t* path, uint32_t length)
{
    uint64_t hash = _mm_crc32_u64(0x9e3779b9u, length);
    uint32_t i = 0;
    for (; i + 8u <= length; i += 8)
    {
        uint64_t word;
        memcpy(&word, path + i, 8);
        hash = _mm_crc32_u64(hash, word);
    }
    for (; i < length; i += 1)
    {
        hash = _mm_crc32_u8((uint32_t)hash, path[i]);
    }
    return (uint32_t)hash;
}

// The info of a path the unit has read, by its hash: an include's search asks before each directory's open, and a
// scan of every info, a memcmp where the lengths matched, was a percent of a unit of system headers (#3743).
static uint32_t front_info_find(const TapeFront* F, const uint8_t* path, uint32_t length)
{
    uint32_t found = UINT32_MAX;
    const uint32_t mask = F->info_path_capacity - 1u;
    uint32_t at = front_path_hash(path, length) & mask;
    while (found == UINT32_MAX && F->info_paths[at] != 0)
    {
        const uint32_t i = F->info_paths[at] - 1u;
        if (F->infos[i].path_length == length && memcmp(F->names + F->infos[i].path, path, length) == 0)
        {
            found = i;
        }
        at = (at + 1u) & mask;
    }
    return found;
}

// An info's path into the table (front_info_find), which doubles first where it would be more than half full.
static bool front_info_hashed(TapeFront* F, uint32_t index)
{
    bool ok = true;
    if ((F->info_count + 1u) * 2u > F->info_path_capacity)
    {
        const uint32_t capacity = F->info_path_capacity * 2u;
        uint32_t* const grown = (uint32_t*)front_heap_zero(F, (uint64_t)capacity * 4u, 64);
        ok = grown != NULL;
        for (uint32_t i = 0; ok && i < index; i += 1)
        {
            uint32_t at = front_path_hash(F->names + F->infos[i].path, F->infos[i].path_length) & (capacity - 1u);
            while (grown[at] != 0)
            {
                at = (at + 1u) & (capacity - 1u);
            }
            grown[at] = i + 1u;
        }
        if (ok)
        {
            F->info_paths = grown;
            F->info_path_capacity = capacity;
        }
    }
    if (ok)
    {
        uint32_t at = front_path_hash(F->names + F->infos[index].path, F->infos[index].path_length) & (F->info_path_capacity - 1u);
        while (F->info_paths[at] != 0)
        {
            at = (at + 1u) & (F->info_path_capacity - 1u);
        }
        F->info_paths[at] = index + 1u;
    }
    return ok;
}

static uint32_t front_info_add(TapeFront* F, const uint8_t* path, uint32_t length, uint32_t directory, uint32_t name_offset, bool system)
{
    uint32_t index = UINT32_MAX;
    const uint32_t offset = front_name_add(F, path, length);
    if (offset != 0 && front_reserve(F, &F->infos, &F->info_capacity, F->info_count, (uint64_t)F->info_count + 1u, sizeof(FrontFileInfo), 0))
    {
        index = F->info_count;
        F->info_count += 1;
        memset(F->infos + index, 0, sizeof(FrontFileInfo));
        F->infos[index].path = offset;
        F->infos[index].path_length = length;
        F->infos[index].directory = directory;
        F->infos[index].name_offset = name_offset;
        F->infos[index].system = system ? 1 : 0;
        (void)front_info_hashed(F, index); // (a heap that is spent has said so)
    }
    return index;
}

// A file's device and inode from a stat of it.
static inline void front_identify(TapeFront* F, uint32_t info_index, const struct stat* status)
{
    FrontFileInfo* const info = F->infos + info_index;
    info->device = (uint64_t)status->st_dev;
    info->inode = (uint64_t)status->st_ino;
    info->identified = 1;
}

// A file's device and inode as a hash of its record's index. Records are unique by them, so the table probes to the
// one record or an empty slot.
static inline uint64_t front_dependency_hash(uint64_t device, uint64_t inode)
{
    const uint64_t mixed = (inode ^ (device * UINT64_C(0x9e3779b97f4a7c15))) * UINT64_C(0xd6e8feb86659fd93);
    return mixed ^ (mixed >> 32);
}

// The record (+ 1) of the file by its device and inode, or 0.
static uint32_t front_dependency_find(TapeFront* F, uint64_t device, uint64_t inode)
{
    uint32_t record = 0;
    if (F->dependency_table_capacity != 0)
    {
        uint32_t at = (uint32_t)front_dependency_hash(device, inode) & (F->dependency_table_capacity - 1u);
        while (record == 0 && F->dependency_table[at] != 0)
        {
            const FrontDependencyId* const id = F->dependency_ids + (F->dependency_table[at] - 1u);
            if (id->device == device && id->inode == inode)
            {
                record = F->dependency_table[at];
            }
            else
            {
                at = (at + 1u) & (F->dependency_table_capacity - 1u);
            }
        }
    }
    return record;
}

// Places the record `record` (+ 1) in the table, which is not yet holding it.
static void front_dependency_table_put(TapeFront* F, uint32_t record)
{
    const FrontDependencyId* const id = F->dependency_ids + (record - 1u);
    uint32_t at = (uint32_t)front_dependency_hash(id->device, id->inode) & (F->dependency_table_capacity - 1u);
    while (F->dependency_table[at] != 0)
    {
        at = (at + 1u) & (F->dependency_table_capacity - 1u);
    }
    F->dependency_table[at] = record;
}

// Adds the record `record` (+ 1), the last one. The table keeps at most half its slots used: when it is over that,
// it doubles and holds every record again.
static bool front_dependency_table_add(TapeFront* F, uint32_t record)
{
    bool ok = true;
    if ((uint64_t)record * 2u > F->dependency_table_capacity)
    {
        uint32_t capacity = F->dependency_table_capacity != 0 ? F->dependency_table_capacity : 256u;
        while ((uint64_t)record * 2u > capacity)
        {
            capacity *= 2u;
        }
        uint32_t* const table = (uint32_t*)front_heap_zero(F, (uint64_t)capacity * sizeof(uint32_t), 64);
        ok = table != NULL;
        if (ok)
        {
            F->dependency_table = table;
            F->dependency_table_capacity = capacity;
            for (uint32_t i = 1u; i <= record; i += 1)
            {
                front_dependency_table_put(F, i);
            }
        }
    }
    else
    {
        front_dependency_table_put(F, record);
    }
    return ok;
}

// -MD and its kin (#3820): a reading of the file `info_index`, as a system header's or not, as the full pipeline's
// pp_dependency_observe and clang have it: a new record under this path, or the file's by its device and inode, which a
// reading as a user file's makes a user file's. (#pragma GCC system_header marks what the file reads after it, not a
// later reading of the file: clang lists one a user file reads again, where the direct path didn't.) Returns the
// record + 1; a file that can't be identified leaves.
static __attribute__((cold, noinline)) uint32_t front_dependency_observe(TapeFront* F, uint32_t info_index, bool system)
{
    FrontFileInfo* const info = F->infos + info_index;
    uint32_t record = info->dependency;
    if (record == 0)
    {
        struct stat status;
        if (info->identified == 0 && stat((const char*)(F->names + info->path), &status) == 0)
        {
            front_identify(F, info_index, &status);
        }
        if (info->identified != 0)
        {
            record = front_dependency_find(F, info->device, info->inode);
            const uint32_t count = F->dependency_count;
            if (record == 0 && front_reserve(F, &F->dependency_ids, &F->dependency_id_capacity, count, (uint64_t)count + 1u, sizeof(FrontDependencyId), 0) &&
                front_reserve(F, &F->dependencies, &F->dependency_capacity, count, (uint64_t)count + 1u, sizeof(FrontDependency), 0))
            {
                F->dependency_ids[count] = (FrontDependencyId){ .device = info->device, .inode = info->inode };
                F->dependencies[count] = (FrontDependency){ .path = info->path, .length = info->path_length, .system = 1 };
                F->dependency_count = count + 1u;
                record = count + 1u;
                (void)front_dependency_table_add(F, record);
            }
        }
        info->dependency = record;
        if (record == 0 && !F->bailed)
        {
            front_bail(F, "a file a dependency rule can't name");
        }
    }
    if (record != 0)
    {
        F->dependencies[record - 1u].system &= (uint32_t)system;
    }
    return record;
}

// -MD: a file the command line names (the predefines' file, a forced include, the main file) is read once it is the
// top file, after the files above it, and recorded then; the main file's record isn't listed.
static __attribute__((cold, noinline)) void front_dependency_surface(TapeFront* F)
{
    FrontFile* const top = F->files + (F->file_depth - 1u);
    if (top->observe != 0)
    {
        top->observe = 0;
        const uint32_t record = front_dependency_observe(F, top->info, top->system != 0);
        F->dependency_main = F->file_depth == 1u ? record : F->dependency_main;
    }
}

// A file's bytes read into the heap behind its text's padding: the descriptor is closed. False when it can't be read.
static bool front_file_read(TapeFront* F, int fd, uint32_t info_index)
{
    bool ok = false;
    const uint64_t start = (F->heap_used + 63u) & ~UINT64_C(63);
    const uint64_t room = F->heap_limit > start + 4u * BUSTER_FRONT_TEXT_PAD ? F->heap_limit - start - 4u * BUSTER_FRONT_TEXT_PAD : 0;
    uint8_t* const text = F->text + start + BUSTER_FRONT_TEXT_PAD;
    uint64_t length = 0;
    bool reading = room != 0;
    while (reading)
    {
        const uint64_t ask = room - length < (UINT64_C(1) << 30) ? room - length : UINT64_C(1) << 30;
        const ssize_t got = read(fd, text + length, ask);
        if (got < 0)
        {
            reading = errno == EINTR;
        }
        else
        {
            length += (uint64_t)got;
            // A read that gives less than it was asked for has reached a regular file's end.
            ok = (uint64_t)got < ask;
            reading = !ok && length < room;
        }
    }
    (void)close(fd);
    ok = ok && length < (UINT64_C(1) << 31);
    if (ok)
    {
        F->heap_used = start + BUSTER_FRONT_TEXT_PAD + length + BUSTER_FRONT_TEXT_PAD;
        F->infos[info_index].text = (uint32_t)(text - F->text);
        F->infos[info_index].text_length = (uint32_t)length;
        F->infos[info_index].loaded = 1;
    }
    else if (length != 0)
    {
        // What a failed read wrote isn't text: the heap stays as it was, zero.
        memset(text, 0, length);
    }
    return ok;
}

// A large file mapped at the span's top, below the files mapped before it, instead of read into the heap: a read
// copies every byte, onto heap pages the kernel zeroed first. Its page before and the bytes after it to the next page
// past its padding are the span's, never written: zero. False with nothing changed when it can't be: the file is read.
static bool front_file_map(TapeFront* F, int fd, uint32_t info_index, const struct stat* cached_stat)
{
    struct stat status_buf;
    const struct stat* status = cached_stat;
    bool stated = status != NULL;
    if (!stated && fstat(fd, &status_buf) == 0)
    {
        status = &status_buf;
        stated = true;
    }
    if (stated)
    {
        // Its device and inode, which #pragma once's test and -MD's records read, from the stat it has anyway.
        front_identify(F, info_index, status);
        if (S_ISREG(status->st_mode) && status->st_size > 0)
        {
            F->bytes_included += (uint64_t)status->st_size;
        }
    }
    bool ok = stated && S_ISREG(status->st_mode) && status->st_size >= (off_t)BUSTER_FRONT_MAPPED_BYTES && status->st_size < (off_t)(UINT64_C(1) << 31);
    const uint64_t length = ok ? (uint64_t)status->st_size : 0;
    const uint64_t reserve = ((length + BUSTER_FRONT_TEXT_PAD + BUSTER_TAPE_PAGE - 1u) & ~(BUSTER_TAPE_PAGE - 1u)) + BUSTER_TAPE_PAGE;
    // (The heap keeps a huge page's room below the mapped files.)
    ok = ok && F->heap_limit >= F->heap_used + reserve + BUSTER_FRONT_HUGE;
    if (ok)
    {
        const uint64_t at = F->heap_limit - reserve + BUSTER_TAPE_PAGE;
        ok = mmap(F->text + at, length, PROT_READ, MAP_PRIVATE | MAP_FIXED | MAP_POPULATE, fd, 0) != MAP_FAILED;
        if (ok)
        {
            F->heap_limit = at - BUSTER_TAPE_PAGE;
            F->infos[info_index].text = (uint32_t)at;
            F->infos[info_index].text_length = (uint32_t)length;
            F->infos[info_index].loaded = 1;
        }
        else
        {
            // MAP_FIXED may have taken the span's pages there: nothing above the floor is used again.
            F->heap_limit = at - BUSTER_TAPE_PAGE;
        }
    }
    return ok;
}

// A file's bytes read into the heap behind its text's padding, or mapped where it is large: the descriptor is closed.
// When no #pragma once is active and no cached stat was provided, read up to BUSTER_FRONT_MAPPED_BYTES first so the
// 99%+ of headers smaller than 64 KB finish in a single read() with zero fstat() syscalls (#3743).
static bool front_file_load(TapeFront* F, int fd, uint32_t info_index, const struct stat* cached_stat)
{
    bool ok = false;
    bool done = false;
#if BUSTER_TAPE_CACHE
    if (F->lane_cache != NULL && info_index < 512u && F->info_to_cache[info_index] != 0)
    {
        CTapeLaneCache* const cache = F->lane_cache;
        TapeCacheFile* const cf = cache->files + (F->info_to_cache[info_index] - 1u);
        if (cf->loaded != 0)
        {
            F->infos[info_index].text = cf->text_offset;
            F->infos[info_index].text_length = cf->text_length;
            F->infos[info_index].loaded = 1;
            F->infos[info_index].device = cf->device;
            F->infos[info_index].inode = cf->inode;
            F->infos[info_index].identified = (uint8_t)(cf->device != 0 || cf->inode != 0);
            (void)close(fd);
            ok = true;
            done = true;
        }
        else
        {
            struct stat st;
            const struct stat* const stp = cached_stat != NULL ? cached_stat : (fstat(fd, &st) == 0 ? &st : NULL);
            if (stp != NULL && S_ISREG(stp->st_mode) && stp->st_size >= 0 && (uint64_t)stp->st_size <= (UINT64_C(2) << 20))
            {
                const uint32_t length = (uint32_t)stp->st_size;
                const uint64_t start = ((uint64_t)cache->text_pool_used + 63u) & ~UINT64_C(63);
                const uint64_t pad = 128u;
                if (start + pad + length + pad <= BUSTER_TAPE_CACHE_TEXT_END)
                {
                    uint8_t* const dst = cache->spans.front_span + start + pad;
                    memset(cache->spans.front_span + start, 0, pad);
                    uint32_t total = 0;
                    bool read_ok = true;
                    while (read_ok && total < length)
                    {
                        const ssize_t got = read(fd, dst + total, length - total);
                        if (got > 0)
                        {
                            total += (uint32_t)got;
                        }
                        else if (got < 0 && errno == EINTR)
                        {
                        }
                        else
                        {
                            read_ok = false;
                        }
                    }
                    if (read_ok)
                    {
                        memset(dst + length, 0, pad);
                        cache->text_pool_used = (uint32_t)(start + pad + length + pad);
                        cf->text_offset = (uint32_t)(start + pad);
                        cf->text_length = length;
                        cf->device = (uint64_t)stp->st_dev;
                        cf->inode = (uint64_t)stp->st_ino;
                        cf->loaded = 1;
                        F->infos[info_index].text = cf->text_offset;
                        F->infos[info_index].text_length = length;
                        F->infos[info_index].loaded = 1;
                        F->infos[info_index].device = cf->device;
                        F->infos[info_index].inode = cf->inode;
                        F->infos[info_index].identified = 1;
                        F->bytes_included += length;
                        (void)close(fd);
                        ok = true;
                        done = true;
                    }
                }
            }
        }
    }
#endif
    if (!done && cached_stat == NULL && !F->any_once && F->bytes_included < BUSTER_FRONT_MAPPED_BYTES)
    {
        const uint64_t start = (F->heap_used + 63u) & ~UINT64_C(63);
        const uint64_t overhead = BUSTER_FRONT_TEXT_PAD * 2u;
        if (start + overhead + BUSTER_FRONT_MAPPED_BYTES <= F->heap_limit)
        {
            uint8_t* const text = F->text + start + BUSTER_FRONT_TEXT_PAD;
            ssize_t got = -1;
            do
            {
                got = read(fd, text, BUSTER_FRONT_MAPPED_BYTES);
            }
            while (got < 0 && errno == EINTR);
            // (Nothing read: an empty file or device, `/dev/null` as clang includes it, or a FIFO whose open waited for
            // no writer, #4704, which leaves. Only then is the descriptor stated.)
            struct stat empty;
            if (got == 0 && (fstat(fd, &empty) != 0 || !(S_ISREG(empty.st_mode) || S_ISCHR(empty.st_mode))))
            {
                got = -1;
            }
            if (got >= 0 && (uint64_t)got < BUSTER_FRONT_MAPPED_BYTES)
            {
                const uint64_t length = (uint64_t)got;
                F->heap_used = start + BUSTER_FRONT_TEXT_PAD + length + BUSTER_FRONT_TEXT_PAD;
                F->infos[info_index].text = (uint32_t)(text - F->text);
                F->infos[info_index].text_length = (uint32_t)length;
                F->infos[info_index].loaded = 1;
                F->bytes_included += length;
                (void)close(fd);
                ok = true;
                done = true;
            }
            else if (got < 0)
            {
                (void)close(fd);
                ok = false;
                done = true;
            }
            else
            {
                // >= 64 KB: rewind or map; mmap uses file offset 0 regardless of fd offset, and fallback reads rest.
                if (front_file_map(F, fd, info_index, NULL))
                {
                    memset(text, 0, BUSTER_FRONT_MAPPED_BYTES);
                    (void)close(fd);
                    ok = true;
                    done = true;
                }
                else
                {
                    // Fallback: continue reading remaining bytes into heap behind the 64 KB already read.
                    const uint64_t room = F->heap_limit - start - overhead;
                    uint64_t length = BUSTER_FRONT_MAPPED_BYTES;
                    bool reading = length < room;
                    bool read_ok = false;
                    while (reading)
                    {
                        const uint64_t ask = room - length < (UINT64_C(1) << 27) ? room - length : (UINT64_C(1) << 27);
                        const ssize_t more = read(fd, text + length, ask);
                        if (more < 0)
                        {
                            reading = errno == EINTR;
                        }
                        else
                        {
                            length += (uint64_t)more;
                            read_ok = (uint64_t)more < ask;
                            reading = !read_ok && length < room;
                        }
                    }
                    (void)close(fd);
                    read_ok = read_ok && length < (UINT64_C(1) << 31);
                    if (read_ok)
                    {
                        F->heap_used = start + BUSTER_FRONT_TEXT_PAD + length + BUSTER_FRONT_TEXT_PAD;
                        F->infos[info_index].text = (uint32_t)(text - F->text);
                        F->infos[info_index].text_length = (uint32_t)length;
                        F->infos[info_index].loaded = 1;
                    }
                    else
                    {
                        memset(text, 0, length);
                    }
                    ok = read_ok;
                    done = true;
                }
            }
        }
    }
    if (!done)
    {
        ok = front_file_map(F, fd, info_index, cached_stat);
        if (ok)
        {
            (void)close(fd);
        }
        else
        {
            ok = front_file_read(F, fd, info_index);
        }
    }
    return ok;
}

static int front_directory_fd(TapeFront* F, uint32_t directory)
{
    if (F->directory_fds[directory] == -2)
    {
        int fd = open(F->directories[directory], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0)
        {
            fd = open(F->directories[directory], O_PATH | O_DIRECTORY | O_CLOEXEC);
        }
        F->directory_fds[directory] = fd;
    }
    return F->directory_fds[directory];
}

static uint64_t front_include_hash(const uint8_t* name, uint32_t length, uint32_t context);

// ---------------------------------------------------------------------------------------------------------------------
// A search directory's names.
//
// An #include's search asks each directory before the one that has the file, and each question is an open that fails:
// 1,950 of the 2,400 opens a unit of the RAD Debugger makes, a fifth of its time in the kernel (#3743). A directory
// that has missed twice is listed once, and from then on a name whose first component it doesn't list is not asked for
// there: no path is made for it, no known file looked for, no open made.
//
// The list stands for the lookups only where a lookup finds exactly the names a listing gives: on the file systems
// named below (not a network's, FUSE's or an automounter's, whose lookups make their own answers), in a directory
// whose lookups don't fold case (one probe of a listed name with a letter's case turned says), and for a component
// of plain ASCII that isn't `.` or `..`. Everywhere else each question goes to the kernel as before. A file that
// appears in a listed directory while the unit compiles is not found there. A directory whose size (st_size: twice its
// names' bytes on btrfs, twenty bytes a name on tmpfs, its blocks on ext4 and XFS) says more names than a list keeps
// isn't read at all.

#define BUSTER_FRONT_LISTING_NONE 0u     // not listed yet
#define BUSTER_FRONT_LISTING_NAMES 1u    // directory_names holds its names
#define BUSTER_FRONT_LISTING_ASKED 2u    // its names can't stand for its lookups: every question is asked
#define BUSTER_FRONT_LISTED_NAMES 4096u  // a directory of more names isn't listed
#define BUSTER_FRONT_LISTED_BYTES 262144u // nor one larger than this (covers ext4 /usr/include while capping at 4,096 names)
#define BUSTER_FRONT_LISTING_MISSES 2u   // the misses a directory is listed at

// A test's: the questions the last unit's lists answered, counted where the test asks for it alone
// (tape_front_listing_counted): a command's lanes compile units at once (#3817), which write nothing they share. (The
// unit with debug information has no tests of its own to read it, nor the stream variant.)
#if !BUSTER_TAPE_VARIANT
static bool tape_front_listing_counted;
static uint32_t tape_front_listing_skips;
#endif

// ext2, ext3 and ext4, btrfs, XFS, tmpfs and overlayfs.
static bool front_listing_trusted(uint64_t type)
{
    return type == 0xef53u || type == 0x9123683eu || type == 0x58465342u || type == 0x01021994u || type == 0x794c7630u;
}

static __attribute__((noinline, cold)) void front_directory_list(TapeFront* F, uint32_t directory)
{
    uint8_t listed = BUSTER_FRONT_LISTING_ASKED;
    int fd = F->directory_fds[directory];
    bool own_fd = false;
    if (fd < 0)
    {
        fd = open(F->directories[directory], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        own_fd = fd >= 0;
    }
    struct statfs status;
    struct stat size;
    if (fd >= 0 && fstatfs(fd, &status) == 0 && front_listing_trusted((uint64_t)status.f_type) && fstat(fd, &size) == 0 && size.st_size >= 0 &&
        (uint64_t)size.st_size <= BUSTER_FRONT_LISTED_BYTES)
    {
        uint64_t hashes[BUSTER_FRONT_LISTED_NAMES];
        // (Zero only under MSan: a raw syscall writes where MSan can't see; 32 KB buffer cuts getdents64 calls 4x.)
#if defined(__has_feature)
#if __has_feature(memory_sanitizer)
        _Alignas(8) uint8_t records[32768] = { 0 };
#else
        _Alignas(8) uint8_t records[32768];
#endif
#else
        _Alignas(8) uint8_t records[32768];
#endif
        uint8_t turned[256];
        uint32_t turned_length = 0;
        uint32_t count = 0;
        bool ok = true;
        bool more = true;
        while (ok && more)
        {
            const long got = syscall(SYS_getdents64, fd, records, sizeof(records));
            ok = got >= 0;
            more = got > 0;
            long at = 0;
            while (ok && at < got)
            {
                // A linux_dirent64: the inode and the next record's offset (8 bytes each), this record's length (2), the
                // entry's type (1), then its name, which a zero ends.
                uint16_t record = 0;
                memcpy(&record, records + at + 16, 2);
                ok = count < BUSTER_FRONT_LISTED_NAMES && record > 19u && at + record <= got;
                if (ok)
                {
                    const uint8_t* const name = records + at + 19;
                    const uint32_t length = (uint32_t)strnlen((const char*)name, record - 19u);
                    hashes[count] = front_include_hash(name, length, 0);
                    count += 1;
                    // The first name with a letter, the letter's case turned: the probe below asks for it.
                    for (uint32_t i = 0; turned_length == 0 && i < length && length < sizeof(turned); i += 1)
                    {
                        if ((uint8_t)((name[i] | 0x20u) - 'a') < 26u)
                        {
                            memcpy(turned, name, length);
                            turned[length] = 0;
                            turned[i] ^= 0x20u;
                            turned_length = length;
                        }
                    }
                    at += record;
                }
            }
        }
        uint32_t capacity = 16;
        while (capacity < count * 2u)
        {
            capacity *= 2;
        }
#if BUSTER_TAPE_CACHE
        uint64_t* const names = ok ? (F->lane_cache != NULL ? tape_cache_listing_alloc(F->lane_cache, capacity) : (uint64_t*)front_heap(F, (uint64_t)capacity * 8u, 64)) : NULL;
#else
        uint64_t* const names = ok ? (uint64_t*)front_heap(F, (uint64_t)capacity * 8u, 64) : NULL;
#endif
        if (names != NULL)
        {
            for (uint32_t i = 0; i < count; i += 1)
            {
                uint32_t at = (uint32_t)hashes[i] & (capacity - 1u);
                while (names[at] != 0 && names[at] != hashes[i])
                {
                    at = (at + 1u) & (capacity - 1u);
                }
                names[at] = hashes[i];
            }
            F->directory_names[directory] = names;
            F->directory_name_masks[directory] = capacity - 1u;
            // A name the list doesn't have that a lookup finds all the same: the directory's lookups fold case (or
            // the name came since), and its list says nothing of them. A turned name the list has says nothing either.
            bool exact = true;
            if (turned_length != 0)
            {
                const uint64_t hash = front_include_hash(turned, turned_length, 0);
                uint32_t at = (uint32_t)hash & (capacity - 1u);
                while (names[at] != 0 && names[at] != hash)
                {
                    at = (at + 1u) & (capacity - 1u);
                }
                struct stat found;
                exact = names[at] == 0 && fstatat(fd, (const char*)turned, &found, AT_SYMLINK_NOFOLLOW) != 0;
            }
            listed = exact ? BUSTER_FRONT_LISTING_NAMES : BUSTER_FRONT_LISTING_ASKED;
        }
    }
    if (own_fd)
    {
        (void)close(fd);
    }
    F->directory_listed[directory] = listed;
}

// The hash a list keeps for the first component of the name an include gives, made once a search: 0 where no list may
// answer for it (no component, `.`, `..`, a byte past ASCII).
static uint64_t front_component_hash(const uint8_t* name, uint32_t length)
{
    uint32_t component = 0;
    uint32_t bits = 0;
    while (component < length && name[component] != '/')
    {
        bits |= name[component];
        component += 1;
    }
    const bool dots = name[0] == '.' && (component == 1 || (component == 2 && name[1] == '.'));
    return component != 0 && !dots && bits < 0x80u ? front_include_hash(name, component, 0) : 0u;
}

// Whether a search directory certainly has no file of the name whose component's hash is `component`: it is listed,
// and the component is none of its names.
static inline bool front_directory_lacks(const TapeFront* F, uint32_t directory, uint64_t component)
{
    bool lacks = false;
    if (component != 0)
    {
        const uint64_t* const names = F->directory_names[directory];
        const uint32_t mask = F->directory_name_masks[directory];
        uint32_t at = (uint32_t)component & mask;
        while (names[at] != 0 && names[at] != component)
        {
            at = (at + 1u) & mask;
        }
        lacks = names[at] == 0;
#if !BUSTER_TAPE_VARIANT
        if (tape_front_listing_counted)
        {
            tape_front_listing_skips += lacks ? 1u : 0u;
        }
#endif
    }
    return lacks;
}

// A search directory was asked for a file it doesn't have: user (-I) and non-last system directories (/usr/local/include,
// clang builtin dir) are listed at their second miss; the last system directory (/usr/include has 1,600+ entries) waits
// for 32 misses so short units (Lua, musl) never burn 250+ us hashing /usr/include for a handful of misses (#3743).
static inline void front_directory_missed(TapeFront* F, uint32_t directory)
{
    if (F->directory_listed[directory] == BUSTER_FRONT_LISTING_NONE)
    {
        F->directory_misses[directory] += 1;
        const uint32_t threshold = (F->directory_system[directory] != 0 && directory + 1u == F->directory_count) ? 32u : BUSTER_FRONT_LISTING_MISSES;
        if (F->directory_misses[directory] >= threshold)
        {
            front_directory_list(F, directory);
        }
    }
}

// Whether a text has a trigraph: `??` and one of nine characters. Sixty-four bytes at a step; the text's padding makes
// the bytes after its end readable.
static bool front_has_trigraph(const uint8_t* start, const uint8_t* end)
{
    const __m512i question = _mm512_set1_epi8('?');
    bool found = false;
    for (const uint8_t* p = start; p < end && !found; p += 64)
    {
        uint64_t pairs = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p), question) & _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p + 1), question);
        while (pairs != 0 && !found)
        {
            const uint8_t* const at = p + _tzcnt_u64(pairs);
            found = at + 2 < end && memchr("=/'()!<>-", at[2], 9) != NULL;
            pairs = _blsr_u64(pairs);
        }
    }
    return found;
}

// The innermost file's system flag changed (#4718, TapeSysTrans): note where, at the next token to be written.
// Between fills the window's kept tokens are already counted in fill_tokens, so the next token's number is
// fill_tokens plus what this fill has written past the kept ones; a switch with no token between two collapses
// into one entry. A deferred raw function's own lexing writes no tape token and notes nothing.
static __attribute__((noinline, cold)) void front_sys_note(TapeFront* F)
{
    Tape* const tape = F->tape;
    const uint8_t flag = F->file_depth != 0 ? F->files[F->file_depth - 1u].system : 0u;
    if (!F->in_raw_func && flag != F->sys_last && tape->count >= F->fill_kept)
    {
        const uint64_t seq = F->fill_tokens + (tape->count - F->fill_kept);
        const uint32_t count = tape->sys_trans_count;
        if (count != 0 && tape->sys_trans[count - 1u].seq == seq)
        {
            tape->sys_trans[count - 1u].system = flag;
        }
        else if (front_reserve(F, &tape->sys_trans, &tape->sys_trans_capacity, count, (uint64_t)count + 1u, sizeof(TapeSysTrans), 0))
        {
            tape->sys_trans[count] = (TapeSysTrans){ .seq = seq, .system = flag };
            tape->sys_trans_count = count + 1u;
        }
        if (!F->bailed)
        {
            F->sys_last = flag;
        }
    }
}

// The tape's transitions start over (#4718): a restored snapshot's preamble tokens this unit never writes, and
// a preamble slice's tokens the generator never reads, so the sequence numbers before this point are none of
// the new window's. The file at the top from here on is the initial kind.
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
static __attribute__((noinline, cold)) void front_sys_reset(TapeFront* F)
{
    Tape* const tape = F->tape;
    tape->sys_trans_count = 0;
    tape->sys_initial = F->file_depth != 0 ? F->files[F->file_depth - 1u].system : 0u;
    tape->sys_base = tape->tokens >= tape->count ? tape->tokens - tape->count : 0;
    F->fill_tokens = tape->tokens;
    F->fill_kept = tape->count;
    F->sys_last = tape->sys_initial;
}
#endif

// Whether four 64-byte blocks from `p` hold a carriage return.
static inline __attribute__((always_inline)) bool front_carriage_in_four(const uint8_t* p, __m512i carriage)
{
    const uint64_t first = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p), carriage) | _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p + 64), carriage);
    const uint64_t second = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p + 128), carriage) | _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p + 192), carriage);
    return (first | second) != 0;
}

// Whether a text has a carriage return that no newline follows (#4689). Four 64-byte blocks at a step are tested for
// any carriage return (none in nearly every file: a compare a block, its load folded in, and the masks' OR), and a
// step that has one is read a block at a time, each carriage return against the newline after it. The text's padding
// (BUSTER_FRONT_TEXT_PAD zero bytes) makes the 256 bytes from any byte before its end readable.
static bool front_has_lone_cr(const uint8_t* start, const uint8_t* end)
{
    const __m512i carriage = _mm512_set1_epi8('\r');
    const __m512i newline = _mm512_set1_epi8('\n');
    bool lone = false;
    const uint8_t* p = start;
    while (!lone && p < end)
    {
        while (p < end && !front_carriage_in_four(p, carriage))
        {
            p += 256;
        }
        for (const uint8_t* const step = p + 256; !lone && p < step && p < end; p += 64)
        {
            const uint64_t left = (uint64_t)(end - p);
            const uint64_t returns = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p), carriage) & _bzhi_u64(~UINT64_C(0), left < 64u ? (uint32_t)left : 64u);
            lone = (returns & ~_mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p + 1), newline)) != 0;
        }
    }
    return lone;
}

// A file entered: its text is the top of the stack, read from its first byte.
static void front_file_enter(TapeFront* F, uint32_t info_index, bool synthetic)
{
    if (F->file_depth >= BUSTER_FRONT_FILE_DEPTH)
    {
        front_bail(F, "includes nested too deep");
    }
    else
    {
        const FrontFileInfo* const info = F->infos + info_index;
        FrontFile* const file = F->files + F->file_depth;
        memset(file, 0, sizeof(*file));
        file->cursor.start = F->text + info->text;
        file->cursor.cur = file->cursor.start;
        file->cursor.end = file->cursor.start + info->text_length;
        file->info = info_index;
        file->conditional_base = F->conditional_count;
        file->guard_state = BUSTER_FRONT_GUARD_START;
        file->system = info->system;
        file->synthetic = synthetic ? 1 : 0;
        file->line_anchor = file->cursor.start;
        file->line_number = 1;
#if BUSTER_TAPE_DWARF
        file->source_anchor = file->cursor.start;
        file->source_line = 1;
#endif
#if BUSTER_TAPE_REPORT
        front_report_enter(F, file, info, synthetic);
#endif
        F->file_depth += 1;
        front_sys_note(F);
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
        if (__builtin_expect(F->hrec_active && !synthetic, 0))
        {
            TapeHeaderRec* const r = F->lane_cache->hrec;
            if (!r->tainted)
            {
                bool seen = false;
                for (uint32_t s = 0; s < r->sub_count && !seen; s += 1u)
                {
                    seen = r->sub_infos[s] == info_index;
                }
                if (!seen)
                {
                    if (r->sub_count < BUSTER_TAPE_HREC_SUBS_MAX && info_index < 512u && F->info_to_cache[info_index] != 0 &&
                        info->text >= BUSTER_TAPE_CACHE_TEXT_START && info->text < BUSTER_TAPE_CACHE_TEXT_END)
                    {
                        r->sub_infos[r->sub_count] = info_index;
                        r->sub_guards[r->sub_count] = 0;
                        r->sub_count += 1u;
                    }
                    else
                    {
                        front_hrec_taint(F, "sub_cap");
                    }
                }
            }
        }
#endif
        if (F->request->trigraphs && front_has_trigraph(file->cursor.start, file->cursor.end))
        {
            // Where trigraphs are replaced, a file that has one isn't this front's.
            front_bail(F, "a trigraph");
        }
        else if (front_has_lone_cr(file->cursor.start, file->cursor.end))
        {
            // A carriage return no newline follows ends a line for clang (#4689): a line comment, a directive's
            // line, a literal and __LINE__'s count end there, where the front's lexers take it for a blank.
            front_bail(F, "a carriage return that no newline follows");
        }
        else if (__builtin_expect(F->request->c89 && F->request->strict_iso, 0) && memmem(file->cursor.start, (size_t)(file->cursor.end - file->cursor.start), "//*", 3) != NULL)
        {
            // -std=c89 and -std=c90 compile `//` comments as clang does, but for a `//*` before a file's first one, which is
            // a division and a block comment there (#4251, #4751). A file with a `//*` anywhere, in a literal or a comment
            // too, isn't this front's; one without lexes as a later C's.
            front_bail(F, "a //* where C89 has no line comment yet");
        }
        else if (__builtin_expect(F->request->c89 && F->request->strict_iso, 0) &&
                 (F->request->wall_families & BUSTER_C_TAPE_WALL_LINE_COMMENT) != 0 &&
                 memmem(file->cursor.start, (size_t)(file->cursor.end - file->cursor.start), "//", 2) != NULL)
        {
            // -Wcomment warns of a c89 or C94 file's first `//` (#4791), which the full pipeline gives.
            front_bail(F, "a // comment -Wcomment warns of in C89");
        }
    }
}

// -H's (#4251): `info` entered by an #include of a file at depth `parent` (its shown value) is shown at that depth, and
// is the new top file's parent for its own includes. A record that can't be kept leaves the unit.
static __attribute__((noinline, cold)) void front_shown_entered(TapeFront* F, uint32_t info, uint32_t parent)
{
    F->files[F->file_depth - 1u].shown = (uint8_t)(parent < 255u ? parent + 1u : 255u);
    const uint32_t count = F->shown_count;
    if (front_reserve(F, &F->shown, &F->shown_capacity, count, (uint64_t)count + 1u, sizeof(FrontShown), 0))
    {
        F->shown[count] = (FrontShown){ .info = info, .depth = parent };
        F->shown_count = count + 1u;
    }
    else
    {
        front_bail(F, "-H's record of the included files doesn't fit");
    }
}

static inline uint64_t front_include_hash(const uint8_t* name, uint32_t length, uint32_t context)
{
    uint64_t hash = _mm_crc32_u64(context + 0x9e3779b9u, length);
    if (__builtin_expect(length <= 32u, 1))
    {
        // Branchless AVX-512 masked load + 4-way CRC32C for 99.9% of header/entry names (zero length-loop mispredicts, #3743).
        const __m256i v = _mm256_maskz_loadu_epi8((__mmask32)_bzhi_u32(UINT32_MAX, length), name);
        const __m128i lo = _mm256_castsi256_si128(v);
        const __m128i hi = _mm256_extracti128_si256(v, 1);
        hash = _mm_crc32_u64(hash, (uint64_t)_mm_cvtsi128_si64(lo)) ^ (hash << 32);
        hash = _mm_crc32_u64(hash, (uint64_t)_mm_extract_epi64(lo, 1)) ^ (hash << 32);
        hash = _mm_crc32_u64(hash, (uint64_t)_mm_cvtsi128_si64(hi)) ^ (hash << 32);
        hash = _mm_crc32_u64(hash, (uint64_t)_mm_extract_epi64(hi, 1)) ^ (hash << 32);
    }
    else
    {
        uint32_t i = 0;
        for (; i + 8u <= length; i += 8)
        {
            uint64_t word;
            memcpy(&word, name + i, 8);
            hash = _mm_crc32_u64(hash, word) ^ (hash << 32);
        }
        for (; i < length; i += 1)
        {
            hash = _mm_crc32_u8((uint32_t)hash, name[i]) ^ (hash << 8);
        }
    }
    return hash | UINT64_C(0x8000000000000000);
}

// An include candidate's open that failed for another reason than its absence (a loop of symbolic links, a name too
// long, no permission): clang's fatal error, not a miss that goes on to the next directory (#4691).
static inline void front_include_unopened(TapeFront* F, int fd)
{
    if (fd < 0 && errno != ENOENT && errno != ENOTDIR)
    {
        front_bail(F, "an include candidate that can't be opened");
    }
}

// The file an include names, by the search: the including file's directory for a quoted name, then the search
// directories (from the first angled one for an angled name; from the one after the including file's for
// #include_next). A file is opened only when the unit hasn't read it: a path it has is known to exist. The answer is
// kept by who asked and the name. UINT32_MAX when there is none; `fd` is the open descriptor of a file found now, and
// `way` the search directory that found it (UINT32_MAX: the includer's directory or an absolute name), whose system
// mark a reading of the file has (-MD's records: one path reached both ways is the same file).
static uint32_t front_include_find(TapeFront* F, const uint8_t* name, uint32_t length, bool angled, bool next, int* fd, uint32_t* way)
{
    const FrontFile* const includer = F->files + (F->file_depth - 1u);
    const uint32_t includer_info = includer->info;
    const uint32_t context = (angled && !next ? 0u : includer_info + 1u) | (angled ? 0x40000000u : 0u) | (next ? 0x80000000u : 0u);
    const uint64_t hash = front_include_hash(name, length, context);
    uint32_t found = UINT32_MAX;
    uint32_t found_way = UINT32_MAX;
    *fd = -1;
    uint32_t at = (uint32_t)hash & (F->include_capacity - 1u);
    bool cached = false;
    while (!cached && F->includes[at].hash != 0)
    {
        const FrontIncludeEntry* const entry = F->includes + at;
        if (entry->hash == hash && entry->context == context && entry->name_length == length && memcmp(F->names + entry->name, name, length) == 0)
        {
            cached = true;
            found = entry->file != 0 ? entry->file - 1u : UINT32_MAX;
            found_way = entry->directory;
        }
        else
        {
            at = (at + 1u) & (F->include_capacity - 1u);
        }
    }
    if (!cached && length != 0 && length < BUSTER_FRONT_NAME_BYTES / 2u)
    {
#if BUSTER_TAPE_CACHE
        CTapeLaneCache* const cache = F->lane_cache;
        const uint8_t* cache_dir = NULL;
        uint32_t cache_dir_len = 0;
        uint32_t cache_flags = 0;
        bool cache_lookup_ok = false;
        if (cache != NULL)
        {
            const FrontFileInfo* const cfrom = F->infos + includer_info;
            if (name[0] == '/')
            {
                cache_flags = 0x20000000u;
                cache_lookup_ok = true;
            }
            else if (next)
            {
                if (cfrom->directory != UINT32_MAX)
                {
                    cache_flags = 0x80000000u | (cfrom->directory + 1u);
                    cache_lookup_ok = true;
                }
            }
            else if (angled)
            {
                cache_flags = 0x40000000u;
                cache_lookup_ok = true;
            }
            else
            {
                uint32_t dlen = cfrom->path_length;
                while (dlen != 0 && F->names[cfrom->path + dlen - 1u] != '/')
                {
                    dlen -= 1u;
                }
                cache_dir = dlen != 0 ? F->names + cfrom->path : (const uint8_t*)"./";
                cache_dir_len = dlen != 0 ? dlen : 2u;
                cache_flags = 0u;
                cache_lookup_ok = true;
            }
            if (cache_lookup_ok)
            {
                const TapeCacheIncEntry* const ce = tape_cache_inc_find(cache, cache_dir, cache_dir_len, name, length, cache_flags);
                if (ce != NULL)
                {
                    if (ce->file_plus1 == 0)
                    {
                        found = UINT32_MAX;
                        found_way = UINT32_MAX;
                        cached = true;
                    }
                    else
                    {
                        const uint32_t cf_idx = ce->file_plus1 - 1u;
                        const uint64_t mapped = cache->unit_cf_to_info[cf_idx];
                        if (__builtin_expect((uint32_t)(mapped >> 32) == cache->unit_gen, 1))
                        {
                            found = (uint32_t)mapped;
                        }
                        else
                        {
                            const TapeCacheFile* const cf = cache->files + cf_idx;
                            const uint8_t* const cpath = cache->names + cf->path_off;
                            found = front_info_find(F, cpath, cf->path_len);
                            if (found == UINT32_MAX)
                            {
                                const bool sys = cf->directory == UINT32_MAX ? (includer->system != 0) : (cf->system != 0);
                                found = front_info_add(F, cpath, cf->path_len, cf->directory, cf->name_offset, sys);
                                if (found != UINT32_MAX)
                                {
                                    if (cf->loaded != 0)
                                    {
                                        F->infos[found].text = cf->text_offset;
                                        F->infos[found].text_length = cf->text_length;
                                        F->infos[found].loaded = 1;
                                    }
                                    if (cf->device != 0 || cf->inode != 0)
                                    {
                                        F->infos[found].device = cf->device;
                                        F->infos[found].inode = cf->inode;
                                        F->infos[found].identified = 1;
                                    }
                                    if (found < 512u)
                                    {
                                        F->info_to_cache[found] = ce->file_plus1;
                                    }
                                }
                            }
                            if (found != UINT32_MAX)
                            {
                                cache->unit_cf_to_info[cf_idx] = ((uint64_t)cache->unit_gen << 32) | found;
                            }
                        }
                        found_way = ce->way;
                        cached = true;
                    }
                }
            }
        }
#endif
        if (!cached)
        {
        uint8_t path[BUSTER_FRONT_NAME_BYTES];
        const FrontFileInfo* const from = F->infos + includer_info;
        uint32_t first_directory = angled ? F->angled_first : 0;
        bool searching = true;
        if (name[0] == '/')
        {
            memcpy(path, name, length);
            path[length] = 0;
            found = front_info_find(F, path, length);
            if (found == UINT32_MAX)
            {
                *fd = open((const char*)path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
                found = *fd >= 0 ? front_info_add(F, path, length, UINT32_MAX, 0, false) : UINT32_MAX;
                front_include_unopened(F, *fd);
            }
            searching = false;
        }
        else if (next)
        {
            // A file the search didn't find by a directory has no next one: clang warns and searches from the start.
            if (from->directory == UINT32_MAX)
            {
                front_bail(F, "#include_next in a file no search directory gave");
                searching = false;
            }
            first_directory = from->directory + 1u;
        }
        else if (!angled)
        {
            // The including file's own directory, as clang joins it: its path up to its last slash, or "./" for a path
            // without one (the main file named without a directory), so the name is spelled "./name" as clang and the
            // full pipeline spell it (__FILE__, #4368).
            uint32_t directory_length = from->path_length;
            while (directory_length != 0 && F->names[from->path + directory_length - 1u] != '/')
            {
                directory_length -= 1;
            }
            const uint8_t* const directory_text = directory_length != 0 ? F->names + from->path : (const uint8_t*)"./";
            const uint32_t prefix_length = directory_length != 0 ? directory_length : 2u;
            if (prefix_length + length < BUSTER_FRONT_NAME_BYTES)
            {
                memcpy(path, directory_text, prefix_length);
                memcpy(path + prefix_length, name, length);
                path[prefix_length + length] = 0;
                found = front_info_find(F, path, prefix_length + length);
                if (found == UINT32_MAX)
                {
                    // By the search directory's descriptor where the including file came from one: a shorter walk.
                    const int base = from->directory != UINT32_MAX ? front_directory_fd(F, from->directory) : AT_FDCWD;
                    const char* const relative = from->directory != UINT32_MAX ? (const char*)path + F->directory_lengths[from->directory] + 1u : (const char*)path;
                    *fd = base == -1 ? -1 : openat(base, relative, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
                    if (base != -1)
                    {
                        front_include_unopened(F, *fd);
                    }
                    if (*fd >= 0)
                    {
                        found = front_info_add(F, path, prefix_length + length, UINT32_MAX, prefix_length, includer->system != 0);
                    }
                }
                searching = found == UINT32_MAX;
            }
        }
        // The name's component as the lists hash it, once a search needs it.
        uint64_t component = 0;
        bool hashed = false;
        for (uint32_t d = first_directory; searching && !F->bailed && d < F->directory_count; d += 1)
        {
            const uint32_t directory_length = F->directory_lengths[d];
            bool lacks = false;
            if (F->directory_listed[d] == BUSTER_FRONT_LISTING_NAMES)
            {
                component = hashed ? component : front_component_hash(name, length);
                hashed = true;
                lacks = front_directory_lacks(F, d, component);
            }
            if (!lacks && directory_length + 1u + length < BUSTER_FRONT_NAME_BYTES)
            {
                memcpy(path, F->directories[d], directory_length);
                path[directory_length] = '/';
                memcpy(path + directory_length + 1u, name, length);
                path[directory_length + 1u + length] = 0;
                found = front_info_find(F, path, directory_length + 1u + length);
                if (found == UINT32_MAX)
                {
                    const int base = front_directory_fd(F, d);
                    *fd = base < 0 ? -1 : openat(base, (const char*)path + directory_length + 1u, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
                    if (base >= 0)
                    {
                        front_include_unopened(F, *fd);
                    }
                    if (*fd >= 0)
                    {
                        found = front_info_add(F, path, directory_length + 1u + length, d, directory_length + 1u, F->directory_system[d] != 0);
                    }
                    else if (base >= 0)
                    {
                        front_directory_missed(F, d);
                    }
                }
                found_way = found != UINT32_MAX ? d : UINT32_MAX;
                searching = found == UINT32_MAX;
            }
        }
#if BUSTER_TAPE_CACHE
        if (cache != NULL && cache_lookup_ok && !F->bailed)
        {
            if (found != UINT32_MAX)
            {
                const FrontFileInfo* const finfo = F->infos + found;
                const uint32_t cidx = tape_cache_file_add(cache, F->names + finfo->path, finfo->path_length, finfo->directory, finfo->name_offset, finfo->system != 0);
                if (cidx != UINT32_MAX)
                {
                    if (found < 512u)
                    {
                        F->info_to_cache[found] = cidx + 1u;
                    }
                    const TapeCacheFile* const cf = cache->files + cidx;
                    if (cf->loaded != 0 && finfo->loaded == 0)
                    {
                        F->infos[found].text = cf->text_offset;
                        F->infos[found].text_length = cf->text_length;
                        F->infos[found].loaded = 1;
                        if (cf->device != 0 || cf->inode != 0)
                        {
                            F->infos[found].device = cf->device;
                            F->infos[found].inode = cf->inode;
                            F->infos[found].identified = 1;
                        }
                        if (*fd >= 0)
                        {
                            (void)close(*fd);
                            *fd = -1;
                        }
                    }
                    tape_cache_inc_insert(cache, cache_dir, cache_dir_len, name, length, cache_flags, cidx + 1u, found_way);
                }
            }
            else if (name[0] != '/')
            {
                tape_cache_inc_insert(cache, cache_dir, cache_dir_len, name, length, cache_flags, 0u, UINT32_MAX);
            }
        }
#endif
        }
        // Remembered, found or not.
        const uint32_t name_offset = front_name_add(F, name, length);
        if (name_offset != 0 && !F->bailed)
        {
            if ((F->include_count + 1u) * 2u > F->include_capacity)
            {
                // The table doubled: its entries placed again.
                const uint32_t old_capacity = F->include_capacity;
                const FrontIncludeEntry* const old = F->includes;
                FrontIncludeEntry* const grown = (FrontIncludeEntry*)front_heap_zero(F, (uint64_t)old_capacity * 2u * sizeof(FrontIncludeEntry), 64);
                if (grown != NULL)
                {
                    for (uint32_t i = 0; i < old_capacity; i += 1)
                    {
                        if (old[i].hash != 0)
                        {
                            uint32_t to = (uint32_t)old[i].hash & (old_capacity * 2u - 1u);
                            while (grown[to].hash != 0)
                            {
                                to = (to + 1u) & (old_capacity * 2u - 1u);
                            }
                            grown[to] = old[i];
                        }
                    }
                    F->includes = grown;
                    F->include_capacity = old_capacity * 2u;
                }
            }
            at = (uint32_t)hash & (F->include_capacity - 1u);
            while (F->includes[at].hash != 0)
            {
                at = (at + 1u) & (F->include_capacity - 1u);
            }
            F->includes[at] = (FrontIncludeEntry){ .hash = hash, .name = name_offset, .name_length = length, .context = context, .file = found != UINT32_MAX ? found + 1u : 0, .directory = found_way };
            F->include_count += 1;
        }
    }
    *way = found_way;
    return found;
}

// __has_include's answer. A file found now is not read: the question is whether it is there, and xxhash.h's, of an
// arm_neon.h of 3.2 MB, brought the whole of it into every unit of the RAD Debugger (#3743). The include that may
// follow opens it again by its path. What isn't a regular file (a directory opens too) leaves the path, as its read
// did.
static bool front_include_exists(TapeFront* F, const uint8_t* name, uint32_t length, bool angled, bool next)
{
    int fd = -1;
    uint32_t way = UINT32_MAX;
    const uint32_t found = front_include_find(F, name, length, angled, next, &fd, &way);
    bool exists = found != UINT32_MAX;
    if (fd >= 0)
    {
        struct stat status;
        exists = fstat(fd, &status) == 0 && S_ISREG(status.st_mode);
        (void)close(fd);
        if (!exists)
        {
            front_bail(F, "a file __has_include found can't be read");
        }
        else
        {
            front_identify(F, found, &status);
        }
    }
    if (__builtin_expect(F->collecting, 0) && exists && !F->bailed)
    {
        // -MD: a __has_include that finds a file reads it, as the full pipeline's pp_builtin_value observes it.
        (void)front_dependency_observe(F, found, (way != UINT32_MAX && F->directory_system[way] != 0) || F->files[F->file_depth - 1u].system != 0);
    }
    return exists;
}

// A file with #pragma once is one file whatever path reaches it: its device and inode identify it (#4381: they are
// looked up in a table, not in the list of the files with #pragma once, so an include costs one probe however many).
static inline uint32_t front_once_home(uint64_t device, uint64_t inode, uint32_t mask)
{
    uint64_t h = device * UINT64_C(0x9E3779B97F4A7C15) + inode;
    h = (h ^ (h >> 29)) * UINT64_C(0xBF58476D1CE4E5B9);
    return (uint32_t)(h >> 32) & mask;
}

// The slot of a file with this identity, or the first empty one of its probe sequence (then `*found` is false).
static inline uint32_t front_once_find(const FrontOnceSlot* table, uint32_t mask, uint64_t device, uint64_t inode, bool* found)
{
    uint32_t s = front_once_home(device, inode, mask);
    *found = false;
    while (table[s].info != 0 && !*found)
    {
        *found = table[s].device == device && table[s].inode == inode;
        s = *found ? s : (s + 1u) & mask;
    }
    return s;
}

// Enters the file `info` (its index plus one) under its identity, growing the table when it is half full. False when
// the heap is spent (a bail).
static bool front_once_enter(TapeFront* F, uint64_t device, uint64_t inode, uint32_t info)
{
    bool ok = true;
    if ((uint64_t)(F->once_entries + 1u) * 2u > F->once_slots)
    {
        const uint32_t slots = F->once_slots == 0 ? 16u : F->once_slots * 2u;
        FrontOnceSlot* const table = (FrontOnceSlot*)front_heap(F, (uint64_t)slots * sizeof(FrontOnceSlot), 64);
        ok = table != NULL;
        if (ok)
        {
            memset(table, 0, (uint64_t)slots * sizeof(FrontOnceSlot));
            for (uint32_t s = 0; s < F->once_slots; s += 1)
            {
                const FrontOnceSlot* const old = F->once_table + s;
                if (old->info != 0)
                {
                    bool found = false;
                    const uint32_t d = front_once_find(table, slots - 1u, old->device, old->inode, &found);
                    table[d] = *old;
                }
            }
            F->once_table = table;
            F->once_slots = slots;
        }
    }
    if (ok)
    {
        bool found = false;
        const uint32_t s = front_once_find(F->once_table, F->once_slots - 1u, device, inode, &found);
        if (!found)
        {
            F->once_table[s] = (FrontOnceSlot){ .device = device, .inode = inode, .info = info, .pad = 0 };
            F->once_entries += 1;
        }
    }
    return ok;
}

// -H's (#4251): whether a file the include names by another path than its guard's is that guarded file, its guard
// defined, which clang's multiple-include optimization recognizes by the file's identity and skips (and so shows
// nothing). The path keys a guard by its info, a path: under -H alone, the file and the guarded ones are stat'd and
// compared. A file that can't be stat'd is not one.
static __attribute__((noinline, cold)) bool front_shown_guarded(TapeFront* F, uint32_t info_index, int fd, struct stat* stat_out, bool* has_stat_out)
{
    FrontFileInfo* const info = F->infos + info_index;
    if (info->identified == 0 && (fd >= 0 ? fstat(fd, stat_out) : stat((const char*)(F->names + info->path), stat_out)) == 0)
    {
        info->device = (uint64_t)stat_out->st_dev;
        info->inode = (uint64_t)stat_out->st_ino;
        info->identified = 1;
        *has_stat_out = fd >= 0;
    }
    bool guarded = false;
    for (uint32_t i = 0; info->identified != 0 && !guarded && i < F->info_count; i += 1)
    {
        FrontFileInfo* const other = F->infos + i;
        if (i != info_index && other->guard != 0 && front_macro_of(F, other->guard) != 0)
        {
            struct stat status;
            if (other->identified == 0 && stat((const char*)(F->names + other->path), &status) == 0)
            {
                other->device = (uint64_t)status.st_dev;
                other->inode = (uint64_t)status.st_ino;
                other->identified = 1;
            }
            guarded = other->identified != 0 && other->device == info->device && other->inode == info->inode;
        }
    }
    return guarded;
}

static bool front_once_seen(TapeFront* F, uint32_t info_index, int fd, struct stat* stat_out, bool* has_stat_out)
{
    FrontFileInfo* const info = F->infos + info_index;
    bool seen = info->once != 0;
    if (!seen && F->any_once)
    {
        if (info->identified == 0)
        {
            if ((fd >= 0 ? fstat(fd, stat_out) : stat((const char*)(F->names + info->path), stat_out)) == 0)
            {
                info->device = (uint64_t)stat_out->st_dev;
                info->inode = (uint64_t)stat_out->st_ino;
                info->identified = 1;
                *has_stat_out = fd >= 0;
            }
        }
        if (info->identified != 0)
        {
            // The files with #pragma once are entered as they are asked about, each one stat'd by its path once (#3743's
            // list, #4381's table): the ones not entered yet are the ones marked since the last include.
            bool ok = true;
            while (ok && F->once_hashed < F->once_count)
            {
                const uint32_t i = F->once_infos[F->once_hashed];
                FrontFileInfo* const other = F->infos + i;
                if (other->identified == 0)
                {
                    struct stat status;
                    if (stat((const char*)(F->names + other->path), &status) == 0)
                    {
                        other->device = (uint64_t)status.st_dev;
                        other->inode = (uint64_t)status.st_ino;
                        other->identified = 1;
                    }
                }
                if (other->identified != 0)
                {
                    ok = front_once_enter(F, other->device, other->inode, i + 1u);
                }
                F->once_hashed += 1;
            }
            if (ok && F->once_slots != 0)
            {
                bool found = false;
                (void)front_once_find(F->once_table, F->once_slots - 1u, info->device, info->inode, &found);
                seen = found;
            }
        }
    }
    return seen;
}

#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
// ---------------------------------------------------------------------------------------------------------------------
// Layer 5: Sound order-independent per-header preprocessed cache (#3743).
// Records exact external macro dependencies, emitted identifier macro-safety, keyword macro mask, net macro delta
// (UNDEF / LAZY / BODY), include guards, #pragma once, -MD sub-dependencies, and normalized token stream.

static uint32_t front_hblob_push(uint8_t* blob, uint32_t* off_io, uint32_t cap, const void* src, uint32_t bytes, uint32_t align)
{
    const uint32_t start = (*off_io + align - 1u) & ~(align - 1u);
    uint32_t out = UINT32_MAX;
    if ((uint64_t)start + bytes <= cap)
    {
        if (bytes != 0 && src != NULL)
        {
            memcpy(blob + start, src, bytes);
        }
        *off_io = start + bytes;
        out = start;
    }
    return out;
}

// Canonical content hash of an already-materialized FrontMacro (independent of per-unit ident IDs). Pure leaf.
static uint64_t front_hrec_macro_hash_compute(const TapeFront* F, uint32_t m)
{
    uint64_t h = 0;
    const FrontMacro* const mc = F->macros + m;
    if ((mc->flags & BUSTER_FRONT_MACRO_BUILTIN) != 0)
    {
        h = (mc->body >= FRONT_BUILTIN_QUERY || mc->body == FRONT_BUILTIN_HAS_INCLUDE || mc->body == FRONT_BUILTIN_HAS_INCLUDE_NEXT)
              ? (UINT64_C(0xb170000000000001) | ((uint64_t)mc->body << 8))
              : 0u;
    }
    else if ((mc->flags & BUSTER_FRONT_MACRO_LAZY) == 0)
    {
        const uint8_t cflags = mc->flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_VARIADIC | BUSTER_FRONT_MACRO_NAMED_REST);
        const TapeIdents* const idents = &F->tape->idents;
        h = UINT64_C(0x6a09e667f3bcc909) ^ ((uint64_t)cflags << 48) ^ ((uint64_t)mc->parameter_count << 32) ^ (uint64_t)mc->body_count;
        for (uint32_t p = 0; p < mc->parameter_count; p += 1u)
        {
            const uint32_t pid = F->parameter_ids[mc->parameters + p];
            h = tape_cache_hash_bytes(tape_ident_text(idents, pid), tape_ident_length(idents, pid), h);
        }
        const uint32_t b = mc->body;
        for (uint32_t k = 0; k < mc->body_count; k += 1u)
        {
            const uint8_t tk = F->body_kinds[b + k];
            const uint8_t tf = k == 0 ? 0u : (F->body_flags[b + k] & BUSTER_FRONT_TOK_SPACE);
            const uint32_t td = F->body_data[b + k];
            h = _mm_crc32_u64(h, ((uint64_t)tk << 8) | tf);
            if (front_kind_is_name(tk))
            {
                h = tape_cache_hash_bytes(tape_ident_text(idents, td), tape_ident_length(idents, td), h);
            }
            else if (BUSTER_TAPE_KIND_INT(tk) || tk == TAPE_FRONT_PARAMETER || tk == TAPE_FRONT_STRINGIFY)
            {
                h = _mm_crc32_u64(h, td);
            }
            else
            {
                const uint32_t sp = F->body_spell[b + k];
                if (sp != 0)
                {
                    const uint32_t sl = front_spelling_length(F, sp);
                    h = tape_cache_hash_bytes(F->text + sp, sl, h);
                }
                else
                {
                    h = _mm_crc32_u64(h, td);
                }
            }
        }
        h = (h == 0) ? 1u : h;
    }
    return h;
}

static inline uint64_t front_hrec_macro_hash(const TapeFront* F, uint32_t m)
{
    CTapeLaneCache* const cache = F->lane_cache;
    uint64_t h = 0;
    if (__builtin_expect(cache != NULL && m < BUSTER_TAPE_CACHE_MACRO_HASHES && cache->macro_hashes[m].gen == cache->unit_gen, 1))
    {
        h = cache->macro_hashes[m].hash;
    }
    else
    {
        h = front_hrec_macro_hash_compute(F, m);
        if (cache != NULL && m < BUSTER_TAPE_CACHE_MACRO_HASHES && (F->macros[m].flags & BUSTER_FRONT_MACRO_LAZY) == 0)
        {
            cache->macro_hashes[m].hash = h;
            cache->macro_hashes[m].gen = cache->unit_gen;
        }
    }
    return h;
}

static void front_hrec_taint(TapeFront* F, const char* why)
{
    (void)why;
    CTapeLaneCache* const cache = F->lane_cache;
    TapeHeaderRec* const r = cache->hrec;
    if (!r->tainted)
    {
        r->tainted = true;
        uint8_t* const tc = r->whole ? cache->header_whole_taints + r->cache_file : cache->header_taints + r->cache_file;
        if (*tc < 255u)
        {
            *tc += 1u;
        }
    }
    F->hrec_active = false;
}

static inline bool front_hrec_is_written(const TapeHeaderRec* r, uint32_t id)
{
    bool found = false;
    const uint32_t tag = r->rec_gen << 16;
    uint32_t slot = (id * UINT32_C(2654435761)) & (BUSTER_TAPE_HREC_WRITE_HASH_SLOTS - 1u);
    while ((r->write_hash[slot] & UINT32_C(0xffff0000)) == tag)
    {
        if (r->writes[(r->write_hash[slot] & 0xffffu) - 1u].id == id)
        {
            found = true;
            break;
        }
        slot = (slot + 1u) & (BUSTER_TAPE_HREC_WRITE_HASH_SLOTS - 1u);
    }
    return found;
}

static void front_hrec_dep_add(TapeFront* F, const uint8_t* name, uint32_t len, uint64_t expected_hash, uint8_t exact)
{
    CTapeLaneCache* const cache = F->lane_cache;
    TapeHeaderRec* const r = cache->hrec;
    if (!r->tainted && len != 0 && len <= BUSTER_TAPE_IDENT_LENGTH_MAX)
    {
        const __m256i first32 = tape_ident_first32(name, len);
        const __m128i key = _mm256_castsi256_si128(first32);
        const uint32_t nhash = tape_ident_name_hash(first32, name, len);
        const uint32_t tag = r->rec_gen << 16;
        uint32_t slot = nhash & (BUSTER_TAPE_HREC_DEP_HASH_SLOTS - 1u);
        bool found = false;
        while ((r->dep_hash[slot] & UINT32_C(0xffff0000)) == tag)
        {
            const uint32_t idx = (r->dep_hash[slot] & 0xffffu) - 1u;
            if (r->deps[idx].name_hash == nhash && r->deps[idx].name_len == len &&
                _mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)r->deps[idx].name16)) == 0 &&
                (len <= 16u || memcmp(cache->names + r->deps[idx].name_off + 16u, name + 16u, len - 16u) == 0))
            {
                found = true;
                if (exact != 0 && r->deps[idx].exact == 0)
                {
                    r->deps[idx].exact = 1u;
                    r->deps[idx].expected_hash = expected_hash;
                }
                break;
            }
            slot = (slot + 1u) & (BUSTER_TAPE_HREC_DEP_HASH_SLOTS - 1u);
        }
        if (!found)
        {
            if (r->dep_count < BUSTER_TAPE_HREC_DEPS_MAX)
            {
                uint16_t nsym = 0u;
                const uint32_t noff = tape_cache_name_intern_sym_hashed(cache, name, len, nhash, key, &nsym);
                if (noff != UINT32_MAX)
                {
                    const uint32_t idx = r->dep_count;
                    r->deps[idx] = (TapeHeaderDep){
                        .expected_hash = expected_hash,
                        .name_hash = nhash,
                        .name_off = noff,
                        .name_len = (uint16_t)len,
                        .name_sym = nsym,
                        .exact = exact,
                        .flags = (uint8_t)(F->predef_active != 0 && len >= 2u && name[0] == '_' && front_predef_may_exist(F, name, len)),
                        .pad = 0u,
                    };
                    _mm_storeu_si128((__m128i*)r->deps[idx].name16, key);
                    r->dep_count = idx + 1u;
                    r->dep_hash[slot] = tag | (idx + 1u);
                }
                else
                {
                    front_hrec_taint(F, "dep_name_cap");
                }
            }
            else
            {
                front_hrec_taint(F, "dep_cap");
            }
        }
    }
}

static void front_hrec_write(TapeFront* F, uint32_t id, uint32_t old_m, uint32_t new_m)
{
    TapeHeaderRec* const r = F->lane_cache->hrec;
    if (!r->tainted && id != 0)
    {
        const uint32_t tag = r->rec_gen << 16;
        uint32_t slot = (id * UINT32_C(2654435761)) & (BUSTER_TAPE_HREC_WRITE_HASH_SLOTS - 1u);
        bool found = false;
        while ((r->write_hash[slot] & UINT32_C(0xffff0000)) == tag)
        {
            if (r->writes[(r->write_hash[slot] & 0xffffu) - 1u].id == id)
            {
                found = true;
                break;
            }
            slot = (slot + 1u) & (BUSTER_TAPE_HREC_WRITE_HASH_SLOTS - 1u);
        }
        if (!found)
        {
            if (r->write_count < BUSTER_TAPE_HREC_WRITES_MAX)
            {
                const uint32_t idx = r->write_count;
                r->writes[idx] = (TapeHeaderRecWrite){
                    .id = id,
                    .was_existing = (uint8_t)(old_m != 0),
                    .undef_first = (uint8_t)(new_m == 0),
                };
                r->write_count = idx + 1u;
                r->write_hash[slot] = tag | (idx + 1u);
            }
            else
            {
                front_hrec_taint(F, "write_cap");
            }
        }
    }
}

static void front_hrec_read_exact(TapeFront* F, uint32_t id, uint32_t m)
{
    TapeHeaderRec* const r = F->lane_cache->hrec;
    if (!r->tainted && id != 0 && m != 0 && !front_hrec_is_written(r, id))
    {
        const uint64_t h = front_hrec_macro_hash(F, m);
        if (h == 0)
        {
            front_hrec_taint(F, "macro_hash_zero");
        }
        else
        {
            const TapeIdents* const idents = &F->tape->idents;
            front_hrec_dep_add(F, (const uint8_t*)tape_ident_text(idents, id), tape_ident_length(idents, id), h, 1u);
        }
    }
}

static void front_hrec_read_exist_id(TapeFront* F, uint32_t id, bool defined)
{
    TapeHeaderRec* const r = F->lane_cache->hrec;
    if (!r->tainted && id != 0 && !front_hrec_is_written(r, id))
    {
        const TapeIdents* const idents = &F->tape->idents;
        front_hrec_dep_add(F, (const uint8_t*)tape_ident_text(idents, id), tape_ident_length(idents, id), defined ? 1u : 0u, 0u);
    }
}

static void front_hrec_read_exist_str(TapeFront* F, const uint8_t* name, uint32_t len, uint32_t id, bool defined)
{
    TapeHeaderRec* const r = F->lane_cache->hrec;
    if (!r->tainted && len != 0 && (id == 0 || !front_hrec_is_written(r, id)))
    {
        front_hrec_dep_add(F, name, len, defined ? 1u : 0u, 0u);
    }
}

// A name that a # or ## takes (#4686): what it was looked up as on its way there (an argument's pre-expansion) never
// reaches the tape, where an emitted identifier's test would see it, so the record holds only where it is again what
// it is here: no macro, or this macro.
static __attribute__((noinline, cold)) void front_hrec_note_consumed(TapeFront* F, const FrontTok* tok)
{
    if ((tok->kind == TAPE_IDENT || tok->kind == TAPE_FRONT_MACRO) && tok->data != 0)
    {
        const uint32_t m = front_macro_of(F, tok->data);
        if (m != 0)
        {
            front_hrec_read_exact(F, tok->data, m);
        }
        else
        {
            front_hrec_read_exist_id(F, tok->data, false);
        }
    }
}

static void front_hrec_note_lexed_names(TapeFront* F, uint32_t name_tokens)
{
    TapeHeaderRec* const r = F->lane_cache->hrec;
    if (!r->tainted)
    {
        const uint8_t* const text = F->text;
        const uint32_t* const names = F->name_places;
        const TapeIdents* const idents = &F->tape->idents;
        for (uint32_t i = 0; i < name_tokens && !r->tainted; i += 1u)
        {
            const uint32_t s = names[i * 2u];
            const uint32_t l = names[i * 2u + 1u] - s;
            const TapeSlot* const slot = tape_ident_find_slot(idents, text + s, l);
            if (slot != NULL)
            {
                if ((slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0)
                {
                    const uint32_t m = front_macro_of(F, slot->id);
                    if (m != 0 && (F->macros[m].flags & BUSTER_FRONT_MACRO_SIMPLE) != 0)
                    {
                        front_hrec_read_exact(F, slot->id, m);
                    }
                }
                else if (slot->id <= F->keyword_count && slot->id < 256u)
                {
                    r->kw_used_bits[slot->id >> 6] |= UINT64_C(1) << (slot->id & 63u);
                }
            }
        }
    }
}

static uint32_t front_hrec_ident_add(const TapeFront* F, CTapeLaneCache* cache, TapeHeaderIdent* idents_out, uint32_t* count_io, uint32_t orig_id, uint8_t flags_add)
{
    uint32_t local = UINT32_MAX;
    uint32_t* const htab = cache->hrec_ident_hash;
    uint32_t* const rev = cache->hrec_id_map;
    const uint32_t tag = cache->hrec_ident_gen << 16;
    uint32_t slot = (orig_id * UINT32_C(2654435761)) & 8191u;
    while ((htab[slot] & UINT32_C(0xffff0000)) == tag)
    {
        const uint32_t idx = (htab[slot] & 0xffffu) - 1u;
        if (rev[idx] == orig_id)
        {
            local = idx;
            idents_out[idx].flags |= flags_add;
            break;
        }
        slot = (slot + 1u) & 8191u;
    }
    if (local == UINT32_MAX && *count_io < BUSTER_TAPE_HREC_IDENTS_MAX)
    {
        const TapeIdents* const tids = &F->tape->idents;
        const uint8_t* const ntxt = (const uint8_t*)tape_ident_text(tids, orig_id);
        const uint32_t len = tape_ident_length(tids, orig_id);
        const __m256i first32 = tape_ident_first32(ntxt, len);
        const __m128i key = _mm256_castsi256_si128(first32);
        const uint32_t nhash = tape_ident_name_hash(first32, ntxt, len);
        uint16_t nsym = 0u;
        const uint32_t noff = tape_cache_name_intern_sym_hashed(cache, ntxt, len, nhash, key, &nsym);
        if (noff != UINT32_MAX)
        {
            local = *count_io;
            *count_io = local + 1u;
            rev[local] = orig_id;
            htab[slot] = tag | (local + 1u);
            const uint8_t predef_flag = (F->predef_active != 0 && len >= 2u && ntxt[0] == '_' && front_predef_may_exist(F, ntxt, len)) ? BUSTER_HIDENT_MAY_PREDEF : 0u;
            idents_out[local] = (TapeHeaderIdent){
                .name_hash = nhash,
                .name_off = noff,
                .name_len = (uint16_t)len,
                .name_sym = nsym,
                .flags = (uint8_t)(flags_add | predef_flag),
                .pad = { 0, 0, 0 },
            };
            _mm_storeu_si128((__m128i*)idents_out[local].name16, key);
        }
    }
    return local;
}

static uint32_t front_header_sub_info(TapeFront* F, CTapeLaneCache* cache, uint32_t cf_idx, uint8_t system)
{
    uint32_t info_idx = UINT32_MAX;
    const uint64_t mapped = cache->unit_cf_to_info[cf_idx];
    if (__builtin_expect((uint32_t)(mapped >> 32) == cache->unit_gen, 1))
    {
        info_idx = (uint32_t)mapped;
    }
    else
    {
        const TapeCacheFile* const cf = cache->files + cf_idx;
        const uint8_t* const cpath = cache->names + cf->path_off;
        info_idx = front_info_find(F, cpath, cf->path_len);
        if (info_idx == UINT32_MAX)
        {
            info_idx = front_info_add(F, cpath, cf->path_len, cf->directory, cf->name_offset, system != 0);
            if (info_idx != UINT32_MAX)
            {
                if (cf->loaded != 0)
                {
                    F->infos[info_idx].text = cf->text_offset;
                    F->infos[info_idx].text_length = cf->text_length;
                    F->infos[info_idx].loaded = 1;
                }
                if (cf->device != 0 || cf->inode != 0)
                {
                    F->infos[info_idx].device = cf->device;
                    F->infos[info_idx].inode = cf->inode;
                    F->infos[info_idx].identified = 1;
                }
                if (info_idx < 512u)
                {
                    F->info_to_cache[info_idx] = cf_idx + 1u;
                }
            }
        }
        if (info_idx != UINT32_MAX)
        {
            cache->unit_cf_to_info[cf_idx] = ((uint64_t)cache->unit_gen << 32) | info_idx;
        }
    }
    return info_idx;
}

static inline bool front_cond_sig_pack(const TapeFront* F, const FrontFile* file, uint32_t* out_sig)
{
    const uint32_t cdepth = F->conditional_count - file->conditional_base;
    bool ok = cdepth <= 15u && file->line_fixed == 0 && file->presumed == 0;
    if (ok)
    {
        uint32_t else_bits = 0;
        for (uint32_t i = 0; i < cdepth; i += 1u)
        {
            else_bits |= (uint32_t)(F->conditionals[file->conditional_base + i].else_seen != 0) << i;
        }
        uint32_t gdepth = 0;
        if (file->guard_state == BUSTER_FRONT_GUARD_OPEN)
        {
            const uint32_t gd = file->guard_depth - file->conditional_base;
            ok = gd <= 15u;
            gdepth = gd & 15u;
        }
        *out_sig = (cdepth & 15u) | (else_bits << 4) | ((uint32_t)(file->guard_state & 3u) << 20) | (gdepth << 22);
    }
    return ok;
}

static inline uint32_t front_skip_ws_offset(const uint8_t* start, const uint8_t* cur, const uint8_t* end)
{
    const uint8_t* p = cur;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
    {
        p += 1;
    }
    return (uint32_t)(p - start);
}

static inline bool front_at_immediate_include(TapeFront* F)
{
    FrontFile* const file = F->files + (F->file_depth - 1u);
    const uint8_t* p = file->cursor.cur;
    const uint8_t* const end = file->cursor.end;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
    {
        p += 1;
    }
    bool is_inc = false;
    if (p < end && *p == '#')
    {
        const uint8_t* q = p + 1;
        while (q < end && (*q == ' ' || *q == '\t'))
        {
            q += 1;
        }
        if (q + 7 <= end && memcmp(q, "include", 7) == 0 && (q + 7 == end || q[7] == ' ' || q[7] == '\t' || q[7] == '"' || q[7] == '<' || q[7] == '_'))
        {
            file->cursor.cur = p;
            F->pending = FRONT_STOP_DIRECTIVE;
            is_inc = true;
        }
    }
    return is_inc;
}

static void front_header_rec_begin_slice(TapeFront* F, bool whole)
{
    CTapeLaneCache* const cache = F->lane_cache;
    if (cache != NULL && cache->hrec != NULL && !F->hrec_active && F->raw.count == 0 && !F->bailed &&
        F->file_depth > 1u && cache->header_count < BUSTER_TAPE_CACHE_HEADERS_MAX)
    {
        const FrontFile* const file = F->files + (F->file_depth - 1u);
        const uint32_t info_index = file->info;
        uint32_t cond_sig = 0;
        const uint32_t start_off = front_skip_ws_offset(file->cursor.start, file->cursor.cur, file->cursor.end);
        if (info_index < 512u && F->info_to_cache[info_index] != 0 &&
            start_off < (uint32_t)(file->cursor.end - file->cursor.start) &&
            front_cond_sig_pack(F, file, &cond_sig))
        {
            const uint32_t cf_idx = F->info_to_cache[info_index] - 1u;
            const FrontFileInfo* const info = F->infos + info_index;
            const uint8_t taints = whole ? cache->header_whole_taints[cf_idx] : cache->header_taints[cf_idx];
            if (taints < 2u && info->loaded != 0 && info->text >= BUSTER_TAPE_CACHE_TEXT_START && info->text < BUSTER_TAPE_CACHE_TEXT_END)
            {
                uint32_t variants = 0;
                const uint32_t bkt = tape_cache_slice_bucket(cf_idx, start_off, cond_sig);
                for (uint32_t cur = cache->header_slice_head[bkt]; cur != 0; cur = cache->header_next[cur - 1u])
                {
                    const TapeHeaderEntry* const ce = cache->headers + (cur - 1u);
                    if (ce->cache_file == cf_idx && ce->start_offset == start_off && ce->start_cond_sig == cond_sig && ce->system == info->system)
                    {
                        variants += 1u;
                    }
                }
                if (variants < BUSTER_TAPE_CACHE_HEADER_VARIANTS)
                {
                    TapeHeaderRec* const r = cache->hrec;
                    r->cache_file = cf_idx;
                    r->root_info = info_index;
                    r->depth = F->file_depth;
                    r->start_offset = start_off;
                    r->start_cond_sig = cond_sig;
                    r->start_tok = F->tape->count;
                    r->start_num = F->tape->number_count;
                    r->start_str = F->tape->string_count;
                    r->start_str_bytes = F->tape->string_bytes_used;
                    r->start_dep = F->dependency_count;
                    r->start_diag_depth = F->diagnostic_depth;
                    r->start_bytes = F->bytes_included;
                    r->root_dir_way = info->directory;
                    r->system = info->system;
                    r->tainted = false;
                    r->whole = whole;
                    r->has_include_next = false;
                    memset(r->kw_used_bits, 0, sizeof(r->kw_used_bits));
                    r->rec_gen += 1u;
                    if (__builtin_expect((r->rec_gen & 0xffffu) == 0u, 0))
                    {
                        memset(r->dep_hash, 0, sizeof(r->dep_hash));
                        memset(r->write_hash, 0, sizeof(r->write_hash));
                        r->rec_gen = 1u;
                    }
                    r->dep_count = 0;
                    r->write_count = 0;
                    r->sub_count = 1u;
                    r->sub_infos[0] = info_index;
                    r->sub_guards[0] = 0;
                    F->hrec_active = true;
                }
            }
        }
    }
}

static uint32_t front_hrec_map_str(const Tape* tape, uint32_t start_str, uint32_t s_idx, uint32_t* ext_ids, uint32_t* ext_count, uint32_t* ext_bytes, bool allow_add)
{
    uint32_t mapped = UINT32_MAX;
    if (s_idx >= start_str && s_idx < tape->string_count)
    {
        mapped = s_idx - start_str;
    }
    else if (s_idx < start_str && s_idx < tape->string_count)
    {
        const uint32_t base = tape->string_count - start_str;
        for (uint32_t k = 0; k < *ext_count; k += 1u)
        {
            if (ext_ids[k] == s_idx)
            {
                mapped = base + k;
                break;
            }
        }
        if (mapped == UINT32_MAX && allow_add && *ext_count < 128u)
        {
            const TapeString orig = tape->strings[s_idx];
            const uint32_t blen = orig.length + (orig.prefix != 0 ? 4u : 1u);
            if ((uint64_t)orig.offset + blen <= tape->string_bytes_used)
            {
                const uint32_t k = *ext_count;
                ext_ids[k] = s_idx;
                *ext_count = k + 1u;
                *ext_bytes += blen;
                mapped = base + k;
            }
        }
    }
    return mapped;
}

static uint32_t front_hrec_map_num(const Tape* tape, uint32_t start_num, uint32_t start_str, uint32_t n_idx,
                                   uint32_t* ext_num_ids, uint32_t* ext_num_count,
                                   uint32_t* ext_str_ids, uint32_t* ext_str_count, uint32_t* ext_str_bytes, bool allow_add)
{
    uint32_t mapped = UINT32_MAX;
    if (n_idx >= start_num && n_idx < tape->number_count)
    {
        mapped = n_idx - start_num;
    }
    else if (n_idx < start_num && n_idx < tape->number_count)
    {
        const uint32_t base = tape->number_count - start_num;
        for (uint32_t k = 0; k < *ext_num_count; k += 1u)
        {
            if (ext_num_ids[k] == n_idx)
            {
                mapped = base + k;
                break;
            }
        }
        if (mapped == UINT32_MAX && allow_add && *ext_num_count < 128u)
        {
            const TapeNumber orig = tape->numbers[n_idx];
            bool str_ok = true;
            if (BUSTER_TAPE_NUMBER_SPELLED(orig.type))
            {
                str_ok = front_hrec_map_str(tape, start_str, orig.text, ext_str_ids, ext_str_count, ext_str_bytes, true) != UINT32_MAX;
            }
            if (str_ok)
            {
                const uint32_t k = *ext_num_count;
                ext_num_ids[k] = n_idx;
                *ext_num_count = k + 1u;
                mapped = base + k;
            }
        }
    }
    return mapped;
}

static uint32_t front_header_rec_commit(TapeFront* F, uint8_t end_kind, uint32_t end_off)
{
    CTapeLaneCache* const cache = F->lane_cache;
    TapeHeaderRec* const r = cache->hrec;
    Tape* const tape = F->tape;
    const char* fail_why = "pre";
    uint32_t committed_eidx = UINT32_MAX;
    uint32_t end_cond_sig = 0;
    uint32_t end_guard_orig = 0;
    bool ok = !r->tainted && !F->bailed && F->diagnostic_depth == r->start_diag_depth &&
              cache->header_count < BUSTER_TAPE_CACHE_HEADERS_MAX &&
              tape->count >= r->start_tok && tape->count - r->start_tok <= BUSTER_TAPE_HREC_TOKS_MAX &&
              tape->number_count >= r->start_num && tape->string_count >= r->start_str &&
              tape->string_bytes_used >= r->start_str_bytes && F->dependency_count >= r->start_dep;
    if (ok && end_kind == BUSTER_TAPE_HEND_INCLUDE)
    {
        const FrontFile* const top = F->files + (F->file_depth - 1u);
        ok = front_cond_sig_pack(F, top, &end_cond_sig);
        if (!ok) { fail_why = "end_cond"; }
        if (ok && (top->guard_state == BUSTER_FRONT_GUARD_OPEN || top->guard_state == BUSTER_FRONT_GUARD_CLOSED))
        {
            end_guard_orig = top->guard_candidate;
        }
    }
    if (ok)
    {
        const uint32_t tok_count = tape->count - r->start_tok;
        const uint32_t num_count = tape->number_count - r->start_num;
        const uint32_t str_count = tape->string_count - r->start_str;
        const uint32_t str_bytes_len = tape->string_bytes_used - r->start_str_bytes;
        const uint32_t sub_dep_count = F->collecting ? (F->dependency_count - r->start_dep) : 0u;
        uint32_t ext_str_ids[128];
        uint32_t ext_str_count = 0;
        uint32_t ext_str_bytes = 0;
        uint32_t ext_num_ids[128];
        uint32_t ext_num_count = 0;
        // Pre-validate numbers (collect any external LDOUBLE string refs).
        for (uint32_t i = 0; ok && i < num_count; i += 1u)
        {
            const TapeNumber num = tape->numbers[r->start_num + i];
            if (BUSTER_TAPE_NUMBER_SPELLED(num.type))
            {
                ok = front_hrec_map_str(tape, r->start_str, num.text, ext_str_ids, &ext_str_count, &ext_str_bytes, true) != UINT32_MAX;
                if (!ok) { fail_why = "num_ldbl"; }
            }
        }
        // Pre-scan emitted tokens for any external TAPE_STRING / TAPE_NUMBER (e.g. macro defined before header).
        for (uint32_t i = 0; ok && i < tok_count; i += 1u)
        {
            const uint8_t k = tape->kinds[r->start_tok + i];
            const uint32_t d = tape->data[r->start_tok + i];
            if (k == TAPE_STRING && d < r->start_str)
            {
                ok = front_hrec_map_str(tape, r->start_str, d, ext_str_ids, &ext_str_count, &ext_str_bytes, true) != UINT32_MAX;
                if (!ok) { fail_why = "tok_str_ext"; }
            }
            else if (k == TAPE_NUMBER && d < r->start_num)
            {
                ok = front_hrec_map_num(tape, r->start_num, r->start_str, d, ext_num_ids, &ext_num_count, ext_str_ids, &ext_str_count, &ext_str_bytes, true) != UINT32_MAX;
                if (!ok) { fail_why = "tok_num_ext"; }
            }
        }
        // Pre-size macro bodies & params across final writes and collect any external body strings/numbers.
        uint32_t body_tok_total = 0;
        uint32_t param_id_total = 0;
        for (uint32_t i = 0; ok && i < r->write_count; i += 1u)
        {
            const uint32_t m = front_macro_of(F, r->writes[i].id);
            if (m != 0)
            {
                const FrontMacro* const mc = F->macros + m;
                if ((mc->flags & BUSTER_FRONT_MACRO_BUILTIN) != 0)
                {
                    ok = false;
                    fail_why = "write_builtin";
                }
                else if ((mc->flags & BUSTER_FRONT_MACRO_LAZY) != 0)
                {
                    ok = mc->body >= BUSTER_TAPE_CACHE_TEXT_START && mc->body < cache->text_pool_used;
                    if (!ok) { fail_why = "write_lazy_pool"; }
                }
                else
                {
                    for (uint32_t k = 0; ok && k < mc->body_count; k += 1u)
                    {
                        const uint8_t bk = F->body_kinds[mc->body + k];
                        const uint32_t bd = F->body_data[mc->body + k];
                        if (bk == TAPE_STRING && bd < r->start_str)
                        {
                            ok = front_hrec_map_str(tape, r->start_str, bd, ext_str_ids, &ext_str_count, &ext_str_bytes, true) != UINT32_MAX;
                            if (!ok) { fail_why = "op_body_str_ext"; }
                        }
                        else if (bk == TAPE_NUMBER && bd < r->start_num)
                        {
                            ok = front_hrec_map_num(tape, r->start_num, r->start_str, bd, ext_num_ids, &ext_num_count, ext_str_ids, &ext_str_count, &ext_str_bytes, true) != UINT32_MAX;
                            if (!ok) { fail_why = "op_body_num_ext"; }
                        }
                    }
                    body_tok_total += mc->body_count;
                    param_id_total += mc->parameter_count;
                }
            }
        }
        const uint32_t total_num_count = num_count + ext_num_count;
        const uint32_t total_str_count = str_count + ext_str_count;
        const uint32_t total_str_bytes = str_bytes_len + ext_str_bytes;
        if (ok && cache->blob_used + 4096u < cache->blob_cap)
        {
            const uint64_t blob_base = (cache->blob_used + 63u) & ~UINT64_C(63);
            uint8_t* const blob = cache->blob_pool + blob_base;
            const uint32_t blob_cap = (uint32_t)((cache->blob_cap - blob_base) < UINT32_MAX ? (cache->blob_cap - blob_base) : UINT32_MAX);
            uint32_t boff = 0;

            cache->hrec_ident_gen += 1u;
            if (__builtin_expect((cache->hrec_ident_gen & 0xffffu) == 0u, 0))
            {
                memset(cache->hrec_ident_hash, 0, UINT64_C(8192) * sizeof(uint32_t));
                cache->hrec_ident_gen = 1u;
            }
            uint32_t ident_count = 0;
            const uint32_t idents_reserve = BUSTER_TAPE_HREC_IDENTS_MAX;
            // Partition deps into: [0..pos_dep_count) = positive + predef deps (positive first),
            // [pos_dep_count..dep_count) = pure negative non-predef deps for 8-wide AVX-512 bloom scanning.
            uint32_t pos_dep_count = 0u;
            if (r->dep_count != 0u)
            {
                uint32_t wr = 0u;
                for (uint32_t di = 0u; di < r->dep_count; di += 1u)
                {
                    if (r->deps[di].expected_hash != 0u)
                    {
                        if (di != wr)
                        {
                            const TapeHeaderDep tmp = r->deps[wr];
                            r->deps[wr] = r->deps[di];
                            r->deps[di] = tmp;
                        }
                        wr += 1u;
                    }
                }
                for (uint32_t di = wr; di < r->dep_count; di += 1u)
                {
                    if (r->deps[di].flags != 0u)
                    {
                        if (di != wr)
                        {
                            const TapeHeaderDep tmp = r->deps[wr];
                            r->deps[wr] = r->deps[di];
                            r->deps[di] = tmp;
                        }
                        wr += 1u;
                    }
                }
                pos_dep_count = wr;
            }
            uint64_t req_bloom256[4] = { 0u, 0u, 0u, 0u };
            for (uint32_t di = 0u; di < pos_dep_count; di += 1u)
            {
                if (r->deps[di].expected_hash != 0u && r->deps[di].flags == 0u)
                {
                    const uint32_t h = r->deps[di].name_hash;
                    const uint32_t c0 = h & 255u;
                    const uint32_t c1 = (h >> 8) & 255u;
                    req_bloom256[c0 >> 6] |= UINT64_C(1) << (c0 & 63u);
                    req_bloom256[c1 >> 6] |= UINT64_C(1) << (c1 & 63u);
                }
            }
            const uint32_t neg_dep_count = r->dep_count - pos_dep_count;
            const uint32_t deps_off = r->dep_count != 0 ? front_hblob_push(blob, &boff, blob_cap, r->deps, r->dep_count * (uint32_t)sizeof(TapeHeaderDep), 8u) : 0u;
            const uint32_t neg_hashes_off = neg_dep_count != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, neg_dep_count * 4u, 16u) : 0u;
            const uint32_t sub_files_off = r->sub_count != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, r->sub_count * (uint32_t)sizeof(TapeHeaderSubFile), 8u) : 0u;
            const uint32_t sub_deps_off = sub_dep_count != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, sub_dep_count * (uint32_t)sizeof(TapeHeaderSubDep), 4u) : 0u;
            const uint32_t ops_off = r->write_count != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, r->write_count * (uint32_t)sizeof(TapeHeaderMacroOp), 8u) : 0u;
            const uint32_t body_kinds_off = body_tok_total != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, body_tok_total, 8u) : 0u;
            const uint32_t body_flags_off = body_tok_total != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, body_tok_total, 8u) : 0u;
            const uint32_t body_data_off = body_tok_total != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, body_tok_total * 4u, 8u) : 0u;
            const uint32_t body_spell_off = body_tok_total != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, body_tok_total * 4u, 8u) : 0u;
            const uint32_t param_ids_off = param_id_total != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, param_id_total * 4u, 8u) : 0u;
            const uint32_t tok_kinds_off = tok_count != 0 ? front_hblob_push(blob, &boff, blob_cap, tape->kinds + r->start_tok, tok_count, 16u) : 0u;
            const uint32_t tok_data_off = tok_count != 0 ? front_hblob_push(blob, &boff, blob_cap, tape->data + r->start_tok, tok_count * 4u, 16u) : 0u;
            const uint32_t numbers_off = total_num_count != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, total_num_count * (uint32_t)sizeof(TapeNumber), 8u) : 0u;
            const uint32_t strings_off = total_str_count != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, total_str_count * (uint32_t)sizeof(TapeString), 8u) : 0u;
            const uint32_t string_bytes_off = total_str_bytes != 0 ? front_hblob_push(blob, &boff, blob_cap, NULL, total_str_bytes, 16u) : 0u;
            const uint32_t idents_off = front_hblob_push(blob, &boff, blob_cap, NULL, 0u, 8u);
            ok = deps_off != UINT32_MAX && neg_hashes_off != UINT32_MAX && sub_files_off != UINT32_MAX && sub_deps_off != UINT32_MAX && ops_off != UINT32_MAX &&
                 body_kinds_off != UINT32_MAX && body_flags_off != UINT32_MAX && body_data_off != UINT32_MAX && body_spell_off != UINT32_MAX &&
                 param_ids_off != UINT32_MAX && tok_kinds_off != UINT32_MAX && tok_data_off != UINT32_MAX &&
                 numbers_off != UINT32_MAX && strings_off != UINT32_MAX && string_bytes_off != UINT32_MAX &&
                 idents_off != UINT32_MAX && (uint64_t)idents_off + (uint64_t)idents_reserve * sizeof(TapeHeaderIdent) <= blob_cap;
            if (!ok) { fail_why = "blob_cap"; }
            if (ok && neg_dep_count != 0u)
            {
                uint32_t* const nh_out = (uint32_t*)(blob + neg_hashes_off);
                for (uint32_t k = 0u; k < neg_dep_count; k += 1u)
                {
                    nh_out[k] = r->deps[pos_dep_count + k].name_hash;
                }
            }
            if (ok)
            {
                TapeHeaderIdent* const idents_out = (TapeHeaderIdent*)(blob + idents_off);
                // 1. Sub-files (guards + #pragma once).
                TapeHeaderSubFile* const sfs = (TapeHeaderSubFile*)(blob + sub_files_off);
                for (uint32_t s = 0; ok && s < r->sub_count; s += 1u)
                {
                    const uint32_t info_i = r->sub_infos[s];
                    const uint32_t cf_p1 = info_i < 512u ? F->info_to_cache[info_i] : 0u;
                    ok = cf_p1 != 0;
                    if (!ok) { fail_why = "sub_cf"; }
                    if (ok)
                    {
                        uint32_t glocal = UINT32_MAX;
                        const uint32_t gid = end_kind == BUSTER_TAPE_HEND_EOF ? (r->sub_guards[s] != 0 ? r->sub_guards[s] : F->infos[info_i].guard) : 0u;
                        if (gid != 0)
                        {
                            glocal = front_hrec_ident_add(F, cache, idents_out, &ident_count, gid, BUSTER_HIDENT_OP_NEED);
                            ok = glocal != UINT32_MAX;
                            if (!ok) { fail_why = "sub_guard_id"; }
                        }
                        sfs[s] = (TapeHeaderSubFile){
                            .cache_file = cf_p1 - 1u,
                            .guard_local_id = glocal,
                            .system = F->infos[info_i].system,
                            .once = F->infos[info_i].once,
                        };
                    }
                }
                // 2. -MD sub-dependencies.
                if (ok && sub_dep_count != 0)
                {
                    TapeHeaderSubDep* const sdeps = (TapeHeaderSubDep*)(blob + sub_deps_off);
                    for (uint32_t d = 0; ok && d < sub_dep_count; d += 1u)
                    {
                        const FrontDependency* const fd = F->dependencies + (r->start_dep + d);
                        const uint32_t cf = tape_cache_file_find_by_path(cache, F->names + fd->path, fd->length);
                        ok = cf != UINT32_MAX;
                        if (!ok) { fail_why = "sdep_cf"; }
                        if (ok)
                        {
                            sdeps[d] = (TapeHeaderSubDep){ .cache_file = cf, .system = fd->system };
                        }
                    }
                }
                // 3. Copy & normalize numbers and strings (including external strings/numbers).
                if (ok && total_num_count != 0)
                {
                    TapeNumber* const nout = (TapeNumber*)(blob + numbers_off);
                    if (num_count != 0)
                    {
                        memcpy(nout, tape->numbers + r->start_num, (size_t)num_count * sizeof(TapeNumber));
                    }
                    for (uint32_t k = 0; k < ext_num_count; k += 1u)
                    {
                        nout[num_count + k] = tape->numbers[ext_num_ids[k]];
                    }
                    for (uint32_t i = 0; ok && i < total_num_count; i += 1u)
                    {
                        const uint32_t nt = nout[i].text;
                        if (nout[i].type == TAPE_NUMBER_LDOUBLE)
                        {
                            const uint32_t ms = front_hrec_map_str(tape, r->start_str, nt, ext_str_ids, &ext_str_count, &ext_str_bytes, false);
                            ok = ms != UINT32_MAX;
                            if (!ok) { fail_why = "num_ldbl_map"; }
                            nout[i].text = ms;
                        }
                        else if (nt != 0 && nt != BUSTER_TAPE_NUMBER_NULL_CHAR && nt != BUSTER_TAPE_NUMBER_BIT_PATTERN && nt != BUSTER_TAPE_NUMBER_CHAR &&
                                 !(nt >= BUSTER_TAPE_CACHE_TEXT_START && nt < cache->text_pool_used))
                        {
                            if (nout[i].type == TAPE_NUMBER_UINT && nout[i].bits > UINT64_C(0x7fffffff))
                            {
                                const uint32_t sl = front_spelling_length(F, nt);
                                const uint32_t poff = sl != 0 && sl <= 64u ? tape_cache_text_pool_add(cache, F->text + nt, sl) : 0u;
                                ok = poff != 0;
                                if (!ok) { fail_why = "num_uint_pool"; }
                                nout[i].text = poff;
                            }
                            else
                            {
                                nout[i].text = 0u;
                            }
                        }
                    }
                }
                if (ok && total_str_count != 0)
                {
                    TapeString* const sout = (TapeString*)(blob + strings_off);
                    uint8_t* const sbytes = blob + string_bytes_off;
                    if (str_count != 0)
                    {
                        memcpy(sout, tape->strings + r->start_str, (size_t)str_count * sizeof(TapeString));
                        for (uint32_t s = 0; ok && s < str_count; s += 1u)
                        {
                            ok = sout[s].offset >= r->start_str_bytes;
                            if (!ok) { fail_why = "str_off"; }
                            if (ok)
                            {
                                sout[s].offset -= r->start_str_bytes;
                            }
                        }
                    }
                    if (ok && str_bytes_len != 0)
                    {
                        memcpy(sbytes, tape->string_bytes + r->start_str_bytes, str_bytes_len);
                    }
                    uint32_t cur_sb = str_bytes_len;
                    for (uint32_t k = 0; ok && k < ext_str_count; k += 1u)
                    {
                        const TapeString orig = tape->strings[ext_str_ids[k]];
                        const uint32_t blen = orig.length + (orig.prefix != 0 ? 4u : 1u);
                        memcpy(sbytes + cur_sb, tape->string_bytes + orig.offset, blen);
                        sout[str_count + k] = (TapeString){
                            .offset = cur_sb,
                            .length = orig.length,
                            .prefix = orig.prefix,
                            .flags = orig.flags,
                        };
                        cur_sb += blen;
                    }
                }
                // 4. Normalize emitted token stream.
                if (ok && tok_count != 0)
                {
                    const uint8_t* const tk = blob + tok_kinds_off;
                    uint32_t* const td = (uint32_t*)(blob + tok_data_off);
                    for (uint32_t i = 0; ok && i < tok_count; i += 1u)
                    {
                        const uint8_t k = tk[i];
                        if (k == TAPE_IDENT)
                        {
                            const uint32_t lid = front_hrec_ident_add(F, cache, idents_out, &ident_count, td[i], 1u);
                            ok = lid != UINT32_MAX;
                            if (!ok) { fail_why = "tok_ident"; }
                            td[i] = lid;
                        }
                        else if (k == TAPE_NUMBER)
                        {
                            const uint32_t mn = front_hrec_map_num(tape, r->start_num, r->start_str, td[i], ext_num_ids, &ext_num_count, ext_str_ids, &ext_str_count, &ext_str_bytes, false);
                            ok = mn != UINT32_MAX;
                            if (!ok) { fail_why = "tok_num"; }
                            td[i] = mn;
                        }
                        else if (k == TAPE_STRING)
                        {
                            const uint32_t ms = front_hrec_map_str(tape, r->start_str, td[i], ext_str_ids, &ext_str_count, &ext_str_bytes, false);
                            ok = ms != UINT32_MAX;
                            if (!ok) { fail_why = "tok_str"; }
                            td[i] = ms;
                        }
                        else if (k > TAPE_KW_LAST && k != TAPE_INT_PATTERN && k != TAPE_CHAR)
                        {
                            ok = false;
                            fail_why = "tok_special";
                        }
                    }
                }
                // 5. Serialize net macro mutations.
                if (ok && r->write_count != 0)
                {
                    TapeHeaderMacroOp* const ops_out = (TapeHeaderMacroOp*)(blob + ops_off);
                    uint8_t* const bk_out = body_tok_total != 0 ? blob + body_kinds_off : NULL;
                    uint8_t* const bf_out = body_tok_total != 0 ? blob + body_flags_off : NULL;
                    uint32_t* const bd_out = body_tok_total != 0 ? (uint32_t*)(blob + body_data_off) : NULL;
                    uint32_t* const bs_out = body_tok_total != 0 ? (uint32_t*)(blob + body_spell_off) : NULL;
                    uint32_t* const pid_out = param_id_total != 0 ? (uint32_t*)(blob + param_ids_off) : NULL;
                    uint32_t bcur = 0;
                    uint32_t pcur = 0;
                    for (uint32_t i = 0; ok && i < r->write_count; i += 1u)
                    {
                        const TapeHeaderRecWrite w = r->writes[i];
                        const uint8_t extra = (uint8_t)((w.was_existing ? 1u : 0u) | (w.undef_first ? 2u : 0u));
                        const uint8_t nflags = (uint8_t)(BUSTER_HIDENT_OP_NEED | (extra == 0 ? BUSTER_HIDENT_OP_NOCOLLIDE : 0u));
                        const uint32_t nlid = front_hrec_ident_add(F, cache, idents_out, &ident_count, w.id, nflags);
                        ok = nlid != UINT32_MAX;
                        if (!ok) { fail_why = "op_name_id"; }
                        const uint32_t m = ok ? front_macro_of(F, w.id) : 0u;
                        if (ok && m == 0)
                        {
                            ops_out[i] = (TapeHeaderMacroOp){
                                .name_local_id = nlid,
                                .op_kind = BUSTER_TAPE_HOP_UNDEF,
                                .extra = extra,
                            };
                        }
                        else if (ok)
                        {
                            const FrontMacro* const mc = F->macros + m;
                            if ((mc->flags & BUSTER_FRONT_MACRO_LAZY) != 0)
                            {
                                uint32_t sf_idx = UINT32_MAX;
                                for (uint32_t s = 0; s < r->sub_count && sf_idx == UINT32_MAX; s += 1u)
                                {
                                    sf_idx = r->sub_infos[s] == mc->parameters ? s : UINT32_MAX;
                                }
                                ok = sf_idx != UINT32_MAX;
                                if (!ok) { fail_why = "op_lazy_sub"; }
                                ops_out[i] = (TapeHeaderMacroOp){
                                    .name_local_id = nlid,
                                    .a = mc->body,
                                    .b = sf_idx,
                                    .op_kind = BUSTER_TAPE_HOP_LAZY,
                                    .flags = mc->flags & (uint8_t)~BUSTER_FRONT_MACRO_DISABLED,
                                    .extra = extra,
                                };
                            }
                            else
                            {
                                const uint32_t pstart = pcur;
                                for (uint32_t p = 0; ok && p < mc->parameter_count; p += 1u)
                                {
                                    const uint32_t plid = front_hrec_ident_add(F, cache, idents_out, &ident_count, F->parameter_ids[mc->parameters + p], BUSTER_HIDENT_OP_NEED);
                                    ok = plid != UINT32_MAX;
                                    if (!ok) { fail_why = "op_param_id"; }
                                    if (ok)
                                    {
                                        pid_out[pcur++] = plid;
                                    }
                                }
                                const uint32_t bstart = bcur;
                                for (uint32_t k = 0; ok && k < mc->body_count; k += 1u)
                                {
                                    const uint8_t tk = F->body_kinds[mc->body + k];
                                    const uint8_t tf = F->body_flags[mc->body + k];
                                    uint32_t td = F->body_data[mc->body + k];
                                    const uint32_t sp = F->body_spell[mc->body + k];
                                    ok = sp == 0 || (sp >= BUSTER_TAPE_CACHE_TEXT_START && sp < cache->text_pool_used);
                                    if (!ok) { fail_why = "op_body_spell"; }
                                    if (ok && front_kind_is_name(tk))
                                    {
                                        td = front_hrec_ident_add(F, cache, idents_out, &ident_count, td, BUSTER_HIDENT_OP_NEED);
                                        ok = td != UINT32_MAX;
                                        if (!ok) { fail_why = "op_body_ident"; }
                                    }
                                    else if (ok && tk == TAPE_NUMBER)
                                    {
                                        td = front_hrec_map_num(tape, r->start_num, r->start_str, td, ext_num_ids, &ext_num_count, ext_str_ids, &ext_str_count, &ext_str_bytes, false);
                                        ok = td != UINT32_MAX;
                                        if (!ok) { fail_why = "op_body_num"; }
                                    }
                                    else if (ok && tk == TAPE_STRING)
                                    {
                                        td = front_hrec_map_str(tape, r->start_str, td, ext_str_ids, &ext_str_count, &ext_str_bytes, false);
                                        ok = td != UINT32_MAX;
                                        if (!ok) { fail_why = "op_body_str"; }
                                    }
                                    if (ok)
                                    {
                                        bk_out[bcur] = tk;
                                        bf_out[bcur] = tf;
                                        bd_out[bcur] = td;
                                        bs_out[bcur] = sp;
                                        bcur += 1u;
                                    }
                                }
                                ops_out[i] = (TapeHeaderMacroOp){
                                    .name_local_id = nlid,
                                    .a = bstart,
                                    .b = mc->body_count,
                                    .param_off = pstart,
                                    .plain = mc->plain,
                                    .used = mc->used,
                                    .op_kind = BUSTER_TAPE_HOP_BODY,
                                    .flags = mc->flags & (uint8_t)~(BUSTER_FRONT_MACRO_DISABLED | BUSTER_FRONT_MACRO_SIMPLE),
                                    .param_count = mc->parameter_count,
                                    .extra = extra,
                                };
                            }
                        }
                    }
                }
                uint32_t end_guard_lid = UINT32_MAX;
                if (ok && end_kind == BUSTER_TAPE_HEND_INCLUDE && end_guard_orig != 0)
                {
                    end_guard_lid = front_hrec_ident_add(F, cache, idents_out, &ident_count, end_guard_orig, BUSTER_HIDENT_OP_NEED);
                    ok = end_guard_lid != UINT32_MAX;
                    if (!ok) { fail_why = "end_guard_id"; }
                }
                if (ok)
                {
                    // Check structural eligibility for Layer 6 TapeCC declaration delta caching.
                    uint8_t decl_st = BUSTER_TAPE_HDECL_DISABLED;
                    if (tok_count >= 8u && tok_count <= BUSTER_TAPE_HREC_TOKS_MAX)
                    {
                        const uint8_t* const tk = blob + tok_kinds_off;
                        const uint8_t first_k = tk[0];
                        const uint8_t last_k = tk[tok_count - 1u];
                        bool bal_ok = (last_k == TAPE_SEMI || last_k == TAPE_RBRACE) &&
                                      first_k != TAPE_COMMA && first_k != TAPE_ASSIGN && first_k != TAPE_RBRACE &&
                                      first_k != TAPE_RPAREN && first_k != TAPE_RBRACKET && first_k != TAPE_COLON &&
                                      first_k != TAPE_SEMI;
                        int32_t bd = 0, pd = 0, sq = 0;
                        for (uint32_t ti = 0; bal_ok && ti < tok_count; ti += 1u)
                        {
                            const uint8_t k = tk[ti];
                            if (k == TAPE_LBRACE) { bd += 1; }
                            else if (k == TAPE_RBRACE) { bd -= 1; bal_ok = bd >= 0; }
                            else if (k == TAPE_LPAREN) { pd += 1; }
                            else if (k == TAPE_RPAREN) { pd -= 1; bal_ok = pd >= 0; }
                            else if (k == TAPE_LBRACKET) { sq += 1; }
                            else if (k == TAPE_RBRACKET) { sq -= 1; bal_ok = sq >= 0; }
                            else if (k == TAPE_KW_ASM || (k > TAPE_KW_LAST && k != TAPE_INT_PATTERN && k != TAPE_CHAR))
                            {
                                bal_ok = false;
                            }
                        }
                        if (bal_ok && bd == 0 && pd == 0 && sq == 0)
                        {
                            decl_st = BUSTER_TAPE_HDECL_UNTRIED;
                        }
                    }
                    const uint32_t total_blob = idents_off + ident_count * (uint32_t)sizeof(TapeHeaderIdent);
                    cache->blob_used = blob_base + total_blob;
                    const uint32_t eidx = cache->header_count;
                    cache->header_count = eidx + 1u;
                    TapeHeaderEntry* const e = cache->headers + eidx;
                    *e = (TapeHeaderEntry){
                        .cache_file = r->cache_file,
                        .start_offset = r->start_offset,
                        .end_offset = end_kind == BUSTER_TAPE_HEND_INCLUDE ? end_off : 0u,
                        .start_cond_sig = r->start_cond_sig,
                        .end_cond_sig = end_kind == BUSTER_TAPE_HEND_INCLUDE ? end_cond_sig : 0u,
                        .end_guard_lid = end_guard_lid,
                        .system = r->system,
                        .valid = 1u,
                        .end_kind = end_kind,
                        .decl_state = decl_st,
                        .decl_index = 0u,
                        .root_dir_way = r->root_dir_way,
                        .has_include_next = (uint8_t)r->has_include_next,
                        .decl_fallbacks = 0u,
                        .decl_hits = 0u,
                        .bytes_included = F->bytes_included - r->start_bytes,
                        .inc_cache_file = UINT32_MAX,
                        .inc_after_offset = 0u,
                        .inc_next_start_offset = 0u,
                        .inc_dir_way = UINT32_MAX,
                        .inc_system = 0u,
                        .inc_edge_only = 0u,
                        .fail_neg_sym = neg_dep_count != 0u ? r->deps[pos_dep_count].name_sym : 0u,
                        .blob_offset = blob_base,
                        .dep_count = r->dep_count,
                        .pos_dep_count = pos_dep_count,
                        .ident_count = ident_count,
                        .sub_file_count = r->sub_count,
                        .sub_dep_count = sub_dep_count,
                        .op_count = r->write_count,
                        .body_tok_count = body_tok_total,
                        .param_id_count = param_id_total,
                        .tok_count = tok_count,
                        .number_count = total_num_count,
                        .string_count = total_str_count,
                        .string_bytes_len = total_str_bytes,
                        .deps_off = deps_off,
                        .neg_hashes_off = neg_hashes_off,
                        .idents_off = idents_off,
                        .sub_files_off = sub_files_off,
                        .sub_deps_off = sub_deps_off,
                        .ops_off = ops_off,
                        .body_kinds_off = body_kinds_off,
                        .body_flags_off = body_flags_off,
                        .body_data_off = body_data_off,
                        .body_spell_off = body_spell_off,
                        .param_ids_off = param_ids_off,
                        .tok_kinds_off = tok_kinds_off,
                        .tok_data_off = tok_data_off,
                        .numbers_off = numbers_off,
                        .strings_off = strings_off,
                        .string_bytes_off = string_bytes_off,
                    };
                    memcpy(e->kw_used_bits, r->kw_used_bits, sizeof(e->kw_used_bits));
                    memcpy(e->req_bloom256, req_bloom256, sizeof(e->req_bloom256));
                    const uint32_t bkt = tape_cache_slice_bucket(r->cache_file, r->start_offset, r->start_cond_sig);
                    cache->header_next[eidx] = cache->header_slice_head[bkt];
                    cache->header_slice_head[bkt] = eidx + 1u;
                    committed_eidx = eidx;
                }
            }
        }
    }
    if (!ok)
    {
        front_hrec_taint(F, fail_why);
    }
    return committed_eidx;
}

static __attribute__((noinline)) const TapeSlot* front_find_slot_prehashed_slow(TapeFront* F, const uint8_t* text, uint32_t length, uint32_t at, __m128i key, const TapeSlot* pair, uint32_t d0, uint32_t d1, bool may_predef)
{
    const TapeIdents* const idents = &F->tape->idents;
    const TapeSlot* slot = NULL;
    if (length <= 16u)
    {
        if (d0 == 0 || d1 == 0)
        {
            slot = pair + (d0 != 0);
        }
    }
    else
    {
        if (d0 == 0 && front_ident_rest_same(text, length, idents->bytes + pair[0].text))
        {
            slot = pair;
        }
        else if (d1 == 0 && front_ident_rest_same(text, length, idents->bytes + pair[1].text))
        {
            slot = pair + 1u;
        }
    }
    if (slot == NULL && pair[0].id != 0 && pair[1].id != 0)
    {
        slot = tape_ident_find_slot_slow(idents, text, length, key, (at + 2u) & idents->mask);
    }
    if (slot == NULL && may_predef && F->predef_active != 0)
    {
        slot = front_predef_find_or_activate(F, text, length);
    }
    if (F->snap_capturing)
    {
        if (slot == NULL)
        {
            tape_cache_bloom_set(F->snap_missing_bloom, text, length);
        }
        else if ((slot->flags & BUSTER_FRONT_SLOT_WATCH) != 0)
        {
            front_snap_watch_mark(F, slot->id);
        }
    }
    return slot;
}

static inline __attribute__((always_inline)) const TapeSlot* front_find_slot_prehashed(TapeFront* F, const uint8_t* text, uint32_t length, uint32_t hash, __m128i key, bool may_predef)
{
    const TapeIdents* const idents = &F->tape->idents;
    const uint32_t at = hash & (idents->mask & ~1u);
    const TapeSlot* const pair = idents->slots + at;
    const uint32_t d0 = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[0].name)) | (pair[0].length ^ length);
    const uint32_t d1 = (uint32_t)_mm_cmpneq_epi8_mask(key, _mm_loadu_si128((const __m128i*)pair[1].name)) | (pair[1].length ^ length);
    const TapeSlot* slot = NULL;
    if (__builtin_expect((d0 == 0 || d1 == 0) && length <= 16u && !F->snap_capturing, 1))
    {
        slot = pair + (d0 != 0);
    }
    else if (__builtin_expect(d0 != 0 && d1 != 0 && (pair[0].id == 0 || pair[1].id == 0) && !F->snap_capturing && !may_predef, 1))
    {
        slot = NULL;
    }
    else
    {
        slot = front_find_slot_prehashed_slow(F, text, length, at, key, pair, d0, d1, may_predef);
    }
    return slot;
}

static __attribute__((noinline)) TapeSlot* front_intern_slot_missing_slow(TapeFront* F, const uint8_t* text, uint32_t length, uint32_t at, __m128i key, bool may_predef)
{
    TapeIdents* const idents = &F->tape->idents;
    const uint32_t prev = idents->count;
    TapeSlot* slot = tape_intern_slot_slow(idents, at, key, text, length);
    if (slot != NULL && slot->id > prev && may_predef && F->predef_active != 0)
    {
        const uint32_t id = slot->id;
        front_predef_activate(F, id, text, length);
        slot = idents->slots + idents->slot_of[id];
    }
    return slot;
}

static inline __attribute__((always_inline)) TapeSlot* front_intern_slot_missing_prehashed(TapeFront* F, const uint8_t* text, uint32_t length, uint32_t hash, __m128i key, bool may_predef)
{
    TapeIdents* const idents = &F->tape->idents;
    TapeSlot* const slots = idents->slots;
    const uint32_t prev = idents->count;
    const uint32_t at = hash & (idents->mask & ~1u);
    TapeSlot* slot = NULL;
    if (__builtin_expect(slots != NULL, 1))
    {
        TapeSlot* const pair = slots + at;
        if (__builtin_expect((pair[0].id == 0 || pair[1].id == 0) &&
                             prev + 1u < idents->limit && prev + 1u < idents->id_capacity &&
                             length < 64u && idents->bytes_used < (UINT32_C(3) << 19) &&
                             (uint64_t)idents->bytes_used + 64u <= idents->bytes_capacity &&
                             idents->name_of == NULL && !may_predef, 1))
        {
            const uint32_t dst_at = at + (pair[0].id != 0 ? 1u : 0u);
            const uint32_t id = prev + 1u;
            idents->count = id;
            slot = slots + dst_at;
            _mm_storeu_si128((__m128i*)slot->name, key);
            slot->id = id;
            slot->data = id;
            slot->length = (uint16_t)length;
            slot->text = idents->bytes_used;
            slot->kind = TAPE_IDENT;
            slot->flags = 0;
            idents->slot_of[id] = dst_at;
            if (__builtin_expect(length <= 16u, 1))
            {
                _mm_storeu_si128((__m128i*)(idents->bytes + idents->bytes_used), key);
                idents->bytes[idents->bytes_used + length] = 0;
            }
            else
            {
                _mm512_storeu_si512(idents->bytes + idents->bytes_used, _mm512_maskz_loadu_epi8(_bzhi_u64(~UINT64_C(0), length), text));
            }
            idents->bytes_used += length + 1u;
        }
        else
        {
            slot = front_intern_slot_missing_slow(F, text, length, at, key, may_predef);
        }
    }
    return slot;
}

// Lightweight macro insertion for Layer 5 replay: caller already reserved F->macros and F->macro_of, and !F->hrec_active.
static inline __attribute__((always_inline)) uint32_t front_macro_add_replay(TapeFront* F, TapeSlot* slot, const FrontMacro* macro, uint32_t name_hash)
{
    const uint32_t id = slot->id;
    const uint32_t index = F->macro_count;
    F->macro_count = index + 1u;
    F->macros[index] = *macro;
    F->macros[index].ident = id;
    F->macros[index].saved_kind = slot->kind;
    const uint32_t old_m = F->macro_of[id];
    F->macro_of[id] = index;
    if (__builtin_expect(id <= F->keyword_count && id < 256u, 0))
    {
        F->kw_macro_bits[id >> 6] |= UINT64_C(1) << (id & 63u);
    }
    front_active_macro_bloom_set(F, name_hash);
    if (__builtin_expect(F->tape->raw_funcs_count != 0, 0))
    {
        if (__builtin_expect(F->macro_log_count < F->macro_log_capacity && id < F->macro_log_head_capacity, 1) || front_macro_log_grow(F, id))
        {
            const uint32_t lidx = F->macro_log_count + 1u;
            const uint32_t prev = F->macro_log_head[id];
            F->macro_log[F->macro_log_count] = (FrontMacroLog){ .id = id, .old_m = old_m, .new_m = index, .prev = prev };
            F->macro_log_count = lidx;
            F->macro_log_head[id] = lidx;
        }
    }
    F->epoch += (slot->flags & BUSTER_FRONT_SLOT_CACHED) != 0 ? 1u : 0u;
    slot->flags |= BUSTER_FRONT_SLOT_MACRO;
    slot->kind = TAPE_FRONT_MACRO;
    slot->data = id;
    return index;
}

static inline void front_replay_sync_top(TapeFront* F, FrontFile* top, uint32_t cond_sig, uint32_t guard_cand, uint32_t cur_off)
{
    const uint32_t end_cd = cond_sig & 15u;
    F->conditional_count = top->conditional_base + end_cd;
    for (uint32_t ci = 0; ci < end_cd; ci += 1u)
    {
        F->conditionals[top->conditional_base + ci].else_seen = (uint8_t)((cond_sig >> (4u + ci)) & 1u);
    }
    top->guard_state = (uint8_t)((cond_sig >> 20) & 3u);
    top->guard_depth = top->conditional_base + ((cond_sig >> 22) & 15u);
    top->guard_candidate = guard_cand;
    top->cursor.cur = top->cursor.start + cur_off;
}

static __attribute__((noinline)) bool front_header_replay_sub_files_and_deps(TapeFront* F, CTapeLaneCache* cache, const TapeHeaderEntry* e, const uint8_t* blob, const TapeHeaderIdent* idents, const uint32_t* id_map, uint32_t cur_info, uint32_t* sub_info_map)
{
    bool ok = true;
    const TapeHeaderSubFile* const sfs = e->sub_file_count != 0 ? (const TapeHeaderSubFile*)(blob + e->sub_files_off) : NULL;
    for (uint32_t s = 0; ok && s < e->sub_file_count; s += 1u)
    {
        const uint32_t sinfo = s == 0 ? cur_info : front_header_sub_info(F, cache, sfs[s].cache_file, sfs[s].system);
        ok = sinfo != UINT32_MAX;
        if (ok)
        {
            sub_info_map[s] = sinfo;
            if (sfs[s].guard_local_id != UINT32_MAX)
            {
                F->infos[sinfo].guard = id_map[sfs[s].guard_local_id];
                if (cache->file_guard_sym[sfs[s].cache_file] == 0)
                {
                    cache->file_guard_sym[sfs[s].cache_file] = idents[sfs[s].guard_local_id].name_sym;
                }
            }
            if (sfs[s].once != 0)
            {
                if (F->infos[sinfo].once == 0 && front_reserve(F, &F->once_infos, &F->once_capacity, F->once_count, (uint64_t)F->once_count + 1u, sizeof(uint32_t), 0))
                {
                    F->once_infos[F->once_count] = sinfo;
                    F->once_count += 1u;
                }
                F->infos[sinfo].once = 1;
                F->any_once = true;
            }
        }
    }
    if (ok && F->collecting && e->sub_dep_count != 0)
    {
        const TapeHeaderSubDep* const sdeps = (const TapeHeaderSubDep*)(blob + e->sub_deps_off);
        for (uint32_t d = 0; ok && d < e->sub_dep_count; d += 1u)
        {
            const uint32_t dinfo = front_header_sub_info(F, cache, sdeps[d].cache_file, sdeps[d].system);
            ok = dinfo != UINT32_MAX;
            if (ok)
            {
                (void)front_dependency_observe(F, dinfo, sdeps[d].system != 0);
                ok = !F->bailed;
            }
        }
    }
    return ok;
}

static __attribute__((noinline)) bool front_header_replay_literals(TapeFront* F, const TapeHeaderEntry* e, const uint8_t* blob, uint32_t num_base, uint32_t str_base, uint32_t str_bytes_base)
{
    Tape* const tape = F->tape;
    bool ok = true;
    if (e->number_count != 0)
    {
        ok = front_reserve(F, &tape->numbers, &tape->number_capacity, num_base, (uint64_t)num_base + e->number_count, sizeof(TapeNumber), 0);
        if (ok)
        {
            TapeNumber* const ndst = tape->numbers + num_base;
            memcpy(ndst, blob + e->numbers_off, (size_t)e->number_count * sizeof(TapeNumber));
            for (uint32_t i = 0; i < e->number_count; i += 1u)
            {
                if (ndst[i].type == TAPE_NUMBER_LDOUBLE)
                {
                    ndst[i].text += str_base;
                }
            }
            tape->number_count = num_base + e->number_count;
        }
    }
    if (ok && e->string_count != 0)
    {
        ok = front_reserve(F, &tape->strings, &tape->string_capacity, str_base, (uint64_t)str_base + e->string_count, sizeof(TapeString), 0) &&
             front_reserve(F, &tape->string_bytes, &tape->string_bytes_capacity, str_bytes_base, (uint64_t)str_bytes_base + e->string_bytes_len + 1u, 1, 64);
        if (ok)
        {
            const TapeString* const ssrc = (const TapeString*)(blob + e->strings_off);
            for (uint32_t s = 0; s < e->string_count; s += 1u)
            {
                tape->strings[str_base + s] = (TapeString){
                    .offset = ssrc[s].offset + str_bytes_base,
                    .length = ssrc[s].length,
                    .prefix = ssrc[s].prefix,
                    .flags = ssrc[s].flags,
                };
            }
            if (e->string_bytes_len != 0)
            {
                memcpy(tape->string_bytes + str_bytes_base, blob + e->string_bytes_off, e->string_bytes_len);
            }
            tape->string_count = str_base + e->string_count;
            tape->string_bytes_used = str_bytes_base + e->string_bytes_len;
        }
    }
    return ok;
}

static __attribute__((noinline)) void front_header_replay_body_op(TapeFront* F, const TapeHeaderEntry* e, const uint8_t* blob, const TapeHeaderMacroOp* op, const uint32_t* id_map, TapeSlot* slot, uint32_t name_hash, bool aliased, uint32_t num_base, uint32_t str_base)
{
    const uint32_t id = slot->id;
    const uint32_t* const pid_src = e->param_id_count != 0 ? (const uint32_t*)(blob + e->param_ids_off) : NULL;
    const uint32_t pstart = F->parameter_count;
    for (uint32_t p = 0; p < op->param_count; p += 1u)
    {
        F->parameter_ids[pstart + p] = id_map[pid_src[op->param_off + p]];
    }
    F->parameter_count = pstart + op->param_count;
    const uint32_t bstart = F->body_count;
    if (op->b != 0)
    {
        const uint8_t* const bk_src = blob + e->body_kinds_off;
        const uint8_t* const bf_src = blob + e->body_flags_off;
        const uint32_t* const bd_src = (const uint32_t*)(blob + e->body_data_off);
        const uint32_t* const bs_src = (const uint32_t*)(blob + e->body_spell_off);
        memcpy(F->body_kinds + bstart, bk_src + op->a, op->b);
        memcpy(F->body_flags + bstart, bf_src + op->a, op->b);
        memcpy(F->body_spell + bstart, bs_src + op->a, (size_t)op->b * 4u);
        for (uint32_t k = 0; k < op->b; k += 1u)
        {
            const uint8_t tk = bk_src[op->a + k];
            uint32_t td = bd_src[op->a + k];
            if (front_kind_is_name(tk))
            {
                td = id_map[td];
            }
            else if (tk == TAPE_NUMBER)
            {
                td += num_base;
            }
            else if (tk == TAPE_STRING)
            {
                td += str_base;
            }
            F->body_data[bstart + k] = td;
        }
        F->body_count = bstart + op->b;
    }
    const FrontMacro macro = {
        .body = bstart,
        .body_count = op->b,
        .parameters = pstart,
        .plain = op->plain,
        .used = op->used,
        .parameter_count = op->param_count,
        .flags = op->flags,
    };
    const uint32_t m = front_macro_add_replay(F, slot, &macro, name_hash);
    if (aliased)
    {
        front_unalias(F, id);
    }
    front_macro_simplify(F, m);
}

static __attribute__((noinline)) bool front_header_replay_emit_tokens(TapeFront* F, CTapeLaneCache* cache, const TapeHeaderEntry* e, uint32_t eidx, const uint8_t* blob, const uint32_t* id_map, uint32_t icount, uint32_t num_base, uint32_t str_base, bool use_decl_record)
{
    Tape* const tape = F->tape;
    const uint32_t out = tape->count;
    const uint32_t extra_toks = use_decl_record ? 2u : 0u;
    const bool ok = front_tape_room(F, out, e->tok_count + extra_toks);
    if (ok)
    {
        uint32_t wpos = out;
        uint32_t rec_ridx = 0u;
        if (use_decl_record)
        {
            rec_ridx = cache->decl_replay_count;
            const uint32_t id_off = cache->decl_replay_ids_used;
            if (icount != 0)
            {
                memcpy(cache->decl_replay_ids + id_off, id_map, (size_t)icount * 4u);
            }
            cache->decl_replay_ids_used = id_off + icount;
            cache->decl_replays[rec_ridx] = (TapeDeclReplaySlot){
                .entry_idx = eidx,
                .id_off = id_off,
                .id_count = icount,
            };
            cache->decl_replay_count = rec_ridx + 1u;
            cache->headers[eidx].decl_state = BUSTER_TAPE_HDECL_IN_PROGRESS;
            tape->kinds[wpos] = TAPE_CACHE_DECL_BEGIN;
            tape->data[wpos] = rec_ridx;
            wpos += 1u;
        }
        const uint8_t* const tk_src = blob + e->tok_kinds_off;
        const uint32_t* const td_src = (const uint32_t*)(blob + e->tok_data_off);
        uint8_t* const tk_dst = tape->kinds + wpos;
        uint32_t* const td_dst = tape->data + wpos;
        memcpy(tk_dst, tk_src, e->tok_count);
        memcpy(td_dst, td_src, (size_t)e->tok_count * 4u);
        const __m512i v_ident = _mm512_set1_epi8((char)TAPE_IDENT);
        const __m512i v_num = _mm512_set1_epi8((char)TAPE_NUMBER);
        const __m512i v_str = _mm512_set1_epi8((char)TAPE_STRING);
        for (uint32_t i = 0; i < e->tok_count; i += 64u)
        {
            const uint32_t rem = e->tok_count - i;
            const __mmask64 live = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
            const __m512i vk = rem >= 64u ? _mm512_loadu_si512(tk_src + i) : _mm512_maskz_loadu_epi8(live, tk_src + i);
            uint64_t m_id = (uint64_t)(_mm512_cmpeq_epi8_mask(vk, v_ident) & live);
            while (m_id != 0)
            {
                const uint32_t j = i + (uint32_t)_tzcnt_u64(m_id);
                td_dst[j] = id_map[td_src[j]];
                m_id = _blsr_u64(m_id);
            }
            uint64_t m_num = (uint64_t)(_mm512_cmpeq_epi8_mask(vk, v_num) & live);
            while (m_num != 0)
            {
                const uint32_t j = i + (uint32_t)_tzcnt_u64(m_num);
                td_dst[j] = num_base + td_src[j];
                m_num = _blsr_u64(m_num);
            }
            uint64_t m_str = (uint64_t)(_mm512_cmpeq_epi8_mask(vk, v_str) & live);
            while (m_str != 0)
            {
                const uint32_t j = i + (uint32_t)_tzcnt_u64(m_str);
                td_dst[j] = str_base + td_src[j];
                m_str = _blsr_u64(m_str);
            }
        }
        wpos += e->tok_count;
        if (use_decl_record)
        {
            tape->kinds[wpos] = TAPE_CACHE_DECL_END;
            tape->data[wpos] = rec_ridx;
            wpos += 1u;
            F->depth_scanned_tok = wpos;
        }
        tape->count = wpos;
    }
    return ok;
}

static uint32_t front_header_try_replay_slice(TapeFront* F, uint32_t info_index, bool is_root)
{
    uint32_t result = BUSTER_TAPE_HREPLAY_NONE;
    CTapeLaneCache* const cache = F->lane_cache;
    if (cache != NULL && !F->hrec_active && F->raw.count == 0 && !F->bailed &&
        !(F->snap_capturing && F->snap_watch_count != 0))
    {
        uint32_t cur_info = info_index;
        bool cur_entered = !is_root;
        bool cur_has_deferred = false;
        uint32_t cur_depth_added = 0u;
        bool replayed_any = false;
        uint32_t cur_start_offset = 0u;
        uint32_t cur_resume_offset = 0u;
        uint32_t cur_start_cond_sig = 0u;
        uint32_t cur_guard_cand = 0u;
        bool slice_ok = cur_info < 512u && F->info_to_cache[cur_info] != 0 && F->infos[cur_info].loaded != 0;
        if (slice_ok && !cur_entered)
        {
            const FrontFileInfo* const ci = F->infos + cur_info;
            const uint8_t* const fstart = F->text + ci->text;
            cur_start_offset = front_skip_ws_offset(fstart, fstart, fstart + ci->text_length);
            cur_resume_offset = 0u;
            cur_start_cond_sig = 0u;
            cur_guard_cand = 0u;
            slice_ok = cur_start_offset < ci->text_length;
        }
        else if (slice_ok)
        {
            const FrontFile* const cur_file = F->files + (F->file_depth - 1u);
            cur_start_offset = front_skip_ws_offset(cur_file->cursor.start, cur_file->cursor.cur, cur_file->cursor.end);
            cur_resume_offset = (uint32_t)(cur_file->cursor.cur - cur_file->cursor.start);
            cur_guard_cand = cur_file->guard_candidate;
            slice_ok = cur_start_offset < (uint32_t)(cur_file->cursor.end - cur_file->cursor.start) &&
                       front_cond_sig_pack(F, cur_file, &cur_start_cond_sig);
        }
        uint64_t* const sym_map = cache->unit_sym_map;
        const uint32_t unit_gen = cache->unit_gen;
        const bool use_sym_map = !F->snap_capturing;
        bool running = true;
        while (running && !F->bailed)
        {
            const FrontFileInfo* const info = cur_info < 512u ? F->infos + cur_info : NULL;
            const uint32_t cf_p1 = cur_info < 512u ? F->info_to_cache[cur_info] : 0u;
            const uint32_t cf_idx = cf_p1 != 0 ? cf_p1 - 1u : 0u;
            const uint8_t sys = info != NULL ? info->system : 0u;
            const uint32_t bkt = (slice_ok && cf_p1 != 0) ? tape_cache_slice_bucket(cf_idx, cur_start_offset, cur_start_cond_sig) : 0u;
            const TapeHeaderEntry* matched_e = NULL;
            uint32_t matched_eidx = 0u;
            uint32_t checked = 0u;
            const bool base_can_chain = !F->collecting && !F->snap_capturing && !F->nonnull_open && !F->any_once;
            if (slice_ok && cf_p1 != 0 && cache->header_taints[cf_idx] < 255u && cache->header_slice_head[bkt] != 0)
            {
                const __m256i active256 = _mm256_loadu_si256((const __m256i*)F->active_macro_bloom256);
                for (uint32_t cur = cache->header_slice_head[bkt]; cur != 0 && matched_e == NULL && !F->bailed; cur = cache->header_next[cur - 1u])
                {
                    const TapeHeaderEntry* const e = cache->headers + (cur - 1u);
                    if (e->valid == 0 || e->cache_file != cf_idx || e->system != sys || e->start_offset != cur_start_offset || e->start_cond_sig != cur_start_cond_sig ||
                        (e->has_include_next != 0 && e->root_dir_way != info->directory))
                    {
                        continue;
                    }
                    if (e->inc_edge_only != 0)
                    {
                        const bool edge_chain = base_can_chain && e->inc_cache_file != UINT32_MAX &&
                                                (e->inc_dir_way == UINT32_MAX || e->inc_dir_way == info->directory);
                        const uint32_t end_cd = e->end_cond_sig & 15u;
                        const uint32_t cbase = !cur_entered ? F->conditional_count : F->files[F->file_depth - 1u].conditional_base;
                        if (edge_chain && (cur_entered || F->file_depth < BUSTER_FRONT_FILE_DEPTH) && cbase + end_cd <= BUSTER_FRONT_CONDITIONALS)
                        {
                            if (cache->header_hits_cf[cf_idx] < UINT16_MAX)
                            {
                                cache->header_hits_cf[cf_idx] += 1u;
                            }
                            matched_e = e;
                            matched_eidx = cur - 1u;
                        }
                        continue;
                    }
                    checked += 1u;
                    if (((F->kw_macro_bits[0] & e->kw_used_bits[0]) | (F->kw_macro_bits[1] & e->kw_used_bits[1]) |
                         (F->kw_macro_bits[2] & e->kw_used_bits[2]) | (F->kw_macro_bits[3] & e->kw_used_bits[3])) != 0)
                    {
                        continue;
                    }
                    if (!_mm256_testc_si256(active256, _mm256_loadu_si256((const __m256i*)e->req_bloom256)))
                    {
                        continue;
                    }
                    if (use_sym_map && e->fail_neg_sym != 0u)
                    {
                        const uint64_t fsc = sym_map[e->fail_neg_sym];
                        if ((uint32_t)(fsc >> 32) == unit_gen && front_macro_of(F, (uint32_t)fsc) != 0)
                        {
                            continue;
                        }
                    }
                    if (e->end_kind == BUSTER_TAPE_HEND_INCLUDE)
                    {
                        const uint32_t end_cd = e->end_cond_sig & 15u;
                        const uint32_t cbase = !cur_entered ? F->conditional_count : F->files[F->file_depth - 1u].conditional_base;
                        if ((!cur_entered && F->file_depth >= BUSTER_FRONT_FILE_DEPTH) || cbase + end_cd > BUSTER_FRONT_CONDITIONALS)
                        {
                            continue;
                        }
                    }
                    const uint8_t* const blob = cache->blob_pool + e->blob_offset;
                    const TapeHeaderDep* const deps = e->dep_count != 0 ? (const TapeHeaderDep*)(blob + e->deps_off) : NULL;
                    bool match = true;
                    // 1. Check positive & predef-flagged dependencies.
                    for (uint32_t i = 0; match && i < e->pos_dep_count; i += 1u)
                    {
                        const TapeHeaderDep* const d = deps + i;
                        const bool in_bloom = front_active_macro_bloom_has(F, d->name_hash);
                        if (!in_bloom && d->flags == 0)
                        {
                            match = d->expected_hash == 0;
                            continue;
                        }
                        uint32_t dep_uid = 0u;
                        uint32_t cm = 0u;
                        const uint64_t sc = (use_sym_map && d->name_sym != 0) ? sym_map[d->name_sym] : 0u;
                        if ((uint32_t)(sc >> 32) == unit_gen)
                        {
                            dep_uid = (uint32_t)sc;
                            cm = front_macro_of(F, dep_uid);
                        }
                        else
                        {
                            const __m128i key = _mm_loadu_si128((const __m128i*)d->name16);
                            const TapeSlot* const slot = front_find_slot_prehashed(F, cache->names + d->name_off, d->name_len, d->name_hash, key, d->flags != 0);
                            if (slot != NULL)
                            {
                                dep_uid = slot->id;
                                if (use_sym_map && d->name_sym != 0)
                                {
                                    sym_map[d->name_sym] = ((uint64_t)unit_gen << 32) | dep_uid;
                                }
                                if ((slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0)
                                {
                                    cm = front_macro_of(F, dep_uid);
                                }
                            }
                        }
                        if (d->expected_hash == 0)
                        {
                            match = cm == 0;
                            if (!match && d->name_sym != 0)
                            {
                                cache->headers[cur - 1u].fail_neg_sym = d->name_sym;
                            }
                        }
                        else if (cm == 0)
                        {
                            match = false;
                        }
                        else if (d->exact != 0)
                        {
                            cm = front_macro_use(F, dep_uid);
                            match = !F->bailed && cm != 0 && front_hrec_macro_hash(F, cm) == d->expected_hash;
                        }
                    }
                    // 2. Check pure negative non-predef deps 8-wide via branch-free L1D probes over active_macro_bloom[64].
                    const uint32_t neg_count = e->dep_count - e->pos_dep_count;
                    if (match && neg_count != 0u)
                    {
                        const uint32_t* const nh = (const uint32_t*)(blob + e->neg_hashes_off);
                        const TapeHeaderDep* const ndeps = deps + e->pos_dep_count;
                        uint32_t k = 0u;
                        for (; match && k + 8u <= neg_count; k += 8u)
                        {
                            uint32_t m = front_active_macro_bloom_probe8(F->active_macro_bloom, nh + k);
                            while (match && m != 0u)
                            {
                                const TapeHeaderDep* const d = ndeps + k + (uint32_t)_tzcnt_u32(m);
                                const uint64_t sc = (use_sym_map && d->name_sym != 0) ? sym_map[d->name_sym] : 0u;
                                if ((uint32_t)(sc >> 32) == unit_gen)
                                {
                                    match = front_macro_of(F, (uint32_t)sc) == 0;
                                }
                                else
                                {
                                    const __m128i key = _mm_loadu_si128((const __m128i*)d->name16);
                                    const TapeSlot* const slot = front_find_slot_prehashed(F, cache->names + d->name_off, d->name_len, d->name_hash, key, false);
                                    if (slot != NULL)
                                    {
                                        if (use_sym_map && d->name_sym != 0)
                                        {
                                            sym_map[d->name_sym] = ((uint64_t)unit_gen << 32) | slot->id;
                                        }
                                        match = (slot->flags & BUSTER_FRONT_SLOT_MACRO) == 0;
                                    }
                                }
                                if (!match && d->name_sym != 0)
                                {
                                    cache->headers[cur - 1u].fail_neg_sym = d->name_sym;
                                }
                                m = _blsr_u32(m);
                            }
                        }
                        for (; match && k < neg_count; k += 1u)
                        {
                            if (front_active_macro_bloom_has(F, nh[k]))
                            {
                                const TapeHeaderDep* const d = ndeps + k;
                                const uint64_t sc = (use_sym_map && d->name_sym != 0) ? sym_map[d->name_sym] : 0u;
                                if ((uint32_t)(sc >> 32) == unit_gen)
                                {
                                    match = front_macro_of(F, (uint32_t)sc) == 0;
                                }
                                else
                                {
                                    const __m128i key = _mm_loadu_si128((const __m128i*)d->name16);
                                    const TapeSlot* const slot = front_find_slot_prehashed(F, cache->names + d->name_off, d->name_len, d->name_hash, key, false);
                                    if (slot != NULL)
                                    {
                                        if (use_sym_map && d->name_sym != 0)
                                        {
                                            sym_map[d->name_sym] = ((uint64_t)unit_gen << 32) | slot->id;
                                        }
                                        match = (slot->flags & BUSTER_FRONT_SLOT_MACRO) == 0;
                                    }
                                }
                                if (!match && d->name_sym != 0)
                                {
                                    cache->headers[cur - 1u].fail_neg_sym = d->name_sym;
                                }
                            }
                        }
                    }
                    if (!match)
                    {
                        continue;
                    }
                    // Decide whether Layer 6 declaration delta replay or recording applies to this slice.
                    const TapeHeaderDecl* const decl = (e->tok_count != 0 && e->decl_state == BUSTER_TAPE_HDECL_READY) ? cache->decls + e->decl_index : NULL;
                    const bool can_file_scope = e->tok_count != 0 && (decl != NULL || e->decl_state == BUSTER_TAPE_HDECL_UNTRIED) &&
                                                use_sym_map && front_at_file_scope_boundary(F);
                    const bool use_decl_replay = decl != NULL && can_file_scope &&
                                                 cache->decl_replay_count < BUSTER_TAPE_CACHE_DECL_REPLAYS_MAX &&
                                                 cache->decl_replay_ids_used + decl->need_count <= BUSTER_TAPE_CACHE_DECL_IDS_MAX;
                    const bool use_decl_record = !use_decl_replay && e->decl_state == BUSTER_TAPE_HDECL_UNTRIED && can_file_scope &&
                                                 cache->decl_count < BUSTER_TAPE_CACHE_DECLS_MAX &&
                                                 cache->decl_replay_count < BUSTER_TAPE_CACHE_DECL_REPLAYS_MAX &&
                                                 cache->decl_replay_ids_used + e->ident_count <= BUSTER_TAPE_CACHE_DECL_IDS_MAX;
                    // Single-pass read-only ident lookup & macro-collision check.
                    const TapeHeaderIdent* const idents = e->ident_count != 0 ? (const TapeHeaderIdent*)(blob + e->idents_off) : NULL;
                    const TapeHeaderMacroOp* const ops = e->op_count != 0 ? (const TapeHeaderMacroOp*)(blob + e->ops_off) : NULL;
                    uint32_t* const id_map = cache->hrec_id_map;
                    const uint32_t icount = e->ident_count;
                    const uint16_t* active_lids = NULL;
                    uint32_t acount = 0u;
                    if (use_decl_replay)
                    {
                        const uint8_t* const dblob = cache->blob_pool + decl->blob_offset;
                        acount = decl->active_count;
                        active_lids = acount != 0u ? (const uint16_t*)(dblob + decl->active_lids_off) : NULL;
                        const uint32_t pmask = F->tape->idents.mask & ~1u;
                        for (uint32_t k = 0u; match && k < acount; k += 1u)
                        {
                            const uint32_t lid = active_lids[k];
                            const TapeHeaderIdent* const hi = idents + lid;
                            const uint64_t sc = hi->name_sym != 0 ? sym_map[hi->name_sym] : 0u;
                            if (__builtin_expect((uint32_t)(sc >> 32) == unit_gen, 1))
                            {
                                const uint32_t uid = (uint32_t)sc;
                                match = (hi->flags & (BUSTER_HIDENT_TOKEN | BUSTER_HIDENT_OP_NOCOLLIDE)) == 0 || front_macro_of(F, uid) == 0;
                                id_map[lid] = uid;
                            }
                            else
                            {
                                if (k + 8u < acount)
                                {
                                    _mm_prefetch((const char*)(F->tape->idents.slots + (idents[active_lids[k + 8u]].name_hash & pmask)), _MM_HINT_T0);
                                }
                                const __m128i key = _mm_loadu_si128((const __m128i*)hi->name16);
                                const TapeSlot* const slot = front_find_slot_prehashed(F, cache->names + hi->name_off, hi->name_len, hi->name_hash, key, (hi->flags & BUSTER_HIDENT_MAY_PREDEF) != 0);
                                if (slot != NULL)
                                {
                                    match = (hi->flags & (BUSTER_HIDENT_TOKEN | BUSTER_HIDENT_OP_NOCOLLIDE)) == 0 || (slot->flags & BUSTER_FRONT_SLOT_MACRO) == 0;
                                    id_map[lid] = slot->id;
                                    if (hi->name_sym != 0)
                                    {
                                        sym_map[hi->name_sym] = ((uint64_t)unit_gen << 32) | slot->id;
                                    }
                                }
                                else
                                {
                                    id_map[lid] = 0u;
                                }
                            }
                            if (!match && hi->name_sym != 0)
                            {
                                cache->headers[cur - 1u].fail_neg_sym = hi->name_sym;
                            }
                        }
                        if (match && decl->tok_only_count != 0u)
                        {
                            const uint32_t* const th = (const uint32_t*)(dblob + decl->tok_only_hashes_off);
                            const uint16_t* const tl = (const uint16_t*)(dblob + decl->tok_only_lids_off);
                            const uint32_t tcnt = decl->tok_only_count;
                            uint32_t k = 0u;
                            for (; match && k + 8u <= tcnt; k += 8u)
                            {
                                uint32_t m = front_active_macro_bloom_probe8(F->active_macro_bloom, th + k);
                                while (match && m != 0u)
                                {
                                    const uint32_t idx = k + (uint32_t)_tzcnt_u32(m);
                                    const TapeHeaderIdent* const hi = idents + tl[idx];
                                    const uint64_t sc = hi->name_sym != 0 ? sym_map[hi->name_sym] : 0u;
                                    if ((uint32_t)(sc >> 32) == unit_gen)
                                    {
                                        match = front_macro_of(F, (uint32_t)sc) == 0;
                                    }
                                    else
                                    {
                                        const __m128i key = _mm_loadu_si128((const __m128i*)hi->name16);
                                        const TapeSlot* const slot = front_find_slot_prehashed(F, cache->names + hi->name_off, hi->name_len, hi->name_hash, key, false);
                                        if (slot != NULL)
                                        {
                                            if (hi->name_sym != 0)
                                            {
                                                sym_map[hi->name_sym] = ((uint64_t)unit_gen << 32) | slot->id;
                                            }
                                            match = (slot->flags & BUSTER_FRONT_SLOT_MACRO) == 0;
                                        }
                                    }
                                    if (!match && hi->name_sym != 0)
                                    {
                                        cache->headers[cur - 1u].fail_neg_sym = hi->name_sym;
                                    }
                                    m = _blsr_u32(m);
                                }
                            }
                            for (; match && k < tcnt; k += 1u)
                            {
                                if (front_active_macro_bloom_has(F, th[k]))
                                {
                                    const TapeHeaderIdent* const hi = idents + tl[k];
                                    const uint64_t sc = hi->name_sym != 0 ? sym_map[hi->name_sym] : 0u;
                                    if ((uint32_t)(sc >> 32) == unit_gen)
                                    {
                                        match = front_macro_of(F, (uint32_t)sc) == 0;
                                    }
                                    else
                                    {
                                        const __m128i key = _mm_loadu_si128((const __m128i*)hi->name16);
                                        const TapeSlot* const slot = front_find_slot_prehashed(F, cache->names + hi->name_off, hi->name_len, hi->name_hash, key, false);
                                        if (slot != NULL)
                                        {
                                            if (hi->name_sym != 0)
                                            {
                                                sym_map[hi->name_sym] = ((uint64_t)unit_gen << 32) | slot->id;
                                            }
                                            match = (slot->flags & BUSTER_FRONT_SLOT_MACRO) == 0;
                                        }
                                    }
                                    if (!match && hi->name_sym != 0)
                                    {
                                        cache->headers[cur - 1u].fail_neg_sym = hi->name_sym;
                                    }
                                }
                            }
                        }
                        if (match && F->predef_active != 0 && decl->tok_predef_count != 0u)
                        {
                            const uint16_t* const pl = (const uint16_t*)(dblob + decl->tok_predef_lids_off);
                            for (uint32_t k = 0u; match && k < decl->tok_predef_count; k += 1u)
                            {
                                const TapeHeaderIdent* const hi = idents + pl[k];
                                const __m128i key = _mm_loadu_si128((const __m128i*)hi->name16);
                                const TapeSlot* const slot = front_find_slot_prehashed(F, cache->names + hi->name_off, hi->name_len, hi->name_hash, key, true);
                                if (slot != NULL && (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0)
                                {
                                    match = false;
                                    if (hi->name_sym != 0)
                                    {
                                        cache->headers[cur - 1u].fail_neg_sym = hi->name_sym;
                                    }
                                }
                            }
                        }
                    }
                    else
                    {
                        const uint32_t pmask = F->tape->idents.mask & ~1u;
                        for (uint32_t i = 0; match && i < icount; i += 1u)
                        {
                            const TapeHeaderIdent* const hi = idents + i;
                            const uint64_t sc = (use_sym_map && hi->name_sym != 0) ? sym_map[hi->name_sym] : 0u;
                            if (__builtin_expect((uint32_t)(sc >> 32) == unit_gen, 1))
                            {
                                const uint32_t uid = (uint32_t)sc;
                                match = (hi->flags & (BUSTER_HIDENT_TOKEN | BUSTER_HIDENT_OP_NOCOLLIDE)) == 0 || front_macro_of(F, uid) == 0;
                                id_map[i] = uid;
                            }
                            else
                            {
                                if (i + 8u < icount)
                                {
                                    _mm_prefetch((const char*)(F->tape->idents.slots + (idents[i + 8u].name_hash & pmask)), _MM_HINT_T0);
                                }
                                const __m128i key = _mm_loadu_si128((const __m128i*)hi->name16);
                                const TapeSlot* const slot = front_find_slot_prehashed(F, cache->names + hi->name_off, hi->name_len, hi->name_hash, key, (hi->flags & BUSTER_HIDENT_MAY_PREDEF) != 0);
                                if (slot != NULL)
                                {
                                    match = (hi->flags & (BUSTER_HIDENT_TOKEN | BUSTER_HIDENT_OP_NOCOLLIDE)) == 0 || (slot->flags & BUSTER_FRONT_SLOT_MACRO) == 0;
                                    id_map[i] = slot->id;
                                    if (use_sym_map && hi->name_sym != 0)
                                    {
                                        sym_map[hi->name_sym] = ((uint64_t)unit_gen << 32) | slot->id;
                                    }
                                }
                                else
                                {
                                    id_map[i] = 0u;
                                }
                            }
                            if (!match && hi->name_sym != 0)
                            {
                                cache->headers[cur - 1u].fail_neg_sym = hi->name_sym;
                            }
                        }
                    }
                    if (!match || F->bailed)
                    {
                        continue;
                    }
                    // Verified 100% sound — intern only missing identifiers via prehashed fast path.
                    if (use_decl_replay)
                    {
                        for (uint32_t k = 0u; match && k < acount; k += 1u)
                        {
                            const uint32_t lid = active_lids[k];
                            if (id_map[lid] == 0u)
                            {
                                const TapeHeaderIdent* const hi = idents + lid;
                                const __m128i key = _mm_loadu_si128((const __m128i*)hi->name16);
                                const TapeSlot* const slot = front_intern_slot_missing_prehashed(F, cache->names + hi->name_off, hi->name_len, hi->name_hash, key, (hi->flags & BUSTER_HIDENT_MAY_PREDEF) != 0);
                                match = slot != NULL && !F->bailed;
                                if (match)
                                {
                                    id_map[lid] = slot->id;
                                    if (hi->name_sym != 0)
                                    {
                                        sym_map[hi->name_sym] = ((uint64_t)unit_gen << 32) | slot->id;
                                    }
                                }
                            }
                        }
                    }
                    else
                    {
                        for (uint32_t i = 0; match && i < icount; i += 1u)
                        {
                            if (id_map[i] == 0u)
                            {
                                const TapeHeaderIdent* const hi = idents + i;
                                const __m128i key = _mm_loadu_si128((const __m128i*)hi->name16);
                                const TapeSlot* const slot = front_intern_slot_missing_prehashed(F, cache->names + hi->name_off, hi->name_len, hi->name_hash, key, (hi->flags & BUSTER_HIDENT_MAY_PREDEF) != 0);
                                match = slot != NULL && !F->bailed;
                                if (match)
                                {
                                    id_map[i] = slot->id;
                                    if (use_sym_map && hi->name_sym != 0)
                                    {
                                        sym_map[hi->name_sym] = ((uint64_t)unit_gen << 32) | slot->id;
                                    }
                                }
                            }
                        }
                    }
                    if (!match || F->bailed)
                    {
                        continue;
                    }
                    // Replay header state and token stream.
                    if (__builtin_expect(F->snap_capturing, 0))
                    {
                        for (uint32_t i = 0; i < e->dep_count; i += 1u)
                        {
                            if (deps[i].expected_hash == 0)
                            {
                                tape_cache_bloom_set(F->snap_missing_bloom, cache->names + deps[i].name_off, deps[i].name_len);
                            }
                        }
                    }
                    uint32_t sub_info_map[BUSTER_TAPE_HREC_SUBS_MAX];
                    bool ok = true;
                    const TapeHeaderSubFile* const sfs0 = e->sub_file_count != 0 ? (const TapeHeaderSubFile*)(blob + e->sub_files_off) : NULL;
                    if (__builtin_expect(e->sub_file_count == 1u && sfs0->guard_local_id == UINT32_MAX && sfs0->once == 0 && !(F->collecting && e->sub_dep_count != 0), 1))
                    {
                        sub_info_map[0] = cur_info;
                    }
                    else if (e->sub_file_count != 0 || (F->collecting && e->sub_dep_count != 0))
                    {
                        ok = front_header_replay_sub_files_and_deps(F, cache, e, blob, idents, id_map, cur_info, sub_info_map);
                    }
                    Tape* const tape = F->tape;
                    const bool copy_literals = !use_decl_replay || e->body_tok_count != 0;
                    const uint32_t num_base = tape->number_count;
                    const uint32_t str_base = tape->string_count;
                    const uint32_t str_bytes_base = tape->string_bytes_used;
                    if (ok && copy_literals && (e->number_count != 0 || e->string_count != 0))
                    {
                        ok = front_header_replay_literals(F, e, blob, num_base, str_base, str_bytes_base);
                    }
                    if (ok && e->op_count != 0)
                    {
                        ok = (e->body_tok_count == 0 || front_body_reserve(F, e->body_tok_count)) &&
                             (e->param_id_count == 0 || front_reserve(F, &F->parameter_ids, &F->parameter_capacity, F->parameter_count, (uint64_t)F->parameter_count + e->param_id_count, 4, 0)) &&
                             front_reserve(F, &F->macros, &F->macro_capacity, F->macro_count, (uint64_t)F->macro_count + e->op_count, sizeof(FrontMacro), 0) &&
                             front_reserve_zero(F, &F->macro_of, &F->macro_of_capacity, F->macro_of_capacity, (uint64_t)F->tape->idents.count + 1u, 4, 0);
                        for (uint32_t i = 0; ok && i < e->op_count; i += 1u)
                        {
                            const TapeHeaderMacroOp* const op = ops + i;
                            const uint32_t id = id_map[op->name_local_id];
                            if (op->op_kind == BUSTER_TAPE_HOP_UNDEF)
                            {
                                front_undefine(F, id);
                            }
                            else
                            {
                                if ((op->extra & 2u) != 0 || F->macro_of[id] != 0)
                                {
                                    front_undefine(F, id);
                                }
                                TapeSlot* const slot = front_meta(F, id);
                                const bool aliased = (slot->flags & BUSTER_FRONT_SLOT_ALIASED) != 0;
                                if (op->op_kind == BUSTER_TAPE_HOP_LAZY)
                                {
                                    const FrontMacro macro = { .body = op->a, .parameters = sub_info_map[op->b], .flags = op->flags };
                                    (void)front_macro_add_replay(F, slot, &macro, idents[op->name_local_id].name_hash);
                                    if (aliased)
                                    {
                                        front_unalias(F, id);
                                    }
                                }
                                else
                                {
                                    front_header_replay_body_op(F, e, blob, op, id_map, slot, idents[op->name_local_id].name_hash, aliased, num_base, str_base);
                                }
                            }
                        }
                    }
                    if (ok && use_decl_replay)
                    {
                        const uint32_t out = tape->count;
                        ok = front_tape_room(F, out, 1u);
                        if (ok)
                        {
                            const uint32_t ridx = cache->decl_replay_count;
                            const uint32_t id_off = cache->decl_replay_ids_used;
                            const uint32_t nneed = decl->need_count;
                            const uint32_t* const need_lids = nneed != 0 ? (const uint32_t*)(cache->blob_pool + decl->blob_offset + decl->need_lids_off) : NULL;
                            uint32_t* const dst_ids = cache->decl_replay_ids + id_off;
                            for (uint32_t k = 0; k < nneed; k += 1u)
                            {
                                dst_ids[k] = id_map[need_lids[k]];
                            }
                            cache->decl_replay_ids_used = id_off + nneed;
                            cache->decl_replays[ridx] = (TapeDeclReplaySlot){
                                .entry_idx = cur - 1u,
                                .id_off = id_off,
                                .id_count = nneed,
                            };
                            cache->decl_replay_count = ridx + 1u;
                            tape->kinds[out] = TAPE_CACHE_DECL_REPLAY;
                            tape->data[out] = ridx;
                            tape->count = out + 1u;
                            F->depth_scanned_tok = tape->count;
                        }
                    }
                    else if (ok && e->tok_count != 0)
                    {
                        ok = front_header_replay_emit_tokens(F, cache, e, cur - 1u, blob, id_map, icount, num_base, str_base, use_decl_record);
                    }
                    if (ok)
                    {
                        F->bytes_included += e->bytes_included;
                        if (cache->header_hits_cf[cf_idx] < UINT16_MAX)
                        {
                            cache->header_hits_cf[cf_idx] += 1u;
                        }
                        matched_e = e;
                        matched_eidx = cur - 1u;
                    }
                }
            }
            (void)matched_eidx;
            if (matched_e == NULL)
            {
                if (cf_p1 != 0 && checked != 0 && !F->bailed)
                {
                    if (cache->header_misses_cf[cf_idx] < UINT16_MAX)
                    {
                        cache->header_misses_cf[cf_idx] += 1u;
                    }
                    if (checked >= BUSTER_TAPE_CACHE_HEADER_VARIANTS && cache->header_misses_cf[cf_idx] >= 8u &&
                        (uint32_t)cache->header_hits_cf[cf_idx] * 2u < (uint32_t)cache->header_misses_cf[cf_idx])
                    {
                        cache->header_taints[cf_idx] = 255u;
                    }
                }
                if (!replayed_any)
                {
                    result = BUSTER_TAPE_HREPLAY_NONE;
                }
                else
                {
                    if (!cur_entered)
                    {
                        front_file_enter(F, cur_info, false);
                        if (!F->bailed && cur_has_deferred)
                        {
                            front_replay_sync_top(F, F->files + (F->file_depth - 1u), cur_start_cond_sig, cur_guard_cand, cur_resume_offset);
                        }
                    }
                    F->pending = FRONT_STOP_BUDGET;
                    result = BUSTER_TAPE_HREPLAY_CONTINUE;
                }
                running = false;
            }
            else if (matched_e->end_kind == BUSTER_TAPE_HEND_EOF)
            {
                replayed_any = true;
                if (cur_entered)
                {
                    const FrontFile* const top = F->files + (F->file_depth - 1u);
                    F->conditional_count = top->conditional_base;
                    F->file_depth -= 1u;
                    front_sys_note(F);
                    if (__builtin_expect(F->collecting, 0))
                    {
                        front_dependency_surface(F);
                    }
                }
                if (cur_depth_added != 0u)
                {
                    cur_depth_added -= 1u;
                    FrontFile* const top = F->files + (F->file_depth - 1u);
                    cur_info = top->info;
                    cur_entered = true;
                    cur_has_deferred = false;
                    cur_start_offset = front_skip_ws_offset(top->cursor.start, top->cursor.cur, top->cursor.end);
                    cur_resume_offset = (uint32_t)(top->cursor.cur - top->cursor.start);
                    cur_guard_cand = top->guard_candidate;
                    slice_ok = cur_info < 512u && F->info_to_cache[cur_info] != 0 && F->infos[cur_info].loaded != 0 &&
                               cur_start_offset < (uint32_t)(top->cursor.end - top->cursor.start) &&
                               front_cond_sig_pack(F, top, &cur_start_cond_sig);
                }
                else
                {
                    result = BUSTER_TAPE_HREPLAY_EOF;
                    running = false;
                }
            }
            else
            {
                // BUSTER_TAPE_HEND_INCLUDE: try direct guard-skip or literal child chaining before bouncing out.
                replayed_any = true;
                const uint32_t next_guard_cand = matched_e->inc_edge_only != 0
                                                 ? cur_guard_cand
                                                 : (matched_e->end_guard_lid != UINT32_MAX ? cache->hrec_id_map[matched_e->end_guard_lid] : 0u);
                const bool can_chain = base_can_chain && matched_e->inc_cache_file != UINT32_MAX &&
                                       (matched_e->inc_dir_way == UINT32_MAX || matched_e->inc_dir_way == info->directory);
                bool chained = false;
                if (can_chain)
                {
                    const uint16_t gsym = cache->file_guard_sym[matched_e->inc_cache_file];
                    bool skip_child = false;
                    if (gsym != 0u)
                    {
                        const uint64_t gsc = sym_map[gsym];
                        skip_child = (uint32_t)(gsc >> 32) == unit_gen && front_macro_of(F, (uint32_t)gsc) != 0;
                    }
                    uint32_t child_info = UINT32_MAX;
                    if (!skip_child)
                    {
                        child_info = front_header_sub_info(F, cache, matched_e->inc_cache_file, matched_e->inc_system);
                        if (child_info != UINT32_MAX)
                        {
                            skip_child = (F->infos[child_info].guard != 0 && front_macro_of(F, F->infos[child_info].guard) != 0) ||
                                         F->infos[child_info].once != 0;
                        }
                    }
                    if (skip_child)
                    {
                        cur_start_offset = matched_e->inc_next_start_offset;
                        cur_resume_offset = matched_e->inc_after_offset;
                        cur_start_cond_sig = matched_e->end_cond_sig;
                        cur_guard_cand = next_guard_cand;
                        if (cur_entered)
                        {
                            front_replay_sync_top(F, F->files + (F->file_depth - 1u), cur_start_cond_sig, cur_guard_cand, cur_resume_offset);
                        }
                        else
                        {
                            cur_has_deferred = true;
                        }
                        slice_ok = cur_start_offset < info->text_length;
                        chained = true;
                    }
                    else if (child_info != UINT32_MAX && F->infos[child_info].loaded != 0 &&
                             F->file_depth + (cur_entered ? 0u : 1u) < BUSTER_FRONT_FILE_DEPTH)
                    {
                        if (!cur_entered)
                        {
                            front_file_enter(F, cur_info, false);
                        }
                        if (!F->bailed)
                        {
                            front_replay_sync_top(F, F->files + (F->file_depth - 1u), matched_e->end_cond_sig, next_guard_cand, matched_e->inc_after_offset);
                            cur_depth_added += 1u;
                            cur_info = child_info;
                            cur_entered = false;
                            cur_has_deferred = false;
                            const FrontFileInfo* const cinfo = F->infos + child_info;
                            const uint8_t* const cstart = F->text + cinfo->text;
                            cur_start_offset = front_skip_ws_offset(cstart, cstart, cstart + cinfo->text_length);
                            cur_resume_offset = 0u;
                            cur_start_cond_sig = 0u;
                            cur_guard_cand = 0u;
                            slice_ok = cur_start_offset < cinfo->text_length;
                            chained = true;
                        }
                    }
                }
                if (!chained)
                {
                    if (!cur_entered)
                    {
                        front_file_enter(F, cur_info, false);
                    }
                    if (!F->bailed)
                    {
                        front_replay_sync_top(F, F->files + (F->file_depth - 1u), matched_e->end_cond_sig, next_guard_cand, matched_e->end_offset);
                        F->pending = FRONT_STOP_DIRECTIVE;
                    }
                    result = BUSTER_TAPE_HREPLAY_INCLUDE;
                    running = false;
                }
            }
        }
    }
    return result;
}

// Cold Layer 6 fallback helper: materializes a cached Layer 5 slice's full token stream into a TapeCC buffer when
// external type/typedef preconditions mismatch at replay time.
static __attribute__((noinline, cold)) bool tape_front_decl_prepare_tokens(Tape* tape, uint32_t eidx, uint8_t* dst_kinds, uint32_t* dst_data, uint32_t dst_cap, uint32_t* out_count)
{
    TapeFront* const F = tape_front_of(tape);
    CTapeLaneCache* const cache = F != NULL ? F->lane_cache : NULL;
    bool ok = cache != NULL && !F->bailed && F->tape != NULL && F->tape->idents.slots != NULL && eidx < cache->header_count;
    if (ok)
    {
        const TapeHeaderEntry* const e = cache->headers + eidx;
        ok = e->valid != 0 && e->tok_count + 1u <= dst_cap;
        if (ok)
        {
            const uint8_t* const blob = cache->blob_pool + e->blob_offset;
            const TapeHeaderIdent* const idents = e->ident_count != 0 ? (const TapeHeaderIdent*)(blob + e->idents_off) : NULL;
            uint32_t* const id_map = cache->hrec_id_map;
            for (uint32_t i = 0; ok && i < e->ident_count; i += 1u)
            {
                const TapeHeaderIdent* const hi = idents + i;
                const __m128i key = _mm_loadu_si128((const __m128i*)hi->name16);
                const bool may_predef = (hi->flags & BUSTER_HIDENT_MAY_PREDEF) != 0;
                const TapeSlot* slot = front_find_slot_prehashed(F, cache->names + hi->name_off, hi->name_len, hi->name_hash, key, may_predef);
                if (slot == NULL)
                {
                    slot = front_intern_slot_missing_prehashed(F, cache->names + hi->name_off, hi->name_len, hi->name_hash, key, may_predef);
                }
                ok = slot != NULL && !F->bailed;
                if (ok)
                {
                    id_map[i] = slot->id;
                }
            }
            const uint32_t num_base = tape->number_count;
            const uint32_t str_base = tape->string_count;
            const uint32_t str_bytes_base = tape->string_bytes_used;
            if (ok && e->number_count != 0)
            {
                ok = front_reserve(F, &tape->numbers, &tape->number_capacity, num_base, (uint64_t)num_base + e->number_count, sizeof(TapeNumber), 0);
                if (ok)
                {
                    TapeNumber* const ndst = tape->numbers + num_base;
                    memcpy(ndst, blob + e->numbers_off, (size_t)e->number_count * sizeof(TapeNumber));
                    for (uint32_t i = 0; i < e->number_count; i += 1u)
                    {
                        if (ndst[i].type == TAPE_NUMBER_LDOUBLE)
                        {
                            ndst[i].text += str_base;
                        }
                    }
                    tape->number_count = num_base + e->number_count;
                }
            }
            if (ok && e->string_count != 0)
            {
                ok = front_reserve(F, &tape->strings, &tape->string_capacity, str_base, (uint64_t)str_base + e->string_count, sizeof(TapeString), 0) &&
                     front_reserve(F, &tape->string_bytes, &tape->string_bytes_capacity, str_bytes_base, (uint64_t)str_bytes_base + e->string_bytes_len + 1u, 1, 64);
                if (ok)
                {
                    const TapeString* const ssrc = (const TapeString*)(blob + e->strings_off);
                    for (uint32_t s = 0; s < e->string_count; s += 1u)
                    {
                        tape->strings[str_base + s] = (TapeString){
                            .offset = ssrc[s].offset + str_bytes_base,
                            .length = ssrc[s].length,
                            .prefix = ssrc[s].prefix,
                            .flags = ssrc[s].flags,
                        };
                    }
                    if (e->string_bytes_len != 0)
                    {
                        memcpy(tape->string_bytes + str_bytes_base, blob + e->string_bytes_off, e->string_bytes_len);
                    }
                    tape->string_count = str_base + e->string_count;
                    tape->string_bytes_used = str_bytes_base + e->string_bytes_len;
                }
            }
            if (ok)
            {
                const uint8_t* const tk_src = blob + e->tok_kinds_off;
                const uint32_t* const td_src = (const uint32_t*)(blob + e->tok_data_off);
                memcpy(dst_kinds, tk_src, e->tok_count);
                memcpy(dst_data, td_src, (size_t)e->tok_count * 4u);
                for (uint32_t i = 0; i < e->tok_count; i += 1u)
                {
                    const uint8_t k = tk_src[i];
                    if (k == TAPE_IDENT)
                    {
                        dst_data[i] = id_map[td_src[i]];
                    }
                    else if (k == TAPE_NUMBER)
                    {
                        dst_data[i] = num_base + td_src[i];
                    }
                    else if (k == TAPE_STRING)
                    {
                        dst_data[i] = str_base + td_src[i];
                    }
                }
                dst_kinds[e->tok_count] = TAPE_EOF;
                dst_data[e->tok_count] = 0u;
                memset(dst_kinds + e->tok_count + 1u, TAPE_END, BUSTER_TAPE_WINDOW_PAD);
                *out_count = e->tok_count;
            }
        }
    }
    return ok;
}

static void front_header_record_include_link(TapeFront* F, const FrontFile* file, const uint8_t* at, uint32_t after_off, bool angled, uint8_t prev_guard_state, uint32_t found, uint32_t committed_eidx, bool was_hrec)
{
    CTapeLaneCache* const cache = F->lane_cache;
    if (cache != NULL && !F->bailed && found < 512u && F->info_to_cache[found] != 0 && F->infos[found].loaded != 0)
    {
        const uint32_t child_cf = F->info_to_cache[found] - 1u;
        const uint32_t next_start_off = front_skip_ws_offset(file->cursor.start, file->cursor.start + after_off, file->cursor.end);
        const uint32_t dir_way = angled ? UINT32_MAX : F->infos[file->info].directory;
        if (committed_eidx != UINT32_MAX)
        {
            TapeHeaderEntry* const e = cache->headers + committed_eidx;
            e->inc_cache_file = child_cf;
            e->inc_after_offset = after_off;
            e->inc_next_start_offset = next_start_off;
            e->inc_dir_way = dir_way;
            e->inc_system = F->infos[found].system;
        }
        else if (!was_hrec && !F->hrec_active && F->file_depth > 1u && F->raw.count == 0 && !F->nonnull_open &&
                 file->info < 512u && F->info_to_cache[file->info] != 0 && cache->header_count < BUSTER_TAPE_CACHE_HEADERS_MAX)
        {
            const uint32_t cf_idx = F->info_to_cache[file->info] - 1u;
            const uint32_t start_off = (uint32_t)(at - file->cursor.start);
            uint32_t end_cond_sig = 0u;
            if (cache->header_taints[cf_idx] < 255u && front_cond_sig_pack(F, file, &end_cond_sig))
            {
                uint32_t start_cond_sig = (end_cond_sig & ~(UINT32_C(3) << 20)) | ((uint32_t)(prev_guard_state & 3u) << 20);
                if (prev_guard_state != BUSTER_FRONT_GUARD_OPEN)
                {
                    start_cond_sig &= ~(UINT32_C(15) << 22);
                }
                const uint32_t bkt = tape_cache_slice_bucket(cf_idx, start_off, start_cond_sig);
                bool exists = false;
                for (uint32_t cur = cache->header_slice_head[bkt]; cur != 0 && !exists; cur = cache->header_next[cur - 1u])
                {
                    const TapeHeaderEntry* const ce = cache->headers + (cur - 1u);
                    exists = ce->valid != 0 && ce->inc_edge_only != 0 && ce->cache_file == cf_idx && ce->system == file->system &&
                             ce->start_offset == start_off && ce->start_cond_sig == start_cond_sig && ce->inc_dir_way == dir_way;
                }
                if (!exists)
                {
                    const uint32_t eidx = cache->header_count;
                    cache->header_count = eidx + 1u;
                    cache->headers[eidx] = (TapeHeaderEntry){
                        .cache_file = cf_idx,
                        .start_offset = start_off,
                        .end_offset = start_off,
                        .start_cond_sig = start_cond_sig,
                        .end_cond_sig = end_cond_sig,
                        .end_guard_lid = UINT32_MAX,
                        .system = file->system,
                        .valid = 1u,
                        .end_kind = BUSTER_TAPE_HEND_INCLUDE,
                        .decl_state = BUSTER_TAPE_HDECL_DISABLED,
                        .root_dir_way = F->infos[file->info].directory,
                        .inc_cache_file = child_cf,
                        .inc_after_offset = after_off,
                        .inc_next_start_offset = next_start_off,
                        .inc_dir_way = dir_way,
                        .inc_system = F->infos[found].system,
                        .inc_edge_only = 1u,
                    };
                    cache->header_next[eidx] = cache->header_slice_head[bkt];
                    cache->header_slice_head[bkt] = eidx + 1u;
                }
            }
        }
    }
}

static void front_header_after_include(TapeFront* F)
{
    while (F->file_depth > 1u && !F->bailed && !F->hrec_active && F->raw.count == 0 && F->lane_cache != NULL)
    {
        const uint32_t res = front_header_try_replay_slice(F, F->files[F->file_depth - 1u].info, false);
        if (res == BUSTER_TAPE_HREPLAY_EOF)
        {
            continue;
        }
        if (res == BUSTER_TAPE_HREPLAY_INCLUDE)
        {
            break;
        }
        if (!F->bailed && !front_at_immediate_include(F))
        {
            front_header_rec_begin_slice(F, false);
        }
        break;
    }
}
#endif // BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT

// #include and #include_next: the name as the line spells it, or as its expansion does.
static void front_include(TapeFront* F, FrontFile* file, const uint8_t* at, bool next, uint8_t prev_guard_state)
{
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    uint32_t committed_eidx = UINT32_MAX;
    const bool was_hrec = F->hrec_active;
    if (F->hrec_active)
    {
        TapeHeaderRec* const r = F->lane_cache->hrec;
        if (!r->whole)
        {
            const uint32_t end_off = (uint32_t)(at - file->cursor.start);
            const bool commit_inc = F->file_depth == r->depth && end_off > r->start_offset && F->raw.count == 0;
            F->hrec_active = false;
            if (commit_inc)
            {
                committed_eidx = front_header_rec_commit(F, BUSTER_TAPE_HEND_INCLUDE, end_off);
            }
        }
        else if (next && F->file_depth == r->depth)
        {
            r->has_include_next = true;
        }
    }
#else
    (void)prev_guard_state;
#endif
    FrontCursor* const cursor = &file->cursor;
    const uint8_t* q = cursor->cur;
    while (front_is_blank(*q))
    {
        q += 1;
    }
    uint8_t name[BUSTER_FRONT_NAME_BYTES];
    uint32_t length = 0;
    bool angled = false;
    bool ok = true;
    const bool literal_inc = !next && (*q == '"' || *q == '<');
    uint32_t after_off = 0u;
    if (*q == '"' || *q == '<')
    {
        const uint8_t close = *q == '"' ? '"' : '>';
        const uint8_t* r = q + 1;
        while (*r != close && *r != '\n' && *r != 0)
        {
            r += 1;
        }
        angled = *q == '<';
        length = (uint32_t)(r - (q + 1));
        ok = *r == close && length != 0 && length < sizeof(name);
        if (ok)
        {
            memcpy(name, q + 1, length);
            cursor->cur = r + 1;
            ok = front_line_empty(F, cursor);
            after_off = (uint32_t)(cursor->cur - file->cursor.start);
        }
    }
    else
    {
        // A name the line's macros make: one string, or the spellings from < to > with no white space inside.
        FrontLineRun run;
        ok = front_lex_line(F, &F->line, cursor) == FRONT_STOP_LINE && front_line_tokens(F, &F->line) && front_line_expand(F, (uint32_t)(at - F->text), &run);
        if (ok)
        {
            const FrontTok* const toks = F->obuf + run.start;
            if (run.count == 1 && toks[0].kind == TAPE_STRING && F->text[toks[0].spell] == '"')
            {
                length = front_spelling_length(F, toks[0].spell) - 2u;
                ok = length != 0 && length < sizeof(name);
                if (ok)
                {
                    memcpy(name, F->text + toks[0].spell + 1u, length);
                }
            }
            else if (run.count >= 3 && toks[0].kind == TAPE_LT && toks[run.count - 1u].kind == TAPE_GT)
            {
                angled = true;
                for (uint32_t i = 1; ok && i + 1u < run.count; i += 1)
                {
                    const uint32_t piece = front_spelling_length(F, toks[i].spell);
                    ok = (i == 1 || (toks[i].flags & BUSTER_FRONT_TOK_SPACE) == 0) && length + piece < sizeof(name);
                    if (ok)
                    {
                        memcpy(name + length, F->text + toks[i].spell, piece);
                        length += piece;
                    }
                }
                ok = ok && length != 0 && (toks[run.count - 1u].flags & BUSTER_FRONT_TOK_SPACE) == 0 && (toks[1].flags & BUSTER_FRONT_TOK_SPACE) == 0;
            }
            else
            {
                ok = false;
            }
            front_line_expand_end(F, &run);
        }
    }
    if (!ok)
    {
        front_bail(F, "an #include the front doesn't take");
    }
    else if (F->nonnull_open)
    {
        // clang's error: no file is included inside a #pragma clang assume_nonnull region (front_pragma_nonnull).
        front_bail(F, "an #include inside a #pragma clang assume_nonnull region");
    }
    else
    {
        int fd = -1;
        uint32_t way = UINT32_MAX;
        const uint32_t found = front_include_find(F, name, length, angled, next, &fd, &way);
        struct stat fd_stat;
        bool has_fd_stat = false;
        if (__builtin_expect(F->collecting, 0) && found != UINT32_MAX && !F->bailed)
        {
            // -MD: the reading is recorded whether or not its guard or #pragma once skips it, as the full pipeline's
            // pp_enter_file observes a file before its guard: a system header's where the search directory that found
            // it or the includer is one's. The file's identity is the descriptor's, from the one fstat it takes here
            // (the same fstat the load below reuses), not a second stat by its path.
            if (fd >= 0 && F->infos[found].identified == 0 && fstat(fd, &fd_stat) == 0)
            {
                front_identify(F, found, &fd_stat);
                has_fd_stat = true;
            }
            (void)front_dependency_observe(F, found, (way != UINT32_MAX && F->directory_system[way] != 0) || file->system != 0);
        }
        if (F->bailed)
        {
            if (fd >= 0)
            {
                (void)close(fd);
            }
        }
        else if (found == UINT32_MAX)
        {
            front_bail(F, "an #include of a file the search doesn't find");
        }
        else
        {
            const FrontFileInfo* const info = F->infos + found;
            bool guarded = info->guard != 0 && front_macro_of(F, info->guard) != 0;
            if (__builtin_expect(F->request->shown != NULL, 0) && !guarded)
            {
                guarded = front_shown_guarded(F, found, fd, &fd_stat, &has_fd_stat);
            }
            const bool once_skip = !guarded && front_once_seen(F, found, fd, &fd_stat, &has_fd_stat);
            if (guarded || once_skip)
            {
                // Nothing of it would be read again.
                if (fd >= 0)
                {
                    (void)close(fd);
                }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
                if (F->hrec_active)
                {
                    if (guarded)
                    {
                        front_hrec_read_exist_id(F, info->guard, true);
                    }
                    else
                    {
                        const TapeHeaderRec* const r = F->lane_cache->hrec;
                        bool in_sub = false;
                        for (uint32_t s = 0u; s < r->sub_count && !in_sub; s += 1u)
                        {
                            in_sub = r->sub_infos[s] == found;
                        }
                        if (!in_sub)
                        {
                            front_hrec_taint(F, "nested_once");
                        }
                    }
                }
                if (literal_inc)
                {
                    front_header_record_include_link(F, file, at, after_off, angled, prev_guard_state, found, committed_eidx, was_hrec);
                }
                if (!F->bailed && !F->hrec_active && F->file_depth > 1u && F->lane_cache != NULL)
                {
                    front_header_after_include(F);
                }
#else
                (void)literal_inc;
                (void)after_off;
#endif
            }
            else
            {
                bool loaded = info->loaded != 0;
                if (!loaded)
                {
                    if (fd < 0)
                    {
                        fd = open((const char*)(F->names + info->path), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
                        has_fd_stat = false;
                    }
                    loaded = fd >= 0 && front_file_load(F, fd, found, has_fd_stat ? &fd_stat : NULL);
                }
                else if (fd >= 0)
                {
                    (void)close(fd);
                }
                if (!loaded)
                {
                    front_bail(F, "an included file that can't be read");
                }
                else
                {
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
                    if (literal_inc)
                    {
                        front_header_record_include_link(F, file, at, after_off, angled, prev_guard_state, found, committed_eidx, was_hrec);
                    }
                    const uint32_t replay = F->lane_cache != NULL ? front_header_try_replay_slice(F, found, true) : BUSTER_TAPE_HREPLAY_NONE;
                    if (replay == BUSTER_TAPE_HREPLAY_EOF)
                    {
                        if (!F->bailed && F->file_depth > 1u && F->lane_cache != NULL)
                        {
                            front_header_after_include(F);
                        }
                    }
                    else if (replay == BUSTER_TAPE_HREPLAY_CONTINUE)
                    {
                        if (!F->bailed && F->lane_cache != NULL && !front_at_immediate_include(F))
                        {
                            front_header_rec_begin_slice(F, false);
                        }
                    }
                    else if (replay == BUSTER_TAPE_HREPLAY_NONE)
                    {
                        // -H's (#4251): a file entered from one the main file's includes reached, at its depth. (A
                        // lane's cache is a command of several units, whose -H is the full pipeline's: no replay here
                        // is one -H would have listed.)
                        const uint32_t parent = F->request->shown != NULL ? F->files[F->file_depth - 1u].shown : 0u;
                        front_file_enter(F, found, false);
                        if (__builtin_expect(parent != 0, 0) && !F->bailed)
                        {
                            front_shown_entered(F, found, parent);
                        }
                        if (!F->bailed && F->lane_cache != NULL && !front_at_immediate_include(F))
                        {
                            front_header_rec_begin_slice(F, false);
                        }
                    }
#else
                    (void)literal_inc;
                    (void)after_off;
#if BUSTER_TAPE_REPORT
                    F->report_include_at = (uint32_t)(at - F->text);
#endif
                    // -H's (#4251): a file entered from one the main file's includes reached, at its depth.
                    const uint32_t parent = F->request->shown != NULL ? F->files[F->file_depth - 1u].shown : 0u;
                    front_file_enter(F, found, false);
#if BUSTER_TAPE_REPORT
                    F->report_include_at = BUSTER_TAPE_PLACE_NONE;
#endif
                    if (__builtin_expect(parent != 0, 0) && !F->bailed)
                    {
                        front_shown_entered(F, found, parent);
                    }
#endif
                }
            }
        }
    }
}

// The top file's end: its conditionals must be closed; its guard, if it has one, is remembered.
static void front_file_end(TapeFront* F)
{
    FrontFile* const file = F->files + (F->file_depth - 1u);
    if (F->conditional_count != file->conditional_base)
    {
        front_bail(F, "a conditional without its #endif");
    }
    else if (F->file_depth == 1u && F->pack_depth != 0)
    {
        // clang says a #pragma pack(push) left open at the unit's end (-Wpragma-pack, #3820).
        front_bail(F, "a #pragma pack(push) without its pop at the unit's end");
    }
    else if (F->nonnull_open)
    {
        // clang's error: a #pragma clang assume_nonnull region not ended in its file (front_pragma_nonnull).
        front_bail(F, "a #pragma clang assume_nonnull region open at its file's end");
    }
    else
    {
        if (file->guard_state == BUSTER_FRONT_GUARD_CLOSED)
        {
            F->infos[file->info].guard = file->guard_candidate;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
            if (F->lane_cache != NULL && file->guard_candidate != 0 && file->info < 512u && F->info_to_cache[file->info] != 0)
            {
                CTapeLaneCache* const cache = F->lane_cache;
                const uint32_t cf = F->info_to_cache[file->info] - 1u;
                if (cache->file_guard_sym[cf] == 0)
                {
                    const TapeIdents* const tids = &F->tape->idents;
                    uint16_t gsym = 0u;
                    (void)tape_cache_name_intern_sym(cache, (const uint8_t*)tape_ident_text(tids, file->guard_candidate), tape_ident_length(tids, file->guard_candidate), &gsym);
                    cache->file_guard_sym[cf] = gsym;
                }
            }
            if (__builtin_expect(F->hrec_active, 0))
            {
                TapeHeaderRec* const r = F->lane_cache->hrec;
                for (uint32_t s = 0; s < r->sub_count; s += 1u)
                {
                    if (r->sub_infos[s] == file->info)
                    {
                        r->sub_guards[s] = file->guard_candidate;
                    }
                }
            }
#endif
        }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
        const bool commit_hrec = F->hrec_active && F->file_depth == F->lane_cache->hrec->depth;
#endif
        F->file_depth -= 1;
        front_sys_note(F);
        if (F->file_depth == 0)
        {
            F->unit_done = true;
        }
        else if (__builtin_expect(F->collecting, 0))
        {
            front_dependency_surface(F);
        }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
        if (__builtin_expect(commit_hrec, 0))
        {
            F->hrec_active = false;
            (void)front_header_rec_commit(F, BUSTER_TAPE_HEND_EOF, 0u);
        }
        if (!F->bailed && F->file_depth > 1u && F->lane_cache != NULL)
        {
            front_header_after_include(F);
        }
#endif
    }
}

#if BUSTER_TAPE_DWARF
// ---------------------------------------------------------------------------------------------------------------------
// -g: where every token of the window was written (Tape.lines, Tape.line_files). The lexer keeps no place a token,
// only a record a block (FrontRecord), so the lines are made from the records once a segment is lexed: a block's
// newlines are one compare, their count before each of its bytes a multiplication and a permute, and its tokens' own
// one compress. A segment's resolution then copies the lines of the tokens it copies and gives an expansion's tokens
// the line of the name that was expanded.

// The newest file of this name, or an empty slot. A physical file always gets a new row, even when #line already
// named it; keeping the latest index reproduces the backward search when a later #line names that file again.
static uint16_t* front_source_slot(const Tape* tape, uint16_t* slots, uint32_t count, const uint8_t* name, uint32_t length)
{
    uint32_t at = front_path_hash(name, length) & (count - 1u);
    while (slots[at] != 0)
    {
        const TapeSourceFile* const file = tape->files + (slots[at] - 1u);
        if (file->length == length && memcmp(tape->file_names + file->name, name, length) == 0) { break; }
        at = (at + 1u) & (count - 1u);
    }
    return slots + at;
}

// A debug build with enough files to need an index. The slots stay at most half full. Replaying the rows in
// insertion order also handles a physical and a presumed file with the same spelling.
static bool front_source_grow_slots(TapeFront* F)
{
    Tape* const tape = F->tape;
    const uint32_t count = 1u << (32u - (uint32_t)__builtin_clz(2u * tape->file_count + 1u));
    uint16_t* const slots = (uint16_t*)front_heap_zero(F, (uint64_t)count * sizeof(*slots), 64);
    if (slots == NULL) { return false; }
    for (uint32_t i = 0; i < tape->file_count; i += 1)
    {
        const TapeSourceFile* const file = tape->files + i;
        *front_source_slot(tape, slots, count, tape->file_names + file->name, file->length) = (uint16_t)(i + 1u);
    }
    F->source_file_slots = slots;
    F->source_slot_count = count;
    return true;
}

// A name's place among the tape's files. A small generated parser often alternates just its own name and its
// grammar's; the backward search also leaves units without named #line directives free of any index upkeep.
static uint32_t front_source_file(TapeFront* F, const uint8_t* name, uint32_t length, bool system, bool search)
{
    Tape* const tape = F->tape;
    uint16_t* slot = NULL;
    if (F->source_file_slots != NULL || (search && tape->file_count >= 16u))
    {
        if ((tape->file_count + 1u) * 2u > F->source_slot_count && !front_source_grow_slots(F)) { return 0; }
        slot = front_source_slot(tape, F->source_file_slots, F->source_slot_count, name, length);
        if (search && *slot != 0) { return *slot - 1u; }
    }
    else if (search)
    {
        for (uint32_t i = tape->file_count; i != 0; i -= 1)
        {
            const TapeSourceFile* const file = tape->files + (i - 1u);
            if (file->length == length && memcmp(tape->file_names + file->name, name, length) == 0) { return i - 1u; }
        }
    }
    if (tape->file_count + 1u >= tape->file_capacity || (uint64_t)tape->file_names_used + length + 1u > tape->file_names_capacity || length == 0)
    {
        front_bail(F, "more source files than the debug information's tables hold, or one without a name");
        return 0;
    }
    const uint32_t index = tape->file_count;
    tape->files[index] = (TapeSourceFile){ .name = tape->file_names_used, .length = length, .system = (uint8_t)system };
    memcpy(tape->file_names + tape->file_names_used, name, length);
    tape->file_names[tape->file_names_used + length] = 0;
    tape->file_names_used += length + 1u;
    tape->file_count = index + 1u;
    _Static_assert(BUSTER_TAPE_SOURCE_FILES_MAX <= UINT16_MAX + 1u, "every file row plus one fits a debug name slot");
    if (slot != NULL) { *slot = (uint16_t)(index + 1u); }
    return index;
}

// The place of the file being read among the tape's files: its own, until a #line renames it.
static uint32_t front_source_file_of(TapeFront* F, FrontFile* file)
{
    if (file->source_file == 0)
    {
        FrontFileInfo* const info = F->infos + file->info;
        if (info->source_file == 0)
        {
            info->source_file = front_source_file(F, F->names + info->path, info->path_length, info->system != 0, false) + 1u;
        }
        file->source_file = info->source_file;
    }
    return file->source_file - 1u;
}

// A #line took effect (front_directive has set the file's anchor and number): the lines go on from there, and the
// tokens after it are the named file's (`name`: its string, or UINT32_MAX for a #line without one).
static void front_source_renamed(TapeFront* F, FrontFile* file, uint32_t name)
{
    file->source_anchor = file->line_anchor;
    file->source_known = NULL;
    file->source_line = file->line_number;
    if (name != UINT32_MAX)
    {
        const TapeString string = F->tape->strings[name];
        file->source_file = front_source_file(F, F->tape->string_bytes + string.offset, string.length, file->system != 0, true) + 1u;
    }
}

// The tape's tokens that have no line yet take this one.
static void front_source_fill(TapeFront* F, uint32_t line)
{
    Tape* const tape = F->tape;
    const uint32_t from = F->tape_lined;
    const uint32_t to = tape->count;
    if (from < to && tape->lines != NULL)
    {
        // (Past `to` by less than a store: the arrays have the tape's room after what they hold.)
        const __m512i lines = _mm512_set1_epi32((int)line);
        for (uint32_t i = from; i < to; i += 16)
        {
            _mm512_storeu_si512(tape->lines + i, lines);
        }
        F->source_last_line = line;
        F->tape_lined = to;
    }
}

// The tape's tokens that have no file yet are this one's: a segment's tokens once it is resolved (a macro's
// expansion is where its name was written), and what a directive put on the tape before it.
static void front_source_files(TapeFront* F, uint16_t file)
{
    Tape* const tape = F->tape;
    const uint32_t from = F->tape_filed;
    const uint32_t to = tape->count;
    if (from < to && tape->line_files != NULL)
    {
        const __m512i files = _mm512_set1_epi16((short)file);
        for (uint32_t i = from; i < to; i += 32)
        {
            _mm512_storeu_si512(tape->line_files + i, files);
        }
        F->source_last_file = file;
        F->tape_filed = to;
    }
}

// A run of raw tokens was copied to the tape's end (its count not yet raised): their lines with them.
static inline void front_source_run(TapeFront* F, uint32_t raw_first, uint32_t run)
{
    Tape* const tape = F->tape;
    const uint32_t at = tape->count;
    for (uint32_t i = 0; i < run; i += 16)
    {
        _mm512_storeu_si512(tape->lines + at + i, _mm512_loadu_si512(F->raw_lines + raw_first + i));
    }
    F->source_last_line = F->raw_lines[raw_first + run - 1u];
    F->tape_lined = at + run;
}

// The lines of the raw segment's tokens that have none yet: the records a lexer call just added, which are of `file`'s
// text. (The last record lined before is done again: a literal may have taken its prefix's identifier back and stand
// in its place.) A record is a block of 64 bytes and the tokens that start in it. The line at its start is the line at
// the block before it and that block's newlines up to here, which are kept from when it was the record (so a block's
// text is looked at once); a block further on, or the first after the file's start or a #line, is counted up to.
static void front_source_lines(TapeFront* F, FrontFile* file)
{
    const FrontSink* const raw = &F->raw;
    F->source_segment_file = (uint16_t)front_source_file_of(F, file);
    if (front_reserve(F, &F->raw_lines, &F->raw_lines_capacity, raw->capacity < F->raw_lines_capacity ? raw->capacity : F->raw_lines_capacity, raw->capacity, 4, BUSTER_FRONT_SLACK))
    {
        const __m512i newline = _mm512_set1_epi8('\n');
        const __m512i indices = _mm512_set_epi64(0x3f3e3d3c3b3a3938ll, 0x3736353433323130ll, 0x2f2e2d2c2b2a2928ll, 0x2726252423222120ll, 0x1f1e1d1c1b1a1918ll, 0x1716151413121110ll, 0x0f0e0d0c0b0a0908ll,
                                                 0x0706050403020100ll);
        uint32_t* const raw_lines = F->raw_lines;
        const FrontRecord* const records = raw->records;
        const uint8_t* const text = F->text;
        const uint8_t* anchor = file->source_anchor;
        // Where the newlines of 64 bytes are known (`anchor_ends`): the anchor, or nowhere yet.
        const uint8_t* known = file->source_known;
        uint64_t anchor_ends = file->source_ends;
        uint32_t line = file->source_line;
        for (uint32_t r = F->raw_lined != 0 ? F->raw_lined - 1u : 0; r < raw->record_count; r += 1)
        {
            const FrontRecord* const record = records + r;
            const uint8_t* const at = text + record->text;
            uint64_t ends = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(at), newline);
            const uint64_t ahead = (uint64_t)((uintptr_t)at - (uintptr_t)known);
            if (__builtin_expect(ahead <= 64u, 1))
            {
                line += (uint32_t)_mm_popcnt_u64(_bzhi_u64(anchor_ends, (uint32_t)ahead));
                anchor = at;
                known = at;
                anchor_ends = ends;
            }
            else if (at >= anchor)
            {
                while (anchor + 64 <= at)
                {
                    line += (uint32_t)_mm_popcnt_u64(_mm512_cmpeq_epi8_mask(_mm512_loadu_si512(anchor), newline));
                    anchor += 64;
                }
                line += (uint32_t)_mm_popcnt_u64(_bzhi_u64(_mm512_cmpeq_epi8_mask(_mm512_loadu_si512(anchor), newline), (uint32_t)(at - anchor)));
                anchor = at;
                known = at;
                anchor_ends = ends;
            }
            else
            {
                // A #line's anchor is the start of the line after it, and the lexer goes on from the directive's own
                // end: the block's newlines before the anchor are not among the lines counted from it.
                const uint64_t before = (uint64_t)(anchor - at);
                ends &= ~_bzhi_u64(~UINT64_C(0), before < 64u ? (uint32_t)before : 64u);
            }
            // The newlines before each token: the block's tokens and newlines are its events, in the text's order
            // (`order`: a 1 is a newline), and a token's place among the events less its place among the tokens is
            // the newlines before it. The tokens' places among the events are the indices of the order's zeros,
            // compressed together. (Past the block's tokens the zeros go on: lanes no token reads.)
            const uint64_t starts = record->starts;
            const uint64_t order = _pext_u64(ends, starts | ends);
            __m512i deltas = _mm512_sub_epi8(_mm512_maskz_compress_epi8((__mmask64)~order, indices), indices);
            const __m512i base = _mm512_set1_epi32((int)line);
            const uint32_t count = (uint32_t)_mm_popcnt_u64(starts);
            uint32_t* const out = raw_lines + record->first;
            _mm512_storeu_si512(out, _mm512_add_epi32(base, _mm512_cvtepu8_epi32(_mm512_castsi512_si128(deltas))));
            for (uint32_t i = 16; i < count; i += 16)
            {
                deltas = _mm512_alignr_epi32(_mm512_setzero_si512(), deltas, 4);
                _mm512_storeu_si512(out + i, _mm512_add_epi32(base, _mm512_cvtepu8_epi32(_mm512_castsi512_si128(deltas))));
            }
        }
        F->raw_lined = raw->record_count;
        file->source_anchor = anchor;
        file->source_known = known;
        file->source_ends = anchor_ends;
        file->source_line = line;
    }
}
#endif

// ---------------------------------------------------------------------------------------------------------------------
// AVX-512 raw-byte hex array initializer fast path (#3743): parses dense runs of comma-terminated `0xHH,` literals
// directly from source bytes into Tape.raw_byte_buf at 15+ GB/s, emitting one TAPE_RAW_BYTES token instead of 2 tokens
// per byte. Only triggers after a verified `= {` initializer context (never function calls or compound literals).

static bool front_raw_hex_context(const TapeFront* F, const Tape* tape, bool* need_comma)
{
    const uint32_t n = tape->count;
    const uint8_t* const k = tape->kinds;
    bool ok = false;
    *need_comma = false;
    if (n == 0)
    {
        ok = F->in_raw_hex_init;
        *need_comma = ok && F->in_raw_hex_need_comma;
    }
    else if (n >= 1u && k[n - 1u] == TAPE_RAW_BYTES)
    {
        ok = true;
    }
    else if (n >= 2u && k[n - 1u] == TAPE_LBRACE && k[n - 2u] == TAPE_ASSIGN)
    {
        ok = true;
    }
    else if ((n >= 2u && ((k[n - 1u] == TAPE_COMMA && BUSTER_TAPE_KIND_INT(k[n - 2u])) || (BUSTER_TAPE_KIND_INT(k[n - 1u]) && k[n - 2u] == TAPE_COMMA))) ||
             (n == 1u && F->in_raw_hex_init && ((F->in_raw_hex_need_comma && k[0] == TAPE_COMMA) || (!F->in_raw_hex_need_comma && BUSTER_TAPE_KIND_INT(k[0])))))
    {
        const bool trailing_int = BUSTER_TAPE_KIND_INT(k[n - 1u]);
        uint32_t j = trailing_int ? n - 1u : n;
        // (Sixteen tokens at a time where they are all int and comma pairs, a bit pattern's TAPE_INT_PATTERN among
        // the ints.)
        const __m128i pairs = _mm_set1_epi16(TAPE_INT | (TAPE_COMMA << 8));
        const __m128i pattern_pairs = _mm_set1_epi16(TAPE_INT_PATTERN | (TAPE_COMMA << 8));
        while (j >= 16u && (_mm_cmpeq_epi8_mask(_mm_loadu_si128((const __m128i*)(k + j - 16u)), pairs) |
                            _mm_cmpeq_epi8_mask(_mm_loadu_si128((const __m128i*)(k + j - 16u)), pattern_pairs)) == 0xffffu)
        {
            j -= 16u;
        }
        while (j >= 2u && k[j - 1u] == TAPE_COMMA && BUSTER_TAPE_KIND_INT(k[j - 2u]))
        {
            j -= 2u;
        }
        if (j == 0)
        {
            ok = F->in_raw_hex_init && !F->in_raw_hex_need_comma;
        }
        else if (j == 1u && k[0] == TAPE_COMMA)
        {
            ok = F->in_raw_hex_init && F->in_raw_hex_need_comma;
        }
        else
        {
            ok = (j >= 1u && k[j - 1u] == TAPE_RAW_BYTES) || (j >= 2u && k[j - 1u] == TAPE_LBRACE && k[j - 2u] == TAPE_ASSIGN);
        }
        *need_comma = ok && trailing_int;
    }
    return ok;
}

static __attribute__((noinline)) bool front_try_raw_hex_bytes(TapeFront* F, FrontFile* file)
{
    Tape* const tape = F->tape;
    bool need_comma = false;
    bool emitted = false;
    if (front_raw_hex_context(F, tape, &need_comma))
    {
        FrontCursor* const cursor = &file->cursor;
        const uint8_t* p = cursor->cur;
        const uint8_t* const end = cursor->end;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
        {
            p += 1;
        }
        const uint8_t* comma_at = NULL;
        bool ready = true;
        if (need_comma)
        {
            ready = p < end && *p == ',';
            if (ready)
            {
                comma_at = p;
                p += 1;
                while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
                {
                    p += 1;
                }
            }
        }
        // Quick probe: require `0xHH,` at start before allocating or entering the AVX-512 loop.
        if (ready && p + 64 <= end && p[0] == '0' && (p[1] | 0x20u) == 'x')
        {
            const uint64_t avail_src = (uint64_t)(end - p);
            const uint64_t raw_chunk = avail_src / 5u + 32u < (UINT64_C(1) << 16) ? avail_src / 5u + 32u : (UINT64_C(1) << 16);
            const uint64_t buf_left = tape->raw_byte_buf_used < BUSTER_TAPE_RAW_BYTE_BUF_MAX ? BUSTER_TAPE_RAW_BYTE_BUF_MAX - tape->raw_byte_buf_used : 0u;
            const uint64_t add_bytes = raw_chunk < buf_left ? raw_chunk : buf_left;
            const uint64_t want_entries = tape->raw_bytes_count < 64u ? 64u : (uint64_t)tape->raw_bytes_count + 1u;
            const uint64_t want_buf = (uint64_t)tape->raw_byte_buf_used + add_bytes;
            const bool have_room = tape->raw_bytes_count < BUSTER_TAPE_RAW_BYTES_MAX && add_bytes >= 32u &&
                                   front_reserve(F, &tape->raw_bytes, &tape->raw_bytes_capacity, tape->raw_bytes_count, want_entries, sizeof(TapeRawBytes), 0u) &&
                                   front_reserve(F, &tape->raw_byte_buf, &tape->raw_byte_buf_capacity, tape->raw_byte_buf_used, want_buf < 4096u ? 4096u : want_buf, 1u, 16u);
            if (have_room && tape->raw_bytes != NULL && tape->raw_byte_buf != NULL && tape->raw_bytes_count < tape->raw_bytes_capacity)
            {
                static const uint8_t hex_low_bytes[64] = {
                    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                };
                static const uint8_t hex_high_bytes[64] = {
                    0x80, 10, 11, 12, 13, 14, 15, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                    0x80, 10, 11, 12, 13, 14, 15, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                    0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                };
                static const uint8_t hi_idx_bytes[64] = {
                    2, 7, 12, 17, 22, 27, 32, 37, 42, 47, 52, 57, 0, 0, 0, 0,
                    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                };
                static const uint8_t lo_idx_bytes[64] = {
                    3, 8, 13, 18, 23, 28, 33, 38, 43, 48, 53, 58, 0, 0, 0, 0,
                    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                };
                const __m512i hex_low = _mm512_loadu_si512(hex_low_bytes);
                const __m512i hex_high = _mm512_loadu_si512(hex_high_bytes);
                const __m512i hi_idx = _mm512_loadu_si512(hi_idx_bytes);
                const __m512i lo_idx = _mm512_loadu_si512(lo_idx_bytes);
                const __m512i b_sp = _mm512_set1_epi8(' ');
                const __m512i b_nl = _mm512_set1_epi8('\n');
                const __m512i b_cr = _mm512_set1_epi8('\r');
                const __m512i b_tb = _mm512_set1_epi8('\t');
                const __m512i b_0 = _mm512_set1_epi8('0');
                const __m512i b_20 = _mm512_set1_epi8(0x20);
                const __m512i b_x = _mm512_set1_epi8('x');
                const __m512i b_cm = _mm512_set1_epi8(',');
                const uint64_t pos0 = UINT64_C(0x0084210842108421);
                const uint64_t pos1 = pos0 << 1;
                const uint64_t pos23 = (pos0 << 2) | (pos0 << 3);
                const uint64_t pos4 = pos0 << 4;
                const uint64_t no_gap = pos0 | pos1 | (pos0 << 2);
                const uint8_t* const blob_start = p;
                const uint32_t out_base = tape->raw_byte_buf_used;
                uint8_t* const out_ptr = tape->raw_byte_buf + out_base;
                const uint32_t out_limit = tape->raw_byte_buf_capacity - out_base >= 32u ? tape->raw_byte_buf_capacity - out_base - 16u : 0u;
                uint32_t total = 0;
                __m128i max_vec = _mm_setzero_si128();
                bool scanning = true;
                while (scanning && p + 64 <= end && total + 16u <= out_limit)
                {
                    _mm_prefetch((const char*)(p + 1024), _MM_HINT_T0);
                    const __m512i v = _mm512_loadu_si512(p);
                    const uint64_t ws = (uint64_t)(_mm512_cmpeq_epi8_mask(v, b_sp) | _mm512_cmpeq_epi8_mask(v, b_nl) |
                                                   _mm512_cmpeq_epi8_mask(v, b_cr) | _mm512_cmpeq_epi8_mask(v, b_tb));
                    const uint64_t non_ws = ~ws;
                    if (non_ws == 0)
                    {
                        p += 64;
                    }
                    else
                    {
                        const uint32_t n = (uint32_t)_mm_popcnt_u64(non_ws);
                        const uint32_t k_max = n / 5u;
                        if (k_max == 0)
                        {
                            const uint32_t skip = (uint32_t)_tzcnt_u64(non_ws);
                            if (skip != 0)
                            {
                                p += skip;
                            }
                            else
                            {
                                scanning = false;
                            }
                        }
                        else
                        {
                            const __m512i compact = _mm512_maskz_compress_epi8((__mmask64)non_ws, v);
                            const __m512i nibbles = _mm512_permutex2var_epi8(hex_low, compact, hex_high);
                            const uint64_t m_zero = (uint64_t)_mm512_cmpeq_epi8_mask(compact, b_0);
                            const uint64_t m_x = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_or_si512(compact, b_20), b_x);
                            const uint64_t m_cm = (uint64_t)_mm512_cmpeq_epi8_mask(compact, b_cm);
                            const uint64_t bad_hex = (uint64_t)_mm512_movepi8_mask(_mm512_or_si512(nibbles, compact));
                            const uint64_t gap = _pext_u64(ws >> 1, non_ws);
                            const uint64_t valid_len = _bzhi_u64(~UINT64_C(0), k_max * 5u);
                            const uint64_t bad = ((~m_zero & pos0) | (~m_x & pos1) | (bad_hex & pos23) | (~m_cm & pos4) | (gap & no_gap)) & valid_len;
                            const uint32_t k = bad == 0 ? k_max : (uint32_t)_tzcnt_u64(bad) / 5u;
                            if (k != 0)
                            {
                                const __m128i hi = _mm512_castsi512_si128(_mm512_permutexvar_epi8(hi_idx, nibbles));
                                const __m128i lo = _mm512_castsi512_si128(_mm512_permutexvar_epi8(lo_idx, nibbles));
                                const __m128i packed = _mm_or_si128(_mm_slli_epi16(hi, 4), lo);
                                const __mmask16 keep = (__mmask16)((1u << k) - 1u);
                                max_vec = _mm_max_epu8(max_vec, _mm_maskz_mov_epi8(keep, packed));
                                _mm_storeu_si128((__m128i*)(out_ptr + total), packed);
                                total += k;
                                const uint64_t comma_bit = _pdep_u64(UINT64_C(1) << (k * 5u - 1u), non_ws);
                                p += (uint32_t)_tzcnt_u64(comma_bit) + 1u;
                            }
                            if (bad != 0)
                            {
                                scanning = false;
                            }
                        }
                    }
                }
                if (total >= 16u)
                {
                    // Horizontal unsigned byte max across max_vec.
                    __m128i mx = _mm_max_epu8(max_vec, _mm_srli_si128(max_vec, 8));
                    mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 4));
                    mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 2));
                    mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 1));
                    const uint32_t rb_index = tape->raw_bytes_count;
                    tape->raw_bytes[rb_index] = (TapeRawBytes){ .offset = out_base, .length = total, .max_byte = (uint8_t)_mm_cvtsi128_si32(mx) };
                    tape->raw_bytes_count = rb_index + 1u;
                    tape->raw_byte_buf_used = out_base + total;
                    FrontSink* const raw = &F->raw;
                    if (comma_at != NULL)
                    {
                        raw->kinds[raw->count] = TAPE_COMMA;
                        raw->data[raw->count] = 0;
                        raw->records[raw->record_count] = (FrontRecord){ .starts = 1, .text = (uint32_t)(comma_at - F->text), .first = raw->count };
                        raw->count += 1;
                        raw->record_count += 1;
                    }
                    raw->kinds[raw->count] = TAPE_RAW_BYTES;
                    raw->data[raw->count] = rb_index;
                    raw->records[raw->record_count] = (FrontRecord){ .starts = 1, .text = (uint32_t)(blob_start - F->text), .first = raw->count };
                    raw->count += 1;
                    raw->record_count += 1;
                    cursor->cur = p;
                    cursor->fresh_at = p;
                    cursor->fresh = p == cursor->start || p[-1] == '\n';
                    emitted = true;
                }
            }
        }
    }
    return emitted;
}

// Skip ASCII whitespace and C/C++ comments using 64-byte AVX-512 scans; returns NULL on unclosed comment or backslash-newline splice.
static inline const uint8_t* front_raw_skip_ws_comments(const uint8_t* p, const uint8_t* end, bool* fresh)
{
    bool ok = true;
    bool looping = true;
    while (looping && p < end)
    {
        const uint8_t c = *p;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f')
        {
            p += 1;
        }
        else if (c == '\n')
        {
            *fresh = true;
            p += 1;
        }
        else if (c == '/' && p + 1 < end && p[1] == '*')
        {
            p += 2;
            bool in_c = true;
            while (in_c)
            {
                if (p >= end)
                {
                    ok = false;
                    in_c = false;
                    looping = false;
                }
                else
                {
                    const __m512i v0 = _mm512_loadu_si512(p);
                    const __m512i v1 = _mm512_loadu_si512(p + 1);
                    const uint64_t star0 = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('*'));
                    const uint64_t slash1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('/'));
                    const uint64_t bslash1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('\\'));
                    const uint64_t nul0 = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8(0));
                    const uint64_t hit = (star0 & (slash1 | bslash1)) | nul0;
                    if (hit == 0)
                    {
                        p += 64;
                    }
                    else
                    {
                        const uint32_t off = (uint32_t)_tzcnt_u64(hit);
                        if (p + off + 1 < end && p[off] == '*' && p[off + 1] == '/')
                        {
                            p += off + 2u;
                            in_c = false;
                        }
                        else
                        {
                            ok = false;
                            in_c = false;
                            looping = false;
                        }
                    }
                }
            }
        }
        else if (c == '/' && p + 1 < end && p[1] == '/')
        {
            // Multi-line AVX-512 `//` skipper: flies across consecutive `///` Doxygen lines at 64B/iter without exiting!
            p += 2;
            bool in_l = true;
            while (in_l && p < end)
            {
                const __m512i v0 = _mm512_loadu_si512(p);
                const __m512i v1 = _mm512_loadu_si512(p + 1);
                const __m512i v2 = _mm512_loadu_si512(p + 2);
                const uint64_t nl0 = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('\n'));
                const uint64_t sl1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('/'));
                const uint64_t sl2 = _mm512_cmpeq_epi8_mask(v2, _mm512_set1_epi8('/'));
                const uint64_t exit_nl = nl0 & ~(sl1 & sl2);
                const uint64_t bs0 = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('\\'));
                const uint64_t nl1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('\n'));
                const uint64_t cr1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('\r'));
                const uint64_t nul0 = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8(0));
                const uint64_t hit = exit_nl | (bs0 & (nl1 | cr1)) | nul0;
                if (hit == 0)
                {
                    p += 64;
                }
                else
                {
                    const uint32_t off = (uint32_t)_tzcnt_u64(hit);
                    if (p + off < end && p[off] == '\n')
                    {
                        p += off + 1u;
                        *fresh = true;
                        in_l = false;
                    }
                    else
                    {
                        ok = false;
                        in_l = false;
                        looping = false;
                    }
                }
            }
        }
        else
        {
            looping = false;
        }
    }
    return ok ? p : NULL;
}

static inline bool front_raw_is_ident_start(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static inline bool front_raw_is_ident_cont(uint8_t c)
{
    return front_raw_is_ident_start(c) || (c >= '0' && c <= '9');
}

// Whether a name is nodebug's, the attribute's two spellings.
static inline bool front_raw_is_nodebug(const uint8_t* text, uint32_t length)
{
    return (length == 7u && memcmp(text, "nodebug", 7) == 0) || (length == 11u && memcmp(text, "__nodebug__", 11) == 0);
}

// The names of an object-like macro's replacement list, one at a time, as it is defined, read or not: a read macro's
// body tokens, or the bytes of a lazy one's unread #define line past its name (front_define_lazy and
// front_define_lazy_batch take ASCII names, numbers, punctuators, spaces, spliced lines' ends, block comments that close
// on the line and a final plain string). Reading the line here would leave a unit whose macro is never used where the
// front doesn't take it; its names are its text's. A name a splice runs through is passed over, which a read macro's
// token isn't, but a unit asks of such a line only where it leaves (a line splice inside a token, where a function's
// declaration reads it: tape_test_lazy's case), so no unit the path writes has an answer it changes. Numbers' letters
// and comments' and literals' bytes are no names, and a function-like or builtin macro has none (#4748).
typedef struct FrontRawNames FrontRawNames;
struct FrontRawNames
{
    const uint8_t* at;   // a lazy line's next byte, or NULL
    const uint8_t* end;  // the end of its file's text
    uint32_t next;       // a read macro's next body token
    uint32_t last;       // its body's end
    const uint8_t* text; // the name front_raw_names_next found
    uint32_t length;
    uint32_t id;         // its identifier where a body token gave it, or 0
};

static void front_raw_names_open(const TapeFront* F, uint32_t m_idx, FrontRawNames* names)
{
    const FrontMacro* const m = F->macros + m_idx;
    const bool listed = (m->flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_BUILTIN)) == 0;
    const bool lazy = listed && (m->flags & BUSTER_FRONT_MACRO_LAZY) != 0;
    *names = (FrontRawNames){
        .at = NULL,
        .end = NULL,
        .next = listed && !lazy ? m->body : 0u,
        .last = listed && !lazy ? m->body + m->body_count : 0u,
        .text = NULL,
        .length = 0,
        .id = 0,
    };
    if (lazy)
    {
        // (A lazy macro's `parameters` is its file's information, `body` its line's first byte past `define`.)
        const FrontFileInfo* const info = F->infos + m->parameters;
        const uint8_t* q = F->text + m->body;
        names->end = F->text + info->text + info->text_length;
        while (q < names->end && (*q == ' ' || *q == '\t'))
        {
            q += 1;
        }
        while (q < names->end && front_loc_ident_cont(*q))
        {
            q += 1;
        }
        names->at = q;
    }
}

static bool front_raw_names_next(const TapeFront* F, FrontRawNames* names)
{
    bool found = false;
    if (names->at != NULL)
    {
        const uint8_t* q = names->at;
        const uint8_t* const end = names->end;
        bool line = true;
        while (line && !found && q < end)
        {
            const uint8_t c = *q;
            const uint32_t splice = c == '\\' && q + 1 < end && q[1] == '\n' ? 2u : c == '\\' && q + 2 < end && q[1] == '\r' && q[2] == '\n' ? 3u : 0u;
            if (c == '\n' || (c == '/' && q + 1 < end && q[1] == '/'))
            {
                line = false;
            }
            else if (splice != 0)
            {
                q += splice;
            }
            else if (c == '/' && q + 1 < end && q[1] == '*')
            {
                q += 2;
                while (q + 1 < end && !(q[0] == '*' && q[1] == '/'))
                {
                    q += 1;
                }
                q = q + 1 < end ? q + 2 : end;
            }
            else if (c == '"' || c == '\'')
            {
                q += 1;
                while (q < end && *q != c && *q != '\n')
                {
                    q += *q == '\\' && q + 1 < end ? 2u : 1u;
                }
                q += q < end && *q == c ? 1u : 0u;
            }
            else if ((uint8_t)(c - '0') < 10u || (c == '.' && q + 1 < end && (uint8_t)(q[1] - '0') < 10u))
            {
                // A number: its letters, dots and exponents' signs.
                q += 1;
                while (q < end && (front_loc_ident_cont(*q) || *q == '.' || ((*q == '+' || *q == '-') && ((q[-1] | 0x20u) == 'e' || (q[-1] | 0x20u) == 'p'))))
                {
                    q += 1;
                }
            }
            else if (front_loc_ident_cont(c))
            {
                const uint8_t* const start = q;
                bool spliced = false;
                bool going = true;
                while (going)
                {
                    while (q < end && front_loc_ident_cont(*q))
                    {
                        q += 1;
                    }
                    const uint32_t inside = q + 1 < end && q[0] == '\\' && q[1] == '\n' ? 2u : q + 2 < end && q[0] == '\\' && q[1] == '\r' && q[2] == '\n' ? 3u : 0u;
                    going = inside != 0 && q + inside < end && front_loc_ident_cont(q[inside]);
                    spliced = spliced || going;
                    q += going ? inside : 0u;
                }
                names->text = start;
                names->length = (uint32_t)(q - start);
                names->id = 0;
                found = !spliced;
            }
            else
            {
                q += 1;
            }
        }
        names->at = found ? q : NULL;
    }
    else
    {
        while (!found && names->next < names->last)
        {
            const uint32_t bi = names->next;
            names->next += 1;
            if (front_kind_is_name(F->body_kinds[bi]))
            {
                const uint32_t tid = F->body_data[bi];
                names->text = (const uint8_t*)tape_ident_text(&F->tape->idents, tid);
                names->length = tape_ident_length(&F->tape->idents, tid);
                names->id = tid;
                found = true;
            }
        }
    }
    return found;
}

// Whether an object-like macro's replacement list names nodebug.
static bool front_raw_list_nodebug(const TapeFront* F, uint32_t m_idx)
{
    FrontRawNames names;
    front_raw_names_open(F, m_idx, &names);
    bool found = false;
    while (!found && front_raw_names_next(F, &names))
    {
        found = front_raw_is_nodebug(names.text, names.length);
    }
    return found;
}

// Whether a DEFAULT_FN_ATTRS* macro names nodebug, in its list or in the list of an object-like macro its list names
// (one hop, for wrappers like __DEFAULT_FN_ATTRS_CONSTEXPR -> __DEFAULT_FN_ATTRS), each as defined now, read or not:
// the macro it was found through in *through, 0 where its own list names it.
static bool front_raw_macro_nodebug(const TapeFront* F, uint32_t m_idx, uint32_t* through)
{
    FrontRawNames names;
    front_raw_names_open(F, m_idx, &names);
    bool found = false;
    *through = 0;
    while (!found && front_raw_names_next(F, &names))
    {
        found = front_raw_is_nodebug(names.text, names.length);
        if (!found)
        {
            const uint32_t id = names.id != 0 ? names.id : tape_ident_find(&F->tape->idents, names.text, names.length);
            const uint32_t sub = id != 0 && id < F->macro_of_capacity ? F->macro_of[id] : 0u;
            found = sub != 0 && front_raw_list_nodebug(F, sub);
            *through = found ? sub : 0u;
        }
    }
    return found;
}

// Whether the DEFAULT_FN_ATTRS* name `mid`, whose macro is `m_idx`, names nodebug (front_raw_macro_nodebug), kept for
// the next functions: an answer stands while the macro it was found through is still its name's, and only answers that
// found it are kept, a list that doesn't being read again. So the same definitions answer alike whatever was read or
// kept before. A no kept while a lazy list was unread still said no once the list was read, and a piped compile, whose
// identifiers are numbered apart from a plain one's, kept other answers: the two deferred different functions, and their
// objects' symbols and code were in different orders (#4748).
static bool front_raw_nodebug_cached(TapeFront* F, uint32_t mid, uint32_t m_idx)
{
    bool found = false;
    uint32_t slot = F->raw_nodebug_count < 4u ? F->raw_nodebug_count : (mid & 3u);
    for (uint32_t ci = 0; ci < F->raw_nodebug_count && !found; ci += 1u)
    {
        const uint32_t through = F->raw_nodebug_through[ci];
        const bool same = F->raw_nodebug_ids[ci] == mid && F->raw_nodebug_ms[ci] == m_idx;
        found = same && (through == 0 || F->macro_of[F->macros[through].ident] == through);
        slot = same ? ci : slot;
    }
    if (!found)
    {
        uint32_t through = 0;
        found = front_raw_macro_nodebug(F, m_idx, &through);
        if (found)
        {
            F->raw_nodebug_count += F->raw_nodebug_count < 4u && slot == F->raw_nodebug_count ? 1u : 0u;
            F->raw_nodebug_ids[slot] = mid;
            F->raw_nodebug_ms[slot] = m_idx;
            F->raw_nodebug_through[slot] = through;
        }
    }
    return found;
}

static inline bool front_raw_is_word(const uint8_t* base, const uint8_t* p, const uint8_t* limit, const char* word, uint32_t wlen)
{
    return p + wlen <= limit && memcmp(p, word, wlen) == 0 &&
           (p == base || !front_raw_is_ident_cont(p[-1])) &&
           (p + wlen == limit || !front_raw_is_ident_cont(p[wlen]));
}

// Cold check for __COUNTER__/__LINE__/__FILE__/_Pragma or any tracked loc_macro inside a 64-byte raw function chunk.
static __attribute__((noinline, cold)) bool front_raw_chunk_has_loc_slow(const TapeFront* F, const uint8_t* region_start, const uint8_t* chunk, const uint8_t* region_end, __m512i v0, __m512i v1, uint64_t vmask, uint64_t direct, uint64_t macro_hit)
{
    bool found = false;
    while (direct != 0 && !found)
    {
        const uint32_t bit = (uint32_t)_tzcnt_u64(direct);
        direct &= direct - 1u;
        found = front_loc_is_builtin_word(region_start, chunk + bit, region_end);
    }
    const uint64_t search_mask = F->loc_lut_fallback != 0 ? vmask : macro_hit;
    const uint32_t n = (search_mask != 0 && F->loc_macro_count <= 64u) ? F->loc_macro_count : 0u;
    for (uint32_t k = 0; k < n && !found; k += 1u)
    {
        uint64_t hits = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)F->loc_macro_c0[k])) & search_mask;
        if (hits != 0 && F->loc_macro_c1[k] != 0)
        {
            hits &= _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8((char)F->loc_macro_c1[k]));
        }
        if (hits != 0)
        {
            const uint32_t tid = F->loc_macro_ids[k];
            const char* const name = tape_ident_text(&F->tape->idents, tid);
            const uint32_t nlen = tape_ident_length(&F->tape->idents, tid);
            while (hits != 0 && !found)
            {
                const uint32_t bit = (uint32_t)_tzcnt_u64(hits);
                hits &= hits - 1u;
                found = front_raw_is_word(region_start, chunk + bit, region_end, name, nlen);
            }
        }
    }
    return found || F->loc_macro_count > 64u;
}

static inline bool front_raw_chunk_has_loc(const TapeFront* F, const uint8_t* region_start, const uint8_t* chunk, const uint8_t* region_end, __m512i v0, __m512i v1, uint32_t valid_len)
{
    const uint64_t vmask = valid_len < 64u ? (UINT64_C(1) << valid_len) - 1u : ~UINT64_C(0);
    const __m512i v2 = _mm512_loadu_si512(chunk + 2);
    const __m512i v3 = _mm512_loadu_si512(chunk + 3);
    const uint64_t u0 = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('_'));
    const uint64_t u1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('_'));
    const uint64_t up2 = _mm512_cmple_epu8_mask(_mm512_sub_epi8(v2, _mm512_set1_epi8('A')), _mm512_set1_epi8(25));
    // Every builtin in front_loc_is_builtin_word starts with `__[A-Z][IAON]` or `_Pr`: rejects `__A`, `__B`,
    // `__DEFAULT_FN_ATTRS`, `__P`, `__U`, `__W` in clang's AVX-512 headers without calling the slow path (#3743).
    const uint64_t b3 = _mm512_cmpeq_epi8_mask(v3, _mm512_set1_epi8('I')) |
                        _mm512_cmpeq_epi8_mask(v3, _mm512_set1_epi8('A')) |
                        _mm512_cmpeq_epi8_mask(v3, _mm512_set1_epi8('O')) |
                        _mm512_cmpeq_epi8_mask(v3, _mm512_set1_epi8('N'));
    const uint64_t p1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('P')) & _mm512_cmpeq_epi8_mask(v2, _mm512_set1_epi8('r'));
    const uint64_t direct = ((u0 & u1 & up2 & b3) | (u0 & p1)) & vmask;
    uint64_t macro_hit = 0;
    if (F->loc_macro_count != 0)
    {
        if (__builtin_expect(F->loc_lut_fallback == 0, 1))
        {
            // 3-char (c0, c1, c2) AVX-512 vpermb 8-group filter covering all <= 64 tracked loc macros in 6 uOps (#4592).
            const __m512i v0_adj = _mm512_sub_epi8(v0, _mm512_set1_epi8(0x40));
            const uint64_t in_alpha = _mm512_cmplt_epu8_mask(v0_adj, _mm512_set1_epi8(64));
            const __m512i m0 = _mm512_permutexvar_epi8(v0_adj, _mm512_loadu_si512(F->loc_lut_c0));
            const __m512i m1 = _mm512_permutexvar_epi8(v1, _mm512_loadu_si512(F->loc_lut_c1));
            const __m512i m2 = _mm512_permutexvar_epi8(v2, _mm512_loadu_si512(F->loc_lut_c2));
            macro_hit = _mm512_test_epi8_mask(m0, _mm512_and_si512(m1, m2)) & in_alpha & vmask;
        }
        else
        {
            macro_hit = 1u;
        }
    }
    return __builtin_expect((direct | macro_hit) != 0, 0) &&
           front_raw_chunk_has_loc_slow(F, region_start, chunk, region_end, v0, v1, vmask, direct, macro_hit);
}

// Skip consecutive system-header `static __inline__` nodebug function definitions (Clang's *intrin*.h headers)
// directly on raw bytes using AVX-512 header and brace scanning, emitting one TAPE_RAW_FUNC token per function
// without lexing, macro-expanding, or parsing unused bodies (#3743).
static __attribute__((noinline)) bool front_try_raw_static_fns(TapeFront* F, FrontFile* file, FrontStop* out_stop)
{
    bool emitted = false;
    FrontCursor* const cursor = &file->cursor;
    const uint8_t* p = cursor->cur;
    const uint8_t* const end = cursor->end;
    bool fresh = cursor->fresh_at == p ? cursor->fresh : (p == cursor->start || p[-1] == '\n');
    Tape* const tape = F->tape;
    FrontSink* const raw = &F->raw;
    FrontStop stop = FRONT_STOP_BUDGET;
    const uint8_t* first_fn_start = NULL;
    uint32_t captured = 0;
    bool scanning = F->loc_macro_count <= 64u;
    while (scanning)
    {
        const uint8_t* const saved_p = p;
        const bool saved_fresh = fresh;
        const uint8_t* q = front_raw_skip_ws_comments(p, end, &fresh);
        if (q == NULL)
        {
            scanning = false;
        }
        else if (q >= end)
        {
            if (emitted)
            {
                p = q;
                stop = FRONT_STOP_END;
            }
            scanning = false;
        }
        else if (*q == '#' && fresh)
        {
            if (emitted)
            {
                p = q;
                stop = FRONT_STOP_DIRECTIVE;
            }
            scanning = false;
        }
        else if (q + 16 < end && memcmp(q, "static", 6) == 0 && (q[6] == ' ' || q[6] == '\t' || q[6] == '\n' || q[6] == '\r'))
        {
            const uint8_t* const fn_start = q;
            bool hdr_fresh = false;
            q = front_raw_skip_ws_comments(q + 6, end, &hdr_fresh);
            bool is_inline = false;
            if (q != NULL && q + 12 < end)
            {
                if (memcmp(q, "__inline__", 10) == 0 && !front_raw_is_ident_cont(q[10]))
                {
                    q += 10;
                    is_inline = true;
                }
                else if (memcmp(q, "__inline", 8) == 0 && !front_raw_is_ident_cont(q[8]))
                {
                    q += 8;
                    is_inline = true;
                }
                else if (memcmp(q, "inline", 6) == 0 && !front_raw_is_ident_cont(q[6]))
                {
                    q += 6;
                    is_inline = true;
                }
            }
            if (!is_inline)
            {
                p = saved_p;
                fresh = saved_fresh;
                scanning = false;
            }
            else
            {
                // AVX-512 64-byte-per-step header scan up to opening `{`.
                const uint8_t* const hdr_start = q;
                const uint8_t* const hdr_limit = fn_start + 1024u < end ? fn_start + 1024u : end;
                uint32_t paren_depth = 0;
                bool has_nodebug_hint = false;
                bool hdr_ok = true;
                bool found_brace = false;
                const uint8_t* last_lparen = NULL;
                const uint8_t* last_rparen = NULL;
                const uint8_t* brace_at = NULL;
                while (hdr_ok && !found_brace && q < hdr_limit)
                {
                    const uint8_t* const chunk_base = q;
                    _mm_prefetch((const char*)(q + 1024), _MM_HINT_T0);
                    const __m512i v0 = _mm512_loadu_si512(q);
                    const __m512i v1 = _mm512_loadu_si512(q + 1);
                    const uint64_t lp = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('('));
                    const uint64_t rp = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8(')'));
                    const uint64_t lb = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('{'));
                    const uint64_t rb = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('}'));
                    const uint64_t sl0 = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('/'));
                    const uint64_t st1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('*'));
                    const uint64_t sl1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('/'));
                    const uint64_t comment = sl0 & (st1 | sl1);
                    const uint64_t quote = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('"'));
                    const uint64_t bad = rb |
                                         _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('#')) |
                                         _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8(';')) |
                                         _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('[')) |
                                         _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8(']')) |
                                         _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('\\')) |
                                         _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('\'')) |
                                         _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8(0)) |
                                         _mm512_cmpge_epu8_mask(v0, _mm512_set1_epi8((char)0x80));
                    uint64_t ev = lp | rp | lb | comment | quote | bad;
                    bool step_done = false;
                    const uint8_t* const chunk_end = q + 64u < hdr_limit ? q + 64u : hdr_limit;
                    uint32_t valid_len = (uint32_t)(chunk_end - q);
                    while (hdr_ok && !found_brace && !step_done && ev != 0)
                    {
                        const uint32_t bit = (uint32_t)_tzcnt_u64(ev);
                        ev &= ev - 1u;
                        if (q + bit >= hdr_limit)
                        {
                            hdr_ok = false;
                        }
                        else if (((bad >> bit) & 1u) != 0)
                        {
                            hdr_ok = false;
                        }
                        else if (((lp >> bit) & 1u) != 0)
                        {
                            if (paren_depth == 0)
                            {
                                last_lparen = q + bit;
                            }
                            paren_depth += 1;
                        }
                        else if (((rp >> bit) & 1u) != 0)
                        {
                            if (paren_depth == 0)
                            {
                                hdr_ok = false;
                            }
                            else
                            {
                                paren_depth -= 1;
                                if (paren_depth == 0)
                                {
                                    last_rparen = q + bit;
                                }
                            }
                        }
                        else if (((lb >> bit) & 1u) != 0)
                        {
                            if (paren_depth == 0)
                            {
                                brace_at = q + bit;
                                valid_len = bit;
                                found_brace = true;
                            }
                            else
                            {
                                hdr_ok = false;
                            }
                        }
                        else if (((comment >> bit) & 1u) != 0)
                        {
                            valid_len = bit;
                            const uint8_t* const after_c = front_raw_skip_ws_comments(q + bit, end, &hdr_fresh);
                            if (after_c == NULL || after_c >= hdr_limit)
                            {
                                hdr_ok = false;
                            }
                            else
                            {
                                q = after_c;
                                step_done = true;
                            }
                        }
                        else if (((quote >> bit) & 1u) != 0)
                        {
                            // String literal allowed inside __attribute__((__target__("..."))) at paren_depth > 0.
                            if (paren_depth == 0)
                            {
                                hdr_ok = false;
                            }
                            else
                            {
                                valid_len = bit;
                                const uint8_t* sq = q + bit + 1u;
                                bool in_s = true;
                                while (in_s && sq < hdr_limit)
                                {
                                    if (*sq == '\\' && sq + 1 < hdr_limit)
                                    {
                                        sq += 2;
                                    }
                                    else if (*sq == '"')
                                    {
                                        sq += 1;
                                        in_s = false;
                                    }
                                    else if (*sq == '\n' || *sq == 0)
                                    {
                                        hdr_ok = false;
                                        in_s = false;
                                    }
                                    else
                                    {
                                        sq += 1;
                                    }
                                }
                                hdr_ok = hdr_ok && !in_s;
                                q = sq;
                                step_done = true;
                            }
                        }
                    }
                    if (hdr_ok && valid_len != 0)
                    {
                        const uint64_t vmask = valid_len < 64u ? (UINT64_C(1) << valid_len) - 1u : ~UINT64_C(0);
                        if (!has_nodebug_hint)
                        {
                            uint64_t dm = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('D')) & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('E')) & vmask;
                            while (dm != 0 && !has_nodebug_hint)
                            {
                                const uint32_t b = (uint32_t)_tzcnt_u64(dm);
                                dm &= dm - 1u;
                                if (chunk_base + b + 16u <= hdr_limit && memcmp(chunk_base + b, "DEFAULT_FN_ATTRS", 16) == 0)
                                {
                                    const uint8_t* ms = chunk_base + b;
                                    const uint8_t* me = chunk_base + b + 16u;
                                    while (ms > hdr_start && front_raw_is_ident_cont(ms[-1]))
                                    {
                                        ms -= 1;
                                    }
                                    while (me < hdr_limit && front_raw_is_ident_cont(*me))
                                    {
                                        me += 1;
                                    }
                                    const uint32_t mid = tape_ident_find(&F->tape->idents, ms, (uint32_t)(me - ms));
                                    if (mid != 0 && mid < F->macro_of_capacity && F->macro_of[mid] != 0)
                                    {
                                        has_nodebug_hint = front_raw_nodebug_cached(F, mid, F->macro_of[mid]);
                                    }
                                }
                            }
                            uint64_t nm = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('n')) & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('o')) & vmask;
                            while (nm != 0 && !has_nodebug_hint)
                            {
                                const uint32_t b = (uint32_t)_tzcnt_u64(nm);
                                nm &= nm - 1u;
                                has_nodebug_hint = chunk_base + b + 7u <= hdr_limit && memcmp(chunk_base + b, "nodebug", 7) == 0;
                            }
                        }
                        uint64_t kw = ((_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('s')) & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('t'))) |
                                       (_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('u')) & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('n'))) |
                                       (_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('e')) & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('n'))) |
                                       (_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('t')) & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('y'))) |
                                       (_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('a')) & _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('s'))) |
                                       (_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('_')) & (_mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('A')) | _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('S'))))) & vmask;
                        while (kw != 0 && hdr_ok)
                        {
                            const uint32_t b = (uint32_t)_tzcnt_u64(kw);
                            kw &= kw - 1u;
                            const uint8_t* const at = chunk_base + b;
                            if (at == hdr_start || !front_raw_is_ident_cont(at[-1]))
                            {
                                bool bad_kw = false;
                                switch (at[0])
                                {
                                    case 's': bad_kw = front_raw_is_word(hdr_start, at, hdr_limit, "struct", 6); break;
                                    case 'u': bad_kw = front_raw_is_word(hdr_start, at, hdr_limit, "union", 5); break;
                                    case 'e': bad_kw = front_raw_is_word(hdr_start, at, hdr_limit, "enum", 4); break;
                                    case 't': bad_kw = front_raw_is_word(hdr_start, at, hdr_limit, "typeof", 6); break;
                                    case 'a': bad_kw = front_raw_is_word(hdr_start, at, hdr_limit, "asm", 3); break;
                                    default: bad_kw = front_raw_is_word(hdr_start, at, hdr_limit, "_Alignas", 8) || front_raw_is_word(hdr_start, at, hdr_limit, "_Static_assert", 14); break;
                                }
                                if (bad_kw)
                                {
                                    hdr_ok = false;
                                }
                            }
                        }
                        if (hdr_ok && F->loc_checked_to >= F->macro_count && front_raw_chunk_has_loc(F, hdr_start, chunk_base, hdr_limit, v0, v1, valid_len))
                        {
                            hdr_ok = false;
                        }
                    }
                    if (hdr_ok && !found_brace && !step_done)
                    {
                        q += 64;
                    }
                }
                // Verify trailing ws after `)` and extract function name immediately preceding last_lparen.
                const uint8_t* name_start = NULL;
                uint32_t name_len = 0;
                if (hdr_ok && found_brace && has_nodebug_hint && last_lparen != NULL && last_rparen != NULL && last_rparen > last_lparen &&
                    front_raw_skip_ws_comments(last_rparen + 1u, brace_at, &hdr_fresh) == brace_at)
                {
                    const uint8_t* ne = last_lparen;
                    while (ne > hdr_start && (ne[-1] == ' ' || ne[-1] == '\t' || ne[-1] == '\n' || ne[-1] == '\r'))
                    {
                        ne -= 1;
                    }
                    const uint8_t* ns = ne;
                    while (ns > hdr_start && front_raw_is_ident_cont(ns[-1]))
                    {
                        ns -= 1;
                    }
                    if (ns < ne && front_raw_is_ident_start(*ns))
                    {
                        name_start = ns;
                        name_len = (uint32_t)(ne - ns);
                    }
                }
                const bool sig_valid = hdr_ok && found_brace && has_nodebug_hint &&
                                       name_start != NULL && name_len != 0 && name_len <= BUSTER_TAPE_IDENT_LENGTH_MAX;
                // AVX-512 64-byte-per-step brace matching over `{ ... }` (max 4096 bytes total per function).
                const uint8_t* fn_end = NULL;
                if (sig_valid && name_start[0] == '_')
                {
                    if (__builtin_expect(F->loc_checked_to < F->macro_count, 0))
                    {
                        front_loc_sync(F);
                        // Also check header region for loc builtins/macros now that loc_macro_ids is synced.
                        if (F->loc_macro_count <= 64u)
                        {
                            for (const uint8_t* hp = hdr_start; hp < brace_at && hdr_ok; hp += 64u)
                            {
                                const uint32_t hl = (uint32_t)(brace_at - hp < 64 ? brace_at - hp : 64);
                                if (front_raw_chunk_has_loc(F, hdr_start, hp, brace_at, _mm512_loadu_si512(hp), _mm512_loadu_si512(hp + 1), hl))
                                {
                                    hdr_ok = false;
                                }
                            }
                        }
                        else
                        {
                            hdr_ok = false;
                        }
                    }
                    if (!hdr_ok)
                    {
                        fn_end = NULL;
                    }
                    else
                    {
                    const uint8_t* const body_limit = fn_start + 4096u < end ? fn_start + 4096u : end;
                    const uint8_t* b = brace_at + 1;
                    uint32_t depth = 1;
                    bool body_ok = true;
                    while (body_ok && depth != 0 && b < body_limit)
                    {
                        _mm_prefetch((const char*)(b + 1024), _MM_HINT_T0);
                        const __m512i v0 = _mm512_loadu_si512(b);
                        const __m512i v1 = _mm512_loadu_si512(b + 1);
                        const uint64_t lb = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('{'));
                        const uint64_t rb = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('}'));
                        const uint64_t sl0 = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('/'));
                        const uint64_t st1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('*'));
                        const uint64_t sl1 = _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('/'));
                        const uint64_t bad = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('#')) | _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8(0));
                        const uint64_t quote = _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('"')) | _mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('\''));
                        const uint64_t special = (sl0 & (st1 | sl1)) | bad | quote;
                        const uint32_t stop_off = special != 0 ? (uint32_t)_tzcnt_u64(special) : 64u;
                        const uint64_t before_mask = stop_off < 64u ? (UINT64_C(1) << stop_off) - 1u : ~UINT64_C(0);
                        uint64_t braces = (lb | rb) & before_mask;
                        while (braces != 0 && depth != 0)
                        {
                            const uint32_t bit = (uint32_t)_tzcnt_u64(braces);
                            braces &= braces - 1u;
                            if (b + bit >= body_limit)
                            {
                                body_ok = false;
                                braces = 0;
                            }
                            else
                            {
                                depth += (lb >> bit) & 1u;
                                depth -= (rb >> bit) & 1u;
                                if (depth == 0)
                                {
                                    fn_end = b + bit + 1u;
                                }
                            }
                        }
                        if (body_ok)
                        {
                            const uint32_t body_valid = fn_end != NULL ? (uint32_t)(fn_end - b)
                                                                       : (b + stop_off < body_limit ? stop_off : (uint32_t)(body_limit - b));
                            if (body_valid != 0 && front_raw_chunk_has_loc(F, brace_at + 1u, b, fn_end != NULL ? fn_end : body_limit, v0, v1, body_valid))
                            {
                                body_ok = false;
                            }
                        }
                        if (body_ok && depth != 0)
                        {
                            if (special == 0)
                            {
                                b += 64;
                            }
                            else
                            {
                                b += stop_off;
                                if (b >= body_limit || *b == '#' || *b == 0)
                                {
                                    body_ok = false;
                                }
                                else if (*b == '/')
                                {
                                    bool dummy_fresh = false;
                                    b = front_raw_skip_ws_comments(b, end, &dummy_fresh);
                                    body_ok = b != NULL && b <= body_limit;
                                }
                                else
                                {
                                    const uint8_t qch = *b;
                                    b += 1;
                                    bool in_q = true;
                                    while (in_q && b < body_limit)
                                    {
                                        if (*b == '\\' && b + 1 < body_limit)
                                        {
                                            b += 2;
                                        }
                                        else if (*b == qch)
                                        {
                                            b += 1;
                                            in_q = false;
                                        }
                                        else if (*b == '\n' || *b == 0)
                                        {
                                            body_ok = false;
                                            in_q = false;
                                        }
                                        else
                                        {
                                            b += 1;
                                        }
                                    }
                                    body_ok = body_ok && !in_q;
                                }
                            }
                        }
                    }
                    if (!body_ok || depth != 0)
                    {
                        fn_end = NULL;
                    }
                    }
                }
                if (fn_end != NULL && name_start[0] == '_')
                {
                    if (tape->raw_funcs == NULL)
                    {
                        tape->raw_funcs = (TapeRawFunc*)front_heap(F, (uint64_t)BUSTER_TAPE_RAW_FUNCS_MAX * sizeof(TapeRawFunc), 64u);
                        tape->raw_func_table = (TapeRawFuncSlot*)front_heap_zero(F, (uint64_t)BUSTER_TAPE_RAW_FUNC_SLOTS * sizeof(TapeRawFuncSlot), 64u);
                        tape->raw_funcs_capacity = (tape->raw_funcs != NULL && tape->raw_func_table != NULL) ? BUSTER_TAPE_RAW_FUNCS_MAX : 0u;
                    }
                    if (!F->macro_bloom_keywords_done || F->macro_bloom_synced < F->macro_log_count)
                    {
                        front_macro_bloom_sync(F);
                    }
                    const uint32_t name_hash = tape_ident_name_hash(tape_ident_first32(name_start, name_len), name_start, name_len);
                    bool name_ok = tape->raw_funcs_count < tape->raw_funcs_capacity;
                    if (name_ok && (F->macro_bloom == NULL || front_macro_bloom_may_have(F, name_hash)))
                    {
                        const uint32_t existing_id = tape_ident_find(&tape->idents, name_start, name_len);
                        if (existing_id != 0 && (front_macro_of(F, existing_id) != 0 || tape_ident_kind(&tape->idents, existing_id) != TAPE_IDENT))
                        {
                            name_ok = false;
                        }
                    }
                    uint32_t slot = name_hash & (BUSTER_TAPE_RAW_FUNC_SLOTS - 1u);
                    if (name_ok)
                    {
                        TapeRawFuncSlot* const tbl = tape->raw_func_table;
                        bool probing = true;
                        while (probing)
                        {
                            const uint32_t entry_idx = tbl[slot].index;
                            if (entry_idx == 0)
                            {
                                probing = false;
                            }
                            else
                            {
                                const TapeRawFunc* const existing = tape->raw_funcs + (entry_idx - 1u);
                                if (tbl[slot].hash == name_hash && existing->name_length == name_len &&
                                    memcmp(F->text + existing->name_offset, name_start, name_len) == 0)
                                {
                                    // Duplicate function definition: let normal lexer + generator check it.
                                    name_ok = false;
                                    probing = false;
                                }
                                else
                                {
                                    slot = (slot + 1u) & (BUSTER_TAPE_RAW_FUNC_SLOTS - 1u);
                                }
                            }
                        }
                    }
                    if (name_ok)
                    {
                        const uint32_t rf_idx = tape->raw_funcs_count;
                        tape->raw_funcs[rf_idx] = (TapeRawFunc){
                            .name_offset = (uint32_t)(name_start - F->text),
                            .name_length = (uint16_t)name_len,
                            .pad = 0,
                            .file_info = file->info,
                            .start = (uint32_t)(fn_start - F->text),
                            .end = (uint32_t)(fn_end - F->text),
                            .macro_log_pos = F->macro_log_count,
                        };
                        tape->raw_funcs_count = rf_idx + 1u;
                        tape->raw_func_table[slot].hash = name_hash;
                        __atomic_store_n(&tape->raw_func_table[slot].index, rf_idx + 1u, __ATOMIC_RELEASE);
                        if (first_fn_start == NULL)
                        {
                            first_fn_start = fn_start;
                        }
                        captured += 1;
                        p = fn_end;
                        fresh = false;
                        emitted = true;
                    }
                    else
                    {
                        p = saved_p;
                        fresh = saved_fresh;
                        scanning = false;
                    }
                }
                else
                {
                    p = saved_p;
                    fresh = saved_fresh;
                    scanning = false;
                }
            }
        }
        else
        {
            p = saved_p;
            fresh = saved_fresh;
            scanning = false;
        }
    }
    if (emitted)
    {
        // Emit ONE visibility-watermark token for the entire batch of captured raw functions!
        raw->kinds[raw->count] = TAPE_RAW_FUNC;
        raw->data[raw->count] = tape->raw_funcs_count;
        raw->records[raw->record_count] = (FrontRecord){ .starts = 1, .text = (uint32_t)(first_fn_start - F->text), .first = raw->count };
        raw->count += 1;
        raw->record_count += 1;
        cursor->cur = p;
        cursor->fresh_at = p;
        cursor->fresh = fresh;
        *out_stop = stop;
    }
    (void)captured;
    return emitted;
}

// ---------------------------------------------------------------------------------------------------------------------
// Segments and their resolution into the tape.

// The next segment of the unit's text lexed into the raw sink (after what it holds), with what lies before it run
// first: the directive or the file's end the last segment stopped at. False when no token was added: the unit is at
// its end, or it left the path. `inside`: an expansion is waiting for the tokens.
static bool front_segment(TapeFront* F, bool inside)
{
    F->raw_direct_done = false;
    bool more = false;
    bool looking = true;
    while (looking && !F->bailed && !F->unit_done)
    {
        if (F->pending == FRONT_STOP_DIRECTIVE)
        {
            F->pending = FRONT_STOP_BUDGET;
            front_directive(F, inside);
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
            if (!F->bailed && !F->unit_done && !inside && !F->hrec_active && F->raw.count == 0 && F->tape->count >= F->window_target)
            {
                F->raw_direct_done = true;
                looking = false;
                more = true;
                continue;
            }
#endif
            // Another directive on the next line, the commonest thing after one: found here, not by the lexer.
            if (!F->bailed && !F->unit_done && F->pending == FRONT_STOP_BUDGET && F->file_depth != 0)
            {
                FrontCursor* const cursor = &F->files[F->file_depth - 1u].cursor;
                const uint8_t* q = cursor->cur;
                if (*q == '\n' && q[1] == '#' && q + 1 < cursor->end)
                {
                    cursor->cur = q + 1;
                    F->pending = FRONT_STOP_DIRECTIVE;
                }
                else
                {
                    bool fresh = q == cursor->start || q[-1] == '\n';
                    for (;;)
                    {
                        const __m512i w = _mm512_loadu_si512(q);
                        const uint64_t ws = (uint64_t)(_mm512_cmpeq_epi8_mask(w, _mm512_set1_epi8(' ')) |
                                                       _mm512_cmple_epu8_mask(_mm512_sub_epi8(w, _mm512_set1_epi8(9)), _mm512_set1_epi8(4)));
                        if (__builtin_expect(~ws != 0, 1))
                        {
                            const uint32_t step = (uint32_t)_tzcnt_u64(~ws);
                            const uint64_t nl = (uint64_t)_mm512_cmpeq_epi8_mask(w, _mm512_set1_epi8('\n')) & _bzhi_u64(~UINT64_C(0), step);
                            fresh = fresh || nl != 0;
                            q += step;
                            break;
                        }
                        fresh = fresh || _mm512_cmpeq_epi8_mask(w, _mm512_set1_epi8('\n')) != 0;
                        q += 64;
                    }
                    if (*q == '#' && fresh && q < cursor->end)
                    {
                        cursor->cur = q;
                        F->pending = FRONT_STOP_DIRECTIVE;
                    }
                }
            }
        }
        else if (F->pending == FRONT_STOP_END)
        {
            if (inside)
            {
                // A macro's invocation doesn't go on past its file (clang reads on into the including file).
                if (F->file_depth > 1)
                {
                    front_bail(F, "a macro's invocation across a file's end");
                }
                looking = false;
            }
            else
            {
                F->pending = FRONT_STOP_BUDGET;
                front_file_end(F);
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
                if (!F->bailed && !F->unit_done && !inside && !F->hrec_active && F->raw.count == 0 && F->tape->count >= F->window_target)
                {
                    F->raw_direct_done = true;
                    looking = false;
                    more = true;
                    continue;
                }
#endif
            }
        }
        else if (front_sink_reserve(F, &F->raw, F->raw.count + F->segment_target))
        {
            FrontFile* const file = F->files + (F->file_depth - 1u);
            const uint32_t before = F->raw.count;
            FrontStop stop = FRONT_STOP_BUDGET;
            const uint32_t tc = F->tape->count;
            const bool may_hex = !inside && before == 0 &&
                                 (F->in_raw_hex_init || (tc != 0 && (F->tape->kinds[tc - 1u] == TAPE_RAW_BYTES ||
                                                                     (tc >= 2u && F->tape->kinds[tc - 1u] == TAPE_LBRACE && F->tape->kinds[tc - 2u] == TAPE_ASSIGN))));
            // Defer system-header static inline nodebug functions at definition time; bodies reading __COUNTER__,
            // __LINE__, __FILE__, _Pragma, or any macro expanding to them stay undeferred (#3743).
            const bool may_raw_fn = !inside && before == 0 && file->system != 0 && F->loc_macro_count <= 64u;
            bool raw_handled = false;
            if (__builtin_expect(may_raw_fn || may_hex, 0))
            {
                const uint8_t* peek = file->cursor.cur;
                while (*peek == ' ' || *peek == '\t' || *peek == '\n' || *peek == '\r')
                {
                    peek += 1;
                }
                if (may_raw_fn &&
                    ((*peek == 's' && peek[1] == 't' && peek[2] == 'a') ||
                     (*peek == '/' && (file->cursor.end - file->cursor.start) >= 8192 && file->raw_fn_misses < 4u)) &&
                    front_try_raw_static_fns(F, file, &stop))
                {
                    file->raw_fn_misses = 0;
                    raw_handled = true;
                }
                else if (may_hex && ((*peek == '0' && (peek[1] == 'x' || peek[1] == 'X')) || *peek == ',') && front_try_raw_hex_bytes(F, file))
                {
                    stop = FRONT_STOP_BUDGET;
                    raw_handled = true;
                }
                else if (may_raw_fn && *peek == '/' && file->raw_fn_misses < 4u)
                {
                    file->raw_fn_misses += 1u;
                }
            }
            bool direct_lexed = false;
            if (!raw_handled)
            {
#if !BUSTER_TAPE_DWARF && !BUSTER_TAPE_REPORT
                // (Tokens lexed straight into the tape have no records' pass after them: neither -g's unit nor the
                // reporting one, which make their lines and places from the raw segment's, lexes so.)
                if (!inside && before == 0 && F->raw_hits_prev == 0 && (uint64_t)tc + F->segment_target + 64u <= F->tape->capacity)
                {
                    FrontSink direct = {
                        .kinds = F->tape->kinds + tc,
                        .data = F->tape->data + tc,
                        .records = F->raw.records,
                        .hits = F->raw.hits,
                        .count = 0,
                        .capacity = F->segment_target,
                        .record_count = 0,
                        .record_capacity = F->raw.record_capacity,
                        .hit_count = 0,
                        .hit_capacity = F->raw.hit_capacity,
                    };
                    stop = front_lex_text_into(F, &direct, &file->cursor, F->segment_target);
                    F->raw.records = direct.records;
                    F->raw.record_capacity = direct.record_capacity;
                    F->raw.hits = direct.hits;
                    F->raw.hit_capacity = direct.hit_capacity;
                    F->segments += 1;
                    F->pending = (uint8_t)stop;
                    if (direct.count != 0)
                    {
                        if (direct.hit_count == 0)
                        {
                            F->tape->count = tc + direct.count;
                            F->raw_direct_done = true;
                        }
                        else
                        {
                            const uint32_t h0 = direct.hits[0];
                            front_tokens_copy(F->raw.kinds + h0, F->raw.data + h0, F->tape->kinds + tc + h0, F->tape->data + tc + h0, direct.count - h0);
                            F->raw.count = direct.count;
                            F->raw.record_count = direct.record_count;
                            F->raw.hit_count = direct.hit_count;
                            F->raw_start_pos = h0;
                            F->tape->count = tc + h0;
                            F->raw_hits_prev = 1;
                        }
                        more = true;
                        looking = false;
                        if (file->guard_state != BUSTER_FRONT_GUARD_OPEN)
                        {
                            file->guard_state = BUSTER_FRONT_GUARD_NONE;
                        }
                    }
                    direct_lexed = true;
                }
                else
#endif
                {
                    stop = front_lex_text(F, &file->cursor, before + F->segment_target);
                }
            }
            if (!direct_lexed)
            {
                F->segments += 1;
                F->pending = (uint8_t)stop;
                if (F->raw.count != before)
                {
#if BUSTER_TAPE_DWARF
                    front_source_lines(F, file);
#endif
#if BUSTER_TAPE_REPORT
                    front_report_places(F, file);
#endif
                    more = true;
                    looking = false;
                    // Tokens outside its #ifndef: the file has no guard.
                    if (file->guard_state != BUSTER_FRONT_GUARD_OPEN)
                    {
                        file->guard_state = BUSTER_FRONT_GUARD_NONE;
                    }
                }
            }
        }
    }
    return more;
}

static bool front_cache_reserve(TapeFront* F, uint32_t extra)
{
    bool ok = (uint64_t)F->cache_count + extra <= F->cache_capacity;
    if (!ok)
    {
        uint32_t capacity = F->cache_capacity;
        ok = front_reserve(F, &F->cache_kinds, &capacity, F->cache_count, (uint64_t)F->cache_count + extra, 1, 64);
        capacity = F->cache_capacity;
        ok = ok && front_reserve(F, &F->cache_data, &capacity, F->cache_count, (uint64_t)F->cache_count + extra, 4, 16);
        if (ok)
        {
            F->cache_capacity = capacity;
        }
    }
    return ok;
}

// What a trial moves, to be put back when it ends.
typedef struct FrontTrial FrontTrial;
struct FrontTrial
{
    uint32_t contexts;
    uint32_t frames;
    uint32_t xbuf_count;
    uint32_t obuf_count;
    uint32_t range_count;
    uint32_t current_end;
    uint32_t counter;
    bool pending_space;
};

static void front_trial_begin(TapeFront* F, FrontTrial* saved)
{
    *saved = (FrontTrial){
        .contexts = F->context_count,
        .frames = F->frame_count,
        .xbuf_count = F->xbuf_count,
        .obuf_count = F->obuf_count,
        .range_count = F->range_count,
        .current_end = F->current_end,
        .counter = F->counter,
        .pending_space = F->pending_space,
    };
    F->trial = true;
    F->trial_failed = false;
    F->trial_met = 0;
}

// The stacks as they were; a trial that stopped midway left macros disabled.
static void front_trial_end(TapeFront* F, const FrontTrial* saved)
{
    for (uint32_t c = saved->contexts; c < F->context_count; c += 1)
    {
        if (F->contexts[c].kind == BUSTER_FRONT_CONTEXT_LIST && F->contexts[c].macro != 0)
        {
            F->macros[F->contexts[c].macro].flags &= (uint8_t)~BUSTER_FRONT_MACRO_DISABLED;
        }
    }
    if (F->trial_failed)
    {
        F->bailed = false;
    }
    F->trial = false;
    F->trial_failed = false;
    F->trial_barrier = 0;
    F->planning = false;
    F->context_count = saved->contexts;
    F->frame_count = saved->frames;
    F->xbuf_count = saved->xbuf_count;
    F->obuf_count = saved->obuf_count;
    F->range_count = saved->range_count;
    F->current_end = saved->current_end;
    F->counter = saved->counter;
    F->pending_space = saved->pending_space;
}

// The expansion of a macro whose result no use changes (an object-like one, or a function-like one whose body uses
// no parameter), made once an epoch: the engine runs it above a barrier, as a trial. It has none when the result
// could depend on where it is used: a function-like macro's name left at its end, a builtin, an error. True when
// macros[m]'s cache holds it. (The test of the epoch is inlined where it's called and the trial isn't: a kept
// expansion is made once an epoch and copied at its every other use.)
static __attribute__((noinline)) void front_macro_isolate(TapeFront* F, uint32_t m)
{
    FrontTrial saved;
    const FrontTok name = { .data = F->macros[m].ident, .spell = 0, .kind = F->macros[m].saved_kind, .flags = 0 };
    F->macros[m].cache_epoch = F->epoch;
    F->macros[m].cache_count = UINT32_MAX;
    front_trial_begin(F, &saved);
    if (front_context_push(F, BUSTER_FRONT_CONTEXT_BARRIER, 0, 0, 0, 0) && front_frame_push(F, 0, NULL, BUSTER_FRONT_FRAME_LINE))
    {
        F->trial_barrier = F->context_count;
        front_substitute(F, m, &name, NULL, saved.current_end);
        if (!F->bailed)
        {
            (void)front_engine(F);
        }
        bool ok = !F->bailed;
        const uint32_t start = ok ? F->frames[saved.frames].out_start : 0;
        const uint32_t count = ok ? F->obuf_count - start : 0;
        for (uint32_t i = 0; ok && i < count; i += 1)
        {
            ok = F->obuf[start + i].kind < TAPE_FRONT_FIRST;
        }
        F->trial = false;
        if (ok && front_cache_reserve(F, count))
        {
            for (uint32_t i = 0; i < count; i += 1)
            {
                F->cache_kinds[F->cache_count + i] = F->obuf[start + i].kind;
                F->cache_data[F->cache_count + i] = F->obuf[start + i].data;
                if (front_kind_is_name(F->obuf[start + i].kind))
                {
                    front_meta(F, F->obuf[start + i].data)->flags |= BUSTER_FRONT_SLOT_CACHED;
                }
            }
            F->macros[m].cache_start = F->cache_count;
            F->macros[m].cache_count = count;
            F->macros[m].cache_met = F->trial_met;
            F->cache_count += count;
        }
    }
    front_trial_end(F, &saved);
}

static inline __attribute__((always_inline)) bool front_macro_isolated(TapeFront* F, uint32_t m)
{
    if (F->macros[m].cache_epoch != F->epoch || F->macros[m].cache_count == BUSTER_FRONT_CACHE_SEEN)
    {
        front_macro_isolate(F, m);
    }
    return F->macros[m].cache_count != UINT32_MAX;
}

#define BUSTER_FRONT_FAST_ARGUMENTS 16u

// One operand of a ## the plan makes at each use, into the cache arrays: a marker by its kind and index, a token by
// its kind and data, then its spelling's place.
static void front_plan_operand(TapeFront* F, uint32_t at, const FrontTok* tok)
{
    F->cache_kinds[at] = (uint8_t)tok->kind;
    F->cache_data[at] = (uint32_t)tok->data;
    F->cache_kinds[at + 1u] = 0;
    F->cache_data[at + 1u] = (uint32_t)tok->spell;
}

// A function-like macro's plan for its uses, made once an epoch: the expansion of an invocation whose arguments are
// its parameters' markers, which the engine runs above a barrier, as a trial. A marker is one token that no rule of
// the expansion looks into; a ## with a marker for an operand leaves a marker of its own (front_paste_later), whose
// token each use makes, as does a # of a marker alone (front_stringify_later). The plan is a count of those, then
// each one's operands, then the expansion's tokens with the markers among them. It holds for a use whose arguments
// behave as one such token would, which front_plan_use and front_engine_plan check. No plan: a # of anything but
// one marker, a ## of what a # makes, a function-like macro's name before a marker (whose argument could start with
// its parenthesis), a builtin, an error; a variadic macro whose body uses its variable arguments and pastes (the
// comma before `## __VA_ARGS__` goes or stays by the arguments given) or whose expansion reads an invocation (the
// variable arguments' commas would be that invocation's). front_macro_planned says whether macros[m]'s cache holds
// it, its test of the epoch inlined where it's called.
static __attribute__((noinline)) void front_macro_plan(TapeFront* F, uint32_t m)
{
    FrontTrial saved;
    const uint32_t parameters = F->macros[m].parameter_count;
    const bool variadic = (F->macros[m].flags & BUSTER_FRONT_MACRO_VARIADIC) != 0;
    const FrontTok name = { .data = F->macros[m].ident, .spell = 0, .kind = F->macros[m].saved_kind, .flags = 0 };
    // The variable arguments' marker stands for tokens with commas: where the body uses them, a ## by them (GNU's
    // comma) and an invocation that reads them depend on how many there are. Where it doesn't, nothing does (the
    // RAD Debugger's `X(name, regular_name, ...)` and `X(_N, _ID, ...)`, #3743).
    const bool rest = variadic && (parameters > 32u || ((F->macros[m].used >> (parameters - 1u)) & 1u) != 0);
    F->macros[m].cache_epoch = F->epoch;
    F->macros[m].cache_count = UINT32_MAX;
    front_trial_begin(F, &saved);
    F->planning = true;
    F->plan_nested = false;
    F->dynamic_count = 0;
    bool ok = parameters <= BUSTER_FRONT_FAST_ARGUMENTS && !(rest && (F->macros[m].flags & BUSTER_FRONT_MACRO_PASTES) != 0);
    ok = ok && front_context_push(F, BUSTER_FRONT_CONTEXT_BARRIER, 0, 0, 0, 0) && front_frame_push(F, 0, NULL, BUSTER_FRONT_FRAME_LINE);
    if (ok)
    {
        F->trial_barrier = F->context_count;
        ok = front_xbuf_reserve(F, parameters) && front_reserve(F, &F->ranges, &F->range_capacity, F->range_count, (uint64_t)F->range_count + parameters * 4u + 4u, 4, 0) &&
             front_frame_push(F, m, &name, BUSTER_FRONT_FRAME_ARGUMENTS);
    }
    if (ok)
    {
        // The invocation as its arguments' end leaves it: each argument one marker.
        FrontFrame* const frame = F->frames + (F->frame_count - 1u);
        frame->count = parameters;
        frame->end_text = saved.current_end;
        F->range_count += parameters * 4u + 4u;
        for (uint32_t i = 0; i < parameters * 4u + 4u; i += 1)
        {
            F->ranges[frame->ranges + i] = 0;
        }
        for (uint32_t i = 0; i < parameters; i += 1)
        {
            F->xbuf[F->xbuf_count] = (FrontTok){ .data = i, .spell = 0, .kind = TAPE_FRONT_PARAMETER, .flags = 0 };
            F->ranges[frame->ranges + i * 2u] = F->xbuf_count;
            F->ranges[frame->ranges + i * 2u + 1u] = 1;
            F->xbuf_count += 1;
        }
        (void)front_engine(F);
        ok = !F->bailed && !(rest && F->plan_nested);
    }
    const uint32_t start = ok ? F->frames[saved.frames].out_start : 0;
    const uint32_t count = ok ? F->obuf_count - start : 0;
    const uint32_t dynamics = F->dynamic_count;
    for (uint32_t i = 0; ok && i < count; i += 1)
    {
        ok = F->obuf[start + i].kind < TAPE_FRONT_FIRST || front_kind_is_marker(F->obuf[start + i].kind);
    }
    F->trial = false;
    if (ok && front_cache_reserve(F, 1u + dynamics * BUSTER_FRONT_DYNAMIC_WORDS + count))
    {
        uint32_t at = F->cache_count;
        F->cache_kinds[at] = TAPE_FRONT_DYNAMIC;
        F->cache_data[at] = dynamics;
        at += 1;
        for (uint32_t d = 0; d < dynamics; d += 1)
        {
            const FrontDynamic* const dynamic = F->dynamics + d;
            front_plan_operand(F, at, &dynamic->left);
            front_plan_operand(F, at + 2u, &dynamic->right);
            F->cache_kinds[at + 4u] = (uint8_t)dynamic->flags;
            F->cache_data[at + 4u] = (uint32_t)dynamic->active;
            F->cache_kinds[at + 5u] = 0;
            F->cache_data[at + 5u] = (uint32_t)(dynamic->active >> 32);
            at += BUSTER_FRONT_DYNAMIC_WORDS;
        }
        for (uint32_t i = 0; i < count; i += 1)
        {
            F->cache_kinds[at + i] = F->obuf[start + i].kind;
            F->cache_data[at + i] = F->obuf[start + i].data;
            if (front_kind_is_name(F->obuf[start + i].kind))
            {
                front_meta(F, F->obuf[start + i].data)->flags |= BUSTER_FRONT_SLOT_CACHED;
            }
        }
        F->macros[m].cache_start = F->cache_count;
        F->macros[m].cache_count = at + count - F->cache_count;
        F->macros[m].cache_met = F->trial_met;
        F->cache_count = at + count;
    }
    BUSTER_FRONT_COUNT(F->macros[m].cache_count != UINT32_MAX ? 27 : 28, 1);
    front_trial_end(F, &saved);
}

static inline __attribute__((always_inline)) bool front_macro_planned(TapeFront* F, uint32_t m)
{
    if (F->macros[m].cache_epoch != F->epoch || F->macros[m].cache_count == BUSTER_FRONT_CACHE_SEEN)
    {
        front_macro_plan(F, m);
    }
    return F->macros[m].cache_count != UINT32_MAX;
}

// Whether a kept expansion reads as one token would among an invocation's arguments: its parentheses in pairs, no
// comma outside them.
static bool front_kept_is_whole(const TapeFront* F, uint32_t m)
{
    const uint8_t* const kinds = F->cache_kinds + F->macros[m].cache_start;
    const uint32_t count = F->macros[m].cache_count;
    uint32_t depth = 0;
    bool whole = true;
    for (uint32_t k = 0; k < count; k += 1)
    {
        const uint8_t kind = kinds[k];
        whole = whole && !((kind == TAPE_RPAREN || kind == TAPE_COMMA) && depth == 0);
        depth += kind == TAPE_LPAREN;
        depth -= kind == TAPE_RPAREN && depth != 0;
    }
    return whole && depth == 0;
}

// An object-like macro whose kept expansion can stand where its name was read again, with the macros in `active`
// being expanded there: it met none of them, and reads as one token would. A lazy one's line is read first (#3743:
// glibc's empty __DECL_SIMD_cos and its kin, each met first as the name a ## of __MATHCALL_VEC's plan makes); where
// the front can't read it, it stays lazy and stands nowhere.
static bool front_kept_stands(TapeFront* F, uint32_t m, uint64_t active)
{
    if (__builtin_expect((F->macros[m].flags & (BUSTER_FRONT_MACRO_LAZY | BUSTER_FRONT_MACRO_FUNCTION)) == BUSTER_FRONT_MACRO_LAZY, 0))
    {
        front_macro_read(F, m);
    }
    return (F->macros[m].flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_BUILTIN | BUSTER_FRONT_MACRO_SIMPLE | BUSTER_FRONT_MACRO_LAZY)) == 0 && front_macro_isolated(F, m) &&
           (F->macros[m].cache_met & active) == 0 && front_kept_is_whole(F, m);
}

// An argument's edge (its first token, or its end): starts[p] or ends[p], or, for an invocation whole in a block of 64
// raw kinds from `base` with no parenthesis inside (front_expand_fast's simple ones), the p-th set bit of a mask over
// them: each argument's first token (bit 0 and the bit after each comma), or its end (its comma or the `)`). Kept in
// registers, the masks spare a use the wait on the scan's stores to the arrays and their loads (#3743).
static inline __attribute__((always_inline)) uint32_t front_argument_edge(const uint32_t* edges, uint64_t mask, uint32_t base, uint32_t p, bool simple)
{
    return simple ? base + (uint32_t)_tzcnt_u64(_pdep_u64(UINT64_C(1) << p, mask)) : edges[p];
}

// A plan's use where nothing can refuse it: the plan makes no token (it has no ## that makes one) and no argument holds
// a token of the front's own kinds (a macro's name among them), so each argument is its own expansion and is copied
// where its marker stands. front_plan_use writes the same tokens for such a use; its checks, and its scratch for made
// tokens zeroed at every use, were most of the cost of Zydis's 146,569 uses of ZYDIS_NOTMIN(x), each `, x` (#3743).
// The plan's markers are found 64 kinds a step, and the tokens between them are copied as runs: its tokens one at a
// time, a test of each one's kind and a second pass to count them were a third of what was left. The arguments'
// edges are front_argument_edge's (`simple` is a constant where this is inlined); the tape's count is front_resolve's
// in a register (`count`).
static inline __attribute__((always_inline)) bool front_plan_use_plain(TapeFront* F, uint32_t m, const uint32_t* starts, const uint32_t* ends, uint64_t firsts, uint64_t bounds, uint32_t base, uint32_t span, bool simple, uint32_t* count)
{
    const uint32_t first = F->macros[m].cache_start + 1u;
    const uint32_t length = F->macros[m].cache_count - 1u;
    const uint8_t* const plan_kinds = F->cache_kinds + first;
    const uint32_t* const plan_data = F->cache_data + first;
    const __m512i marker = _mm512_set1_epi8((char)TAPE_FRONT_PARAMETER);
    // The room the expansion takes: at most the `span` of all the arguments together for each of the plan's tokens (a
    // marker's argument, and one token for any other); counted exactly only where that doesn't fit, which is what the
    // tape grows by. (A count of the markers at every use was 0.6% of raddbg_main.c's cycles, #3743. The cache's arrays
    // have a vector's room past what they hold.)
    const uint64_t room = (uint64_t)length * ((uint64_t)span + 1u);
    bool done = room < (UINT32_C(1) << 28) && (uint64_t)*count + room <= F->tape->capacity;
    if (!done)
    {
        uint64_t tokens = length;
#pragma clang loop unroll(disable)
        for (uint32_t b = 0; b < length; b += 64)
        {
            uint64_t at = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(plan_kinds + b), marker) & _bzhi_u64(~UINT64_C(0), length - b < 64u ? length - b : 64u);
            while (at != 0)
            {
                const uint32_t p = plan_data[b + (uint32_t)_tzcnt_u64(at)];
                tokens += front_argument_edge(ends, bounds, base, p, simple) - front_argument_edge(starts, firsts, base, p, simple);
                tokens -= 1u;
                at &= at - 1u;
            }
        }
        done = tokens < (UINT32_C(1) << 28) && front_tape_room(F, *count, (uint32_t)tokens);
    }
    if (done)
    {
        Tape* const tape = F->tape;
        uint8_t* const kinds = tape->kinds;
        uint32_t* const data = tape->data;
        const uint8_t* const raw_kinds = F->raw.kinds;
        const uint32_t* const raw_data = F->raw.data;
        uint32_t out = *count;
        uint32_t from = 0;
#pragma clang loop unroll(disable)
        for (uint32_t b = 0; b < length; b += 64)
        {
            uint64_t at = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(plan_kinds + b), marker) & _bzhi_u64(~UINT64_C(0), length - b < 64u ? length - b : 64u);
            while (at != 0)
            {
                const uint32_t k = b + (uint32_t)_tzcnt_u64(at);
                const uint32_t p = plan_data[k];
                const uint32_t arg_first = front_argument_edge(starts, firsts, base, p, simple);
                const uint32_t arg_end = front_argument_edge(ends, bounds, base, p, simple);
                front_tokens_copy(kinds + out, data + out, plan_kinds + from, plan_data + from, k - from);
                out += k - from;
                front_tokens_copy(kinds + out, data + out, raw_kinds + arg_first, raw_data + arg_first, arg_end - arg_first);
                out += arg_end - arg_first;
                from = k + 1u;
                at &= at - 1u;
            }
        }
        front_tokens_copy(kinds + out, data + out, plan_kinds + from, plan_data + from, length - from);
        out += length - from;
        *count = out;
    }
    BUSTER_FRONT_COUNT(done ? 29 : 30, 1);
    return done;
}

#define BUSTER_FRONT_MADE_NOTHING 0u    // both operands were arguments without tokens
#define BUSTER_FRONT_MADE_TOKEN 1u
#define BUSTER_FRONT_MADE_MACRO 2u      // a name that is an object-like macro: its kept expansion (data: the macro)

// Whether raw tokens start .. end are as the text spells them: none is a name the lexer's lookup made its macro's one
// token (front_raw_token gives the name back, as the engine's lists have it).
static bool front_raw_as_written(TapeFront* F, uint32_t start, uint32_t end)
{
    bool written = true;
    for (uint32_t t = start; written && t < end; t += 1)
    {
        FrontTok tok;
        front_raw_token(F, t, &tok);
        written = tok.kind == F->raw.kinds[t] && tok.data == F->raw.data[t];
    }
    return written;
}

// A # of raw tokens start .. end, spelled as front_stringify spells an argument's tokens: they are put in xbuf past
// its count first (nothing of the engine's is there while a plan is used from the text).
static void front_stringify_raw(TapeFront* F, uint32_t start, uint32_t end, FrontTok* tok)
{
    if (front_xbuf_reserve(F, end - start))
    {
        for (uint32_t t = start; t < end; t += 1)
        {
            front_raw_token(F, t, F->xbuf + F->xbuf_count + (t - start));
        }
        front_stringify(F, F->xbuf_count, end - start, 0, tok);
    }
}

// A plan's use: the invocation's expansion written to the tape from the plan and the arguments (raw tokens
// starts[i] .. ends[i]; fronts[i] has bit 7 when one of them is of the front's own kinds), the invocation consumed
// to its parenthesis at `close`. False, with nothing consumed, where the arguments are not what the plan's markers
// stood for, and the engine must expand the invocation:
// - an argument the engine expands first (its parameter is used outside # and ##) must be final tokens and names of
//   object-like macros with kept expansions that read as one token would; nothing the engine is at expands the
//   invocation here, so those expansions are the argument's;
// - an operand of a ## must be one token or none, and what was written when its parameter is expanded first;
// - a token a ## makes that is a macro's name must not be another ##'s operand (which would take its expansion's
//   token), and its macro must be an object-like one with a kept expansion that stands where the ## is. (The macros
//   being expanded there are function-like, the plan's own and those its body invokes: the name is never painted.)
// - an argument a # spells must be as written (front_raw_as_written), with no macro's name.
// A __LINE__ of the plan's expansion is the line of the invocation's `)`, and its __FILE__ the file being read, as the
// engine has them; those tokens and the #'s strings are made only once nothing else can refuse the use.
static bool front_plan_use(TapeFront* F, uint32_t m, const uint32_t* starts, const uint32_t* ends, const uint8_t* fronts, uint32_t close)
{
    const uint32_t parameters = F->macros[m].parameter_count;
    const uint32_t plain = F->macros[m].plain;
    const uint32_t plan = F->macros[m].cache_start;
    const uint32_t dynamics = F->cache_data[plan];
    const uint32_t first = plan + 1u + dynamics * BUSTER_FRONT_DYNAMIC_WORDS;
    const uint32_t plan_end = plan + F->macros[m].cache_count;
    uint32_t expanded[BUSTER_FRONT_FAST_ARGUMENTS + 1u];
    FrontTok made[BUSTER_FRONT_DYNAMICS] = { 0 };
    uint8_t made_state[BUSTER_FRONT_DYNAMICS] = { 0 };
    bool ok = true;
    for (uint32_t d = 0; ok && d < dynamics; d += 1)
    {
        // A string a # makes at each use spells its argument as written: one that holds no macro's name, nor a name the
        // lexer's lookup made its macro's one token (the engine expands both first, and would spell what they give).
        const uint32_t record = plan + 1u + d * BUSTER_FRONT_DYNAMIC_WORDS;
        if ((F->cache_kinds[record + 4u] & BUSTER_FRONT_DYNAMIC_STRING) != 0)
        {
            const uint32_t parameter = F->cache_data[record];
            ok = (fronts[parameter] & 0x80u) == 0 && front_raw_as_written(F, starts[parameter], ends[parameter]);
        }
    }
    for (uint32_t i = 0; ok && i < parameters; i += 1)
    {
        expanded[i] = ends[i] - starts[i];
        if ((fronts[i] & 0x80u) != 0 && ((plain >> i) & 1u) != 0)
        {
            for (uint32_t t = starts[i]; ok && t < ends[i]; t += 1)
            {
                if (F->raw.kinds[t] >= TAPE_FRONT_FIRST)
                {
                    const uint32_t inner = F->raw.kinds[t] == TAPE_FRONT_MACRO ? front_macro_of(F, F->raw.data[t]) : 0;
                    ok = inner != 0 && front_kept_stands(F, inner, 0);
                    expanded[i] += ok ? F->macros[inner].cache_count - 1u : 0u;
                }
            }
        }
    }
    if (ok && dynamics != 0)
    {
        // A paste that makes no token is the engine's to refuse: as in a trial, a failure here is not the unit's.
        F->trial = true;
        F->trial_failed = false;
        for (uint32_t d = 0; ok && d < dynamics; d += 1)
        {
            const uint32_t record = plan + 1u + d * BUSTER_FRONT_DYNAMIC_WORDS;
            if ((F->cache_kinds[record + 4u] & BUSTER_FRONT_DYNAMIC_MADE) != 0)
            {
                // A token of no paste (a #'s string, a __LINE__'s or __FILE__'s), which no paste takes: one, made below
                // once nothing can refuse the use.
                made_state[d] = BUSTER_FRONT_MADE_TOKEN;
            }
            else
            {
                FrontTok operands[2];
                bool present[2];
                for (uint32_t side = 0; side < 2u; side += 1)
                {
                    const uint8_t kind = F->cache_kinds[record + side * 2u];
                    const uint32_t data = F->cache_data[record + side * 2u];
                    operands[side] = (FrontTok){ .data = data, .spell = F->cache_data[record + side * 2u + 1u], .kind = kind, .flags = 0 };
                    present[side] = true;
                    if (kind == TAPE_FRONT_PARAMETER)
                    {
                        const uint32_t length = ends[data] - starts[data];
                        present[side] = length == 1;
                        ok = ok && length <= 1;
                        if (ok && length == 1)
                        {
                            front_raw_token(F, starts[data], &operands[side]);
                            ok = ((plain >> data) & 1u) == 0 || !front_kind_is_name(operands[side].kind) || front_macro_of(F, operands[side].data) == 0;
                        }
                    }
                    else if (kind == TAPE_FRONT_DYNAMIC)
                    {
                        present[side] = made_state[data] != BUSTER_FRONT_MADE_NOTHING;
                        operands[side] = made[data];
                    }
                }
                made_state[d] = present[0] || present[1] ? BUSTER_FRONT_MADE_TOKEN : BUSTER_FRONT_MADE_NOTHING;
                made[d] = operands[present[0] ? 0 : 1];
                if (ok && present[0] && present[1])
                {
                    ok = front_paste(F, &operands[0], &operands[1], &made[d]);
                }
                if (ok && made_state[d] == BUSTER_FRONT_MADE_TOKEN && front_kind_is_name(made[d].kind))
                {
                    // Read again, the token is a name: a macro's is expanded there.
                    const uint32_t named = front_macro_of(F, made[d].data);
                    if (named != 0)
                    {
                        ok = (F->cache_kinds[record + 4u] & BUSTER_FRONT_DYNAMIC_OPERAND) == 0;
                        made_state[d] = BUSTER_FRONT_MADE_MACRO;
                        made[d].data = named;
                    }
                }
            }
        }
        ok = ok && !F->trial_failed;
        if (F->trial_failed)
        {
            F->bailed = false;
        }
        F->trial = false;
        F->trial_failed = false;
        for (uint32_t d = 0; ok && d < dynamics; d += 1)
        {
            if (made_state[d] == BUSTER_FRONT_MADE_MACRO)
            {
                const uint32_t record = plan + 1u + d * BUSTER_FRONT_DYNAMIC_WORDS;
                ok = front_kept_stands(F, (uint32_t)made[d].data, F->cache_data[record + 4u] | ((uint64_t)F->cache_data[record + 5u] << 32));
            }
        }
    }
    uint64_t tokens = 0;
    for (uint32_t k = first; ok && k < plan_end; k += 1)
    {
        const uint8_t kind = F->cache_kinds[k];
        const uint32_t data = F->cache_data[k];
        if (kind == TAPE_FRONT_PARAMETER)
        {
            // (An argument that isn't expanded first is a ## operand, never among the plan's tokens.)
            ok = (fronts[data] & 0x80u) == 0 || ((plain >> data) & 1u) != 0;
            tokens += expanded[data];
        }
        else if (kind == TAPE_FRONT_DYNAMIC)
        {
            // A token of the front's own kinds would leave the unit at the tape: the engine's to say.
            ok = made_state[data] != BUSTER_FRONT_MADE_TOKEN || made[data].kind < TAPE_FRONT_FIRST;
            tokens += made_state[data] == BUSTER_FRONT_MADE_MACRO ? F->macros[made[data].data].cache_count : made_state[data];
        }
        else
        {
            tokens += 1;
        }
    }
    bool done = ok && tokens < (UINT32_C(1) << 28) && front_tape_reserve(F, (uint32_t)tokens);
    // The tokens of no paste, in the order the engine makes them, which is the trial's: a #'s string, a __FILE__'s,
    // a __LINE__'s number, each as the engine makes it. (What fails here leaves the unit, as it would there.)
    for (uint32_t d = 0; done && d < dynamics; d += 1)
    {
        const uint32_t record = plan + 1u + d * BUSTER_FRONT_DYNAMIC_WORDS;
        const uint8_t made_by = F->cache_kinds[record + 4u];
        if ((made_by & BUSTER_FRONT_DYNAMIC_STRING) != 0)
        {
            const uint32_t parameter = F->cache_data[record];
            front_stringify_raw(F, starts[parameter], ends[parameter], &made[d]);
        }
        else if ((made_by & BUSTER_FRONT_DYNAMIC_LINE) != 0)
        {
            // The line of the invocation's `)`, where the engine has its expansion end (front_engine's frame).
            front_int_token(F, front_line_of(F, front_line_place(F, front_position(&F->raw, &F->record_hint, close))), 0, &made[d]);
        }
        else if ((made_by & BUSTER_FRONT_DYNAMIC_FILE) != 0)
        {
            front_file_token(F, false, 0, &made[d]);
        }
        done = !F->bailed;
    }
    if (done)
    {
        Tape* const tape = F->tape;
        uint32_t out = tape->count;
        for (uint32_t k = first; k < plan_end; k += 1)
        {
            const uint8_t kind = F->cache_kinds[k];
            const uint32_t data = F->cache_data[k];
            if (kind == TAPE_FRONT_PARAMETER && (fronts[data] & 0x80u) == 0)
            {
                front_tokens_copy(tape->kinds + out, tape->data + out, F->raw.kinds + starts[data], F->raw.data + starts[data], ends[data] - starts[data]);
                out += ends[data] - starts[data];
            }
            else if (kind == TAPE_FRONT_PARAMETER)
            {
                for (uint32_t t = starts[data]; t < ends[data]; t += 1)
                {
                    if (F->raw.kinds[t] < TAPE_FRONT_FIRST)
                    {
                        tape->kinds[out] = F->raw.kinds[t];
                        tape->data[out] = F->raw.data[t];
                        out += 1;
                    }
                    else
                    {
                        const FrontMacro* const inner = F->macros + front_macro_of(F, F->raw.data[t]);
                        front_tokens_copy(tape->kinds + out, tape->data + out, F->cache_kinds + inner->cache_start, F->cache_data + inner->cache_start, inner->cache_count);
                        out += inner->cache_count;
                    }
                }
            }
            else if (kind == TAPE_FRONT_DYNAMIC && made_state[data] == BUSTER_FRONT_MADE_MACRO)
            {
                const FrontMacro* const named = F->macros + made[data].data;
                front_tokens_copy(tape->kinds + out, tape->data + out, F->cache_kinds + named->cache_start, F->cache_data + named->cache_start, named->cache_count);
                out += named->cache_count;
            }
            else if (kind == TAPE_FRONT_DYNAMIC)
            {
                tape->kinds[out] = (uint8_t)made[data].kind;
                tape->data[out] = (uint32_t)made[data].data;
                out += made_state[data];
            }
            else
            {
                tape->kinds[out] = kind;
                tape->data[out] = data;
                out += 1;
            }
        }
        tape->count = out;
        F->raw_pos = close + 1u;
    }
    BUSTER_FRONT_COUNT(done ? 29 : 30, 1);
    return done;
}

// The macros of the lists the engine is reading (bit m & 63): their names are painted where it is.
static uint64_t front_lists_active(const TapeFront* F)
{
    uint64_t active = 0;
    for (uint32_t c = 0; c < F->context_count; c += 1)
    {
        if (F->contexts[c].kind == BUSTER_FRONT_CONTEXT_LIST && F->contexts[c].macro != 0)
        {
            active |= UINT64_C(1) << (F->contexts[c].macro & 63u);
        }
    }
    return active;
}

// The macros of the lists the engine is reading, enabled for a trial made where the engine is (front_engine_plan),
// so that the trial gives what it gives in the text; then disabled again, as each is while its list is read.
static void front_lists_enable(TapeFront* F, bool enable)
{
    for (uint32_t c = 0; c < F->context_count; c += 1)
    {
        const uint32_t m = F->contexts[c].kind == BUSTER_FRONT_CONTEXT_LIST ? F->contexts[c].macro : 0;
        if (m != 0)
        {
            F->macros[m].flags = (uint8_t)(enable ? (F->macros[m].flags & ~BUSTER_FRONT_MACRO_DISABLED) : (F->macros[m].flags | BUSTER_FRONT_MACRO_DISABLED));
        }
    }
}

// A plan's use where the engine reads a list (front_engine_plan): front_plan_use's, with the arguments in xbuf
// (starts[i] .. ends[i]), none holding a macro's name, so that each is its own expansion and what a # spells. The
// pastes are made first, as in a trial: one that makes no token, or a macro's name (which the engine expands, or
// paints where its macro is being expanded), refuses the use, with no string made yet. Then the strings, in the
// order the engine makes them, since no paste takes one.
static bool front_plan_use_list(TapeFront* F, uint32_t m, const uint32_t* starts, const uint32_t* ends)
{
    const uint32_t plan = F->macros[m].cache_start;
    const uint32_t dynamics = F->cache_data[plan];
    const uint32_t first = plan + 1u + dynamics * BUSTER_FRONT_DYNAMIC_WORDS;
    const uint32_t plan_end = plan + F->macros[m].cache_count;
    FrontTok made[BUSTER_FRONT_DYNAMICS] = { 0 };
    uint8_t made_state[BUSTER_FRONT_DYNAMICS] = { 0 };
    bool ok = true;
    if (dynamics != 0)
    {
        F->trial = true;
        F->trial_failed = false;
        for (uint32_t d = 0; ok && d < dynamics; d += 1)
        {
            const uint32_t record = plan + 1u + d * BUSTER_FRONT_DYNAMIC_WORDS;
            if ((F->cache_kinds[record + 4u] & (BUSTER_FRONT_DYNAMIC_LINE | BUSTER_FRONT_DYNAMIC_FILE)) != 0)
            {
                // A __LINE__ or __FILE__ where the engine reads a list is the engine's.
                ok = false;
            }
            else if ((F->cache_kinds[record + 4u] & BUSTER_FRONT_DYNAMIC_STRING) == 0)
            {
                FrontTok operands[2];
                bool present[2];
                for (uint32_t side = 0; side < 2u; side += 1)
                {
                    const uint8_t kind = F->cache_kinds[record + side * 2u];
                    const uint32_t data = F->cache_data[record + side * 2u];
                    operands[side] = (FrontTok){ .data = data, .spell = F->cache_data[record + side * 2u + 1u], .kind = kind, .flags = 0 };
                    present[side] = true;
                    if (kind == TAPE_FRONT_PARAMETER)
                    {
                        const uint32_t length = ends[data] - starts[data];
                        present[side] = length == 1;
                        ok = ok && length <= 1;
                        if (ok && length == 1)
                        {
                            operands[side] = F->xbuf[starts[data]];
                        }
                    }
                    else if (kind == TAPE_FRONT_DYNAMIC)
                    {
                        present[side] = made_state[data] != BUSTER_FRONT_MADE_NOTHING;
                        operands[side] = made[data];
                    }
                }
                made_state[d] = present[0] || present[1] ? BUSTER_FRONT_MADE_TOKEN : BUSTER_FRONT_MADE_NOTHING;
                made[d] = operands[present[0] ? 0 : 1];
                if (ok && present[0] && present[1])
                {
                    ok = front_paste(F, &operands[0], &operands[1], &made[d]);
                }
                const bool token = made_state[d] == BUSTER_FRONT_MADE_TOKEN;
                ok = ok && !(token && (made[d].kind >= TAPE_FRONT_FIRST || (front_kind_is_name(made[d].kind) && front_macro_of(F, made[d].data) != 0)));
            }
        }
        ok = ok && !F->trial_failed;
        if (F->trial_failed)
        {
            F->bailed = false;
        }
        F->trial = false;
        F->trial_failed = false;
        for (uint32_t d = 0; ok && d < dynamics; d += 1)
        {
            const uint32_t record = plan + 1u + d * BUSTER_FRONT_DYNAMIC_WORDS;
            if ((F->cache_kinds[record + 4u] & BUSTER_FRONT_DYNAMIC_STRING) != 0)
            {
                const uint32_t parameter = F->cache_data[record];
                front_stringify(F, starts[parameter], ends[parameter] - starts[parameter], 0, &made[d]);
                made_state[d] = BUSTER_FRONT_MADE_TOKEN;
                ok = !F->bailed;
            }
        }
    }
    // The plan's markers (an argument's or a made token's) found 64 kinds a step, and the tokens between them copied as
    // runs: a test of every token's kind, to count and then to copy, was some 190 instructions of an X-macro list's
    // entry (#3743). The cache's arrays have a vector's room past what they hold.
    const uint32_t length = plan_end - first;
    const uint8_t* const plan_kinds = F->cache_kinds + first;
    const uint32_t* const plan_data = F->cache_data + first;
    const __m512i parameter = _mm512_set1_epi8((char)TAPE_FRONT_PARAMETER);
    const __m512i dynamic = _mm512_set1_epi8((char)TAPE_FRONT_DYNAMIC);
    uint64_t tokens = length;
#pragma clang loop unroll(disable)
    for (uint32_t b = 0; ok && b < length; b += 64)
    {
        const __m512i kinds = _mm512_loadu_si512(plan_kinds + b);
        uint64_t at = (_mm512_cmpeq_epi8_mask(kinds, parameter) | _mm512_cmpeq_epi8_mask(kinds, dynamic)) & _bzhi_u64(~UINT64_C(0), length - b < 64u ? length - b : 64u);
        while (at != 0)
        {
            const uint32_t k = b + (uint32_t)_tzcnt_u64(at);
            const uint32_t data = plan_data[k];
            tokens += (plan_kinds[k] == TAPE_FRONT_PARAMETER ? ends[data] - starts[data] : made_state[data]) - 1u;
            at &= at - 1u;
        }
    }
    const bool done = ok && tokens < (UINT32_C(1) << 28) && front_tape_reserve(F, (uint32_t)tokens);
    if (done)
    {
        Tape* const tape = F->tape;
        uint8_t* const kinds = tape->kinds;
        uint32_t* const data = tape->data;
        uint32_t out = tape->count;
        uint32_t from = 0;
#pragma clang loop unroll(disable)
        for (uint32_t b = 0; b < length; b += 64)
        {
            const __m512i block = _mm512_loadu_si512(plan_kinds + b);
            uint64_t at = (_mm512_cmpeq_epi8_mask(block, parameter) | _mm512_cmpeq_epi8_mask(block, dynamic)) & _bzhi_u64(~UINT64_C(0), length - b < 64u ? length - b : 64u);
            while (at != 0)
            {
                const uint32_t k = b + (uint32_t)_tzcnt_u64(at);
                const uint32_t marker = plan_data[k];
                front_tokens_copy(kinds + out, data + out, plan_kinds + from, plan_data + from, k - from);
                out += k - from;
                if (plan_kinds[k] == TAPE_FRONT_PARAMETER)
                {
                    for (uint32_t t = starts[marker]; t < ends[marker]; t += 1)
                    {
                        kinds[out] = (uint8_t)F->xbuf[t].kind;
                        data[out] = (uint32_t)F->xbuf[t].data;
                        out += 1;
                    }
                }
                else
                {
                    kinds[out] = (uint8_t)made[marker].kind;
                    data[out] = (uint32_t)made[marker].data;
                    out += made_state[marker];
                }
                from = k + 1u;
                at &= at - 1u;
            }
        }
        front_tokens_copy(kinds + out, data + out, plan_kinds + from, plan_data + from, length - from);
        out += length - from;
        tape->count = out;
    }
    return done;
}

// An invocation the engine reads whole in its top list, where no frame collects tokens and no trial is made: its
// expansion written to the tape from its macro's plan (or kept expansion, for a body that uses no parameter), where
// the engine would have collected the arguments, substituted the body and read it again. Taken where each argument
// holds no macro's name and the plan met none of the macros being expanded here (their names are painted here, and
// weren't in the plan's trial, which is made with those macros enabled). One invocation for the engine's five
// stages; #3743: the RAD Debugger's X-macro lists, CV_Reg_X64_XList(X)'s 700 entries four times in some units, each
// `X(AL, 1, rax, 0, 1)` a paste or a `str8_lit(Stringify(_N))`. True when the invocation is on the tape.
static bool front_engine_plan(TapeFront* F)
{
    bool done = false;
    const uint32_t list = F->context_count - 1u;
    if (F->frame_count == 0 && F->context_count != 0 && !F->trial && !F->planning && F->defined_skip == 0 && F->contexts[list].kind == BUSTER_FRONT_CONTEXT_LIST &&
        F->contexts[list].cur + 1u < F->contexts[list].end && F->xbuf[F->contexts[list].cur + 1u].kind == TAPE_LPAREN &&
        front_kind_is_name(F->xbuf[F->contexts[list].cur].kind) && (F->xbuf[F->contexts[list].cur].flags & BUSTER_FRONT_TOK_NOEXPAND) == 0)
    {
        const uint32_t m = front_macro_use(F, F->xbuf[F->contexts[list].cur].data);
        const uint32_t parameters = m != 0 ? F->macros[m].parameter_count : 0;
        const bool variadic = m != 0 && (F->macros[m].flags & BUSTER_FRONT_MACRO_VARIADIC) != 0;
        if (m != 0 && (F->macros[m].flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_BUILTIN | BUSTER_FRONT_MACRO_DISABLED)) == BUSTER_FRONT_MACRO_FUNCTION &&
            parameters <= BUSTER_FRONT_FAST_ARGUMENTS && F->macros[m].cache_epoch != F->epoch)
        {
            // Its first use this epoch: the engine's. Its plan is made at the next.
            F->macros[m].cache_epoch = F->epoch;
            F->macros[m].cache_count = BUSTER_FRONT_CACHE_SEEN;
        }
        else if (m != 0 && (F->macros[m].flags & (BUSTER_FRONT_MACRO_FUNCTION | BUSTER_FRONT_MACRO_BUILTIN | BUSTER_FRONT_MACRO_DISABLED)) == BUSTER_FRONT_MACRO_FUNCTION &&
                 parameters <= BUSTER_FRONT_FAST_ARGUMENTS && F->macros[m].cache_count != UINT32_MAX)
        {
            // The invocation's extent and its arguments' ranges, in the list.
            const uint32_t end = F->contexts[list].end;
            uint32_t starts[BUSTER_FRONT_FAST_ARGUMENTS + 1u];
            uint32_t ends[BUSTER_FRONT_FAST_ARGUMENTS + 1u];
            uint32_t argument = 0;
            uint32_t depth = 0;
            uint32_t j = F->contexts[list].cur + 2u;
            bool closed = false;
            bool fits = true;
            bool clean = true;
            starts[0] = j;
            while (fits && clean && !closed && j < end)
            {
                const FrontTok* const tok = F->xbuf + j;
                if (tok->kind == TAPE_RPAREN && depth == 0)
                {
                    ends[argument] = j;
                    closed = true;
                }
                else if (tok->kind == TAPE_COMMA && depth == 0 && !(variadic && argument + 1u == parameters))
                {
                    ends[argument] = j;
                    argument += 1;
                    fits = argument < parameters;
                    starts[argument < BUSTER_FRONT_FAST_ARGUMENTS ? argument : 0] = j + 1u;
                    j += 1;
                }
                else
                {
                    depth += tok->kind == TAPE_LPAREN;
                    depth -= tok->kind == TAPE_RPAREN;
                    clean = tok->kind < TAPE_FRONT_FIRST && (!front_kind_is_name(tok->kind) || front_macro_of(F, tok->data) == 0);
                    j += 1;
                }
            }
            // The count, as the engine's reading has it.
            const uint32_t given = argument + 1u;
            const bool none = closed && given == 1 && ends[0] == starts[0];
            const bool counted = closed && fits && clean && (given == parameters || (parameters == 0 && none) || (variadic && given + 1u == parameters));
            if (counted && variadic && (given + 1u == parameters || (parameters == 1 && none)))
            {
                // The variable arguments left out: an empty range.
                starts[parameters - 1u] = j;
                ends[parameters - 1u] = j;
            }
            if (counted)
            {
                const bool kept = F->macros[m].used == 0;
                if (F->macros[m].cache_count == BUSTER_FRONT_CACHE_SEEN)
                {
                    front_lists_enable(F, true);
                    (void)(kept ? front_macro_isolated(F, m) : front_macro_planned(F, m));
                    front_lists_enable(F, false);
                }
                if (F->macros[m].cache_count != UINT32_MAX && (F->macros[m].cache_met & front_lists_active(F)) == 0)
                {
                    if (kept)
                    {
                        const uint32_t count = F->macros[m].cache_count;
                        done = front_tape_reserve(F, count);
                        if (done)
                        {
                            Tape* const tape = F->tape;
                            front_tokens_copy(tape->kinds + tape->count, tape->data + tape->count, F->cache_kinds + F->macros[m].cache_start, F->cache_data + F->macros[m].cache_start, count);
                            tape->count += count;
                        }
                    }
                    else
                    {
                        done = front_plan_use_list(F, m, starts, ends);
                    }
                }
            }
            if (done)
            {
                // The invocation read, as front_next reads its last token.
                FrontContext* const context = F->contexts + list;
                context->cur = j + 1u;
                context->space = BUSTER_FRONT_FIRST_AS_IS;
                F->pending_space = false;
                F->current_end = context->end_text;
                F->expansions += 1;
            }
        }
    }
    return done;
}

// Whether front_plan_use must refuse the use before its plan is made: an argument the engine expands first holds a
// function-like macro's name, which no kept expansion stands for. An X-macro list's use, `CV_Reg_X64_XList(X)`, is
// such a use: the list's plan (a trial over its 700 entries) was made at each use and never taken (#3743).
static bool front_plan_refuses(TapeFront* F, uint32_t m, const uint32_t* starts, const uint32_t* ends, const uint8_t* fronts)
{
    const uint32_t parameters = F->macros[m].parameter_count;
    const uint32_t plain = F->macros[m].plain;
    bool refuses = false;
    for (uint32_t i = 0; i < parameters && !refuses; i += 1)
    {
        if ((fronts[i] & 0x80u) != 0 && ((plain >> i) & 1u) != 0)
        {
            for (uint32_t t = starts[i]; t < ends[i] && !refuses; t += 1)
            {
                const uint32_t inner = F->raw.kinds[t] == TAPE_FRONT_MACRO ? front_macro_of(F, F->raw.data[t]) : 0;
                refuses = inner != 0 && (F->macros[inner].flags & BUSTER_FRONT_MACRO_FUNCTION) != 0;
            }
        }
    }
    return refuses;
}

// Cold out-of-line helper for consecutive 1-arg 3-token `MACRO(tok) -> FIXED tok` runs (Zydis's 146,822 `ZYDIS_NOTMIN(x)`).
static __attribute__((noinline, cold)) uint32_t front_expand_fast_batch(TapeFront* F, uint32_t m, uint32_t m_ident, uint32_t cur, uint32_t* tape_count)
{
    Tape* const tape = F->tape;
    const uint8_t* const kinds = F->raw.kinds;
    const uint32_t count = F->raw.count;
    const uint8_t fixed_k = F->cache_kinds[F->macros[m].cache_start + 1u];
    const uint32_t fixed_d = F->cache_data[F->macros[m].cache_start + 1u];
    uint32_t tc = *tape_count;
    bool batching = true;
    while (batching && cur + 3u < count && kinds[cur] == TAPE_FRONT_MACRO && F->raw.data[cur] == m_ident &&
           kinds[cur + 1u] == TAPE_LPAREN && kinds[cur + 3u] == TAPE_RPAREN)
    {
        const uint8_t ak = kinds[cur + 2u];
        if (ak < TAPE_FRONT_FIRST && ak != TAPE_LPAREN && ak != TAPE_RPAREN && ak != TAPE_COMMA && front_tape_room(F, tc, 2u))
        {
            tape->kinds[tc] = fixed_k;
            tape->data[tc] = fixed_d;
            tape->kinds[tc + 1u] = ak;
            tape->data[tc + 1u] = F->raw.data[cur + 2u];
            tc += 2u;
            cur += 4u;
        }
        else
        {
            batching = false;
        }
    }
    *tape_count = tc;
    return cur;
}

// The macro whose name is raw token `at` expanded into the tape without the engine, where its expansion is a copy: an
// object-like macro's kept expansion; a function-like macro's, with its invocation whole in the segment, from its kept
// expansion (no parameter used) or its plan and arguments that hold no macro's name. False when the engine must
// (nothing is consumed then). The tape's count is front_resolve's in a register (`tape_count`), and so is where the
// resolution goes on (`next`): both are written through to the tape and F->raw_pos, which nothing here reads back but
// after front_plan_use, which reads and writes them there.
static inline __attribute__((always_inline)) bool front_expand_fast(TapeFront* F, uint32_t at, uint32_t* tape_count, uint32_t* next)
{
    const uint32_t m = F->raw.kinds[at] == TAPE_FRONT_MACRO ? front_macro_use(F, F->raw.data[at]) : 0;
    bool done = false;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    if (m == 0 || (F->macros[m].flags & BUSTER_FRONT_MACRO_BUILTIN) != 0 ||
        (F->hrec_active && ((F->macros[m].flags & BUSTER_FRONT_MACRO_FUNCTION) != 0 || F->macros[m].body_count != 0)))
#else
    if (m == 0 || (F->macros[m].flags & BUSTER_FRONT_MACRO_BUILTIN) != 0)
#endif
    {
        // The engine's.
    }
    else if ((F->macros[m].flags & BUSTER_FRONT_MACRO_FUNCTION) == 0)
    {
        if (F->macros[m].body_count == 0)
        {
            *next = at + 1u;
            done = true;
        }
        else
        {
            // (A first use this epoch of one kept later is the engine's, which marks it seen: its expansion is kept at the
            // next.)
            const bool made = F->macros[m].cache_epoch == F->epoch && F->macros[m].cache_count != BUSTER_FRONT_CACHE_SEEN;
            if ((F->macros[m].cache_epoch == F->epoch || !front_kept_later(F, m)) && front_macro_isolated(F, m) && front_tape_room(F, *tape_count, F->macros[m].cache_count))
            {
                F->macros[m].copied = (uint8_t)(F->macros[m].copied | (made ? 1u : 0u));
                Tape* const tape = F->tape;
                const uint32_t cached = F->macros[m].cache_count;
                front_tokens_copy(tape->kinds + *tape_count, tape->data + *tape_count, F->cache_kinds + F->macros[m].cache_start, F->cache_data + F->macros[m].cache_start, cached);
                *tape_count += cached;
                *next = at + 1u;
                done = true;
            }
        }
    }
    else if (at + 1u < F->raw.count && F->raw.kinds[at + 1u] != TAPE_LPAREN)
    {
        // A function-like macro's name without its parenthesis: an identifier.
        if (front_tape_room(F, *tape_count, 1))
        {
            F->tape->kinds[*tape_count] = F->macros[m].saved_kind;
            F->tape->data[*tape_count] = F->raw.data[at];
            *tape_count += 1;
            *next = at + 1u;
            done = true;
        }
    }
    else if (at + 1u < F->raw.count)
    {
        // The invocation's extent and its arguments' ranges, from the raw kinds: parentheses and commas there are the
        // text's own. They are found 64 kinds a step by masks. (The raw arrays have BUSTER_FRONT_SLACK tokens of room
        // past their count: a block's load stays in them.)
        const uint8_t* const kinds = F->raw.kinds;
        const uint32_t count = F->raw.count;
        const uint32_t parameters = F->macros[m].parameter_count;
        const bool variadic = (F->macros[m].flags & BUSTER_FRONT_MACRO_VARIADIC) != 0;
        const __m512i lparen = _mm512_set1_epi8((char)TAPE_LPAREN);
        const __m512i rparen = _mm512_set1_epi8((char)TAPE_RPAREN);
        const __m512i comma = _mm512_set1_epi8((char)TAPE_COMMA);
        // A simple invocation, whole in the first block with no parenthesis before its `)`, and arguments that hold
        // no token of the front's own kinds, as many as the parameters: its arguments' edges are masks over the block
        // (front_argument_edge), and a plain plan writes it (nearly every use in a table such as Zydis's).
        const uint32_t base = at + 2u;
        const uint64_t window = _bzhi_u64(~UINT64_C(0), count - base < 64u ? count - base : 64u);
        const __m512i head = _mm512_loadu_si512(kinds + base);
        const uint64_t shut = _blsi_u64(_mm512_cmpeq_epi8_mask(head, rparen) & window);
        const uint64_t inside = shut - 1u;
        const uint64_t separators = _mm512_cmpeq_epi8_mask(head, comma) & inside;
        const uint64_t bounds = separators | shut;
        const uint32_t given = (uint32_t)_mm_popcnt_u64(bounds);
        if (F->macros[m].used == 0 && !variadic)
        {
            // Unused-parameter function-like macros (`assert(X)`, `testcase(X)`, `ALWAYS(X)`, `NEVER(X)`,
            // `lua_assert(X)`): C never macro-expands unused arguments, so skip balanced `(...)` directly (#3743).
            uint32_t close_pos = 0;
            bool matched = false;
            if (shut != 0 && (_mm512_cmpeq_epi8_mask(head, lparen) & inside) == 0)
            {
                if (given == parameters || (parameters == 0 && shut == 1u))
                {
                    close_pos = base + (uint32_t)_tzcnt_u64(shut);
                    matched = true;
                }
            }
            else
            {
                uint32_t depth = 0;
                uint32_t commas_top = 0;
                uint32_t j = base;
                bool closed = false;
                while (!closed && j < count)
                {
                    const uint32_t left = count - j < 64u ? count - j : 64u;
                    const uint64_t valid = _bzhi_u64(~UINT64_C(0), left);
                    const __m512i block = _mm512_loadu_si512(kinds + j);
                    const uint64_t opens = _mm512_cmpeq_epi8_mask(block, lparen) & valid;
                    const uint64_t closes = _mm512_cmpeq_epi8_mask(block, rparen) & valid;
                    const uint64_t commas = _mm512_cmpeq_epi8_mask(block, comma) & valid;
                    uint64_t events = opens | closes | commas;
                    while (events != 0 && !closed)
                    {
                        const uint32_t e = (uint32_t)_tzcnt_u64(events);
                        const uint64_t bit = UINT64_C(1) << e;
                        events &= events - 1u;
                        if ((closes & bit) != 0 && depth == 0)
                        {
                            close_pos = j + e;
                            closed = true;
                        }
                        else if ((commas & bit) != 0 && depth == 0)
                        {
                            commas_top += 1u;
                        }
                        else
                        {
                            depth += (opens & bit) != 0;
                            depth -= (closes & bit) != 0;
                        }
                    }
                    j += left;
                }
                if (closed && ((parameters != 0 && commas_top + 1u == parameters) || (parameters == 0 && commas_top == 0 && close_pos == base)))
                {
                    matched = true;
                }
            }
            if (matched)
            {
                if (F->macros[m].body_count == 0)
                {
                    *next = close_pos + 1u;
                    done = true;
                }
                else if (front_macro_isolated(F, m) && front_tape_room(F, *tape_count, F->macros[m].cache_count))
                {
                    const uint32_t ccount = F->macros[m].cache_count;
                    if (ccount != 0)
                    {
                        front_tokens_copy(F->tape->kinds + *tape_count, F->tape->data + *tape_count, F->cache_kinds + F->macros[m].cache_start, F->cache_data + F->macros[m].cache_start, ccount);
                        *tape_count += ccount;
                    }
                    *next = close_pos + 1u;
                    done = true;
                }
            }
        }
        else if (shut != 0 && ((_mm512_cmpeq_epi8_mask(head, lparen) | _mm512_movepi8_mask(head)) & inside) == 0 && !variadic &&
                 (given == parameters || (parameters == 0 && shut == 1u)) && front_macro_planned(F, m) && F->cache_data[F->macros[m].cache_start] == 0)
        {
            done = front_plan_use_plain(F, m, NULL, NULL, (separators << 1) | 1u, bounds, base, (uint32_t)_tzcnt_u64(shut), true, tape_count);
            uint32_t cur = base + (uint32_t)_tzcnt_u64(shut) + 1u;
            // Consecutive 1-arg 3-token `MACRO(tok) -> FIXED tok` runs (Zydis's 146,822 `ZYDIS_NOTMIN(x)`).
            if (__builtin_expect(done && parameters == 1u && F->macros[m].cache_count == 3u && cur + 3u < count &&
                                 kinds[cur] == TAPE_FRONT_MACRO && F->raw.data[cur] == F->raw.data[at] &&
                                 F->cache_kinds[F->macros[m].cache_start + 1u] < TAPE_FRONT_FIRST &&
                                 F->cache_kinds[F->macros[m].cache_start + 2u] == TAPE_FRONT_PARAMETER, 0))
            {
                cur = front_expand_fast_batch(F, m, F->raw.data[at], cur, tape_count);
            }
            *next = cur;
        }
        else
        {
            // The general case: the parentheses and the commas visited in order, and the tokens between them given to
            // their argument a block at a time, its fronts bit set where one is of the front's own kinds (bit 7).
            uint32_t starts[BUSTER_FRONT_FAST_ARGUMENTS + 1u];
            uint32_t ends[BUSTER_FRONT_FAST_ARGUMENTS + 1u];
            uint8_t fronts[BUSTER_FRONT_FAST_ARGUMENTS + 1u];   // an argument has a token of the front's own kinds
            uint64_t fronted = 0;                               // some argument has
            uint32_t argument = 0;
            uint32_t depth = 0;
            uint32_t j = at + 2u;
            bool closed = false;
            bool fits = parameters <= BUSTER_FRONT_FAST_ARGUMENTS;
            starts[0] = j;
            fronts[0] = 0;
            while (fits && !closed && j < count)
            {
                const uint32_t left = count - j < 64u ? count - j : 64u;
                const uint64_t valid = _bzhi_u64(~UINT64_C(0), left);
                const __m512i block = _mm512_loadu_si512(kinds + j);
                const uint64_t opens = _mm512_cmpeq_epi8_mask(block, lparen) & valid;
                const uint64_t closes = _mm512_cmpeq_epi8_mask(block, rparen) & valid;
                const uint64_t commas = _mm512_cmpeq_epi8_mask(block, comma) & valid;
                const uint64_t front = _mm512_movepi8_mask(block) & valid;
                uint64_t events = opens | closes | commas;
                uint32_t from = 0;      // the block's first token not given to an argument yet
                uint32_t onward = left; // where the scan goes on from
                while (events != 0 && fits && !closed)
                {
                    const uint32_t e = (uint32_t)_tzcnt_u64(events);
                    const uint64_t bit = UINT64_C(1) << e;
                    events &= events - 1u;
                    if (front != 0)
                    {
                        const uint64_t held = front & _bzhi_u64(~UINT64_C(0), e) & ~_bzhi_u64(~UINT64_C(0), from);
                        fronts[argument] |= held != 0 ? 0x80u : 0u;
                        fronted |= held;
                    }
                    if ((closes & bit) != 0 && depth == 0)
                    {
                        ends[argument] = j + e;
                        closed = true;
                        onward = e;
                    }
                    else if ((commas & bit) != 0 && depth == 0 && !(variadic && argument + 1u == parameters))
                    {
                        ends[argument] = j + e;
                        argument += 1;
                        fits = argument < parameters;
                        starts[argument < BUSTER_FRONT_FAST_ARGUMENTS ? argument : 0] = j + e + 1u;
                        fronts[argument < BUSTER_FRONT_FAST_ARGUMENTS ? argument : 0] = 0;
                        onward = e + 1u;
                    }
                    else
                    {
                        depth += (opens & bit) != 0;
                        depth -= (closes & bit) != 0;
                    }
                    from = e + 1u;
                }
                if (fits && !closed)
                {
                    // The block's tokens past its last event are the argument's.
                    const uint64_t held = front & ~_bzhi_u64(~UINT64_C(0), from);
                    fronts[argument] |= held != 0 ? 0x80u : 0u;
                    fronted |= held;
                }
                j += onward;
            }
            // The count, as the engine's reading has it.
            const uint32_t given = argument + 1u;
            const bool none = closed && given == 1 && ends[0] == starts[0];
            bool counted = closed && fits && (given == parameters || (parameters == 0 && none) || (variadic && given + 1u == parameters));
            if (counted && variadic && (given + 1u == parameters || (parameters == 1 && none)))
            {
                // The variable arguments left out: an empty range.
                starts[parameters - 1u] = j;
                ends[parameters - 1u] = j;
                fronts[parameters - 1u] = 0;
            }
            if (!counted)
            {
                // The engine's: it reads on past the segment, or refuses the invocation.
            }
            else if (F->macros[m].used == 0)
            {
                BUSTER_FRONT_COUNT(25, j - at - 2u);
                BUSTER_FRONT_COUNT(26, 1);
                if (front_macro_isolated(F, m) && front_tape_room(F, *tape_count, F->macros[m].cache_count))
                {
                    Tape* const tape = F->tape;
                    const uint32_t cached = F->macros[m].cache_count;
                    front_tokens_copy(tape->kinds + *tape_count, tape->data + *tape_count, F->cache_kinds + F->macros[m].cache_start, F->cache_data + F->macros[m].cache_start, cached);
                    *tape_count += cached;
                    *next = j + 1u;
                    done = true;
                }
            }
            else if (fronted != 0 && front_plan_refuses(F, m, starts, ends, fronts))
            {
                // The engine's, with no plan made for a use that can't take it. (Only an argument with a macro's name
                // can refuse it.)
            }
            else if (front_macro_planned(F, m))
            {
                // (A plan that makes tokens has them counted in its first word.)
                const bool plain = fronted == 0 && F->cache_data[F->macros[m].cache_start] == 0;
                if (plain)
                {
                    done = front_plan_use_plain(F, m, starts, ends, 0, 0, 0, j - at - 2u, false, tape_count);
                    *next = j + 1u;
                }
                else
                {
                    done = front_plan_use(F, m, starts, ends, fronts, j);
                    *next = F->raw_pos;
                    *tape_count = F->tape->count;
                }
            }
        }
    }
    if (done)
    {
        F->raw_pos = *next;
        F->tape->count = *tape_count;
    }
    return done;
}

// The macro whose name is raw token F->raw_pos, expanded into the tape.
static void front_expand_hit(TapeFront* F)
{
    FrontTok tok;
    front_raw_token(F, F->raw_pos, &tok);
    F->raw_pos += 1;
    F->current_end = front_line_place(F, tok.spell);
    F->pending_space = false;
    const uint32_t m = front_kind_is_name(tok.kind) ? front_macro_use(F, tok.data) : 0;
    if (m == 0)
    {
        front_emit(F, &tok);
    }
    else
    {
        front_engine_name(F, &tok, m);
        bool running = true;
        while (running && !F->bailed)
        {
            if (front_engine(F) == FRONT_ENGINE_NEED_RAW)
            {
                if (!front_segment(F, true))
                {
                    F->raw_dry = true;
                }
            }
            else
            {
                running = false;
            }
        }
        F->xbuf_count = 0;
        F->obuf_count = 0;
        F->range_count = 0;
        // The object-like macros the engine met with no expansion kept: kept now, for their next uses this epoch.
        for (uint32_t i = 0; i < F->kept_wanted_count && !F->bailed; i += 1)
        {
            (void)front_macro_isolated(F, F->kept_wanted[i]);
        }
        F->kept_wanted_count = 0;
    }
}

// The raw segment into the tape: the tokens between two macros' names as they are, each macro expanded.
static inline __attribute__((always_inline)) void front_resolve(TapeFront* F)
{
    const uint32_t clock = front_clock(BUSTER_FRONT_CLOCK_RESOLVE);
    const uint32_t start_pos = F->raw_start_pos;
    F->raw_start_pos = 0;
    F->raw_hits_prev = F->raw.hit_count != 0 ? 1u : 0u;
    F->raw_pos = start_pos;
    F->raw_hit = 0;
    F->record_hint = 0;
    F->context_count = 0;
    (void)front_context_push(F, BUSTER_FRONT_CONTEXT_RAW, 0, 0, 0, 0);
#if BUSTER_TAPE_DWARF
    // What a directive put on the tape since the last segment (a pragma's token) is where the token before it was.
    if (!F->in_raw_func)
    {
        front_source_fill(F, F->source_last_line);
        front_source_files(F, F->source_last_file);
    }
#endif
    // The cursor, the next hit and the tape's count, in registers: each is written through to F->raw_pos, F->raw_hit
    // and the tape as it changes, for whatever reads them there, and read back only after the engine, which moves
    // them. (Read from F at every hit, each hit waited on the last one's stores: Zydis's tables, a hit every two or
    // three tokens, #3743.)
    Tape* const tape = F->tape;
    uint32_t pos = start_pos;
    uint32_t hit = 0;
    uint32_t count = tape->count;
    while (!F->bailed && pos < F->raw.count)
    {
        // (A hit whose token a lazy macro's read made its one token, front_raw_simplified, is copied with its run.)
        while (hit < F->raw.hit_count && (F->raw.hits[hit] < pos || F->raw.kinds[F->raw.hits[hit]] < TAPE_FRONT_FIRST))
        {
            hit += 1;
        }
        const bool found = hit < F->raw.hit_count;
        const uint32_t next = found ? F->raw.hits[hit] : F->raw.count;
        const uint32_t run = next - pos;
        if (found && F->raw.kinds[next] == TAPE_FRONT_MACRO)
        {
            const uint32_t nid = F->raw.data[next];
            if (nid < F->macro_of_capacity)
            {
                _mm_prefetch((const char*)(F->macros + F->macro_of[nid]), _MM_HINT_T0);
            }
            if (hit + 1u < F->raw.hit_count)
            {
                const uint32_t nid2 = F->raw.data[F->raw.hits[hit + 1u]];
                if (nid2 < F->macro_of_capacity)
                {
                    _mm_prefetch((const char*)(F->macro_of + nid2), _MM_HINT_T0);
                }
            }
        }
        if (run != 0 && front_tape_room(F, count, run))
        {
            front_tokens_copy(tape->kinds + count, tape->data + count, F->raw.kinds + pos, F->raw.data + pos, run);
#if BUSTER_TAPE_DWARF
            if (!F->in_raw_func)
            {
                front_source_run(F, pos, run);
            }
#endif
#if BUSTER_TAPE_REPORT
            if (!F->in_raw_func)
            {
                front_report_run(F, pos, run);
            }
#endif
            count += run;
            tape->count = count;
        }
        pos = next;
        F->raw_pos = pos;
        if (found && !F->bailed)
        {
            hit += 1;
            F->raw_hit = hit;
#if BUSTER_TAPE_DWARF
            // Whatever the expansion puts on the tape, however it is made, is where the name it expands was written.
            const uint32_t hit_line = F->in_raw_func ? 0u : F->raw_lines[pos];
#endif
            uint32_t after = pos;
            if (front_expand_fast(F, pos, &count, &after))
            {
                pos = after;
            }
            else
            {
                front_expand_hit(F);
                pos = F->raw_pos;
                hit = F->raw_hit;
                count = tape->count;
            }
#if BUSTER_TAPE_DWARF
            if (!F->in_raw_func)
            {
                front_source_fill(F, hit_line);
            }
#endif
        }
    }
#if BUSTER_TAPE_DWARF
    if (!F->in_raw_func)
    {
        front_source_files(F, F->source_segment_file);
        F->raw_lined = 0;
    }
#endif
#if BUSTER_TAPE_REPORT
    if (!F->in_raw_func)
    {
        F->raw_placed = 0;
    }
#endif
    F->raw.count = 0;
    F->raw.record_count = 0;
    F->raw.hit_count = 0;
    F->raw_pos = 0;
    F->raw_dry = false;
    (void)front_clock(clock);
}

// ---------------------------------------------------------------------------------------------------------------------
// The entry points.

// The window's new tokens after its first `kept` (tape->count), to the refill's target or the unit's end, and the
// padding after them: tape_refill's, and each window of a front on a thread of its own (c_tape_pipe.c), whose windows
// keep nothing.
static __attribute__((noinline)) void front_window_fill(TapeFront* F, uint32_t kept)
{
    Tape* const tape = F->tape;
    F->fill_tokens = tape->tokens;
    F->fill_kept = kept;
#if BUSTER_TAPE_DWARF
    F->tape_lined = kept;
    F->tape_filed = kept;
#endif
#if BUSTER_TAPE_REPORT
    F->tape_placed = kept;
#endif
    const uint64_t target = (uint64_t)kept + F->window_target;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    while ((tape->count < target || F->hrec_active) && !F->unit_done && !F->bailed)
    {
        if (front_segment(F, false) && !F->raw_direct_done)
        {
            front_resolve(F);
        }
        if (__builtin_expect(F->hrec_active && tape->count - F->lane_cache->hrec->start_tok > BUSTER_TAPE_HREC_TOKS_MAX, 0))
        {
            front_hrec_taint(F, "tok_cap");
        }
    }
#else
    while (tape->count < target && !F->unit_done && !F->bailed)
    {
        if (front_segment(F, false) && !F->raw_direct_done)
        {
            front_resolve(F);
        }
    }
#endif
    if ((F->unit_done || F->bailed) && (tape->count == 0 || tape->kinds[tape->count - 1u] != TAPE_EOF) && (tape->count < tape->capacity || front_tape_reserve(F, 1)))
    {
        tape->kinds[tape->count] = TAPE_EOF;
        tape->data[tape->count] = 0;
        tape->count += 1;
    }
#if BUSTER_TAPE_DWARF
    front_source_fill(F, F->source_last_line);
    front_source_files(F, F->source_last_file);
#endif
#if BUSTER_TAPE_REPORT
    // (The names where they are now: a table that grew stands elsewhere.)
    front_report_fill(F);
    tape->report_names = F->names;
#endif
    memset(tape->kinds + tape->count, TAPE_END, BUSTER_TAPE_WINDOW_PAD);
    tape->tokens += tape->count - kept;
    tape->sys_base = tape->tokens >= tape->count ? tape->tokens - tape->count : 0;
    // Preserve verified `= { 0xHH, ...` initializer context across window boundaries (including piped mode, #3743).
    if (tape->count != 0)
    {
        const uint8_t lk = tape->kinds[tape->count - 1u];
        const bool may_hex_ctx = F->in_raw_hex_init || lk == TAPE_RAW_BYTES ||
                                 (tape->count >= 2u && ((lk == TAPE_LBRACE && tape->kinds[tape->count - 2u] == TAPE_ASSIGN) ||
                                                        (lk == TAPE_COMMA && BUSTER_TAPE_KIND_INT(tape->kinds[tape->count - 2u])) ||
                                                        (BUSTER_TAPE_KIND_INT(tape->kinds[tape->count - 1u]) && tape->kinds[tape->count - 2u] == TAPE_COMMA)));
        if (__builtin_expect(may_hex_ctx, 0))
        {
            bool need_comma = false;
            F->in_raw_hex_init = front_raw_hex_context(F, tape, &need_comma);
            F->in_raw_hex_need_comma = need_comma;
        }
        else
        {
            F->in_raw_hex_init = false;
            F->in_raw_hex_need_comma = false;
        }
    }
}

static uint32_t tape_refill(Tape* tape, uint32_t keep)
{
    TapeFront* const F = tape_front_of(tape);
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    if (__builtin_expect(F->hrec_active, 0))
    {
        F->lane_cache->hrec->tainted = true;
    }
#endif
    const uint32_t from = keep < tape->count ? keep : tape->count;
    const uint32_t kept = tape->count - from;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    if (F->lane_cache != NULL && from != 0)
    {
        front_update_depth_scan(F, from);
        F->depth_scanned_tok = F->depth_scanned_tok > from ? F->depth_scanned_tok - from : 0u;
    }
#endif
    if (from != 0)
    {
        const uint8_t lk = tape->kinds[from - 1u];
        const bool may_hex_ctx = F->in_raw_hex_init || lk == TAPE_RAW_BYTES ||
                                 (from >= 2u && ((lk == TAPE_LBRACE && tape->kinds[from - 2u] == TAPE_ASSIGN) ||
                                                 (lk == TAPE_COMMA && BUSTER_TAPE_KIND_INT(tape->kinds[from - 2u])) ||
                                                 (BUSTER_TAPE_KIND_INT(tape->kinds[from - 1u]) && tape->kinds[from - 2u] == TAPE_COMMA)));
        if (__builtin_expect(may_hex_ctx, 0))
        {
            Tape prefix = *tape;
            prefix.count = from;
            bool need_comma = false;
            F->in_raw_hex_init = front_raw_hex_context(F, &prefix, &need_comma);
            F->in_raw_hex_need_comma = need_comma;
        }
        else
        {
            F->in_raw_hex_init = false;
            F->in_raw_hex_need_comma = false;
        }
    }
    if (from != 0 && kept != 0)
    {
        memmove(tape->kinds, tape->kinds + from, kept);
        memmove(tape->data, tape->data + from, (uint64_t)kept * 4u);
#if BUSTER_TAPE_DWARF
        memmove(tape->lines, tape->lines + from, (uint64_t)kept * 4u);
        memmove(tape->line_files, tape->line_files + from, (uint64_t)kept * 2u);
#endif
#if BUSTER_TAPE_REPORT
        memmove(tape->places, tape->places + from, (uint64_t)kept * 4u);
        memmove(tape->origins, tape->origins + from, (uint64_t)kept * 4u);
#endif
    }
    tape->count = kept;
    front_window_fill(F, kept);
    return tape->count;
}

// Rewind F's macro table to rf->macro_log_pos, lex+expand the raw system-header function slice into caller buffers,
// and restore F's current macro and window state cleanly (#3743). Uses O(1) per-identifier macro_log_head chains +
// transitive BFS over only the identifiers referenced by rf (falling back to full rewind only if a macro pastes ##).
static __attribute__((noinline, cold)) bool tape_front_lex_raw_func(Tape* tape, uint32_t rf_idx, uint8_t* out_kinds, uint32_t* out_data, uint32_t max_tokens, uint32_t* out_count)
{
    bool ok = false;
    *out_count = 0;
    TapeFront* const F = tape_front_of(tape);
    if (F != NULL && !F->bailed && rf_idx < tape->raw_funcs_count && F->file_depth < BUSTER_FRONT_FILE_DEPTH && F->raw.count == 0)
    {
        const TapeRawFunc rf = tape->raw_funcs[rf_idx];
        const uint32_t len = rf.end - rf.start;
        if (len <= 4096u && rf.macro_log_pos <= F->macro_log_count &&
            (F->raw_func_text_offset != 0 || (F->raw_func_text_offset = front_text_alloc(F, 4096u)) != 0))
        {
            const uint32_t cur_log = F->macro_log_count;
            const uint32_t target_log = rf.macro_log_pos;
            uint8_t* const dst = F->text + F->raw_func_text_offset;
            memcpy(dst, F->text + rf.start, len);
            memset(dst + len, 0, BUSTER_FRONT_TEXT_PAD);
            // Collect only identifiers in dst[0..len) and their transitive macro bodies whose macro state changed after target_log.
            typedef struct RawMacroPatch RawMacroPatch;
            struct RawMacroPatch
            {
                uint32_t id;
                uint32_t cur_m;
                uint32_t then_m;
                uint8_t saved_kind;
            };
            RawMacroPatch patches[256];
            uint32_t patch_count = 0;
            uint32_t queue[256];
            uint32_t q_head = 0;
            uint32_t q_tail = 0;
            bool need_full_rewind = false;
            const uint8_t* sp = dst;
            const uint8_t* const se = dst + len;
            while (sp < se && !need_full_rewind)
            {
                if (front_raw_is_ident_start(*sp))
                {
                    const uint8_t* const id_s = sp;
                    sp += 1;
                    while (sp < se && front_raw_is_ident_cont(*sp))
                    {
                        sp += 1;
                    }
                    const uint32_t id_l = (uint32_t)(sp - id_s);
                    if (id_l <= BUSTER_TAPE_IDENT_LENGTH_MAX)
                    {
                        const uint32_t id = tape_ident_find(&tape->idents, id_s, id_l);
                        if (id != 0 && id < F->macro_log_head_capacity && F->macro_log_head[id] != 0)
                        {
                            bool seen = false;
                            for (uint32_t k = 0; k < q_tail && !seen; k += 1)
                            {
                                seen = queue[k] == id;
                            }
                            if (!seen)
                            {
                                if (q_tail < 256u)
                                {
                                    queue[q_tail] = id;
                                    q_tail += 1;
                                }
                                else
                                {
                                    need_full_rewind = true;
                                }
                            }
                        }
                    }
                }
                else
                {
                    sp += 1;
                }
            }
            const bool saved_in_raw = F->in_raw_func;
            F->in_raw_func = true;
            while (q_head < q_tail && !need_full_rewind && !F->bailed)
            {
                const uint32_t id = queue[q_head];
                q_head += 1;
                const uint32_t cur_m = front_macro_of(F, id);
                uint32_t then_m = cur_m;
                uint8_t saved_kind = 0;
                uint32_t p = id < F->macro_log_head_capacity ? F->macro_log_head[id] : 0u;
                const bool changed = p > target_log;
                while (p > target_log)
                {
                    const FrontMacroLog e = F->macro_log[p - 1u];
                    then_m = e.old_m;
                    saved_kind = F->macros[e.new_m != 0 ? e.new_m : e.old_m].saved_kind;
                    p = e.prev;
                }
                if (changed)
                {
                    if (patch_count < 256u)
                    {
                        patches[patch_count] = (RawMacroPatch){ .id = id, .cur_m = cur_m, .then_m = then_m, .saved_kind = saved_kind };
                        patch_count += 1;
                    }
                    else
                    {
                        need_full_rewind = true;
                    }
                }
                if (!need_full_rewind && then_m != 0)
                {
                    if ((F->macros[then_m].flags & BUSTER_FRONT_MACRO_LAZY) != 0)
                    {
                        front_macro_read(F, then_m);
                    }
                    if (!F->bailed)
                    {
                        const FrontMacro* const macro = F->macros + then_m;
                        if ((macro->flags & BUSTER_FRONT_MACRO_PASTES) != 0)
                        {
                            need_full_rewind = true;
                        }
                        else if ((macro->flags & BUSTER_FRONT_MACRO_BUILTIN) == 0)
                        {
                            for (uint32_t k = 0; k < macro->body_count && !need_full_rewind; k += 1)
                            {
                                const uint8_t bk = F->body_kinds[macro->body + k];
                                if (front_kind_is_name(bk))
                                {
                                    const uint32_t bid = F->body_data[macro->body + k];
                                    if (bid != 0 && bid < F->macro_log_head_capacity && F->macro_log_head[bid] != 0)
                                    {
                                        bool seen = false;
                                        for (uint32_t j = 0; j < q_tail && !seen; j += 1)
                                        {
                                            seen = queue[j] == bid;
                                        }
                                        if (!seen)
                                        {
                                            if (q_tail < 256u)
                                            {
                                                queue[q_tail] = bid;
                                                q_tail += 1;
                                            }
                                            else
                                            {
                                                need_full_rewind = true;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (need_full_rewind)
            {
                for (uint32_t i = cur_log; i > target_log; i -= 1)
                {
                    const FrontMacroLog e = F->macro_log[i - 1u];
                    const uint8_t saved_kind = F->macros[e.new_m != 0 ? e.new_m : e.old_m].saved_kind;
                    TapeIdentMeta* const meta = front_meta(F, e.id);
                    F->macro_of[e.id] = e.old_m;
                    if (e.old_m == 0)
                    {
                        meta->flags &= (uint8_t)~BUSTER_FRONT_SLOT_MACRO;
                        tape_ident_set_token(&tape->idents, e.id, saved_kind, e.id);
                    }
                    else
                    {
                        meta->flags |= BUSTER_FRONT_SLOT_MACRO;
                        tape_ident_set_token(&tape->idents, e.id, TAPE_FRONT_MACRO, e.id);
                    }
                }
            }
            else
            {
                for (uint32_t i = 0; i < patch_count; i += 1)
                {
                    const RawMacroPatch* const rp = patches + i;
                    TapeIdentMeta* const meta = front_meta(F, rp->id);
                    F->macro_of[rp->id] = rp->then_m;
                    if (rp->then_m == 0)
                    {
                        meta->flags &= (uint8_t)~BUSTER_FRONT_SLOT_MACRO;
                        tape_ident_set_token(&tape->idents, rp->id, rp->saved_kind, rp->id);
                    }
                    else
                    {
                        meta->flags |= BUSTER_FRONT_SLOT_MACRO;
                        tape_ident_set_token(&tape->idents, rp->id, TAPE_FRONT_MACRO, rp->id);
                    }
                }
            }
            F->epoch += 1;
            // Save live tape window and front state.
            uint8_t* const saved_kinds = tape->kinds;
            uint32_t* const saved_data = tape->data;
            const uint32_t saved_count = tape->count;
            const uint32_t saved_capacity = tape->capacity;
            const uint32_t saved_file_depth = F->file_depth;
            const uint8_t saved_pending = F->pending;
            const bool saved_unit_done = F->unit_done;
            const bool saved_raw_dry = F->raw_dry;
            tape->kinds = out_kinds;
            tape->data = out_data;
            tape->count = 0;
            tape->capacity = max_tokens;
            F->pending = FRONT_STOP_BUDGET;
            F->unit_done = false;
            F->raw_dry = false;
            FrontFile* const tf = F->files + F->file_depth;
            *tf = (FrontFile){
                .cursor = { .cur = dst, .end = dst + len, .start = dst, .fresh_at = dst, .fresh = true },
                .info = rf.file_info,
                .conditional_base = F->conditional_count,
                .guard_state = BUSTER_FRONT_GUARD_NONE,
                .system = 1,
                .line_anchor = dst,
                .line_number = 1,
            };
            F->file_depth += 1;
            if (!F->bailed && front_sink_reserve(F, &F->raw, 4096u))
            {
                const FrontStop stop = front_lex_text(F, &tf->cursor, 4096u);
                if (stop == FRONT_STOP_END && !F->bailed)
                {
                    front_resolve(F);
                    if (!F->bailed)
                    {
                        *out_count = tape->count;
                        ok = true;
                    }
                }
            }
            F->raw.count = 0;
            F->raw.record_count = 0;
            F->raw.hit_count = 0;
            F->raw_pos = 0;
            F->file_depth = saved_file_depth;
            F->pending = saved_pending;
            F->unit_done = saved_unit_done;
            F->raw_dry = saved_raw_dry;
            F->in_raw_func = saved_in_raw;
            tape->kinds = saved_kinds;
            tape->data = saved_data;
            tape->count = saved_count;
            tape->capacity = saved_capacity;
            if (need_full_rewind)
            {
                for (uint32_t i = target_log; i < cur_log; i += 1)
                {
                    const FrontMacroLog e = F->macro_log[i];
                    const uint8_t saved_kind = F->macros[e.new_m != 0 ? e.new_m : e.old_m].saved_kind;
                    TapeIdentMeta* const meta = front_meta(F, e.id);
                    F->macro_of[e.id] = e.new_m;
                    if (e.new_m == 0)
                    {
                        meta->flags &= (uint8_t)~BUSTER_FRONT_SLOT_MACRO;
                        tape_ident_set_token(&tape->idents, e.id, saved_kind, e.id);
                    }
                    else
                    {
                        const FrontMacro* const macro = F->macros + e.new_m;
                        meta->flags |= BUSTER_FRONT_SLOT_MACRO;
                        if ((macro->flags & BUSTER_FRONT_MACRO_SIMPLE) != 0)
                        {
                            tape_ident_set_token(&tape->idents, e.id, F->body_kinds[macro->body], F->body_data[macro->body]);
                        }
                        else
                        {
                            tape_ident_set_token(&tape->idents, e.id, TAPE_FRONT_MACRO, e.id);
                        }
                    }
                }
            }
            else
            {
                for (uint32_t i = 0; i < patch_count; i += 1)
                {
                    const RawMacroPatch* const rp = patches + i;
                    TapeIdentMeta* const meta = front_meta(F, rp->id);
                    F->macro_of[rp->id] = rp->cur_m;
                    if (rp->cur_m == 0)
                    {
                        meta->flags &= (uint8_t)~BUSTER_FRONT_SLOT_MACRO;
                        tape_ident_set_token(&tape->idents, rp->id, rp->saved_kind, rp->id);
                    }
                    else
                    {
                        const FrontMacro* const macro = F->macros + rp->cur_m;
                        meta->flags |= BUSTER_FRONT_SLOT_MACRO;
                        if ((macro->flags & BUSTER_FRONT_MACRO_SIMPLE) != 0)
                        {
                            tape_ident_set_token(&tape->idents, rp->id, F->body_kinds[macro->body], F->body_data[macro->body]);
                        }
                        else
                        {
                            tape_ident_set_token(&tape->idents, rp->id, TAPE_FRONT_MACRO, rp->id);
                        }
                    }
                }
            }
            F->epoch += 1;
        }
    }
    return ok;
}

// The command line's -D and -U, in order, as the lines of a text (#4690): `#define NAME VALUE` (1 without one) and
// `#undef NAME`. A value that one line can't hold as clang's leaves the unit: a line's end in it, where clang keeps
// what is before it and warns, and a backslash at its end, which would join the next definition to it. The text's
// length; `text` has `bytes`, enough for every line.
static uint64_t front_command_line_text(TapeFront* F, const CTapeRequest* request, char* text, uint64_t bytes)
{
    uint64_t n = 0;
    for (uint32_t i = 0; i < request->macro_count && !F->bailed; i += 1u)
    {
        const char* const macro = request->macros[i];
        const size_t length = macro != NULL ? strlen(macro) : 0;
        if (length != 0 && (strpbrk(macro, "\n\r") != NULL || macro[length - 1u] == '\\'))
        {
            front_bail(F, "a -D or -U with a line's end or a final backslash");
        }
        else if (length != 0 && macro[0] == 'D')
        {
            const char* const equal = strchr(macro + 1, '=');
            const size_t name_length = equal != NULL ? (size_t)(equal - (macro + 1)) : length - 1u;
            n += (uint64_t)snprintf(text + n, bytes - n, "#define %.*s %s\n", (int)name_length, macro + 1, equal != NULL ? equal + 1 : "1");
        }
        else if (length != 0 && macro[0] == 'U')
        {
            n += (uint64_t)snprintf(text + n, bytes - n, "#undef %s\n", macro + 1);
        }
    }
    return n;
}

// A text the front makes itself (the predefines given as text, the command line's macros), entered as a file.
static bool front_synthetic(TapeFront* F, const char* name, const char* bytes, uint64_t length, bool system)
{
    bool ok = false;
    const uint32_t info = front_info_add(F, (const uint8_t*)name, (uint32_t)strlen(name), UINT32_MAX, 0, system);
#if BUSTER_TAPE_CACHE
    uint32_t offset = 0;
    if (info != UINT32_MAX && length < (UINT64_C(1) << 30))
    {
        if (F->lane_cache != NULL && length <= (UINT64_C(1) << 20))
        {
            offset = tape_cache_text_pool_add(F->lane_cache, (const uint8_t*)bytes, (uint32_t)length);
        }
        if (offset == 0)
        {
            offset = front_text_alloc(F, length);
            if (offset != 0 && length != 0)
            {
                memcpy(F->text + offset, bytes, length);
            }
        }
    }
#else
    const uint32_t offset = info != UINT32_MAX && length < (UINT64_C(1) << 30) ? front_text_alloc(F, length) : 0;
    if (offset != 0 && length != 0)
    {
        memcpy(F->text + offset, bytes, length);
    }
#endif
    if (offset != 0)
    {
        F->infos[info].text = offset;
        F->infos[info].text_length = (uint32_t)length;
        F->infos[info].loaded = 1;
        front_file_enter(F, info, true);
        ok = !F->bailed;
    }
    return ok;
}

// A file named by the command line (the predefines' file, a forced include, the main file when it can't be mapped).
static bool front_named_file(TapeFront* F, const char* path, bool system, bool synthetic)
{
    bool ok = false;
    const uint32_t length = (uint32_t)strlen(path);
    uint32_t info = front_info_find(F, (const uint8_t*)path, length);
    if (info == UINT32_MAX)
    {
        info = front_info_add(F, (const uint8_t*)path, length, UINT32_MAX, 0, system);
    }
    if (info != UINT32_MAX)
    {
        ok = F->infos[info].loaded != 0;
        if (!ok)
        {
            const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
            ok = fd >= 0 && front_file_load(F, fd, info, NULL);
        }
        if (ok)
        {
            front_file_enter(F, info, synthetic);
            ok = !F->bailed;
        }
    }
    return ok;
}

// Tests' knobs: the new tokens a refill aims for and the raw tokens a segment stops at; and whether a pragma the
// front doesn't know is passed over (so that a stream's other tokens can be compared).
static void tape_front_window(Tape* tape, uint32_t window_tokens, uint32_t segment_tokens, bool any_pragma)
{
    TapeFront* const F = tape_front_of(tape);
    F->window_target = window_tokens != 0 ? window_tokens : 1;
    F->segment_target = segment_tokens != 0 ? segment_tokens : 1;
    F->any_pragma = any_pragma;
    F->window_overridden = true;
}

// Index pure `#define NAME ...` predefines in-place (zero 18 KB memcpy) into a compact 8 KB lazy table so small
// units (musl, Lua) never lex, parse, or intern ~400 unused built-in macros on startup (#3743).
static bool front_predefines_lazy(TapeFront* F, const char* predef_text, uint32_t predef_length, uint32_t flt_eval_method)
{
    bool ok = predef_length < (UINT32_C(1) << 23);
    F->predef_src = (const uint8_t*)predef_text;
    F->predef_src_len = predef_length;
    F->predef_flt_eval = flt_eval_method;
    F->predef_info = UINT32_MAX;
    F->predef_slots = NULL;
    memset(F->predef_bloom, 0, sizeof(F->predef_bloom));
    front_predef_bloom_set(F, (const uint8_t*)"__FLT_EVAL_METHOD__", 19u);
    if (ok && predef_length != 0 && predef_text != NULL)
    {
        const uint8_t* const src = (const uint8_t*)predef_text;
        const uint8_t* const end = src + predef_length;
        FrontPredefSlot* const slots = (FrontPredefSlot*)front_heap_zero(F, (uint64_t)BUSTER_FRONT_PREDEF_SLOTS * sizeof(FrontPredefSlot), 64);
        ok = slots != NULL;
        F->predef_slots = slots;
        bool predef_cache_hit = false;
#if BUSTER_TAPE_CACHE
        if (ok && F->lane_cache != NULL && F->lane_cache->predef.valid && !F->lane_cache->predef.from_path &&
            F->lane_cache->predef.text_len == predef_length && F->lane_cache->predef.flt_eval_method == flt_eval_method)
        {
            const TapeCachePredef* const cp = &F->lane_cache->predef;
            for (uint32_t i = 0; i < BUSTER_FRONT_PREDEF_SLOTS; i += 1u)
            {
                slots[i].hash = cp->slots_hash[i];
                slots[i].info = cp->slots_info[i];
            }
            memcpy(F->predef_bloom, cp->bloom, sizeof(F->predef_bloom));
            F->predef_active = 1;
            for (uint32_t i = 0; ok && i < cp->eager_count; i += 1u)
            {
                const uint32_t id = tape_intern_id(&F->tape->idents, src + cp->eager_off[i], cp->eager_len[i]);
                ok = id != 0;
                if (ok)
                {
                    if (front_macro_of(F, id) != 0)
                    {
                        front_undefine(F, id);
                    }
                    front_predef_bind_entry(F, id, cp->eager_off[i], cp->eager_len[i]);
                }
            }
            for (uint32_t i = 0; ok && i < cp->push_count; i += 1u)
            {
                const uint32_t id = tape_intern_id(&F->tape->idents, src + cp->push_off[i], cp->push_len[i]);
                ok = id != 0;
                if (ok)
                {
                    front_predef_activate(F, id, src + cp->push_off[i], cp->push_len[i]);
                    front_macro_push(F, id);
                }
            }
            predef_cache_hit = true;
        }
#endif
        if (!predef_cache_hit)
        {
        const __m512i v_bs = _mm512_set1_epi8('\\');
        const __m512i v_sl = _mm512_set1_epi8('/');
        const __m512i v_nl = _mm512_set1_epi8('\n');
        const __m512i v_sp = _mm512_set1_epi8(' ');
        const __m512i v_tb = _mm512_set1_epi8('\t');
        const __m512i v_lp = _mm512_set1_epi8('(');
        const uint8_t* p = src;
        uint32_t entries = 0;
        uint32_t eager_off[16];
        uint8_t eager_len[16];
        uint32_t eager_id[16];
        uint32_t eager_count = 0;
        uint32_t push_off[8];
        uint8_t push_len[8];
        uint32_t push_count = 0;
        while (ok && p < end)
        {
            while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
            {
                p += 1;
            }
            if (p < end)
            {
                uint64_t hdr = 0;
                if (p + 8u <= end)
                {
                    memcpy(&hdr, p, 8);
                }
                if (hdr == UINT64_C(0x20656e6966656423)) // "#define "
                {
                    p += 8u;
                    while (p < end && (*p == ' ' || *p == '\t'))
                    {
                        p += 1;
                    }
                    const uint8_t* const name = p;
                    ok = p < end && ((uint8_t)((*p | 0x20u) - 'a') < 26u || *p == '_');
                    // Single-pass AVX-512 line scan: checks for `\`/`/`, finds name end and `\n` in one load (#3743).
                    uint32_t name_len = 0;
                    const uint8_t* nl = NULL;
                    if (ok)
                    {
                        const uint32_t avail = (uint32_t)(end - name);
                        const __mmask64 vm = avail >= 64u ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), avail);
                        const __m512i chunk = avail >= 64u ? _mm512_loadu_si512(name) : _mm512_maskz_loadu_epi8(vm, name);
                        const uint64_t nl_m = _mm512_cmpeq_epi8_mask(chunk, v_nl) & (uint64_t)vm;
                        const uint64_t delim = (_mm512_cmpeq_epi8_mask(chunk, v_sp) | _mm512_cmpeq_epi8_mask(chunk, v_tb) |
                                                _mm512_cmpeq_epi8_mask(chunk, v_lp) | nl_m) & (uint64_t)vm;
                        const uint64_t bad_m = (_mm512_cmpeq_epi8_mask(chunk, v_bs) | _mm512_cmpeq_epi8_mask(chunk, v_sl)) & (uint64_t)vm;
                        if (nl_m != 0 && delim != 0)
                        {
                            const uint32_t nl_pos = (uint32_t)_tzcnt_u64(nl_m);
                            const uint64_t line_m = _bzhi_u64(~UINT64_C(0), nl_pos);
                            if ((bad_m & line_m) == 0)
                            {
                                name_len = (uint32_t)_tzcnt_u64(delim);
                                nl = name + nl_pos;
                                // Verify name bytes are all identifier characters (covers rare non-ident char before delim).
                                const __mmask64 let = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(_mm512_or_si512(chunk, _mm512_set1_epi8(0x20)), _mm512_set1_epi8('a')), _mm512_set1_epi8(26));
                                const __mmask64 dig = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(chunk, _mm512_set1_epi8('0')), _mm512_set1_epi8(10));
                                const __mmask64 und = _mm512_cmpeq_epi8_mask(chunk, _mm512_set1_epi8('_'));
                                const uint64_t non_id = ~(uint64_t)(let | dig | und);
                                const uint32_t id_end = (uint32_t)_tzcnt_u64(non_id);
                                ok = id_end == name_len;
                            }
                            else
                            {
                                ok = false;
                            }
                        }
                        else
                        {
                            // Line longer than 64 bytes: scan to `\n` checking for `\`/`/`.
                            const uint8_t* s = name;
                            while (ok && s < end && nl == NULL)
                            {
                                const uint32_t rem = (uint32_t)(end - s);
                                const __mmask64 m = rem >= 64u ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), rem);
                                const __m512i c = rem >= 64u ? _mm512_loadu_si512(s) : _mm512_maskz_loadu_epi8(m, s);
                                const uint64_t nlm = _mm512_cmpeq_epi8_mask(c, v_nl) & (uint64_t)m;
                                const uint64_t bm = (_mm512_cmpeq_epi8_mask(c, v_bs) | _mm512_cmpeq_epi8_mask(c, v_sl)) & (uint64_t)m;
                                if (nlm != 0)
                                {
                                    const uint32_t pos = (uint32_t)_tzcnt_u64(nlm);
                                    ok = (bm & _bzhi_u64(~UINT64_C(0), pos)) == 0;
                                    nl = s + pos;
                                }
                                else
                                {
                                    ok = bm == 0;
                                    s += 64u;
                                }
                            }
                            if (ok && nl != NULL)
                            {
                                const uint8_t* ne = name;
                                while (ne < nl && (((uint8_t)((*ne | 0x20u) - 'a') < 26u) || (*ne >= '0' && *ne <= '9') || *ne == '_'))
                                {
                                    ne += 1;
                                }
                                name_len = (uint32_t)(ne - name);
                            }
                        }
                    }
                    ok = ok && name_len > 0 && name_len <= 255u && nl != NULL && nl > name && entries < 768u;
                    if (ok)
                    {
                        const uint32_t rel_off = (uint32_t)(name - src);
                        // All startup builtins starting with "__[A-Z]" end with "__" and have length in {8,10,11,13,17}
                        // (e.g. __FILE__, __LINE__, __VA_ARGS__, __INCLUDE_LEVEL__). Skip tape_ident_find for all other
                        // ~400 "__[A-Z]..." compiler predefines that cannot collide with startup keywords/builtins (#3743).
                        static const uint32_t built_lens = (1u << 8) | (1u << 10) | (1u << 11) | (1u << 13) | (1u << 17);
                        const bool check_existing = name_len < 4u || name[0] != '_' || name[1] != '_' || (uint32_t)(name[2] - 'A') >= 26u ||
                                                    (name_len <= 17u && ((built_lens >> name_len) & 1u) != 0 && name[name_len - 1u] == '_' && name[name_len - 2u] == '_');
                        const uint32_t existing = check_existing ? tape_ident_find(&F->tape->idents, name, name_len) : 0u;
                        if (existing != 0 || name[0] != '_' || name_len < 2u)
                        {
                            // Defer eager binds until the whole predefines buffer validates atomically (#3743).
                            ok = eager_count < 16u;
                            if (ok)
                            {
                                eager_off[eager_count] = rel_off;
                                eager_len[eager_count] = (uint8_t)name_len;
                                eager_id[eager_count] = existing;
                                eager_count += 1u;
                            }
                        }
                        else if (name_len == 19u && name[2] == 'F' && memcmp(name, "__FLT_EVAL_METHOD__", 19u) == 0)
                        {
                            // Overridden by flt_eval_method below.
                        }
                        else
                        {
                            const uint32_t h = front_predef_hash(name, name_len);
                            uint32_t at = h & BUSTER_FRONT_PREDEF_MASK;
                            bool placing = true;
                            while (placing)
                            {
                                const uint32_t sh = slots[at].hash;
                                if (sh == 0)
                                {
                                    slots[at].hash = h;
                                    slots[at].info = rel_off | (name_len << 24);
                                    front_predef_bloom_set(F, name, name_len);
                                    entries += 1;
                                    placing = false;
                                }
                                else if (sh == h && (slots[at].info >> 24) == name_len && memcmp(src + (slots[at].info & 0xffffffu), name, name_len) == 0)
                                {
                                    // If a pushed macro is redefined later in predefines, fall back cleanly so push order is exact.
                                    for (uint32_t pi = 0; pi < push_count; pi += 1u)
                                    {
                                        if (push_len[pi] == name_len && memcmp(src + push_off[pi], name, name_len) == 0)
                                        {
                                            ok = false;
                                        }
                                    }
                                    slots[at].info = rel_off | (name_len << 24);
                                    placing = false;
                                }
                                else
                                {
                                    at = (at + 1u) & BUSTER_FRONT_PREDEF_MASK;
                                }
                            }
                        }
                        p = nl + 1;
                    }
                }
                else if (hdr == UINT64_C(0x20616d6761727023) && p + 22u <= end && memcmp(p + 8u, "push_macro(\"", 12u) == 0)
                {
                    const uint8_t* const pn = p + 20u;
                    const uint8_t* const pq = (const uint8_t*)memchr(pn, '"', (size_t)(end - pn));
                    const uint8_t* const nl = pq != NULL ? (const uint8_t*)memchr(pq, '\n', (size_t)(end - pq)) : NULL;
                    ok = pq != NULL && nl != NULL && pq > pn && (uint32_t)(pq - pn) <= 255u && pq + 1 < nl && pq[1] == ')' && push_count < 8u;
                    if (ok)
                    {
                        push_off[push_count] = (uint32_t)(pn - src);
                        push_len[push_count] = (uint8_t)(pq - pn);
                        push_count += 1u;
                        p = nl + 1;
                    }
                }
                else
                {
                    ok = false;
                }
            }
        }
        if (ok)
        {
#if BUSTER_TAPE_CACHE
            if (F->lane_cache != NULL && !F->lane_cache->predef.valid)
            {
                TapeCachePredef* const cp = &F->lane_cache->predef;
                cp->text_len = predef_length;
                cp->flt_eval_method = flt_eval_method;
                cp->from_path = false;
                cp->eager_count = eager_count;
                for (uint32_t i = 0; i < eager_count; i += 1u)
                {
                    cp->eager_off[i] = eager_off[i];
                    cp->eager_len[i] = eager_len[i];
                }
                cp->push_count = push_count;
                for (uint32_t i = 0; i < push_count; i += 1u)
                {
                    cp->push_off[i] = push_off[i];
                    cp->push_len[i] = push_len[i];
                }
                memcpy(cp->bloom, F->predef_bloom, sizeof(cp->bloom));
                for (uint32_t i = 0; i < BUSTER_FRONT_PREDEF_SLOTS; i += 1u)
                {
                    cp->slots_hash[i] = slots[i].hash;
                    cp->slots_info[i] = slots[i].info;
                }
                cp->valid = true;
            }
#endif
            F->predef_active = 1;
            for (uint32_t i = 0; ok && i < eager_count; i += 1u)
            {
                const uint32_t id = eager_id[i] != 0 ? eager_id[i] : tape_intern_id(&F->tape->idents, src + eager_off[i], eager_len[i]);
                ok = id != 0;
                if (ok)
                {
                    if (front_macro_of(F, id) != 0)
                    {
                        front_undefine(F, id);
                    }
                    front_predef_bind_entry(F, id, eager_off[i], eager_len[i]);
                }
            }
            for (uint32_t i = 0; ok && i < push_count; i += 1u)
            {
                const uint32_t id = tape_intern_id(&F->tape->idents, src + push_off[i], push_len[i]);
                ok = id != 0;
                if (ok)
                {
                    front_predef_activate(F, id, src + push_off[i], push_len[i]);
                    front_macro_push(F, id);
                }
            }
        }
        }
    }
    if (ok)
    {
        F->predef_active = 1;
    }
    else
    {
        F->predef_active = 0;
        F->predef_slots = NULL;
    }
    return ok;
}

// The front's first table sizes (tape_front_open): a large unit's, which sqlite3.c's size fills once, and a small
// unit's, which an empty unit's few writes fill (front_small_unit). Tables of both grow as any. A small unit's window
// and segment are short, so that the tables they size (the tape, the raw sink and the lexer's word lists, which no
// small unit grows) take few of the pages its setup populates, and its macros leave room for some 80 past the
// predefined ones (#3820).
typedef struct FrontFirstSizes FrontFirstSizes;
struct FrontFirstSizes
{
    uint32_t window;       // new tokens a refill aims for (the tape holds two windows)
    uint32_t segment;      // raw tokens a segment stops at (the raw sink holds two segments)
    uint32_t includes;     // the include cache's slots, a power of two
    uint32_t info_paths;   // the file paths' slots, a power of two
    uint32_t line;         // a directive line's tokens
    uint32_t names;        // bytes of file names
    uint32_t macros;       // past the main file's share (the predefined ones are some 450)
    uint32_t body;         // macro bodies' tokens past the main file's share
    uint32_t expansion;    // an expansion's tokens
    uint32_t contexts;
    uint32_t frames;
    uint32_t ranges;
    uint32_t literals;     // numbers and strings past the main file's share
    uint32_t string_bytes; // past the main file's share
    uint32_t infos;
    uint32_t parameters;
    uint32_t cache;
};

static const FrontFirstSizes front_large_sizes = {
    .window = BUSTER_FRONT_WINDOW_TOKENS,
    .segment = BUSTER_FRONT_SEGMENT_TOKENS,
    .includes = 512,
    .info_paths = 1024,
    .line = 1024,
    .names = 16384,
    .macros = 512,
    .body = 4096,
    .expansion = 4096,
    .contexts = 64,
    .frames = 32,
    .ranges = 256,
    .literals = 256,
    .string_bytes = 4096,
    .infos = 256,
    .parameters = 1024,
    .cache = 8192,
};

static const FrontFirstSizes front_small_sizes = {
    .window = 512,
    .segment = 128,
    .includes = 32,
    .info_paths = 64,
    .line = 128,
    .names = 256,
    .macros = 288,
    .body = 256,
    .expansion = 64,
    .contexts = 16,
    .frames = 8,
    .ranges = 64,
    .literals = 64,
    .string_bytes = 1024,
    .infos = 16,
    .parameters = 64,
    .cache = 512,
};

// A small unit's first identifier slots: room for the 700-odd names every unit starts with (the keywords, the
// builtins, the predefined macros) and 500 more at the table's load (BUSTER_TAPE_IDENT_GROWN past them).
#define BUSTER_FRONT_SMALL_SLOTS 2048u

// A test's: every unit compiled as a small one, whatever its main file.
#if BUSTER_TAPE_VARIANT
static const bool tape_front_small_forced = false;
#else
static bool tape_front_small_forced;
#endif

// Whether a unit is small (#3820): its main file under 64 KB and naming no file to include, import or embed (no
// "incl", "impo" or "embe" in its bytes, wherever they are), and no forced include. Such a unit reads its main file
// and the predefined macros only, so its heap is of base pages and its tables start small (tape_front_open): an empty
// unit's compile wrote 71 pages of the tape path's memory, 30 of them the first bytes of the front's tables, and one
// huge page instead before. A unit that reads headers stays as it was: its heap fills a huge page's worth, which
// costs less as one huge page than as base pages. The scan is 64 bytes a step and stops at the first name; a unit's
// first lines are usually its includes.
// The bytes of a 64-byte load `skip` bytes into a text that has `left` bytes from the block's start.
static inline uint64_t front_left_mask(uint64_t left, uint64_t skip)
{
    return left >= 64u + skip ? ~UINT64_C(0) : left > skip ? _bzhi_u64(~UINT64_C(0), (uint32_t)(left - skip)) : 0u;
}

static bool front_small_unit(const CTapeRequest* request, const uint8_t* text, uint64_t size)
{
    bool small = size < BUSTER_FRONT_SMALL_UNIT && request->include_count == 0;
    for (uint64_t at = 0; small && at < size; at += 64u)
    {
        // Each load masked to the text's end: the bytes after the mapping are another page's.
        const uint64_t left = size - at;
        const __m512i b0 = _mm512_maskz_loadu_epi8(front_left_mask(left, 0), text + at);
        const __m512i b1 = _mm512_maskz_loadu_epi8(front_left_mask(left, 1), text + at + 1u);
        const __m512i b2 = _mm512_maskz_loadu_epi8(front_left_mask(left, 2), text + at + 2u);
        const __m512i b3 = _mm512_maskz_loadu_epi8(front_left_mask(left, 3), text + at + 3u);
        const uint64_t include = _mm512_cmpeq_epi8_mask(b1, _mm512_set1_epi8('n')) & _mm512_cmpeq_epi8_mask(b2, _mm512_set1_epi8('c')) & _mm512_cmpeq_epi8_mask(b3, _mm512_set1_epi8('l'));
        const uint64_t import = _mm512_cmpeq_epi8_mask(b1, _mm512_set1_epi8('m')) & _mm512_cmpeq_epi8_mask(b2, _mm512_set1_epi8('p')) & _mm512_cmpeq_epi8_mask(b3, _mm512_set1_epi8('o'));
        const uint64_t embed = _mm512_cmpeq_epi8_mask(b1, _mm512_set1_epi8('m')) & _mm512_cmpeq_epi8_mask(b2, _mm512_set1_epi8('b')) & _mm512_cmpeq_epi8_mask(b3, _mm512_set1_epi8('e'));
        const uint64_t found = (_mm512_cmpeq_epi8_mask(b0, _mm512_set1_epi8('i')) & (include | import)) | (_mm512_cmpeq_epi8_mask(b0, _mm512_set1_epi8('e')) & embed);
        small = found == 0;
    }
    return small || tape_front_small_forced;
}

static bool tape_front_open(Tape* tape, TapeArena* arena, const CTapeRequest* request)
{
    memset(tape, 0, sizeof(*tape));
#if !BUSTER_TAPE_VARIANT
    if (tape_front_listing_counted)
    {
        tape_front_listing_skips = 0;
    }
#endif
    tape->arena = arena;
    tape->names = &tape->idents;
    bool ok = request != NULL && request->input_path != NULL;
    // The main file: its size sets the tables' first sizes, and its mapping is the span's start. Standard input's text
    // (#4251) is copied there, a file of no device and inode (no file the unit includes is it).
    const bool main_text = ok && request->input_text != NULL;
    const int main_fd = ok && !main_text ? open(request->input_path, O_RDONLY | O_CLOEXEC | O_NONBLOCK) : -1;
    struct stat status;
    memset(&status, 0, sizeof(status));
    status.st_size = main_text ? (off_t)request->input_length : 0;
    ok = ok && (main_text || (main_fd >= 0 && fstat(main_fd, &status) == 0 && S_ISREG(status.st_mode))) && (uint64_t)status.st_size < (UINT64_C(1) << 29);
    const uint64_t main_size = ok ? (uint64_t)status.st_size : 0;
    arena->huge = !request->avoid_huge_pages && main_size >= BUSTER_TAPE_LARGE_UNIT;
    // The identifier table's first size: a slot for each 160 bytes of the main file. For sqlite3.c that is 65,536
    // slots, two megabytes, for 17,397 names: at twice that load an eighth of the text's lookups left their pair of
    // slots, and the compile had 2.4 M more cycles and 35 K more mispredictions of its 74 M and 820 K (the 9700X).
    // Four and eight times as many slots take no more cycles off and add huge pages to clear. (A small unit's are
    // fewer: front_small_unit.)
    uint32_t slots = 8192;
    bool small = false;
    uint8_t* span = ok ? (uint8_t*)tape_arena_span(arena, BUSTER_FRONT_SPAN_BYTES + BUSTER_FRONT_HUGE) : NULL;
    ok = ok && span != NULL;
    TapeFront* F = NULL;
    if (ok)
    {
        // Align large main files (>= 2 MB) to a huge-page boundary for file-backed large folios and populate PTEs
        // upfront via MAP_POPULATE to eliminate minor page faults during lexing (#4592).
        span = (uint8_t*)(((uintptr_t)span + BUSTER_FRONT_HUGE - 1u) & ~(uintptr_t)(BUSTER_FRONT_HUGE - 1u));
        const uint64_t main_offset = main_size >= BUSTER_FRONT_HUGE ? BUSTER_FRONT_HUGE : BUSTER_TAPE_PAGE;
        const uint64_t heap_start = (main_offset + main_size + BUSTER_FRONT_TEXT_PAD + BUSTER_FRONT_HUGE - 1u) & ~(BUSTER_FRONT_HUGE - 1u);
        if (main_size != 0 && main_text)
        {
            memcpy(span + main_offset, request->input_text, main_size);
        }
        else if (main_size != 0)
        {
            const int pop = main_size >= BUSTER_FRONT_MAPPED_BYTES ? MAP_POPULATE : 0;
            ok = mmap(span + main_offset, main_size, PROT_READ, MAP_PRIVATE | MAP_FIXED | pop, main_fd, 0) != MAP_FAILED;
        }
        small = ok && front_small_unit(request, span + main_offset, main_size);
        slots = small ? BUSTER_FRONT_SMALL_SLOTS : slots;
        while ((uint64_t)slots * 160u < main_size)
        {
            slots *= 2u;
        }
        // A small unit's heap is of base pages (the reservation's): its first huge page took 78 K cycles of an
        // empty unit's 0.32 M to clear and map, where the base pages it writes take a quarter of that (#3820).
        ok = ok && (small || tape_huge_span(span + heap_start, BUSTER_FRONT_SPAN_BYTES - heap_start, tape_arena_huge_way(arena)));
        F = (TapeFront*)(span + ((heap_start + 63u) & ~UINT64_C(63)));
        if (ok)
        {
            F->tape = tape;
            F->arena = arena;
            F->request = request;
            F->text = span;
            F->dependency_table = NULL;
            F->dependency_table_capacity = 0;
            tape->front_text = span;
#if BUSTER_TAPE_REPORT
            F->report_include_at = BUSTER_TAPE_PLACE_NONE;
#endif
            F->heap_used = ((heap_start + 63u) & ~UINT64_C(63)) + sizeof(TapeFront);
            F->heap_limit = BUSTER_FRONT_SPAN_BYTES;
            F->main_offset = (uint32_t)main_offset;
            F->small_base_pages = small;
            tape->front = F;
        }
    }
    if (main_fd >= 0)
    {
        (void)close(main_fd);
    }
    // The identifier table's first slots are the heap's block after the state, in the huge page the state's first
    // write took, or the base pages after it (tape_idents_init).
    const bool medium_compact = !small && main_size < 65536u;
    const uint32_t first_capacity = medium_compact ? 8192u : (slots < BUSTER_TAPE_IDENT_SLOTS_MAX ? slots : BUSTER_TAPE_IDENT_SLOTS_MAX);
    TapeSlot* const first_slots = ok ? (TapeSlot*)front_heap(F, (uint64_t)first_capacity * sizeof(TapeSlot), BUSTER_TAPE_PAGE) : NULL;
    ok = ok && first_slots != NULL && tape_idents_init(&tape->idents, arena, first_capacity, first_slots, !small);
    if (ok)
    {
        front_tables(F);
        // The tables' first sizes, by the main file's: a unit of sqlite3.c's size fills them once, without a move.
        // The tape's are two windows' (room for 49,152 tokens): the most it held was 46,958 in raddbg_main.c, 40,203
        // in Lua's lvm.c and 19,137 in sqlite3.c, and room for four took 240 KB more of the heap's first huge page,
        // which most of Lua's units filled to within 0.25 MB of its end before the identifier table's first slots
        // came into it (#3743). A unit that holds more grows the tape (front_tape_grow). A small unit's start small
        // and grow as any (front_small_unit): an empty unit writes the first bytes of each, and the tables an empty
        // unit writes share pages instead of taking one each. Medium (<64 KB) units that took a huge page pack
        // compactly inside its first ~480 KB so 1.5 MB stays free for TapeCC / TapeCompiled (#3743).
        const FrontFirstSizes* const first = small ? &front_small_sizes : &front_large_sizes;
        F->window_target = first->window;
        F->segment_target = first->segment;
        F->include_capacity = medium_compact ? 128u : first->includes;
        F->includes = (FrontIncludeEntry*)front_heap(F, (uint64_t)F->include_capacity * sizeof(FrontIncludeEntry), 64);
        F->info_path_capacity = medium_compact ? 256u : first->info_paths;
        F->info_paths = (uint32_t*)front_heap(F, (uint64_t)F->info_path_capacity * 4u, 64);
        F->names_used = 1;
        const uint32_t scale = (uint32_t)(main_size >> 10) + 64u;
        ok = F->includes != NULL && F->info_paths != NULL &&
             front_sink_init(F, &F->raw, medium_compact ? 4096u : first->segment * 2u, true) &&
             front_sink_init(F, &F->line, medium_compact ? 256u : first->line, false) &&
             front_tape_reserve(F, medium_compact ? 16384u : first->window * 2u) &&
             front_reserve(F, &F->names, &F->names_capacity, 0, medium_compact ? 4096u : first->names, 1, 0) &&
             front_reserve(F, &F->macros, &F->macro_capacity, 0, medium_compact ? 256u : scale + first->macros, sizeof(FrontMacro), 0) &&
             front_body_reserve(F, medium_compact ? 2048u : scale * 8u + first->body) &&
             front_reserve(F, &F->macro_of, &F->macro_of_capacity, 0, medium_compact ? 4096u : (small ? slots / 2u : slots), 4, 0) &&
             front_reserve(F, &F->xbuf, &F->xbuf_capacity, 0, medium_compact ? 512u : first->expansion, sizeof(FrontTok), 0) &&
             front_reserve(F, &F->obuf, &F->obuf_capacity, 0, medium_compact ? 512u : first->expansion, sizeof(FrontTok), 0) &&
             front_reserve(F, &F->contexts, &F->context_capacity, 0, first->contexts, sizeof(FrontContext), 0) &&
             front_reserve(F, &F->frames, &F->frame_capacity, 0, first->frames, sizeof(FrontFrame), 0) &&
             front_reserve(F, &F->ranges, &F->range_capacity, 0, medium_compact ? 64u : first->ranges, 4, 0) &&
             front_reserve(F, &tape->numbers, &tape->number_capacity, 0, medium_compact ? 128u : scale / 4u + first->literals, sizeof(TapeNumber), 0) &&
             front_reserve(F, &tape->strings, &tape->string_capacity, 0, medium_compact ? 128u : scale + first->literals, sizeof(TapeString), 0) &&
             front_reserve(F, &tape->string_bytes, &tape->string_bytes_capacity, 0, medium_compact ? 2048u : (uint64_t)scale * 16u + first->string_bytes, 1, 64) &&
             front_reserve(F, &F->infos, &F->info_capacity, 0, medium_compact ? 64u : first->infos, sizeof(FrontFileInfo), 0) &&
             front_reserve(F, &F->line_toks, &F->line_tok_capacity, 0, medium_compact ? 256u : first->line, sizeof(FrontTok), 0) &&
             front_reserve(F, &F->parameter_ids, &F->parameter_capacity, 0, medium_compact ? 256u : first->parameters, 4, 0) &&
             front_cache_reserve(F, medium_compact ? 1024u : first->cache);
        F->macro_count = 1;
        F->epoch = 1;
    }
    if (ok && small)
    {
        // A small unit's identifier table, its tables and the texts the setup copies in after them (the command line's
        // macros, the predefined ones) are dense: one call populates them all, before the keywords are the table's
        // first names. (The lexer's word lists, which the first segment would take, are taken now to be among them.)
        // One call costs a fifth of the faults that would bring the pages one at a time (tape_idents_init).
        // The texts' blocks, each with its padding and its alignment (front_text_alloc): __FLT_EVAL_METHOD__'s line,
        // the predefined macros', and the command line's macros' lines (their block, then its copy). The call's last
        // page is the one they end in.
        // Lazy predefines index request->predefines_text in place without copying into F->text, so only populate the
        // predef slot table and command-line macros here instead of over-populating predefines_length (~20 KB = 5 pages, #4595).
        ok = front_words_reserve(F, F->raw.capacity + BUSTER_FRONT_SLACK);
        uint64_t texts = request->predefines_path == NULL && request->predefines_text != NULL && request->predefines_length != 0
                             ? (uint64_t)BUSTER_FRONT_PREDEF_SLOTS * sizeof(FrontPredefSlot) + 64u
                             : 64u + 2u * BUSTER_FRONT_TEXT_PAD + 64u;
        uint64_t macros = 16u;
        for (uint32_t i = 0; i < request->macro_count; i += 1)
        {
            macros += request->macros[i] != NULL ? strlen(request->macros[i]) + 16u : 0;
        }
        texts += request->macro_count != 0 ? 2u * macros + 2u * BUSTER_FRONT_TEXT_PAD + 128u : 0;
        const uint64_t end = (F->heap_used + texts + BUSTER_TAPE_PAGE - 1u) & ~(BUSTER_TAPE_PAGE - 1u);
        const uint8_t* const start = (const uint8_t*)first_slots;
        if (ok && end <= F->heap_limit)
        {
            (void)madvise((void*)start, (uint64_t)(F->text + end - start), BUSTER_TAPE_MADV_POPULATE_WRITE);
        }
    }
    ok = ok && tape_idents_keywords(&tape->idents, !request->no_gnu_keywords, request->c23, !request->c89);
    if (ok)
    {
        F->keyword_count = tape->idents.count;
        TapeIdents* const idents = &tape->idents;
        F->id_defined = tape_intern(idents, "defined", 7);
        F->id_va_args = tape_intern(idents, "__VA_ARGS__", 11);
        F->id_va_opt = tape_intern(idents, "__VA_OPT__", 10);
        static const struct { const char* name; uint32_t builtin; } builtins[] = {
            { "__FILE__", FRONT_BUILTIN_FILE },
            { "__LINE__", FRONT_BUILTIN_LINE },
            { "__COUNTER__", FRONT_BUILTIN_COUNTER },
            { "__DATE__", FRONT_BUILTIN_DATE },
            { "__TIME__", FRONT_BUILTIN_TIME },
            { "__BASE_FILE__", FRONT_BUILTIN_BASE_FILE },
            { "__FILE_NAME__", FRONT_BUILTIN_FILE_NAME },
            { "__INCLUDE_LEVEL__", FRONT_BUILTIN_INCLUDE_LEVEL },
            { "__TIMESTAMP__", FRONT_BUILTIN_UNSUPPORTED },
            { "__has_cpp_attribute", FRONT_BUILTIN_UNSUPPORTED },
            { "__has_warning", FRONT_BUILTIN_UNSUPPORTED },
            { "__has_embed", FRONT_BUILTIN_UNSUPPORTED },
            { "__is_identifier", FRONT_BUILTIN_UNSUPPORTED },
            { "__has_include", FRONT_BUILTIN_HAS_INCLUDE },
            { "__has_include_next", FRONT_BUILTIN_HAS_INCLUDE_NEXT },
            { "_Pragma", FRONT_BUILTIN_PRAGMA },
            { "__has_attribute", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_ATTRIBUTE },
            { "__has_builtin", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_BUILTIN },
            { "__has_feature", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_FEATURE },
            { "__has_extension", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_EXTENSION },
            { "__has_c_attribute", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_C_ATTRIBUTE },
            { "__has_declspec_attribute", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_DECLSPEC_ATTRIBUTE },
            { "__has_constexpr_builtin", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_CONSTEXPR_BUILTIN },
            { "__is_target_arch", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_ARCH },
            { "__is_target_vendor", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_VENDOR },
            { "__is_target_os", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_OS },
            { "__is_target_environment", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_ENVIRONMENT },
            { "__is_target_variant_os", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_VARIANT_OS },
            { "__is_target_variant_environment", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_VARIANT_ENVIRONMENT },
            { "__building_module", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_BUILDING_MODULE },
        };
        ok = F->id_defined != 0 && F->id_va_args != 0 && F->id_va_opt != 0;
        for (uint32_t i = 0; ok && i < sizeof(builtins) / sizeof(builtins[0]); i += 1)
        {
            ok = front_builtin_add(F, builtins[i].name, builtins[i].builtin);
        }
        for (uint32_t i = 0; ok && i < request->directory_count && i < BUSTER_FRONT_DIRECTORIES; i += 1)
        {
            F->directories[i] = request->directories[i];
            F->directory_lengths[i] = (uint32_t)strlen(request->directories[i]);
            F->directory_system[i] = request->directory_system != NULL && request->directory_system[i] != 0;
            F->directory_fds[i] = -2;
            F->directory_count = i + 1u;
        }
        ok = ok && request->directory_count <= BUSTER_FRONT_DIRECTORIES;
        F->angled_first = request->angled_first <= F->directory_count ? request->angled_first : F->directory_count;
    }
    // The unit's texts, entered last first: the main file at the bottom of the stack, the predefines on top.
    if (ok)
    {
        const char* const main_name = tape_request_main_name(request);
        const uint32_t info = front_info_add(F, (const uint8_t*)main_name, (uint32_t)strlen(main_name), UINT32_MAX, 0, false);
        ok = info != UINT32_MAX;
        if (ok)
        {
            F->infos[info].text = F->main_offset;
            F->infos[info].text_length = (uint32_t)main_size;
            F->infos[info].loaded = 1;
            front_identify(F, info, &status);
            front_file_enter(F, info, false);
            // -H's (#4251): the main file's includes are shown, a dot a level.
            F->files[F->file_depth - 1u].shown = request->shown != NULL ? 1u : 0u;
            // -MD and its kin (#3820): the files the unit reads, recorded as it reads them.
            F->collecting = request->dependencies != NULL;
            F->files[F->file_depth - 1u].observe = (uint8_t)F->collecting;
#if BUSTER_TAPE_DWARF
            // The main file is the first of the tape's files, whatever is read before it.
            tape->files = (TapeSourceFile*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_SOURCE_FILES_MAX * sizeof(TapeSourceFile));
            tape->file_names = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_SOURCE_NAMES_MAX);
            ok = tape->files != NULL && tape->file_names != NULL && !F->bailed;
            if (ok)
            {
                tape->file_capacity = BUSTER_TAPE_SOURCE_FILES_MAX;
                tape->file_names_capacity = BUSTER_TAPE_SOURCE_NAMES_MAX;
                F->source_last_line = 1;
                (void)front_source_file_of(F, F->files + (F->file_depth - 1u));
                ok = !F->bailed;
            }
#endif
        }
    }
    for (uint32_t i = request != NULL ? request->include_count : 0; ok && i > 0; i -= 1)
    {
        const char* const path = request->includes[i - 1u];
        if (path != NULL && path[0] != 0)
        {
            // A relative forced include is named "./" + its name, as clang names it (the working directory's ".", #4368):
            // its __FILE__ and its dependency rule spell it so. An absolute one is as written.
            char spelled[BUSTER_FRONT_NAME_BYTES];
            const uint64_t length = strlen(path);
            const bool joined = path[0] != '/' && length + 3u <= sizeof(spelled);
            if (joined)
            {
                memcpy(spelled, "./", 2u);
                memcpy(spelled + 2u, path, length + 1u);
            }
            ok = front_named_file(F, joined ? spelled : path, false, false);
            F->files[F->file_depth - 1u].observe = (uint8_t)(F->collecting && ok);
        }
    }
    if (ok && request->macro_count != 0)
    {
        uint64_t bytes = 16;
        for (uint32_t i = 0; i < request->macro_count; i += 1)
        {
            bytes += request->macros[i] != NULL ? strlen(request->macros[i]) + 16u : 0;
        }
        char* const text = (char*)front_heap(F, bytes, 16);
        ok = text != NULL;
        const uint64_t n = ok ? front_command_line_text(F, request, text, bytes) : 0;
        ok = ok && !F->bailed && front_synthetic(F, "<command line>", text, n, false);
    }
    if (ok && request->predefines_path != NULL)
    {
        char text[64];
        const int length = snprintf(text, sizeof(text), "#define __FLT_EVAL_METHOD__ %u\n", request->flt_eval_method);
        ok = front_synthetic(F, "<built-in>", text, (uint64_t)length, true) && front_named_file(F, request->predefines_path, true, true);
        if (ok)
        {
            F->files[F->file_depth - 1u].observe = (uint8_t)F->collecting;
        }
    }
    else if (ok)
    {
        if (!front_predefines_lazy(F, request->predefines_text, request->predefines_length, request->flt_eval_method))
        {
            char text[64];
            const int length = snprintf(text, sizeof(text), "#define __FLT_EVAL_METHOD__ %u\n", request->flt_eval_method);
            ok = front_synthetic(F, "<built-in>", text, (uint64_t)length, true);
            if (ok && request->predefines_text != NULL && request->predefines_length != 0)
            {
                ok = front_synthetic(F, "<built-in>", request->predefines_text, request->predefines_length, true);
            }
        }
    }
    if (ok && F->collecting)
    {
        // The top file is read first.
        front_dependency_surface(F);
        ok = !F->bailed;
    }
    if (!ok && tape->bail == NULL)
    {
        tape->bail = "the front's setup or the input";
    }
    return ok;
}

// -MD and its kin (#3820): the files the unit read, as the request's dependencies callback takes them (the main file's
// record read but not listed), or NULL when there is no room for them.
static const CTapeDependency* tape_front_dependencies(Tape* tape, uint32_t* count)
{
    TapeFront* const F = tape_front_of(tape);
    CTapeDependency* const files = (CTapeDependency*)front_heap(F, ((uint64_t)F->dependency_count + 1u) * sizeof(CTapeDependency), 64);
    for (uint32_t i = 0; files != NULL && i < F->dependency_count; i += 1)
    {
        // A prerequisite drops its leading "./" components (c_dependency_driver.c's dependency_prerequisite), though the
        // file's name keeps them for __FILE__.
        const char* path = (const char*)(F->names + F->dependencies[i].path);
        uint32_t length = F->dependencies[i].length;
        while (length >= 2u && path[0] == '.' && path[1] == '/')
        {
            path += 2;
            length -= 2u;
        }
        files[i] = (CTapeDependency){
            .path = path,
            .length = length,
            .used = i + 1u != F->dependency_main,
            .system = F->dependencies[i].system != 0,
        };
    }
    *count = files != NULL ? F->dependency_count : 0;
    return files;
}

// -H (#4251): the files the main file's includes entered, as the request's shown callback takes them, or NULL when there
// is no room for them.
static __attribute__((unused)) const CTapeShown* tape_front_shown(Tape* tape, uint32_t* count)
{
    TapeFront* const F = tape_front_of(tape);
    CTapeShown* const files = (CTapeShown*)front_heap(F, ((uint64_t)F->shown_count + 1u) * sizeof(CTapeShown), 64);
    for (uint32_t i = 0; files != NULL && i < F->shown_count; i += 1)
    {
        const FrontFileInfo* const info = F->infos + F->shown[i].info;
        files[i] = (CTapeShown){ .path = (const char*)(F->names + info->path), .length = info->path_length, .depth = F->shown[i].depth };
    }
    *count = files != NULL ? F->shown_count : 0;
    return files;
}

static void tape_front_close(Tape* tape)
{
    TapeFront* const F = tape_front_of(tape);
    if (F != NULL)
    {
#if BUSTER_TAPE_CACHE
        if (F->cache_dirs_borrowed && F->lane_cache != NULL)
        {
            CTapeLaneCache* const cache = F->lane_cache;
            for (uint32_t i = 0; i < F->directory_count && i < cache->dir_count; i += 1u)
            {
                cache->dir_fds[i] = F->directory_fds[i];
                cache->dir_listed[i] = F->directory_listed[i];
                cache->dir_misses[i] = F->directory_misses[i];
                cache->dir_names[i] = F->directory_names[i];
                cache->dir_name_masks[i] = F->directory_name_masks[i];
            }
        }
        else
#endif
        {
            for (uint32_t i = 0; i < F->directory_count; i += 1)
            {
                if (F->directory_fds[i] >= 0)
                {
                    (void)close(F->directory_fds[i]);
                    F->directory_fds[i] = -2;
                }
            }
        }
    }
}

#if BUSTER_TAPE_CACHE
// ---------------------------------------------------------------------------------------------------------------------
// Per-lane persistent cache front entry points (Layers 1, 2, 3, 4).

static void front_cache_borrow_dirs(TapeFront* F, CTapeLaneCache* cache, const CTapeRequest* request)
{
    F->directory_count = request->directory_count;
    F->angled_first = request->angled_first <= F->directory_count ? request->angled_first : F->directory_count;
    for (uint32_t i = 0; i < F->directory_count; i += 1u)
    {
        F->directories[i] = (const char*)(cache->names + cache->dir_path_off[i]);
        F->directory_lengths[i] = cache->dir_path_len[i];
        F->directory_system[i] = cache->dir_system[i];
        F->directory_fds[i] = cache->dir_fds[i];
        F->directory_listed[i] = cache->dir_listed[i];
        F->directory_misses[i] = cache->dir_misses[i];
        F->directory_names[i] = cache->dir_names[i];
        F->directory_name_masks[i] = cache->dir_name_masks[i];
    }
    F->cache_dirs_borrowed = true;
}

// Initialize TapeFront shell inside cache->spans.front_span with tables sized for a multi-file unit.
// If `for_restore` is true, skip keywords/builtins/predefines (tape_front_snap_restore_front populates them).
static bool tape_front_open_cached(Tape* tape, TapeArena* arena, const CTapeRequest* request, CTapeLaneCache* cache, const TapePreamblePlan* plan, bool for_restore, uint32_t restore_id_cap)
{
    memset(tape, 0, sizeof(*tape));
    tape->arena = arena;
    tape->names = &tape->idents;
    uint8_t* const span = cache->spans.front_span;
    const uint64_t heap_start = BUSTER_TAPE_CACHE_HEAP_START;
    bool ok = span != NULL;
    if (ok && !cache->spans.front_huge_ready && arena->huge_way != BUSTER_TAPE_HUGE_NONE)
    {
        (void)tape_huge_span(span + heap_start, BUSTER_FRONT_SPAN_BYTES - heap_start, tape_arena_huge_way(arena));
        cache->spans.front_huge_ready = true;
    }
    TapeFront* const F = ok ? (TapeFront*)(span + heap_start + 64u) : NULL;
    if (ok)
    {
        memset(F, 0, sizeof(*F));
        F->tape = tape;
        F->arena = arena;
        F->request = request;
        F->text = span;
        tape->front_text = span;
#if BUSTER_TAPE_REPORT
        F->report_include_at = BUSTER_TAPE_PLACE_NONE;
#endif
        F->heap_used = heap_start + 64u + sizeof(TapeFront);
        F->heap_limit = BUSTER_FRONT_SPAN_BYTES;
        F->main_offset = (uint32_t)BUSTER_TAPE_CACHE_MAIN_OFFSET;
        F->small_base_pages = false;
        F->lane_cache = cache;
        tape->front = F;
    }
    uint32_t first_capacity = for_restore && restore_id_cap >= 2048u ? restore_id_cap : 16384u;
    const bool use_ident_span = first_capacity >= 8192u;
    TapeSlot* const first_slots = (ok && !use_ident_span) ? (TapeSlot*)front_heap_zero(F, (uint64_t)first_capacity * sizeof(TapeSlot), BUSTER_TAPE_PAGE) : NULL;
    ok = ok && (use_ident_span || first_slots != NULL) && tape_idents_init(&tape->idents, arena, first_capacity, first_slots, false);
    if (ok)
    {
        front_tables(F);
        const bool tiny = plan->main_size < 16384u;
        F->window_target = tiny ? 4096u : front_large_sizes.window;
        F->segment_target = tiny ? 2048u : front_large_sizes.segment;
        F->include_capacity = 128u;
        F->includes = (FrontIncludeEntry*)front_heap_zero(F, (uint64_t)F->include_capacity * sizeof(FrontIncludeEntry), 64);
        F->info_path_capacity = 256u;
        F->info_paths = (uint32_t*)front_heap_zero(F, (uint64_t)F->info_path_capacity * 4u, 64);
        F->names_used = 1;
        ok = F->includes != NULL && F->info_paths != NULL &&
             front_sink_init(F, &F->raw, tiny ? 2048u : 4096u, true) &&
             front_sink_init(F, &F->line, 256u, false) &&
             front_tape_reserve(F, tiny ? 4096u : 16384u) &&
             front_reserve(F, &F->names, &F->names_capacity, 0, tiny ? 4096u : 8192u, 1, 0) &&
             front_reserve(F, &F->macros, &F->macro_capacity, 0, tiny ? 256u : 512u, sizeof(FrontMacro), 0) &&
             front_body_reserve(F, tiny ? 2048u : 4096u) &&
             front_reserve_zero(F, &F->macro_of, &F->macro_of_capacity, 0, 2048u, 4, 0) &&
             front_reserve(F, &F->xbuf, &F->xbuf_capacity, 0, 256u, sizeof(FrontTok), 0) &&
             front_reserve(F, &F->obuf, &F->obuf_capacity, 0, 256u, sizeof(FrontTok), 0) &&
             front_reserve(F, &F->contexts, &F->context_capacity, 0, tiny ? 32u : front_large_sizes.contexts, sizeof(FrontContext), 0) &&
             front_reserve(F, &F->frames, &F->frame_capacity, 0, tiny ? 64u : front_large_sizes.frames, sizeof(FrontFrame), 0) &&
             front_reserve(F, &F->ranges, &F->range_capacity, 0, 64u, 4, 0) &&
             front_reserve(F, &tape->numbers, &tape->number_capacity, 0, 128u, sizeof(TapeNumber), 0) &&
             front_reserve(F, &tape->strings, &tape->string_capacity, 0, 128u, sizeof(TapeString), 0) &&
             front_reserve(F, &tape->string_bytes, &tape->string_bytes_capacity, 0, 1024u, 1, 64) &&
             front_reserve(F, &F->infos, &F->info_capacity, 0, 64u, sizeof(FrontFileInfo), 0) &&
             front_reserve(F, &F->line_toks, &F->line_tok_capacity, 0, 256u, sizeof(FrontTok), 0) &&
             front_reserve(F, &F->parameter_ids, &F->parameter_capacity, 0, 256u, 4, 0) &&
             front_cache_reserve(F, tiny ? 512u : 1024u);
        if (ok)
        {
            F->macros[0] = (FrontMacro){ 0 };
            F->names[0] = 0;
        }
        F->macro_count = 1;
        F->epoch = 1;
        if (ok)
        {
            front_cache_borrow_dirs(F, cache, request);
        }
    }
    if (ok && !for_restore)
    {
        ok = tape_idents_keywords(&tape->idents, !request->no_gnu_keywords, request->c23, !request->c89);
        if (ok)
        {
            F->keyword_count = tape->idents.count;
            TapeIdents* const idents = &tape->idents;
            F->id_defined = tape_intern(idents, "defined", 7);
            F->id_va_args = tape_intern(idents, "__VA_ARGS__", 11);
            F->id_va_opt = tape_intern(idents, "__VA_OPT__", 10);
            static const struct { const char* name; uint32_t builtin; } builtins[] = {
                { "__FILE__", FRONT_BUILTIN_FILE },
                { "__LINE__", FRONT_BUILTIN_LINE },
                { "__COUNTER__", FRONT_BUILTIN_COUNTER },
                { "__DATE__", FRONT_BUILTIN_DATE },
                { "__TIME__", FRONT_BUILTIN_TIME },
                { "__BASE_FILE__", FRONT_BUILTIN_BASE_FILE },
                { "__FILE_NAME__", FRONT_BUILTIN_FILE_NAME },
                { "__INCLUDE_LEVEL__", FRONT_BUILTIN_INCLUDE_LEVEL },
                { "__TIMESTAMP__", FRONT_BUILTIN_UNSUPPORTED },
                { "__has_cpp_attribute", FRONT_BUILTIN_UNSUPPORTED },
                { "__has_warning", FRONT_BUILTIN_UNSUPPORTED },
                { "__has_embed", FRONT_BUILTIN_UNSUPPORTED },
                { "__is_identifier", FRONT_BUILTIN_UNSUPPORTED },
                { "__has_include", FRONT_BUILTIN_HAS_INCLUDE },
                { "__has_include_next", FRONT_BUILTIN_HAS_INCLUDE_NEXT },
                { "_Pragma", FRONT_BUILTIN_PRAGMA },
                { "__has_attribute", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_ATTRIBUTE },
                { "__has_builtin", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_BUILTIN },
                { "__has_feature", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_FEATURE },
                { "__has_extension", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_EXTENSION },
                { "__has_c_attribute", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_C_ATTRIBUTE },
                { "__has_declspec_attribute", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_DECLSPEC_ATTRIBUTE },
                { "__has_constexpr_builtin", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_HAS_CONSTEXPR_BUILTIN },
                { "__is_target_arch", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_ARCH },
                { "__is_target_vendor", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_VENDOR },
                { "__is_target_os", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_OS },
                { "__is_target_environment", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_ENVIRONMENT },
                { "__is_target_variant_os", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_VARIANT_OS },
                { "__is_target_variant_environment", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_IS_TARGET_VARIANT_ENVIRONMENT },
                { "__building_module", FRONT_BUILTIN_QUERY + C_TAPE_QUERY_BUILDING_MODULE },
            };
            ok = F->id_defined != 0 && F->id_va_args != 0 && F->id_va_opt != 0;
            for (uint32_t i = 0; ok && i < sizeof(builtins) / sizeof(builtins[0]); i += 1u)
            {
                ok = front_builtin_add(F, builtins[i].name, builtins[i].builtin);
            }
        }
        if (ok)
        {
            const uint32_t path_length = (uint32_t)strlen(request->input_path);
            const uint32_t info = front_info_add(F, (const uint8_t*)request->input_path, path_length, UINT32_MAX, 0, false);
            ok = info != UINT32_MAX;
            if (ok)
            {
                F->infos[info].text = F->main_offset;
                F->infos[info].text_length = plan->main_size;
                F->infos[info].loaded = 1;
                front_identify(F, info, &plan->main_stat);
                front_file_enter(F, info, false);
                F->collecting = request->dependencies != NULL;
                F->files[F->file_depth - 1u].observe = (uint8_t)F->collecting;
            }
        }
        if (ok && request->macro_count != 0)
        {
            if (cache->cmdline_text_off != 0)
            {
                const uint32_t cinfo = front_info_add(F, (const uint8_t*)"<command line>", 14u, UINT32_MAX, 0, false);
                ok = cinfo != UINT32_MAX;
                if (ok)
                {
                    F->infos[cinfo].text = cache->cmdline_text_off;
                    F->infos[cinfo].text_length = cache->cmdline_text_len;
                    F->infos[cinfo].loaded = 1;
                    front_file_enter(F, cinfo, true);
                    ok = !F->bailed;
                }
            }
            else
            {
                uint64_t bytes = 16;
                for (uint32_t i = 0; i < request->macro_count; i += 1u)
                {
                    bytes += request->macros[i] != NULL ? strlen(request->macros[i]) + 16u : 0;
                }
                char* const text = (char*)front_heap(F, bytes, 16);
                ok = text != NULL;
                const uint64_t n = ok ? front_command_line_text(F, request, text, bytes) : 0;
                ok = ok && !F->bailed;
                if (ok)
                {
                    const uint32_t poff = tape_cache_text_pool_add(cache, (const uint8_t*)text, (uint32_t)n);
                    if (poff != 0)
                    {
                        cache->cmdline_text_off = poff;
                        cache->cmdline_text_len = (uint32_t)n;
                        const uint32_t cinfo = front_info_add(F, (const uint8_t*)"<command line>", 14u, UINT32_MAX, 0, false);
                        ok = cinfo != UINT32_MAX;
                        if (ok)
                        {
                            F->infos[cinfo].text = poff;
                            F->infos[cinfo].text_length = (uint32_t)n;
                            F->infos[cinfo].loaded = 1;
                            front_file_enter(F, cinfo, true);
                            ok = !F->bailed;
                        }
                    }
                    else
                    {
                        ok = front_synthetic(F, "<command line>", text, n, false);
                    }
                }
            }
        }
        if (ok && request->predefines_path != NULL)
        {
            if (cache->predef.src_pool_offset == 0)
            {
                const int pfd = open(request->predefines_path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
                struct stat pst;
                if (pfd >= 0 && fstat(pfd, &pst) == 0 && S_ISREG(pst.st_mode) && pst.st_size >= 0 && (uint64_t)pst.st_size < (UINT64_C(1) << 20))
                {
                    const uint32_t plen = (uint32_t)pst.st_size;
                    const uint64_t pstart = ((uint64_t)cache->text_pool_used + 63u) & ~UINT64_C(63);
                    if (pstart + 64u + plen + 64u <= BUSTER_TAPE_CACHE_TEXT_END)
                    {
                        uint8_t* const dst = cache->spans.front_span + pstart + 64u;
                        memset(cache->spans.front_span + pstart, 0, 64u);
                        uint32_t got_total = 0;
                        bool rok = true;
                        while (rok && got_total < plen)
                        {
                            const ssize_t g = read(pfd, dst + got_total, plen - got_total);
                            if (g > 0) { got_total += (uint32_t)g; }
                            else if (g < 0 && errno == EINTR) {}
                            else { rok = false; }
                        }
                        if (rok)
                        {
                            memset(dst + plen, 0, 64u);
                            cache->text_pool_used = (uint32_t)(pstart + 64u + plen + 64u);
                            cache->predef.src_pool_offset = (uint32_t)(pstart + 64u);
                            cache->predef.src_pool_len = plen;
                            cache->predef.from_path = true;
                        }
                    }
                }
                if (pfd >= 0)
                {
                    (void)close(pfd);
                }
            }
            bool predef_done = false;
            if (cache->predef.src_pool_offset != 0 && !F->collecting)
            {
                predef_done = front_predefines_lazy(F, (const char*)(cache->spans.front_span + cache->predef.src_pool_offset),
                                                    cache->predef.src_pool_len, request->flt_eval_method);
            }
            if (!predef_done && cache->predef.src_pool_offset != 0)
            {
                char text[64];
                const int length = snprintf(text, sizeof(text), "#define __FLT_EVAL_METHOD__ %u\n", request->flt_eval_method);
                const uint32_t boff = length > 0 ? tape_cache_text_pool_add(cache, (const uint8_t*)text, (uint32_t)length) : 0u;
                const uint32_t binfo = boff != 0 ? front_info_add(F, (const uint8_t*)"<built-in>", 10, UINT32_MAX, 0, true) : UINT32_MAX;
                const uint32_t plen_str = (uint32_t)strlen(request->predefines_path);
                const uint32_t pinfo = binfo != UINT32_MAX ? front_info_add(F, (const uint8_t*)request->predefines_path, plen_str, UINT32_MAX, 0, true) : UINT32_MAX;
                if (binfo != UINT32_MAX && pinfo != UINT32_MAX)
                {
                    F->infos[binfo].text = boff;
                    F->infos[binfo].text_length = (uint32_t)length;
                    F->infos[binfo].loaded = 1;
                    front_file_enter(F, binfo, true);
                    F->infos[pinfo].text = cache->predef.src_pool_offset;
                    F->infos[pinfo].text_length = cache->predef.src_pool_len;
                    F->infos[pinfo].loaded = 1;
                    front_file_enter(F, pinfo, true);
                    F->files[F->file_depth - 1u].observe = (uint8_t)F->collecting;
                    ok = !F->bailed;
                    predef_done = true;
                }
            }
            if (!predef_done)
            {
                char text[64];
                const int length = snprintf(text, sizeof(text), "#define __FLT_EVAL_METHOD__ %u\n", request->flt_eval_method);
                ok = front_synthetic(F, "<built-in>", text, (uint64_t)length, true) && front_named_file(F, request->predefines_path, true, true);
                if (ok)
                {
                    F->files[F->file_depth - 1u].observe = (uint8_t)F->collecting;
                }
            }
        }
        else if (ok)
        {
            if (!front_predefines_lazy(F, request->predefines_text, request->predefines_length, request->flt_eval_method))
            {
                char text[64];
                const int length = snprintf(text, sizeof(text), "#define __FLT_EVAL_METHOD__ %u\n", request->flt_eval_method);
                ok = front_synthetic(F, "<built-in>", text, (uint64_t)length, true);
                if (ok && request->predefines_text != NULL && request->predefines_length != 0)
                {
                    ok = front_synthetic(F, "<built-in>", request->predefines_text, request->predefines_length, true);
                }
            }
        }
        if (ok && F->collecting)
        {
            front_dependency_surface(F);
            ok = !F->bailed;
        }
    }
    return ok;
}

// Resolve a preamble `#include` step via Layer 3 cache (or lookup without modifying F) so trie walk can match (dev, ino).
static bool tape_cache_resolve_preamble_include(CTapeLaneCache* cache, const char* main_path, const uint8_t* main_text, TapePreambleStep* step, uint64_t* dev_out, uint64_t* ino_out, uint8_t* way_sys_out)
{
    bool ok = false;
    const uint8_t* const name = main_text + step->name_off;
    const uint32_t length = step->name_len;
    const uint8_t* dir = NULL;
    uint32_t dir_len = 0;
    uint32_t flags = 0;
    if (name[0] == '/')
    {
        flags = 0x20000000u;
    }
    else if (step->angled != 0)
    {
        flags = 0x40000000u;
    }
    else
    {
        const uint32_t mlen = (uint32_t)strlen(main_path);
        uint32_t dlen = mlen;
        while (dlen != 0 && main_path[dlen - 1u] != '/')
        {
            dlen -= 1u;
        }
        dir = dlen != 0 ? (const uint8_t*)main_path : (const uint8_t*)"./";
        dir_len = dlen != 0 ? dlen : 2u;
    }
    const TapeCacheIncEntry* const ce = tape_cache_inc_find(cache, dir, dir_len, name, length, flags);
    if (ce != NULL && ce->file_plus1 != 0)
    {
        const TapeCacheFile* const cf = cache->files + (ce->file_plus1 - 1u);
        if (cf->loaded != 0 && (cf->device != 0 || cf->inode != 0))
        {
            step->resolved_file = ce->file_plus1 - 1u;
            step->resolved_way = ce->way;
            *dev_out = cf->device;
            *ino_out = cf->inode;
            *way_sys_out = (uint8_t)(ce->way != UINT32_MAX && ce->way < cache->dir_count && cache->dir_system[ce->way] != 0);
            ok = true;
        }
    }
    return ok;
}

static bool tape_front_snap_restore_front(Tape* tape, CTapeLaneCache* cache, const TapePreambleSnap* snap, const TapePreamblePlan* plan, const CTapeRequest* request)
{
    TapeFront* const F = tape_front_of(tape);
    const uint8_t* const blob = cache->blob_pool + snap->blob_offset;
    TapeIdents* const idents = &tape->idents;
    bool ok = idents->capacity == snap->id_capacity;
    if (ok)
    {
        if (snap->id_count != 0)
        {
            memcpy(idents->slot_of, blob + snap->id_slot_of_off, (size_t)(snap->id_count + 1u) * sizeof(uint32_t));
            const TapeSlot* const live = (const TapeSlot*)(blob + snap->id_slots_off);
            for (uint32_t id = 1u; id <= snap->id_count; id += 1u)
            {
                idents->slots[idents->slot_of[id]] = live[id - 1u];
            }
        }
        memcpy(idents->bytes, blob + snap->id_bytes_off, snap->id_bytes_used);
        idents->count = snap->id_count;
        idents->bytes_used = snap->id_bytes_used;

        ok = front_reserve(F, &F->macros, &F->macro_capacity, 0, snap->macro_count + 64u, sizeof(FrontMacro), 0) &&
             front_reserve_zero(F, &F->macro_of, &F->macro_of_capacity, 0, snap->id_count + 256u, 4, 0) &&
             front_body_reserve(F, snap->body_count + 256u) &&
             front_reserve(F, &F->parameter_ids, &F->parameter_capacity, 0, snap->parameter_count + 64u, 4, 0) &&
             front_reserve(F, &F->infos, &F->info_capacity, 0, snap->info_count + 16u, sizeof(FrontFileInfo), 0) &&
             front_reserve(F, &F->names, &F->names_capacity, 0, snap->names_used + 1024u, 1, 0) &&
             front_reserve(F, &tape->numbers, &tape->number_capacity, 0, snap->number_count + 64u, sizeof(TapeNumber), 0) &&
             front_reserve(F, &tape->strings, &tape->string_capacity, 0, snap->string_count + 64u, sizeof(TapeString), 0) &&
             front_reserve(F, &tape->string_bytes, &tape->string_bytes_capacity, 0, snap->string_bytes_used + 1024u, 1, 64);
    }
    if (ok)
    {
        F->keyword_count = snap->keyword_count;
        F->id_defined = snap->id_defined;
        F->id_va_args = snap->id_va_args;
        F->id_va_opt = snap->id_va_opt;
        F->macro_count = snap->macro_count;
        memcpy(F->macros, blob + snap->front_macros_off, (size_t)snap->macro_count * sizeof(FrontMacro));
        memcpy(F->macro_of, blob + snap->front_macro_of_off, (size_t)(snap->id_count + 1u) * sizeof(uint32_t));
        F->body_count = snap->body_count;
        if (snap->body_count != 0)
        {
            memcpy(F->body_kinds, blob + snap->front_body_kinds_off, snap->body_count);
            memcpy(F->body_flags, blob + snap->front_body_flags_off, snap->body_count);
            memcpy(F->body_data, blob + snap->front_body_data_off, (size_t)snap->body_count * 4u);
            memcpy(F->body_spell, blob + snap->front_body_spell_off, (size_t)snap->body_count * 4u);
        }
        F->parameter_count = snap->parameter_count;
        if (snap->parameter_count != 0)
        {
            memcpy(F->parameter_ids, blob + snap->front_param_ids_off, (size_t)snap->parameter_count * 4u);
        }
        F->info_count = snap->info_count;
        memcpy(F->infos, blob + snap->front_infos_off, (size_t)snap->info_count * sizeof(FrontFileInfo));
        F->names_used = snap->names_used;
        memcpy(F->names, blob + snap->front_names_off, snap->names_used);
        tape->number_count = snap->number_count;
        if (snap->number_count != 0)
        {
            memcpy(tape->numbers, blob + snap->front_numbers_off, (size_t)snap->number_count * sizeof(TapeNumber));
        }
        tape->string_count = snap->string_count;
        if (snap->string_count != 0)
        {
            memcpy(tape->strings, blob + snap->front_strings_off, (size_t)snap->string_count * sizeof(TapeString));
        }
        tape->string_bytes_used = snap->string_bytes_used;
        if (snap->string_bytes_used != 0)
        {
            memcpy(tape->string_bytes, blob + snap->front_string_bytes_off, snap->string_bytes_used);
        }
        // Bump epoch so stale per-macro expansion caches are invalidated cleanly.
        F->epoch = snap->epoch + 1u;
        F->pack = snap->pack;
        F->pack_depth = snap->pack_depth;
        memcpy(F->pack_stack, snap->pack_stack, sizeof(F->pack_stack));
        F->predef_active = snap->predef_active;
        F->predef_flt_eval = snap->predef_flt_eval;
        F->predef_info = snap->predef_info;
        F->predef_src = request->predefines_path != NULL && cache->predef.src_pool_offset != 0
                          ? (cache->spans.front_span + cache->predef.src_pool_offset)
                          : (const uint8_t*)request->predefines_text;
        F->predef_src_len = request->predefines_path != NULL && cache->predef.src_pool_offset != 0
                              ? cache->predef.src_pool_len
                              : request->predefines_length;
        if (snap->predef_active != 0 && snap->front_predef_slots_off != 0)
        {
            F->predef_slots = (FrontPredefSlot*)front_heap(F, (uint64_t)BUSTER_FRONT_PREDEF_SLOTS * sizeof(FrontPredefSlot), 64);
            ok = F->predef_slots != NULL;
            if (ok)
            {
                memcpy(F->predef_slots, blob + snap->front_predef_slots_off, (size_t)BUSTER_FRONT_PREDEF_SLOTS * sizeof(FrontPredefSlot));
                memcpy(F->predef_bloom, blob + snap->front_predef_bloom_off, sizeof(F->predef_bloom));
            }
        }
        F->loc_macro_count = snap->loc_macro_count;
        F->loc_checked_to = snap->loc_checked_to;
        F->loc_lut_fallback = snap->loc_lut_fallback;
        memcpy(F->loc_macro_ids, snap->loc_macro_ids, sizeof(F->loc_macro_ids));
        memcpy(F->loc_macro_c0, snap->loc_macro_c0, sizeof(F->loc_macro_c0));
        memcpy(F->loc_macro_c1, snap->loc_macro_c1, sizeof(F->loc_macro_c1));
        memcpy(F->loc_lut_c0, snap->loc_lut_c0, sizeof(F->loc_lut_c0));
        memcpy(F->loc_lut_c1, snap->loc_lut_c1, sizeof(F->loc_lut_c1));
        memcpy(F->loc_lut_c2, snap->loc_lut_c2, sizeof(F->loc_lut_c2));
        F->bytes_included = snap->bytes_included;
        tape->tokens = snap->tokens_emitted;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
        front_sys_reset(F);
#endif
        F->any_once = snap->any_once != 0;
        F->nonnull_open = snap->nonnull_open != 0;
        F->once_count = snap->once_count;
        if (ok && snap->once_count != 0)
        {
            ok = front_reserve(F, &F->once_infos, &F->once_capacity, 0, snap->once_count + 16u, 4, 0);
            if (ok)
            {
                memcpy(F->once_infos, blob + snap->front_once_infos_off, (size_t)snap->once_count * 4u);
                F->once_hashed = 0;
            }
        }
        F->pushed_count = snap->pushed_count;
        if (ok && snap->pushed_count != 0)
        {
            ok = front_reserve(F, &F->pushed, &F->pushed_capacity, 0, snap->pushed_count + 8u, 4, 0);
            if (ok)
            {
                memcpy(F->pushed, blob + snap->front_pushed_off, (size_t)snap->pushed_count * 4u);
            }
        }
        // Patch info[0] to current main file path/stat/size and rebuild info_paths hash table.
        if (ok)
        {
            const uint32_t mlen = (uint32_t)strlen(request->input_path);
            const uint32_t moff = front_name_add(F, (const uint8_t*)request->input_path, mlen);
            ok = moff != 0;
            if (ok)
            {
                F->infos[0] = (FrontFileInfo){
                    .path = moff,
                    .path_length = mlen,
                    .text = F->main_offset,
                    .text_length = plan->main_size,
                    .guard = 0,
                    .directory = UINT32_MAX,
                    .name_offset = 0,
                    .device = (uint64_t)plan->main_stat.st_dev,
                    .inode = (uint64_t)plan->main_stat.st_ino,
                    .system = 0,
                    .loaded = 1,
                    .identified = 1,
                    .once = 0,
                };
                for (uint32_t i = 0; ok && i < F->info_count; i += 1u)
                {
                    ok = front_info_hashed(F, i);
                    if (ok && i != 0 && i < 512u)
                    {
                        const uint32_t cf = tape_cache_file_find_by_path(cache, F->names + F->infos[i].path, F->infos[i].path_length);
                        F->info_to_cache[i] = cf != UINT32_MAX ? cf + 1u : 0u;
                    }
                }
#if !BUSTER_TAPE_VARIANT
                memset(F->kw_macro_bits, 0, sizeof(F->kw_macro_bits));
                const uint32_t kw_lim = F->keyword_count < 256u ? F->keyword_count : 255u;
                for (uint32_t kid = 1u; kid <= kw_lim; kid += 1u)
                {
                    if (front_macro_of(F, kid) != 0)
                    {
                        F->kw_macro_bits[kid >> 6] |= UINT64_C(1) << (kid & 63u);
                    }
                }
                memcpy(F->active_macro_bloom, snap->active_macro_bloom, sizeof(F->active_macro_bloom));
                memcpy(F->active_macro_bloom256, snap->active_macro_bloom256, sizeof(F->active_macro_bloom256));
                F->depth_scanned_tok = 0u;
                F->cur_brace_depth = 0;
                F->cur_paren_depth = 0;
#endif
            }
        }
        // Enter main file at plan->resume_offset.
        if (ok)
        {
#if BUSTER_TAPE_REPORT
            F->tape->inclusion_count = 0;
            F->report_include_at = BUSTER_TAPE_PLACE_NONE;
            F->tape->front_text = F->text;
            F->tape->report_names = F->names;
            F->tape->report_mapped = false;
            F->raw_placed = 0;
            F->tape_placed = 0;
#endif
            front_file_enter(F, 0u, false);
            FrontCursor* const c = &F->files[0].cursor;
            c->cur = c->start + plan->resume_offset;
            c->fresh = true;
            c->fresh_at = c->cur;
            F->collecting = request->dependencies != NULL;
            F->files[0].observe = (uint8_t)F->collecting;
            if (F->collecting)
            {
                front_dependency_surface(F);
                const TapeCacheSnapDep* const sdeps = (const TapeCacheSnapDep*)(blob + snap->front_deps_off);
                for (uint32_t i = 0; !F->bailed && i < snap->dep_count; i += 1u)
                {
                    (void)front_dependency_observe(F, sdeps[i].info_index, sdeps[i].system != 0);
                }
                ok = !F->bailed;
            }
        }
    }
    return ok;
}

// Apply a simple object-like preamble `#define NAME [VAL]` step with immutable text in cache's text pool.
static bool tape_front_define_step(Tape* tape, CTapeLaneCache* cache, const TapePreambleStep* step, bool watch)
{
    TapeFront* const F = tape_front_of(tape);
    const uint8_t* const mtext = F->text + F->main_offset;
    const uint8_t* const name = mtext + step->name_off;
    const uint32_t nlen = step->name_len;
    const uint8_t* const val = mtext + step->val_off;
    const uint32_t vlen = step->val_len;
    bool ok = false;
    if (vlen == 0)
    {
        // Fast direct empty object-like `#define NAME` (no text pointer needed!).
        TapeSlot* const slot = front_intern_slot(F, name, nlen);
        const uint32_t id = slot != NULL ? slot->id : 0;
        if (id != 0 && id != F->id_defined)
        {
            const uint32_t existing = (slot->flags & BUSTER_FRONT_SLOT_MACRO) != 0 ? front_macro_use(F, id) : 0;
            if (existing == 0)
            {
                const FrontMacro macro = { .body = 0, .body_count = 0, .parameters = 0, .plain = 0, .used = 0, .flags = 0 };
                ok = front_macro_add_slot(F, slot, &macro) != 0;
                if (ok && watch && F->snap_watch_count < 4u)
                {
                    F->snap_watch_ids[F->snap_watch_count] = id;
                    F->snap_watch_count += 1u;
                    TapeIdentMeta* const meta = front_meta(F, id);
                    meta->flags |= BUSTER_FRONT_SLOT_WATCH;
                }
            }
            else if ((F->macros[existing].flags & BUSTER_FRONT_MACRO_FUNCTION) == 0 && F->macros[existing].body_count == 0)
            {
                ok = true;
            }
        }
    }
    else
    {
        // Copy `#define NAME VAL\n` into persistent text pool so macro body_spell stays valid across snapshots.
        uint8_t line[160];
        if (9u + nlen + 1u + vlen + 1u < sizeof(line))
        {
            uint32_t pos = 0;
            memcpy(line + pos, "#define ", 8u);
            pos += 8u;
            memcpy(line + pos, name, nlen);
            pos += nlen;
            line[pos++] = ' ';
            memcpy(line + pos, val, vlen);
            pos += vlen;
            line[pos++] = '\n';
            const uint32_t poff = tape_cache_text_pool_add(cache, line, pos);
            if (poff != 0)
            {
                FrontCursor cur = {
                    .cur = F->text + poff + 8u,
                    .end = F->text + poff + pos,
                    .start = F->text + poff,
                    .comment_end = F->text + poff,
                    .fresh_at = F->text + poff,
                    .fresh = true,
                };
                if (front_lex_line(F, &F->line, &cur) == FRONT_STOP_LINE && front_line_tokens(F, &F->line))
                {
                    front_define(F);
                    ok = !F->bailed;
                }
            }
        }
    }
    return ok;
}

static void tape_front_snap_capture_start(Tape* tape, const uint64_t parent_bloom[2])
{
    TapeFront* const F = tape_front_of(tape);
    F->snap_capturing = true;
    F->snap_tainted = false;
    F->snap_missing_bloom[0] = parent_bloom[0];
    F->snap_missing_bloom[1] = parent_bloom[1];
}

#if !BUSTER_TAPE_VARIANT
static bool tape_front_is_snap_tainted(Tape* tape)
{
    const TapeFront* const F = tape_front_of(tape);
    return F == NULL || F->snap_tainted;
}
#endif

static void tape_front_snap_capture_stop(Tape* tape)
{
    TapeFront* const F = tape_front_of(tape);
    for (uint32_t i = 0; i < F->snap_watch_count; i += 1u)
    {
        const uint32_t id = F->snap_watch_ids[i];
        if (id != 0 && id <= F->tape->idents.count)
        {
            front_meta(F, id)->flags &= (uint8_t)~BUSTER_FRONT_SLOT_WATCH;
        }
    }
    F->snap_watch_count = 0;
    F->snap_watch_hit_mask = 0;
    F->snap_capturing = false;
}

static void tape_front_preamble_slice_begin(Tape* tape, uint32_t start_offset, uint32_t stop_offset, uint8_t* saved_byte_out)
{
    TapeFront* const F = tape_front_of(tape);
    uint8_t* const main_start = F->text + F->main_offset;
    uint8_t* const stop_ptr = main_start + stop_offset;
    *saved_byte_out = *stop_ptr;
    *stop_ptr = 0;
    F->files[0].cursor.cur = main_start + start_offset;
    F->files[0].cursor.end = stop_ptr;
    F->files[0].cursor.fresh = true;
    F->files[0].cursor.fresh_at = main_start + start_offset;
    F->unit_done = false;
    F->pending = FRONT_STOP_BUDGET;
}

static void tape_front_preamble_slice_end(Tape* tape, uint32_t stop_offset, uint8_t saved_byte, uint32_t main_size)
{
    TapeFront* const F = tape_front_of(tape);
    uint8_t* const main_start = F->text + F->main_offset;
    uint8_t* const stop_ptr = main_start + stop_offset;
    *stop_ptr = saved_byte;
    F->file_depth = 1u;
    F->files[0].info = 0u;
    F->files[0].cursor.start = main_start;
    F->files[0].cursor.cur = stop_ptr;
    F->files[0].cursor.end = main_start + main_size;
    F->files[0].cursor.comment_end = main_start;
    F->files[0].cursor.fresh = true;
    F->files[0].cursor.fresh_at = stop_ptr;
    F->files[0].synthetic = 0;
    F->files[0].system = 0;
    F->files[0].conditional_base = 0;
    F->files[0].guard_state = BUSTER_FRONT_GUARD_NONE;
    F->unit_done = false;
    F->pending = FRONT_STOP_BUDGET;
    F->raw.count = 0;
    F->raw.record_count = 0;
    F->raw.hit_count = 0;
    F->raw_pos = 0;
    F->raw_hit = 0;
    F->raw_dry = false;
    F->raw_direct_done = false;
    // Do not count the synthetic TAPE_EOF emitted at slice boundary.
    if (tape->tokens != 0)
    {
        tape->tokens -= 1u;
    }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    front_sys_reset(F);
#endif
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    if (F->lane_cache != NULL)
    {
        front_update_depth_scan(F, tape->count);
        F->depth_scanned_tok = 0u;
    }
#endif
    tape->count = 0;
}

static bool tape_front_snap_eligible(Tape* tape, uint32_t* watch_hit_mask_out, uint32_t* watch_ids_out, uint32_t* watch_count_out, uint64_t bloom_out[2])
{
    const TapeFront* const F = tape_front_of(tape);
    uint32_t rej = 0;
    if (F == NULL) { rej |= 1u << 0; }
    else
    {
        if (F->bailed) { rej |= 1u << 1; }
        if (F->snap_tainted) { rej |= 1u << 2; }
        if (F->file_depth > 1u) { rej |= 1u << 3; }
        if (F->conditional_count != 0) { rej |= 1u << 4; }
        if (F->counter != 0) { rej |= 1u << 5; }
        if (F->pushed_count > 64u) { rej |= 1u << 6; }
        if (F->poison_count != 0) { rej |= 1u << 7; }
        if (tape->raw_funcs_count != 0) { rej |= 1u << 8; }
        if (tape->idents.capacity > BUSTER_TAPE_IDENT_GROWN) { rej |= 1u << 9; }
        if (tape->idents.count > 8192u) { rej |= 1u << 10; }
        if (tape->idents.bytes_used > 262144u) { rej |= 1u << 11; }
        if (F->info_count > 256u) { rej |= 1u << 12; }
        if (F->macro_count > 4096u) { rej |= 1u << 13; }
        if (F->body_count > 32768u) { rej |= 1u << 14; }
        if (F->names_used > 65536u) { rej |= 1u << 15; }
        if (F->dependency_count > 256u) { rej |= 1u << 16; }
#if BUSTER_TAPE_REPORT
        if (tape->report_mapped) { rej |= 1u << 21; }
#endif
    }
    bool ok = rej == 0;
    // Verify every non-main file and every macro offset lies strictly inside the immutable persistent text pool.
    for (uint32_t i = 1u; ok && i < F->info_count; i += 1u)
    {
        if (F->infos[i].loaded != 0)
        {
            const uint32_t t = F->infos[i].text;
            if (!(t >= BUSTER_TAPE_CACHE_TEXT_START && t < BUSTER_TAPE_CACHE_TEXT_END))
            {
                rej |= 1u << 17;
                ok = false;
            }
        }
    }
    for (uint32_t m = 1u; ok && m < F->macro_count; m += 1u)
    {
        if ((F->macros[m].flags & BUSTER_FRONT_MACRO_LAZY) != 0)
        {
            const uint32_t b = F->macros[m].body;
            if (!(b >= BUSTER_TAPE_CACHE_TEXT_START && b < BUSTER_TAPE_CACHE_TEXT_END))
            {
                rej |= 1u << 18;
                ok = false;
            }
        }
    }
    for (uint32_t k = 0; ok && k < F->body_count; k += 1u)
    {
        const uint32_t sp = F->body_spell[k];
        if (!(sp == 0 || (sp >= BUSTER_TAPE_CACHE_TEXT_START && sp < BUSTER_TAPE_CACHE_TEXT_END)))
        {
            ok = false;
        }
    }
    if (ok)
    {
        *watch_hit_mask_out = F->snap_watch_hit_mask;
        *watch_count_out = F->snap_watch_count;
        for (uint32_t i = 0; i < F->snap_watch_count; i += 1u)
        {
            watch_ids_out[i] = F->snap_watch_ids[i];
        }
        bloom_out[0] = F->snap_missing_bloom[0];
        bloom_out[1] = F->snap_missing_bloom[1];
    }
    return ok;
}

static inline uint32_t tape_snap_push(uint8_t* blob, uint32_t* off_io, uint32_t cap, const void* src, uint32_t bytes, uint32_t align)
{
    const uint32_t start = (*off_io + align - 1u) & ~(align - 1u);
    uint32_t out = UINT32_MAX;
    if (start + bytes <= cap)
    {
        if (bytes != 0)
        {
            memcpy(blob + start, src, bytes);
        }
        *off_io = start + bytes;
        out = start;
    }
    return out;
}

static bool tape_front_snap_capture_front(Tape* tape, TapePreambleSnap* snap, uint8_t* blob, uint32_t blob_cap, uint32_t* off_io, const uint32_t* unread_ids, uint32_t unread_count)
{
    const TapeFront* const F = tape_front_of(tape);
    const TapeIdents* const idents = &tape->idents;
    snap->id_count = idents->count;
    snap->id_capacity = idents->capacity;
    snap->id_bytes_used = idents->bytes_used;
    const uint32_t slots_start = (*off_io + 63u) & ~63u;
    const uint32_t slots_bytes = idents->count * (uint32_t)sizeof(TapeSlot);
    if (slots_start + slots_bytes <= blob_cap)
    {
        TapeSlot* const live = (TapeSlot*)(blob + slots_start);
        for (uint32_t id = 1u; id <= idents->count; id += 1u)
        {
            live[id - 1u] = idents->slots[idents->slot_of[id]];
        }
        *off_io = slots_start + slots_bytes;
        snap->id_slots_off = slots_start;
    }
    else
    {
        snap->id_slots_off = UINT32_MAX;
    }
    snap->id_slot_of_off = tape_snap_push(blob, off_io, blob_cap, idents->slot_of, (idents->count + 1u) * 4u, 8u);
    snap->id_bytes_off = tape_snap_push(blob, off_io, blob_cap, idents->bytes, idents->bytes_used, 16u);

    snap->keyword_count = F->keyword_count;
    snap->id_defined = F->id_defined;
    snap->id_va_args = F->id_va_args;
    snap->id_va_opt = F->id_va_opt;
    snap->macro_count = F->macro_count;
    snap->body_count = F->body_count;
    snap->parameter_count = F->parameter_count;
    snap->info_count = F->info_count;
    snap->names_used = F->names_used;
    snap->once_count = F->once_count;
    snap->pushed_count = F->pushed_count;
    snap->number_count = tape->number_count;
    snap->string_count = tape->string_count;
    snap->string_bytes_used = tape->string_bytes_used;
    snap->epoch = F->epoch;
    snap->pack = F->pack;
    snap->pack_depth = F->pack_depth;
    memcpy(snap->pack_stack, F->pack_stack, sizeof(snap->pack_stack));
    snap->predef_active = F->predef_active;
    snap->predef_flt_eval = F->predef_flt_eval;
    snap->predef_info = F->predef_info;
    snap->loc_macro_count = F->loc_macro_count;
    snap->loc_checked_to = F->loc_checked_to;
    snap->loc_lut_fallback = F->loc_lut_fallback;
    memcpy(snap->loc_macro_ids, F->loc_macro_ids, sizeof(snap->loc_macro_ids));
    memcpy(snap->loc_macro_c0, F->loc_macro_c0, sizeof(snap->loc_macro_c0));
    memcpy(snap->loc_macro_c1, F->loc_macro_c1, sizeof(snap->loc_macro_c1));
    memcpy(snap->loc_lut_c0, F->loc_lut_c0, sizeof(snap->loc_lut_c0));
    memcpy(snap->loc_lut_c1, F->loc_lut_c1, sizeof(snap->loc_lut_c1));
    memcpy(snap->loc_lut_c2, F->loc_lut_c2, sizeof(snap->loc_lut_c2));
    snap->bytes_included = F->bytes_included;
    snap->tokens_emitted = tape->tokens != 0 ? tape->tokens - 1u : 0u;
    snap->any_once = (uint8_t)F->any_once;
    snap->nonnull_open = (uint8_t)F->nonnull_open;
#if !BUSTER_TAPE_VARIANT
    memcpy(snap->active_macro_bloom, F->active_macro_bloom, sizeof(snap->active_macro_bloom));
    memcpy(snap->active_macro_bloom256, F->active_macro_bloom256, sizeof(snap->active_macro_bloom256));
#else
    memset(snap->active_macro_bloom, 0xff, sizeof(snap->active_macro_bloom));
    memset(snap->active_macro_bloom256, 0xff, sizeof(snap->active_macro_bloom256));
#endif

    snap->front_macros_off = tape_snap_push(blob, off_io, blob_cap, F->macros, F->macro_count * (uint32_t)sizeof(FrontMacro), 8u);
    snap->front_macro_of_off = tape_snap_push(blob, off_io, blob_cap, F->macro_of, (idents->count + 1u) * 4u, 8u);
    snap->front_body_kinds_off = F->body_count != 0 ? tape_snap_push(blob, off_io, blob_cap, F->body_kinds, F->body_count, 8u) : 0u;
    snap->front_body_flags_off = F->body_count != 0 ? tape_snap_push(blob, off_io, blob_cap, F->body_flags, F->body_count, 8u) : 0u;
    snap->front_body_data_off = F->body_count != 0 ? tape_snap_push(blob, off_io, blob_cap, F->body_data, F->body_count * 4u, 8u) : 0u;
    snap->front_body_spell_off = F->body_count != 0 ? tape_snap_push(blob, off_io, blob_cap, F->body_spell, F->body_count * 4u, 8u) : 0u;
    snap->front_param_ids_off = F->parameter_count != 0 ? tape_snap_push(blob, off_io, blob_cap, F->parameter_ids, F->parameter_count * 4u, 8u) : 0u;
    snap->front_infos_off = tape_snap_push(blob, off_io, blob_cap, F->infos, F->info_count * (uint32_t)sizeof(FrontFileInfo), 8u);
    snap->front_names_off = tape_snap_push(blob, off_io, blob_cap, F->names, F->names_used, 8u);
    snap->front_once_infos_off = F->once_count != 0 ? tape_snap_push(blob, off_io, blob_cap, F->once_infos, F->once_count * 4u, 8u) : 0u;
    snap->front_pushed_off = F->pushed_count != 0 ? tape_snap_push(blob, off_io, blob_cap, F->pushed, F->pushed_count * 4u, 8u) : 0u;
    snap->front_numbers_off = tape->number_count != 0 ? tape_snap_push(blob, off_io, blob_cap, tape->numbers, tape->number_count * (uint32_t)sizeof(TapeNumber), 8u) : 0u;
    snap->front_strings_off = tape->string_count != 0 ? tape_snap_push(blob, off_io, blob_cap, tape->strings, tape->string_count * (uint32_t)sizeof(TapeString), 8u) : 0u;
    snap->front_string_bytes_off = tape->string_bytes_used != 0 ? tape_snap_push(blob, off_io, blob_cap, tape->string_bytes, tape->string_bytes_used, 16u) : 0u;
    snap->front_predef_slots_off = F->predef_active != 0 && F->predef_slots != NULL
                                     ? tape_snap_push(blob, off_io, blob_cap, F->predef_slots, (uint32_t)(BUSTER_FRONT_PREDEF_SLOTS * sizeof(FrontPredefSlot)), 16u)
                                     : 0u;
    snap->front_predef_bloom_off = F->predef_active != 0 && F->predef_slots != NULL
                                     ? tape_snap_push(blob, off_io, blob_cap, F->predef_bloom, (uint32_t)sizeof(F->predef_bloom), 8u)
                                     : 0u;

    // Record -MD non-main dependencies in exact observation order.
    TapeCacheSnapDep sdeps[256];
    uint32_t dc = 0;
    if (F->collecting && F->dependency_count > 1u)
    {
        for (uint32_t i = 0; i < F->dependency_count && dc < 256u; i += 1u)
        {
            if (i + 1u != F->dependency_main)
            {
                const uint32_t info_idx = front_info_find(F, F->names + F->dependencies[i].path, F->dependencies[i].length);
                if (info_idx != UINT32_MAX && info_idx != 0u)
                {
                    sdeps[dc++] = (TapeCacheSnapDep){ .info_index = info_idx, .system = F->dependencies[i].system };
                }
            }
        }
    }
    snap->dep_count = dc;
    snap->front_deps_off = dc != 0 ? tape_snap_push(blob, off_io, blob_cap, sdeps, dc * (uint32_t)sizeof(TapeCacheSnapDep), 8u) : 0u;

    const bool ok = snap->id_slots_off != UINT32_MAX && snap->id_slot_of_off != UINT32_MAX && snap->id_bytes_off != UINT32_MAX &&
                    snap->front_macros_off != UINT32_MAX && snap->front_macro_of_off != UINT32_MAX &&
                    snap->front_infos_off != UINT32_MAX && snap->front_names_off != UINT32_MAX &&
                    snap->front_predef_slots_off != UINT32_MAX && snap->front_predef_bloom_off != UINT32_MAX &&
                    snap->front_body_kinds_off != UINT32_MAX && snap->front_body_flags_off != UINT32_MAX &&
                    snap->front_body_data_off != UINT32_MAX && snap->front_body_spell_off != UINT32_MAX &&
                    snap->front_param_ids_off != UINT32_MAX && snap->front_once_infos_off != UINT32_MAX && snap->front_pushed_off != UINT32_MAX &&
                    snap->front_numbers_off != UINT32_MAX && snap->front_strings_off != UINT32_MAX &&
                    snap->front_string_bytes_off != UINT32_MAX && snap->front_deps_off != UINT32_MAX;
    if (ok)
    {
        FrontFileInfo* const binfos = (FrontFileInfo*)(blob + snap->front_infos_off);
        for (uint32_t i = 0; i < F->info_count; i += 1u)
        {
            binfos[i].dependency = 0;
        }
        TapeSlot* const bslots = (TapeSlot*)(blob + snap->id_slots_off);
        uint32_t* const bmacro_of = (uint32_t*)(blob + snap->front_macro_of_off);
        // Clear BUSTER_FRONT_SLOT_WATCH on all watched ids in the snapshot.
        for (uint32_t i = 0; i < F->snap_watch_count; i += 1u)
        {
            const uint32_t wid = F->snap_watch_ids[i];
            if (wid != 0 && wid <= idents->count)
            {
                bslots[wid - 1u].flags &= (uint8_t)~BUSTER_FRONT_SLOT_WATCH;
            }
        }
        // Strip unread local preamble defines (e.g. Lua's `#define lapi_c`) so the snapshot is cleanly shareable.
        for (uint32_t i = 0; i < unread_count; i += 1u)
        {
            const uint32_t uid = unread_ids[i];
            if (uid != 0 && uid <= idents->count)
            {
                const uint32_t m = bmacro_of[uid];
                if (m != 0 && m < F->macro_count)
                {
                    TapeSlot* const s = bslots + (uid - 1u);
                    s->kind = F->macros[m].saved_kind;
                    s->data = uid;
                    s->flags &= (uint8_t)~(BUSTER_FRONT_SLOT_MACRO | BUSTER_FRONT_SLOT_WATCH);
                    bmacro_of[uid] = 0;
                }
            }
        }
    }
    return ok;
}

static void tape_front_reset_cached(Tape* tape, CTapeLaneCache* cache, uint32_t main_size)
{
    TapeFront* const F = tape_front_of(tape);
    TapeIdents* const idents = &tape->idents;
    uint8_t* const span = cache->spans.front_span;
    if (idents->slots == (TapeSlot*)cache->spans.ident_span)
    {
        if (F != NULL && idents->count <= 8192u && idents->capacity <= BUSTER_TAPE_IDENT_GROWN)
        {
            for (uint32_t id = 1u; id <= idents->count; id += 1u)
            {
                idents->slots[idents->slot_of[id]] = (TapeSlot){ 0 };
            }
        }
        else
        {
            const uint64_t cap_bytes = (uint64_t)(idents->capacity != 0 ? idents->capacity : BUSTER_TAPE_IDENT_SLOTS_MAX) * sizeof(TapeSlot);
            (void)madvise(cache->spans.ident_span, cap_bytes, MADV_DONTNEED);
            (void)madvise(cache->spans.ident_aside, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeSlot), MADV_DONTNEED);
        }
    }
    (void)main_size;
    if (idents->bytes_used > (UINT64_C(1) << 19))
    {
        const uint64_t zbytes = ((uint64_t)idents->bytes_used + 4095u) & ~UINT64_C(4095);
        (void)madvise(cache->spans.ident_bytes, zbytes, MADV_DONTNEED);
    }
    if (F != NULL)
    {
        const uint64_t heap_start = BUSTER_TAPE_CACHE_HEAP_START;
        const uint64_t heap_used = F->heap_used;
        const uint64_t warm_end = heap_start + BUSTER_TAPE_CACHE_HEAP_HUGE;
        if (heap_used > warm_end)
        {
            const uint64_t excess = ((heap_used - warm_end) + 4095u) & ~UINT64_C(4095);
            (void)madvise(span + warm_end, excess, MADV_DONTNEED);
        }
    }
}
#endif // BUSTER_TAPE_CACHE

#endif
