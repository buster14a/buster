// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Neighbouring tokens that no C program holds (#5836). Included by compiler/lower.c.
//
// The lowerer has many readers, and one that meets a token it does not expect used to step over it: `return 0 1;`,
// `{ 1 2 }` and `int float x;` each compiled. Most such programs hold two neighbours that C's grammar never puts
// together, whatever stands around them: a constant after a constant, a `;` after a `*`. wf_structure_tile, which reads
// every token of the unit 64 at a time, refuses those pairs before any reader sees them. So it does not matter which
// reader it would have been, and the body of a function that is never emitted is held to the same rule.
//
// The rule is one of necessity only. It must accept every valid program, GNU extensions included, so a pair that is
// valid anywhere is not in it. The exception is an attribute's list, which may have empty items: `, )`, `, ,` and `( ,`
// are in the rules, and wf_pair_loose_cold lets them pass in an attribute. What the rules let through, such as the
// `a a` of `f(a a)`, whose first name may be a type, the readers must refuse.

// What a token is to the one before it. The kinds from 128 on (some builtins, the pragmas) are FREE: they may stand
// anywhere.
enum WfPairRight : uint32_t
{
    WF_PAIR_R_FREE,
    WF_PAIR_R_WORD,  // a name, and the keywords that may follow one: qualifiers, storage classes, `asm`
    WF_PAIR_R_VALUE, // a constant, `~`, `!`
    WF_PAIR_R_STRING,
    WF_PAIR_R_RPAREN,
    WF_PAIR_R_LBRACE,
    WF_PAIR_R_RBRACE,
    WF_PAIR_R_OPEN, // `[`, `*`
    WF_PAIR_R_RBRACKET,
    WF_PAIR_R_SEMI,
    WF_PAIR_R_COMMA,
    WF_PAIR_R_COLON,
    WF_PAIR_R_BINARY, // the operators that are only ever binary, and `?`
    WF_PAIR_R_DOT,
    WF_PAIR_R_PREFIX, // `& && + - ++ --`; `&&label` is GNU's address of a label
    WF_PAIR_R_FLOAT128,
    WF_PAIR_R_PLAIN, // the types that take no `short`, `long`, `signed` or `unsigned`, and the tags' keywords
    WF_PAIR_R_CHAR,  // and `__int128`
    WF_PAIR_R_SHORT,
    WF_PAIR_R_INT,
    WF_PAIR_R_LONG,
    WF_PAIR_R_SIGN,
    WF_PAIR_R_STMT, // the keywords that start a statement
    WF_PAIR_R_ELSE,
    WF_PAIR_R_DEFAULT,
    WF_PAIR_R_OPERAND, // the keywords that start an operand
    WF_PAIR_R_DOUBLE,
    WF_PAIR_R_COUNT,
};
_Static_assert(WF_PAIR_R_COUNT <= 32u, "a right class is five bits of a lookup");

// Sets of right classes.
#define BUSTER_WF_PAIR_S(x) (UINT32_C(1) << WF_PAIR_R_##x)
enum WfPairSet : uint32_t
{
    WF_PAIR_S_ANY = ((UINT32_C(1) << WF_PAIR_R_COUNT) - 1u) & ~BUSTER_WF_PAIR_S(FREE),
    WF_PAIR_S_BASIC = BUSTER_WF_PAIR_S(PLAIN) | BUSTER_WF_PAIR_S(CHAR) | BUSTER_WF_PAIR_S(INT) | BUSTER_WF_PAIR_S(DOUBLE),
    WF_PAIR_S_SIZES = BUSTER_WF_PAIR_S(SHORT) | BUSTER_WF_PAIR_S(LONG) | BUSTER_WF_PAIR_S(SIGN),
    WF_PAIR_S_STMTS = BUSTER_WF_PAIR_S(STMT) | BUSTER_WF_PAIR_S(ELSE),
    WF_PAIR_S_KEYWORDS = WF_PAIR_S_BASIC | WF_PAIR_S_SIZES | WF_PAIR_S_STMTS | BUSTER_WF_PAIR_S(FLOAT128) | BUSTER_WF_PAIR_S(DEFAULT) |
                         BUSTER_WF_PAIR_S(OPERAND),
    WF_PAIR_S_ENDS = BUSTER_WF_PAIR_S(RPAREN) | BUSTER_WF_PAIR_S(RBRACE) | BUSTER_WF_PAIR_S(RBRACKET) | BUSTER_WF_PAIR_S(SEMI) |
                     BUSTER_WF_PAIR_S(COMMA) | BUSTER_WF_PAIR_S(COLON),
    // After any type's keyword.
    WF_PAIR_S_NO_TYPE = BUSTER_WF_PAIR_S(VALUE) | BUSTER_WF_PAIR_S(STRING) | BUSTER_WF_PAIR_S(LBRACE) | BUSTER_WF_PAIR_S(RBRACE) |
                        BUSTER_WF_PAIR_S(RBRACKET) | BUSTER_WF_PAIR_S(BINARY) | BUSTER_WF_PAIR_S(DOT) | BUSTER_WF_PAIR_S(PREFIX) |
                        WF_PAIR_S_STMTS | BUSTER_WF_PAIR_S(OPERAND),
    // After an operator, which an operand follows.
    WF_PAIR_S_NO_OPERAND = WF_PAIR_S_ENDS | BUSTER_WF_PAIR_S(LBRACE) | BUSTER_WF_PAIR_S(BINARY) | BUSTER_WF_PAIR_S(DOT) | WF_PAIR_S_BASIC |
                           WF_PAIR_S_STMTS,
};

// What never follows `__extension__` (#6422), which has no left class of its own: the table is full, and these are valid
// after it in some places, so the rules can't hold them: `__extension__;` at file scope, a `)` or `,` in an attribute's
// list, `_Static_assert` among the statements' keywords and `*` among the openers. wf_pair_loose_cold tells those apart.
#define BUSTER_WF_PAIR_AFTER_EXTENSION                                                                                                                      \
    (WF_PAIR_S_ENDS | WF_PAIR_S_STMTS | BUSTER_WF_PAIR_S(LBRACE) | BUSTER_WF_PAIR_S(BINARY) | BUSTER_WF_PAIR_S(DOT) | BUSTER_WF_PAIR_S(OPEN) |             \
     BUSTER_WF_PAIR_S(DEFAULT))

// What a token is to the one after it: X(class, the right classes that never follow it).
#define BUSTER_WF_PAIR_LEFTS(X) \
    X(FREE, 0u) \
    /* `x 1`, `x !y`, `x return`, `T int` */ \
    X(NAME, BUSTER_WF_PAIR_S(VALUE) | BUSTER_WF_PAIR_S(STRING) | (WF_PAIR_S_KEYWORDS & ~BUSTER_WF_PAIR_S(FLOAT128))) \
    /* `1 x`, `1 int`; an `__attribute__` may follow a bit-field's width */ \
    X(CONSTANT, BUSTER_WF_PAIR_S(WORD) | BUSTER_WF_PAIR_S(VALUE) | BUSTER_WF_PAIR_S(STRING) | BUSTER_WF_PAIR_S(LBRACE) | WF_PAIR_S_KEYWORDS) \
    X(STRING, BUSTER_WF_PAIR_S(WORD) | BUSTER_WF_PAIR_S(VALUE) | BUSTER_WF_PAIR_S(LBRACE) | WF_PAIR_S_KEYWORDS) \
    /* `( =`, `( if`; `( ,` is loose, see wf_pair_loose_cold */ \
    X(LPAREN, BUSTER_WF_PAIR_S(RBRACE) | BUSTER_WF_PAIR_S(RBRACKET) | BUSTER_WF_PAIR_S(COMMA) | BUSTER_WF_PAIR_S(BINARY) | WF_PAIR_S_STMTS) \
    X(RPAREN, BUSTER_WF_PAIR_S(ELSE)) \
    X(LBRACE, (WF_PAIR_S_ENDS & ~(BUSTER_WF_PAIR_S(RBRACE) | BUSTER_WF_PAIR_S(SEMI))) | BUSTER_WF_PAIR_S(BINARY) | BUSTER_WF_PAIR_S(ELSE)) \
    X(LBRACKET, (WF_PAIR_S_ENDS & ~BUSTER_WF_PAIR_S(RBRACKET)) | BUSTER_WF_PAIR_S(LBRACE) | BUSTER_WF_PAIR_S(BINARY) | WF_PAIR_S_STMTS) \
    /* `a[1] int`, `a[1] sizeof` */ \
    X(RBRACKET, WF_PAIR_S_KEYWORDS & ~BUSTER_WF_PAIR_S(FLOAT128)) \
    X(SEMI, BUSTER_WF_PAIR_S(RBRACKET) | BUSTER_WF_PAIR_S(COMMA) | BUSTER_WF_PAIR_S(COLON) | BUSTER_WF_PAIR_S(BINARY) | BUSTER_WF_PAIR_S(DOT)) \
    /* `a, ;`; `, )` and `, ,` are loose */ \
    X(COMMA, (WF_PAIR_S_ENDS & ~(BUSTER_WF_PAIR_S(RBRACE) | BUSTER_WF_PAIR_S(COLON))) | BUSTER_WF_PAIR_S(BINARY) | WF_PAIR_S_STMTS) \
    /* asm's `:)` and `: :` are valid */ \
    X(COLON, BUSTER_WF_PAIR_S(RBRACKET) | BUSTER_WF_PAIR_S(COMMA) | BUSTER_WF_PAIR_S(BINARY) | BUSTER_WF_PAIR_S(DOT) | BUSTER_WF_PAIR_S(ELSE)) \
    /* `a ?: b` is valid */ \
    X(QUESTION, WF_PAIR_S_NO_OPERAND & ~BUSTER_WF_PAIR_S(COLON)) \
    /* `...)` and `1 ... 2` are valid */ \
    X(DOT, WF_PAIR_S_NO_OPERAND & ~(BUSTER_WF_PAIR_S(RPAREN) | BUSTER_WF_PAIR_S(DOT))) \
    /* `1 + ;`, `* /`, `+ int`, `sizeof {`: an operand follows an operator that is not a `*`, and `sizeof` and `case` */ \
    X(OPERATOR, WF_PAIR_S_NO_OPERAND) \
    X(ARROW, WF_PAIR_S_NO_OPERAND | BUSTER_WF_PAIR_S(VALUE) | BUSTER_WF_PAIR_S(STRING) | BUSTER_WF_PAIR_S(PREFIX) | BUSTER_WF_PAIR_S(OPERAND)) \
    X(ASSIGN, WF_PAIR_S_NO_OPERAND & ~BUSTER_WF_PAIR_S(LBRACE)) \
    /* `3 *;`; `int *)`, `int *,`, `[*]` and `int *: 1` are valid */ \
    X(STAR, BUSTER_WF_PAIR_S(LBRACE) | BUSTER_WF_PAIR_S(RBRACE) | BUSTER_WF_PAIR_S(SEMI) | BUSTER_WF_PAIR_S(BINARY) | BUSTER_WF_PAIR_S(DOT) | \
                WF_PAIR_S_STMTS) \
    X(INCDEC, BUSTER_WF_PAIR_S(LBRACE) | WF_PAIR_S_BASIC | WF_PAIR_S_STMTS) \
    /* `int 3`, `float int`; `[static 3]` is a parameter's, so a storage class or a qualifier is FREE */ \
    X(PLAIN, WF_PAIR_S_NO_TYPE | WF_PAIR_S_BASIC | WF_PAIR_S_SIZES) \
    X(CHAR, WF_PAIR_S_NO_TYPE | WF_PAIR_S_BASIC | BUSTER_WF_PAIR_S(SHORT) | BUSTER_WF_PAIR_S(LONG)) \
    X(SHORT, WF_PAIR_S_NO_TYPE | (WF_PAIR_S_BASIC & ~BUSTER_WF_PAIR_S(INT)) | BUSTER_WF_PAIR_S(FLOAT128) | BUSTER_WF_PAIR_S(SHORT) | \
                 BUSTER_WF_PAIR_S(LONG)) \
    X(INT, WF_PAIR_S_NO_TYPE | WF_PAIR_S_BASIC) \
    X(LONG, WF_PAIR_S_NO_TYPE | BUSTER_WF_PAIR_S(PLAIN) | BUSTER_WF_PAIR_S(CHAR) | BUSTER_WF_PAIR_S(FLOAT128) | BUSTER_WF_PAIR_S(SHORT)) \
    X(SIGN, WF_PAIR_S_NO_TYPE | BUSTER_WF_PAIR_S(PLAIN) | BUSTER_WF_PAIR_S(DOUBLE) | BUSTER_WF_PAIR_S(FLOAT128) | BUSTER_WF_PAIR_S(SIGN)) \
    X(DOUBLE, WF_PAIR_S_NO_TYPE | WF_PAIR_S_BASIC | BUSTER_WF_PAIR_S(SHORT) | BUSTER_WF_PAIR_S(SIGN)) \
    X(TAG, (WF_PAIR_S_NO_TYPE & ~BUSTER_WF_PAIR_S(LBRACE)) | WF_PAIR_S_ENDS | WF_PAIR_S_BASIC | WF_PAIR_S_SIZES) \
    X(RETURN, (WF_PAIR_S_ENDS & ~BUSTER_WF_PAIR_S(SEMI)) | BUSTER_WF_PAIR_S(LBRACE) | BUSTER_WF_PAIR_S(BINARY) | BUSTER_WF_PAIR_S(DOT)) \
    X(GOTO, WF_PAIR_S_ENDS | BUSTER_WF_PAIR_S(LBRACE) | BUSTER_WF_PAIR_S(BINARY) | BUSTER_WF_PAIR_S(DOT)) \
    /* `if x`: only the FREE `(` */ \
    X(HEADED, WF_PAIR_S_ANY) \
    X(JUMP, WF_PAIR_S_ANY & ~BUSTER_WF_PAIR_S(SEMI)) \
    /* `else` and `do` */ \
    X(BODY, (WF_PAIR_S_ENDS & ~BUSTER_WF_PAIR_S(SEMI)) | BUSTER_WF_PAIR_S(BINARY) | BUSTER_WF_PAIR_S(DOT) | BUSTER_WF_PAIR_S(ELSE))

#define BUSTER_WF_PAIR_LEFT_NAME(name, never) WF_PAIR_L_##name,
enum WfPairLeft : uint32_t
{
    BUSTER_WF_PAIR_LEFTS(BUSTER_WF_PAIR_LEFT_NAME) WF_PAIR_L_COUNT,
};
_Static_assert(WF_PAIR_L_COUNT == 32u, "a left class is five bits of a lookup, and the table is full");

// The relation by left class and by the right class's top two bits, a bit for each of its low three.
#define BUSTER_WF_PAIR_BYTE0(name, never) (uint8_t)(never),
#define BUSTER_WF_PAIR_BYTE1(name, never) (uint8_t)((never) >> 8),
#define BUSTER_WF_PAIR_BYTE2(name, never) (uint8_t)((never) >> 16),
#define BUSTER_WF_PAIR_BYTE3(name, never) (uint8_t)((never) >> 24),
static const uint8_t wf_pair_never[128] __attribute__((aligned(64))) = {
    BUSTER_WF_PAIR_LEFTS(BUSTER_WF_PAIR_BYTE0) BUSTER_WF_PAIR_LEFTS(BUSTER_WF_PAIR_BYTE1) BUSTER_WF_PAIR_LEFTS(BUSTER_WF_PAIR_BYTE2)
        BUSTER_WF_PAIR_LEFTS(BUSTER_WF_PAIR_BYTE3)
};

// Two names in a row are a type and what it declares. None follows a token that starts no declaration (`int a b`,
// `*a b`), which this bit marks, or a third name (`T a b`, `struct s a b`).
#define BUSTER_WF_PAIR_NO_DECL 0x80u
#define BUSTER_WF_PAIR_L(name) WF_PAIR_L_##name
#define BUSTER_WF_PAIR_LN(name) (WF_PAIR_L_##name | BUSTER_WF_PAIR_NO_DECL)
static const uint8_t wf_pair_left[128] __attribute__((aligned(64))) = {
    [WF_TOK_IDENT] = BUSTER_WF_PAIR_L(NAME),
    [WF_TOK_INT] = BUSTER_WF_PAIR_LN(CONSTANT),
    [WF_TOK_CHAR] = BUSTER_WF_PAIR_LN(CONSTANT),
    [WF_TOK_INT64] = BUSTER_WF_PAIR_LN(CONSTANT),
    [WF_TOK_FLOAT] = BUSTER_WF_PAIR_LN(CONSTANT),
    [WF_TOK_STR] = BUSTER_WF_PAIR_L(STRING),
    [WF_TOK_LPAREN] = BUSTER_WF_PAIR_L(LPAREN),
    [WF_TOK_RPAREN] = BUSTER_WF_PAIR_L(RPAREN),
    [WF_TOK_LBRACE] = BUSTER_WF_PAIR_L(LBRACE),
    [WF_TOK_LBRACKET] = BUSTER_WF_PAIR_LN(LBRACKET),
    [WF_TOK_RBRACKET] = BUSTER_WF_PAIR_L(RBRACKET),
    [WF_TOK_SEMI] = BUSTER_WF_PAIR_L(SEMI),
    [WF_TOK_COMMA] = BUSTER_WF_PAIR_L(COMMA),
    [WF_TOK_COLON] = BUSTER_WF_PAIR_L(COLON),
    [WF_TOK_QUESTION] = BUSTER_WF_PAIR_LN(QUESTION),
    [WF_TOK_DOT] = BUSTER_WF_PAIR_LN(DOT),
    [WF_TOK_ARROW] = BUSTER_WF_PAIR_LN(ARROW),
    [WF_TOK_BITNOT] = BUSTER_WF_PAIR_LN(OPERATOR),
    [WF_TOK_ASSIGN] = BUSTER_WF_PAIR_L(ASSIGN),
    [WF_TOK_ADD_ASSIGN ... WF_TOK_MINUS] = BUSTER_WF_PAIR_LN(OPERATOR),
    [WF_TOK_STAR] = BUSTER_WF_PAIR_LN(STAR),
    [WF_TOK_SLASH] = BUSTER_WF_PAIR_LN(OPERATOR),
    [WF_TOK_PERCENT] = BUSTER_WF_PAIR_LN(OPERATOR),
    [WF_TOK_LNOT] = BUSTER_WF_PAIR_LN(OPERATOR),
    [WF_TOK_DEC] = BUSTER_WF_PAIR_LN(INCDEC),
    [WF_TOK_INC] = BUSTER_WF_PAIR_LN(INCDEC),
    [WF_TOK_KW_FLOAT128] = BUSTER_WF_PAIR_LN(PLAIN),
    [WF_TOK_KW_VOID] = BUSTER_WF_PAIR_LN(PLAIN),
    [WF_TOK_KW_CHAR] = BUSTER_WF_PAIR_LN(CHAR),
    [WF_TOK_KW_SHORT] = BUSTER_WF_PAIR_LN(SHORT),
    [WF_TOK_KW_INT] = BUSTER_WF_PAIR_LN(INT),
    [WF_TOK_KW_LONG] = BUSTER_WF_PAIR_LN(LONG),
    [WF_TOK_KW_UNSIGNED] = BUSTER_WF_PAIR_LN(SIGN),
    [WF_TOK_KW_SIGNED] = BUSTER_WF_PAIR_LN(SIGN),
    [WF_TOK_KW_STRUCT] = BUSTER_WF_PAIR_L(TAG),
    [WF_TOK_KW_UNION] = BUSTER_WF_PAIR_L(TAG),
    [WF_TOK_KW_ENUM] = BUSTER_WF_PAIR_L(TAG),
    [WF_TOK_KW_RETURN] = BUSTER_WF_PAIR_LN(RETURN),
    [WF_TOK_KW_IF] = BUSTER_WF_PAIR_L(HEADED),
    [WF_TOK_KW_ELSE] = BUSTER_WF_PAIR_L(BODY),
    [WF_TOK_KW_WHILE] = BUSTER_WF_PAIR_L(HEADED),
    [WF_TOK_KW_FOR] = BUSTER_WF_PAIR_L(HEADED),
    [WF_TOK_KW_DO] = BUSTER_WF_PAIR_L(BODY),
    [WF_TOK_KW_BREAK] = BUSTER_WF_PAIR_L(JUMP),
    [WF_TOK_KW_CONTINUE] = BUSTER_WF_PAIR_L(JUMP),
    [WF_TOK_KW_SWITCH] = BUSTER_WF_PAIR_L(HEADED),
    [WF_TOK_KW_CASE] = BUSTER_WF_PAIR_LN(OPERATOR),
    [WF_TOK_KW_SIZEOF] = BUSTER_WF_PAIR_LN(OPERATOR),
    [WF_TOK_KW_GOTO] = BUSTER_WF_PAIR_LN(GOTO),
    [WF_TOK_KW_BOOL] = BUSTER_WF_PAIR_LN(PLAIN),
    [WF_TOK_KW_FLOAT] = BUSTER_WF_PAIR_LN(PLAIN),
    [WF_TOK_KW_DOUBLE] = BUSTER_WF_PAIR_LN(DOUBLE),
    [WF_TOK_KW_INT128] = BUSTER_WF_PAIR_LN(CHAR),
};

// A right class's low three bits, and its top two where a left class's bits end.
#define BUSTER_WF_PAIR_R(name) ((WF_PAIR_R_##name & 7u) | ((WF_PAIR_R_##name >> 3) << 5))
static const uint8_t wf_pair_right[128] __attribute__((aligned(64))) = {
    [WF_TOK_IDENT] = BUSTER_WF_PAIR_R(WORD),
    [WF_TOK_INT] = BUSTER_WF_PAIR_R(VALUE),
    [WF_TOK_STR] = BUSTER_WF_PAIR_R(STRING),
    [WF_TOK_CHAR] = BUSTER_WF_PAIR_R(VALUE),
    [WF_TOK_INT64] = BUSTER_WF_PAIR_R(VALUE),
    [WF_TOK_FLOAT] = BUSTER_WF_PAIR_R(VALUE),
    [WF_TOK_RPAREN] = BUSTER_WF_PAIR_R(RPAREN),
    [WF_TOK_LBRACE] = BUSTER_WF_PAIR_R(LBRACE),
    [WF_TOK_RBRACE] = BUSTER_WF_PAIR_R(RBRACE),
    [WF_TOK_LBRACKET] = BUSTER_WF_PAIR_R(OPEN),
    [WF_TOK_RBRACKET] = BUSTER_WF_PAIR_R(RBRACKET),
    [WF_TOK_SEMI] = BUSTER_WF_PAIR_R(SEMI),
    [WF_TOK_COMMA] = BUSTER_WF_PAIR_R(COMMA),
    [WF_TOK_COLON] = BUSTER_WF_PAIR_R(COLON),
    [WF_TOK_QUESTION] = BUSTER_WF_PAIR_R(BINARY),
    [WF_TOK_DOT] = BUSTER_WF_PAIR_R(DOT),
    [WF_TOK_ARROW] = BUSTER_WF_PAIR_R(BINARY),
    [WF_TOK_BITNOT] = BUSTER_WF_PAIR_R(VALUE),
    [WF_TOK_ASSIGN ... WF_TOK_LOR] = BUSTER_WF_PAIR_R(BINARY),
    [WF_TOK_LAND] = BUSTER_WF_PAIR_R(PREFIX),
    [WF_TOK_BITOR] = BUSTER_WF_PAIR_R(BINARY),
    [WF_TOK_BITXOR] = BUSTER_WF_PAIR_R(BINARY),
    [WF_TOK_AMP] = BUSTER_WF_PAIR_R(PREFIX),
    [WF_TOK_EQ ... WF_TOK_SHR] = BUSTER_WF_PAIR_R(BINARY),
    [WF_TOK_PLUS] = BUSTER_WF_PAIR_R(PREFIX),
    [WF_TOK_MINUS] = BUSTER_WF_PAIR_R(PREFIX),
    [WF_TOK_STAR] = BUSTER_WF_PAIR_R(OPEN),
    [WF_TOK_SLASH] = BUSTER_WF_PAIR_R(BINARY),
    [WF_TOK_PERCENT] = BUSTER_WF_PAIR_R(BINARY),
    [WF_TOK_LNOT] = BUSTER_WF_PAIR_R(VALUE),
    [WF_TOK_DEC] = BUSTER_WF_PAIR_R(PREFIX),
    [WF_TOK_INC] = BUSTER_WF_PAIR_R(PREFIX),
    [WF_TOK_KW_FLOAT128] = BUSTER_WF_PAIR_R(FLOAT128),
    [WF_TOK_KW_VOID] = BUSTER_WF_PAIR_R(PLAIN),
    [WF_TOK_KW_CHAR] = BUSTER_WF_PAIR_R(CHAR),
    [WF_TOK_KW_SHORT] = BUSTER_WF_PAIR_R(SHORT),
    [WF_TOK_KW_INT] = BUSTER_WF_PAIR_R(INT),
    [WF_TOK_KW_LONG] = BUSTER_WF_PAIR_R(LONG),
    [WF_TOK_KW_UNSIGNED] = BUSTER_WF_PAIR_R(SIGN),
    [WF_TOK_KW_SIGNED] = BUSTER_WF_PAIR_R(SIGN),
    [WF_TOK_KW_STRUCT] = BUSTER_WF_PAIR_R(PLAIN),
    [WF_TOK_KW_UNION] = BUSTER_WF_PAIR_R(PLAIN),
    [WF_TOK_KW_ENUM] = BUSTER_WF_PAIR_R(PLAIN),
    [WF_TOK_KW_TYPEDEF ... WF_TOK_KW_RESTRICT] = BUSTER_WF_PAIR_R(WORD),
    [WF_TOK_KW_RETURN] = BUSTER_WF_PAIR_R(STMT),
    [WF_TOK_KW_IF] = BUSTER_WF_PAIR_R(STMT),
    [WF_TOK_KW_ELSE] = BUSTER_WF_PAIR_R(ELSE),
    [WF_TOK_KW_WHILE ... WF_TOK_KW_CASE] = BUSTER_WF_PAIR_R(STMT),
    [WF_TOK_KW_DEFAULT] = BUSTER_WF_PAIR_R(DEFAULT),
    [WF_TOK_KW_SIZEOF] = BUSTER_WF_PAIR_R(OPERAND),
    [WF_TOK_KW_GOTO] = BUSTER_WF_PAIR_R(STMT),
    [WF_TOK_KW_BOOL] = BUSTER_WF_PAIR_R(PLAIN),
    [WF_TOK_KW_FLOAT] = BUSTER_WF_PAIR_R(PLAIN),
    [WF_TOK_KW_DOUBLE] = BUSTER_WF_PAIR_R(DOUBLE),
    [WF_TOK_KW_AUTO] = BUSTER_WF_PAIR_R(WORD),
    [WF_TOK_KW_REGISTER] = BUSTER_WF_PAIR_R(WORD),
    [WF_TOK_KW_ALIGNOF] = BUSTER_WF_PAIR_R(OPERAND),
    [WF_TOK_KW_GENERIC] = BUSTER_WF_PAIR_R(OPERAND),
    [WF_TOK_KW_STATIC_ASSERT] = BUSTER_WF_PAIR_R(STMT),
    [WF_TOK_KW_EXTENSION] = BUSTER_WF_PAIR_R(WORD),
    [WF_TOK_KW_ASM] = BUSTER_WF_PAIR_R(WORD),
    [WF_TOK_KW_INT128] = BUSTER_WF_PAIR_R(CHAR),
    [WF_TOK_KW_COMPLEX ... WF_TOK_KW_ALIGNAS] = BUSTER_WF_PAIR_R(WORD),
    [WF_TOK_KW_TYPEOF] = BUSTER_WF_PAIR_R(PLAIN),
    [WF_TOK_KW_BUILTIN_VA_START ... WF_TOK_KW_BUILTIN_BSWAP64] = BUSTER_WF_PAIR_R(OPERAND),
};

// The tokens which the next one never follows: bit j for vk's token j and vn's, vn being the 64 tokens one past vk's.
// *io_before carries whether a pair of names may start the next 64 tokens.
static inline __attribute__((always_inline)) uint64_t wf_pair_scan(__m512i vk, __m512i vn, uint64_t* io_before)
{
    const __m512i v128 = _mm512_set1_epi8((char)0x80);
    const __m512i v_id = _mm512_set1_epi8(WF_TOK_IDENT);
    const __m512i v_bits = _mm512_set1_epi64((long long)UINT64_C(0x8040201008040201));
    const __m512i left = _mm512_maskz_permutex2var_epi8(_mm512_testn_epi8_mask(vk, v128), _mm512_load_si512(wf_pair_left), vk,
                                                        _mm512_load_si512(wf_pair_left + 64));
    const __m512i right = _mm512_maskz_permutex2var_epi8(_mm512_testn_epi8_mask(vn, v128), _mm512_load_si512(wf_pair_right), vn,
                                                         _mm512_load_si512(wf_pair_right + 64));
    const __m512i cell = _mm512_ternarylogic_epi64(left, right, _mm512_set1_epi8(0x60), 0xf8); // left | right & 0x60
    const __m512i never = _mm512_permutex2var_epi8(_mm512_load_si512(wf_pair_never), cell, _mm512_load_si512(wf_pair_never + 64));
    const uint64_t names = (uint64_t)_mm512_mask_cmpeq_epi8_mask(_mm512_cmpeq_epi8_mask(vk, v_id), vn, v_id);
    const uint64_t no_type = (uint64_t)_mm512_movepi8_mask(left) | names;
    const __m512i right_bit = _mm512_shuffle_epi8(v_bits, right);
    // The set's four bytes, by the right class's top two bits: the only bits of the shifted index that vary in eight.
    const __m512i after_extension = _mm512_permutexvar_epi8(_mm512_srli_epi16(right, 5), _mm512_set1_epi64((long long)(uint64_t)(uint32_t)BUSTER_WF_PAIR_AFTER_EXTENSION));
    const uint64_t extension = (uint64_t)_mm512_mask_test_epi8_mask(_mm512_cmpeq_epi8_mask(vk, _mm512_set1_epi8(WF_TOK_KW_EXTENSION)), after_extension, right_bit);
    const uint64_t result = (uint64_t)_mm512_test_epi8_mask(never, right_bit) | extension | (names & ((no_type << 1) | *io_before));
    *io_before = no_type >> 63;
    return result;
}

// Copies the spelling of the tile's token p to dst (cap bytes and a NUL).
BUSTER_WF_COLD
static void wf_tile_tok_text_cold(const WfEngine* eng, uint32_t p, uint8_t* dst, uint32_t cap)
{
    const uint8_t k = eng->tile->kind[p];
    uint32_t n = 0u;
    if (k == WF_TOK_STR)
    {
        memcpy(dst, "\"...\"", 5u);
        n = 5u;
    }
    else
    {
        const WfPpTok t = {
            .kind = k,
            .len = 1u,
            .data = eng->tile->data[p],
        };
        n = wf_pp_spell_tok_cold(eng, &t, dst, cap);
    }
    dst[n < cap ? n : cap] = 0u;
}

// The byte after the line splice at `at` (a backslash, any blanks and a newline), or `at` where there is none.
BUSTER_WF_COLD
static const uint8_t* wf_after_splice_cold(const uint8_t* at)
{
    const uint8_t* result = at;
    if (*at == '\\')
    {
        const uint8_t* end = at + 1u;
        while (*end == ' ' || *end == '\t' || *end == '\v' || *end == '\f' || *end == '\r')
        {
            end += 1u;
        }
        result = *end == '\n' ? end + 1u : at;
    }
    return result;
}

// Where the next preprocessing token at or after `at` begins: past blanks, comments and line splices.
BUSTER_WF_COLD
static const uint8_t* wf_skip_blank_cold(const uint8_t* at)
{
    bool blank = true;
    while (blank)
    {
        const uint8_t* const spliced = wf_after_splice_cold(at);
        if (spliced != at)
        {
            at = spliced;
        }
        else if (*at == ' ' || (*at >= '\t' && *at <= '\r'))
        {
            at += 1u;
        }
        else if (at[0] == '/' && at[1] == '/')
        {
            while (*at != 0u && *at != '\n')
            {
                const uint8_t* const next = wf_after_splice_cold(at);
                at = next != at ? next : at + 1u;
            }
        }
        else if (at[0] == '/' && at[1] == '*')
        {
            at += 2u;
            bool open = true;
            while (open && *at != 0u)
            {
                if (*at == '*')
                {
                    const uint8_t* slash = at + 1u;
                    while (wf_after_splice_cold(slash) != slash)
                    {
                        slash = wf_after_splice_cold(slash);
                    }
                    open = *slash != '/';
                    at = open ? at + 1u : slash + 1u;
                }
                else
                {
                    at += 1u;
                }
            }
        }
        else
        {
            blank = false;
        }
    }
    return at;
}

static inline bool wf_is_name_byte(uint8_t c)
{
    return c == '_' || c == '$' || c >= 128u || (c >= '0' && c <= '9') || ((c | 32u) >= 'a' && (c | 32u) <= 'z');
}

// The length of the source's text at `at` that is the tile's token i, or 0 when it is something else. A constant matches
// any constant of its sort: the tile keeps its value, not its spelling.
BUSTER_WF_COLD
static uint32_t wf_source_tok_len_cold(const WfEngine* eng, const uint8_t* at, uint32_t i)
{
    uint32_t n = 0u;
    const uint8_t k = eng->tile->kind[i];
    if (k == WF_TOK_INT || k == WF_TOK_INT64 || k == WF_TOK_FLOAT)
    {
        if ((at[0] >= '0' && at[0] <= '9') || (at[0] == '.' && at[1] >= '0' && at[1] <= '9'))
        {
            n = 1u;
            while (wf_is_name_byte(at[n]) || at[n] == '.' || at[n] == '\'' ||
                   ((at[n] == '+' || at[n] == '-') && ((at[n - 1u] | 32u) == 'e' || (at[n - 1u] | 32u) == 'p')))
            {
                n += 1u;
            }
        }
    }
    else if (k == WF_TOK_STR || k == WF_TOK_CHAR)
    {
        uint32_t open = 0u;
        while (open < 2u && (at[open] == 'u' || at[open] == 'U' || at[open] == 'L' || at[open] == '8'))
        {
            open += 1u;
        }
        const uint8_t quote = at[open];
        if (quote == (k == WF_TOK_STR ? '"' : '\''))
        {
            uint32_t end = open + 1u;
            while (at[end] != 0u && at[end] != '\n' && at[end] != quote)
            {
                end += at[end] == '\\' && at[end + 1u] != 0u ? 2u : 1u;
            }
            n = at[end] == quote ? end + 1u : 0u;
        }
    }
    else
    {
        uint8_t spelling[257];
        wf_tile_tok_text_cold(eng, i, spelling, 256u);
        const uint32_t len = (uint32_t)strlen((const char*)spelling);
        if (len != 0u && strncmp((const char*)at, (const char*)spelling, len) == 0 &&
            !(wf_is_name_byte(spelling[0]) && wf_is_name_byte(at[len])))
        {
            n = len;
        }
    }
    return n;
}

// The line of the unit's own text that holds the tile's token p (at the end of the unit, the token before it), or 0 when
// it is not known. Only a punctuator's data is its place in the text, so this reads the source on from the nearest one
// before p, or from the unit's start, and gives up where the text is not the tokens: a macro, a header or a directive.
BUSTER_WF_COLD
static uint32_t wf_tile_tok_line_cold(const WfEngine* eng, uint32_t p)
{
    static const char* const punct = "(){}[];,:?.";
    uint32_t result = 0u;
    const WfTile* const tile = eng->tile;
    const uint32_t start = eng->unit_text_start;
    const uint32_t low = p < 64u ? 0u : p - 64u;
    uint32_t first = 0u;
    uint32_t off = start;
    const uint8_t* found = NULL;
    bool searching = true;
    for (uint32_t q = p; searching && q > low; q -= 1u)
    {
        const uint8_t k = tile->kind[q - 1u];
        const uint32_t d = tile->data[q - 1u];
        if (k >= WF_TOK_LPAREN && k <= WF_TOK_DOT && d >= start && d < eng->src_arena_cap &&
            eng->src[d] == (uint8_t)punct[k - WF_TOK_LPAREN])
        {
            searching = false;
            first = q;
            off = d;
            found = eng->src + d;
        }
    }
    if (!searching || low == 0u)
    {
        const uint8_t* at = eng->src + off + (searching ? 0u : 1u);
        const uint32_t end = tile->kind[p] == WF_TOK_EOF ? p : p + 1u;
        bool same = true;
        for (uint32_t i = first; same && i < end; i += 1u)
        {
            at = wf_skip_blank_cold(at);
            const uint32_t n = wf_source_tok_len_cold(eng, at, i);
            same = n != 0u;
            found = at;
            at += n;
        }
        const uint8_t* const text = eng->src + start;
        if (same && found != NULL && memchr(text, 0, (size_t)(found - text)) == NULL)
        {
            result = 1u;
            for (const uint8_t* c = text; c < found; c += 1u)
            {
                result += *c == '\n' ? 1u : 0u;
            }
        }
    }
    return result;
}

// Fails with the line where it is known, `what`, and the spelling of the token before p.
BUSTER_WF_COLD
static void wf_fail_after_cold(WfEngine* eng, uint32_t p, const char* what)
{
    if (!eng->failed)
    {
        uint8_t a[65] = { 0u };
        const uint32_t line = wf_tile_tok_line_cold(eng, p);
        if (p > 0u)
        {
            wf_tile_tok_text_cold(eng, p - 1u, a, 64u);
        }
        uint32_t n = 0u;
        if (line != 0u)
        {
            n = (uint32_t)snprintf(eng->fail_text, sizeof(eng->fail_text), "line %u: ", line);
        }
        snprintf(eng->fail_text + n, sizeof(eng->fail_text) - n, p > 0u ? "%s after '%s'" : "%s", what, (const char*)a);
        wf_fail_cold(eng, eng->fail_text);
    }
}

// Fails with `unexpected 'B' after 'A'`, for the tile's tokens p and p - 1.
BUSTER_WF_PRESERVE_COLD
static void wf_fail_unexpected_cold(WfEngine* eng, uint32_t p)
{
    char what[96] = "unexpected end";
    if (eng->tile->kind[p] != WF_TOK_EOF)
    {
        uint8_t b[65] = { 0u };
        wf_tile_tok_text_cold(eng, p, b, 64u);
        snprintf(what, sizeof(what), "unexpected '%s'", (const char*)b);
    }
    wf_fail_after_cold(eng, p, what);
}

// Whether a `{` at p + 1 follows a type keyword inside a C23 enum fixed-underlying-type header
// `enum [attrs] [tag] : specifier-qualifier-list {`. Only called on the cold error path.
BUSTER_WF_COLD
static bool wf_pair_is_enum_under_lbrace_cold(const WfTile* tile, uint32_t p)
{
    const uint8_t* const kinds = tile->kind;
    const uint8_t a = kinds[p];
    const bool is_type_kw = (a >= WF_TOK_KW_VOID && a <= WF_TOK_KW_SIGNED) ||
                            a == WF_TOK_KW_BOOL || a == WF_TOK_KW_FLOAT || a == WF_TOK_KW_DOUBLE ||
                            a == WF_TOK_KW_FLOAT128 || a == WF_TOK_KW_INT128;
    bool result = false;
    if (is_type_kw && p > 1u)
    {
        uint32_t q = p;
        uint32_t paren = 0u;
        bool scanning = true;
        bool saw_colon = false;
        while (scanning && q > 0u)
        {
            const uint8_t k = kinds[q];
            if (k == WF_TOK_RPAREN)
            {
                paren += 1u;
                q -= 1u;
            }
            else if (paren != 0u)
            {
                if (k == WF_TOK_LPAREN)
                {
                    paren -= 1u;
                }
                q -= 1u;
            }
            else if (k == WF_TOK_COLON)
            {
                saw_colon = true;
                scanning = false;
            }
            else if ((k >= WF_TOK_KW_VOID && k <= WF_TOK_KW_SIGNED) ||
                     (k >= WF_TOK_KW_TYPEDEF && k <= WF_TOK_KW_RESTRICT) ||
                     k == WF_TOK_IDENT || k == WF_TOK_KW_BOOL || k == WF_TOK_KW_FLOAT || k == WF_TOK_KW_DOUBLE ||
                     k == WF_TOK_KW_FLOAT128 || k == WF_TOK_KW_INT128 || k == WF_TOK_KW_COMPLEX ||
                     k == WF_TOK_KW_TYPEOF || k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS ||
                     k == WF_TOK_KW_EXTENSION || k == WF_TOK_KW_AUTO || k == WF_TOK_KW_REGISTER ||
                     k == WF_TOK_KW_INLINE || k == WF_TOK_KW_NORETURN || k == WF_TOK_KW_THREAD_LOCAL)
            {
                q -= 1u;
            }
            else
            {
                scanning = false;
            }
        }
        if (saw_colon && q > 0u)
        {
            uint32_t before = q - 1u;
            if (kinds[before] == WF_TOK_IDENT && before > 0u)
            {
                before -= 1u;
            }
            while (before > 0u && kinds[before] == WF_TOK_RPAREN)
            {
                uint32_t depth = 1u;
                before -= 1u;
                while (before > 0u && depth != 0u)
                {
                    if (kinds[before] == WF_TOK_RPAREN)
                    {
                        depth += 1u;
                    }
                    else if (kinds[before] == WF_TOK_LPAREN)
                    {
                        depth -= 1u;
                    }
                    before -= 1u;
                }
                if (kinds[before] == WF_TOK_KW_ATTRIBUTE && before > 0u)
                {
                    before -= 1u;
                }
                else
                {
                    break;
                }
            }
            result = kinds[before] == WF_TOK_KW_ENUM;
        }
    }
    return result;
}

// Whether the pair at p and p + 1 is one of the valid ones that the scan reports: an empty item of an attribute's list,
// `__attribute__((a,))` or `((__extension__))`, one of the others after `__extension__` (#6422), or a C23 enum
// fixed-underlying-type header `enum [tag] : type {` (#6770).
BUSTER_WF_COLD
static bool wf_pair_loose_cold(const WfTile* tile, uint32_t p)
{
    const uint8_t* const kinds = tile->kind;
    const uint8_t a = kinds[p];
    const uint8_t b = kinds[p + 1u];
    bool result = (a == WF_TOK_KW_ENUM && b == WF_TOK_COLON) ||
                  (b == WF_TOK_LBRACE && wf_pair_is_enum_under_lbrace_cold(tile, p)) ||
                  (a == WF_TOK_KW_EXTENSION && (b == WF_TOK_KW_STATIC_ASSERT || b == WF_TOK_STAR ||
                                                (b == WF_TOK_SEMI && tile->brace_depth[p] == 0u && tile->paren_depth[p] == 0u)));
    if ((a == WF_TOK_LPAREN || a == WF_TOK_COMMA || a == WF_TOK_KW_EXTENSION) && (b == WF_TOK_COMMA || b == WF_TOK_RPAREN))
    {
        // Out through the parentheses around p, to one that `__attribute__` opens.
        uint32_t closed = 0u;
        bool searching = true;
        for (uint32_t q = p + 1u; searching && q > 1u; q -= 1u)
        {
            const uint8_t k = kinds[q - 1u];
            if (k == WF_TOK_RPAREN)
            {
                closed += 1u;
            }
            else if (k == WF_TOK_LPAREN && closed != 0u)
            {
                closed -= 1u;
            }
            else if (k == WF_TOK_LPAREN)
            {
                result = kinds[q - 2u] == WF_TOK_KW_ATTRIBUTE;
                searching = !result;
            }
            else if (k == WF_TOK_SEMI || k == WF_TOK_LBRACE || k == WF_TOK_RBRACE)
            {
                searching = false;
            }
        }
    }
    return result;
}

BUSTER_WF_COLD static void wf_fail_pp_numbers_range_cold(WfEngine* eng, uint32_t start, uint32_t end);

// Reports the first broken pair of the tile's count tokens, if any is broken, and empties the tile so that nothing
// lowers it.
BUSTER_WF_COLD
static void wf_pair_fail_cold(WfEngine* eng, uint32_t count)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint64_t before = 0u;
    bool found = false;
    for (uint32_t i = 0u; !found && i < count; i += 64u)
    {
        const uint32_t rem = count - i;
        const __mmask64 k_used = rem >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << rem) - 1u;
        const __mmask64 n_used = rem > 64u ? ~UINT64_C(0) : (UINT64_C(1) << (rem - 1u)) - 1u;
        uint64_t bad = wf_pair_scan(_mm512_maskz_loadu_epi8(k_used, kinds + i), _mm512_maskz_loadu_epi8(n_used, kinds + i + 1u), &before);
        while (!found && bad != 0u)
        {
            const uint32_t p = i + (uint32_t)__builtin_ctzll(bad);
            bad &= bad - 1u;
            if (!wf_pair_loose_cold(eng->tile, p))
            {
                found = true;
                // `1e+;` is a malformed number before it is a broken pair.
                wf_fail_pp_numbers_range_cold(eng, 0u, p + 1u);
                wf_fail_unexpected_cold(eng, p + 1u);
            }
        }
    }
    if (found)
    {
        eng->tile->count = 0u;
    }
}
