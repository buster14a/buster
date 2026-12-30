// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Constant values, the three facts about them and the operations on them, one function each (docs/c-types-and-constants.md,
// "Contract 2"). The integer evaluator, the floating one and the address one (compiler/lower.c) read their tokens each in
// its own way, and compute here. A value never comes without its status: what can't be told isn't known, and says why.
// Part of compiler/unit.c's unit.
//
//   wf_const_integer, _real, _address, _unknown     what an operand is
//   wf_const_cast, _unary, _binary, _select         what an operator gives, with its facts
//   wf_const_decay, _address_of, _member, _element  lvalues: which subobject an address designates

static inline uint32_t wf_type_pointee_size(WfEngine* eng, uint32_t t);

// ---------------------------------------------------------------------------
// 1. Values
// ---------------------------------------------------------------------------

typedef enum WfConstKind
{
    WF_CONST_INT,              // of an integer type
    WF_CONST_FLOAT,            // of a real floating or complex type
    WF_CONST_ADDRESS,          // of a pointer type, or an integer type that holds an address
    WF_CONST_LABEL_DIFFERENCE, // `&&a - &&b`, of an integer type (#5857)
    WF_CONST_BYTES,            // of a struct, a union or a vector: `address` says where its bytes are
} WfConstKind;

// What an address is an address in.
typedef enum WfBaseStorage
{
    WF_BASE_NONE,     // a number
    WF_BASE_STATIC,   // an object with static storage
    WF_BASE_WEAK,     // an object or function that the program can leave out, so its address can be null (#6163)
    WF_BASE_FUNCTION,
    WF_BASE_STRING,   // a string literal: the offset counts in its section, and its elements can be read
    WF_BASE_LABEL,
    WF_BASE_AUTOMATIC, // an object of a function, which has an address there but no constant one
    WF_BASE_LANES,     // no object: a vector that was computed
} WfBaseStorage;

typedef struct WfAddress WfAddress;
struct WfAddress
{
    uint32_t base;     // a symbol or a label, 0 for a number
    uint8_t storage;   // WF_BASE_*
    bool designates;   // whether `object`, `elements` and `index` mean anything
    bool null;         // a null pointer constant, `(void*)0`, whose type a `?:` leaves to its other operand (C17 6.3.2.3p3)
    bool hidden;       // the way here leads through a volatile member, or one that its union doesn't hold: nothing can be read
    int64_t offset;
    WfType object;     // the subobject that it designates
    uint32_t elements; // of the array it moves in, 1 for a lone object
    uint32_t index;    // there; equal to `elements` one past the end
};

// Why a value isn't known. A refusal gives the text (wf_const_reason_text).
typedef enum WfConstReason
{
    WF_REASON_NONE,
    WF_REASON_NAME, // the name that the value has in place of a number isn't a constant
    WF_REASON_BY_ZERO,
    WF_REASON_VARIABLE_SIZE,
    WF_REASON_EMPTY_STEP,
    WF_REASON_OBJECT,
    WF_REASON_THREAD_LOCAL,
    WF_REASON_AUTOMATIC,
    WF_REASON_STRING_END,
    WF_REASON_LABEL_TRUTH,
    WF_REASON_LABEL_CAST,
    WF_REASON_LABEL_OPERATION,
    WF_REASON_NARROW_ADDRESS,
    WF_REASON_CAST,
    WF_REASON_ADDRESS_OPERATION,
    WF_REASON_ADDRESS_ARITHMETIC,
    WF_REASON_WEAK,
    WF_REASON_OPERANDS,
    WF_REASON_SELECTED_TYPE,
    WF_REASON_NOT_LVALUE,
    WF_REASON_NOT_POINTER,
    WF_REASON_ARROW,
    WF_REASON_SUBSCRIPT,
    WF_REASON_MEMBER,
    WF_REASON_COMPLEX_PART,
    WF_REASON_PART_OPERAND,
    // What an evaluator can't read.
    WF_REASON_SYNTAX,
    WF_REASON_LITERAL,
    WF_REASON_GENERIC,
    WF_REASON_INCOMPLETE,
    WF_REASON_UNBALANCED,
    WF_REASON_MALFORMED,
    WF_REASON_TOKEN,
    WF_REASON_TOO_DEEP,
    WF_REASON_NO_OBJECT,
    WF_REASON_LABEL_PLACE,
    WF_REASON_CALL,
    WF_REASON_CHANGES,
    WF_REASON_CHOICE,
    WF_REASON_COUNT,
} WfConstReason;

// The three facts (C17 6.6p6) and two marks. Accepted, as an integer constant expression by ISO C or as an extension, and ISO
// have three answers each, the weakest first, so that an operator's is the least of its operands'.
typedef enum WfConstAnswer
{
    WF_ANSWER_NO,
    WF_ANSWER_NOT_EVALUATED, // only in an operand that isn't evaluated
    WF_ANSWER_YES,
} WfConstAnswer;

#define BUSTER_WF_FACT_KNOWN UINT8_C(0x01)
#define BUSTER_WF_FACT_ACCEPTED_SHIFT 1u
#define BUSTER_WF_FACT_ISO_SHIFT 3u
#define BUSTER_WF_FACT_WRITTEN UINT8_C(0x20)   // a floating constant as it is written, which a cast may take
#define BUSTER_WF_FACT_ASKS UINT8_C(0x40)      // a call of __builtin_constant_p, which lets `?:` leave out an operand altogether
#define BUSTER_WF_FACT_OVERFLOWED UINT8_C(0x80) // the value was reached through an overflow, which no builtin takes as an operand
#define BUSTER_WF_FACTS(accepted, iso) ((uint8_t)((accepted) << BUSTER_WF_FACT_ACCEPTED_SHIFT | (iso) << BUSTER_WF_FACT_ISO_SHIFT))

typedef struct WfConst WfConst;
struct WfConst
{
    WfType type; // void where even that isn't known
    uint8_t kind;
    uint8_t facts;
    uint16_t reason;
    union
    {
        __int128 integer; // as wf_int_wrap gives it
        struct
        {
            WfReal re;
            WfReal im;
        } real; // each in its own type's format
        WfAddress address;
        struct
        {
            uint32_t label;
            uint32_t minus;
            int64_t offset;
        } difference;
        uint32_t name; // of a value that isn't known: the name that it is for, or 0
    };
};

_Static_assert(sizeof(WfAddress) == 32u, "no larger than two floating values");
_Static_assert(sizeof(WfConst) == BUSTER_WF_CONST_BYTES && _Alignof(WfConst) == 16u, "WfEngine's const_stack holds them");

static const char* wf_const_reason_text(uint32_t reason)
{
#define BUSTER_WF_REASON_TEXT(text) "initializer element is not a compile-time constant: " text
    static const char* const texts[WF_REASON_COUNT] = {
        [WF_REASON_NONE] = BUSTER_WF_REASON_TEXT("unsupported expression"),
        [WF_REASON_NAME] = BUSTER_WF_REASON_TEXT("it reads an object"),
        [WF_REASON_BY_ZERO] = "division by zero in a constant expression",
        [WF_REASON_VARIABLE_SIZE] = "the size of a variably modified type is not a constant expression",
        [WF_REASON_EMPTY_STEP] = BUSTER_WF_REASON_TEXT("a difference of pointers to an empty type"),
        [WF_REASON_OBJECT] = BUSTER_WF_REASON_TEXT("it reads an object"),
        [WF_REASON_THREAD_LOCAL] = BUSTER_WF_REASON_TEXT("it names a thread-local object"),
        [WF_REASON_AUTOMATIC] = BUSTER_WF_REASON_TEXT("it names an automatic object"),
        [WF_REASON_STRING_END] = BUSTER_WF_REASON_TEXT("it reads outside a string literal"),
        [WF_REASON_LABEL_TRUTH] = BUSTER_WF_REASON_TEXT("it tests a difference of two label addresses"),
        [WF_REASON_LABEL_CAST] = BUSTER_WF_REASON_TEXT("unsupported cast of a difference of two label addresses"),
        [WF_REASON_LABEL_OPERATION] = BUSTER_WF_REASON_TEXT("unsupported operation on a difference of two label addresses"),
        [WF_REASON_NARROW_ADDRESS] = BUSTER_WF_REASON_TEXT("an address cast to an integer narrower than a pointer"),
        [WF_REASON_CAST] = BUSTER_WF_REASON_TEXT("unsupported cast"),
        [WF_REASON_ADDRESS_OPERATION] = BUSTER_WF_REASON_TEXT("unsupported operation on an address"),
        [WF_REASON_ADDRESS_ARITHMETIC] = BUSTER_WF_REASON_TEXT("arithmetic on an address"),
        [WF_REASON_WEAK] = BUSTER_WF_REASON_TEXT("the address of a weak symbol can be null"),
        [WF_REASON_OPERANDS] = BUSTER_WF_REASON_TEXT("invalid operands of an operator"),
        [WF_REASON_SELECTED_TYPE] = BUSTER_WF_REASON_TEXT("the type of an operand of '?:' is not known"),
        [WF_REASON_NOT_LVALUE] = BUSTER_WF_REASON_TEXT("'&' of a non-lvalue"),
        [WF_REASON_NOT_POINTER] = BUSTER_WF_REASON_TEXT("'*' of a non-pointer"),
        [WF_REASON_ARROW] = BUSTER_WF_REASON_TEXT("'->' on a non-pointer"),
        [WF_REASON_SUBSCRIPT] = BUSTER_WF_REASON_TEXT("subscript of a non-pointer"),
        [WF_REASON_MEMBER] = BUSTER_WF_REASON_TEXT("member access on a non-structure"),
        [WF_REASON_COMPLEX_PART] = BUSTER_WF_REASON_TEXT("a complex temporary's part"),
        [WF_REASON_PART_OPERAND] = BUSTER_WF_REASON_TEXT("invalid operand to __real__ or __imag__"),
        [WF_REASON_SYNTAX] = BUSTER_WF_REASON_TEXT("unsupported expression"),
        [WF_REASON_LITERAL] = BUSTER_WF_REASON_TEXT("unsupported cast or compound literal"),
        [WF_REASON_GENERIC] = BUSTER_WF_REASON_TEXT("unsupported generic selection"),
        [WF_REASON_INCOMPLETE] = BUSTER_WF_REASON_TEXT("incomplete expression"),
        [WF_REASON_UNBALANCED] = BUSTER_WF_REASON_TEXT("unbalanced expression"),
        [WF_REASON_MALFORMED] = BUSTER_WF_REASON_TEXT("malformed expression"),
        [WF_REASON_TOKEN] = BUSTER_WF_REASON_TEXT("unexpected token"),
        [WF_REASON_TOO_DEEP] = "initializer element nested too deeply",
        [WF_REASON_NO_OBJECT] = BUSTER_WF_REASON_TEXT("it names no object"),
        [WF_REASON_LABEL_PLACE] = "use of address-of-label extension outside of a function body",
        [WF_REASON_CALL] = BUSTER_WF_REASON_TEXT("it calls a function"),
        [WF_REASON_CHANGES] = BUSTER_WF_REASON_TEXT("it changes an object"),
        [WF_REASON_CHOICE] = "the first operand of __builtin_choose_expr is not an integer constant expression",
    };
#undef BUSTER_WF_REASON_TEXT
    return texts[reason < WF_REASON_COUNT ? reason : WF_REASON_NONE];
}

// Questions about a floating value that a constant is asked.

// +0.0, which has no bit set in any of the formats.
static inline WfReal wf_real_zero(void)
{
    WfReal zero;
    memset(&zero, 0, sizeof(zero));
    return zero;
}

static inline bool wf_real_is_zero(WfRealFormat format, WfReal a)
{
    return wf_real_kind(format, a) == WF_SOFT_ZERO;
}

static inline bool wf_real_is_nan(WfRealFormat format, WfReal a)
{
    return wf_real_kind(format, a) == WF_SOFT_NAN;
}

static inline bool wf_real_is_finite(WfRealFormat format, WfReal a)
{
    const uint32_t all = (1u << wf_real_layouts[format].exponent_bits) - 1u;
    return ((uint32_t)(wf_real_bits(format, a) >> wf_real_layouts[format].stored) & all) != all;
}

static inline bool wf_real_sign(WfRealFormat format, WfReal a)
{
    return wf_soft_unpack(format, a).negative;
}

// A type word without a code of its own, as today's readers of types and names give it.
static inline WfType wf_type_of_word(uint32_t word)
{
    return (WfType){
        .word = word,
        .code = 0u,
    };
}

static inline uint32_t wf_type_int_bits(WfType t)
{
    return wf_ty_is_bool(t.word) ? 1u : (wf_ty_is_i128(t.word) ? 128u : 8u << (t.word & BUSTER_WF_TY_SIZE_MASK));
}

static inline bool wf_type_int_unsigned(WfType t)
{
    return (t.word & BUSTER_WF_TY_UNSIGNED) != 0u || wf_ty_is_bool(t.word);
}

static inline bool wf_type_is_real(WfType t)
{
    return wf_ty_is_float(t.word) || wf_ty_is_ldouble(t.word);
}

// The format of a real floating type. It isn't the type: two can share one.
static WfRealFormat wf_type_real_format(WfType t)
{
    static const uint8_t formats[] = {
        [WF_FLOAT_RANK_NONE] = WF_REAL_F64,
        [WF_FLOAT_RANK_FLOAT] = WF_REAL_F32,
        [WF_FLOAT_RANK_DOUBLE] = WF_REAL_F64,
        [WF_FLOAT_RANK_LONG_DOUBLE] = BUSTER_WF_TARGET_LONG_DOUBLE,
        [WF_FLOAT_RANK_FLOAT128] = WF_REAL_F128,
    };
    return (WfRealFormat)formats[wf_type_float_rank(t)];
}

// What a floating type's value is made of: itself, or a complex type's element.
static WfType wf_type_real_part(const WfEngine* eng, WfType t)
{
    return wf_ty_is_complex(eng, t.word) ? wf_type_of_word(wf_complex_elem_ty(eng, t.word)) : t;
}

static bool wf_type_is_arithmetic(const WfEngine* eng, WfType t)
{
    return wf_type_is_int(t) || wf_type_is_real(t) || wf_ty_is_complex(eng, t.word);
}

// Whether an address keeps its subobject through a cast: the same type, qualifiers at any level aside. Those are in the codes, which
// the evaluators don't have yet and this doesn't look at.
static bool wf_const_same_target(WfEngine* eng, WfType a, WfType b)
{
    return wf_type_same(eng, wf_type_of_word(a.word), wf_type_of_word(b.word));
}

static inline bool wf_const_known(const WfConst* c)
{
    return (c->facts & BUSTER_WF_FACT_KNOWN) != 0u;
}

static inline WfConstAnswer wf_facts_accepted(uint8_t facts)
{
    return (WfConstAnswer)((facts >> BUSTER_WF_FACT_ACCEPTED_SHIFT) & 3u);
}

static inline WfConstAnswer wf_facts_iso(uint8_t facts)
{
    return (WfConstAnswer)((facts >> BUSTER_WF_FACT_ISO_SHIFT) & 3u);
}

static inline WfConstAnswer wf_answer_weaker(WfConstAnswer a, WfConstAnswer b)
{
    return a < b ? a : b;
}

// The facts of an operator's result before what the operator itself adds: its weakest operand's. Marks don't go through one.
static uint8_t wf_facts_both(uint8_t a, uint8_t b)
{
    const uint8_t answers = BUSTER_WF_FACTS(wf_answer_weaker(wf_facts_accepted(a), wf_facts_accepted(b)), wf_answer_weaker(wf_facts_iso(a), wf_facts_iso(b)));
    return (uint8_t)((a & b & BUSTER_WF_FACT_KNOWN) | ((a | b) & BUSTER_WF_FACT_OVERFLOWED) | answers);
}

// FACTS with at most these answers.
static inline uint8_t wf_facts_at_most(uint8_t facts, WfConstAnswer accepted, WfConstAnswer iso)
{
    const uint8_t rest = (uint8_t)(facts & (BUSTER_WF_FACT_KNOWN | BUSTER_WF_FACT_WRITTEN | BUSTER_WF_FACT_ASKS | BUSTER_WF_FACT_OVERFLOWED));
    return (uint8_t)(rest | BUSTER_WF_FACTS(wf_answer_weaker(wf_facts_accepted(facts), accepted), wf_answer_weaker(wf_facts_iso(facts), iso)));
}

// An integer constant, an enumerator, a size: accepted, and ISO C.
static WfConst wf_const_integer(__int128 value, WfType type)
{
    return (WfConst){
        .type = type,
        .kind = WF_CONST_INT,
        .facts = BUSTER_WF_FACT_KNOWN | BUSTER_WF_FACTS(WF_ANSWER_YES, WF_ANSWER_YES),
        .integer = wf_ty_is_bool(type.word) ? value != 0 : wf_int_wrap(value, wf_type_int_bits(type), wf_type_int_unsigned(type)),
    };
}

// An `int`, as a comparison gives it.
static inline WfConst wf_const_truth_value(bool value)
{
    return wf_const_integer(value ? 1 : 0, wf_type_int(WF_RANK_INT, false));
}

// A value that isn't a constant expression's, though it is known: an element of a string literal.
static inline WfConst wf_const_folded(WfConst c)
{
    c.facts = wf_facts_at_most(c.facts, WF_ANSWER_NO, WF_ANSWER_NO);
    return c;
}

// What `offsetof` or a builtin gives for operands with these facts: a constant expression if each has a value and met no overflow
// on the way to it, however it is written.
static WfConst wf_const_builtin(__int128 value, WfType type, uint8_t operands)
{
    WfConst c = wf_const_integer(value, type);
    const bool takes = (operands & (BUSTER_WF_FACT_KNOWN | BUSTER_WF_FACT_OVERFLOWED)) == BUSTER_WF_FACT_KNOWN;
    c.facts = (uint8_t)(BUSTER_WF_FACT_KNOWN | (operands & BUSTER_WF_FACT_OVERFLOWED) | (takes ? BUSTER_WF_FACTS(WF_ANSWER_YES, WF_ANSWER_YES) : 0u));
    return c;
}

// A call of __builtin_constant_p, with the mark that lets `?:` leave out an operand.
static inline WfConst wf_const_asked(bool value)
{
    WfConst c = wf_const_truth_value(value);
    c.facts |= BUSTER_WF_FACT_ASKS;
    return c;
}

// A real floating value of TYPE. WRITTEN: a constant as it stands in the text, within its type's range.
static WfConst wf_const_real(WfReal value, WfType type, bool written)
{
    WfConst c = {
        .type = type,
        .kind = WF_CONST_FLOAT,
        .facts = (uint8_t)(BUSTER_WF_FACT_KNOWN | (written ? BUSTER_WF_FACT_WRITTEN : 0u)),
    };
    c.real.re = value;
    c.real.im = wf_real_zero();
    return c;
}

// The address of the whole object of type OBJECT at BASE + OFFSET, as an lvalue of that type.
static WfConst wf_const_object(uint32_t base, WfBaseStorage storage, int64_t offset, WfType object)
{
    WfConst c = {
        .type = object,
        .kind = WF_CONST_ADDRESS,
        .facts = BUSTER_WF_FACT_KNOWN,
    };
    c.address = (WfAddress){
        .base = base,
        .storage = (uint8_t)storage,
        .designates = true,
        .offset = offset,
        .object = object,
        .elements = 1u,
        .index = 0u,
    };
    return c;
}

// What isn't known, with its type where that is.
static WfConst wf_const_unknown(WfType type, WfConstReason reason)
{
    return (WfConst){
        .type = type,
        .kind = WF_CONST_INT,
        .reason = (uint16_t)reason,
        .integer = 0,
    };
}

// The floating literal FID.
static WfConst wf_const_literal_real(const WfEngine* eng, uint32_t fid)
{
    const WfType type = wf_type_of_word(wf_f64_literal_type(eng, fid));
    WfReal value = wf_real_zero();
    if (fid < eng->f64_count)
    {
        if (eng->f64_kind[fid] == WF_FLOAT_LIT_FLOAT128)
        {
            value.f128 = wf_f64_literal_float128(eng, fid);
        }
        else
        {
            const bool is_f80 = eng->f64_kind[fid] == WF_FLOAT_LIT_LONG_DOUBLE;
            value = wf_real_from_bits(wf_type_real_format(type), (is_f80 ? (unsigned __int128)eng->f64_ld_hi[fid] << 64 : 0u) | eng->f64_pool[fid]);
        }
    }
    const WfRealFormat format = wf_type_real_format(type);
    // A constant out of its type's range (6.4.4p2) isn't one that a cast may take.
    return wf_const_real(value, type, wf_real_is_finite(format, value));
}

// The 64-bit integer literal IID.
static WfConst wf_const_literal_integer(const WfEngine* eng, uint32_t iid)
{
    return iid < eng->i64_count ? wf_const_integer((int64_t)eng->i64_pool[iid], wf_type_of_word(eng->i64_type[iid])) : wf_const_truth_value(false);
}

// ---------------------------------------------------------------------------
// 2. Conversions
// ---------------------------------------------------------------------------

// C isn't known, for its own reason and name or for REASON, and has TYPE. The facts stay.
static WfConst wf_const_lose(WfConst c, WfType type, WfConstReason reason)
{
    if (wf_const_known(&c))
    {
        c.reason = (uint16_t)reason;
        c.integer = 0;
    }
    c.type = type;
    c.kind = WF_CONST_INT;
    c.facts &= (uint8_t)~(BUSTER_WF_FACT_KNOWN | BUSTER_WF_FACT_OVERFLOWED);
    return c;
}

// Whether a value that C tests is nonzero; false where that isn't known, with why in *reason.
static bool wf_const_truth(const WfEngine* eng, const WfConst* c, WfConstReason* reason)
{
    bool result = false;
    if (!wf_const_known(c))
    {
        *reason = c->reason != 0u ? (WfConstReason)c->reason : WF_REASON_OPERANDS;
    }
    else if (c->kind == WF_CONST_INT)
    {
        result = c->integer != 0;
    }
    else if (c->kind == WF_CONST_FLOAT)
    {
        const WfRealFormat format = wf_type_real_format(wf_type_real_part(eng, c->type));
        result = !wf_real_is_zero(format, c->real.re) || !wf_real_is_zero(format, c->real.im);
    }
    else if (c->kind == WF_CONST_LABEL_DIFFERENCE)
    {
        *reason = WF_REASON_LABEL_TRUTH;
    }
    else if (c->kind == WF_CONST_BYTES)
    {
        *reason = WF_REASON_OPERANDS;
    }
    else if (c->address.storage == WF_BASE_WEAK)
    {
        *reason = WF_REASON_WEAK;
    }
    else
    {
        result = c->address.storage != WF_BASE_NONE || c->address.offset != 0;
    }
    return result;
}

// Whether C is a number of the type TO already, which a cast to it leaves as it is but for the facts. Most operands and
// initializers are.
static inline bool wf_const_has_type(const WfConst* c, WfType to)
{
    return to.word == c->type.word && to.code == c->type.code && wf_const_known(c) &&
           ((c->kind == WF_CONST_INT && wf_type_is_int(to)) || (c->kind == WF_CONST_FLOAT && wf_type_is_real(to)));
}

// The cast `(to)a` of an rvalue: the one conversion there is, which the operators use for their operands as well.
BUSTER_WF_COLD
static WfConst wf_const_cast(WfEngine* eng, WfConst a, WfType to)
{
    to.word = wf_ty_strip_atomic(wf_ty_strip_bitfield(to.word));
    const bool to_int = wf_type_is_int(to);
    const bool to_real = wf_type_is_real(to);
    const bool to_complex = wf_ty_is_complex(eng, to.word);
    const bool to_bool = wf_ty_is_bool(to.word);
    const bool from_int = wf_type_is_int(a.type);
    WfConst r = a;
    r.facts &= (uint8_t)~BUSTER_WF_FACT_WRITTEN;
    if (!(to_int && from_int))
    {
        // Of the other casts, only one of a floating constant as it is written to an integer type is a constant expression.
        const bool written = to_int && (a.facts & BUSTER_WF_FACT_WRITTEN) != 0u;
        r.facts = (uint8_t)((r.facts & ~BUSTER_WF_FACTS(3u, 3u)) | (written ? BUSTER_WF_FACTS(WF_ANSWER_YES, WF_ANSWER_YES) : 0u));
    }
    if (!wf_const_known(&a))
    {
        r = wf_const_lose(r, to, WF_REASON_NONE);
    }
    else if (wf_const_has_type(&a, to) || (a.kind == WF_CONST_BYTES && wf_const_same_target(eng, a.type, to)))
    {
        r.type = to;
    }
    else if (a.kind == WF_CONST_BYTES)
    {
        r = wf_const_lose(r, to, WF_REASON_CAST);
    }
    else if (to_bool)
    {
        WfConstReason reason = WF_REASON_NONE;
        const bool value = wf_const_truth(eng, &a, &reason);
        r.kind = WF_CONST_INT;
        r.type = to;
        r.integer = value ? 1 : 0;
        r = reason == WF_REASON_NONE ? r : wf_const_lose(r, to, reason == WF_REASON_LABEL_TRUTH ? WF_REASON_LABEL_CAST : reason);
    }
    else if (a.kind == WF_CONST_LABEL_DIFFERENCE)
    {
        // As in clang, only an integer type of 4 or 8 bytes that is no wider than its own.
        const uint32_t size = to.word & BUSTER_WF_TY_SIZE_MASK;
        const bool keeps = to_int && !wf_ty_is_i128(to.word) && (size == 2u || (size == 3u && wf_type_int_bits(a.type) == 64u));
        r.type = to;
        r = keeps ? r : wf_const_lose(r, to, WF_REASON_LABEL_CAST);
    }
    else if (wf_type_is_pointer(to) && a.kind != WF_CONST_FLOAT)
    {
        if (a.kind == WF_CONST_INT)
        {
            r.kind = WF_CONST_ADDRESS;
            r.address = (WfAddress){
                .offset = (int64_t)a.integer,
            };
        }
        r.address.null = a.kind == WF_CONST_INT && a.integer == 0 && wf_facts_iso(a.facts) == WF_ANSWER_YES &&
                         to.word == wf_ty_ptr(wf_ty_void(), 0u) && wf_type_own_quals(eng, wf_type_target(eng, to).code) == 0u;
        r.address.designates = a.kind == WF_CONST_ADDRESS && wf_type_is_pointer(a.type) && a.address.designates && wf_const_same_target(eng, a.type, to);
        r.type = to;
    }
    else if (to_int && a.kind == WF_CONST_ADDRESS)
    {
        if (a.address.storage == WF_BASE_NONE)
        {
            // A number as an address has no sign.
            const __int128 number = wf_type_int_unsigned(a.type) || !from_int ? (__int128)(uint64_t)a.address.offset : (__int128)a.address.offset;
            r.kind = WF_CONST_INT;
            r.integer = wf_int_wrap(number, wf_type_int_bits(to), wf_type_int_unsigned(to));
        }
        else if (wf_type_int_bits(to) != 8u * BUSTER_WF_TARGET_POINTER_BYTES)
        {
            r = wf_const_lose(r, to, WF_REASON_NARROW_ADDRESS);
        }
        else
        {
            r.address.designates = false;
        }
        r.type = to;
    }
    else if (to_int && a.kind == WF_CONST_INT)
    {
        r.type = to;
        r.integer = wf_int_wrap(a.integer, wf_type_int_bits(to), wf_type_int_unsigned(to));
    }
    else if (to_int)
    {
        __int128 whole = 0;
        const bool fits = wf_real_to_int(wf_type_real_format(wf_type_real_part(eng, a.type)), a.real.re, wf_type_int_bits(to), wf_type_int_unsigned(to), &whole);
        r.type = to;
        r.kind = WF_CONST_INT;
        r.integer = whole;
        if (!fits)
        {
            r.facts = (uint8_t)(wf_facts_at_most(r.facts, WF_ANSWER_NOT_EVALUATED, WF_ANSWER_NOT_EVALUATED) | BUSTER_WF_FACT_OVERFLOWED);
        }
    }
    else if ((to_real || to_complex) && a.kind != WF_CONST_ADDRESS)
    {
        const WfRealFormat format = wf_type_real_format(wf_type_real_part(eng, to));
        r.type = to;
        r.kind = WF_CONST_FLOAT;
        if (a.kind == WF_CONST_INT)
        {
            r.real.re = wf_real_from_int(format, a.integer, wf_type_int_unsigned(a.type));
            r.real.im = wf_real_zero();
        }
        else
        {
            const WfRealFormat from = wf_type_real_format(wf_type_real_part(eng, a.type));
            r.real.re = wf_real_convert(from, format, a.real.re);
            r.real.im = to_complex ? wf_real_convert(from, format, a.real.im) : wf_real_zero();
        }
    }
    else
    {
        r = wf_const_lose(r, to, WF_REASON_CAST);
    }
    return r;
}

// ---------------------------------------------------------------------------
// 3. Operators
// ---------------------------------------------------------------------------

// Whether an operand of an arithmetic operator is a number, not an address or a difference of labels.
static inline bool wf_const_is_number(const WfConst* c)
{
    return c->kind == WF_CONST_INT || c->kind == WF_CONST_FLOAT;
}

// An operator's result where an operand isn't known, or the operator has none for them (REASON): its type and its facts.
static WfConst wf_const_fail(const WfConst* a, const WfConst* b, WfType type, uint8_t facts, WfConstReason reason)
{
    const WfConst* const from = !wf_const_known(a) ? a : b;
    WfConst r = wf_const_unknown(type, reason);
    if (!wf_const_known(from))
    {
        r.reason = from->reason;
        r.name = from->name;
    }
    r.facts = (uint8_t)(facts & ~(BUSTER_WF_FACT_KNOWN | BUSTER_WF_FACT_OVERFLOWED));
    return r;
}

// `+a`, `-a`, `~a`, `!a`, `__real__ a` or `__imag__ a`, by its token.
BUSTER_WF_COLD
static WfConst wf_const_unary(WfEngine* eng, uint8_t op, WfConst a)
{
    const bool is_complex = wf_ty_is_complex(eng, a.type.word);
    const bool floating = is_complex || wf_type_is_real(a.type);
    const bool part = op == WF_TOK_KW_REAL || op == WF_TOK_KW_IMAG;
    const uint8_t facts = (uint8_t)((floating ? wf_facts_at_most(a.facts, WF_ANSWER_NO, WF_ANSWER_NO) : a.facts) & ~(BUSTER_WF_FACT_WRITTEN | BUSTER_WF_FACT_ASKS));
    WfConst r = a;
    r.facts = facts;
    if (op == WF_TOK_LNOT)
    {
        WfConstReason reason = WF_REASON_NONE;
        const bool value = wf_const_truth(eng, &a, &reason);
        r = wf_const_truth_value(!value);
        r = reason == WF_REASON_NONE ? r : wf_const_fail(&a, &a, r.type, facts, reason);
        r.facts = (uint8_t)(facts & (reason == WF_REASON_NONE ? 0xffu : ~(uint32_t)(BUSTER_WF_FACT_KNOWN | BUSTER_WF_FACT_OVERFLOWED)));
    }
    else if (part)
    {
        r.type = floating ? wf_type_real_part(eng, a.type) : a.type;
        if (wf_const_known(&a) && floating)
        {
            r.real.re = op == WF_TOK_KW_REAL ? a.real.re : a.real.im;
            r.real.im = wf_real_zero();
        }
        else if (wf_const_known(&a) && op == WF_TOK_KW_IMAG)
        {
            r.kind = WF_CONST_INT;
            r.integer = 0;
        }
    }
    else if (!wf_const_known(&a))
    {
        r.type = wf_type_promote(eng, a.type, 0u);
    }
    else if (a.kind == WF_CONST_BYTES)
    {
        r = wf_const_fail(&a, &a, a.type, 0u, WF_REASON_OPERANDS);
    }
    else if (a.kind == WF_CONST_ADDRESS || (a.kind == WF_CONST_LABEL_DIFFERENCE && op != WF_TOK_PLUS))
    {
        r = wf_const_fail(&a, &a, a.type, facts, WF_REASON_ADDRESS_ARITHMETIC);
    }
    else if (a.kind == WF_CONST_FLOAT)
    {
        const WfRealFormat format = wf_type_real_format(wf_type_real_part(eng, a.type));
        if (op == WF_TOK_MINUS)
        {
            r.real.re = wf_real_negate(format, a.real.re);
            r.real.im = is_complex ? wf_real_negate(format, a.real.im) : a.real.im;
        }
        else if (op == WF_TOK_BITNOT && is_complex)
        {
            r.real.im = wf_real_negate(format, a.real.im); // GNU C's conjugate
        }
        else if (op == WF_TOK_BITNOT)
        {
            r = wf_const_fail(&a, &a, a.type, facts, WF_REASON_OPERANDS);
        }
    }
    else if (a.kind == WF_CONST_INT)
    {
        r = wf_const_cast(eng, a, wf_type_promote(eng, a.type, 0u));
        r.facts = facts;
        const uint32_t bits = wf_type_int_bits(r.type);
        const bool is_unsigned = wf_type_int_unsigned(r.type);
        if (op == WF_TOK_MINUS)
        {
            const WfIntOutcome outcome = wf_int_binary(WF_TOK_MINUS, 0, r.integer, bits, is_unsigned, false, &r.integer);
            r.facts = outcome == WF_INT_FITS ? facts : (uint8_t)(wf_facts_at_most(facts, WF_ANSWER_YES, WF_ANSWER_NOT_EVALUATED) | BUSTER_WF_FACT_OVERFLOWED);
        }
        else if (op == WF_TOK_BITNOT)
        {
            r.integer = wf_int_wrap(~r.integer, bits, is_unsigned);
        }
    }
    return r;
}

// `+`, `-`, `*`, `/` or a comparison on two values of the floating or complex type TYPE, whose operands were real where a_real
// and b_real say so: such a one has no imaginary part to compute with (C17 G.5).
static WfConst wf_const_float_binary(WfEngine* eng, uint8_t op, const WfConst* a, const WfConst* b, bool a_real, bool b_real, WfType type)
{
    const WfRealFormat format = wf_type_real_format(wf_type_real_part(eng, type));
    WfConst r = *a;
    if (op >= WF_TOK_EQ && op <= WF_TOK_GE)
    {
        const WfRealOrder order = wf_real_compare(format, a->real.re, b->real.re);
        const bool same = order == WF_REAL_EQUAL && wf_real_compare(format, a->real.im, b->real.im) == WF_REAL_EQUAL;
        const bool value = (op == WF_TOK_EQ && same) || (op == WF_TOK_NE && !same) || ((op == WF_TOK_LT || op == WF_TOK_LE) && order == WF_REAL_LESS) ||
                           ((op == WF_TOK_GT || op == WF_TOK_GE) && order == WF_REAL_GREATER) || ((op == WF_TOK_LE || op == WF_TOK_GE) && order == WF_REAL_EQUAL);
        r = wf_const_truth_value(value);
    }
    else
    {
        const WfRealOp operation = op == WF_TOK_PLUS ? WF_REAL_ADD : (op == WF_TOK_MINUS ? WF_REAL_SUB : (op == WF_TOK_STAR ? WF_REAL_MUL : WF_REAL_DIV));
        const WfReal x[2] = { a->real.re, a->real.im };
        const WfReal y[2] = { b->real.re, b->real.im };
        WfReal z[2] = { wf_real_zero(), wf_real_zero() };
        const bool sum = operation == WF_REAL_ADD || operation == WF_REAL_SUB;
        if ((a_real && b_real) || sum)
        {
            z[0] = wf_real_binary(format, operation, x[0], y[0]);
            if (!a_real && !b_real)
            {
                z[1] = wf_real_binary(format, operation, x[1], y[1]);
            }
            else if (!(a_real && b_real))
            {
                z[1] = b_real ? x[1] : (operation == WF_REAL_SUB ? wf_real_negate(format, y[1]) : y[1]);
            }
        }
        else if (b_real && operation == WF_REAL_DIV)
        {
            z[0] = wf_real_binary(format, operation, x[0], y[0]);
            z[1] = wf_real_binary(format, operation, x[1], y[0]);
        }
        else if (a_real != b_real && operation == WF_REAL_MUL)
        {
            // clang has the real operand first, whose NaN then counts.
            const WfReal* const real = a_real ? x : y;
            const WfReal* const complex = a_real ? y : x;
            z[0] = wf_real_binary(format, operation, real[0], complex[0]);
            z[1] = wf_real_binary(format, operation, real[0], complex[1]);
        }
        else if (operation == WF_REAL_MUL)
        {
            wf_real_complex_mul(format, x, y, z);
        }
        else
        {
            wf_real_complex_div(format, x, y, z);
        }
        r.real.re = z[0];
        r.real.im = z[1];
        r.type = type;
    }
    return r;
}

// The bytes that adding 1 to a pointer moves it, by wf_type_step: 1 for `void` and for a function, and 0 for an empty type. An
// incomplete type has none, which fails the unit, and that of an array of variable length isn't constant.
BUSTER_WF_COLD
static WfConstReason wf_const_step(WfEngine* eng, WfType pointer, int64_t* bytes)
{
    WfStep step = { 0 };
    *bytes = (int64_t)wf_type_pointee_size(eng, pointer.word);
    return *bytes == 0 && wf_type_step(eng, pointer.word, &step) && step.varies ? WF_REASON_VARIABLE_SIZE : WF_REASON_NONE;
}

// ADDRESS moved by COUNT elements of STEP bytes. Outside its array it designates nothing, but stays an address.
static WfAddress wf_address_move(WfAddress address, int64_t count, int64_t step)
{
    const __int128 index = (__int128)address.index + count;
    address.offset = (int64_t)((uint64_t)address.offset + (uint64_t)count * (uint64_t)step);
    address.designates = address.designates && index >= 0 && index <= (__int128)address.elements;
    address.index = address.designates ? (uint32_t)index : 0u;
    address.null = false;
    return address;
}

// The integer constant C as an address, a number without a base.
static WfConst wf_const_number_address(const WfConst* c)
{
    WfConst r = *c;
    r.kind = WF_CONST_ADDRESS;
    r.address = (WfAddress){
        .offset = (int64_t)c->integer,
    };
    return r;
}

// A binary operator with an address or a difference of labels on a side; both operands are known.
BUSTER_WF_COLD
static WfConst wf_const_address_binary(WfEngine* eng, uint8_t op, const WfConst* left, const WfConst* right)
{
    const bool compares = op >= WF_TOK_EQ && op <= WF_TOK_GE;
    // `n + p` is `p + n`, and an address is compared with a number as with another address.
    const bool swaps = op == WF_TOK_PLUS && right->kind == WF_CONST_ADDRESS && left->kind == WF_CONST_INT;
    const WfConst first = compares && left->kind == WF_CONST_INT ? wf_const_number_address(left) : *left;
    const WfConst second = compares && right->kind == WF_CONST_INT ? wf_const_number_address(right) : *right;
    const WfConst* const a = swaps ? &second : &first;
    const WfConst* const b = swaps ? &first : &second;
    const bool a_pointer = wf_type_is_pointer(a->type);
    const bool b_pointer = wf_type_is_pointer(b->type);
    const bool addresses = a->kind == WF_CONST_ADDRESS && b->kind == WF_CONST_ADDRESS;
    const bool one_symbol = addresses && a->address.storage == b->address.storage && a->address.base == b->address.base;
    const bool labels = addresses && a->address.storage == WF_BASE_LABEL && b->address.storage == WF_BASE_LABEL;
    WfConst r = *a;
    WfConstReason reason = WF_REASON_NONE;
    int64_t step = 1;
    int64_t other_step = 1;
    if (a_pointer && (op == WF_TOK_PLUS || op == WF_TOK_MINUS))
    {
        reason = wf_const_step(eng, a->type, &step);
        reason = labels && b_pointer && reason == WF_REASON_NONE ? wf_const_step(eng, b->type, &other_step) : reason;
    }
    if (reason != WF_REASON_NONE)
    {
        // A step that isn't constant.
    }
    else if (a->kind == WF_CONST_LABEL_DIFFERENCE || b->kind == WF_CONST_LABEL_DIFFERENCE)
    {
        reason = WF_REASON_LABEL_OPERATION;
    }
    else if (labels && op == WF_TOK_MINUS && a_pointer == b_pointer && step == 1 && other_step == 1)
    {
        r.type = a_pointer ? BUSTER_WF_TARGET_PTRDIFF_T : wf_type_arithmetic(eng, a->type, b->type);
        r.kind = WF_CONST_LABEL_DIFFERENCE;
        r.difference.label = a->address.base;
        r.difference.minus = b->address.base;
        r.difference.offset = (int64_t)((uint64_t)a->address.offset - (uint64_t)b->address.offset);
    }
    else if ((op == WF_TOK_PLUS || op == WF_TOK_MINUS) && a->kind == WF_CONST_ADDRESS && b->kind == WF_CONST_INT)
    {
        const int64_t count = op == WF_TOK_PLUS ? (int64_t)b->integer : (int64_t)(0u - (uint64_t)b->integer);
        r.address = wf_address_move(a->address, count, step);
        r.type = a_pointer ? a->type : wf_type_arithmetic(eng, a->type, b->type);
        reason = a_pointer || wf_type_int_bits(r.type) == 8u * BUSTER_WF_TARGET_POINTER_BYTES ? reason : WF_REASON_ADDRESS_OPERATION;
    }
    else if (op == WF_TOK_MINUS && one_symbol && a_pointer == b_pointer)
    {
        // The distance in elements of the left operand's target (C17 6.5.6p9), of which an empty type has none, or in bytes between
        // two integers.
        const int64_t bytes = (int64_t)((uint64_t)a->address.offset - (uint64_t)b->address.offset);
        r = a_pointer ? wf_const_integer(bytes / (step != 0 ? step : 1), BUSTER_WF_TARGET_PTRDIFF_T)
                      : wf_const_integer(bytes, wf_type_arithmetic(eng, a->type, b->type));
        reason = step != 0 ? reason : WF_REASON_EMPTY_STEP;
    }
    else if (compares && one_symbol)
    {
        __int128 value = 0;
        (void)wf_int_binary(op, (__int128)(uint64_t)a->address.offset, (__int128)(uint64_t)b->address.offset, 64u, true, true, &value);
        r = wf_const_truth_value(value != 0);
    }
    else if ((op == WF_TOK_EQ || op == WF_TOK_NE) && ((a->address.storage == WF_BASE_NONE && a->address.offset == 0) || (b->address.storage == WF_BASE_NONE && b->address.offset == 0)))
    {
        // The address of an object or a function is never null (C17 6.3.2.3p3), but for a weak one's.
        reason = a->address.storage == WF_BASE_WEAK || b->address.storage == WF_BASE_WEAK ? WF_REASON_WEAK : reason;
        r = wf_const_truth_value(op == WF_TOK_NE);
    }
    else
    {
        reason = WF_REASON_ADDRESS_OPERATION;
        r.type = compares ? wf_type_int(WF_RANK_INT, false) : (a->kind == WF_CONST_ADDRESS ? a->type : b->type);
    }
    r.facts = BUSTER_WF_FACT_KNOWN;
    return reason == WF_REASON_NONE ? r : wf_const_lose(r, r.type, reason);
}

// The type of an operator on A and B where one of them isn't known, void where it can't be told.
static WfType wf_const_binary_type(WfEngine* eng, uint8_t op, const WfConst* a, const WfConst* b)
{
    const bool a_arithmetic = wf_type_is_arithmetic(eng, a->type);
    const bool b_arithmetic = wf_type_is_arithmetic(eng, b->type);
    WfType type = wf_type_of_word(wf_ty_void());
    if (op >= WF_TOK_EQ && op <= WF_TOK_GE)
    {
        type = wf_type_int(WF_RANK_INT, false);
    }
    else if (a_arithmetic && b_arithmetic)
    {
        type = op == WF_TOK_SHL || op == WF_TOK_SHR ? wf_type_promote(eng, a->type, 0u) : wf_type_arithmetic(eng, a->type, b->type);
    }
    else if (wf_type_is_pointer(a->type))
    {
        type = wf_type_is_pointer(b->type) ? BUSTER_WF_TARGET_PTRDIFF_T : a->type;
    }
    else if (wf_type_is_pointer(b->type))
    {
        type = b->type;
    }
    return type;
}

// `a && b`, `a || b`: the second operand isn't evaluated where the first one decides, and then only its answers count.
static uint8_t wf_facts_selected(uint8_t condition, const uint8_t* taken, const uint8_t* left_out)
{
    WfConstAnswer answers[2];
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        const uint32_t shift = i == 0u ? BUSTER_WF_FACT_ACCEPTED_SHIFT : BUSTER_WF_FACT_ISO_SHIFT;
        const WfConstAnswer c = (WfConstAnswer)((condition >> shift) & 3u);
        const WfConstAnswer t = taken != NULL ? (WfConstAnswer)((*taken >> shift) & 3u) : WF_ANSWER_YES;
        const bool out = left_out != NULL && ((*left_out >> shift) & 3u) == WF_ANSWER_NO;
        answers[i] = out ? WF_ANSWER_NO : wf_answer_weaker(c, t);
    }
    const uint8_t over = (uint8_t)((condition | (taken != NULL ? *taken : 0u)) & BUSTER_WF_FACT_OVERFLOWED);
    return (uint8_t)(BUSTER_WF_FACTS(answers[0], answers[1]) | over);
}

static WfConst wf_const_logical(WfEngine* eng, bool either, const WfConst* a, const WfConst* b)
{
    WfConstReason a_reason = WF_REASON_NONE;
    WfConstReason b_reason = WF_REASON_NONE;
    const bool a_true = wf_const_truth(eng, a, &a_reason);
    const bool b_true = wf_const_truth(eng, b, &b_reason);
    const bool decided = a_reason == WF_REASON_NONE && a_true == either;
    const WfType type = wf_type_int(WF_RANK_INT, false);
    const uint8_t a_facts = (uint8_t)(wf_type_is_int(a->type) ? a->facts : a->facts & BUSTER_WF_FACT_OVERFLOWED);
    const uint8_t b_facts = (uint8_t)(wf_type_is_int(b->type) ? b->facts : b->facts & BUSTER_WF_FACT_OVERFLOWED);
    const uint8_t facts = wf_facts_selected(a_facts, decided ? NULL : &b_facts, decided ? &b_facts : NULL);
    WfConst r = wf_const_truth_value(decided ? either : b_true);
    if (a_reason != WF_REASON_NONE || (!decided && b_reason != WF_REASON_NONE))
    {
        const WfConst* const from = a_reason != WF_REASON_NONE ? a : b;
        r = wf_const_fail(from, from, type, facts, a_reason != WF_REASON_NONE ? a_reason : b_reason);
    }
    else
    {
        r.facts = facts | BUSTER_WF_FACT_KNOWN;
    }
    return r;
}

// The facts of an integer constant as wf_const_integer makes it, beside its kind: accepted, ISO C and without an overflow.
#define BUSTER_WF_FACTS_PLAIN (BUSTER_WF_FACT_KNOWN | BUSTER_WF_FACTS(WF_ANSWER_YES, WF_ANSWER_YES))

// Whether C is such a constant and has a type of at most 64 bits that its word alone tells, no `long long` or enum.
static inline __attribute__((always_inline)) bool wf_const_is_plain(const WfConst* c)
{
    const uint32_t others = (c->type.word & ~7u) | c->type.code | (uint32_t)(c->kind ^ WF_CONST_INT) | (uint32_t)(c->facts ^ BUSTER_WF_FACTS_PLAIN);
    return others == 0u;
}

// wf_const_binary for the operators from `|` to `%` on two plain constants, as nearly all sizes, enumerators and case labels have them. B becomes the
// value. False, and B as it was, where an operand is another constant or C says more of the value: that it overflows, or that there is none.
BUSTER_WF_WARM
static bool wf_const_plain_binary(uint8_t op, const WfConst* a, WfConst* b)
{
    bool done = false;
    if (((uint32_t)wf_const_is_plain(a) & (uint32_t)wf_const_is_plain(b) & (uint32_t)((uint32_t)(op - WF_TOK_BITOR) <= WF_TOK_PERCENT - WF_TOK_BITOR)) != 0u)
    {
        // The types after the integer promotions, by their rank and sign (C17 6.3.1.8): int, unsigned, long and unsigned long are 0 to 3, two bits
        // for each of the eight type codes. The larger is the common type. Bit 1 is a long's, bit 0 an unsigned type's.
        const uint32_t ranks = 0xd080u;
        const uint32_t left = (ranks >> (2u * a->type.word)) & 3u;
        const uint32_t right = (ranks >> (2u * b->type.word)) & 3u;
        const bool shift = op == WF_TOK_SHL || op == WF_TOK_SHR;
        const uint32_t common = shift || left > right ? left : right;
        const uint32_t bits = common > 1u ? 64u : 32u;
        const bool is_unsigned = (common & 1u) != 0u;
        const uint64_t mask = common == 1u ? UINT32_MAX : UINT64_MAX;
        const int64_t x = (int64_t)((uint64_t)a->integer & mask);
        const int64_t y = (int64_t)((uint64_t)b->integer & (shift ? UINT64_MAX : mask));
        const uint64_t ux = (uint64_t)x;
        const uint64_t uy = (uint64_t)y;
        const uint32_t count = (uint32_t)uy & 63u;
        const uint64_t top = (uint64_t)is_unsigned << 63;
        bool fits = true;
        bool compares = false;
        int64_t value = 0;
        switch (op)
        {
            case WF_TOK_BITOR: value = x | y; break;
            case WF_TOK_BITXOR: value = x ^ y; break;
            case WF_TOK_AMP: value = x & y; break;
            case WF_TOK_PLUS: fits = !__builtin_add_overflow(x, y, &value) || is_unsigned; break;
            case WF_TOK_MINUS: fits = !__builtin_sub_overflow(x, y, &value) || is_unsigned; break;
            case WF_TOK_STAR: fits = !__builtin_mul_overflow(x, y, &value) || is_unsigned; break;
            case WF_TOK_SHL:
                value = (int64_t)(ux << count);
                fits = uy < bits && (is_unsigned || (x >= 0 && value >> count == x));
                break;
            case WF_TOK_SHR:
                value = is_unsigned ? (int64_t)(ux >> count) : x >> count;
                fits = uy < bits;
                break;
            case WF_TOK_SLASH:
            case WF_TOK_PERCENT:
                fits = y != 0 && (is_unsigned || y != -1);
                if (fits && is_unsigned)
                {
                    value = (int64_t)(op == WF_TOK_SLASH ? ux / uy : ux % uy);
                }
                else if (fits)
                {
                    value = op == WF_TOK_SLASH ? x / y : x % y;
                }
                break;
            default:
            {
                // `==` to `>=`: four bits for each, whether it holds for less, equal and greater.
                const uint32_t order = (int64_t)(ux ^ top) < (int64_t)(uy ^ top) ? 1u : x == y ? 2u : 4u;
                value = ((0x643152u >> (4u * (op - WF_TOK_EQ))) & order) != 0u;
                compares = true;
                break;
            }
        }
        value = (int64_t)((uint64_t)value & mask);
        done = fits && (common != 0u || compares || value == (int64_t)(int32_t)value);
        if (done)
        {
            const uint32_t type = compares ? 0u : common;
            b->type.word = 2u | (type >> 1) | ((type & 1u) << 2);
            b->integer = (type & 1u) != 0u ? (__int128)(uint64_t)value : (__int128)value;
        }
    }
    return done;
}

// The binary operator OP, a token from `||` to `%` or the comma, on two rvalues.
BUSTER_WF_COLD
static WfConst wf_const_binary(WfEngine* eng, uint8_t op, WfConst a, WfConst b)
{
    WfConst r;
    const bool shift = op == WF_TOK_SHL || op == WF_TOK_SHR;
    if (op == WF_TOK_LAND || op == WF_TOK_LOR)
    {
        r = wf_const_logical(eng, op == WF_TOK_LOR, &a, &b);
    }
    else if (op == WF_TOK_COMMA)
    {
        const uint8_t facts = wf_facts_at_most(wf_facts_both(a.facts, b.facts), WF_ANSWER_NOT_EVALUATED, WF_ANSWER_NOT_EVALUATED);
        r = b;
        r = wf_const_known(&a) && wf_const_known(&b) ? r : wf_const_fail(&a, &b, b.type, facts, WF_REASON_NONE);
        r.facts = wf_const_known(&r) ? facts : r.facts;
    }
    else if (!wf_const_known(&a) || !wf_const_known(&b))
    {
        const bool integers = wf_type_is_int(a.type) && wf_type_is_int(b.type);
        const uint8_t facts = integers ? wf_facts_both(a.facts, b.facts) : 0u;
        r = wf_const_fail(&a, &b, wf_const_binary_type(eng, op, &a, &b), facts, WF_REASON_NONE);
    }
    else if (a.kind == WF_CONST_BYTES || b.kind == WF_CONST_BYTES)
    {
        r = wf_const_fail(&a, &b, a.type, 0u, WF_REASON_OPERANDS); // vectors compute by lanes (compiler/lower_constant.c)
    }
    else if (!wf_const_is_number(&a) || !wf_const_is_number(&b))
    {
        r = wf_const_address_binary(eng, op, &a, &b);
    }
    else if (a.kind == WF_CONST_FLOAT || b.kind == WF_CONST_FLOAT)
    {
        const bool complex = wf_ty_is_complex(eng, a.type.word) || wf_ty_is_complex(eng, b.type.word);
        const bool valid = (op >= WF_TOK_EQ && op <= (complex ? WF_TOK_NE : WF_TOK_GE)) || op == WF_TOK_PLUS || op == WF_TOK_MINUS || op == WF_TOK_STAR || op == WF_TOK_SLASH;
        const uint8_t facts = wf_facts_at_most(wf_facts_both(a.facts, b.facts), WF_ANSWER_NO, WF_ANSWER_NO);
        const WfType type = wf_const_binary_type(eng, op, &a, &b);
        if (valid)
        {
            const WfType common = wf_type_arithmetic(eng, a.type, b.type);
            const WfConst x = wf_const_cast(eng, a, common);
            const WfConst y = wf_const_cast(eng, b, common);
            r = wf_const_float_binary(eng, op, &x, &y, !wf_ty_is_complex(eng, a.type.word), !wf_ty_is_complex(eng, b.type.word), common);
            r.facts = facts;
            const WfRealFormat format = wf_type_real_format(wf_type_real_part(eng, common));
            const bool nan = r.kind == WF_CONST_FLOAT && (wf_real_is_nan(format, r.real.re) || wf_real_is_nan(format, r.real.im));
            r.facts |= nan ? BUSTER_WF_FACT_OVERFLOWED : 0u;
        }
        else
        {
            r = wf_const_fail(&a, &b, type, facts, WF_REASON_OPERANDS);
        }
    }
    else
    {
        const WfType type = shift ? wf_type_promote(eng, a.type, 0u) : wf_type_arithmetic(eng, a.type, b.type);
        const uint32_t bits = wf_type_int_bits(type);
        const bool is_unsigned = wf_type_int_unsigned(type);
        const __int128 x = wf_int_wrap(a.integer, bits, is_unsigned);
        const __int128 y = shift ? b.integer : wf_int_wrap(b.integer, bits, is_unsigned);
        const uint8_t facts = wf_facts_both(a.facts, b.facts);
        const bool compares = op >= WF_TOK_EQ && op <= WF_TOK_GE;
        r = (WfConst){
            .type = compares ? wf_type_int(WF_RANK_INT, false) : type,
            .kind = WF_CONST_INT,
            .facts = facts,
        };
        const WfIntOutcome outcome = wf_int_binary(op, x, y, bits, is_unsigned, wf_type_int_unsigned(b.type), &r.integer);
        if (outcome == WF_INT_OVERFLOWS)
        {
            r.facts = (uint8_t)(wf_facts_at_most(facts, WF_ANSWER_YES, WF_ANSWER_NOT_EVALUATED) | BUSTER_WF_FACT_OVERFLOWED);
        }
        else if (outcome != WF_INT_FITS)
        {
            r.facts = (uint8_t)(wf_facts_at_most(facts, WF_ANSWER_NOT_EVALUATED, WF_ANSWER_NOT_EVALUATED) | BUSTER_WF_FACT_OVERFLOWED);
            r = outcome == WF_INT_BY_ZERO ? wf_const_fail(&a, &b, type, r.facts, WF_REASON_BY_ZERO) : r;
        }
    }
    return r;
}

// What wf_type_conditional asks about an operand.
static WfExprInfo wf_const_info(const WfConst* c)
{
    WfExprInfo info = wf_expr_value(c->type);
    info.flags |= wf_const_known(c) && c->kind == WF_CONST_ADDRESS && c->address.null ? BUSTER_WF_EXPR_NULL_POINTER : 0u;
    return info;
}

// The type of `c ? t : f`, void where it can't be told or isn't a constant's.
static WfType wf_const_select_type(WfEngine* eng, const WfConst* t, const WfConst* f)
{
    WfType type = wf_type_of_word(wf_ty_void());
    const bool numbers = wf_type_is_arithmetic(eng, t->type) && wf_type_is_arithmetic(eng, f->type);
    const bool pointers = (wf_type_is_pointer(t->type) || wf_type_is_int(t->type)) && (wf_type_is_pointer(f->type) || wf_type_is_int(f->type));
    if (numbers || pointers)
    {
        const WfExprInfo first = wf_const_info(t);
        const WfExprInfo second = wf_const_info(f);
        (void)wf_type_conditional(eng, &first, &second, &type);
    }
    else if ((t->type.word & BUSTER_WF_TY_STRUCT) != 0u && wf_const_same_target(eng, t->type, f->type))
    {
        type = t->type; // one structure or vector type
    }
    return type;
}

// `c ? t : f`, or GNU C's `c ?: f` with c in both places.
BUSTER_WF_COLD
static WfConst wf_const_select(WfEngine* eng, WfConst c, WfConst t, WfConst f, bool gnu)
{
    WfConstReason reason = WF_REASON_NONE;
    const bool first = wf_const_truth(eng, &c, &reason);
    const WfConst taken = first ? t : f;
    const WfConst left = first ? f : t;
    const WfType type = wf_const_select_type(eng, &t, &f);
    const bool integers = wf_type_is_int(t.type) && wf_type_is_int(f.type);
    const uint8_t condition = (uint8_t)(wf_type_is_int(c.type) ? c.facts : c.facts & BUSTER_WF_FACT_OVERFLOWED);
    uint8_t facts;
    if (reason == WF_REASON_NONE)
    {
        facts = wf_facts_selected(condition, &taken.facts, &left.facts);
    }
    else
    {
        // Neither operand is evaluated, by the weakest of all three. A condition without a value isn't accepted itself.
        facts = wf_facts_selected(wf_facts_selected(condition, NULL, &t.facts), NULL, &f.facts);
    }
    const bool known = reason == WF_REASON_NONE && wf_const_known(&taken);
    if ((c.facts & BUSTER_WF_FACT_ASKS) != 0u && !gnu)
    {
        // clang then forgets an overflow in the operand taken as well.
        facts = known ? BUSTER_WF_FACTS(WF_ANSWER_YES, WF_ANSWER_YES) : 0u;
    }
    facts = wf_facts_at_most(facts, integers ? WF_ANSWER_YES : WF_ANSWER_NO, integers && !gnu ? WF_ANSWER_YES : WF_ANSWER_NO);
    WfConst r;
    if (reason != WF_REASON_NONE)
    {
        r = wf_const_fail(&c, &c, type, facts, reason);
    }
    else if (!wf_const_known(&taken))
    {
        r = wf_const_fail(&taken, &taken, type, facts, WF_REASON_NONE);
    }
    else if (type.word == wf_ty_void())
    {
        r = wf_const_fail(&c, &c, type, facts, WF_REASON_SELECTED_TYPE);
    }
    else
    {
        r = wf_const_cast(eng, taken, type);
        if (r.kind == WF_CONST_ADDRESS)
        {
            r.address.null = false;
        }
        r.facts = facts | BUSTER_WF_FACT_KNOWN;
    }
    return r;
}

// ---------------------------------------------------------------------------
// 4. Lvalues: an address constant whose type is the object's, not a pointer's
// ---------------------------------------------------------------------------

// `&x` of an lvalue: a pointer to the whole object. To a function it is a `void *`, which GNU C steps by bytes.
static WfConst wf_const_address_of(WfEngine* eng, WfConst x, bool is_function)
{
    x.type = wf_type_of_word(is_function ? wf_ty_ptr(wf_ty_void(), 0u) : wf_ty_pointer_to(eng, x.type.word));
    return x;
}

// An array lvalue as a value: a pointer to its first element.
static WfConst wf_const_decay(WfEngine* eng, WfConst x)
{
    const uint32_t id = wf_ty_arr_id(x.type.word);
    const WfType element = wf_type_of_word(wf_ty_deref_ext(eng, x.type.word));
    x.type = wf_type_of_word(wf_ty_pointer_to(eng, element.word));
    if (wf_const_known(&x))
    {
        x.address.designates = x.address.designates && x.address.index < x.address.elements;
        x.address.object = element;
        x.address.elements = id != 0u && id <= eng->arr_count ? eng->arr_info[id].elem_count : 0u;
        x.address.index = 0u;
    }
    return x;
}

// The lvalue `*p`.
static WfConst wf_const_target(const WfEngine* eng, WfConst p, bool to_function)
{
    p.type = wf_type_of_word(to_function ? 0u : wf_ty_deref_ext(eng, p.type.word));
    return p;
}

// The member of TYPE at OFFSET in the lvalue x.
static WfConst wf_const_member(WfConst x, int64_t offset, WfType type)
{
    if (wf_const_known(&x))
    {
        x.address.offset = (int64_t)((uint64_t)x.address.offset + (uint64_t)offset);
        x.address.designates = x.address.designates && x.address.index < x.address.elements;
        x.address.object = type;
        x.address.elements = 1u;
        x.address.index = 0u;
    }
    x.type = type;
    return x;
}

// Whether the lvalue x can be read as an object of its own type: it designates one, and doesn't stand past the end.
static bool wf_const_readable(WfEngine* eng, const WfConst* x)
{
    return wf_const_known(x) && x->kind == WF_CONST_ADDRESS && x->address.designates && x->address.index < x->address.elements &&
           wf_const_same_target(eng, x->type, x->address.object);
}
