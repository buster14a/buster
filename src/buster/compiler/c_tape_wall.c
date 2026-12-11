// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's -Wall variant's checks (#4250, #4243's list 3): what c_tape_wall.h's hooks do in c_tape_w.c's unit.
// -Wall turns on warnings that are off by default; the path leaves a unit wherever the full pipeline could print one of
// them, as it does for the default ones (#3820), so a unit this unit writes is one the full pipeline writes silently
// with -Wall. Each check is the full pipeline's rule where the path holds what the rule reads, and wider where it
// doesn't: the unit leaves, and the full pipeline says what it says. The families, with the full pipeline's own rule
// beside each (c_check_binding.c, c_check_common_warnings.c):
//
//   -Wunused-variable, -Wunused-but-set-variable  a block's object (an automatic or a static one) its scope ends without
//       naming (check_input_binding_answers' `selected`), or that every use of sets: the target of an assignment, an
//       increment or a compound assignment whose holder is an expression statement's `;`, a for statement's step or a
//       comma's left operand (check_input_discarded_set); a volatile one's increment is a read
//   -Wunused-local-typedef  a block's typedef its scope never names
//   -Wunused-function, -Wunused-variable, -Wunused-const-variable  a file-scope function or object with internal
//       linkage that nothing names (a function's own body's call counts), but an inline function's or a `used` one,
//       or one's every declaration is a system header's (#4800)
//   -Wuninitialized  a plain scalar automatic object read before anything writes it (the full pipeline's first read
//       before its first write, which its flow analysis then proves), in the order the path compiles, which is the
//       text's but for a for statement's step: a name the step reads unset must be written on every way through the
//       body (a continue or a label before the write makes it not), and is unset again past the loop, which may run no
//       time; its address taken, or an asm statement's output, counts as a write
//   -Wunused-label  a label no goto and no `&&` names
//   -Wfor-loop-analysis  a for statement whose condition is variables and operators alone, none of which the condition,
//       the step or the body changes, with no return, break or goto in it; and a step `i++` repeated as the body
//       block's last statement
//   -Wlogical-op-parentheses  && inside || without parentheses
//   -Wchar-subscripts  a subscript of plain char's type
//   -Wint-in-bool-context  a << whose value is a truth
//   -Wself-assign  `x = x` of a name, whatever its type (wider: a macro's, which clang is quiet on, leaves too, but
//       for `x = (x)` whose parentheses a macro's body wrote)
//   -Wtautological-negation-compare, -Wtautological-overlap-compare, -Wtautological-bitwise-compare  clang's CFG
//       builder's: read from the tokens beside a logical operator or an equality (below, tape_wall_logic)
//   -Wunknown-pragmas  in the front: a #pragma no handler knows (front_pragma_unknown), which leaves there
//
// With -Wpedantic, -pedantic or -pedantic-errors (#4648), what the full pipeline gives that the plain unit takes: a unit
// without a token (-Wempty-translation-unit), a directive between a macro's arguments (-Wembedded-directive, in the
// front), GNU's \e (in the front), a cast of a record to a record (wider than clang's own type's), a zero-length array
// (-Wzero-length-array), an empty record (-Wgnu-empty-struct, -pedantic's), and a name that isn't a constant in a
// constant expression's operand a short circuit doesn't evaluate (-Wgnu-folding-constant). The rest of what they turn on the plain
// unit leaves for already (a GNU line marker, a delimited escape, a cast to a union, [[]] attributes, a range designator,
// a complex initializer's components). With -Wformat=2 or -Wformat-nonliteral, a format-checked call whose format isn't a
// string literal leaves (tape_cc_format_check).
//
// With -Wextra, its three the full pipeline gives (c_check_warning_policy.c's `wextra`, #4250's third slice):
//
//   -Wunused-parameter  a definition's named parameter its body never names (check_input_binding_answers' `parameter`),
//       wider for one marked unused, whose attribute the path doesn't keep. The -Wall variant that reports (c_tape_wr.c,
//       #4647) says it instead, at the body's end in the parameters' order, as the full pipeline does: each name's token
//       is found in the definition's header (tape_cc_header_take's copy, with its places), and one with the unused
//       attribute, or that a later parameter's type names, is quiet; a name it can't place leaves
//   -Wunused-but-set-parameter  one every use of sets, by -Wunused-but-set-variable's rule (the full pipeline's asks a
//       scalar whose address isn't taken, which the path's reading of a setting gives, and leaves a record's too); the
//       -Wall variant that reports keeps one with the unused attribute untracked, quiet as the full pipeline is (#4675)
//   -Wsign-compare  a comparison of integers whose common type is unsigned and whose operands' promoted types differ in
//       sign (check_common_sign_compare), but where the signed operand can't be negative: a constant that isn't, a value
//       of a narrower unsigned type or _Bool, a truth (a comparison's, a logical operator's, a `!`'s); for == and != an unsigned constant whose bits the common
//       type's sign bit doesn't reach, and a relational operator's unsigned 0 that makes it clang's tautology (wider
//       where the full pipeline's ranges prove more: a mask's, a cast's, a remainder's)
//
// A name any declaration of marks unused (__attribute__((unused)), kept in the attributes' rarer record by
// tape_wall_attribute, #4673) is never unused nor only set, as with clang.
//
// Each family leaves only where the command turns it on (CTapeRequest.wall_families, tape_wall_on): the driver asks the
// full pipeline's own policy of each with the command's options (check_driver_tape_families), so -Wno-NAME and a group
// named alone (-Wunused-parameter) are the full pipeline's too. A source's pragma that turns one on leaves in the front.
//
// The words: one a name (TapeWall.words), the block's binding's, which a binding in a block saves beside its undo
// record (TapeWall.undone) and its scope's end checks and gives back.

#ifndef BUSTER_C_TAPE_WALL_C
#define BUSTER_C_TAPE_WALL_C

#define BUSTER_TAPE_WALL_TRACKED 0x01u // a block's object or typedef its scope's end asks about
#define BUSTER_TAPE_WALL_NAMED 0x02u   // named since its declaration
#define BUSTER_TAPE_WALL_PARAM 0x04u // a definition's parameter (-Wextra's)
#define BUSTER_TAPE_WALL_UNSET 0x08u   // a plain scalar automatic object nothing has written yet
#define BUSTER_TAPE_WALL_STATIC 0x10u  // a file-scope function or object with internal linkage
#define BUSTER_TAPE_WALL_LISTED 0x20u  // in TapeWall.statics
#define BUSTER_TAPE_WALL_TYPEDEF 0x40u // a block's typedef: its name read as a specifier is its use
#define BUSTER_TAPE_WALL_MARKED 0x80u  // a file-scope name a declaration of marked unused: never unused (#4673)
#define BUSTER_TAPE_WALL_SYSTEM 0x200u // (reporting variant) every declaration of a listed static is a system header's (#4800)
// Above the bits, the uses of it that aren't only its setting, counted: a setting whose value is used counts as one, and
// a comma or a cast to void that discards it after all takes it back (tape_wall_discarded).
#define BUSTER_TAPE_WALL_READ 0x100u
#define BUSTER_TAPE_WALL_ASSIGN_COUNTED 0x80000000u // in an assignment operator's `c`: its name's setting counted a read
#define BUSTER_TAPE_WALL_BASE_COMMA 0x40000000u     // in an expression's bottom's `c`: a comma operator was read there

// The parameters of a definition the reporting -Wall variant can say unused (#4647): a function with more leaves.
#define BUSTER_TAPE_WALL_SAID_PARAMS 64u

// The for statements open, each with its condition's variables: deeper ones leave.
#define BUSTER_TAPE_WALL_LOOPS 64u
#define BUSTER_TAPE_WALL_LOOP_NAMES 8u

typedef struct TapeWallLoop TapeWallLoop;
struct TapeWallLoop
{
    uint32_t control;          // its control's index
    uint32_t names[BUSTER_TAPE_WALL_LOOP_NAMES];
    uint32_t name_count;
    uint32_t jumps;            // TapeWall.jumps as it opened
    uint32_t step;             // the step's name where the step is a name's ++ or -- alone, else 0
    uint8_t step_increments;
    uint8_t simple;            // a condition of variables and operators that names at least one variable
    uint8_t changed;
    // -Wuninitialized's: the unset names the step reads (before the body in the text, after it when run), and which of
    // them the body has written on every way to the step; a continue of this loop, or a label inside it, before such a
    // write makes it not.
    uint8_t pending_count;
    uint8_t written;           // a bit a pending name
    uint8_t continued;
    uint32_t pending[BUSTER_TAPE_WALL_LOOP_NAMES];
};

typedef struct TapeWall TapeWall;
struct TapeWall
{
    uint32_t* words;           // by identifier (BUSTER_TAPE_WALL_*)
    uint32_t* undone;          // beside TapeCC.undo: the word a block's binding replaced
    uint32_t* statics;         // the file-scope names with internal linkage, as declared
    uint32_t static_count;
    uint32_t paren_target;     // a name alone in parentheses an assignment's operator follows, `(n) = `, until it is pushed
    uint32_t last_set;         // the name whose setting by the last assignment, ++ or -- counted a read (0: none)
    uint32_t target_counted;   // the name just read is an assignment's target whose setting counted a read
    uint32_t jumps;            // the returns, breaks and gotos read
    uint8_t goto_reached;      // a goto or a label's address in code something reaches: a label may be reached (#4731)
    uint8_t top_entry;         // the function body's outermost statement now open began in code nothing reaches
    uint8_t tail_dead;         // the function's rest is code nothing reaches, its labels too (#4731)
    uint32_t families;         // the families the command turns on (CTapeRequest.wall_families)
    uint32_t truths;           // a comparison's operands that are truths, 1 the left's and 2 the right's, while it reduces
    uint32_t tokens;           // a token at file scope was read: the unit isn't empty (-Wempty-translation-unit)
    uint32_t constant_dead;    // the dead code's depth of the constant expression being read (tape_cc_constant)
    uint32_t loop_count;
    TapeWallLoop loops[BUSTER_TAPE_WALL_LOOPS];
#if BUSTER_TAPE_REPORT
    // The -Wall variant that reports (c_tape_wr.c, #4647): the function's parameters the body's end may have to say
    // unused, in their order, each with its name's token as the text has it (tape_wall_parameter_spot), and the parameter
    // list's brackets in the definition's header while its parameters are bound.
    uint32_t param_count;
    uint32_t list_open;        // the list's `(` in the header (0: not looked for yet; UINT32_MAX: not found)
    uint32_t list_close;
    // The places of the tokens of the last file-scope definition's header, before its body's `{`, beside
    // TapeCC.header_kinds and header_data (tape_cc_header_take): header_count of them, 0 where it took none.
    uint32_t header_count;
    uint32_t header_places[BUSTER_TAPE_PRETTY_HEADER];
    uint32_t header_origins[BUSTER_TAPE_PRETTY_HEADER];
    uint32_t param_idents[BUSTER_TAPE_WALL_SAID_PARAMS];
    uint8_t param_known[BUSTER_TAPE_WALL_SAID_PARAMS];   // its spot was found (2: nothing is said of it: it has the
                                                         // unused attribute, or a system header has its definition)
    uint8_t param_unused[BUSTER_TAPE_WALL_SAID_PARAMS];  // the body's end found it unused
    TapeReportSpot param_spots[BUSTER_TAPE_WALL_SAID_PARAMS];
#endif
};

static void tape_wall_set(TapeCC* cc, uint32_t ident, bool address);

// Whether a write now reaches what follows, for -Wuninitialized (#4731): not in code the generator doesn't keep (a
// short circuit's or a ?:'s operand it doesn't evaluate, a constant condition's branch never taken, sizeof's or typeof's
// operand) nor in code no way reaches (after a return, a goto, a break or a continue, before a switch's first case). The
// full pipeline's flow analysis discards such a write; one the generator can't tell (`if (c && 0)`) still counts.
static inline bool tape_wall_reaches(const TapeCC* cc)
{
    return (cc->dead | cc->unreachable | cc->unevaluated | cc->wall->tail_dead) == 0;
}

// tape_wall_reaches without the unevaluated term: whether code about to open an unevaluated operand (a sizeof's)
// is itself reached, for the warnings that operand can still earn (an indirect variable array's sizeof).
static bool tape_wall_reaches_open(const TapeCC* cc)
{
    return (cc->dead | cc->unreachable | cc->wall->tail_dead) == 0;
}

// Whether the command turns on any of the families `bits` (BUSTER_C_TAPE_WALL_*): the variant leaves for those alone.
static inline bool tape_wall_on(const TapeCC* cc, uint32_t bits)
{
    return (cc->wall->families & bits) != 0;
}

static bool tape_wall_init(TapeCC* cc, TapeArena* arena)
{
    TapeWall* const wall = (TapeWall*)tape_arena_bump(arena, sizeof(TapeWall), 64u);
    bool ok = wall != NULL;
    if (ok)
    {
        memset(wall, 0, sizeof(*wall));
        wall->words = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u);
        wall->undone = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_UNDO_MAX * 4u);
        wall->statics = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u);
        ok = wall->words != NULL && wall->undone != NULL && wall->statics != NULL;
        wall->families = cc->request->wall_families;
    }
    cc->wall = wall;
    return ok;
}

// Whether the identifier `id` is one of the unused attribute's spellings: GNU's `unused`, with or without its underscores
// (GNU's `maybe_unused` is an attribute clang doesn't know, #4673, which leaves the unit).
static bool tape_wall_unused_spelling(const TapeCC* cc, uint32_t id)
{
    const char* const text = tape_ident_text(cc->tape->names, id);
    const uint32_t length = tape_ident_length(cc->tape->names, id);
    static const char* const spellings[] = { "unused", "__unused__" };
    bool found = false;
    for (uint32_t i = 0; i < sizeof(spellings) / sizeof(spellings[0]); i += 1)
    {
        found |= strlen(spellings[i]) == length && memcmp(spellings[i], text, length) == 0;
    }
    return found;
}

// An attribute without arguments read into `attributes` (tape_cc_attributes), `id` its name: the unused attribute's
// spellings are kept in the attributes' rarer record (TapeRareAttributes.unused, #4673), which the unused checks read.
static __attribute__((noinline, cold)) void tape_wall_attribute(TapeCC* cc, TapeAttributes* attributes, uint32_t id)
{
    if (tape_wall_unused_spelling(cc, id))
    {
        TapeRareAttributes* const rare = tape_cc_rare_make(cc, attributes);
        if (rare != NULL)
        {
            rare->unused = 1;
        }
    }
}

// Whether a declaration's attributes, its specifiers' `a` and its declarator's `b`, mark it unused (#4673).
static inline bool tape_wall_marked(const TapeCC* cc, const TapeAttributes* a, const TapeAttributes* b)
{
    return ((a->rare | b->rare) != 0) && (tape_cc_rare(cc, a)->unused | tape_cc_rare(cc, b)->unused) != 0;
}

// A change of `ident` (an assignment's target, ++ or --, its address): the open for statements whose condition names it
// have a changed variable.
static __attribute__((noinline)) void tape_wall_changed(TapeCC* cc, uint32_t ident)
{
    TapeWall* const wall = cc->wall;
    for (uint32_t l = 0; l < wall->loop_count; l += 1)
    {
        TapeWallLoop* const loop = wall->loops + l;
        for (uint32_t n = 0; n < loop->name_count && n < BUSTER_TAPE_WALL_LOOP_NAMES; n += 1)
        {
            loop->changed |= (uint8_t)(loop->names[n] == ident);
        }
    }
}

// A name's word as a use leaves it: `read` a use that isn't only its setting, `written` an assignment's target (whose
// value is still unset until the assignment ends, tape_wall_assigned), `address` its address taken (a write, to
// -Wuninitialized), `evaluated` where code reads it.
static uint32_t tape_wall_used(TapeCC* cc, uint32_t ident, uint32_t word, bool read, bool written, bool address, bool evaluated)
{
    uint32_t result = word;
    // (A function's own body naming it is a use of it, as the full pipeline counts it.)
    if ((word & (BUSTER_TAPE_WALL_TRACKED | BUSTER_TAPE_WALL_STATIC)) != 0)
    {
        result |= BUSTER_TAPE_WALL_NAMED;
    }
    result += read && (word & BUSTER_TAPE_WALL_TRACKED) != 0 ? BUSTER_TAPE_WALL_READ : 0u;
    if ((word & BUSTER_TAPE_WALL_UNSET) != 0 && evaluated)
    {
        if (address)
        {
            // (Where it doesn't reach the read, the name stays unset, #4731.)
            result &= tape_wall_reaches(cc) ? ~BUSTER_TAPE_WALL_UNSET : ~0u;
            tape_wall_set(cc, ident, true);
        }
        else if (!written && tape_wall_reaches(cc))
        {
            // (A read in code nothing reaches, as its writes there, is no flow analysis's, #4731.)
            if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_UNINITIALIZED))
            {
                tape_cc_bail_warning(cc, "a local object read before anything writes it (-Wuninitialized)");
            }
        }
    }
    else if ((word & BUSTER_TAPE_WALL_UNSET) != 0 && read && !written &&
             tape_wall_on(cc, BUSTER_C_TAPE_WALL_UNINITIALIZED))
    {
        // (An unevaluated operand's read: only an indirect variable array's sizeof evaluates it after all, at its
        // close, where this count has moved since its open and the sizeof stood in reached code.)
        cc->unevaluated_unset_reads += 1;
    }
    return result;
}

// Whether a setting under the operator `op` makes a value nothing uses, as the full pipeline's check_input_discarded_set
// reads it: the operator's own holder is an expression statement's `;` (its bottom, BUSTER_TAPE_EXPR_DISCARD in its
// `c`, BUSTER_TAPE_WALL_BASE) or a for statement's step, before any comma operator there (a comma's right operand is
// read); or a statement expression's statement's (its last, which gives its value, too: wider). Parentheses around the
// setting hold it: it is read. A comma's left operand is discarded too, which the comma's look takes back
// (tape_wall_discarded).
static bool tape_wall_discarding(const TapeOp* op)
{
    return (op->kind == TAPE_OP_BASE && (op->c & (BUSTER_TAPE_EXPR_DISCARD | BUSTER_TAPE_WALL_BASE_COMMA)) == BUSTER_TAPE_EXPR_DISCARD) ||
           (op->kind == TAPE_OP_PAREN && op->token == TAPE_SEMI);
}

// A comma operator's left operand, of the shape `shape`, is discarded: where an assignment, ++ or -- of a name made it,
// that setting, which the use's look (tape_wall_named) counted as a read, is the name's setting alone, and the read is
// taken back. The operator's operands after it are read (BUSTER_TAPE_WALL_BASE_COMMA).
static void tape_wall_discarded(TapeCC* cc, uint32_t shape)
{
    TapeWall* const wall = cc->wall;
    if ((shape & BUSTER_TAPE_LAST_MODIFIED) != 0 && wall->last_set != 0 && (wall->words[wall->last_set] & BUSTER_TAPE_WALL_TRACKED) != 0)
    {
        uint32_t* const word = wall->words + wall->last_set;
        *word -= *word >= BUSTER_TAPE_WALL_READ ? BUSTER_TAPE_WALL_READ : 0u;
    }
    wall->last_set = 0;
    if (cc->otop->kind == TAPE_OP_BASE)
    {
        cc->otop->c |= BUSTER_TAPE_WALL_BASE_COMMA;
    }
}

// A name an expression's operand is (tape_expr_push_ident): `at` its token, `data` its data, the token after it at
// at[1]. Its operator says what the use is: an assignment's target sets it, as an increment's or a compound
// assignment's does where the expression's value is discarded (the operator is the expression's first, or alone
// inside an increment that is); its address is taken under a unary & of the name alone.
static __attribute__((noinline)) void tape_wall_named(TapeCC* cc, const uint8_t* at, const uint32_t* data)
{
    TapeWall* const wall = cc->wall;
    const uint32_t ident = data[0];
    const uint32_t next = at[1];
    const TapeOp* const op = cc->otop;
    const bool part = next == TAPE_LBRACKET || next == TAPE_DOT || next == TAPE_ARROW || next == TAPE_LPAREN;
    const bool unary = op->kind == TAPE_OP_UNARY;
    const uint32_t prefix = unary && !part ? op->token : 0u;
    // `(n) = `, a macro's assignment to its argument: the name alone in parentheses is the target, but under a unary
    // operator, `*(p) = `, which sets what it points to and reads p.
    const bool parenthesized = next == TAPE_RPAREN && op->kind == TAPE_OP_PAREN && op->token == 0 && op[-1].kind != TAPE_OP_UNARY &&
                               at[2] >= TAPE_ASSIGN && at[2] <= TAPE_PIPE_ASSIGN;
    const uint32_t setting = parenthesized ? at[2] : next;
    const bool assigned = setting == TAPE_ASSIGN && !unary;
    const bool compound = setting > TAPE_ASSIGN && setting <= TAPE_PIPE_ASSIGN && !unary;
    wall->paren_target = parenthesized && assigned ? ident : 0u;
    const bool post = next == TAPE_INC || next == TAPE_DEC;
    const bool pre = prefix == TAPE_INC || prefix == TAPE_DEC;
    const bool address = prefix == TAPE_AMP;

    const uint32_t after = post ? at[2] : next;
    // (A window's end there is taken as the expression's: a for statement's step replayed ends so.)
    const bool ends = after == TAPE_SEMI || after == TAPE_RPAREN || after == TAPE_COMMA || after == TAPE_END || after == TAPE_EOF;
    // A setting whose value is used is a read of it too, as the full pipeline counts it: only one whose value nothing
    // uses sets alone.
    // (A volatile object's increment or compound assignment is a read too.)
    const bool steady = (tape_cc_own_qualifiers(cc->bindings[ident].type) & BUSTER_TAPE_QUALIFIER_VOLATILE) == 0 || assigned;
    const bool set_only = steady && ((tape_wall_discarding(op) && (assigned || compound || (post && !unary && ends))) || (pre && tape_wall_discarding(op - 1) && ends));
    // (A setting that counted a read, which a comma or a cast to void may take back.)
    const bool counted = !set_only && (assigned || compound || post || pre);
    wall->target_counted = counted && (assigned || compound) ? 1u : 0u;
    wall->last_set = counted && (post || pre) ? ident : (assigned || compound ? wall->last_set : 0u);
    const uint32_t word = wall->words[ident];
    if (word != 0)
    {
        wall->words[ident] = tape_wall_used(cc, ident, word, !set_only, assigned, address, cc->unevaluated == 0);
    }
    if (wall->loop_count != 0 && (assigned || compound || post || pre || address || next == TAPE_DOT))
    {
        tape_wall_changed(cc, ident);
    }
    // `x = x`, `x = (x)` (-Wself-assign): clang's look past parentheses on both sides. A window's end where the right
    // side would be leaves too. A target in parentheses (`(x) = x`, `((p)) = p`, #4731): the name alone inside them, no
    // unary operator before them, then the assignment's operator, read as the plain target's (wider: a macro's).
    uint32_t closing = 0;
    while (next == TAPE_RPAREN && closing < 4u && at[1u + closing] == TAPE_RPAREN && op[-(int32_t)closing].kind == TAPE_OP_PAREN && op[-(int32_t)closing].token == 0)
    {
        closing += 1;
    }
    if (closing != 0 && at[1u + closing] == TAPE_ASSIGN && op[-(int32_t)closing].kind != TAPE_OP_UNARY)
    {
        const uint8_t* const right = at + 1u + closing;
        const uint32_t* const right_data = data + 1u + closing;
        const bool plain = right[1] == TAPE_IDENT && right_data[1] == ident && (right[2] == TAPE_SEMI || right[2] == TAPE_RPAREN || right[2] == TAPE_COMMA || right[2] == TAPE_END);
        const bool paren = right[1] == TAPE_LPAREN && right[2] == TAPE_IDENT && right_data[2] == ident && right[3] == TAPE_RPAREN;
        if ((plain || paren) && tape_wall_on(cc, BUSTER_C_TAPE_WALL_SELF_ASSIGN))
        {
            tape_cc_bail_warning(cc, "an assignment of a parenthesized name to itself (-Wself-assign)");
        }
    }
    if (next == TAPE_ASSIGN)
    {
        const bool plain = at[2] == TAPE_IDENT && data[2] == ident && (at[3] == TAPE_SEMI || at[3] == TAPE_RPAREN || at[3] == TAPE_COMMA || at[3] == TAPE_END);
        // (Parentheses a macro's body wrote, ROUND8P's `(x)`, are a macro's: clang is quiet there, TAPE_LPAREN's data.)
        const bool paren = at[2] == TAPE_LPAREN && data[2] == 0 && at[3] == TAPE_IDENT && data[3] == ident && at[4] == TAPE_RPAREN;
        if (plain || paren || at[2] == TAPE_END || (at[2] == TAPE_LPAREN && (at[3] == TAPE_END || at[4] == TAPE_END)))
        {
            if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_SELF_ASSIGN))
            {
                tape_cc_bail_warning(cc, "an assignment of a name to itself (-Wself-assign)");
            }
        }
    }
}

// A name that isn't a constant's, read in a constant expression's operand that isn't evaluated (`1 || f()`): the full
// pipeline folds the expression as GNU's extension, which -Wpedantic speaks of (-Wgnu-folding-constant, #4648).
static __attribute__((noinline, cold)) void tape_wall_folded(TapeCC* cc, uint32_t ident)
{
    if (cc->bindings[ident].kind != TAPE_VALUE_IMM)
    {
        tape_wall_pedantic(cc, "a name that isn't a constant in a constant expression's unevaluated operand (-Wgnu-folding-constant)");
    }
}

static inline void tape_wall_name(TapeCC* cc, const uint8_t* at, const uint32_t* data)
{
    const TapeWall* const wall = cc->wall;
    if (__builtin_expect(cc->constant != 0 && cc->dead > wall->constant_dead && cc->unevaluated == 0, 0))
    {
        tape_wall_folded(cc, data[0]);
    }
    // (A name in parentheses an assignment's operator follows, `(x) = x`, is looked at too: -Wself-assign's, #4731.)
    if ((wall->words[data[0]] | wall->loop_count) != 0 || at[1] == TAPE_ASSIGN || (at[1] == TAPE_RPAREN && (at[2] == TAPE_ASSIGN || at[2] == TAPE_RPAREN)))
    {
        tape_wall_named(cc, at, data);
    }
}

// A name used where no operator says how (BUSTER_TAPE_WALL_USE_*).
static __attribute__((noinline)) void tape_wall_use(TapeCC* cc, uint32_t ident, uint32_t use)
{
    TapeWall* const wall = cc->wall;
    const uint32_t word = wall->words[ident];
    // (A step taken whole is read after the body: its unset names are pending, tape_wall_for_step.)
    const bool evaluated = use != BUSTER_TAPE_WALL_USE_UNEVALUATED && use != BUSTER_TAPE_WALL_USE_STEP && cc->unevaluated == 0;
    if (word != 0)
    {
        const bool read = use != BUSTER_TAPE_WALL_USE_STEP;
        wall->words[ident] = tape_wall_used(cc, ident, word, read, use == BUSTER_TAPE_WALL_USE_OUTPUT, use == BUSTER_TAPE_WALL_USE_OUTPUT, evaluated);
    }
    if (use == BUSTER_TAPE_WALL_USE_OUTPUT)
    {
        tape_wall_set(cc, ident, false);
    }
    if (wall->loop_count != 0 && (use == BUSTER_TAPE_WALL_USE_STEP || use == BUSTER_TAPE_WALL_USE_OUTPUT || use == BUSTER_TAPE_WALL_USE_INOUT))
    {
        tape_wall_changed(cc, ident);
    }
}

// A block's binding of `ident`, its undo record's index `undo`: the word it replaces, beside the record; the new binding
// starts with none.
static inline void tape_wall_bind(TapeCC* cc, uint32_t ident, uint32_t undo)
{
    TapeWall* const wall = cc->wall;
    wall->undone[undo] = wall->words[ident];
    wall->words[ident] = 0;
}

#if BUSTER_TAPE_REPORT
// The reporting -Wall variant (#4647): the parameter `ident` its function's body never named is said at the body's end
// (tape_wall_say_parameters), where its name's token was found; true where it will be.
static bool tape_wall_unused_parameter(TapeCC* cc, uint32_t ident)
{
    TapeWall* const wall = cc->wall;
    bool said = false;
    for (uint32_t i = 0; i < wall->param_count && i < BUSTER_TAPE_WALL_SAID_PARAMS; i += 1)
    {
        if (wall->param_idents[i] == ident && wall->param_known[i] != 0)
        {
            // (2: nothing is said of it.)
            wall->param_unused[i] = (uint8_t)(wall->param_known[i] == 1u);
            said = true;
        }
    }
    return said;
}
#endif

static __attribute__((noinline, cold)) void tape_wall_unused(TapeCC* cc, uint32_t ident, uint32_t word)
{
    (void)ident;
    const bool named = (word & BUSTER_TAPE_WALL_NAMED) != 0;
    const bool typedef_name = (word & BUSTER_TAPE_WALL_TYPEDEF) != 0;
    const bool parameter = (word & BUSTER_TAPE_WALL_PARAM) != 0;
    const uint32_t family = typedef_name ? BUSTER_C_TAPE_WALL_UNUSED_LOCAL_TYPEDEF :
                            parameter ? (named ? BUSTER_C_TAPE_WALL_UNUSED_BUT_SET_PARAMETER : BUSTER_C_TAPE_WALL_UNUSED_PARAMETER) :
                            named ? BUSTER_C_TAPE_WALL_UNUSED_BUT_SET_VARIABLE : BUSTER_C_TAPE_WALL_UNUSED_VARIABLE;
#if BUSTER_TAPE_REPORT
    const bool sayable = family == BUSTER_C_TAPE_WALL_UNUSED_PARAMETER && tape_wall_on(cc, family) && !cc->request->quiet;
    const bool said = sayable && tape_wall_unused_parameter(cc, ident);
    if (sayable && !said)
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("an unused parameter whose name it can't place"));
    }
#else
    // (The reporting -Wall variant says an unused parameter, #4647: where it is the first reason, the driver asks it.)
    const bool said = false;
    // (One that only sets a parameter asks it too: the variant finds the parameter's unused attribute, #4675.)
    const bool parameter_family = family == BUSTER_C_TAPE_WALL_UNUSED_PARAMETER || family == BUSTER_C_TAPE_WALL_UNUSED_BUT_SET_PARAMETER;
    cc->tape->bail_reportable |= parameter_family && tape_wall_on(cc, family) && cc->bail == NULL && !cc->request->quiet;
#endif
    if (tape_wall_on(cc, family) && !said)
    {
        tape_cc_bail_warning(cc, typedef_name ? "a block's typedef its scope never names (-Wunused-local-typedef)" :
                                 parameter ? (named ? "a parameter its function only sets (-Wunused-but-set-parameter)" :
                                                      "a parameter its function never names (-Wunused-parameter)") :
                                 !named ? "a block's object its scope never names (-Wunused-variable)" :
                                          "a block's object its scope only sets (-Wunused-but-set-variable)");
    }
}

// A definition's named parameter, just bound (tape_cc_parameters): with -Wextra, its body's end asks about it as about a
// block's object.
#if BUSTER_TAPE_REPORT

// A file-scope definition's header was taken (tape_cc_header_take, TapeCC.header_kinds and header_data from the
// window's `first`, `count` of them): their places beside them, for its parameters' names (`count` 0: none taken).
static void tape_wall_header(TapeCC* cc, uint32_t first, uint32_t count)
{
    TapeWall* const wall = cc->wall;
    const bool taken = count != 0 && count <= BUSTER_TAPE_PRETTY_HEADER && cc->kinds == cc->tape->kinds;
    if (taken)
    {
        memcpy(wall->header_places, cc->tape->places + first, (size_t)count * 4u);
        memcpy(wall->header_origins, cc->tape->origins + first, (size_t)count * 4u);
    }
    wall->header_count = taken ? count : 0u;
}

// The definition's parameter list in its header (wall->list_open, list_close), looked for once a function: the header's
// last token a `)`, and its partner, which a name or a declarator's `)` precedes (not an attribute's). Not found
// (UINT32_MAX): a set-aside body's replay, an old-style definition, an attribute or an asm label before the body, a
// header too long to take.
static void tape_wall_parameter_list(TapeCC* cc)
{
    TapeWall* const wall = cc->wall;
    const uint8_t* const kinds = cc->header_kinds;
    const uint32_t count = wall->header_count;
    uint32_t open = UINT32_MAX;
    if (cc->kinds == cc->tape->kinds && count >= 3u && cc->kinds[cc->pos - 1u] == TAPE_LBRACE && kinds[count - 1u] == TAPE_RPAREN)
    {
        uint32_t depth = 0;
        uint32_t at = count - 1u;
        bool more = true;
        while (more)
        {
            depth += kinds[at] == TAPE_RPAREN ? 1u : 0u;
            depth -= kinds[at] == TAPE_LPAREN ? 1u : 0u;
            more = depth != 0 && at != 0 && kinds[at] != TAPE_LBRACE && kinds[at] != TAPE_RBRACE && kinds[at] != TAPE_SEMI;
            at -= more ? 1u : 0u;
        }
        open = depth == 0 && at != 0 && (kinds[at - 1u] == TAPE_IDENT || kinds[at - 1u] == TAPE_RPAREN) ? at : UINT32_MAX;
    }
    wall->list_open = open;
    wall->list_close = count - 1u;
    // (The header is this definition's alone.)
    wall->header_count = 0;
}

// The token of the parameter `ident`'s name in the list: the first of the list's identifiers that is it, outside a
// member's access, before a `,`, the list's `)`, a `[` or an attribute (a later parameter's type may name it after);
// whether its own declaration (between the list's commas around it) has the unused attribute, which the full pipeline
// keeps quiet on its being unused and on its being only set (#4675), and whether a later parameter's type names it, which the
// full pipeline counts as its use. False where the header doesn't have it as the text does.
static bool tape_wall_parameter_spot(TapeCC* cc, uint32_t ident, TapeReportSpot* spot, bool* attributed, bool* named_later)
{
    TapeWall* const wall = cc->wall;
    const uint8_t* const kinds = cc->header_kinds;
    const uint32_t* const data = cc->header_data;
    uint32_t found = UINT32_MAX;
    uint32_t depth = 0;
    uint32_t start = wall->list_open;
    uint32_t end = wall->list_close;
    for (uint32_t at = wall->list_open + 1u; at < wall->list_close; at += 1)
    {
        const uint32_t kind = kinds[at];
        const bool separates = depth == 0 && kind == TAPE_COMMA;
        start = separates && found == UINT32_MAX ? at : start;
        end = separates && found != UINT32_MAX && end == wall->list_close ? at : end;
        depth += kind == TAPE_LPAREN || kind == TAPE_LBRACKET ? 1u : 0u;
        depth -= (kind == TAPE_RPAREN || kind == TAPE_RBRACKET) && depth != 0 ? 1u : 0u;
        if (found == UINT32_MAX && kind == TAPE_IDENT && data[at] == ident && kinds[at - 1u] != TAPE_DOT && kinds[at - 1u] != TAPE_ARROW)
        {
            const uint32_t next = kinds[at + 1u];
            found = next == TAPE_COMMA || next == TAPE_RPAREN || next == TAPE_LBRACKET || next == TAPE_KW_ATTRIBUTE ? at : UINT32_MAX;
        }
    }
    bool marked = false;
    for (uint32_t at = start + 1u; found != UINT32_MAX && at < end; at += 1)
    {
        marked |= kinds[at] == TAPE_IDENT && at != found && tape_wall_unused_spelling(cc, data[at]);
    }
    // (A later parameter's type that names it, `int n, int a[n]`, is a use of it, which the binding made after the list
    // doesn't see.)
    bool later = false;
    for (uint32_t at = found + 1u; found != UINT32_MAX && at < wall->list_close; at += 1)
    {
        later |= kinds[at] == TAPE_IDENT && data[at] == ident;
    }
    *attributed = marked;
    *named_later = later;
    return found != UINT32_MAX && tape_report_spot_of(cc, TAPE_IDENT, ident, wall->header_places[found], wall->header_origins[found], spot);
}
#endif

static void tape_wall_parameter(TapeCC* cc, uint32_t ident)
{
    TapeWall* const wall = cc->wall;
    // (A naked function's, #4252, never: clang's -Wunused-parameter skips them, as its body may not name them.
    // tape_cc_naked_begin has set TapeCC.frame_rare's bit by the parameters.)
    const bool asked = (cc->frame_rare & 4u) == 0 && tape_wall_on(cc, BUSTER_C_TAPE_WALL_UNUSED_PARAMETER | BUSTER_C_TAPE_WALL_UNUSED_BUT_SET_PARAMETER);
    wall->words[ident] = asked ? (BUSTER_TAPE_WALL_TRACKED | BUSTER_TAPE_WALL_PARAM) : 0u;
#if BUSTER_TAPE_REPORT
    if (asked)
    {
        if (wall->list_open == 0)
        {
            tape_wall_parameter_list(cc);
        }
        const uint32_t index = wall->param_count;
        bool attributed = false;
        bool named_later = false;
        bool known = false;
        if (index < BUSTER_TAPE_WALL_SAID_PARAMS)
        {
            known = wall->list_open != UINT32_MAX && tape_wall_parameter_spot(cc, ident, wall->param_spots + index, &attributed, &named_later);
            // (A definition whose body's `{` a system header wrote is clang's to keep quiet on, where its list is out
            // of the window.)
            const uint32_t brace = cc->pos - 1u;
            const uint32_t origin = cc->kinds == cc->tape->kinds && cc->tape->places[brace] != BUSTER_TAPE_PLACE_NONE ? cc->tape->origins[brace] : BUSTER_TAPE_INCLUSION_NONE;
            const bool system = origin < cc->tape->inclusion_count && cc->tape->inclusions[origin].exact != 0 && cc->tape->inclusions[origin].system != 0;
            wall->param_idents[index] = ident;
            wall->param_known[index] = (uint8_t)(known ? (attributed ? 2u : 1u) : system ? 2u : 0u);
            wall->param_unused[index] = 0;
        }
        wall->param_count = index + 1u;
        // (One a later parameter's type names is used; one with the unused attribute is neither family's, as clang's
        // -Wunused-parameter and DiagnoseUnusedButSetDecl skip it, #4675.)
        wall->words[ident] = known && (named_later || attributed) ? 0u : wall->words[ident];
    }
#endif
}

#if BUSTER_TAPE_REPORT
// The body's end (#4647): the parameters it never named, in their order, as the full pipeline says them after the
// body's other warnings (clang's ActOnFinishFunctionBody): each name's place and its line, the caret under it.
static void tape_wall_say_parameters(TapeCC* cc)
{
    TapeWall* const wall = cc->wall;
    const Tape* const tape = cc->tape;
    for (uint32_t i = 0; i < wall->param_count && i < BUSTER_TAPE_WALL_SAID_PARAMS && cc->bail == NULL; i += 1)
    {
        if (wall->param_unused[i] != 0)
        {
            const TapeReportSpot spot = wall->param_spots[i];
            TapeReport* const report = tape_report_of(cc);
            const TapeInclusion* const inclusion = tape->inclusions + spot.inclusion;
            uint32_t number = 0;
            uint32_t start = 0;
            uint32_t length = 0;
            const bool ok = report != NULL && !tape->report_mapped && tape_report_line(tape, inclusion, spot.place, &number, &start, &length);
            if (!ok)
            {
                tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("an unused parameter's line it doesn't have"));
            }
            else if (inclusion->system == 0)
            {
                const char* const name = tape_ident_text(tape->names, wall->param_idents[i]);
                tape_report_stack(cc, report, spot.inclusion);
                tape_report_format(cc, report, "%.*s:%u:%u: warning: unused parameter '%.*s' [-Wunused-parameter]\n", (int)inclusion->path_length,
                                   (const char*)tape->report_names + inclusion->path, number, spot.place - start + 1u, (int)spot.length, name);
                const TapeReportSnippet snippet = {
                    .line = tape->front_text + start,
                    .length = length,
                    .number = number,
                    .caret = spot.place - start,
                };
                tape_report_snippet(cc, report, &snippet);
                report->warnings += 1;
            }
        }
    }
}
#endif

// The operands of the binary operator about to reduce that are truths (1 the left one, 2 the right one), 0 after it.
static inline void tape_wall_truths(TapeCC* cc, uint32_t truths)
{
    cc->wall->truths = truths;
}

// An integer comparison's operands `a` and `b`, of classes `ca` and `cb`, before their promotions (tape_cc_binary):
// with -Wextra, one whose common type is unsigned and whose promoted operands differ in sign leaves (-Wsign-compare),
// but where the signed operand can't be negative, or the unsigned one or the operator makes clang quiet (above).
static __attribute__((noinline)) void tape_wall_compare(TapeCC* cc, uint32_t token, const TapeValue* a, const TapeValue* b, uint32_t ca, uint32_t cb)
{
    const uint64_t integers = BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128;
    const uint64_t signs = BUSTER_TAPE_CLASSES_SIGNED | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I128);
    if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_SIGN_COMPARE) && tape_class_in(ca, integers) && tape_class_in(cb, integers))
    {
        const uint32_t pa = tape_class_promote(ca);
        const uint32_t pb = tape_class_promote(cb);
        const bool sa = tape_class_in(pa, signs);
        const bool sb = tape_class_in(pb, signs);
        const uint32_t size_a = tape_class_sizes[pa];
        const uint32_t size_b = tape_class_sizes[pb];
        // The usual conversions: the wider operand's sign, at one width a signed type only where both are.
        const bool common_signed = size_a != size_b ? (size_a > size_b ? sa : sb) : (sa && sb);
        if (!common_signed && sa != sb)
        {
            const TapeValue* const s = sa ? a : b;
            const TapeValue* const u = sa ? b : a;
            const bool truth = ((cc->wall->truths >> (sa ? 0u : 1u)) & 1u) != 0;
            const uint32_t original = sa ? ca : cb;
            const uint32_t bits = (size_a > size_b ? size_a : size_b) * 8u;
            const uint64_t mask = bits >= 64u ? UINT64_MAX : (UINT64_C(1) << bits) - 1u;
            const bool narrow_unsigned = original == TAPE_CLASS_U8 || original == TAPE_CLASS_U16 || original == TAPE_CLASS_BOOL;
            bool quiet = (s->kind == TAPE_VALUE_IMM && s->imm >= 0) || narrow_unsigned || s->kind == TAPE_VALUE_FLAGS || truth;
            if (!quiet && u->kind == TAPE_VALUE_IMM && bits <= 64u)
            {
                const uint64_t value = (uint64_t)u->imm & mask;
                // (With the signed operand on the left: `s < 0u` and `s >= 0u` are clang's unsigned zero's tautology.)
                const uint32_t op = sa ? token : tape_token_swapped[token];
                quiet = (token == TAPE_EQ || token == TAPE_NE) ? value < (UINT64_C(1) << (bits - 1u)) :
                                                                 value == 0 && (op == TAPE_LT || op == TAPE_GE);
            }
            if (!quiet)
            {
                if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_SIGN_COMPARE))
                {
                    tape_cc_bail_warning(cc, "a comparison of integers of different signs (-Wsign-compare)");
                }
            }
        }
    }
}

// The binding goes at its scope's end: an object never named or only set, a typedef never named, leaves.
static inline void tape_wall_unbind(TapeCC* cc, uint32_t ident, uint32_t undo)
{
    TapeWall* const wall = cc->wall;
    const uint32_t word = wall->words[ident];
    const bool used = (word & BUSTER_TAPE_WALL_NAMED) != 0 && ((word & BUSTER_TAPE_WALL_TYPEDEF) != 0 || word >= BUSTER_TAPE_WALL_READ);
    if (__builtin_expect((word & BUSTER_TAPE_WALL_TRACKED) != 0 && !used, 0))
    {
        tape_wall_unused(cc, ident, word);
    }
    wall->words[ident] = wall->undone[undo];
}

// Whether a type is one -Wuninitialized follows: a scalar's (an integer, a floating type, a pointer, an enum).
static bool tape_wall_scalar(TapeCC* cc, uint32_t type)
{
    const uint32_t cls = tape_cc_class(cc, type);
    return cls != TAPE_CLASS_ARRAY && cls != TAPE_CLASS_RECORD && cls != TAPE_CLASS_FUNCTION && cls != TAPE_CLASS_VOID;
}

// A block's declaration of `ident` (BUSTER_TAPE_WALL_DECLARE_*), just bound. An automatic scalar is unset until written:
// with an initializer, until the initializer ends (tape_wall_initialized), so that the initializer's own read of it
// leaves (-Wuninitialized's self-initialization). A `used` one is never unused, nor one marked unused (#4673).
static void tape_wall_local(TapeCC* cc, uint32_t ident, uint32_t declare, uint32_t type, bool initialized, const TapeAttributes* a, const TapeAttributes* b)
{
    (void)initialized;
    TapeWall* const wall = cc->wall;
    // (One marked unused is never unused, nor only set, as with clang, #4673.)
    const uint32_t attributes = a->flags | b->flags;
    uint32_t word = (attributes & BUSTER_TAPE_ATTR_USED) == 0 && !tape_wall_marked(cc, a, b) ? BUSTER_TAPE_WALL_TRACKED : 0u;
    word |= declare == BUSTER_TAPE_WALL_DECLARE_TYPEDEF ? BUSTER_TAPE_WALL_TYPEDEF : 0u;
    word |= declare == BUSTER_TAPE_WALL_DECLARE_AUTOMATIC && tape_wall_scalar(cc, type) ? BUSTER_TAPE_WALL_UNSET : 0u;
    wall->words[ident] = word;
}

// An automatic object's initializer has ended: its value is set.
static void tape_wall_initialized(TapeCC* cc, uint32_t ident)
{
    // (Wherever it stands: a declaration's own initializer, which code a label later reaches still sees, as before.)
    cc->wall->words[ident] &= ~BUSTER_TAPE_WALL_UNSET;
}

#if BUSTER_TAPE_REPORT
// Whether the declaration just read is a system header's, by its last token (`cc->pos - 1`, as the parameter code
// reads the definition's `{`): the reporting variant's places and origins say so, where the plain variant's front
// keeps neither. A token in an aliased window (a replay) or one a macro wrote has no place there and counts as a
// user file's: wider, so the unit leaves.
static bool tape_wall_declaration_system(const TapeCC* cc)
{
    const Tape* const tape = cc->tape;
    const uint32_t origin = cc->kinds == tape->kinds && cc->pos != 0 && tape->places[cc->pos - 1u] != BUSTER_TAPE_PLACE_NONE ? tape->origins[cc->pos - 1u] :
                                                                                                                              BUSTER_TAPE_INCLUSION_NONE;
    return origin < tape->inclusion_count && tape->inclusions[origin].exact != 0 && tape->inclusions[origin].system != 0;
}
#endif

// A file-scope declaration of `ident`: a function or an object with internal linkage (`internal`), but an inline
// function, a `used` one and one any declaration of marks unused (#4673), is listed for the unit's end.
static void tape_wall_file(TapeCC* cc, uint32_t ident, bool internal, bool is_inline, const TapeAttributes* a, const TapeAttributes* b, bool function)
{
    TapeWall* const wall = cc->wall;
    const uint32_t attributes = a->flags | b->flags;
    uint32_t word = wall->words[ident];
    // (A declaration marked unused keeps every declaration of the name quiet, #4673: the mark stays.)
    word |= tape_wall_marked(cc, a, b) ? BUSTER_TAPE_WALL_MARKED : 0u;
    if ((word & BUSTER_TAPE_WALL_MARKED) != 0)
    {
        word &= ~BUSTER_TAPE_WALL_STATIC;
    }
    else if (internal && !(function && is_inline) && (attributes & BUSTER_TAPE_ATTR_USED) == 0)
    {
        word |= BUSTER_TAPE_WALL_STATIC;
#if BUSTER_TAPE_REPORT
        // (A listed static clang never says unused for is one every declaration of which is a system header's
        // (#4800): a user file's later declaration of it clears the mark.)
        const bool listed = (word & BUSTER_TAPE_WALL_LISTED) != 0;
        word &= ~BUSTER_TAPE_WALL_SYSTEM;
        word |= (!listed || (wall->words[ident] & BUSTER_TAPE_WALL_SYSTEM) != 0) && tape_wall_declaration_system(cc) ? BUSTER_TAPE_WALL_SYSTEM : 0u;
#endif
        if ((word & BUSTER_TAPE_WALL_LISTED) == 0)
        {
            word |= BUSTER_TAPE_WALL_LISTED;
            wall->statics[wall->static_count] = ident;
            wall->static_count += 1;
        }
    }
    else if (function && is_inline)
    {
        // (A later inline declaration makes the function an inline one, which is never unused.)
        word &= ~BUSTER_TAPE_WALL_STATIC;
    }
    wall->words[ident] = word;
}

// An assignment's operator is pushed: the name its target is alone (0: none, or one in parentheses just read).
static uint32_t tape_wall_target(TapeCC* cc, uint32_t ident)
{
    TapeWall* const wall = cc->wall;
    const uint32_t target = ident != 0 ? ident : wall->paren_target;
    const uint32_t counted = target != 0 && wall->target_counted != 0 ? BUSTER_TAPE_WALL_ASSIGN_COUNTED : 0u;
    wall->paren_target = 0;
    wall->target_counted = 0;
    return target | counted;
}

// An assignment has ended: where its target was a name (its operator's `c`, tape_expr_assign), the name is set.
static void tape_wall_assigned(TapeCC* cc, const TapeOp* op)
{
    const uint32_t name = op->c & ~BUSTER_TAPE_WALL_ASSIGN_COUNTED;
    cc->wall->last_set = (op->c & BUSTER_TAPE_WALL_ASSIGN_COUNTED) != 0 ? name : 0u;
    if (name != 0 && op->token == TAPE_ASSIGN)
    {
        cc->wall->words[name] &= tape_wall_reaches(cc) ? ~BUSTER_TAPE_WALL_UNSET : ~0u;
        tape_wall_set(cc, name, false);
    }
}

static void tape_wall_function_begin(TapeCC* cc, uint32_t name)
{
    (void)name;
    cc->wall->loop_count = 0;
    cc->wall->goto_reached = 0;
    cc->wall->top_entry = 0;
    cc->wall->tail_dead = 0;
#if BUSTER_TAPE_REPORT
    cc->wall->param_count = 0;
    cc->wall->list_open = 0;
#endif
}

// The function's end: a label nothing named leaves (TapeLabel.pad, which tape_wall_label_used sets).
static void tape_wall_function_end(TapeCC* cc)
{
#if BUSTER_TAPE_REPORT
    tape_wall_say_parameters(cc);
#endif
    for (uint32_t i = 0; i < cc->label_count; i += 1)
    {
        if (cc->labels[i].offset != 0 && cc->labels[i].pad == 0)
        {
            if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_UNUSED_LABEL))
            {
                tape_cc_bail_warning(cc, "a label nothing names (-Wunused-label)");
            }
        }
    }
}

#if BUSTER_TAPE_REPORT
// A unit without a token (#4648): -Wempty-translation-unit's "ISO C requires a translation unit to contain at least one
// declaration", the full pipeline's bytes: at the main file's end, before a final newline, with that line and the caret
// after its last byte; a main file of no bytes has no line to show.
static void tape_wall_say_empty_unit(TapeCC* cc)
{
    const Tape* const tape = cc->tape;
    uint32_t main = BUSTER_TAPE_INCLUSION_NONE;
    for (uint32_t i = 0; i < tape->inclusion_count && main == BUSTER_TAPE_INCLUSION_NONE; i += 1)
    {
        main = tape->inclusions[i].parent == BUSTER_TAPE_INCLUSION_NONE && tape->inclusions[i].exact != 0 ? i : main;
    }
    TapeReport* const report = tape_report_of(cc);
    const TapeInclusion* const inclusion = main != BUSTER_TAPE_INCLUSION_NONE ? tape->inclusions + main : NULL;
    const uint8_t* const text = tape->front_text;
    const uint32_t length = inclusion != NULL ? inclusion->text_length : 0u;
    const uint32_t last = inclusion != NULL && length != 0 ? text[inclusion->text + length - 1u] : 0u;
    const bool newline = last == '\n' || last == '\r';
    const uint32_t place = inclusion != NULL ? inclusion->text + length - (newline ? 1u : 0u) : 0u;
    uint32_t number = 0;
    uint32_t start = 0;
    uint32_t line = 0;
    // (A carriage return before the last newline is a line end clang and the snippet may count apart: left.)
    const bool ok = report != NULL && inclusion != NULL && !tape->report_mapped && (last != '\n' || length < 2u || text[place - 1u] != '\r') &&
                    tape_report_line(tape, inclusion, place, &number, &start, &line);
    if (!ok)
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("an empty unit's end it doesn't have"));
    }
    else
    {
        tape_report_format(cc, report, "%.*s:%u:%u: warning: ISO C requires a translation unit to contain at least one declaration [-Wempty-translation-unit]\n",
                           (int)inclusion->path_length, (const char*)tape->report_names + inclusion->path, number, place - start + 1u);
        if (length != 0)
        {
            const TapeReportSnippet snippet = {
                .line = text + start,
                .length = line,
                .number = number,
                .caret = place - start,
            };
            tape_report_snippet(cc, report, &snippet);
        }
        report->warnings += 1;
    }
}
#endif

// A construct -Wpedantic speaks of (#4648), `reason` what it is, at the current token: where the command turns it on, the
// -Wall variant leaves as reportable, and the -Wall variant that reports, which knows the token's file, is quiet in a
// system header's (glibc's `f_handle[0]`), as clang is, and leaves elsewhere (a token a macro's expansion wrote too).
static __attribute__((noinline, cold)) void tape_wall_pedantic(TapeCC* cc, const char* reason)
{
    if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_PEDANTIC) && !cc->request->quiet)
    {
#if BUSTER_TAPE_REPORT
        const Tape* const tape = cc->tape;
        const uint32_t origin = cc->kinds == tape->kinds && tape->places[cc->pos] != BUSTER_TAPE_PLACE_NONE ? tape->origins[cc->pos] : BUSTER_TAPE_INCLUSION_NONE;
        if (origin >= tape->inclusion_count || tape->inclusions[origin].system == 0)
        {
            tape_cc_bail(cc, reason);
        }
#else
        cc->tape->bail_reportable |= cc->bail == NULL;
        tape_cc_bail(cc, reason);
#endif
    }
}

// The unit's end: a function or an object with internal linkage that nothing named leaves, unless every declaration
// of it is a system header's, which clang never says unused for (#4800): the plain variant leaves reportable there as
// tape_wall_pedantic does, and the reporting variant, which knows each declaration's inclusion, stays; a unit without
// a token, with -Wpedantic (-Wempty-translation-unit), leaves for the -Wall variant that reports, which says it.
static void tape_wall_unit_end(TapeCC* cc)
{
    const TapeWall* const wall = cc->wall;
    if (wall->tokens == 0 && tape_wall_on(cc, BUSTER_C_TAPE_WALL_EMPTY_UNIT) && !cc->request->quiet)
    {
#if BUSTER_TAPE_REPORT
        tape_wall_say_empty_unit(cc);
#else
        // (The -Wall variant that reports says it, #4648: where it is the first reason, the driver asks it.)
        cc->tape->bail_reportable |= cc->bail == NULL;
        tape_cc_bail(cc, "a unit without a token (-Wempty-translation-unit)");
#endif
    }
    for (uint32_t i = 0; i < wall->static_count; i += 1)
    {
        const uint32_t word = wall->words[wall->statics[i]];
        if ((word & (BUSTER_TAPE_WALL_STATIC | BUSTER_TAPE_WALL_NAMED)) == BUSTER_TAPE_WALL_STATIC)
        {
            if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_UNUSED_FUNCTION | BUSTER_C_TAPE_WALL_UNUSED_VARIABLE | BUSTER_C_TAPE_WALL_UNUSED_CONST_VARIABLE))
            {
#if BUSTER_TAPE_REPORT
                // (The reporting variant stays for a system header's unused static (#4800), as clang is quiet there.)
                if ((word & BUSTER_TAPE_WALL_SYSTEM) == 0)
                {
                    tape_cc_bail_warning(cc, "a function or an object with internal linkage nothing names (-Wunused-function, -Wunused-variable, -Wunused-const-variable)");
                }
#else
                // (The plain variant knows no inclusion: it leaves reportable, as tape_wall_pedantic does, and the
                // reporting variant stays where every declaration is a system header's.)
                cc->tape->bail_reportable |= cc->bail == NULL && !cc->request->quiet;
                tape_cc_bail_warning(cc, "a function or an object with internal linkage nothing names (-Wunused-function, -Wunused-variable, -Wunused-const-variable)");
#endif
            }
        }
    }
}

static void tape_wall_label_used(TapeCC* cc, TapeLabel* label)
{
    label->pad = 1;
    cc->wall->goto_reached |= (uint8_t)(cc->unreachable == 0);
}

// A statement opened (its control now on top): the function body's outermost one records whether code reaches it.
static void tape_wall_control(TapeCC* cc)
{
    cc->wall->top_entry = cc->control_count == 2u ? (uint8_t)(cc->unreachable != 0) : cc->wall->top_entry;
}

// A label, before it makes what follows reached: where the function's outermost level is code nothing reaches (after a
// return there, or inside a statement that began so) and no goto nor label's address in reached code came before, only
// code nothing reaches can come to it, and so to anything after it: the full pipeline's flow analysis keeps none of the
// rest (musl's recvmsg.c, #4731).
static void tape_wall_label(TapeCC* cc)
{
    TapeWall* const wall = cc->wall;
    const uint32_t top = cc->control_count == 1u ? (uint32_t)(cc->unreachable != 0) : wall->top_entry;
    wall->tail_dead |= (uint8_t)(top & (uint32_t)(wall->goto_reached == 0));
}

static void tape_wall_jump(TapeCC* cc)
{
    cc->wall->jumps += 1;
}

// A continue of the loop `control` (its innermost): a pending name of the step (TapeWallLoop.pending) the body writes
// after it isn't written on every way to the step. A label inside the open for statements (`control` NULL): a goto
// may come to it past the writes before it, which no longer count; one after it does.
static void tape_wall_continue(TapeCC* cc, const TapeControl* control)
{
    TapeWall* const wall = cc->wall;
    for (uint32_t l = 0; l < wall->loop_count; l += 1)
    {
        TapeWallLoop* const loop = wall->loops + l;
        loop->continued |= (uint8_t)(control != NULL && loop->control == (uint32_t)(control - cc->controls));
        loop->written = control == NULL ? 0u : loop->written;
    }
}

// Whether a write now is one on every way through the body of the for statement `loop` to its step: a statement of the
// body itself (not one an if, a loop or a switch inside it holds), an operand no &&, || or ?: makes conditional, no
// continue before it.
static bool tape_wall_definite(TapeCC* cc, const TapeWallLoop* loop)
{
    const uint32_t k = loop->control;
    const uint32_t body = cc->control_count == k + 1u || cc->controls[k + 1u].kind != TAPE_CONTROL_BLOCK ? k + 1u : k + 2u;
    // (A for statement of the body whose first clause is being read, which has no record of its own yet: that clause
    // runs where the for statement is.)
    const uint32_t top = cc->control_count - 1u;
    const bool head = cc->control_count == body + 1u && cc->controls[top].kind == TAPE_CONTROL_FOR &&
                      cc->wall->loops[cc->wall->loop_count - 1u].control != top;
    const bool level = cc->control_count == body || head;
    bool unconditional = true;
    for (const TapeOp* op = cc->otop; op->kind != TAPE_OP_BASE; op -= 1)
    {
        unconditional &= op->kind != TAPE_OP_ANDAND && op->kind != TAPE_OP_OROR && op->kind != TAPE_OP_TERNARY && op->kind != TAPE_OP_DEAD;
    }
    return level && unconditional && !loop->continued && cc->dead == 0;
}

// `ident` written (an assignment's end, an asm output) or its address taken: the open for statements whose step it is
// pending in have it written where the write is definite (tape_wall_definite); an address is one, as the full pipeline
// never warns of an object whose address is taken.
static void tape_wall_set(TapeCC* cc, uint32_t ident, bool address)
{
    TapeWall* const wall = cc->wall;
    for (uint32_t l = 0; l < wall->loop_count; l += 1)
    {
        TapeWallLoop* const loop = wall->loops + l;
        for (uint32_t p = 0; p < loop->pending_count; p += 1)
        {
            if (loop->pending[p] == ident && (address || tape_wall_definite(cc, loop)))
            {
                loop->written |= (uint8_t)(1u << p);
            }
        }
    }
}

// A for statement's condition, at the current token (its `;` where it has none): its variables, where it is
// variables, constants and operators alone (clang's DeclExtractor's simple condition). What the path calls simple is
// at least what the full pipeline does: only a subscript, a member, a call, a string, a dereference, an enumerator or
// a variable that isn't a block's or a parameter's (or is volatile) makes it not; a cast's or sizeof's parentheses are
// read through. A condition the window doesn't hold whole is simple, with no variables known: it leaves at the end.
static void tape_wall_for_scan(TapeCC* cc, TapeWallLoop* loop)
{
    const uint8_t* const kinds = cc->kinds;
    const uint32_t* const data = cc->data;
    uint32_t depth = 0;
    bool simple = true;
    bool whole = false;
    uint32_t previous = TAPE_LPAREN;
    for (uint32_t at = cc->pos; simple && !whole; at += 1)
    {
        const uint32_t kind = kinds[at];
        if (kind == TAPE_END || kind == TAPE_EOF)
        {
            // (Not held whole: leaves at the end unless a change was seen, wider than the full pipeline.)
            loop->name_count = BUSTER_TAPE_WALL_LOOP_NAMES + 1u;
            whole = true;
        }
        else if (kind == TAPE_SEMI && depth == 0)
        {
            whole = true;
        }
        else if (kind == TAPE_LPAREN)
        {
            depth += 1;
        }
        else if (kind == TAPE_RPAREN)
        {
            depth -= depth != 0;
        }
        else if (kind == TAPE_IDENT)
        {
            const uint32_t ident = data[at];
            const TapeValue* const binding = cc->bindings + ident;
            const bool type_name = binding->kind == TAPE_VALUE_TYPEDEF;
            const bool call = kinds[at + 1u] == TAPE_LPAREN && !type_name;
            const bool variable = binding->kind == TAPE_VALUE_LOCAL || binding->kind == TAPE_VALUE_IND_SLOT;
            const bool known = variable && (binding->type & BUSTER_TAPE_TYPE_VOLATILES) == 0;
            simple = type_name || (known && !call);
            bool seen = false;
            for (uint32_t n = 0; known && n < loop->name_count && n < BUSTER_TAPE_WALL_LOOP_NAMES; n += 1)
            {
                seen |= loop->names[n] == ident;
            }
            if (known && !seen)
            {
                if (loop->name_count < BUSTER_TAPE_WALL_LOOP_NAMES)
                {
                    loop->names[loop->name_count] = ident;
                }
                loop->name_count += 1;
                // (An array decays: clang counts that as a change.)
                loop->changed |= (uint8_t)(tape_cc_class(cc, binding->type) == TAPE_CLASS_ARRAY);
            }
        }
        else if (kind == TAPE_KW_SIZEOF || kind == TAPE_KW_ALIGNOF || kind == TAPE_KW_OFFSETOF)
        {
            // Its operand unvisited: to its parentheses' end, or the one name or constant after it.
            uint32_t skip = at + 1u;
            if (kinds[skip] == TAPE_LPAREN)
            {
                uint32_t inner = 1;
                skip += 1;
                while (inner != 0 && kinds[skip] != TAPE_END && kinds[skip] != TAPE_EOF)
                {
                    inner += kinds[skip] == TAPE_LPAREN;
                    inner -= kinds[skip] == TAPE_RPAREN;
                    skip += 1;
                }
                at = skip - 1u;
            }
            else
            {
                at = skip;
            }
        }
        else if (kind == TAPE_STAR)
        {
            // A dereference where no operand ends before the `*`.
            simple = previous == TAPE_IDENT || previous == TAPE_RPAREN || BUSTER_TAPE_KIND_INT(previous) || previous == TAPE_NUMBER ||
                     (previous >= TAPE_KW_FIRST && previous <= TAPE_KW_LAST);
        }
        else
        {
            simple = BUSTER_TAPE_KIND_INT(kind) || kind == TAPE_NUMBER || (kind >= TAPE_TILDE && kind <= TAPE_PIPE_ASSIGN) || kind == TAPE_QUESTION ||
                     kind == TAPE_COLON || kind == TAPE_COMMA || (kind >= TAPE_KW_FIRST && kind <= TAPE_KW_ATOMIC);
        }
        previous = kind;
    }
    loop->simple = (uint8_t)(simple && loop->name_count != 0);
}

static void tape_wall_for_condition(TapeCC* cc, const TapeControl* control)
{
    TapeWall* const wall = cc->wall;
    if (wall->loop_count >= BUSTER_TAPE_WALL_LOOPS)
    {
        tape_cc_bail_warning(cc, "for statements nested deeper than -Wfor-loop-analysis's look");
    }
    else
    {
        TapeWallLoop* const loop = wall->loops + wall->loop_count;
        wall->loop_count += 1;
        *loop = (TapeWallLoop){ .control = (uint32_t)(control - cc->controls), .jumps = wall->jumps };
        tape_wall_for_scan(cc, loop);
    }
}

// A for statement's step, at the current token (its `)` where it has none): a name's ++ or -- alone, for the body's last
// statement's look at the end. The full pipeline orders a read by its place in the text, where the step comes before
// the body that may write what it reads: a name the step names that is unset now leaves (-Wuninitialized), as does a
// step the window doesn't hold whole.
static void tape_wall_for_step(TapeCC* cc, const TapeControl* control)
{
    (void)control;
    TapeWall* const wall = cc->wall;
    TapeWallLoop* const loop = wall->loop_count != 0 ? wall->loops + wall->loop_count - 1u : NULL;
    uint32_t depth = 0;
    bool whole = false;
    for (uint32_t at = cc->pos; !whole; at += 1)
    {
        const uint32_t kind = cc->kinds[at];
        depth += kind == TAPE_LPAREN;
        whole = kind == TAPE_END || kind == TAPE_EOF || (kind == TAPE_RPAREN && depth == 0);
        depth -= kind == TAPE_RPAREN && depth != 0;
        // (A member's name, after . or ->, is no object's.)
        const bool member = at > cc->pos && (cc->kinds[at - 1u] == TAPE_DOT || cc->kinds[at - 1u] == TAPE_ARROW);
        const bool unset = kind == TAPE_IDENT && !member && (wall->words[cc->data[at]] & BUSTER_TAPE_WALL_UNSET) != 0;
        bool listed = false;
        for (uint32_t p = 0; unset && loop != NULL && p < loop->pending_count; p += 1)
        {
            listed |= loop->pending[p] == cc->data[at];
        }
        if (kind == TAPE_END || kind == TAPE_EOF || (unset && (loop == NULL || (!listed && loop->pending_count >= BUSTER_TAPE_WALL_LOOP_NAMES))))
        {
            if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_UNINITIALIZED))
            {
                tape_cc_bail_warning(cc, "a for statement's step that names a local object nothing has written yet (-Wuninitialized)");
            }
        }
        else if (unset && !listed)
        {
            loop->pending[loop->pending_count] = cc->data[at];
            loop->pending_count += 1;
        }
    }
    if (loop != NULL)
    {
        const uint8_t* const kinds = cc->kinds + cc->pos;
        const uint32_t* const data = cc->data + cc->pos;
        const bool post = kinds[0] == TAPE_IDENT && (kinds[1] == TAPE_INC || kinds[1] == TAPE_DEC) && kinds[2] == TAPE_RPAREN;
        const bool pre = (kinds[0] == TAPE_INC || kinds[0] == TAPE_DEC) && kinds[1] == TAPE_IDENT && kinds[2] == TAPE_RPAREN;
        loop->step = post ? data[0] : pre ? data[1] : 0u;
        loop->step_increments = (uint8_t)(post ? kinds[1] == TAPE_INC : kinds[0] == TAPE_INC);
    }
}

// A for statement's body has ended (the current token is the one after it), before its step: the step repeated as the
// body block's last statement, `{ ... i++; }`, leaves. Where the window no longer holds the body's last tokens, it
// leaves too.
static void tape_wall_for_body(TapeCC* cc, const TapeControl* control)
{
    const TapeWall* const wall = cc->wall;
    if (wall->loop_count != 0 && wall->loops[wall->loop_count - 1u].control == (uint32_t)(control - cc->controls) && wall->loops[wall->loop_count - 1u].step != 0)
    {
        const TapeWallLoop* const loop = wall->loops + wall->loop_count - 1u;
        const uint32_t pos = cc->pos;
        const uint8_t* const kinds = cc->kinds;
        const uint32_t* const data = cc->data;
        bool repeated = pos < 5u;
        if (!repeated && kinds[pos - 1u] == TAPE_RBRACE && kinds[pos - 2u] == TAPE_SEMI)
        {
            const uint32_t before = kinds[pos - 5u];
            const uint32_t step = loop->step_increments ? TAPE_INC : TAPE_DEC;
            const bool alone = before == TAPE_SEMI || before == TAPE_LBRACE || before == TAPE_RBRACE;
            const bool post = kinds[pos - 4u] == TAPE_IDENT && data[pos - 4u] == loop->step && kinds[pos - 3u] == step;
            const bool pre = kinds[pos - 3u] == TAPE_IDENT && data[pos - 3u] == loop->step && kinds[pos - 4u] == step;
            repeated = alone && (post || pre);
        }
        if (repeated)
        {
            if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_FOR_LOOP_ANALYSIS))
            {
                tape_cc_bail_warning(cc, "a for statement's step repeated as its body's last statement (-Wfor-loop-analysis)");
            }
        }
    }
}

// A for statement ends, after its step: its condition's variables, where nothing changed them and nothing jumped out,
// leave.
static void tape_wall_for_end(TapeCC* cc, const TapeControl* control)
{
    TapeWall* const wall = cc->wall;
    if (wall->loop_count != 0 && wall->loops[wall->loop_count - 1u].control == (uint32_t)(control - cc->controls))
    {
        wall->loop_count -= 1;
        const TapeWallLoop* const loop = wall->loops + wall->loop_count;
        if (loop->simple && !loop->changed && loop->jumps == wall->jumps)
        {
            if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_FOR_LOOP_ANALYSIS))
            {
                tape_cc_bail_warning(cc, "a for statement whose condition's variables nothing changes (-Wfor-loop-analysis)");
            }
        }
        // The step's pending names: each written on every way through the body, and unset again past the loop, which
        // may have run no time.
        for (uint32_t p = 0; p < loop->pending_count; p += 1)
        {
            if ((loop->written & (1u << p)) == 0)
            {
                if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_UNINITIALIZED))
                {
                    tape_cc_bail_warning(cc, "a for statement's step that reads a local object its body may not write (-Wuninitialized)");
                }
            }
            wall->words[loop->pending[p]] |= BUSTER_TAPE_WALL_UNSET;
        }
    }
    else if (wall->loop_count != 0)
    {
        tape_cc_bail(cc, "a for statement's end that isn't the innermost one -Wfor-loop-analysis follows");
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// -Wtautological-negation-compare, -Wtautological-overlap-compare and -Wtautological-bitwise-compare: what clang's CFG
// builder's observer hears (the full pipeline's c_check_program_cfg.c). The path reads the tokens beside a logical
// operator or an equality in the window, where those warnings' shapes are: an operand named alone (a chain of a name's
// members and constant subscripts, under unary `*`s), its negation, its comparison with a constant. A shape it reads
// whole is decided as the full pipeline decides it, at every integer width an operand could have (32 and 64 bits,
// signed and unsigned) and at a double's and a float's values: the unit leaves where any says always. A shape the
// window doesn't hold whole leaves too.

#define BUSTER_TAPE_WALL_SIDE_NONE 0u    // not a shape of these warnings
#define BUSTER_TAPE_WALL_SIDE_NAME 1u    // a name's chain alone
#define BUSTER_TAPE_WALL_SIDE_NOT 2u     // `!` of one
#define BUSTER_TAPE_WALL_SIDE_COMPARE 3u // a chain compared with a constant
#define BUSTER_TAPE_WALL_SIDE_UNKNOWN 4u // the window ends inside it

#define BUSTER_TAPE_WALL_CONSTANT_INTEGER 1u
#define BUSTER_TAPE_WALL_CONSTANT_REAL 2u
#define BUSTER_TAPE_WALL_CONSTANT_OTHER 3u

typedef struct TapeWallSide TapeWallSide;
struct TapeWallSide
{
    uint32_t kind;             // BUSTER_TAPE_WALL_SIDE_*
    uint32_t first;            // the chain's first token
    uint32_t count;            // and its tokens
    uint32_t op;               // a comparison's operator, the chain its left operand
    uint32_t constant;         // BUSTER_TAPE_WALL_CONSTANT_*
    uint32_t constant_type;    // a constant's TapeNumberType (TAPE_NUMBER_INT for an int constant or an enumerator)
    bool swapped;              // the constant was written first
    int64_t integer;
    double real;
};

// A comparison's operator with its operands swapped.
static uint32_t tape_wall_flip(uint32_t op)
{
    return op == TAPE_LT ? TAPE_GT : op == TAPE_GT ? TAPE_LT : op == TAPE_LE ? TAPE_GE : op == TAPE_GE ? TAPE_LE : op;
}

// The chain at `at`: (`*`)* name (`.` name | `->` name | `[` constant or name `]`)*. Its end (one past), or `at` where
// none starts there; UINT32_MAX where the window ends inside it.
static uint32_t tape_wall_chain(const TapeCC* cc, uint32_t at)
{
    const uint8_t* const kinds = cc->kinds;
    uint32_t i = at;
    while (kinds[i] == TAPE_STAR)
    {
        i += 1;
    }
    uint32_t end = at;
    if (kinds[i] == TAPE_IDENT)
    {
        i += 1;
        bool more = true;
        while (more)
        {
            const uint32_t k = kinds[i];
            if ((k == TAPE_DOT || k == TAPE_ARROW) && kinds[i + 1u] == TAPE_IDENT)
            {
                i += 2;
            }
            else if (k == TAPE_LBRACKET && (BUSTER_TAPE_KIND_INT(kinds[i + 1u]) || kinds[i + 1u] == TAPE_IDENT) && kinds[i + 2u] == TAPE_RBRACKET)
            {
                i += 3;
            }
            else
            {
                more = false;
            }
        }
        end = i;
    }
    // (A window's end inside it or right after it: what follows is unknown.)
    return kinds[i] == TAPE_END || kinds[end] == TAPE_END ? UINT32_MAX : end;
}

// The chain that ends at `last` (inclusive): its first token, or last + 1 where none ends there; UINT32_MAX where the
// window's start cuts it.
static uint32_t tape_wall_chain_back(const TapeCC* cc, uint32_t last)
{
    const uint8_t* const kinds = cc->kinds;
    int64_t i = last;
    uint32_t first = last + 1u;
    bool more = true;
    while (more && i >= 0)
    {
        const uint32_t k = kinds[i];
        if (k == TAPE_RBRACKET && i >= 3 && (BUSTER_TAPE_KIND_INT(kinds[i - 1]) || kinds[i - 1] == TAPE_IDENT) && kinds[i - 2] == TAPE_LBRACKET)
        {
            i -= 3;
        }
        else if (k == TAPE_IDENT && i >= 2 && (kinds[i - 1] == TAPE_DOT || kinds[i - 1] == TAPE_ARROW))
        {
            i -= 2;
        }
        else if (k == TAPE_IDENT)
        {
            first = (uint32_t)i;
            more = false;
        }
        else
        {
            more = false;
        }
    }
    if (more || (first <= last && first == 0u))
    {
        // (The window starts inside it, or at it: a unary `*`, or what comes before, is unknown.)
        first = more || last + 1u != first ? UINT32_MAX : first;
    }
    // A unary `*` before it is its own: one no operand ends before.
    while (first != UINT32_MAX && first <= last && first >= 2u && kinds[first - 1u] == TAPE_STAR && kinds[first - 2u] != TAPE_IDENT &&
           kinds[first - 2u] != TAPE_RPAREN && kinds[first - 2u] != TAPE_RBRACKET && !BUSTER_TAPE_KIND_INT(kinds[first - 2u]) && kinds[first - 2u] != TAPE_NUMBER)
    {
        first -= 1;
    }
    return first;
}

// A constant at `at` (an integer or character constant, its negation, an enumerator, any other number): its kind
// (BUSTER_TAPE_WALL_CONSTANT_*, 0 for none) and value, and its end in `end`.
static uint32_t tape_wall_constant_typed(const TapeCC* cc, uint32_t at, uint32_t* end, int64_t* integer, double* real, uint32_t* number_type)
{
    *number_type = TAPE_NUMBER_INT;
    const uint8_t* const kinds = cc->kinds;
    const uint32_t* const data = cc->data;
    const bool negative = kinds[at] == TAPE_MINUS;
    const uint32_t k = kinds[at + (uint32_t)negative];
    uint32_t constant = 0;
    *end = at + (uint32_t)negative + 1u;
    if (BUSTER_TAPE_KIND_INT(k))
    {
        constant = BUSTER_TAPE_WALL_CONSTANT_INTEGER;
        *integer = (int64_t)data[at + (uint32_t)negative];
    }
    else if (k == TAPE_IDENT && !negative && cc->bindings[data[at]].kind == TAPE_VALUE_IMM)
    {
        constant = BUSTER_TAPE_WALL_CONSTANT_INTEGER;
        *integer = cc->bindings[data[at]].imm;
    }
    else if (k == TAPE_NUMBER)
    {
        const TapeNumber* const number = cc->tape->numbers + data[at + (uint32_t)negative];
        const uint32_t type = number->type;
        *number_type = type;
        if (type <= TAPE_NUMBER_ULLONG)
        {
            constant = BUSTER_TAPE_WALL_CONSTANT_INTEGER;
            *integer = (int64_t)number->bits;
        }
        else if (type == TAPE_NUMBER_DOUBLE || type == TAPE_NUMBER_FLOAT)
        {
            constant = BUSTER_TAPE_WALL_CONSTANT_REAL;
            if (type == TAPE_NUMBER_DOUBLE)
            {
                memcpy(real, &number->bits, 8);
            }
            else
            {
                float f;
                const uint32_t low = (uint32_t)number->bits;
                memcpy(&f, &low, 4);
                *real = f;
            }
        }
        else
        {
            constant = BUSTER_TAPE_WALL_CONSTANT_OTHER;
        }
    }
    *integer = negative ? -*integer : *integer;
    *real = negative ? -*real : *real;
    return constant;
}

static uint32_t tape_wall_constant(const TapeCC* cc, uint32_t at, uint32_t* end, int64_t* integer, double* real)
{
    uint32_t number_type = 0;
    return tape_wall_constant_typed(cc, at, end, integer, real, &number_type);
}

static bool tape_wall_comparison(uint32_t k)
{
    return k >= TAPE_LT && k <= TAPE_NE;
}

// The operand right of a logical operator at `at`, up to a token `ends` takes (the operator's own: what has lower
// precedence than it): its shape, in one pair of parentheses at most (clang looks through them).
static TapeWallSide tape_wall_side(const TapeCC* cc, uint32_t at, bool either)
{
    const uint8_t* const kinds = cc->kinds;
    TapeWallSide side = { .kind = BUSTER_TAPE_WALL_SIDE_NONE };
    const uint32_t open = kinds[at] == TAPE_LPAREN;
    uint32_t i = at + open;
    const bool negated = kinds[i] == TAPE_BANG;
    i += negated;
    const uint32_t inner = negated && kinds[i] == TAPE_LPAREN;
    i += inner;
    uint32_t end = tape_wall_chain(cc, i);
    uint32_t close = 0;
    if (end == UINT32_MAX)
    {
        side.kind = BUSTER_TAPE_WALL_SIDE_UNKNOWN;
    }
    else if (end != i)
    {
        side = (TapeWallSide){ .kind = negated ? BUSTER_TAPE_WALL_SIDE_NOT : BUSTER_TAPE_WALL_SIDE_NAME, .first = i, .count = end - i };
        if (!negated && tape_wall_comparison(kinds[end]))
        {
            uint32_t after = end;
            side.op = kinds[end];
            side.constant = tape_wall_constant_typed(cc, end + 1u, &after, &side.integer, &side.real, &side.constant_type);
            side.kind = side.constant != 0 ? BUSTER_TAPE_WALL_SIDE_COMPARE : BUSTER_TAPE_WALL_SIDE_NONE;
            end = after;
        }
        close = inner;
    }
    else if (!negated)
    {
        // A constant compared with a chain.
        uint32_t after = i;
        int64_t integer = 0;
        double real = 0;
        uint32_t number_type = 0;
        const uint32_t constant = tape_wall_constant_typed(cc, i, &after, &integer, &real, &number_type);
        const uint32_t chain = constant != 0 && tape_wall_comparison(kinds[after]) ? tape_wall_chain(cc, after + 1u) : after + 1u;
        if (chain == UINT32_MAX)
        {
            side.kind = BUSTER_TAPE_WALL_SIDE_UNKNOWN;
        }
        else if (constant != 0 && chain != after + 1u)
        {
            side = (TapeWallSide){ .kind = BUSTER_TAPE_WALL_SIDE_COMPARE, .first = after + 1u, .count = chain - after - 1u, .op = tape_wall_flip(kinds[after]),
                                   .constant = constant, .constant_type = number_type, .swapped = true, .integer = integer, .real = real };
            end = chain;
        }
    }
    if (side.kind != BUSTER_TAPE_WALL_SIDE_NONE && side.kind != BUSTER_TAPE_WALL_SIDE_UNKNOWN)
    {
        // Its parentheses closed, and nothing of higher precedence than the operator after it.
        const bool closed = (close == 0 || kinds[end] == TAPE_RPAREN) && (open == 0 || kinds[end + close] == TAPE_RPAREN);
        const uint32_t next = kinds[end + close + open];
        const bool ends = next == TAPE_RPAREN || next == TAPE_SEMI || next == TAPE_COMMA || next == TAPE_PIPEPIPE || next == TAPE_QUESTION ||
                          next == TAPE_COLON || next == TAPE_RBRACKET || (!either && next == TAPE_AMPAMP);
        side.kind = next == TAPE_END || kinds[end] == TAPE_END ? BUSTER_TAPE_WALL_SIDE_UNKNOWN : closed && ends ? side.kind : BUSTER_TAPE_WALL_SIDE_NONE;
    }
    return side;
}

// The operand left of a logical operator, ending at `last`: its shape, as tape_wall_side's, where the token before it
// starts an operand of the operator (nothing of higher precedence, nor another logical operator of the left chain).
static TapeWallSide tape_wall_side_back(const TapeCC* cc, uint32_t last)
{
    const uint8_t* const kinds = cc->kinds;
    TapeWallSide side = { .kind = BUSTER_TAPE_WALL_SIDE_NONE };
    const uint32_t close = kinds[last] == TAPE_RPAREN;
    const int64_t end = (int64_t)last - close;
    uint32_t first = UINT32_MAX;
    if (end < 1)
    {
        side.kind = BUSTER_TAPE_WALL_SIDE_UNKNOWN;
    }
    else
    {
        // A chain compared with a constant, a constant with a chain, a chain or its negation.
        uint32_t constant_end = 0;
        int64_t integer = 0;
        double real = 0;
        uint32_t number_type = 0;
        const bool negative = end >= 2 && kinds[end - 1] == TAPE_MINUS && BUSTER_TAPE_KIND_INT(kinds[end]);
        const uint32_t constant_first = (uint32_t)end - (uint32_t)negative;
        const uint32_t constant = tape_wall_constant_typed(cc, constant_first, &constant_end, &integer, &real, &number_type);
        if (constant != 0 && constant_end == (uint32_t)end + 1u && constant_first >= 2u && tape_wall_comparison(kinds[constant_first - 1u]))
        {
            const uint32_t chain = tape_wall_chain_back(cc, constant_first - 2u);
            if (chain == UINT32_MAX)
            {
                side.kind = BUSTER_TAPE_WALL_SIDE_UNKNOWN;
            }
            else if (chain <= constant_first - 2u)
            {
                side = (TapeWallSide){ .kind = BUSTER_TAPE_WALL_SIDE_COMPARE, .first = chain, .count = constant_first - 1u - chain,
                                       .op = kinds[constant_first - 1u], .constant = constant, .constant_type = number_type, .integer = integer, .real = real };
                first = chain;
            }
        }
        if (side.kind == BUSTER_TAPE_WALL_SIDE_NONE)
        {
            const uint32_t chain = tape_wall_chain_back(cc, (uint32_t)end);
            if (chain == UINT32_MAX)
            {
                side.kind = BUSTER_TAPE_WALL_SIDE_UNKNOWN;
            }
            else if (chain <= (uint32_t)end)
            {
                // `c op chain`: a constant compared with it; else the chain alone, or `!` of it.
                uint32_t after = 0;
                int64_t value = 0;
                double value_real = 0;
                uint32_t value_type = 0;
                const uint32_t op = chain >= 1u ? kinds[chain - 1u] : TAPE_END;
                uint32_t value_first = chain >= 2u ? chain - 2u : UINT32_MAX;
                value_first -= value_first != UINT32_MAX && value_first >= 1u && kinds[value_first - 1u] == TAPE_MINUS && BUSTER_TAPE_KIND_INT(kinds[value_first]);
                const uint32_t value_constant = tape_wall_comparison(op) && value_first != UINT32_MAX ? tape_wall_constant_typed(cc, value_first, &after, &value, &value_real, &value_type) : 0u;
                if (value_constant != 0 && after == chain - 1u)
                {
                    side = (TapeWallSide){ .kind = BUSTER_TAPE_WALL_SIDE_COMPARE, .first = chain, .count = (uint32_t)end + 1u - chain, .op = tape_wall_flip(op),
                                           .constant = value_constant, .constant_type = value_type, .swapped = true, .integer = value, .real = value_real };
                    first = value_first;
                }
                else
                {
                    const bool negated = chain >= 1u && kinds[chain - 1u] == TAPE_BANG;
                    side = (TapeWallSide){ .kind = negated ? BUSTER_TAPE_WALL_SIDE_NOT : BUSTER_TAPE_WALL_SIDE_NAME, .first = chain, .count = (uint32_t)end + 1u - chain };
                    first = chain - (uint32_t)negated;
                }
            }
        }
        // `!(chain)` alone.
        if (side.kind == BUSTER_TAPE_WALL_SIDE_NAME && close != 0 && first >= 2u && kinds[first - 1u] == TAPE_LPAREN && kinds[first - 2u] == TAPE_BANG)
        {
            side.kind = BUSTER_TAPE_WALL_SIDE_NOT;
            first -= 2u;
        }
        else if (side.kind != BUSTER_TAPE_WALL_SIDE_NONE && side.kind != BUSTER_TAPE_WALL_SIDE_UNKNOWN && close != 0)
        {
            const bool opened = first >= 1u && kinds[first - 1u] == TAPE_LPAREN;
            side.kind = opened ? side.kind : BUSTER_TAPE_WALL_SIDE_NONE;
            first -= opened;
        }
    }
    if (side.kind != BUSTER_TAPE_WALL_SIDE_NONE && side.kind != BUSTER_TAPE_WALL_SIDE_UNKNOWN)
    {
        const uint32_t before = first >= 1u ? kinds[first - 1u] : TAPE_END;
        const bool starts = before == TAPE_LPAREN || before == TAPE_COMMA || before == TAPE_SEMI || before == TAPE_LBRACE || before == TAPE_RBRACE ||
                            (before >= TAPE_ASSIGN && before <= TAPE_PIPE_ASSIGN) || before == TAPE_QUESTION || before == TAPE_COLON ||
                            before == TAPE_KW_RETURN || before == TAPE_LBRACKET;
        side.kind = first == 0u ? BUSTER_TAPE_WALL_SIDE_UNKNOWN : starts ? side.kind : BUSTER_TAPE_WALL_SIDE_NONE;
    }
    return side;
}

static bool tape_wall_same_chain(const TapeCC* cc, const TapeWallSide* a, const TapeWallSide* b)
{
    bool same = a->count == b->count;
    for (uint32_t i = 0; same && i < a->count; i += 1)
    {
        const uint32_t k = cc->kinds[a->first + i];
        same = k == cc->kinds[b->first + i] && ((k != TAPE_IDENT && !BUSTER_TAPE_KIND_INT(k)) || cc->data[a->first + i] == cc->data[b->first + i]);
    }
    return same;
}

static bool tape_wall_compare_at(uint32_t op, uint64_t left, uint64_t right, uint32_t width, bool is_signed)
{
    const uint32_t shift = 64u - width;
    const int64_t signed_left = (int64_t)(left << shift) >> shift;
    const int64_t signed_right = (int64_t)(right << shift) >> shift;
    const uint64_t mask = width == 64u ? UINT64_MAX : (UINT64_C(1) << width) - 1u;
    const bool less = is_signed ? signed_left < signed_right : (left & mask) < (right & mask);
    const bool equal = (left & mask) == (right & mask);
    return op == TAPE_EQ ? equal : op == TAPE_NE ? !equal : op == TAPE_LT ? less : op == TAPE_LE ? less || equal : op == TAPE_GT ? !less && !equal : !less;
}

static bool tape_wall_compare_real(uint32_t op, double left, double right)
{
    return op == TAPE_EQ ? left == right : op == TAPE_NE ? left != right : op == TAPE_LT ? left < right : op == TAPE_LE ? left <= right :
           op == TAPE_GT ? left > right : left >= right;
}

// checkIncorrectLogicOperator's five values, as the full pipeline's check_cfg_analyze: whether clang's observer hears
// the combination, always true or false where neither comparison alone is.
static bool tape_wall_analyze(bool either, const TapeWallSide* one, const TapeWallSide* two, const uint64_t* integers, const double* reals, uint32_t width,
                              bool is_signed)
{
    bool always_true = true;
    bool always_false = true;
    bool one_true = true;
    bool one_false = true;
    bool two_true = true;
    bool two_false = true;
    for (uint32_t i = 0; i < 5; i += 1)
    {
        const bool first = reals != NULL ? tape_wall_compare_real(one->op, reals[i], reals[1]) : tape_wall_compare_at(one->op, integers[i], integers[1], width, is_signed);
        const bool second = reals != NULL ? tape_wall_compare_real(two->op, reals[i], reals[3]) : tape_wall_compare_at(two->op, integers[i], integers[3], width, is_signed);
        const bool combined = either ? first || second : first && second;
        always_true &= combined;
        always_false &= !combined;
        one_true &= first;
        one_false &= !first;
        two_true &= second;
        two_false &= !second;
    }
    return (always_true || always_false) && !one_true && !one_false && !two_true && !two_false;
}

// Two comparisons of one chain with constants: whether the chain's class `cls` (TAPE_CLASS_VOID where it isn't known: any
// width then, and a double or a float) makes them always one truth. An integer comparison's width and signedness are its
// operands' usual conversion's, the chain's class promoted beside each constant's type.
static bool tape_wall_overlap(bool either, const TapeWallSide* one, const TapeWallSide* two, uint32_t cls)
{
    bool heard = false;
    const bool integral = cls >= TAPE_CLASS_I8 && cls <= TAPE_CLASS_U64;
    const bool real = cls == TAPE_CLASS_F32 || cls == TAPE_CLASS_F64;
    if (one->constant == BUSTER_TAPE_WALL_CONSTANT_INTEGER && two->constant == BUSTER_TAPE_WALL_CONSTANT_INTEGER && !real)
    {
        static const uint32_t widths[2] = { 32u, 64u };
        // (The constants' own: int, unsigned, long, unsigned long, and the long longs as the longs.)
        const uint32_t types[2] = { one->constant_type, two->constant_type };
        uint32_t width_known = integral && (cls == TAPE_CLASS_I64 || cls == TAPE_CLASS_U64) ? 64u : 32u;
        bool unsigned_known = integral && (cls == TAPE_CLASS_U32 || cls == TAPE_CLASS_U64);
        for (uint32_t c = 0; c < 2; c += 1)
        {
            const bool wide = types[c] == TAPE_NUMBER_LONG || types[c] == TAPE_NUMBER_ULONG || types[c] == TAPE_NUMBER_LLONG || types[c] == TAPE_NUMBER_ULLONG;
            const bool constant_unsigned = types[c] == TAPE_NUMBER_UINT || types[c] == TAPE_NUMBER_ULONG || types[c] == TAPE_NUMBER_ULLONG;
            // The usual conversion: the wider, unsigned where the wider (or both of a width) is.
            unsigned_known = wide && width_known == 32u ? constant_unsigned : (wide == (width_known == 64u) ? unsigned_known || constant_unsigned : unsigned_known);
            width_known = wide ? 64u : width_known;
        }
        for (uint32_t w = 0; w < 2; w += 1)
        {
            for (uint32_t s = 0; s < 2; s += 1)
            {
                const uint32_t width = widths[w];
                const bool is_signed = s == 0;
                if (integral && (width != width_known || is_signed == unsigned_known))
                {
                    continue;
                }
                const uint64_t mask = width == 64u ? UINT64_MAX : (UINT64_C(1) << width) - 1u;
                const uint64_t smallest = is_signed ? (UINT64_C(1) << (width - 1u)) : 0u;
                const uint64_t largest = is_signed ? mask >> 1 : mask;
                const uint64_t a = (uint64_t)one->integer & mask;
                const uint64_t b = (uint64_t)two->integer & mask;
                const uint64_t lower = tape_wall_compare_at(TAPE_LT, a, b, width, is_signed) ? a : b;
                const uint64_t values[5] = { smallest, a, (lower + 1u) & mask, b, largest };
                heard |= tape_wall_analyze(either, one, two, values, NULL, width, is_signed);
            }
        }
    }
    else if ((one->constant == BUSTER_TAPE_WALL_CONSTANT_REAL || two->constant == BUSTER_TAPE_WALL_CONSTANT_REAL || real) && !integral)
    {
        const double a = one->constant == BUSTER_TAPE_WALL_CONSTANT_REAL ? one->real : (double)one->integer;
        const double b = two->constant == BUSTER_TAPE_WALL_CONSTANT_REAL ? two->real : (double)two->integer;
        const bool known = one->constant != BUSTER_TAPE_WALL_CONSTANT_OTHER && two->constant != BUSTER_TAPE_WALL_CONSTANT_OTHER;
        const double doubles[5] = { -0x1p-1074, a, (a + b) / 2.0, b, 0x1.fffffffffffffp1023 };
        const float fa = (float)a;
        const float fb = (float)b;
        const double floats[5] = { -0x1p-149, fa, (double)((fa + fb) / 2.0f), fb, 0x1.fffffep127 };
        heard = !known || (cls != TAPE_CLASS_F32 && tape_wall_analyze(either, one, two, NULL, doubles, 0, false)) ||
                (cls != TAPE_CLASS_F64 && tape_wall_analyze(either, one, two, NULL, floats, 0, false));
    }
    else
    {
        heard = true;
    }
    return heard;
}

// The logical operator `token` at the window's `at`: `x || !x`, `x && !x` (-Wtautological-negation-compare), and two
// comparisons of one chain with constants that make it always one truth (-Wtautological-overlap-compare).
static void tape_wall_logic(TapeCC* cc, uint32_t token, uint32_t at)
{
    const bool either = token == TAPE_PIPEPIPE;
    const TapeWallSide left = at >= 1u ? tape_wall_side_back(cc, at - 1u) : (TapeWallSide){ .kind = BUSTER_TAPE_WALL_SIDE_UNKNOWN };
    const TapeWallSide right = tape_wall_side(cc, at + 1u, either);
    const bool unknown = (left.kind == BUSTER_TAPE_WALL_SIDE_UNKNOWN && right.kind != BUSTER_TAPE_WALL_SIDE_NONE) ||
                         (right.kind == BUSTER_TAPE_WALL_SIDE_UNKNOWN && left.kind != BUSTER_TAPE_WALL_SIDE_NONE);
    const bool negation = ((left.kind == BUSTER_TAPE_WALL_SIDE_NAME && right.kind == BUSTER_TAPE_WALL_SIDE_NOT) ||
                           (left.kind == BUSTER_TAPE_WALL_SIDE_NOT && right.kind == BUSTER_TAPE_WALL_SIDE_NAME)) && tape_wall_same_chain(cc, &left, &right);
    // The chain's class: the pending comparison's operand where the left one is it (under the unary operators of its
    // constant), else the name's where the chain is a name alone.
    uint32_t cls = TAPE_CLASS_VOID;
    const TapeOp* pending = cc->otop;
    while (pending->kind == TAPE_OP_UNARY)
    {
        pending -= 1;
    }
    if (left.kind == BUSTER_TAPE_WALL_SIDE_COMPARE && pending->kind == TAPE_OP_BINARY && tape_wall_comparison(pending->token))
    {
        cls = tape_cc_class(cc, (left.swapped ? cc->vtop : cc->vtop - 1)->type);
    }
    else if (left.kind == BUSTER_TAPE_WALL_SIDE_COMPARE && left.count == 1u)
    {
        cls = tape_cc_class(cc, cc->bindings[cc->data[left.first]].type);
    }
    const bool overlap = left.kind == BUSTER_TAPE_WALL_SIDE_COMPARE && right.kind == BUSTER_TAPE_WALL_SIDE_COMPARE && tape_wall_same_chain(cc, &left, &right) &&
                         tape_wall_overlap(either, &left, &right, cls);
    const bool on = negation ? tape_wall_on(cc, BUSTER_C_TAPE_WALL_TAUTOLOGICAL_NEGATION) :
                    overlap ? tape_wall_on(cc, BUSTER_C_TAPE_WALL_TAUTOLOGICAL_OVERLAP) :
                              tape_wall_on(cc, BUSTER_C_TAPE_WALL_TAUTOLOGICAL_NEGATION | BUSTER_C_TAPE_WALL_TAUTOLOGICAL_OVERLAP);
    if ((unknown || negation || overlap) && on)
    {
        tape_cc_bail_warning(cc, negation ? "a value and its negation under a logical operator (-Wtautological-negation-compare)" :
                                 "comparisons of one value with constants that are always one truth (-Wtautological-overlap-compare)");
    }
}

// An equality `==` or `!=` at the window's `at`: an integer constant compared with a `&` or a `|` of another that can't
// give it, `(x & 8) == 4` (-Wtautological-bitwise-compare).
static void tape_wall_equality(TapeCC* cc, uint32_t at)
{
    const uint8_t* const kinds = cc->kinds;
    // The constant on one side and the parenthesized operation on the other.
    uint32_t constant_end = 0;
    int64_t literal = 0;
    double real = 0;
    uint32_t group_first = UINT32_MAX;
    uint32_t group_last = UINT32_MAX;
    bool unknown = false;
    const uint32_t right_constant = tape_wall_constant(cc, at + 1u, &constant_end, &literal, &real);
    if (right_constant == BUSTER_TAPE_WALL_CONSTANT_INTEGER && at >= 1u && kinds[at - 1u] == TAPE_RPAREN)
    {
        // Back to the group's `(`.
        uint32_t depth = 0;
        int64_t i = (int64_t)at - 1;
        while (i >= 0)
        {
            depth += kinds[i] == TAPE_RPAREN;
            depth -= kinds[i] == TAPE_LPAREN;
            if (depth == 0)
            {
                break;
            }
            i -= 1;
        }
        // (A call's arguments, `f(a, 2 | 4)`, or a cast's operand are no parenthesized operation; a group the window
        // starts in is unknown.)
        const uint32_t before = i >= 1 ? kinds[i - 1] : TAPE_END;
        const bool call = before == TAPE_IDENT || before == TAPE_RPAREN || before == TAPE_RBRACKET;
        unknown = i <= 0;
        group_first = i >= 1 && !call ? (uint32_t)i : UINT32_MAX;
        group_last = at - 1u;
    }
    else if (kinds[at + 1u] == TAPE_LPAREN && at >= 1u)
    {
        int64_t value = 0;
        uint32_t first = at - 1u;
        first -= first >= 1u && kinds[first - 1u] == TAPE_MINUS && BUSTER_TAPE_KIND_INT(kinds[first]);
        uint32_t end = 0;
        if (tape_wall_constant(cc, first, &end, &value, &real) == BUSTER_TAPE_WALL_CONSTANT_INTEGER && end == at)
        {
            literal = value;
            uint32_t depth = 0;
            uint32_t i = at + 1u;
            while (kinds[i] != TAPE_END)
            {
                depth += kinds[i] == TAPE_LPAREN;
                depth -= kinds[i] == TAPE_RPAREN;
                if (depth == 0)
                {
                    break;
                }
                i += 1;
            }
            unknown = kinds[i] == TAPE_END;
            group_first = at + 1u;
            group_last = unknown ? UINT32_MAX : i;
        }
    }
    else if (right_constant == BUSTER_TAPE_WALL_CONSTANT_INTEGER && at == 0u)
    {
        unknown = true;
    }
    if (group_first != UINT32_MAX && group_last != UINT32_MAX)
    {
        // Its operation: `(... & c)`, `(c & ...)`, the same with `|`, inside the group or a group inside it.
        uint32_t first = group_first + 1u;
        uint32_t last = group_last - 1u;
        bool stripping = true;
        while (stripping && first < last && kinds[first] == TAPE_LPAREN && kinds[last] == TAPE_RPAREN)
        {
            // (Only a pair of parentheses around it all: `(a) & (b)`'s are two.)
            uint32_t depth = 0;
            uint32_t match = first;
            for (uint32_t i = first; i <= last; i += 1)
            {
                depth += kinds[i] == TAPE_LPAREN;
                depth -= kinds[i] == TAPE_RPAREN;
                if (depth == 0)
                {
                    match = i;
                    break;
                }
            }
            stripping = match == last;
            first += stripping;
            last -= stripping;
        }
        int64_t mask = 0;
        uint32_t operation = 0;
        uint32_t end = 0;
        if (last > first && (kinds[last - 1u] == TAPE_AMP || kinds[last - 1u] == TAPE_PIPE) && BUSTER_TAPE_KIND_INT(kinds[last]))
        {
            operation = kinds[last - 1u];
            mask = (int64_t)cc->data[last];
        }
        else if (last > first + 1u && kinds[last - 2u] == TAPE_AMP + 0u && kinds[last - 1u] == TAPE_MINUS && BUSTER_TAPE_KIND_INT(kinds[last]))
        {
            operation = TAPE_AMP;
            mask = -(int64_t)cc->data[last];
        }
        else if (last > first + 1u && kinds[last - 2u] == TAPE_PIPE && kinds[last - 1u] == TAPE_MINUS && BUSTER_TAPE_KIND_INT(kinds[last]))
        {
            operation = TAPE_PIPE;
            mask = -(int64_t)cc->data[last];
        }
        else if (tape_wall_constant(cc, first, &end, &mask, &real) == BUSTER_TAPE_WALL_CONSTANT_INTEGER && (kinds[end] == TAPE_AMP || kinds[end] == TAPE_PIPE))
        {
            operation = kinds[end];
        }
        const bool impossible = operation == TAPE_AMP ? (mask & literal) != literal : operation == TAPE_PIPE && (mask | literal) != literal;
        if (impossible)
        {
            if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_TAUTOLOGICAL_BITWISE))
            {
                tape_cc_bail_warning(cc, "an equality of a constant with a & or | of another that can't give it (-Wtautological-bitwise-compare)");
            }
        }
    }
    if (unknown)
    {
        if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_TAUTOLOGICAL_BITWISE))
        {
            tape_cc_bail_warning(cc, "an equality with a constant the window doesn't hold whole (-Wtautological-bitwise-compare's look)");
        }
    }
}

// && or || pushed: && inside || without parentheses, on either side (-Wlogical-op-parentheses). The operators the
// new one reduces are the left operand's; the one below them, after, is the operator whose right operand begins.
static void tape_wall_logical(TapeCC* cc, uint32_t token, uint32_t at)
{
    tape_wall_logic(cc, token, at);
    bool inside = false;
    if (token == TAPE_PIPEPIPE)
    {
        for (const TapeOp* op = cc->otop; op->prec >= tape_binary_precs[TAPE_PIPEPIPE]; op -= 1)
        {
            inside |= op->kind == TAPE_OP_ANDAND;
        }
    }
    else
    {
        const TapeOp* op = cc->otop;
        while (op->prec >= tape_binary_precs[TAPE_AMPAMP])
        {
            op -= 1;
        }
        inside = op->kind == TAPE_OP_OROR;
    }
    if (inside)
    {
        if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_LOGICAL_OP_PARENTHESES))
        {
            tape_cc_bail_warning(cc, "&& inside || without parentheses (-Wlogical-op-parentheses)");
        }
    }
}

// A subscript's two operands: one of plain char's type (-Wchar-subscripts).
static void tape_wall_index(TapeCC* cc, const TapeValue* base, const TapeValue* index)
{
    const uint32_t plain_char = BUSTER_TAPE_T_CHAR;
    const uint32_t mask = ~(uint32_t)(BUSTER_TAPE_TYPE_QUALIFIERS);
    // (A bit-field's value is its declared type's, which a plain char's is too, #4731.)
    const uint32_t base_type = tape_cc_class(cc, base->type) == TAPE_CLASS_BITFIELD ? cc->types[base->type >> BUSTER_TAPE_TYPE_SHIFT].inner : base->type;
    const uint32_t index_type = tape_cc_class(cc, index->type) == TAPE_CLASS_BITFIELD ? cc->types[index->type >> BUSTER_TAPE_TYPE_SHIFT].inner : index->type;
    if ((base_type & mask) == plain_char || (index_type & mask) == plain_char)
    {
        if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_CHAR_SUBSCRIPTS))
        {
            tape_cc_bail_warning(cc, "a subscript of type char (-Wchar-subscripts)");
        }
    }
}

// A value about to be a truth, of the shape `shape` (TapeCC.last's): a signed << is -Wint-in-bool-context's, and a | of
// one nonzero constant -Wtautological-bitwise-compare's (clang's checkIncorrectBitwiseOrOperator).
static void tape_wall_truth(TapeCC* cc, uint32_t shape)
{
    if ((shape & BUSTER_TAPE_LAST_WALL_SHIFT) != 0)
    {
        if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_INT_IN_BOOL_CONTEXT))
        {
            tape_cc_bail_warning(cc, "a << whose value is a truth (-Wint-in-bool-context)");
        }
    }
    if ((shape & BUSTER_TAPE_LAST_WALL_OR) != 0)
    {
        if (tape_wall_on(cc, BUSTER_C_TAPE_WALL_TAUTOLOGICAL_BITWISE))
        {
            tape_cc_bail_warning(cc, "a | of a nonzero constant whose value is a truth (-Wtautological-bitwise-compare)");
        }
    }
}

// A value of the shape `shape` converted to _Bool other than as a truth (an initializer, an assignment, an argument, a
// return, #4731): a signed << is -Wint-in-bool-context's there too.
static __attribute__((noinline, cold)) void tape_wall_bool(TapeCC* cc, uint32_t shape)
{
    if ((shape & BUSTER_TAPE_LAST_WALL_SHIFT) != 0 && tape_wall_on(cc, BUSTER_C_TAPE_WALL_INT_IN_BOOL_CONTEXT))
    {
        tape_cc_bail_warning(cc, "a << converted to _Bool (-Wint-in-bool-context)");
    }
}

// A call's argument `argument` ends with the shape `shape`, `callee` the called value: a << for a parameter of _Bool's type
// (`take(a << 1)`, #4731), whose conversion the call's checks see without the argument's shape.
static __attribute__((noinline, cold)) void tape_wall_argument(TapeCC* cc, const TapeValue* callee, uint32_t argument, uint32_t shape)
{
    uint32_t function_type = callee->type;
    function_type -= tape_cc_class(cc, function_type) == TAPE_CLASS_PTR ? 1u : 0u;
    if (tape_cc_class(cc, function_type) == TAPE_CLASS_FUNCTION)
    {
        const TapeType* const function = cc->types + (function_type >> BUSTER_TAPE_TYPE_SHIFT);
        if (argument < function->count && tape_cc_class(cc, cc->params[function->first + argument]) == TAPE_CLASS_BOOL)
        {
            tape_wall_bool(cc, shape);
        }
    }
}

static void tape_wall_typedef_named(TapeCC* cc, uint32_t ident)
{
    uint32_t* const word = cc->wall->words + ident;
    *word |= (*word & BUSTER_TAPE_WALL_TYPEDEF) != 0 ? BUSTER_TAPE_WALL_NAMED : 0u;
}

#endif
