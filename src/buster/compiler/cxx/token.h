// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The kinds of a C++ token (#6135, docs/cxx-rust-frontends.md): the kind byte of the unit's tape (compiler/cxx/tape.c),
// and, for keywords, already that of the engine's tile when BUSTER_WF_CXX is on. Kinds below 64 are C's
// (compiler/engine.h), with C++'s five joined operators in its gaps. Keywords are grouped so that a range test
// classifies them.
//
// A token's datum (32 bits) beside its kind:
//   CXX_TOK_NAME, a keyword   the identifier's number
//   CXX_TOK_INT               the value of an int
//   CXX_TOK_INT64             its entry in the engine's i64_pool, with its type
//   CXX_TOK_FLOAT             its entry in f64_pool, with its type
//   CXX_TOK_CHAR              the value of a plain char constant of one character, 0 to 255
//   CXX_TOK_CHAR_SPELLED      any other character constant: where its spelling starts in the source, prefix included
//   CXX_TOK_STRING            where its opening quote is in the source; the prefix stands before it
//   CXX_TOK_NUMBER            a number with a suffix that only the reader can resolve: its spelling's identifier number
//   a bracket                 its partner's place in the tape
//   another punctuator        where it is in the source
//   CXX_TOK_PRAGMA            the preprocessor's code of a pragma that changes the object
#pragma once

#include <buster/base.h>

enum CxxTok
{
    CXX_TOK_END = 0,
    CXX_TOK_NAME = 1,
    CXX_TOK_INT = 2,
    CXX_TOK_STRING = 3,
    CXX_TOK_CHAR = 4,
    CXX_TOK_INT64 = 5,
    CXX_TOK_FLOAT = 6,
    CXX_TOK_CHAR_SPELLED = 7,
    CXX_TOK_NUMBER = 8,
    CXX_TOK_PRAGMA = 9,
    CXX_TOK_OUTER_LBRACE = 10, // the braces of a namespace or a linkage block, once the index has marked them
    CXX_TOK_OUTER_RBRACE = 11,
    CXX_TOK_SPACESHIP = 14,  // <=>
    CXX_TOK_ARROW_STAR = 15, // ->*
    CXX_TOK_LPAREN = 16,     // to CXX_TOK_RBRACKET: an opener is even, its closer the next number
    CXX_TOK_RPAREN = 17,
    CXX_TOK_LBRACE = 18,
    CXX_TOK_RBRACE = 19,
    CXX_TOK_LBRACKET = 20,
    CXX_TOK_RBRACKET = 21,
    CXX_TOK_SEMI = 22,
    CXX_TOK_COMMA = 23,
    CXX_TOK_COLON = 24,
    CXX_TOK_QUESTION = 25,
    CXX_TOK_DOT = 26,
    CXX_TOK_ARROW = 27,
    CXX_TOK_COMPL = 28,
    CXX_TOK_SCOPE = 29,    // ::
    CXX_TOK_ELLIPSIS = 30, // ...
    CXX_TOK_DOT_STAR = 31, // .*
    CXX_TOK_ASSIGN = 32,
    CXX_TOK_ADD_ASSIGN = 33,
    CXX_TOK_SUB_ASSIGN = 34,
    CXX_TOK_MUL_ASSIGN = 35,
    CXX_TOK_DIV_ASSIGN = 36,
    CXX_TOK_MOD_ASSIGN = 37,
    CXX_TOK_AND_ASSIGN = 38,
    CXX_TOK_OR_ASSIGN = 39,
    CXX_TOK_XOR_ASSIGN = 40,
    CXX_TOK_SHL_ASSIGN = 41,
    CXX_TOK_SHR_ASSIGN = 42,
    CXX_TOK_LOR = 43,
    CXX_TOK_LAND = 44,
    CXX_TOK_OR = 45,
    CXX_TOK_XOR = 46,
    CXX_TOK_AND = 47,
    CXX_TOK_EQ = 48,
    CXX_TOK_NE = 49,
    CXX_TOK_LT = 50,
    CXX_TOK_LE = 51,
    CXX_TOK_GT = 52,
    CXX_TOK_GE = 53,
    CXX_TOK_SHL = 54,
    CXX_TOK_SHR = 55,
    CXX_TOK_PLUS = 56,
    CXX_TOK_MINUS = 57,
    CXX_TOK_STAR = 58,
    CXX_TOK_SLASH = 59,
    CXX_TOK_PERCENT = 60,
    CXX_TOK_LNOT = 61,
    CXX_TOK_DEC = 62,
    CXX_TOK_INC = 63,

    // Types' own words.
    CXX_TOK_KW_FIRST = 64,
    CXX_TOK_VOID = CXX_TOK_KW_FIRST,
    CXX_TOK_BOOL,
    CXX_TOK_KW_CHAR,
    CXX_TOK_CHAR8,
    CXX_TOK_CHAR16,
    CXX_TOK_CHAR32,
    CXX_TOK_WCHAR,
    CXX_TOK_SHORT,
    CXX_TOK_KW_INT,
    CXX_TOK_LONG,
    CXX_TOK_SIGNED,
    CXX_TOK_UNSIGNED,
    CXX_TOK_KW_FLOAT,
    CXX_TOK_DOUBLE,
    CXX_TOK_INT128,
    CXX_TOK_FLOAT128,
    CXX_TOK_FLOAT16,
    CXX_TOK_BFLOAT16,
    CXX_TOK_OTHER_FLOAT, // _Decimal32 and the like, __fp16, __ibm128: no x86-64 C++ type of buster's
    CXX_TOK_COMPLEX,
    CXX_TOK_BITINT,
    CXX_TOK_AUTO,
    CXX_TOK_DECLTYPE,
    CXX_TOK_TYPEOF,
    CXX_TOK_ATOMIC,
    CXX_TOK_TRANSFORM, // __remove_cv(T) and the like, by the identifier's number
    CXX_TOK_TYPENAME,
    CXX_TOK_CLASS,
    CXX_TOK_STRUCT,
    CXX_TOK_UNION,
    CXX_TOK_ENUM,
    CXX_TOK_CONST,
    CXX_TOK_VOLATILE,
    CXX_TOK_RESTRICT,
    CXX_TOK_TYPE_LAST = CXX_TOK_RESTRICT,

    // The other words of a declaration's specifiers.
    CXX_TOK_TYPEDEF,
    CXX_TOK_STATIC,
    CXX_TOK_EXTERN,
    CXX_TOK_INLINE,
    CXX_TOK_VIRTUAL,
    CXX_TOK_EXPLICIT,
    CXX_TOK_FRIEND,
    CXX_TOK_CONSTEXPR,
    CXX_TOK_CONSTEVAL,
    CXX_TOK_CONSTINIT,
    CXX_TOK_MUTABLE,
    CXX_TOK_THREAD_LOCAL,
    CXX_TOK_REGISTER,
    CXX_TOK_NORETURN,
    CXX_TOK_EXTENSION,
    CXX_TOK_ATTRIBUTE,
    CXX_TOK_ALIGNAS,
    CXX_TOK_CALL_CONVENTION, // __cdecl and the like
    CXX_TOK_NULLABILITY,     // _Nonnull and the like
    CXX_TOK_SPECIFIER_LAST = CXX_TOK_NULLABILITY,

    // Words that start or separate declarations.
    CXX_TOK_NAMESPACE,
    CXX_TOK_USING,
    CXX_TOK_TEMPLATE,
    CXX_TOK_CONCEPT,
    CXX_TOK_REQUIRES,
    CXX_TOK_OPERATOR,
    CXX_TOK_PUBLIC,
    CXX_TOK_PRIVATE,
    CXX_TOK_PROTECTED,
    CXX_TOK_STATIC_ASSERT,
    CXX_TOK_ASM,
    CXX_TOK_EXPORT,

    // Statements.
    CXX_TOK_IF,
    CXX_TOK_ELSE,
    CXX_TOK_FOR,
    CXX_TOK_WHILE,
    CXX_TOK_DO,
    CXX_TOK_SWITCH,
    CXX_TOK_CASE,
    CXX_TOK_DEFAULT,
    CXX_TOK_BREAK,
    CXX_TOK_CONTINUE,
    CXX_TOK_RETURN,
    CXX_TOK_GOTO,
    CXX_TOK_TRY,
    CXX_TOK_CATCH,
    CXX_TOK_CO_RETURN,
    CXX_TOK_LABEL,

    // Expressions.
    CXX_TOK_THIS,
    CXX_TOK_NULLPTR,
    CXX_TOK_GNU_NULL,
    CXX_TOK_TRUE,
    CXX_TOK_FALSE,
    CXX_TOK_NEW,
    CXX_TOK_DELETE,
    CXX_TOK_THROW,
    CXX_TOK_SIZEOF,
    CXX_TOK_ALIGNOF,
    CXX_TOK_TYPEID,
    CXX_TOK_NOEXCEPT,
    CXX_TOK_STATIC_CAST,
    CXX_TOK_DYNAMIC_CAST,
    CXX_TOK_CONST_CAST,
    CXX_TOK_REINTERPRET_CAST,
    CXX_TOK_CO_AWAIT,
    CXX_TOK_CO_YIELD,
    CXX_TOK_FUNCTION_NAME, // __func__, __FUNCTION__, __PRETTY_FUNCTION__
    CXX_TOK_REAL,
    CXX_TOK_IMAG,
    CXX_TOK_GENERIC,
    CXX_TOK_BIT_CAST,
    CXX_TOK_OFFSETOF,
    CXX_TOK_VA_ARG,
    CXX_TOK_CHOOSE_EXPR,
    CXX_TOK_CONVERTVECTOR,
    CXX_TOK_SOURCE_PLACE, // __builtin_LINE, __builtin_source_location and the like
    CXX_TOK_TRAIT,        // __is_same(T, U) and the like, by the identifier's number
    CXX_TOK_OTHER,        // a word that clang reserves and buster's C++ doesn't take

    // `and`, `or` and the others. The preprocessor needs their spelling; the tape has their operators' kinds.
    CXX_TOK_ALT_FIRST,
    CXX_TOK_ALT_LAND = CXX_TOK_ALT_FIRST,
    CXX_TOK_ALT_LOR,
    CXX_TOK_ALT_LNOT,
    CXX_TOK_ALT_XOR,
    CXX_TOK_ALT_AND,
    CXX_TOK_ALT_OR,
    CXX_TOK_ALT_COMPL,
    CXX_TOK_ALT_AND_ASSIGN,
    CXX_TOK_ALT_OR_ASSIGN,
    CXX_TOK_ALT_XOR_ASSIGN,
    CXX_TOK_ALT_NE,
    CXX_TOK_ALT_LAST = CXX_TOK_ALT_NE,
    CXX_TOK_KW_LAST = CXX_TOK_ALT_LAST,
};

// The dialects, as clang names them: two for each standard, strict and with GNU's extensions.
enum CxxDialect
{
    CXX_DIALECT_11,
    CXX_DIALECT_GNU11,
    CXX_DIALECT_14,
    CXX_DIALECT_GNU14,
    CXX_DIALECT_17,
    CXX_DIALECT_GNU17, // clang's default
    CXX_DIALECT_20,
    CXX_DIALECT_GNU20,
    CXX_DIALECT_23,
    CXX_DIALECT_GNU23,
    CXX_DIALECT_26,
    CXX_DIALECT_GNU26,
    CXX_DIALECT_COUNT,
};
