// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's -Wunsequenced (#3820): clang's SequenceChecker (Sema's CheckUnsequencedOperations, which the full
// pipeline has as c_check_unsequenced.c) run again over a full expression's tokens wherever the expression could have
// what it warns of, an object modified twice or modified and read with no sequence point between. Where it could, the
// unit leaves the path (with -w it stays, as clang says nothing then). Included by c_tape_cc.c.
//
// Where nothing can warn it costs a count: each assignment, ++ and -- adds one to TapeCC.seq_mods, and each full
// expression (an expression statement's, a condition's, a return's, a switch's, a local initializer's) compares it
// at its end with its start (BUSTER_TAPE_SEQ_BEGIN, BUSTER_TAPE_SEQ_END). One modification that is the expression's
// value (`x = x + 1`, `i++`, `p = p->next`) is never unsequenced with anything: its operands are read before it and
// nothing else modifies. Anything else is looked at again here, from the tokens, which the window keeps from the
// expression's first one while it is compiled (TapeCC.seq_start, tape_cc_refill).
//
// First all at once, 64 tokens a step (tape_cc_sequence_check): the names an assignment or an increment modifies, the
// names mentioned again (a conflict detection over their identifiers), and for each two accesses to a modified name,
// whether C orders them, from what lies between them at their common depth in the brackets (TapeSeqLook). That settles
// all of sqlite3.c's 1,057. Where it can't, the expression is parsed into a small tree (TapeSeqParse) and walked as
// clang walks it (TapeSeqCheck): sequencing regions in a tree whose sequenced parts merge back into their parent, and
// for each modified name its last use, its last modification as a value and its last one as a side effect. C's rules,
// as clang has them: an assignment's operands aren't sequenced with each other, only before its store; a call's side
// effects are complete when it is (they count as values after it); a comma's, a && or || 's and a conditional's first
// operand are sequenced before the rest; a conditional's arms not with each other's; sizeof, _Alignof, typeof and
// _Generic's controlling expression aren't evaluated; a brace list is one full expression with its elements
// unsequenced, a range designator's value counted once per element. A statement expression is opaque to the expression
// around it, and each full expression of its own statements is checked alone.
//
// What it does wider than clang, so that the unit leaves where clang may stay silent: a constant first operand of &&,
// || or ?: (clang skips the operand it doesn't evaluate), a GNU conditional's first operand (which clang doesn't
// visit), a range designator over one element, _Generic's associations and __builtin_choose_expr's operands (each as
// a conditional's arm), unreachable code (clang's DiagRuntimeBehavior drops a warning there), and anything the parser
// doesn't take.

#ifndef BUSTER_C_TAPE_SEQUENCE_C
#define BUSTER_C_TAPE_SEQUENCE_C

#include "buster/compiler/c_tape_expr.c"

#define BUSTER_TAPE_SEQ_REASON "a modification unsequenced with another access to the object (-Wunsequenced)"

// A full expression's place in the count and the window (BUSTER_TAPE_SEQ_BEGIN).
typedef struct TapeSeq TapeSeq;
struct TapeSeq
{
    uint32_t outer;            // TapeCC.seq_start before it: UINT32_MAX where it is the outermost
    uint32_t offset;           // its first token, from TapeCC.seq_start
    uint32_t mods;             // TapeCC.seq_mods before it
};

static __attribute__((noinline, cold)) void tape_cc_sequence_check(TapeCC* cc, uint32_t start, uint32_t end);

// The smaller of two counts, without a branch.
#define BUSTER_TAPE_SEQ_MIN(a, b) ((b) + (((a) - (b)) & (0u - (uint32_t)((a) < (b)))))

// A full expression starts at the current token. Expressions, not statements: no branch, no call, so that the count
// of what the compile runs (tools/ci/compile-count.sh) is the same where nothing is looked at.
#define BUSTER_TAPE_SEQ_BEGIN(cc, seq)                                                         \
    ((seq).outer = (cc)->seq_start, (cc)->seq_start = BUSTER_TAPE_SEQ_MIN((seq).outer, (cc)->pos), \
     (seq).offset = (cc)->pos - (cc)->seq_start, (seq).mods = (cc)->seq_mods)

// Whether the last value is the expression's only modification: 1 where it can be (an assignment, ++ or -- made it).
#define BUSTER_TAPE_SEQ_SOLE(cc) (((cc)->last >> BUSTER_TAPE_LAST_MODIFIED_SHIFT) & 1u)

// The full expression ends before the current token: more modifications than `sole` are looked at again.
#define BUSTER_TAPE_SEQ_END(cc, seq, sole)                                                     \
    if (__builtin_expect((cc)->seq_mods - (seq).mods > (sole), 0))                             \
    {                                                                                          \
        tape_cc_sequence_check((cc), (cc)->seq_start + (seq).offset, (cc)->pos);               \
    }                                                                                          \
    (cc)->seq_start |= 0u - (uint32_t)((seq).outer == UINT32_MAX)

// ---------------------------------------------------------------------------------------------------------------------
// Scratch: the tables of one look, from the arena, reused from one look to the next.

static void* tape_seq_alloc(TapeCC* cc, uint64_t bytes)
{
    const uint64_t rounded = (bytes + 63u) & ~UINT64_C(63);
    void* result = NULL;
    if (cc->seq_scratch_used + rounded > cc->seq_scratch_capacity)
    {
        // A larger span; what the old one holds stays where it is (the arena frees nothing).
        const uint64_t capacity = rounded + (cc->seq_scratch_capacity > (UINT64_C(1) << 16) ? cc->seq_scratch_capacity : (UINT64_C(1) << 16));
        uint8_t* const grown = (uint8_t*)tape_arena_span(cc->arena, capacity);
        if (grown != NULL)
        {
            cc->seq_scratch = grown;
            cc->seq_scratch_capacity = capacity;
            cc->seq_scratch_used = 0;
        }
    }
    if (cc->seq_scratch_used + rounded <= cc->seq_scratch_capacity)
    {
        result = cc->seq_scratch + cc->seq_scratch_used;
        cc->seq_scratch_used += rounded;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The first look, data-parallel: which names are modified, whether any of them is mentioned again, and whether C
// orders each such pair of accesses.
//
// Each token's depth in the expression's brackets (a bracket's own depth is the one outside it) is a prefix sum of the
// brackets, 64 tokens a step. Two accesses to one name are ordered where, among the tokens between them at the smallest
// depth the two span (the innermost group that holds both, whose top level those tokens are), there is
//   - a comma, at depth 0 or in parentheses that group (not a call's, a keyword's or a brace list's): the comma
//     operator, the lowest of all, so the two are its operands;
//   - else an assignment: ordered only where the first access is its target and the second, which modifies nothing,
//     is in its right operand, which is read before the store (`p = p->next`, `n = f(p, n)`);
//   - else a &&, a ||, a ? or a :, the lowest operator between them as no assignment or comma is there: && and ||
//     order their operands, a conditional its condition before its arms, and only one of its arms is evaluated (clang
//     says nothing of two accesses in its two arms).
// Anything else, and what the look doesn't place (a range designator, a statement expression, a modification of a
// name in double parentheses, an expression of more than 512 tokens), goes to the second look. On sqlite3.c the
// count sends 1,057 full expressions here, 229 pairs of accesses are looked at, and none goes on.

#define BUSTER_TAPE_SEQ_LOOK_BLOCKS 8u

// The first look's masks, a word for each 64 tokens.
typedef struct TapeSeqLook TapeSeqLook;
struct TapeSeqLook
{
    __m512i depth[BUSTER_TAPE_SEQ_LOOK_BLOCKS]; // each token's depth in the brackets, a signed byte
    uint64_t modified[BUSTER_TAPE_SEQ_LOOK_BLOCKS]; // names an assignment, ++ or -- modifies
    uint64_t opens[BUSTER_TAPE_SEQ_LOOK_BLOCKS];
    uint64_t commas[BUSTER_TAPE_SEQ_LOOK_BLOCKS];
    uint64_t colons[BUSTER_TAPE_SEQ_LOOK_BLOCKS];
    uint64_t assigns[BUSTER_TAPE_SEQ_LOOK_BLOCKS]; // = and the compound assignments (a designator's = too)
    uint64_t orders[BUSTER_TAPE_SEQ_LOOK_BLOCKS];  // && || ? :
};

static const uint8_t tape_seq_iota[64] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
};

// Block b's tokens from offset lo to hi (offsets in the expression; b between their blocks).
#define BUSTER_TAPE_SEQ_SPAN(b, lo, hi)                                                                     \
    ((~UINT64_C(0) << (((lo) & 63u) & (0u - (uint32_t)((b) == ((lo) >> 6))))) &                            \
     _bzhi_u64(~UINT64_C(0), (((hi) & 63u) + 1u) | (64u & (0u - (uint32_t)((b) != ((hi) >> 6))))))
// Block b's bit for offset x, or none.
#define BUSTER_TAPE_SEQ_BIT(b, x) ((uint64_t)((b) == ((x) >> 6)) << ((x) & 63u))

// One step of a prefix sum of bytes: each lane adds the one `s` lanes below it.
#define BUSTER_TAPE_SEQ_SCAN(v, iota, s) \
    _mm512_add_epi8((v), _mm512_maskz_permutexvar_epi8(~UINT64_C(0) << (s), _mm512_sub_epi8((iota), _mm512_set1_epi8((char)(s))), (v)))

// The names among 16 tokens (lanes `q`): their identifiers and offsets added after the `count` packed so far. (An
// expression, not a statement: a do-while's body is counted too.)
#define BUSTER_TAPE_SEQ_LANES(name, q) ((__mmask16)((name) >> ((q) * 16u)))
#define BUSTER_TAPE_SEQ_PACK(ids, places, count, name, data, offsets, q)                                                   \
    (_mm512_storeu_si512((ids) + (count), _mm512_maskz_compress_epi32(BUSTER_TAPE_SEQ_LANES(name, q),                      \
                                                                       _mm512_maskz_loadu_epi32(BUSTER_TAPE_SEQ_LANES(name, q), (data) + (q) * 16u))), \
     _mm512_storeu_si512((places) + (count), _mm512_maskz_compress_epi32(BUSTER_TAPE_SEQ_LANES(name, q),                   \
                                                                          _mm512_add_epi32((offsets), _mm512_set1_epi32((int32_t)((q) * 16u))))), \
     (count) += (uint32_t)__builtin_popcount(BUSTER_TAPE_SEQ_LANES(name, q)))

// The offset of the last opening bracket before `below` at `depth`, or UINT32_MAX.
static uint32_t tape_seq_last_open(const TapeSeqLook* look, uint32_t below, int32_t depth)
{
    const __m512i level = _mm512_set1_epi8((char)depth);
    uint32_t found = UINT32_MAX;
    for (uint32_t step = 0; (step <= below >> 6) & (found == UINT32_MAX); step += 1)
    {
        const uint32_t b = (below >> 6) - step;
        const uint64_t under = _bzhi_u64(~UINT64_C(0), (below & 63u) | (64u & (0u - (uint32_t)(b != (below >> 6)))));
        const uint64_t at = look->opens[b] & _mm512_cmpeq_epi8_mask(look->depth[b], level) & under;
        if (at != 0)
        {
            found = b * 64u + 63u - (uint32_t)__builtin_clzll(at);
        }
    }
    return found;
}

// Whether the group at `depth` that holds offset `lo` is parentheses that group: the comma there is the operator.
// Not a call's (after a name, a `)` or a `]`), a keyword's (sizeof, _Generic) or brackets other than parentheses; but
// after a cast's `)`, whose type name starts with a type's keyword or a typedef's name.
static bool tape_seq_grouping(const TapeSeqLook* look, TapeCC* cc, const uint8_t* kinds, const uint32_t* data, uint32_t start, int32_t depth, uint32_t lo)
{
    const uint32_t open = tape_seq_last_open(look, lo, depth - 1);
    bool grouping = false;
    if (open != UINT32_MAX && kinds[start + open] == TAPE_LPAREN)
    {
        const uint32_t before = open != 0 ? kinds[start + open - 1u] : (uint32_t)TAPE_SEMI;
        grouping = before != TAPE_IDENT && before != TAPE_RPAREN && before != TAPE_RBRACKET && before < TAPE_KW_FIRST;
        if (before == TAPE_RPAREN)
        {
            const uint32_t cast = tape_seq_last_open(look, open - 1u, depth - 1);
            if (cast != UINT32_MAX && kinds[start + cast] == TAPE_LPAREN)
            {
                const uint32_t first = kinds[start + cast + 1u];
                grouping = first - TAPE_KW_VOID <= TAPE_KW_ATOMIC - TAPE_KW_VOID ||
                           (first == TAPE_IDENT && cc->bindings[data[start + cast + 1u]].kind == TAPE_VALUE_TYPEDEF);
            }
        }
    }
    return grouping;
}

// Whether the accesses to one name at offsets lo < hi are ordered (the rules above).
static __attribute__((noinline)) bool tape_seq_ordered(const TapeSeqLook* look, TapeCC* cc, const uint8_t* kinds, const uint32_t* data, uint32_t start, uint32_t lo, uint32_t hi)
{
    // The smallest depth from lo to hi.
    __m512i low = _mm512_set1_epi8(127);
    for (uint32_t b = lo >> 6; b <= hi >> 6; b += 1)
    {
        low = _mm512_mask_min_epi8(low, BUSTER_TAPE_SEQ_SPAN(b, lo, hi), low, look->depth[b]);
    }
    low = _mm512_min_epi8(low, _mm512_shuffle_i64x2(low, low, 0x4e));
    low = _mm512_min_epi8(low, _mm512_shuffle_i64x2(low, low, 0xb1));
    low = _mm512_min_epi8(low, _mm512_alignr_epi8(low, low, 8));
    low = _mm512_min_epi8(low, _mm512_alignr_epi8(low, low, 4));
    low = _mm512_min_epi8(low, _mm512_alignr_epi8(low, low, 2));
    low = _mm512_min_epi8(low, _mm512_alignr_epi8(low, low, 1));
    const int32_t depth = (int8_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(low));
    // What is between them at that depth.
    const __m512i level = _mm512_set1_epi8((char)depth);
    uint64_t commas = 0;
    uint64_t assigns = 0;
    uint64_t orders = 0;
    for (uint32_t b = lo >> 6; b <= hi >> 6; b += 1)
    {
        const uint64_t between = BUSTER_TAPE_SEQ_SPAN(b, lo, hi) & ~BUSTER_TAPE_SEQ_BIT(b, lo) & ~BUSTER_TAPE_SEQ_BIT(b, hi) &
                                 _mm512_cmpeq_epi8_mask(look->depth[b], level);
        commas |= between & look->commas[b];
        assigns |= between & look->assigns[b];
        orders |= between & look->orders[b];
    }
    bool ordered = orders != 0;
    if (commas != 0)
    {
        ordered = depth == 0 || tape_seq_grouping(look, cc, kinds, data, start, depth, lo);
    }
    else if (assigns != 0)
    {
        // The first is the target of the assignment after it, the second reads in its right operand: the tokens after
        // the operator to the second are deeper, or as deep and no comma or colon (where the right operand ends).
        const uint32_t op = kinds[start + lo + 1u];
        ordered = op - TAPE_ASSIGN <= TAPE_PIPE_ASSIGN - TAPE_ASSIGN && ((look->modified[lo >> 6] >> (lo & 63u)) & 1u) != 0 &&
                  ((look->modified[hi >> 6] >> (hi & 63u)) & 1u) == 0;
        const __m512i right = _mm512_set1_epi8((char)((const int8_t*)&look->depth[(lo + 1u) >> 6])[(lo + 1u) & 63u]);
        for (uint32_t b = (lo + 1u) >> 6; (b <= hi >> 6) & ordered; b += 1)
        {
            const uint64_t ends = _mm512_cmplt_epi8_mask(look->depth[b], right) | (_mm512_cmpeq_epi8_mask(look->depth[b], right) & (look->commas[b] | look->colons[b]));
            ordered = (ends & BUSTER_TAPE_SEQ_SPAN(b, lo + 2u, hi)) == 0;
        }
    }
    return ordered;
}

// ---------------------------------------------------------------------------------------------------------------------
// The second look: a full expression's tree.
//
// Scalar, token by token: it runs only where the first look can't order two accesses (none of sqlite3.c's full
// expressions; in the tests, those of a statement expression or a range designator, and the ones that warn).

#define BUSTER_TAPE_SEQ_NONE UINT32_MAX
#define BUSTER_TAPE_SEQ_DEPTH 192u     // the parser's nesting; deeper, the unit leaves
#define BUSTER_TAPE_SEQ_TWICE 0x01u    // a node's flag: a range designator's value, counted twice

typedef enum TapeSeqKind
{
    TAPE_SEQ_NAME,             // a: the identifier, b: its slot (a modified name's) or NONE
    TAPE_SEQ_LVALUE,           // & or `.`: a, the operand, is not read as a whole
    TAPE_SEQ_OPS,              // a: the first of operands read in order (an operator's, a cast's, a brace list's),
                               // b: the last
    TAPE_SEQ_CALL,             // a: the callee, then the arguments
    TAPE_SEQ_ASSIGN,           // a = b; c: 1 for a compound assignment
    TAPE_SEQ_INCDEC,           // ++ or -- of a
    TAPE_SEQ_COMMA,            // a, b
    TAPE_SEQ_LOGICAL,          // a && b, a || b
    TAPE_SEQ_CONDITIONAL,      // a ? b : c (b NONE for GNU's a ?: c)
    TAPE_SEQ_ARMS,             // a: the first of operands of which one is evaluated (_Generic, __builtin_choose_expr)
} TapeSeqKind;

typedef struct TapeSeqNode TapeSeqNode;
struct TapeSeqNode
{
    uint8_t kind;              // TapeSeqKind
    uint8_t flags;             // BUSTER_TAPE_SEQ_TWICE
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t next;             // the next operand of the parent's list
};

typedef struct TapeSeqParse TapeSeqParse;
struct TapeSeqParse
{
    TapeCC* cc;
    const uint8_t* kinds;
    const uint32_t* data;
    const uint32_t* match;     // from `base`: each bracket's partner
    uint32_t base;
    uint32_t pos;
    uint32_t end;
    TapeSeqNode* nodes;
    uint32_t node_count;
    uint32_t node_capacity;
    uint32_t* blocks;          // the statement expressions met: each one's `{`
    uint32_t block_count;
    uint32_t depth;
    bool failed;
};

static uint32_t tape_seq_expr(TapeSeqParse* p);
static uint32_t tape_seq_assign(TapeSeqParse* p);
static uint32_t tape_seq_unary(TapeSeqParse* p);
static void tape_seq_full(TapeSeqParse* outer, uint32_t start, uint32_t end);

static uint32_t tape_seq_kind(const TapeSeqParse* p, uint32_t ahead)
{
    return p->pos + ahead < p->end ? p->kinds[p->pos + ahead] : TAPE_END;
}

// A bracket's partner (the expression's brackets all have one: tape_seq_full checked them).
static uint32_t tape_seq_partner(const TapeSeqParse* p, uint32_t at)
{
    return p->match[at - p->base];
}

static void tape_seq_expect(TapeSeqParse* p, uint32_t kind)
{
    p->failed |= tape_seq_kind(p, 0) != kind;
    p->pos += 1;
}

static uint32_t tape_seq_node(TapeSeqParse* p, uint32_t kind, uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t result = BUSTER_TAPE_SEQ_NONE;
    if (p->node_count < p->node_capacity)
    {
        result = p->node_count;
        p->nodes[result] = (TapeSeqNode){ .kind = (uint8_t)kind, .a = a, .b = b, .c = c, .next = BUSTER_TAPE_SEQ_NONE };
        p->node_count += 1;
    }
    else
    {
        p->failed = true;
    }
    return result;
}

// An operand appended to a list (nothing for an operand with nothing to look at).
static void tape_seq_append(TapeSeqParse* p, uint32_t* head, uint32_t* tail, uint32_t node)
{
    if (node != BUSTER_TAPE_SEQ_NONE)
    {
        if (*head == BUSTER_TAPE_SEQ_NONE)
        {
            *head = node;
        }
        else
        {
            p->nodes[*tail].next = node;
        }
        *tail = node;
    }
}

// Operands read in order: nothing where none has anything to look at. Where the first is such a list already, the
// second joins it, so that a chain of operators (`a + b + c`, `p->q->r`) is one list, not a tree as deep as it is long.
static uint32_t tape_seq_ops(TapeSeqParse* p, uint32_t first, uint32_t second)
{
    uint32_t result = first;
    if (first != BUSTER_TAPE_SEQ_NONE && p->nodes[first].kind == TAPE_SEQ_OPS)
    {
        uint32_t head = p->nodes[first].a;
        uint32_t tail = p->nodes[first].b;
        tape_seq_append(p, &head, &tail, second);
        p->nodes[first].b = tail;
    }
    else
    {
        uint32_t head = BUSTER_TAPE_SEQ_NONE;
        uint32_t tail = BUSTER_TAPE_SEQ_NONE;
        tape_seq_append(p, &head, &tail, first);
        tape_seq_append(p, &head, &tail, second);
        result = head == BUSTER_TAPE_SEQ_NONE ? BUSTER_TAPE_SEQ_NONE : tape_seq_node(p, TAPE_SEQ_OPS, head, tail, 0);
    }
    return result;
}

// One level deeper (a nested construct, or one more link of a chain the walk recurses along): past
// BUSTER_TAPE_SEQ_DEPTH the parse fails, so that neither it nor the walk recurses without bound.
static void tape_seq_enter(TapeSeqParse* p)
{
    p->depth += 1;
    p->failed |= p->depth > BUSTER_TAPE_SEQ_DEPTH;
}

// Whether the token at `at` starts a type name: a type specifier or qualifier, an attribute, or a typedef's name.
static bool tape_seq_type_at(const TapeSeqParse* p, uint32_t at)
{
    const uint32_t kind = at < p->end ? p->kinds[at] : TAPE_END;
    bool result = (kind >= TAPE_KW_VOID && kind <= TAPE_KW_ATOMIC) || kind == TAPE_KW_ATTRIBUTE;
    if (kind == TAPE_IDENT)
    {
        const uint32_t ident = p->data[at];
        result = ident < p->cc->ident_capacity && p->cc->bindings[ident].kind == TAPE_VALUE_TYPEDEF;
    }
    return result;
}

// From `at`, the first token before `to` whose kind is one of `stops` (a bit each, kinds below 64), brackets skipped
// whole: `to` where there is none.
static uint32_t tape_seq_scan(const TapeSeqParse* p, uint32_t at, uint32_t to, uint64_t stops)
{
    uint32_t i = at;
    bool scanning = true;
    while (scanning && i < to)
    {
        const uint32_t kind = p->kinds[i];
        if (kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE)
        {
            i = tape_seq_partner(p, i) + 1u;
        }
        else if (kind < 64u && ((stops >> kind) & 1u) != 0)
        {
            scanning = false;
        }
        else
        {
            i += 1;
        }
    }
    return i < to ? i : to;
}

// A brace list at `{`: its elements in order, a designator's brackets skipped (a range's value counted twice).
static uint32_t tape_seq_list(TapeSeqParse* p)
{
    const uint32_t close = tape_seq_partner(p, p->pos);
    uint32_t head = BUSTER_TAPE_SEQ_NONE;
    uint32_t tail = BUSTER_TAPE_SEQ_NONE;
    tape_seq_enter(p);
    p->pos += 1;
    while (p->pos < close && !p->failed)
    {
        bool designated = false;
        bool range = false;
        bool designating = true;
        while (designating)
        {
            const uint32_t kind = tape_seq_kind(p, 0);
            if (kind == TAPE_DOT && tape_seq_kind(p, 1) == TAPE_IDENT)
            {
                p->pos += 2;
                designated = true;
            }
            else if (kind == TAPE_LBRACKET)
            {
                const uint32_t bracket = tape_seq_partner(p, p->pos);
                range |= tape_seq_scan(p, p->pos + 1u, bracket, UINT64_C(1) << TAPE_ELLIPSIS) != bracket;
                p->pos = bracket + 1u;
                designated = true;
            }
            else
            {
                designating = false;
            }
        }
        if (designated)
        {
            p->pos += tape_seq_kind(p, 0) == TAPE_ASSIGN;
        }
        else if (tape_seq_kind(p, 0) == TAPE_IDENT && tape_seq_kind(p, 1) == TAPE_COLON)
        {
            // GNU's `member: value`.
            p->pos += 2;
        }
        const uint32_t element = tape_seq_kind(p, 0) == TAPE_LBRACE ? tape_seq_list(p) : tape_seq_assign(p);
        if (range && element != BUSTER_TAPE_SEQ_NONE)
        {
            p->nodes[element].flags |= BUSTER_TAPE_SEQ_TWICE;
        }
        tape_seq_append(p, &head, &tail, element);
        if (p->pos < close)
        {
            tape_seq_expect(p, TAPE_COMMA);
        }
    }
    p->failed |= p->pos != close;
    p->pos = close + 1u;
    p->depth -= 1;
    return head == BUSTER_TAPE_SEQ_NONE ? BUSTER_TAPE_SEQ_NONE : tape_seq_node(p, TAPE_SEQ_OPS, head, tail, 0);
}

// Operators after an operand: subscripts, calls, members, postfix ++ and --.
static uint32_t tape_seq_postfix(TapeSeqParse* p, uint32_t operand)
{
    const uint32_t depth = p->depth;
    uint32_t node = operand;
    bool more = true;
    while (more && !p->failed)
    {
        tape_seq_enter(p);
        const uint32_t kind = tape_seq_kind(p, 0);
        if (kind == TAPE_LBRACKET)
        {
            p->pos += 1;
            const uint32_t index = tape_seq_expr(p);
            tape_seq_expect(p, TAPE_RBRACKET);
            node = tape_seq_ops(p, node, index);
        }
        else if (kind == TAPE_LPAREN)
        {
            const uint32_t close = tape_seq_partner(p, p->pos);
            uint32_t head = BUSTER_TAPE_SEQ_NONE;
            uint32_t tail = BUSTER_TAPE_SEQ_NONE;
            tape_seq_append(p, &head, &tail, node);
            p->pos += 1;
            while (p->pos < close && !p->failed)
            {
                tape_seq_append(p, &head, &tail, tape_seq_assign(p));
                if (p->pos < close)
                {
                    tape_seq_expect(p, TAPE_COMMA);
                }
            }
            p->failed |= p->pos != close;
            p->pos = close + 1u;
            // A call: its side effects are complete when it is, whatever it calls.
            node = tape_seq_node(p, TAPE_SEQ_CALL, head, 0, 0);
        }
        else if ((kind == TAPE_DOT || kind == TAPE_ARROW) && tape_seq_kind(p, 1) == TAPE_IDENT)
        {
            p->pos += 2;
            node = kind == TAPE_DOT ? (node == BUSTER_TAPE_SEQ_NONE ? node : tape_seq_node(p, TAPE_SEQ_LVALUE, node, 0, 0)) : tape_seq_ops(p, node, BUSTER_TAPE_SEQ_NONE);
        }
        else if (kind == TAPE_INC || kind == TAPE_DEC)
        {
            p->pos += 1;
            node = tape_seq_node(p, TAPE_SEQ_INCDEC, node, 0, 0);
        }
        else
        {
            more = false;
        }
    }
    p->depth = depth;
    return node;
}

// A primary expression: a name, a constant, a string, a parenthesized expression, a statement expression (opaque here:
// its statements are checked after), or a keyword's expression.
static uint32_t tape_seq_primary(TapeSeqParse* p)
{
    uint32_t node = BUSTER_TAPE_SEQ_NONE;
    const uint32_t kind = tape_seq_kind(p, 0);
    if (kind == TAPE_IDENT)
    {
        p->failed |= tape_seq_type_at(p, p->pos);
        node = tape_seq_node(p, TAPE_SEQ_NAME, p->data[p->pos], BUSTER_TAPE_SEQ_NONE, 0);
        p->pos += 1;
    }
    else if (kind == TAPE_INT || kind == TAPE_NUMBER || kind == TAPE_KW_FUNC_NAME)
    {
        p->pos += 1;
    }
    else if (kind == TAPE_STRING)
    {
        while (tape_seq_kind(p, 0) == TAPE_STRING)
        {
            p->pos += 1;
        }
    }
    else if (kind == TAPE_LPAREN && tape_seq_kind(p, 1) == TAPE_LBRACE)
    {
        const uint32_t close = tape_seq_partner(p, p->pos);
        const uint32_t brace = p->pos + 1u;
        p->failed |= tape_seq_partner(p, brace) + 1u != close;
        p->blocks[p->block_count] = brace;
        p->block_count += 1;
        p->pos = close + 1u;
    }
    else if (kind == TAPE_LPAREN)
    {
        const uint32_t close = tape_seq_partner(p, p->pos);
        p->pos += 1;
        node = tape_seq_expr(p);
        p->failed |= p->pos != close;
        p->pos = close + 1u;
    }
    else if (kind == TAPE_KW_GENERIC || kind == TAPE_KW_CHOOSE_EXPR)
    {
        // Each operand that may be the value as a conditional's arm; _Generic's first and the choice's condition
        // aren't evaluated (the choice's is a constant).
        uint32_t head = BUSTER_TAPE_SEQ_NONE;
        uint32_t tail = BUSTER_TAPE_SEQ_NONE;
        p->pos += 1;
        p->failed |= tape_seq_kind(p, 0) != TAPE_LPAREN;
        const uint32_t close = p->failed ? p->pos : tape_seq_partner(p, p->pos);
        p->pos += 1;
        (void)tape_seq_assign(p);
        while (p->pos < close && !p->failed)
        {
            tape_seq_expect(p, TAPE_COMMA);
            if (kind == TAPE_KW_GENERIC)
            {
                p->pos = tape_seq_kind(p, 0) == TAPE_KW_DEFAULT ? p->pos + 1u : tape_seq_scan(p, p->pos, close, UINT64_C(1) << TAPE_COLON);
                tape_seq_expect(p, TAPE_COLON);
            }
            tape_seq_append(p, &head, &tail, tape_seq_assign(p));
        }
        p->failed |= p->pos != close;
        p->pos = close + 1u;
        node = head == BUSTER_TAPE_SEQ_NONE ? head : tape_seq_node(p, TAPE_SEQ_ARMS, head, 0, 0);
    }
    else if (kind == TAPE_KW_VA_ARG || kind == TAPE_KW_OFFSETOF || kind == TAPE_KW_TYPES_COMPATIBLE)
    {
        // Types, and a va_list's array (which isn't read as a whole).
        p->pos += 1;
        p->failed |= tape_seq_kind(p, 0) != TAPE_LPAREN;
        p->pos = p->failed ? p->pos : tape_seq_partner(p, p->pos) + 1u;
    }
    else
    {
        p->failed = true;
    }
    return node;
}

// A cast expression: unary operators, casts, compound literals, sizeof and _Alignof (whose operands are dropped).
static uint32_t tape_seq_unary(TapeSeqParse* p)
{
    uint32_t node = BUSTER_TAPE_SEQ_NONE;
    const uint32_t kind = tape_seq_kind(p, 0);
    tape_seq_enter(p);
    if (p->failed)
    {
        p->pos = p->end;
    }
    else if (kind == TAPE_LPAREN && tape_seq_type_at(p, p->pos + 1u))
    {
        p->pos = tape_seq_partner(p, p->pos) + 1u;
        if (tape_seq_kind(p, 0) == TAPE_LBRACE)
        {
            node = tape_seq_postfix(p, tape_seq_list(p));
        }
        else
        {
            node = tape_seq_ops(p, tape_seq_unary(p), BUSTER_TAPE_SEQ_NONE);
        }
    }
    else if (kind == TAPE_INC || kind == TAPE_DEC)
    {
        p->pos += 1;
        node = tape_seq_node(p, TAPE_SEQ_INCDEC, tape_seq_unary(p), 0, 0);
    }
    else if (kind == TAPE_AMP)
    {
        p->pos += 1;
        const uint32_t operand = tape_seq_unary(p);
        node = operand == BUSTER_TAPE_SEQ_NONE ? operand : tape_seq_node(p, TAPE_SEQ_LVALUE, operand, 0, 0);
    }
    else if (kind == TAPE_STAR || kind == TAPE_PLUS || kind == TAPE_MINUS || kind == TAPE_TILDE || kind == TAPE_BANG)
    {
        p->pos += 1;
        node = tape_seq_ops(p, tape_seq_unary(p), BUSTER_TAPE_SEQ_NONE);
    }
    else if (kind == TAPE_AMPAMP)
    {
        // A label's address.
        p->pos += 2;
    }
    else if (kind == TAPE_KW_SIZEOF || kind == TAPE_KW_ALIGNOF)
    {
        p->pos += 1;
        if (tape_seq_kind(p, 0) == TAPE_LPAREN && tape_seq_type_at(p, p->pos + 1u))
        {
            p->pos = tape_seq_partner(p, p->pos) + 1u;
            if (tape_seq_kind(p, 0) == TAPE_LBRACE)
            {
                (void)tape_seq_postfix(p, tape_seq_list(p));
            }
        }
        else
        {
            (void)tape_seq_unary(p);
        }
    }
    else if (kind == TAPE_KW_EXTENSION)
    {
        p->pos += 1;
        node = tape_seq_unary(p);
    }
    else
    {
        node = tape_seq_postfix(p, tape_seq_primary(p));
    }
    p->depth -= 1;
    return node;
}

// The binary operators' precedence, from TAPE_STAR to TAPE_PIPEPIPE in TapeKind's order.
static const uint8_t tape_seq_precedence[TAPE_PIPEPIPE - TAPE_STAR + 1] = { 10, 10, 10, 9, 9, 8, 8, 5, 4, 3, 7, 7, 7, 7, 6, 6, 2, 1 };
_Static_assert(TAPE_PIPEPIPE - TAPE_STAR == 17 && TAPE_AMP - TAPE_STAR == 7 && TAPE_LT - TAPE_STAR == 10 && TAPE_AMPAMP - TAPE_STAR == 16,
               "the precedence table follows the binary operators' kinds");

static uint32_t tape_seq_binary(TapeSeqParse* p, uint32_t lowest)
{
    const uint32_t depth = p->depth;
    uint32_t left = tape_seq_unary(p);
    bool more = true;
    while (more && !p->failed)
    {
        const uint32_t kind = tape_seq_kind(p, 0);
        const uint32_t precedence = kind >= TAPE_STAR && kind <= TAPE_PIPEPIPE ? tape_seq_precedence[kind - TAPE_STAR] : 0u;
        if (precedence == 0 || precedence < lowest)
        {
            more = false;
        }
        else
        {
            p->pos += 1;
            const uint32_t right = tape_seq_binary(p, precedence + 1u);
            if (kind == TAPE_AMPAMP || kind == TAPE_PIPEPIPE)
            {
                // Each link of a chain of them a level deeper in the tree.
                tape_seq_enter(p);
                left = tape_seq_node(p, TAPE_SEQ_LOGICAL, left, right, 0);
            }
            else
            {
                left = tape_seq_ops(p, left, right);
            }
        }
    }
    p->depth = depth;
    return left;
}

static uint32_t tape_seq_conditional(TapeSeqParse* p)
{
    uint32_t node = tape_seq_binary(p, 1);
    if (tape_seq_kind(p, 0) == TAPE_QUESTION && !p->failed)
    {
        tape_seq_enter(p);
        p->pos += 1;
        const uint32_t then = tape_seq_kind(p, 0) == TAPE_COLON ? BUSTER_TAPE_SEQ_NONE : tape_seq_expr(p);
        tape_seq_expect(p, TAPE_COLON);
        const uint32_t otherwise = tape_seq_conditional(p);
        node = tape_seq_node(p, TAPE_SEQ_CONDITIONAL, node, then, otherwise);
        p->depth -= 1;
    }
    return node;
}

static uint32_t tape_seq_assign(TapeSeqParse* p)
{
    uint32_t node = tape_seq_conditional(p);
    const uint32_t kind = tape_seq_kind(p, 0);
    if (kind >= TAPE_ASSIGN && kind <= TAPE_PIPE_ASSIGN && !p->failed)
    {
        tape_seq_enter(p);
        p->pos += 1;
        const uint32_t value = tape_seq_assign(p);
        node = tape_seq_node(p, TAPE_SEQ_ASSIGN, node, value, (uint32_t)(kind != TAPE_ASSIGN));
        p->depth -= 1;
    }
    return node;
}

static uint32_t tape_seq_expr(TapeSeqParse* p)
{
    const uint32_t depth = p->depth;
    uint32_t node = tape_seq_assign(p);
    while (tape_seq_kind(p, 0) == TAPE_COMMA && !p->failed)
    {
        tape_seq_enter(p);
        p->pos += 1;
        const uint32_t right = tape_seq_assign(p);
        node = tape_seq_node(p, TAPE_SEQ_COMMA, node, right, 0);
    }
    p->depth = depth;
    return node;
}

// ---------------------------------------------------------------------------------------------------------------------
// The walk, as clang's SequenceChecker for C.

#define BUSTER_TAPE_SEQ_MERGED 0x80000000u
#define BUSTER_TAPE_SEQ_USE 0u          // a read
#define BUSTER_TAPE_SEQ_VALUE 1u        // a modification whose value is used (after a sequenced subexpression)
#define BUSTER_TAPE_SEQ_EFFECT 2u       // a modification as a side effect

typedef struct TapeSeqCheck TapeSeqCheck;
struct TapeSeqCheck
{
    const TapeSeqNode* nodes;
    uint32_t* regions;         // each region's parent, BUSTER_TAPE_SEQ_MERGED where it was merged into it
    uint32_t region_count;
    uint32_t region_capacity;
    uint32_t region;           // the current one
    uint32_t* uses;            // by slot and BUSTER_TAPE_SEQ_*: the region of the usage, or NONE
    uint32_t* saved;           // a sequenced subexpression's side effects' earlier usages: slot, region
    uint32_t saved_count;
    uint32_t saving;           // 1 inside a sequenced subexpression
    bool warned;
};

static uint32_t tape_seq_representative(const TapeSeqCheck* s, uint32_t region)
{
    uint32_t k = region;
    while ((s->regions[k] & BUSTER_TAPE_SEQ_MERGED) != 0)
    {
        k = s->regions[k] & ~BUSTER_TAPE_SEQ_MERGED;
    }
    return k;
}

// Whether a usage in region `old` is unsequenced with one in `current` (the later): the old one's representative is
// the current one's or an ancestor (SequenceTree::isUnsequenced).
static bool tape_seq_unsequenced(const TapeSeqCheck* s, uint32_t current, uint32_t old)
{
    const uint32_t target = tape_seq_representative(s, old);
    uint32_t k = tape_seq_representative(s, current);
    bool result = false;
    bool walking = true;
    while (walking && k >= target)
    {
        if (k == target)
        {
            result = true;
            walking = false;
        }
        else
        {
            k = s->regions[k] & ~BUSTER_TAPE_SEQ_MERGED;
        }
    }
    return result;
}

static uint32_t tape_seq_region(TapeSeqCheck* s, uint32_t count)
{
    const uint32_t first = s->region_count;
    if (s->region_count + count <= s->region_capacity)
    {
        for (uint32_t i = 0; i < count; i += 1)
        {
            s->regions[first + i] = s->region;
        }
        s->region_count += count;
    }
    else
    {
        // (The capacity is three regions a node, more than any expression asks.)
        s->warned = true;
    }
    return first;
}

static void tape_seq_check_usage(TapeSeqCheck* s, uint32_t slot, uint32_t kind)
{
    const uint32_t usage = s->uses[slot * 3u + kind];
    s->warned |= usage != BUSTER_TAPE_SEQ_NONE && tape_seq_unsequenced(s, s->region, usage);
}

static void tape_seq_add_usage(TapeSeqCheck* s, uint32_t slot, uint32_t kind)
{
    uint32_t* const usage = s->uses + slot * 3u + kind;
    if (*usage == BUSTER_TAPE_SEQ_NONE || !tape_seq_unsequenced(s, s->region, *usage))
    {
        if (kind == BUSTER_TAPE_SEQ_EFFECT && s->saving != 0)
        {
            s->saved[s->saved_count * 2u] = slot;
            s->saved[s->saved_count * 2u + 1u] = *usage;
            s->saved_count += 1;
        }
        *usage = s->region;
    }
}

// A sequenced subexpression's start; its end makes its side effects values (later accesses conflict with them as with
// a value's modification) and puts back the side effects before it.
static uint32_t tape_seq_sequenced_begin(TapeSeqCheck* s)
{
    const uint32_t frame = s->saved_count | (s->saving << 31);
    s->saving = 1;
    return frame;
}

static void tape_seq_sequenced_end(TapeSeqCheck* s, uint32_t frame)
{
    const uint32_t first = frame & ~BUSTER_TAPE_SEQ_MERGED;
    while (s->saved_count > first)
    {
        s->saved_count -= 1;
        const uint32_t slot = s->saved[s->saved_count * 2u];
        tape_seq_add_usage(s, slot, BUSTER_TAPE_SEQ_VALUE);
        s->uses[slot * 3u + BUSTER_TAPE_SEQ_EFFECT] = s->saved[s->saved_count * 2u + 1u];
    }
    s->saving = frame >> 31;
}

// The slot of a modified name a node is (parentheses are gone), or NONE.
static uint32_t tape_seq_object(const TapeSeqCheck* s, uint32_t node)
{
    return node != BUSTER_TAPE_SEQ_NONE && s->nodes[node].kind == TAPE_SEQ_NAME ? s->nodes[node].b : BUSTER_TAPE_SEQ_NONE;
}

static void tape_seq_visit(TapeSeqCheck* s, uint32_t node, bool lvalue)
{
    if (node != BUSTER_TAPE_SEQ_NONE && !s->warned)
    {
        const TapeSeqNode n = s->nodes[node];
        switch (n.kind)
        {
            case TAPE_SEQ_NAME:
                // A read (an lvalue-to-rvalue conversion): its use conflicts with modifications.
                if (!lvalue && n.b != BUSTER_TAPE_SEQ_NONE)
                {
                    tape_seq_check_usage(s, n.b, BUSTER_TAPE_SEQ_VALUE);
                    tape_seq_check_usage(s, n.b, BUSTER_TAPE_SEQ_EFFECT);
                    tape_seq_add_usage(s, n.b, BUSTER_TAPE_SEQ_USE);
                }
                break;
            case TAPE_SEQ_LVALUE:
                tape_seq_visit(s, n.a, true);
                break;
            case TAPE_SEQ_OPS:
                for (uint32_t c = n.a; c != BUSTER_TAPE_SEQ_NONE && !s->warned; c = s->nodes[c].next)
                {
                    tape_seq_visit(s, c, false);
                    if ((s->nodes[c].flags & BUSTER_TAPE_SEQ_TWICE) != 0)
                    {
                        tape_seq_visit(s, c, false);
                    }
                }
                break;
            case TAPE_SEQ_CALL:
            {
                const uint32_t frame = tape_seq_sequenced_begin(s);
                for (uint32_t c = n.a; c != BUSTER_TAPE_SEQ_NONE && !s->warned; c = s->nodes[c].next)
                {
                    tape_seq_visit(s, c, false);
                }
                tape_seq_sequenced_end(s, frame);
                break;
            }
            case TAPE_SEQ_ASSIGN:
            {
                // The store is sequenced after both operands' values, which aren't with each other.
                const uint32_t object = tape_seq_object(s, n.a);
                if (object != BUSTER_TAPE_SEQ_NONE)
                {
                    tape_seq_check_usage(s, object, BUSTER_TAPE_SEQ_VALUE);
                    tape_seq_check_usage(s, object, BUSTER_TAPE_SEQ_USE);
                }
                tape_seq_visit(s, n.a, true);
                if (object != BUSTER_TAPE_SEQ_NONE && n.c != 0)
                {
                    tape_seq_check_usage(s, object, BUSTER_TAPE_SEQ_EFFECT);
                    tape_seq_add_usage(s, object, BUSTER_TAPE_SEQ_USE);
                }
                tape_seq_visit(s, n.b, false);
                if (object != BUSTER_TAPE_SEQ_NONE)
                {
                    tape_seq_check_usage(s, object, BUSTER_TAPE_SEQ_EFFECT);
                    tape_seq_add_usage(s, object, BUSTER_TAPE_SEQ_EFFECT);
                }
                break;
            }
            case TAPE_SEQ_INCDEC:
            {
                const uint32_t object = tape_seq_object(s, n.a);
                if (object == BUSTER_TAPE_SEQ_NONE)
                {
                    tape_seq_visit(s, n.a, true);
                }
                else
                {
                    tape_seq_check_usage(s, object, BUSTER_TAPE_SEQ_VALUE);
                    tape_seq_check_usage(s, object, BUSTER_TAPE_SEQ_USE);
                    tape_seq_check_usage(s, object, BUSTER_TAPE_SEQ_EFFECT);
                    tape_seq_add_usage(s, object, BUSTER_TAPE_SEQ_EFFECT);
                }
                break;
            }
            case TAPE_SEQ_COMMA:
            case TAPE_SEQ_LOGICAL:
            case TAPE_SEQ_CONDITIONAL:
            {
                // The first operand in a sequenced region of its own, before the others' (siblings, so a
                // conditional's arms are sequenced with each other); all merged back after.
                const uint32_t old = s->region;
                const uint32_t arms = n.kind == TAPE_SEQ_CONDITIONAL ? 2u : 1u;
                const uint32_t first = tape_seq_region(s, 1u + arms);
                if (!s->warned)
                {
                    const uint32_t frame = tape_seq_sequenced_begin(s);
                    s->region = first;
                    tape_seq_visit(s, n.a, false);
                    tape_seq_sequenced_end(s, frame);
                    s->region = first + 1u;
                    tape_seq_visit(s, n.b, false);
                    s->region = first + arms;
                    tape_seq_visit(s, arms == 2u ? n.c : BUSTER_TAPE_SEQ_NONE, false);
                    s->region = old;
                    for (uint32_t i = 0; i <= arms; i += 1)
                    {
                        s->regions[first + i] |= BUSTER_TAPE_SEQ_MERGED;
                    }
                }
                break;
            }
            case TAPE_SEQ_ARMS:
            {
                const uint32_t old = s->region;
                uint32_t count = 0;
                for (uint32_t c = n.a; c != BUSTER_TAPE_SEQ_NONE; c = s->nodes[c].next)
                {
                    count += 1;
                }
                const uint32_t first = tape_seq_region(s, count);
                uint32_t i = 0;
                for (uint32_t c = n.a; c != BUSTER_TAPE_SEQ_NONE && !s->warned; c = s->nodes[c].next)
                {
                    s->region = first + i;
                    tape_seq_visit(s, c, false);
                    i += 1;
                }
                s->region = old;
                for (uint32_t j = 0; j < count && !s->warned; j += 1)
                {
                    s->regions[first + j] |= BUSTER_TAPE_SEQ_MERGED;
                }
                break;
            }
            default:
                break;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Statement expressions' statements: each full expression in them on its own.

static uint32_t tape_seq_statement(TapeSeqParse* p, uint32_t at, uint32_t to);

static void tape_seq_statements(TapeSeqParse* p, uint32_t from, uint32_t to)
{
    uint32_t at = from;
    while (at < to && !p->failed)
    {
        at = tape_seq_statement(p, at, to);
    }
}

// The statement at `at` (before `to`): the token after it. The path takes blocks, empty statements, if, do,
// declarations and expressions in a statement expression (tape_cc_stmt_expr_statements); anything else fails here.
static uint32_t tape_seq_statement(TapeSeqParse* p, uint32_t at, uint32_t to)
{
    uint32_t next = to;
    const uint32_t kind = p->kinds[at];
    tape_seq_enter(p);
    const uint64_t semicolon = UINT64_C(1) << TAPE_SEMI;
    if (kind == TAPE_LBRACE)
    {
        const uint32_t close = tape_seq_partner(p, at);
        tape_seq_statements(p, at + 1u, close);
        next = close + 1u;
    }
    else if (kind == TAPE_SEMI)
    {
        next = at + 1u;
    }
    else if (kind == TAPE_KW_EXTENSION)
    {
        next = tape_seq_statement(p, at + 1u, to);
    }
    else if (kind == TAPE_KW_IF && at + 1u < to && p->kinds[at + 1u] == TAPE_LPAREN)
    {
        const uint32_t close = tape_seq_partner(p, at + 1u);
        tape_seq_full(p, at + 2u, close);
        next = close + 1u < to ? tape_seq_statement(p, close + 1u, to) : to;
        if (next < to && p->kinds[next] == TAPE_KW_ELSE)
        {
            next = next + 1u < to ? tape_seq_statement(p, next + 1u, to) : to;
        }
    }
    else if (kind == TAPE_KW_DO && at + 1u < to)
    {
        const uint32_t body = tape_seq_statement(p, at + 1u, to);
        p->failed |= body + 3u >= to || p->kinds[body] != TAPE_KW_WHILE || p->kinds[body + 1u] != TAPE_LPAREN;
        if (!p->failed)
        {
            const uint32_t close = tape_seq_partner(p, body + 1u);
            tape_seq_full(p, body + 2u, close);
            next = close + 2u;
        }
    }
    else if ((kind >= TAPE_KW_VOID && kind <= TAPE_KW_STATIC_ASSERT) || (kind == TAPE_IDENT && tape_seq_type_at(p, at)))
    {
        // A declaration: each declarator's initializer a full expression.
        const uint64_t declarator = (UINT64_C(1) << TAPE_ASSIGN) | (UINT64_C(1) << TAPE_COMMA) | semicolon;
        uint32_t i = tape_seq_scan(p, at, to, declarator);
        while (i < to && p->kinds[i] != TAPE_SEMI && !p->failed)
        {
            if (p->kinds[i] == TAPE_ASSIGN)
            {
                const uint32_t value_end = tape_seq_scan(p, i + 1u, to, (UINT64_C(1) << TAPE_COMMA) | semicolon);
                tape_seq_full(p, i + 1u, value_end);
                i = value_end;
            }
            else
            {
                i = tape_seq_scan(p, i + 1u, to, declarator);
            }
        }
        p->failed |= i >= to;
        next = i + 1u;
    }
    else
    {
        const uint32_t end = tape_seq_scan(p, at, to, semicolon);
        p->failed |= end >= to;
        tape_seq_full(p, at, end);
        next = end + 1u;
    }
    p->depth -= 1;
    return next;
}

// ---------------------------------------------------------------------------------------------------------------------
// One full expression: parsed, its modified names given slots, walked; then its statement expressions' statements.
// `outer` carries the tokens and the brackets' partners (its pos, end and tables are its own).

static void tape_seq_full(TapeSeqParse* outer, uint32_t start, uint32_t end)
{
    TapeCC* const cc = outer->cc;
    const uint32_t count = end - start;
    const uint32_t capacity = 2u * count + 8u;
    const uint64_t mark = cc->seq_scratch_used;
    const uint8_t* const scratch = cc->seq_scratch;
    TapeSeqParse p = {
        .cc = cc,
        .kinds = outer->kinds,
        .data = outer->data,
        .match = outer->match,
        .base = outer->base,
        .pos = start,
        .end = end,
        .nodes = (TapeSeqNode*)tape_seq_alloc(cc, (uint64_t)capacity * sizeof(TapeSeqNode)),
        .node_capacity = capacity,
        .blocks = (uint32_t*)tape_seq_alloc(cc, (uint64_t)count * 4u + 4u),
        .depth = outer->depth + 1u,
    };
    p.failed = outer->failed || p.nodes == NULL || p.blocks == NULL || end < start || p.depth > BUSTER_TAPE_SEQ_DEPTH;
    if (!p.failed && count != 0)
    {
        const uint32_t root = p.kinds[start] == TAPE_LBRACE ? tape_seq_list(&p) : tape_seq_expr(&p);
        p.failed |= p.pos != end;
        // The modified names: a slot each, given to every node that mentions it.
        uint32_t* const ids = (uint32_t*)tape_seq_alloc(cc, (uint64_t)p.node_count * 4u + 4u);
        uint32_t slots = 0;
        p.failed |= ids == NULL;
        for (uint32_t i = 0; i < p.node_count && !p.failed; i += 1)
        {
            const TapeSeqNode n = p.nodes[i];
            if ((n.kind == TAPE_SEQ_ASSIGN || n.kind == TAPE_SEQ_INCDEC) && n.a != BUSTER_TAPE_SEQ_NONE && p.nodes[n.a].kind == TAPE_SEQ_NAME)
            {
                const uint32_t ident = p.nodes[n.a].a;
                uint32_t slot = 0;
                while (slot < slots && ids[slot] != ident)
                {
                    slot += 1;
                }
                ids[slot] = ident;
                slots += (uint32_t)(slot == slots);
            }
        }
        for (uint32_t i = 0; i < p.node_count && !p.failed && slots != 0; i += 1)
        {
            if (p.nodes[i].kind == TAPE_SEQ_NAME)
            {
                uint32_t slot = 0;
                while (slot < slots && ids[slot] != p.nodes[i].a)
                {
                    slot += 1;
                }
                p.nodes[i].b = slot < slots ? slot : BUSTER_TAPE_SEQ_NONE;
            }
        }
        if (!p.failed && slots != 0)
        {
            TapeSeqCheck s = {
                .nodes = p.nodes,
                .regions = (uint32_t*)tape_seq_alloc(cc, ((uint64_t)p.node_count * 3u + 1u) * 4u),
                .region_count = 1,
                .region_capacity = p.node_count * 3u + 1u,
                .uses = (uint32_t*)tape_seq_alloc(cc, (uint64_t)slots * 12u),
                .saved = (uint32_t*)tape_seq_alloc(cc, (uint64_t)p.node_count * 16u + 8u),
            };
            p.failed |= s.regions == NULL || s.uses == NULL || s.saved == NULL;
            if (!p.failed)
            {
                s.regions[0] = 0;
                memset(s.uses, 0xff, (size_t)slots * 12u);
                tape_seq_visit(&s, root, false);
                if (s.warned)
                {
                    tape_cc_bail_warning(cc, BUSTER_TAPE_SEQ_REASON);
                }
            }
        }
        // Each statement expression's statements, as full expressions of their own.
        for (uint32_t i = 0; i < p.block_count && !p.failed && cc->bail == NULL; i += 1)
        {
            const uint32_t brace = p.blocks[i];
            tape_seq_statements(&p, brace + 1u, tape_seq_partner(&p, brace));
        }
    }
    outer->failed |= p.failed;
    if (cc->seq_scratch == scratch)
    {
        cc->seq_scratch_used = mark;
    }
}

// The second look at the tokens from `start` to `end`, which the first found may be -Wunsequenced's.
static __attribute__((noinline, cold)) void tape_seq_tree(TapeCC* cc, uint32_t start, uint32_t end)
{
    cc->seq_scratch_used = 0;
    const uint8_t* const kinds = cc->kinds;
    const uint32_t* const data = cc->data;
    // The brackets' partners, by a stack of the open ones.
    const uint32_t count = end - start;
    uint32_t* const match = (uint32_t*)tape_seq_alloc(cc, (uint64_t)count * 4u);
    uint32_t* const open = (uint32_t*)tape_seq_alloc(cc, (uint64_t)count * 4u);
    bool failed = match == NULL || open == NULL;
    uint32_t depth = 0;
    for (uint32_t i = start; i < end && !failed; i += 1)
    {
        const uint32_t kind = kinds[i];
        if (kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE)
        {
            open[depth] = i;
            depth += 1;
        }
        else if (kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE)
        {
            failed = depth == 0 || kinds[open[depth - 1u]] + 1u != kind;
            if (!failed)
            {
                depth -= 1;
                match[open[depth] - start] = i;
                match[i - start] = open[depth];
            }
        }
    }
    TapeSeqParse top = { .cc = cc, .kinds = kinds, .data = data, .match = match, .base = start, .failed = failed || depth != 0 };
    tape_seq_full(&top, start, end);
    if (top.failed)
    {
        // Something the parser doesn't take: the full pipeline decides.
        tape_cc_bail_warning(cc, BUSTER_TAPE_SEQ_REASON);
    }
}

// The full expression from `start` to `end` (the window's tokens) where its count of modifications says it may be
// -Wunsequenced's (BUSTER_TAPE_SEQ_END): the first look, and where it can't order every two accesses, the second.
static __attribute__((noinline, cold)) void tape_cc_sequence_check(TapeCC* cc, uint32_t start, uint32_t end)
{
    const uint8_t* const kinds = cc->kinds;
    const uint32_t* const data = cc->data;
    const uint32_t count = end - start;
    const uint32_t blocks = BUSTER_TAPE_SEQ_MIN((count + 63u) / 64u, BUSTER_TAPE_SEQ_LOOK_BLOCKS);
    TapeSeqLook look;
    uint32_t ids[BUSTER_TAPE_SEQ_LOOK_BLOCKS * 64u + 16u];    // the names' identifiers, in order
    uint32_t places[BUSTER_TAPE_SEQ_LOOK_BLOCKS * 64u + 16u]; // and their offsets
    uint32_t names = 0;
    uint64_t named_modified = 0;                              // which of the first 64 names are modified
    uint64_t odd = (uint64_t)(count > BUSTER_TAPE_SEQ_LOOK_BLOCKS * 64u);
    const __m512i iota = _mm512_loadu_si512(tape_seq_iota);
    const __m512i one = _mm512_set1_epi8(1);
    const __m512i assign_first = _mm512_set1_epi8((char)TAPE_ASSIGN);
    const __m512i assign_span = _mm512_set1_epi8((char)(TAPE_PIPE_ASSIGN - TAPE_ASSIGN));
    uint64_t carry_member = 0;
    uint64_t carry_incdec = 0;
    uint64_t carry_star = 0;
    uint64_t carry_lparen = 0;
    uint64_t carry_open = 0;
    int32_t carry_depth = 0;
    for (uint32_t b = 0; b < blocks; b += 1)
    {
        const uint32_t at = start + b * 64u;
        const uint64_t live = _bzhi_u64(~UINT64_C(0), BUSTER_TAPE_SEQ_MIN(count - b * 64u, 64u));
        // The block's kinds, and those one and two tokens on (the window's pad follows its last token).
        const __m512i k = _mm512_maskz_loadu_epi8(live, kinds + at);
        const __m512i next = _mm512_maskz_loadu_epi8(live, kinds + at + 1u);
        const __m512i next2 = _mm512_maskz_loadu_epi8(live, kinds + at + 2u);
        const uint64_t incdec = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_INC)) | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_DEC));
        const uint64_t member = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_DOT)) | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_ARROW));
        const uint64_t lparen = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_LPAREN));
        const uint64_t rparen = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_RPAREN));
        const uint64_t opens = (lparen | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_LBRACKET)) | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_LBRACE))) & live;
        const uint64_t closes = (rparen | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_RBRACKET)) | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_RBRACE))) & live;
        const uint64_t star = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_STAR));
        const uint64_t next_assign = _mm512_cmple_epu8_mask(_mm512_sub_epi8(next, assign_first), assign_span);
        const uint64_t next_incdec = _mm512_cmpeq_epi8_mask(next, _mm512_set1_epi8((char)TAPE_INC)) | _mm512_cmpeq_epi8_mask(next, _mm512_set1_epi8((char)TAPE_DEC));
        const uint64_t next_rparen = _mm512_cmpeq_epi8_mask(next, _mm512_set1_epi8((char)TAPE_RPAREN));
        const uint64_t next_inner = _mm512_cmpeq_epi8_mask(next, _mm512_set1_epi8((char)TAPE_DOT)) | _mm512_cmpeq_epi8_mask(next, _mm512_set1_epi8((char)TAPE_ARROW)) |
                                    _mm512_cmpeq_epi8_mask(next, _mm512_set1_epi8((char)TAPE_LBRACKET));
        const uint64_t next2_modifies = _mm512_cmple_epu8_mask(_mm512_sub_epi8(next2, assign_first), assign_span) |
                                        _mm512_cmpeq_epi8_mask(next2, _mm512_set1_epi8((char)TAPE_INC)) | _mm512_cmpeq_epi8_mask(next2, _mm512_set1_epi8((char)TAPE_DEC));
        const uint64_t after_member = (member << 1) | carry_member;
        const uint64_t after_incdec = (incdec << 1) | (carry_incdec >> 1);
        const uint64_t after_incdec2 = (incdec << 2) | carry_incdec;
        const uint64_t after_star = (star << 1) | carry_star;
        const uint64_t after_lparen = (lparen << 1) | carry_lparen;
        // A name: an identifier that isn't a member's. Modified: `x =`, `x++`, `++x` (not `++x->m`, `++x[i]`), `(x) =`,
        // `(x)++` and `++(x)` (`*x =` modifies *x). A `(T)++y` cast reads as `(T)` modified, which no other `T` mentions.
        const uint64_t name = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_IDENT)) & ~after_member & live;
        const uint64_t modified = name & ((next_assign & ~after_star) | next_incdec | (after_incdec & ~next_inner) |
                                          (after_lparen & next_rparen & (next2_modifies | after_incdec2)));
        odd |= (_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_ELLIPSIS)) | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_SEMI)) |
                (rparen & next_rparen & next2_modifies) | (lparen & after_lparen & after_incdec2)) & live;
        // The depths: each token adds the bracket before it that opens and takes away its own that closes.
        __m512i depth = _mm512_sub_epi8(_mm512_maskz_mov_epi8(((opens << 1) | carry_open) & live, one), _mm512_maskz_mov_epi8(closes, one));
        depth = BUSTER_TAPE_SEQ_SCAN(depth, iota, 1u);
        depth = BUSTER_TAPE_SEQ_SCAN(depth, iota, 2u);
        depth = BUSTER_TAPE_SEQ_SCAN(depth, iota, 4u);
        depth = BUSTER_TAPE_SEQ_SCAN(depth, iota, 8u);
        depth = BUSTER_TAPE_SEQ_SCAN(depth, iota, 16u);
        depth = BUSTER_TAPE_SEQ_SCAN(depth, iota, 32u);
        depth = _mm512_add_epi8(depth, _mm512_set1_epi8((char)carry_depth));
        look.depth[b] = depth;
        look.modified[b] = modified;
        look.opens[b] = opens;
        look.commas[b] = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_COMMA)) & live;
        look.colons[b] = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_COLON)) & live;
        look.assigns[b] = _mm512_cmple_epu8_mask(_mm512_sub_epi8(k, assign_first), assign_span) & live;
        look.orders[b] = (_mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_AMPAMP)) | _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_PIPEPIPE)) |
                          _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)TAPE_QUESTION)) | look.colons[b]) & live;
        // The names' identifiers and offsets, packed in order, 16 lanes at a time.
        named_modified |= (uint64_t)(names < 64u) * (_pext_u64(modified, name) << (names & 63u));
        // (Written out four times: a loop's steps are counted, tools/ci/compile-count.sh.)
        const __m512i offsets = _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_castsi512_si128(iota)), _mm512_set1_epi32((int32_t)(b * 64u)));
        BUSTER_TAPE_SEQ_PACK(ids, places, names, name, data + at, offsets, 0u);
        BUSTER_TAPE_SEQ_PACK(ids, places, names, name, data + at, offsets, 1u);
        BUSTER_TAPE_SEQ_PACK(ids, places, names, name, data + at, offsets, 2u);
        BUSTER_TAPE_SEQ_PACK(ids, places, names, name, data + at, offsets, 3u);
        carry_member = member >> 63;
        carry_incdec = incdec >> 62;
        carry_star = star >> 63;
        carry_lparen = lparen >> 63;
        carry_open = opens >> 63;
        carry_depth = (int8_t)_mm_extract_epi8(_mm512_extracti32x4_epi32(depth, 3), 15);
        odd |= (uint64_t)(carry_depth > 100);
    }
    bool possible = odd != 0;
    // The names mentioned more than once, where one of the mentions modifies: up to 16 names, one conflict detection
    // finds them (each lane: the earlier lanes of its identifier); more, each modified name is compared with all.
    if (names > 16u)
    {
        for (uint32_t b = 0; (b < blocks) & !possible; b += 1)
        {
            uint64_t pending = look.modified[b];
            while ((pending != 0) & !possible)
            {
                const uint32_t m = b * 64u + (uint32_t)__builtin_ctzll(pending);
                const __m512i id = _mm512_set1_epi32((int32_t)data[start + m]);
                for (uint32_t n = 0; (n < names) & !possible; n += 16u)
                {
                    const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffffu, BUSTER_TAPE_SEQ_MIN(names - n, 16u));
                    uint32_t same = (uint32_t)_mm512_mask_cmpeq_epi32_mask(lanes, _mm512_loadu_si512(ids + n), id);
                    while ((same != 0) & !possible)
                    {
                        const uint32_t a = places[n + (uint32_t)__builtin_ctz(same)];
                        const uint32_t lo = BUSTER_TAPE_SEQ_MIN(a, m);
                        const uint32_t hi = a ^ m ^ lo;
                        possible = a != m && !tape_seq_ordered(&look, cc, kinds, data, start, lo, hi);
                        same &= same - 1u;
                    }
                }
                pending &= pending - 1u;
            }
        }
    }
    else
    {
        const __mmask16 present = (__mmask16)_bzhi_u32(0xffffu, names);
        const __m512i conflicts = _mm512_conflict_epi32(_mm512_maskz_loadu_epi32(present, ids));
        const uint32_t modified16 = (uint32_t)named_modified & 0xffffu;
        uint32_t hits = (uint32_t)((_mm512_test_epi32_mask(conflicts, _mm512_set1_epi32((int32_t)modified16)) |
                                    (_mm512_test_epi32_mask(conflicts, conflicts) & (__mmask16)modified16)) & present);
        if (__builtin_expect(hits != 0, 0))
        {
            uint32_t earlier[16];
            _mm512_storeu_si512(earlier, conflicts);
            while ((hits != 0) & !possible)
            {
                const uint32_t j = (uint32_t)__builtin_ctz(hits);
                uint32_t pairs = earlier[j] & (modified16 | (0u - ((modified16 >> j) & 1u)));
                while ((pairs != 0) & !possible)
                {
                    possible = !tape_seq_ordered(&look, cc, kinds, data, start, places[__builtin_ctz(pairs)], places[j]);
                    pairs &= pairs - 1u;
                }
                hits &= hits - 1u;
            }
        }
    }
    if (possible & (cc->bail == NULL))
    {
        tape_seq_tree(cc, start, end);
    }
}

#endif
