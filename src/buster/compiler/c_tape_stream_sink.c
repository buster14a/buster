// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's stream sink (#3817's step 3, #4191): what c_tape_stream.h's hooks write. The generator compiles
// a function as it always does, and at each reduction the sink writes the typed stream's entries for it (typed_stream.h
// says what an entry means; c_tape.h has the numbers this unit writes, which the reader checks against that header's).
//
// How a reduction becomes entries. The generator's value stack holds lazy values (a constant, a local, a global) until
// an operation needs one in a register; the sink keeps a mark for each place of that stack:
//   - LAZY: nothing written yet. The value is the generator's own, read where its entry is written: a constant is a
//     CONST, a local a LOCAL (its binding carries the local's number, tape_stream_local), a global a GLOBAL.
//   - EMITTED: the value's entries are written, from `start`; `cls` is the class its last entry leaves.
//   - PLACE_LOCAL, PLACE_GLOBAL: an assignment's target, which the store's entry names (its number is kept with the
//     mark: the generator may move a target's address to the frame before the store).
//   - CALLEE: a call's function, whose row was numbered where the call opened (the lowering numbers them so).
// Before an operation's own entries, every lazy value under its operands is written, lowest first: the stream is in
// evaluation order, left operand first. A conversion of a value whose entries are no longer the stream's last (the left
// operand of `a + f(b)`, converted once the right one's class is known) is kept in a list and put in its place at the
// function's end; a single CONST is rewritten instead, as the lowering folds a constant's conversion.
//
// This slice writes straight-line functions of integer and pointer scalars: locals and globals read and assigned,
// arithmetic, comparisons, casts, direct calls, returns. Anything else refuses the function (tape_stream_refuse): its
// columns are dropped, its record says why, and the lowering keeps it. A value the sink has no mark for and can't read
// as a leaf is refused too, so an operation without a hook can't write a wrong stream silently. Three refusals are for
// what the lowering knows and the generator doesn't hand over yet: a function's static object (whose symbol the two
// name differently), a call of a library function the reader gives a form of its own (CTapeStreamReader.lowered_call:
// abs and memcpy computed inline, setjmp's caller marked), and any call once the unit has declared a returns_twice
// function, an attribute the generator ignores (tape_stream_attribute).
//
// The streams are the lowering's entry for entry where it takes the same function (test-tape-stream compares them):
// the same order of locals and call rows, its normal forms for a division or a remainder by a power of two, its
// DISCARDs, and its returns at a function's end.

#ifndef BUSTER_C_TAPE_STREAM_SINK_C
#define BUSTER_C_TAPE_STREAM_SINK_C

#if BUSTER_TAPE_STREAM

// The unit's columns: address space from the compile's arena, of which only what is written costs anything.
#define BUSTER_TAPE_STREAM_ENTRIES (UINT32_C(1) << 24)
#define BUSTER_TAPE_STREAM_LOCALS (UINT32_C(1) << 22)
#define BUSTER_TAPE_STREAM_CALLS (UINT32_C(1) << 22)
#define BUSTER_TAPE_STREAM_ARGUMENTS (UINT32_C(1) << 23)
#define BUSTER_TAPE_STREAM_FUNCTIONS (UINT32_C(1) << 20)
// A function's conversions waiting for their places.
#define BUSTER_TAPE_STREAM_INSERTS 4096u
// A local's number in its binding: TapeValue.sym's bits past the generator's own (BUSTER_TAPE_LOCAL_*), plus one, so
// that a temporary's slot (sym 0, tape_cc_spill_value) is no local.
#define BUSTER_TAPE_STREAM_LOCAL_SHIFT 8u
_Static_assert((BUSTER_TAPE_LOCAL_REGISTER | BUSTER_TAPE_LOCAL_ARRAY_PARAM | BUSTER_TAPE_LOCAL_CONST_ZERO) < (1u << BUSTER_TAPE_STREAM_LOCAL_SHIFT), "a local's number is past the binding's own bits");
#define BUSTER_TAPE_STREAM_FUNCTION_LOCALS ((UINT32_C(1) << (32u - BUSTER_TAPE_STREAM_LOCAL_SHIFT)) - 2u)

#define BUSTER_TAPE_STREAM_NO_CLASS 0xffu

typedef enum TapeStreamState
{
    TAPE_STREAM_LAZY,
    TAPE_STREAM_EMITTED,
    TAPE_STREAM_PLACE_LOCAL,
    TAPE_STREAM_PLACE_GLOBAL,
    TAPE_STREAM_CALLEE
} TapeStreamState;

typedef struct TapeStreamSlot TapeStreamSlot;
struct TapeStreamSlot
{
    uint32_t start;        // EMITTED: its first entry
    uint32_t row;          // CALLEE: its call's row; PLACE_LOCAL: the local; PLACE_GLOBAL: the symbol
    uint8_t state;         // TapeStreamState
    uint8_t cls;           // EMITTED: the class its entries leave (VOID: nothing, a void call's or a cast to void's);
                           // a PLACE's: the target's class
};

typedef struct TapeStreamInsert TapeStreamInsert;
struct TapeStreamInsert
{
    uint32_t at;           // a CONVERT before this entry of the unit's, as the entries stand before any is put in
    uint32_t cls;
};

struct TapeStream
{
    // The unit's columns, every taken function's one after another.
    uint8_t* kinds;
    uint8_t* classes;
    uint64_t* values;
    uint32_t count;
    uint8_t* local_classes;
    uint8_t* local_flags;
    uint32_t local_count;
    uint32_t* call_targets;
    uint32_t* call_first;
    uint32_t* call_argument_counts;
    uint8_t* call_variadic;
    uint8_t* call_result_classes;
    uint32_t call_count;
    uint8_t* argument_classes;
    uint32_t argument_count;
    uint8_t* argument_scratch; // a function's arguments' classes in the order its calls closed
    uint32_t scratch_count;
    CTapeStreamFunction* functions;
    uint32_t function_count;

    // The function being compiled.
    const char* refusal;
    bool twice_declared;       // the unit has declared a returns_twice function (tape_stream_attribute)
    bool live;                 // inside a function the sink still takes
    bool inside;               // inside a function
    bool returned;             // a return statement was its last
    uint8_t result_class;
    uint32_t entry_base;
    uint32_t local_base;
    uint32_t call_base;
    uint32_t argument_base;
    uint32_t parameter_count;
    uint32_t declared;         // the local the last declaration bound, and its place in the frame
    int32_t declared_base;
    uint32_t high;             // no place above this one has a mark
    uint32_t insert_count;
    TapeStreamInsert inserts[BUSTER_TAPE_STREAM_INSERTS];
    TapeStreamSlot slots[BUSTER_TAPE_VALUE_STACK];
};

// A type's class in the stream: the integers by width and signedness, a pointer U64, void; NO_CLASS for what this slice
// doesn't write (_Bool, floating types, records, arrays, functions, bit-fields, 128-bit integers).
static const uint8_t tape_stream_classes[TAPE_CLASS_COUNT] = {
    [TAPE_CLASS_VOID] = BUSTER_C_TAPE_TYPED_CLASS_VOID,
    [TAPE_CLASS_I8] = BUSTER_C_TAPE_TYPED_CLASS_I8,
    [TAPE_CLASS_U8] = BUSTER_C_TAPE_TYPED_CLASS_U8,
    [TAPE_CLASS_I16] = BUSTER_C_TAPE_TYPED_CLASS_I16,
    [TAPE_CLASS_U16] = BUSTER_C_TAPE_TYPED_CLASS_U16,
    [TAPE_CLASS_I32] = BUSTER_C_TAPE_TYPED_CLASS_I32,
    [TAPE_CLASS_U32] = BUSTER_C_TAPE_TYPED_CLASS_U32,
    [TAPE_CLASS_I64] = BUSTER_C_TAPE_TYPED_CLASS_I64,
    [TAPE_CLASS_U64] = BUSTER_C_TAPE_TYPED_CLASS_U64,
    [TAPE_CLASS_PTR] = BUSTER_C_TAPE_TYPED_CLASS_U64,
    [TAPE_CLASS_BOOL] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_F32] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_F64] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_F80] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_RECORD] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_ARRAY] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_FUNCTION] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_BITFIELD] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_UNSUPPORTED] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_I128] = BUSTER_TAPE_STREAM_NO_CLASS,
    [TAPE_CLASS_U128] = BUSTER_TAPE_STREAM_NO_CLASS,
};
// The integer classes' numbers are the generator's own, so its promotions and usual conversions give the stream's.
_Static_assert(TAPE_CLASS_I8 == BUSTER_C_TAPE_TYPED_CLASS_I8 && TAPE_CLASS_U64 == BUSTER_C_TAPE_TYPED_CLASS_U64 && TAPE_CLASS_I32 == BUSTER_C_TAPE_TYPED_CLASS_I32, "the integer classes share their numbers");

// A binary operator's kind; 0 for one the sink doesn't write.
static const uint8_t tape_stream_binary_kinds[TAPE_KIND_COUNT] = {
    [TAPE_STAR] = BUSTER_C_TAPE_TYPED_MUL,
    [TAPE_SLASH] = BUSTER_C_TAPE_TYPED_DIV,
    [TAPE_PERCENT] = BUSTER_C_TAPE_TYPED_MOD,
    [TAPE_PLUS] = BUSTER_C_TAPE_TYPED_ADD,
    [TAPE_MINUS] = BUSTER_C_TAPE_TYPED_SUB,
    [TAPE_SHL] = BUSTER_C_TAPE_TYPED_SHL,
    [TAPE_SHR] = BUSTER_C_TAPE_TYPED_SHR,
    [TAPE_AMP] = BUSTER_C_TAPE_TYPED_AND,
    [TAPE_CARET] = BUSTER_C_TAPE_TYPED_XOR,
    [TAPE_PIPE] = BUSTER_C_TAPE_TYPED_OR,
    [TAPE_LT] = BUSTER_C_TAPE_TYPED_LT,
    [TAPE_GT] = BUSTER_C_TAPE_TYPED_GT,
    [TAPE_LE] = BUSTER_C_TAPE_TYPED_LE,
    [TAPE_GE] = BUSTER_C_TAPE_TYPED_GE,
    [TAPE_EQ] = BUSTER_C_TAPE_TYPED_EQ,
    [TAPE_NE] = BUSTER_C_TAPE_TYPED_NE,
};

static inline uint32_t tape_stream_class(const TapeCC* cc, uint32_t type)
{
    return tape_stream_classes[tape_cc_class(cc, type)];
}

static inline bool tape_stream_class_scalar(uint32_t cls)
{
    return cls >= BUSTER_C_TAPE_TYPED_CLASS_I8 && cls <= BUSTER_C_TAPE_TYPED_CLASS_U64;
}

static inline bool tape_stream_class_signed(uint32_t cls)
{
    return cls == BUSTER_C_TAPE_TYPED_CLASS_I8 || cls == BUSTER_C_TAPE_TYPED_CLASS_I16 || cls == BUSTER_C_TAPE_TYPED_CLASS_I32 || cls == BUSTER_C_TAPE_TYPED_CLASS_I64;
}

// An integer class promoted: a class narrower than int is int's.
static inline uint32_t tape_stream_promote(uint32_t cls)
{
    return cls < BUSTER_C_TAPE_TYPED_CLASS_I32 ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_I32 : cls;
}

// A constant's value as an entry of `cls` holds it: its low bits sign- or zero-extended to 64.
static inline uint64_t tape_stream_constant(uint32_t cls, int64_t value)
{
    int64_t result = value;
    switch (cls)
    {
        case BUSTER_C_TAPE_TYPED_CLASS_I8: result = (int8_t)value; break;
        case BUSTER_C_TAPE_TYPED_CLASS_U8: result = (uint8_t)value; break;
        case BUSTER_C_TAPE_TYPED_CLASS_I16: result = (int16_t)value; break;
        case BUSTER_C_TAPE_TYPED_CLASS_U16: result = (uint16_t)value; break;
        case BUSTER_C_TAPE_TYPED_CLASS_I32: result = (int32_t)value; break;
        case BUSTER_C_TAPE_TYPED_CLASS_U32: result = (uint32_t)value; break;
        default: break;
    }
    return (uint64_t)result;
}

// The sink where a function it still takes is being compiled, or NULL: every hook's first test. Code that isn't kept
// (the generator's dead spans) is no straight line, and a unit that left the path has no stream.
static inline TapeStream* tape_stream_live(TapeCC* cc)
{
    TapeStream* const s = cc->compiled->stream;
    TapeStream* result = NULL;
    if (s != NULL && s->live && cc->bail == NULL)
    {
        if (cc->dead != 0)
        {
            s->live = false;
            s->refusal = "code that isn't kept";
        }
        else
        {
            result = s;
        }
    }
    return result;
}

static void tape_stream_refuse(TapeCC* cc, const char* reason)
{
    TapeStream* const s = cc->compiled->stream;
    if (s != NULL && s->live)
    {
        s->live = false;
        s->refusal = reason;
    }
}

static inline void tape_stream_entry(TapeCC* cc, TapeStream* s, uint32_t kind, uint32_t cls, uint64_t value)
{
    const uint32_t at = s->count;
    if (__builtin_expect(at >= BUSTER_TAPE_STREAM_ENTRIES, 0))
    {
        tape_stream_refuse(cc, "the unit's stream is full");
    }
    else
    {
        s->kinds[at] = (uint8_t)kind;
        s->classes[at] = (uint8_t)cls;
        s->values[at] = value;
        s->count = at + 1u;
    }
}

// The marks above the generator's top are of values it has popped.
static inline void tape_stream_settle(TapeCC* cc, TapeStream* s)
{
    const uint32_t top = (uint32_t)(cc->vtop - cc->values);
    while (s->high > top)
    {
        s->slots[s->high].state = TAPE_STREAM_LAZY;
        s->high -= 1u;
    }
}

static inline void tape_stream_mark(TapeStream* s, uint32_t index, uint32_t state, uint32_t cls)
{
    s->slots[index].state = (uint8_t)state;
    s->slots[index].cls = (uint8_t)cls;
    s->high = index > s->high ? index : s->high;
}

// The symbol of a value that is a whole global object: named directly, or, one another module may define in
// position-independent code, by its address from the GOT in a register (the generator keeps the symbol on that indirect
// value, and no other indirect value of a function the sink takes has one). 0 for anything else, a thread-local too.
static inline uint32_t tape_stream_global(const TapeCC* cc, const TapeValue* v)
{
    const bool object = v->kind == TAPE_VALUE_GLOBAL || (v->kind == TAPE_VALUE_IND && v->index == 0);
    return object && v->disp == 0 && cc->compiled->syms[v->sym].tls == 0 ? v->sym : 0u;
}

// A lazy value's entry, as `to` (NO_CLASS: its own class): a constant's CONST at that class, or a local's or a global's
// read and its conversion. The class it leaves, or NO_CLASS where the sink doesn't follow the value (and has refused).
static uint32_t tape_stream_leaf(TapeCC* cc, TapeStream* s, const TapeValue* v, uint32_t to)
{
    const uint32_t cls = tape_stream_class(cc, v->type);
    uint32_t result = BUSTER_TAPE_STREAM_NO_CLASS;
    if (!tape_stream_class_scalar(cls))
    {
        tape_stream_refuse(cc, "a value of a class the sink doesn't write");
    }
    else if (v->kind == TAPE_VALUE_IMM)
    {
        result = to != BUSTER_TAPE_STREAM_NO_CLASS ? to : cls;
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, result, tape_stream_constant(result, v->imm));
    }
    else if ((tape_cc_own_qualifiers(v->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0)
    {
        tape_stream_refuse(cc, "a volatile object");
    }
    else if (v->kind == TAPE_VALUE_LOCAL && (v->sym >> BUSTER_TAPE_STREAM_LOCAL_SHIFT) != 0)
    {
        const uint32_t local = (v->sym >> BUSTER_TAPE_STREAM_LOCAL_SHIFT) - 1u;
        if (local >= s->local_count - s->local_base || s->local_classes[s->local_base + local] != cls)
        {
            tape_stream_refuse(cc, "a local read as another class than its own");
        }
        else
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_LOCAL, cls, local);
            result = cls;
        }
    }
    else if (tape_stream_global(cc, v) != 0)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_GLOBAL, cls, v->sym);
        result = cls;
    }
    else
    {
        tape_stream_refuse(cc, "a value the sink doesn't follow");
    }
    if (result != BUSTER_TAPE_STREAM_NO_CLASS && to != BUSTER_TAPE_STREAM_NO_CLASS && result != to)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, to, 0);
        result = to;
    }
    return result;
}

// Every lazy value under place `top` is written, lowest first, at its own class.
static void tape_stream_flush_below(TapeCC* cc, TapeStream* s, uint32_t top)
{
    for (uint32_t i = 1; i < top && s->live; i += 1)
    {
        TapeStreamSlot* const slot = s->slots + i;
        if (slot->state == TAPE_STREAM_LAZY)
        {
            slot->start = s->count;
            const uint32_t cls = tape_stream_leaf(cc, s, cc->values + i, BUSTER_TAPE_STREAM_NO_CLASS);
            tape_stream_mark(s, i, TAPE_STREAM_EMITTED, cls);
        }
    }
}

// The value at place `index` as an operand of class `to` (NO_CLASS: of its own): written if it wasn't, and converted.
// The class it leaves; NO_CLASS where the function was refused.
static uint32_t tape_stream_operand(TapeCC* cc, TapeStream* s, uint32_t index, uint32_t to)
{
    tape_stream_flush_below(cc, s, index);
    TapeStreamSlot* const slot = s->slots + index;
    uint32_t result = BUSTER_TAPE_STREAM_NO_CLASS;
    if (!s->live)
    {
    }
    else if (slot->state == TAPE_STREAM_LAZY)
    {
        slot->start = s->count;
        result = tape_stream_leaf(cc, s, cc->values + index, to);
        tape_stream_mark(s, index, TAPE_STREAM_EMITTED, result);
    }
    else if (slot->state != TAPE_STREAM_EMITTED || slot->cls == BUSTER_C_TAPE_TYPED_CLASS_VOID)
    {
        tape_stream_refuse(cc, "an operand that is no value");
    }
    else if (to == BUSTER_TAPE_STREAM_NO_CLASS || slot->cls == to)
    {
        result = slot->cls;
    }
    else
    {
        // Its entries end where the next written value's start, or at the stream's end.
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        uint32_t end = s->count;
        for (uint32_t i = top; i > index; i -= 1)
        {
            if (s->slots[i].state == TAPE_STREAM_EMITTED)
            {
                end = s->slots[i].start;
            }
        }
        if (end == s->count)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONVERT, to, 0);
        }
        else if (end - slot->start == 1u && s->kinds[slot->start] == BUSTER_C_TAPE_TYPED_CONST)
        {
            s->classes[slot->start] = (uint8_t)to;
            s->values[slot->start] = tape_stream_constant(to, (int64_t)s->values[slot->start]);
        }
        else if (s->insert_count < BUSTER_TAPE_STREAM_INSERTS)
        {
            s->inserts[s->insert_count] = (TapeStreamInsert){ .at = end, .cls = to };
            s->insert_count += 1u;
        }
        else
        {
            tape_stream_refuse(cc, "more late conversions than the sink keeps");
        }
        slot->cls = (uint8_t)to;
        result = to;
    }
    return result;
}

// A place's mark is taken away: the generator pops its value.
static inline void tape_stream_pop(TapeStream* s, uint32_t index)
{
    s->slots[index].state = TAPE_STREAM_LAZY;
}

static bool tape_stream_open(TapeCC* cc)
{
    TapeArena* const arena = cc->arena;
    TapeStream* const s = (TapeStream*)tape_arena_span(arena, sizeof(TapeStream));
    bool ok = s != NULL;
    if (ok)
    {
        s->kinds = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_ENTRIES);
        s->classes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_ENTRIES);
        s->values = (uint64_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_STREAM_ENTRIES * 8u);
        s->local_classes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_LOCALS);
        s->local_flags = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_LOCALS);
        s->call_targets = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_STREAM_CALLS * 4u);
        s->call_first = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_STREAM_CALLS * 4u);
        s->call_argument_counts = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_STREAM_CALLS * 4u);
        s->call_variadic = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_CALLS);
        s->call_result_classes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_CALLS);
        s->argument_classes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_ARGUMENTS);
        s->argument_scratch = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_STREAM_ARGUMENTS);
        s->functions = (CTapeStreamFunction*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_STREAM_FUNCTIONS * sizeof(CTapeStreamFunction));
        ok = s->kinds != NULL && s->classes != NULL && s->values != NULL && s->local_classes != NULL && s->local_flags != NULL && s->call_targets != NULL && s->call_first != NULL &&
             s->call_argument_counts != NULL && s->call_variadic != NULL && s->call_result_classes != NULL && s->argument_classes != NULL && s->argument_scratch != NULL && s->functions != NULL;
    }
    if (ok)
    {
        cc->compiled->stream = s;
    }
    else
    {
        tape_cc_bail(cc, "the stream's columns don't fit the reservation");
    }
    return ok;
}

// An attribute's name, about to be read (the generator's position is at it). returns_twice, which the generator
// ignores, marks its function's callers (Tier0Function.calls_returns_twice): until the hand-over carries the
// attribute with its symbol, no function after it that calls anything is taken.
static void tape_stream_attribute(TapeCC* cc)
{
    static const char plain[] = "returns_twice";
    static const char wrapped[] = "__returns_twice__";
    if (tape_cc_peek(cc, 0) == TAPE_IDENT)
    {
        const uint32_t ident = cc->data[cc->pos];
        const char* const text = tape_ident_text(cc->tape->names, ident);
        const uint32_t length = tape_ident_length(cc->tape->names, ident);
        const bool twice = (length == sizeof(plain) - 1u && memcmp(text, plain, length) == 0) || (length == sizeof(wrapped) - 1u && memcmp(text, wrapped, length) == 0);
        if (twice && (cc->compiled->stream != NULL || tape_stream_open(cc)))
        {
            cc->compiled->stream->twice_declared = true;
        }
    }
}

// Whether the reader gives a direct call of function `sym` a form of its own (CTapeStreamReader.lowered_call), by its
// name as the source spells it.
static bool tape_stream_lowered_call(const TapeCC* cc, uint32_t sym)
{
    const TapeObjSym* const symbol = cc->compiled->syms + sym;
    const CTapeStreamReader* const reader = tape_stream_reader;
    return reader != NULL && reader->lowered_call != NULL && symbol->ident != 0 &&
           reader->lowered_call(reader->context, (const uint8_t*)tape_ident_text(cc->tape->names, symbol->ident), tape_ident_length(cc->tape->names, symbol->ident));
}

// A function's start: its columns begin where the unit's end, and its result's class is known.
static void tape_stream_function_begin(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name)
{
    (void)sym;
    (void)name;
    if (cc->compiled->stream != NULL || tape_stream_open(cc))
    {
        TapeStream* const s = cc->compiled->stream;
        const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t result = tape_stream_class(cc, function->inner);
        s->refusal = NULL;
        s->live = true;
        s->inside = true;
        s->returned = false;
        s->result_class = (uint8_t)result;
        s->entry_base = s->count;
        s->local_base = s->local_count;
        s->call_base = s->call_count;
        s->argument_base = s->argument_count;
        s->scratch_count = 0;
        s->parameter_count = 0;
        s->declared = 0;
        s->declared_base = 0;
        s->insert_count = 0;
        while (s->high != 0)
        {
            s->slots[s->high].state = TAPE_STREAM_LAZY;
            s->high -= 1u;
        }
        if (result != BUSTER_C_TAPE_TYPED_CLASS_VOID && !tape_stream_class_scalar(result))
        {
            tape_stream_refuse(cc, "a result of a class the sink doesn't write");
        }
        else if ((function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0 || ((function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 && function->count != 0))
        {
            // (`int main()` has no parameters, and is taken.)
            tape_stream_refuse(cc, "a variadic function's definition, or one with an identifier list");
        }
        else if (cc->function_noreturn || cc->function_target != 0)
        {
            tape_stream_refuse(cc, "a noreturn function, or one with a target attribute");
        }
        else if (s->function_count >= BUSTER_TAPE_STREAM_FUNCTIONS)
        {
            tape_stream_refuse(cc, "more functions than the sink records");
        }
    }
}

// A local's class recorded and its number put in its binding. False where the function was refused.
static bool tape_stream_bind(TapeCC* cc, TapeStream* s, TapeValue* binding)
{
    const uint32_t cls = tape_stream_class(cc, binding->type);
    const uint32_t local = s->local_count - s->local_base;
    bool bound = false;
    if (!tape_stream_class_scalar(cls))
    {
        tape_stream_refuse(cc, "a local or a parameter that isn't an integer or a pointer");
    }
    else if ((tape_cc_own_qualifiers(binding->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0)
    {
        tape_stream_refuse(cc, "a volatile object");
    }
    else if (binding->kind != TAPE_VALUE_LOCAL || s->local_count >= BUSTER_TAPE_STREAM_LOCALS || local >= BUSTER_TAPE_STREAM_FUNCTION_LOCALS)
    {
        tape_stream_refuse(cc, "a local the sink can't number");
    }
    else
    {
        s->local_classes[s->local_count] = (uint8_t)cls;
        s->local_flags[s->local_count] = 0;
        s->local_count += 1u;
        binding->sym |= (local + 1u) << BUSTER_TAPE_STREAM_LOCAL_SHIFT;
        bound = true;
    }
    return bound;
}

// A parameter: the function's first locals, in the signature's order.
static void tape_stream_parameter(TapeCC* cc, uint32_t index, TapeValue* binding)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        if (index != s->local_count - s->local_base)
        {
            tape_stream_refuse(cc, "a parameter out of its order");
        }
        else if (tape_stream_bind(cc, s, binding))
        {
            s->parameter_count += 1u;
        }
    }
}

// An automatic local's declaration: the next local, in the order the declarations come.
static void tape_stream_local(TapeCC* cc, TapeValue* binding)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        s->declared = s->local_count - s->local_base;
        s->declared_base = binding->disp;
        (void)tape_stream_bind(cc, s, binding);
    }
}

// A statement's start. Only what a straight line has is taken: blocks, declarations, expression statements, returns.
static void tape_stream_statement(TapeCC* cc, uint32_t kind)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        if (s->high != 0)
        {
            tape_stream_refuse(cc, "a value left over a statement's end");
        }
        else if (s->returned && kind != TAPE_RBRACE)
        {
            tape_stream_refuse(cc, "a statement after a return");
        }
        else if (cc->unreachable != 0 && !s->returned)
        {
            tape_stream_refuse(cc, "code no path reaches");
        }
        else
        {
            switch (kind)
            {
                case TAPE_KW_IF:
                case TAPE_KW_WHILE:
                case TAPE_KW_DO:
                case TAPE_KW_FOR:
                case TAPE_KW_SWITCH:
                case TAPE_KW_CASE:
                case TAPE_KW_DEFAULT:
                case TAPE_KW_BREAK:
                case TAPE_KW_CONTINUE:
                case TAPE_KW_GOTO:
                    tape_stream_refuse(cc, "control flow");
                    break;
                case TAPE_KW_ASM:
                case TAPE_KW_ATTRIBUTE:
                case TAPE_PRAGMA_LOOP:
                    tape_stream_refuse(cc, "an asm statement, a statement's attribute or a loop pragma");
                    break;
                case TAPE_IDENT:
                    if (tape_cc_peek(cc, 1) == TAPE_COLON)
                    {
                        tape_stream_refuse(cc, "control flow");
                    }
                    break;
                case TAPE_KW_RETURN:
                    if (tape_cc_peek(cc, 1) == TAPE_SEMI)
                    {
                        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_RETURN, BUSTER_C_TAPE_TYPED_CLASS_VOID, 0);
                        s->returned = true;
                    }
                    break;
                default:
                    break;
            }
        }
    }
}

// An operator pushed. An assignment's target and a call's function are the generator's top value then: marked, so that
// no entry reads them as values. A call's row is numbered here, where the call opens. An operator this slice doesn't
// write refuses the function.
static void tape_stream_operator(TapeCC* cc, const TapeOp* op)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        switch (op->kind)
        {
            case TAPE_OP_BASE:
            case TAPE_OP_PAREN:
            case TAPE_OP_CAST:
                break;
            case TAPE_OP_BINARY:
                if (tape_stream_binary_kinds[op->token] == 0)
                {
                    tape_stream_refuse(cc, "an operator the sink doesn't write");
                }
                break;
            case TAPE_OP_UNARY:
                if (op->token != TAPE_MINUS && op->token != TAPE_TILDE && op->token != TAPE_BANG && op->token != TAPE_PLUS)
                {
                    tape_stream_refuse(cc, "an operator the sink doesn't write");
                }
                break;
            case TAPE_OP_ASSIGN:
            {
                const TapeValue* const place = cc->vtop;
                const uint32_t cls = tape_stream_class(cc, place->type);
                const uint32_t local = place->kind == TAPE_VALUE_LOCAL ? place->sym >> BUSTER_TAPE_STREAM_LOCAL_SHIFT : 0u;
                const uint32_t global = local == 0 ? tape_stream_global(cc, place) : 0u;
                if (op->token != TAPE_ASSIGN)
                {
                    tape_stream_refuse(cc, "a compound assignment");
                }
                else if (top == 0 || s->slots[top].state != TAPE_STREAM_LAZY || (local == 0 && global == 0) || !tape_stream_class_scalar(cls) ||
                         (tape_cc_own_qualifiers(place->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0 ||
                         (local != 0 && (local - 1u >= s->local_count - s->local_base || s->local_classes[s->local_base + local - 1u] != cls)))
                {
                    tape_stream_refuse(cc, "an assignment to something that isn't a scalar local or global");
                }
                else
                {
                    tape_stream_mark(s, top, local != 0 ? TAPE_STREAM_PLACE_LOCAL : TAPE_STREAM_PLACE_GLOBAL, cls);
                    s->slots[top].row = local != 0 ? local - 1u : global;
                }
                break;
            }
            case TAPE_OP_CALL:
            {
                const uint32_t index = op->a;
                const TapeValue* const callee = cc->values + index;
                if (index == 0 || index > top || s->slots[index].state != TAPE_STREAM_LAZY || callee->kind != TAPE_VALUE_GLOBAL || callee->disp != 0 ||
                    tape_cc_class(cc, callee->type) != TAPE_CLASS_FUNCTION)
                {
                    tape_stream_refuse(cc, "a call that isn't a direct call of a function");
                }
                else if (s->call_count >= BUSTER_TAPE_STREAM_CALLS)
                {
                    tape_stream_refuse(cc, "the unit's stream is full");
                }
                else if (s->twice_declared)
                {
                    tape_stream_refuse(cc, "a call in a unit that declares a returns_twice function");
                }
                else if (tape_stream_lowered_call(cc, callee->sym))
                {
                    tape_stream_refuse(cc, "a call of a library function the lowering gives a form of its own");
                }
                else
                {
                    tape_stream_mark(s, index, TAPE_STREAM_CALLEE, BUSTER_TAPE_STREAM_NO_CLASS);
                    s->slots[index].row = s->call_count - s->call_base;
                    s->call_argument_counts[s->call_count] = UINT32_MAX;
                    s->call_count += 1u;
                }
                break;
            }
            default:
                tape_stream_refuse(cc, "an operator the sink doesn't write");
                break;
        }
    }
}

// A division or a remainder by a positive power of two, the lowering's normal forms: an unsigned one's shift or mask,
// a signed one's with the sign's bias added first. The dividend's entries are written; the divisor is `value`.
static void tape_stream_divide(TapeCC* cc, TapeStream* s, uint32_t token, uint32_t cls, uint64_t value)
{
    const uint32_t shift = (uint32_t)__builtin_ctzll(value);
    const uint64_t sign = cls == BUSTER_C_TAPE_TYPED_CLASS_I64 ? 63u : 31u;
    const bool biased = tape_stream_class_signed(cls) && shift != 0;
    if (token == TAPE_SLASH)
    {
        if (biased)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DUP, cls, 0);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, sign);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SHR, cls, 0);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, value - 1u);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_AND, cls, 0);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_ADD, cls, 0);
        }
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, shift);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SHR, cls, 0);
    }
    else if (biased)
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DUP, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DUP, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, sign);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SHR, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, value - 1u);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_AND, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_ADD, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, tape_stream_constant(cls, -(int64_t)value));
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_AND, cls, 0);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SUB, cls, 0);
    }
    else
    {
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, value - 1u);
        tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_AND, cls, 0);
    }
}

// A binary operator's reduction: both operands at the usual conversions' class (a shift's left one promoted and its
// count promoted alone; a comparison's result an int), then the operator's entry. Two constants are the generator's to
// fold: the folded one stays lazy.
static void tape_stream_binary(TapeCC* cc, TapeStream* s, uint32_t token, uint32_t top)
{
    const uint32_t left = top - 1u;
    const TapeValue* const a = cc->values + left;
    const TapeValue* const b = cc->values + top;
    const bool a_constant = s->slots[left].state == TAPE_STREAM_LAZY && a->kind == TAPE_VALUE_IMM;
    const bool b_constant = s->slots[top].state == TAPE_STREAM_LAZY && b->kind == TAPE_VALUE_IMM;
    const uint32_t ta = tape_cc_class(cc, a->type);
    const uint32_t tb = tape_cc_class(cc, b->type);
    const bool compare = token >= TAPE_LT && token <= TAPE_NE;
    const bool shift = token == TAPE_SHL || token == TAPE_SHR;
    const bool integers = tape_class_in(ta, BUSTER_TAPE_CLASSES_INTEGER) && tape_class_in(tb, BUSTER_TAPE_CLASSES_INTEGER) && ta != TAPE_CLASS_BOOL && tb != TAPE_CLASS_BOOL;
    // Two pointers compared, or one with a null pointer constant: U64s.
    const bool pointers = compare && (ta == TAPE_CLASS_PTR || tb == TAPE_CLASS_PTR) && (ta == TAPE_CLASS_PTR || (a_constant && a->imm == 0 && tape_class_in(ta, BUSTER_TAPE_CLASSES_INTEGER))) &&
                          (tb == TAPE_CLASS_PTR || (b_constant && b->imm == 0 && tape_class_in(tb, BUSTER_TAPE_CLASSES_INTEGER)));
    if (a_constant && b_constant && integers)
    {
        // (Nothing to write: the generator leaves their value a constant.)
    }
    else if (!integers && !pointers)
    {
        tape_stream_refuse(cc, "an operator on operands that aren't integers");
    }
    else
    {
        const uint32_t pa = tape_class_promote(ta);
        const uint32_t pb = tape_class_promote(tb);
        const uint32_t cls = pointers ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_U64 : (shift ? pa : (pa > pb ? pa : pb));
        const uint32_t right = shift ? pb : cls;
        const uint32_t got = tape_stream_operand(cc, s, left, cls);
        const uint64_t divisor = b_constant ? tape_stream_constant(cls, b->imm) : 0u;
        const bool positive = tape_stream_class_signed(cls) ? (int64_t)divisor > 0 : divisor != 0;
        if (got == BUSTER_TAPE_STREAM_NO_CLASS)
        {
        }
        else if ((token == TAPE_SLASH || token == TAPE_PERCENT) && b_constant && positive && (divisor & (divisor - 1u)) == 0)
        {
            tape_stream_divide(cc, s, token, cls, divisor);
            tape_stream_mark(s, left, TAPE_STREAM_EMITTED, cls);
        }
        else if (tape_stream_operand(cc, s, top, right) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            const uint32_t result = compare ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_I32 : cls;
            tape_stream_entry(cc, s, tape_stream_binary_kinds[token], result, 0);
            tape_stream_mark(s, left, TAPE_STREAM_EMITTED, result);
        }
    }
    tape_stream_pop(s, top);
}

// A unary operator's reduction: the operand promoted, then NEG or NOT; `!x` is x compared with zero. A constant is the
// generator's to fold, and `+x` is the promotion alone.
static void tape_stream_unary(TapeCC* cc, TapeStream* s, uint32_t token, uint32_t top)
{
    const TapeValue* const v = cc->values + top;
    const uint32_t tv = tape_cc_class(cc, v->type);
    const bool constant = s->slots[top].state == TAPE_STREAM_LAZY && v->kind == TAPE_VALUE_IMM;
    const bool integer = tape_class_in(tv, BUSTER_TAPE_CLASSES_INTEGER) && tv != TAPE_CLASS_BOOL;
    if (constant && integer)
    {
    }
    else if (!integer && !(tv == TAPE_CLASS_PTR && token == TAPE_BANG))
    {
        tape_stream_refuse(cc, "an operator on an operand that isn't an integer");
    }
    else
    {
        const uint32_t cls = tv == TAPE_CLASS_PTR ? (uint32_t)BUSTER_C_TAPE_TYPED_CLASS_U64 : tape_class_promote(tv);
        if (tape_stream_operand(cc, s, top, cls) == BUSTER_TAPE_STREAM_NO_CLASS)
        {
        }
        else if (token == TAPE_BANG)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, cls, 0);
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_EQ, BUSTER_C_TAPE_TYPED_CLASS_I32, 0);
            tape_stream_mark(s, top, TAPE_STREAM_EMITTED, BUSTER_C_TAPE_TYPED_CLASS_I32);
        }
        else if (token != TAPE_PLUS)
        {
            tape_stream_entry(cc, s, token == TAPE_MINUS ? BUSTER_C_TAPE_TYPED_NEG : BUSTER_C_TAPE_TYPED_NOT, cls, 0);
        }
    }
}

// A cast's reduction: a CONVERT where the classes differ; a cast to void discards the value. A constant is the
// generator's to convert.
static void tape_stream_cast(TapeCC* cc, TapeStream* s, uint32_t type, uint32_t top)
{
    const TapeValue* const v = cc->values + top;
    const uint32_t to = tape_stream_class(cc, type);
    const TapeStreamSlot* const slot = s->slots + top;
    if (to == BUSTER_C_TAPE_TYPED_CLASS_VOID)
    {
        if (slot->state != TAPE_STREAM_EMITTED || slot->cls != BUSTER_C_TAPE_TYPED_CLASS_VOID)
        {
            const uint32_t cls = tape_stream_operand(cc, s, top, BUSTER_TAPE_STREAM_NO_CLASS);
            if (cls != BUSTER_TAPE_STREAM_NO_CLASS)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DISCARD, cls, 0);
                tape_stream_mark(s, top, TAPE_STREAM_EMITTED, BUSTER_C_TAPE_TYPED_CLASS_VOID);
            }
        }
    }
    else if (!tape_stream_class_scalar(to))
    {
        tape_stream_refuse(cc, "a cast to a class the sink doesn't write");
    }
    else if (slot->state == TAPE_STREAM_LAZY && v->kind == TAPE_VALUE_IMM && tape_stream_class_scalar(tape_stream_class(cc, v->type)))
    {
    }
    else if (slot->state == TAPE_STREAM_LAZY && tape_cc_class(cc, v->type) == tape_cc_class(cc, type))
    {
        // (The same class: the value stays the generator's, read where its entry is written.)
    }
    else
    {
        (void)tape_stream_operand(cc, s, top, to);
    }
}

// An assignment's reduction: the value converted to the target's class and stored; the store leaves the value.
static void tape_stream_assign(TapeCC* cc, TapeStream* s, uint32_t top)
{
    const uint32_t target = top - 1u;
    const TapeStreamSlot place = s->slots[target];
    if (top < 2u || (place.state != TAPE_STREAM_PLACE_LOCAL && place.state != TAPE_STREAM_PLACE_GLOBAL))
    {
        tape_stream_refuse(cc, "an assignment the sink didn't see open");
    }
    else if (tape_stream_operand(cc, s, top, place.cls) != BUSTER_TAPE_STREAM_NO_CLASS)
    {
        tape_stream_entry(cc, s, place.state == TAPE_STREAM_PLACE_LOCAL ? BUSTER_C_TAPE_TYPED_STORE_LOCAL : BUSTER_C_TAPE_TYPED_STORE_GLOBAL, place.cls, place.row);
        s->slots[target].start = s->slots[top].start;
        tape_stream_mark(s, target, TAPE_STREAM_EMITTED, place.cls);
    }
    tape_stream_pop(s, top);
}

// An operator's reduction, before the generator's own: its operands are still what they were.
static void tape_stream_reduce(TapeCC* cc, const TapeOp* op)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        if (top == 0)
        {
            tape_stream_refuse(cc, "an operator without an operand");
        }
        else
        {
            switch (op->kind)
            {
                case TAPE_OP_BINARY:
                    if (top < 2u)
                    {
                        tape_stream_refuse(cc, "an operator without an operand");
                    }
                    else
                    {
                        tape_stream_binary(cc, s, op->token, top);
                    }
                    break;
                case TAPE_OP_UNARY:
                    tape_stream_unary(cc, s, op->token, top);
                    break;
                case TAPE_OP_CAST:
                    tape_stream_cast(cc, s, op->a, top);
                    break;
                case TAPE_OP_ASSIGN:
                    tape_stream_assign(cc, s, top);
                    break;
                default:
                    tape_stream_refuse(cc, "an operator the sink doesn't write");
                    break;
            }
        }
    }
}

// After the generator's own reduction: what it left must be of the class the sink wrote, or the two disagree about the
// operator's type and the function is the lowering's.
static void tape_stream_reduced(TapeCC* cc)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        const TapeStreamSlot* const slot = s->slots + top;
        if (top != 0 && slot->state == TAPE_STREAM_EMITTED && slot->cls != tape_stream_class(cc, cc->vtop->type))
        {
            tape_stream_refuse(cc, "an operator whose class the sink and the generator give differently");
        }
    }
}

// A call's reduction, once the generator has checked it: each argument at its parameter's class (a variadic one
// promoted), then the CALL. Its row was numbered where it opened; its arguments' classes wait in the order the calls
// close, and the function's end puts them in the rows' order.
static void tape_stream_call(TapeCC* cc, const TapeValue* callee, uint32_t function_type, bool through_pointer)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t index = (uint32_t)(callee - cc->values);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        const uint32_t argc = top - index;
        const TapeType* const function = cc->types + (function_type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t result = tape_stream_class(cc, function->inner);
        const bool variadic = (function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0;
        if (s->slots[index].state != TAPE_STREAM_CALLEE || through_pointer || callee->kind != TAPE_VALUE_GLOBAL)
        {
            tape_stream_refuse(cc, "a call that isn't a direct call of a function");
        }
        else if ((function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 || argc < function->count || (argc > function->count && !variadic))
        {
            tape_stream_refuse(cc, "a call without a prototype's arguments");
        }
        else if (result != BUSTER_C_TAPE_TYPED_CLASS_VOID && !tape_stream_class_scalar(result))
        {
            tape_stream_refuse(cc, "a call whose result's class the sink doesn't write");
        }
        else if ((cc->compiled->sym_calls[callee->sym] & BUSTER_TAPE_CALL_NORETURN) != 0)
        {
            tape_stream_refuse(cc, "a call of a noreturn function");
        }
        else if (argc > BUSTER_TAPE_STREAM_ARGUMENTS - s->argument_count - s->scratch_count)
        {
            tape_stream_refuse(cc, "the unit's stream is full");
        }
        else
        {
            const uint32_t row = s->call_base + s->slots[index].row;
            const uint32_t* const params = cc->params + function->first;
            const uint32_t first = s->scratch_count;
            for (uint32_t i = 0; i < argc && s->live; i += 1)
            {
                const uint32_t own = tape_stream_class(cc, cc->values[index + 1u + i].type);
                const uint32_t to = i < function->count ? tape_stream_class(cc, params[i]) : (tape_stream_class_scalar(own) ? tape_stream_promote(own) : (uint32_t)BUSTER_TAPE_STREAM_NO_CLASS);
                if (!tape_stream_class_scalar(to))
                {
                    tape_stream_refuse(cc, "an argument of a class the sink doesn't write");
                }
                else if (tape_stream_operand(cc, s, index + 1u + i, to) != BUSTER_TAPE_STREAM_NO_CLASS)
                {
                    s->argument_scratch[first + i] = (uint8_t)to;
                }
            }
            if (s->live)
            {
                const uint32_t start = argc != 0 ? s->slots[index + 1u].start : s->count;
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CALL, result, row - s->call_base);
                s->scratch_count = first + argc;
                s->call_targets[row] = callee->sym;
                s->call_first[row] = first;
                s->call_argument_counts[row] = argc;
                s->call_variadic[row] = (uint8_t)variadic;
                s->call_result_classes[row] = (uint8_t)result;
                s->slots[index].start = start;
                tape_stream_mark(s, index, TAPE_STREAM_EMITTED, result);
            }
        }
        for (uint32_t i = index + 1u; i <= top; i += 1)
        {
            tape_stream_pop(s, i);
        }
    }
}

// An automatic scalar's initializer: its value converted and SET, which leaves nothing.
static void tape_stream_initialize(TapeCC* cc, bool is_static, int32_t base, uint32_t type)
{
    TapeStream* const s = is_static ? NULL : tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(cc->vtop - cc->values);
        const uint32_t cls = tape_stream_class(cc, type);
        const uint32_t local = s->declared;
        if (top == 0 || base != s->declared_base || local >= s->local_count - s->local_base || s->local_classes[s->local_base + local] != cls)
        {
            tape_stream_refuse(cc, "an initializer of something that isn't the scalar local just declared");
        }
        else if (tape_stream_operand(cc, s, top, cls) != BUSTER_TAPE_STREAM_NO_CLASS)
        {
            tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_SET_LOCAL, cls, local);
        }
        if (top != 0)
        {
            tape_stream_pop(s, top);
        }
    }
}

// An expression statement's value, which nobody uses: a DISCARD of its class, but for a void one.
static void tape_stream_discard(TapeCC* cc, const TapeValue* value)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(value - cc->values);
        if (top == 0 || top != (uint32_t)(cc->vtop - cc->values))
        {
            tape_stream_refuse(cc, "a statement without a value on top");
        }
        else
        {
            const TapeStreamSlot* const slot = s->slots + top;
            if (slot->state != TAPE_STREAM_EMITTED || slot->cls != BUSTER_C_TAPE_TYPED_CLASS_VOID)
            {
                const uint32_t cls = tape_stream_operand(cc, s, top, BUSTER_TAPE_STREAM_NO_CLASS);
                if (cls != BUSTER_TAPE_STREAM_NO_CLASS)
                {
                    tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_DISCARD, cls, 0);
                }
            }
            tape_stream_pop(s, top);
        }
    }
}

// `return e;`: the value at the result's class, and RETURN.
static void tape_stream_return(TapeCC* cc, const TapeValue* value, uint32_t result_type)
{
    TapeStream* const s = tape_stream_live(cc);
    if (s != NULL)
    {
        tape_stream_settle(cc, s);
        const uint32_t top = (uint32_t)(value - cc->values);
        const uint32_t cls = tape_stream_class(cc, result_type);
        if (top == 0 || top != (uint32_t)(cc->vtop - cc->values) || !tape_stream_class_scalar(cls) || cls != s->result_class)
        {
            tape_stream_refuse(cc, "a return of something that isn't the function's scalar result");
        }
        else
        {
            if (tape_stream_operand(cc, s, top, cls) != BUSTER_TAPE_STREAM_NO_CLASS)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_RETURN, cls, 0);
                s->returned = true;
            }
            tape_stream_pop(s, top);
        }
    }
}

// The function's end: its last return, its late conversions in their places, its arguments in its rows' order, and its
// record; or, refused, its columns given back and the reason recorded.
static void tape_stream_function_end(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name)
{
    (void)type;
    TapeStream* const s = cc->compiled->stream;
    if (s != NULL && s->inside)
    {
        TapeStream* const live = tape_stream_live(cc);
        if (live != NULL)
        {
            // The lowering ends a void function with a return, and main with its 0, whatever came before; another
            // function's last statement is its return (control that reaches its end leaves the path).
            if (s->result_class == BUSTER_C_TAPE_TYPED_CLASS_VOID)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_RETURN, BUSTER_C_TAPE_TYPED_CLASS_VOID, 0);
            }
            else if (name == cc->id_main)
            {
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_CONST, BUSTER_C_TAPE_TYPED_CLASS_I32, 0);
                tape_stream_entry(cc, s, BUSTER_C_TAPE_TYPED_RETURN, BUSTER_C_TAPE_TYPED_CLASS_I32, 0);
            }
            else if (!s->returned)
            {
                tape_stream_refuse(cc, "a function whose last statement isn't its return");
            }
            for (uint32_t c = s->call_base; c < s->call_count && s->live; c += 1)
            {
                if (s->call_argument_counts[c] == UINT32_MAX)
                {
                    tape_stream_refuse(cc, "a call that opened and didn't close");
                }
            }
            if (s->live && s->insert_count > BUSTER_TAPE_STREAM_ENTRIES - s->count)
            {
                tape_stream_refuse(cc, "the unit's stream is full");
            }
        }
        if (s->live && cc->bail == NULL)
        {
            // The late conversions, each before the entry it was kept for; those of one place in the order they came.
            // (Sorted by insertion: a function has few.)
            for (uint32_t i = 1; i < s->insert_count; i += 1)
            {
                const TapeStreamInsert insert = s->inserts[i];
                uint32_t at = i;
                while (at != 0 && s->inserts[at - 1u].at > insert.at)
                {
                    s->inserts[at] = s->inserts[at - 1u];
                    at -= 1u;
                }
                s->inserts[at] = insert;
            }
            uint32_t from = s->count;
            uint32_t to = s->count + s->insert_count;
            s->count = to;
            for (uint32_t i = s->insert_count; i != 0; i -= 1)
            {
                const TapeStreamInsert insert = s->inserts[i - 1u];
                while (from > insert.at)
                {
                    from -= 1u;
                    to -= 1u;
                    s->kinds[to] = s->kinds[from];
                    s->classes[to] = s->classes[from];
                    s->values[to] = s->values[from];
                }
                to -= 1u;
                s->kinds[to] = BUSTER_C_TAPE_TYPED_CONVERT;
                s->classes[to] = (uint8_t)insert.cls;
                s->values[to] = 0;
            }
            // The arguments' classes, each call's span where its row's order puts it.
            for (uint32_t c = s->call_base; c < s->call_count; c += 1)
            {
                const uint32_t first = s->call_first[c];
                const uint32_t count = s->call_argument_counts[c];
                memcpy(s->argument_classes + s->argument_count, s->argument_scratch + first, count);
                s->call_first[c] = s->argument_count - s->argument_base;
                s->argument_count += count;
            }
            s->functions[s->function_count] = (CTapeStreamFunction){
                .symbol = sym,
                .kinds = s->kinds + s->entry_base,
                .classes = s->classes + s->entry_base,
                .values = s->values + s->entry_base,
                .count = s->count - s->entry_base,
                .local_classes = s->local_classes + s->local_base,
                .local_flags = s->local_flags + s->local_base,
                .local_count = s->local_count - s->local_base,
                .parameter_count = s->parameter_count,
                .result_class = s->result_class,
                .call_targets = s->call_targets + s->call_base,
                .call_first = s->call_first + s->call_base,
                .call_argument_counts = s->call_argument_counts + s->call_base,
                .call_variadic = s->call_variadic + s->call_base,
                .call_result_classes = s->call_result_classes + s->call_base,
                .argument_classes = s->argument_classes + s->argument_base,
                .call_count = s->call_count - s->call_base,
                .argument_count = s->argument_count - s->argument_base,
            };
            s->function_count += 1u;
        }
        else
        {
            s->count = s->entry_base;
            s->local_count = s->local_base;
            s->call_count = s->call_base;
            s->argument_count = s->argument_base;
            if (cc->bail == NULL && s->function_count < BUSTER_TAPE_STREAM_FUNCTIONS)
            {
                s->functions[s->function_count] = (CTapeStreamFunction){ .symbol = sym, .refusal = s->refusal != NULL ? s->refusal : "the sink refused the function" };
                s->function_count += 1u;
            }
        }
        s->live = false;
        s->inside = false;
    }
}

#endif

#endif
