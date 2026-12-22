// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Neighbouring tokens that no C program holds (#5836). Included by c_wavefront_lower.c.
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

// A set of the token kinds below 128 is two words, its LO and its HI half. Later kinds (some builtins, the pragmas) are
// in no set: they may stand anywhere.
#define BUSTER_WF_TS(k) (UINT64_C(1) << ((k) & 63u))
#define BUSTER_WF_TS_RANGE(a, b) (((BUSTER_WF_TS((b) - (a)) << 1) - 1u) << ((a) & 63u))

enum WfTokSetLo : uint64_t
{
    WF_TS_NAME = BUSTER_WF_TS(WF_TOK_IDENT),
    WF_TS_STRING = BUSTER_WF_TS(WF_TOK_STR),
    WF_TS_LITERAL = BUSTER_WF_TS(WF_TOK_INT) | BUSTER_WF_TS(WF_TOK_CHAR) | BUSTER_WF_TS(WF_TOK_INT64) | BUSTER_WF_TS(WF_TOK_FLOAT),
    WF_TS_LPAREN = BUSTER_WF_TS(WF_TOK_LPAREN),
    WF_TS_RPAREN = BUSTER_WF_TS(WF_TOK_RPAREN),
    WF_TS_LBRACE = BUSTER_WF_TS(WF_TOK_LBRACE),
    WF_TS_RBRACE = BUSTER_WF_TS(WF_TOK_RBRACE),
    WF_TS_LBRACKET = BUSTER_WF_TS(WF_TOK_LBRACKET),
    WF_TS_RBRACKET = BUSTER_WF_TS(WF_TOK_RBRACKET),
    WF_TS_SEMI = BUSTER_WF_TS(WF_TOK_SEMI),
    WF_TS_COMMA = BUSTER_WF_TS(WF_TOK_COMMA),
    WF_TS_COLON = BUSTER_WF_TS(WF_TOK_COLON),
    WF_TS_QUESTION = BUSTER_WF_TS(WF_TOK_QUESTION),
    WF_TS_DOT = BUSTER_WF_TS(WF_TOK_DOT),
    WF_TS_ASSIGN = BUSTER_WF_TS(WF_TOK_ASSIGN),
    WF_TS_STAR = BUSTER_WF_TS(WF_TOK_STAR),
    WF_TS_NOT = BUSTER_WF_TS(WF_TOK_BITNOT) | BUSTER_WF_TS(WF_TOK_LNOT),
    WF_TS_INCDEC = BUSTER_WF_TS(WF_TOK_INC) | BUSTER_WF_TS(WF_TOK_DEC),
    // `&&label` is GNU's address of a label.
    WF_TS_PREFIX = WF_TS_NOT | BUSTER_WF_TS(WF_TOK_LAND) | BUSTER_WF_TS(WF_TOK_AMP) | BUSTER_WF_TS(WF_TOK_PLUS) | BUSTER_WF_TS(WF_TOK_MINUS),
    // The operators that are only ever binary.
    WF_TS_BINARY = (BUSTER_WF_TS_RANGE(WF_TOK_ASSIGN, WF_TOK_BITXOR) & ~BUSTER_WF_TS(WF_TOK_LAND)) |
                   BUSTER_WF_TS_RANGE(WF_TOK_EQ, WF_TOK_SHR) | BUSTER_WF_TS(WF_TOK_SLASH) | BUSTER_WF_TS(WF_TOK_PERCENT) |
                   BUSTER_WF_TS(WF_TOK_ARROW),
    // An operand follows each. `*` is not here, since `int *` ends a type name.
    WF_TS_NEEDS = WF_TS_BINARY | WF_TS_PREFIX,
};

enum WfTokSetHi : uint64_t
{
    WF_TS_SHORT = BUSTER_WF_TS(WF_TOK_KW_SHORT),
    WF_TS_LONG = BUSTER_WF_TS(WF_TOK_KW_LONG),
    WF_TS_SIGN = BUSTER_WF_TS(WF_TOK_KW_UNSIGNED) | BUSTER_WF_TS(WF_TOK_KW_SIGNED),
    WF_TS_SIZES = WF_TS_SHORT | WF_TS_LONG | WF_TS_SIGN,
    WF_TS_CHAR = BUSTER_WF_TS(WF_TOK_KW_CHAR),
    WF_TS_DOUBLE = BUSTER_WF_TS(WF_TOK_KW_DOUBLE),
    WF_TS_INT128 = BUSTER_WF_TS(WF_TOK_KW_INT128),
    // The types that take none of `short`, `long`, `signed` and `unsigned`.
    WF_TS_PLAIN = BUSTER_WF_TS(WF_TOK_KW_VOID) | BUSTER_WF_TS(WF_TOK_KW_BOOL) | BUSTER_WF_TS(WF_TOK_KW_FLOAT) |
                  BUSTER_WF_TS(WF_TOK_KW_FLOAT128) | BUSTER_WF_TS(WF_TOK_KW_STRUCT) | BUSTER_WF_TS(WF_TOK_KW_UNION) |
                  BUSTER_WF_TS(WF_TOK_KW_ENUM) | BUSTER_WF_TS(WF_TOK_KW_TYPEOF),
    WF_TS_BASIC = BUSTER_WF_TS(WF_TOK_KW_VOID) | BUSTER_WF_TS(WF_TOK_KW_CHAR) | BUSTER_WF_TS(WF_TOK_KW_INT) | BUSTER_WF_TS(WF_TOK_KW_BOOL) |
                  BUSTER_WF_TS(WF_TOK_KW_FLOAT) | BUSTER_WF_TS(WF_TOK_KW_DOUBLE) | BUSTER_WF_TS(WF_TOK_KW_INT128),
    WF_TS_FLOAT128 = BUSTER_WF_TS(WF_TOK_KW_FLOAT128),
    WF_TS_TYPE = WF_TS_BASIC | WF_TS_SIZES | WF_TS_FLOAT128,
    WF_TS_TAG = BUSTER_WF_TS(WF_TOK_KW_STRUCT) | BUSTER_WF_TS(WF_TOK_KW_UNION) | BUSTER_WF_TS(WF_TOK_KW_ENUM),
    WF_TS_TYPEOF = BUSTER_WF_TS(WF_TOK_KW_TYPEOF),
    WF_TS_ELSE = BUSTER_WF_TS(WF_TOK_KW_ELSE),
    WF_TS_DO = BUSTER_WF_TS(WF_TOK_KW_DO),
    WF_TS_RETURN = BUSTER_WF_TS(WF_TOK_KW_RETURN),
    WF_TS_GOTO = BUSTER_WF_TS(WF_TOK_KW_GOTO),
    WF_TS_CASE = BUSTER_WF_TS(WF_TOK_KW_CASE),
    WF_TS_DEFAULT = BUSTER_WF_TS(WF_TOK_KW_DEFAULT),
    WF_TS_SIZEOF = BUSTER_WF_TS(WF_TOK_KW_SIZEOF),
    WF_TS_JUMP = BUSTER_WF_TS(WF_TOK_KW_BREAK) | BUSTER_WF_TS(WF_TOK_KW_CONTINUE),
    // The statements that start with a parenthesis.
    WF_TS_HEADED = BUSTER_WF_TS(WF_TOK_KW_IF) | BUSTER_WF_TS(WF_TOK_KW_WHILE) | BUSTER_WF_TS(WF_TOK_KW_FOR) | BUSTER_WF_TS(WF_TOK_KW_SWITCH),
    WF_TS_BODY = WF_TS_ELSE | WF_TS_DO | WF_TS_RETURN | WF_TS_JUMP,
    WF_TS_STMT = WF_TS_HEADED | WF_TS_BODY | WF_TS_CASE | WF_TS_GOTO | BUSTER_WF_TS(WF_TOK_KW_STATIC_ASSERT),
    // The keywords that start an operand.
    WF_TS_OPERAND = WF_TS_SIZEOF | BUSTER_WF_TS(WF_TOK_KW_ALIGNOF) | BUSTER_WF_TS(WF_TOK_KW_GENERIC) |
                    BUSTER_WF_TS_RANGE(WF_TOK_KW_BUILTIN_VA_START, WF_TOK_KW_BUILTIN_BSWAP64),
    // Every keyword but `__attribute__`, which may follow a bit-field's width.
    WF_TS_KEYWORD = ~BUSTER_WF_TS(WF_TOK_KW_ATTRIBUTE),
    // Nothing that ends an operand, a list or a statement follows these.
    WF_TS_OPEN = WF_TS_SIZEOF | WF_TS_CASE | WF_TS_TAG | WF_TS_HEADED | WF_TS_GOTO,
};
_Static_assert(WF_TOK_INC < 64u && WF_TOK_KW_BASE == 64u && WF_TOK_KW_BUILTIN_BSWAP64 == 127u, "the keywords are the HI half");

// The rules: no token of a right set (R) stands just after one of the left set (L).
enum WfPairRuleSet : uint64_t
{
    // `1 x`, `"a" 1`, `1 int`
    WF_PR0_L_LO = WF_TS_LITERAL | WF_TS_STRING,
    WF_PR0_L_HI = 0u,
    WF_PR0_R_LO = WF_TS_NAME | WF_TS_LITERAL | WF_TS_LBRACE | WF_TS_NOT,
    WF_PR0_R_HI = WF_TS_KEYWORD,
    // `x 1`, `x "a"`, `x !y`
    WF_PR1_L_LO = WF_TS_LITERAL | WF_TS_NAME,
    WF_PR1_L_HI = 0u,
    WF_PR1_R_LO = WF_TS_STRING | WF_TS_LITERAL | WF_TS_NOT,
    WF_PR1_R_HI = 0u,
    // `x return`, `T long`, `a[1] sizeof`
    WF_PR2_L_LO = WF_TS_NAME | WF_TS_RBRACKET,
    WF_PR2_L_HI = 0u,
    WF_PR2_R_LO = 0u,
    WF_PR2_R_HI = WF_TS_SIZES | WF_TS_STMT | WF_TS_DEFAULT | WF_TS_OPERAND,
    // `x++ return`, `= return`, `( if`
    WF_PR3_L_LO = WF_TS_NEEDS | WF_TS_INCDEC | WF_TS_STAR | WF_TS_DOT | WF_TS_QUESTION | WF_TS_COMMA | WF_TS_LPAREN | WF_TS_LBRACKET,
    WF_PR3_L_HI = WF_TS_SIZEOF | WF_TS_CASE | WF_TS_TYPE | WF_TS_TAG,
    WF_PR3_R_LO = 0u,
    WF_PR3_R_HI = WF_TS_STMT,
    // `int float`, `T int`, `+ int`; glibc has `typedef __float128 _Float128;`
    WF_PR4_L_LO = WF_TS_NEEDS | WF_TS_INCDEC | WF_TS_DOT | WF_TS_QUESTION | WF_TS_RBRACKET | WF_TS_NAME,
    WF_PR4_L_HI = WF_TS_SIZEOF | WF_TS_CASE | WF_TS_BASIC | WF_TS_FLOAT128 | WF_TS_TAG,
    WF_PR4_R_LO = 0u,
    WF_PR4_R_HI = WF_TS_BASIC | WF_TS_TAG | WF_TS_TYPEOF,
    // `* /`, `( =`, `; ==`
    WF_PR5_L_LO = WF_TS_NEEDS | WF_TS_STAR | WF_TS_DOT | WF_TS_QUESTION | WF_TS_LPAREN | WF_TS_LBRACKET | WF_TS_LBRACE | WF_TS_COMMA |
                  WF_TS_SEMI | WF_TS_COLON,
    WF_PR5_L_HI = WF_TS_OPEN | WF_TS_TYPE | WF_TS_BODY,
    WF_PR5_R_LO = WF_TS_BINARY | WF_TS_QUESTION,
    WF_PR5_R_HI = 0u,
    // `3 *;`, `a, ;`
    WF_PR6_L_LO = WF_TS_NEEDS | WF_TS_STAR | WF_TS_DOT | WF_TS_QUESTION | WF_TS_LBRACKET | WF_TS_COMMA,
    WF_PR6_L_HI = WF_TS_OPEN,
    WF_PR6_R_LO = WF_TS_SEMI,
    WF_PR6_R_HI = 0u,
    // `a + }`, `int }`, `break }`
    WF_PR7_L_LO = WF_TS_NEEDS | WF_TS_STAR | WF_TS_DOT | WF_TS_QUESTION | WF_TS_LBRACKET | WF_TS_LPAREN,
    WF_PR7_L_HI = WF_TS_OPEN | WF_TS_TYPE | WF_TS_BODY,
    WF_PR7_R_LO = WF_TS_RBRACE,
    WF_PR7_R_HI = 0u,
    // `a + ]`; `[*]` and `[]` are valid
    WF_PR8_L_LO = WF_TS_NEEDS | WF_TS_DOT | WF_TS_QUESTION | WF_TS_LPAREN | WF_TS_LBRACE | WF_TS_COMMA | WF_TS_SEMI | WF_TS_COLON,
    WF_PR8_L_HI = WF_TS_OPEN | WF_TS_TYPE | WF_TS_BODY,
    WF_PR8_R_LO = WF_TS_RBRACKET,
    WF_PR8_R_HI = 0u,
    // `a + )`; `...)`, `int *)`, `;)` and asm's `:)` are valid
    WF_PR9_L_LO = WF_TS_NEEDS | WF_TS_QUESTION | WF_TS_LBRACKET | WF_TS_LBRACE,
    WF_PR9_L_HI = WF_TS_OPEN | WF_TS_BODY,
    WF_PR9_R_LO = WF_TS_RPAREN,
    WF_PR9_R_HI = 0u,
    // `a + ,`, `{ ,`, `case :`; `a ?: b` is valid
    WF_PR10_L_LO = WF_TS_NEEDS | WF_TS_DOT | WF_TS_LBRACKET | WF_TS_LBRACE | WF_TS_SEMI,
    WF_PR10_L_HI = WF_TS_OPEN | WF_TS_BODY,
    WF_PR10_R_LO = WF_TS_COLON | WF_TS_COMMA,
    WF_PR10_R_HI = 0u,
    // `= ...`, `; .`, `int .`
    WF_PR11_L_LO = WF_TS_NEEDS | WF_TS_STAR | WF_TS_QUESTION | WF_TS_SEMI | WF_TS_COLON,
    WF_PR11_L_HI = WF_TS_OPEN | WF_TS_TYPE | WF_TS_BODY,
    WF_PR11_R_LO = WF_TS_DOT,
    WF_PR11_R_HI = 0u,
    // `) else`, `{ else`
    WF_PR12_L_LO = WF_TS_RPAREN | WF_TS_LBRACE | WF_TS_COLON,
    WF_PR12_L_HI = WF_TS_ELSE | WF_TS_DO,
    WF_PR12_R_LO = 0u,
    WF_PR12_R_HI = WF_TS_ELSE,
    // `break x`, `if x`
    WF_PR13_L_LO = 0u,
    WF_PR13_L_HI = WF_TS_JUMP | WF_TS_HEADED,
    WF_PR13_R_LO = WF_TS_NAME | WF_TS_LITERAL | WF_TS_STRING | WF_TS_LBRACE | WF_TS_LBRACKET | WF_TS_PREFIX | WF_TS_INCDEC | WF_TS_STAR,
    WF_PR13_R_HI = WF_TS_KEYWORD,
    // `int 3`, `struct 3`, `int -`, `p->3`; `static 3` has no rule, since `int a[static 3]` is a parameter
    WF_PR14_L_LO = BUSTER_WF_TS(WF_TOK_ARROW),
    WF_PR14_L_HI = WF_TS_TYPE | WF_TS_TAG,
    WF_PR14_R_LO = WF_TS_LITERAL | WF_TS_STRING | WF_TS_PREFIX | WF_TS_INCDEC,
    WF_PR14_R_HI = WF_TS_OPERAND,
    // `return {`, `int {`; `= {` is valid
    WF_PR15_L_LO = (WF_TS_NEEDS & ~WF_TS_ASSIGN) | WF_TS_INCDEC | WF_TS_STAR | WF_TS_DOT | WF_TS_QUESTION | WF_TS_LBRACKET | WF_TS_LITERAL,
    WF_PR15_L_HI = WF_TS_SIZEOF | WF_TS_CASE | WF_TS_GOTO | WF_TS_RETURN | WF_TS_TYPE,
    WF_PR15_R_LO = WF_TS_LBRACE,
    WF_PR15_R_HI = 0u,
    // `unsigned float`, `long void`
    WF_PR16_L_LO = 0u,
    WF_PR16_L_HI = WF_TS_SIZES,
    WF_PR16_R_LO = 0u,
    WF_PR16_R_HI = WF_TS_PLAIN,
    // `float unsigned`, `double short`; `double long` is valid
    WF_PR17_L_LO = 0u,
    WF_PR17_L_HI = (WF_TS_PLAIN & ~WF_TS_TYPEOF) | WF_TS_DOUBLE,
    WF_PR17_R_LO = 0u,
    WF_PR17_R_HI = WF_TS_SHORT | WF_TS_SIGN,
    // `short double`; `long double` is valid
    WF_PR18_L_LO = 0u,
    WF_PR18_L_HI = WF_TS_SHORT | WF_TS_SIGN,
    WF_PR18_R_LO = 0u,
    WF_PR18_R_HI = WF_TS_DOUBLE,
    // `(a, )`: a loose rule, see wf_pair_loose_cold
    WF_PR19_L_LO = WF_TS_COMMA,
    WF_PR19_L_HI = 0u,
    WF_PR19_R_LO = WF_TS_RPAREN,
    WF_PR19_R_HI = 0u,
    // `signed unsigned`
    WF_PR20_L_LO = 0u,
    WF_PR20_L_HI = WF_TS_SIGN,
    WF_PR20_R_LO = 0u,
    WF_PR20_R_HI = WF_TS_SIGN,
    // `short long`, `char long`, `long char`
    WF_PR21_L_LO = 0u,
    WF_PR21_L_HI = WF_TS_SHORT | WF_TS_CHAR | WF_TS_INT128 | (WF_TS_PLAIN & ~WF_TS_TYPEOF),
    WF_PR21_R_LO = 0u,
    WF_PR21_R_HI = WF_TS_SHORT | WF_TS_LONG,
    WF_PR22_L_LO = 0u,
    WF_PR22_L_HI = WF_TS_SHORT | WF_TS_LONG,
    WF_PR22_R_LO = 0u,
    WF_PR22_R_HI = WF_TS_SHORT | WF_TS_CHAR | WF_TS_INT128,
    // `? ,`, `: ,`, and as a loose rule `a, , b` and `(, a`
    WF_PR23_L_LO = WF_TS_QUESTION | WF_TS_COLON | WF_TS_COMMA | WF_TS_LPAREN,
    WF_PR23_L_HI = 0u,
    WF_PR23_R_LO = WF_TS_COMMA,
    WF_PR23_R_HI = 0u,
};

// The rules turned over: which rules each kind is a left or a right token of, eight to a byte. Rules 0 to 7 are the A
// planes, 8 to 15 the B planes and 16 to 23 the C planes.
#define BUSTER_WF_PB(set, k, i) ((((uint64_t)(set) >> ((k) & 63u)) & 1u) << (i))
#define BUSTER_WF_PAIR_A(S, H, k) \
    (uint8_t)(BUSTER_WF_PB(WF_PR0_##S##_##H, k, 0) | BUSTER_WF_PB(WF_PR1_##S##_##H, k, 1) | BUSTER_WF_PB(WF_PR2_##S##_##H, k, 2) | \
              BUSTER_WF_PB(WF_PR3_##S##_##H, k, 3) | BUSTER_WF_PB(WF_PR4_##S##_##H, k, 4) | BUSTER_WF_PB(WF_PR5_##S##_##H, k, 5) | \
              BUSTER_WF_PB(WF_PR6_##S##_##H, k, 6) | BUSTER_WF_PB(WF_PR7_##S##_##H, k, 7))
#define BUSTER_WF_PAIR_B(S, H, k) \
    (uint8_t)(BUSTER_WF_PB(WF_PR8_##S##_##H, k, 0) | BUSTER_WF_PB(WF_PR9_##S##_##H, k, 1) | BUSTER_WF_PB(WF_PR10_##S##_##H, k, 2) | \
              BUSTER_WF_PB(WF_PR11_##S##_##H, k, 3) | BUSTER_WF_PB(WF_PR12_##S##_##H, k, 4) | BUSTER_WF_PB(WF_PR13_##S##_##H, k, 5) | \
              BUSTER_WF_PB(WF_PR14_##S##_##H, k, 6) | BUSTER_WF_PB(WF_PR15_##S##_##H, k, 7))
#define BUSTER_WF_PAIR_C(S, H, k) \
    (uint8_t)(BUSTER_WF_PB(WF_PR16_##S##_##H, k, 0) | BUSTER_WF_PB(WF_PR17_##S##_##H, k, 1) | BUSTER_WF_PB(WF_PR18_##S##_##H, k, 2) | \
              BUSTER_WF_PB(WF_PR19_##S##_##H, k, 3) | BUSTER_WF_PB(WF_PR20_##S##_##H, k, 4) | BUSTER_WF_PB(WF_PR21_##S##_##H, k, 5) | \
              BUSTER_WF_PB(WF_PR22_##S##_##H, k, 6) | BUSTER_WF_PB(WF_PR23_##S##_##H, k, 7))
#define BUSTER_WF_PAIR_4(P, S, H, k) BUSTER_WF_PAIR_##P(S, H, k), BUSTER_WF_PAIR_##P(S, H, k + 1), BUSTER_WF_PAIR_##P(S, H, k + 2), BUSTER_WF_PAIR_##P(S, H, k + 3)
#define BUSTER_WF_PAIR_16(P, S, H, k) \
    BUSTER_WF_PAIR_4(P, S, H, k), BUSTER_WF_PAIR_4(P, S, H, k + 4), BUSTER_WF_PAIR_4(P, S, H, k + 8), BUSTER_WF_PAIR_4(P, S, H, k + 12)
#define BUSTER_WF_PAIR_64(P, S, H) \
    BUSTER_WF_PAIR_16(P, S, H, 0), BUSTER_WF_PAIR_16(P, S, H, 16), BUSTER_WF_PAIR_16(P, S, H, 32), BUSTER_WF_PAIR_16(P, S, H, 48)
#define BUSTER_WF_PAIR_PLANE(P, S) { BUSTER_WF_PAIR_64(P, S, LO), BUSTER_WF_PAIR_64(P, S, HI) }

static const uint8_t wf_pair_left[3][128] __attribute__((aligned(64))) = {
    BUSTER_WF_PAIR_PLANE(A, L),
    BUSTER_WF_PAIR_PLANE(B, L),
    BUSTER_WF_PAIR_PLANE(C, L),
};
static const uint8_t wf_pair_right[3][128] __attribute__((aligned(64))) = {
    BUSTER_WF_PAIR_PLANE(A, R),
    BUSTER_WF_PAIR_PLANE(B, R),
    BUSTER_WF_PAIR_PLANE(C, R),
};

// Two names in a row are a type and what it declares. None follows a token that starts no declaration, which are rule
// 15's left tokens (`int a b`, `*a b`), or a third name (`T a b`, `struct s a b`).
#define BUSTER_WF_PAIR_NO_TYPE_BIT 0x80u

// The tokens from which one of the rules is broken by the next: bit j for vk's token j and vn's, vn being the 64 tokens
// one past vk's. *io_before carries whether a pair of names may start the next 64 tokens.
static inline __attribute__((always_inline)) uint64_t wf_pair_scan(__m512i vk, __m512i vn, uint64_t* io_before)
{
    const __m512i v128 = _mm512_set1_epi8((char)0x80);
    const __m512i v_id = _mm512_set1_epi8(WF_TOK_IDENT);
    const __mmask64 k_in = _mm512_testn_epi8_mask(vk, v128);
    const __mmask64 n_in = _mm512_testn_epi8_mask(vn, v128);
    const __m512i l0 = _mm512_maskz_permutex2var_epi8(k_in, _mm512_load_si512(wf_pair_left[0]), vk, _mm512_load_si512(wf_pair_left[0] + 64));
    const __m512i l1 = _mm512_maskz_permutex2var_epi8(k_in, _mm512_load_si512(wf_pair_left[1]), vk, _mm512_load_si512(wf_pair_left[1] + 64));
    const __m512i l2 = _mm512_maskz_permutex2var_epi8(k_in, _mm512_load_si512(wf_pair_left[2]), vk, _mm512_load_si512(wf_pair_left[2] + 64));
    const __m512i r0 = _mm512_permutex2var_epi8(_mm512_load_si512(wf_pair_right[0]), vn, _mm512_load_si512(wf_pair_right[0] + 64));
    const __m512i r1 = _mm512_permutex2var_epi8(_mm512_load_si512(wf_pair_right[1]), vn, _mm512_load_si512(wf_pair_right[1] + 64));
    const __m512i r2 = _mm512_permutex2var_epi8(_mm512_load_si512(wf_pair_right[2]), vn, _mm512_load_si512(wf_pair_right[2] + 64));
    // l0 & r0 | l1 & r1 | l2 & r2
    const __m512i hit = _mm512_ternarylogic_epi64(_mm512_ternarylogic_epi64(_mm512_and_si512(l0, r0), l1, r1, 0xf8), l2, r2, 0xf8);
    const uint64_t names = (uint64_t)_mm512_mask_cmpeq_epi8_mask(_mm512_cmpeq_epi8_mask(vk, v_id), vn, v_id);
    const uint64_t no_type = (uint64_t)_mm512_movepi8_mask(l1) | names;
    const uint64_t result = (uint64_t)_mm512_mask_test_epi8_mask(n_in, hit, hit) | (names & ((no_type << 1) | *io_before));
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

// The line of the unit's own text that holds the tile's token p, or of the nearest punctuator before it; 0 when none of
// the 64 tokens before p is in that text (a header's, or a macro's body). A punctuator's data is its place in the text.
BUSTER_WF_COLD
static uint32_t wf_tile_tok_line_cold(const WfEngine* eng, uint32_t p)
{
    static const char* const punct = "(){}[];,:?.";
    uint32_t result = 0u;
    const WfTile* const tile = eng->tile;
    const uint32_t start = eng->unit_text_start;
    const uint32_t low = p < 64u ? 0u : p - 64u;
    bool searching = true;
    for (uint32_t q = p + 1u; searching && q > low; q -= 1u)
    {
        const uint8_t k = tile->kind[q - 1u];
        const uint32_t off = tile->data[q - 1u];
        if (k >= WF_TOK_LPAREN && k <= WF_TOK_DOT && off >= start && off < eng->src_arena_cap &&
            eng->src[off] == (uint8_t)punct[k - WF_TOK_LPAREN])
        {
            searching = false;
            const uint8_t* const text = eng->src + start;
            const uint32_t len = off - start;
            if (memchr(text, 0, len) == NULL)
            {
                result = 1u;
                for (uint32_t i = 0u; i < len; i += 1u)
                {
                    result += text[i] == '\n' ? 1u : 0u;
                }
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

// Whether the pair at p and p + 1 is an empty item of an attribute's list, `__attribute__((a,))`, which is valid.
BUSTER_WF_COLD
static bool wf_pair_loose_cold(const uint8_t* kinds, uint32_t p)
{
    bool result = false;
    const uint8_t a = kinds[p];
    const uint8_t b = kinds[p + 1u];
    if ((a == WF_TOK_LPAREN || a == WF_TOK_COMMA) && (b == WF_TOK_COMMA || b == WF_TOK_RPAREN))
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
            if (!wf_pair_loose_cold(kinds, p))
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
