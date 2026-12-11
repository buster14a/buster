// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's builtins bound where they are first named (#3817). A name no declaration binds and the builtins'
// catalog (c_builtin_catalog.c, cbuiltin_resolve) knows is bound then, in the undeclared name's branch, which left the
// path before: tape_cc_init binds no more names, the identifier table holds no more (an empty unit's pages stay), and a
// unit that names none of them pays nothing. A name of a family below that isn't taken leaves as it did. Each family
// is checked and computed as clang 23 does, and leaves wherever that is clang's diagnostic or a case the path can't
// tell from one:
//
//   classification   __builtin_isinf, isfinite, isnormal, issubnormal, iszero, signbit, signbitf and isinf_sign of a
//                    float or a double, from its bits; fabs and fabsf
//   fences           __atomic_thread_fence and __atomic_signal_fence, and their __c11_ names
//   alignment        __builtin_align_up, align_down and is_aligned
//   overflow         __builtin_add_overflow, sub and mul, and the typed ones, __builtin_sadd_overflow to umulll
//   addressof        __builtin_addressof: & of its operand as the operator takes it
//   clear_padding    __builtin_clear_padding: zeroes the padding bytes and bits of the object a pointer names
//   library          __builtin_X of a library function X (memset, strlen, sqrt, printf): a call of X, checked as X's
//                    (tape_cc_builtin_library, in c_tape_cc.c beside the library declarations' checks, #4253)
//   alloca           __builtin_alloca and its uninitialized and with_align forms: the frame's room below the stack
//                    pointer (tape_cc_builtin_alloca, #4253)
//   the bootstrap's  clrsb, clrsbl, clrsbll, cpu_supports, elementwise_max, _min, _clzg, _popcount, _fshl, _fshr, _abs, _add_sat and _sub_sat of integer
//                    vectors, and reduce_add, _mul, _and, _or, _xor, _min and _max of them; unpredictable, and the
//                    nontemporal store of a 64-byte vector (#4252)
//
// Left listed (tape.md's builtins): fpclassify of a selector that isn't an integer constant expression (clang evaluates
// only the selected one; the path's calls evaluate every argument first); isfpclass of a mask that isn't one (clang's
// error); and the library builtins that aren't calls of their function or whose call clang folds to another value
// (setjmp, strcmp: tape_cc_builtin_library). A long double's classes are taken (#4252): its x87 encodings by six
// bits of its fields (tape_cc_x87_index), clang's answer for each from c_builtin_float_classes.c, the full pipeline's.
//
//   tape_cc_builtin_late           the binding, from tape_cc_operand_ident_slow
//   tape_builtin_calls             a builtin call's marks: a const or pure one's unused value (-Wunused-value)
//   tape_cc_builtin_late_call      the call, from tape_cc_builtin
//   tape_cc_builtin_library_callee a library builtin's call, from tape_cc_call: its function's
//   tape_cc_library_builtin_marks  a library builtin's function's marks, as tape_cc_call_ask's of a declared one

#ifndef BUSTER_C_TAPE_BUILTINS_C
#define BUSTER_C_TAPE_BUILTINS_C

#include "buster/compiler/c_builtin_catalog.c"
#include "buster/compiler/c_builtin_float_classes.c"

// A builtin bound here: TAPE_BUILTIN_LATE + its catalog identity (CBuiltinId), past the vector builtins' numbers; and a
// library builtin, TAPE_BUILTIN_LIBRARY + the symbol its call reaches (tape_cc_builtin_library), past those.
#define TAPE_BUILTIN_LATE 0x10000u
#define TAPE_BUILTIN_LIBRARY 0x40000000u

// The builtins the catalog doesn't have, bound late as the catalog's are, past its numbers (#4253).
#define TAPE_BUILTIN_LATE_THREAD_POINTER 0xff00u
#define TAPE_BUILTIN_LATE_DEBUGTRAP 0xff01u
#define TAPE_BUILTIN_LATE_UNPREDICTABLE 0xff02u

static uint32_t tape_cc_builtin_library(TapeCC* cc, uint32_t ident);
static TapeValue tape_cc_builtin_alloca(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc, uint32_t ice);
static uint32_t tape_cc_address_packed(TapeCC* cc, TapeValue* v);

// An x86 builtin bound by its row (#4252, tape_cc_x86_bind): TAPE_BUILTIN_ROW + its place among the unit's, with
// TAPE_BUILTIN_ROW_PURE where clang's record of it says const or pure. Below the library builtins' numbers, which a
// test of a row's (`>= TAPE_BUILTIN_ROW`) excludes where a library builtin's value can reach it.
#define TAPE_BUILTIN_ROW 0x10000000u
#define TAPE_BUILTIN_ROW_PURE 0x08000000u
#define TAPE_BUILTIN_ROW_INDEX 0xffffu

// An x86 builtin of one instruction that names its registers or has no row (#4252): TAPE_BUILTIN_LEAF + its TapeLeaf,
// with TAPE_BUILTIN_LEAF_PURE where clang's record says const (a count's). Past the late builtins' numbers.
#define TAPE_BUILTIN_LEAF 0x20000u
#define TAPE_BUILTIN_LEAF_PURE 0x100u
#define TAPE_BUILTIN_LEAF_INDEX 0xffu
_Static_assert((uint32_t)CBUILTIN_COUNT <= TAPE_BUILTIN_LEAF - TAPE_BUILTIN_LATE && TAPE_BUILTIN_LATE_DEBUGTRAP < TAPE_BUILTIN_LEAF - TAPE_BUILTIN_LATE,
               "the late builtins' numbers end before the leaves'");
_Static_assert((TAPE_BUILTIN_ROW | TAPE_BUILTIN_ROW_PURE | TAPE_BUILTIN_ROW_INDEX) < TAPE_BUILTIN_LIBRARY, "the rows' numbers end before the library builtins'");

typedef enum TapeLeaf
{
    TAPE_LEAF_PAUSE,
    TAPE_LEAF_LFENCE,
    TAPE_LEAF_MFENCE,
    TAPE_LEAF_SFENCE,
    TAPE_LEAF_GETCSR,
    TAPE_LEAF_SETCSR,
    TAPE_LEAF_CLFLUSH,
    TAPE_LEAF_RDTSC,
    TAPE_LEAF_RDPMC,
    TAPE_LEAF_LZCNT32,
    TAPE_LEAF_LZCNT64,
    TAPE_LEAF_TZCNT32,
    TAPE_LEAF_TZCNT64,
    TAPE_LEAF_PREFETCH,        // _mm_prefetch's function, which its header's macro stands before: declared, and no call's
    TAPE_LEAF_MONITORX,        // of three arguments each (tape_cc_builtin_mwaitx)
    TAPE_LEAF_MWAITX,
    TAPE_LEAF_COUNT
} TapeLeaf;

typedef struct TapeLeafName TapeLeafName;
struct TapeLeafName
{
    const char* text;
    uint8_t leaf;
    uint8_t declared;          // clang's builtin of a function its header declares, and no name's without the declaration
};

// The names clang 23 takes for them: __builtin_ia32_ ones and __rdtsc without a declaration, and the functions that
// xmmintrin.h and emmintrin.h declare (clang's library builtins of the target: a declaration of another type is its
// error, and a call is the instruction, no function's).
static const TapeLeafName tape_leaf_names[] = {
    { "_mm_pause", TAPE_LEAF_PAUSE, 1 },
    { "_mm_lfence", TAPE_LEAF_LFENCE, 1 },
    { "_mm_mfence", TAPE_LEAF_MFENCE, 1 },
    { "_mm_sfence", TAPE_LEAF_SFENCE, 1 },
    { "_mm_getcsr", TAPE_LEAF_GETCSR, 1 },
    { "_mm_setcsr", TAPE_LEAF_SETCSR, 1 },
    { "_mm_clflush", TAPE_LEAF_CLFLUSH, 1 },
    { "_mm_prefetch", TAPE_LEAF_PREFETCH, 1 },
    { "__rdtsc", TAPE_LEAF_RDTSC, 1 },
    { "__builtin_ia32_pause", TAPE_LEAF_PAUSE, 0 },
    { "__builtin_ia32_lfence", TAPE_LEAF_LFENCE, 0 },
    { "__builtin_ia32_mfence", TAPE_LEAF_MFENCE, 0 },
    { "__builtin_ia32_sfence", TAPE_LEAF_SFENCE, 0 },
    { "__builtin_ia32_stmxcsr", TAPE_LEAF_GETCSR, 0 },
    { "__builtin_ia32_ldmxcsr", TAPE_LEAF_SETCSR, 0 },
    { "__builtin_ia32_clflush", TAPE_LEAF_CLFLUSH, 0 },
    { "__rdtsc", TAPE_LEAF_RDTSC, 0 },
    { "__builtin_ia32_rdtsc", TAPE_LEAF_RDTSC, 0 },
    { "__builtin_ia32_rdpmc", TAPE_LEAF_RDPMC, 0 },
    { "__builtin_ia32_lzcnt_u32", TAPE_LEAF_LZCNT32, 0 },
    { "__builtin_ia32_lzcnt_u64", TAPE_LEAF_LZCNT64, 0 },
    { "__builtin_ia32_tzcnt_u32", TAPE_LEAF_TZCNT32, 0 },
    { "__builtin_ia32_tzcnt_u64", TAPE_LEAF_TZCNT64, 0 },
    { "__builtin_ia32_monitorx", TAPE_LEAF_MONITORX, 0 },
    { "__builtin_ia32_mwaitx", TAPE_LEAF_MWAITX, 0 },
};

// A leaf's prototype: its result, and its one parameter where it has one (0: none). The pointer is clflush's, a
// `const void*`, made where it is asked.
typedef struct TapeLeafInfo TapeLeafInfo;
struct TapeLeafInfo
{
    uint32_t result;
    uint32_t param;
    bool pointer;
    bool pure;
};

static const TapeLeafInfo tape_leaf_infos[TAPE_LEAF_COUNT] = {
    [TAPE_LEAF_PAUSE] = { BUSTER_TAPE_T_VOID, 0, false, false },
    [TAPE_LEAF_LFENCE] = { BUSTER_TAPE_T_VOID, 0, false, false },
    [TAPE_LEAF_MFENCE] = { BUSTER_TAPE_T_VOID, 0, false, false },
    [TAPE_LEAF_SFENCE] = { BUSTER_TAPE_T_VOID, 0, false, false },
    [TAPE_LEAF_GETCSR] = { BUSTER_TAPE_T_UINT, 0, false, false },
    [TAPE_LEAF_SETCSR] = { BUSTER_TAPE_T_VOID, BUSTER_TAPE_T_UINT, false, false },
    [TAPE_LEAF_CLFLUSH] = { BUSTER_TAPE_T_VOID, 0, true, false },
    [TAPE_LEAF_RDTSC] = { BUSTER_TAPE_T_ULLONG, 0, false, false },
    [TAPE_LEAF_RDPMC] = { BUSTER_TAPE_T_LLONG, BUSTER_TAPE_T_INT, false, false },
    [TAPE_LEAF_LZCNT32] = { BUSTER_TAPE_T_UINT, BUSTER_TAPE_T_UINT, false, true },
    [TAPE_LEAF_LZCNT64] = { BUSTER_TAPE_T_ULLONG, BUSTER_TAPE_T_ULLONG, false, true },
    [TAPE_LEAF_TZCNT32] = { BUSTER_TAPE_T_UINT, BUSTER_TAPE_T_UINT, false, true },
    [TAPE_LEAF_TZCNT64] = { BUSTER_TAPE_T_ULLONG, BUSTER_TAPE_T_ULLONG, false, true },
    [TAPE_LEAF_PREFETCH] = { BUSTER_TAPE_T_VOID, BUSTER_TAPE_T_INT, true, false },
    [TAPE_LEAF_MONITORX] = { BUSTER_TAPE_T_VOID, BUSTER_TAPE_T_UINT, true, false },
    [TAPE_LEAF_MWAITX] = { BUSTER_TAPE_T_VOID, BUSTER_TAPE_T_UINT, false, false },
};

// The leaf a name is, a declared function's or not; TAPE_LEAF_COUNT for none.
static __attribute__((noinline, cold)) uint32_t tape_leaf_of(const char* text, uint32_t length, bool declared)
{
    uint32_t leaf = TAPE_LEAF_COUNT;
    for (uint32_t i = 0; i < sizeof(tape_leaf_names) / sizeof(tape_leaf_names[0]) && leaf == TAPE_LEAF_COUNT; i += 1)
    {
        const TapeLeafName* const name = tape_leaf_names + i;
        if ((name->declared != 0) == declared && strlen(name->text) == length && memcmp(name->text, text, length) == 0)
        {
            leaf = name->leaf;
        }
    }
    return leaf;
}

static TapeValue tape_leaf_value(uint32_t leaf)
{
    return (TapeValue){ .type = BUSTER_TAPE_T_UNSUPPORTED, .kind = TAPE_VALUE_BUILTIN,
                        .imm = (int64_t)(TAPE_BUILTIN_LEAF | (tape_leaf_infos[leaf].pure ? TAPE_BUILTIN_LEAF_PURE : 0u) | leaf) };
}

// A first declaration, with external linkage, of a name `_mm_...` or `__rdtsc` (tape_cc_library_declaration): where
// the name is one of the target's library builtins above, a function's declaration of its type binds the name to the
// leaf for the rest of the unit, and makes no symbol (a call is the instruction; the path declared an undefined
// function before, which no library has). One of another type is clang's error ("conflicting types"), and so is an
// object ("redefinition as different kind of symbol"). Whether the name was one.
static __attribute__((noinline, cold)) bool tape_cc_leaf_declared(TapeCC* cc, uint32_t name, uint32_t type, bool is_function)
{
    const TapeIdents* const names = cc->tape->names;
    const uint32_t leaf = tape_leaf_of(tape_ident_text(names, name), tape_ident_length(names, name), true);
    if (leaf != TAPE_LEAF_COUNT && !is_function)
    {
        tape_cc_bail(cc, "an object named as an x86 intrinsic's function (redefinition as different kind of symbol)");
    }
    else if (leaf != TAPE_LEAF_COUNT && cc->scope_depth != 0)
    {
        // (The binding is the unit's, and a block's declaration ends with its block.)
        tape_cc_bail(cc, "a block's declaration of an x86 intrinsic's function");
    }
    else if (leaf != TAPE_LEAF_COUNT)
    {
        const TapeLeafInfo* const info = tape_leaf_infos + leaf;
        const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t pointee = (leaf == TAPE_LEAF_PREFETCH ? BUSTER_TAPE_T_CHAR : BUSTER_TAPE_T_VOID) | BUSTER_TAPE_TYPE_CONST;
        const uint32_t count = (info->pointer ? 1u : 0u) + (info->param != 0 ? 1u : 0u);
        bool same = (function->flags & (BUSTER_TAPE_TYPE_VARIADIC | BUSTER_TAPE_TYPE_OLD_STYLE)) == 0 && function->count == count &&
                    tape_cc_types_compatible(cc, tape_cc_unqualified(function->inner), info->result);
        if (same && info->pointer)
        {
            same = tape_cc_types_compatible(cc, tape_cc_unqualified(cc->params[function->first]), tape_cc_pointer_to(cc, pointee));
        }
        if (same && info->param != 0)
        {
            same = tape_cc_types_compatible(cc, tape_cc_unqualified(cc->params[function->first + count - 1u]), info->param);
        }
        if (!same)
        {
            tape_cc_bail(cc, "a declaration of an x86 intrinsic's function with another type (conflicting types)");
        }
        else
        {
            cc->bindings[name] = tape_leaf_value(leaf);
        }
    }
    return leaf != TAPE_LEAF_COUNT;
}

static bool tape_builtin_late_taken(uint32_t id)
{
    bool taken = false;
    switch (id)
    {
        case CBUILTIN_ISINF:
        case CBUILTIN_ISFINITE:
        case CBUILTIN_ISNORMAL:
        case CBUILTIN_ISSUBNORMAL:
        case CBUILTIN_ISZERO:
        case CBUILTIN_SIGNBIT:
        case CBUILTIN_SIGNBITF:
        case CBUILTIN_ISINF_SIGN:
        case CBUILTIN_ISSIGNALING:
        case CBUILTIN_ISFPCLASS:
        case CBUILTIN_FPCLASSIFY:
        case CBUILTIN_SIGNBITL:
        case CBUILTIN_CANONICALIZE:
        case CBUILTIN_CANONICALIZEF:
        case CBUILTIN_CANONICALIZEL:
        case CBUILTIN_FABS:
        case CBUILTIN_FABSF:
        case CBUILTIN_ATOMIC_THREAD_FENCE:
        case CBUILTIN_ATOMIC_SIGNAL_FENCE:
        case CBUILTIN_C11_ATOMIC_THREAD_FENCE:
        case CBUILTIN_C11_ATOMIC_SIGNAL_FENCE:
        case CBUILTIN_ATOMIC_FETCH_NAND:
        case CBUILTIN_ATOMIC_NAND_FETCH:
        case CBUILTIN_ATOMIC_FETCH_UINC:
        case CBUILTIN_ATOMIC_FETCH_UDEC:
        case CBUILTIN_ATOMIC_TEST_AND_SET:
        case CBUILTIN_ATOMIC_CLEAR:
        case CBUILTIN_SYNC_FETCH_AND_ADD:
        case CBUILTIN_SYNC_FETCH_AND_SUB:
        case CBUILTIN_SYNC_FETCH_AND_OR:
        case CBUILTIN_SYNC_FETCH_AND_AND:
        case CBUILTIN_SYNC_FETCH_AND_XOR:
        case CBUILTIN_SYNC_FETCH_AND_NAND:
        case CBUILTIN_SYNC_ADD_AND_FETCH:
        case CBUILTIN_SYNC_SUB_AND_FETCH:
        case CBUILTIN_SYNC_OR_AND_FETCH:
        case CBUILTIN_SYNC_AND_AND_FETCH:
        case CBUILTIN_SYNC_XOR_AND_FETCH:
        case CBUILTIN_SYNC_NAND_AND_FETCH:
        case CBUILTIN_SYNC_BOOL_COMPARE_AND_SWAP:
        case CBUILTIN_SYNC_VAL_COMPARE_AND_SWAP:
        case CBUILTIN_SYNC_LOCK_TEST_AND_SET:
        case CBUILTIN_SYNC_LOCK_RELEASE:
        case CBUILTIN_SYNC_SWAP:
        case CBUILTIN_ATOMIC_FETCH_FMAXIMUM:
        case CBUILTIN_ATOMIC_FETCH_FMAXIMUM_NUM:
        case CBUILTIN_ATOMIC_FETCH_FMINIMUM:
        case CBUILTIN_ATOMIC_FETCH_FMINIMUM_NUM:
        case CBUILTIN_FLT_ROUNDS:
        case CBUILTIN_NANF16:
        case CBUILTIN_NANSF16:
        case CBUILTIN_INFF16:
        case CBUILTIN_HUGE_VALF16:
        case CBUILTIN_NANF128:
        case CBUILTIN_NANSF128:
        case CBUILTIN_INFF128:
        case CBUILTIN_HUGE_VALF128:
        case CBUILTIN_ALIGN_UP:
        case CBUILTIN_ALIGN_DOWN:
        case CBUILTIN_IS_ALIGNED:
        case CBUILTIN_DUMP_STRUCT:
        case CBUILTIN_ADD_OVERFLOW:
        case CBUILTIN_SUB_OVERFLOW:
        case CBUILTIN_MUL_OVERFLOW:
        case CBUILTIN_UMULL_OVERFLOW:
        case CBUILTIN_ISGREATER:
        case CBUILTIN_ISGREATEREQUAL:
        case CBUILTIN_ISLESS:
        case CBUILTIN_ISLESSEQUAL:
        case CBUILTIN_ISLESSGREATER:
        case CBUILTIN_ISUNORDERED:
        case CBUILTIN_ADDRESSOF:
        case CBUILTIN_CLEAR_PADDING:
        case CBUILTIN_FRAME_ADDRESS:
        case CBUILTIN_RETURN_ADDRESS:
        case CBUILTIN_ALLOCA:
        case CBUILTIN_ALLOCA_UNINITIALIZED:
        case CBUILTIN_ALLOCA_WITH_ALIGN:
        case CBUILTIN_ALLOCA_WITH_ALIGN_UNINITIALIZED:
        case TAPE_BUILTIN_LATE_THREAD_POINTER:
        case TAPE_BUILTIN_LATE_DEBUGTRAP:
        case TAPE_BUILTIN_LATE_UNPREDICTABLE:
        case CBUILTIN_NONTEMPORAL_STORE:
        case CBUILTIN_CLRSB:
        case CBUILTIN_CLRSBL:
        case CBUILTIN_CLRSBLL:
        case CBUILTIN_CPU_SUPPORTS:
        case CBUILTIN_ELEMENTWISE_MAX:
        case CBUILTIN_ELEMENTWISE_MIN:
        case CBUILTIN_ELEMENTWISE_CLZG:
        case CBUILTIN_ELEMENTWISE_POPCOUNT:
        case CBUILTIN_ELEMENTWISE_FSHL:
        case CBUILTIN_ELEMENTWISE_FSHR:
        case CBUILTIN_ELEMENTWISE_ABS:
        case CBUILTIN_ELEMENTWISE_ADD_SAT:
        case CBUILTIN_ELEMENTWISE_SUB_SAT:
        case CBUILTIN_FFS:
        case CBUILTIN_FFSL:
        case CBUILTIN_FFSLL:
        case CBUILTIN_PARITY:
        case CBUILTIN_PARITYL:
        case CBUILTIN_PARITYLL:
        case CBUILTIN_BITREVERSE8:
        case CBUILTIN_BITREVERSE16:
        case CBUILTIN_BITREVERSE32:
        case CBUILTIN_BITREVERSE64:
        case CBUILTIN_BITREVERSEG:
        case CBUILTIN_BSWAPG:
        case CBUILTIN_CLZS:
        case CBUILTIN_CTZS:
        case CBUILTIN_POPCOUNTG:
        case CBUILTIN_CLZG:
        case CBUILTIN_CTZG:
        case CBUILTIN_STDC_LEADING_ZEROS:
        case CBUILTIN_STDC_LEADING_ONES:
        case CBUILTIN_STDC_TRAILING_ZEROS:
        case CBUILTIN_STDC_TRAILING_ONES:
        case CBUILTIN_STDC_FIRST_LEADING_ZERO:
        case CBUILTIN_STDC_FIRST_LEADING_ONE:
        case CBUILTIN_STDC_FIRST_TRAILING_ZERO:
        case CBUILTIN_STDC_FIRST_TRAILING_ONE:
        case CBUILTIN_STDC_COUNT_ZEROS:
        case CBUILTIN_STDC_COUNT_ONES:
        case CBUILTIN_STDC_HAS_SINGLE_BIT:
        case CBUILTIN_STDC_BIT_WIDTH:
        case CBUILTIN_STDC_BIT_FLOOR:
        case CBUILTIN_STDC_BIT_CEIL:
        case CBUILTIN_STDC_ROTATE_LEFT:
        case CBUILTIN_STDC_ROTATE_RIGHT:
        case CBUILTIN_REDUCE_ADD:
        case CBUILTIN_REDUCE_MUL:
        case CBUILTIN_REDUCE_AND:
        case CBUILTIN_REDUCE_OR:
        case CBUILTIN_REDUCE_XOR:
        case CBUILTIN_REDUCE_MIN:
        case CBUILTIN_REDUCE_MAX:
            taken = true;
            break;
        default:
            // The typed overflow builtins, sadd to umulll.
            taken = id >= CBUILTIN_SADD_OVERFLOW && id <= CBUILTIN_UMULLL_OVERFLOW;
            break;
    }
    return taken;
}

// The name `ident`, which no declaration binds, as an operand (tape_cc_operand_ident_slow; `called`: its `(` follows):
// a builtin of the families above is bound for the rest of the unit, and a called __builtin_memset is the unit's
// memset (tape_cc_library_builtin); anything else leaves as an undeclared name.
static __attribute__((noinline, cold)) void tape_cc_builtin_late(TapeCC* cc, TapeValue* v, uint32_t ident, bool called)
{
    const TapeIdents* const names = cc->tape->names;
    const char* const text = tape_ident_text(names, ident);
    const uint32_t length = tape_ident_length(names, ident);
    const CBuiltinId resolved = cbuiltin_resolve(text, length);
    // (The three the catalog doesn't have, by their names.)
    const uint32_t id = length == 24u && memcmp(text, "__builtin_thread_pointer", 24) == 0 ? TAPE_BUILTIN_LATE_THREAD_POINTER :
                        length == 19u && memcmp(text, "__builtin_debugtrap", 19) == 0 ? TAPE_BUILTIN_LATE_DEBUGTRAP :
                        length == 23u && memcmp(text, "__builtin_unpredictable", 23) == 0 ? TAPE_BUILTIN_LATE_UNPREDICTABLE : (uint32_t)resolved;
    const uint32_t library = tape_builtin_late_taken(id) ? 0u : tape_cc_builtin_library(cc, ident);
    if (tape_builtin_late_taken(id) || library != 0)
    {
        const uint32_t builtin = library != 0 ? TAPE_BUILTIN_LIBRARY + library : TAPE_BUILTIN_LATE + id;
        const TapeValue bound = { .type = BUSTER_TAPE_T_UNSUPPORTED, .kind = TAPE_VALUE_BUILTIN, .imm = (int64_t)builtin };
#if BUSTER_TAPE_CACHE
        if (__builtin_expect(cc->lane_cache != NULL && cc->bindings[ident].kind == TAPE_VALUE_NONE, 0))
        {
            tape_cc_mark_bind_dirty(cc, ident);
        }
#endif
        cc->bindings[ident] = bound;
        *v = bound;
    }
    else if (!tape_cc_x86_bind(cc, v, ident))
    {
        const uint32_t leaf = tape_leaf_of(tape_ident_text(names, ident), tape_ident_length(names, ident), false);
        if (leaf != TAPE_LEAF_COUNT)
        {
            cc->bindings[ident] = tape_leaf_value(leaf);
            *v = cc->bindings[ident];
        }
        else
        {
            tape_cc_bail(cc, "a name that isn't declared");
            *v = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
        }
    }
}

static uint32_t tape_cc_call_ask(TapeCC* cc, uint32_t sym);
static TapeValue tape_cc_global_binding(const TapeCC* cc, uint32_t sym);
static void tape_cc_call_record(TapeCC* cc, uint32_t sym, uint32_t format, uint32_t nonnull);
static uint32_t tape_cc_format_mark_of(const TapeCC* cc, uint32_t sym);

// The library's marks of a library builtin's function, `name` (`length` bytes), as tape_cc_call_ask gives a declared
// one's by its identifier: const or pure, noreturn, a printf's or a scanf's format, and an absolute value function's
// -Wabsolute-value.
static __attribute__((noinline, cold)) uint32_t tape_cc_library_builtin_marks(TapeCC* cc, uint32_t sym, const char* name, uint32_t length)
{
    static const char* const absolutes[] = { "abs", "labs", "llabs", "fabs", "fabsf", "fabsl" };
    const CTapeRequest* const request = cc->request;
    uint32_t calls = 0;
    // (`__builtin_X`'s marks (#4251): kept under -fno-builtin and -fno-builtin-X, as clang's explicit builtin is;
    // a query that doesn't know the explicit one falls back to the plain name's.)
    uint32_t marks = request != NULL && request->feature_query != NULL
                         ? request->feature_query(request->feature_context, C_TAPE_QUERY_LIBRARY_FUNCTION_MARKS_EXPLICIT, (const uint8_t*)name, length)
                         : 0u;
    marks = marks != 0 || request == NULL || request->feature_query == NULL
                ? marks
                : request->feature_query(request->feature_context, C_TAPE_QUERY_LIBRARY_FUNCTION_MARKS, (const uint8_t*)name, length);
    calls |= ((marks & BUSTER_C_TAPE_LIBRARY_PURE) != 0 ? BUSTER_TAPE_CALL_PURE : 0u) | ((marks & BUSTER_C_TAPE_LIBRARY_NORETURN) != 0 ? BUSTER_TAPE_CALL_NORETURN : 0u);
    if ((marks & BUSTER_C_TAPE_LIBRARY_FORMAT) != 0 && tape_cc_format_mark_of(cc, sym) == 0)
    {
        const uint32_t kind = (marks >> 4) & 15u;
        const uint32_t index = (marks >> 8) & 255u;
        const uint32_t first = kind == BUSTER_TAPE_FORMAT_PRINTF || kind == BUSTER_TAPE_FORMAT_SCANF ? index + 1u : 0xffu;
        tape_cc_call_record(cc, sym, kind | (index << 8) | (first << 16), 0u);
        calls |= BUSTER_TAPE_CALL_FORMAT;
    }
    for (uint32_t i = 0; i < sizeof(absolutes) / sizeof(absolutes[0]) && (marks & BUSTER_C_TAPE_LIBRARY_BUILTIN) != 0; i += 1)
    {
        calls |= strlen(absolutes[i]) == length && memcmp(absolutes[i], name, length) == 0 ? BUSTER_TAPE_CALL_ABS : 0u;
    }
    return calls;
}

// A library builtin's callee at its call (tape_cc_call): the function's symbol, called as the function is; the call's
// marks, and `*named` its function's name, by which tape_cc_call's checks of a library function's call read it. Its
// arguments are made: a memset's zero size is checked here, where a declared memset's is by its identifier.
static __attribute__((noinline, cold)) uint32_t tape_cc_builtin_library_callee(TapeCC* cc, TapeValue* callee, const char** named)
{
    BUSTER_TAPE_STREAM_REFUSE(cc, "a library builtin (c_tape_builtins.c)");
    const uint32_t sym = (uint32_t)callee->imm - TAPE_BUILTIN_LIBRARY;
    const TapeObjSym* const symbol = cc->compiled->syms + sym;
    // (An earlier declaration's symbol has its identifier, which spells the name; one made for the builtin has it in
    // the names.)
    const char* const name = symbol->name != 0 ? (const char*)cc->compiled->names + symbol->name : tape_ident_text(cc->tape->names, symbol->ident);
    const uint32_t length = symbol->name != 0 ? (uint32_t)strlen(name) : tape_ident_length(cc->tape->names, symbol->ident);
    *callee = tape_cc_global_binding(cc, sym);
    uint32_t calls = cc->compiled->sym_calls[sym];
    calls = (calls & BUSTER_TAPE_CALL_ASKED) != 0 ? calls : tape_cc_call_ask(cc, sym);
    // (A made symbol is this builtin's alone, so its explicit marks cache on it (#4251). A declared function's
    // symbol is shared with the plain name's calls: its explicit marks ride this call's answer only, never the
    // cache a plain call reads.)
    calls |= tape_cc_library_builtin_marks(cc, sym, name, length);
    if (symbol->name != 0)
    {
        cc->compiled->sym_calls[sym] = (uint8_t)calls;
    }
    const TapeValue* const args = callee + 1;
    const uint32_t argc = (uint32_t)(cc->vtop - callee);
    if (argc == 3u && args[2].kind == TAPE_VALUE_IMM && args[2].imm == 0 && length == 6u && memcmp(name, "memset", 6) == 0)
    {
        tape_cc_bail_warning(cc, "a memset call with a zero size");
    }
    *named = name;
    return calls;
}

// The marks clang's declaration of a builtin gives its call (tape_cc_call): nothing goes on past __builtin_unreachable
// or __builtin_trap, and the value of a const or pure one left unused is -Wunused-value's ("ignoring return value of
// function declared with const attribute"), as a pure library function's is. Of the first ones, the constants, the
// bit counts, the byte swaps, the rotates, __builtin_expect and __builtin_isnan are const or pure; of the late ones,
// the classification, fabs and the alignment builtins.
static inline uint32_t tape_builtin_calls(uint32_t builtin)
{
    const uint64_t pure = (UINT64_C(1) << TAPE_BUILTIN_EXPECT) | (UINT64_C(1) << TAPE_BUILTIN_INFF) | (UINT64_C(1) << TAPE_BUILTIN_INF) |
                          (UINT64_C(1) << TAPE_BUILTIN_NANF) | (UINT64_C(1) << TAPE_BUILTIN_NAN) | (UINT64_C(1) << TAPE_BUILTIN_CLZ) |
                          (UINT64_C(1) << TAPE_BUILTIN_CLZLL) | (UINT64_C(1) << TAPE_BUILTIN_CTZ) | (UINT64_C(1) << TAPE_BUILTIN_CTZLL) |
                          (UINT64_C(1) << TAPE_BUILTIN_BSWAP16) | (UINT64_C(1) << TAPE_BUILTIN_BSWAP32) | (UINT64_C(1) << TAPE_BUILTIN_BSWAP64) |
                          (UINT64_C(1) << TAPE_BUILTIN_POPCOUNT) | (UINT64_C(1) << TAPE_BUILTIN_POPCOUNTLL) | (UINT64_C(1) << TAPE_BUILTIN_ROTL32) |
                          (UINT64_C(1) << TAPE_BUILTIN_ROTL64) | (UINT64_C(1) << TAPE_BUILTIN_ROTR32) | (UINT64_C(1) << TAPE_BUILTIN_ROTR64) |
                          (UINT64_C(1) << TAPE_BUILTIN_INFL) | (UINT64_C(1) << TAPE_BUILTIN_NANL) | (UINT64_C(1) << TAPE_BUILTIN_ISNAN) |
                          (UINT64_C(1) << TAPE_BUILTIN_BIT_CAST);
    const uint64_t noreturn = (UINT64_C(1) << TAPE_BUILTIN_UNREACHABLE) | (UINT64_C(1) << TAPE_BUILTIN_TRAP);
    uint32_t calls = 0;
    if (builtin < TAPE_BUILTIN_VECTOR)
    {
        calls = (((pure >> builtin) & 1u) != 0 ? BUSTER_TAPE_CALL_PURE : 0u) | (((noreturn >> builtin) & 1u) != 0 ? BUSTER_TAPE_CALL_NORETURN : 0u);
    }
    else if (builtin >= TAPE_BUILTIN_ROW)
    {
        calls = (builtin & TAPE_BUILTIN_ROW_PURE) != 0 ? BUSTER_TAPE_CALL_PURE : 0u;
    }
    else if (builtin >= TAPE_BUILTIN_LEAF)
    {
        calls = (builtin & TAPE_BUILTIN_LEAF_PURE) != 0 ? BUSTER_TAPE_CALL_PURE : 0u;
    }
    else if (builtin >= TAPE_BUILTIN_LATE)
    {
        const uint32_t id = builtin - TAPE_BUILTIN_LATE;
        const bool fence = id == CBUILTIN_ATOMIC_THREAD_FENCE || id == CBUILTIN_ATOMIC_SIGNAL_FENCE || id == CBUILTIN_C11_ATOMIC_THREAD_FENCE ||
                           id == CBUILTIN_C11_ATOMIC_SIGNAL_FENCE;
        // (c_tape_atomic.c's builtins change memory.)
        const bool atomic = (id >= CBUILTIN_SYNC_FETCH_AND_ADD && id <= CBUILTIN_SYNC_SWAP) || id == CBUILTIN_ATOMIC_FETCH_NAND || id == CBUILTIN_ATOMIC_NAND_FETCH ||
                            id == CBUILTIN_ATOMIC_FETCH_UINC || id == CBUILTIN_ATOMIC_FETCH_UDEC || id == CBUILTIN_ATOMIC_TEST_AND_SET || id == CBUILTIN_ATOMIC_CLEAR ||
                            (id >= CBUILTIN_ATOMIC_FETCH_FMAXIMUM && id <= CBUILTIN_ATOMIC_FETCH_FMINIMUM_NUM) || id == CBUILTIN_FLT_ROUNDS;
        const bool overflow = id == CBUILTIN_ADD_OVERFLOW || id == CBUILTIN_SUB_OVERFLOW || id == CBUILTIN_MUL_OVERFLOW || id == CBUILTIN_UMULL_OVERFLOW ||
                              (id >= CBUILTIN_SADD_OVERFLOW && id <= CBUILTIN_UMULLL_OVERFLOW);
        // (The frame's addresses, the debug trap, the nontemporal store and clear_padding are neither const nor pure
        // to clang; the thread pointer and __builtin_unpredictable are const. An alloca's is neither either: its room is an
        // effect, and its discarded value no warning.)
        const bool machine = id == CBUILTIN_FRAME_ADDRESS || id == CBUILTIN_RETURN_ADDRESS || id == TAPE_BUILTIN_LATE_DEBUGTRAP || id == CBUILTIN_NONTEMPORAL_STORE || id == CBUILTIN_CLEAR_PADDING;
        const bool alloca = id == CBUILTIN_ALLOCA || id == CBUILTIN_ALLOCA_UNINITIALIZED || id == CBUILTIN_ALLOCA_WITH_ALIGN ||
                            id == CBUILTIN_ALLOCA_WITH_ALIGN_UNINITIALIZED;
        // (__builtin_dump_struct's calls are its printer's, c_tape_dump.c.)
        calls = fence || overflow || machine || atomic || alloca || id == CBUILTIN_DUMP_STRUCT ? 0u : BUSTER_TAPE_CALL_PURE;
    }
    return calls;
}

// ---------------------------------------------------------------------------------------------------------------------
// Classification.

// The class of a float or a double `x` (consumed) as a number in a new register: t, 0 a zero, 1 a subnormal, 2 a normal
// number, 3 an infinity, 4 a signaling NaN, 5 a quiet one, plus, with `with_sign`, 6 for a negative sign. Each step of t
// is one comparison of the magnitude's bits with the least of a class: cmp, then sbb -1 adds one where they aren't
// below it. A predicate of the class is then a table of 12 bits, bit k its value for class k.
static uint32_t tape_cc_float_class(TapeCC* cc, TapeValue* x, uint32_t cls, bool with_sign)
{
    static const uint64_t least[2][5] = {
        { 1u, 0x00800000u, 0x7f800000u, 0x7f800001u, 0x7fc00000u },
        { 1u, UINT64_C(0x0010000000000000), UINT64_C(0x7ff0000000000000), UINT64_C(0x7ff0000000000001), UINT64_C(0x7ff8000000000000) },
    };
    const uint32_t wide = cls == TAPE_CLASS_F64 ? 1u : 0u;
    const uint32_t w = wide != 0 ? BUSTER_TAPE_X_W : 0u;
    tape_cc_to_xmm(cc, x, cls);
    const uint32_t bits = tape_cc_gp_alloc(cc);
    // movq (movd) bits, xmm
    tape_x_rr(cc, 0x7e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | w, x->reg, bits);
    tape_cc_release(cc, x);
    x->kind = TAPE_VALUE_VOID;
    const uint32_t k = tape_cc_gp_alloc(cc);
    // btr bits, 63 (31): the magnitude, and the sign in the carry.
    tape_x_rr(cc, 0xba | BUSTER_TAPE_X_0F | w, 6u, bits);
    tape_x_imm8(cc, wide != 0 ? 63 : 31);
    if (with_sign)
    {
        // sbb k, k: -sign; and k, 6.
        tape_x_rr(cc, 0x1b, k, k);
        tape_x_alu_ri(cc, TAPE_ALU_AND, k, 6, false);
    }
    else
    {
        tape_x_rr(cc, 0x31, k, k);
    }
    for (uint32_t i = 0; i < 5u; i += 1)
    {
        if (wide != 0 && i != 0)
        {
            tape_x_mov_ri(cc, TAPE_R11, (int64_t)least[1][i], false);
            tape_x_rr(cc, 0x39 | BUSTER_TAPE_X_W, TAPE_R11, bits);
        }
        else
        {
            tape_x_alu_ri(cc, TAPE_ALU_CMP, bits, (int32_t)least[wide][i], wide != 0);
        }
        // sbb k, -1
        tape_x_alu_ri(cc, 3u, k, -1, false);
    }
    cc->gp_free |= 1u << bits;
    return k;
}

// Bit k of `table` as a condition: bt.
static TapeValue tape_cc_class_test(TapeCC* cc, uint32_t k, uint32_t table)
{
    tape_x_mov_ri(cc, TAPE_R11, table, false);
    tape_x_rr(cc, 0xa3 | BUSTER_TAPE_X_0F, k, TAPE_R11);
    cc->gp_free |= 1u << k;
    return (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_FLAGS, .reg = TAPE_CC_B };
}

// sete (or another setcc) of a byte register.
static void tape_x_setcc(TapeCC* cc, uint32_t condition, uint32_t reg)
{
    tape_x_rr(cc, (0x90u + condition) | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, 0, reg);
}

// The x87's long double by its fields (#4252, the bootstrap's c_builtin_float_lower_test.c): an index of six bits
// (tape_cc_x87_index), bit 0 its fraction below the integer bit nonzero, 1 its top fraction bit, 2 its integer bit, 3 its
// sign, 4 a zero exponent and 5 an all-ones one, selects each classification's answer from tables of 64 (one per bit of
// the answer: tape_cc_class_select). The answers are clang's, by the encoding's category (c_builtin_float_classes.c,
// the full pipeline's too): the compares that take an unsupported encoding as unordered, the integer tests, and under
// FENV_ACCESS or strict exceptions (strictfp code) the integer tests alone.

// The shared tables' index (cbuiltin_float_class_table's) of the tape path's index `t`.
static uint32_t tape_x87_shared_index(uint32_t t)
{
    const uint32_t z = (t >> 4) & 1u;
    const uint32_t x = (t >> 5) & 1u;
    const uint32_t i = (t >> 2) & 1u;
    const uint32_t f = (t & 1u) ^ 1u;
    const uint32_t q = (t >> 1) & 1u;
    const uint32_t s = (t >> 3) & 1u;
    return z | (x << 1) | (i << 2) | (f << 3) | (q << 4) | (s << 5);
}

// The tape path's index of a long double constant.
static uint32_t tape_x87_index_of(const TapeF80* wide)
{
    const uint32_t e = wide->exponent & 0x7fffu;
    const uint64_t m = wide->significand;
    const uint32_t fraction = (m << 1) != 0 ? 1u : 0u;
    const uint32_t quiet = (uint32_t)((m >> 62) & 1u);
    const uint32_t integer = (uint32_t)(m >> 63);
    const uint32_t sign = (uint32_t)(wide->exponent >> 15);
    const uint32_t zero = e == 0 ? 1u : 0u;
    const uint32_t ones = e == 0x7fffu ? 1u : 0u;
    return fraction | (quiet << 1) | (integer << 2) | (sign << 3) | (zero << 4) | (ones << 5);
}

// The FPClassTest mask a classification tests (the checker's), isfpclass's its own.
static uint32_t tape_float_class_mask(uint32_t id, uint32_t mask)
{
    uint32_t result = mask;
    switch (id)
    {
        case CBUILTIN_ISNAN:
            result = 0x003u;
            break;
        case CBUILTIN_ISINF:
            result = 0x204u;
            break;
        case CBUILTIN_ISFINITE:
            result = 0x1f8u;
            break;
        case CBUILTIN_ISNORMAL:
            result = 0x108u;
            break;
        case CBUILTIN_ISSUBNORMAL:
            result = 0x090u;
            break;
        case CBUILTIN_ISZERO:
            result = 0x060u;
            break;
        case CBUILTIN_ISSIGNALING:
            result = 0x001u;
            break;
        default:
            break;
    }
    return result;
}

// The answers of a long double's classification `id`, by the tape path's index: isfpclass's of `mask`, fpclassify's
// one of its five `selectors` (NaN, infinite, normal, subnormal, zero: a pseudo-denormal is normal, as the x87's
// compares find it; an unsupported encoding NaN), isinf_sign's 1 or -1, signbit's sign. An index no encoding has
// answers as the first one.
static void tape_x87_answers(uint32_t id, uint32_t mask, const int32_t* selectors, bool strict, int32_t* answers)
{
    static const uint8_t classified[CBUILTIN_FLOAT_X87_CATEGORIES] = { 4, 3, 2, 2, 0, 1, 0, 0, 0, 0 };
    const uint64_t table = cbuiltin_float_class_table(tape_float_class_mask(id, mask), true, strict);
    for (uint32_t t = 0; t < 64u; t += 1)
    {
        const uint32_t index = tape_x87_shared_index(t);
        const bool z = (index & 1u) != 0;
        const bool x = (index & 2u) != 0;
        const bool i = (index & 4u) != 0;
        const bool f = (index & 8u) != 0;
        const bool q = (index & 16u) != 0;
        const bool s = (index & 32u) != 0;
        const CBuiltinFloatX87Category category = cbuiltin_float_x87_category(z, x, i, f, q);
        int32_t answer = (int32_t)((table >> index) & 1u);
        if (id == CBUILTIN_SIGNBIT || id == CBUILTIN_SIGNBITL)
        {
            answer = s ? 1 : 0;
        }
        else if (id == CBUILTIN_ISINF_SIGN)
        {
            answer = category == CBUILTIN_FLOAT_X87_INFINITY ? (s ? -1 : 1) : 0;
        }
        else if (id == CBUILTIN_FPCLASSIFY)
        {
            answer = selectors[classified[category]];
        }
        const bool possible = !(z && x) && !(f && q);
        answers[t] = possible || t == 0 ? answer : answers[0];
    }
}

// The answers of a float's or a double's classification `id` (as tape_x87_answers'), by tape_cc_float_class's class k.
static void tape_ieee_answers(uint32_t id, uint32_t mask, const int32_t* selectors, int32_t* answers)
{
    static const uint16_t positive[6] = { 0x40, 0x80, 0x100, 0x200, 0x1, 0x2 };
    static const uint16_t negative[6] = { 0x20, 0x10, 0x8, 0x4, 0x1, 0x2 };
    static const uint8_t classified[6] = { 4, 3, 2, 1, 0, 0 };
    const uint32_t tested = tape_float_class_mask(id, mask);
    for (uint32_t k = 0; k < 12u; k += 1)
    {
        const uint32_t t = k % 6u;
        const uint32_t bit = k >= 6u ? negative[t] : positive[t];
        answers[k] = id == CBUILTIN_FPCLASSIFY ? selectors[classified[t]] : ((bit & tested) != 0 ? 1 : 0);
    }
}

// The answer at the index in register `index` (consumed) of `count` answers: a condition (bt's carry) where they are 0
// and 1, else a new register's value, one bt and adc per bit of the answers above the least, which add adds.
static TapeValue tape_cc_class_select(TapeCC* cc, uint32_t index, const int32_t* answers, uint32_t count)
{
    int32_t low = answers[0];
    int32_t high = answers[0];
    for (uint32_t k = 1; k < count; k += 1)
    {
        low = answers[k] < low ? answers[k] : low;
        high = answers[k] > high ? answers[k] : high;
    }
    const uint32_t span = (uint32_t)((int64_t)high - (int64_t)low);
    const uint32_t bits = span == 0 ? 0u : 32u - (uint32_t)__builtin_clz(span);
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = low };
    const bool condition = bits == 1u && low == 0;
    uint32_t value = 0;
    if (bits != 0 && !condition)
    {
        value = tape_cc_gp_alloc(cc);
        tape_x_rr(cc, 0x31, value, value);
    }
    for (uint32_t b = bits; b > 0; b -= 1)
    {
        uint64_t table = 0;
        for (uint32_t k = 0; k < count; k += 1)
        {
            table |= (uint64_t)((((uint32_t)((int64_t)answers[k] - (int64_t)low)) >> (b - 1u)) & 1u) << k;
        }
        tape_x_mov_ri(cc, TAPE_R11, (int64_t)table, false);
        // bt r11, index
        tape_x_rr(cc, 0xa3 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, index, TAPE_R11);
        if (!condition)
        {
            // adc value, value
            tape_x_rr(cc, 0x11, value, value);
        }
    }
    if (condition)
    {
        result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_FLAGS, .reg = TAPE_CC_B };
    }
    else if (bits != 0)
    {
        if (low != 0)
        {
            tape_x_alu_ri(cc, TAPE_ALU_ADD, value, low, false);
        }
        result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_REG, .reg = (uint8_t)value };
    }
    cc->gp_free |= 1u << index;
    return result;
}

// The tape path's index of a long double `x` (an object or a value; consumed) in a new register, from its significand
// (shr 62 for the integer and top fraction bits; add, neg and adc for the rest of the fraction) and its sign and
// exponent (movzx; e - 1 and e + 1 shifted for the exponent's extremes).
static uint32_t tape_cc_x87_index(TapeCC* cc, TapeValue* x)
{
    const bool memory = ((BUSTER_TAPE_KINDS_MEMORY >> x->kind) & 1u) != 0 && !(x->kind == TAPE_VALUE_LOCAL && BUSTER_TAPE_X_HOME(x) != 0);
    if (!memory)
    {
        tape_cc_f80_push(cc, x, TAPE_CLASS_F80);
        tape_cc_f80_pop_temp(cc, x);
    }
    const uint32_t bits = tape_cc_gp_alloc(cc);
    tape_cc_ready(cc, x);
    const uint32_t w = BUSTER_TAPE_X_W;
    // mov bits, [x]; mov r11, bits; shr r11, 62
    tape_x_rm(cc, 0x8b | w, bits, x, 0);
    tape_x_rr(cc, 0x89 | w, bits, TAPE_R11);
    tape_x_rr(cc, 0xc1 | w, 5, TAPE_R11);
    tape_x_imm8(cc, 62);
    // add bits, bits; neg bits; adc r11d, r11d
    tape_x_rr(cc, 0x01 | w, bits, bits);
    tape_x_rr(cc, 0xf7 | w, 3, bits);
    tape_x_rr(cc, 0x11, TAPE_R11, TAPE_R11);
    // movzx index, word [x + 8]
    const uint32_t index = tape_cc_reuse_or_alloc(cc, x);
    TapeValue top = *x;
    top.disp += 8;
    tape_x_rm(cc, 0xb7 | BUSTER_TAPE_X_0F, index, &top, 0);
    if (x->kind == TAPE_VALUE_IND)
    {
        tape_cc_free_index(cc, x, index);
    }
    else
    {
        tape_cc_release(cc, x);
    }
    x->kind = TAPE_VALUE_VOID;
    // mov bits, index; shr bits, 15; shl bits, 3; or r11d, bits: the sign.
    tape_x_rr(cc, 0x89, index, bits);
    tape_x_rr(cc, 0xc1, 5, bits);
    tape_x_imm8(cc, 15);
    tape_x_rr(cc, 0xc1, 4, bits);
    tape_x_imm8(cc, 3);
    tape_x_rr(cc, 0x09, bits, TAPE_R11);
    // and index, 0x7fff; mov bits, index; sub bits, 1; shr bits, 31; shl bits, 4; or r11d, bits: a zero exponent.
    tape_x_alu_ri(cc, TAPE_ALU_AND, index, 0x7fff, false);
    tape_x_rr(cc, 0x89, index, bits);
    tape_x_alu_ri(cc, TAPE_ALU_SUB, bits, 1, false);
    tape_x_rr(cc, 0xc1, 5, bits);
    tape_x_imm8(cc, 31);
    tape_x_rr(cc, 0xc1, 4, bits);
    tape_x_imm8(cc, 4);
    tape_x_rr(cc, 0x09, bits, TAPE_R11);
    // add index, 1; shr index, 15; shl index, 5; or index, r11d: an all-ones one, and the rest.
    tape_x_alu_ri(cc, TAPE_ALU_ADD, index, 1, false);
    tape_x_rr(cc, 0xc1, 5, index);
    tape_x_imm8(cc, 15);
    tape_x_rr(cc, 0xc1, 4, index);
    tape_x_imm8(cc, 5);
    tape_x_rr(cc, 0x09, TAPE_R11, index);
    cc->gp_free |= 1u << bits;
    return index;
}

// A long double's classification `id` (tape_x87_answers'): a constant's folded, a value's selected by its index.
static TapeValue tape_cc_x87_classify(TapeCC* cc, uint32_t id, TapeValue* x, uint32_t mask, const int32_t* selectors)
{
    const bool strict = (cc->bindings[BUSTER_TAPE_FP_SLOT].imm & (BUSTER_TAPE_FP_ENV | BUSTER_TAPE_FP_STRICT)) != 0;
    int32_t answers[64];
    tape_x87_answers(id, mask, selectors, strict, answers);
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    if (x->kind == TAPE_VALUE_IMM)
    {
        const TapeF80* const wide = cc->f80_values + ((uint64_t)x->imm < cc->f80_count ? (uint64_t)x->imm : 0u);
        result.imm = answers[tape_x87_index_of(wide)];
        x->kind = TAPE_VALUE_VOID;
    }
    else
    {
        result = tape_cc_class_select(cc, tape_cc_x87_index(cc, x), answers, 64);
    }
    return result;
}

// canonicalize, canonicalizef and canonicalizel: x * 1.0, as clang's mulsd, mulss and fmulp give it (a signaling NaN
// quieted), never folded.
static TapeValue tape_cc_canonicalize(TapeCC* cc, TapeValue* x, uint32_t cls)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    if (cls == TAPE_CLASS_F80)
    {
        tape_cc_f80_push(cc, x, cls);
        // fld1; fmulp
        tape_x_x87(cc, 0xd9, 0xe8);
        tape_x_x87(cc, 0xde, 0xc9);
        tape_cc_f80_pop_temp(cc, &result);
    }
    else
    {
        const bool wide = cls == TAPE_CLASS_F64;
        tape_cc_to_xmm(cc, x, cls);
        const uint32_t one = tape_cc_xmm_alloc(cc);
        // mov r11, 1.0's bits; movq one, r11; mulsd (mulss) x, one
        tape_x_mov_ri(cc, TAPE_R11, wide ? INT64_C(0x3ff0000000000000) : INT64_C(0x3f800000), false);
        tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | (wide ? BUSTER_TAPE_X_W : 0u), one, TAPE_R11);
        tape_x_rr(cc, 0x59 | BUSTER_TAPE_X_0F | (wide ? BUSTER_TAPE_X_F2 : BUSTER_TAPE_X_F3), x->reg, one);
        cc->xmm_free |= 1u << one;
        result = *x;
        result.type = wide ? BUSTER_TAPE_T_DOUBLE : BUSTER_TAPE_T_FLOAT;
        result.flags = 0;
    }
    x->kind = TAPE_VALUE_VOID;
    return result;
}

// The classifications, fabs and canonicalize. fpclassify's five selectors come before its value, and must be integer
// constant expressions (clang evaluates only the selected one; a constant's evaluation is nothing); isfpclass's mask
// after it, an integer constant expression of 0 to 1023 (clang's error otherwise).
static TapeValue tape_cc_builtin_classify(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc, uint32_t ice)
{
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    const uint32_t first = id == CBUILTIN_FPCLASSIFY ? 5u : 0u;
    const uint32_t count = id == CBUILTIN_FPCLASSIFY ? 6u : (id == CBUILTIN_ISFPCLASS ? 2u : 1u);
    TapeValue* const x = args + first;
    const uint32_t cls = argc == count ? tape_cc_decay(cc, x) : TAPE_CLASS_VOID;
    // fabs and fabsf, signbitf and signbitl, and the canonicalizations take their prototype's type: any other is a
    // conversion clang may warn of (-Wabsolute-value, -Wliteral-conversion), which the path doesn't tell apart. The
    // others take a float, a double or a long double as it is.
    uint32_t wanted = TAPE_CLASS_VOID;
    switch (id)
    {
        case CBUILTIN_FABS:
        case CBUILTIN_CANONICALIZE:
            wanted = TAPE_CLASS_F64;
            break;
        case CBUILTIN_FABSF:
        case CBUILTIN_SIGNBITF:
        case CBUILTIN_CANONICALIZEF:
            wanted = TAPE_CLASS_F32;
            break;
        case CBUILTIN_SIGNBITL:
        case CBUILTIN_CANONICALIZEL:
            wanted = TAPE_CLASS_F80;
            break;
        default:
            break;
    }
    int32_t selectors[5] = { 0 };
    bool constants = true;
    for (uint32_t k = 0; k < first && argc == count; k += 1)
    {
        const uint32_t selector = tape_cc_decay(cc, args + k);
        constants = constants && args[k].kind == TAPE_VALUE_IMM && tape_class_in(selector, BUSTER_TAPE_CLASSES_INTEGER) && ((ice >> k) & 1u) != 0 &&
                    (tape_class_in(selector, BUSTER_TAPE_CLASSES_SIGNED) ? args[k].imm == (int64_t)(int32_t)args[k].imm : (uint64_t)args[k].imm <= INT32_MAX);
        selectors[k] = (int32_t)args[k].imm;
    }
    uint32_t mask = 0;
    if (id == CBUILTIN_ISFPCLASS && argc == count)
    {
        // Clang reads the mask sign-extended from its own type's width (a _Bool's 1 and an unsigned char's 200 are out
        // of its range, its error, tests/checker/classify/0008.c and 0009.c).
        const uint32_t tested = tape_cc_decay(cc, args + 1);
        const uint32_t width = tested == TAPE_CLASS_BOOL ? 1u : tape_class_sizes[tested] * 8u;
        const int64_t read = width >= 64u ? args[1].imm : (int64_t)((uint64_t)args[1].imm << (64u - width)) >> (64u - width);
        constants = args[1].kind == TAPE_VALUE_IMM && tape_class_in(tested, BUSTER_TAPE_CLASSES_INTEGER) && ((ice >> 1) & 1u) != 0 && read >= 0 && read <= 0x3ff;
        mask = (uint32_t)read;
    }
    const bool floating = cls == TAPE_CLASS_F32 || cls == TAPE_CLASS_F64 || cls == TAPE_CLASS_F80;
    const bool x87 = cls == TAPE_CLASS_F80 && id != CBUILTIN_FABS && id != CBUILTIN_FABSF;
    if (argc != count || (wanted != TAPE_CLASS_VOID && cls != wanted) || !floating || (cls == TAPE_CLASS_F80 && !x87))
    {
        tape_cc_bail(cc, "a classification or absolute value builtin of something but a float, a double or a long double of its own type");
    }
    else if (!constants)
    {
        tape_cc_bail(cc, "fpclassify's selectors or isfpclass's mask not integer constant expressions (clang evaluates the selected one alone)");
    }
    else if (id == CBUILTIN_CANONICALIZE || id == CBUILTIN_CANONICALIZEF || id == CBUILTIN_CANONICALIZEL)
    {
        result = tape_cc_canonicalize(cc, x, cls);
    }
    else if (x87)
    {
        result = tape_cc_x87_classify(cc, id, x, mask, selectors);
    }
    else if (id == CBUILTIN_FABS || id == CBUILTIN_FABSF)
    {
        // The value with its sign bit cleared, through a general register.
        const uint32_t w = cls == TAPE_CLASS_F64 ? BUSTER_TAPE_X_W : 0u;
        tape_cc_to_xmm(cc, args, cls);
        const uint32_t bits = tape_cc_gp_alloc(cc);
        tape_x_rr(cc, 0x7e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | w, args->reg, bits);
        tape_x_rr(cc, 0xba | BUSTER_TAPE_X_0F | w, 6u, bits);
        tape_x_imm8(cc, cls == TAPE_CLASS_F64 ? 63 : 31);
        tape_x_rr(cc, 0x6e | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_66 | w, args->reg, bits);
        cc->gp_free |= 1u << bits;
        result = args[0];
        result.type = cls == TAPE_CLASS_F64 ? BUSTER_TAPE_T_DOUBLE : BUSTER_TAPE_T_FLOAT;
        result.flags = 0;
        args[0].kind = TAPE_VALUE_VOID;
    }
    else if (id == CBUILTIN_FPCLASSIFY || id == CBUILTIN_ISFPCLASS || id == CBUILTIN_ISSIGNALING)
    {
        int32_t answers[12];
        tape_ieee_answers(id, mask, selectors, answers);
        const bool signed_classes = id != CBUILTIN_FPCLASSIFY;
        const uint32_t k = tape_cc_float_class(cc, x, cls, signed_classes);
        result = tape_cc_class_select(cc, k, answers, signed_classes ? 12u : 6u);
    }
    else if (id == CBUILTIN_ISINF_SIGN)
    {
        // 1 for +inf (class 3), -1 for -inf (class 9), 0 otherwise.
        const uint32_t k = tape_cc_float_class(cc, args, cls, true);
        const uint32_t value = tape_cc_gp_alloc(cc);
        tape_x_rr(cc, 0x31, value, value);
        tape_x_rr(cc, 0x31, TAPE_R11, TAPE_R11);
        tape_x_alu_ri(cc, TAPE_ALU_CMP, k, 3, false);
        tape_x_setcc(cc, TAPE_CC_E, value);
        tape_x_alu_ri(cc, TAPE_ALU_CMP, k, 9, false);
        tape_x_setcc(cc, TAPE_CC_E, TAPE_R11);
        tape_x_rr(cc, 0x2b, value, TAPE_R11);
        cc->gp_free |= 1u << k;
        result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_REG, .reg = (uint8_t)value };
    }
    else
    {
        // Each predicate's classes, bit t for a positive value and bit t + 6 for a negative one.
        uint32_t table = 0;
        switch (id)
        {
            case CBUILTIN_ISINF:
                table = 0x208u;
                break;
            case CBUILTIN_ISFINITE:
                table = 0x1c7u;
                break;
            case CBUILTIN_ISNORMAL:
                table = 0x104u;
                break;
            case CBUILTIN_ISSUBNORMAL:
                table = 0x082u;
                break;
            case CBUILTIN_ISZERO:
                table = 0x041u;
                break;
            default:
                // signbit and signbitf: every negative class, a NaN's too.
                table = 0xfc0u;
                break;
        }
        const uint32_t k = tape_cc_float_class(cc, args, cls, true);
        result = tape_cc_class_test(cc, k, table);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Fences.

// A memory order's int value (#4295): an integer constant in int's range, which the builtin's int parameter takes as it
// is. The constant's bits are its own type's, so a floating one (5.0) must not be read as its integer value: clang
// converts it, and the path leaves such an order for the full pipeline, as a fence's.
static bool tape_cc_order_int(TapeCC* cc, TapeValue* order, int32_t* value)
{
    const uint32_t cls = tape_cc_decay(cc, order);
    bool ok = order->kind == TAPE_VALUE_IMM && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER);
    if (ok)
    {
        ok = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) ? order->imm == (int64_t)(int32_t)order->imm : (uint64_t)order->imm <= INT32_MAX;
    }
    *value = ok ? (int32_t)order->imm : 0;
    return ok;
}

// An order is an int: a constant one clang converts without a word fits one. Only a thread fence of sequential
// consistency (5) is an instruction on x86, mfence, as clang's; one of an order known only when it runs is its fence
// for each order clang's switch picks, of which mfence is the strongest, taken whatever the order.
static TapeValue tape_cc_builtin_fence(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    const uint32_t cls = argc == 1u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
    const bool constant = argc == 1u && args[0].kind == TAPE_VALUE_IMM;
    const bool thread = id == CBUILTIN_ATOMIC_THREAD_FENCE || id == CBUILTIN_C11_ATOMIC_THREAD_FENCE;
    if (argc != 1u || !tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) ||
        (constant && (tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) ? args[0].imm != (int64_t)(int32_t)args[0].imm : (uint64_t)args[0].imm > INT32_MAX)))
    {
        tape_cc_bail(cc, "a fence whose order isn't an int");
    }
    else if (thread && (!constant || args[0].imm == 5))
    {
        tape_x_byte(cc, 0x0f);
        tape_x_byte(cc, 0xae);
        tape_x_byte(cc, 0xf0);
    }
    return (TapeValue){ .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
}

// ---------------------------------------------------------------------------------------------------------------------
// Alignment.

// Whether clang can't fold the alignment `a`, which the path didn't: an object's value read as it is, of a type that
// isn't const or is volatile too. clang folds a const object's constant initializer, which the path doesn't keep; any
// other value it didn't fold may be one clang does (EvaluateAsInt, side effects allowed).
static bool tape_cc_unfolded_read(const TapeValue* a)
{
    const uint32_t qualifiers = tape_cc_own_qualifiers(a->type);
    const bool object = a->kind == TAPE_VALUE_LOCAL || a->kind == TAPE_VALUE_GLOBAL || a->kind == TAPE_VALUE_IND || a->kind == TAPE_VALUE_IND_SLOT;
    return object && ((qualifiers & BUSTER_TAPE_QUALIFIER_CONST) == 0 || (qualifiers & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0);
}

// clang's BuiltinAlignment: the value an integer or a pointer (an array's), but no function's pointer; the alignment an
// integer; neither a bool nor an enum's. Where clang folds the alignment: at least 1, at most 2 to the value's width
// less one, a power of two, and not 1 (-Wtautological-compare: "aligning a value to 1 byte is a no-op"). Then, in the
// value's own width (its type's; a pointer's 64 bits), mask = alignment - 1, the alignment truncated or zero-extended
// to it (clang's ZExtOrTrunc): align_up is (x + mask) & ~mask, align_down x & ~mask, is_aligned (x & mask) == 0, a bool.
static TapeValue tape_cc_builtin_align(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    const uint32_t integers = BUSTER_TAPE_CLASSES_INTEGER & ~BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL);
    const uint32_t cls = argc == 2u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
    const uint32_t align_class = argc == 2u ? tape_cc_decay(cc, args + 1) : TAPE_CLASS_VOID;
    const bool pointer = cls == TAPE_CLASS_PTR;
    const bool value_ok = tape_class_in(cls, integers) || (pointer && tape_cc_class(cc, tape_cc_pointee(cc, args[0].type)) != TAPE_CLASS_FUNCTION);
    const uint32_t width = pointer ? 64u : tape_class_sizes[cls] * 8u;
    // An enum's value (an object's, a cast's, a bit-field's; not an enumerator, an int) is neither to clang here.
    const bool enums = argc == 2u && (tape_cc_enum_object(cc, args[0].type) || tape_cc_enum_object(cc, args[1].type));
    if (argc != 2u || !value_ok || !tape_class_in(align_class, integers) || enums)
    {
        tape_cc_bail(cc, "an alignment builtin of something but an integer or an object's pointer, or by something but an integer");
    }
    else if (args[1].kind == TAPE_VALUE_IMM)
    {
        const bool negative = tape_class_in(align_class, BUSTER_TAPE_CLASSES_SIGNED) && args[1].imm < 0;
        const uint64_t alignment = (uint64_t)args[1].imm;
        if (negative || alignment == 0)
        {
            tape_cc_bail(cc, "an alignment below 1 (clang's error)");
        }
        else if (alignment > (UINT64_C(1) << (width - 1u)))
        {
            tape_cc_bail(cc, "an alignment past the value's width (clang's error)");
        }
        else if ((alignment & (alignment - 1u)) != 0)
        {
            tape_cc_bail(cc, "an alignment that isn't a power of two (clang's error)");
        }
        else if (alignment == 1u)
        {
            tape_cc_bail_warning(cc, "an alignment of 1, which aligns nothing (clang's warning)");
        }
    }
    else if (!tape_cc_unfolded_read(args + 1))
    {
        tape_cc_bail(cc, "an alignment the path doesn't fold and clang may");
    }
    if (cc->bail == NULL)
    {
        // The result's type is the value's (an array's pointer), before it is widened.
        const uint32_t value_type = args[0].type;
        const bool is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
        tape_cc_arith_reg(cc, args, cls, pointer ? TAPE_CLASS_PTR : (is_signed ? TAPE_CLASS_I64 : TAPE_CLASS_U64));
        // The alignment zero-extended (an unsigned class of its own width first, then 64 bits).
        static const uint8_t unsigned_of[TAPE_CLASS_COUNT] = {
            [TAPE_CLASS_I8] = TAPE_CLASS_U8, [TAPE_CLASS_U8] = TAPE_CLASS_U8, [TAPE_CLASS_I16] = TAPE_CLASS_U16, [TAPE_CLASS_U16] = TAPE_CLASS_U16,
            [TAPE_CLASS_I32] = TAPE_CLASS_U32, [TAPE_CLASS_U32] = TAPE_CLASS_U32, [TAPE_CLASS_I64] = TAPE_CLASS_U64, [TAPE_CLASS_U64] = TAPE_CLASS_U64,
        };
        const uint32_t same = unsigned_of[align_class];
        if (same != align_class)
        {
            tape_cc_convert(cc, args + 1, align_class, tape_class_types[same]);
        }
        tape_cc_arith_reg(cc, args + 1, same, TAPE_CLASS_U64);
        const uint32_t x = args[0].reg;
        const uint32_t mask = args[1].reg;
        // mask = alignment - 1
        tape_x_alu_ri(cc, TAPE_ALU_SUB, mask, 1, true);
        if (id == CBUILTIN_IS_ALIGNED)
        {
            const uint32_t truth = tape_cc_gp_alloc(cc);
            tape_x_rr(cc, 0x31, truth, truth);
            if (width < 64u)
            {
                // Only the value's own bits count: the mask's above them are the alignment's before its truncation.
                tape_x_mov_ri(cc, TAPE_R11, (int64_t)((UINT64_C(1) << width) - 1u), false);
                tape_x_rr(cc, 0x23 | BUSTER_TAPE_X_W, mask, TAPE_R11);
            }
            // test x, mask; sete.
            tape_x_rr(cc, 0x85 | BUSTER_TAPE_X_W, mask, x);
            tape_x_setcc(cc, TAPE_CC_E, truth);
            cc->gp_free |= (1u << x) | (1u << mask);
            result = (TapeValue){ .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_REG, .reg = (uint8_t)truth };
        }
        else
        {
            if (id == CBUILTIN_ALIGN_UP)
            {
                tape_x_rr(cc, 0x03 | BUSTER_TAPE_X_W, x, mask);
            }
            // not mask; and x, mask
            tape_x_rr(cc, 0xf7 | BUSTER_TAPE_X_W, 2u, mask);
            tape_x_rr(cc, 0x23 | BUSTER_TAPE_X_W, x, mask);
            cc->gp_free |= 1u << mask;
            // The value's type again from its low bits.
            static const uint32_t extend[TAPE_CLASS_COUNT] = {
                [TAPE_CLASS_I8] = 0xbe | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W | BUSTER_TAPE_X_BYTE_RM,
                [TAPE_CLASS_U8] = 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM,
                [TAPE_CLASS_I16] = 0xbf | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W,
                [TAPE_CLASS_U16] = 0xb7 | BUSTER_TAPE_X_0F,
                [TAPE_CLASS_I32] = 0x63 | BUSTER_TAPE_X_W,
                [TAPE_CLASS_U32] = 0x8b,
            };
            if (extend[cls] != 0)
            {
                tape_x_rr(cc, extend[cls], x, x);
            }
            result = (TapeValue){ .type = value_type, .kind = TAPE_VALUE_REG, .reg = (uint8_t)x };
        }
        args[0].kind = TAPE_VALUE_VOID;
        args[1].kind = TAPE_VALUE_VOID;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Overflow.

// The typed builtins' type, or 0 for a generic one.
static uint32_t tape_builtin_overflow_type(uint32_t id)
{
    static const uint32_t types[CBUILTIN_UMULLL_OVERFLOW - CBUILTIN_SADD_OVERFLOW + 1u] = {
        BUSTER_TAPE_T_INT,  BUSTER_TAPE_T_LONG,  BUSTER_TAPE_T_LLONG,  // sadd
        BUSTER_TAPE_T_INT,  BUSTER_TAPE_T_LONG,  BUSTER_TAPE_T_LLONG,  // ssub
        BUSTER_TAPE_T_INT,  BUSTER_TAPE_T_LONG,  BUSTER_TAPE_T_LLONG,  // smul
        BUSTER_TAPE_T_UINT, BUSTER_TAPE_T_ULONG, BUSTER_TAPE_T_ULLONG, // uadd
        BUSTER_TAPE_T_UINT, BUSTER_TAPE_T_ULONG, BUSTER_TAPE_T_ULLONG, // usub
        BUSTER_TAPE_T_UINT, BUSTER_TAPE_T_ULLONG,                      // umul, umulll (umull is apart)
    };
    _Static_assert(CBUILTIN_UMULLL_OVERFLOW - CBUILTIN_SADD_OVERFLOW == 16, "the typed overflow builtins are 17 identities");
    uint32_t type = 0;
    if (id == CBUILTIN_UMULL_OVERFLOW)
    {
        type = BUSTER_TAPE_T_ULONG;
    }
    else if (id >= CBUILTIN_SADD_OVERFLOW && id <= CBUILTIN_UMULLL_OVERFLOW)
    {
        type = types[id - CBUILTIN_SADD_OVERFLOW];
    }
    return type;
}

// 0 add, 1 subtract, 2 multiply.
static uint32_t tape_builtin_overflow_operation(uint32_t id)
{
    uint32_t operation = 2u;
    if (id == CBUILTIN_ADD_OVERFLOW || (id >= CBUILTIN_SADD_OVERFLOW && id <= CBUILTIN_SADDLL_OVERFLOW) ||
        (id >= CBUILTIN_UADD_OVERFLOW && id <= CBUILTIN_UADDLL_OVERFLOW))
    {
        operation = 0;
    }
    else if (id == CBUILTIN_SUB_OVERFLOW || (id >= CBUILTIN_SSUB_OVERFLOW && id <= CBUILTIN_SSUBLL_OVERFLOW) ||
             (id >= CBUILTIN_USUB_OVERFLOW && id <= CBUILTIN_USUBLL_OVERFLOW))
    {
        operation = 1u;
    }
    return operation;
}

// rax = a, rcx = b, each 64 bits as its class extends it, rsi = where the result goes. The operation's exact result,
// whether it fits the result's class `cr` into r10 (0 or 1), and its low bits stored. Add and subtract: rdx:rax and
// rdi:rcx as 128-bit values, rdx:rax = a +- b, which fits where its truncation extended back is it. Multiply: the
// magnitudes' unsigned product rdx:rax and its sign as a mask in rdi; it fits where rdx is 0 and rax is at most the
// class's largest magnitude of that sign (an unsigned class's negative one is 0 alone).
static void tape_cc_overflow_code(TapeCC* cc, uint32_t operation, uint32_t ca, uint32_t cb, uint32_t cr)
{
    const bool sa = tape_class_in(ca, BUSTER_TAPE_CLASSES_SIGNED);
    const bool sb = tape_class_in(cb, BUSTER_TAPE_CLASSES_SIGNED);
    const bool sr = tape_class_in(cr, BUSTER_TAPE_CLASSES_SIGNED);
    const uint32_t width = tape_class_sizes[cr] * 8u;
    const uint32_t W = BUSTER_TAPE_X_W;
    if (operation != 2u)
    {
        if (sa)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_RDX, TAPE_RAX);
            tape_x_rr(cc, 0xc1 | W, 7u, TAPE_RDX);
            tape_x_imm8(cc, 63);
        }
        else
        {
            tape_x_rr(cc, 0x31, TAPE_RDX, TAPE_RDX);
        }
        if (sb)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_RDI, TAPE_RCX);
            tape_x_rr(cc, 0xc1 | W, 7u, TAPE_RDI);
            tape_x_imm8(cc, 63);
        }
        else
        {
            tape_x_rr(cc, 0x31, TAPE_RDI, TAPE_RDI);
        }
        // add rax, rcx; adc rdx, rdi (sub; sbb)
        tape_x_rr(cc, (operation == 0 ? 0x01u : 0x29u) | W, TAPE_RCX, TAPE_RAX);
        tape_x_rr(cc, (operation == 0 ? 0x11u : 0x19u) | W, TAPE_RDI, TAPE_RDX);
        // r8 = the low bits extended as the result's class; r9 = the high half that extension has.
        static const uint32_t extend[TAPE_CLASS_COUNT] = {
            [TAPE_CLASS_I8] = 0xbe | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W | BUSTER_TAPE_X_BYTE_RM,
            [TAPE_CLASS_U8] = 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM,
            [TAPE_CLASS_I16] = 0xbf | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W,
            [TAPE_CLASS_U16] = 0xb7 | BUSTER_TAPE_X_0F,
            [TAPE_CLASS_I32] = 0x63 | BUSTER_TAPE_X_W,
            [TAPE_CLASS_U32] = 0x8b,
            [TAPE_CLASS_I64] = 0x8b | BUSTER_TAPE_X_W,
            [TAPE_CLASS_U64] = 0x8b | BUSTER_TAPE_X_W,
        };
        tape_x_rr(cc, extend[cr], TAPE_R8, TAPE_RAX);
        if (sr)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_R9, TAPE_R8);
            tape_x_rr(cc, 0xc1 | W, 7u, TAPE_R9);
            tape_x_imm8(cc, 63);
        }
        else
        {
            tape_x_rr(cc, 0x31, TAPE_R9, TAPE_R9);
        }
        // r10 = (r8 != rax) | (r9 != rdx)
        tape_x_rr(cc, 0x31 | W, TAPE_RAX, TAPE_R8);
        tape_x_rr(cc, 0x31 | W, TAPE_RDX, TAPE_R9);
        tape_x_rr(cc, 0x31, TAPE_R10, TAPE_R10);
        tape_x_rr(cc, 0x09 | W, TAPE_R9, TAPE_R8);
        tape_x_setcc(cc, TAPE_CC_NE, TAPE_R10);
    }
    else
    {
        // rdi = a's sign as a mask, rax = |a|; r8 = b's, rcx = |b|; rdi = the product's.
        if (sa)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_RDI, TAPE_RAX);
            tape_x_rr(cc, 0xc1 | W, 7u, TAPE_RDI);
            tape_x_imm8(cc, 63);
            tape_x_rr(cc, 0x31 | W, TAPE_RDI, TAPE_RAX);
            tape_x_rr(cc, 0x29 | W, TAPE_RDI, TAPE_RAX);
        }
        else
        {
            tape_x_rr(cc, 0x31, TAPE_RDI, TAPE_RDI);
        }
        if (sb)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RCX);
            tape_x_rr(cc, 0xc1 | W, 7u, TAPE_R8);
            tape_x_imm8(cc, 63);
            tape_x_rr(cc, 0x31 | W, TAPE_R8, TAPE_RCX);
            tape_x_rr(cc, 0x29 | W, TAPE_R8, TAPE_RCX);
            tape_x_rr(cc, 0x31 | W, TAPE_R8, TAPE_RDI);
        }
        // mul rcx: rdx:rax = rax * rcx
        tape_x_rr(cc, 0xf7 | W, 4u, TAPE_RCX);
        if (sr)
        {
            // r9 = the largest magnitude: the class's maximum, one more for a negative product; r10 = rax > r9.
            tape_x_mov_ri(cc, TAPE_R9, (int64_t)((UINT64_C(1) << (width - 1u)) - 1u), false);
            tape_x_rr(cc, 0x29 | W, TAPE_RDI, TAPE_R9);
            tape_x_rr(cc, 0x31, TAPE_R10, TAPE_R10);
            tape_x_rr(cc, 0x39 | W, TAPE_RAX, TAPE_R9);
            tape_x_setcc(cc, TAPE_CC_B, TAPE_R10);
            // | rdx != 0
            tape_x_rr(cc, 0x85 | W, TAPE_RDX, TAPE_RDX);
            tape_x_setcc(cc, TAPE_CC_NE, TAPE_R11);
            tape_x_rr(cc, 0x08 | BUSTER_TAPE_X_BYTE | BUSTER_TAPE_X_BYTE_RM, TAPE_R11, TAPE_R10);
        }
        else
        {
            // r9 = rdx | (rax >> width) | (rax & the sign's mask): nonzero where it doesn't fit.
            tape_x_rr(cc, 0x8b | W, TAPE_R9, TAPE_RDX);
            if (width < 64u)
            {
                tape_x_rr(cc, 0x8b | W, TAPE_R11, TAPE_RAX);
                tape_x_rr(cc, 0xc1 | W, 5u, TAPE_R11);
                tape_x_imm8(cc, (int32_t)width);
                tape_x_rr(cc, 0x09 | W, TAPE_R11, TAPE_R9);
            }
            tape_x_rr(cc, 0x8b | W, TAPE_R11, TAPE_RAX);
            tape_x_rr(cc, 0x21 | W, TAPE_RDI, TAPE_R11);
            tape_x_rr(cc, 0x09 | W, TAPE_R11, TAPE_R9);
            tape_x_rr(cc, 0x31, TAPE_R10, TAPE_R10);
            tape_x_rr(cc, 0x85 | W, TAPE_R9, TAPE_R9);
            tape_x_setcc(cc, TAPE_CC_NE, TAPE_R10);
        }
        // rax = the product's low bits with its sign: (rax ^ mask) - mask.
        tape_x_rr(cc, 0x31 | W, TAPE_RDI, TAPE_RAX);
        tape_x_rr(cc, 0x29 | W, TAPE_RDI, TAPE_RAX);
    }
    // The result's low bits to *rsi.
    const uint32_t store = width == 8u ? 0x88u : (0x89u | (width == 16u ? BUSTER_TAPE_X_66 : 0u) | (width == 64u ? W : 0u));
    tape_x_rb(cc, store, TAPE_RAX, TAPE_RSI, 0);
}

// The magnitudes' product of a generic overflow builtin's multiplication (tape_cc_overflow_wide_code's, and
// tape_cc_overflow_general's): each operand of `signed_operands` (bit 0 a's, bit 1 b's) made its magnitude over its
// slot, rdi the product's sign as a mask where one is signed; r10 whether the magnitudes' product needs more than 128
// bits, rdx:rax its low 128.
static void tape_cc_overflow_magnitudes(TapeCC* cc, uint32_t signed_operands, int32_t a, int32_t b)
{
    const uint32_t W = BUSTER_TAPE_X_W;
    const uint32_t or_byte = 0x08 | BUSTER_TAPE_X_BYTE | BUSTER_TAPE_X_BYTE_RM;
    // Each signed operand's magnitude over its slot: r8 = its sign as a mask, rdx:rax = (x ^ r8) - r8. rdi = the
    // product's sign (the first signed operand's mask, xor'd with the second's).
    uint32_t first = 1u;
    for (uint32_t i = 0; i < 2u; i += 1)
    {
        if (((signed_operands >> i) & 1u) != 0)
        {
            const int32_t slot = i == 0 ? a : b;
            tape_x_rb(cc, 0x8b | W, TAPE_RAX, TAPE_RBP, slot);
            tape_x_rb(cc, 0x8b | W, TAPE_RDX, TAPE_RBP, slot + 8);
            tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RDX);
            tape_x_rr(cc, 0xc1 | W, 7u, TAPE_R8);
            tape_x_imm8(cc, 63);
            tape_x_rr(cc, 0x31 | W, TAPE_R8, TAPE_RAX);
            tape_x_rr(cc, 0x31 | W, TAPE_R8, TAPE_RDX);
            tape_x_rr(cc, 0x29 | W, TAPE_R8, TAPE_RAX);
            tape_x_rr(cc, 0x19 | W, TAPE_R8, TAPE_RDX);
            tape_x_rb(cc, 0x89 | W, TAPE_RAX, TAPE_RBP, slot);
            tape_x_rb(cc, 0x89 | W, TAPE_RDX, TAPE_RBP, slot + 8);
            tape_x_rr(cc, (first != 0 ? 0x8bu : 0x33u) | W, TAPE_RDI, TAPE_R8);
            first = 0;
        }
    }
    // r10 = a's high half and b's both nonzero (rcx and r9 hold them).
    tape_x_rr(cc, 0x31, TAPE_R10, TAPE_R10);
    tape_x_rb(cc, 0x8b | W, TAPE_RCX, TAPE_RBP, a + 8);
    tape_x_rb(cc, 0x8b | W, TAPE_R9, TAPE_RBP, b + 8);
    tape_x_rr(cc, 0x85 | W, TAPE_RCX, TAPE_RCX);
    tape_x_setcc(cc, TAPE_CC_NE, TAPE_R10);
    tape_x_rr(cc, 0x85 | W, TAPE_R9, TAPE_R9);
    tape_x_setcc(cc, TAPE_CC_NE, TAPE_R11);
    tape_x_rr(cc, 0x20 | BUSTER_TAPE_X_BYTE | BUSTER_TAPE_X_BYTE_RM, TAPE_R11, TAPE_R10);
    // r8 = the cross products' low halves summed, each one's high half (mul's carry) or'd into r10.
    tape_x_rr(cc, 0x8b | W, TAPE_RAX, TAPE_RCX);
    tape_x_rb(cc, 0xf7 | W, 4u, TAPE_RBP, b);
    tape_x_setcc(cc, TAPE_CC_B, TAPE_R11);
    tape_x_rr(cc, or_byte, TAPE_R11, TAPE_R10);
    tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RAX);
    tape_x_rb(cc, 0x8b | W, TAPE_RAX, TAPE_RBP, a);
    tape_x_rr(cc, 0xf7 | W, 4u, TAPE_R9);
    tape_x_setcc(cc, TAPE_CC_B, TAPE_R11);
    tape_x_rr(cc, or_byte, TAPE_R11, TAPE_R10);
    tape_x_rr(cc, 0x01 | W, TAPE_RAX, TAPE_R8);
    // rdx:rax = the low halves' product, its high half plus r8, whose carry is or'd into r10.
    tape_x_rb(cc, 0x8b | W, TAPE_RAX, TAPE_RBP, a);
    tape_x_rb(cc, 0xf7 | W, 4u, TAPE_RBP, b);
    tape_x_rr(cc, 0x01 | W, TAPE_R8, TAPE_RDX);
    tape_x_setcc(cc, TAPE_CC_B, TAPE_R11);
    tape_x_rr(cc, or_byte, TAPE_R11, TAPE_R10);
}

// The code of a generic overflow builtin of 128-bit integers (tape_cc_overflow_wide): the operands' 16 bytes at
// [rbp + a] and [rbp + b], of the class `is_signed` says, rsi = where the result goes; whether the exact result doesn't
// fit into r10 (0 or 1), and its low 128 bits stored whether it fits or not.
//   add, subtract   the low halves' add or sub, the high halves' adc or sbb, and the latter's overflow (signed) or carry
//   multiply        the magnitudes' product as unsigned 128-bit numbers (a signed operand's magnitude written over its
//                   slot, the product's sign a mask in rdi): it doesn't fit where both high halves are nonzero, where
//                   either cross product's high half is (mul's carry), or where the cross products' low halves carry
//                   out of the low product's high half. The product of a signed one is the magnitude with its sign,
//                   which also doesn't fit where it is nonzero and its sign isn't the product's (2^127 and up).
// A signed operation's result as an unsigned _BitInt(128)'s (`unsigned_result`, #4252: c_builtin_test.c's oracle, of
// __int128 operands), whose values are 0 to 2^128 - 1: a sum's or a difference's doesn't fit where its sign and the
// overflow differ (a positive one past 2^127 has both, a negative one one of them); a product's where the magnitudes'
// doesn't, or where it is nonzero and its sign negative.
static void tape_cc_overflow_wide_code(TapeCC* cc, uint32_t operation, bool is_signed, bool unsigned_result, int32_t a, int32_t b)
{
    const uint32_t W = BUSTER_TAPE_X_W;
    const uint32_t seto = 0;
    const uint32_t sets = 8;
    const uint32_t or_byte = 0x08 | BUSTER_TAPE_X_BYTE | BUSTER_TAPE_X_BYTE_RM;
    if (operation != 2u)
    {
        // xor r10d, r10d; rdx:rax = a; add rax, b; adc rdx, b + 8 (sub; sbb); seto r10b (setc).
        tape_x_rr(cc, 0x31, TAPE_R10, TAPE_R10);
        tape_x_rb(cc, 0x8b | W, TAPE_RAX, TAPE_RBP, a);
        tape_x_rb(cc, 0x8b | W, TAPE_RDX, TAPE_RBP, a + 8);
        tape_x_rb(cc, (operation == 0 ? 0x03u : 0x2bu) | W, TAPE_RAX, TAPE_RBP, b);
        tape_x_rb(cc, (operation == 0 ? 0x13u : 0x1bu) | W, TAPE_RDX, TAPE_RBP, b + 8);
        tape_x_setcc(cc, is_signed ? seto : (uint32_t)TAPE_CC_B, TAPE_R10);
        if (unsigned_result)
        {
            // test rdx, rdx; sets r11b; xor r10b, r11b.
            tape_x_rr(cc, 0x85 | W, TAPE_RDX, TAPE_RDX);
            tape_x_setcc(cc, sets, TAPE_R11);
            tape_x_rr(cc, 0x30 | BUSTER_TAPE_X_BYTE | BUSTER_TAPE_X_BYTE_RM, TAPE_R11, TAPE_R10);
        }
    }
    else
    {
        tape_cc_overflow_magnitudes(cc, is_signed ? 3u : 0u, a, b);
        if (is_signed)
        {
            // rdx:rax = the product with its sign, (m ^ rdi) - rdi; r10 |= its sign isn't rdi's and it isn't zero.
            tape_x_rr(cc, 0x31 | W, TAPE_RDI, TAPE_RAX);
            tape_x_rr(cc, 0x31 | W, TAPE_RDI, TAPE_RDX);
            tape_x_rr(cc, 0x29 | W, TAPE_RDI, TAPE_RAX);
            tape_x_rr(cc, 0x19 | W, TAPE_RDI, TAPE_RDX);
            // (An unsigned result's: r8 = the product's sign, rdi's, where it isn't zero.)
            tape_x_rr(cc, 0x8b | W, TAPE_R8, unsigned_result ? TAPE_RDI : TAPE_RDX);
            if (!unsigned_result)
            {
                tape_x_rr(cc, 0xc1 | W, 7u, TAPE_R8);
                tape_x_imm8(cc, 63);
                tape_x_rr(cc, 0x31 | W, TAPE_RDI, TAPE_R8);
            }
            tape_x_rr(cc, 0x8b | W, TAPE_R9, TAPE_RAX);
            tape_x_rr(cc, 0x09 | W, TAPE_RDX, TAPE_R9);
            tape_x_rr(cc, 0x85 | W, TAPE_R9, TAPE_R8);
            tape_x_setcc(cc, TAPE_CC_NE, TAPE_R11);
            tape_x_rr(cc, or_byte, TAPE_R11, TAPE_R10);
        }
    }
    tape_x_rb(cc, 0x89 | W, TAPE_RAX, TAPE_RSI, 0);
    tape_x_rb(cc, 0x89 | W, TAPE_RDX, TAPE_RSI, 8);
}

// A generic overflow builtin with a 128-bit operand or result (#4252, c_tape_values.c's folds of 128-bit constants):
// the result's class __int128 or unsigned __int128 and each operand of it, or of a narrower integer whose values all
// fit it (an unsigned one for an unsigned __int128), converted to it first: the exact result fits the result's type
// where the operation of that class doesn't overflow. Others, which need more than 128 bits (a 128-bit operand beside a
// narrower result or one of the other signedness, a _BitInt operand), are tape_cc_overflow_general's. The operands go to
// 16 bytes of the frame each, as a division's do
// (tape_cc_wide_divide), every value leaves the registers, as for a call, and the code runs in fixed ones
// (tape_cc_overflow_wide_code).
// A narrower result's check and store after tape_cc_overflow_wide_code (#4252: c_builtin_lower_test.c's oracle, of
// __int128 operands into every width and a _Bool): the exact result's 128 bits at [rbp + at], of the class `is_signed`
// says, r10 whether they overflowed; r10 also set where they don't fit `result_class` (a sign extension's compare for a
// signed result of a signed operation; else the high half or'd with the low one shifted past the result's bits, which
// are one fewer for a signed result, nonzero), and the low bits stored through the pointer at [rbp + pointer], a
// _Bool's lowest alone (clang's i1). An unsigned subtraction's borrow is no overflow of its own: the exact result is
// negative, -(2^128) plus the 128 bits, which a signed result may hold, so the borrow's mask is the value's sign past
// its 128 bits in the sign extension's compare, which alone says.
static void tape_cc_overflow_narrow_store(TapeCC* cc, uint32_t operation, uint32_t result_class, bool is_signed, int32_t at, int32_t pointer)
{
    const uint32_t W = BUSTER_TAPE_X_W;
    const bool result_signed = tape_class_in(result_class, BUSTER_TAPE_CLASSES_SIGNED);
    const bool borrowed = !is_signed && operation == 1u && result_signed;
    const uint32_t width = result_class == TAPE_CLASS_BOOL ? 1u : tape_class_sizes[result_class] * 8u;
    tape_x_rb(cc, 0x8b | W, TAPE_RAX, TAPE_RBP, at);
    tape_x_rb(cc, 0x8b | W, TAPE_RDX, TAPE_RBP, at + 8);
    if ((is_signed || borrowed) && result_signed)
    {
        // r8 = the low bits sign-extended from the result's width, r9 = their high half; r8 = (r8 != rax) | (r9 != rdx),
        // and for a borrow's sign, | (r9 != -r10).
        static const uint32_t extend[TAPE_CLASS_COUNT] = {
            [TAPE_CLASS_I8] = 0xbe | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W | BUSTER_TAPE_X_BYTE_RM,
            [TAPE_CLASS_I16] = 0xbf | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W,
            [TAPE_CLASS_I32] = 0x63 | BUSTER_TAPE_X_W,
            [TAPE_CLASS_I64] = 0x8b | BUSTER_TAPE_X_W,
        };
        tape_x_rr(cc, extend[result_class], TAPE_R8, TAPE_RAX);
        tape_x_rr(cc, 0x8b | W, TAPE_R9, TAPE_R8);
        tape_x_rr(cc, 0xc1 | W, 7u, TAPE_R9);
        tape_x_imm8(cc, 63);
        if (borrowed)
        {
            // r11 = -r10 ^ r9: the sign past 128 bits against the value's.
            tape_x_rr(cc, 0x8b | W, TAPE_R11, TAPE_R10);
            tape_x_rr(cc, 0xf7 | W, 3u, TAPE_R11);
            tape_x_rr(cc, 0x31 | W, TAPE_R9, TAPE_R11);
        }
        tape_x_rr(cc, 0x31 | W, TAPE_RAX, TAPE_R8);
        tape_x_rr(cc, 0x31 | W, TAPE_RDX, TAPE_R9);
        tape_x_rr(cc, 0x09 | W, TAPE_R9, TAPE_R8);
        if (borrowed)
        {
            tape_x_rr(cc, 0x09 | W, TAPE_R11, TAPE_R8);
        }
    }
    else
    {
        // r8 = rdx | (rax >> k): a negative value's high half is nonzero, and so is a value past the result's bits.
        const uint32_t k = result_signed ? width - 1u : width;
        tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RDX);
        if (k < 64u)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_R9, TAPE_RAX);
            tape_x_rr(cc, 0xc1 | W, 5u, TAPE_R9);
            tape_x_imm8(cc, (int32_t)k);
            tape_x_rr(cc, 0x09 | W, TAPE_R9, TAPE_R8);
        }
        tape_x_rr(cc, 0x85 | W, TAPE_R8, TAPE_R8);
    }
    tape_x_setcc(cc, TAPE_CC_NE, TAPE_R11);
    if (borrowed)
    {
        // movzx r10d, r11b: the compare alone.
        tape_x_rr(cc, 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, TAPE_R10, TAPE_R11);
    }
    else
    {
        tape_x_rr(cc, 0x08 | BUSTER_TAPE_X_BYTE | BUSTER_TAPE_X_BYTE_RM, TAPE_R11, TAPE_R10);
    }
    // The low bits through the result's pointer.
    tape_x_rb(cc, 0x8b | W, TAPE_RSI, TAPE_RBP, pointer);
    tape_x_rb(cc, 0x8b | W, TAPE_RAX, TAPE_RBP, at);
    if (width == 1u)
    {
        tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_RAX, 1, false);
    }
    const uint32_t store = width <= 8u ? 0x88u : (0x89u | (width == 16u ? BUSTER_TAPE_X_66 : 0u) | (width == 64u ? W : 0u));
    tape_x_rb(cc, store, TAPE_RAX, TAPE_RSI, 0);
}

// tape_cc_overflow_bitint_store's code: r10 widened by the N bits' fit, and the normalized low bits stored.
static void tape_cc_overflow_bitint_bits(TapeCC* cc, uint32_t width, uint32_t size, bool is_signed, bool result_signed, int32_t at, int32_t pointer)
{
    const uint32_t W = BUSTER_TAPE_X_W;
    tape_x_rb(cc, 0x8b | W, TAPE_RAX, TAPE_RBP, at);
    tape_x_rb(cc, 0x8b | W, TAPE_RDX, TAPE_RBP, at + 8);
    if (result_signed)
    {
        // r8 = the bits extended from bit N - 1 (the low half's, r9 = its sign; or the high half's), against the value.
        if (width <= 64u)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RAX);
            tape_bitint_normalize(cc, TAPE_R8, width, true);
            tape_x_rr(cc, 0x8b | W, TAPE_R9, TAPE_R8);
            tape_x_rr(cc, 0xc1 | W, 7u, TAPE_R9);
            tape_x_imm8(cc, 63);
            tape_x_rr(cc, 0x31 | W, TAPE_RAX, TAPE_R8);
            tape_x_rr(cc, 0x31 | W, TAPE_RDX, TAPE_R9);
            tape_x_rr(cc, 0x09 | W, TAPE_R9, TAPE_R8);
        }
        else
        {
            tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RDX);
            tape_bitint_normalize(cc, TAPE_R8, width - 64u, true);
            tape_x_rr(cc, 0x31 | W, TAPE_RDX, TAPE_R8);
        }
    }
    else
    {
        // r8 = the bits past N (an unsigned result's; a signed operation's negative value has its high half's sign).
        if (width < 64u)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RAX);
            tape_x_rr(cc, 0xc1 | W, 5u, TAPE_R8);
            tape_x_imm8(cc, (int32_t)width);
            tape_x_rr(cc, 0x09 | W, TAPE_RDX, TAPE_R8);
        }
        else if (width == 64u)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RDX);
        }
        else
        {
            const uint32_t shift = width - 64u < 64u ? width - 64u : (is_signed ? 63u : 64u);
            tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RDX);
            if (shift < 64u)
            {
                tape_x_rr(cc, 0xc1 | W, 5u, TAPE_R8);
                tape_x_imm8(cc, (int32_t)shift);
            }
            else
            {
                tape_x_rr(cc, 0x31, TAPE_R8, TAPE_R8);
            }
        }
    }
    tape_x_rr(cc, 0x85 | W, TAPE_R8, TAPE_R8);
    tape_x_setcc(cc, TAPE_CC_NE, TAPE_R11);
    tape_x_rr(cc, 0x08 | BUSTER_TAPE_X_BYTE | BUSTER_TAPE_X_BYTE_RM, TAPE_R11, TAPE_R10);
    // The normalized low bits through the result's pointer.
    tape_x_rb(cc, 0x8b | W, TAPE_RSI, TAPE_RBP, pointer);
    tape_x_rb(cc, 0x8b | W, TAPE_RAX, TAPE_RBP, at);
    if (width <= 64u)
    {
        tape_bitint_normalize(cc, TAPE_RAX, width, result_signed);
        const uint32_t store = tape_x_store_ops[size == 1u ? TAPE_CLASS_U8 : size == 2u ? TAPE_CLASS_U16 : size == 4u ? TAPE_CLASS_U32 : TAPE_CLASS_U64];
        tape_x_rb(cc, store, TAPE_RAX, TAPE_RSI, 0);
    }
    else
    {
        tape_x_rb(cc, 0x8b | W, TAPE_RDX, TAPE_RBP, at + 8);
        tape_bitint_normalize(cc, TAPE_RDX, width - 64u, result_signed);
        tape_x_rb(cc, 0x89 | W, TAPE_RAX, TAPE_RSI, 0);
        tape_x_rb(cc, 0x89 | W, TAPE_RDX, TAPE_RSI, 8);
    }
}

// An overflow builtin's _BitInt result (tape_cc_overflow_wide, after tape_cc_overflow_wide_code): the exact result's 128
// bits at [rbp + at], of the class `is_signed` says, r10 whether they overflowed; r10 also set where they don't fit
// `type`'s N bits (a signed one's: their extension from bit N - 1 differs; an unsigned one's: a bit past N is set, or a
// signed result is negative), and the low N bits, normalized, stored through the pointer at [rbp + pointer]. An
// unsigned operation's result into a signed _BitInt (whose borrow's sign the narrower results' store reads) leaves.
static void tape_cc_overflow_bitint_store(TapeCC* cc, uint32_t type, bool is_signed, int32_t at, int32_t pointer)
{
    const uint32_t width = tape_bitint_width(cc, type);
    const bool result_signed = tape_bitint_signed(cc, type);
    const uint32_t size = tape_cc_size(cc, type);
    if (!is_signed && result_signed)
    {
        tape_cc_bail(cc, "an overflow builtin of unsigned operands into a signed _BitInt");
    }
    else
    {
        tape_cc_overflow_bitint_bits(cc, width, size, is_signed, result_signed, at, pointer);
    }
}

// A generic overflow builtin the 128-bit operations can't make exactly (#4252: c_builtin_lower_test.c's oracle, of
// every pair of 64-bit, 128-bit and _BitInt operands into every result): operands of either signedness beside a 128-bit
// one of the other, a _BitInt operand, or an unsigned operation's result into a signed _BitInt. Each operand goes to 16
// bytes of the frame as an __int128 or an unsigned __int128 by its own signedness, and the exact result is made in 192
// bits, rcx:rdx:rax: a sum's or a difference's of the operands each extended by its signedness; a product's from the
// magnitudes' (tape_cc_overflow_magnitudes) with the operands' sign, r10 already set where it needs more than 128
// bits. It doesn't fit the result's W bits where they, extended by its signedness, aren't the 192 (a signed
// result's), or where a bit past them is set (an unsigned one's); its low bits are stored, a _BitInt's normalized, a
// _Bool's lowest alone (clang's i1).
static __attribute__((noinline, cold)) TapeValue tape_cc_overflow_general(TapeCC* cc, uint32_t id, TapeValue* args, const uint32_t* classes, uint32_t result_class, uint32_t result_type)
{
    const uint32_t W = BUSTER_TAPE_X_W;
    TapeValue result = { .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_IMM };
    const uint32_t operation = tape_builtin_overflow_operation(id);
    const bool bitint_result = result_class == TAPE_CLASS_BITINT;
    const uint32_t width = bitint_result ? tape_bitint_width(cc, result_type) : result_class == TAPE_CLASS_BOOL ? 1u :
                           tape_class_in(result_class, BUSTER_TAPE_CLASSES_WIDE128) ? 128u : tape_class_sizes[result_class] * 8u;
    const bool result_signed = bitint_result ? tape_bitint_signed(cc, result_type) : (tape_class_in(result_class, BUSTER_TAPE_CLASSES_SIGNED) || result_class == TAPE_CLASS_I128);
    uint32_t signed_operands = 0;
    int32_t slots[2] = { 0, 0 };
    for (uint32_t i = 0; i < 2u && cc->bail == NULL; i += 1)
    {
        const uint32_t cls = classes[i];
        const bool is_signed = cls == TAPE_CLASS_I128 || tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) || (cls == TAPE_CLASS_BITINT && tape_bitint_signed(cc, args[i].type));
        const uint32_t type = is_signed ? BUSTER_TAPE_T_INT128 : BUSTER_TAPE_T_UINT128;
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT)) || cls == TAPE_CLASS_BOOL)
        {
            tape_cc_bail(cc, "an overflow builtin's _Bool operand beside a 128-bit or _BitInt one, or one that isn't an integer");
        }
        else
        {
            if (cls != (is_signed ? TAPE_CLASS_I128 : TAPE_CLASS_U128))
            {
                tape_cc_convert(cc, args + i, cls, type);
            }
            slots[i] = tape_cc_temp_slot(cc, 16, 16);
            TapeValue target = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slots[i] };
            tape_cc_wide_write(cc, &target, args + i);
            args[i] = target;
            signed_operands |= (uint32_t)is_signed << i;
        }
    }
    if (cc->bail == NULL)
    {
        tape_cc_spill_all(cc, cc->values, args + 2);
    }
    if (cc->bail == NULL && (cc->gp_free & BUSTER_TAPE_GP_TEMPS) != BUSTER_TAPE_GP_TEMPS)
    {
        tape_cc_bail(cc, "an overflow builtin whose registers are held");
    }
    else if (cc->bail == NULL)
    {
        cc->gp_free &= ~BUSTER_TAPE_GP_TEMPS;
        tape_cc_load_into(cc, args + 2, TAPE_CLASS_PTR, TAPE_CLASS_PTR, TAPE_RSI);
        const int32_t a = slots[0];
        const int32_t b = slots[1];
        if (operation != 2u)
        {
            // r10 = 0; rcx:rdx:rax = a extended, r8 = b's extension; add rax, b; adc rdx, b + 8; adc rcx, r8 (sub, sbb).
            tape_x_rr(cc, 0x31, TAPE_R10, TAPE_R10);
            tape_x_rb(cc, 0x8b | W, TAPE_RAX, TAPE_RBP, a);
            tape_x_rb(cc, 0x8b | W, TAPE_RDX, TAPE_RBP, a + 8);
            for (uint32_t i = 0; i < 2u; i += 1)
            {
                const uint32_t reg = i == 0 ? TAPE_RCX : TAPE_R8;
                if (((signed_operands >> i) & 1u) != 0)
                {
                    tape_x_rb(cc, 0x8b | W, reg, TAPE_RBP, (i == 0 ? a : b) + 8);
                    tape_x_rr(cc, 0xc1 | W, 7u, reg);
                    tape_x_imm8(cc, 63);
                }
                else
                {
                    tape_x_rr(cc, 0x31, reg, reg);
                }
            }
            tape_x_rb(cc, (operation == 0 ? 0x03u : 0x2bu) | W, TAPE_RAX, TAPE_RBP, b);
            tape_x_rb(cc, (operation == 0 ? 0x13u : 0x1bu) | W, TAPE_RDX, TAPE_RBP, b + 8);
            tape_x_rr(cc, (operation == 0 ? 0x11u : 0x19u) | W, TAPE_R8, TAPE_RCX);
        }
        else
        {
            tape_cc_overflow_magnitudes(cc, signed_operands, a, b);
            if (signed_operands != 0)
            {
                // rdx:rax = (m ^ rdi) - rdi; rcx = rdi where that isn't zero (neg sets the carry where it isn't).
                tape_x_rr(cc, 0x31 | W, TAPE_RDI, TAPE_RAX);
                tape_x_rr(cc, 0x31 | W, TAPE_RDI, TAPE_RDX);
                tape_x_rr(cc, 0x29 | W, TAPE_RDI, TAPE_RAX);
                tape_x_rr(cc, 0x19 | W, TAPE_RDI, TAPE_RDX);
                tape_x_rr(cc, 0x8b | W, TAPE_R9, TAPE_RAX);
                tape_x_rr(cc, 0x09 | W, TAPE_RDX, TAPE_R9);
                tape_x_rr(cc, 0xf7 | W, 3u, TAPE_R9);
                tape_x_rr(cc, 0x1b | W, TAPE_RCX, TAPE_RCX);
                tape_x_rr(cc, 0x21 | W, TAPE_RDI, TAPE_RCX);
            }
            else
            {
                tape_x_rr(cc, 0x31, TAPE_RCX, TAPE_RCX);
            }
        }
        // r8 = the 192 bits' difference from the result's: a signed one's low W bits extended (r9 their sign) against
        // them; an unsigned one's bits past W.
        if (result_signed && width <= 64u)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RAX);
            tape_bitint_normalize(cc, TAPE_R8, width, true);
            tape_x_rr(cc, 0x8b | W, TAPE_R9, TAPE_R8);
            tape_x_rr(cc, 0xc1 | W, 7u, TAPE_R9);
            tape_x_imm8(cc, 63);
            tape_x_rr(cc, 0x31 | W, TAPE_RAX, TAPE_R8);
            tape_x_rr(cc, 0x8b | W, TAPE_R11, TAPE_R9);
            tape_x_rr(cc, 0x31 | W, TAPE_RDX, TAPE_R9);
            tape_x_rr(cc, 0x31 | W, TAPE_RCX, TAPE_R11);
            tape_x_rr(cc, 0x09 | W, TAPE_R9, TAPE_R8);
            tape_x_rr(cc, 0x09 | W, TAPE_R11, TAPE_R8);
        }
        else if (result_signed)
        {
            tape_x_rr(cc, 0x8b | W, TAPE_R8, TAPE_RDX);
            tape_bitint_normalize(cc, TAPE_R8, width - 64u, true);
            tape_x_rr(cc, 0x8b | W, TAPE_R9, TAPE_R8);
            tape_x_rr(cc, 0xc1 | W, 7u, TAPE_R9);
            tape_x_imm8(cc, 63);
            tape_x_rr(cc, 0x31 | W, TAPE_RDX, TAPE_R8);
            tape_x_rr(cc, 0x31 | W, TAPE_RCX, TAPE_R9);
            tape_x_rr(cc, 0x09 | W, TAPE_R9, TAPE_R8);
        }
        else
        {
            const uint32_t past = width < 64u ? width : width - 64u;
            tape_x_rr(cc, 0x8b | W, TAPE_R8, width < 64u ? TAPE_RAX : width < 128u ? TAPE_RDX : TAPE_RCX);
            if (width != 64u && width != 128u)
            {
                tape_x_rr(cc, 0xc1 | W, 5u, TAPE_R8);
                tape_x_imm8(cc, (int32_t)past);
            }
            if (width < 64u)
            {
                tape_x_rr(cc, 0x09 | W, TAPE_RDX, TAPE_R8);
            }
            if (width < 128u)
            {
                tape_x_rr(cc, 0x09 | W, TAPE_RCX, TAPE_R8);
            }
        }
        tape_x_rr(cc, 0x85 | W, TAPE_R8, TAPE_R8);
        tape_x_setcc(cc, TAPE_CC_NE, TAPE_R11);
        tape_x_rr(cc, 0x08 | BUSTER_TAPE_X_BYTE | BUSTER_TAPE_X_BYTE_RM, TAPE_R11, TAPE_R10);
        // The low bits through the result's pointer.
        if (result_class == TAPE_CLASS_BOOL)
        {
            tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_RAX, 1, false);
            tape_x_rb(cc, tape_x_store_ops[TAPE_CLASS_U8], TAPE_RAX, TAPE_RSI, 0);
        }
        else if (width <= 64u)
        {
            const uint32_t size = tape_cc_size(cc, result_type);
            if (bitint_result)
            {
                tape_bitint_normalize(cc, TAPE_RAX, width, result_signed);
            }
            tape_x_rb(cc, tape_x_store_ops[size == 1u ? TAPE_CLASS_U8 : size == 2u ? TAPE_CLASS_U16 : size == 4u ? TAPE_CLASS_U32 : TAPE_CLASS_U64], TAPE_RAX, TAPE_RSI, 0);
        }
        else
        {
            if (bitint_result)
            {
                tape_bitint_normalize(cc, TAPE_RDX, width - 64u, result_signed);
            }
            tape_x_rb(cc, 0x89 | W, TAPE_RAX, TAPE_RSI, 0);
            tape_x_rb(cc, 0x89 | W, TAPE_RDX, TAPE_RSI, 8);
        }
        cc->gp_free = (cc->gp_free & ~BUSTER_TAPE_GP_TEMPS) | (BUSTER_TAPE_GP_TEMPS & ~(1u << TAPE_R10));
        result = (TapeValue){ .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_REG, .reg = TAPE_R10 };
    }
    args[0].kind = TAPE_VALUE_VOID;
    args[1].kind = TAPE_VALUE_VOID;
    args[2].kind = TAPE_VALUE_VOID;
    return result;
}

static __attribute__((noinline, cold)) TapeValue tape_cc_overflow_wide(TapeCC* cc, uint32_t id, TapeValue* args, const uint32_t* classes, uint32_t result_class)
{
    TapeValue result = { .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_IMM };
    // The operation's own class: the result's where it is 128 bits, an unsigned _BitInt(128)'s too (whose values past
    // a signed one's the signed operation can't say); for a narrower one (#4252), unsigned where an operand is
    // unsigned __int128, else signed, which holds every narrower operand exactly, and whose overflow no narrower
    // result holds.
    const bool narrow = !tape_class_in(result_class, BUSTER_TAPE_CLASSES_WIDE128);
    const uint32_t result_type = tape_cc_pointee(cc, args[2].type);
    const bool unsigned_128 = result_class == TAPE_CLASS_BITINT && tape_bitint_width(cc, result_type) == 128u && !tape_bitint_signed(cc, result_type);
    const bool signed_operand = classes[0] == TAPE_CLASS_I128 || classes[1] == TAPE_CLASS_I128 || tape_class_in(classes[0], BUSTER_TAPE_CLASSES_SIGNED) ||
                                tape_class_in(classes[1], BUSTER_TAPE_CLASSES_SIGNED);
    const uint32_t operation_class = !narrow ? result_class : ((unsigned_128 && !signed_operand) || classes[0] == TAPE_CLASS_U128 || classes[1] == TAPE_CLASS_U128) ? TAPE_CLASS_U128 : TAPE_CLASS_I128;
    // (A signed operation into an unsigned _BitInt(128): its overflow is the result's, tape_cc_overflow_wide_code's.)
    const bool unsigned_result = unsigned_128 && operation_class == TAPE_CLASS_I128;
    const bool is_signed = operation_class == TAPE_CLASS_I128;
    const uint32_t narrower = BUSTER_TAPE_CLASSES_INTEGER & ~BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) & (is_signed ? ~0u : ~BUSTER_TAPE_CLASSES_SIGNED);
    const uint32_t fits = narrower | BUSTER_TAPE_CLASS_BIT(operation_class);
    if (!tape_class_in(classes[0], fits) || !tape_class_in(classes[1], fits) || (result_class == TAPE_CLASS_BITINT && !is_signed && tape_bitint_signed(cc, result_type)))
    {
        // (A _BitInt operand, operands of both signednesses beside a 128-bit one, an unsigned operation's result into a
        // signed _BitInt: the exact result needs more than 128 bits.)
        result = tape_cc_overflow_general(cc, id, args, classes, result_class, result_type);
    }
    else
    {
        const uint32_t type = is_signed ? BUSTER_TAPE_T_INT128 : BUSTER_TAPE_T_UINT128;
        const int32_t slot_a = tape_cc_temp_slot(cc, 16, 16);
        const int32_t slot_b = tape_cc_temp_slot(cc, 16, 16);
        for (uint32_t i = 0; i < 2u; i += 1)
        {
            if (classes[i] != operation_class)
            {
                tape_cc_convert(cc, args + i, classes[i], type);
            }
            TapeValue target = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = i == 0 ? slot_a : slot_b };
            tape_cc_wide_write(cc, &target, args + i);
            args[i] = target;
        }
        tape_cc_spill_all(cc, cc->values, args + 2);
        if ((cc->gp_free & BUSTER_TAPE_GP_TEMPS) != BUSTER_TAPE_GP_TEMPS)
        {
            tape_cc_bail(cc, "an overflow builtin whose registers are held");
        }
        else
        {
            cc->gp_free &= ~BUSTER_TAPE_GP_TEMPS;
            tape_cc_load_into(cc, args + 2, TAPE_CLASS_PTR, TAPE_CLASS_PTR, TAPE_RSI);
            // A narrower result's 128 bits go to a slot first, the pointer kept in another.
            const int32_t slot_result = narrow ? tape_cc_temp_slot(cc, 16, 16) : 0;
            const int32_t slot_pointer = narrow ? tape_cc_temp_slot(cc, 8, 8) : 0;
            if (narrow)
            {
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RSI, TAPE_RBP, slot_pointer);
                tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_RSI, TAPE_RBP, slot_result);
            }
            tape_cc_overflow_wide_code(cc, tape_builtin_overflow_operation(id), is_signed, unsigned_result, slot_a, slot_b);
            if (narrow && result_class == TAPE_CLASS_BITINT)
            {
                tape_cc_overflow_bitint_store(cc, result_type, is_signed && !unsigned_result, slot_result, slot_pointer);
            }
            else if (narrow)
            {
                tape_cc_overflow_narrow_store(cc, tape_builtin_overflow_operation(id), result_class, is_signed, slot_result, slot_pointer);
            }
            cc->gp_free = (cc->gp_free & ~BUSTER_TAPE_GP_TEMPS) | (BUSTER_TAPE_GP_TEMPS & ~(1u << TAPE_R10));
            result = (TapeValue){ .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_REG, .reg = TAPE_R10 };
        }
    }
    args[0].kind = TAPE_VALUE_VOID;
    args[1].kind = TAPE_VALUE_VOID;
    args[2].kind = TAPE_VALUE_VOID;
    return result;
}

// clang's BuiltinOverflow and a typed builtin's prototype: two integers (the generic ones' of any class but bool; one
// with a 128-bit operand or result is tape_cc_overflow_wide's) and the result's pointer, to an integer that isn't const (the path takes none qualified) or, for a typed
// one, to its type exactly (another is -Wincompatible-pointer-types or -Wpointer-sign); a pointer's constant, `(int
// *)0` too, is one. An int's 0, a null pointer constant a typed one's prototype takes, leaves, as a void pointer does. A typed one's integers are converted to its type as a call's arguments are, with the same checks. Then
// every value leaves the registers, as for a call, and the code runs in fixed ones (tape_cc_overflow_code).
static TapeValue tape_cc_builtin_overflow(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_IMM };
    const uint32_t typed = tape_builtin_overflow_type(id);
    const uint32_t operands = BUSTER_TAPE_CLASSES_INTEGER & ~BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL);
    uint32_t classes[3] = { TAPE_CLASS_VOID, TAPE_CLASS_VOID, TAPE_CLASS_VOID };
    for (uint32_t i = 0; i < argc && i < 3u; i += 1)
    {
        classes[i] = tape_cc_decay(cc, args + i);
    }
    const uint32_t pointee = argc == 3u && classes[2] == TAPE_CLASS_PTR ? tape_cc_pointee(cc, args[2].type) : BUSTER_TAPE_T_VOID;
    const uint32_t result_class = tape_cc_class(cc, pointee);
    // (A _Bool's result, clang's i1, is the 128-bit path's too: #4252.)
    // (So is a _BitInt's, #4252: tape_cc_overflow_bitint_store.)
    const bool wide = typed == 0 && (tape_class_in(result_class, BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT)) ||
                                     tape_class_in(classes[0], BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT)) ||
                                     tape_class_in(classes[1], BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT)));
    if (argc != 3u || classes[2] != TAPE_CLASS_PTR || tape_cc_own_qualifiers(pointee) != 0 ||
        !tape_class_in(result_class, operands | (typed == 0 ? BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BOOL) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_BITINT) : 0u)) ||
        (typed != 0 && tape_cc_unqualified(pointee) != typed))
    {
        tape_cc_bail(cc, "an overflow builtin whose result isn't a plain integer's pointer of its type");
    }
    else if (__builtin_expect(wide, 0))
    {
        result = tape_cc_overflow_wide(cc, id, args, classes, result_class);
    }
    else if (typed != 0)
    {
        for (uint32_t i = 0; i < 2u; i += 1)
        {
            TapeValue* const v = args + i;
            const uint32_t from = classes[i];
            const uint32_t to = tape_cc_class(cc, typed);
            // A constant 128-bit operand truncates to the prototype's type, as the full pipeline folds it; a
            // runtime one's conversion there is unsupported, so it leaves here too (#4246).
            const bool wide_constant = tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128) && v->kind == TAPE_VALUE_IMM;
            if (!tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) && !wide_constant)
            {
                tape_cc_bail(cc, "a typed overflow builtin's operand that isn't an integer");
            }
            else if (BUSTER_TAPE_TYPES_DIFFER(v->type, typed))
            {
                if (BUSTER_TAPE_CONVERSION_TARGET(from, to) && BUSTER_TAPE_CONVERSION_SUSPECT(v, from, to, 0u))
                {
                    tape_cc_conversion_check(cc, v, typed, 0u, BUSTER_TAPE_GATE_EVALUATED);
                }
                if (BUSTER_TAPE_ENUMS_DIFFER(v->type, typed))
                {
                    tape_cc_enum_conversion(cc, v->type, typed);
                }
                if (from != to)
                {
                    tape_cc_convert(cc, v, from, typed);
                }
                classes[i] = to;
            }
        }
    }
    else if (!tape_class_in(classes[0], operands) || !tape_class_in(classes[1], operands))
    {
        tape_cc_bail(cc, "an overflow builtin's operand that isn't an integer the path takes");
    }
    if (cc->bail == NULL && !wide)
    {
        tape_cc_spill_all(cc, cc->values, args + 2);
        if ((cc->gp_free & BUSTER_TAPE_GP_TEMPS) != BUSTER_TAPE_GP_TEMPS)
        {
            tape_cc_bail(cc, "an overflow builtin whose registers are held");
        }
        else
        {
            cc->gp_free &= ~BUSTER_TAPE_GP_TEMPS;
            const bool sa = tape_class_in(classes[0], BUSTER_TAPE_CLASSES_SIGNED);
            const bool sb = tape_class_in(classes[1], BUSTER_TAPE_CLASSES_SIGNED);
            tape_cc_load_into(cc, args, classes[0], sa ? TAPE_CLASS_I64 : TAPE_CLASS_U64, TAPE_RAX);
            tape_cc_load_into(cc, args + 1, classes[1], sb ? TAPE_CLASS_I64 : TAPE_CLASS_U64, TAPE_RCX);
            tape_cc_load_into(cc, args + 2, TAPE_CLASS_PTR, TAPE_CLASS_PTR, TAPE_RSI);
            tape_cc_overflow_code(cc, tape_builtin_overflow_operation(id), classes[0], classes[1], result_class);
            cc->gp_free = (cc->gp_free & ~BUSTER_TAPE_GP_TEMPS) | (BUSTER_TAPE_GP_TEMPS & ~(1u << TAPE_R10));
            result = (TapeValue){ .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_REG, .reg = TAPE_R10 };
        }
        args[0].kind = TAPE_VALUE_VOID;
        args[1].kind = TAPE_VALUE_VOID;
        args[2].kind = TAPE_VALUE_VOID;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Quiet comparisons (#4253): __builtin_isgreater, isgreaterequal, isless, islessequal, islessgreater and isunordered of
// two floats or doubles (a float beside a double made a double, exactly), as clang 23 makes them: ucomiss or ucomisd,
// which raises no invalid-operation exception for a quiet NaN, and an unordered result is false but to isunordered.
// Each operand is evaluated once, in order. Of a long double (#4252: c_check_builtin_float.c's checker folds), both
// are long doubles on the x87 stack, the first operand on top (the second for isless and islessequal), compared by
// fucomip (quiet in any floating environment, as the builtins are) with the other popped, its flags read as ucomisd's.
// An integer's operand (clang converts it, and may warn of the conversion) leaves.

static TapeValue tape_cc_builtin_compare(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    uint32_t a = argc == 2u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
    uint32_t b = argc == 2u ? tape_cc_decay(cc, args + 1) : TAPE_CLASS_VOID;
    const bool floats = (a == TAPE_CLASS_F32 || a == TAPE_CLASS_F64 || a == TAPE_CLASS_F80) && (b == TAPE_CLASS_F32 || b == TAPE_CLASS_F64 || b == TAPE_CLASS_F80);
    // isless and islessequal compare the other way: b above a.
    const bool swap = id == CBUILTIN_ISLESS || id == CBUILTIN_ISLESSEQUAL;
    if (!floats)
    {
        tape_cc_bail(cc, "a quiet comparison builtin of something but two floats or doubles");
    }
    else if (a == TAPE_CLASS_F80 || b == TAPE_CLASS_F80)
    {
        tape_cc_f80_push(cc, swap ? args : args + 1, swap ? a : b);
        tape_cc_f80_push(cc, swap ? args + 1 : args, swap ? b : a);
        // fucomip st, st1; fstp st0.
        tape_x_x87(cc, 0xdf, 0xe9);
        tape_x_x87(cc, 0xdd, 0xd8);
        args[0].kind = TAPE_VALUE_VOID;
        args[1].kind = TAPE_VALUE_VOID;
    }
    else
    {
        if (a != b)
        {
            TapeValue* const narrow = a == TAPE_CLASS_F32 ? args : args + 1;
            tape_cc_convert(cc, narrow, TAPE_CLASS_F32, BUSTER_TAPE_T_DOUBLE);
            a = TAPE_CLASS_F64;
            b = TAPE_CLASS_F64;
        }
        tape_cc_to_xmm(cc, args, a);
        tape_cc_to_xmm(cc, args + 1, b);
        const uint32_t first = swap ? args[1].reg : args[0].reg;
        const uint32_t second = swap ? args[0].reg : args[1].reg;
        tape_x_rr(cc, 0x2e | BUSTER_TAPE_X_0F | (a == TAPE_CLASS_F64 ? BUSTER_TAPE_X_66 : 0u), first, second);
        cc->xmm_free |= (1u << args[0].reg) | (1u << args[1].reg);
        args[0].kind = TAPE_VALUE_VOID;
        args[1].kind = TAPE_VALUE_VOID;
    }
    if (floats)
    {
        // Unordered sets ZF, PF and CF: above, above or equal and not equal are false then.
        const uint32_t condition = id == CBUILTIN_ISGREATER || id == CBUILTIN_ISLESS ? TAPE_CC_A :
                                   id == CBUILTIN_ISGREATEREQUAL || id == CBUILTIN_ISLESSEQUAL ? TAPE_CC_AE :
                                   id == CBUILTIN_ISLESSGREATER ? TAPE_CC_NE : TAPE_CC_P;
        result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_FLAGS, .reg = (uint8_t)condition };
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The machine's (#4253): __builtin_thread_pointer (fs:0's word, the thread control block's own address on x86-64),
// __builtin_frame_address and __builtin_return_address of level 0 (rbp, and the word above the saved one: every
// function the path makes keeps rbp as its frame's), and __builtin_debugtrap (int3, after which the code goes on). A
// caller's frame, a level above 0, leaves: the full pipeline doesn't make it ("unsupported"). Clang wants the level as
// an integer constant expression (`ice`, the call's scan: tape_cc_ice_scan, #4252), which a folded `(0, 0)` isn't, and
// the frame's address is no constant of a static initializer: both leave.

static TapeValue tape_cc_builtin_machine(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc, uint32_t ice)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const bool level_taken = argc == 1u && args[0].kind == TAPE_VALUE_IMM && tape_class_in(tape_cc_decay(cc, args), BUSTER_TAPE_CLASSES_INTEGER) &&
                             args[0].imm == 0 && (ice & 1u) != 0 && cc->constant == 0;
    if (id == TAPE_BUILTIN_LATE_THREAD_POINTER || id == TAPE_BUILTIN_LATE_DEBUGTRAP ? argc != 0u : !level_taken)
    {
        tape_cc_bail(cc, "a machine builtin's arguments the path doesn't take");
    }
    else if (id == TAPE_BUILTIN_LATE_DEBUGTRAP)
    {
        tape_x_byte(cc, 0xcc);
    }
    else
    {
        const uint32_t reg = tape_cc_gp_alloc(cc);
        if (id == TAPE_BUILTIN_LATE_THREAD_POINTER)
        {
            // mov reg, fs:[0]
            uint8_t* const p = cc->cp;
            p[0] = 0x64;
            p[1] = (uint8_t)(0x48u | ((reg >> 3) << 2));
            p[2] = 0x8b;
            p[3] = (uint8_t)(((reg & 7u) << 3) | 4u);
            p[4] = 0x25;
            memset(p + 5, 0, 4);
            cc->cp = p + 9;
        }
        else
        {
            // mov reg, rbp; or the return address, above the saved rbp.
            if (id == CBUILTIN_RETURN_ADDRESS)
            {
                tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, reg, TAPE_RBP, 8);
            }
            else
            {
                tape_x_rr(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RBP, reg);
            }
        }
        args[0].kind = TAPE_VALUE_VOID;
        result = (TapeValue){ .type = BUSTER_TAPE_T_VOID + 1u, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
    }
    return result;
}

// __builtin_unpredictable (#4252): clang's `long __builtin_unpredictable(long)`, const, its operand's value as a long,
// whose hint is a branch's the path doesn't take. A pointer, or anything but one arithmetic value, is clang's error
// (-Wint-conversion's). It is no constant even of a constant (clang doesn't evaluate it: `_Static_assert` of it, or a
// static initializer, is its error), so its value goes through a register and a constant expression leaves.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_unpredictable(TapeCC* cc, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const uint32_t cls = argc == 1u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
    if (argc != 1u || !tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR) || cls == TAPE_CLASS_PTR)
    {
        tape_cc_bail(cc, "__builtin_unpredictable of other than one arithmetic value");
    }
    else if (cc->constant != 0)
    {
        tape_cc_bail(cc, "__builtin_unpredictable in a constant expression, which clang doesn't evaluate");
    }
    else
    {
        if (args->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, args);
        }
        tape_cc_convert(cc, args, cls, BUSTER_TAPE_T_LONG);
        tape_cc_arith_reg(cc, args, TAPE_CLASS_I64, TAPE_CLASS_I64);
        result = args[0];
        result.type = BUSTER_TAPE_T_LONG;
        result.flags = 0;
        args[0].kind = TAPE_VALUE_VOID;
    }
    return result;
}

static void tape_cc_popcount(TapeCC* cc, uint32_t reg, bool wide);

// The bits of each byte of a register (its 32 or 64 bits) reversed: its nibbles, its bit pairs and its bits swapped,
// each swap the bits under the mask (0x0f.., 0x33.., 0x55..) moved up and those above it moved down, or'd (bitreverse's
// and c_tape_stdbit.c's bitreverseg's, after their bytes' reversal).
static void tape_cc_bits_in_bytes_reversed(TapeCC* cc, uint32_t reg, bool wide)
{
    const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
    static const uint64_t masks[3] = { UINT64_C(0x0f0f0f0f0f0f0f0f), UINT64_C(0x3333333333333333), UINT64_C(0x5555555555555555) };
    static const uint8_t shifts[3] = { 4, 2, 1 };
    const uint32_t t = tape_cc_gp_alloc(cc);
    for (uint32_t step = 0; step < 3u; step += 1)
    {
        // t = x >> k & m; x = (x & m) << k | t
        tape_x_mov_ri(cc, TAPE_R11, wide ? (int64_t)masks[step] : (int64_t)(uint32_t)masks[step], false);
        tape_x_rr(cc, 0x8b | w, t, reg);
        tape_x_rr(cc, 0xc1 | w, 5, t);
        tape_x_imm8(cc, shifts[step]);
        tape_x_rr(cc, 0x23 | w, t, TAPE_R11);
        tape_x_rr(cc, 0x23 | w, reg, TAPE_R11);
        tape_x_rr(cc, 0xc1 | w, 4, reg);
        tape_x_imm8(cc, shifts[step]);
        tape_x_rr(cc, 0x0b | w, reg, t);
    }
    cc->gp_free |= (1u << t) & BUSTER_TAPE_GP_TEMPS;
}

// __builtin_bitreverse8, 16, 32 and 64 (#4252: c_check_builtin_bits.c's wide folds, in main_unit_checker.c,
// main_unit_backend.c and c_checker_benchmark.c), of an integer converted to the builtin's unsigned char, short, int or
// long, whose type the result has, as clang's. A constant's is a constant, as clang folds it; a value's is its bytes
// reversed (bswap, rol of 8 for 16 bits), then its nibbles, its bit pairs and its bits swapped within each byte: each
// swap the value's bits under the mask (0x0f.., 0x33.., 0x55..) moved up and those above it moved down, or'd.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_bitreverse(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const uint32_t width = id == CBUILTIN_BITREVERSE8 ? 8u : id == CBUILTIN_BITREVERSE16 ? 16u : id == CBUILTIN_BITREVERSE32 ? 32u : 64u;
    const uint32_t type = width == 8u ? BUSTER_TAPE_TYPE(TAPE_BASIC_UCHAR) : width == 16u ? BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT) : width == 32u ? BUSTER_TAPE_T_UINT : BUSTER_TAPE_T_ULONG;
    const uint32_t cls = argc == 1u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
    if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
    {
        tape_cc_bail(cc, "a bit builtin of a value that isn't an integer");
    }
    else if (args->kind == TAPE_VALUE_IMM)
    {
        const uint64_t reversed = __builtin_bitreverse64((uint64_t)args->imm) >> (64u - width);
        result = (TapeValue){ .type = type, .kind = TAPE_VALUE_IMM, .imm = (int64_t)reversed };
        args[0].kind = TAPE_VALUE_VOID;
    }
    else
    {
        const bool wide = width == 64u;
        tape_cc_convert(cc, args, cls, type);
        tape_cc_arith_reg(cc, args, tape_cc_class(cc, type), wide ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
        const uint32_t reg = args->reg;
        if (width == 16u)
        {
            // rol $8 of the low word, and its zero extension.
            tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_66, 0, reg);
            tape_x_imm8(cc, 8);
            tape_x_rr(cc, 0xb7 | BUSTER_TAPE_X_0F, reg, reg);
        }
        else if (width != 8u)
        {
            // bswap reg: 0F C8+r.
            uint8_t* p = cc->cp;
            const uint32_t rex = 0x40u | (wide ? 8u : 0u) | (reg >> 3);
            p[0] = (uint8_t)rex;
            p += rex != 0x40u;
            p[0] = 0x0f;
            p[1] = (uint8_t)(0xc8u | (reg & 7u));
            cc->cp = p + 2;
        }
        tape_cc_bits_in_bytes_reversed(cc, reg, wide);
        result = args[0];
        result.type = type;
        result.flags = 0;
        args[0].kind = TAPE_VALUE_VOID;
    }
    return result;
}

// __builtin_ffs, ffsl, ffsll, parity, parityl and parityll (#4252: c_builtin_test.c's), of an integer converted to the
// builtin's int or long. A constant's is a constant, as clang folds it (a _Static_assert's too, ffs's of 0 included);
// a value's is ffs's bsf, -1 where the value is 0 (cmovz, the flags bsf set), plus 1; parity's population count's low
// bit (popcnt where the function's target has it, as __builtin_popcount's).
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_bits(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const bool wide = id == CBUILTIN_FFSL || id == CBUILTIN_FFSLL || id == CBUILTIN_PARITYL || id == CBUILTIN_PARITYLL;
    const bool ffs = id == CBUILTIN_FFS || id == CBUILTIN_FFSL || id == CBUILTIN_FFSLL;
    const uint32_t cls = argc == 1u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
    if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
    {
        tape_cc_bail(cc, "a bit builtin of a value that isn't an integer");
    }
    else if (args->kind == TAPE_VALUE_IMM)
    {
        const uint64_t value = (uint64_t)args->imm & (wide ? UINT64_MAX : UINT64_C(0xffffffff));
        const int64_t bits = ffs ? (value == 0 ? 0 : (int64_t)__builtin_ctzll(value) + 1) : (int64_t)(__builtin_popcountll(value) & 1);
        result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = bits };
        args[0].kind = TAPE_VALUE_VOID;
    }
    else
    {
        tape_cc_arith_reg(cc, args, cls, wide ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
        const uint32_t reg = args->reg;
        if (ffs)
        {
            const uint32_t minus_one = tape_cc_gp_alloc(cc);
            tape_x_rr(cc, 0xbc | BUSTER_TAPE_X_0F | (wide ? BUSTER_TAPE_X_W : 0u), reg, reg);
            tape_x_mov_ri(cc, minus_one, -1, true);
            tape_x_rr(cc, 0x44 | BUSTER_TAPE_X_0F, reg, minus_one);
            tape_x_alu_ri(cc, TAPE_ALU_ADD, reg, 1, false);
            cc->gp_free |= (1u << minus_one) & BUSTER_TAPE_GP_TEMPS;
        }
        else
        {
            if (cc->function_popcnt)
            {
                tape_x_rr(cc, 0xb8 | BUSTER_TAPE_X_F3 | BUSTER_TAPE_X_0F | (wide ? BUSTER_TAPE_X_W : 0u), reg, reg);
            }
            else
            {
                tape_cc_popcount(cc, reg, wide);
            }
            tape_x_alu_ri(cc, TAPE_ALU_AND, reg, 1, false);
        }
        result = args[0];
        result.type = BUSTER_TAPE_T_INT;
        result.flags = 0;
        args[0].kind = TAPE_VALUE_VOID;
    }
    return result;
}

// __builtin_ia32_monitorx(const void*, unsigned, unsigned) and __builtin_ia32_mwaitx(unsigned, unsigned, unsigned)
// (#4252): mwaitxintrin.h's _mm_monitorx and _mm_mwaitx, which lane.c's wait calls where the target has MWAITX (AMD's,
// __MWAITX__). A function whose features lack it is clang's error (err_builtin_needs_feature); its own target attribute's
// features past the entry's 16 bits are asked again (tape_cc_target_answer). Each argument is against its parameter as a
// call's is. monitorx takes the address in rax, the extensions in ecx and the hints in edx; mwaitx the extensions in ecx,
// the hints in eax and the timer in ebx, which may be a home: the timer goes to r11 and an exchange either side puts it
// in ebx and the home back, where clang saves and restores rbx.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_mwaitx(TapeCC* cc, uint32_t leaf, TapeValue* args, uint32_t argc)
{
    static const uint8_t registers[2][3] = {
        { TAPE_RAX, TAPE_RCX, TAPE_RDX },
        { TAPE_RCX, TAPE_RAX, TAPE_R11 },
    };
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const bool monitor = leaf == TAPE_LEAF_MONITORX;
    const uint8_t* const regs = registers[monitor ? 0 : 1];
    const uint32_t string = (cc->function_target & BUSTER_TAPE_TARGET_ATTRIBUTE) != 0 ? (uint32_t)(cc->function_target >> 32) : 0u;
    uint32_t from[3] = { TAPE_CLASS_VOID, TAPE_CLASS_VOID, TAPE_CLASS_VOID };
    if (argc != 3u)
    {
        tape_cc_bail(cc, "an x86 builtin's argument count");
    }
    else if ((tape_cc_target_answer(cc, string) & BUSTER_C_TAPE_FEATURE_MWAITX) == 0)
    {
        tape_cc_bail(cc, "code the function's target features don't allow (a vector's instructions or convention, an x86 builtin)");
    }
    for (uint32_t i = 0; i < argc && cc->bail == NULL; i += 1)
    {
        TapeValue* const arg = args + i;
        from[i] = tape_cc_decay(cc, arg);
        if (arg->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, arg);
        }
        if (monitor && i == 0u)
        {
            const uint32_t to_type = tape_cc_pointer_to(cc, BUSTER_TAPE_T_VOID | BUSTER_TAPE_TYPE_CONST);
            if (from[i] != TAPE_CLASS_PTR)
            {
                tape_cc_bail(cc, "an x86 builtin's argument that isn't a pointer, for a pointer's parameter");
            }
            else if (BUSTER_TAPE_POINTERS_DIFFER(arg->type, to_type, from[i]))
            {
                tape_cc_qualifier_check(cc, arg, to_type);
            }
        }
        else if (!tape_class_in(from[i], BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_bail(cc, "an x86 builtin's argument that isn't an integer, for an integer's parameter");
        }
        else if (BUSTER_TAPE_TYPES_DIFFER(arg->type, BUSTER_TAPE_T_UINT))
        {
            if (BUSTER_TAPE_CONVERSION_TARGET(from[i], TAPE_CLASS_U32) && BUSTER_TAPE_CONVERSION_SUSPECT(arg, from[i], TAPE_CLASS_U32, 0u))
            {
                tape_cc_conversion_check(cc, arg, BUSTER_TAPE_T_UINT, 0u, BUSTER_TAPE_GATE_EVALUATED);
            }
            if (BUSTER_TAPE_ENUMS_DIFFER(arg->type, BUSTER_TAPE_T_UINT))
            {
                tape_cc_enum_conversion(cc, arg->type, BUSTER_TAPE_T_UINT);
            }
        }
    }
    if (cc->bail == NULL)
    {
        // Every register the instruction reads is taken first, so that no argument is left in one another's load
        // writes; r11 is no value's, and is loaded last.
        for (uint32_t i = 0; i < 3u; i += 1)
        {
            if (regs[i] != TAPE_R11)
            {
                tape_cc_gp_evict(cc, regs[i]);
                tape_cc_gp_take(cc, regs[i]);
            }
        }
        for (uint32_t i = 0; i < 3u; i += 1)
        {
            tape_cc_load_into(cc, args + i, from[i], monitor && i == 0u ? TAPE_CLASS_U64 : TAPE_CLASS_U32, regs[i]);
            args[i].kind = TAPE_VALUE_VOID;
        }
        if (!monitor)
        {
            tape_x_rr(cc, 0x87 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBX);
        }
        tape_x_byte(cc, 0x0f);
        tape_x_byte(cc, 0x01);
        tape_x_byte(cc, monitor ? 0xfau : 0xfbu);
        if (!monitor)
        {
            tape_x_rr(cc, 0x87 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBX);
        }
        for (uint32_t i = 0; i < 3u; i += 1)
        {
            cc->gp_free |= regs[i] != TAPE_R11 ? 1u << regs[i] : 0u;
        }
    }
    return result;
}

// A call of a builtin bound here (tape_cc_builtin): `id` its catalog identity.
// A leaf's call (#4252): its argument against its prototype as a call's is against its parameter, then its
// instruction, as clang's code for the builtin computes it on any x86-64:
//   pause, lfence, mfence, sfence      the instruction
//   stmxcsr, ldmxcsr                   of a slot of the frame, the control word's value there
//   clflush                            of the line at the pointer
//   rdtsc, rdpmc                       edx:eax as one value in rax (rdpmc's counter in ecx)
//   lzcnt, tzcnt                       the count from bsr or bsf, and the width for 0 (clang lowers them to llvm.ctlz and
//                                      llvm.cttz with a defined zero): 2 * width - 1 in the register where bsr found no
//                                      bit, then its xor with width - 1 (the highest bit's index gives the count, and
//                                      2 * width - 1 the width); bsf's, the width itself. A unit that includes the
//                                      intrinsic headers has tzcnt bound to c_tape_vector.c's TAPE_VB_TZCNT_* first;
//                                      one that doesn't, here.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_leaf(TapeCC* cc, uint32_t leaf, TapeValue* args, uint32_t argc)
{
    BUSTER_TAPE_STREAM_REFUSE(cc, "an x86 builtin of one instruction (c_tape_builtins.c)");
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const TapeLeafInfo* const info = tape_leaf_infos + leaf;
    const uint32_t count = info->param != 0 || info->pointer ? 1u : 0u;
    uint32_t from = TAPE_CLASS_VOID;
    if (cc->constant != 0)
    {
        tape_cc_bail(cc, "an x86 builtin in a constant expression");
    }
    else if (leaf == TAPE_LEAF_PREFETCH)
    {
        tape_cc_bail(cc, "a call of _mm_prefetch's function, and not of its header's macro");
    }
    else if (leaf == TAPE_LEAF_MONITORX || leaf == TAPE_LEAF_MWAITX)
    {
        result = tape_cc_builtin_mwaitx(cc, leaf, args, argc);
    }
    else if (info->pure && argc == 1u && (args->kind == TAPE_VALUE_IMM || (args->flags & BUSTER_TAPE_VALUE_KNOWN) != 0))
    {
        // clang evaluates lzcnt and tzcnt of a constant (constexpr builtins) and may warn of the count it gets
        // (-Wconstant-conversion), which the path, counting at run time, can't do.
        tape_cc_bail(cc, "a count of zeros of a constant, which clang folds");
    }
    else if (argc != count)
    {
        tape_cc_bail(cc, "an x86 builtin's argument count");
    }
    else if (count != 0)
    {
        from = tape_cc_decay(cc, args);
        if (args->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, args);
        }
        if (info->pointer)
        {
            const uint32_t to_type = tape_cc_pointer_to(cc, BUSTER_TAPE_T_VOID | BUSTER_TAPE_TYPE_CONST);
            if (from != TAPE_CLASS_PTR)
            {
                tape_cc_bail(cc, "an x86 builtin's argument that isn't a pointer, for a pointer's parameter");
            }
            else if (BUSTER_TAPE_POINTERS_DIFFER(args->type, to_type, from))
            {
                tape_cc_qualifier_check(cc, args, to_type);
            }
        }
        else if (!tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_bail(cc, "an x86 builtin's argument that isn't an integer, for an integer's parameter");
        }
        else if (BUSTER_TAPE_TYPES_DIFFER(args->type, info->param))
        {
            const uint32_t to = tape_cc_class(cc, info->param);
            if (BUSTER_TAPE_CONVERSION_TARGET(from, to) && BUSTER_TAPE_CONVERSION_SUSPECT(args, from, to, 0u))
            {
                tape_cc_conversion_check(cc, args, info->param, 0u, BUSTER_TAPE_GATE_EVALUATED);
            }
            if (BUSTER_TAPE_ENUMS_DIFFER(args->type, info->param))
            {
                tape_cc_enum_conversion(cc, args->type, info->param);
            }
        }
    }
    if (cc->bail == NULL && leaf != TAPE_LEAF_MONITORX && leaf != TAPE_LEAF_MWAITX)
    {
        switch (leaf)
        {
            case TAPE_LEAF_PAUSE:
                tape_x_byte(cc, 0xf3);
                tape_x_byte(cc, 0x90);
                break;
            case TAPE_LEAF_LFENCE:
            case TAPE_LEAF_MFENCE:
            case TAPE_LEAF_SFENCE:
                tape_x_byte(cc, 0x0f);
                tape_x_byte(cc, 0xae);
                tape_x_byte(cc, leaf == TAPE_LEAF_LFENCE ? 0xe8u : leaf == TAPE_LEAF_MFENCE ? 0xf0u : 0xf8u);
                break;
            case TAPE_LEAF_GETCSR:
            {
                const int32_t slot = tape_cc_temp_slot(cc, 4, 4);
                tape_x_rb(cc, 0xae | BUSTER_TAPE_X_0F, 3, TAPE_RBP, slot);
                result = (TapeValue){ .type = info->result, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
                break;
            }
            case TAPE_LEAF_SETCSR:
            {
                const int32_t slot = tape_cc_temp_slot(cc, 4, 4);
                tape_cc_load_into(cc, args, from, TAPE_CLASS_U32, TAPE_R11);
                args->kind = TAPE_VALUE_VOID;
                tape_x_rb(cc, 0x89, TAPE_R11, TAPE_RBP, slot);
                tape_x_rb(cc, 0xae | BUSTER_TAPE_X_0F, 2, TAPE_RBP, slot);
                break;
            }
            case TAPE_LEAF_CLFLUSH:
                tape_cc_load_into(cc, args, from, TAPE_CLASS_U64, TAPE_R11);
                args->kind = TAPE_VALUE_VOID;
                tape_x_rb(cc, 0xae | BUSTER_TAPE_X_0F, 7, TAPE_R11, 0);
                break;
            case TAPE_LEAF_RDTSC:
            case TAPE_LEAF_RDPMC:
                // rax and rdx are the instruction's, and rcx the counter's: each taken as it is evicted.
                tape_cc_gp_evict(cc, TAPE_RAX);
                tape_cc_gp_take(cc, TAPE_RAX);
                tape_cc_gp_evict(cc, TAPE_RDX);
                tape_cc_gp_take(cc, TAPE_RDX);
                if (leaf == TAPE_LEAF_RDPMC)
                {
                    tape_cc_gp_evict(cc, TAPE_RCX);
                    tape_cc_gp_take(cc, TAPE_RCX);
                    tape_cc_load_into(cc, args, from, TAPE_CLASS_I32, TAPE_RCX);
                    args->kind = TAPE_VALUE_VOID;
                }
                tape_x_byte(cc, 0x0f);
                tape_x_byte(cc, leaf == TAPE_LEAF_RDTSC ? 0x31u : 0x33u);
                tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, TAPE_RDX);
                tape_x_imm8(cc, 32);
                tape_x_rr(cc, 0x09 | BUSTER_TAPE_X_W, TAPE_RDX, TAPE_RAX);
                cc->gp_free |= (1u << TAPE_RDX) | (leaf == TAPE_LEAF_RDPMC ? 1u << TAPE_RCX : 0u);
                result = (TapeValue){ .type = info->result, .kind = TAPE_VALUE_REG, .reg = TAPE_RAX };
                break;
            default:
            {
                const bool wide = leaf == TAPE_LEAF_LZCNT64 || leaf == TAPE_LEAF_TZCNT64;
                const bool leading = leaf == TAPE_LEAF_LZCNT32 || leaf == TAPE_LEAF_LZCNT64;
                const uint32_t width = wide ? 64u : 32u;
                const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
                tape_cc_load_into(cc, args, from, wide ? TAPE_CLASS_U64 : TAPE_CLASS_U32, TAPE_R11);
                args->kind = TAPE_VALUE_VOID;
                const uint32_t reg = tape_cc_gp_alloc(cc);
                tape_x_rr(cc, (leading ? 0xbdu : 0xbcu) | BUSTER_TAPE_X_0F | w, reg, TAPE_R11);
                tape_x_mov_ri(cc, TAPE_R11, leading ? (int64_t)(2u * width - 1u) : (int64_t)width, true);
                tape_x_rr(cc, 0x44 | BUSTER_TAPE_X_0F | w, reg, TAPE_R11);
                if (leading)
                {
                    tape_x_alu_ri(cc, TAPE_ALU_XOR, reg, (int32_t)(width - 1u), wide);
                }
                result = (TapeValue){ .type = info->result, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
                break;
            }
        }
    }
    return result;
}

static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_elementwise(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc);
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_nontemporal(TapeCC* cc, TapeValue* args, uint32_t argc);
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_reduce(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc);

// __builtin_clrsb, clrsbl and clrsbll (#4252): the bits after the sign bit that equal it, clang's
// ctlz(x < 0 ? ~x : x) - 1 of an int, a long or a long long, computed as bsr((x ^ (x >> (w - 1))) << 1 | 1) ^ (w - 1),
// whose operand is never zero. The argument is an integer of the parameter's width and sign (any other converts, which
// clang may warn of); a constant one, which clang folds (a value its warnings may look at), leaves.
static TapeValue tape_cc_builtin_clrsb(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    const bool wide = id != CBUILTIN_CLRSB;
    const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
    const uint32_t cls = argc == 1u ? tape_cc_decay(cc, args) : TAPE_CLASS_VOID;
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    if (argc != 1u || cls != (wide ? TAPE_CLASS_I64 : TAPE_CLASS_I32))
    {
        tape_cc_bail(cc, "a clrsb builtin of something but an integer of its parameter's width and sign");
    }
    else if (cc->constant != 0 || args->kind == TAPE_VALUE_IMM || (args->flags & BUSTER_TAPE_VALUE_KNOWN) != 0)
    {
        tape_cc_bail(cc, "a count of sign bits of a constant, which clang folds");
    }
    else
    {
        tape_cc_arith_reg(cc, args, cls, cls);
        const uint32_t reg = args->reg;
        tape_x_rr(cc, 0x8b | w, TAPE_R11, reg);
        tape_x_rr(cc, 0xc1 | w, 7, TAPE_R11);
        tape_x_imm8(cc, wide ? 63 : 31);
        tape_x_rr(cc, 0x33 | w, reg, TAPE_R11);
        tape_x_rr(cc, 0xd1 | w, 4, reg);
        tape_x_alu_ri(cc, TAPE_ALU_OR, reg, 1, wide);
        tape_x_rr(cc, 0xbd | BUSTER_TAPE_X_0F | w, reg, reg);
        tape_x_alu_ri(cc, TAPE_ALU_XOR, reg, wide ? 63 : 31, false);
        result = args[0];
        result.type = BUSTER_TAPE_T_INT;
        result.flags = 0;
        args[0].kind = TAPE_VALUE_VOID;
    }
    return result;
}

// __builtin_cpu_supports's names (c_builtin_cpu.inc, the full pipeline's table, #148): each feature's word of libgcc's
// CPU model (compiler-rt's too) and its bit.
typedef struct TapeCpuFeature TapeCpuFeature;
struct TapeCpuFeature
{
    const char* name;
    uint8_t word;
    uint8_t bit;
};

static const TapeCpuFeature tape_cpu_features[] = {
#define BUSTER_CBUILTIN_CPU_FEATURE(name, word, bit) { name, word, bit },
#define BUSTER_CBUILTIN_CPU_NAME(name, field, value)
#include "c_builtin_cpu.inc"
#undef BUSTER_CBUILTIN_CPU_NAME
#undef BUSTER_CBUILTIN_CPU_FEATURE
};

// __builtin_cpu_supports("feature") (#4252; c_tape_test.c's check of the host's popcnt): whether libgcc's CPU model has
// the feature, a bool, as clang's code tests it: the model's word ANDed with the feature's bit and compared with it, word
// 0 __cpu_model.features[0] (at __cpu_model + 12) and words 1 to 3 __cpu_features2's, each object reached directly
// (R_X86_64_PC32), as clang's dso_local runtime variables and the full pipeline's are. The symbols are made as the
// 128-bit division's helpers are (tape_cc_wide_divide), from their first use, no name of the unit's. The argument is
// string literals, in parentheses or none, as `spelled` says (tape_cc_literal_scan's answer as the call opened: clang
// tests the spelling past parentheses, IgnoreParenImpCasts, not the value, which `*&"popcnt"` shares); anything else is
// clang's error, as is a call in a constant expression, and a name clang doesn't know its warning of no option
// ("invalid cpu feature string", a false call): they leave.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_cpu_supports(TapeCC* cc, TapeValue* args, uint32_t argc, uint32_t spelled)
{
    static const char* const names[2] = { "__cpu_model", "__cpu_features2" };
    TapeCompiled* const compiled = cc->compiled;
    TapeValue result = { .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_IMM };
    const TapeValue* const v = args;
    // One argument spelled as literals without a prefix (tape_cc_literal_scan, as the call opened) is their array of
    // plain chars in the strings section, whose bytes are read: the section is tested, though the scan leaves no other.
    // (`()` scans as spelled, and its args[0] is a slot an earlier value left: the count comes first.)
    const bool literal = spelled != 0 && argc == 1u && v->sym == compiled->section_syms[TAPE_SECTION_STRINGS];
    const uint32_t length = literal ? cc->types[v->type >> BUSTER_TAPE_TYPE_SHIFT].count - 1u : 0u;
    const uint8_t* const text = literal ? compiled->sections[TAPE_SECTION_STRINGS].bytes + v->disp : NULL;
    uint32_t found = UINT32_MAX;
    for (uint32_t i = 0; i < sizeof(tape_cpu_features) / sizeof(tape_cpu_features[0]) && literal && found == UINT32_MAX; i += 1)
    {
        found = strlen(tape_cpu_features[i].name) == length && memcmp(tape_cpu_features[i].name, text, length) == 0 ? i : UINT32_MAX;
    }
    // (A constant expression first: its scan may have met the window's end, outside a function's body.)
    if (cc->constant != 0)
    {
        tape_cc_bail(cc, "a __builtin_cpu_supports in a constant expression");
    }
    else if (!literal)
    {
        tape_cc_bail(cc, "a __builtin_cpu_supports of something but a string literal");
    }
    else if (found == UINT32_MAX)
    {
        tape_cc_bail(cc, "a __builtin_cpu_supports of a feature clang doesn't know (its warning of no option)");
    }
    else
    {
        const uint32_t word = tape_cpu_features[found].word;
        const uint32_t which = word != 0 ? 1u : 0u;
        if (cc->cpu_model_syms[which] == 0)
        {
            const uint32_t name = tape_object_name(compiled, names[which], (uint32_t)strlen(names[which]));
            const uint32_t sym = name != 0 ? tape_object_symbol(compiled, 0, BUSTER_TAPE_T_UINT, 0) : 0u;
            if (sym != 0)
            {
                compiled->syms[sym].name = name;
            }
            cc->cpu_model_syms[which] = sym;
        }
        const uint32_t sym = cc->cpu_model_syms[which];
        if (sym == 0)
        {
            tape_cc_bail(cc, "the symbol table is full");
        }
        else
        {
            // mov word, [rip + model]; and word, bit; xor truth, truth; cmp word, bit; sete truth.
            const int32_t mask = (int32_t)(UINT32_C(1) << tape_cpu_features[found].bit);
            const uint32_t reg = tape_cc_gp_alloc(cc);
            const uint32_t truth = tape_cc_gp_alloc(cc);
            tape_x_global(cc, 0x8b, reg, sym, (word != 0 ? (int64_t)(word - 1u) * 4 : 12) - 4, R_X86_64_PC32);
            tape_x_alu_ri(cc, TAPE_ALU_AND, reg, mask, false);
            tape_x_rr(cc, 0x31, truth, truth);
            tape_x_alu_ri(cc, TAPE_ALU_CMP, reg, mask, false);
            tape_x_setcc(cc, TAPE_CC_E, truth);
            cc->gp_free |= 1u << reg;
            args[0].kind = TAPE_VALUE_VOID;
            result = (TapeValue){ .type = BUSTER_TAPE_T_BOOL, .kind = TAPE_VALUE_REG, .reg = (uint8_t)truth };
        }
    }
    return result;
}

static TapeValue tape_cc_builtin_dump_struct(TapeCC* cc, TapeValue* args, uint32_t argc, uint32_t scan);
static TapeValue tape_cc_builtin_atomic(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc);
static TapeValue tape_cc_builtin_stdbit(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc);

// __builtin_flt_rounds (#4252: c_builtin_rounds_helper_test.c's, in main_unit_backend.c): the x87 control word's
// rounding field, rc, as FLT_ROUNDS numbers it (0 toward zero, 1 nearest, 2 up, 3 down), as clang's llvm.get.rounding
// reads it on x86 (fnstcw; its (45 >> 2rc) & 3): here x = (rc + 1) & 3, then x ^ (x >> 1), which maps 0, 1, 2 and 3 to
// 1, 3, 2 and 0 as that does, with no shift by cl.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_flt_rounds(TapeCC* cc, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    if (argc != 0)
    {
        tape_cc_bail(cc, "__builtin_flt_rounds with an argument");
    }
    else
    {
        const int32_t slot = tape_cc_temp_slot(cc, 2, 2);
        const uint32_t reg = tape_cc_gp_alloc(cc);
        // fnstcw [rbp + slot]; movzx reg, word [rbp + slot]; shr reg, 10; inc reg; and reg, 3; mov r11, reg; shr r11, 1;
        // xor reg, r11.
        tape_x_rb(cc, 0xd9, 7, TAPE_RBP, slot);
        tape_x_rb(cc, 0xb7 | BUSTER_TAPE_X_0F, reg, TAPE_RBP, slot);
        tape_x_rr(cc, 0xc1, 5u, reg);
        tape_x_imm8(cc, 10);
        tape_x_alu_ri(cc, TAPE_ALU_ADD, reg, 1, false);
        tape_x_alu_ri(cc, TAPE_ALU_AND, reg, 3, false);
        tape_x_rr(cc, 0x8b, TAPE_R11, reg);
        tape_x_rr(cc, 0xd1, 5u, TAPE_R11);
        tape_x_rr(cc, 0x33, reg, TAPE_R11);
        result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
    }
    return result;
}
static bool tape_cc_string_literal(const TapeCC* cc, const TapeValue* v);
static bool tape_nan_payload(const uint8_t* text, uint32_t length, unsigned __int128* payload);
static void tape_cc_f128_constant(TapeCC* cc, TapeValue* v, __float128 value);

// The NaNs and infinities of _Float16 and __float128 (#4252: c_check_builtin_float_test.c's, in
// main_unit_check_builtins.c): constants, a NaN's payload its string literal's (tape_nan_payload), as clang folds them;
// its bits APFloat's makeNaN's: the payload below the significand's top, then the quiet bit set, or cleared with the
// bit below it set where nothing else is (a signaling one's). A _Float16's is its type's constant (TAPE_CLASS_HALF,
// its bits); a __float128's a pool entry.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_nan_wide(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    const bool half = id == CBUILTIN_NANF16 || id == CBUILTIN_NANSF16 || id == CBUILTIN_INFF16 || id == CBUILTIN_HUGE_VALF16;
    const bool infinity = id == CBUILTIN_INFF16 || id == CBUILTIN_HUGE_VALF16 || id == CBUILTIN_INFF128 || id == CBUILTIN_HUGE_VALF128;
    const bool signaling = id == CBUILTIN_NANSF16 || id == CBUILTIN_NANSF128;
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    unsigned __int128 payload = 0;
    if (infinity && argc != 0)
    {
        tape_cc_bail(cc, "an infinity's builtin with an argument");
    }
    else if (!infinity && (argc != 1u || !tape_cc_string_literal(cc, args)))
    {
        tape_cc_bail(cc, "a NaN builtin whose payload isn't a string literal: a call at run time");
    }
    else if (!infinity &&
             !tape_nan_payload(cc->compiled->sections[TAPE_SECTION_STRINGS].bytes + args[0].disp, cc->types[args[0].type >> BUSTER_TAPE_TYPE_SHIFT].count - 1u, &payload))
    {
        tape_cc_bail(cc, "a NaN builtin whose payload string clang doesn't read: a call at run time");
    }
    else if (half)
    {
        // 5 exponent bits, 10 of significand: the quiet bit 9.
        uint32_t significand = (uint32_t)payload & 0x3ffu;
        significand = signaling ? (significand & 0x1ffu) : (significand | 0x200u);
        significand = signaling && significand == 0 ? 0x100u : significand;
        result = (TapeValue){ .type = tape_cc_half_type(cc, false), .kind = TAPE_VALUE_IMM, .imm = (int64_t)(0x7c00u | (infinity ? 0u : significand)) };
    }
    else
    {
        // 15 exponent bits, 112 of significand: the quiet bit 111.
        const unsigned __int128 field = ((unsigned __int128)1 << 112) - 1u;
        const unsigned __int128 quiet = (unsigned __int128)1 << 111;
        unsigned __int128 significand = payload & field;
        significand = signaling ? (significand & ~quiet) : (significand | quiet);
        significand = signaling && significand == 0 ? (unsigned __int128)1 << 110 : significand;
        const unsigned __int128 bits = ((unsigned __int128)0x7fff << 112) | (infinity ? 0u : significand);
        __float128 value = 0;
        memcpy(&value, &bits, sizeof(value));
        tape_cc_f128_constant(cc, &result, value);
    }
    if (!infinity && argc == 1u)
    {
        args[0].kind = TAPE_VALUE_VOID;
    }
    return result;
}
// ---------------------------------------------------------------------------------------------------------------------
// __builtin_addressof and __builtin_clear_padding (#4253).

// __builtin_addressof(e): &e, as the operator takes it, of an lvalue or a function designator. Its operand is
// not evaluated as a value: the argument left the object's place, which tape_cc_address makes a pointer of, to
// the operand's type as written (an array's not decayed). What clang refuses leaves before the full pipeline
// says it: a bit-field's, a register variable's (tape_cc_address's refusals), a vector element's, and what is no
// object (a temporary's place, tape_cc_address's too). A packed member's address is its packed view's, as &'s
// is, and the call's packed check then leaves for its warning where that may print. A void pointer's
// dereference warns (-Wvoid-ptr-dereference) where that may print, and is a void pointer's under -w. Its shape
// is an address's (BUSTER_TAPE_LAST_ADDRESS), as &'s is, where the address is known not null.
static TapeValue tape_cc_builtin_addressof(TapeCC* cc, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    if (argc != 1u)
    {
        tape_cc_bail(cc, "__builtin_addressof without its one argument");
    }
    else
    {
        TapeValue* const v = args;
        if (__builtin_expect((v->flags & BUSTER_TAPE_VALUE_VECTOR_ELEMENT) != 0, 0))
        {
            tape_cc_bail(cc, "the address of a vector element");
        }
        else if (tape_cc_class(cc, v->type) == TAPE_CLASS_VOID && ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0)
        {
            tape_cc_bail_warning(cc, "an object of type void, a void pointer's dereference (-Wvoid-ptr-dereference)");
        }
        if (__builtin_expect((v->flags & (BUSTER_TAPE_VALUE_OWN_CONST | BUSTER_TAPE_VALUE_TEMPORARY)) != 0, 0) &&
            ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0)
        {
            if ((v->flags & BUSTER_TAPE_VALUE_TEMPORARY) != 0)
            {
                tape_cc_bail(cc, "the address of something that isn't an object");
            }
            else if ((tape_cc_own_qualifiers(v->type) & BUSTER_TAPE_QUALIFIER_CONST) == 0)
            {
                tape_cc_bail(cc, "the address of a pointer that is const itself, but a cast's operand");
            }
        }
        const bool element = v->kind == TAPE_VALUE_IND && v->index != 0;
        const bool symbol = v->kind == TAPE_VALUE_GLOBAL || v->kind == TAPE_VALUE_GLOBAL_GOT || (v->kind == TAPE_VALUE_IND && v->sym != 0);
        const bool weak = symbol && (cc->compiled->syms[v->sym].flags & BUSTER_TAPE_SYM_WEAK) != 0;
        if (__builtin_expect(cc->packed_records != 0, 0) && tape_cc_value_same(v, &cc->misaligned))
        {
            (void)tape_cc_address_packed(cc, v);
        }
        tape_cc_address(cc, v);
        result = *v;
        v->kind = TAPE_VALUE_VOID;
        cc->last |= (uint32_t)(!element && !weak) * BUSTER_TAPE_LAST_ADDRESS;
    }
    return result;
}

// __builtin_clear_padding(p): zeroes the padding bits of `*p`, as clang's PaddingClearer finds them: the bits
// no scalar, bit-field or vector of the object holds (an unnamed bit-field's among them, a union's bits none of
// its members holds, a long double's last 48), walked over the record layouts c_tape_types.c made. An array's
// elements are cleared by their element's runs, unrolled or in one loop over their bytes. Its argument is a
// pointer as written (an array as written is clang's error), to a complete type that isn't const, is no
// function and has no flexible or variable array in it: each refusal leaves for the full pipeline's error.
// Past the walk's room (nesting, intervals, stores) the unit leaves as well.

typedef struct TapePaddingBits TapePaddingBits;
struct TapePaddingBits
{
    uint64_t first;
    uint64_t last;
};

typedef struct TapePaddingRun TapePaddingRun;
struct TapePaddingRun
{
    uint32_t offset;    // the byte in the element
    uint32_t count;     // a zero run's bytes; 0, with `mask`, for one byte held in part
    uint32_t mask;      // a partial byte's held bits
};

typedef struct TapePaddingFrame TapePaddingFrame;
struct TapePaddingFrame
{
    uint64_t offset;    // the frame type's first bit in the element
    uint32_t type;
    uint32_t index;     // the next member, or array element, to walk
};

#define BUSTER_TAPE_PADDING_FRAMES 128u
#define BUSTER_TAPE_PADDING_BITS   16384u
#define BUSTER_TAPE_PADDING_STORES 2048u

// The bits a scalar of `cls` holds, as clang's PaddingClearer counts them: a long double's 80 and a complex
// long double's twice that, any other's its size in bits.
static uint64_t tape_cc_padding_occupied(const TapeCC* cc, uint32_t type, uint32_t cls)
{
    const uint64_t bits = cls == TAPE_CLASS_F80 ? 80 : cls == TAPE_CLASS_CF80 ? 160 : (uint64_t)tape_cc_size(cc, type) * 8u;
    return bits;
}

// One more interval [first, last) in `*bits` (grown in the arena past `*capacity`, to the cap), true where it fits.
static bool tape_cc_padding_add(TapeCC* cc, TapePaddingBits** bits, uint32_t* capacity, uint32_t* count, uint64_t first, uint64_t last)
{
    bool ok = true;
    if (last > first && *count == *capacity)
    {
        const uint32_t room = *capacity * 2u;
        TapePaddingBits* const grown = room <= BUSTER_TAPE_PADDING_BITS ? tape_arena_bump(cc->arena, (uint64_t)room * sizeof(**bits), 8u) : NULL;
        ok = grown != NULL;
        if (ok)
        {
            memcpy(grown, *bits, (uint64_t)*count * sizeof(*grown));
            *bits = grown;
            *capacity = room;
        }
    }
    if (ok && last > first)
    {
        (*bits)[*count] = (TapePaddingBits){ .first = first, .last = last };
        *count += 1u;
    }
    return ok;
}

// The occupied bit intervals of one element of `type`, by an explicit stack (no recursion): a scalar's and a
// vector's bits whole (a bool vector's its elements' bits, one each, where its size says so), a bit-field's its
// width at its storage, a record's and union's its members' (an unnamed bit-field is no member, and its bits
// are padding), an array's its elements'. `*bits` the intervals in the arena; the count returned.
static uint32_t tape_cc_padding_walk(TapeCC* cc, uint32_t type, TapePaddingBits** bits)
{
    TapePaddingFrame frames[BUSTER_TAPE_PADDING_FRAMES];
    uint32_t capacity = 128u;
    uint32_t count = 0u;
    uint32_t depth = 1u;
    TapePaddingBits* intervals = tape_arena_bump(cc->arena, (uint64_t)capacity * sizeof(*intervals), 8u);
    frames[0] = (TapePaddingFrame){ .offset = 0, .type = type };
    if (intervals == NULL)
    {
        tape_cc_bail(cc, "a __builtin_clear_padding whose padding the path doesn't walk");
    }
    while (depth != 0 && cc->bail == NULL)
    {
        TapePaddingFrame* const frame = frames + depth - 1u;
        const uint32_t cls = tape_cc_class(cc, frame->type);
        const TapeType* const record = cc->types + (frame->type >> BUSTER_TAPE_TYPE_SHIFT);
        bool walked = true;
        if (tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH))
        {
            walked = tape_cc_padding_add(cc, &intervals, &capacity, &count, frame->offset,
                                         frame->offset + tape_cc_padding_occupied(cc, frame->type, cls));
            depth -= 1u;
        }
        else if (cls == TAPE_CLASS_ARRAY)
        {
            if ((record->flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0 || (record->marks & BUSTER_TAPE_MARK_VARIABLE) != 0)
            {
                tape_cc_bail(cc, "a __builtin_clear_padding of a flexible or variable array");
            }
            else if (frame->index < record->count)
            {
                const uint64_t at = frame->offset + (uint64_t)frame->index * tape_cc_size(cc, record->inner) * 8u;
                frame->index += 1u;
                if (depth == BUSTER_TAPE_PADDING_FRAMES)
                {
                    tape_cc_bail(cc, "a __builtin_clear_padding of a type nested past the path's walk");
                }
                else
                {
                    frames[depth] = (TapePaddingFrame){ .offset = at, .type = record->inner };
                    depth += 1u;
                }
            }
            else
            {
                depth -= 1u;
            }
        }
        else if (cls == TAPE_CLASS_RECORD)
        {
            if (record->kind == TAPE_TYPE_VECTOR)
            {
                const uint32_t element = record->inner;
                const uint64_t bits = tape_cc_class(cc, element) == TAPE_CLASS_BOOL &&
                                              (uint64_t)tape_cc_size(cc, frame->type) != (uint64_t)record->count * tape_cc_size(cc, element)
                                          ? record->count
                                          : (uint64_t)tape_cc_size(cc, frame->type) * 8u;
                walked = tape_cc_padding_add(cc, &intervals, &capacity, &count, frame->offset, frame->offset + bits);
                depth -= 1u;
            }
            else if (frame->index < record->count)
            {
                const TapeMember* const member = cc->members + record->first + frame->index;
                frame->index += 1u;
                if (tape_cc_class(cc, member->type) == TAPE_CLASS_BITFIELD)
                {
                    const TapeType* const field = cc->types + (member->type >> BUSTER_TAPE_TYPE_SHIFT);
                    const uint64_t first = frame->offset + (uint64_t)member->offset * 8u + field->bit_offset;
                    walked = tape_cc_padding_add(cc, &intervals, &capacity, &count, first, first + field->bit_width);
                }
                else if (depth == BUSTER_TAPE_PADDING_FRAMES)
                {
                    tape_cc_bail(cc, "a __builtin_clear_padding of a type nested past the path's walk");
                }
                else
                {
                    frames[depth] = (TapePaddingFrame){ .offset = frame->offset + (uint64_t)member->offset * 8u, .type = member->type };
                    depth += 1u;
                }
            }
            else
            {
                depth -= 1u;
            }
        }
        else
        {
            tape_cc_bail(cc, "a __builtin_clear_padding whose padding the path doesn't walk");
        }
        if (!walked)
        {
            tape_cc_bail(cc, "a __builtin_clear_padding whose padding the path doesn't walk");
        }
    }
    *bits = intervals;
    return count;
}

// The intervals `bits` sorted and merged (overlapping and touching as one) in place, through `spare`: the count.
static uint32_t tape_cc_padding_normalize(TapePaddingBits* bits, TapePaddingBits* spare, uint32_t count)
{
    TapePaddingBits* from = bits;
    TapePaddingBits* to = spare;
    for (uint32_t width = 1; width < count; width *= 2u)
    {
        for (uint32_t left = 0; left < count; left += 2u * width)
        {
            const uint32_t middle = left + width < count ? left + width : count;
            const uint32_t end = middle + width < count ? middle + width : count;
            uint32_t a = left;
            uint32_t b = middle;
            for (uint32_t k = left; k < end; k += 1u)
            {
                const bool take_a = a < middle && (b >= end || from[a].first <= from[b].first);
                to[k] = take_a ? from[a] : from[b];
                a += take_a;
                b += !take_a;
            }
        }
        TapePaddingBits* const swap = from;
        from = to;
        to = swap;
    }
    if (from != bits)
    {
        memcpy(bits, from, (uint64_t)count * sizeof(*bits));
    }
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i += 1u)
    {
        const bool merged = kept != 0 && bits[i].first <= bits[kept - 1u].last;
        if (merged)
        {
            bits[kept - 1u].last = bits[i].last > bits[kept - 1u].last ? bits[i].last : bits[kept - 1u].last;
        }
        else
        {
            bits[kept] = bits[i];
            kept += 1u;
        }
    }
    return kept;
}

// The padding runs of an element of `elem_bits` bits from its merged intervals: zero runs, and the bytes an
// interval holds in part as the mask of their held bits an AND keeps. `*runs` in the arena; the count returned.
static uint32_t tape_cc_padding_entries(TapeCC* cc, const TapePaddingBits* bits, uint32_t count, uint64_t elem_bits, TapePaddingRun** runs)
{
    TapePaddingRun* const made = tape_arena_bump(cc->arena, (uint64_t)(2u * count + 2u) * sizeof(*made), 8u);
    uint32_t entries = 0u;
    uint64_t next = 0u;
    uint32_t pending = UINT32_MAX;
    uint32_t mask = 0u;
    if (made == NULL)
    {
        tape_cc_bail(cc, "a __builtin_clear_padding whose padding the path doesn't walk");
    }
    for (uint32_t i = 0; cc->bail == NULL && i <= count; i += 1u)
    {
        const uint64_t a = i < count ? bits[i].first : elem_bits;
        const uint64_t b = i < count ? bits[i].last : elem_bits;
        const uint64_t byte = a / 8u;
        if (pending != UINT32_MAX && pending < byte)
        {
            if (mask != 0xffu && made != NULL)
            {
                made[entries] = (TapePaddingRun){ .offset = pending, .mask = mask };
                entries += 1u;
            }
            next = pending + 1u;
            pending = UINT32_MAX;
        }
        if (pending == UINT32_MAX && next < byte)
        {
            if (made != NULL)
            {
                made[entries] = (TapePaddingRun){ .offset = (uint32_t)next, .count = (uint32_t)(byte - next) };
                entries += 1u;
            }
            next = byte;
        }
        if (i < count)
        {
            const uint64_t final = (b - 1u) / 8u;
            const uint32_t head = byte == final ? (uint32_t)(((1u << ((b - 1u) % 8u + 1u)) - 1u) & ~((1u << (a % 8u)) - 1u))
                                                : (uint32_t)(0xffu & ~((1u << (a % 8u)) - 1u));
            const uint32_t merged = (pending == byte ? mask : 0u) | head;
            if (byte != final && merged != 0xffu && made != NULL)
            {
                made[entries] = (TapePaddingRun){ .offset = (uint32_t)byte, .mask = merged };
                entries += 1u;
            }
            pending = (uint32_t)final;
            mask = byte == final ? merged : (uint32_t)((1u << ((b - 1u) % 8u + 1u)) - 1u);
            next = final + 1u;
        }
    }
    *runs = made;
    return entries;
}

// The stores one element's runs take, in the chunks tape_cc_padding_store writes them.
static uint32_t tape_cc_padding_stores(const TapePaddingRun* runs, uint32_t count)
{
    uint32_t stores = 0u;
    for (uint32_t i = 0; i < count; i += 1u)
    {
        uint32_t left = runs[i].count;
        stores += left == 0 ? 1u : 0u;
        while (left != 0)
        {
            const uint32_t step = left >= 8u ? 8u : (left >= 4u ? 4u : (left >= 2u ? 2u : 1u));
            stores += 1u;
            left -= step;
        }
    }
    return stores;
}

// One run's stores at [base + index + at + offset] (`index` a register's place, or UINT32_MAX for none), under
// no register the stores themselves want.
static void tape_cc_padding_store(TapeCC* cc, uint32_t base, uint32_t index, const TapePaddingRun* run, uint32_t at)
{
    TapeValue place = { .type = BUSTER_TAPE_T_INT,
                        .kind = TAPE_VALUE_IND,
                        .reg = (uint8_t)base,
                        .index = (uint8_t)(index == UINT32_MAX ? 0u : BUSTER_TAPE_INDEX_PRESENT | index),
                        .disp = (int32_t)(at + run->offset) };
    if (run->count == 0)
    {
        tape_x_alu_mi(cc, TAPE_ALU_AND, &place, (int32_t)run->mask, 1u);
    }
    else
    {
        uint32_t left = run->count;
        while (left != 0)
        {
            const uint32_t step = left >= 8u ? 8u : (left >= 4u ? 4u : (left >= 2u ? 2u : 1u));
            tape_x_mov_mi(cc, &place, 0, step);
            place.disp += (int32_t)step;
            left -= step;
        }
    }
}

static TapeValue tape_cc_builtin_clear_padding(TapeCC* cc, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    if (argc != 1u)
    {
        tape_cc_bail(cc, "__builtin_clear_padding without its one argument");
    }
    else if (tape_cc_class(cc, args->type) != TAPE_CLASS_PTR)
    {
        tape_cc_bail(cc, "__builtin_clear_padding of something that isn't a pointer");
    }
    else
    {
        const uint32_t pointee = tape_cc_pointee(cc, args->type);
        const uint32_t cls = tape_cc_class(cc, pointee);
        const uint32_t size = tape_cc_size(cc, pointee);
        if (cls == TAPE_CLASS_FUNCTION)
        {
            tape_cc_bail(cc, "__builtin_clear_padding of a pointer to a function");
        }
        else if (cls == TAPE_CLASS_VOID || ((cls == TAPE_CLASS_RECORD || cls == TAPE_CLASS_ARRAY) && !tape_cc_type_complete(cc, pointee)))
        {
            tape_cc_bail(cc, "__builtin_clear_padding of a pointer to an incomplete type");
        }
        else if ((tape_cc_own_qualifiers(pointee) & BUSTER_TAPE_QUALIFIER_CONST) != 0)
        {
            tape_cc_bail(cc, "__builtin_clear_padding of a pointer to a const type");
        }
        else if (cc->constant != 0)
    {
        tape_cc_bail(cc, "__builtin_clear_padding in a constant expression");
    }
    else if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_BITFIELD || size > 0x7fffffffu)
        {
            tape_cc_bail(cc, "a __builtin_clear_padding whose padding the path doesn't walk");
        }
        else
        {
            // The object's arrays peeled to their element: its elements lie at their strides, flat.
            uint32_t element = pointee;
            uint64_t total = 1u;
            uint64_t elem_size = size;
            while (tape_cc_class(cc, element) == TAPE_CLASS_ARRAY)
            {
                const TapeType* const array = cc->types + (element >> BUSTER_TAPE_TYPE_SHIFT);
                if ((array->flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0 || (array->marks & BUSTER_TAPE_MARK_VARIABLE) != 0)
                {
                    tape_cc_bail(cc, "a __builtin_clear_padding of a flexible or variable array");
                }
                else if (array->count != 0 && total > UINT64_MAX / array->count)
                {
                    tape_cc_bail(cc, "a __builtin_clear_padding whose padding the path doesn't walk");
                }
                else
                {
                    total *= array->count;
                    element = array->inner;
                    elem_size = tape_cc_size(cc, element);
                }
                if (cc->bail != NULL || total == 0)
                {
                    break;
                }
            }
            TapePaddingBits* bits = NULL;
            TapePaddingRun* runs = NULL;
            uint32_t entries = 0u;
            if (cc->bail == NULL && total != 0 && elem_size != 0)
            {
                uint32_t count = tape_cc_padding_walk(cc, element, &bits);
                TapePaddingBits* const spare = cc->bail == NULL && count != 0 ? tape_arena_bump(cc->arena, (uint64_t)count * sizeof(*spare), 8u) : NULL;
                if (cc->bail == NULL && count != 0 && spare == NULL)
                {
                    tape_cc_bail(cc, "a __builtin_clear_padding whose padding the path doesn't walk");
                }
                else if (cc->bail == NULL)
                {
                    count = tape_cc_padding_normalize(bits, spare, count);
                    entries = tape_cc_padding_entries(cc, bits, count, elem_size * 8u, &runs);
                }
            }
            if (entries != 0 && cc->bail == NULL)
            {
                const uint32_t per_element = tape_cc_padding_stores(runs, entries);
                const uint64_t stores = (uint64_t)per_element * total;
                if (stores <= BUSTER_TAPE_PADDING_STORES)
                {
                    tape_cc_to_reg(cc, args, TAPE_CLASS_PTR);
                    const uint32_t base = args->reg;
                    for (uint64_t f = 0; f < total; f += 1u)
                    {
                        for (uint32_t i = 0; i < entries; i += 1u)
                        {
                            tape_cc_padding_store(cc, base, UINT32_MAX, runs + i, (uint32_t)(f * elem_size));
                        }
                    }
                    tape_cc_release(cc, args);
                    args->kind = TAPE_VALUE_VOID;
                }
                else if (total > 1u && per_element <= BUSTER_TAPE_PADDING_STORES && elem_size <= 0x7fffffffu)
                {
                    const uint32_t index_reg = tape_cc_gp_alloc(cc);
                    const uint32_t end_reg = tape_cc_gp_alloc(cc);
                    tape_cc_to_reg(cc, args, TAPE_CLASS_PTR);
                    const uint32_t base = args->reg;
                    tape_x_rr(cc, 0x31, index_reg, index_reg);
                    tape_x_mov_ri(cc, end_reg, (int64_t)size, true);
                    const uint32_t top = tape_cc_here(cc);
                    for (uint32_t i = 0; i < entries; i += 1u)
                    {
                        tape_cc_padding_store(cc, base, index_reg, runs + i, 0u);
                    }
                    tape_x_alu_ri(cc, TAPE_ALU_ADD, index_reg, (int32_t)elem_size, true);
                    tape_x_rr(cc, 0x39 | BUSTER_TAPE_X_W, end_reg, index_reg);
                    tape_cc_jump_back_if(cc, TAPE_CC_NE, top);
                    cc->gp_free |= (1u << index_reg) | (1u << end_reg);
                    tape_cc_release(cc, args);
                    args->kind = TAPE_VALUE_VOID;
                }
                else
                {
                    tape_cc_bail(cc, "a __builtin_clear_padding of more padding stores than the path makes");
                }
            }
        }
    }
    return result;
}

static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_late_call(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc, uint32_t ice)
{
    // The typed stream's sink (#4191) writes none of these: the function is the lowering's.
    BUSTER_TAPE_STREAM_REFUSE(cc, "a builtin bound late (c_tape_builtins.c)");
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    switch (id)
    {
        case CBUILTIN_DUMP_STRUCT:
            // (Its scan's answer in place of an integer constant expression's: tape_cc_dump_scan, c_tape_dump.c.)
            result = tape_cc_builtin_dump_struct(cc, args, argc, ice);
            break;
        case CBUILTIN_ATOMIC_THREAD_FENCE:
        case CBUILTIN_ATOMIC_SIGNAL_FENCE:
        case CBUILTIN_C11_ATOMIC_THREAD_FENCE:
        case CBUILTIN_C11_ATOMIC_SIGNAL_FENCE:
            result = tape_cc_builtin_fence(cc, id, args, argc);
            break;
        case CBUILTIN_ATOMIC_FETCH_NAND:
        case CBUILTIN_ATOMIC_NAND_FETCH:
        case CBUILTIN_ATOMIC_FETCH_UINC:
        case CBUILTIN_ATOMIC_FETCH_UDEC:
        case CBUILTIN_ATOMIC_TEST_AND_SET:
        case CBUILTIN_ATOMIC_CLEAR:
        case CBUILTIN_SYNC_FETCH_AND_ADD:
        case CBUILTIN_SYNC_FETCH_AND_SUB:
        case CBUILTIN_SYNC_FETCH_AND_OR:
        case CBUILTIN_SYNC_FETCH_AND_AND:
        case CBUILTIN_SYNC_FETCH_AND_XOR:
        case CBUILTIN_SYNC_FETCH_AND_NAND:
        case CBUILTIN_SYNC_ADD_AND_FETCH:
        case CBUILTIN_SYNC_SUB_AND_FETCH:
        case CBUILTIN_SYNC_OR_AND_FETCH:
        case CBUILTIN_SYNC_AND_AND_FETCH:
        case CBUILTIN_SYNC_XOR_AND_FETCH:
        case CBUILTIN_SYNC_NAND_AND_FETCH:
        case CBUILTIN_SYNC_BOOL_COMPARE_AND_SWAP:
        case CBUILTIN_SYNC_VAL_COMPARE_AND_SWAP:
        case CBUILTIN_SYNC_LOCK_TEST_AND_SET:
        case CBUILTIN_SYNC_LOCK_RELEASE:
        case CBUILTIN_SYNC_SWAP:
        case CBUILTIN_ATOMIC_FETCH_FMAXIMUM:
        case CBUILTIN_ATOMIC_FETCH_FMAXIMUM_NUM:
        case CBUILTIN_ATOMIC_FETCH_FMINIMUM:
        case CBUILTIN_ATOMIC_FETCH_FMINIMUM_NUM:
            // (c_tape_atomic.c, #4252.)
            result = tape_cc_builtin_atomic(cc, id, args, argc);
            break;
        case CBUILTIN_FLT_ROUNDS:
            result = tape_cc_builtin_flt_rounds(cc, argc);
            break;
        case CBUILTIN_NANF16:
        case CBUILTIN_NANSF16:
        case CBUILTIN_INFF16:
        case CBUILTIN_HUGE_VALF16:
        case CBUILTIN_NANF128:
        case CBUILTIN_NANSF128:
        case CBUILTIN_INFF128:
        case CBUILTIN_HUGE_VALF128:
            result = tape_cc_builtin_nan_wide(cc, id, args, argc);
            break;
        case CBUILTIN_ALIGN_UP:
        case CBUILTIN_ALIGN_DOWN:
        case CBUILTIN_IS_ALIGNED:
            result = tape_cc_builtin_align(cc, id, args, argc);
            break;
        case CBUILTIN_ADD_OVERFLOW:
        case CBUILTIN_SUB_OVERFLOW:
        case CBUILTIN_MUL_OVERFLOW:
        case CBUILTIN_UMULL_OVERFLOW:
            result = tape_cc_builtin_overflow(cc, id, args, argc);
            break;
        case CBUILTIN_ISGREATER:
        case CBUILTIN_ISGREATEREQUAL:
        case CBUILTIN_ISLESS:
        case CBUILTIN_ISLESSEQUAL:
        case CBUILTIN_ISLESSGREATER:
        case CBUILTIN_ISUNORDERED:
            result = tape_cc_builtin_compare(cc, id, args, argc);
            break;
        case CBUILTIN_ADDRESSOF:
            result = tape_cc_builtin_addressof(cc, args, argc);
            break;
        case CBUILTIN_CLEAR_PADDING:
            result = tape_cc_builtin_clear_padding(cc, args, argc);
            break;
        case CBUILTIN_FRAME_ADDRESS:
        case CBUILTIN_RETURN_ADDRESS:
        case TAPE_BUILTIN_LATE_THREAD_POINTER:
        case TAPE_BUILTIN_LATE_DEBUGTRAP:
            result = tape_cc_builtin_machine(cc, id, args, argc, ice);
            break;
        case CBUILTIN_ALLOCA:
        case CBUILTIN_ALLOCA_UNINITIALIZED:
        case CBUILTIN_ALLOCA_WITH_ALIGN:
        case CBUILTIN_ALLOCA_WITH_ALIGN_UNINITIALIZED:
            result = tape_cc_builtin_alloca(cc, id, args, argc, ice);
            break;
        case CBUILTIN_CLRSB:
        case CBUILTIN_CLRSBL:
        case CBUILTIN_CLRSBLL:
            result = tape_cc_builtin_clrsb(cc, id, args, argc);
            break;
        case CBUILTIN_CPU_SUPPORTS:
            result = tape_cc_builtin_cpu_supports(cc, args, argc, ice);
            break;
        case TAPE_BUILTIN_LATE_UNPREDICTABLE:
            result = tape_cc_builtin_unpredictable(cc, args, argc);
            break;
        case CBUILTIN_FFS:
        case CBUILTIN_FFSL:
        case CBUILTIN_FFSLL:
        case CBUILTIN_PARITY:
        case CBUILTIN_PARITYL:
        case CBUILTIN_PARITYLL:
            result = tape_cc_builtin_bits(cc, id, args, argc);
            break;
        case CBUILTIN_BITREVERSE8:
        case CBUILTIN_BITREVERSE16:
        case CBUILTIN_BITREVERSE32:
        case CBUILTIN_BITREVERSE64:
            result = tape_cc_builtin_bitreverse(cc, id, args, argc);
            break;
        case CBUILTIN_BITREVERSEG:
        case CBUILTIN_BSWAPG:
        case CBUILTIN_CLZS:
        case CBUILTIN_CTZS:
        case CBUILTIN_POPCOUNTG:
        case CBUILTIN_CLZG:
        case CBUILTIN_CTZG:
        case CBUILTIN_STDC_LEADING_ZEROS:
        case CBUILTIN_STDC_LEADING_ONES:
        case CBUILTIN_STDC_TRAILING_ZEROS:
        case CBUILTIN_STDC_TRAILING_ONES:
        case CBUILTIN_STDC_FIRST_LEADING_ZERO:
        case CBUILTIN_STDC_FIRST_LEADING_ONE:
        case CBUILTIN_STDC_FIRST_TRAILING_ZERO:
        case CBUILTIN_STDC_FIRST_TRAILING_ONE:
        case CBUILTIN_STDC_COUNT_ZEROS:
        case CBUILTIN_STDC_COUNT_ONES:
        case CBUILTIN_STDC_HAS_SINGLE_BIT:
        case CBUILTIN_STDC_BIT_WIDTH:
        case CBUILTIN_STDC_BIT_FLOOR:
        case CBUILTIN_STDC_BIT_CEIL:
        case CBUILTIN_STDC_ROTATE_LEFT:
        case CBUILTIN_STDC_ROTATE_RIGHT:
            // (c_tape_stdbit.c, #4252.)
            result = tape_cc_builtin_stdbit(cc, id, args, argc);
            break;
        case CBUILTIN_NONTEMPORAL_STORE:
            result = tape_cc_builtin_nontemporal(cc, args, argc);
            break;
        case CBUILTIN_ELEMENTWISE_MAX:
        case CBUILTIN_ELEMENTWISE_MIN:
        case CBUILTIN_ELEMENTWISE_CLZG:
        case CBUILTIN_ELEMENTWISE_POPCOUNT:
        case CBUILTIN_ELEMENTWISE_FSHL:
        case CBUILTIN_ELEMENTWISE_FSHR:
        case CBUILTIN_ELEMENTWISE_ABS:
        case CBUILTIN_ELEMENTWISE_ADD_SAT:
        case CBUILTIN_ELEMENTWISE_SUB_SAT:
            result = tape_cc_builtin_elementwise(cc, id, args, argc);
            break;
        case CBUILTIN_REDUCE_ADD:
        case CBUILTIN_REDUCE_MUL:
        case CBUILTIN_REDUCE_AND:
        case CBUILTIN_REDUCE_OR:
        case CBUILTIN_REDUCE_XOR:
        case CBUILTIN_REDUCE_MIN:
        case CBUILTIN_REDUCE_MAX:
            result = tape_cc_builtin_reduce(cc, id, args, argc);
            break;
        default:
            if (id >= CBUILTIN_SADD_OVERFLOW && id <= CBUILTIN_UMULLL_OVERFLOW)
            {
                result = tape_cc_builtin_overflow(cc, id, args, argc);
            }
            else
            {
                result = tape_cc_builtin_classify(cc, id, args, argc, ice);
            }
            break;
    }
    return result;
}

#endif
