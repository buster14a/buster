// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The C++ front end on the wavefront engine (#6135, docs/cxx-rust-frontends.md): its state in the engine, and what the
// engine's text stages call when BUSTER_WF_CXX is on. Included by compiler/engine.h.
//
//   compiler/cxx/token.h, compiler/cxx/words.h   token kinds; keywords by dialect
//   compiler/cxx/text_facts.h          clang's predefined macros and answers to feature queries
//   compiler/cxx/text.c               a file's text before the lexer: raw strings, digit separators, literal suffixes
//   compiler/cxx/text_macros.c               the predefined macros, -D and -U, __has_cpp_attribute and the like, words in #if
//   compiler/cxx/tape.c                 a tile's tokens joined, sorted into kinds and appended to the unit's tape
//   compiler/cxx/names.c                memory for the unit's tables, and the table of names by scope
//   compiler/cxx/index.c                the declarations at namespace scope, for --unchecked
#pragma once

#include <buster/compiler/cxx/token.h>
#include <buster/compiler/cxx/words.h>

typedef struct WfEngine WfEngine;

// The unit's tokens after preprocessing, one after another: a kind byte (compiler/cxx/token.h) and 32 bits of data. Both
// arrays may be read 64 entries past `count`; the kinds there are CXX_TOK_END.
typedef struct CxxTape CxxTape;
struct CxxTape
{
    uint8_t* kinds;
    uint32_t* data;
    uint32_t count;
    uint32_t capacity;
};

// A stretch of memory for the unit's tables (compiler/cxx/names.c): free from `next` on, and never written from `fresh`
// on.
typedef struct CxxSpan CxxSpan;
struct CxxSpan
{
    uint8_t* next;
    uint8_t* fresh;
    uint8_t* end;
};
#define BUSTER_CXX_SPANS 2u

// A name is an identifier's number, 0 for none, or one of these: an operator's token kind, a literal operator's suffix, a
// conversion function, or a destructor's class.
#define BUSTER_CXX_NAME_OPERATOR UINT32_C(0x80000000)
#define BUSTER_CXX_NAME_ARRAY UINT32_C(0x100) // new[] and delete[]
#define BUSTER_CXX_NAME_LITERAL UINT32_C(0x90000000)
#define BUSTER_CXX_NAME_CONVERSION UINT32_C(0xa0000000)
#define BUSTER_CXX_NAME_DESTRUCTOR UINT32_C(0xb0000000)
#define BUSTER_CXX_NAME_NONE UINT32_MAX

// What a row of the index declares.
enum CxxDeclKind
{
    CXX_DECL_NONE,
    CXX_DECL_NAMESPACE, // a row for each time it is opened
    CXX_DECL_NAMESPACE_ALIAS,
    CXX_DECL_DIRECTIVE, // using namespace
    CXX_DECL_USING,     // a using-declaration's name, or using enum's
    CXX_DECL_TYPE,      // typedef or alias
    CXX_DECL_CLASS,     // also a union
    CXX_DECL_ENUM,
    CXX_DECL_ENUMERATOR, // of an unscoped enumeration, whose row stands before it
    CXX_DECL_VARIABLE,
    CXX_DECL_BINDING,   // a structured binding's name
    CXX_DECL_FUNCTION,
    CXX_DECL_CONCEPT,
    CXX_DECL_GUIDE,     // a deduction guide
    CXX_DECL_ASM,
    CXX_DECL_KINDS,
};

#define BUSTER_CXX_DECL_TEMPLATE 0x01u // it has a header with parameters
#define BUSTER_CXX_DECL_SPECIAL 0x02u  // it specializes a template
#define BUSTER_CXX_DECL_INSTANCE 0x04u // an explicit instantiation
#define BUSTER_CXX_DECL_DEFINED 0x08u  // a definition
#define BUSTER_CXX_DECL_MEMBER 0x10u   // it defines a member outside of its class, whose name the row has
#define BUSTER_CXX_DECL_INLINE 0x20u   // inline, constexpr or consteval; a namespace: inline; a type: it is a function's
#define BUSTER_CXX_DECL_STATIC 0x40u
#define BUSTER_CXX_DECL_EXTERN 0x80u   // also with a linkage: extern "C" int x;

// A declaration at namespace scope.
typedef struct CxxDecl CxxDecl;
struct CxxDecl
{
    uint32_t name;
    uint32_t token; // the tape's place of its first token. A class in a declaration has its key's
    uint32_t next;  // the row before it of the same name in the same scope, or 0
    uint16_t scope;
    uint8_t kind;   // CxxDeclKind
    uint8_t flags;
};

typedef struct CxxScope CxxScope;
struct CxxScope
{
    uint32_t parent;
    uint32_t name;   // BUSTER_CXX_NAME_NONE for an unnamed namespace
    uint32_t target; // itself, or what it is an alias of
    uint32_t uses;   // the first namespace whose names are seen in it (CxxUse), or 0
};

typedef struct CxxUse CxxUse;
struct CxxUse
{
    uint32_t scope;
    uint32_t next;
};

typedef struct CxxNameBucket CxxNameBucket;
struct CxxNameBucket
{
    uint32_t tags[8]; // filled from the first on; 0 is empty
    uint32_t rows[8];
};

typedef struct CxxRun CxxRun;
struct CxxRun
{
    uint32_t token; // its first one's number in the tile
    uint32_t place; // where it starts in the source
};

// The runs that are kept. Behind the last one the places of a few macros' names stay unknown.
#define BUSTER_CXX_MAX_RUNS 64u

typedef struct CxxUnit CxxUnit;
struct CxxUnit
{
    CxxTape tape;
    CxxSpan spans[BUSTER_CXX_SPANS];
    CxxDecl* decls; // from row 1 on
    CxxScope* scopes; // the first is the global one
    CxxUse* uses;     // from 1 on
    CxxNameBucket* buckets;
    uint32_t decl_count;
    uint32_t scope_count;
    uint32_t use_count;
    uint32_t bucket_mask;
    uint32_t index_refused; // declarations that the index can't read, and the first one's token
    uint32_t index_refused_at;
    uint8_t dialect; // CxxDialect
    uint8_t kind_of_word[BUSTER_CXX_WORD_COUNT + 1u]; // by identifier number: CXX_TOK_NAME where the dialect lacks the word
    // The brackets that are open at the end of the last tile, each its kind above its place (cxx_link_brackets).
    uint64_t* open;
    uint32_t open_count;
    uint32_t open_capacity;
    bool no_library_dirs; // -nostdinc++
    bool no_exceptions;   // -fno-exceptions
    bool no_rtti;         // -fno-rtti
    uint32_t first_query; // the identifier of cxx_queries' first name (compiler/cxx/text_macros.c); the others follow it
    // The engine's table of names longer than 24 bytes, eng->l2_idents.
    uint32_t long_name_count;
    uint32_t long_name_mask; // its sets - 1
    // The runs of text without a directive in them that the lexer's last call read (cxx_place_of).
    CxxRun runs[BUSTER_CXX_MAX_RUNS];
    uint32_t run_count;
};

// WfMacro.dyn_kind of the macros that only the C++ mode has (cxx_dynamic_macro); C's are below 8.
#define BUSTER_CXX_DYNAMIC_FILE_NAME 8u
#define BUSTER_CXX_DYNAMIC_INCLUDE_LEVEL 9u
#define BUSTER_CXX_DYNAMIC_TIMESTAMP 10u

// The longest word that #if reads as a value or an operator (cxx_is_if_word).
#define BUSTER_CXX_IF_WORD_BYTES 6u

// Whether the `<` at p, with a `:` behind it, is a token of its own: in `<::` without a `:` or a `>` next
// ([lex.pptoken]/3.2). Elsewhere `<:` is the digraph for `[`.
static inline bool cxx_lt_stands_alone(const uint8_t* p)
{
    return p[0] == '<' && p[1] == ':' && p[2] == ':' && p[3] != ':' && p[3] != '>';
}

// compiler/cxx/text.c
static void cxx_normalise(WfEngine* eng, uint32_t* io_start, uint32_t* io_length);
static const uint8_t* cxx_pasted_text(WfEngine* eng, const uint8_t* text, uint32_t n, uint32_t* io_start, uint32_t* io_length);
static uint32_t cxx_literal_suffix(const uint8_t* src, uint64_t p, uint64_t len, bool string);
static void cxx_number_restore(uint8_t* text, uint32_t len);
static uint32_t cxx_raw_spelling(const WfEngine* eng, uint32_t quote, uint8_t* out, uint32_t capacity);

// compiler/cxx/text_macros.c
static void cxx_seed_words(WfEngine* eng);
static void cxx_seed_queries(WfEngine* eng);
static void cxx_push_command_text(WfEngine* eng);
static uint32_t cxx_library_dirs(const char* dirs[3]);
static inline bool cxx_is_query(const WfEngine* eng, uint32_t id);
static inline bool cxx_is_if_word(uint8_t kind);
static inline uint8_t cxx_if_kind(uint8_t kind);
static uint8_t cxx_text_if_word(WfEngine* eng, const uint8_t* text, uint32_t len);
static bool cxx_if_number(const uint8_t* text, uint32_t len, int64_t* out_value, bool* out_unsigned);
