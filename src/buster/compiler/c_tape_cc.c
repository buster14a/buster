// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's generator (#3743): reads the tape once, in order, and writes x86-64 System V code and an ELF64
// relocatable object. Included by c_tape.c after the front (c_tape_front.c).
//
// Its parts, each a file included here:
//   c_tape_elf.c       the object: sections, symbols, relocations, the file
//   c_tape_x86.c       values, the generator's state, instructions, jumps, registers
//   c_tape_types.c     types, bindings, declaration specifiers and declarators
//   c_tape_values.c    loads, conversions, stores, operators
//   c_tape_expr.c      expressions and calls
//   c_tape_sequence.c  -Wunsequenced: a full expression's modifications counted, and looked at again where they may be
// and here:
//   tape_cc_init                               the tables and the names the generator knows
//   tape_cc_constant, tape_cc_initializer      constant expressions and initializers
//   tape_cc_declare_*, tape_cc_declaration     declarations, at file scope and in blocks
//   tape_cc_function                           a function: its frame, its statements
//   tape_cc_compile                            the unit
//
// A unit is compiled as it streams: a declaration when its tokens arrive, a function's code while its body is read,
// with nothing kept of the tokens but a for statement's third expression. Whatever the generator doesn't support
// sets a reason (tape_cc_bail) and the unit leaves the path: no diagnostics are made here.

#ifndef BUSTER_C_TAPE_CC_C
#define BUSTER_C_TAPE_CC_C

#include "buster/compiler/c_tape_expr.c"
#include "buster/compiler/c_tape_sequence.c"
#if BUSTER_TAPE_REPORT
#include "buster/compiler/c_tape_report.c"
#endif
#include "buster/compiler/c_tape_vector.c"
#include "buster/compiler/c_tape_atomic_float.c"
#include "buster/compiler/c_tape_asm.c"

#define BUSTER_TAPE_MEMBERS_MAX (UINT32_C(1) << 21)
#define BUSTER_TAPE_PARAMS_MAX (UINT32_C(1) << 22)
#define BUSTER_TAPE_UNDO_MAX (UINT32_C(1) << 18)
#define BUSTER_TAPE_LABELS_MAX (UINT32_C(1) << 14)
_Static_assert(BUSTER_TAPE_LABELS_MAX - 1u <= UINT16_MAX, "a label index fits in 16 bits");
#define BUSTER_TAPE_LABEL_REFS_MAX (UINT32_C(1) << 14)
#define BUSTER_TAPE_CASES_MAX (UINT32_C(1) << 20)
#define BUSTER_TAPE_REPLAY_MAX (UINT32_C(1) << 20)
#define BUSTER_TAPE_PARAM_NAMES 256u
// The deferred bodies' tables (tape_cc_defer): address space alone until a unit defers one.
#define BUSTER_TAPE_DEFERRED_MAX (UINT32_C(1) << 17)
#define BUSTER_TAPE_DEFERRED_TOKENS (UINT32_C(1) << 25)
#define BUSTER_TAPE_DEFERRED_NAMES (UINT32_C(1) << 20)
// A function gives up when its code comes this close to .text's end.
#define BUSTER_TAPE_TEXT_MARGIN (UINT64_C(1) << 24)

typedef enum TapeControlKind
{
    TAPE_CONTROL_FUNCTION,
    TAPE_CONTROL_BLOCK,
    TAPE_CONTROL_IF,           // a: the jumps to its else or its end
    TAPE_CONTROL_ELSE,         // a: the jump over the else
    TAPE_CONTROL_WHILE,
    TAPE_CONTROL_DO,
    TAPE_CONTROL_FOR,          // a: its third expression's first replay token; b: the replay's length before it; c: 1 if it has one
    TAPE_CONTROL_SWITCH        // a: the jump to the dispatch; b: the first of its cases; c: the value's slot; top: default + 1
} TapeControlKind;

#if BUSTER_TAPE_WALL
#include "buster/compiler/c_tape_wall.c"
#endif

// Homes' census (#3820, tape_cc_census).
// A census word: whether the name can't be a home, whether it is setjmp's family's (from the unit's start), and above
// them 0 minus how often the function named the name. Between censuses every word is 0 but SPECIAL: a census counts
// down from 0, which makes a name's first count the one that borrows, and gives back the words it wrote (#3743).
#define BUSTER_TAPE_CENSUS_MARK 1u
#define BUSTER_TAPE_CENSUS_SPECIAL 2u
#define BUSTER_TAPE_CENSUS_COUNT_SHIFT 2
#define BUSTER_TAPE_CENSUS_ONE (1u << BUSTER_TAPE_CENSUS_COUNT_SHIFT)
// A key's count, saturated: the count above the name's 21 bits.
#define BUSTER_TAPE_CENSUS_KEY_COUNT 0x3ffu
// The census's lists are read 16 names a turn (the compile's count counts a loop's turns), each made whole with the
// words past the identifiers' (BUSTER_TAPE_IDENT_SLOTS_MAX on), which no name has.
#define BUSTER_TAPE_CENSUS_PAD BUSTER_TAPE_IDENT_SLOTS_MAX
// A body longer than this has no census. Lua's interpreter loop, luaV_execute, is 43 K tokens: 32 K left it without homes
// (#3820). The census's lists are reserved for it and written only as far as a body's names go.
#define BUSTER_TAPE_CENSUS_TOKENS 262144u
#define BUSTER_TAPE_HOME_USES 3u
_Static_assert(BUSTER_TAPE_IDENT_SLOTS_MAX <= (UINT32_C(1) << 21) && BUSTER_TAPE_CENSUS_KEY_COUNT < (UINT32_C(1) << 11), "a key is the count above the name's 21 bits");
_Static_assert(BUSTER_TAPE_CENSUS_TOKENS < (UINT32_C(1) << (32 - BUSTER_TAPE_CENSUS_COUNT_SHIFT)), "a word counts a body's names");

// The names a call of which returns twice (clang's list, glibc's and musl's spellings): their callers have no homes.
static const char* const tape_census_special[] = {
    "setjmp", "_setjmp", "__setjmp", "sigsetjmp", "__sigsetjmp", "savectx", "vfork", "__vfork", "getcontext", "qsetjmp", "setjmp_syscall", "__builtin_setjmp",
};

// The names of setjmp's family marked in the census (BUSTER_TAPE_CENSUS_SPECIAL): where a unit has a function, before
// its census, so that an empty unit interns none (12 names, and two fresh pages of an empty unit's compile, #3820);
// where the pipe's thread has started, the pipe interned them before it (special_ids). False when the identifier
// table is full.
static __attribute__((noinline, cold)) bool tape_cc_census_specials(TapeCC* cc)
{
#if BUSTER_TAPE_CACHE
    _Static_assert(sizeof(tape_census_special) / sizeof(tape_census_special[0]) <= sizeof(cc->census_marked) / sizeof(cc->census_marked[0]), "census_marked holds every special");
    uint32_t marked = 0u;
#endif
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(tape_census_special) / sizeof(tape_census_special[0]) && ok; i += 1)
    {
        const uint32_t id = cc->special_ids != NULL && cc->special_ids[i] != 0 ? cc->special_ids[i] : tape_intern(cc->tape->names, tape_census_special[i], (uint32_t)strlen(tape_census_special[i]));
        ok = id != 0 && id < cc->ident_capacity;
        if (ok)
        {
            cc->census[id] = BUSTER_TAPE_CENSUS_SPECIAL;
#if BUSTER_TAPE_CACHE
            cc->census_marked[marked++] = id;
#endif
        }
    }
#if BUSTER_TAPE_CACHE
    cc->census_marked_count = marked;
#endif
    return ok;
}

// A scan's lists hold a window's tokens and this many entries more: a list is written 16 entries at a time, and the
// names' has 16 before it (a name's entry before it is read).
#define BUSTER_TAPE_SCAN_ROOM 32u

// A window of fewer tokens has its lists one after another, each with room for its tokens: in a page or three.
#define BUSTER_TAPE_SCAN_SHARED 512u

// The room of a scan of up to `tokens` tokens, one span (address space until a window is that long): a block for
// every 64 tokens and one more, then the lists of names, of marks and of closers, each with room for the tokens,
// then a census's two (of a body's distinct names and of its candidates: fewer than the census reads tokens).
// tape_cc_scan places them for the pages a compile writes first, each a fault, 3.5K cycles on the 9700X (#3743): the
// names follow the window's own blocks; a long window's marks and closers are where the longest's would be, so that
// every window of a unit writes the same pages (placed by each window's length, the lists cost sqlite3.c 65 faults
// more a compile); a short window's follow its names, and a census's lists follow the closers and each other. A
// unit of one function then writes one page where one span a list wrote seven.
static bool tape_cc_scan_init(TapeScan* scan, TapeArena* arena, uint32_t tokens)
{
    const uint64_t scratch = tokens < BUSTER_TAPE_CENSUS_TOKENS ? tokens : BUSTER_TAPE_CENSUS_TOKENS;
    scan->capacity = tokens;
    const uint64_t scan_bytes = ((uint64_t)tokens / 64u + 2u) * sizeof(TapeScanBlock) + (16u + 3u * ((uint64_t)tokens + BUSTER_TAPE_SCAN_ROOM) + 2u * (scratch + BUSTER_TAPE_SCAN_ROOM)) * 4u;
    scan->blocks = (arena->spans != NULL && tokens == BUSTER_TAPE_WINDOW_PAIRS_MAX)
                       ? (TapeScanBlock*)arena->spans->window_scan_blocks
                       : (arena->spans != NULL && tokens == BUSTER_TAPE_DEFERRED_TOKENS)
                             ? (TapeScanBlock*)arena->spans->deferred_scan_blocks
                             : (TapeScanBlock*)tape_arena_span(arena, scan_bytes);
    scan->names = NULL;
    scan->marks = NULL;
    scan->closers = NULL;
    scan->count = 0;
    scan->closer_count = 0;
    scan->depth = 0;
    scan->whole = 0;
    return scan->blocks != NULL;
}

#include "buster/compiler/c_tape_vla.c"
#include "buster/compiler/c_tape_cleanup.c"

static bool tape_cc_init_tables(TapeCC* cc, Tape* tape, TapeArena* arena, const CTapeRequest* request, TapeCompiled* compiled, uint32_t compact_tokens)
{
    cc->tape = tape;
    cc->compiled = compiled;
    cc->request = request;
    cc->pic = request != NULL && request->pic;
    cc->direct_calls = !cc->pic;
    cc->library = cc->pic && request->library;
    compiled->common = request != NULL && request->common;
    compiled->function_sections = request != NULL && request->function_sections;
    compiled->data_sections = request != NULL && request->data_sections;
    compiled->default_visibility = request != NULL ? request->default_visibility : 0u;
    cc->cf_branch = request != NULL && (request->cf_protection & 1u) != 0;
    compiled->cf_protection = request != NULL ? (uint8_t)(request->cf_protection & 3u) : 0u;
    cc->stack_protector = request != NULL ? request->stack_protector : 0u;
    // (The frame's rarer parts of every function, until a placed record makes them each function's: #4252.)
    cc->frame_rare = (uint8_t)(cc->stack_protector != 0);
    cc->stack_clash = request != NULL && request->stack_clash;
    // -fpack-struct (#4251): #pragma pack's initial value, which its pop and reset return to (the front starts
    // at it too). Past 255 the record frame's packed alignment, a uint8_t, can't hold the cap.
    cc->pack = request != NULL ? request->pack_struct : 0u;
    if (cc->pack > 255u)
    {
        tape_cc_bail(cc, "a -fpack-struct past 255 the path doesn't lay out");
    }
    cc->gnu_inline = request != NULL && request->gnu_inline;
    // -fpatchable-function-entry (#4251): what goes before a function's push rbp, its FDE's first advance's.
    compiled->patchable_count = request != NULL ? request->patchable_count : 0u;
    compiled->patchable_offset = request != NULL ? request->patchable_offset : 0u;
    compiled->patchable_section = request != NULL ? request->patchable_section : NULL;
    compiled->entry_bytes = (cc->cf_branch ? 4u : 0u) + compiled->patchable_count - compiled->patchable_offset;
    if (compiled->entry_bytes > 62u || compiled->patchable_offset > compiled->patchable_count)
    {
        // (DW_CFA_advance_loc's six bits; the predefines refused an offset past the count.)
        tape_cc_bail(cc, "a function's entry of more nops than the path's unwind rule holds");
    }
    cc->unsigned_char = request != NULL && request->unsigned_char;
    cc->brace_base = NULL;
    memset(cc->wide_helpers, 0, sizeof(cc->wide_helpers));
    cc->wide_helper_count = 0;
    cc->always_inline_count = 0;
    cc->function_sym = 0;
    TapeLaneSpans* const ls = arena->spans;
    const bool compact = ls == NULL && compact_tokens != 0 && arena->small_base != NULL;
    const uint32_t id_cap = compact ? tape->names->count + 1024u : BUSTER_TAPE_IDENT_SLOTS_MAX;
    const uint32_t type_cap = compact ? compact_tokens * 2u + 256u : BUSTER_TAPE_TYPES_MAX;
    const uint32_t member_cap = compact ? compact_tokens + 128u : BUSTER_TAPE_MEMBERS_MAX;
    const uint32_t param_cap = compact ? compact_tokens + 128u : BUSTER_TAPE_PARAMS_MAX;
    const uint32_t undo_cap = compact ? compact_tokens + 128u : BUSTER_TAPE_UNDO_MAX;
    const uint32_t label_cap = compact ? compact_tokens / 2u + 64u : BUSTER_TAPE_LABELS_MAX;
    const uint32_t case_cap = compact ? compact_tokens / 2u + 64u : BUSTER_TAPE_CASES_MAX;
    const uint32_t replay_cap = compact ? compact_tokens + 64u : BUSTER_TAPE_REPLAY_MAX;
    cc->ident_capacity = id_cap;
    const bool large_huge = ls == NULL && !compact && arena->huge;
    cc->bindings = ls != NULL ? (TapeValue*)ls->bindings
                 : (compact ? (TapeValue*)tape_arena_bump(arena, (uint64_t)id_cap * sizeof(TapeValue), 64u)
                            : (TapeValue*)tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeValue)));
    cc->tags = ls != NULL ? ls->tags
             : (compact ? (uint32_t*)tape_arena_bump(arena, (uint64_t)id_cap * 4u, 64u)
                        : (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u));
    cc->tag_marks = ls != NULL ? ls->tag_marks
                  : (compact ? (uint32_t*)tape_arena_bump(arena, (uint64_t)id_cap * 4u, 64u)
                             : (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u));
    cc->frame_idents = ls != NULL ? ls->frame_idents
                     : (compact ? (uint32_t*)tape_arena_bump(arena, (uint64_t)id_cap * 4u, 64u)
                                : (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u));
    cc->frame_capacity = id_cap;
    cc->frame_count = 0;
    cc->frame_overflow = false;
    cc->globals = ls != NULL ? ls->globals
                : (compact ? (uint32_t*)tape_arena_bump(arena, (uint64_t)id_cap * 4u, 64u)
                           : (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u));
    cc->types = ls != NULL ? (TapeType*)ls->types
              : (compact ? (TapeType*)tape_arena_bump(arena, (uint64_t)type_cap * sizeof(TapeType), 64u)
                         : (TapeType*)tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_TYPES_MAX * sizeof(TapeType)));
    cc->type_classes = ls != NULL ? ls->type_classes
                     : (compact ? (uint8_t*)tape_arena_bump(arena, type_cap, 64u)
                                : (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_TYPES_MAX));
    cc->type_capacity = type_cap;
    cc->members = ls != NULL ? (TapeMember*)ls->members
                : (compact ? (TapeMember*)tape_arena_bump(arena, (uint64_t)member_cap * sizeof(TapeMember), 64u)
                           : (TapeMember*)tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_MEMBERS_MAX * sizeof(TapeMember)));
    cc->member_capacity = member_cap;
    const bool large_pack = large_huge && arena->small_base != NULL && arena->small_size - arena->small_used >= 200000u;
    if (ls != NULL)
    {
        cc->member_buckets = (TapeMemberBucket*)ls->member_buckets;
        cc->member_buckets_other = (TapeMemberBucket*)ls->member_buckets_other;
        cc->member_buckets_spare = NULL;
        cc->member_indexes = ls->member_indexes;
        cc->member_indexes_other = ls->member_indexes_other;
        cc->member_indexes_spare = NULL;
    }
    else if (compact || large_pack)
    {
        const uint32_t first_buckets = large_pack ? (UINT32_C(1) << 11) : BUSTER_TAPE_MEMBER_BUCKETS_FIRST;
        cc->member_buckets = (TapeMemberBucket*)tape_arena_bump(arena, (uint64_t)first_buckets * sizeof(TapeMemberBucket), 64u);
        cc->member_buckets_other = (TapeMemberBucket*)(large_pack ? tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * sizeof(TapeMemberBucket))
                                                                  : tape_arena_span(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * sizeof(TapeMemberBucket)));
        cc->member_buckets_spare = (TapeMemberBucket*)(large_pack ? tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * sizeof(TapeMemberBucket))
                                                                  : tape_arena_span(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * sizeof(TapeMemberBucket)));
        cc->member_indexes = (uint32_t*)tape_arena_bump(arena, (uint64_t)first_buckets * 4u * 4u, 64u);
        cc->member_indexes_other = (uint32_t*)(large_pack ? tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * 4u * 4u)
                                                          : tape_arena_span(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * 4u * 4u));
        cc->member_indexes_spare = (uint32_t*)(large_pack ? tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * 4u * 4u)
                                                          : tape_arena_span(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * 4u * 4u));
    }
    else
    {
        cc->member_buckets = (TapeMemberBucket*)tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * sizeof(TapeMemberBucket));
        cc->member_buckets_other = (TapeMemberBucket*)tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * sizeof(TapeMemberBucket));
        cc->member_buckets_spare = NULL;
        cc->member_indexes = (uint32_t*)tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * 4u * 4u);
        cc->member_indexes_other = (uint32_t*)tape_arena_span_aligned(arena, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * 4u * 4u);
        cc->member_indexes_spare = NULL;
    }
    cc->member_bucket_mask = large_huge ? ((UINT32_C(1) << 11) - 1u) : (BUSTER_TAPE_MEMBER_BUCKETS_FIRST - 1u);
    cc->params = ls != NULL ? ls->params
               : (compact ? (uint32_t*)tape_arena_bump(arena, (uint64_t)param_cap * 4u, 64u)
                          : (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_PARAMS_MAX * 4u));
    cc->param_capacity = param_cap;
    cc->param_names = ls != NULL ? ls->param_names : (uint32_t*)tape_arena_bump(arena, BUSTER_TAPE_PARAM_NAMES * 4u, 64u);
    cc->header_kinds = ls != NULL ? ls->header_kinds : (uint8_t*)tape_arena_bump(arena, BUSTER_TAPE_PRETTY_HEADER, 64u);
    cc->header_data = ls != NULL ? ls->header_data : (uint32_t*)tape_arena_bump(arena, BUSTER_TAPE_PRETTY_HEADER * 4u, 64u);
    cc->header_count = 0;
    cc->header_missing = BUSTER_TAPE_PRETTY_LEAVE_SHAPE;
    cc->header_held = 0;
    cc->pretty_ready = 0;
    cc->pretty = NULL;
    cc->undo = ls != NULL ? (TapeUndo*)ls->undo
             : (compact ? (TapeUndo*)tape_arena_bump(arena, (uint64_t)undo_cap * sizeof(TapeUndo), 64u)
                        : (TapeUndo*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_UNDO_MAX * sizeof(TapeUndo)));
    cc->undo_capacity = undo_cap;
    cc->controls = ls != NULL ? (TapeControl*)ls->controls : (TapeControl*)tape_arena_bump(arena, BUSTER_TAPE_CONTROL_STACK * sizeof(TapeControl), 64u);
    cc->labels = ls != NULL ? (TapeLabel*)ls->labels
               : (compact ? (TapeLabel*)tape_arena_bump(arena, (uint64_t)label_cap * sizeof(TapeLabel), 64u)
                          : (TapeLabel*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_LABELS_MAX * sizeof(TapeLabel)));
    cc->label_idents = ls != NULL ? ls->label_idents
                     : (compact ? (uint32_t*)tape_arena_bump(arena, ((uint64_t)label_cap + 16u) * 4u, 64u)
                                : (uint32_t*)tape_arena_span(arena, ((uint64_t)BUSTER_TAPE_LABELS_MAX + 16u) * 4u));
    cc->label_refs = ls != NULL ? (TapeLabelRef*)ls->label_refs
                   : (compact ? (TapeLabelRef*)tape_arena_bump(arena, (uint64_t)label_cap * sizeof(TapeLabelRef), 64u)
                              : (TapeLabelRef*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_LABEL_REFS_MAX * sizeof(TapeLabelRef)));
    cc->label_ref_capacity = label_cap;
    cc->cases = ls != NULL ? (TapeCase*)ls->cases
              : (compact ? (TapeCase*)tape_arena_bump(arena, (uint64_t)case_cap * sizeof(TapeCase), 64u)
                         : (TapeCase*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_CASES_MAX * sizeof(TapeCase)));
    cc->case_capacity = case_cap;
    // The long double constants: the first entry is zero as the reservation gives it, untouched (a unit without a
    // long double constant never faults the span's first page in).
    cc->f80_values = ls != NULL ? (TapeF80*)ls->f80_values : (TapeF80*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_F80_MAX * sizeof(TapeF80));
    cc->f80_capacity = BUSTER_TAPE_F80_MAX;
    cc->f80_count = 1;
    // Beside each symbol, its target attributes (#3820): a unit without one never faults the span's first page in.
    cc->sym_targets = ls != NULL ? ls->sym_targets : (uint64_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_SYMS_MAX * 8u);
    // And the kinds of its attributes up to its definition (#4252): likewise.
    cc->replay_kinds = ls != NULL ? ls->replay_kinds
                     : (compact ? (uint8_t*)tape_arena_bump(arena, (uint64_t)replay_cap + BUSTER_TAPE_WINDOW_PAD, 64u)
                                : (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_REPLAY_MAX + BUSTER_TAPE_WINDOW_PAD));
    cc->replay_data = ls != NULL ? ls->replay_data
                    : (compact ? (uint32_t*)tape_arena_bump(arena, ((uint64_t)replay_cap + BUSTER_TAPE_WINDOW_PAD) * 4u, 64u)
                               : (uint32_t*)tape_arena_span(arena, ((uint64_t)BUSTER_TAPE_REPLAY_MAX + BUSTER_TAPE_WINDOW_PAD) * 4u));
    cc->replay_capacity = replay_cap;
    cc->replay_pairs = ls != NULL ? ls->replay_pairs
                     : (compact ? (uint8_t*)tape_arena_bump(arena, (uint64_t)replay_cap + 2u * BUSTER_TAPE_WINDOW_PAD, 64u)
                                : (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_REPLAY_MAX + 2u * BUSTER_TAPE_WINDOW_PAD));
    cc->window_pairs = ls != NULL ? ls->window_pairs
                     : (compact ? (uint8_t*)tape_arena_bump(arena, (uint64_t)compact_tokens + 2u * BUSTER_TAPE_WINDOW_PAD, 64u)
                                : (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_WINDOW_PAIRS_MAX + 2u * BUSTER_TAPE_WINDOW_PAD));
    // Homes' census (#3820): a word a name (the padding's 16 and the stop's after the identifiers'), a body's
    // distinct names and its candidates, the parameters it marked, and the window's scan.
    cc->census = ls != NULL ? ls->census : (uint32_t*)tape_arena_span(arena, ((uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX + 32u) * 4u);
    cc->census_params = ls != NULL ? ls->census_params : (uint32_t*)tape_arena_bump(arena, ((uint64_t)BUSTER_TAPE_PARAM_NAMES + 16u) * 4u, 64u);
    const bool scanned = tape_cc_scan_init(&cc->window_scan, arena, BUSTER_TAPE_WINDOW_PAIRS_MAX);
    cc->scan = &cc->window_scan;
    bool ok = cc->replay_pairs != NULL && cc->window_pairs != NULL && cc->bindings != NULL && cc->tags != NULL && cc->tag_marks != NULL && cc->frame_idents != NULL && cc->globals != NULL && cc->types != NULL && cc->type_classes != NULL && cc->members != NULL && cc->member_buckets != NULL && cc->member_buckets_other != NULL && (!(compact || large_pack) || cc->member_buckets_spare != NULL) && cc->member_indexes != NULL && cc->member_indexes_other != NULL && (!(compact || large_pack) || cc->member_indexes_spare != NULL) &&
              cc->params != NULL && cc->param_names != NULL && cc->header_kinds != NULL && cc->header_data != NULL && cc->undo != NULL && cc->controls != NULL && cc->labels != NULL && cc->label_idents != NULL && cc->label_refs != NULL && cc->cases != NULL && cc->replay_kinds != NULL && cc->replay_data != NULL &&
              cc->f80_values != NULL && cc->sym_targets != NULL && cc->census != NULL && cc->census_params != NULL && scanned;
#if BUSTER_TAPE_DWARF
    _Static_assert(BUSTER_TAPE_DWARF_PARAM_PLACES >= BUSTER_TAPE_PARAM_NAMES && BUSTER_TAPE_DWARF_PARAM_PLACES >= BUSTER_TAPE_DECLARATOR_PARAMS, "a place for each parameter's name");
    _Static_assert(BUSTER_TAPE_DWARF_NO_LINES >= (uint64_t)BUSTER_TAPE_DEFERRED_TOKENS + 2u * BUSTER_TAPE_WINDOW_PAD, "a line for each token of a set-aside body");
    ok = ok && tape_dwarf_init(cc, arena);
#endif
#if BUSTER_TAPE_WALL
    ok = ok && tape_wall_init(cc, arena);
#endif
    if (ok)
    {
        cc->tape = tape;
        cc->pos = 0;
        cc->hold = UINT32_MAX;
        cc->seq_start = UINT32_MAX;
        cc->text = compiled->sections[TAPE_SECTION_TEXT].bytes;
        cc->cp = cc->text;
        cc->text_limit = cc->text + compiled->sections[TAPE_SECTION_TEXT].capacity - BUSTER_TAPE_TEXT_MARGIN;
        cc->statement_limit = (uintptr_t)cc->text_limit;
        cc->vtop = cc->values;
        cc->target_unit = 0;
        cc->argument_limit = cc->values + BUSTER_TAPE_VALUE_STACK - 8u;
        cc->otop = cc->ops;
        cc->ops[0] = (TapeOp){ .kind = TAPE_OP_BASE, .prec = 0 };
        cc->gp_free = BUSTER_TAPE_GP_TEMPS;
        cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
        cc->arena = arena;
    }
    return ok;
}

static bool tape_cc_init(TapeCC* cc, Tape* tape, TapeArena* arena, const CTapeRequest* request, TapeCompiled* compiled, uint32_t compact_tokens)
{
    bool ok = tape_cc_init_tables(cc, tape, arena, request, compiled, compact_tokens);
    if (ok)
    {
        tape_cc_window(cc);

        // The basic types, at their indices.
        static const struct
        {
            uint8_t cls;
            uint8_t size;
        } basics[TAPE_BASIC_COUNT] = {
            [TAPE_BASIC_VOID] = { TAPE_CLASS_VOID, 1 },
            [TAPE_BASIC_BOOL] = { TAPE_CLASS_BOOL, 1 },
            [TAPE_BASIC_CHAR] = { TAPE_CLASS_I8, 1 },
            [TAPE_BASIC_SCHAR] = { TAPE_CLASS_I8, 1 },
            [TAPE_BASIC_UCHAR] = { TAPE_CLASS_U8, 1 },
            [TAPE_BASIC_SHORT] = { TAPE_CLASS_I16, 2 },
            [TAPE_BASIC_USHORT] = { TAPE_CLASS_U16, 2 },
            [TAPE_BASIC_INT] = { TAPE_CLASS_I32, 4 },
            [TAPE_BASIC_UINT] = { TAPE_CLASS_U32, 4 },
            [TAPE_BASIC_LONG] = { TAPE_CLASS_I64, 8 },
            [TAPE_BASIC_ULONG] = { TAPE_CLASS_U64, 8 },
            [TAPE_BASIC_LLONG] = { TAPE_CLASS_I64, 8 },
            [TAPE_BASIC_ULLONG] = { TAPE_CLASS_U64, 8 },
            [TAPE_BASIC_FLOAT] = { TAPE_CLASS_F32, 4 },
            [TAPE_BASIC_DOUBLE] = { TAPE_CLASS_F64, 8 },
            [TAPE_BASIC_LDOUBLE] = { TAPE_CLASS_F80, 16 },
            [TAPE_BASIC_UNSUPPORTED] = { TAPE_CLASS_UNSUPPORTED, 16 },
            [TAPE_BASIC_INT128] = { TAPE_CLASS_I128, 16 },
            [TAPE_BASIC_UINT128] = { TAPE_CLASS_U128, 16 },
            [TAPE_BASIC_FLOAT128] = { TAPE_CLASS_F128, 16 },
            [TAPE_BASIC_CFLOAT] = { TAPE_CLASS_CF32, 8 },
            [TAPE_BASIC_CDOUBLE] = { TAPE_CLASS_CF64, 16 },
            [TAPE_BASIC_CLDOUBLE] = { TAPE_CLASS_CF80, 32 },
            [TAPE_BASIC_UNKNOWN_LAYOUT] = { TAPE_CLASS_UNSUPPORTED, 0 },
        };
        for (uint32_t i = 0; i <= TAPE_BASIC_UNKNOWN_LAYOUT; i += 1)
        {
            const uint32_t cls = i == TAPE_BASIC_CHAR && cc->unsigned_char ? (uint32_t)TAPE_CLASS_U8 : basics[i].cls;
            const uint32_t size = basics[i].size;
            const uint32_t align = (i >= TAPE_BASIC_CFLOAT && i <= TAPE_BASIC_CLDOUBLE) ? (size >> 1) : size;
            cc->types[i] = (TapeType){ .kind = TAPE_TYPE_BASIC, .flags = (uint8_t)(i == TAPE_BASIC_VOID || size == 0 ? 0 : BUSTER_TAPE_TYPE_COMPLETE), .abi = BUSTER_TAPE_ABI_MEMORY, .size = size, .align = align };
            cc->type_classes[i] = (uint8_t)cls;
        }
        // __builtin_va_list: an array of one record of 24 bytes.
        cc->types[TAPE_BASIC_VA_TAG] = (TapeType){ .kind = TAPE_TYPE_STRUCT, .flags = BUSTER_TAPE_TYPE_COMPLETE, .abi = BUSTER_TAPE_ABI_MEMORY, .size = 24, .align = 8 };
        cc->type_classes[TAPE_BASIC_VA_TAG] = TAPE_CLASS_RECORD;
        cc->types[TAPE_BASIC_VA_LIST] = (TapeType){ .kind = TAPE_TYPE_ARRAY, .flags = BUSTER_TAPE_TYPE_COMPLETE, .abi = BUSTER_TAPE_ABI_MEMORY, .size = 24, .align = 8, .inner = BUSTER_TAPE_TYPE(TAPE_BASIC_VA_TAG), .count = 1 };
        cc->type_classes[TAPE_BASIC_VA_LIST] = TAPE_CLASS_ARRAY;
        cc->type_count = TAPE_BASIC_COUNT;

        TapeIdents* const names = tape->names;
        cc->id_va_list = tape_intern(names, "__builtin_va_list", 17);
        cc->id_main = tape_intern(names, "main", 4);
        cc->id_memset = tape_intern(names, "memset", 6);
        cc->id_c11_alignof = tape_intern(names, "_Alignof", 8);
        cc->id_pretty_function = tape_intern(names, "__PRETTY_FUNCTION__", 19);
        cc->id_bitint = tape_intern(names, "_BitInt", 7);
        cc->id_bf16 = tape_intern(names, "__bf16", 6);
        cc->id_file = tape_intern(names, "FILE", 4);
        cc->id_jmp_buf = tape_intern(names, "jmp_buf", 7);
        cc->id_sigjmp_buf = tape_intern(names, "sigjmp_buf", 10);
        cc->id_ucontext_t = tape_intern(names, "ucontext_t", 10);
        // (The returns' checks' places, with a stack protector alone, #4251: a plain unit's TapeCC is as it was. The
        // guard's state is a protected function's, set at its start.)
        cc->guard_sites = cc->stack_protector != 0 ? (uint32_t*)tape_arena_bump(arena, BUSTER_TAPE_GUARD_SITES * sizeof(uint32_t), 64u) : NULL;
        cc->guard = false;
        cc->guard_addressed = false;
        // (Interned here, before a pipe's thread starts, and only where a stack protector is asked for, #4251.)
        cc->id_stack_chk_fail = cc->stack_protector != 0 ? (cc->guard_sites != NULL ? tape_intern(names, "__stack_chk_fail", 16) : 0u) : 1u;
        ok = cc->id_stack_chk_fail != 0 && cc->id_va_list != 0 && cc->id_main != 0 && cc->id_memset != 0 && cc->id_c11_alignof != 0 && cc->id_pretty_function != 0 && cc->id_bitint != 0 && cc->id_bf16 != 0 &&
             cc->id_file != 0 && cc->id_jmp_buf != 0 && cc->id_sigjmp_buf != 0 && cc->id_ucontext_t != 0;
        const uint32_t id_int128 = tape_intern(names, "__int128_t", 10);
        const uint32_t id_uint128 = tape_intern(names, "__uint128_t", 11);
        ok = ok && id_int128 != 0 && id_uint128 != 0;
        if (ok)
        {
#if BUSTER_TAPE_CACHE
            if (__builtin_expect(cc->lane_cache != NULL, 0))
            {
                tape_cc_mark_bind_dirty(cc, cc->id_va_list);
                tape_cc_mark_bind_dirty(cc, id_int128);
                tape_cc_mark_bind_dirty(cc, id_uint128);
            }
#endif
            cc->bindings[cc->id_va_list] = (TapeValue){ .type = BUSTER_TAPE_T_VA_LIST, .kind = TAPE_VALUE_TYPEDEF };
            cc->bindings[id_int128] = (TapeValue){ .type = BUSTER_TAPE_T_INT128, .kind = TAPE_VALUE_TYPEDEF };
            cc->bindings[id_uint128] = (TapeValue){ .type = BUSTER_TAPE_T_UINT128, .kind = TAPE_VALUE_TYPEDEF };
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
            {
                const uint32_t b_ids[3] = { cc->id_va_list, id_int128, id_uint128 };
                for (uint32_t bi = 0; bi < 3u; bi += 1u)
                {
                    const uint32_t th = tape_ident_slot_hash(names, names->slots + names->slot_of[b_ids[bi]]);
                    const uint32_t b0 = th & 4095u;
                    const uint32_t b1 = (th >> 12) & 4095u;
                    cc->typedef_bloom[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
                    cc->typedef_bloom[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
                }
            }
#endif
#if BUSTER_TAPE_DWARF
            // (Typedefs' names in the debug information too, as clang has them: declared on no line.)
            cc->bindings[cc->id_va_list].sym = tape_dwarf_typedef(cc, cc->id_va_list, BUSTER_TAPE_T_VA_LIST, 0);
            cc->bindings[id_int128].sym = tape_dwarf_typedef(cc, id_int128, BUSTER_TAPE_T_INT128, 0);
            cc->bindings[id_uint128].sym = tape_dwarf_typedef(cc, id_uint128, BUSTER_TAPE_T_UINT128, 0);
#endif
        }
        // A piped compile's front may intern on its own thread from the unit's second window on (c_tape_pipe.c), so
        // the names the generator would intern later, the vector builtins' and setjmp's family's, are the pipe's to
        // intern before that thread starts: their ids alone. They are used where a one-thread compile uses them
        // (tape_cc_vector_builtins_bind, the first census), which interns those the pipe hasn't, so the two compile
        // alike. Builtins and attributes resolve lazily via read-only tape_ident_text(cc->tape->names, ...) (#3743).
        if (ok && tape->pipe != NULL)
        {
            const uint32_t specials = (uint32_t)(sizeof(tape_census_special) / sizeof(tape_census_special[0]));
            const uint32_t count = TAPE_VB_COUNT + specials;
            const char** const late = (const char**)tape_arena_span(arena, (uint64_t)count * sizeof(const char*));
            cc->vector_ids = (uint32_t*)tape_arena_span(arena, (uint64_t)count * sizeof(uint32_t));
            ok = late != NULL && cc->vector_ids != NULL;
            for (uint32_t i = 0; i < count && ok; i += 1)
            {
                late[i] = i < TAPE_VB_COUNT ? tape_vector_builtin_names[i] : tape_census_special[i - TAPE_VB_COUNT];
            }
            cc->special_ids = ok ? cc->vector_ids + TAPE_VB_COUNT : NULL;
            tape->pipe->late_names = late;
            tape->pipe->late_ids = cc->vector_ids;
            tape->pipe->late_count = ok ? count : 0;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Constant expressions and initializers.

// tape_cc_constant's value that is neither an arithmetic constant nor an address of 32 bits of offset: an address
// whose offset passes 32 bits (TAPE_VALUE_ADDR_WIDE, #3820) is an address constant whose offset waits for the static
// initializer that takes it (TapeCC.wide_pending, tape_cc_init_store); anything else leaves.
static __attribute__((cold, noinline)) bool tape_cc_constant_other(TapeCC* cc, TapeValue* value)
{
    const uint32_t count = (uint32_t)value->disp;
    const uint32_t slot = count & (BUSTER_TAPE_WIDE_OFFSETS - 1u);
    const bool wide = value->kind == TAPE_VALUE_ADDR_WIDE && cc->wide_owners[slot] == count && cc->bail == NULL;
    if (wide)
    {
        cc->wide_pending = true;
        cc->wide_pending_offset = cc->wide_offsets[slot];
        value->kind = TAPE_VALUE_ADDR_GLOBAL;
        value->disp = 0;
    }
    else
    {
        tape_cc_bail(cc, "an expression that isn't a constant where one is needed");
    }
    return wide;
}

// A static initializer's address whose offset passes 32 bits (tape_cc_constant_other): its relocation, with the
// offset's low half for an addend, and the high half beside it (TapeCC.wide_relocs).
static __attribute__((cold, noinline)) void tape_cc_wide_reloc(TapeCC* cc, uint32_t section, uint64_t offset, uint32_t sym)
{
    TapeCompiled* const compiled = cc->compiled;
    const int64_t addend = cc->wide_pending_offset;
    const uint32_t index = compiled->reloc_counts[section];
    const uint32_t count = compiled->wide_reloc_count;
    cc->wide_pending = false;
    if (count >= BUSTER_TAPE_WIDE_OFFSETS)
    {
        tape_cc_bail(cc, "more addresses of wide offsets in initializers than the path keeps");
    }
    else
    {
        tape_object_reloc(compiled, section, offset, sym, (int32_t)(uint32_t)(uint64_t)addend, R_X86_64_64);
        cc->wide_relocs[count] = (TapeReloc){ .offset = index, .sym = section, .addend = (int32_t)(uint32_t)((uint64_t)addend >> 32) };
        compiled->wide_relocs = cc->wide_relocs;
        compiled->wide_reloc_count = count + 1u;
    }
}

#if !BUSTER_TAPE_STREAM && !BUSTER_TAPE_WALL
// Flat zero-dispatch folder for integer constant bitwise-OR chains `c0 | c1 | ... | ck` terminated by a NO_COMMA
// boundary (comma, `}`, `;`, `)`, `]`, `:`), eliminating tape_cc_expr's operator stack and indirect jumps on
// RAD's 21.8K flag expressions and SQLite/Lua constant flags (#4640). Mutates nothing on failure.
static __attribute__((noinline)) bool tape_cc_constant_or(TapeCC* cc, TapeValue* out)
{
    const uint8_t* const kinds = cc->kinds;
    const uint32_t* const data = cc->data;
    const TapeValue* const bindings = cc->bindings;
    uint32_t p = cc->pos;
    bool ok = true;
    int64_t acc_val = 0;
    uint32_t acc_type = BUSTER_TAPE_T_INT;
    uint32_t acc_cls = TAPE_CLASS_I32;
    uint32_t terms = 0;
#if BUSTER_TAPE_DWARF
    uint32_t enum_ids[64];
    uint32_t n_enums = 0;
#endif
    for (;;)
    {
        const uint8_t k = kinds[p];
        int64_t vval = 0;
        uint32_t vtype = BUSTER_TAPE_T_INT;
        uint32_t vcls = TAPE_CLASS_I32;
        if (BUSTER_TAPE_KIND_INT(k))
        {
            vval = (int64_t)data[p];
        }
        else if (k == TAPE_IDENT)
        {
            const uint32_t word = data[p];
            const TapeValue* const b = bindings + word;
            vcls = tape_cc_class(cc, b->type);
            if (b->kind == TAPE_VALUE_IMM && vcls >= TAPE_CLASS_I8 && vcls <= TAPE_CLASS_U64)
            {
                vval = b->imm;
                vtype = b->type;
#if BUSTER_TAPE_DWARF
                if (n_enums < 64u)
                {
                    enum_ids[n_enums] = word;
                    n_enums += 1u;
                }
                else
                {
                    ok = false;
                }
#endif
            }
            else
            {
                ok = false;
            }
        }
        else if (k == TAPE_NUMBER)
        {
            const TapeNumber* const num = cc->tape->numbers + data[p];
            if (num->type <= TAPE_NUMBER_ULLONG)
            {
                const TapeValue nv = tape_cc_number_operand(cc, num);
                vval = nv.imm;
                vtype = nv.type;
                vcls = tape_cc_class(cc, vtype);
            }
            else
            {
                ok = false;
            }
        }
        else
        {
            ok = false;
        }
        if (!ok)
        {
            break;
        }
        if (terms == 0)
        {
            acc_val = vval;
            acc_type = vtype;
            acc_cls = vcls;
        }
        else
        {
            const uint32_t pa = tape_class_promote(acc_cls);
            const uint32_t pb = tape_class_promote(vcls);
            const uint32_t next_cls = pa > pb ? pa : pb;
            acc_type = tape_arithmetic_type(next_cls, acc_type, vtype);
            if (next_cls == TAPE_CLASS_I32)
            {
                acc_val = (int64_t)(int32_t)((uint32_t)acc_val | (uint32_t)vval);
            }
            else if (next_cls == TAPE_CLASS_U32)
            {
                acc_val = (int64_t)((uint32_t)acc_val | (uint32_t)vval);
            }
            else
            {
                acc_val = (int64_t)((uint64_t)acc_val | (uint64_t)vval);
            }
            acc_cls = next_cls;
        }
        terms += 1u;
        p += 1u;
        if (kinds[p] != TAPE_PIPE)
        {
            break;
        }
        p += 1u;
    }
    const uint8_t end_k = kinds[p];
    ok = ok && terms >= 2u && (end_k == TAPE_COMMA || end_k == TAPE_RBRACE || end_k == TAPE_SEMI || end_k == TAPE_RPAREN || end_k == TAPE_RBRACKET || end_k == TAPE_COLON);
    if (ok)
    {
#if BUSTER_TAPE_DWARF
        for (uint32_t i = 0; i < n_enums; i += 1u)
        {
            tape_dwarf_enumerator_used(cc, enum_ids[i]);
        }
#endif
        *out = (TapeValue){ .type = acc_type, .kind = TAPE_VALUE_IMM, .imm = acc_val };
        cc->last = BUSTER_TAPE_LAST_BITWISE;
        cc->pos = p;
    }
    return ok;
}
#endif

// An assignment-expression at the current token evaluated as a constant: an arithmetic constant (IMM) or an address
// constant (ADDR_GLOBAL). False, with the path left, for anything else.
static bool tape_cc_constant(TapeCC* cc, TapeValue* out)
{
    bool ok = false;
#if !BUSTER_TAPE_STREAM && !BUSTER_TAPE_WALL
    if (__builtin_expect(cc->bail == NULL, 1) && cc->pos + 1u < cc->tape->count && cc->kinds[cc->pos + 1u] == TAPE_PIPE && tape_cc_constant_or(cc, out))
    {
        ok = true;
    }
    else
#endif
    {
        tape_cc_dead_enter(cc);
        cc->constant += 1;
#if BUSTER_TAPE_WALL
        // (Its own dead code's depth: an operand deeper is one a short circuit or a ?: doesn't evaluate, #4648.)
        const uint32_t wall_dead = cc->wall->constant_dead;
        cc->wall->constant_dead = cc->dead;
#endif
        const uint32_t constant_p = cc->constant_p;
        cc->constant_p = 0;
        tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
        TapeValue* const v = cc->vtop;
        (void)tape_cc_decay(cc, v);
        cc->constant_p = constant_p;
        cc->constant -= 1;
#if BUSTER_TAPE_WALL
        cc->wall->constant_dead = wall_dead;
#endif
        const TapeValue value = *v;
        tape_cc_discard(cc, v);
        cc->vtop -= 1;
        tape_cc_dead_leave(cc);
        TapeValue result = value;
        ok = (value.kind == TAPE_VALUE_IMM || value.kind == TAPE_VALUE_ADDR_GLOBAL) && cc->bail == NULL;
        if (!ok)
        {
            ok = tape_cc_constant_other(cc, &result);
        }
        *out = ok ? result : (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    }
    return ok;
}

// tape_cc_constant for the commonest entry of a static table: one token, a number or an enumerator's name, with a `,`
// or a `}` after it. The expression's engine would clear the last operation's shape, push that one operand and end, so
// the value is the operand's, read here: of Zydis's tables in the RAD Debugger, a million and a half tokens of rows of
// bit-fields, most entries are such a token (#3743). False, with nothing taken, for any other entry. Always inlined: a
// range designator's value (tape_cc_init_range) is its second caller, which kept clang from inlining it into
// tape_cc_initializer, whose every table element reads it: sqlite3.c's plain -c ran 55K more instructions (#4252).
static inline __attribute__((always_inline)) bool tape_cc_constant_token(TapeCC* cc, TapeValue* out)
{
    const uint32_t after = tape_cc_peek(cc, 1);
    const uint32_t kind = tape_cc_peek(cc, 0);
    bool taken = false;
    uint32_t shape = 0;
    if (after == TAPE_COMMA || after == TAPE_RBRACE)
    {
        const uint32_t word = cc->data[cc->pos];
        if (BUSTER_TAPE_KIND_INT(kind))
        {
            *out = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = (int64_t)word };
            shape = kind == TAPE_INT_PATTERN ? BUSTER_TAPE_LAST_BIT_PATTERN : 0u;
            taken = true;
        }
        else if (kind == TAPE_IDENT && cc->bindings[word].kind == TAPE_VALUE_IMM)
        {
            // (An enumerator: the one name bound to a constant.)
            tape_value_copy(out, cc->bindings + word);
#if BUSTER_TAPE_DWARF
            tape_dwarf_enumerator_used(cc, word);
#endif
            taken = true;
        }
        else if (kind == TAPE_NUMBER)
        {
            *out = tape_cc_number_operand(cc, cc->tape->numbers + word);
            shape = tape_cc_number_shape(cc->tape->numbers + word);
            taken = cc->bail == NULL;
        }
        if (taken)
        {
            // (As the engine's first step does, tape_cc_push_op: an entry starts with no operation of its own, and the
            // operand's spelling is its shape. What the store asks of the value reads that shape, and the entry before
            // may have left one.)
            cc->last = shape;
            cc->pos += 1;
        }
    }
    return taken;
}

// An integer constant expression (a case's value, a static assertion's).
static int64_t tape_cc_constant_int(TapeCC* cc)
{
    TapeValue value;
    int64_t result = 0;
    if (tape_cc_constant(cc, &value))
    {
        // (A pointer is none: clang's error, #4714. A value a pointer cast made clang folds here, quietly.)
        if (value.kind != TAPE_VALUE_IMM || !tape_class_in(tape_cc_class(cc, value.type), BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_bail(cc, "an expression that isn't an integer constant where one is needed");
        }
        else
        {
            result = value.imm;
        }
    }
    return result;
}

#include "buster/compiler/c_tape_constants.c"

// What an initializer fills: a local at [rbp + base] (or its home's register, #3820), an aligned local through the
// address in that slot, or a static object at `offset` of a section.
typedef struct TapeInitTarget TapeInitTarget;
struct TapeInitTarget
{
    bool is_static;
    bool movable;              // a constant object in .rodata: an address in it moves it to .data.rel.ro
    bool indirect;
    uint8_t reg;               // a local's: rbp, or its home's register
    int32_t base;
    uint32_t section;
    uint32_t array_align;
    uint64_t offset;
    uint64_t size;             // the object's size so far (a static array without a size grows)
};

// One store, zero or copy to an aligned local. Reserve a register the copy/zero instructions don't take. It holds
// the address only through this emission; the frame slot keeps it across initializer expressions and their calls.
static __attribute__((noinline, cold)) TapeValue tape_cc_init_aligned_place(TapeCC* cc, int32_t base, uint32_t type, int32_t offset, TapeValue* value)
{
    if (value != NULL && value->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, value);
    }
    tape_cc_gp_evict(cc, TAPE_R10);
    tape_cc_gp_take(cc, TAPE_R10);
    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R10, TAPE_RBP, base);
    return (TapeValue){ .type = type, .kind = TAPE_VALUE_IND, .reg = TAPE_R10, .disp = offset };
}

static inline TapeValue tape_cc_init_place(TapeCC* cc, const TapeInitTarget* target, uint32_t type, uint64_t offset, TapeValue* value)
{
    return __builtin_expect(target->indirect, 0) ? tape_cc_init_aligned_place(cc, target->base, type, (int32_t)offset, value) :
        (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = target->reg, .disp = target->base + (int32_t)offset };
}

// A static object's bytes, with room up to `end` past its start.
static uint8_t* tape_cc_static_bytes(TapeCC* cc, TapeInitTarget* target, uint64_t end)
{
    TapeSectionBytes* const section = cc->compiled->sections + target->section;
    uint8_t* result = section->bytes + target->offset;
    if (end > target->size)
    {
        if (target->offset + end > section->capacity)
        {
            tape_cc_bail(cc, "a section is full");
            result = cc->compiled->scratch;
        }
        else
        {
            target->size = end;
            if (target->offset + end > section->used)
            {
                const uint64_t prev_used = section->used;
                section->used = target->offset + end;
                if (__builtin_expect(section->used >= (UINT64_C(3) << 19) && (cc->sec_huge_mask & (1u << target->section)) == 0, 0))
                {
                    cc->sec_huge_mask |= (uint16_t)(1u << target->section);
                    tape_arena_promote_huge_tail(cc->arena, section->bytes, section->capacity, prev_used);
                }
            }
        }
    }
    return result;
}

// Whether a bit-field certainly holds a constant: an integer that isn't negative and leaves a signed field its sign
// bit, and that no address's truth made (`shape`: `0 && &x` is a constant with the address's mark, which a _Bool's
// field asks of). tape_cc_conversion_check finds nothing to ask of such a constant (tape_bitfield_holds takes a value
// in the field's range, and the field's declared type is no narrower than the field), and every constant for a
// bit-field is sent to it otherwise, a table's rows one entry after another.
static inline bool tape_cc_bitfield_plain(const TapeCC* cc, const TapeValue* v, uint32_t from, uint32_t to, uint32_t type, uint32_t shape)
{
    bool plain = false;
    if (to == TAPE_CLASS_BITFIELD && v->kind == TAPE_VALUE_IMM && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) && (shape & BUSTER_TAPE_LAST_ADDRESS) == 0)
    {
        const TapeType* const field = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t sign = (field->flags & BUSTER_TAPE_TYPE_SIGNED) != 0 ? 1u : 0u;
        plain = field->bit_width > sign && field->bit_width - sign < 64u && ((uint64_t)v->imm >> (field->bit_width - sign)) == 0;
    }
    return plain;
}

// The expression about to be read is a brace's element (#4109): the bottom it will have, which tape_cc_bounds_check
// looks for, is set; the earlier one is returned for its caller to put back once the element is read (an element may
// hold a compound literal's braces).
static inline const TapeOp* tape_cc_brace_element(TapeCC* cc)
{
    const TapeOp* const earlier = cc->brace_base;
    cc->brace_base = cc->otop + 1;
    return earlier;
}

// The top value stored into the sub-object of `type` at `offset` of the target, and popped. `listed` is
// BUSTER_TAPE_LAST_LISTED where the value is a brace's own element (its frame's list written in braces, or a scalar
// object's braces), 0 otherwise: the conversion's check reads it with the value's shape (#4514).
// A static object's constant `v` of class `from` for an object of class `to` (`type`) at `offset`, where the masks of
// tape_cc_init_store found no pair of theirs: a __float128 and another arithmetic class (#4246), its bytes a 128-bit
// constant's halves where the object is one, else the converted constant's. Anything else isn't a scalar's pair.
static __attribute__((noinline, cold)) void tape_cc_f128_static(TapeCC* cc, TapeInitTarget* target, TapeValue* v, uint32_t from, uint32_t to, uint32_t type, uint64_t offset, uint32_t size)
{
    const uint32_t either = BUSTER_TAPE_CLASS_BIT(to) | BUSTER_TAPE_CLASS_BIT(from);
    const uint32_t arithmetic = BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASSES_WIDE128 | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) |
                                BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128);
    if ((either & BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128)) == 0 || (either & ~arithmetic) != 0)
    {
        tape_cc_bail(cc, "an initializer of an object that isn't scalar by a constant");
    }
    else
    {
        if (from != to)
        {
            tape_cc_convert(cc, v, from, type);
        }
        uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + size);
        if (cc->bail != NULL || v->kind != TAPE_VALUE_IMM)
        {
            tape_cc_bail(cc, "an initializer of an object that isn't scalar by a constant");
        }
        else if (to == TAPE_CLASS_F80)
        {
            tape_cc_f80_bytes(cc, v, bytes + offset);
        }
        else if (to == TAPE_CLASS_F128 || tape_class_in(to, BUSTER_TAPE_CLASSES_WIDE128))
        {
            uint64_t halves[2] = { 0, 0 };
            tape_cc_wide_halves(cc, v, halves, halves + 1);
            memcpy(bytes + offset, halves, 16);
        }
        else if (to == TAPE_CLASS_F32)
        {
            const float narrow = tape_imm_float(tape_cc_class(cc, v->type), v->imm);
            memcpy(bytes + offset, &narrow, 4);
        }
        else
        {
            memcpy(bytes + offset, &v->imm, size);
        }
    }
}

static void tape_cc_init_store(TapeCC* cc, TapeInitTarget* target, uint32_t type, uint64_t offset, const TapeValue* constant, uint32_t listed)
{
    const TapeValue* const value = target->is_static ? constant : cc->vtop;
    if (BUSTER_TAPE_TYPES_DIFFER(value->type, type))
    {
        // (The classes only the checks read: a static object's store takes its own below.)
        const uint32_t from = tape_cc_class(cc, value->type);
        const uint32_t to = tape_cc_class(cc, type);
        if (BUSTER_TAPE_POINTERS_DIFFER(value->type, type, from))
        {
            tape_cc_qualifier_check(cc, value, type);
        }
        else if (BUSTER_TAPE_ENUMS_DIFFER(value->type, type))
        {
            tape_cc_enum_conversion(cc, value->type, type);
        }
        if (__builtin_expect(BUSTER_TAPE_CONVERSION_TARGET(from, to), 0) && BUSTER_TAPE_CONVERSION_SUSPECT(value, from, to, cc->last) && !tape_cc_bitfield_plain(cc, value, from, to, type, cc->last))
        {
            // A static object's initializer is checked wherever it is; a local one's where its statement is reached, as
            // clang's, which keeps a brace initializer's warning in an operand a constant skips, `0 && (char){300}`.
            tape_cc_conversion_check(cc, value, type, cc->last | listed, target->is_static ? BUSTER_TAPE_GATE_NONE : BUSTER_TAPE_GATE_REACHED);
        }
    }
    if (!target->is_static)
    {
        cc->init_runtime |= (uint32_t)(cc->vtop->kind != TAPE_VALUE_IMM);
        cc->init_imm = cc->vtop->imm;
        cc->init_type = cc->vtop->type;
        TapeValue place = tape_cc_init_place(cc, target, type, offset, cc->vtop);
        tape_cc_store(cc, &place, cc->vtop);
        tape_cc_release(cc, &place);
        cc->vtop -= 1;
    }
    else
    {
        TapeValue v = *constant;
        const uint32_t to = tape_cc_class(cc, type);
        const uint32_t from = tape_cc_class(cc, v.type);
        const uint32_t size = tape_cc_size(cc, type);
        // The constants written below: a scalar or a long double by one, a 128-bit integer by an integer, a pointer or
        // another 128-bit constant, and an integer by a 128-bit one (its low bytes, its truth for a _Bool). Masks
        // without a call or a branch: every static scalar's initializer comes here (#3817's G2).
        const uint32_t plain_classes = BUSTER_TAPE_CLASSES_SCALAR | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80);
        const uint32_t to_bit = BUSTER_TAPE_CLASS_BIT(to);
        const uint32_t from_bit = BUSTER_TAPE_CLASS_BIT(from);
        const uint32_t to_wide = (uint32_t)((to_bit & BUSTER_TAPE_CLASSES_WIDE128) != 0);
        const uint32_t to_complex = (uint32_t)((to_bit & BUSTER_TAPE_CLASSES_COMPLEX) != 0);
        const uint32_t plain_pair = (uint32_t)((to_bit & plain_classes) != 0) & (uint32_t)((from_bit & plain_classes) != 0);
        const uint32_t complex_pair = to_complex & (uint32_t)((from_bit & (BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80))) != 0);
        const uint32_t wide_pair = (to_wide & (uint32_t)((from_bit & (BUSTER_TAPE_CLASSES_GP | BUSTER_TAPE_CLASSES_WIDE128)) != 0)) |
                                   ((uint32_t)((from_bit & BUSTER_TAPE_CLASSES_WIDE128) != 0) & (uint32_t)((to_bit & BUSTER_TAPE_CLASSES_INTEGER) != 0));
        if (v.kind == TAPE_VALUE_ADDR_GLOBAL)
        {
            if (size != 8u || !tape_class_in(to, BUSTER_TAPE_CLASSES_GP))
            {
                tape_cc_bail(cc, "an address in an initializer of an object that isn't pointer sized");
            }
            else
            {
                if (target->movable && target->section == TAPE_SECTION_RODATA)
                {
                    // The constant object has a relocation after all: it moves to .data.rel.ro.
                    TapeSectionBytes* const rodata = cc->compiled->sections + TAPE_SECTION_RODATA;
                    const uint32_t align = target->array_align != 0 ? target->array_align : (target->offset & 15u) == 0 ? 16u : 8u;
                    const uint64_t moved = tape_object_reserve(cc->compiled, TAPE_SECTION_RELRO, target->size, align);
                    if (moved != UINT64_MAX)
                    {
                        memcpy(cc->compiled->sections[TAPE_SECTION_RELRO].bytes + moved, rodata->bytes + target->offset, target->size);
                        memset(rodata->bytes + target->offset, 0, target->size);
                        rodata->used = target->offset;
                        target->section = TAPE_SECTION_RELRO;
                        target->offset = moved;
                    }
                }
                uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + 8u);
                memset(bytes + offset, 0, 8);
                // (An override can't take back the relocation: tape_cc_init_resolve.)
                cc->init_kept += 1;
                if (__builtin_expect(cc->wide_pending, 0))
                {
                    tape_cc_wide_reloc(cc, target->section, target->offset + offset, v.sym);
                }
                else
                {
                    tape_object_reloc(cc->compiled, target->section, target->offset + offset, v.sym, v.disp, R_X86_64_64);
                }
            }
        }
        else if (to == TAPE_CLASS_BITFIELD)
        {
            const TapeType* const field = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
            if (__builtin_expect(field->inner >= BUSTER_TAPE_ENUM_HANDLE, 0))
            {
                tape_cc_enum_conversion(cc, value->type, field->inner);
            }
            if (!tape_class_in(from, BUSTER_TAPE_CLASSES_GP | BUSTER_TAPE_CLASSES_WIDE128) ||
                (field->size > 8u && !tape_cc_bitfield_wide128(field)))
            {
                tape_cc_bail(cc, "a bit-field initializer the path doesn't write");
            }
            else if (tape_cc_bitfield_wide128(field))
            {
                // A __int128 field's unit (#4246): its at most seventeen bytes read, masked and written through a
                // host 128-bit word, the value from a wide constant's halves or a narrower one's extension.
                typedef unsigned __int128 TapeU128;
                const uint32_t cnt = field->count != 0 ? field->count : field->size;
                uint8_t* const unit_bytes = tape_cc_static_bytes(cc, target, offset + cnt) + offset;
                TapeU128 unit = 0;
                memcpy(&unit, unit_bytes, cnt <= 16u ? cnt : 16u);
                TapeU128 bits = 0;
                if (tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128))
                {
                    uint64_t halves[2] = { 0, 0 };
                    tape_cc_wide_halves(cc, &v, halves, halves + 1);
                    bits = ((TapeU128)halves[1] << 64) | halves[0];
                }
                else if (tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED))
                {
                    bits = (TapeU128)(__int128)v.imm;
                }
                else
                {
                    bits = (TapeU128)(uint64_t)v.imm;
                }
                const TapeU128 field_mask = field->bit_width >= 128u ? ~(TapeU128)0 : (((TapeU128)1 << field->bit_width) - 1u);
                const TapeU128 mask = field_mask << field->bit_offset;
                unit = (unit & ~mask) | ((bits & field_mask) << field->bit_offset);
                memcpy(unit_bytes, &unit, cnt <= 16u ? cnt : 16u);
                if (cnt > 16u)
                {
                    // A packed field's seventeenth byte: its bits are the value's past 128 - bit_offset.
                    const uint64_t extra_mask = (uint64_t)(field_mask >> (128u - field->bit_offset));
                    const uint64_t put = (uint64_t)((bits & field_mask) >> (128u - field->bit_offset));
                    unit_bytes[16] = (uint8_t)((unit_bytes[16] & ~extra_mask) | (put & extra_mask));
                }
            }
            else
            {
                // The unit, of 1, 2, 4 or 8 bytes (a long's too, #3820), is read and written by its size's own load
                // and store. A copy of `size` bytes through a word of the stack is written in pieces that the word's
                // load then waits for; and a table's row fills one unit field after field, so the next read of it
                // must be able to take this write from the store buffer: Zydis's rows in the RAD Debugger spent 5% of
                // that unit's compile waiting there (#3743). (A packed one's unit that would pass its record's end has
                // only its bytes in the record, TapeType.count, copied through a word: those are rare.)
                const uint64_t mask = field->bit_width >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << field->bit_width) - 1u;
                // (A _Bool bit-field's value is its truth.)
                const uint64_t value = tape_cc_class(cc, field->inner) == TAPE_CLASS_BOOL ? (uint64_t)(v.imm != 0) : (uint64_t)v.imm;
                const uint64_t keep = ~(mask << field->bit_offset);
                const uint64_t put = (value & mask) << field->bit_offset;
                const uint32_t cnt = field->count != 0 ? field->count : field->size;
                uint8_t* const unit_bytes = tape_cc_static_bytes(cc, target, offset + cnt) + offset;
                if (cnt == 4u)
                {
                    uint32_t unit;
                    memcpy(&unit, unit_bytes, 4);
                    unit = (uint32_t)((unit & keep) | put);
                    memcpy(unit_bytes, &unit, 4);
                }
                else if (cnt == 8u)
                {
                    uint64_t unit;
                    memcpy(&unit, unit_bytes, 8);
                    unit = (unit & keep) | put;
                    memcpy(unit_bytes, &unit, 8);
                }
                else if (cnt == 2u)
                {
                    uint16_t unit;
                    memcpy(&unit, unit_bytes, 2);
                    unit = (uint16_t)((unit & keep) | put);
                    memcpy(unit_bytes, &unit, 2);
                }
                else if (cnt == 1u)
                {
                    unit_bytes[0] = (uint8_t)((unit_bytes[0] & keep) | put);
                }
                else
                {
                    // Exact-width bit-decomposed load/store for packed 3/5/6/7-byte bitfield spans (zero memcpy calls,
                    // zero stack store-forwarding stalls on Zydis packed tables).
                    uint64_t unit = 0;
                    uint32_t off = 0;
                    if ((cnt & 4u) != 0)
                    {
                        uint32_t w4;
                        memcpy(&w4, unit_bytes, 4);
                        unit = w4;
                        off = 4u;
                    }
                    if ((cnt & 2u) != 0)
                    {
                        uint16_t w2;
                        memcpy(&w2, unit_bytes + off, 2);
                        unit |= (uint64_t)w2 << (off * 8u);
                        off += 2u;
                    }
                    if ((cnt & 1u) != 0)
                    {
                        unit |= (uint64_t)unit_bytes[off] << (off * 8u);
                    }
                    unit = (unit & keep) | put;
                    off = 0;
                    if ((cnt & 4u) != 0)
                    {
                        const uint32_t w4 = (uint32_t)unit;
                        memcpy(unit_bytes, &w4, 4);
                        off = 4u;
                    }
                    if ((cnt & 2u) != 0)
                    {
                        const uint16_t w2 = (uint16_t)(unit >> (off * 8u));
                        memcpy(unit_bytes + off, &w2, 2);
                        off += 2u;
                    }
                    if ((cnt & 1u) != 0)
                    {
                        unit_bytes[off] = (uint8_t)(unit >> (off * 8u));
                    }
                }
            }
        }
        else if ((plain_pair | wide_pair | complex_pair) == 0)
        {
            // A __float128 beside another arithmetic class, cold (#4246); else no scalar's pair.
            tape_cc_f128_static(cc, target, &v, from, to, type, offset, size);
        }
        else if (complex_pair != 0)
        {
            const uint32_t real_cls = to == TAPE_CLASS_CF32 ? TAPE_CLASS_F32 : (to == TAPE_CLASS_CF64 ? TAPE_CLASS_F64 : TAPE_CLASS_F80);
            const uint32_t real_type = real_cls == TAPE_CLASS_F32 ? BUSTER_TAPE_T_FLOAT : (real_cls == TAPE_CLASS_F64 ? BUSTER_TAPE_T_DOUBLE : BUSTER_TAPE_T_LDOUBLE);
            if (from != real_cls)
            {
                tape_cc_convert(cc, &v, from, real_type);
            }
            uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + size);
            if (real_cls == TAPE_CLASS_F80)
            {
                tape_cc_f80_bytes(cc, &v, bytes + offset);
            }
            else if (real_cls == TAPE_CLASS_F32)
            {
                const float narrow = tape_imm_float(tape_cc_class(cc, v.type), v.imm);
                memcpy(bytes + offset, &narrow, 4);
            }
            else
            {
                memcpy(bytes + offset, &v.imm, 8);
            }
        }
        else
        {
            if (from != to)
            {
                tape_cc_convert(cc, &v, from, type);
            }
            uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + size);
            if (to == TAPE_CLASS_F80)
            {
                tape_cc_f80_bytes(cc, &v, bytes + offset);
            }
            else if (to_wide != 0)
            {
                // Both halves: an extended 64-bit constant's or a pool entry's (tape_cc_wide_halves).
                uint64_t halves[2] = { 0, 0 };
                tape_cc_wide_halves(cc, &v, halves, halves + 1);
                memcpy(bytes + offset, halves, 16);
            }
            else if (to == TAPE_CLASS_F32)
            {
                const float narrow = tape_imm_float(tape_cc_class(cc, v.type), v.imm);
                memcpy(bytes + offset, &narrow, 4);
            }
            else
            {
                memcpy(bytes + offset, &v.imm, size);
            }
        }
    }
}

// A string's array joins the walk's hull (TapeInitTrack.string_low/high), which a brace-elided entry that enters an
// aggregate overlapping it leaves for the full pipeline (#4366, `{ .str = "aaa", .c = 1, 'X' }`).
static void tape_cc_init_string_hull(TapeInitTrack* track, uint64_t begin, uint64_t end)
{
    if (track->string_low == track->string_high)
    {
        track->string_low = begin;
        track->string_high = end;
    }
    else
    {
        track->string_low = begin < track->string_low ? begin : track->string_low;
        track->string_high = end > track->string_high ? end : track->string_high;
    }
}

static inline bool tape_cc_init_in_string(const TapeInitTrack* track, uint64_t begin, uint64_t end)
{
    return track->string_low < track->string_high && begin < track->string_high && track->string_low < end;
}

// A brace-elided entry that reaches a string's array, when the walk's only string array is that one, replaces the array
// as a braced list does: clang rebuilds it, so its bytes are zero but the entries the walk writes into it (#4366).
// Returns false, and changes nothing, where the hull is another array's or several strings' (the path leaves).
static bool tape_cc_init_string_rebuild(TapeCC* cc, TapeInitTarget* target, TapeInitTrack* track, uint32_t type, uint64_t offset)
{
    const uint64_t size = tape_cc_size(cc, type);
    const bool whole = track->string_low == offset * 8u && track->string_high == (offset + size) * 8u;
    if (whole && cc->bail == NULL)
    {
        if (target->is_static)
        {
            uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + size);
            memset(bytes + offset, 0, size);
        }
        else
        {
            TapeValue place = tape_cc_init_place(cc, target, type, offset, NULL);
            tape_cc_zero(cc, &place, (uint32_t)size);
            tape_cc_release(cc, &place);
        }
        track->string_low = 0;
        track->string_high = 0;
    }
    return whole;
}

// String literals at the current token initialize the char array of `type` at `offset`, a member of a sub-object where
// `nested` says so. Returns the array's element count (the literal's, with its NUL, for an array without a size).
static uint32_t tape_cc_init_string(TapeCC* cc, TapeInitTarget* target, uint32_t type, uint64_t offset, TapeInitTrack* track, bool nested)
{
    const TapeType* const array = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const bool flexible = (array->flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0;
    // The literal's bytes, joined, in the strings' section (a local's are copied from there).
    TapeValue literal;
    tape_cc_string_operand(cc, &literal, !target->is_static);
    const uint32_t length = cc->types[literal.type >> BUSTER_TAPE_TYPE_SHIFT].count;
    const uint32_t count = flexible ? length : array->count;
    const uint32_t element = tape_cc_class(cc, cc->types[literal.type >> BUSTER_TAPE_TYPE_SHIFT].inner);
    if (__builtin_expect(element != TAPE_CLASS_I8 && element != TAPE_CLASS_U8, 0))
    {
        // A wide literal's (L, u or U): clang's "initializing char array with wide string literal" (#4715).
        tape_cc_bail(cc, "a wide string literal initializing a char array");
    }
    else if (length - 1u > count)
    {
        tape_cc_bail(cc, "a string longer than the array it initializes");
    }
    else if (__builtin_expect(flexible && (nested || (offset != 0 && !target->is_static)), 0))
    {
        // An automatic object's flexible array member (a sub-object's is at an offset past 0) initialized is clang's
        // error (#4332), and so is a static object's sub-object's (#4519), as tape_cc_init_sub_frame says.
        tape_cc_bail(cc, "a flexible array member initialized in an automatic object or a sub-object");
    }
    else if (cc->bail == NULL)
    {
        const uint32_t copied = length < count ? length : count;
        if (track != NULL && count != 0)
        {
            tape_cc_init_string_hull(track, offset * 8u, (offset + count) * 8u);
        }
        if (target->is_static)
        {
            // The array's every byte, as a local's: the zeros past the literal too, over an entry this one overrides.
            const uint8_t* const source = cc->compiled->sections[TAPE_SECTION_STRINGS].bytes + literal.disp;
            uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + count);
            memcpy(bytes + offset, source, copied);
            memset(bytes + offset + copied, 0, count - copied);
            // The literal itself isn't used: the strings' section gives its bytes back.
            cc->compiled->sections[TAPE_SECTION_STRINGS].used = (uint64_t)literal.disp;
        }
        else
        {
            TapeValue place = tape_cc_init_place(cc, target, type, offset, NULL);
            tape_cc_copy_record(cc, &place, &literal, copied);
            if (count > copied)
            {
                place.disp += (int32_t)copied;
                tape_cc_zero(cc, &place, count - copied);
            }
            tape_cc_release(cc, &place);
        }
    }
    return count;
}

#define BUSTER_TAPE_INIT_FRAMES 32u

typedef struct TapeInitFrame TapeInitFrame;
struct TapeInitFrame
{
    uint32_t type;
    uint64_t offset;
    uint32_t index;            // the next element or member
    uint32_t count;            // elements, or members (1 for a union)
    uint32_t high;             // the highest index initialized, plus one
    bool braced;
    bool is_array;
    bool automatic;            // an automatic object's: a flexible array member in it isn't initialized (#4332)
    uint8_t literal;           // a compound literal's list (tape_cc_init_compound): 1 plus the parentheses its `}` closes
};

static bool tape_cc_is_char_array(const TapeCC* cc, uint32_t type)
{
    bool result = false;
    if (tape_cc_class(cc, type) == TAPE_CLASS_ARRAY)
    {
        const uint32_t element = tape_cc_class(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner);
        result = element == TAPE_CLASS_I8 || element == TAPE_CLASS_U8;
    }
    return result;
}

static void tape_cc_init_frame(const TapeCC* cc, TapeInitFrame* frame, uint32_t type, uint64_t offset, bool braced, bool automatic)
{
    const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    frame->type = type;
    frame->offset = offset;
    frame->index = 0;
    frame->high = 0;
    frame->braced = braced;
    frame->is_array = record->kind == TAPE_TYPE_ARRAY;
    frame->automatic = automatic;
    frame->literal = 0;
    frame->count = frame->is_array ? ((record->flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0 ? UINT32_MAX : record->count) : (record->kind == TAPE_TYPE_UNION ? (record->count != 0 ? 1u : 0u) : record->count);
}

// A sub-object's frame at frames[depth], below frames[depth - 1]. A flexible array member initialized, but by an
// empty list, is clang's error in an automatic object, and in a static one's sub-object (CheckFlexibleArrayInit, #4332).
static void tape_cc_init_sub_frame(TapeCC* cc, TapeInitFrame* frames, uint32_t depth, uint32_t type, uint64_t offset, bool braced)
{
    const bool automatic = frames[depth - 1u].automatic;
    tape_cc_init_frame(cc, &frames[depth], type, offset, braced, automatic);
    const bool empty = braced && tape_cc_peek(cc, 0) == TAPE_RBRACE;
    if (__builtin_expect(frames[depth].count == UINT32_MAX, 0) && (automatic || depth > 1u) && !empty)
    {
        tape_cc_bail(cc, "a flexible array member initialized in an automatic object or a sub-object");
    }
}

// The sub-object a frame's cursor is at.
static void tape_cc_init_cursor(const TapeCC* cc, const TapeInitFrame* frame, uint32_t* type, uint64_t* offset)
{
    const TapeType* const record = cc->types + (frame->type >> BUSTER_TAPE_TYPE_SHIFT);
    if (frame->is_array)
    {
        *type = record->inner;
        *offset = frame->offset + (uint64_t)frame->index * tape_cc_size(cc, record->inner);
    }
    else
    {
        const TapeMember* const member = cc->members + record->first + frame->index;
        *type = member->type;
        *offset = frame->offset + member->offset;
    }
}

// A member designator `.name` in the innermost frame: its index there. A member of an anonymous record the frame's
// record holds is reached through it: the anonymous record's own frame is pushed, unbraced, as a further designator's.
static void tape_cc_init_designate(TapeCC* cc, TapeInitFrame* frames, uint32_t* depth, uint32_t name)
{
    bool descending = true;
    while (descending && cc->bail == NULL)
    {
        TapeInitFrame* const f = frames + *depth - 1u;
        const TapeType* const record = cc->types + (f->type >> BUSTER_TAPE_TYPE_SHIFT);
        // The member's index, from the member table: its own, or the anonymous member that holds it (#4387).
        const uint32_t found = f->is_array ? UINT32_MAX : tape_cc_member_index_of(cc, f->type >> BUSTER_TAPE_TYPE_SHIFT, name);
        const uint32_t index = found != UINT32_MAX ? found : record->count;
        if (index == record->count)
        {
            tape_cc_bail(cc, "a member designator that names no member");
        }
        else
        {
            f->index = index;
            // A union's designated member is the one initialized (TapeCC.init_unions counts the choices).
            f->count = record->kind == TAPE_TYPE_UNION ? index + 1u : f->count;
            cc->init_unions += (uint32_t)(record->kind == TAPE_TYPE_UNION);
            if (cc->members[record->first + index].name == name)
            {
                descending = false;
            }
            else if (*depth >= BUSTER_TAPE_INIT_FRAMES)
            {
                tape_cc_bail(cc, "an initializer nested too deep for the path");
            }
            else
            {
                uint32_t sub_type;
                uint64_t sub_offset;
                tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
                f->index += 1;
                f->high = f->index > f->high ? f->index : f->high;
                tape_cc_init_sub_frame(cc, frames, *depth, sub_type, sub_offset, false);
                *depth += 1;
            }
        }
    }
}

// -Winitializer-overrides (#3820, #4203, #4218). Without a designator a list's entries go forward through the object,
// and none can write what an earlier one did; so the walk keeps, in bits of the object, only where its entries since
// the last jump started (TapeInitTrack): a jump is a designator for a place other than the walk's next, or a braced
// list that closed before its end (the rest of its sub-object is zero, not written). A jump logs those entries as a
// run in TapeCC.init_spans, in the order the walk wrote them, which takes one store whatever the order of the
// designators. Once a jump went back below the highest place a jump left, a braced list that may meet a run is logged
// too (it replaces its whole sub-object), and a local's record's value is logged wherever it is (a later list or value
// replaces it). The walk's end asks the whole log at once (tape_cc_init_resolve) whether a run met a later entry, and
// clang names any that does. A union's entry spans the union; a bit-field's place is its first bit; a string's or a
// record's value is one entry for its whole sub-object.
//
// Under -w clang is silent, and the unit stays where the path writes clang's object: a later entry writes over an
// earlier one's place, and the resolve zeroes what a replacing list left of earlier entries. It leaves, as without -w,
// where an overridden run held what the path can't take back (TapeCC.init_kept: a static object's address, whose
// relocation would stay, and a local's value whose expression had an effect, which clang doesn't evaluate), where a
// local's record's value with an effect was replaced (clang doesn't evaluate it either), and where the walk chose a
// union's member (clang drops the other member's bytes). A local's value without an effect, a load's included, is
// written over as a constant is (RAD's `arena_alloc(...)`: defaults read from globals, then the caller's).

#define BUSTER_TAPE_INIT_RUN 1u          // entries written over [start, end)
#define BUSTER_TAPE_INIT_KEPT 2u         // a run that holds an entry an override can't take back
#define BUSTER_TAPE_INIT_LIST 4u         // a braced list's sub-object, which the list replaces (written by runs)
#define BUSTER_TAPE_INIT_RECORD 8u       // a local's record's value with an effect (written by its run)
#define BUSTER_TAPE_INIT_KEY_BITS 24u    // tape_cc_init_resolve's keys: a place above an endpoint's index
#define BUSTER_TAPE_INIT_LOG_MAX (1u << (BUSTER_TAPE_INIT_KEY_BITS - 1u))

// The place of a frame's cursor in bits, or the frame's end where it is full.
static uint64_t tape_cc_init_bit(const TapeCC* cc, const TapeInitFrame* f)
{
    uint64_t bit = (f->offset + tape_cc_size(cc, f->type)) * 8u;
    if (f->index < f->count)
    {
        uint32_t type;
        uint64_t offset;
        tape_cc_init_cursor(cc, f, &type, &offset);
        const uint32_t first = tape_cc_class(cc, type) == TAPE_CLASS_BITFIELD ? cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].bit_offset : 0u;
        bit = offset * 8u + first;
    }
    return bit;
}

// Where the walk's current run ends, at a designator or a list's close: the cursor of its innermost frame, or that
// frame's end where it is full (#4252). Not the place of the next entry without a designator, an outer frame's next
// member: between the two is only padding, which a run that went back over it would count as an override clang
// doesn't see (`{ .h = { .b = 2, .a = 1 } }` of a record whose h, two chars, a long follows).
static uint64_t tape_cc_init_position(const TapeCC* cc, const TapeInitFrame* frames, uint32_t depth)
{
    return tape_cc_init_bit(cc, frames + depth - 1u);
}

// The assignments, ++, -- and calls compiled so far: an initializer's entry that adds none has no effect to lose when a
// later entry overrides it (a load is no effect; wider: a volatile one, which the path doesn't keep).
static inline uint32_t tape_cc_init_effects(const TapeCC* cc)
{
    return cc->seq_mods + cc->calls;
}

// A walk's track: its log starts at the log's end.
static inline TapeInitTrack tape_cc_init_track(const TapeCC* cc)
{
    return (TapeInitTrack){ .low = UINT64_MAX, .base = cc->init_span_count, .kept = cc->init_kept, .unions = cc->init_unions };
}

// The walk's log takes [start, end) of `kind`. A run that starts where the walk's last entry, a run, ends extends it:
// nothing came between them.
static __attribute__((noinline, cold)) void tape_cc_init_log(TapeCC* cc, const TapeInitTrack* track, uint64_t start, uint64_t end, uint32_t kind)
{
    const uint32_t count = cc->init_span_count;
    const uint32_t last = count - 1u;
    if (count > track->base && (kind & cc->init_kinds[last] & BUSTER_TAPE_INIT_RUN) != 0 && cc->init_spans[last * 2u + 1u] == start)
    {
        cc->init_spans[last * 2u + 1u] = end;
        cc->init_kinds[last] |= (uint8_t)kind;
    }
    else
    {
        if (count >= cc->init_span_capacity)
        {
            const uint32_t capacity = cc->init_span_capacity == 0 ? 64u : cc->init_span_capacity * 2u;
            // The pairs, then the kinds.
            uint64_t* const grown = capacity <= BUSTER_TAPE_INIT_LOG_MAX ? (uint64_t*)tape_arena_span(cc->arena, (uint64_t)capacity * 17u) : NULL;
            if (grown == NULL)
            {
                tape_cc_bail(cc, "an initializer with too many designators for the path");
            }
            else
            {
                uint8_t* const kinds = (uint8_t*)(grown + (uint64_t)capacity * 2u);
                if (count != 0)
                {
                    memcpy(grown, cc->init_spans, (size_t)count * 16u);
                    memcpy(kinds, cc->init_kinds, count);
                }
                cc->init_spans = grown;
                cc->init_kinds = kinds;
                cc->init_span_capacity = capacity;
            }
        }
        if (count < cc->init_span_capacity)
        {
            cc->init_spans[count * 2u] = start;
            cc->init_spans[count * 2u + 1u] = end;
            cc->init_kinds[count] = (uint8_t)kind;
            cc->init_span_count = count + 1u;
        }
    }
}

// The walk goes from `position` to `target`: its entries since the last jump are a run, which holds what an override
// can't take back where a store of one came since the run started.
static __attribute__((noinline, cold)) void tape_cc_init_jump(TapeCC* cc, TapeInitTrack* track, uint64_t position, uint64_t target)
{
    const uint64_t start = track->run_start;
    if (position > start)
    {
        const uint32_t kept = cc->init_kept != track->kept ? BUSTER_TAPE_INIT_KEPT : 0u;
        tape_cc_init_log(cc, track, start, position, BUSTER_TAPE_INIT_RUN | kept);
        track->low = start < track->low ? start : track->low;
        track->high = position > track->high ? position : track->high;
    }
    track->kept = cc->init_kept;
    track->run_start = target;
    track->checking |= (uint32_t)(target < track->high);
}

// A braced list closes (`depth`, its frame's, with the frames to `inner` the cursor went into without braces) before
// its end, or it is the walk's last once a jump went back: the walk jumps to the list's end.
static __attribute__((noinline, cold)) void tape_cc_init_closed(TapeCC* cc, TapeInitTrack* track, const TapeInitFrame* frames, uint32_t inner, uint32_t depth)
{
    const uint64_t position = tape_cc_init_position(cc, frames, inner);
    const TapeInitFrame* const list = frames + depth - 1u;
    const uint64_t end = (list->offset + tape_cc_size(cc, list->type)) * 8u;
    // (A flexible array member's list has no size.)
    tape_cc_init_jump(cc, track, position, end > position ? end : position);
}

// A braced list for the sub-object of `type` at `offset`, once a jump went back: it replaces the whole sub-object. It
// is logged where a run may be under it: no logged run ends past its start and starts before its end otherwise, and
// the walk's current one ends where the list starts.
static __attribute__((noinline, cold)) void tape_cc_init_braced(TapeCC* cc, const TapeInitTrack* track, uint32_t type, uint64_t offset)
{
    const uint64_t start = offset * 8u;
    const uint64_t end = (offset + tape_cc_size(cc, type)) * 8u;
    if (end > track->low && start < track->high)
    {
        tape_cc_init_log(cc, track, start, end, BUSTER_TAPE_INIT_LIST);
    }
}

// tape_cc_init_resolve's words, kept from one walk's to the next.
static uint64_t* tape_cc_init_words(TapeCC* cc, uint64_t words)
{
    if (words > cc->init_scratch_words)
    {
        const uint64_t grown = words > cc->init_scratch_words * 2u ? words : cc->init_scratch_words * 2u;
        cc->init_scratch = (uint64_t*)tape_arena_span(cc->arena, grown * 8u);
        cc->init_scratch_words = cc->init_scratch != NULL ? grown : 0u;
    }
    return cc->init_scratch;
}

// `count` keys sorted by their bits above BUSTER_TAPE_INIT_KEY_BITS, stably: LSD radix passes of a byte, each over a
// byte in which some key differs from the first (as check_initializer_live's). The keys end in `keys` or in `spare`:
// the result says which.
static uint64_t* tape_cc_init_sort(uint64_t* keys, uint64_t* spare, uint32_t count)
{
    uint64_t varying = 0;
    for (uint32_t i = 1; i < count; i += 1)
    {
        varying |= keys[i] ^ keys[0];
    }
    uint64_t* from = keys;
    uint64_t* to = spare;
    for (uint32_t shift = BUSTER_TAPE_INIT_KEY_BITS; shift < 64u; shift += 8u)
    {
        if (((varying >> shift) & 255u) != 0)
        {
            uint32_t counts[256] = { 0 };
            for (uint32_t i = 0; i < count; i += 1)
            {
                counts[(from[i] >> shift) & 255u] += 1;
            }
            uint32_t sum = 0;
            for (uint32_t digit = 0; digit < 256u; digit += 1)
            {
                const uint32_t here = counts[digit];
                counts[digit] = sum;
                sum += here;
            }
            for (uint32_t i = 0; i < count; i += 1)
            {
                const uint32_t digit = (uint32_t)(from[i] >> shift) & 255u;
                to[counts[digit]] = from[i];
                counts[digit] += 1;
            }
            uint64_t* const swapped = from;
            from = to;
            to = swapped;
        }
    }
    return from;
}

// The resolve's union-find: the first segment at or past `s` that the sweep didn't mark yet (a marked one's `next` is
// the one after it; the last segment's is itself, past every entry).
static inline uint32_t tape_cc_init_unmarked(uint32_t* next, uint32_t s)
{
    uint32_t at = s;
    while (next[at] != at)
    {
        next[at] = next[next[at]];
        at = next[at];
    }
    return at;
}

// Zeroes bits [from, to) of a static object's bytes.
static void tape_cc_init_clear(uint8_t* bytes, uint64_t from, uint64_t to)
{
    uint64_t bit = from;
    while (bit < to && (bit & 7u) != 0)
    {
        bytes[bit >> 3] &= (uint8_t)~(1u << (bit & 7u));
        bit += 1;
    }
    const uint64_t whole = to & ~(uint64_t)7u;
    if (bit < whole)
    {
        memset(bytes + (bit >> 3), 0, (size_t)((whole - bit) >> 3));
        bit = whole;
    }
    while (bit < to)
    {
        bytes[bit >> 3] &= (uint8_t)~(1u << (bit & 7u));
        bit += 1;
    }
}

// Bits [from, to) of the object a replacing list left of earlier entries are zero: a static object's bytes, a local's
// stores at the walk's end (after every entry's). A local's bits that aren't whole bytes leave.
static void tape_cc_init_zero_stale(TapeCC* cc, TapeInitTarget* target, uint32_t type, uint64_t from, uint64_t to)
{
    if (target->is_static)
    {
        tape_cc_init_clear(cc->compiled->sections[target->section].bytes + target->offset, from, to);
    }
    else if (((from | to) & 7u) != 0)
    {
        tape_cc_bail(cc, "a braced initializer under -w that replaces part of a bit-field's unit a local's earlier one wrote");
    }
    else
    {
        TapeValue place = tape_cc_init_place(cc, target, type, from >> 3, NULL);
        tape_cc_zero(cc, &place, (uint32_t)((to - from) >> 3));
        tape_cc_release(cc, &place);
    }
}

// The walk's log at its end, where a jump went back (#4203, #4218): whether a run met a later entry, which clang names,
// and under -w whether the path wrote clang's object, which it finishes. A log of runs alone, each below the one before
// it (designators that go down), meets nothing: one pass over the log shows it; runs alone in another order meet
// nothing where, sorted by their starts, each ends at or before the next one starts. Otherwise the log's endpoints are
// sorted by place (tape_cc_init_sort), which cuts the object into segments, and two sweeps of the log mark each segment
// with the earliest run and the latest run or list that covers it, a union-find skipping the marked ones so that each
// segment is marked once (each sweep is one entry after another, in the walk's order, as the overrides are): a run
// that finds a segment marked by the backward sweep was overridden, and a segment a list marked over an earlier run's
// is what the list left of that run. A third sweep marks each segment with the latest list or record's value over it:
// a record's value that finds one marked was replaced.
static __attribute__((noinline, cold)) void tape_cc_init_resolve(TapeCC* cc, const TapeInitTrack* track, TapeInitTarget* target, uint32_t type)
{
    const uint32_t n = cc->init_span_count - track->base;
    const uint64_t* const spans = cc->init_spans + (uint64_t)track->base * 2u;
    const uint8_t* const kinds = cc->init_kinds + track->base;
    uint32_t all_kinds = n != 0 ? kinds[0] : 0u;
    uint32_t descending = 1;
    for (uint32_t i = 1; i < n; i += 1)
    {
        all_kinds |= kinds[i];
        descending &= (uint32_t)(spans[i * 2u + 1u] <= spans[(i - 1u) * 2u]);
    }
    const bool runs = (all_kinds & ~(BUSTER_TAPE_INIT_RUN | BUSTER_TAPE_INIT_KEPT)) == 0;
    bool apart = n < 2u || (runs && descending != 0);
    uint64_t* const scratch = apart ? NULL : tape_cc_init_words(cc, (uint64_t)n * 10u + 1u);
    if (!apart && scratch == NULL)
    {
        tape_cc_bail(cc, "an initializer with too many designators for the path");
    }
    else if (!apart && runs)
    {
        // Runs alone in another order: sorted by their starts, each must end at or before the next one's.
        uint64_t highest = 0;
        for (uint32_t i = 0; i < n; i += 1)
        {
            highest |= spans[i * 2u + 1u];
            scratch[i] = spans[i * 2u] << BUSTER_TAPE_INIT_KEY_BITS | i;
        }
        const uint64_t* const sorted = tape_cc_init_sort(scratch, scratch + n, n);
        uint32_t meets = 0;
        for (uint32_t k = 1; k < n; k += 1)
        {
            const uint64_t previous = sorted[k - 1u] & (((uint64_t)1 << BUSTER_TAPE_INIT_KEY_BITS) - 1u);
            meets |= (uint32_t)(spans[previous * 2u + 1u] > sorted[k] >> BUSTER_TAPE_INIT_KEY_BITS);
        }
        apart = (highest >> (64u - BUSTER_TAPE_INIT_KEY_BITS)) == 0 && meets == 0;
    }
    if (!apart && cc->bail == NULL)
    {
        const uint32_t ends = n * 2u;
        const uint64_t index_mask = ((uint64_t)1 << BUSTER_TAPE_INIT_KEY_BITS) - 1u;
        uint64_t* const keys = scratch;
        uint64_t* const spare = scratch + ends;
        uint64_t highest = 0;
        for (uint32_t e = 0; e < ends; e += 1)
        {
            highest |= spans[e];
            keys[e] = spans[e] << BUSTER_TAPE_INIT_KEY_BITS | e;
        }
        if ((highest >> (64u - BUSTER_TAPE_INIT_KEY_BITS)) != 0)
        {
            tape_cc_bail(cc, "an initializer of an object too large for the path's override check");
        }
        else
        {
            // The places, each once, in order (over the sorted keys, behind the one being read), and each endpoint's.
            uint64_t* const places = tape_cc_init_sort(keys, spare, ends);
            uint32_t* const point = (uint32_t*)(scratch + (uint64_t)ends * 2u);
            const uint64_t first_key = places[0];
            places[0] = first_key >> BUSTER_TAPE_INIT_KEY_BITS;
            point[first_key & index_mask] = 0;
            uint32_t unique = 0;
            for (uint32_t k = 1; k < ends; k += 1)
            {
                const uint64_t key = places[k];
                const uint64_t place = key >> BUSTER_TAPE_INIT_KEY_BITS;
                unique += (uint32_t)(place != places[unique]);
                places[unique] = place;
                point[key & index_mask] = unique;
            }
            // Segment s is [places[s], places[s + 1]); the last place's index ends them all.
            const uint32_t m = unique + 1u;
            uint32_t* const earliest = point + ends;
            uint32_t* const latest = earliest + m;
            uint32_t* const forward = latest + m;
            uint32_t* const backward = forward + m;
            uint32_t* const replaced = backward + m;
            for (uint32_t s = 0; s < m; s += 1)
            {
                earliest[s] = UINT32_MAX;
                latest[s] = UINT32_MAX;
                forward[s] = s;
                backward[s] = s;
                replaced[s] = s;
            }
            for (uint32_t i = 0; i < n; i += 1)
            {
                if ((kinds[i] & BUSTER_TAPE_INIT_RUN) != 0)
                {
                    const uint32_t end = point[i * 2u + 1u];
                    for (uint32_t s = tape_cc_init_unmarked(forward, point[i * 2u]); s < end; s = tape_cc_init_unmarked(forward, s + 1u))
                    {
                        earliest[s] = i;
                        forward[s] = s + 1u;
                    }
                }
            }
            uint32_t overridden = UINT32_MAX;
            uint32_t untaken = 0;
            for (uint32_t i = n; i-- > 0;)
            {
                const uint32_t kind = kinds[i];
                const uint32_t start = point[i * 2u];
                const uint32_t end = point[i * 2u + 1u];
                if ((kind & (BUSTER_TAPE_INIT_RUN | BUSTER_TAPE_INIT_LIST)) != 0)
                {
                    uint32_t marked = 0;
                    for (uint32_t s = tape_cc_init_unmarked(backward, start); s < end; s = tape_cc_init_unmarked(backward, s + 1u))
                    {
                        latest[s] = i;
                        backward[s] = s + 1u;
                        marked += 1;
                    }
                    const bool met = (kind & BUSTER_TAPE_INIT_RUN) != 0 && marked != end - start;
                    overridden = met && overridden == UINT32_MAX ? i : overridden;
                    untaken |= met ? kind & BUSTER_TAPE_INIT_KEPT : 0u;
                }
                if ((kind & (BUSTER_TAPE_INIT_LIST | BUSTER_TAPE_INIT_RECORD)) != 0)
                {
                    uint32_t marked = 0;
                    for (uint32_t s = tape_cc_init_unmarked(replaced, start); s < end; s = tape_cc_init_unmarked(replaced, s + 1u))
                    {
                        replaced[s] = s + 1u;
                        marked += 1;
                    }
                    untaken |= (kind & BUSTER_TAPE_INIT_RECORD) != 0 && marked != end - start ? BUSTER_TAPE_INIT_RECORD : 0u;
                }
            }
            if (overridden != UINT32_MAX)
            {
                // (Which entry overrode it, for the reason: a list where one marked a segment of the run.)
                bool braced = false;
                for (uint32_t s = point[overridden * 2u]; s < point[overridden * 2u + 1u]; s += 1)
                {
                    braced |= latest[s] != overridden && latest[s] != UINT32_MAX && (kinds[latest[s]] & BUSTER_TAPE_INIT_LIST) != 0;
                }
                if (!cc->request->quiet)
                {
                    tape_cc_bail_warning(cc, braced ? "a braced initializer that replaces an earlier one's sub-object (-Winitializer-overrides)" : "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)");
                }
                else if ((untaken & BUSTER_TAPE_INIT_KEPT) != 0)
                {
                    tape_cc_bail(cc, target->is_static ? "an initializer under -w that overrides an earlier one's address (its relocation would stay)" :
                                                         "an initializer under -w that overrides an earlier one's effect (clang doesn't evaluate it)");
                }
                else if ((untaken & BUSTER_TAPE_INIT_RECORD) != 0)
                {
                    tape_cc_bail(cc, "an initializer under -w that replaces an earlier record's value with an effect (clang doesn't evaluate it)");
                }
                else if (cc->init_unions != track->unions)
                {
                    tape_cc_bail(cc, "an initializer under -w that overrides an earlier one where a union's member was designated (clang drops the other member's)");
                }
                else
                {
                    // The segments a list marked over an earlier run's, joined where they meet.
                    uint64_t from = 0;
                    uint64_t to = 0;
                    for (uint32_t s = 0; s + 1u < m && cc->bail == NULL; s += 1)
                    {
                        const uint32_t last = latest[s];
                        if (last != UINT32_MAX && (kinds[last] & BUSTER_TAPE_INIT_LIST) != 0 && earliest[s] < last)
                        {
                            if (to != places[s] || to == from)
                            {
                                if (to != from)
                                {
                                    tape_cc_init_zero_stale(cc, target, type, from, to);
                                }
                                from = places[s];
                            }
                            to = places[s + 1u];
                        }
                    }
                    if (to != from && cc->bail == NULL)
                    {
                        tape_cc_init_zero_stale(cc, target, type, from, to);
                    }
                }
            }
        }
    }
}

// The initializer at the current token (after the `=`) for an object of `type`. For an array without a size,
// `*count` receives its element count.
// `&&name` as a whole initializer of a static object in a function (GNU: a label's address, a table of them most
// often): the tokens taken and the address written, a relocation against .text whose addend is the label's place,
// known at the function's end. False, with nothing taken, for any other initializer.
static bool tape_cc_init_label(TapeCC* cc, TapeInitTarget* target, uint32_t type, uint64_t offset)
{
    const uint32_t after = tape_cc_peek(cc, 0) == TAPE_AMPAMP && tape_cc_peek(cc, 1) == TAPE_IDENT ? tape_cc_peek(cc, 2) : TAPE_EOF;
    const bool taken = target->is_static && cc->scope_depth != 0 && (after == TAPE_COMMA || after == TAPE_RBRACE || after == TAPE_SEMI);
    if (taken)
    {
        const uint32_t label = (uint32_t)(tape_cc_label(cc, cc->data[cc->pos + 1u]) - cc->labels);
        BUSTER_TAPE_WALL_LABEL_USED(cc, cc->labels + label);
        cc->pos += 2;
        cc->label_addresses = true;
        const TapeValue address = { .type = BUSTER_TAPE_T_VOID + 1u, .kind = TAPE_VALUE_ADDR_GLOBAL, .sym = cc->compiled->section_syms[TAPE_SECTION_TEXT] };
        const uint32_t relocs_before = cc->compiled->reloc_counts[TAPE_SECTION_RELRO] + cc->compiled->reloc_counts[target->section];
        tape_cc_init_store(cc, target, type, offset, &address, 0u);
        // (The store may have moved a constant object to .data.rel.ro: the relocation is the last of the section it is in now.)
        const uint32_t count = cc->compiled->reloc_counts[target->section];
        if (cc->bail == NULL && cc->compiled->bail == NULL && count != 0 && cc->compiled->reloc_counts[TAPE_SECTION_RELRO] + count != relocs_before)
        {
            if (cc->label_ref_count >= cc->label_ref_capacity)
            {
                tape_cc_bail(cc, "a function with too many labels' addresses for the path");
            }
            else
            {
                cc->label_refs[cc->label_ref_count] = (TapeLabelRef){ .section = target->section, .reloc = count - 1u, .label = label };
                cc->label_ref_count += 1;
            }
        }
    }
    return taken;
}

// Write complete runs of 16 int/comma pairs within one static array row. Leave the first unhandled
// group at its original token for expressions, narrowing diagnostics, designators and excess entries.
// (An int is a TAPE_INT or a bit pattern's TAPE_INT_PATTERN, the value its data either way.) `cls` is the class whose
// size the entries have and whose range they are written in quietly (tape_cc_entry_range: unsigned char's for a brace's
// own signed char element, #4514).
static __attribute__((noinline)) bool tape_cc_init_integers(TapeCC* cc, TapeInitTarget* target, TapeInitFrame* frame, uint32_t cls, uint64_t offset)
{
    const uint32_t capacity = frame->count - frame->index;
    const uint32_t size = tape_class_sizes[cls];
    const __m256i pairs = _mm256_set1_epi16(TAPE_INT | (TAPE_COMMA << 8));
    const __m256i pattern_pairs = _mm256_set1_epi16(TAPE_INT_PATTERN | (TAPE_COMMA << 8));
    const __m512i even = _mm512_setr_epi32(0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
    const __m512i limit = _mm512_set1_epi32((int)tape_conversion_high[cls]);
    uint32_t count = 0;
    while (capacity - count >= 16u && cc->bail == NULL)
    {
        const uint8_t* const kinds = cc->kinds + cc->pos;
        const __m256i kind_pairs = _mm256_loadu_si256((const __m256i*)kinds);
        const uint32_t different = ~((uint32_t)_mm256_cmpeq_epi8_mask(kind_pairs, pairs) | (uint32_t)_mm256_cmpeq_epi8_mask(kind_pairs, pattern_pairs));
        if (different != 0)
        {
            // Only a window boundary can split a matching group. The tape pads kinds with TAPE_END.
            if (kinds[_tzcnt_u32(different)] != TAPE_END || tape_cc_peek(cc, 31) == TAPE_EOF)
            {
                break;
            }
        }
        else
        {
            const uint32_t* const data = cc->data + cc->pos;
            const __m512i values = _mm512_permutex2var_epi32(_mm512_loadu_si512(data), even, _mm512_loadu_si512(data + 16));
            if (_mm512_cmpgt_epu32_mask(values, limit) != 0)
            {
                break;
            }
            uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + 16u * size);
            if (cc->bail == NULL)
            {
                if (size == 1u)
                {
                    _mm_storeu_si128((__m128i*)(bytes + offset), _mm512_cvtepi32_epi8(values));
                }
                else if (size == 2u)
                {
                    _mm256_storeu_si256((__m256i*)(bytes + offset), _mm512_cvtepi32_epi16(values));
                }
                else if (size == 4u)
                {
                    _mm512_storeu_si512(bytes + offset, values);
                }
                else
                {
                    _mm512_storeu_si512(bytes + offset, _mm512_cvtepu32_epi64(_mm512_castsi512_si256(values)));
                    _mm512_storeu_si512(bytes + offset + 64u, _mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(values, 1)));
                }
                offset += 16u * size;
                cc->pos += 32;
                count += 16;
            }
        }
    }
    frame->index += count;
    frame->high = frame->index > frame->high ? frame->index : frame->high;
    return count != 0 || cc->bail != NULL;
}

// A static struct's entries from its frame's cursor on, while each is one token before a `,` or the `}`, a number or
// an enumerator's name, that its member takes as it is: an integer member whose range holds the value, or a bit-field
// that holds it without its sign bit (tape_cc_bitfield_plain). tape_cc_init_store makes no check of such an entry
// (BUSTER_TAPE_CONVERSION_SUSPECT is false for it, or the bit-field is plain), and each is written here as the store
// writes it, without the walk's dispatch, the cursor's lookups or the store's. Zydis, which the RAD Debugger includes,
// has 249,340 such entries for bit-fields and 117,808 for integers (#3743). The run stops, with nothing of the entry
// taken, at any other: the walk goes on there. Whether it took any.
static bool tape_cc_init_run(TapeCC* cc, TapeInitTarget* target, TapeInitFrame* f)
{
    const TapeType* const record = cc->types + (f->type >> BUSTER_TAPE_TYPE_SHIFT);
    bool running = true;
    bool taken = false;
    while (running && f->index < f->count && cc->bail == NULL)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        const uint32_t after = tape_cc_peek(cc, 1);
        const uint32_t word = cc->data[cc->pos];
        // The entry's value, its type and its class: a number's, an int, or an enumerator's.
        int64_t value = 0;
        uint32_t value_type = BUSTER_TAPE_T_INT;
        uint32_t from = TAPE_CLASS_COUNT;
        if (after == TAPE_COMMA || after == TAPE_RBRACE)
        {
            if (BUSTER_TAPE_KIND_INT(kind))
            {
                value = (int64_t)word;
                from = tape_cc_class(cc, BUSTER_TAPE_T_INT);
            }
            else if (kind == TAPE_IDENT && cc->bindings[word].kind == TAPE_VALUE_IMM)
            {
                value = cc->bindings[word].imm;
                value_type = cc->bindings[word].type;
                from = tape_cc_class(cc, value_type);
            }
        }
        // (An integer's class whose value the store reads as it is, as BUSTER_TAPE_CONVERSION_SUSPECT has it.)
        const bool readable = from < TAPE_CLASS_COUNT && tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) && !tape_class_in(from, BUSTER_TAPE_CLASSES_UNREAD);
        const TapeMember* const member = cc->members + record->first + f->index;
        const uint32_t to = tape_cc_class(cc, member->type);
        const uint64_t offset = f->offset + member->offset;
        bool stored = false;
        if (readable && to == TAPE_CLASS_BITFIELD)
        {
            const TapeType* const field = cc->types + (member->type >> BUSTER_TAPE_TYPE_SHIFT);
            const uint32_t sign = (field->flags & BUSTER_TAPE_TYPE_SIGNED) != 0 ? 1u : 0u;
            if (field->bit_width > sign && field->bit_width - sign < 64u && ((uint64_t)value >> (field->bit_width - sign)) == 0 && field->count == 0 && field->size <= 8u)
            {
                // As tape_cc_init_store's: an enum's field is asked of another enum's value (-Wimplicit-enum-enum-cast),
                // and the unit is read and written by its size's own load and store.
                if (__builtin_expect(field->inner >= BUSTER_TAPE_ENUM_HANDLE, 0))
                {
                    tape_cc_enum_conversion(cc, value_type, field->inner);
                }
                uint8_t* const unit_bytes = tape_cc_static_bytes(cc, target, offset + field->size) + offset;
                const uint64_t mask = field->bit_width >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << field->bit_width) - 1u;
                const uint64_t truth = tape_cc_class(cc, field->inner) == TAPE_CLASS_BOOL ? (uint64_t)(value != 0) : (uint64_t)value;
                const uint64_t keep = ~(mask << field->bit_offset);
                const uint64_t put = (truth & mask) << field->bit_offset;
                if (field->size == 4u)
                {
                    uint32_t unit;
                    memcpy(&unit, unit_bytes, 4);
                    unit = (uint32_t)((unit & keep) | put);
                    memcpy(unit_bytes, &unit, 4);
                }
                else if (field->size == 8u)
                {
                    uint64_t unit;
                    memcpy(&unit, unit_bytes, 8);
                    unit = (unit & keep) | put;
                    memcpy(unit_bytes, &unit, 8);
                }
                else if (field->size == 2u)
                {
                    uint16_t unit;
                    memcpy(&unit, unit_bytes, 2);
                    unit = (uint16_t)((unit & keep) | put);
                    memcpy(unit_bytes, &unit, 2);
                }
                else
                {
                    unit_bytes[0] = (uint8_t)((unit_bytes[0] & keep) | put);
                }
                stored = true;
            }
        }
        else if (readable && to != TAPE_CLASS_BITFIELD && tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER) && value >= tape_conversion_low[to] && value <= tape_conversion_high[to])
        {
            // As tape_cc_init_store's: an enum's member is asked of another enum's value (-Wimplicit-enum-enum-cast),
            // and the value's bytes are written, a _Bool's its truth.
            if (BUSTER_TAPE_ENUMS_DIFFER(value_type, member->type))
            {
                tape_cc_enum_conversion(cc, value_type, member->type);
            }
            const uint32_t size = tape_class_sizes[to];
            const int64_t written = to == TAPE_CLASS_BOOL ? value != 0 : value;
            uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + size);
            memcpy(bytes + offset, &written, size);
            stored = true;
        }
        if (stored && cc->bail == NULL)
        {
#if BUSTER_TAPE_DWARF
            if (kind == TAPE_IDENT)
            {
                tape_dwarf_enumerator_used(cc, word);
            }
#endif
            cc->pos += after == TAPE_COMMA ? 2u : 1u;
            f->index += 1;
            f->high = f->index > f->high ? f->index : f->high;
            taken = true;
        }
        running = stored && after == TAPE_COMMA;
    }
    if (taken)
    {
        // (As tape_cc_constant_token leaves it: an entry starts with no operation of its own.)
        cc->last = 0;
    }
    return taken;
}

// Decode one integer or bit-field member into a TapeRowField for tape_cc_init_struct_rows (#3743).
// Fields staying within one 8-byte aligned qword store word_idx in `offset` and total bit shift in `shift` so the
// hot emitter writes `buf_words[rf->offset] |= ...` with zero unaligned store-to-load forwarding stalls (flag 0x80
// falls back to unaligned byte offset for packed cross-qword fields).
static inline bool tape_cc_init_row_decode_scalar(const TapeCC* cc, uint32_t mem_type, uint32_t mem_offset, uint32_t stride, TapeRowField* out)
{
    const uint32_t to = tape_cc_class(cc, mem_type);
    bool ok = false;
    if (to == TAPE_CLASS_BITFIELD)
    {
        const TapeType* const bf = cc->types + (mem_type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t sign = (bf->flags & BUSTER_TAPE_TYPE_SIGNED) != 0 ? 1u : 0u;
        const uint32_t span = bf->count != 0 ? bf->count : bf->size;
        ok = span >= 1u && span <= 8u && bf->bit_width > sign && bf->bit_width - sign < 64u &&
             mem_offset + span <= stride && (uint32_t)bf->bit_offset + bf->bit_width <= span * 8u;
        if (ok)
        {
            const uint64_t mask = bf->bit_width >= 64u ? ~UINT64_C(0) : (UINT64_C(1) << bf->bit_width) - 1u;
            const uint32_t bf_limit = bf->bit_width - sign;
            const uint32_t total_shift = (mem_offset & 7u) * 8u + bf->bit_offset;
            const bool aligned = total_shift + bf->bit_width <= 64u;
            *out = (TapeRowField){
                .mask = mask,
                .lo = 0,
                .hi = (int64_t)((UINT64_C(1) << bf_limit) - 1u),
                .target_type = bf->inner,
                .offset = (uint16_t)(aligned ? (mem_offset >> 3) : mem_offset),
                .shift = (uint8_t)(aligned ? total_shift : bf->bit_offset),
                .flags = (uint8_t)((tape_cc_class(cc, bf->inner) == TAPE_CLASS_BOOL ? 2u : 0u) | (bf->inner >= BUSTER_TAPE_ENUM_HANDLE ? 4u : 0u) | (aligned ? 0u : 0x80u)),
            };
        }
    }
    else if (tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER) && mem_offset + tape_class_sizes[to] <= stride)
    {
        const uint32_t sz = tape_class_sizes[to];
        const bool aligned = (mem_offset & 7u) + sz <= 8u;
        *out = (TapeRowField){
            .mask = sz == 8u ? ~UINT64_C(0) : (UINT64_C(1) << (sz * 8u)) - 1u,
            .lo = tape_conversion_low[to],
            .hi = tape_conversion_high[to],
            .target_type = mem_type,
            .offset = (uint16_t)(aligned ? (mem_offset >> 3) : mem_offset),
            .shift = (uint8_t)(aligned ? (mem_offset & 7u) * 8u : 0u),
            .flags = (uint8_t)((to == TAPE_CLASS_BOOL ? 2u : 0u) | (mem_type >= BUSTER_TAPE_ENUM_HANDLE ? 4u : 0u) | (aligned ? 0u : 0x80u)),
        };
        ok = true;
    }
    return ok;
}

// Parse one scalar constant expression (literal, -literal, enumerator, or `a | b | ...`) in the current window.
static inline bool tape_cc_init_row_parse_val(const TapeCC* cc, const uint8_t* kinds, const uint32_t* data, const TapeValue* bindings,
                                              uint32_t* pos_io, int64_t* value_out, uint32_t* vtype_out
#if BUSTER_TAPE_DWARF
                                              , uint32_t* used_enums, uint32_t* used_enum_count
#endif
)
{
    uint32_t pos = *pos_io;
    int64_t value = 0;
    uint32_t vtype = BUSTER_TAPE_T_INT;
    bool ok = true;
    const uint8_t k0 = kinds[pos];
    if (BUSTER_TAPE_KIND_INT(k0))
    {
        value = (int64_t)data[pos];
        pos += 1;
    }
    else if (k0 == TAPE_NUMBER)
    {
        const TapeNumber* const num = cc->tape->numbers + data[pos];
        const uint32_t nt = num->type;
        if (nt == TAPE_NUMBER_UINT)
        {
            value = (int64_t)num->bits;
            vtype = BUSTER_TAPE_T_UINT;
            pos += 1;
        }
        else if (nt == TAPE_NUMBER_INT)
        {
            value = (int64_t)(int32_t)num->bits;
            pos += 1;
        }
        else if (nt == TAPE_NUMBER_LONG || nt == TAPE_NUMBER_LLONG)
        {
            value = (int64_t)num->bits;
            vtype = nt == TAPE_NUMBER_LONG ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_LLONG;
            pos += 1;
        }
        else
        {
            ok = false;
        }
    }
    else if (k0 == TAPE_IDENT)
    {
        const uint32_t word = data[pos];
        const TapeValue* const b = bindings + word;
        const uint32_t vcls = tape_cc_class(cc, b->type);
        if (b->kind == TAPE_VALUE_IMM && tape_class_in(vcls, BUSTER_TAPE_CLASSES_INTEGER) && !tape_class_in(vcls, BUSTER_TAPE_CLASSES_UNREAD))
        {
            value = b->imm;
            vtype = b->type;
#if BUSTER_TAPE_DWARF
            if (*used_enum_count < 128u)
            {
                used_enums[*used_enum_count] = word;
                *used_enum_count += 1;
            }
            else
            {
                ok = false;
            }
#endif
            pos += 1;
        }
        else
        {
            ok = false;
        }
    }
    else if (k0 == TAPE_MINUS && BUSTER_TAPE_KIND_INT(kinds[pos + 1u]))
    {
        value = -(int64_t)data[pos + 1u];
        pos += 2;
    }
    else if (k0 == TAPE_KW_SIZEOF && kinds[pos + 1u] == TAPE_LPAREN && kinds[pos + 2u] == TAPE_STRING &&
             kinds[pos + 3u] == TAPE_RPAREN && cc->tape->strings[data[pos + 2u]].prefix == 0)
    {
        const uint32_t slen = cc->tape->strings[data[pos + 2u]].length;
        vtype = BUSTER_TAPE_T_ULONG;
        if (kinds[pos + 4u] == TAPE_MINUS && BUSTER_TAPE_KIND_INT(kinds[pos + 5u]) && data[pos + 5u] == 1u)
        {
            value = (int64_t)slen;
            pos += 6;
        }
        else
        {
            value = (int64_t)(slen + 1u);
            pos += 4;
        }
    }
    else
    {
        ok = false;
    }
    while (ok && kinds[pos] == TAPE_PIPE)
    {
        pos += 1;
        const uint8_t rk = kinds[pos];
        int64_t rhs = 0;
        if (value < 0 || value > INT32_MAX)
        {
            ok = false;
        }
        else if (BUSTER_TAPE_KIND_INT(rk))
        {
            rhs = (int64_t)data[pos];
            pos += 1;
        }
        else if (rk == TAPE_NUMBER)
        {
            const TapeNumber* const num = cc->tape->numbers + data[pos];
            if ((num->type == TAPE_NUMBER_UINT || num->type == TAPE_NUMBER_INT) && num->bits <= (uint64_t)INT32_MAX)
            {
                rhs = (int64_t)num->bits;
                pos += 1;
            }
            else
            {
                ok = false;
            }
        }
        else if (rk == TAPE_IDENT)
        {
            const uint32_t word = data[pos];
            const TapeValue* const b = bindings + word;
            const uint32_t vcls = tape_cc_class(cc, b->type);
            if (b->kind == TAPE_VALUE_IMM && tape_class_in(vcls, BUSTER_TAPE_CLASSES_INTEGER) && !tape_class_in(vcls, BUSTER_TAPE_CLASSES_UNREAD))
            {
                rhs = b->imm;
#if BUSTER_TAPE_DWARF
                if (*used_enum_count < 128u)
                {
                    used_enums[*used_enum_count] = word;
                    *used_enum_count += 1;
                }
                else
                {
                    ok = false;
                }
#endif
                pos += 1;
            }
            else
            {
                ok = false;
            }
        }
        else
        {
            ok = false;
        }
        if (ok)
        {
            if (rhs < 0 || rhs > INT32_MAX)
            {
                ok = false;
            }
            else
            {
                value = (int64_t)((uint64_t)value | (uint64_t)rhs);
                vtype = BUSTER_TAPE_T_INT;
            }
        }
    }
    *pos_io = pos;
    *value_out = value;
    *vtype_out = vtype;
    return ok;
}

typedef struct TapeRowReloc TapeRowReloc;
struct TapeRowReloc
{
    uint32_t offset;
    uint32_t str_id;    // non-zero: narrow string literal index + 1
    uint32_t sym;       // non-zero: global/function symbol index
    int64_t addend;
};

// Parse a static pointer initializer (`0`, `((void*)0)`, `"..."`, `(T*)("...")`, `fn`, `&sym`) without mutating
// section bytes or relocations so any later field failure in the same row rolls back atomically (#3743).
static bool tape_cc_init_row_parse_ptr(const TapeCC* cc, uint32_t target_type, uint32_t field_off,
                                       const uint8_t* kinds, const uint32_t* data, const TapeValue* bindings,
                                       uint32_t* pos_io, TapeRowReloc* relocs, uint32_t* reloc_count)
{
    uint32_t pos = *pos_io;
    const uint8_t k0 = kinds[pos];
    bool ok = false;
    const uint32_t depth = target_type & BUSTER_TAPE_TYPE_DEPTH;
    const uint32_t pointee = depth != 0 ? tape_cc_unqualified(target_type) - 1u : 0u;
    if (BUSTER_TAPE_KIND_INT(k0) && data[pos] == 0 && (kinds[pos + 1u] == TAPE_COMMA || kinds[pos + 1u] == TAPE_RBRACE))
    {
        pos += 1;
        ok = true;
    }
    else if (k0 == TAPE_LPAREN && kinds[pos + 1u] == TAPE_LPAREN && kinds[pos + 2u] == TAPE_KW_VOID &&
             kinds[pos + 3u] == TAPE_STAR && kinds[pos + 4u] == TAPE_RPAREN &&
             BUSTER_TAPE_KIND_INT(kinds[pos + 5u]) && data[pos + 5u] == 0 && kinds[pos + 6u] == TAPE_RPAREN &&
             (kinds[pos + 7u] == TAPE_COMMA || kinds[pos + 7u] == TAPE_RBRACE))
    {
        pos += 7;
        ok = true;
    }
    else if (k0 == TAPE_STRING && kinds[pos + 1u] != TAPE_STRING && (kinds[pos + 1u] == TAPE_COMMA || kinds[pos + 1u] == TAPE_RBRACE))
    {
        const TapeString* const st = cc->tape->strings + data[pos];
        const uint32_t pbase = pointee & ~BUSTER_TAPE_TYPE_QUALIFIERS;
        if (st->prefix == 0 && *reloc_count < 32u && depth == 1u && (pbase == BUSTER_TAPE_T_CHAR || pbase == BUSTER_TAPE_T_VOID))
        {
            relocs[*reloc_count] = (TapeRowReloc){ .offset = field_off, .str_id = data[pos] + 1u, .sym = 0, .addend = 0 };
            *reloc_count += 1;
            pos += 1;
            ok = true;
        }
    }
    else if (k0 == TAPE_LPAREN && kinds[pos + 1u] == TAPE_IDENT && kinds[pos + 2u] == TAPE_STAR && kinds[pos + 3u] == TAPE_RPAREN)
    {
        // `(U8*)"..."` or `(U8*)("...")` (RAD Debugger's str8_lit_comp).
        const TapeValue* const td = bindings + data[pos + 1u];
        uint32_t spos = pos + 4u;
        uint32_t after = spos + 1u;
        bool parens = false;
        if (kinds[spos] == TAPE_LPAREN && kinds[spos + 1u] == TAPE_STRING && kinds[spos + 2u] == TAPE_RPAREN)
        {
            spos += 1u;
            after = spos + 2u;
            parens = true;
        }
        if ((parens || kinds[spos] == TAPE_STRING) && kinds[spos + 1u] != TAPE_STRING &&
            (kinds[after] == TAPE_COMMA || kinds[after] == TAPE_RBRACE) &&
            td->kind == TAPE_VALUE_TYPEDEF && cc->tape->strings[data[spos]].prefix == 0 && *reloc_count < 32u)
        {
            const uint32_t td_q = td->type & (BUSTER_TAPE_TYPE_CONST | BUSTER_TAPE_TYPE_VOLATILE);
            const uint32_t pt_q = pointee & (BUSTER_TAPE_TYPE_CONST | BUSTER_TAPE_TYPE_VOLATILE);
            const uint32_t pbase = pointee & ~BUSTER_TAPE_TYPE_QUALIFIERS;
            const bool compat = depth == 1u && (td_q & ~pt_q) == 0 &&
                                (pbase == BUSTER_TAPE_T_VOID || pbase == (td->type & ~BUSTER_TAPE_TYPE_QUALIFIERS));
            if (compat)
            {
                relocs[*reloc_count] = (TapeRowReloc){ .offset = field_off, .str_id = data[spos] + 1u, .sym = 0, .addend = 0 };
                *reloc_count += 1;
                pos = after;
                ok = true;
            }
        }
    }
    else if (k0 == TAPE_IDENT && (kinds[pos + 1u] == TAPE_COMMA || kinds[pos + 1u] == TAPE_RBRACE))
    {
        const TapeValue* const b = bindings + data[pos];
        if ((b->kind == TAPE_VALUE_GLOBAL || b->kind == TAPE_VALUE_GLOBAL_GOT) && b->sym != 0 && *reloc_count < 32u)
        {
            const uint8_t sec = cc->compiled->syms[b->sym].section;
            const uint32_t bcls = tape_cc_class(cc, b->type);
            if (sec != TAPE_SECTION_TDATA && sec != TAPE_SECTION_TBSS && depth == 1u)
            {
                bool compat = false;
                if (bcls == TAPE_CLASS_FUNCTION)
                {
                    compat = pointee == b->type;
                }
                else if (bcls == TAPE_CLASS_ARRAY)
                {
                    const uint32_t inner = cc->types[b->type >> BUSTER_TAPE_TYPE_SHIFT].inner;
                    const uint32_t in_q = inner & (BUSTER_TAPE_TYPE_CONST | BUSTER_TAPE_TYPE_VOLATILE);
                    const uint32_t pt_q = pointee & (BUSTER_TAPE_TYPE_CONST | BUSTER_TAPE_TYPE_VOLATILE);
                    const uint32_t pbase = pointee & ~BUSTER_TAPE_TYPE_QUALIFIERS;
                    compat = (in_q & ~pt_q) == 0 && (pbase == BUSTER_TAPE_T_VOID || pbase == (inner & ~BUSTER_TAPE_TYPE_QUALIFIERS));
                }
                if (compat)
                {
                    relocs[*reloc_count] = (TapeRowReloc){ .offset = field_off, .str_id = 0, .sym = b->sym, .addend = b->disp };
                    *reloc_count += 1;
                    pos += 1;
                    ok = true;
                }
            }
        }
    }
    else if (k0 == TAPE_AMP && kinds[pos + 1u] == TAPE_IDENT && (kinds[pos + 2u] == TAPE_COMMA || kinds[pos + 2u] == TAPE_RBRACE))
    {
        const TapeValue* const b = bindings + data[pos + 1u];
        if ((b->kind == TAPE_VALUE_GLOBAL || b->kind == TAPE_VALUE_GLOBAL_GOT) && b->sym != 0 && *reloc_count < 32u)
        {
            const uint8_t sec = cc->compiled->syms[b->sym].section;
            const uint32_t b_q = b->type & (BUSTER_TAPE_TYPE_CONST | BUSTER_TAPE_TYPE_VOLATILE);
            const uint32_t pt_q = pointee & (BUSTER_TAPE_TYPE_CONST | BUSTER_TAPE_TYPE_VOLATILE);
            const uint32_t pbase = pointee & ~BUSTER_TAPE_TYPE_QUALIFIERS;
            if (sec != TAPE_SECTION_TDATA && sec != TAPE_SECTION_TBSS && depth == 1u &&
                (b_q & ~pt_q) == 0 && (pbase == BUSTER_TAPE_T_VOID || pbase == (b->type & ~BUSTER_TAPE_TYPE_QUALIFIERS)))
            {
                relocs[*reloc_count] = (TapeRowReloc){ .offset = field_off, .str_id = 0, .sym = b->sym, .addend = b->disp };
                *reloc_count += 1;
                pos += 2;
                ok = true;
            }
        }
    }
    if (ok)
    {
        *pos_io = pos;
    }
    return ok;
}

// Bounded-depth non-recursive sub-record initializer `{ ... }` (handles nested structs/unions with `.field =`
// designators such as ZydisOperandDefinition.op and String8 `{ (U8*)("..."), sizeof("...") - 1, }`, #3743).
static __attribute__((noinline)) bool tape_cc_init_row_subrecord(const TapeCC* cc, uint8_t* buf, uint32_t stride, uint32_t rec_type, uint32_t base_off,
                                                                 const uint8_t* kinds, const uint32_t* data, const TapeValue* bindings, uint32_t* pos_io,
                                                                 TapeRowReloc* relocs, uint32_t* reloc_count
#if BUSTER_TAPE_DWARF
                                                                 , uint32_t* used_enums, uint32_t* used_enum_count
#endif
)
{
    typedef struct TapeRowSubFrame TapeRowSubFrame;
    struct TapeRowSubFrame
    {
        uint32_t type;
        uint32_t offset;
        uint32_t idx;
        uint32_t count;
        bool is_union;
        bool desig_only;
    };
    uint32_t pos = *pos_io;
    bool ok = kinds[pos] == TAPE_LBRACE;
    TapeRowSubFrame stk[4];
    uint32_t depth = 0;
    if (ok)
    {
        const TapeType* const r = cc->types + (rec_type >> BUSTER_TAPE_TYPE_SHIFT);
        stk[0] = (TapeRowSubFrame){ .type = rec_type, .offset = base_off, .idx = 0, .count = r->count, .is_union = r->kind == TAPE_TYPE_UNION, .desig_only = false };
        depth = 1;
        pos += 1;
    }
    while (ok && depth != 0)
    {
        TapeRowSubFrame* const sf = stk + (depth - 1u);
        if (kinds[pos] == TAPE_RBRACE)
        {
            pos += 1;
            depth -= 1;
            if (depth != 0 && kinds[pos] == TAPE_COMMA)
            {
                pos += 1;
            }
        }
        else
        {
            uint32_t mem_type = 0;
            uint32_t mem_off = 0;
            if (kinds[pos] == TAPE_DOT && kinds[pos + 1u] == TAPE_IDENT && kinds[pos + 2u] == TAPE_ASSIGN)
            {
                const uint64_t slot = tape_cc_member_find(cc, sf->type >> BUSTER_TAPE_TYPE_SHIFT, data[pos + 1u]);
                if (slot != 0)
                {
                    mem_type = (uint32_t)slot;
                    mem_off = sf->offset + ((uint32_t)(slot >> 32) & BUSTER_TAPE_MEMBER_OFFSET_MASK);
                    sf->desig_only = true;
                    pos += 3;
                }
                else
                {
                    ok = false;
                }
            }
            else if (!sf->desig_only && sf->idx < sf->count)
            {
                const TapeType* const rec = cc->types + (sf->type >> BUSTER_TAPE_TYPE_SHIFT);
                const TapeMember* const mem = cc->members + rec->first + sf->idx;
                mem_type = mem->type;
                mem_off = sf->offset + mem->offset;
                sf->idx = sf->is_union ? sf->count : sf->idx + 1u;
            }
            else
            {
                ok = false;
            }
            if (ok)
            {
                const uint32_t mcls = tape_cc_class(cc, mem_type);
                if (mcls == TAPE_CLASS_RECORD && kinds[pos] == TAPE_LBRACE && depth < 4u)
                {
                    const TapeType* const sub = cc->types + (mem_type >> BUSTER_TAPE_TYPE_SHIFT);
                    if ((sub->flags & BUSTER_TAPE_TYPE_COMPLETE) != 0 && sub->size > 0 && mem_off + sub->size <= stride)
                    {
                        stk[depth] = (TapeRowSubFrame){ .type = mem_type, .offset = mem_off, .idx = 0, .count = sub->count, .is_union = sub->kind == TAPE_TYPE_UNION, .desig_only = false };
                        depth += 1;
                        pos += 1;
                    }
                    else
                    {
                        ok = false;
                    }
                }
                else if (mcls == TAPE_CLASS_PTR && mem_off + 8u <= stride)
                {
                    if (tape_cc_init_row_parse_ptr(cc, mem_type, mem_off, kinds, data, bindings, &pos, relocs, reloc_count))
                    {
                        if (kinds[pos] == TAPE_COMMA)
                        {
                            pos += 1;
                        }
                        else if (kinds[pos] != TAPE_RBRACE)
                        {
                            ok = false;
                        }
                    }
                    else
                    {
                        ok = false;
                    }
                }
                else
                {
                    TapeRowField mrf;
                    int64_t val = 0;
                    uint32_t vtype = BUSTER_TAPE_T_INT;
                    if (tape_cc_init_row_decode_scalar(cc, mem_type, mem_off, stride, &mrf) &&
                        tape_cc_init_row_parse_val(cc, kinds, data, bindings, &pos, &val, &vtype
#if BUSTER_TAPE_DWARF
                                                   , used_enums, used_enum_count
#endif
                                                   ) &&
                        !(((mrf.flags & 4u) != 0 && BUSTER_TAPE_ENUMS_DIFFER(vtype, mrf.target_type)) || val < mrf.lo || val > mrf.hi))
                    {
                        const uint64_t written = (mrf.flags & 2u) != 0 ? (uint64_t)(val != 0) : (uint64_t)val;
                        if (__builtin_expect((mrf.flags & 0x80u) == 0, 1))
                        {
                            uint64_t* const words = (uint64_t*)buf;
                            words[mrf.offset] |= (written & mrf.mask) << mrf.shift;
                        }
                        else
                        {
                            uint64_t u;
                            memcpy(&u, buf + mrf.offset, 8);
                            u |= (written & mrf.mask) << mrf.shift;
                            memcpy(buf + mrf.offset, &u, 8);
                        }
                        if (kinds[pos] == TAPE_COMMA)
                        {
                            pos += 1;
                        }
                        else if (kinds[pos] != TAPE_RBRACE)
                        {
                            ok = false;
                        }
                    }
                    else
                    {
                        ok = false;
                    }
                }
            }
        }
    }
    *pos_io = pos;
    return ok;
}

// Populate the 1-entry cached flat-struct layout on `cc` for `elem_type` (#3743, #4640).
static inline void tape_cc_init_row_cache_prepare(TapeCC* cc, uint32_t elem_type)
{
    if (cc->row_cache_type != elem_type)
    {
        const TapeType* const record = cc->types + (elem_type >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t mcount = record->count;
        const uint32_t stride = record->size;
        bool ok = record->kind == TAPE_TYPE_STRUCT && mcount >= 1u && mcount <= 64u && stride >= 1u && stride <= 256u;
        bool all_scalar = ok;
        for (uint32_t i = 0; i < mcount && ok; i += 1)
        {
            const TapeMember* const mem = cc->members + record->first + i;
            if (tape_cc_init_row_decode_scalar(cc, mem->type, mem->offset, stride, cc->row_cache_fields + i))
            {
            }
            else
            {
                all_scalar = false;
                const uint32_t to = tape_cc_class(cc, mem->type);
                if (to == TAPE_CLASS_ARRAY)
                {
                    const TapeType* const arr = cc->types + (mem->type >> BUSTER_TAPE_TYPE_SHIFT);
                    const uint32_t ecls = tape_cc_class(cc, arr->inner);
                    if (arr->count >= 1u && arr->count <= 16u && arr->size > 0 && mem->offset + arr->size <= stride && tape_class_in(ecls, BUSTER_TAPE_CLASSES_INTEGER))
                    {
                        const uint32_t sz = tape_class_sizes[ecls];
                        const uint32_t sz_code = sz == 1u ? 0u : (sz == 2u ? 1u : (sz == 4u ? 2u : 3u));
                        cc->row_cache_fields[i] = (TapeRowField){
                            .mask = sz == 8u ? ~UINT64_C(0) : (UINT64_C(1) << (sz * 8u)) - 1u,
                            .lo = tape_conversion_low[ecls],
                            .hi = tape_conversion_high[ecls],
                            .target_type = arr->inner,
                            .offset = (uint16_t)mem->offset,
                            .shift = (uint8_t)arr->count,
                            .flags = (uint8_t)(0x08u | (sz_code << 5) | (ecls == TAPE_CLASS_BOOL ? 2u : 0u) | (arr->inner >= BUSTER_TAPE_ENUM_HANDLE ? 4u : 0u)),
                        };
                    }
                    else
                    {
                        ok = false;
                    }
                }
                else if (to == TAPE_CLASS_RECORD)
                {
                    const TapeType* const sub = cc->types + (mem->type >> BUSTER_TAPE_TYPE_SHIFT);
                    if ((sub->flags & BUSTER_TAPE_TYPE_COMPLETE) != 0 && sub->size > 0 && mem->offset + sub->size <= stride)
                    {
                        cc->row_cache_fields[i] = (TapeRowField){
                            .mask = 0,
                            .lo = 0,
                            .hi = 0,
                            .target_type = mem->type,
                            .offset = (uint16_t)mem->offset,
                            .shift = 0,
                            .flags = 0x10u,
                        };
                    }
                    else
                    {
                        ok = false;
                    }
                }
                else if (to == TAPE_CLASS_PTR && mem->offset + 8u <= stride)
                {
                    cc->row_cache_fields[i] = (TapeRowField){
                        .mask = 0,
                        .lo = 0,
                        .hi = 0,
                        .target_type = mem->type,
                        .offset = (uint16_t)mem->offset,
                        .shift = 0,
                        .flags = 0x20u,
                    };
                }
                else
                {
                    ok = false;
                }
            }
        }
        cc->row_cache_type = elem_type;
        cc->row_cache_mcount = mcount;
        cc->row_cache_stride = stride;
        cc->row_cache_ok = ok;
        cc->row_cache_all_scalar = ok && all_scalar;
    }
}

// Refill the token window from inside a batched struct-row emitter when a row hits the window edge (#4640).
static inline bool tape_cc_init_row_refill(TapeCC* cc, uint32_t target_pos, uint32_t* shift_out)
{
    bool advanced = false;
    uint32_t shift = 0;
    const uint32_t old_count = cc->scan->count;
    if (cc->scan->whole == 0 && old_count != 0 && cc->kinds[old_count - 1u] != TAPE_EOF)
    {
        cc->pos = target_pos;
        tape_cc_refill(cc);
        shift = target_pos - cc->pos;
        advanced = cc->bail == NULL && (cc->pos < target_pos || cc->scan->count > old_count);
    }
    *shift_out = shift;
    return advanced;
}

// Batched emitter for consecutive static array-of-struct rows `{ c0, c1, ... }, { ... }, ...` (Zydis's 11.1 MB of
// instruction/encoder/operand/filter tables and SQLite's opcode/pragma tables, #3743). Caches the pre-decoded struct
// layout on `cc`, supports literals, enums, negative integers, `a | b | c` bitwise ORs, 1D integer sub-arrays,
// bounded-depth designated sub-records, packed bit-field runs, and mid-table window refills with 100% identical
// diagnostics, .rodata, and DWARF.
static __attribute__((noinline, aligned(64))) bool tape_cc_init_struct_rows(TapeCC* cc, TapeInitTarget* target, TapeInitFrame* f, uint32_t elem_type, uint64_t start_offset)
{
    tape_cc_init_row_cache_prepare(cc, elem_type);
    const bool ok = cc->row_cache_ok;
    const uint32_t mcount = cc->row_cache_mcount;
    const uint32_t stride = cc->row_cache_stride;
    const TapeRowField* const fields = cc->row_cache_fields;
    uint32_t rows = 0;
    if (ok)
    {
        const uint8_t* kinds = cc->kinds;
        const uint32_t* data = cc->data;
        const TapeValue* bindings = cc->bindings;
        uint32_t pos = cc->pos;
        uint64_t row_off = start_offset;
        TapeSectionBytes* section = cc->compiled->sections + target->section;
        uint8_t* dst_bytes = section->bytes + target->offset;
        uint64_t dst_limit = target->size;
        const __m512i zzero = _mm512_setzero_si512();
        bool looping = true;
        while (looping && f->index < f->count && cc->bail == NULL)
        {
            const uint32_t saved_pos = pos;
            if (kinds[pos] != TAPE_LBRACE)
            {
                looping = false;
            }
            else
            {
                pos += 1;
                uint64_t buf_words[33];
                if (stride <= 8u)
                {
                    buf_words[0] = 0;
                    buf_words[1] = 0;
                }
                else if (stride <= 16u)
                {
                    buf_words[0] = 0;
                    buf_words[1] = 0;
                    buf_words[2] = 0;
                }
                else if (stride <= 64u)
                {
                    _mm512_storeu_si512(buf_words, zzero);
                    buf_words[8] = 0;
                }
                else
                {
                    memset(buf_words, 0, (stride + 15u) & ~UINT32_C(7));
                }
                uint8_t* const buf = (uint8_t*)buf_words;
                TapeRowReloc row_relocs[32];
                uint32_t row_reloc_count = 0;
                bool row_ok = true;
                bool closed = false;
#if BUSTER_TAPE_DWARF
                uint32_t used_enums[128];
                uint32_t used_enum_count = 0;
#endif
                for (uint32_t i = 0; i < mcount && row_ok && !closed; i += 1)
                {
                    const uint8_t k0 = kinds[pos];
                    if (k0 == TAPE_RBRACE)
                    {
                        pos += 1;
                        closed = true;
                    }
                    else
                    {
                        const TapeRowField* const rf = fields + i;
                        if (__builtin_expect((rf->flags & 0x38u) == 0, 1))
                        {
                            int64_t value = 0;
                            uint32_t vtype = BUSTER_TAPE_T_INT;
                            const uint8_t k1 = kinds[pos + 1u];
                            if (BUSTER_TAPE_KIND_INT(k0) && (k1 == TAPE_COMMA || k1 == TAPE_RBRACE))
                            {
                                value = (int64_t)data[pos];
                                pos += 1;
                            }
                            else if (k0 == TAPE_NUMBER && (k1 == TAPE_COMMA || k1 == TAPE_RBRACE) && cc->tape->numbers[data[pos]].type == TAPE_NUMBER_UINT)
                            {
                                value = (int64_t)cc->tape->numbers[data[pos]].bits;
                                vtype = BUSTER_TAPE_T_UINT;
                                pos += 1;
                            }
                            else if (k0 == TAPE_IDENT && (k1 == TAPE_COMMA || k1 == TAPE_RBRACE))
                            {
                                const uint32_t word = data[pos];
                                const TapeValue* const b = bindings + word;
                                const uint32_t vcls = tape_cc_class(cc, b->type);
                                if (__builtin_expect(b->kind == TAPE_VALUE_IMM && tape_class_in(vcls, BUSTER_TAPE_CLASSES_INTEGER) && !tape_class_in(vcls, BUSTER_TAPE_CLASSES_UNREAD), 1))
                                {
                                    value = b->imm;
                                    vtype = b->type;
#if BUSTER_TAPE_DWARF
                                    if (used_enum_count < 128u)
                                    {
                                        used_enums[used_enum_count] = word;
                                        used_enum_count += 1;
                                    }
                                    else
                                    {
                                        row_ok = false;
                                    }
#endif
                                    pos += 1;
                                }
                                else
                                {
                                    row_ok = false;
                                }
                            }
                            else
                            {
                                row_ok = tape_cc_init_row_parse_val(cc, kinds, data, bindings, &pos, &value, &vtype
#if BUSTER_TAPE_DWARF
                                                                    , used_enums, &used_enum_count
#endif
                                                                    );
                            }
                            const uint8_t sep = kinds[pos];
                            if (row_ok && sep != TAPE_COMMA && sep != TAPE_RBRACE)
                            {
                                row_ok = false;
                            }
                            if (row_ok)
                            {
                                if (__builtin_expect(((rf->flags & 4u) != 0 && BUSTER_TAPE_ENUMS_DIFFER(vtype, rf->target_type)) || value < rf->lo || value > rf->hi, 0))
                                {
                                    row_ok = false;
                                }
                                else
                                {
                                    const uint64_t written = (rf->flags & 2u) != 0 ? (uint64_t)(value != 0) : (uint64_t)value;
                                    if (__builtin_expect((rf->flags & 0x80u) == 0, 1))
                                    {
                                        buf_words[rf->offset] |= (written & rf->mask) << rf->shift;
                                    }
                                    else
                                    {
                                        uint64_t u;
                                        memcpy(&u, buf + rf->offset, 8);
                                        u |= (written & rf->mask) << rf->shift;
                                        memcpy(buf + rf->offset, &u, 8);
                                    }
                                    pos += 1;
                                    if (sep == TAPE_RBRACE)
                                    {
                                        closed = true;
                                    }
                                }
                            }
                        }
                        else if ((rf->flags & 0x08u) != 0)
                        {
                            if (k0 != TAPE_LBRACE)
                            {
                                row_ok = false;
                            }
                            else
                            {
                                pos += 1;
                                const uint32_t sub_count = rf->shift;
                                const uint32_t sub_stride = 1u << (rf->flags >> 5);
                                bool sub_closed = false;
                                for (uint32_t j = 0; j < sub_count && row_ok && !sub_closed; j += 1)
                                {
                                    if (kinds[pos] == TAPE_RBRACE)
                                    {
                                        pos += 1;
                                        sub_closed = true;
                                    }
                                    else
                                    {
                                        int64_t value = 0;
                                        uint32_t vtype = BUSTER_TAPE_T_INT;
                                        row_ok = tape_cc_init_row_parse_val(cc, kinds, data, bindings, &pos, &value, &vtype
#if BUSTER_TAPE_DWARF
                                                                            , used_enums, &used_enum_count
#endif
                                                                            ) &&
                                                 !(((rf->flags & 4u) != 0 && BUSTER_TAPE_ENUMS_DIFFER(vtype, rf->target_type)) || value < rf->lo || value > rf->hi);
                                        if (row_ok)
                                        {
                                            const uint64_t written = (rf->flags & 2u) != 0 ? (uint64_t)(value != 0) : (uint64_t)value;
                                            const uint32_t elem_off = rf->offset + j * sub_stride;
                                            if (sub_stride == 1u)
                                            {
                                                buf[elem_off] = (uint8_t)written;
                                            }
                                            else if (sub_stride == 2u)
                                            {
                                                const uint16_t v16 = (uint16_t)written;
                                                memcpy(buf + elem_off, &v16, 2);
                                            }
                                            else if (sub_stride == 4u)
                                            {
                                                const uint32_t v32 = (uint32_t)written;
                                                memcpy(buf + elem_off, &v32, 4);
                                            }
                                            else
                                            {
                                                memcpy(buf + elem_off, &written, 8);
                                            }
                                            if (kinds[pos] == TAPE_COMMA)
                                            {
                                                pos += 1;
                                            }
                                            else if (kinds[pos] == TAPE_RBRACE)
                                            {
                                                pos += 1;
                                                sub_closed = true;
                                            }
                                            else
                                            {
                                                row_ok = false;
                                            }
                                        }
                                    }
                                }
                                if (row_ok && !sub_closed)
                                {
                                    if (kinds[pos] == TAPE_RBRACE)
                                    {
                                        pos += 1;
                                    }
                                    else
                                    {
                                        row_ok = false;
                                    }
                                }
                                if (row_ok)
                                {
                                    if (kinds[pos] == TAPE_COMMA)
                                    {
                                        pos += 1;
                                    }
                                    else if (kinds[pos] == TAPE_RBRACE)
                                    {
                                        pos += 1;
                                        closed = true;
                                    }
                                    else
                                    {
                                        row_ok = false;
                                    }
                                }
                            }
                        }
                        else if ((rf->flags & 0x20u) != 0)
                        {
                            row_ok = tape_cc_init_row_parse_ptr(cc, rf->target_type, rf->offset, kinds, data, bindings, &pos, row_relocs, &row_reloc_count);
                            if (row_ok)
                            {
                                if (kinds[pos] == TAPE_COMMA)
                                {
                                    pos += 1;
                                }
                                else if (kinds[pos] == TAPE_RBRACE)
                                {
                                    pos += 1;
                                    closed = true;
                                }
                                else
                                {
                                    row_ok = false;
                                }
                            }
                        }
                        else
                        {
                            row_ok = tape_cc_init_row_subrecord(cc, buf, stride, rf->target_type, rf->offset, kinds, data, bindings, &pos, row_relocs, &row_reloc_count
#if BUSTER_TAPE_DWARF
                                                                , used_enums, &used_enum_count
#endif
                                                                );
                            if (row_ok)
                            {
                                if (kinds[pos] == TAPE_COMMA)
                                {
                                    pos += 1;
                                }
                                else if (kinds[pos] == TAPE_RBRACE)
                                {
                                    pos += 1;
                                    closed = true;
                                }
                                else
                                {
                                    row_ok = false;
                                }
                            }
                        }
                    }
                }
                if (row_ok && !closed)
                {
                    if (kinds[pos] == TAPE_RBRACE)
                    {
                        pos += 1;
                        closed = true;
                    }
                    else
                    {
                        row_ok = false;
                    }
                }
                if (row_ok && closed)
                {
                    if (__builtin_expect(row_off + stride > dst_limit, 0))
                    {
                        const uint64_t next_end = row_off + stride;
                        if (target->offset + next_end > section->capacity)
                        {
                            tape_cc_bail(cc, "a section is full");
                        }
                        else
                        {
                            target->size = next_end;
                            if (target->offset + next_end > section->used)
                            {
                                const uint64_t prev_used = section->used;
                                section->used = target->offset + next_end;
                                if (__builtin_expect(section->used >= (UINT64_C(3) << 19) && (cc->sec_huge_mask & (1u << target->section)) == 0, 0))
                                {
                                    cc->sec_huge_mask |= (uint16_t)(1u << target->section);
                                    tape_arena_promote_huge_tail(cc->arena, section->bytes, section->capacity, prev_used);
                                }
                            }
                            dst_limit = next_end;
                        }
                    }
                    if (cc->bail == NULL && row_reloc_count != 0 && target->movable && target->section == TAPE_SECTION_RODATA)
                    {
                        TapeSectionBytes* const rodata = cc->compiled->sections + TAPE_SECTION_RODATA;
                        const uint32_t align = target->array_align != 0 ? target->array_align : (target->offset & 15u) == 0 ? 16u : 8u;
                        const uint64_t relro_prev = cc->compiled->sections[TAPE_SECTION_RELRO].used;
                        const uint64_t moved = tape_object_reserve(cc->compiled, TAPE_SECTION_RELRO, target->size, align);
                        if (moved != UINT64_MAX)
                        {
                            section = cc->compiled->sections + TAPE_SECTION_RELRO;
                            if (__builtin_expect(section->used >= (UINT64_C(3) << 19) && (cc->sec_huge_mask & (1u << TAPE_SECTION_RELRO)) == 0, 0))
                            {
                                cc->sec_huge_mask |= (uint16_t)(1u << TAPE_SECTION_RELRO);
                                tape_arena_promote_huge_tail(cc->arena, section->bytes, section->capacity, relro_prev);
                            }
                            memcpy(section->bytes + moved, rodata->bytes + target->offset, target->size);
                            memset(rodata->bytes + target->offset, 0, target->size);
                            rodata->used = target->offset;
                            target->section = TAPE_SECTION_RELRO;
                            target->offset = moved;
                            dst_bytes = section->bytes + target->offset;
                        }
                        else
                        {
                            tape_cc_bail(cc, "a section is full");
                        }
                    }
                    if (cc->bail == NULL)
                    {
                        memcpy(dst_bytes + row_off, buf, stride);
                        for (uint32_t r = 0; r < row_reloc_count && cc->bail == NULL; r += 1)
                        {
                            const TapeRowReloc* const rr = row_relocs + r;
                            if (rr->str_id != 0)
                            {
                                const TapeString* const st = cc->tape->strings + (rr->str_id - 1u);
                                const uint32_t str_off = tape_cc_store_literal(cc, cc->tape->string_bytes + st->offset, st->length, true);
                                tape_object_reloc(cc->compiled, target->section, target->offset + row_off + rr->offset, cc->compiled->section_syms[TAPE_SECTION_STRINGS], (int64_t)str_off, R_X86_64_64);
                            }
                            else
                            {
                                cc->compiled->syms[rr->sym].flags |= BUSTER_TAPE_SYM_REFERENCED;
                                tape_object_reloc(cc->compiled, target->section, target->offset + row_off + rr->offset, rr->sym, rr->addend, R_X86_64_64);
                            }
                        }
                        cc->init_kept += row_reloc_count;
#if BUSTER_TAPE_DWARF
                        for (uint32_t e = 0; e < used_enum_count; e += 1)
                        {
                            tape_dwarf_enumerator_used(cc, used_enums[e]);
                        }
#endif
                        f->index += 1;
                        if (f->index > f->high)
                        {
                            f->high = f->index;
                        }
                        row_off += stride;
                        rows += 1;
                        // Consume `,` if another `{` follows, refilling the window at the window edge.
                        if (kinds[pos] == TAPE_COMMA && kinds[pos + 1u] == TAPE_LBRACE && f->index < f->count)
                        {
                            pos += 1;
                        }
                        else if (f->index < f->count && pos + 8u >= cc->scan->count)
                        {
                            uint32_t shift = 0;
                            if (tape_cc_init_row_refill(cc, pos, &shift))
                            {
                                kinds = cc->kinds;
                                data = cc->data;
                                bindings = cc->bindings;
                                pos = cc->pos;
                                if (kinds[pos] == TAPE_COMMA && kinds[pos + 1u] == TAPE_LBRACE)
                                {
                                    pos += 1;
                                }
                                else
                                {
                                    looping = false;
                                }
                            }
                            else
                            {
                                looping = false;
                            }
                        }
                        else
                        {
                            looping = false;
                        }
                    }
                }
                else
                {
                    uint32_t shift = 0;
                    if (pos + 16u >= cc->scan->count && tape_cc_init_row_refill(cc, saved_pos, &shift))
                    {
                        kinds = cc->kinds;
                        data = cc->data;
                        bindings = cc->bindings;
                        pos = cc->pos;
                    }
                    else
                    {
                        pos = saved_pos;
                        looping = false;
                    }
                }
            }
        }
        cc->pos = pos;
        if (rows != 0)
        {
            cc->last = 0;
        }
    }
    return rows != 0;
}

// Batched emitter for consecutive static 2D array-of-struct rows `{ { c0, c1 }, { c0, c1 } }, ...` (Zydis's
// `FILTERS_*[][K]` decoder tree tables, #4640). Handles pure-scalar flat structs with mid-table window refills and
// atomic per-outer-row rollback on any complex entry, eliminating thousands of inner TapeInitFrame pushes/pops.
static __attribute__((noinline)) bool tape_cc_init_struct_rows_2d(TapeCC* cc, TapeInitTarget* target, TapeInitFrame* f, uint32_t inner_arr_type, uint64_t start_offset)
{
    const TapeType* const arr = cc->types + (inner_arr_type >> BUSTER_TAPE_TYPE_SHIFT);
    uint32_t outer_rows = 0;
    if ((arr->flags & BUSTER_TAPE_TYPE_FLEXIBLE) == 0 && arr->count >= 1u && arr->size > 0 && tape_cc_class(cc, arr->inner) == TAPE_CLASS_RECORD)
    {
        tape_cc_init_row_cache_prepare(cc, arr->inner);
        const uint32_t stride = cc->row_cache_stride;
        const uint32_t mcount = cc->row_cache_mcount;
        const uint32_t inner_count = arr->count;
        const uint64_t outer_stride = arr->size;
        if (cc->row_cache_ok && cc->row_cache_all_scalar && outer_stride == (uint64_t)inner_count * stride)
        {
            const TapeRowField* const fields = cc->row_cache_fields;
            const uint8_t* kinds = cc->kinds;
            const uint32_t* data = cc->data;
            const TapeValue* bindings = cc->bindings;
            uint32_t pos = cc->pos;
            uint64_t row_off = start_offset;
            TapeSectionBytes* const section = cc->compiled->sections + target->section;
            uint8_t* const dst_bytes = section->bytes + target->offset;
            uint64_t dst_limit = target->size;
            uint32_t prev_hold = cc->hold;
            const __m512i zzero = _mm512_setzero_si512();
            bool outer_looping = true;
            while (outer_looping && f->index < f->count && cc->bail == NULL)
            {
                uint32_t outer_saved_pos = pos;
                const uint64_t saved_target_size = target->size;
                const uint64_t saved_sec_used = section->used;
                const uint64_t saved_dst_limit = dst_limit;
                if (kinds[pos] != TAPE_LBRACE)
                {
                    outer_looping = false;
                }
                else
                {
                    if (__builtin_expect(row_off + outer_stride > dst_limit, 0))
                    {
                        const uint64_t next_end = row_off + outer_stride;
                        if (target->offset + next_end > section->capacity)
                        {
                            tape_cc_bail(cc, "a section is full");
                        }
                        else
                        {
                            target->size = next_end;
                            if (target->offset + next_end > section->used)
                            {
                                const uint64_t prev_used = section->used;
                                section->used = target->offset + next_end;
                                if (__builtin_expect(section->used >= (UINT64_C(3) << 19) && (cc->sec_huge_mask & (1u << target->section)) == 0, 0))
                                {
                                    cc->sec_huge_mask |= (uint16_t)(1u << target->section);
                                    tape_arena_promote_huge_tail(cc->arena, section->bytes, section->capacity, prev_used);
                                }
                            }
                            dst_limit = next_end;
                        }
                    }
                    cc->hold = outer_saved_pos < prev_hold ? outer_saved_pos : prev_hold;
                    pos += 1;
                    uint32_t j = 0;
                    bool outer_ok = true;
                    bool outer_closed = false;
                    while (outer_ok && !outer_closed && cc->bail == NULL)
                    {
                        if (kinds[pos] == TAPE_RBRACE)
                        {
                            pos += 1;
                            outer_closed = true;
                        }
                        else if (kinds[pos] == TAPE_END)
                        {
                            uint32_t shift = 0;
                            if (tape_cc_init_row_refill(cc, pos, &shift))
                            {
                                outer_saved_pos -= shift;
                                if (prev_hold != UINT32_MAX)
                                {
                                    prev_hold -= shift;
                                }
                                kinds = cc->kinds;
                                data = cc->data;
                                bindings = cc->bindings;
                                pos = cc->pos;
                            }
                            else
                            {
                                outer_ok = false;
                            }
                        }
                        else if (j >= inner_count || kinds[pos] != TAPE_LBRACE)
                        {
                            outer_ok = false;
                        }
                        else
                        {
                            const uint32_t saved_inner = pos;
                            pos += 1;
                            uint64_t buf_words[33];
                            if (stride <= 8u)
                            {
                                buf_words[0] = 0;
                                buf_words[1] = 0;
                            }
                            else if (stride <= 16u)
                            {
                                buf_words[0] = 0;
                                buf_words[1] = 0;
                                buf_words[2] = 0;
                            }
                            else if (stride <= 64u)
                            {
                                _mm512_storeu_si512(buf_words, zzero);
                                buf_words[8] = 0;
                            }
                            else
                            {
                                memset(buf_words, 0, (stride + 15u) & ~UINT32_C(7));
                            }
                            uint8_t* const buf = (uint8_t*)buf_words;
                            bool row_ok = true;
                            bool closed = false;
#if BUSTER_TAPE_DWARF
                            uint32_t used_enums[128];
                            uint32_t used_enum_count = 0;
#endif
                            for (uint32_t i = 0; i < mcount && row_ok && !closed; i += 1)
                            {
                                const uint8_t k0 = kinds[pos];
                                if (k0 == TAPE_RBRACE)
                                {
                                    pos += 1;
                                    closed = true;
                                }
                                else
                                {
                                    const TapeRowField* const rf = fields + i;
                                    int64_t value = 0;
                                    uint32_t vtype = BUSTER_TAPE_T_INT;
                                    const uint8_t k1 = kinds[pos + 1u];
                                    if (BUSTER_TAPE_KIND_INT(k0) && (k1 == TAPE_COMMA || k1 == TAPE_RBRACE))
                                    {
                                        value = (int64_t)data[pos];
                                        pos += 1;
                                    }
                                    else if (k0 == TAPE_NUMBER && (k1 == TAPE_COMMA || k1 == TAPE_RBRACE) && cc->tape->numbers[data[pos]].type == TAPE_NUMBER_UINT)
                                    {
                                        value = (int64_t)cc->tape->numbers[data[pos]].bits;
                                        vtype = BUSTER_TAPE_T_UINT;
                                        pos += 1;
                                    }
                                    else if (k0 == TAPE_IDENT && (k1 == TAPE_COMMA || k1 == TAPE_RBRACE))
                                    {
                                        const uint32_t word = data[pos];
                                        const TapeValue* const b = bindings + word;
                                        const uint32_t vcls = tape_cc_class(cc, b->type);
                                        if (__builtin_expect(b->kind == TAPE_VALUE_IMM && tape_class_in(vcls, BUSTER_TAPE_CLASSES_INTEGER) && !tape_class_in(vcls, BUSTER_TAPE_CLASSES_UNREAD), 1))
                                        {
                                            value = b->imm;
                                            vtype = b->type;
#if BUSTER_TAPE_DWARF
                                            if (used_enum_count < 128u)
                                            {
                                                used_enums[used_enum_count] = word;
                                                used_enum_count += 1;
                                            }
                                            else
                                            {
                                                row_ok = false;
                                            }
#endif
                                            pos += 1;
                                        }
                                        else
                                        {
                                            row_ok = false;
                                        }
                                    }
                                    else
                                    {
                                        row_ok = tape_cc_init_row_parse_val(cc, kinds, data, bindings, &pos, &value, &vtype
#if BUSTER_TAPE_DWARF
                                                                            , used_enums, &used_enum_count
#endif
                                                                            );
                                    }
                                    const uint8_t sep = kinds[pos];
                                    if (row_ok && sep != TAPE_COMMA && sep != TAPE_RBRACE)
                                    {
                                        row_ok = false;
                                    }
                                    if (row_ok)
                                    {
                                        if (__builtin_expect(((rf->flags & 4u) != 0 && BUSTER_TAPE_ENUMS_DIFFER(vtype, rf->target_type)) || value < rf->lo || value > rf->hi, 0))
                                        {
                                            row_ok = false;
                                        }
                                        else
                                        {
                                            const uint64_t written = (rf->flags & 2u) != 0 ? (uint64_t)(value != 0) : (uint64_t)value;
                                            if (__builtin_expect((rf->flags & 0x80u) == 0, 1))
                                            {
                                                buf_words[rf->offset] |= (written & rf->mask) << rf->shift;
                                            }
                                            else
                                            {
                                                uint64_t u;
                                                memcpy(&u, buf + rf->offset, 8);
                                                u |= (written & rf->mask) << rf->shift;
                                                memcpy(buf + rf->offset, &u, 8);
                                            }
                                            pos += 1;
                                            if (sep == TAPE_RBRACE)
                                            {
                                                closed = true;
                                            }
                                        }
                                    }
                                }
                            }
                            if (row_ok && !closed)
                            {
                                if (kinds[pos] == TAPE_RBRACE)
                                {
                                    pos += 1;
                                    closed = true;
                                }
                                else
                                {
                                    row_ok = false;
                                }
                            }
                            if (row_ok && closed)
                            {
                                memcpy(dst_bytes + row_off + (uint64_t)j * stride, buf, stride);
#if BUSTER_TAPE_DWARF
                                for (uint32_t e = 0; e < used_enum_count; e += 1)
                                {
                                    tape_dwarf_enumerator_used(cc, used_enums[e]);
                                }
#endif
                                j += 1;
                                if (kinds[pos] == TAPE_COMMA)
                                {
                                    pos += 1;
                                }
                                else if (kinds[pos] == TAPE_RBRACE)
                                {
                                    pos += 1;
                                    outer_closed = true;
                                }
                                else if (pos + 8u >= cc->scan->count)
                                {
                                    uint32_t shift = 0;
                                    if (tape_cc_init_row_refill(cc, pos, &shift))
                                    {
                                        outer_saved_pos -= shift;
                                        if (prev_hold != UINT32_MAX)
                                        {
                                            prev_hold -= shift;
                                        }
                                        kinds = cc->kinds;
                                        data = cc->data;
                                        bindings = cc->bindings;
                                        pos = cc->pos;
                                        if (kinds[pos] == TAPE_COMMA)
                                        {
                                            pos += 1;
                                        }
                                        else if (kinds[pos] == TAPE_RBRACE)
                                        {
                                            pos += 1;
                                            outer_closed = true;
                                        }
                                        else
                                        {
                                            outer_ok = false;
                                        }
                                    }
                                    else
                                    {
                                        outer_ok = false;
                                    }
                                }
                                else
                                {
                                    outer_ok = false;
                                }
                            }
                            else
                            {
                                uint32_t shift = 0;
                                if (pos + 16u >= cc->scan->count && tape_cc_init_row_refill(cc, saved_inner, &shift))
                                {
                                    outer_saved_pos -= shift;
                                    if (prev_hold != UINT32_MAX)
                                    {
                                        prev_hold -= shift;
                                    }
                                    kinds = cc->kinds;
                                    data = cc->data;
                                    bindings = cc->bindings;
                                    pos = cc->pos;
                                }
                                else
                                {
                                    outer_ok = false;
                                }
                            }
                        }
                    }
                    cc->hold = prev_hold;
                    if (outer_ok && outer_closed && cc->bail == NULL)
                    {
                        f->index += 1;
                        if (f->index > f->high)
                        {
                            f->high = f->index;
                        }
                        row_off += outer_stride;
                        outer_rows += 1;
                        if (kinds[pos] == TAPE_COMMA && kinds[pos + 1u] == TAPE_LBRACE && f->index < f->count)
                        {
                            pos += 1;
                        }
                        else if (f->index < f->count && pos + 8u >= cc->scan->count)
                        {
                            uint32_t shift = 0;
                            if (tape_cc_init_row_refill(cc, pos, &shift))
                            {
                                prev_hold = cc->hold;
                                kinds = cc->kinds;
                                data = cc->data;
                                bindings = cc->bindings;
                                pos = cc->pos;
                                if (kinds[pos] == TAPE_COMMA && kinds[pos + 1u] == TAPE_LBRACE)
                                {
                                    pos += 1;
                                }
                                else
                                {
                                    outer_looping = false;
                                }
                            }
                            else
                            {
                                outer_looping = false;
                            }
                        }
                        else
                        {
                            outer_looping = false;
                        }
                    }
                    else
                    {
                        if (j != 0)
                        {
                            memset(dst_bytes + row_off, 0, (uint64_t)j * stride);
                        }
                        target->size = saved_target_size;
                        section->used = saved_sec_used;
                        dst_limit = saved_dst_limit;
                        pos = outer_saved_pos;
                        outer_looping = false;
                    }
                }
            }
            cc->hold = prev_hold;
            cc->pos = pos;
            if (outer_rows != 0)
            {
                cc->last = 0;
            }
        }
    }
    return outer_rows != 0;
}

// Write a TAPE_RAW_BYTES blob (comma-terminated 0x00..0xff byte run from front_try_raw_hex_bytes) into an initializer.
static __attribute__((noinline)) void tape_cc_init_raw_bytes(TapeCC* cc, TapeInitTarget* target, TapeInitFrame* frames, uint32_t* depth, uint32_t sub_type, uint32_t sub_class, uint64_t sub_offset)
{
    const TapeRawBytes rb = cc->tape->raw_bytes[cc->data[cc->pos]];
    const uint8_t* const src = cc->tape->raw_byte_buf + rb.offset;
    const uint32_t n = rb.length;
    TapeInitFrame* f = frames + *depth - 1u;
    cc->last = 0;
    cc->pos += 1;
    if (target->is_static && f->is_array && (sub_class == TAPE_CLASS_U8 || sub_class == TAPE_CLASS_I8) && f->count - f->index >= n)
    {
        if (sub_class == TAPE_CLASS_I8 && rb.max_byte > 127u)
        {
            const TapeValue literal = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = (int64_t)rb.max_byte };
            // (A raw run's bytes are written 0xHH: bit patterns, which a signed char takes quietly.)
            tape_cc_conversion_check(cc, &literal, sub_type, BUSTER_TAPE_LAST_BIT_PATTERN, BUSTER_TAPE_GATE_NONE);
        }
        uint8_t* const bytes = tape_cc_static_bytes(cc, target, sub_offset + n);
        if (cc->bail == NULL)
        {
            memcpy(bytes + sub_offset, src, n);
            f->index += n;
            if (f->index > f->high)
            {
                f->high = f->index;
            }
        }
    }
    else if (target->is_static && f->is_array && sub_class >= TAPE_CLASS_I16 && sub_class <= TAPE_CLASS_U64 && f->count - f->index >= n)
    {
        const uint32_t size = tape_class_sizes[sub_class];
        uint8_t* const bytes = tape_cc_static_bytes(cc, target, sub_offset + (uint64_t)n * size);
        if (cc->bail == NULL)
        {
            uint8_t* dst = bytes + sub_offset;
            uint32_t i = 0;
            if (size == 2u)
            {
                for (; i + 16u <= n; i += 16u)
                {
                    _mm256_storeu_si256((__m256i*)(dst + (uint64_t)i * 2u), _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(src + i))));
                }
            }
            else if (size == 4u)
            {
                for (; i + 16u <= n; i += 16u)
                {
                    _mm512_storeu_si512(dst + (uint64_t)i * 4u, _mm512_cvtepu8_epi32(_mm_loadu_si128((const __m128i*)(src + i))));
                }
            }
            else
            {
                for (; i + 8u <= n; i += 8u)
                {
                    _mm512_storeu_si512(dst + (uint64_t)i * 8u, _mm512_cvtepu8_epi64(_mm_loadl_epi64((const __m128i*)(src + i))));
                }
            }
            for (; i < n; i += 1u)
            {
                const uint64_t v = src[i];
                memcpy(dst + (uint64_t)i * size, &v, size);
            }
            f->index += n;
            if (f->index > f->high)
            {
                f->high = f->index;
            }
        }
    }
    else
    {
        for (uint32_t i = 0; i < n && cc->bail == NULL; i += 1u)
        {
            while (*depth > 1u && !frames[*depth - 1u].braced && frames[*depth - 1u].index >= frames[*depth - 1u].count)
            {
                *depth -= 1u;
            }
            f = frames + *depth - 1u;
            if (f->index >= f->count)
            {
                tape_cc_bail(cc, "more initializers than the object has places");
            }
            else
            {
                uint32_t elem_type;
                uint64_t elem_offset;
                tape_cc_init_cursor(cc, f, &elem_type, &elem_offset);
                uint32_t elem_class = tape_cc_class(cc, elem_type);
                while ((elem_class == TAPE_CLASS_RECORD || elem_class == TAPE_CLASS_ARRAY) && cc->bail == NULL)
                {
                    f->index += 1u;
                    if (f->index > f->high)
                    {
                        f->high = f->index;
                    }
                    if (*depth >= BUSTER_TAPE_INIT_FRAMES)
                    {
                        tape_cc_bail(cc, "an initializer nested too deep for the path");
                    }
                    else
                    {
                        tape_cc_init_sub_frame(cc, frames, *depth, elem_type, elem_offset, false);
                        *depth += 1u;
                        f = frames + *depth - 1u;
                        if (f->count == 0)
                        {
                            tape_cc_bail(cc, "an initializer for an empty aggregate");
                        }
                        else
                        {
                            tape_cc_init_cursor(cc, f, &elem_type, &elem_offset);
                            elem_class = tape_cc_class(cc, elem_type);
                        }
                    }
                }
                if (cc->bail == NULL)
                {
                    f->index += 1u;
                    if (f->index > f->high)
                    {
                        f->high = f->index;
                    }
                    const TapeValue constant = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = (int64_t)src[i] };
                    if (target->is_static)
                    {
                        tape_cc_init_store(cc, target, elem_type, elem_offset, &constant, BUSTER_TAPE_LISTED(f->braced));
                    }
                    else
                    {
                        cc->vtop += 1;
                        *cc->vtop = constant;
                        tape_cc_init_store(cc, target, elem_type, elem_offset, NULL, BUSTER_TAPE_LISTED(f->braced));
                    }
                }
            }
        }
    }
}

// A volatile local's braced list (#4283): every store to the object is an access (C17 5.1.2.3p6), so it is written
// element by element, each at its own width, and an element no entry wrote is zeroed alone, not under one clear of the
// whole object first. Whether `type` is such an object's: volatile itself, or an array of volatile elements.
static inline uint32_t tape_cc_init_volatile(const TapeCC* cc, uint32_t type)
{
    uint32_t element = type;
    while (tape_cc_class(cc, element) == TAPE_CLASS_ARRAY)
    {
        element = cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].inner;
    }
    return (uint32_t)(((BUSTER_TAPE_OWN_QUALIFIERS(type) | BUSTER_TAPE_OWN_QUALIFIERS(element)) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0);
}

#define BUSTER_TAPE_INIT_VOLATILE_ZEROS 64u

// A volatile local of `type` from a braced list (tape_cc_init_volatile) leaves unless the path writes it: an array of
// scalars or a struct of them, none a bit-field, whose elements' places the walk's track gives
// (tape_cc_init_volatile_zeros). A union, a bit-field (its unit is read before it is written) and a nested aggregate
// leave.
static __attribute__((noinline, cold)) void tape_cc_init_volatile_check(TapeCC* cc, uint32_t type)
{
    const TapeType* const entry = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    bool flat = false;
    if (entry->kind == TAPE_TYPE_ARRAY)
    {
        flat = (entry->flags & BUSTER_TAPE_TYPE_FLEXIBLE) == 0 && tape_class_in(tape_cc_class(cc, entry->inner), BUSTER_TAPE_CLASSES_SCALAR);
    }
    else if (entry->kind == TAPE_TYPE_STRUCT && entry->count != 0)
    {
        flat = true;
        for (uint32_t m = 0; m < entry->count; m += 1)
        {
            const TapeMember* const member = cc->members + entry->first + m;
            flat = flat && member->name != 0 && tape_class_in(tape_cc_class(cc, member->type), BUSTER_TAPE_CLASSES_SCALAR);
        }
    }
    if (!flat)
    {
        tape_cc_bail(cc, "a volatile local's initializer of an aggregate that isn't an array or a struct of scalars");
    }
}

// The zeros of a volatile local's flat list (tape_cc_init_volatile_check) at the walk's end, `end` the bit its last run
// ended at: each element no run of the track covers is zeroed by one store of its width, and each byte no element has
// (a struct's padding) by tape_cc_zero. Where more than BUSTER_TAPE_INIT_VOLATILE_ZEROS elements are zeroed, the unit
// leaves for the full pipeline, whose stores of them are a loop.
static __attribute__((noinline, cold)) void tape_cc_init_volatile_zeros(TapeCC* cc, const TapeInitTrack* track, TapeInitTarget* target, uint32_t type, uint64_t end)
{
    const uint32_t n = cc->init_span_count - track->base;
    const uint64_t* const spans = cc->init_spans + (uint64_t)track->base * 2u;
    const uint8_t* const kinds = cc->init_kinds + track->base;
    TapeInitFrame frame;
    tape_cc_init_frame(cc, &frame, type, 0, true, true);
    const uint64_t size = tape_cc_size(cc, type);
    uint64_t covered = 0;
    uint32_t zeros = 0;
    for (uint32_t index = 0; index < frame.count && cc->bail == NULL; index += 1)
    {
        frame.index = index;
        uint32_t element;
        uint64_t offset;
        tape_cc_init_cursor(cc, &frame, &element, &offset);
        const uint64_t bit = offset * 8u;
        uint32_t written = (uint32_t)(bit >= track->run_start) & (uint32_t)(bit < end);
        for (uint32_t i = 0; i < n; i += 1)
        {
            written |= (uint32_t)((kinds[i] & BUSTER_TAPE_INIT_RUN) != 0) & (uint32_t)(bit >= spans[i * 2u]) & (uint32_t)(bit < spans[i * 2u + 1u]);
        }
        const uint32_t width = tape_cc_size(cc, element);
        if (offset > covered)
        {
            TapeValue padding = tape_cc_init_place(cc, target, element, covered, NULL);
            tape_cc_zero(cc, &padding, (uint32_t)(offset - covered));
            tape_cc_release(cc, &padding);
        }
        if (written == 0 && zeros >= BUSTER_TAPE_INIT_VOLATILE_ZEROS)
        {
            tape_cc_bail(cc, "a volatile local's initializer that leaves many elements zero");
        }
        else if (written == 0)
        {
            TapeValue place = tape_cc_init_place(cc, target, element, offset, NULL);
            tape_x_mov_mi(cc, &place, 0, width);
            tape_cc_release(cc, &place);
            zeros += 1;
        }
        covered = offset + width > covered ? offset + width : covered;
    }
    if (size > covered && cc->bail == NULL)
    {
        TapeValue padding = tape_cc_init_place(cc, target, type, covered, NULL);
        tape_cc_zero(cc, &padding, (uint32_t)(size - covered));
        tape_cc_release(cc, &padding);
    }
}

// A GNU range designator's entry, `[low ... high] = value` (#4252: executable.c's and c_preprocessor_impl.c's tables),
// once its designators put the cursor at `low`: a static object's scalar elements, each given the value, which is read
// once, as clang's is (an address constant's one string, not one for each). An element that is an aggregate, a braced
// value and an automatic object leave.
static __attribute__((noinline, cold)) void tape_cc_init_range(TapeCC* cc, TapeInitTarget* target, TapeInitFrame* f, uint32_t high)
{
    uint32_t sub_type;
    uint64_t sub_offset;
    tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
    const uint32_t sub_class = tape_cc_class(cc, sub_type);
    // A GNU range designator where -Wgnu, -Wgnu-designator or -pedantic turns its warning on (#4648): the -Wall
    // variant leaves (the plain unit writes it, as the full pipeline is silent there under -Wpedantic).
    if ((cc->request->wall_families & BUSTER_C_TAPE_WALL_GNU_RANGE) != 0 && !cc->request->quiet)
    {
        tape_cc_bail(cc, "a GNU range designator (-Wgnu-designator)");
    }
    else if (!target->is_static || sub_class == TAPE_CLASS_RECORD || sub_class == TAPE_CLASS_ARRAY || tape_cc_peek(cc, 0) == TAPE_LBRACE)
    {
        tape_cc_bail(cc, "a range designator of something but a static object's scalars");
    }
    else
    {
        TapeValue constant = { 0 };
        const TapeOp* const earlier = tape_cc_brace_element(cc);
        if (!tape_cc_constant_token(cc, &constant))
        {
            (void)tape_cc_constant(cc, &constant);
        }
        cc->brace_base = earlier;
        for (uint32_t index = f->index; index <= high && cc->bail == NULL; index += 1)
        {
            f->index = index;
            tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
            tape_cc_init_store(cc, target, sub_type, sub_offset, &constant, BUSTER_TAPE_LISTED(f->braced));
        }
        f->index = high + 1u;
        f->high = f->index > f->high ? f->index : f->high;
    }
}

// Whether the token before an initializer list's element separates it, 1 or 0: the list's `{`, a comma, or a run of
// bytes (TAPE_RAW_BYTES ends with its comma). A comma after one of them has no element before it (#4709). At a
// window's first token the window doesn't say: 2, which neither test takes. One test without a branch before it.
static inline uint32_t tape_cc_init_separated(const TapeCC* cc)
{
    const uint32_t previous = cc->kinds[cc->pos - (uint32_t)(cc->pos != 0)];
    return ((uint32_t)(previous == TAPE_COMMA) | (uint32_t)(previous == TAPE_LBRACE) | (uint32_t)(previous == TAPE_RAW_BYTES)) | ((uint32_t)(cc->pos == 0) << 1);
}

// An initializer list's element without a comma before it, or a comma without an element (#4709).
static __attribute__((noinline, cold)) void tape_cc_init_separator(TapeCC* cc)
{
    tape_cc_bail(cc, "an initializer list's elements without a comma between them, or an empty element");
}

// A static initializer's element (or whole object) of record or array type `type`, whose initializer is a compound
// literal of that very type named by a typedef, in parentheses or not (GNU's constant, as clang reads it: #4252,
// c_check_program_vector_convert.c's tables of BUSTER_CHECK_VECTOR_FORMS's `((CheckVectorForms){ { ... } })`, and its
// `static const CheckVectorForms shifts = ...`): its parentheses and type read, and true, `*literal` 1 plus the
// parentheses around it; its list is then the element's (or the object's), read by tape_cc_initializer's own walk (the
// path doesn't recurse), and tape_cc_init_compound_close reads past it. False, and nothing read, for any other
// initializer (a cast under brace elision's included).
static __attribute__((noinline, cold)) bool tape_cc_init_compound(TapeCC* cc, uint32_t type, uint32_t* literal)
{
    uint32_t parens = 0;
    while (parens < 8u && tape_cc_peek(cc, parens) == TAPE_LPAREN && tape_cc_peek(cc, parens + 1u) == TAPE_LPAREN)
    {
        parens += 1;
    }
    const bool shaped = tape_cc_peek(cc, parens) == TAPE_LPAREN && tape_cc_peek(cc, parens + 1u) == TAPE_IDENT && tape_cc_peek(cc, parens + 2u) == TAPE_RPAREN &&
                        tape_cc_peek(cc, parens + 3u) == TAPE_LBRACE && tape_cc_starts_type_at(cc, parens + 1u);
    if (shaped)
    {
        cc->pos += parens + 1u;
        const uint32_t named = tape_cc_type_name(cc);
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a compound literal's type");
        if (cc->bail == NULL && tape_cc_unqualified(named) != tape_cc_unqualified(type))
        {
            tape_cc_bail(cc, "a compound literal in a constant");
        }
        *literal = parens + 1u;
    }
    return shaped;
}

// Past a compound literal's list (tape_cc_init_compound's `literal`): its parentheses' ends, then anything but the
// element's or the object's end leaves.
static __attribute__((noinline, cold)) void tape_cc_init_compound_close(TapeCC* cc, uint32_t literal)
{
    for (uint32_t p = 1; p < literal && cc->bail == NULL; p += 1)
    {
        tape_cc_expect(cc, TAPE_RPAREN, "a compound literal in a constant");
    }
    const uint32_t after = tape_cc_peek(cc, 0);
    if (cc->bail == NULL && after != TAPE_COMMA && after != TAPE_RBRACE && after != TAPE_SEMI)
    {
        tape_cc_bail(cc, "a compound literal in a constant");
    }
}

static void tape_cc_initializer(TapeCC* cc, TapeInitTarget* target, uint32_t type, uint32_t* count)
{
    const uint32_t cls = tape_cc_class(cc, type);
    const bool aggregate = cls == TAPE_CLASS_RECORD || cls == TAPE_CLASS_ARRAY;
    const bool chars = tape_cc_is_char_array(cc, type);
    // A compound literal of the object's type: its list is the object's, whose frame closes its parentheses too
    // (#4252, tape_cc_init_compound; only `( name ) {` is one, so the walk below takes it).
    uint32_t whole_literal = 0;
    if (__builtin_expect(tape_cc_peek(cc, 0) == TAPE_LPAREN, 0) && cls == TAPE_CLASS_RECORD && target->is_static)
    {
        (void)tape_cc_init_compound(cc, type, &whole_literal);
    }
    const uint32_t first = tape_cc_peek(cc, 0);
    if (count != NULL)
    {
        *count = 0;
    }
    if (chars && (first == TAPE_STRING || (first == TAPE_LBRACE && tape_cc_peek(cc, 1) == TAPE_STRING)))
    {
        const bool braced = first == TAPE_LBRACE;
        cc->pos += braced;
        const uint32_t elements = tape_cc_init_string(cc, target, type, 0, NULL, false);
        if (count != NULL)
        {
            *count = elements;
        }
        if (braced)
        {
            (void)tape_cc_accept(cc, TAPE_COMMA);
            tape_cc_expect(cc, TAPE_RBRACE, "expected } after a string initializer");
        }
    }
    else if (first != TAPE_LBRACE || !aggregate)
    {
        // One expression, in braces or not.
        const bool braced = first == TAPE_LBRACE;
        cc->pos += braced;
        const TapeOp* const earlier = braced ? tape_cc_brace_element(cc) : cc->brace_base;
        if (tape_cc_init_label(cc, target, type, 0))
        {
        }
        else if (target->is_static)
        {
            TapeValue constant;
            if (tape_cc_constant(cc, &constant))
            {
                tape_cc_init_store(cc, target, type, 0, &constant, BUSTER_TAPE_LISTED(braced));
            }
        }
        else
        {
            tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
            BUSTER_TAPE_STREAM_INITIALIZE(cc, target->is_static, target->base, type);
            tape_cc_init_store(cc, target, type, 0, NULL, BUSTER_TAPE_LISTED(braced));
        }
        cc->brace_base = earlier;
        if (braced)
        {
            (void)tape_cc_accept(cc, TAPE_COMMA);
            tape_cc_expect(cc, TAPE_RBRACE, "expected } after an initializer");
        }
    }
    else
    {
        TapeInitFrame frames[BUSTER_TAPE_INIT_FRAMES];
        uint32_t depth = 1;
        TapeInitTrack track = tape_cc_init_track(cc);
        cc->pos += 1;
        tape_cc_init_frame(cc, &frames[0], type, 0, true, !target->is_static);
        frames[0].literal = (uint8_t)whole_literal;
        // A volatile local's elements are each written once (#4283): those the list leaves out are zeroed at its end.
        const uint32_t volatile_local = (uint32_t)!target->is_static & tape_cc_init_volatile(cc, type);
        if (__builtin_expect(volatile_local != 0, 0))
        {
            tape_cc_init_volatile_check(cc, type);
        }
        else if (!target->is_static)
        {
            // Everything the list leaves out is zero.
            const TapeValue place = tape_cc_init_place(cc, target, type, 0, NULL);
            tape_cc_zero(cc, &place, tape_cc_size(cc, type));
            tape_cc_release(cc, &place);
        }
        // Static callers already reserved the complete object. An unsized array grows as the entries are written.
        while (depth != 0 && cc->bail == NULL)
        {
            const uint32_t kind = tape_cc_peek(cc, 0);
            if (kind == TAPE_RBRACE)
            {
                // The innermost braced list closes, with the lists the cursor went into without braces.
                const uint32_t inner = depth;
                bool partial = false;
                while (!frames[depth - 1u].braced)
                {
                    partial |= frames[depth - 1u].index < frames[depth - 1u].count;
                    depth -= 1;
                }
                partial |= frames[depth - 1u].index < frames[depth - 1u].count;
                if (__builtin_expect(depth > 1u ? partial : track.checking != 0, 0))
                {
                    tape_cc_init_closed(cc, &track, frames, inner, depth);
                }
                if (depth == 1u && count != NULL)
                {
                    *count = frames[0].high;
                }
                const uint32_t closed = frames[depth - 1u].literal;
                depth -= 1;
                cc->pos += 1;
                if (__builtin_expect(closed != 0, 0))
                {
                    tape_cc_init_compound_close(cc, closed);
                }
            }
            else if (kind == TAPE_COMMA)
            {
                // (One after the list's `{` or after another comma, `{ , 1 }` or `{ 1,, 2 }`: clang's "expected
                // expression", #4709. A window that starts at it doesn't say.)
                if (__builtin_expect(tape_cc_init_separated(cc) == 1u, 0))
                {
                    tape_cc_init_separator(cc);
                }
                cc->pos += 1;
            }
            else if (kind == TAPE_EOF)
            {
                tape_cc_bail(cc, "the unit ends inside an initializer");
            }
            else
            {
                // (An element starts after the list's `{` or a comma: after another, `{ 1 2 }` or `{ {1} {2} }`, it is
                // clang's "expected '}'", #4709. A window that starts at it doesn't say.)
                if (__builtin_expect(tape_cc_init_separated(cc) == 0u, 0))
                {
                    tape_cc_init_separator(cc);
                }
                bool designated = false;
                if (kind == TAPE_DOT || kind == TAPE_LBRACKET)
                {
                    // Designators: from the innermost braced list down. (The walk's place without them, for
                    // -Winitializer-overrides.)
                    const uint64_t position = tape_cc_init_position(cc, frames, depth);
                    while (!frames[depth - 1u].braced)
                    {
                        depth -= 1;
                    }
                    TapeInitFrame* f = frames + depth - 1u;
                    bool more = true;
                    bool first_designator = true;
                    // A range designator's last element, or 0 (it must be the last designator: tape_cc_init_range).
                    uint32_t range = 0;
                    while (more && cc->bail == NULL)
                    {
                        const uint32_t designator = tape_cc_peek(cc, 0);
                        if (designator != TAPE_DOT && designator != TAPE_LBRACKET)
                        {
                            more = false;
                        }
                        else
                        {
                            if (__builtin_expect(range != 0, 0))
                            {
                                tape_cc_bail(cc, "a range designator before another designator");
                            }
                            if (!first_designator)
                            {
                                // A further designator goes into the sub-object the last one named.
                                uint32_t sub_type;
                                uint64_t sub_offset;
                                tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
                                const uint32_t sub_class = tape_cc_class(cc, sub_type);
                                if ((sub_class != TAPE_CLASS_RECORD && sub_class != TAPE_CLASS_ARRAY) || depth >= BUSTER_TAPE_INIT_FRAMES)
                                {
                                    tape_cc_bail(cc, "a designator into something that isn't an aggregate");
                                }
                                else
                                {
                                    f->index += 1;
                                    if (f->index > f->high)
                                    {
                                        f->high = f->index;
                                    }
                                    tape_cc_init_sub_frame(cc, frames, depth, sub_type, sub_offset, false);
                                    depth += 1;
                                    f = frames + depth - 1u;
                                }
                            }
                            first_designator = false;
                            cc->pos += 1;
                            if (designator == TAPE_LBRACKET)
                            {
                                const int64_t index = tape_cc_const_int_value(cc);
                                // (GNU's `[low ... high]`: clang's error where high is below low.)
                                const bool ranged = tape_cc_accept(cc, TAPE_ELLIPSIS);
                                const int64_t last = ranged ? tape_cc_const_int_value(cc) : index;
                                tape_cc_expect(cc, TAPE_RBRACKET, "expected ] after a designator");
                                if (!f->is_array || index < 0 || (uint64_t)index >= f->count || last < index || (uint64_t)last >= f->count)
                                {
                                    tape_cc_bail(cc, "an array designator out of its array");
                                }
                                f->index = (uint32_t)index;
                                range = ranged ? (uint32_t)last : 0u;
                            }
                            else if (tape_cc_peek(cc, 0) != TAPE_IDENT || f->is_array)
                            {
                                tape_cc_bail(cc, "a member designator that names no member");
                            }
                            else
                            {
                                const uint32_t name = cc->data[cc->pos];
                                cc->pos += 1;
                                tape_cc_init_designate(cc, frames, &depth, name);
                                f = frames + depth - 1u;
                            }
                        }
                    }
                    tape_cc_expect(cc, TAPE_ASSIGN, "expected = after a designator");
                    designated = true;
                    if (cc->bail == NULL)
                    {
                        const uint64_t target = tape_cc_init_bit(cc, frames + depth - 1u);
                        if (target != position)
                        {
                            tape_cc_init_jump(cc, &track, position, target);
                        }
                    }
                    if (__builtin_expect(range != 0, 0) && cc->bail == NULL)
                    {
                        tape_cc_init_range(cc, target, f, range);
                        continue;
                    }
                }
                // The lists the cursor went into without braces and filled are left.
                while (depth > 1u && !frames[depth - 1u].braced && frames[depth - 1u].index >= frames[depth - 1u].count)
                {
                    depth -= 1;
                }
                TapeInitFrame* f = frames + depth - 1u;
                (void)designated;
                const bool ran = target->is_static && !f->is_array && f->index < f->count && cc->types[f->type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_STRUCT &&
                                 tape_cc_init_run(cc, target, f);
                if (ran)
                {
                    // The run took its entries; the walk goes on at the token it stopped at.
                }
                else if (f->index >= f->count)
                {
                    tape_cc_bail(cc, "more initializers than the object has places");
                }
                else if (cc->bail == NULL)
                {
                    uint32_t sub_type;
                    uint64_t sub_offset;
                    tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
                    uint32_t sub_class = tape_cc_class(cc, sub_type);
                    const uint32_t token = tape_cc_peek(cc, 0);
                    uint32_t literal = 0;
                    if (token == TAPE_LBRACE)
                    {
                        if (target->is_static && track.checking == 0 && f->is_array && sub_class == TAPE_CLASS_RECORD && f->count - f->index >= 2u &&
                            tape_cc_init_struct_rows(cc, target, f, sub_type, sub_offset))
                        {
                            // Consumed one or more flat-struct rows directly.
                        }
                        else if (target->is_static && track.checking == 0 && f->is_array && sub_class == TAPE_CLASS_ARRAY && f->count - f->index >= 2u &&
                                 tape_cc_init_struct_rows_2d(cc, target, f, sub_type, sub_offset))
                        {
                            // Consumed one or more 2D flat-struct array rows directly.
                        }
                        else
                        {
                            f->index += 1;
                            if (f->index > f->high)
                            {
                                f->high = f->index;
                            }
                            if (tape_cc_is_char_array(cc, sub_type) && tape_cc_peek(cc, 1) == TAPE_STRING)
                            {
                                cc->pos += 1;
                                (void)tape_cc_init_string(cc, target, sub_type, sub_offset, &track, depth > 1u);
                                (void)tape_cc_accept(cc, TAPE_COMMA);
                                tape_cc_expect(cc, TAPE_RBRACE, "expected } after a string initializer");
                            }
                            else if (sub_class == TAPE_CLASS_RECORD || sub_class == TAPE_CLASS_ARRAY)
                            {
                                if (depth >= BUSTER_TAPE_INIT_FRAMES)
                                {
                                    tape_cc_bail(cc, "an initializer nested too deep for the path");
                                }
                                else
                                {
                                    if (__builtin_expect(track.checking != 0, 0))
                                    {
                                        tape_cc_init_braced(cc, &track, sub_type, sub_offset);
                                    }
                                    cc->pos += 1;
                                    tape_cc_init_sub_frame(cc, frames, depth, sub_type, sub_offset, true);
                                    depth += 1;
                                }
                            }
                            else
                            {
                                // A scalar in braces: clang warns of the braces (-Wbraced-scalar-init, #4531), which the
                                // path doesn't say, but for an empty list's (`{}`, no warning). Under -w it is written,
                                // its value a listed one, as clang's conversion is quiet in its braces (#4514).
                                cc->pos += 1;
                                if (tape_cc_peek(cc, 0) != TAPE_RBRACE)
                                {
                                    tape_cc_bail_warning(cc, "a scalar member or element in braces of its own (-Wbraced-scalar-init)");
                                }
                                const TapeOp* const earlier = tape_cc_brace_element(cc);
                                if (target->is_static)
                                {
                                    TapeValue constant;
                                    if (tape_cc_constant(cc, &constant))
                                    {
                                        tape_cc_init_store(cc, target, sub_type, sub_offset, &constant, BUSTER_TAPE_LISTED(true));
                                    }
                                }
                                else
                                {
                                    const uint32_t effects = tape_cc_init_effects(cc);
                                    tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
                                    // (A value whose expression had an effect, `(f(), 1)` too: an override can't take it back.)
                                    cc->init_kept += (uint32_t)(tape_cc_init_effects(cc) != effects);
                                    tape_cc_init_store(cc, target, sub_type, sub_offset, NULL, BUSTER_TAPE_LISTED(true));
                                }
                                cc->brace_base = earlier;
                                (void)tape_cc_accept(cc, TAPE_COMMA);
                                tape_cc_expect(cc, TAPE_RBRACE, "expected } after an initializer");
                            }
                        }
                    }
                    else if (token == TAPE_STRING && tape_cc_is_char_array(cc, sub_type))
                    {
                        f->index += 1;
                        if (f->index > f->high)
                        {
                            f->high = f->index;
                        }
                        (void)tape_cc_init_string(cc, target, sub_type, sub_offset, &track, depth > 1u);
                    }
                    else if (token == TAPE_AMPAMP && sub_class == TAPE_CLASS_PTR && tape_cc_init_label(cc, target, sub_type, sub_offset))
                    {
                        // A table's entry: a label's address.
                        f->index += 1;
                        if (f->index > f->high)
                        {
                            f->high = f->index;
                        }
                    }
                    else if (token == TAPE_RAW_BYTES)
                    {
                        tape_cc_init_raw_bytes(cc, target, frames, &depth, sub_type, sub_class, sub_offset);
                    }
                    else if (BUSTER_TAPE_KIND_INT(token) && target->is_static && f->is_array && f->count - f->index >= 16u &&
                             sub_class >= TAPE_CLASS_I8 && sub_class <= TAPE_CLASS_U64 && tape_cc_init_integers(cc, target, f, tape_cc_entry_range(sub_class, sub_type, f->braced), sub_offset))
                    {
                        // The next token starts the next entry, possibly in the enclosing frame.
                    }
                    else if (target->is_static && tape_class_in(sub_class, BUSTER_TAPE_CLASSES_INTEGER) && (BUSTER_TAPE_KIND_INT(token) || (token == TAPE_MINUS && BUSTER_TAPE_KIND_INT(tape_cc_peek(cc, 1)))) &&
                             (tape_cc_peek(cc, 1u + (token == TAPE_MINUS)) == TAPE_COMMA || tape_cc_peek(cc, 1u + (token == TAPE_MINUS)) == TAPE_RBRACE))
                    {
                        // A table's entry, most of them: an integer constant for an integer, written as it is read.
                        const bool negative = token == TAPE_MINUS;
                        const int64_t value = negative ? -(int64_t)cc->data[cc->pos + 1u] : (int64_t)cc->data[cc->pos];
                        // (One unsigned compare: outside [low, high] is past high - low once low is taken away.)
                        if (__builtin_expect((uint64_t)value - (uint64_t)tape_conversion_low[sub_class] > (uint64_t)tape_conversion_high[sub_class] - (uint64_t)tape_conversion_low[sub_class], 0))
                        {
                            // An int that may not fit the element (#3820); a bit pattern's alone is its shape, and a
                            // brace's own element is listed (#4514).
                            const TapeValue literal = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM, .imm = value };
                            const uint32_t shape = negative ? BUSTER_TAPE_LAST_SIGN_BITS : token == TAPE_INT_PATTERN ? BUSTER_TAPE_LAST_BIT_PATTERN : 0u;
                            tape_cc_conversion_check(cc, &literal, sub_type, shape | BUSTER_TAPE_LISTED(f->braced), BUSTER_TAPE_GATE_NONE);
                        }
                        const uint32_t size = tape_class_sizes[sub_class];
                        const int64_t stored = sub_class == TAPE_CLASS_BOOL ? value != 0 : value;
                        uint8_t* const bytes = tape_cc_static_bytes(cc, target, sub_offset + size);
                        memcpy(bytes + sub_offset, &stored, size);
                        cc->pos += 1u + negative;
                        f->index += 1;
                        if (f->index > f->high)
                        {
                            f->high = f->index;
                        }
                    }
                    else if (__builtin_expect(token == TAPE_LPAREN, 0) && target->is_static && sub_class == TAPE_CLASS_RECORD && track.checking == 0 &&
                             tape_cc_init_compound(cc, sub_type, &literal))
                    {
                        // A compound literal of the element's record type: its list is the element's, a braced
                        // sub-object's, its parentheses closed with it (#4252; an array's is clang's error). Where the
                        // walk checks overrides (a designator went back, in a literal's list too), one leaves.
                        f->index += 1;
                        if (f->index > f->high)
                        {
                            f->high = f->index;
                        }
                        if (depth >= BUSTER_TAPE_INIT_FRAMES)
                        {
                            tape_cc_bail(cc, "an initializer nested too deep for the path");
                        }
                        else if (cc->bail == NULL)
                        {
                            cc->pos += 1;
                            tape_cc_init_sub_frame(cc, frames, depth, sub_type, sub_offset, true);
                            frames[depth].literal = (uint8_t)literal;
                            depth += 1;
                        }
                    }
                    else
                    {
                        // An expression. A local's is compiled first: a record's value initializes a whole record.
                        TapeValue constant = { 0 };
                        bool whole = false;
                        uint32_t effect = 0;
                        const TapeOp* const earlier = tape_cc_brace_element(cc);
                        if (target->is_static)
                        {
                            if (!tape_cc_constant_token(cc, &constant))
                            {
                                (void)tape_cc_constant(cc, &constant);
                            }
                        }
                        else
                        {
                            const uint32_t effects = tape_cc_init_effects(cc);
                            tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
                            // (A value whose expression had an effect, `(f(), 1)` too.)
                            effect = (uint32_t)(tape_cc_init_effects(cc) != effects);
                            whole = sub_class == TAPE_CLASS_RECORD && tape_cc_class(cc, cc->vtop->type) == TAPE_CLASS_RECORD && tape_cc_size(cc, cc->vtop->type) == tape_cc_size(cc, sub_type);
                        }
                        cc->brace_base = earlier;
                        // The cursor goes into aggregates down to the scalar the expression is for.
                        while ((sub_class == TAPE_CLASS_RECORD || sub_class == TAPE_CLASS_ARRAY) && !whole && cc->bail == NULL)
                        {
                            f->index += 1;
                            if (f->index > f->high)
                            {
                                f->high = f->index;
                            }
                            if (depth >= BUSTER_TAPE_INIT_FRAMES)
                            {
                                tape_cc_bail(cc, "an initializer nested too deep for the path");
                            }
                            else if (tape_cc_init_in_string(&track, sub_offset * 8u, (sub_offset + tape_cc_size(cc, sub_type)) * 8u) &&
                                     !tape_cc_init_string_rebuild(cc, target, &track, sub_type, sub_offset))
                            {
                                // Several strings' arrays, or part of one: the path leaves (#4366).
                                tape_cc_bail(cc, "a brace-elided entry that replaces an earlier string's array (-Winitializer-overrides)");
                            }
                            else
                            {
                                tape_cc_init_sub_frame(cc, frames, depth, sub_type, sub_offset, false);
                                depth += 1;
                                f = frames + depth - 1u;
                                if (f->count == 0)
                                {
                                    tape_cc_bail(cc, "an initializer for an empty aggregate");
                                }
                                else
                                {
                                    tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
                                    sub_class = tape_cc_class(cc, sub_type);
                                    whole = !target->is_static && sub_class == TAPE_CLASS_RECORD && tape_cc_class(cc, cc->vtop->type) == TAPE_CLASS_RECORD && tape_cc_size(cc, cc->vtop->type) == tape_cc_size(cc, sub_type);
                                }
                            }
                        }
                        if (cc->bail == NULL)
                        {
                            f->index += 1;
                            if (f->index > f->high)
                            {
                                f->high = f->index;
                            }
                            // A local's scalar with an effect is what an override can't take back; a record's value
                            // with one is logged, since only a list or a value that replaces it would leave clang's
                            // object without it (one that overrides a member of it doesn't).
                            cc->init_kept += effect & (uint32_t)!whole;
                            tape_cc_init_store(cc, target, sub_type, sub_offset, &constant, BUSTER_TAPE_LISTED(f->braced));
                            if (whole && effect != 0)
                            {
                                tape_cc_init_log(cc, &track, sub_offset * 8u, (sub_offset + tape_cc_size(cc, sub_type)) * 8u, BUSTER_TAPE_INIT_RECORD);
                            }
                        }
                        else if (!target->is_static)
                        {
                            cc->vtop -= 1;
                        }
                    }
                }
            }
        }
        if (__builtin_expect(volatile_local != 0, 0) && cc->bail == NULL)
        {
            tape_cc_init_volatile_zeros(cc, &track, target, type, tape_cc_init_bit(cc, &frames[0]));
        }
        if (track.checking != 0 && cc->bail == NULL)
        {
            tape_cc_init_resolve(cc, &track, target, type);
        }
        cc->init_span_count = track.base;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Declarations.

// A function's always_inline, flatten and target attributes (#3820, TapeCC.sym_targets), from each of its declarations
// so far, as clang's check of target features takes a callee's. A target attribute the driver didn't read leaves, and
// so does one whose features aren't an earlier declaration's (clang's multiversioned function, or its error). The entry
// keeps the features' first 16 bits, below its own marks (#4252: F16C's bit was always_inline's, AVX512-BF16's
// flatten's); an earlier declaration's whole answer is asked again by its string.
static __attribute__((noinline, cold)) void tape_cc_target_record(TapeCC* cc, uint32_t sym, uint32_t flags, uint32_t features, uint32_t string)
{
    uint64_t entry = cc->sym_targets[sym];
    entry |= (flags & BUSTER_TAPE_ATTR_ALWAYS_INLINE) != 0 ? BUSTER_TAPE_TARGET_ALWAYS_INLINE : 0u;
    entry |= (flags & BUSTER_TAPE_ATTR_FLATTEN) != 0 ? BUSTER_TAPE_TARGET_FLATTEN : 0u;
    if ((flags & BUSTER_TAPE_ATTR_TARGET) != 0)
    {
        if (features == 0)
        {
            tape_cc_bail(cc, "a target attribute the path doesn't read");
        }
        else if ((entry & BUSTER_TAPE_TARGET_ATTRIBUTE) != 0 && ((entry & BUSTER_TAPE_TARGET_FEATURES) != (features & BUSTER_TAPE_TARGET_FEATURES) ||
                                                                tape_cc_target_answer(cc, (uint32_t)(entry >> 32)) != features))
        {
            tape_cc_bail(cc, "declarations of a function whose target attributes differ");
        }
        entry = (entry & ~(UINT64_C(0xffffffff00000000) | BUSTER_TAPE_TARGET_FEATURES)) | BUSTER_TAPE_TARGET_ATTRIBUTE | (features & BUSTER_TAPE_TARGET_FEATURES) |
                ((uint64_t)string << 32);
        cc->target_calls = true;
    }
    cc->sym_targets[sym] = entry;
    cc->sym_targets_used = true;
}

// A function whose calls are checked (#3820): its format's mark, the latest declaration's (a call checks by what it
// sees), and its nonnull parameters, every declaration's. Past the table's room the unit leaves.
static __attribute__((noinline, cold)) void tape_cc_call_record(TapeCC* cc, uint32_t sym, uint32_t mark, uint32_t nonnull)
{
    // A nonnull index past the parameters of a function that isn't variadic is clang's error ("out of bounds").
    const uint32_t type = cc->compiled->syms[sym].type;
    const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const bool fixed = (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && function->kind == TAPE_TYPE_FUNCTION && (function->flags & (BUSTER_TAPE_TYPE_VARIADIC | BUSTER_TAPE_TYPE_OLD_STYLE)) == 0;
    const uint32_t params = fixed ? function->count : 32u;
    if (nonnull != UINT32_MAX && params < 32u && (nonnull >> params) != 0)
    {
        tape_cc_bail(cc, "a nonnull attribute's index past the function's parameters");
    }
    // nonnull on a function without a prototype, on a parameter that isn't a pointer, or (without indices) on a
    // function none of whose parameters is one but a variadic function's: clang ignores it (-Wignored-attributes,
    // #4344).
    if (nonnull != 0)
    {
        const bool prototyped = (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && function->kind == TAPE_TYPE_FUNCTION && (function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) == 0;
        uint32_t pointers = 0;
        for (uint32_t p = 0; prototyped && p < function->count && p < 32u; p += 1)
        {
            pointers |= (uint32_t)(tape_cc_class(cc, cc->params[function->first + p]) == TAPE_CLASS_PTR) << p;
        }
        const uint32_t named = prototyped && function->count < 32u ? (UINT32_C(1) << function->count) - 1u : UINT32_MAX;
        const bool variadic = prototyped && (function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0;
        const bool ignored = !prototyped || (nonnull == UINT32_MAX ? pointers == 0 && !variadic : (nonnull & named & ~pointers) != 0);
        if (ignored)
        {
            tape_cc_bail_warning(cc, "a nonnull attribute on a function without a prototype, or on parameters that aren't pointers (-Wignored-attributes)");
        }
    }
    uint32_t at = (sym * 2654435761u) >> 22;
    _Static_assert(BUSTER_TAPE_CALL_TABLE == 1024u, "the hash's ten bits index the table");
    while (cc->format_syms[at] != sym && cc->format_syms[at] != 0 && cc->format_count < BUSTER_TAPE_CALL_TABLE - 1u)
    {
        at = (at + 1u) & (BUSTER_TAPE_CALL_TABLE - 1u);
    }
    if (cc->format_syms[at] == sym || (cc->format_syms[at] == 0 && cc->format_count < BUSTER_TAPE_CALL_TABLE - 1u))
    {
        const bool fresh = cc->format_syms[at] == 0;
        cc->format_syms[at] = sym;
        cc->format_marks[at] = mark != 0 || fresh ? mark : cc->format_marks[at];
        cc->format_nonnull[at] = (fresh ? 0u : cc->format_nonnull[at]) | nonnull;
        cc->format_count += fresh;
        cc->compiled->sym_calls[sym] |= BUSTER_TAPE_CALL_FORMAT;
    }
    else
    {
        tape_cc_bail(cc, "more formatted functions than the path keeps");
    }
}

// A format attribute's string index and first data argument (TapeAttributes.format_args) on a function of `type`:
// the string a parameter that points to a character type, and the arguments the variadic ones after the last named
// parameter, or none (0). Anything else is clang's error ("out of bounds", "not a string type", "requires variadic"),
// or wider: an old-style function's (#4343).
static __attribute__((noinline, cold)) void tape_cc_format_attribute_check(TapeCC* cc, uint32_t type, uint32_t format_args)
{
    const uint32_t index = format_args & 0xffffu;
    const uint32_t first = format_args >> 16;
    const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const bool prototyped = (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && function->kind == TAPE_TYPE_FUNCTION && (function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) == 0;
    const bool variadic = (function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0;
    bool ok = prototyped && index >= 1u && index <= function->count && (first == 0 || (variadic && first == function->count + 1u));
    if (ok)
    {
        const uint32_t parameter = cc->params[function->first + index - 1u];
        const uint32_t basic = (parameter & BUSTER_TAPE_TYPE_DEPTH) != 0 ? tape_cc_format_basic(cc, tape_cc_pointee(cc, parameter)) : TAPE_BASIC_COUNT;
        ok = basic == TAPE_BASIC_CHAR || basic == TAPE_BASIC_SCHAR || basic == TAPE_BASIC_UCHAR;
    }
    if (!ok)
    {
        tape_cc_bail(cc, "a format attribute whose arguments the function's parameters don't have");
    }
}

// A function's definition, `sym` its symbol, `type` its type, whose declarations so far gave a pointer parameter
// nonnull (#4344): clang says where the body compares that parameter with null or takes it as a truth that it is
// known not to be null (-Wtautological-pointer-compare, -Wpointer-bool-conversion). The path doesn't follow the
// parameter through the body, so the unit leaves (wider: a body that doesn't test it too). glibc's extern inline
// definitions of its nonnull functions leave already, for gnu_inline.
static __attribute__((noinline, cold)) void tape_cc_nonnull_definition(TapeCC* cc, uint32_t sym, uint32_t type)
{
    uint32_t at = (sym * 2654435761u) >> 22;
    uint32_t probes = 0;
    while (cc->format_syms[at] != sym && cc->format_syms[at] != 0 && probes < BUSTER_TAPE_CALL_TABLE)
    {
        at = (at + 1u) & (BUSTER_TAPE_CALL_TABLE - 1u);
        probes += 1;
    }
    const uint32_t nonnull = cc->format_syms[at] == sym ? cc->format_nonnull[at] : 0u;
    const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    uint32_t pointers = 0;
    for (uint32_t p = 0; nonnull != 0 && p < function->count && p < 32u; p += 1)
    {
        pointers |= (uint32_t)(tape_cc_class(cc, cc->params[function->first + p]) == TAPE_CLASS_PTR) << p;
    }
    if ((nonnull & pointers) != 0)
    {
        tape_cc_bail_warning(cc, "a definition of a function with a nonnull parameter (-Wtautological-pointer-compare, -Wpointer-bool-conversion)");
    }
}

// The object symbol of a name with linkage, made at its first declaration.
// A typedef named again at file scope with another handle (#3820): it must be the same type, which arrays and
// functions (fresh entries at each declaration) can be with another handle; an array's size and a function's prototype
// count, where compatibility would let them differ. clang's "typedef redefinition with different types".
static __attribute__((noinline, cold)) void tape_cc_typedef_again(TapeCC* cc, uint32_t before, uint32_t type)
{
    // (An enum and its integer type are compatible, but a typedef named again must be the same type: one enum's. A
    // scalar and its aligned view are too, but which alignment the name then has is clang's to say, #4329.)
    bool same = tape_cc_types_compatible(cc, before, type) && ((before & ~15u) >= BUSTER_TAPE_ENUM_HANDLE) == ((type & ~15u) >= BUSTER_TAPE_ENUM_HANDLE) &&
                tape_cc_align(cc, before) == tape_cc_align(cc, type);
    for (uint32_t steps = 0; same && steps < 8u && ((before | type) & BUSTER_TAPE_TYPE_DEPTH) == 0; steps += 1)
    {
        const TapeType* const a = cc->types + (before >> BUSTER_TAPE_TYPE_SHIFT);
        const TapeType* const b = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        same = a->kind != TAPE_TYPE_ARRAY || (a->count == b->count && ((a->flags ^ b->flags) & BUSTER_TAPE_TYPE_FLEXIBLE) == 0);
        before = a->kind == TAPE_TYPE_ARRAY ? a->inner : BUSTER_TAPE_T_VOID + 1u;
        type = b->kind == TAPE_TYPE_ARRAY ? b->inner : BUSTER_TAPE_T_VOID + 1u;
    }
    if (!same)
    {
        tape_cc_bail(cc, "a typedef named again with another type");
    }
}

// The handles differ between two declarations with linkage. A function without a prototype can share a symbol
// with a prototype of the same return type if the separate parameter-list check accepts the declarations.
static __attribute__((noinline)) void tape_cc_redeclaration(TapeCC* cc, uint32_t before, uint32_t type)
{
    bool compatible = tape_cc_types_compatible(cc, before, type);
    if (!compatible && ((before | type) & BUSTER_TAPE_TYPE_DEPTH) == 0)
    {
        const TapeType* const a = cc->types + (before >> BUSTER_TAPE_TYPE_SHIFT);
        const TapeType* const b = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        compatible = a->kind == TAPE_TYPE_FUNCTION && b->kind == TAPE_TYPE_FUNCTION && ((a->flags | b->flags) & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 &&
                     tape_cc_types_compatible(cc, a->inner, b->inner);
    }
    if (!compatible)
    {
        tape_cc_bail(cc, "a declaration whose type conflicts with an earlier one's");
    }
}

static inline bool tape_cc_linkage_binding(const TapeValue* binding, uint32_t sym)
{
    const uint32_t kind = binding->kind;
    return sym != 0 && binding->sym == sym && (kind == TAPE_VALUE_GLOBAL || kind == TAPE_VALUE_GLOBAL_GOT || kind == TAPE_VALUE_TLS);
}

static __attribute__((noinline, cold)) bool tape_cc_binding_in_block(const TapeCC* cc, uint32_t name)
{
    const uint32_t mark = cc->control_count == 0 ? 0u : cc->controls[cc->control_count - 1u].undo_mark;
    bool found = false;
    for (uint32_t i = mark; i < cc->undo_count && !found; i += 1)
    {
        found = cc->undo[i].ident == name;
    }
    return found;
}

// A block declaration can hide an outer local. A binding without linkage declared in this block conflicts.
static __attribute__((noinline, cold)) void tape_cc_block_linkage(TapeCC* cc, uint32_t name, uint32_t sym)
{
    const TapeValue* const binding = cc->bindings + name;
    if (binding->kind != TAPE_VALUE_NONE && !tape_cc_linkage_binding(binding, sym) && tape_cc_binding_in_block(cc, name))
    {
        tape_cc_bail(cc, "a declaration with linkage conflicts with a local of the same scope");
    }
}

// A file-scope name declared again as another kind (a function's and an object's), or a C99 inline definition's
// (tape_cc_inline_definition) declared again. A declaration that would make that definition external (one without
// `inline`, or with a storage class) leaves the path: the definition would be emitted after all. A plain inline one, or a
// block's, doesn't change it (C99 6.7.4p7 counts the file scope's). Under GNU's inline semantics (#4251) any file-scope
// declaration of an extern inline definition's name leaves: clang makes the definition external for a later inline one
// without extern, which the path doesn't tell from the others.
static __attribute__((noinline, cold)) void tape_cc_symbol_again(TapeCC* cc, uint32_t sym, const TapeSpec* spec, bool is_function)
{
    if (is_function != ((cc->compiled->syms[sym].flags & BUSTER_TAPE_SYM_FUNCTION) != 0))
    {
        tape_cc_bail(cc, "a name declared as a function and as an object");
    }
    else if (cc->scope_depth == 0 && (cc->gnu_inline || (spec->flags & BUSTER_TAPE_SPEC_INLINE) == 0 || spec->storage != TAPE_STORAGE_NONE))
    {
        tape_cc_bail(cc, "a declaration that makes an earlier inline definition external");
    }
}

// C99's inline definition (#3820): a definition with `inline` and neither static nor extern, of a name with external
// linkage. Where no file-scope declaration of the name lacks `inline` or has extern, the definition isn't the external one:
// clang emits nothing for it, and the name's references are to another unit's definition. Its body is compiled all the
// same, as the full pipeline checks it, under a local symbol of its own that nothing refers to, and the name's symbol
// stays undefined. Both are marked (BUSTER_TAPE_SYM_TENTATIVE) until the unit's end, so that a later declaration that
// makes the definition external leaves (tape_cc_symbol_again), as does a modifiable static object in the body
// (tape_cc_local_static_symbol). A name declared before (its symbol older than the declaration's `inline`) leaves but
// where every one of those declarations was a function's at file scope with `inline` and no storage class
// (BUSTER_TAPE_SYM_INLINE_ONLY, #4252: the compiler's own units declare their modules' entry points so in the units
// that aren't their home, `BUSTER_ELSEWHERE`). The body's symbol, or 0 with the path left.
static __attribute__((noinline, cold)) uint32_t tape_cc_inline_definition(TapeCC* cc, uint32_t sym, uint32_t name)
{
    TapeCompiled* const compiled = cc->compiled;
    uint32_t body = 0;
    if ((sym < cc->inline_mark && (compiled->syms[sym].extra_flags & BUSTER_TAPE_SYM_INLINE_ONLY) == 0) ||
        (compiled->syms[sym].flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE)) != 0)
    {
        tape_cc_bail(cc, "an inline definition of a name declared before it");
    }
    else
    {
        // A local symbol of the function's name, beside the undefined global one: a debugger's reading of the body
        // names the function.
        body = tape_object_symbol(compiled, name, compiled->syms[sym].type, BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_TENTATIVE);
        if (body == 0)
        {
            tape_cc_bail(cc, "the symbol table is full");
        }
        else
        {
            compiled->sym_calls[body] = compiled->sym_calls[sym];
            compiled->syms[body].extra_flags |= (uint8_t)(compiled->syms[sym].extra_flags & BUSTER_TAPE_SYM_TARGET);
            // Tagged as a body (#4850): no symbol of the object (c_tape_elf.c), and a plain or recursive one's
            // definition is taken away at the unit's end (tape_cc_inline_definitions_end).
            compiled->syms[body].extra_flags |= (uint8_t)BUSTER_TAPE_SYM_INLINE_BODY;
            cc->sym_targets[body] = cc->sym_targets[sym];
            compiled->syms[sym].flags |= BUSTER_TAPE_SYM_TENTATIVE;
            cc->inline_definitions += 1;
            if ((cc->sym_targets[sym] & BUSTER_TAPE_TARGET_ALWAYS_INLINE) != 0)
            {
                // (Its calls reach the body, #4700: tape_cc_always_inline_callee.)
                if (cc->always_inline_count >= sizeof(cc->always_inline_pairs) / (2u * sizeof(uint32_t)))
                {
                    tape_cc_bail(cc, "more always_inline inline definitions than the path keeps");
                }
                else
                {
                    cc->always_inline_pairs[2u * cc->always_inline_count] = sym;
                    cc->always_inline_pairs[2u * cc->always_inline_count + 1u] = body;
                    cc->always_inline_count += 1;
                }
            }
        }
    }
    return body;
}

// The unit's end, before #pragma weak's aliases join them: an alias attribute whose declared type isn't its aliasee's,
// a symbol the unit defines, is clang's -Wattribute-alias ("alias and aliasee have different types", #4717). (Types
// that aren't compatible in C's sense, a function without a prototype matching one with: musl's weak_alias names a
// prototyped function after an old-style definition's __typeof. Wider where clang's lowered types still agree, an
// int's and an unsigned's.)
static __attribute__((noinline, cold)) void tape_cc_aliases_end(TapeCC* cc)
{
    const TapeCompiled* const compiled = cc->compiled;
    for (uint32_t i = 0; i < compiled->alias_count && cc->bail == NULL; i += 1)
    {
        const TapeReloc* const alias = compiled->aliases + i;
        if (alias->type != BUSTER_TAPE_ALIAS_TYPE_WEAKREF)
        {
            const char* const wanted = (const char*)compiled->names + (uint32_t)alias->addend;
            const TapeObjSym* const declared = compiled->syms + alias->offset;
            for (uint32_t s = 1; s < compiled->sym_count && cc->bail == NULL; s += 1)
            {
                const TapeObjSym* const target = compiled->syms + s;
                if (s != alias->offset && (target->flags & BUSTER_TAPE_SYM_DEFINED) != 0 && strcmp(tape_object_symbol_name(compiled, target), wanted) == 0 &&
                    !tape_cc_types_compatible_c(cc, declared->type, target->type))
                {
                    tape_cc_bail_warning(cc, "an alias whose type isn't its aliasee's (-Wattribute-alias)");
                }
            }
        }
    }
}

// The unit's end: the inline definitions' marks taken away (an object's tentative mark is what makes it .bss). A weak
// one is emitted (clang gives it weak linkage), and an alias may name one, which clang refuses as undefined: both leave.
// A body no always_inline pair reaches (#4850: a plain inline one's, or a recursive always_inline one's, whose pair
// its self-call took away) has no emitted copy, as clang's and the full pipeline's haven't: undefined here, its
// references are dropped with its unreachable code (tape_cc_unreached_end). An always_inline pair's body keeps its
// definition for its callers' fixups; the ELF writer omits its symbol. Under tape DWARF it is omitted too: a
// DIE's addresses are the text section symbol and an offset (tape_dwarf_code_address), never the function's.
static __attribute__((noinline, cold)) void tape_cc_inline_definitions_end(TapeCC* cc)
{
    TapeCompiled* const compiled = cc->compiled;
    if (compiled->alias_count != 0)
    {
        tape_cc_bail(cc, "an alias in a unit with an inline definition");
    }
    for (uint32_t i = 1; i < compiled->sym_count; i += 1)
    {
        const uint8_t flags = compiled->syms[i].flags;
        if ((flags & (BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_TENTATIVE)) == (BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_TENTATIVE))
        {
            if ((flags & BUSTER_TAPE_SYM_WEAK) != 0)
            {
                tape_cc_bail(cc, "a weak inline definition, which is emitted");
            }
            uint8_t clear = (uint8_t)~BUSTER_TAPE_SYM_TENTATIVE;
            if ((flags & BUSTER_TAPE_SYM_STATIC) != 0 && (compiled->syms[i].extra_flags & BUSTER_TAPE_SYM_INLINE_BODY) != 0)
            {
                bool paired = false;
                for (uint32_t p = 0; p < cc->always_inline_count; p += 1)
                {
                    paired = paired || cc->always_inline_pairs[2u * p + 1u] == i;
                }
                clear = (uint8_t)(clear & ~(paired ? 0u : (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_REFERENCED)));
            }
            compiled->syms[i].flags = (uint8_t)(flags & clear);
        }
    }
}

// The unit's end: a tentative definition of an array without its size that no later declaration completed is clang's
// -Wtentative-definition-array (it assumes one element).
static __attribute__((noinline, cold)) void tape_cc_incomplete_tentatives_end(TapeCC* cc)
{
    const TapeCompiled* const compiled = cc->compiled;
    for (uint32_t i = 1; i < compiled->sym_count; i += 1)
    {
        const TapeObjSym* const symbol = compiled->syms + i;
        if ((symbol->extra_flags & BUSTER_TAPE_SYM_INCOMPLETE) != 0 && (symbol->flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE)) == 0)
        {
            tape_cc_bail(cc, "a tentative definition of an array without its size that nothing completes (-Wtentative-definition-array)");
        }
    }
}

// A function's declaration with a parameter of a transparent union's first member's type (tape_cc_global_symbol, #3820):
// the typedef's name gives that type, which can't tell the two apart, but clang takes one declaration with the type for
// the same function as one with the union, and the parameter is then that type alone. The declaration's tokens back to
// the one before it say which it spelled (where the window holds them; a declarator after a comma counts its list's
// names, narrower), the symbol keeps both marks, and a call of a function given both is asked of its arguments as of
// plain pointers (BUSTER_TAPE_CALL_PLAIN, tape_cc_plain_check).
static __attribute__((noinline, cold)) void tape_cc_transparent_spelling(TapeCC* cc, TapeObjSym* symbol, uint32_t type)
{
    bool found = false;
    if ((type & BUSTER_TAPE_TYPE_DEPTH) == 0 && tape_cc_class(cc, type) == TAPE_CLASS_FUNCTION)
    {
        const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        for (uint32_t p = 0; p < function->count && !found; p += 1)
        {
            for (uint32_t i = 0; i < cc->transparent_count; i += 1)
            {
                found = found || tape_cc_unqualified(cc->params[function->first + p]) == tape_cc_unqualified(cc->transparent_types[i]);
            }
        }
    }
    if (found)
    {
        bool spelled = false;
        bool before = false;
        for (uint32_t at = cc->pos; at != 0 && !before;)
        {
            at -= 1;
            const uint32_t kind = cc->kinds[at];
            before = kind == TAPE_SEMI || kind == TAPE_RBRACE;
            for (uint32_t i = 0; i < cc->transparent_count && kind == TAPE_IDENT; i += 1)
            {
                spelled = spelled || cc->data[at] == cc->transparent_names[i];
            }
        }
        symbol->extra_flags |= (uint8_t)(spelled ? BUSTER_TAPE_SYM_TRANSPARENT_UNION : BUSTER_TAPE_SYM_TRANSPARENT_PLAIN);
        if ((symbol->extra_flags & (BUSTER_TAPE_SYM_TRANSPARENT_UNION | BUSTER_TAPE_SYM_TRANSPARENT_PLAIN)) == (BUSTER_TAPE_SYM_TRANSPARENT_UNION | BUSTER_TAPE_SYM_TRANSPARENT_PLAIN))
        {
            cc->compiled->sym_calls[symbol - cc->compiled->syms] |= BUSTER_TAPE_CALL_PLAIN;
        }
    }
}

// #pragma weak (#4248), as clang's Sema applies it. NAME, or ALIAS of ALIAS = TARGET, is weak from its declaration at
// the pragma, or else from its first later one (tape_cc_weak_declared); a name nothing declares by the unit's end is
// clang's warning. Clang gives a symbol the linkage its declaration had where the symbol was first emitted or used, so
// a pragma after a definition or a use changes nothing: those leave, as do a static name's (which clang passes over or
// warns of). ALIAS = TARGET also declares ALIAS as a clone of TARGET's declaration, at the pragma where TARGET is
// declared, or else at TARGET's first declaration (tape_cc_weak_clone), and the unit's end binds it (tape_cc_weak_end).
static __attribute__((noinline, cold)) void tape_cc_weak_clone(TapeCC* cc, TapeWeakAlias* alias, bool is_function);
static TapeValue tape_cc_global_binding(const TapeCC* cc, uint32_t sym);

static __attribute__((noinline, cold)) void tape_cc_pragma_weak(TapeCC* cc)
{
    const TapeIdents* const names = cc->tape->names;
    const uint32_t name = cc->data[cc->pos];
    cc->pos += 1;
    const bool alias = tape_cc_peek(cc, 0) == TAPE_PRAGMA_WEAK_ALIAS;
    const uint32_t target = alias ? cc->data[cc->pos] : 0u;
    cc->pos += (uint32_t)alias;
    const uint32_t sym = cc->globals[name];
    const bool declared = tape_cc_linkage_binding(cc->bindings + name, sym);
    const uint8_t flags = declared ? cc->compiled->syms[sym].flags : 0u;
    const uint32_t target_sym = cc->globals[target];
    const bool target_declared = alias && tape_cc_linkage_binding(cc->bindings + target, target_sym);
    // (A name no declaration binds may be a builtin's, which a use binds late: tape_cc_builtin_late.)
    const bool builtin = tape_builtin_late_taken((uint32_t)cbuiltin_resolve(tape_ident_text(names, name), tape_ident_length(names, name)));
    if ((sym != 0 && !declared) || builtin || (flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_REFERENCED)) != 0 ||
        (flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE)) == BUSTER_TAPE_SYM_DEFINED ||
        (flags & (BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_TENTATIVE)) == (BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_TENTATIVE))
    {
        tape_cc_bail(cc, "a #pragma weak of a name declared only in a block, a builtin's, static, defined or used before it");
    }
    else if (alias && (target == name || (flags & BUSTER_TAPE_SYM_TENTATIVE) != 0 || (target_sym != 0 && !target_declared) ||
                       cc->weak_alias_count >= sizeof(cc->weak_aliases) / sizeof(cc->weak_aliases[0])))
    {
        // (An alias already tentatively defined isn't made. One named twice is taken where its clones are objects':
        // tape_cc_weak_clone and tape_cc_weak_end.)
        tape_cc_bail(cc, "a #pragma weak alias the path doesn't bind (of itself, of a tentative object or a block's name, or too many)");
    }
    else
    {
        bool pending = false;
        for (uint32_t i = 0; i < cc->weak_name_count; i += 1)
        {
            pending = pending || cc->weak_names[i] == name;
        }
        if (declared)
        {
            cc->compiled->syms[sym].flags |= BUSTER_TAPE_SYM_WEAK;
        }
        else if (pending)
        {
        }
        else if (cc->weak_name_count < sizeof(cc->weak_names) / sizeof(cc->weak_names[0]))
        {
            cc->weak_names[cc->weak_name_count] = name;
            cc->weak_name_count += 1;
        }
        else
        {
            tape_cc_bail(cc, "more #pragma weak names before their declarations than the path keeps");
        }
        cc->symbol_hooks |= BUSTER_TAPE_HOOK_PRAGMAS;
        if (alias)
        {
            TapeWeakAlias* const entry = cc->weak_aliases + cc->weak_alias_count;
            *entry = (TapeWeakAlias){ .name = name, .target = target };
            cc->weak_alias_count += 1;
            if (target_declared)
            {
                tape_cc_weak_clone(cc, entry, (cc->compiled->syms[target_sym].flags & BUSTER_TAPE_SYM_FUNCTION) != 0);
            }
        }
    }
}

// ALIAS's clone of TARGET's declaration (#4248). Where ALIAS has no declaration, the clone is its declaration, of
// TARGET's type (clang's DeclClonePragmaWeak pushes it on the file's scope): the name is bound to its weak symbol,
// which the unit's end makes TARGET's alias (tape_cc_weak_end), and a later declaration of it is one of the clone's
// (tape_cc_weak_again). Where ALIAS has a declaration of its own, or an earlier clone's, the two are an overload set to
// clang, whose every later use is ambiguous or picks by type, and a later declaration of ALIAS conflicts with one of
// them: ALIAS's binding is taken away, so that a use leaves as an undeclared name's, and a later declaration of ALIAS
// leaves. An alias named twice by objects' clones is the one clang emits first (tape_cc_weak_end), each clone's order
// kept above its bits; a function's clone beside another of its name is an overload set to clang again, and leaves.
static __attribute__((noinline, cold)) void tape_cc_weak_clone(TapeCC* cc, TapeWeakAlias* alias, bool is_function)
{
    bool twice = false;
    bool twice_function = false;
    for (uint32_t i = 0; i < cc->weak_alias_count; i += 1)
    {
        const bool other = cc->weak_aliases + i != alias && cc->weak_aliases[i].name == alias->name;
        twice = twice || other;
        twice_function = twice_function || (other && (cc->weak_aliases[i].cloned & 2u) != 0);
    }
    TapeValue* const binding = cc->bindings + alias->name;
    const bool declared = tape_cc_linkage_binding(binding, cc->globals[alias->name]);
    if (cc->scope_depth != 0)
    {
        tape_cc_bail(cc, "a #pragma weak alias whose target is first declared in a block");
    }
    else if (twice && (is_function || twice_function))
    {
        tape_cc_bail(cc, "a #pragma weak alias named twice whose clones are a function's (clang's overload set)");
    }
    else if (!declared && !twice && (binding->kind != TAPE_VALUE_NONE || cc->globals[alias->name] != 0))
    {
        tape_cc_bail(cc, "a #pragma weak alias whose name is a typedef's, an enumerator's or a block's");
    }
    else
    {
        const bool binds = !declared && !twice;
        cc->weak_clones += 1;
        alias->cloned = 1u | (is_function ? 2u : 0u) | (declared ? 4u : 0u) | (binds ? 8u : 0u) | (cc->weak_clones << 4);
        if (binds)
        {
            TapeCompiled* const compiled = cc->compiled;
            const uint32_t sym = tape_object_symbol(compiled, alias->name, compiled->syms[cc->globals[alias->target]].type, (uint8_t)(is_function ? BUSTER_TAPE_SYM_FUNCTION : 0u));
            if (sym == 0)
            {
                tape_cc_bail(cc, "the symbol table is full");
            }
            else
            {
#if BUSTER_TAPE_CACHE
                if (__builtin_expect(cc->lane_cache != NULL, 0))
                {
                    if (cc->globals[alias->name] == 0u)
                    {
                        tape_cc_mark_global_dirty(cc, alias->name);
                    }
                    else
                    {
                        tape_cc_undo_snap_global(cc, alias->name);
                    }
                }
#endif
                cc->globals[alias->name] = sym;
                tape_cc_bind(cc, alias->name, tape_cc_global_binding(cc, sym));
            }
        }
        else if (declared)
        {
            *binding = (TapeValue){ .kind = TAPE_VALUE_NONE };
        }
    }
}

// A name's first declaration made its symbol: weak where a #pragma weak named it before (tape_cc_pragma_weak), and the
// clone of each alias whose target it is made (tape_cc_weak_clone). Clang warns of a static one's pragma as of a name
// never declared, and passes over it under -w.
static __attribute__((noinline, cold)) void tape_cc_weak_declared(TapeCC* cc, uint32_t name, uint32_t sym, const TapeSpec* spec, bool is_function)
{
    uint32_t found = UINT32_MAX;
    for (uint32_t i = 0; i < cc->weak_name_count; i += 1)
    {
        found = cc->weak_names[i] == name ? i : found;
    }
    const bool internal = spec->storage == TAPE_STORAGE_STATIC;
    // (An alias's two clones are two declarations of its name to clang, which a third conflicts with.)
    uint32_t clones = 0;
    for (uint32_t i = 0; i < cc->weak_alias_count; i += 1)
    {
        clones += (uint32_t)(cc->weak_aliases[i].name == name && cc->weak_aliases[i].cloned != 0);
    }
    if (clones > 1u)
    {
        tape_cc_bail(cc, "a #pragma weak alias declared after two of its clones (clang's error)");
    }
    else if (found != UINT32_MAX && internal && !cc->request->quiet)
    {
        tape_cc_bail(cc, "a #pragma weak before a static declaration (clang's warning)");
    }
    else if (found != UINT32_MAX)
    {
        cc->compiled->syms[sym].flags |= (uint8_t)(internal ? 0u : BUSTER_TAPE_SYM_WEAK);
        cc->weak_name_count -= 1;
        cc->weak_names[found] = cc->weak_names[cc->weak_name_count];
    }
    for (uint32_t i = 0; i < cc->weak_alias_count; i += 1)
    {
        if (cc->weak_aliases[i].target == name && cc->weak_aliases[i].cloned == 0)
        {
            tape_cc_weak_clone(cc, cc->weak_aliases + i, is_function);
        }
    }
}

// A name with linkage declared again (tape_cc_global_symbol): an alias's after two clones is clang's error, and one
// whose clone was made beside a declaration of its own is in an overload set with it or conflicts
// (tape_cc_weak_clone), which the path doesn't make. After the one clone that declared it, the declaration is the
// clone's again, of its type or another clang finds compatible (tape_cc_redeclaration).
static __attribute__((noinline, cold)) void tape_cc_weak_again(TapeCC* cc, uint32_t name)
{
    uint32_t clones = 0;
    bool overloaded = false;
    for (uint32_t i = 0; i < cc->weak_alias_count; i += 1)
    {
        clones += (uint32_t)(cc->weak_aliases[i].name == name && cc->weak_aliases[i].cloned != 0);
        overloaded = overloaded || (cc->weak_aliases[i].name == name && (cc->weak_aliases[i].cloned & 4u) != 0);
    }
    if (clones > 1u)
    {
        tape_cc_bail(cc, "a #pragma weak alias declared after two of its clones (clang's error)");
    }
    else if (overloaded)
    {
        tape_cc_bail(cc, "a #pragma weak alias declared again after its clone (clang's overload set)");
    }
}

// The unit's end (#4248): a #pragma weak name nothing declared is clang's warning (and nothing under -w). Each
// ALIAS = TARGET is a weak symbol ALIAS where the unit defines TARGET, itself or by an alias attribute (the object's
// writer places the attributes' aliases first, then these). ALIAS's own declarations, where it has any, are of
// TARGET's type or unused, and none a definition. A TARGET nothing declares (clang's warning) or defines, and an
// ALIAS used by another type (which clang overloads or passes over) or defined, leave.
// An alias's own declaration of its target's type (#4248): one handle, or functions of one shape, whose records aren't
// shared (tape_cc_types_compatible). An array's or another object's of another handle leaves, as clang's own type does.
static bool tape_cc_weak_same_type(const TapeCC* cc, uint32_t alias, uint32_t target)
{
    const bool functions = tape_cc_class(cc, alias) == TAPE_CLASS_FUNCTION && tape_cc_class(cc, target) == TAPE_CLASS_FUNCTION;
    return alias == target || (functions && tape_cc_types_compatible(cc, alias, target));
}

static __attribute__((noinline, cold)) void tape_cc_weak_end(TapeCC* cc)
{
    TapeCompiled* const compiled = cc->compiled;
    bool undeclared = false;
    for (uint32_t i = 0; i < cc->weak_name_count; i += 1)
    {
        // (An alias's name made by its clone alone is declared below.)
        bool aliased = false;
        for (uint32_t k = 0; k < cc->weak_alias_count; k += 1)
        {
            aliased = aliased || cc->weak_aliases[k].name == cc->weak_names[i];
        }
        undeclared = undeclared || !aliased;
    }
    if (undeclared && !cc->request->quiet)
    {
        tape_cc_bail(cc, "a #pragma weak of a name nothing declares (clang's warning)");
    }
    // (The alias attributes' entries come first: the writer places them, and then the pragmas' aliases of them.)
    const uint32_t attribute_aliases = compiled->alias_count;
    for (uint32_t k = 0; k < cc->weak_alias_count && cc->bail == NULL; k += 1)
    {
        const TapeWeakAlias alias = cc->weak_aliases[k];
        // An alias named twice is the clone clang makes first, as it emits only the first alias of a name
        // (CodeGenModule::EmitAliasDefinition passes over a name already defined): a later clone is passed over,
        // whatever its target.
        bool later = false;
        for (uint32_t j = 0; j < cc->weak_alias_count; j += 1)
        {
            const TapeWeakAlias other = cc->weak_aliases[j];
            later = later || (j != k && other.name == alias.name && other.cloned != 0 && alias.cloned != 0 && (other.cloned >> 4) < (alias.cloned >> 4));
        }
        const uint32_t target_sym = cc->globals[alias.target];
        const uint8_t target_flags = alias.cloned != 0 ? compiled->syms[target_sym].flags : 0u;
        bool attributed = false;
        for (uint32_t j = 0; j < attribute_aliases; j += 1)
        {
            attributed = attributed || (compiled->aliases[j].offset == target_sym && compiled->aliases[j].type == 0);
        }
        const bool defined = (target_flags & BUSTER_TAPE_SYM_DEFINED) != 0 || (alias.cloned != 0 && attributed) ||
                             (target_flags & (BUSTER_TAPE_SYM_TENTATIVE | BUSTER_TAPE_SYM_FUNCTION)) == BUSTER_TAPE_SYM_TENTATIVE;
        uint32_t sym = cc->globals[alias.name];
        if (later)
        {
        }
        else if (!defined || compiled->syms[target_sym].tls != 0 || compiled->syms[target_sym].name != 0)
        {
            // (A target with an asm label is looked up by its C name, which the full pipeline finds undefined.)
            tape_cc_bail(cc, "a #pragma weak alias of a name the unit doesn't declare or define, or of an asm label's");
        }
        else if (sym == 0)
        {
            sym = tape_object_symbol(compiled, alias.name, compiled->syms[target_sym].type, (uint8_t)(BUSTER_TAPE_SYM_WEAK | (target_flags & BUSTER_TAPE_SYM_FUNCTION)));
#if BUSTER_TAPE_CACHE
            if (__builtin_expect(cc->lane_cache != NULL && sym != 0u, 0))
            {
                tape_cc_mark_global_dirty(cc, alias.name);
            }
#endif
            cc->globals[alias.name] = sym;
        }
        // (A declaration of its own of another type that nothing used gives way: clang's alias is the target's, of its
        // type and kind, as the writer makes it. The clone that declared the name was declared again only as
        // tape_cc_redeclaration lets a declaration be.)
        else if ((compiled->syms[sym].flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE | BUSTER_TAPE_SYM_STATIC)) != 0 ||
                 compiled->syms[sym].name != 0 ||
                 ((alias.cloned & 8u) == 0 && !tape_cc_weak_same_type(cc, compiled->syms[sym].type, compiled->syms[target_sym].type) &&
                  (compiled->syms[sym].flags & BUSTER_TAPE_SYM_REFERENCED) != 0))
        {
            tape_cc_bail(cc, "a #pragma weak alias declared otherwise than its target and used, or defined");
        }
        if (cc->bail == NULL && !later)
        {
            // The target's name as the object spells it (an asm label's where it has one), which the writer finds.
            const TapeObjSym* const target_symbol = compiled->syms + target_sym;
            const char* const text = tape_ident_text(compiled->identifiers, alias.target);
            const uint32_t spelled = target_symbol->name != 0 ? target_symbol->name : tape_object_name(compiled, text, (uint32_t)strlen(text));
            if (sym == 0 || spelled == 0 || compiled->alias_count >= compiled->alias_capacity)
            {
                tape_cc_bail(cc, "more symbols or aliases than the path keeps");
            }
            else
            {
                compiled->syms[sym].flags |= BUSTER_TAPE_SYM_WEAK;
                compiled->aliases[compiled->alias_count] = (TapeReloc){ .offset = sym, .addend = (int32_t)spelled };
                compiled->alias_count += 1;
            }
        }
    }
}

// #pragma GCC visibility's push and pop at file scope (#4248, front_pragma_visibility): the stack clang keeps, whose
// top a declaration takes (tape_cc_pragma_visibility_apply). A pop with nothing pushed is clang's error.
static __attribute__((noinline, cold)) void tape_cc_pragma_visibility(TapeCC* cc)
{
    const uint32_t pushed = cc->data[cc->pos];
    if (pushed != 0 && cc->visibility_depth >= sizeof(cc->visibility_stack))
    {
        tape_cc_bail(cc, "#pragma GCC visibility pushes deeper than the path keeps");
    }
    else if (pushed == 0 && cc->visibility_depth == 0)
    {
        tape_cc_bail(cc, "a #pragma GCC visibility pop with nothing pushed");
    }
    else
    {
        if (pushed != 0)
        {
            cc->visibility_stack[cc->visibility_depth] = (uint8_t)pushed;
            cc->visibility_depth += 1;
        }
        else
        {
            cc->visibility_depth -= 1;
        }
        cc->visibility = cc->visibility_depth != 0 ? cc->visibility_stack[cc->visibility_depth - 1u] : 0u;
        cc->visibility_used = true;
        cc->symbol_hooks |= BUSTER_TAPE_HOOK_PRAGMAS;
    }
    cc->pos += 1;
}

// A declaration under #pragma GCC visibility (#4248): at file scope, of a name with external linkage and without a
// visibility of its own or of an earlier declaration (an attribute's, or a pragma's), it takes the pushed visibility,
// as clang's AddPushedVisibilityAttribute gives it an implicit attribute that the later declarations inherit (and that
// a later attribute must match: the check above). A name already defined keeps its own, as clang's object has it; a
// tentative definition's takes it. A declaration in a block once a visibility was pushed leaves (a deferred body is
// compiled after the pragmas end, and clang gives a block's extern declarations the visibility pushed there).
static __attribute__((noinline, cold)) void tape_cc_pragma_visibility_apply(TapeCC* cc, TapeObjSym* symbol, bool block, uint32_t flags)
{
    if (block)
    {
        tape_cc_bail(cc, "a declaration in a block in a unit with #pragma GCC visibility");
    }
    else if (cc->visibility != 0 && (flags & BUSTER_TAPE_ATTR_VISIBILITY) == 0 &&
             (symbol->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED)) == 0 && (symbol->extra_flags & BUSTER_TAPE_SYM_VISIBLE) == 0)
    {
        symbol->flags |= (uint8_t)((cc->visibility == BUSTER_TAPE_VISIBILITY_HIDDEN) * BUSTER_TAPE_SYM_HIDDEN);
        symbol->extra_flags |= (uint8_t)(((cc->visibility == BUSTER_TAPE_VISIBILITY_PROTECTED) * BUSTER_TAPE_SYM_PROTECTED) | BUSTER_TAPE_SYM_VISIBLE);
    }
}

static __attribute__((noinline, cold)) void tape_cc_library_builtin_declared(TapeCC* cc, uint32_t name);

// Whether a declaration is one of those C99 6.7.4p7 counts for an inline definition: a function's at file scope with
// `inline` and no storage class (clang's RedeclForcesDefC99 looks at file-scope declarations alone).
static bool tape_cc_inline_only_declaration(const TapeSpec* spec, bool is_function, bool block)
{
    return is_function && !block && (spec->flags & BUSTER_TAPE_SPEC_INLINE) != 0 && spec->storage == TAPE_STORAGE_NONE;
}

// A name's first declaration with linkage, in a unit where #pragma weak, GCC visibility, a library builtin or a
// declaration's `inline` looks at each (cc->symbol_hooks, one test on the common path for them): a weak name's or an
// alias's target's (tape_cc_weak_declared), the pushed visibility, and a library builtin's function
// (tape_cc_library_builtin_declared). (The visibility attribute's own check, after the hook, is apart: the pushed one
// applies only where the declaration has none.) And since a declaration's `inline` without a storage class before it
// (#4252, BUSTER_TAPE_HOOK_INLINE), a function's file-scope declarations that are all inline without one: their name's
// inline definition may follow them (tape_cc_inline_definition). A name declared before the hook was armed has none of
// those.
static __attribute__((noinline, cold)) void tape_cc_declared_first(TapeCC* cc, uint32_t name, uint32_t sym, const TapeSpec* spec, bool is_function, bool block, uint32_t flags)
{
    if ((cc->weak_name_count | cc->weak_alias_count) != 0)
    {
        tape_cc_weak_declared(cc, name, sym, spec, is_function);
    }
    if (cc->visibility_used)
    {
        tape_cc_pragma_visibility_apply(cc, cc->compiled->syms + sym, block, flags);
    }
    if (cc->library_builtin_count != 0)
    {
        tape_cc_library_builtin_declared(cc, name);
    }
    if ((cc->symbol_hooks & BUSTER_TAPE_HOOK_INLINE) != 0 && tape_cc_inline_only_declaration(spec, is_function, block))
    {
        cc->compiled->syms[sym].extra_flags |= BUSTER_TAPE_SYM_INLINE_ONLY;
    }
}

// A weakref attribute (#4245): `static int f(int) __attribute__((weakref("g")));` makes f stand for the symbol g. It
// sets cc->symbol_hooks, so that a later declaration of its name meets tape_cc_weakref_again. The
// object's writer resolves it by that name at the unit's end (tape_object_finish): to the symbol the unit defines
// under it (f is then g, which is defined, local or not), else to an undefined one the unit refers to by its own
// declaration (a global reference, as clang's), else a weak undefined symbol g, one for every weakref of that name. So
// f's uses are an external weak name's until then: through the GOT, its address not taken for nonzero, its calls to its
// PLT entry, which the link resolves to g's definition where the unit had one. A static object's weakref is no
// tentative definition: the tentative mark only keeps the declaration's caller from defining it, and the writer takes
// it away.
//
// Clang's errors and what the path doesn't make leave: a weakref in a block, one without a name, one of a name with
// external linkage, a definition, a name already used, defined (a tentative object too), weak, thread-local or given
// an asm label or a section, another attribute that changes the symbol (weak, visibility, used), a declaration of the
// name after the weakref (tape_cc_weakref_again), and a unit compiled with -g (the debug information's entries for
// it).
static bool tape_cc_weakref_object_refused(TapeCC* cc, uint32_t type)
{
    const uint32_t cls = tape_cc_class(cc, type);
    const bool flexible = cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0;
    return cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_VOID || flexible || !tape_cc_type_complete(cc, type);
}

static __attribute__((noinline, cold)) void tape_cc_weakref(TapeCC* cc, uint32_t sym, const TapeSpec* spec, const TapeAttributes* attributes, bool is_function, bool block)
{
    TapeCompiled* const compiled = cc->compiled;
    TapeObjSym* const symbol = compiled->syms + sym;
    // (The specifiers' attributes are written first: their name is the first given.)
    const uint32_t spec_name = spec->attributes.alias & ~BUSTER_TAPE_ALIAS_WEAKREF;
    const uint32_t target = spec_name != 0 ? spec_name : attributes->alias & ~BUSTER_TAPE_ALIAS_WEAKREF;
    const uint32_t flags = attributes->flags | spec->attributes.flags;
    const uint32_t next = tape_cc_peek(cc, 0);
    if (block)
    {
        tape_cc_bail(cc, "a weakref declared in a block (clang's error)");
    }
    else if (target == 0)
    {
        tape_cc_bail(cc, "a weakref without the name it stands for (clang's error)");
    }
    else if ((symbol->flags & BUSTER_TAPE_SYM_STATIC) == 0)
    {
        tape_cc_bail(cc, "a weakref of a name with external linkage (clang's error)");
    }
    else if (next == TAPE_ASSIGN || next == TAPE_LBRACE)
    {
        tape_cc_bail(cc, "a weakref's definition (clang's error)");
    }
    else if ((symbol->flags & (BUSTER_TAPE_SYM_REFERENCED | BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE | BUSTER_TAPE_SYM_WEAK)) != 0 ||
             symbol->name != 0 || symbol->tls != 0 || (spec->flags & BUSTER_TAPE_SPEC_THREAD) != 0 || (attributes->asm_name | spec->attributes.asm_name) != 0 ||
             (flags & (BUSTER_TAPE_ATTR_WEAK | BUSTER_TAPE_ATTR_VISIBILITY | BUSTER_TAPE_ATTR_USED | BUSTER_TAPE_ATTR_PLACED)) != 0)
    {
        tape_cc_bail(cc, "a weakref of a name used, defined, weak, thread-local or named otherwise");
    }
    else if (!is_function && tape_cc_weakref_object_refused(cc, symbol->type))
    {
        // (Clang's a tentative definition still: an incomplete type is its error.)
        tape_cc_bail(cc, "a weakref of an object of a type the path doesn't lay out (an incomplete type)");
    }
    else if (BUSTER_TAPE_DWARF)
    {
        tape_cc_bail(cc, "a weakref under -g");
    }
    else if (compiled->alias_count >= compiled->alias_capacity)
    {
        tape_cc_bail(cc, "more aliases than the path keeps");
    }
    else
    {
        symbol->flags = (uint8_t)((symbol->flags & ~BUSTER_TAPE_SYM_STATIC) | BUSTER_TAPE_SYM_WEAK | (is_function ? 0u : BUSTER_TAPE_SYM_TENTATIVE));
        symbol->name = target;
        compiled->aliases[compiled->alias_count] = (TapeReloc){ .offset = sym, .addend = (int32_t)target, .type = BUSTER_TAPE_ALIAS_TYPE_WEAKREF };
        compiled->alias_count += 1;
        compiled->weakrefs += 1;
        cc->symbol_hooks |= BUSTER_TAPE_HOOK_PRAGMAS;
    }
}

// A declaration of a weakref's name after the weakref leaves: clang checks it against the weakref's (its linkage, its
// attributes), which the path doesn't.
static __attribute__((noinline, cold)) void tape_cc_weakref_again(TapeCC* cc, const TapeObjSym* symbol)
{
    const TapeCompiled* const compiled = cc->compiled;
    const uint32_t sym = (uint32_t)(symbol - compiled->syms);
    for (uint32_t i = 0; i < compiled->alias_count; i += 1)
    {
        if (compiled->aliases[i].type == BUSTER_TAPE_ALIAS_TYPE_WEAKREF && compiled->aliases[i].offset == sym)
        {
            tape_cc_bail(cc, "a declaration of a weakref's name after the weakref");
        }
    }
}

// A later declaration of such a name: an alias's (tape_cc_weak_again), the pushed visibility, and a function's
// file-scope declaration without `inline` or with a storage class, after which its inline definition is external.
static __attribute__((noinline, cold)) void tape_cc_declared_again(TapeCC* cc, uint32_t name, TapeObjSym* symbol, const TapeSpec* spec, bool is_function, bool block,
                                                                  uint32_t flags)
{
    if (cc->weak_alias_count != 0)
    {
        tape_cc_weak_again(cc, name);
    }
    if (cc->visibility_used)
    {
        tape_cc_pragma_visibility_apply(cc, symbol, block, flags);
    }
    if (cc->compiled->weakrefs != 0)
    {
        tape_cc_weakref_again(cc, symbol);
    }
    // (The bit is an array object's alignment's on an object's symbol: only a function's is taken away.)
    if ((cc->symbol_hooks & BUSTER_TAPE_HOOK_INLINE) != 0 && is_function && !block && (symbol->flags & BUSTER_TAPE_SYM_FUNCTION) != 0 &&
        !tape_cc_inline_only_declaration(spec, is_function, block))
    {
        symbol->extra_flags &= (uint8_t)~BUSTER_TAPE_SYM_INLINE_ONLY;
        const uint32_t sym = (uint32_t)(symbol - cc->compiled->syms);
        cc->sym_inline_low = sym < cc->sym_inline_low ? sym : cc->sym_inline_low;
    }
}

// A placed symbol's record, or NULL.
static TapePlaced* tape_cc_placed_of(const TapeCC* cc, uint32_t sym)
{
    TapePlaced* found = NULL;
    for (uint32_t i = 0; i < cc->placed_count && found == NULL; i += 1)
    {
        found = cc->placed[i].sym == sym ? cc->placed + i : NULL;
    }
    return found;
}

// A symbol's placed record, made where it has none; NULL where the table is full (a bail).
static __attribute__((noinline, cold)) TapePlaced* tape_cc_placed_make(TapeCC* cc, uint32_t sym)
{
    TapePlaced* placed = tape_cc_placed_of(cc, sym);
    if (cc->placed == NULL)
    {
        cc->placed = (TapePlaced*)tape_arena_span(cc->compiled->arena, (uint64_t)BUSTER_TAPE_PLACED_MAX * sizeof(TapePlaced));
    }
    if (placed == NULL && cc->placed != NULL && cc->placed_count < BUSTER_TAPE_PLACED_MAX)
    {
        placed = cc->placed + cc->placed_count;
        *placed = (TapePlaced){ .sym = sym };
        cc->placed_count += 1;
    }
    if (placed == NULL)
    {
        tape_cc_bail(cc, "more symbols with a section, a constructor, a destructor or a function's alignment than the path keeps");
    }
    return placed;
}

// A function declared with an aligned attribute past 16 (#4252): its code starts at a multiple of the largest one
// asked, as clang's does (16 is every function's, and an attribute asking less changes nothing). Up to a page: the
// code buffer's margin has room for that gap.
static __attribute__((noinline, cold)) void tape_cc_function_aligned(TapeCC* cc, uint32_t sym, uint32_t wanted, const TapeSpec* spec)
{
    if (wanted > 4096u)
    {
        tape_cc_bail(cc, "a function aligned past a page");
    }
    else if ((spec->flags & BUSTER_TAPE_SPEC_INLINE) != 0 && spec->storage == TAPE_STORAGE_NONE)
    {
        // (Its body may be compiled under another symbol, tape_cc_inline_definition, which this doesn't mark.)
        tape_cc_bail(cc, "an alignment past 16 on an inline function that is neither static nor extern");
    }
    else
    {
        TapePlaced* const placed = tape_cc_placed_make(cc, sym);
        if (placed != NULL)
        {
            placed->align = wanted > placed->align ? wanted : placed->align;
        }
    }
}

// Where a function's code starts, in a unit with placed symbols: at a multiple of its aligned attribute's alignment
// past 16, the gap to it filled with int3 (tape_cc_function aligns to 16 after).
// #pragma clang section's text at file scope (#4252): the section of the functions defined from here on. While one is
// named, the unit has a placed record (of no symbol's), so that each function's start and end look for its section
// (tape_cc_function_place, tape_cc_function_move).
static __attribute__((noinline, cold)) void tape_cc_pragma_section(TapeCC* cc)
{
    cc->text_section = cc->data[cc->pos];
    cc->pos += 1;
    if (cc->text_section != 0 && cc->placed_count == 0)
    {
        (void)tape_cc_placed_make(cc, 0);
    }
}

static __attribute__((noinline, cold)) void tape_cc_function_place(TapeCC* cc, uint32_t sym)
{
    const TapePlaced* const placed = tape_cc_placed_of(cc, sym);
    const uint32_t align = placed != NULL && placed->align > 16u ? placed->align : 16u;
    // (Its section, #4252: its own attribute's, or #pragma clang section's text at its definition.)
    cc->function_section = placed != NULL && placed->section != 0 ? placed->section : cc->text_section;
    cc->direct_calls = !cc->pic && cc->function_section == 0;
    // (A preserve_most function's saves, #4252: TapeCC.frame_rare's, the unit's stack protector's beside them.)
    cc->frame_rare = (uint8_t)((cc->stack_protector != 0 ? 1u : 0u) | (placed != NULL && placed->preserve_most != 0 ? 2u : 0u) | (placed != NULL && placed->naked != 0 ? 4u : 0u));
    if (align > cc->compiled->section_align[TAPE_SECTION_TEXT])
    {
        cc->compiled->section_align[TAPE_SECTION_TEXT] = align;
    }
    while (((uintptr_t)(cc->cp - cc->text) & (align - 1u)) != 0)
    {
        *cc->cp++ = 0xcc;
    }
}

static bool tape_cc_section_same(const TapeCC* cc, uint32_t a, uint32_t b)
{
    const TapeString* const x = cc->tape->strings + (a - 1u);
    const TapeString* const y = cc->tape->strings + (b - 1u);
    return a == b || (x->length == y->length && memcmp(cc->tape->string_bytes + x->offset, cc->tape->string_bytes + y->offset, x->length) == 0);
}

// An asm label on a symbol already declared (#4712): another label than an earlier declaration's is clang's "conflicting
// asm label", and a label on a symbol the unit has used, and named by its identifier, is "cannot apply asm label to
// ... after its first use".
static __attribute__((noinline, cold)) void tape_cc_label_again_slow(TapeCC* cc, const TapeObjSym* symbol, uint32_t label)
{
    const char* const names = (const char*)cc->compiled->names;
    if (symbol->name != 0 && strcmp(names + symbol->name, names + label) != 0)
    {
        tape_cc_bail(cc, "a conflicting asm label");
    }
    else if (symbol->name == 0 && (symbol->flags & BUSTER_TAPE_SYM_REFERENCED) != 0)
    {
        tape_cc_bail(cc, "an asm label after its symbol's first use");
    }
}

static inline void tape_cc_label_again(TapeCC* cc, const TapeObjSym* symbol, uint32_t label)
{
    if (__builtin_expect((symbol->name | (symbol->flags & BUSTER_TAPE_SYM_REFERENCED)) != 0, 0))
    {
        tape_cc_label_again_slow(cc, symbol, label);
    }
}

// A declaration with a section, constructor or destructor attribute (BUSTER_TAPE_ATTR_PLACED, #4252), its specifiers'
// or its declarator's. ".rodata" changes nothing the path places (tape_cc_attribute_section) beyond keeping a zero
// object out of .bss. Any other section is an object's: the name is kept for its definition (tape_cc_define_placed),
// and a function's leaves, as a section that differs from an earlier declaration's does (-Wsection). A constructor's
// or a destructor's priority is kept for the unit's end (tape_cc_placed_end); one on an object is
// -Wignored-attributes', and two priorities for one function leave (wider: clang takes the later).
// preserve_most (#4252, tape_cc_attribute_preserve_most) is a function's, given at its first declaration (a later one's
// alone is clang's error), kept in its placed record; on anything else it leaves (clang's error or -Wignored-attributes).
static __attribute__((noinline, cold)) void tape_cc_placed(TapeCC* cc, uint32_t sym, const TapeSpec* spec, const TapeAttributes* attributes, bool is_function, bool again)
{
    const TapeRareAttributes* const own = tape_cc_rare(cc, attributes);
    const TapeRareAttributes* const specified = tape_cc_rare(cc, &spec->attributes);
    const uint32_t section = own->section != 0 ? own->section : specified->section;
    const uint32_t constructor = own->constructor != 0 ? own->constructor : specified->constructor;
    const uint32_t destructor = own->destructor != 0 ? own->destructor : specified->destructor;
    const uint32_t no_builtin = own->no_builtin | specified->no_builtin;
    const uint32_t preserve_most = own->preserve_most | specified->preserve_most;
    const uint32_t naked = own->naked | specified->naked;
    const TapeString* const string = cc->tape->strings + (section != 0 ? section - 1u : 0u);
    const bool rodata = section != 0 && string->length == 7u && memcmp(cc->tape->string_bytes + string->offset, ".rodata", 7) == 0;
    TapeObjSym* const symbol = cc->compiled->syms + sym;
    if ((own->section != 0 && specified->section != 0 && !tape_cc_section_same(cc, own->section, specified->section)) ||
        (own->constructor != 0 && specified->constructor != 0 && own->constructor != specified->constructor) ||
        (own->destructor != 0 && specified->destructor != 0 && own->destructor != specified->destructor))
    {
        tape_cc_bail(cc, "a section or a priority that differs from another of the declaration's");
    }
    else if (is_function && rodata)
    {
        // (clang puts its code in .rodata; the path's is .text's.)
        tape_cc_bail(cc, "a function in .rodata (#4252)");
    }
    else if (preserve_most != 0 && !is_function)
    {
        tape_cc_bail(cc, "a preserve_most attribute on something that isn't a function");
    }
    else if (naked != 0 && (!is_function || preserve_most != 0))
    {
        tape_cc_bail(cc, "a naked attribute on something that isn't a function, or beside preserve_most");
    }
    else if (no_builtin != 0 && (!is_function || tape_cc_peek(cc, 0) != TAPE_LBRACE || (spec->flags & BUSTER_TAPE_SPEC_INLINE) != 0))
    {
        // clang's error on a declaration that defines nothing, and -Wignored-attributes on an object; an inline
        // function's body may be compiled under another symbol (tape_cc_inline_definition), which this doesn't mark.
        tape_cc_bail(cc, "a no_builtin attribute on something that isn't a function's definition, or on an inline function");
    }
    else if (!is_function && (constructor | destructor) != 0)
    {
        tape_cc_bail_warning(cc, "a constructor or destructor attribute on something that isn't a function (-Wignored-attributes)");
    }
    else if (rodata)
    {
        symbol->extra_flags |= BUSTER_TAPE_SYM_NAMED_SECTION;
    }
    else if (section != 0 && (symbol->flags & BUSTER_TAPE_SYM_TENTATIVE) != 0)
    {
        tape_cc_bail(cc, "a section declared after its object's tentative definition");
    }
    else
    {
        TapePlaced* const placed = tape_cc_placed_make(cc, sym);
        if (placed == NULL)
        {
            // (The table is full: it left.)
        }
        else if ((section != 0 && placed->section != 0 && !tape_cc_section_same(cc, section, placed->section)) ||
                 (constructor != 0 && placed->constructor != 0 && constructor != placed->constructor) ||
                 (destructor != 0 && placed->destructor != 0 && destructor != placed->destructor))
        {
            tape_cc_bail(cc, "a section or a priority that differs from an earlier declaration's");
        }
        else
        {
            if ((preserve_most != 0 && again && placed->preserve_most == 0) || (naked != 0 && again && placed->naked == 0))
            {
                tape_cc_bail(cc, "a preserve_most or naked attribute on a function declared before without it");
            }
            placed->section = section != 0 ? section : placed->section;
            placed->constructor = constructor != 0 ? constructor : placed->constructor;
            placed->destructor = destructor != 0 ? destructor : placed->destructor;
            placed->no_builtin |= no_builtin;
            placed->preserve_most |= preserve_most;
            placed->naked |= naked;
            if (section != 0)
            {
                symbol->extra_flags |= BUSTER_TAPE_SYM_NAMED_SECTION;
            }
        }
    }
}

static __attribute__((noinline, cold)) void tape_cc_old_style_redecl(TapeCC* cc, const TapeType* prototyped)
{
    bool compatible_old = !cc->request->c23 && (prototyped->flags & BUSTER_TAPE_TYPE_VARIADIC) == 0;
    const uint32_t* const pp = cc->params + prototyped->first;
    for (uint32_t pi = 0; compatible_old && pi < prototyped->count; pi += 1u)
    {
        const uint32_t pcls = tape_cc_class(cc, pp[pi]);
        compatible_old = pcls != TAPE_CLASS_I8 && pcls != TAPE_CLASS_U8 && pcls != TAPE_CLASS_I16 && pcls != TAPE_CLASS_U16 && pcls != TAPE_CLASS_BOOL && pcls != TAPE_CLASS_F32;
    }
    if (compatible_old)
    {
        tape_cc_bail_warning(cc, "a function declared without a prototype and with parameters (-Wdeprecated-non-prototype)");
    }
    else
    {
        tape_cc_bail(cc, "a function declared without a prototype and with parameters (-Wdeprecated-non-prototype)");
    }
}

static uint32_t tape_cc_global_symbol(TapeCC* cc, uint32_t name, uint32_t type, const TapeSpec* spec, const TapeAttributes* attributes, bool is_function)
{
    TapeCompiled* const compiled = cc->compiled;
    uint32_t sym = cc->globals[name];
    const bool again = sym != 0;
    const uint32_t flags = attributes->flags | spec->attributes.flags;
    const bool block = cc->scope_depth != 0;
    if (__builtin_expect(block, 0))
    {
        tape_cc_block_linkage(cc, name, sym);
        if ((flags & BUSTER_TAPE_ATTR_CLEANUP) != 0)
        {
            // A function's or an extern's in a block, its specifiers' among them: clang ignores it (-Wignored-attributes).
            tape_cc_bail(cc, "a cleanup attribute on a block's function or extern declaration (-Wignored-attributes)");
        }
    }
    if (sym == 0)
    {
        sym = tape_object_symbol(compiled, name, type,
                                 (uint8_t)((spec->storage == TAPE_STORAGE_STATIC ? BUSTER_TAPE_SYM_STATIC : 0) | (is_function ? BUSTER_TAPE_SYM_FUNCTION : 0)));
        if (sym == 0)
        {
            tape_cc_bail(cc, "the symbol table is full");
        }
#if BUSTER_TAPE_CACHE
        if (__builtin_expect(cc->lane_cache != NULL && sym != 0u, 0))
        {
            tape_cc_mark_global_dirty(cc, name);
        }
#endif
        cc->globals[name] = sym;
        if (__builtin_expect(cc->symbol_hooks != 0, 0))
        {
            tape_cc_declared_first(cc, name, sym, spec, is_function, block, flags);
        }
    }
    else
    {
        // A later declaration: its type where it says more (an array's size, a function's parameters).
        TapeObjSym* const symbol = compiled->syms + sym;
        bool aligned = cc->alignas_count > BUSTER_TAPE_ALIGNAS_SYMS;
        for (uint32_t i = 0; !is_function && !aligned && i < cc->alignas_count; i += 1)
        {
            aligned = cc->alignas_syms[i] == sym;
        }
        if (__builtin_expect(!is_function && ((flags & BUSTER_TAPE_ATTR_ALIGNAS) != 0 || aligned), 0))
        {
            // An object's declarations must write the same _Alignas, its definition too where one does (C11 6.7.5p7):
            // clang's errors, which the full pipeline gives (#4749).
            tape_cc_bail(cc, "a redeclared object whose declarations write _Alignas");
        }
        if (__builtin_expect(cc->symbol_hooks != 0, 0))
        {
            tape_cc_declared_again(cc, name, symbol, spec, is_function, block, flags);
        }
        if (symbol->type != type)
        {
            tape_cc_redeclaration(cc, symbol->type, type);
        }
        // A function's declaration without a storage class inherits visible linkage, as does extern.
        const bool internal = (symbol->flags & BUSTER_TAPE_SYM_STATIC) != 0;
        const bool requires_internal = spec->storage == TAPE_STORAGE_STATIC;
        const bool requires_external = spec->storage == TAPE_STORAGE_NONE && !is_function;
        if (__builtin_expect(!block && ((requires_internal && !internal) || (requires_external && internal)), 0))
        {
            tape_cc_bail(cc, "a file-scope declaration with conflicting linkage");
        }
        // An object's thread-local storage, said by one declaration and not another: clang's error (#3820).
        if (__builtin_expect(!is_function && (symbol->tls != 0) != ((spec->flags & BUSTER_TAPE_SPEC_THREAD) != 0), 0))
        {
            tape_cc_bail(cc, "a thread-local declaration beside one that isn't");
        }
        const uint32_t cls = tape_cc_class(cc, type);
        const bool less = (cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0) ||
                          (cls == TAPE_CLASS_FUNCTION && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 && tape_cc_class(cc, symbol->type) == TAPE_CLASS_FUNCTION);
        if (__builtin_expect(cls == TAPE_CLASS_FUNCTION, 0) && tape_cc_class(cc, symbol->type) == TAPE_CLASS_FUNCTION)
        {
            // A declaration without a prototype beside one with parameters: C23 makes the first a function of none,
            // which conflicts (-Wdeprecated-non-prototype, #3820). An empty-paren function definition `int f() { ... }`
            // specifies zero parameters even before C23 (C99 6.7.5.3p14), so pairing one with a prototype that has
            // parameters is a conflicting-types error even under -w.
            const TapeType* const now = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
            const TapeType* const before = cc->types + (symbol->type >> BUSTER_TAPE_TYPE_SHIFT);
            const TapeType* const prototyped = (now->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 ? before : now;
            if (((now->flags ^ before->flags) & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 && (prototyped->count != 0 || (prototyped->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0))
            {
                const bool old_defined = ((now->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 && tape_cc_peek(cc, 0) == TAPE_LBRACE) ||
                                         ((before->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 && (symbol->flags & BUSTER_TAPE_SYM_DEFINED) != 0);
                if (old_defined)
                {
                    tape_cc_bail(cc, "an empty-parameter function definition conflicts with a prototype with parameters");
                }
                else
                {
                    tape_cc_old_style_redecl(cc, prototyped);
                }
            }
        }
        if (!less)
        {
            symbol->type = type;
        }
        // (A function's symbol marked tentative is a C99 inline definition's name: tape_cc_symbol_again.)
        if (__builtin_expect((symbol->flags & (BUSTER_TAPE_SYM_FUNCTION | (is_function ? BUSTER_TAPE_SYM_TENTATIVE : 0u))) != (is_function ? BUSTER_TAPE_SYM_FUNCTION : 0u), 0))
        {
            tape_cc_symbol_again(cc, sym, spec, is_function);
        }
        // An attribute on a declaration after the symbol's definition is ignored: clang's -Wignored-attributes (#3820).
        // (Wider than clang where the definition had the same attribute.)
        if (__builtin_expect((symbol->flags & BUSTER_TAPE_SYM_DEFINED) != 0, 0) &&
            (flags != 0 || (attributes->asm_name | spec->attributes.asm_name | attributes->aligned | spec->attributes.aligned | attributes->alias | spec->attributes.alias) != 0))
        {
            tape_cc_bail(cc, "an attribute declared after its symbol's definition (-Wignored-attributes)");
        }
    }
    TapeObjSym* const symbol = compiled->syms + sym;
    if (__builtin_expect(!is_function && (flags & BUSTER_TAPE_ATTR_ALIGNAS) != 0, 0))
    {
        // (A redeclaration that writes it has left: each symbol is listed once.)
        if (cc->alignas_count < BUSTER_TAPE_ALIGNAS_SYMS)
        {
            cc->alignas_syms[cc->alignas_count] = sym;
        }
        cc->alignas_count += cc->alignas_count <= BUSTER_TAPE_ALIGNAS_SYMS ? 1u : 0u;
    }
    if (__builtin_expect((attributes->aligned | spec->attributes.aligned) != 0, 0))
    {
        const uint32_t wanted = attributes->aligned > spec->attributes.aligned ? attributes->aligned : spec->attributes.aligned;
        if (is_function)
        {
            if (wanted > 16u)
            {
                tape_cc_function_aligned(cc, sym, wanted, spec);
            }
        }
        else if (tape_cc_class(cc, type) == TAPE_CLASS_ARRAY && ((symbol->extra_flags & BUSTER_TAPE_SYM_ARRAY_ALIGN) == 0 || wanted > symbol->align))
        {
            const uint32_t natural = tape_cc_align(cc, symbol->type);
            symbol->align = wanted > natural ? wanted : natural;
            symbol->extra_flags |= BUSTER_TAPE_SYM_ARRAY_ALIGN;
        }
    }
    if ((flags & BUSTER_TAPE_ATTR_PLACED) != 0)
    {
        tape_cc_placed(cc, sym, spec, attributes, is_function, again);
    }
    if (__builtin_expect((attributes->format_args | spec->attributes.format_args) != 0, 0) && is_function)
    {
        tape_cc_format_attribute_check(cc, type, attributes->format_args != 0 ? attributes->format_args : spec->attributes.format_args);
        if (attributes->format_args != 0 && spec->attributes.format_args != 0)
        {
            tape_cc_format_attribute_check(cc, type, spec->attributes.format_args);
        }
    }
    if (__builtin_expect((attributes->format | spec->attributes.format | attributes->nonnull | spec->attributes.nonnull) != 0, 0) && is_function && sym != 0)
    {
        tape_cc_call_record(cc, sym, attributes->format != 0 ? attributes->format : spec->attributes.format, attributes->nonnull | spec->attributes.nonnull);
    }
    else if (__builtin_expect((attributes->format | spec->attributes.format) != 0, 0) && sym != 0)
    {
        // A format on a pointer to a function with static storage: a call through it names the pointer's symbol as a
        // function's names its own, so its mark is the pointer's (#4725: clang checks those calls).
        tape_cc_call_record(cc, sym, attributes->format != 0 ? attributes->format : spec->attributes.format, 0u);
    }
    if (__builtin_expect((flags & (BUSTER_TAPE_ATTR_TARGET | BUSTER_TAPE_ATTR_ALWAYS_INLINE | BUSTER_TAPE_ATTR_FLATTEN)) != 0, 0) && is_function && sym != 0)
    {
        const bool own = attributes->target != 0;
        tape_cc_target_record(cc, sym, flags, own ? attributes->target : spec->attributes.target, own ? attributes->target_string : spec->attributes.target_string);
    }
    if (is_function && (flags & (BUSTER_TAPE_ATTR_NORETURN | BUSTER_TAPE_ATTR_PURE | BUSTER_TAPE_ATTR_MUST_USE | BUSTER_TAPE_ATTR_DEPRECATED | BUSTER_TAPE_ATTR_ALIGNAS | BUSTER_TAPE_ATTR_TARGET)) != 0 && sym != 0)
    {
        // What the function's calls are to the full pipeline's checks (#3820), from any of its declarations. _Alignas
        // on a function is clang's error.
        if ((flags & BUSTER_TAPE_ATTR_ALIGNAS) != 0)
        {
            tape_cc_bail(cc, "_Alignas on a function");
        }
        symbol->extra_flags |= (uint8_t)((flags & BUSTER_TAPE_ATTR_TARGET) != 0 ? BUSTER_TAPE_SYM_TARGET : 0u);
        compiled->sym_calls[sym] |= (uint8_t)(((flags & BUSTER_TAPE_ATTR_NORETURN) != 0 ? BUSTER_TAPE_CALL_NORETURN : 0u) |
                                              ((flags & BUSTER_TAPE_ATTR_PURE) != 0 ? BUSTER_TAPE_CALL_PURE : 0u) |
                                              ((flags & BUSTER_TAPE_ATTR_MUST_USE) != 0 ? BUSTER_TAPE_CALL_MUST_USE : 0u) |
                                              ((flags & BUSTER_TAPE_ATTR_DEPRECATED) != 0 ? BUSTER_TAPE_CALL_DEPRECATED : 0u));
    }
    if ((flags & (BUSTER_TAPE_ATTR_WEAK | BUSTER_TAPE_ATTR_ALIGNAS)) != 0)
    {
        // (An object's extern declaration after its tentative definition doesn't make it weak: clang takes the
        // tentative definition as the definition and drops the later declaration's weak, silently, #4703. A second
        // tentative definition's weak, or #pragma weak's, applies.)
        const bool after_definition = !is_function && spec->storage == TAPE_STORAGE_EXTERN &&
                                      (symbol->flags & (BUSTER_TAPE_SYM_TENTATIVE | BUSTER_TAPE_SYM_DEFINED)) != 0;
        symbol->flags |= (uint8_t)((flags & BUSTER_TAPE_ATTR_WEAK) != 0 && !after_definition ? BUSTER_TAPE_SYM_WEAK : 0u);
        // _Alignas asking less than the object's type's alignment: clang's error (#3820; an attribute's is ignored).
        const uint32_t asked = attributes->aligned > spec->attributes.aligned ? attributes->aligned : spec->attributes.aligned;
        if ((flags & BUSTER_TAPE_ATTR_ALIGNAS) != 0 && !is_function && asked != 0 && asked < tape_cc_align(cc, type))
        {
            tape_cc_bail(cc, "_Alignas asking less than the type's alignment");
        }
    }
    if (__builtin_expect((symbol->flags & (BUSTER_TAPE_SYM_WEAK | BUSTER_TAPE_SYM_STATIC)) == (BUSTER_TAPE_SYM_WEAK | BUSTER_TAPE_SYM_STATIC), 0))
    {
        // A weak declaration of a name with internal linkage: clang's error (#3820).
        tape_cc_bail(cc, "a weak declaration with internal linkage");
    }
    if ((flags & BUSTER_TAPE_ATTR_VISIBILITY) != 0)
    {
        // A visibility that isn't an earlier declaration's own attribute's: clang's error (#3820; internal is hidden's
        // to clang too).
        const uint8_t hidden = (uint8_t)(((flags & BUSTER_TAPE_ATTR_HIDDEN) != 0) * BUSTER_TAPE_SYM_HIDDEN);
        const uint8_t protected_bit = (uint8_t)(((flags & BUSTER_TAPE_ATTR_PROTECTED) != 0) * BUSTER_TAPE_SYM_PROTECTED);
        const uint32_t differs = (uint32_t)((symbol->extra_flags & BUSTER_TAPE_SYM_VISIBLE) != 0) &
                                 (uint32_t)(((symbol->flags & BUSTER_TAPE_SYM_HIDDEN) != hidden) |
                                            ((symbol->extra_flags & BUSTER_TAPE_SYM_PROTECTED) != protected_bit));
        if (__builtin_expect(differs != 0, 0))
        {
            tape_cc_bail(cc, "a visibility that doesn't match an earlier declaration's");
        }
        symbol->flags |= hidden;
        symbol->extra_flags |= (uint8_t)(protected_bit | BUSTER_TAPE_SYM_VISIBLE);
    }
    const uint32_t alias = attributes->alias != 0 ? attributes->alias : spec->attributes.alias;
    if (__builtin_expect(((attributes->alias | spec->attributes.alias) & BUSTER_TAPE_ALIAS_WEAKREF) != 0, 0))
    {
        tape_cc_weakref(cc, sym, spec, attributes, is_function, block);
    }
    else if (alias != 0)
    {
        // Another name of a symbol the unit defines: the object's writer finds that one by its name, at the unit's end.
        // A declaration of an object that is a definition, a tentative one too, with external linkage is clang's error
        // (handleAliasAttr's err_alias_is_definition); a static one's tentative definition is a declaration (#4245).
        if (!is_function && spec->storage != TAPE_STORAGE_EXTERN && (symbol->flags & BUSTER_TAPE_SYM_STATIC) == 0)
        {
            tape_cc_bail(cc, "an alias on an object's definition with external linkage (clang's error)");
        }
        else if (compiled->alias_count >= compiled->alias_capacity)
        {
            tape_cc_bail(cc, "more aliases than the path keeps");
        }
        else
        {
            compiled->aliases[compiled->alias_count] = (TapeReloc){ .offset = sym, .addend = (int32_t)alias };
            compiled->alias_count += 1;
        }
    }
    if (attributes->asm_name != 0)
    {
        tape_cc_label_again(cc, symbol, attributes->asm_name);
        symbol->name = attributes->asm_name;
        tape_object_label_record(compiled, sym);
    }
    if (__builtin_expect(cc->transparent_count != 0, 0) && is_function && sym != 0)
    {
        tape_cc_transparent_spelling(cc, symbol, type);
    }
    if (__builtin_expect(((uint32_t)((flags & BUSTER_TAPE_ATTR_USED) != 0) & (uint32_t)(sym != 0)) != 0, 0))
    {
        // A used function or object clang emits whatever names it (#4590): past the list's room, the unit's end keeps
        // every function.
        const uint32_t count = cc->used_symbol_count;
        if (count < BUSTER_TAPE_USED_SYMBOLS)
        {
            cc->used_symbols[count] = sym;
        }
        cc->used_symbol_count = count + (uint32_t)(count <= BUSTER_TAPE_USED_SYMBOLS);
    }
    return sym;
}

// A global's binding: an object another module may define is reached through the GOT in position-independent code.
static TapeValue tape_cc_global_binding(const TapeCC* cc, uint32_t sym)
{
    const TapeObjSym* const symbol = cc->compiled->syms + sym;
    const bool through_got = cc->pic && (symbol->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_HIDDEN)) == 0;
    return (TapeValue){ .type = symbol->type, .kind = (uint8_t)(through_got ? TAPE_VALUE_GLOBAL_GOT : TAPE_VALUE_GLOBAL), .sym = sym };
}

// Whether an object of the type is constant: its elements' type, under any arrays, is const-qualified itself at its own
// level (a pointer to a constant isn't; a constant pointer, `T *const`, is, #4738: with an address it is .data.rel.ro's,
// as clang places it). A pointer past the levels a handle qualifies counts as not constant.
static bool tape_cc_object_const(const TapeCC* cc, uint32_t type)
{
    uint32_t element = type;
    uint32_t qualifiers = BUSTER_TAPE_OWN_QUALIFIERS(element);
    while (tape_cc_class(cc, element) == TAPE_CLASS_ARRAY)
    {
        element = cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].inner;
        qualifiers |= BUSTER_TAPE_OWN_QUALIFIERS(element);
    }
    return (qualifiers & BUSTER_TAPE_QUALIFIER_CONST) != 0;
}

// The x86-64 ABI gives a standalone large array 16-byte alignment by default (#978). An object of an aligned view's
// type has its original's, as clang gives it (#4329).
static inline uint32_t tape_cc_object_align(const TapeCC* cc, uint32_t type, uint32_t cls, uint32_t size, uint32_t wanted)
{
    const uint32_t natural = __builtin_expect(tape_cc_is_aligned_view(cc, type), 0) ? tape_cc_view_natural_align(cc, type) : tape_cc_align(cc, type);
    const uint32_t alignment = wanted == 0 && size >= 16u && cls == TAPE_CLASS_ARRAY ? 16u : wanted;
    return alignment > natural ? alignment : natural;
}

// The initialized prefix is all that can contain nonzero bytes. A relocation can give zero bytes an address at link time.
// The size of a static object of `type` whose initializer wrote up to `written` bytes from its start: a struct's whose
// flexible array member it gave elements is, as clang's, the end of the member's last element where that is past the
// type's size (#4699), so that the symbol's size covers them (a copy relocation copies that many bytes). Any other
// object's is its type's.
static __attribute__((noinline, cold)) uint32_t tape_cc_flexible_object_size(const TapeCC* cc, uint32_t type, uint64_t written)
{
    const uint32_t size = tape_cc_size(cc, type);
    uint64_t end = size;
    uint64_t offset = 0;
    bool walking = tape_cc_class(cc, type) == TAPE_CLASS_RECORD && written > size;
    while (walking)
    {
        // The struct's last member: the flexible array, or a struct that ends with one (an anonymous one's).
        const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
        walking = (record->flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0 && record->kind == TAPE_TYPE_STRUCT && record->count != 0;
        if (walking)
        {
            const TapeMember* const last = cc->members + record->first + record->count - 1u;
            const uint32_t cls = tape_cc_class(cc, last->type);
            offset += last->offset;
            type = last->type;
            if (cls == TAPE_CLASS_ARRAY)
            {
                // Whole elements from the member's start to the last byte written.
                const uint64_t element = tape_cc_size(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner);
                const uint64_t elements = element != 0 && written > offset ? (written - offset + element - 1u) / element : 0u;
                end = offset + elements * element > end ? offset + elements * element : end;
                walking = false;
            }
            else
            {
                walking = cls == TAPE_CLASS_RECORD;
            }
        }
    }
    return end <= UINT32_MAX ? (uint32_t)end : size;
}

static void tape_cc_place_zero_static(TapeCompiled* compiled, TapeObjSym* symbol, uint64_t written, uint32_t align,
                                      uint64_t previous_size, uint32_t previous_align)
{
    TapeSectionBytes* const data = compiled->sections + TAPE_SECTION_DATA;
    const uint8_t* const bytes = data->bytes + symbol->value;
    // A sparse nonzero initializer often writes just its last element.
    uint64_t last_word = 0;
    if (written >= sizeof(last_word))
    {
        memcpy(&last_word, bytes + written - sizeof(last_word), sizeof(last_word));
    }
    if (symbol->size != 0 && last_word == 0 && symbol->value + symbol->size == data->used &&
        (written == 0 || (bytes[0] == 0 && memcmp(bytes, bytes + 1u, written - 1u) == 0)))
    {
        const uint64_t at = tape_object_try_reserve(compiled, TAPE_SECTION_BSS, symbol->size, align);
        if (at != UINT64_MAX)
        {
            symbol->section = TAPE_SECTION_BSS;
            symbol->value = at;
            data->used = previous_size;
            compiled->section_align[TAPE_SECTION_DATA] = previous_align;
        }
    }
}

// A static object's definition in the section its declarations named (#4252), as clang places it; false where they
// named none (".rodata" alone, which tape_cc_define_static places). A name without a leading dot is the object's own
// section (SHT_PROGBITS; read-only for a const object, whose initializer may then hold no address: clang makes that
// one writable), ".data.NAME" is writable data and ".bss.NAME" zeros (SHT_NOBITS, clang's error with an initializer).
// A section holds const objects or others, never both (clang's section type conflict, tape_object_extra_section).
// A definition without an initializer is defined here, as zeros, and not at the unit's end: a later one with an
// initializer leaves (wider than clang, which takes it). Any other dotted name leaves.
// Whether the initializer at the current token is a zero alone (`0`, `{ 0 }` or `{ }`), and then its tokens' count: a
// section of zeros' object may have one (#4252: lane.c's BUSTER_START_DATA objects, `check_tier1_ready = 0`), as clang
// takes any initializer of zeros there.
static uint32_t tape_cc_zero_initializer(TapeCC* cc)
{
    const uint32_t first = tape_cc_peek(cc, 0);
    const bool scalar = BUSTER_TAPE_KIND_INT(first) && cc->data[cc->pos] == 0;
    const bool braced_zero = first == TAPE_LBRACE && BUSTER_TAPE_KIND_INT(tape_cc_peek(cc, 1)) && cc->data[cc->pos + 1u] == 0 && tape_cc_peek(cc, 2) == TAPE_RBRACE;
    const bool empty = first == TAPE_LBRACE && tape_cc_peek(cc, 1) == TAPE_RBRACE;
    const uint32_t count = scalar ? 1u : braced_zero ? 3u : empty ? 2u : 0u;
    const uint32_t after = count != 0 ? tape_cc_peek(cc, count) : TAPE_EOF;
    return after == TAPE_SEMI || after == TAPE_COMMA ? count : 0u;
}

static __attribute__((noinline, cold)) bool tape_cc_define_placed(TapeCC* cc, uint32_t sym, uint32_t type, bool is_const, bool initialized, uint32_t wanted_align)
{
    TapeCompiled* const compiled = cc->compiled;
    const TapePlaced* const placed = tape_cc_placed_of(cc, sym);
    const bool named = placed != NULL && placed->section != 0;
    if (named)
    {
        const TapeString* const string = cc->tape->strings + (placed->section - 1u);
        const char* const text = (const char*)cc->tape->string_bytes + string->offset;
        const uint32_t length = string->length;
        const bool zeros = length > 5u && memcmp(text, ".bss.", 5) == 0;
        const bool data = length > 6u && memcmp(text, ".data.", 6) == 0;
        const uint32_t cls = tape_cc_class(cc, type);
        // Whether the object is const, as its declared type says: a pointer's own const is its name's binding's
        // (BUSTER_TAPE_VALUE_OWN_CONST), which a file-scope object's identifier finds; an array of pointers and a
        // name the identifier doesn't spell (a block's static, an asm label's) have none the path holds.
        const TapeObjSym* const declared = compiled->syms + sym;
        uint32_t element = type;
        while (tape_cc_class(cc, element) == TAPE_CLASS_ARRAY)
        {
            element = cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].inner;
        }
        const bool pointer = (element & BUSTER_TAPE_TYPE_DEPTH) != 0;
        const TapeValue* const binding = declared->ident != 0 && element == type ? cc->bindings + declared->ident : NULL;
        const bool bound = binding != NULL && tape_cc_linkage_binding(binding, sym);
        const uint32_t objects = !pointer ? (is_const ? BUSTER_TAPE_EXTRA_CONST : BUSTER_TAPE_EXTRA_MUTABLE) :
                                 !bound ? BUSTER_TAPE_EXTRA_UNKNOWN :
                                 (binding->flags & BUSTER_TAPE_VALUE_OWN_CONST) != 0 ? BUSTER_TAPE_EXTRA_CONST : BUSTER_TAPE_EXTRA_MUTABLE;
        const bool writable = zeros || data || objects != BUSTER_TAPE_EXTRA_CONST;
        if (length == 0 || length > 255u || (text[0] == '.' && !zeros && !data) || memchr(text, 0, length) != NULL)
        {
            tape_cc_bail(cc, "a section the path doesn't place an object in");
        }
        else if (zeros && initialized && tape_cc_zero_initializer(cc) == 0)
        {
            tape_cc_bail(cc, "an initialized object in a section of zeros");
        }
        else
        {
            if (zeros && initialized)
            {
                // A zero's initializer: the object is as one without (#4252).
                cc->pos += tape_cc_zero_initializer(cc);
                initialized = false;
            }
            const bool flexible = cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0;
            const uint32_t size = flexible ? 0u : tape_cc_size(cc, type);
            const uint32_t align = tape_cc_object_align(cc, type, cls, size, wanted_align);
            const uint32_t section = tape_object_extra_section(compiled, text, length, zeros ? SHT_NOBITS : SHT_PROGBITS, SHF_ALLOC | (writable ? SHF_WRITE : 0u), objects);
            uint64_t at = section != 0 ? tape_object_reserve(compiled, section, initialized ? 0u : size, align) : UINT64_MAX;
            if (at != UINT64_MAX)
            {
                uint32_t final_type = type;
                uint32_t object_size = 0;
                if (initialized)
                {
                    TapeInitTarget target = { .is_static = true, .movable = false, .section = section, .array_align = cls == TAPE_CLASS_ARRAY ? align : 0u, .offset = at };
                    const uint32_t previous_relocs = compiled->reloc_counts[section];
                    uint32_t count = 0;
                    (void)tape_cc_static_bytes(cc, &target, size);
                    tape_cc_initializer(cc, &target, type, &count);
                    if (flexible)
                    {
                        // An array its initializer completes: one of 16 bytes or more has that alignment (#978), which
                        // its size says only now, so its bytes and their relocations move up to it.
                        final_type = tape_cc_array_of(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner, count, false);
#if BUSTER_TAPE_DWARF
                        tape_dwarf_array_sized(cc, final_type, type);
#endif
                        const uint32_t final_size = tape_cc_size(cc, final_type);
                        const uint32_t final_align = tape_cc_object_align(cc, final_type, cls, final_size, wanted_align);
                        const uint64_t moved = (at + final_align - 1u) & ~(uint64_t)(final_align - 1u);
                        uint8_t* const bytes = tape_cc_static_bytes(cc, &target, final_size + (moved - at));
                        if (moved != at && cc->bail == NULL)
                        {
                            memmove(bytes + (moved - at), bytes, final_size);
                            memset(bytes, 0, moved - at);
                            for (uint32_t i = previous_relocs; i < compiled->reloc_counts[section]; i += 1)
                            {
                                compiled->relocs[section][i].offset += (uint32_t)(moved - at);
                            }
                        }
                        if (final_align > compiled->section_align[section])
                        {
                            compiled->section_align[section] = final_align;
                        }
                        at = moved;
                    }
                    else if (cls == TAPE_CLASS_RECORD)
                    {
                        // (A struct whose flexible array member the initializer gave elements is as long as they are, #4699.)
                        object_size = tape_cc_flexible_object_size(cc, type, target.size);
                        (void)tape_cc_static_bytes(cc, &target, object_size);
                    }
                    if (!writable && compiled->reloc_counts[section] != previous_relocs)
                    {
                        tape_cc_bail(cc, "a const object with an address in a named section");
                    }
                }
                TapeObjSym* const symbol = compiled->syms + sym;
                symbol->section = (uint8_t)section;
                symbol->value = at;
                symbol->size = object_size > tape_cc_size(cc, final_type) ? object_size : tape_cc_size(cc, final_type);
                symbol->type = final_type;
                symbol->flags = (uint8_t)((symbol->flags | BUSTER_TAPE_SYM_DEFINED) & ~BUSTER_TAPE_SYM_TENTATIVE);
            }
        }
    }
    return named;
}

// A static object defined: its place in a section, its initializer if `initialized` (the current token is past the `=`).
static void tape_cc_define_static(TapeCC* cc, uint32_t sym, uint32_t type, bool is_const, bool initialized, uint32_t wanted_align)
{
    TapeCompiled* const compiled = cc->compiled;
    const uint32_t cls = tape_cc_class(cc, type);
    const bool flexible = cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0;
    if (__builtin_expect(flexible && !initialized, 0) && tape_cc_type_complete(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner) &&
        (compiled->syms[sym].flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE)) == 0)
    {
        // A tentative definition of an array without its size (`static const unsigned char tab[];`, musl's): a later
        // declaration gives the size, or a definition its initializer; one nothing completes by the unit's end is
        // -Wtentative-definition-array's (tape_cc_incomplete_tentatives_end).
        compiled->syms[sym].extra_flags |= BUSTER_TAPE_SYM_INCOMPLETE;
        cc->incomplete_tentatives += 1;
    }
    else if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_FUNCTION || cls == TAPE_CLASS_VOID || (!flexible && !tape_cc_type_complete(cc, type)) || (flexible && !initialized))
    {
        tape_cc_bail(cc, "an object of a type the path doesn't lay out (_Complex, an incomplete type)");
    }
    else if ((compiled->syms[sym].flags & BUSTER_TAPE_SYM_DEFINED) != 0)
    {
        tape_cc_bail(cc, "an object defined twice");
    }
    else if (__builtin_expect((compiled->syms[sym].extra_flags & BUSTER_TAPE_SYM_NAMED_SECTION) != 0, 0) && tape_cc_define_placed(cc, sym, type, is_const, initialized, wanted_align))
    {
        // (In the section its declarations named, #4252.)
    }
    else
    {
        const uint32_t size = tape_cc_size(cc, type);
        uint32_t align = tape_cc_object_align(cc, type, cls, size, wanted_align);
        if (!initialized)
        {
            // A tentative definition: .bss at the unit's end unless a later one initializes it.
            TapeObjSym* const symbol = compiled->syms + sym;
            symbol->flags |= BUSTER_TAPE_SYM_TENTATIVE;
            symbol->size = (uint32_t)size;
            symbol->align = align;
        }
        else
        {
            const bool may_realign = flexible && wanted_align == 0 && align < 16u;
            const uint32_t section = is_const ? TAPE_SECTION_RODATA : TAPE_SECTION_DATA;
            const uint64_t previous_size = compiled->sections[section].used;
            const uint32_t previous_align = compiled->section_align[section];
            const uint32_t previous_relocs = compiled->reloc_counts[section];
            const uint64_t previous_relro_size = may_realign && is_const ? compiled->sections[TAPE_SECTION_RELRO].used : 0u;
            const uint32_t previous_relro_align = may_realign && is_const ? compiled->section_align[TAPE_SECTION_RELRO] : 0u;
            const uint32_t previous_relro_relocs = may_realign && is_const ? compiled->reloc_counts[TAPE_SECTION_RELRO] : 0u;
            const uint32_t reserved_align = may_realign ? 16u : align;
            const uint64_t at = tape_object_reserve(compiled, section, 0, reserved_align);
            TapeInitTarget target = { .is_static = true, .movable = is_const, .section = section, .array_align = cls == TAPE_CLASS_ARRAY ? reserved_align : 0u, .offset = at };
            uint32_t count = 0;
            if (at != UINT64_MAX)
            {
                (void)tape_cc_static_bytes(cc, &target, flexible ? 0 : size);
                if (!is_const)
                {
                    // The entire object is reserved. Track just the initializer's writes for the zero test.
                    target.size = 0;
                }
                tape_cc_initializer(cc, &target, type, &count);
                const uint64_t written = target.size;
                uint32_t final_type = type;
                if (flexible)
                {
                    final_type = tape_cc_array_of(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner, count, false);
#if BUSTER_TAPE_DWARF
                    tape_dwarf_array_sized(cc, final_type, type);
#endif
                    (void)tape_cc_static_bytes(cc, &target, tape_cc_size(cc, final_type));
                }
                // (A struct whose flexible array member the initializer gave elements is as long as they are, #4699.)
                const uint32_t final_size = cls == TAPE_CLASS_RECORD ? tape_cc_flexible_object_size(cc, type, target.size) : tape_cc_size(cc, final_type);
                if (final_size > size)
                {
                    (void)tape_cc_static_bytes(cc, &target, final_size);
                }
                if (may_realign && final_size < 16u && cc->bail == NULL && compiled->bail == NULL)
                {
                    // A small array completed by its initializer needs no provisional alignment padding.
                    const bool moved = target.section != section;
                    TapeSectionBytes* const bytes = compiled->sections + target.section;
                    const uint64_t before = moved ? previous_relro_size : previous_size;
                    const uint64_t mask = (uint64_t)align - 1u;
                    const uint64_t natural_off = (before + mask) & ~mask;
                    const uint64_t padding = target.offset - natural_off;
                    memmove(bytes->bytes + natural_off, bytes->bytes + target.offset, final_size);
                    memset(bytes->bytes + natural_off + final_size, 0, padding);
                    bytes->used -= padding;
                    target.offset = natural_off;
                    const uint32_t section_align = moved ? previous_relro_align : previous_align;
                    compiled->section_align[target.section] = align > section_align ? align : section_align;
                    if (moved)
                    {
                        compiled->sections[section].used = previous_size;
                        compiled->section_align[section] = previous_align;
                    }
                    TapeReloc* const relocs = compiled->relocs[target.section];
                    const uint32_t reloc_count = compiled->reloc_counts[target.section];
                    for (uint32_t i = moved ? previous_relro_relocs : previous_relocs; i < reloc_count; i += 1u)
                    {
                        relocs[i].offset -= (uint32_t)padding;
                    }
                }
                else
                {
                    align = reserved_align;
                }
                TapeObjSym* const symbol = compiled->syms + sym;
                symbol->section = (uint8_t)target.section;
                symbol->value = target.offset;
                symbol->size = final_size;
                symbol->type = final_type;
                symbol->flags |= BUSTER_TAPE_SYM_DEFINED;
                symbol->flags &= (uint8_t)~BUSTER_TAPE_SYM_TENTATIVE;
                if (target.section == TAPE_SECTION_DATA && (symbol->extra_flags & BUSTER_TAPE_SYM_NAMED_SECTION) == 0 &&
                    compiled->reloc_counts[section] == previous_relocs &&
                    cc->bail == NULL && compiled->bail == NULL)
                {
                    tape_cc_place_zero_static(compiled, symbol, written, align, previous_size, previous_align);
                }
            }
        }
    }
}

// The elements of the braced initializer at the current token (which is its `{`), for a local array without a
// size: counted by looking ahead, the tokens kept. An array designator whose index is a literal or a name bound to
// an integer constant, an enumerator's (#4252: interpreter_native_test.c's `arguments[] = { [6] = ..., [7] = ...,
// [8] = ... }` and ir_reduce's `executions[] = { [INTERPRETER_OK] = ... }` in main_unit_backend.c), moves the next
// element's index, and the count is the highest reached; another index, a range or a nested designator leaves,
// and so does an index from BUSTER_TAPE_DESIGNATED_COUNT up (the count can't wrap).
#define BUSTER_TAPE_DESIGNATED_COUNT (1u << 24)
static uint32_t tape_cc_count_initializers(TapeCC* cc)
{
    uint32_t count = 0;
    uint32_t next = 0;
    uint32_t depth = 0;
    uint32_t ahead = 0;
    bool pending = false;
    bool running = true;
    uint32_t outer;
    uint32_t start;
    BUSTER_TAPE_HOLD_BEGIN(cc, start, outer);
    while (running)
    {
        const uint32_t kind = tape_cc_peek(cc, ahead);
        ahead += 1;
        if (kind == TAPE_EOF)
        {
            tape_cc_bail(cc, "the unit ends inside an initializer");
            running = false;
        }
        else if (depth == 1u && kind == TAPE_LBRACKET && !pending)
        {
            const uint32_t index_kind = tape_cc_peek(cc, ahead);
            const uint32_t word = cc->data[cc->pos + ahead];
            const TapeValue* const bound = cc->bindings + (index_kind == TAPE_IDENT ? word : 0u);
            const uint32_t bound_class = tape_cc_class(cc, bound->type);
            const bool constant = index_kind == TAPE_IDENT && bound->kind == TAPE_VALUE_IMM && tape_class_in(bound_class, BUSTER_TAPE_CLASSES_INTEGER) &&
                                  !tape_class_in(bound_class, BUSTER_TAPE_CLASSES_UNREAD) && bound->imm >= 0 && bound->imm < (int64_t)BUSTER_TAPE_DESIGNATED_COUNT;
            const uint32_t index = (index_kind == TAPE_INT || index_kind == TAPE_INT_PATTERN) ? word : (constant ? (uint32_t)bound->imm : UINT32_MAX);
            if (index < BUSTER_TAPE_DESIGNATED_COUNT && tape_cc_peek(cc, ahead + 1u) == TAPE_RBRACKET && tape_cc_peek(cc, ahead + 2u) == TAPE_ASSIGN)
            {
                next = index;
                ahead += 3u;
            }
            else
            {
                tape_cc_bail(cc, "an array designator in the initializer of a local array without a size");
                running = false;
            }
        }
        else if (kind == TAPE_LBRACE || kind == TAPE_LPAREN || kind == TAPE_LBRACKET)
        {
            if (depth >= 1u)
            {
                pending = true;
            }
            depth += 1;
        }
        else if (kind == TAPE_RBRACE || kind == TAPE_RPAREN || kind == TAPE_RBRACKET)
        {
            depth -= 1;
            if (depth == 0)
            {
                next += pending;
                running = false;
            }
        }
        else if (kind == TAPE_RAW_BYTES && depth == 1u)
        {
            next += cc->tape->raw_bytes[cc->data[cc->pos + ahead - 1u]].length;
            pending = false;
        }
        else if (kind == TAPE_COMMA && depth == 1u)
        {
            next += pending;
            pending = false;
        }
        else
        {
            pending = true;
        }
        count = next > count ? next : count;
    }
    BUSTER_TAPE_HOLD_END(cc, start, outer);
    return count;
}

// An over-aligned local's address into its slot: r11 = (rbp + room + align - 1) & -align.
static __attribute__((noinline, cold)) void tape_cc_aligned_address(TapeCC* cc, int32_t slot, int32_t room, uint32_t align)
{
    tape_x_rb(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, room + (int32_t)align - 1);
    tape_x_alu_ri(cc, TAPE_ALU_AND, TAPE_R11, -(int32_t)align, true);
    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, slot);
}

// A label or a case in the scope of over-aligned locals (#4252): a jump to it may have passed their declarations,
// where their addresses are computed, so each one's is computed again here, where every way into the rest of the
// scope passes. (Before, such a jump left the slot as it was: a store through whatever it held.)
static __attribute__((noinline, cold)) void tape_cc_aligned_labels(TapeCC* cc)
{
    BUSTER_TAPE_STREAM_REFUSE(cc, "a label after an over-aligned local");
    for (uint32_t i = 0; i < cc->aligned_local_count; i += 1)
    {
        tape_cc_aligned_address(cc, cc->aligned_locals[i].slot, cc->aligned_locals[i].room, cc->aligned_locals[i].align);
    }
}

// A local object aligned past the frame's 16 bytes (xxHash's _Alignas(64) state): room for it at any 16-byte place,
// and its address, rounded up to its alignment where it is declared, in a slot of its own; its name is the object
// through that slot (TAPE_VALUE_IND_SLOT). Its record is kept while it is in scope, for the labels there.
static __attribute__((noinline, cold)) void tape_cc_overaligned_local(TapeCC* cc, uint32_t name, uint32_t type, uint32_t align)
{
    BUSTER_TAPE_STREAM_REFUSE(cc, "an over-aligned local");
    const uint32_t size = tape_cc_size(cc, type);
    const uint64_t slot = ((uint64_t)cc->locals + 8u + 7u) & ~UINT64_C(7);
    const uint64_t frame = (slot + size + align - 16u + 15u) & ~UINT64_C(15);
    if (align > 4096u)
    {
        tape_cc_bail(cc, "an alignment the path doesn't make");
    }
    else if (frame > INT32_MAX)
    {
        tape_cc_bail(cc, "an over-aligned local object too large for the frame");
    }
    else if (cc->aligned_local_count == BUSTER_TAPE_ALIGNED_LOCALS)
    {
        tape_cc_bail(cc, "more over-aligned locals in scope at once than the path keeps");
    }
    else
    {
        const int32_t address_slot = -(int32_t)slot;
        cc->locals = (int32_t)frame;
        const int32_t room = -cc->locals;
        cc->frame_max = (uint32_t)cc->locals > (uint32_t)cc->frame_max ? cc->locals : cc->frame_max;
        cc->temps = cc->temps < cc->locals ? cc->locals : cc->temps;
        tape_cc_aligned_address(cc, address_slot, room, align);
        tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_IND_SLOT, .sym = (uint32_t)address_slot });
        cc->aligned_locals[cc->aligned_local_count] = (struct TapeAlignedLocal){ .slot = address_slot, .room = room, .align = align, .undo = cc->undo_count };
        cc->aligned_local_count += 1;
        cc->aligned_init_undo = cc->undo_count;
        cc->overaligned_locals += 1;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Compound literals and statement expressions. Each is a frame of the expression engine (TAPE_OP_PAREN with token
// TAPE_LBRACE or TAPE_SEMI, whose commas tape_cc_special and whose `}` and `;` tape_cc_expr's rarer branches bring
// here), so that an element's or a statement's expression is read by the same engine, and nothing recurses. None of
// this runs for a unit that has neither.

// A slot of the frame for an object that lives to the end of its block, past the temporaries the expression holds.
static int32_t tape_cc_block_slot(TapeCC* cc, uint32_t size, uint32_t align)
{
    const uint32_t a = align < 8u ? 8u : (align > 16u ? 16u : align);
    const uint32_t at = ((uint32_t)cc->temps + size + a - 1u) & ~(a - 1u);
    cc->locals = (int32_t)at;
    cc->temps = (int32_t)at;
    if ((uint32_t)cc->temps > (uint32_t)cc->frame_max)
    {
        cc->frame_max = cc->temps;
    }
    return -(int32_t)at;
}

// The open literal's elements from the current token: designators, braces and string literals are taken here, until an
// element's expression starts (TAPE_EXPR_OPERAND) or the literal's last brace closes (TAPE_EXPR_OPERATOR, with its
// object pushed as the operand, or nothing of a declaration's).
static TapeExprState tape_cc_compound_elements(TapeCC* cc)
{
    TapeCompound* const c = cc->compounds + cc->compound_count - 1u;
    TapeInitFrame* const frames = cc->compound_frames + c->frame_base;
    TapeInitTarget target = { .is_static = false, .reg = TAPE_RBP, .base = c->base };
    TapeExprState state = TAPE_EXPR_END;
    bool looking = true;
    while (looking && cc->bail == NULL)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_RBRACE)
        {
            const uint32_t inner = c->depth;
            bool partial = false;
            while (c->depth > 1u && !frames[c->depth - 1u].braced)
            {
                partial |= frames[c->depth - 1u].index < frames[c->depth - 1u].count;
                c->depth -= 1;
            }
            partial |= frames[c->depth - 1u].index < frames[c->depth - 1u].count;
            if (c->depth > 1u ? partial : c->track.checking != 0)
            {
                tape_cc_init_closed(cc, &c->track, frames, inner, c->depth);
            }
            c->depth -= 1;
            cc->pos += 1;
            if (c->depth == 0)
            {
                if (c->track.checking != 0 && cc->bail == NULL)
                {
                    tape_cc_init_resolve(cc, &c->track, &target, c->type);
                }
                cc->init_span_count = c->track.base;
                // Complete: its frame closes, and its object is the operand.
                const bool declaration = c->declaration != 0;
                TapeValue value = { .type = c->type, .kind = declaration ? (uint8_t)TAPE_VALUE_VOID : (uint8_t)TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = c->base };
                if (__builtin_expect(cc->vectors_made != 0, 0) && !declaration)
                {
                    // A literal clang may know the vectors of (#4252).
                    tape_cc_vector_literal(cc, &value);
                }
                cc->compound_count -= 1;
                cc->otop -= 1;
                cc->vtop += 1;
                *cc->vtop = value;
                state = TAPE_EXPR_OPERATOR;
                looking = false;
            }
        }
        else if (kind == TAPE_COMMA)
        {
            // (As an initializer's: a comma after the list's `{` or another comma, #4709.)
            if (__builtin_expect(tape_cc_init_separated(cc) == 1u, 0))
            {
                tape_cc_init_separator(cc);
            }
            cc->pos += 1;
        }
        else if (kind == TAPE_EOF)
        {
            tape_cc_bail(cc, "the unit ends inside a compound literal");
        }
        else
        {
            // (And an element after another without a comma, #4709.)
            if (__builtin_expect(tape_cc_init_separated(cc) == 0u, 0))
            {
                tape_cc_init_separator(cc);
            }
            if ((kind == TAPE_DOT || kind == TAPE_LBRACKET) && frames[0].is_array && tape_cc_class(cc, c->type) != TAPE_CLASS_ARRAY)
            {
                tape_cc_bail(cc, "a designator in a scalar's compound literal");
            }
            else if (kind == TAPE_DOT || kind == TAPE_LBRACKET)
            {
                // Designators, from the innermost braced list down, as an initializer's.
                const uint64_t position = tape_cc_init_position(cc, frames, c->depth);
                while (!frames[c->depth - 1u].braced)
                {
                    c->depth -= 1;
                }
                bool first_designator = true;
                bool more = true;
                while (more && cc->bail == NULL)
                {
                    TapeInitFrame* f = frames + c->depth - 1u;
                    const uint32_t designator = tape_cc_peek(cc, 0);
                    if (designator != TAPE_DOT && designator != TAPE_LBRACKET)
                    {
                        more = false;
                    }
                    else
                    {
                        if (!first_designator)
                        {
                            uint32_t sub_type;
                            uint64_t sub_offset;
                            tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
                            const uint32_t sub_class = tape_cc_class(cc, sub_type);
                            if ((sub_class != TAPE_CLASS_RECORD && sub_class != TAPE_CLASS_ARRAY) || c->depth >= BUSTER_TAPE_INIT_FRAMES || c->frame_base + c->depth >= BUSTER_TAPE_COMPOUND_FRAMES)
                            {
                                tape_cc_bail(cc, "a designator into something that isn't an aggregate");
                            }
                            else
                            {
                                f->index += 1;
                                f->high = f->index > f->high ? f->index : f->high;
                                tape_cc_init_sub_frame(cc, frames, c->depth, sub_type, sub_offset, false);
                                c->depth += 1;
                                f = frames + c->depth - 1u;
                            }
                        }
                        first_designator = false;
                        cc->pos += 1;
                        if (designator == TAPE_LBRACKET)
                        {
                            const int64_t index = tape_cc_const_int_value(cc);
                            tape_cc_expect(cc, TAPE_RBRACKET, "expected ] after a designator");
                            if (!f->is_array || index < 0 || (uint64_t)index >= f->count)
                            {
                                tape_cc_bail(cc, "an array designator out of its array");
                            }
                            f->index = (uint32_t)index;
                        }
                        else if (tape_cc_peek(cc, 0) != TAPE_IDENT || f->is_array)
                        {
                            tape_cc_bail(cc, "a member designator that names no member");
                        }
                        else
                        {
                            const uint32_t name = cc->data[cc->pos];
                            cc->pos += 1;
                            if (c->frame_base + c->depth >= BUSTER_TAPE_COMPOUND_FRAMES)
                            {
                                tape_cc_bail(cc, "an initializer nested too deep for the path");
                            }
                            else
                            {
                                tape_cc_init_designate(cc, frames, &c->depth, name);
                            }
                        }
                    }
                }
                tape_cc_expect(cc, TAPE_ASSIGN, "expected = after a designator");
                if (cc->bail == NULL)
                {
                    const uint64_t target = tape_cc_init_bit(cc, frames + c->depth - 1u);
                    if (target != position)
                    {
                        tape_cc_init_jump(cc, &c->track, position, target);
                    }
                }
            }
            // The lists the cursor went into without braces and filled are left.
            while (c->depth > 1u && !frames[c->depth - 1u].braced && frames[c->depth - 1u].index >= frames[c->depth - 1u].count)
            {
                c->depth -= 1;
            }
            TapeInitFrame* const f = frames + c->depth - 1u;
            if (f->index >= f->count)
            {
                tape_cc_bail(cc, "more initializers than the object has places");
            }
            else if (cc->bail == NULL)
            {
                uint32_t sub_type;
                uint64_t sub_offset;
                tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
                const uint32_t sub_class = tape_cc_class(cc, sub_type);
                const uint32_t token = tape_cc_peek(cc, 0);
                if (token == TAPE_LBRACE)
                {
                    f->index += 1;
                    f->high = f->index > f->high ? f->index : f->high;
                    if (tape_cc_is_char_array(cc, sub_type) && tape_cc_peek(cc, 1) == TAPE_STRING)
                    {
                        cc->pos += 1;
                        (void)tape_cc_init_string(cc, &target, sub_type, sub_offset, &c->track, c->depth > 1u);
                        (void)tape_cc_accept(cc, TAPE_COMMA);
                        tape_cc_expect(cc, TAPE_RBRACE, "expected } after a string initializer");
                    }
                    else if ((sub_class == TAPE_CLASS_RECORD || sub_class == TAPE_CLASS_ARRAY) && c->depth < BUSTER_TAPE_INIT_FRAMES && c->frame_base + c->depth < BUSTER_TAPE_COMPOUND_FRAMES)
                    {
                        if (c->track.checking != 0)
                        {
                            tape_cc_init_braced(cc, &c->track, sub_type, sub_offset);
                        }
                        cc->pos += 1;
                        tape_cc_init_sub_frame(cc, frames, c->depth, sub_type, sub_offset, true);
                        c->depth += 1;
                    }
                    else
                    {
                        tape_cc_bail(cc, "a compound literal's element the path doesn't take (a scalar in braces, too deep)");
                    }
                }
                else if (token == TAPE_STRING && tape_cc_is_char_array(cc, sub_type))
                {
                    f->index += 1;
                    f->high = f->index > f->high ? f->index : f->high;
                    (void)tape_cc_init_string(cc, &target, sub_type, sub_offset, &c->track, c->depth > 1u);
                }
                else
                {
                    // (The effects before the element's expression: tape_cc_compound_next asks whether it had any.)
                    c->entry_effects = tape_cc_init_effects(cc);
                    state = TAPE_EXPR_OPERAND;
                    looking = false;
                }
            }
        }
    }
    return state;
}

// Whether an object of `type` asks -fstack-protector (not -strong) for a protector: an array of bytes of 8 or more,
// directly or in a record, as clang's ContainsProtectableArray reads it on Linux. The records' members are a worklist
// (no recursion, the call graph's rule), at most BUSTER_TAPE_GUARD_TYPES of them looked at: a record past them asks.
#define BUSTER_TAPE_GUARD_TYPES 64u
static bool tape_cc_guard_bytes(const TapeCC* cc, uint32_t type)
{
    uint32_t pending[BUSTER_TAPE_GUARD_TYPES];
    uint32_t count = 1;
    uint32_t seen = 0;
    pending[0] = type;
    bool result = false;
    while (count != 0 && !result)
    {
        count -= 1;
        const uint32_t next = pending[count];
        const TapeType* const t = cc->types + (next >> BUSTER_TAPE_TYPE_SHIFT);
        const uint32_t cls = tape_cc_class(cc, next);
        if (cls == TAPE_CLASS_ARRAY)
        {
            result = tape_cc_size(cc, t->inner) == 1u && tape_cc_class(cc, t->inner) != TAPE_CLASS_ARRAY && t->size >= 8u;
        }
        else if (cls == TAPE_CLASS_RECORD)
        {
            for (uint32_t m = 0; m < t->count && !result; m += 1)
            {
                seen += 1;
                result = seen > BUSTER_TAPE_GUARD_TYPES || count >= BUSTER_TAPE_GUARD_TYPES;
                if (!result)
                {
                    pending[count] = cc->members[t->first + m].type;
                    count += 1;
                }
            }
        }
    }
    return result;
}

// A local object of `type` (a declaration's, a compound literal's) in a unit with a stack protector.
static __attribute__((noinline, cold)) void tape_cc_guard_object(TapeCC* cc, uint32_t type)
{
    const uint32_t cls = tape_cc_class(cc, type);
    cc->guard |= cc->stack_protector >= 2u ? cls == TAPE_CLASS_ARRAY || cls == TAPE_CLASS_RECORD : tape_cc_guard_bytes(cc, type);
}

// A compound literal of `type` at `(T){`, the current token its `{`: its object is a new block slot, or the statement
// expression declaration's at `base`. Its frame is pushed, and the engine reads its first element's expression next.
static __attribute__((noinline, cold)) void tape_cc_compound_open(TapeCC* cc, uint32_t type, int32_t base, bool declaration)
{
    const uint32_t cls = tape_cc_class(cc, type);
    uint32_t object = type;
    if (cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0 && base == 0)
    {
        // An array without a size: its elements counted ahead.
        object = tape_cc_array_of(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner, tape_cc_count_initializers(cc), false);
    }
    // A scalar's list is read as an array of one's: one element, converted as an initializer's and stored at the
    // object's start. The object, and the literal's value, is the scalar.
    const bool scalar = tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR | BUSTER_TAPE_CLASSES_COMPLEX) || cls == TAPE_CLASS_F80;
    const uint32_t listed = scalar ? tape_cc_array_of(cc, type, 1, false) : object;
    const TapeCompound* const outer = cc->compound_count != 0 ? cc->compounds + cc->compound_count - 1u : NULL;
    const uint32_t frame_base = outer != NULL ? outer->frame_base + outer->depth : 0u;
    if (cc->compound_frames == NULL)
    {
        cc->compound_frames = (TapeInitFrame*)tape_arena_span(cc->arena, BUSTER_TAPE_COMPOUND_FRAMES * sizeof(TapeInitFrame));
    }
    if (cc->constant != 0)
    {
        tape_cc_bail(cc, "a compound literal in a constant");
    }
    else if ((cls != TAPE_CLASS_RECORD && cls != TAPE_CLASS_ARRAY && !scalar) || !tape_cc_type_complete(cc, object) || tape_cc_class(cc, object) == TAPE_CLASS_UNSUPPORTED)
    {
        tape_cc_bail(cc, "a compound literal of a type the path doesn't make (a function's, an incomplete type)");
    }
    else if (cc->compound_count >= BUSTER_TAPE_COMPOUND_OPEN || frame_base + 1u >= BUSTER_TAPE_COMPOUND_FRAMES || cc->compound_frames == NULL || cc->vtop >= cc->values + BUSTER_TAPE_VALUE_STACK - 8u)
    {
        tape_cc_bail(cc, "compound literals nested too deep for the path");
    }
    else
    {
        const uint32_t size = tape_cc_size(cc, object);
        if (__builtin_expect(cc->stack_protector != 0 && base == 0, 0))
        {
            tape_cc_guard_object(cc, object);
        }
        const int32_t at = base != 0 ? base : tape_cc_block_slot(cc, size, tape_cc_align(cc, object));
        const TapeValue place = { .type = object, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = at };
        // (A vector's list of zeros, or of one name, fills it whole: tape_cc_vector_fill, #3817.)
        const uint32_t filled = base == 0 && !declaration && tape_cc_is_vector(cc, object) ? tape_cc_vector_fill(cc, object, &place) : 0u;
        if (filled == 0)
        {
            tape_cc_zero(cc, &place, size);
        }
        cc->compounds[cc->compound_count] = (TapeCompound){ .type = object, .base = at, .frame_base = frame_base, .depth = 1, .declaration = (uint8_t)declaration, .filled = (uint8_t)(filled != 0), .track = tape_cc_init_track(cc) };
        cc->compound_count += 1;
        tape_cc_init_frame(cc, &cc->compound_frames[frame_base], listed, 0, true, true);
        cc->pos += 1;
        tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_LBRACE, .a = cc->compound_count - 1u });
        if (filled != 0)
        {
            tape_cc_vector_fill_names(cc, filled);
        }
        else if (tape_cc_compound_elements(cc) != TAPE_EXPR_OPERAND && cc->bail == NULL)
        {
            tape_cc_bail(cc, "a compound literal without an expression in it");
        }
    }
}

// `}` where an operand should be: a vector's compound literal tape_cc_vector_fill filled ends there, its value made
// as its elements' end makes it (tape_cc_compound_elements). Anything else is a syntax error.
static __attribute__((noinline, cold)) TapeExprState tape_cc_compound_filled(TapeCC* cc)
{
    TapeExprState state = TAPE_EXPR_END;
    const bool filled = cc->compound_count != 0 && cc->otop->kind == TAPE_OP_PAREN && cc->otop->token == TAPE_LBRACE && cc->otop->a == cc->compound_count - 1u &&
                        cc->compounds[cc->compound_count - 1u].filled != 0;
    if (filled)
    {
        state = tape_cc_compound_elements(cc);
    }
    else
    {
        tape_cc_bail(cc, "an expression the path doesn't read (_Generic, a statement expression, a builtin's keyword) or a syntax error");
    }
    return state;
}

// An element's expression ended at its `,` (taken) or `}` (the current token): its value is stored where the cursor is,
// gone into aggregates down to the scalar it is for (a record's value fills a whole record), and the elements go on.
static __attribute__((noinline, cold)) TapeExprState tape_cc_compound_next(TapeCC* cc)
{
    if (__builtin_expect(cc->fma_marked != 0, 0))
    {
        // (The element is stored: its place holds no product for the next one's, #4451.)
        tape_cc_fma_clear_from(cc, (uint32_t)(cc->vtop - cc->values));
    }
    TapeCompound* const c = cc->compounds + cc->compound_count - 1u;
    TapeInitFrame* const frames = cc->compound_frames + c->frame_base;
    TapeInitTarget target = { .is_static = false, .reg = TAPE_RBP, .base = c->base };
    // (A value whose expression had an effect, `(f(), 1)` too: tape_cc_init_resolve.)
    const uint32_t effect = (uint32_t)(tape_cc_init_effects(cc) != c->entry_effects);
    if (cc->vtop->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, cc->vtop);
    }
    TapeInitFrame* f = frames + c->depth - 1u;
    uint32_t sub_type;
    uint64_t sub_offset;
    tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
    uint32_t sub_class = tape_cc_class(cc, sub_type);
    bool whole = sub_class == TAPE_CLASS_RECORD && tape_cc_class(cc, cc->vtop->type) == TAPE_CLASS_RECORD && tape_cc_size(cc, cc->vtop->type) == tape_cc_size(cc, sub_type);
    while ((sub_class == TAPE_CLASS_RECORD || sub_class == TAPE_CLASS_ARRAY) && !whole && cc->bail == NULL)
    {
        f->index += 1;
        f->high = f->index > f->high ? f->index : f->high;
        if (c->depth >= BUSTER_TAPE_INIT_FRAMES || c->frame_base + c->depth >= BUSTER_TAPE_COMPOUND_FRAMES)
        {
            tape_cc_bail(cc, "an initializer nested too deep for the path");
        }
        else if (tape_cc_init_in_string(&c->track, sub_offset * 8u, (sub_offset + tape_cc_size(cc, sub_type)) * 8u) &&
                 !tape_cc_init_string_rebuild(cc, &target, &c->track, sub_type, sub_offset))
        {
            // Several strings' arrays, or part of one: the path leaves (#4366).
            tape_cc_bail(cc, "a brace-elided entry that replaces an earlier string's array (-Winitializer-overrides)");
        }
        else
        {
            tape_cc_init_sub_frame(cc, frames, c->depth, sub_type, sub_offset, false);
            c->depth += 1;
            f = frames + c->depth - 1u;
            if (f->count == 0)
            {
                tape_cc_bail(cc, "an initializer for an empty aggregate");
            }
            else
            {
                tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
                sub_class = tape_cc_class(cc, sub_type);
                whole = sub_class == TAPE_CLASS_RECORD && tape_cc_class(cc, cc->vtop->type) == TAPE_CLASS_RECORD && tape_cc_size(cc, cc->vtop->type) == tape_cc_size(cc, sub_type);
            }
        }
    }
    TapeExprState state = TAPE_EXPR_END;
    if (cc->bail == NULL)
    {
        f->index += 1;
        f->high = f->index > f->high ? f->index : f->high;
        const TapeValue none = { 0 };
        // As an initializer's entry: a scalar with an effect is what an override can't take back, a record's value with
        // one is logged.
        cc->init_kept += effect & (uint32_t)!whole;
        tape_cc_init_store(cc, &target, sub_type, sub_offset, &none, BUSTER_TAPE_LISTED(f->braced));
        if (whole && effect != 0)
        {
            tape_cc_init_log(cc, &c->track, sub_offset * 8u, (sub_offset + tape_cc_size(cc, sub_type)) * 8u, BUSTER_TAPE_INIT_RECORD);
        }
        state = tape_cc_compound_elements(cc);
    }
    return state;
}

// A statement expression's statements that ended (the current token follows the last of them): an if's arm, its else,
// a do's body. Where a do's body did, its condition is next (TAPE_EXPR_OPERAND, the engine's frame pushed);
// otherwise the statements go on (TAPE_EXPR_END here means only that).
// Loops inside statement expressions (#4243).
#include "buster/compiler/c_tape_stmt_loops.c"

static TapeExprState tape_cc_stmt_expr_completed(TapeCC* cc)
{
    TapeStmtExpr* const s = cc->stmt_exprs + cc->stmt_expr_count - 1u;
    TapeExprState state = TAPE_EXPR_END;
    bool closing = true;
    while (closing && s->control_count != 0 && cc->bail == NULL)
    {
        TapeStmtControl* const c = s->controls + s->control_count - 1u;
        const uint32_t entry = c->reach & BUSTER_TAPE_REACH_ENTRY;
        const uint32_t condition = ((uint32_t)c->reach >> BUSTER_TAPE_REACH_CONDITION_SHIFT) & 3u;
        if (c->kind == TAPE_SC_IF_THEN && tape_cc_peek(cc, 0) == TAPE_KW_ELSE)
        {
            // The then arm ends with a jump over the else arm, where the false jumps land.
            cc->pos += 1;
            const uint32_t over = tape_cc_jump(cc, 0);
            tape_cc_patch_chain(cc, c->chain, tape_cc_here(cc));
            c->kind = TAPE_SC_IF_ELSE;
            c->chain = over;
            // Reachability as the statement machine's (tape_cc_statement_end, #3820).
            c->reach = (uint16_t)(c->reach | (cc->unreachable != 0 ? BUSTER_TAPE_REACH_THEN : 0u));
            cc->unreachable = entry | (uint32_t)(condition == BUSTER_TAPE_CONDITION_TRUE);
            closing = false;
        }
        else if (c->kind == TAPE_SC_IF_THEN || c->kind == TAPE_SC_IF_ELSE)
        {
            tape_cc_patch_chain(cc, c->chain, tape_cc_here(cc));
            cc->unreachable = c->kind == TAPE_SC_IF_THEN ? (uint32_t)(cc->unreachable != 0) & (entry | (uint32_t)(condition == BUSTER_TAPE_CONDITION_TRUE))
                                                          : (uint32_t)(cc->unreachable != 0) & (uint32_t)((c->reach & BUSTER_TAPE_REACH_THEN) != 0);
            s->control_count -= 1;
        }
        else if (c->kind == TAPE_SC_DO_BODY)
        {
            // `while (condition);` follows: the condition is the engine's.
            tape_cc_stmt_loop_do_condition(cc, c);
            tape_cc_expect(cc, TAPE_KW_WHILE, "expected while after a do statement's body");
            tape_cc_expect(cc, TAPE_LPAREN, "expected ( after while");
            tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_KW_DO });
            state = TAPE_EXPR_OPERAND;
            closing = false;
        }
        else if (c->kind == TAPE_SC_WHILE_BODY || c->kind == TAPE_SC_FOR_BODY)
        {
            tape_cc_stmt_loop_end(cc, s, c);
        }
        else if (c->kind == TAPE_SC_FOR_INIT)
        {
            state = tape_cc_stmt_loop_init_end(cc, s, c) == BUSTER_TAPE_LOOP_EXPRESSION ? TAPE_EXPR_OPERAND : TAPE_EXPR_END;
            closing = false;
        }
        else
        {
            closing = false;
        }
    }
    return state;
}

// An empty statement that follows a head's `)` (if, while, for, switch) is its body: -Wempty-body (#4331). The head
// pushed its control record just before the `;` is dispatched (`known`). The full pipeline (check_common_empty_bodies)
// warns on an if without an else, a switch, and a loop only where a block could take its body: the loop is followed by
// a `{`, or by a statement on the `;`'s line, or by one indented past the loop. An else after the `;` makes the if's
// then-body quiet (the full pipeline's has_else, for an if only), and a loop followed by an else is quiet too: its
// owner is that if, not a block. A switch's `;` warns, else or not. A statement expression keeps its own records, not
// these (`known` false): its `;` after a head's `)` is quiet where an else follows and warned otherwise, as clang does
// an if's; a while's or a for's is wider than clang's (a loop's only where a block follows), and the unit leaves. The path keeps no token lines outside -g and no columns, so it knows the first and
// leaves the rest quiet, as the known gap of #4331: a loop body followed by a statement on its own line, or on the same
// line (the full pipeline warns on the latter and on an indented next line). An if whose `;` stands on its own line
// warns here though the full pipeline doesn't: wider, and the unit leaves. A `do`'s terminator is consumed with its
// `)`, so it never gets here.
static __attribute__((noinline, cold)) void tape_cc_empty_body(TapeCC* cc, bool known)
{
    const uint32_t after = tape_cc_peek(cc, 1);
    bool warn = true;
    if (!known)
    {
        warn = after != TAPE_KW_ELSE;
    }
    else if (cc->control_count != 0)
    {
        const uint32_t kind = cc->controls[cc->control_count - 1u].kind;
        if (kind == TAPE_CONTROL_IF)
        {
            warn = after != TAPE_KW_ELSE;
        }
        else if (kind == TAPE_CONTROL_WHILE || kind == TAPE_CONTROL_FOR)
        {
            warn = after == TAPE_LBRACE;
        }
    }
    if (warn)
    {
        tape_cc_bail_warning(cc, "an empty body after a head's ) (-Wempty-body)");
    }
}

// A statement expression's declaration of a name its innermost block (or the statement expression's own scope) bound
// already: a typedef again of the same type is C11's, anything else clang's redefinition (#4713). Whether it left.
static __attribute__((noinline, cold)) bool tape_cc_stmt_expr_again(TapeCC* cc, const TapeStmtExpr* s, uint32_t name, uint32_t type)
{
    uint32_t mark = s->undo_mark;
    for (uint32_t i = s->control_count; i != 0 && mark == s->undo_mark; i -= 1)
    {
        mark = s->controls[i - 1u].kind == TAPE_SC_BLOCK ? s->controls[i - 1u].undo_mark : mark;
    }
    bool found = false;
    for (uint32_t i = mark; i < cc->undo_count && !found; i += 1)
    {
        found = cc->undo[i].ident == name;
    }
    const TapeValue* const binding = cc->bindings + name;
    if (found && !(s->typedef_names != 0 && binding->kind == TAPE_VALUE_TYPEDEF && binding->type == type))
    {
        tape_cc_bail(cc, "a block's name declared again in its block (a redefinition, or as another kind of symbol)");
    }
    return cc->bail != NULL;
}

// A statement expression's statements from the current token: declarations, blocks, empty statements, if and do are
// taken here (an initializer becomes an assignment to the new object, or a compound literal in it), until an
// expression starts (an expression statement's, an initializer's, a condition's, typeof's: TAPE_EXPR_OPERAND), or
// `})` ends it with no value (TAPE_EXPR_OPERATOR, a void operand pushed). Anything else (while, for, switch, a jump, a
// label) leaves the path.
static TapeExprState tape_cc_stmt_expr_statements(TapeCC* cc, bool declarator_next)
{
    // A statement's value starts with no operation (#3820).
    cc->last = 0;
    TapeStmtExpr* const s = cc->stmt_exprs + cc->stmt_expr_count - 1u;
    TapeExprState state = TAPE_EXPR_END;
    bool reading = true;
    bool declarator = declarator_next;
    bool completed = false;
    while (reading && cc->bail == NULL)
    {
        if (completed)
        {
            // A statement ended: the statements it ends with it.
            completed = false;
            state = tape_cc_stmt_expr_completed(cc);
            reading = state == TAPE_EXPR_END;
            continue;
        }
        const uint32_t kind = tape_cc_peek(cc, 0);
        // (The tokens before a statement's type specifier that tape_cc_typeof_lead takes, where they end at a
        // typeof or an __auto_type: its type is read ahead below and the statement read again. One test where
        // the statement starts with none of them, so no scan runs; `lead_kind` is the statement's own kind
        // where the scan does not run.)
        uint32_t lead = 0;
        uint32_t lead_kind = kind;
        if (!declarator && kind != TAPE_KW_AUTO_TYPE && kind != TAPE_KW_TYPEOF &&
            (kind == TAPE_KW_EXTENSION || kind == TAPE_KW_ATTRIBUTE || kind == TAPE_KW_ALIGNAS || (kind >= TAPE_KW_CONST && kind <= TAPE_KW_THREAD_LOCAL)))
        {
            lead = tape_cc_typeof_lead(cc);
            lead_kind = tape_cc_peek(cc, lead);
        }
        if (declarator)
        {
            // One declarator of the declaration, and its initializer.
            TapeDeclarator d;
#if BUSTER_TAPE_DWARF
            // (Its base as spelled is this declaration's: an initializer's type names, or the specifiers read before
            // a typeof's operand, are the last ones in the state.)
            cc->dwarf->spec_type = s->spec_type;
            cc->dwarf->spec_dtype = s->spec_dtype;
#endif
            tape_cc_labeled_declarator(cc, s->spec_type, &d);
            const uint32_t type = d.type;
            const uint32_t cls = tape_cc_class(cc, type);
            const uint32_t wanted = d.attributes.aligned > s->spec_align ? d.attributes.aligned : s->spec_align;
            tape_cc_atomic_annotation(cc, type, wanted);
            declarator = false;
            if (d.name == 0)
            {
                tape_cc_bail(cc, "a declaration without a name");
            }
            else if (__builtin_expect(d.attributes.mode != 0, 0))
            {
                // A mode, vector_size or transparent_union on the declarator makes another type, which this reader
                // doesn't apply (as the specifiers' leave above): `int b __attribute__((mode(QI)))` was an int here,
                // and an __auto_type's is clang's error (#4866).
                tape_cc_bail(cc, "a mode or vector_size attribute on a statement expression's declarator");
            }
            else if (__builtin_expect(cc->bindings[d.name].kind != TAPE_VALUE_NONE, 0) && tape_cc_stmt_expr_again(cc, s, d.name, type))
            {
                // A name its own block declared already (#4713): it left.
            }
            else if (__builtin_expect((d.attributes.flags & BUSTER_TAPE_ATTR_DEPRECATED) != 0, 0))
            {
                // (clang speaks where the name is used, which the path doesn't follow: tape_cc_attribute_subject.)
                tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_DEPRECATED_DECLARATIONS, "a deprecated declaration in a statement expression (-Wdeprecated-declarations)");
            }
            else if (s->typedef_names != 0)
            {
                if (__builtin_expect(type >= BUSTER_TAPE_ENUM_HANDLE, 0))
                {
                    tape_cc_enum_name(cc, type, d.name);
                }
#if BUSTER_TAPE_DWARF
                tape_cc_bind(cc, d.name, (TapeValue){ .type = type, .kind = TAPE_VALUE_TYPEDEF, .sym = tape_dwarf_typedef(cc, d.name, d.dtype, d.place) });
#else
                tape_cc_bind(cc, d.name, (TapeValue){ .type = type, .kind = TAPE_VALUE_TYPEDEF });
#endif
                BUSTER_TAPE_WALL_LOCAL(cc, d.name, BUSTER_TAPE_WALL_DECLARE_TYPEDEF, type, false, &d.attributes, &d.attributes);
            }
            else if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_FUNCTION || cls == TAPE_CLASS_VOID || !tape_cc_type_complete(cc, type) ||
                     ((tape_cc_align(cc, type) > 16u || wanted > 16u) && !tape_cc_is_vector(cc, type)))
            {
                tape_cc_bail(cc, "a statement expression's object of a type the path doesn't lay out");
            }
            else
            {
                const uint32_t size = tape_cc_size(cc, type);
                if (__builtin_expect(cc->stack_protector != 0, 0))
                {
                    tape_cc_guard_object(cc, type);
                }
                const int32_t at = tape_cc_block_slot(cc, size, tape_cc_object_align(cc, type, cls, size, wanted));
                const TapeValue object = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = at };
                tape_cc_bind(cc, d.name, object);
                // (An initializer's assignment sets it at its end: its operator names it.)
                BUSTER_TAPE_WALL_LOCAL(cc, d.name, BUSTER_TAPE_WALL_DECLARE_AUTOMATIC, type, false, &d.attributes, &d.attributes);
#if BUSTER_TAPE_DWARF
                tape_dwarf_local(cc, d.name, d.dtype, d.place, &object);
#endif
                if (tape_cc_accept(cc, TAPE_ASSIGN))
                {
                    if (tape_cc_peek(cc, 0) == TAPE_LBRACE)
                    {
                        if (cc->vectors_made != 0)
                        {
                            // (Its initializer isn't read here: clang may know it, #4252.)
                            tape_cc_vector_declared(cc, d.name, type, true, false);
                        }
                        tape_cc_compound_open(cc, type, at, true);
                    }
                    else if (cls == TAPE_CLASS_ARRAY)
                    {
                        tape_cc_bail(cc, "a statement expression's array initialized by an expression");
                    }
                    else
                    {
                        // object = initializer.
                        cc->vtop += 1;
                        *cc->vtop = object;
                        TapeOp assign = { .kind = TAPE_OP_ASSIGN, .prec = 2, .token = TAPE_ASSIGN, .flags = BUSTER_TAPE_OP_DECLARATION };
                        BUSTER_TAPE_WALL_ASSIGN_OP(cc, assign, d.name);
                        tape_cc_push_op(cc, assign);
                    }
                    s->declaring = 1;
                    state = TAPE_EXPR_OPERAND;
                    reading = false;
                }
            }
            if (reading && cc->bail == NULL)
            {
                // No initializer: the next declarator, or the next statement.
                if (tape_cc_accept(cc, TAPE_COMMA))
                {
                    declarator = true;
                }
                else
                {
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after a declaration");
                    completed = true;
                }
            }
        }
        else if (kind == TAPE_SEMI)
        {
            if (__builtin_expect(cc->kinds[cc->pos - 1u] == TAPE_RPAREN, 0))
            {
                tape_cc_empty_body(cc, false);
            }
            cc->pos += 1;
            completed = true;
        }
        else if (kind == TAPE_LBRACE)
        {
            if (s->control_count >= BUSTER_TAPE_STMT_EXPR_CONTROLS)
            {
                tape_cc_bail(cc, "a statement expression nested too deep for the path");
            }
            else
            {
                cc->pos += 1;
                s->controls[s->control_count] = (TapeStmtControl){ .kind = TAPE_SC_BLOCK, .undo_mark = cc->undo_count };
                s->control_count += 1;
                cc->scope_depth += 1;
            }
        }
        else if (kind == TAPE_RBRACE && s->control_count != 0)
        {
            TapeStmtControl* const c = s->controls + s->control_count - 1u;
            if (c->kind != TAPE_SC_BLOCK)
            {
                tape_cc_bail(cc, "expected a statement before }");
            }
            else
            {
                cc->pos += 1;
                tape_cc_scope_close(cc, c->undo_mark);
#if BUSTER_TAPE_DWARF
                tape_dwarf_scope_end(cc);
#endif
                cc->scope_depth -= 1;
                s->control_count -= 1;
                completed = true;
            }
        }
        else if (kind == TAPE_RBRACE)
        {
            // `})` after a statement that leaves no value: the expression is void.
            cc->pos += 1;
            tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a statement expression");
            tape_cc_scope_close(cc, s->undo_mark);
#if BUSTER_TAPE_DWARF
            tape_dwarf_scope_end(cc);
#endif
            cc->scope_depth -= 1;
            cc->stmt_expr_count -= 1;
            cc->otop -= 1;
            cc->vtop += 1;
            *cc->vtop = (TapeValue){ .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
            // A statement expression whose last statement is no expression's is no unused value (#3820).
            cc->last = BUSTER_TAPE_LAST_EFFECT;
            state = TAPE_EXPR_OPERATOR;
            reading = false;
        }
        else if (kind == TAPE_KW_IF || kind == TAPE_KW_DO)
        {
            // The values of the expression around leave their registers now, on every path: a spill made inside an
            // arm would be made on that arm alone, and one made in a do's body again each time around. All of them,
            // the top one too: tape_cc_spill_before_branch keeps the top, which is its operator's condition, but
            // here the top is the last value the expression around made (an assignment's left side, the operand
            // before a binary operator, a call's earlier argument).
            tape_cc_spill_all(cc, cc->values + 1, cc->vtop);
            cc->pos += 1;
            if (s->control_count >= BUSTER_TAPE_STMT_EXPR_CONTROLS)
            {
                tape_cc_bail(cc, "a statement expression nested too deep for the path");
            }
            else if (kind == TAPE_KW_IF)
            {
                tape_cc_expect(cc, TAPE_LPAREN, "expected ( after if");
                tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_KW_IF });
                state = TAPE_EXPR_OPERAND;
                reading = false;
            }
            else
            {
                s->controls[s->control_count] = (TapeStmtControl){ .kind = TAPE_SC_DO_BODY, .reach = (uint16_t)cc->unreachable, .top = tape_cc_here(cc) };
                s->control_count += 1;
            }
        }
        else if ((lead_kind == TAPE_KW_AUTO_TYPE || (lead != 0 && lead_kind == TAPE_KW_TYPEOF)) &&
                 tape_cc_typeof_open(cc, cc->pos, cc->pos + lead, lead_kind == TAPE_KW_AUTO_TYPE ? (BUSTER_TAPE_TYPEOF_AUTO | BUSTER_TAPE_TYPEOF_STATEMENT) : BUSTER_TAPE_TYPEOF_STATEMENT))
        {
            // Its type read ahead from the statement's first token (c_tape_typeof.c): read the statement
            // again with the type known, which takes the specifiers below.
        }
        else if (kind == TAPE_KW_TYPEOF)
        {
            // typeof(expression) as a declaration's specifiers: the operand's type, its code not kept (as sizeof's).
            s->spec_align = 0;
            cc->pos += 1;
            tape_cc_expect(cc, TAPE_LPAREN, "expected ( after typeof");
            if (tape_cc_starts_type_at(cc, 0))
            {
                s->spec_type = tape_cc_type_name(cc);
#if BUSTER_TAPE_DWARF
                s->spec_dtype = cc->dwarf->type_name_dtype;
#endif
                s->typedef_names = 0;
                tape_cc_expect(cc, TAPE_RPAREN, "expected ) after typeof's type");
                declarator = true;
            }
            else
            {
                tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_KW_TYPEOF });
                tape_cc_dead_enter(cc);
                state = TAPE_EXPR_OPERAND;
                reading = false;
            }
        }
        else if (tape_cc_starts_type(cc, kind, cc->data[cc->pos]) || kind == TAPE_KW_TYPEDEF || kind == TAPE_KW_REGISTER || kind == TAPE_KW_AUTO ||
                 kind == TAPE_KW_STATIC || kind == TAPE_KW_EXTERN || kind == TAPE_KW_THREAD_LOCAL ||
                 (kind == TAPE_KW_ALIGNAS && (lead_kind == TAPE_KW_AUTO_TYPE || lead_kind == TAPE_KW_TYPEOF)))
        {
            TapeSpec spec;
            if ((!tape_cc_specifiers_single(cc, &spec) && !tape_cc_specifiers(cc, &spec)) || (spec.storage != TAPE_STORAGE_NONE && spec.storage != TAPE_STORAGE_TYPEDEF && spec.storage != TAPE_STORAGE_REGISTER && spec.storage != TAPE_STORAGE_AUTO) ||
                (spec.flags & BUSTER_TAPE_SPEC_THREAD) != 0 || spec.attributes.mode != 0 || tape_cc_function_specified(&spec))
            {
                tape_cc_bail(cc, "a statement expression's declaration the path doesn't make (static, extern, thread-local, function specifier)");
            }
            else if (__builtin_expect((spec.attributes.flags & BUSTER_TAPE_ATTR_DEPRECATED) != 0, 0) && tape_cc_printable(cc, BUSTER_C_TAPE_QUIET_DEPRECATED_DECLARATIONS))
            {
                tape_cc_bail(cc, "a deprecated declaration in a statement expression (-Wdeprecated-declarations)");
            }
            else
            {
                s->spec_type = spec.type;
                s->spec_align = spec.attributes.aligned;
#if BUSTER_TAPE_DWARF
                s->spec_dtype = spec.dtype;
#endif
                s->typedef_names = (uint8_t)(spec.storage == TAPE_STORAGE_TYPEDEF);
                declarator = !tape_cc_accept(cc, TAPE_SEMI);
                completed = !declarator;
            }
        }
        else if (kind == TAPE_KW_WHILE || kind == TAPE_KW_FOR || kind == TAPE_KW_BREAK || kind == TAPE_KW_CONTINUE)
        {
            // c_tape_stmt_loops.c.
            const uint32_t next = tape_cc_stmt_loop_open(cc, s, kind);
            reading = next != BUSTER_TAPE_LOOP_EXPRESSION;
            state = reading ? state : TAPE_EXPR_OPERAND;
            completed = next == BUSTER_TAPE_LOOP_COMPLETED;
        }
        else if ((kind >= TAPE_KW_IF && kind <= TAPE_KW_GOTO) || kind == TAPE_KW_ASM || kind == TAPE_KW_STATIC_ASSERT || kind == TAPE_KW_LABEL ||
                 (kind == TAPE_IDENT && tape_cc_peek(cc, 1) == TAPE_COLON))
        {
            tape_cc_bail(cc, "a statement expression whose statements the path doesn't compile inside one (switch, return, goto, a label, asm)");
        }
        else
        {
            s->declaring = 0;
            state = TAPE_EXPR_OPERAND;
            reading = false;
        }
    }
    return state;
}

// `({` in the operand state, the current token its `{`: a scope and the engine's frame open, and its first statement is
// read.
static __attribute__((noinline, cold)) void tape_cc_stmt_expr_open(TapeCC* cc)
{
    if (cc->constant != 0 || cc->scope_depth == 0)
    {
        tape_cc_bail(cc, "a statement expression outside a function");
    }
    else if (cc->stmt_expr_count >= BUSTER_TAPE_STMT_EXPR_OPEN || cc->vtop >= cc->values + BUSTER_TAPE_VALUE_STACK - 8u)
    {
        tape_cc_bail(cc, "statement expressions nested too deep for the path");
    }
    else
    {
        cc->pos += 1;
        TapeStmtExpr* const s = cc->stmt_exprs + cc->stmt_expr_count;
        s->undo_mark = cc->undo_count;
        s->spec_type = 0;
#if BUSTER_TAPE_DWARF
        s->spec_dtype = 0;
#endif
        s->declaring = 0;
        s->typedef_names = 0;
        s->control_count = 0;
        cc->stmt_expr_count += 1;
        cc->scope_depth += 1;
        tape_cc_push_op(cc, (TapeOp){ .kind = TAPE_OP_PAREN, .prec = 0, .token = TAPE_SEMI, .a = cc->stmt_expr_count - 1u });
        if (tape_cc_stmt_expr_statements(cc, false) != TAPE_EXPR_OPERAND && cc->bail == NULL)
        {
            tape_cc_bail(cc, "a statement expression without an expression in it");
        }
    }
}

// A statement expression's statement ended at its `;` (the current token: `semicolon`) or reached a comma (taken):
// its value is dropped, or kept where the `;` ends the last statement before `})` at its outermost level, which ends the
// expression with it.
static __attribute__((noinline, cold)) TapeExprState tape_cc_stmt_expr_next(TapeCC* cc, bool semicolon)
{
    TapeStmtExpr* const s = cc->stmt_exprs + cc->stmt_expr_count - 1u;
    TapeExprState state = TAPE_EXPR_END;
    const bool condition = semicolon && s->control_count != 0 && s->controls[s->control_count - 1u].kind == TAPE_SC_FOR_COND;
    if (condition)
    {
        // A for's condition ends (c_tape_stmt_loops.c): its step or its body follows.
        TapeStmtControl* const c = s->controls + s->control_count - 1u;
        state = tape_cc_stmt_loop_condition(cc, c) == BUSTER_TAPE_LOOP_EXPRESSION ? TAPE_EXPR_OPERAND : tape_cc_stmt_expr_statements(cc, false);
    }
    else if (cc->vtop->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, cc->vtop);
    }
    if (semicolon && !condition)
    {
        cc->pos += 1;
        if (s->declaring == 0 && s->control_count == 0 && tape_cc_peek(cc, 0) == TAPE_RBRACE && tape_cc_peek(cc, 1) == TAPE_RPAREN)
        {
            // (The last statement's value is the expression's: what it discards is the statement around it's to ask.)
            // The last statement: its value is the expression's.
            cc->pos += 2;
            tape_cc_scope_close(cc, s->undo_mark);
#if BUSTER_TAPE_DWARF
            tape_dwarf_scope_end(cc);
#endif
            cc->scope_depth -= 1;
            cc->stmt_expr_count -= 1;
            cc->otop -= 1;
            // Its value is no literal, as a cast's isn't: a 0 is no null pointer constant (clang's -Wint-conversion
            // error, `int *p = ({ 0; })`), #3820.
            cc->last |= BUSTER_TAPE_LAST_CAST;
            // Its value is no object, as clang's rvalue: an array decays, and typeof's type is unqualified (#4683); an
            // assignment, ++, -- or & of it is clang's error (#4719).
            tape_cc_not_object(cc, cc->vtop);
            // (Nor is it a literal, for -Wstring-plus-char: #4729.)
            if (__builtin_expect(cc->vtop->kind == TAPE_VALUE_IMM && (cc->vtop->flags & BUSTER_TAPE_VALUE_CHAR) != 0, 0))
            {
                cc->vtop->flags &= (uint8_t)~BUSTER_TAPE_VALUE_CHAR;
            }
            state = TAPE_EXPR_OPERATOR;
        }
        else
        {
            if (s->declaring == 0)
            {
                if (__builtin_expect(BUSTER_TAPE_DISCARDED(cc), 0))
                {
                    tape_cc_bail_warning(cc, "a statement's value without an effect (-Wunused-value, -Wunused-result)");
                }
            }
            tape_cc_discard(cc, cc->vtop);
            cc->vtop -= 1;
            state = tape_cc_stmt_expr_completed(cc);
            if (state == TAPE_EXPR_END)
            {
                state = tape_cc_stmt_expr_statements(cc, false);
            }
        }
    }
    else if (!semicolon)
    {
        // A comma: the declaration's next declarator, or the comma operator's left value dropped.
        if (s->declaring == 0)
        {
            if (__builtin_expect(BUSTER_TAPE_DISCARDED(cc), 0))
            {
                tape_cc_bail_warning(cc, "a comma's left operand without an effect (-Wunused-value)");
            }
            cc->last = 0;
        }
        tape_cc_discard(cc, cc->vtop);
        cc->vtop -= 1;
        state = s->declaring != 0 ? tape_cc_stmt_expr_statements(cc, true) : TAPE_EXPR_OPERAND;
    }
    return state;
}

// The `)` of a statement expression's if, do or while condition, of a for's step, or of typeof's operand.
static __attribute__((noinline, cold)) TapeExprState tape_cc_stmt_expr_close(TapeCC* cc, uint32_t frame)
{
    TapeStmtExpr* const s = cc->stmt_exprs + cc->stmt_expr_count - 1u;
    TapeValue* const v = cc->vtop;
    TapeExprState state = TAPE_EXPR_END;
    cc->otop -= 1;
    if (frame == TAPE_KW_FOR)
    {
        // A for's step (c_tape_stmt_loops.c), its frame the operator record just above the top; the body follows.
        tape_cc_stmt_loop_step_end(cc, cc->otop + 1);
        state = tape_cc_stmt_expr_statements(cc, false);
    }
    else if (frame == TAPE_KW_TYPEOF)
    {
        // The operand's type is the declaration's; its declarators follow.
        s->spec_type = v->type;
#if BUSTER_TAPE_DWARF
        s->spec_dtype = v->type;
#endif
        s->typedef_names = 0;
        tape_cc_discard(cc, v);
        cc->vtop -= 1;
        tape_cc_dead_leave(cc);
        state = tape_cc_stmt_expr_statements(cc, true);
    }
    else
    {
        if (__builtin_expect(BUSTER_TAPE_CONDITION_QUESTIONED(cc), 0))
        {
            tape_cc_bail_warning(cc, BUSTER_TAPE_CONDITION_QUESTIONED_REASON);
        }
        BUSTER_TAPE_WALL_TRUTH(cc, cc->last);
        const uint32_t cls = tape_cc_decay_truth(cc, v);
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR))
        {
            tape_cc_bail(cc, "a condition of a type that isn't scalar");
        }
        else
        {
            tape_cc_to_flags(cc, v, cls);
            if (frame == TAPE_KW_IF)
            {
                const uint32_t constant = BUSTER_TAPE_CONDITION_CONSTANT(v);
                const uint32_t chain = tape_cc_flags_branch_false(cc, v);
                cc->vtop -= 1;
                s->controls[s->control_count] = (TapeStmtControl){ .kind = TAPE_SC_IF_THEN, .chain = chain,
                                                                   .reach = (uint16_t)(cc->unreachable | (constant << BUSTER_TAPE_REACH_CONDITION_SHIFT)) };
                cc->unreachable |= (uint32_t)(constant == BUSTER_TAPE_CONDITION_FALSE);
                s->control_count += 1;
                state = tape_cc_stmt_expr_statements(cc, false);
            }
            else if (frame == TAPE_KW_WHILE)
            {
                // A while's condition (c_tape_stmt_loops.c): its body follows.
                TapeStmtControl* const c = s->controls + s->control_count - 1u;
                c->kind = TAPE_SC_WHILE_BODY;
                tape_cc_stmt_loop_test(cc, c, v);
                state = tape_cc_stmt_expr_statements(cc, false);
            }
            else
            {
                // do's condition: back to its body's start where true; the statement ends at its `;`.
                TapeStmtControl* const c = s->controls + s->control_count - 1u;
                const uint32_t chain = tape_cc_flags_branch_true(cc, v);
                tape_cc_patch_chain(cc, chain, c->top);
                tape_cc_stmt_loop_do_end(cc, c);
                cc->vtop -= 1;
                s->control_count -= 1;
                tape_cc_expect(cc, TAPE_SEMI, "expected ; after a do statement");
                state = tape_cc_stmt_expr_completed(cc);
                if (state == TAPE_EXPR_END && cc->bail == NULL)
                {
                    state = tape_cc_stmt_expr_statements(cc, false);
                }
            }
        }
    }
    return state;
}

// typeof of an expression or a type name, and __auto_type (#4249).
#include "buster/compiler/c_tape_typeof.c"

// Homes (#3820): their registers in the order declarations take them, and the classes a home's register holds.
static const uint8_t tape_home_registers[8] = { TAPE_RBX, 12, 13, 14, 15, 0, 0, 0 };
#define BUSTER_TAPE_CLASSES_HOME (BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U32) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_I64) | \
                                  BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_U64) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_PTR))

// The register the object `name` declares is a home of, or 0 for a slot of the frame: the census chose the name, the
// declaration lets a register hold it (`allowed`: its class one of BUSTER_TAPE_CLASSES_HOME, not volatile, no
// alignment past its size, no asm label), and no declaration in scope holds that register now (home_held: a block's
// declaration of a parameter's or an outer block's name, however many scopes between them declare it again, keeps a
// slot of the frame). The census's slot keeps the register the name's first such declaration took; the scope that
// declared it gives it back when it closes (tape_cc_scope_close). Without a branch: each declaration comes here; and a
// macro, which the compile's count (G2) doesn't count as a call. `home` is set to the register or 0.
// Whether an object of class `cls` and type `type` may be a home: a register holds its class, and it isn't volatile.
#define BUSTER_TAPE_HOME_ALLOWED(cls, type) (((BUSTER_TAPE_CLASSES_HOME >> (cls)) & 1u) & (uint32_t)((BUSTER_TAPE_OWN_QUALIFIERS(type) & BUSTER_TAPE_QUALIFIER_VOLATILE) == 0))

#define BUSTER_TAPE_HOME_TAKE(cc, name, allowed, home) \
    do \
    { \
        const __m128i ids_ = _mm_loadu_si128((const __m128i*)(cc)->home_ids); \
        const uint32_t hits_ = ((uint32_t)_mm_cmpeq_epi32_mask(ids_, _mm_set1_epi32((int32_t)(name))) | ((uint32_t)((cc)->home_ids[4] == (name)) << 4)) & ((1u << (cc)->home_count) - 1u); \
        (home) = 0; \
        if (__builtin_expect(hits_ != 0, 0)) \
        { \
            const uint32_t slot_ = (uint32_t)__builtin_ctz(hits_); \
            const uint32_t qualifies_ = (allowed); \
            const uint32_t had_ = (cc)->home_regs[slot_]; \
            const uint32_t fresh_ = qualifies_ & (uint32_t)(had_ == 0); \
            /* A slot that doesn't qualify isn't fresh: it keeps what it had. */ \
            const uint32_t reg_ = had_ | (tape_home_registers[(cc)->home_used] & (0u - fresh_)); \
            (cc)->home_regs[slot_] = (uint8_t)reg_; \
            (cc)->home_used += fresh_; \
            const uint32_t take_ = qualifies_ & ((((cc)->home_held >> reg_) & 1u) ^ 1u); \
            (cc)->home_held |= take_ << reg_; \
            (home) = reg_ & (0u - take_); \
        } \
    } while (0)

// A declaration as an if's, an else's, a loop's or a switch's body, `if (c) int x = 1;`: clang's "expected
// expression", where the path would declare the name in the enclosing block (#4710). A statement attribute's list
// (fallthrough, musttail) starts a statement; any other attribute list there leaves, wider.
static __attribute__((noinline, cold)) void tape_cc_substatement_declaration(TapeCC* cc, uint32_t kind)
{
    bool declaration = kind != TAPE_KW_EXTENSION && kind != TAPE_KW_ATTRIBUTE && !(kind == TAPE_IDENT && tape_cc_peek(cc, 1) == TAPE_COLON);
    if (kind == TAPE_KW_EXTENSION)
    {
        declaration = tape_cc_starts_type_at(cc, 1) || (tape_cc_peek(cc, 1) >= TAPE_KW_TYPEDEF && tape_cc_peek(cc, 1) <= TAPE_KW_STATIC_ASSERT);
    }
    else if (kind == TAPE_KW_ATTRIBUTE)
    {
        const bool named = tape_cc_peek(cc, 1) == TAPE_LPAREN && tape_cc_peek(cc, 2) == TAPE_LPAREN && tape_cc_peek(cc, 3) == TAPE_IDENT;
        const uint32_t action = named ? tape_cc_attr_action(cc, cc->data[cc->pos + 3u]) : UINT32_MAX;
        declaration = action != TAPE_ATTRIBUTE_FALLTHROUGH && action != TAPE_ATTRIBUTE_MUSTTAIL;
    }
    if (declaration)
    {
        tape_cc_bail(cc, "a declaration as an if's, an else's, a loop's or a switch's body");
    }
}

// The first token of an if's, an else's, a loop's or a switch's body: a declaration's keyword or a typedef's name
// (not as a label's, which the cold path tells) leaves (#4710). One test, without a branch before it, where the
// statement is a common one: a token that isn't a name reads the binding of identifier 0, the floating-point pragmas'
// slot (BUSTER_TAPE_FP_SLOT), whose kind is always none.
static inline void tape_cc_substatement(TapeCC* cc)
{
    const uint32_t kind = tape_cc_peek(cc, 0);
    const uint32_t name = cc->data[cc->pos] & (0u - (uint32_t)(kind == TAPE_IDENT));
    const uint32_t declares = (uint32_t)(kind - TAPE_KW_VOID <= (uint32_t)(TAPE_KW_ALIGNAS - TAPE_KW_VOID)) | (uint32_t)(kind == TAPE_KW_STATIC_ASSERT) | (uint32_t)(kind == TAPE_KW_EXTENSION) |
                              (uint32_t)(kind == TAPE_KW_ATTRIBUTE) | (uint32_t)(cc->bindings[name].kind == TAPE_VALUE_TYPEDEF);
    if (__builtin_expect(declares != 0, 0))
    {
        tape_cc_substatement_declaration(cc, kind);
    }
}

// An automatic object declared where its name is a local already (#3820): one of the same scope is clang's
// redefinition. The innermost control is the scope's (a block's, a for's, the function's, whose body's outermost
// block holds its parameters too): its object slot or the slot that holds its address comes after the scope began.

static __attribute__((noinline, cold)) void tape_cc_local_again(TapeCC* cc, uint32_t name)
{
    const TapeValue* const binding = cc->bindings + name;
    const int32_t slot = binding->kind == TAPE_VALUE_IND_SLOT ? (int32_t)binding->sym : binding->disp;
    const bool function_scope = cc->control_count == 0 || cc->controls[cc->control_count - 1u].kind == TAPE_CONTROL_FUNCTION;
    if (function_scope || slot < -(int32_t)cc->controls[cc->control_count - 1u].locals_mark)
    {
        tape_cc_bail(cc, "a name declared twice in one scope (clang's redefinition)");
    }
}

// A function's static object's symbol: local, named after the object and a number the unit's others don't have.
// 0, with the path left, when the table is full.
static uint32_t tape_cc_local_static_symbol(TapeCC* cc, uint32_t name, uint32_t type)
{
    BUSTER_TAPE_STREAM_REFUSE(cc, "a function's static object");
    // A modifiable one in a C99 inline definition (its body's symbol marked, tape_cc_inline_definition):
    // -Wstatic-local-in-inline (#3820), a warning -w turns off. A pointer's own const isn't told from its target's: such
    // a one leaves too.
    if (__builtin_expect((cc->compiled->syms[cc->pending_sym].flags & BUSTER_TAPE_SYM_TENTATIVE) != 0, 0) && !cc->request->quiet &&
        !((type & BUSTER_TAPE_TYPE_DEPTH) == 0 && tape_cc_const_base(cc, type)))
    {
        tape_cc_bail(cc, "a modifiable static object in an inline definition (-Wstatic-local-in-inline)");
    }
    if (cc->local_static_count < BUSTER_TAPE_LOCAL_STATICS)
    {
        cc->local_statics[2u * cc->local_static_count] = cc->pending_name;
        cc->local_statics[2u * cc->local_static_count + 1u] = name;
    }
    cc->local_static_count += 1;
    if (__builtin_expect(cc->dotted_label_count != 0, 0))
    {
        tape_cc_static_label_check(cc, 0, cc->pending_name, name);
    }
    char unique[96];
    const char* const text = tape_ident_text(cc->tape->names, name);
    uint32_t length = tape_ident_length(cc->tape->names, name);
    if (length > 64u)
    {
        length = 64;
    }
    memcpy(unique, text, length);
    unique[length++] = '.';
    uint32_t number = cc->static_counter++;
    char digits[12];
    uint32_t digit_count = 0;
    do
    {
        digits[digit_count++] = (char)('0' + number % 10u);
        number /= 10u;
    } while (number != 0);
    while (digit_count != 0)
    {
        unique[length++] = digits[--digit_count];
    }
    const uint32_t sym = tape_object_symbol(cc->compiled, 0, type, BUSTER_TAPE_SYM_STATIC);
    if (sym == 0)
    {
        tape_cc_bail(cc, "the symbol table is full");
    }
    else
    {
        cc->compiled->syms[sym].name = tape_object_name(cc->compiled, unique, length);
    }
    return sym;
}

// A thread-local object defined: .tdata with its initializer, .tbss without one.
static void tape_cc_define_thread(TapeCC* cc, uint32_t sym, uint32_t type, bool initialized, uint32_t wanted_align)
{
    TapeCompiled* const compiled = cc->compiled;
    const uint32_t cls = tape_cc_class(cc, type);
    if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_F80 || tape_class_in(cls, BUSTER_TAPE_CLASSES_COMPLEX) || cls == TAPE_CLASS_FUNCTION || cls == TAPE_CLASS_VOID || !tape_cc_type_complete(cc, type) ||
        (cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0))
    {
        tape_cc_bail(cc, "a thread-local object of a type the path doesn't lay out");
    }
    else if ((compiled->syms[sym].flags & BUSTER_TAPE_SYM_DEFINED) != 0)
    {
        tape_cc_bail(cc, "an object defined twice");
    }
    else
    {
        const uint32_t size = tape_cc_size(cc, type);
        const uint32_t align = tape_cc_object_align(cc, type, cls, size, wanted_align);
        const uint32_t section = initialized ? TAPE_SECTION_TDATA : TAPE_SECTION_TBSS;
        const uint64_t at = tape_object_reserve(compiled, section, initialized ? 0u : size, align);
        if (at != UINT64_MAX)
        {
            uint32_t final_size = size;
            if (initialized)
            {
                TapeInitTarget target = { .is_static = true, .movable = false, .section = section, .offset = at, .size = 0 };
                (void)tape_cc_static_bytes(cc, &target, size);
                tape_cc_initializer(cc, &target, type, NULL);
                // (A struct whose flexible array member the initializer gave elements is as long as they are, #4699.)
                final_size = cls == TAPE_CLASS_RECORD ? tape_cc_flexible_object_size(cc, type, target.size) : size;
                (void)tape_cc_static_bytes(cc, &target, final_size);
            }
            TapeObjSym* const symbol = compiled->syms + sym;
            symbol->section = (uint8_t)section;
            symbol->value = at;
            symbol->size = final_size;
            symbol->type = type;
            symbol->flags |= BUSTER_TAPE_SYM_DEFINED;
        }
    }
}

// A library function's builtin prototype as the path reads clang's descriptor of it (#4383): tape_cc_library_type's
// answer, and tape_cc_library_declaration's of the whole prototype.
typedef enum TapeLibraryRead
{
    TAPE_LIBRARY_READ,      // the types' handles
    TAPE_LIBRARY_MISSING,   // a FILE, jmp_buf, sigjmp_buf or ucontext_t that the unit hasn't declared at file scope
    TAPE_LIBRARY_UNREAD,    // a letter or a type the path doesn't read
} TapeLibraryRead;

// The most types of a prototype the path reads: the result and seven parameters (the C library's rows have at most five).
#define BUSTER_TAPE_LIBRARY_TYPES 8u

static TapeValue tape_cc_file_scope_binding(const TapeCC* cc, uint32_t id);

// The handle of the file-scope typedef of the name `id` (FILE and its kin, which a library prototype names, interned
// at the generator's start: a piped front grows the table on its own thread, #3743), with `*read` TAPE_LIBRARY_MISSING
// where the unit hasn't declared one there yet. In a block the name may be a block's own typedef, which clang's builtin
// doesn't take: there a declaration's is unread, and a builtin's call (`file_scope`, #4253) reads the file scope's
// binding under the blocks' (tape_cc_file_scope_binding). (A handle of 0 is void's, not a missing type's.)
static uint32_t tape_cc_library_typedef(const TapeCC* cc, uint32_t id, bool file_scope, TapeLibraryRead* read)
{
    const TapeValue binding = file_scope ? tape_cc_file_scope_binding(cc, id) : cc->bindings[id];
    const bool bound = binding.kind == TAPE_VALUE_TYPEDEF;
    *read = cc->scope_depth != 0 && !file_scope ? TAPE_LIBRARY_UNREAD : bound ? TAPE_LIBRARY_READ : TAPE_LIBRARY_MISSING;
    return bound ? binding.type : 0u;
}

// One type of a library prototype's descriptor at `text[*at]`, as clang's DecodeTypeFromStr reads the letters of the C
// library's rows (LP64: z is unsigned long, w is wchar_t's int and p is pid_t's int): its handle, a parameter's adjusted
// (an array's to a pointer to its element), and `*read` set where it isn't one. Of the qualifiers, a handle keeps const
// and volatile; restrict is read as a parameter's own (its pointer's last), which compatibility ignores, and elsewhere
// is unread.
static uint32_t tape_cc_library_type(const TapeCC* cc, const char* text, uint32_t length, uint32_t* at, bool parameter, bool file_scope, TapeLibraryRead* read)
{
    uint32_t longs = 0;
    char sign = 0;
    bool complex_prefix = false;
    uint32_t i = *at;
    while (i < length && (text[i] == 'L' || text[i] == 'U' || text[i] == 'S' || text[i] == 'X'))
    {
        if (text[i] == 'X')
        {
            complex_prefix = true;
        }
        else if (text[i] == 'L')
        {
            longs += 1;
        }
        else
        {
            sign = text[i];
        }
        i += 1;
    }
    const char letter = i < length ? text[i] : 0;
    const bool plain = longs == 0 && sign == 0;
    uint32_t type = BUSTER_TAPE_T_UNSUPPORTED;
    bool valid = true;
    TapeLibraryRead named = TAPE_LIBRARY_READ;
    switch (letter)
    {
        case 'v': type = BUSTER_TAPE_T_VOID; valid = plain && !complex_prefix; break;
        case 'b': type = BUSTER_TAPE_T_BOOL; valid = plain && !complex_prefix; break;
        case 'c': type = BUSTER_TAPE_TYPE(sign == 'U' ? TAPE_BASIC_UCHAR : sign == 'S' ? TAPE_BASIC_SCHAR : TAPE_BASIC_CHAR); valid = longs == 0 && !complex_prefix; break;
        case 's': type = BUSTER_TAPE_TYPE(sign == 'U' ? TAPE_BASIC_USHORT : TAPE_BASIC_SHORT); valid = longs == 0 && !complex_prefix; break;
        case 'i':
            type = longs == 0 ? (sign == 'U' ? BUSTER_TAPE_T_UINT : BUSTER_TAPE_T_INT) : longs == 1 ? (sign == 'U' ? BUSTER_TAPE_T_ULONG : BUSTER_TAPE_T_LONG) :
                                                                                      (sign == 'U' ? BUSTER_TAPE_T_ULLONG : BUSTER_TAPE_T_LLONG);
            valid = longs <= 2u && !complex_prefix;
            break;
        case 'f': type = complex_prefix ? BUSTER_TAPE_T_CFLOAT : BUSTER_TAPE_T_FLOAT; valid = plain; break;
        case 'd':
            type = complex_prefix ? (longs == 0 ? BUSTER_TAPE_T_CDOUBLE : BUSTER_TAPE_T_CLDOUBLE) : (longs == 0 ? BUSTER_TAPE_T_DOUBLE : BUSTER_TAPE_T_LDOUBLE);
            valid = longs <= 1u && sign == 0;
            break;
        case 'z': type = BUSTER_TAPE_T_ULONG; valid = plain && !complex_prefix; break;
        case 'w': type = BUSTER_TAPE_T_INT; valid = plain && !complex_prefix; break;
        case 'p': type = BUSTER_TAPE_T_INT; valid = plain && !complex_prefix; break;
        case 'a': type = BUSTER_TAPE_T_VA_LIST; valid = plain && !complex_prefix; break;
        case 'P': type = tape_cc_library_typedef(cc, cc->id_file, file_scope, &named); valid = plain && !complex_prefix; break;
        case 'J':
            type = tape_cc_library_typedef(cc, sign == 'S' ? cc->id_sigjmp_buf : cc->id_jmp_buf, file_scope, &named);
            valid = longs == 0 && sign != 'U' && !complex_prefix;
            break;
        case 'K': type = tape_cc_library_typedef(cc, cc->id_ucontext_t, file_scope, &named); valid = plain && !complex_prefix; break;
        default: valid = false; break;
    }
    // (A typedef the unit hasn't declared is a missing type; one in a block is unread.)
    *read = !valid ? TAPE_LIBRARY_UNREAD : named;
    i += 1;
    while (*read == TAPE_LIBRARY_READ && i < length && (text[i] == '*' || text[i] == 'C' || text[i] == 'D' || text[i] == 'R'))
    {
        const char suffix = text[i];
        if (suffix == '*')
        {
            *read = (type & BUSTER_TAPE_TYPE_DEPTH) == BUSTER_TAPE_TYPE_DEPTH ? TAPE_LIBRARY_UNREAD : TAPE_LIBRARY_READ;
            type += 1u;
        }
        else if (suffix == 'R')
        {
            *read = parameter && (type & BUSTER_TAPE_TYPE_DEPTH) != 0 && (i + 1u == length || (text[i + 1u] != '*' && text[i + 1u] != 'C' && text[i + 1u] != 'D'))
                        ? TAPE_LIBRARY_READ : TAPE_LIBRARY_UNREAD;
        }
        else
        {
            const uint32_t bits = tape_cc_qualifier_bits(type, suffix == 'C' ? BUSTER_TAPE_QUALIFIER_CONST : BUSTER_TAPE_QUALIFIER_VOLATILE);
            *read = (bits & ~BUSTER_TAPE_TYPE_QUALIFIERS) != 0 ? TAPE_LIBRARY_UNREAD : TAPE_LIBRARY_READ;
            type |= bits & BUSTER_TAPE_TYPE_QUALIFIERS;
        }
        i += 1;
    }
    if (*read == TAPE_LIBRARY_READ && parameter && (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_ARRAY)
    {
        // An array parameter is a pointer to its element (jmp_buf's, va_list's), as the path adjusts a declared one.
        const uint32_t element = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner | tape_cc_qualifier_bits(cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner, tape_cc_own_qualifiers(type));
        *read = (element & BUSTER_TAPE_TYPE_DEPTH) == BUSTER_TAPE_TYPE_DEPTH ? TAPE_LIBRARY_UNREAD : TAPE_LIBRARY_READ;
        type = element + 1u;
    }
    // (A parameter of type void alone would be no parameter: no row has one.)
    *read = *read == TAPE_LIBRARY_READ && parameter && type == BUSTER_TAPE_T_VOID ? TAPE_LIBRARY_UNREAD : *read;
    *at = i;
    return type;
}

// Whether the function type `type`, a declaration's, is compatible with a library prototype's (`types`: its result and
// `count - 1` parameters, `variadic` after them), as C's rules and clang's have it: a prototype's parameters each
// compatible (a parameter's own qualifiers don't count), as many and as variadic; a declaration without one (before
// C23, whose `()` is a prototype of none) compatible where the prototype isn't variadic and the default argument
// promotions change none of its parameters' types.
static bool tape_cc_library_compatible(const TapeCC* cc, uint32_t type, const uint32_t* types, uint32_t count, bool variadic)
{
    const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const bool unprototyped = (function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 && !cc->request->c23;
    bool compatible = (type & BUSTER_TAPE_TYPE_DECORATION) == 0 && function->kind == TAPE_TYPE_FUNCTION && tape_cc_types_compatible(cc, function->inner, types[0]);
    if (unprototyped)
    {
        compatible = compatible && !variadic;
        for (uint32_t i = 1; i < count && compatible; i += 1)
        {
            const uint32_t basic = (types[i] & BUSTER_TAPE_TYPE_DEPTH) == 0 ? types[i] >> BUSTER_TAPE_TYPE_SHIFT : TAPE_BASIC_COUNT;
            compatible = basic != TAPE_BASIC_BOOL && basic != TAPE_BASIC_CHAR && basic != TAPE_BASIC_SCHAR && basic != TAPE_BASIC_UCHAR &&
                         basic != TAPE_BASIC_SHORT && basic != TAPE_BASIC_USHORT && basic != TAPE_BASIC_FLOAT;
        }
    }
    else
    {
        compatible = compatible && function->count == count - 1u && ((function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0) == variadic;
        for (uint32_t i = 0; i < function->count && compatible; i += 1)
        {
            compatible = tape_cc_types_compatible(cc, tape_cc_unqualified(cc->params[function->first + i]), tape_cc_unqualified(types[i + 1u]));
        }
    }
    return compatible;
}

// A library prototype's descriptor (`length` bytes) read into `types`, its result and then its parameters (`*count` of
// them in all), and whether it is variadic; its typedefs the file scope's with `file_scope` (tape_cc_library_typedef).
// A library builtin's (tape_cc_builtin_library); a declaration's check reads its own, in its loop, as the compile's
// count holds that check to its own.
static TapeLibraryRead tape_cc_library_prototype(const TapeCC* cc, const char* descriptor, uint32_t length, bool file_scope, uint32_t* types, uint32_t* count, bool* variadic)
{
    uint32_t n = 0;
    uint32_t at = 0;
    TapeLibraryRead read = TAPE_LIBRARY_READ;
    while (read == TAPE_LIBRARY_READ && at < length && descriptor[at] != '.')
    {
        const uint32_t decoded = tape_cc_library_type(cc, descriptor, length, &at, n != 0, file_scope, &read);
        read = read == TAPE_LIBRARY_READ && n == BUSTER_TAPE_LIBRARY_TYPES ? TAPE_LIBRARY_UNREAD : read;
        types[n < BUSTER_TAPE_LIBRARY_TYPES ? n : 0u] = decoded;
        n += 1;
    }
    *variadic = at < length && descriptor[at] == '.';
    // (`v.`, a variadic function of no parameters, has no prototype before C23: no C library row is one.)
    read = read == TAPE_LIBRARY_READ && ((*variadic && (at + 1u != length || n == 1u)) || n == 0u) ? TAPE_LIBRARY_UNREAD : read;
    *count = n;
    return read;
}

// A first declaration with external linkage (at file scope, or in a block a function's or an extern object's) named
// `name`, of type `type` and class `cls`, that the full pipeline checks against the library (#4383): a variable named
// main is clang's -Wmain, unless freestanding; and where the name is a library function that clang makes a builtin of
// the unit (CTapeRequest.library_prototype), a function of a type its prototype doesn't accept is clang's
// -Wincompatible-library-redeclaration, and an object its "redefinition as different kind of symbol". clang declares no
// builtin where the row has no type, or names a type the unit hasn't declared at file scope yet and lets that go (T):
// those declarations go on. One whose row names such a type without letting it go is clang's -Wbuiltin-requires-header,
// which the full pipeline gives too (#4426), and one the path can't read leaves too. Under -w only the error leaves (an object, of a row read or not): the
// warnings are off, and the declaration goes on with its own type, as the full pipeline's does. Whether it left.
// Whether a name is `_mm_...` or `__rdtsc`, which may be one of the target's library builtins (tape_cc_leaf_declared): a
// binding and its errors, which -w keeps.
static inline bool tape_cc_leaf_candidate(const TapeCC* cc, uint32_t name)
{
    const char* const text = tape_ident_text(cc->tape->names, name);
    return tape_ident_length(cc->tape->names, name) >= 7u && (memcmp(text, "_mm_", 4) == 0 || memcmp(text, "__rdtsc", 7) == 0);
}

// Whether a name is spelled `__builtin_...` (tape_cc_builtin_declared asks the rest): one length test and one compare
// of its first bytes, on a first declaration's name with external linkage (tape_cc_library_declaration).
static inline bool tape_cc_builtin_spelled(const TapeCC* cc, uint32_t name)
{
    return tape_ident_length(cc->tape->names, name) > 10u && memcmp(tape_ident_text(cc->tape->names, name), "__builtin_", 10) == 0;
}

// A declaration with linkage of a name spelled `__builtin_...` that clang knows as a builtin (the driver's
// __has_builtin, as clang's): it leaves (#4721), as clang's "conflicting types", "definition of builtin function",
// "cannot redeclare builtin function" or "redefinition as different kind of symbol" (wider: a prototype clang finds the
// builtin's), -w or not. A builtin is no symbol of the unit, so its name's first declaration is the one asked. Whether
// it left.
static __attribute__((noinline, cold)) bool tape_cc_builtin_declared(TapeCC* cc, uint32_t name)
{
    const CTapeRequest* const request = cc->request;
    const bool builtin = request != NULL && request->feature_query != NULL &&
                         request->feature_query(request->feature_context, C_TAPE_QUERY_HAS_BUILTIN, (const uint8_t*)tape_ident_text(cc->tape->names, name), tape_ident_length(cc->tape->names, name)) != 0;
    if (builtin)
    {
        tape_cc_bail(cc, "a declaration of a builtin function's name");
    }
    return builtin;
}

static __attribute__((noinline)) bool tape_cc_library_declaration(TapeCC* cc, uint32_t name, uint32_t type, uint32_t cls)
{
    const CTapeRequest* const request = cc->request;
    const bool function = cls == TAPE_CLASS_FUNCTION;
    uint32_t length = 0;
    bool unchecked = false;
    const char* const text = tape_ident_text(cc->tape->names, name);
    const uint32_t text_length = tape_ident_length(cc->tape->names, name);
    // (`_mm_...` and `__rdtsc` may be one of the target's library builtins, bound and not declared: tape_cc_leaf_declared.
    // That binding and its errors stand under -w too.)
    if (__builtin_expect(tape_cc_leaf_candidate(cc, name), 0) && tape_cc_leaf_declared(cc, name, type, function))
    {
        return true;
    }
    if (__builtin_expect(tape_cc_builtin_spelled(cc, name), 0) && tape_cc_builtin_declared(cc, name))
    {
        return true;
    }
    const bool quiet_fn = request != NULL && request->quiet && function;
    const char* const descriptor = quiet_fn || name == cc->id_main || request == NULL || request->library_prototype == NULL ? NULL :
                                   request->library_prototype(request->feature_context, (const uint8_t*)text, text_length, &length, &unchecked, false);
    const bool hosted = request == NULL || !request->freestanding;
    const char* reason = name == cc->id_main && !function && hosted ? "a variable named main with external linkage (-Wmain)" : NULL;
    // An object of a library function's name is clang's error, which -w keeps (and one whose row the path doesn't read
    // may be); the rest are warnings, which -w turns off, and the unit stays then, as tape_cc_bail_warning's do.
    bool error = false;
    if (descriptor != NULL && length != 0)
    {
        uint32_t types[BUSTER_TAPE_LIBRARY_TYPES];
        uint32_t count = 0;
        uint32_t at = 0;
        TapeLibraryRead read = TAPE_LIBRARY_READ;
        while (read == TAPE_LIBRARY_READ && at < length && descriptor[at] != '.')
        {
            const uint32_t decoded = tape_cc_library_type(cc, descriptor, length, &at, count != 0, false, &read);
            read = read == TAPE_LIBRARY_READ && count == BUSTER_TAPE_LIBRARY_TYPES ? TAPE_LIBRARY_UNREAD : read;
            types[count < BUSTER_TAPE_LIBRARY_TYPES ? count : 0u] = decoded;
            count += 1;
        }
        const bool variadic = at < length && descriptor[at] == '.';
        // (`v.`, a variadic function of no parameters, has no prototype before C23: no C library row is one.)
        read = read == TAPE_LIBRARY_READ && ((variadic && (at + 1u != length || count == 1u)) || count == 0u) ? TAPE_LIBRARY_UNREAD : read;
        if (read == TAPE_LIBRARY_MISSING && !unchecked)
        {
            reason = "a declaration of a library function whose prototype names a type the unit hasn't declared (-Wbuiltin-requires-header)";
        }
        else if (read == TAPE_LIBRARY_UNREAD)
        {
            reason = "a declaration of a library function whose builtin prototype the path doesn't read";
            error = !function;
        }
        else if (read == TAPE_LIBRARY_READ && !function)
        {
            reason = "an object named as a library function (redefinition as different kind of symbol)";
            error = true;
        }
        else if (read == TAPE_LIBRARY_READ && !tape_cc_library_compatible(cc, type, types, count, variadic))
        {
            reason = "a declaration of a library function incompatible with its builtin prototype (-Wincompatible-library-redeclaration)";
        }
    }
    const bool left = reason != NULL && (error || request == NULL || !request->quiet);
    if (left)
    {
        tape_cc_bail(cc, reason);
    }
    return left;
}

// `__builtin_X` of a library function X, a name no declaration binds (tape_cc_builtin_late, #4253): the symbol its calls
// reach, X's, or 0 where the path doesn't take it. Clang's builtin has X's prototype and its call is X's, checked as X's
// (the format, -Wfortify-source, -Wabsolute-value, a memset's zero size) and made as a call of X where it isn't folded.
// The name's row must be one the path reads (a FILE the unit hasn't declared leaves, as -Wbuiltin-requires-header's
// does), and X a library builtin's name (kept under -fno-builtin and -fno-builtin-X, #4251: an explicit builtin
// stays one). An earlier declaration of X gives its symbol, which
// must be an external function compatible with the prototype; else the symbol is made with the prototype's type, under
// the builtin's identifier and X's name (TapeObjSym.name), and a later declaration of X leaves
// (tape_cc_library_builtin_declared). Those whose builtin isn't a plain call of X leave: the returns-twice
// functions' (setjmp, vfork, getcontext) and longjmp's are other builtins' (__builtin_setjmp's buffer
// is five words); alloca's is the frame's (tape_cc_builtin_alloca). So do the comparisons, which clang folds
// where it can read their operands (a literal, a const
// array's initializer) to -1, 0 or 1, where the library's result is any value of its sign.
static __attribute__((noinline, cold)) uint32_t tape_cc_builtin_library(TapeCC* cc, uint32_t ident)
{
    static const char* const refused[] = { "setjmp", "_setjmp", "sigsetjmp", "savectx", "vfork", "getcontext", "longjmp", "_longjmp",
                                           "siglongjmp", "strcmp", "strncmp", "memcmp", "bcmp", "wcscmp", "wcsncmp", "wmemcmp" };
    const TapeIdents* const names = cc->tape->names;
    const char* const text = tape_ident_text(names, ident);
    const uint32_t length = tape_ident_length(names, ident);
    const CTapeRequest* const request = cc->request;
    bool candidate = length > 10u && memcmp(text, "__builtin_", 10) == 0 && request != NULL && request->library_prototype != NULL &&
                     cc->library_builtin_count < sizeof(cc->library_builtins) / sizeof(cc->library_builtins[0]);
    const char* const name = text + 10;
    const uint32_t name_length = length - 10u;
    for (uint32_t i = 0; candidate && i < sizeof(refused) / sizeof(refused[0]); i += 1)
    {
        candidate = strlen(refused[i]) != name_length || memcmp(refused[i], name, name_length) != 0;
    }
    // (Clang's library builtins don't all have a `__builtin_` spelling: `__builtin_exit` and `__builtin_isalpha` are
    // its "use of unknown builtin", #4721. The driver's __has_builtin answers as clang's does.)
    candidate = candidate && request->feature_query != NULL && request->feature_query(request->feature_context, C_TAPE_QUERY_HAS_BUILTIN, (const uint8_t*)text, length) != 0;
    uint32_t descriptor_length = 0;
    bool unchecked = false;
    const char* const descriptor = candidate ? request->library_prototype(request->feature_context, (const uint8_t*)name, name_length, &descriptor_length, &unchecked, true) : NULL;
    uint32_t sym = 0;
    uint32_t types[BUSTER_TAPE_LIBRARY_TYPES];
    uint32_t count = 0;
    bool variadic = false;
    if (descriptor != NULL && descriptor_length != 0 && tape_cc_library_prototype(cc, descriptor, descriptor_length, true, types, &count, &variadic) == TAPE_LIBRARY_READ)
    {
        TapeCompiled* const compiled = cc->compiled;
        uint32_t existing = 0;
        for (uint32_t k = 1; k < compiled->sym_count && existing == 0; k += 1)
        {
            const TapeObjSym* const symbol = compiled->syms + k;
            const bool named = symbol->ident != 0 && symbol->name == 0 && tape_ident_length(names, symbol->ident) == name_length &&
                               memcmp(tape_ident_text(names, symbol->ident), name, name_length) == 0;
            existing = named ? k : 0u;
        }
        if (existing != 0)
        {
            // (Not a static function's, nor an object's: clang's call is the external X's. Nor one without a prototype,
            // whose calls promote their arguments where the builtin's convert them.)
            const TapeObjSym* const symbol = compiled->syms + existing;
            const bool external = (symbol->flags & (BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_STATIC)) == BUSTER_TAPE_SYM_FUNCTION;
            const bool function = tape_cc_class(cc, symbol->type) == TAPE_CLASS_FUNCTION && (symbol->type & BUSTER_TAPE_TYPE_DECORATION) == 0 &&
                                  (cc->types[symbol->type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_OLD_STYLE) == 0;
            sym = external && function && tape_cc_library_compatible(cc, symbol->type, types, count, variadic) ? existing : 0u;
        }
        else if (cc->param_count + count - 1u <= cc->param_capacity)
        {
            const uint32_t first = cc->param_count;
            memcpy(cc->params + first, types + 1, (uint64_t)(count - 1u) * 4u);
            cc->param_count += count - 1u;
            const uint32_t type = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_FUNCTION, .flags = (uint8_t)((variadic ? BUSTER_TAPE_TYPE_VARIADIC : 0u) | BUSTER_TAPE_TYPE_COMPLETE),
                                                                   .abi = BUSTER_TAPE_ABI_MEMORY, .size = 1, .align = 1, .inner = types[0], .count = count - 1u, .first = first },
                                                   TAPE_CLASS_FUNCTION);
            const uint32_t offset = tape_object_name(compiled, name, name_length);
            sym = cc->bail == NULL && offset != 0 ? tape_object_symbol(compiled, ident, type, BUSTER_TAPE_SYM_FUNCTION) : 0u;
            if (sym != 0)
            {
                compiled->syms[sym].name = offset;
            }
        }
        if (sym != 0)
        {
            cc->library_builtins[cc->library_builtin_count] = sym;
            cc->library_builtin_count += 1;
            cc->symbol_hooks |= BUSTER_TAPE_HOOK_PRAGMAS;
        }
    }
    return sym;
}

// The first declaration of `name` in a unit with library builtins (tape_cc_declared_first): a library function whose
// builtin's symbol was made before it leaves, as two symbols would spell one name.
static __attribute__((noinline, cold)) void tape_cc_library_builtin_declared(TapeCC* cc, uint32_t name)
{
    const TapeIdents* const names = cc->tape->names;
    const TapeCompiled* const compiled = cc->compiled;
    for (uint32_t i = 0; i < cc->library_builtin_count; i += 1)
    {
        const TapeObjSym* const symbol = compiled->syms + cc->library_builtins[i];
        const char* const spelled = (const char*)compiled->names + symbol->name;
        if (symbol->name != 0 && strlen(spelled) == tape_ident_length(names, name) && memcmp(spelled, tape_ident_text(names, name), strlen(spelled)) == 0)
        {
            tape_cc_bail(cc, "a library function declared after its builtin's call");
        }
    }
}

// Whether a file-scope declaration changes its name's kind (#4332): an enumerator's name declared again, a typedef's
// as an object or a function, or an object's or a function's as a typedef, clang's "redefinition as different kind of
// symbol". (A builtin's name, and one not yet bound, may be declared.) A deprecated typedef's name declared again
// as anything counts (#4252, wider: as the same typedef it stays deprecated in clang, which the new binding wouldn't
// say).
static inline bool tape_cc_kind_changes(TapeValueKind bound, bool is_typedef)
{
    const uint32_t objects = (1u << TAPE_VALUE_GLOBAL) | (1u << TAPE_VALUE_GLOBAL_GOT) | (1u << TAPE_VALUE_TLS);
    const uint32_t always = (1u << TAPE_VALUE_IMM) | (1u << TAPE_VALUE_DEPRECATED);
    const uint32_t changing = always | (is_typedef ? objects : 1u << TAPE_VALUE_TYPEDEF);
    return ((changing >> bound) & 1u) != 0;
}

// A block's declaration of a name bound already (#4713). It asks whether the binding is its block's for a typedef's or
// a static object's name bound at all, and an automatic object's bound as a typedef, an enumerator, or an object with
// linkage or a static (one bound as a local is tape_cc_local_again's); an extern's or a function's is
// tape_cc_block_linkage's. In its block, a typedef again of the same type, but a variably modified one, is C11's
// (tape_cc_typedef_again, as a file-scope one's); anything else is clang's redefinition. Whether it left.
static __attribute__((noinline, cold)) bool tape_cc_block_again(TapeCC* cc, uint32_t name, uint32_t storage, uint32_t type, uint32_t cls)
{
    const TapeValue* const binding = cc->bindings + name;
    const uint32_t linked = (1u << TAPE_VALUE_TYPEDEF) | (1u << TAPE_VALUE_IMM) | (1u << TAPE_VALUE_DEPRECATED) | (1u << TAPE_VALUE_GLOBAL) | (1u << TAPE_VALUE_GLOBAL_GOT) |
                            (1u << TAPE_VALUE_TLS);
    const bool any = storage == TAPE_STORAGE_TYPEDEF || (storage == TAPE_STORAGE_STATIC && cls != TAPE_CLASS_FUNCTION);
    const bool automatic = !any && storage != TAPE_STORAGE_EXTERN && cls != TAPE_CLASS_FUNCTION;
    const uint32_t asked = any ? ~(1u << TAPE_VALUE_NONE) : automatic ? linked : 0u;
    const bool typedefs = storage == TAPE_STORAGE_TYPEDEF && binding->kind == TAPE_VALUE_TYPEDEF && !tape_cc_is_variable(cc, type) && !tape_cc_is_variable(cc, binding->type);
    const bool again = ((asked >> binding->kind) & 1u) != 0 && tape_cc_binding_in_block(cc, name);
    if (again && typedefs)
    {
        if (binding->type != type)
        {
            tape_cc_typedef_again(cc, binding->type, type);
        }
    }
    else if (again)
    {
        tape_cc_bail(cc, "a block's name declared again in its block (a redefinition, or as another kind of symbol)");
    }
    return cc->bail != NULL;
}

// A declaration with _Thread_local (or __thread): objects with linkage at file scope or a block's extern ones, and a
// function's static ones. Each is bound as TAPE_VALUE_TLS, whose uses compute its address from the thread pointer
// (tape_cc_operand_ident_slow).
static __attribute__((noinline, cold)) void tape_cc_thread_declaration(TapeCC* cc, const TapeSpec* spec, bool local)
{
    bool more = tape_cc_peek(cc, 0) != TAPE_SEMI;
    if (!more)
    {
        // _Thread_local on a declaration without declarators (a tag's alone, `int _Thread_local;`,
        // `typedef int thread_local;`) is ignored: clang's -Wmissing-declarations, or its error where typedef is
        // there too (#4711, #4716).
        tape_cc_bail(cc, "a thread-local declaration without declarators (-Wmissing-declarations)");
    }
    while (more && cc->bail == NULL)
    {
        TapeDeclarator declarator;
        tape_cc_labeled_declarator(cc, spec->type, &declarator);
        const uint32_t name = declarator.name;
        const uint32_t type = declarator.type;
        const uint32_t wanted_align = declarator.attributes.aligned > spec->attributes.aligned ? declarator.attributes.aligned : spec->attributes.aligned;
        if (name == 0 || tape_cc_class(cc, type) == TAPE_CLASS_FUNCTION || spec->storage == TAPE_STORAGE_TYPEDEF || (local && spec->storage == TAPE_STORAGE_NONE) ||
            spec->storage == TAPE_STORAGE_AUTO || spec->storage == TAPE_STORAGE_REGISTER ||
            tape_cc_function_specified(spec) || ((spec->attributes.alias | declarator.attributes.alias) & BUSTER_TAPE_ALIAS_WEAKREF) != 0 ||
            ((declarator.attributes.mode | spec->attributes.mode) != 0) || ((declarator.attributes.flags | spec->attributes.flags) & BUSTER_TAPE_ATTR_PLACED) != 0)
        {
            tape_cc_bail(cc, "a thread-local declaration the path doesn't make");
        }
        else if (__builtin_expect(!local && tape_cc_kind_changes(cc->bindings[name].kind, false), 0))
        {
            // (As tape_cc_declaration's, #4520: an enumerator's or a typedef's name declared again as an object.)
            tape_cc_bail(cc, "a file-scope name declared again as another kind of symbol");
        }
        else if (spec->storage != TAPE_STORAGE_STATIC && cc->globals[name] == 0 && tape_cc_library_declaration(cc, name, type, tape_cc_class(cc, type)))
        {
            // A first declaration with external linkage of main's name or a library function's (#4383): it left.
        }
        else
        {
            const bool local_static = local && spec->storage == TAPE_STORAGE_STATIC;
            const uint32_t sym = local_static ? tape_cc_local_static_symbol(cc, name, type) : tape_cc_global_symbol(cc, name, type, spec, &declarator.attributes, false);
            if (cc->bail == NULL)
            {
                // Its tls_model (#4907), in the symbol's tls byte beside the thread-local mark (1 where none
                // was written, as before): the declarator's own wins over the specifiers'.
                const TapeRareAttributes* const specified = tape_cc_rare(cc, &spec->attributes);
                const TapeRareAttributes* const own = tape_cc_rare(cc, &declarator.attributes);
                const uint32_t model = own->tls_model != 0 ? own->tls_model : specified->tls_model;
                cc->compiled->syms[sym].tls = model != 0 ? (uint8_t)model : 1;
                cc->compiled->tls = true;
                tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_TLS, .sym = sym });
                if (local_static)
                {
                    BUSTER_TAPE_WALL_LOCAL(cc, name, BUSTER_TAPE_WALL_DECLARE_STATIC, type, false, &spec->attributes, &declarator.attributes);
                }
                else if (!local)
                {
                    BUSTER_TAPE_WALL_FILE(cc, name, (cc->compiled->syms[sym].flags & BUSTER_TAPE_SYM_STATIC) != 0, false, &spec->attributes, &declarator.attributes, false);
                }
                const bool initialized = tape_cc_accept(cc, TAPE_ASSIGN);
                if (local && !local_static && initialized)
                {
                    tape_cc_bail(cc, "an object with linkage defined in a block");
                }
                else if (initialized || (spec->storage != TAPE_STORAGE_EXTERN && (cc->compiled->syms[sym].flags & BUSTER_TAPE_SYM_DEFINED) == 0))
                {
                    // (-Wextern-initializer, #4333, as an object's that isn't thread-local.)
                    if (initialized && spec->storage == TAPE_STORAGE_EXTERN && !local)
                    {
                        tape_cc_bail_warning(cc, "an extern object with an initializer (-Wextern-initializer)");
                    }
                    const TapeObjSym* const symbol = cc->compiled->syms + sym;
                    const uint32_t wanted = (symbol->extra_flags & BUSTER_TAPE_SYM_ARRAY_ALIGN) != 0 ? symbol->align : wanted_align;
                    tape_cc_define_thread(cc, sym, symbol->type, initialized, wanted);
                    cc->bindings[name].type = cc->compiled->syms[sym].type;
#if BUSTER_TAPE_DWARF
                    if (local_static)
                    {
                        tape_dwarf_local(cc, name, declarator.dtype, declarator.place, &cc->bindings[name]);
                    }
                    else if (!local)
                    {
                        tape_dwarf_object(cc, sym, declarator.dtype, declarator.place, initialized);
                    }
#endif
                }
            }
        }
        more = cc->bail == NULL && tape_cc_accept(cc, TAPE_COMMA);
#if BUSTER_TAPE_DWARF
        if (more)
        {
            // (As tape_cc_declaration's next declarator.)
            cc->dwarf->spec_type = spec->type;
            cc->dwarf->spec_dtype = spec->dtype;
        }
#endif
    }
    tape_cc_expect(cc, TAPE_SEMI, "expected ; after a declaration");
}

// A typedef with a vector_size attribute: a vector of that many bytes of the declared type's elements
// (tape_cc_vector_make: the path computes with one of 16, 32 or 64 bytes of integers or floats; any other is laid out
// and leaves the path where its value is used). A vector_size on anything but a typedef leaves the path.
static __attribute__((noinline, cold)) uint32_t tape_cc_vector_typedef(TapeCC* cc, uint32_t type, const TapeSpec* spec, const TapeDeclarator* declarator)
{
    const uint32_t declared = declarator->attributes.mode >> BUSTER_TAPE_MODE_VECTOR_SHIFT;
    const uint32_t specified = spec->attributes.mode >> BUSTER_TAPE_MODE_VECTOR_SHIFT;
    // (ext_vector_type's count is of elements, #4252: its vector is a vector_size's of as many bytes, but a type of its
    // own, which a vector_size's doesn't take.)
    const uint32_t ext = (declared != 0 ? declarator->attributes.mode : spec->attributes.mode) & BUSTER_TAPE_MODE_EXT_VECTOR;
    uint32_t bytes = declared != 0 ? declared : specified;
    const uint32_t applied = (declared != 0) + (specified != 0);
    cc->vector_pending -= applied < cc->vector_pending ? applied : cc->vector_pending;
    uint32_t result = BUSTER_TAPE_T_UNSUPPORTED;
    // (A vector of an aligned typedef's scalars is a vector of the scalars, #4329. One of _Float16s or __bf16s, as the
    // intrinsic headers declare, is the unknown layout's, as it was before they were types of the path's, #4252.)
    type = tape_cc_unview(cc, type);
    type = tape_cc_class(cc, type) == TAPE_CLASS_HALF ? BUSTER_TAPE_T_UNKNOWN_LAYOUT : type;
    const uint32_t cls = tape_cc_class(cc, type);
    const uint32_t element_size = tape_cc_size(cc, type);
    bytes = ext != 0 ? bytes * element_size : bytes;
    if (spec->storage != TAPE_STORAGE_TYPEDEF)
    {
        tape_cc_bail(cc, "a vector_size attribute on anything but a typedef");
    }
    else if (((declarator->attributes.mode | spec->attributes.mode) & 0xffu) != 0)
    {
        tape_cc_bail(cc, "a vector_size attribute with a mode attribute");
    }
    else if (cls != TAPE_CLASS_UNSUPPORTED && (!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR) || cls == TAPE_CLASS_PTR || cls == TAPE_CLASS_BOOL || bytes % element_size != 0))
    {
        tape_cc_bail(cc, "a vector of elements the path doesn't make");
    }
    else if ((type & BUSTER_TAPE_TYPE_DEPTH) == 0 && (type & BUSTER_TAPE_ENUM_BITS) == BUSTER_TAPE_ENUM_BITS)
    {
        // An enum's elements: clang's "invalid vector element type" (#4717).
        tape_cc_bail(cc, "a vector of an enum's elements");
    }
    else if (ext != 0 && (cls == TAPE_CLASS_UNSUPPORTED || (bytes != 16u && bytes != 32u && bytes != 64u)))
    {
        tape_cc_bail(cc, "an ext_vector_type the path doesn't make (of 16, 32 or 64 bytes of integers or floats)");
    }
    else
    {
        result = tape_cc_vector_make(cc, type, bytes);
        cc->types[result >> BUSTER_TAPE_TYPE_SHIFT].flags |= (uint8_t)(ext != 0 ? BUSTER_TAPE_TYPE_EXT_VECTOR : 0u);
    }
    return result;
}

#define BUSTER_TAPE_RAW_FUNC_TOKENS 16384u

static __attribute__((noinline, cold)) void tape_cc_defer_ensure(TapeCC* cc)
{
    if (cc->deferred == NULL)
    {
        TapeLaneSpans* const ls = cc->arena->spans;
        cc->deferred = ls != NULL ? (TapeDeferred*)ls->deferred : (TapeDeferred*)tape_arena_span(cc->arena, (uint64_t)BUSTER_TAPE_DEFERRED_MAX * sizeof(TapeDeferred));
        cc->deferred_kinds = ls != NULL ? ls->deferred_kinds : (uint8_t*)tape_arena_span(cc->arena, BUSTER_TAPE_DEFERRED_TOKENS);
        cc->deferred_data = ls != NULL ? ls->deferred_data : (uint32_t*)tape_arena_span(cc->arena, (uint64_t)BUSTER_TAPE_DEFERRED_TOKENS * 4u);
        cc->deferred_names = ls != NULL ? ls->deferred_names : (uint32_t*)tape_arena_span(cc->arena, (uint64_t)BUSTER_TAPE_DEFERRED_NAMES * 4u);
        cc->deferred_body_kinds = ls != NULL ? ls->deferred_body_kinds : (uint8_t*)tape_arena_span(cc->arena, BUSTER_TAPE_DEFERRED_TOKENS + 2u * BUSTER_TAPE_WINDOW_PAD);
        cc->deferred_body_data = ls != NULL ? ls->deferred_body_data : (uint32_t*)tape_arena_span(cc->arena, ((uint64_t)BUSTER_TAPE_DEFERRED_TOKENS + 2u * BUSTER_TAPE_WINDOW_PAD) * 4u);
        cc->deferred_body_pairs = ls != NULL ? ls->deferred_body_pairs : (uint8_t*)tape_arena_span(cc->arena, BUSTER_TAPE_DEFERRED_TOKENS + 3u * BUSTER_TAPE_WINDOW_PAD);
        cc->raw_func_kinds = ls != NULL ? ls->raw_func_kinds : (uint8_t*)tape_arena_span(cc->arena, BUSTER_TAPE_RAW_FUNC_TOKENS + 256u);
        cc->raw_func_data = ls != NULL ? ls->raw_func_data : (uint32_t*)tape_arena_span(cc->arena, ((uint64_t)BUSTER_TAPE_RAW_FUNC_TOKENS + 256u) * 4u);
        const bool scanned = tape_cc_scan_init(&cc->deferred_scan, cc->arena, BUSTER_TAPE_DEFERRED_TOKENS);
        cc->deferred_scan.whole = 1;
        const bool ready = cc->deferred != NULL && cc->deferred_kinds != NULL && cc->deferred_data != NULL && cc->deferred_names != NULL && cc->deferred_body_kinds != NULL &&
                           cc->deferred_body_data != NULL && cc->deferred_body_pairs != NULL && cc->raw_func_kinds != NULL && cc->raw_func_data != NULL && scanned;
        cc->deferred_capacity = ready ? BUSTER_TAPE_DEFERRED_MAX : 0u;
        cc->deferred_token_capacity = ready ? BUSTER_TAPE_DEFERRED_TOKENS : 0u;
        // The intrinsic headers are here: their builtins' names too.
        tape_cc_vector_builtins_bind(cc);
    }
}

// File-scope binding for `id`, ignoring any active block-scope shadows (leaf helper for raw/proto materializers).
static TapeValue tape_cc_file_scope_binding(const TapeCC* cc, uint32_t id)
{
    TapeValue tv = cc->bindings[id];
    if (cc->scope_depth != 0)
    {
        bool found = false;
        for (uint32_t u = 0; u < cc->undo_count && !found; u += 1)
        {
            if (cc->undo[u].ident == id)
            {
                tv = cc->undo[u].value;
                found = true;
            }
        }
    }
    return tv;
}

// File-scope tag binding for `tag`, ignoring any active block-scope shadows (leaf helper for proto materializer).
static uint32_t tape_cc_file_scope_tag(const TapeCC* cc, uint32_t tag)
{
    uint32_t type = cc->tags[tag];
    if (cc->scope_depth != 0)
    {
        const uint32_t key = tag | 0x80000000u;
        bool found = false;
        for (uint32_t u = 0; u < cc->undo_count && !found; u += 1)
        {
            if (cc->undo[u].ident == key)
            {
                type = cc->undo[u].tag;
                found = true;
            }
        }
    }
    return type;
}

// Leaf parser for __attribute__((...)) inside raw system-header functions and deferred prototypes.
static bool tape_cc_raw_skip_attrs(TapeCC* cc, const uint8_t* kinds, const uint32_t* data, uint32_t count, uint32_t* pos_io, uint32_t* attr_flags, uint32_t* nonnull_out, uint32_t* target_string_out)
{
    bool ok = true;
    uint32_t pos = *pos_io;
    while (ok && pos < count && kinds[pos] == TAPE_KW_ATTRIBUTE)
    {
        pos += 1;
        ok = pos + 1 < count && kinds[pos] == TAPE_LPAREN && kinds[pos + 1] == TAPE_LPAREN;
        pos += 2;
        bool listing = ok;
        while (ok && listing && pos < count)
        {
            const uint32_t nk = kinds[pos];
            if (nk == TAPE_RPAREN)
            {
                listing = false;
            }
            else if (nk == TAPE_COMMA)
            {
                pos += 1;
            }
            else if (nk == TAPE_END || nk == TAPE_EOF)
            {
                ok = false;
            }
            else
            {
                uint32_t action = nk == TAPE_KW_CONST ? (uint32_t)TAPE_ATTRIBUTE_PURE : UINT32_MAX;
                if (nk == TAPE_IDENT)
                {
                    action = tape_cc_attr_action(cc, data[pos]);
                }
                pos += 1;
                if (action == TAPE_ATTRIBUTE_NONNULL && nonnull_out != NULL)
                {
                    if (pos < count && kinds[pos] == TAPE_LPAREN)
                    {
                        pos += 1;
                        bool reading_nn = true;
                        while (ok && reading_nn)
                        {
                            if (pos < count && kinds[pos] == TAPE_INT && data[pos] >= 1u && data[pos] <= 32u)
                            {
                                *nonnull_out |= UINT32_C(1) << (data[pos] - 1u);
                                pos += 1;
                                if (pos < count && kinds[pos] == TAPE_COMMA)
                                {
                                    pos += 1;
                                }
                                else if (pos < count && kinds[pos] == TAPE_RPAREN)
                                {
                                    pos += 1;
                                    reading_nn = false;
                                }
                                else
                                {
                                    ok = false;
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
                        *nonnull_out = UINT32_MAX;
                    }
                }
                else if (action == TAPE_ATTRIBUTE_VISIBILITY)
                {
                    if (pos + 2 < count && kinds[pos] == TAPE_LPAREN && kinds[pos + 1] == TAPE_STRING && kinds[pos + 2] == TAPE_RPAREN)
                    {
                        const TapeString* const s = cc->tape->strings + data[pos + 1];
                        const char* const text = (const char*)cc->tape->string_bytes + s->offset;
                        if ((s->length == 6u && memcmp(text, "hidden", 6u) == 0) || (s->length == 8u && memcmp(text, "internal", 8u) == 0))
                        {
                            *attr_flags |= BUSTER_TAPE_ATTR_HIDDEN;
                        }
                        else if (s->length == 9u && memcmp(text, "protected", 9u) == 0)
                        {
                            *attr_flags |= BUSTER_TAPE_ATTR_PROTECTED;
                        }
                        else if (!(s->length == 7u && memcmp(text, "default", 7u) == 0))
                        {
                            ok = false;
                        }
                        pos += 3;
                    }
                    else
                    {
                        ok = false;
                    }
                }
                else
                {
                    switch (action)
                    {
                        // (A system header's, which the full pipeline takes: tape_cc_attributes checks the others'.)
                        case TAPE_ATTRIBUTE_IGNORE:
                        case TAPE_ATTRIBUTE_FUNCTION:
                        case TAPE_ATTRIBUTE_NOTHROW:
                        case TAPE_ATTRIBUTE_MALLOC:
                        case TAPE_ATTRIBUTE_ARTIFICIAL:
                        case TAPE_ATTRIBUTE_NONSTRING:
                        case TAPE_ATTRIBUTE_TYPE:
                        case TAPE_ATTRIBUTE_RETURNS_NONNULL:
                        case TAPE_ATTRIBUTE_BARE:
                        case TAPE_ATTRIBUTE_HOT:
                        case TAPE_ATTRIBUTE_COLD:
                        case TAPE_ATTRIBUTE_DIAGNOSE:
                        case TAPE_ATTRIBUTE_ALLOC_SIZE:
                        case TAPE_ATTRIBUTE_ALLOC_ALIGN:
                        case TAPE_ATTRIBUTE_FORMAT_ARG:
                        case TAPE_ATTRIBUTE_SENTINEL:
                        case TAPE_ATTRIBUTE_NO_SANITIZE:
                        case TAPE_ATTRIBUTE_UNKNOWN:
                            break;
                        case TAPE_ATTRIBUTE_NODEBUG: *attr_flags |= BUSTER_TAPE_ATTR_NODEBUG; break;
                        case TAPE_ATTRIBUTE_TARGET:
                            *attr_flags |= BUSTER_TAPE_ATTR_TARGET;
                            if (target_string_out != NULL && pos + 2 < count && kinds[pos] == TAPE_LPAREN && kinds[pos + 1] == TAPE_STRING && kinds[pos + 2] == TAPE_RPAREN)
                            {
                                *target_string_out = data[pos + 1] + 1u;
                            }
                            else
                            {
                                ok = false;
                            }
                            break;
                        case TAPE_ATTRIBUTE_ALWAYS_INLINE: *attr_flags |= BUSTER_TAPE_ATTR_ALWAYS_INLINE; break;
                        case TAPE_ATTRIBUTE_FLATTEN: *attr_flags |= BUSTER_TAPE_ATTR_FLATTEN; break;
                        case TAPE_ATTRIBUTE_NORETURN: *attr_flags |= BUSTER_TAPE_ATTR_NORETURN; break;
                        case TAPE_ATTRIBUTE_PURE: *attr_flags |= BUSTER_TAPE_ATTR_PURE; break;
                        case TAPE_ATTRIBUTE_MUST_USE: *attr_flags |= BUSTER_TAPE_ATTR_MUST_USE; break;
                        default: ok = false; break;
                    }
                    if (ok && pos < count && kinds[pos] == TAPE_LPAREN)
                    {
                        uint32_t depth = 1;
                        pos += 1;
                        while (depth != 0 && pos < count && kinds[pos] != TAPE_END && kinds[pos] != TAPE_EOF)
                        {
                            depth += kinds[pos] == TAPE_LPAREN;
                            depth -= kinds[pos] == TAPE_RPAREN;
                            pos += 1;
                        }
                        ok = depth == 0;
                    }
                }
            }
        }
        ok = ok && pos + 1 < count && kinds[pos] == TAPE_RPAREN && kinds[pos + 1] == TAPE_RPAREN;
        pos += 2;
    }
    *pos_io = pos;
    return ok;
}

// Leaf parser for a simple return or parameter type in a raw function or deferred prototype signature.
static bool tape_cc_raw_parse_type(TapeCC* cc, const uint8_t* kinds, const uint32_t* data, uint32_t count, uint32_t* pos_io, bool allow_storage, uint32_t* attr_flags, uint32_t* target_string_out, bool* saw_static, uint32_t* out_type)
{
    uint32_t pos = *pos_io;
    bool ok = true;
    bool has_type = false;
    bool has_base_type = false;
    bool is_const = false;
    uint32_t base_type = 0;
    uint32_t saw_void = 0;
    uint32_t saw_char = 0;
    uint32_t saw_short = 0;
    uint32_t saw_long = 0;
    uint32_t saw_signed = 0;
    uint32_t saw_unsigned = 0;
    uint32_t saw_float = 0;
    uint32_t saw_double = 0;
    uint32_t saw_bool = 0;
    uint32_t saw_int128 = 0;
    uint32_t saw_float128 = 0;
    bool reading = true;
    while (ok && reading && pos < count)
    {
        const uint32_t k = kinds[pos];
        switch (k)
        {
            case TAPE_KW_STATIC:
                ok = allow_storage;
                if (saw_static != NULL)
                {
                    *saw_static = true;
                }
                pos += 1;
                break;
            case TAPE_KW_INLINE:
                ok = allow_storage;
                pos += 1;
                break;
            case TAPE_KW_REGISTER:
                ok = !allow_storage;
                pos += 1;
                break;
            case TAPE_KW_EXTENSION:
                pos += 1;
                break;
            case TAPE_KW_CONST:
                is_const = true;
                pos += 1;
                break;
            case TAPE_KW_VOLATILE:
            case TAPE_KW_RESTRICT:
                pos += 1;
                break;
            case TAPE_KW_ATTRIBUTE:
                ok = tape_cc_raw_skip_attrs(cc, kinds, data, count, &pos, attr_flags, NULL, target_string_out);
                break;
            case TAPE_KW_VOID: saw_void += 1; has_type = true; pos += 1; break;
            case TAPE_KW_CHAR: saw_char += 1; has_type = true; pos += 1; break;
            case TAPE_KW_SHORT: saw_short += 1; has_type = true; pos += 1; break;
            case TAPE_KW_INT: has_type = true; pos += 1; break;
            case TAPE_KW_LONG: saw_long += 1; has_type = true; pos += 1; break;
            case TAPE_KW_SIGNED: saw_signed += 1; has_type = true; pos += 1; break;
            case TAPE_KW_UNSIGNED: saw_unsigned += 1; has_type = true; pos += 1; break;
            case TAPE_KW_FLOAT: saw_float += 1; has_type = true; pos += 1; break;
            case TAPE_KW_DOUBLE: saw_double += 1; has_type = true; pos += 1; break;
            case TAPE_KW_BOOL: saw_bool += 1; has_type = true; pos += 1; break;
            case TAPE_KW_INT128:
                // (A _BitInt, which shares the kind, isn't a raw signature's: its function goes the declaration's way.)
                ok = data[pos] != cc->id_bitint;
                saw_int128 += 1;
                has_type = true;
                pos += 1;
                break;
            case TAPE_KW_FLOAT128: saw_float128 += 1; has_type = true; pos += 1; break;
            case TAPE_KW_STRUCT:
            case TAPE_KW_UNION:
            case TAPE_KW_ENUM:
                if (!has_type && pos + 1 < count && kinds[pos + 1] == TAPE_IDENT)
                {
                    const uint32_t tag_type = tape_cc_file_scope_tag(cc, data[pos + 1]);
                    if (tag_type != 0)
                    {
                        const uint32_t tk = cc->types[tag_type >> BUSTER_TAPE_TYPE_SHIFT].kind;
                        const bool match = (k == TAPE_KW_STRUCT && tk == TAPE_TYPE_STRUCT) ||
                                           (k == TAPE_KW_UNION && tk == TAPE_TYPE_UNION) ||
                                           (k == TAPE_KW_ENUM && tape_cc_class(cc, tag_type) != TAPE_CLASS_RECORD);
                        if (match)
                        {
                            base_type = tag_type;
                            has_base_type = true;
                            has_type = true;
                            pos += 2;
                        }
                        else
                        {
                            ok = false;
                        }
                    }
                    else
                    {
                        ok = false;
                    }
                }
                else
                {
                    ok = false;
                }
                break;
            case TAPE_IDENT:
                if (!has_type)
                {
                    const TapeValue tv = tape_cc_file_scope_binding(cc, data[pos]);
                    if (tv.kind == TAPE_VALUE_TYPEDEF)
                    {
                        base_type = tv.type;
                        has_base_type = true;
                        has_type = true;
                        pos += 1;
                    }
                    else
                    {
                        reading = false;
                    }
                }
                else
                {
                    reading = false;
                }
                break;
            default:
                reading = false;
                break;
        }
    }
    uint32_t type = BUSTER_TAPE_T_INT;
    if (!ok || !has_type)
    {
        ok = false;
    }
    else if (has_base_type)
    {
        type = base_type;
    }
    else if (saw_void != 0)
    {
        type = BUSTER_TAPE_T_VOID;
    }
    else if (saw_float128 != 0)
    {
        type = BUSTER_TAPE_T_FLOAT128;
    }
    else if (saw_bool != 0)
    {
        type = BUSTER_TAPE_T_BOOL;
    }
    else if (saw_float != 0)
    {
        type = BUSTER_TAPE_T_FLOAT;
    }
    else if (saw_double != 0)
    {
        type = saw_long != 0 ? BUSTER_TAPE_T_LDOUBLE : BUSTER_TAPE_T_DOUBLE;
    }
    else if (saw_int128 != 0)
    {
        type = saw_unsigned != 0 ? BUSTER_TAPE_T_UINT128 : BUSTER_TAPE_T_INT128;
    }
    else if (saw_char != 0)
    {
        type = saw_unsigned != 0 ? BUSTER_TAPE_TYPE(TAPE_BASIC_UCHAR) : (saw_signed != 0 ? BUSTER_TAPE_TYPE(TAPE_BASIC_SCHAR) : BUSTER_TAPE_T_CHAR);
    }
    else if (saw_short != 0)
    {
        type = saw_unsigned != 0 ? BUSTER_TAPE_TYPE(TAPE_BASIC_USHORT) : BUSTER_TAPE_TYPE(TAPE_BASIC_SHORT);
    }
    else if (saw_long >= 2u)
    {
        type = saw_unsigned != 0 ? BUSTER_TAPE_T_ULLONG : BUSTER_TAPE_T_LLONG;
    }
    else if (saw_long == 1u)
    {
        type = saw_unsigned != 0 ? BUSTER_TAPE_T_ULONG : BUSTER_TAPE_T_LONG;
    }
    else
    {
        type = saw_unsigned != 0 ? BUSTER_TAPE_T_UINT : BUSTER_TAPE_T_INT;
    }
    if (ok)
    {
        if (is_const && (type & BUSTER_TAPE_TYPE_DEPTH) == 0)
        {
            type |= BUSTER_TAPE_TYPE_CONST;
        }
        while (ok && pos < count && kinds[pos] == TAPE_STAR)
        {
            pos += 1;
            type = tape_cc_pointer_to(cc, type);
            while (ok && pos < count && (kinds[pos] == TAPE_KW_CONST || kinds[pos] == TAPE_KW_VOLATILE || kinds[pos] == TAPE_KW_RESTRICT || kinds[pos] == TAPE_KW_ATTRIBUTE))
            {
                if (kinds[pos] == TAPE_KW_ATTRIBUTE)
                {
                    ok = tape_cc_raw_skip_attrs(cc, kinds, data, count, &pos, attr_flags, NULL, target_string_out);
                }
                else
                {
                    pos += 1;
                }
            }
        }
        *out_type = type;
        *pos_io = pos;
    }
    return ok;
}

// Lookup `ident` in Tape.raw_func_table, returning its index if lexically visible (< cc->raw_funcs_visible), else UINT32_MAX.
static __attribute__((noinline, cold)) uint32_t tape_cc_find_raw_func(const TapeCC* cc, uint32_t ident)
{
    uint32_t found = UINT32_MAX;
    const Tape* const tape = cc->tape;
    if (tape->raw_func_table != NULL && cc->raw_funcs_visible != 0)
    {
        const uint8_t* const text = (const uint8_t*)tape_ident_text(tape->names, ident);
        const uint32_t len = tape_ident_length(tape->names, ident);
        const uint32_t h = tape_ident_name_hash(tape_ident_first32(text, len), text, len);
        uint32_t slot = h & (BUSTER_TAPE_RAW_FUNC_SLOTS - 1u);
        const TapeRawFuncSlot* const tbl = tape->raw_func_table;
        bool probing = true;
        while (probing)
        {
            const uint32_t entry_idx = __atomic_load_n(&tbl[slot].index, __ATOMIC_ACQUIRE);
            if (entry_idx == 0)
            {
                probing = false;
            }
            else
            {
                const uint32_t rf_idx = entry_idx - 1u;
                const TapeRawFunc* const rf = tape->raw_funcs + rf_idx;
                if (tbl[slot].hash == h && rf->name_length == len && memcmp(tape->front_text + rf->name_offset, text, len) == 0)
                {
                    if (rf_idx < cc->raw_funcs_visible)
                    {
                        found = rf_idx;
                    }
                    probing = false;
                }
                else
                {
                    slot = (slot + 1u) & (BUSTER_TAPE_RAW_FUNC_SLOTS - 1u);
                }
            }
        }
    }
    return found;
}

// On-demand materialization of a TAPE_RAW_FUNC: lex+expand at its original macro state, build its TapeType + static
// TapeSym + file-scope binding, and enqueue its body in cc->deferred[] for tape_cc_deferred_run (#3743).
// Strictly leaf with respect to tape_cc_expr/tape_cc_specifiers/tape_cc_declarator (zero call-graph cycles).
static __attribute__((noinline, cold)) void tape_cc_materialize_raw_func(TapeCC* cc, uint32_t name_id, uint32_t rf_idx)
{
    if ((cc->fp_used & 2u) != 0)
    {
        // (Its definition's floating-point state isn't kept, #4248: the unit's first, but where a file-scope pragma
        // changed it. A block's pragma ends with its block, #4252: tier0_test.c's FENV_ACCESS oracles.)
        tape_cc_bail(cc, "an intrinsic header's function used in a unit with a file-scope floating-point pragma");
    }
    tape_cc_defer_ensure(cc);
    uint32_t tok_count = 0;
    bool ok = cc->bail == NULL && cc->raw_func_kinds != NULL &&
              (cc->tape->pipe != NULL
                   ? tape_pipe_lex_raw_func(cc->tape, rf_idx, cc->raw_func_kinds, cc->raw_func_data, BUSTER_TAPE_RAW_FUNC_TOKENS, &tok_count)
                   : tape_front_lex_raw_func(cc->tape, rf_idx, cc->raw_func_kinds, cc->raw_func_data, BUSTER_TAPE_RAW_FUNC_TOKENS, &tok_count));
    const uint8_t* const kinds = cc->raw_func_kinds;
    const uint32_t* const data = cc->raw_func_data;
    uint32_t pos = 0;
    uint32_t attr_flags = 0;
    uint32_t target_string = 0;
    bool saw_static = false;
    uint32_t ret_type = BUSTER_TAPE_T_VOID;
    uint32_t ptypes[64];
    uint32_t pnames[64];
    uint32_t pcount = 0;
    if (ok)
    {
        ok = tape_cc_raw_parse_type(cc, kinds, data, tok_count, &pos, true, &attr_flags, &target_string, &saw_static, &ret_type);
        ok = ok && tape_cc_raw_skip_attrs(cc, kinds, data, tok_count, &pos, &attr_flags, NULL, &target_string);
        ok = ok && pos < tok_count && kinds[pos] == TAPE_IDENT && data[pos] == name_id;
        pos += 1;
        ok = ok && pos < tok_count && kinds[pos] == TAPE_LPAREN;
        pos += 1;
        if (ok && pos < tok_count && kinds[pos] == TAPE_RPAREN)
        {
            pos += 1;
        }
        else if (ok && pos + 1 < tok_count && kinds[pos] == TAPE_KW_VOID && kinds[pos + 1] == TAPE_RPAREN)
        {
            pos += 2;
        }
        else
        {
            bool more = ok;
            while (ok && more)
            {
                uint32_t pattrs = 0;
                uint32_t ptype = 0;
                ok = pcount < 64u && tape_cc_raw_parse_type(cc, kinds, data, tok_count, &pos, false, &pattrs, NULL, NULL, &ptype);
                uint32_t pname = 0;
                if (ok && pos < tok_count && kinds[pos] == TAPE_IDENT)
                {
                    pname = data[pos];
                    pos += 1;
                }
                ok = ok && tape_cc_raw_skip_attrs(cc, kinds, data, tok_count, &pos, &pattrs, NULL, NULL);
                if (ok)
                {
                    ptypes[pcount] = ptype;
                    pnames[pcount] = pname;
                    pcount += 1;
                    if (pos < tok_count && kinds[pos] == TAPE_COMMA)
                    {
                        pos += 1;
                    }
                    else if (pos < tok_count && kinds[pos] == TAPE_RPAREN)
                    {
                        pos += 1;
                        more = false;
                    }
                    else
                    {
                        ok = false;
                    }
                }
            }
        }
        ok = ok && tape_cc_raw_skip_attrs(cc, kinds, data, tok_count, &pos, &attr_flags, NULL, &target_string);
        ok = ok && saw_static && (attr_flags & BUSTER_TAPE_ATTR_NODEBUG) != 0 && pos < tok_count && kinds[pos] == TAPE_LBRACE && kinds[tok_count - 1u] == TAPE_RBRACE;
    }
    const uint32_t body_len = ok ? tok_count - pos : 0u;
    if (ok && cc->param_count + pcount <= cc->param_capacity && cc->deferred_count < cc->deferred_capacity &&
        cc->deferred_used + body_len <= cc->deferred_token_capacity && cc->deferred_names_used + pcount <= BUSTER_TAPE_DEFERRED_NAMES &&
        cc->globals[name_id] == 0)
    {
        const uint32_t first = cc->param_count;
        if (pcount != 0)
        {
            memcpy(cc->params + first, ptypes, (size_t)pcount * 4u);
            cc->param_count += pcount;
        }
        const uint32_t fn_type = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_FUNCTION, .flags = BUSTER_TAPE_TYPE_COMPLETE, .abi = BUSTER_TAPE_ABI_MEMORY, .size = 1, .align = 1,
                                                                  .inner = ret_type, .count = pcount, .first = first }, TAPE_CLASS_FUNCTION);
        const uint32_t sym = cc->bail == NULL ? tape_object_symbol(cc->compiled, name_id, fn_type, BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_FUNCTION) : 0u;
        if (sym == 0)
        {
            tape_cc_bail(cc, "the symbol table is full");
        }
        else
        {
#if BUSTER_TAPE_CACHE
            if (__builtin_expect(cc->lane_cache != NULL, 0))
            {
                if (cc->globals[name_id] == 0u)
                {
                    tape_cc_mark_global_dirty(cc, name_id);
                }
                else
                {
                    tape_cc_undo_snap_global(cc, name_id);
                }
            }
#endif
            cc->globals[name_id] = sym;
            if ((attr_flags & (BUSTER_TAPE_ATTR_TARGET | BUSTER_TAPE_ATTR_ALWAYS_INLINE | BUSTER_TAPE_ATTR_FLATTEN)) != 0)
            {
                uint32_t target_features = 0;
                if ((attr_flags & BUSTER_TAPE_ATTR_TARGET) != 0 && target_string != 0)
                {
                    const TapeString* const s = cc->tape->strings + (target_string - 1u);
                    const uint8_t* const text = cc->tape->string_bytes + s->offset;
                    if ((s->flags | s->prefix) == 0 && cc->request->feature_query != NULL)
                    {
                        const uint32_t ans = cc->request->feature_query(cc->request->feature_context, C_TAPE_QUERY_TARGET_FEATURES, text, s->length);
                        target_features = (ans & BUSTER_C_TAPE_FEATURE_READ) != 0 ? ans : 0u;
                    }
                }
                tape_cc_target_record(cc, sym, attr_flags, target_features, target_string);
            }
            cc->compiled->syms[sym].extra_flags |= (uint8_t)((attr_flags & BUSTER_TAPE_ATTR_TARGET) != 0 ? BUSTER_TAPE_SYM_TARGET : 0u);
            cc->compiled->sym_calls[sym] |= (uint8_t)(((attr_flags & BUSTER_TAPE_ATTR_NORETURN) != 0 ? BUSTER_TAPE_CALL_NORETURN : 0u) |
                                                      ((attr_flags & BUSTER_TAPE_ATTR_PURE) != 0 ? BUSTER_TAPE_CALL_PURE : 0u) |
                                                      ((attr_flags & BUSTER_TAPE_ATTR_MUST_USE) != 0 ? BUSTER_TAPE_CALL_MUST_USE : 0u));
#if BUSTER_TAPE_CACHE
            if (__builtin_expect(cc->lane_cache != NULL, 0))
            {
                if (cc->bindings[name_id].kind == TAPE_VALUE_NONE)
                {
                    tape_cc_mark_bind_dirty(cc, name_id);
                }
                else
                {
                    tape_cc_undo_snap_bind(cc, name_id);
                }
            }
#endif
            cc->bindings[name_id] = (TapeValue){ .type = fn_type, .kind = TAPE_VALUE_GLOBAL, .sym = sym };
            TapeDeferred* const deferred = cc->deferred + cc->deferred_count;
            // (Its floating-point state its definition's, file scope's: the unit's first, 0, which no file-scope pragma
            // changed, whatever a block's pragma around the use is, #4252.)
            *deferred = (TapeDeferred){ .sym = sym, .type = fn_type, .name = name_id, .first = cc->deferred_used, .count = body_len, .names_first = cc->deferred_names_used, .name_count = pcount,
                                        .fp = 0u };
            if (pcount != 0)
            {
                memcpy(cc->deferred_names + cc->deferred_names_used, pnames, (size_t)pcount * 4u);
                cc->deferred_names_used += pcount;
            }
            memcpy(cc->deferred_kinds + cc->deferred_used, kinds + pos, body_len);
            memcpy(cc->deferred_data + cc->deferred_used, data + pos, (size_t)body_len * 4u);
            cc->deferred_used += body_len;
            cc->deferred_count += 1;
        }
    }
    else if (cc->bail == NULL)
    {
        tape_cc_bail(cc, "a deferred raw system-header function the path can't materialize");
    }
}

// Whether the token at the current position was written in a system header (#4718, TapeSysTrans): the last
// transition at or before its global sequence number, or the initial kind where there is none. A tape with no
// transitions reads as the user's own file throughout, so its bodies are checked where they stand.
static __attribute__((noinline, cold)) bool tape_cc_system_token(TapeCC* cc)
{
    const Tape* const tape = cc->tape;
    const uint64_t seq = tape->sys_base + cc->pos;
    uint8_t system = tape->sys_initial;
    uint32_t lo = 0;
    uint32_t hi = tape->sys_trans_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (tape->sys_trans[mid].seq <= seq)
        {
            system = tape->sys_trans[mid].system;
            lo = mid + 1u;
        }
        else
        {
            hi = mid;
        }
    }
    return system != 0;
}

// A static nodebug function's body (clang's intrinsic headers' functions are), set aside for its first use: its tokens from the { at the current token to
// its }, and its parameters' names (cc->param_names, the declarator's). tape_cc_deferred_run compiles it at the unit's
// end if anything referred to its symbol; clang's intrinsic headers define thousands, and a unit uses a few.
static __attribute__((noinline, cold)) void tape_cc_defer(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name)
{
    tape_cc_defer_ensure(cc);
    if (cc->deferred_count >= cc->deferred_capacity || cc->deferred_names_used + cc->param_name_count > BUSTER_TAPE_DEFERRED_NAMES)
    {
        tape_cc_bail(cc, "more inline functions than the path sets aside");
    }
    else
    {
        TapeDeferred* const deferred = cc->deferred + cc->deferred_count;
        *deferred = (TapeDeferred){ .sym = sym, .type = type, .name = name, .first = cc->deferred_used, .names_first = cc->deferred_names_used, .name_count = cc->param_name_count,
                                    .fp = (uint32_t)cc->bindings[BUSTER_TAPE_FP_SLOT].imm, .text_section = cc->text_section };
        memcpy(cc->deferred_names + cc->deferred_names_used, cc->param_names, (size_t)cc->param_name_count * 4u);
        cc->deferred_names_used += cc->param_name_count;
        cc->deferred_count += 1;
        uint32_t depth = 0;
        bool copying = true;
        while (copying && cc->bail == NULL)
        {
            const uint32_t kind = tape_cc_peek(cc, 0);
            if (kind == TAPE_EOF || cc->deferred_used >= cc->deferred_token_capacity)
            {
                tape_cc_bail(cc, kind == TAPE_EOF ? "the unit ends inside a function" : "inline functions too long for the path to set aside");
            }
            else
            {
                depth += kind == TAPE_LBRACE;
                depth -= kind == TAPE_RBRACE;
                cc->deferred_kinds[cc->deferred_used] = (uint8_t)kind;
                cc->deferred_data[cc->deferred_used] = cc->data[cc->pos];
                cc->deferred_used += 1;
                cc->pos += 1;
                copying = depth != 0;
            }
        }
        deferred->count = cc->deferred_used - deferred->first;
    }
}

// A declaration of main, as the full pipeline checks it in GNU's modes too (#3820): an inline one, and parameters other
// than int and two char **, whose pointers may be const, are refused. A volatile, which a handle doesn't keep, and a
// typedef's name, which could hide one, are found in the parameter list's tokens: the last `main (` before the
// declarator's end. A non-int result needs the full pipeline's diagnostic unless warnings are suppressed in GNU mode.
static __attribute__((noinline, cold)) void tape_cc_check_main(TapeCC* cc, uint32_t type, bool is_inline, bool is_static, bool noreturn_keyword)
{
    const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const bool warn_return = cc->request->strict_iso || !cc->request->quiet;
    // A main declared _Noreturn (#4744): clang's -Wmain, which the full pipeline gives.
    if (noreturn_keyword)
    {
        tape_cc_bail_warning(cc, "a main declared _Noreturn (-Wmain)");
    }
    // Static, variadic and one-parameter mains are clang's -Wmain warnings alone (#4383), which the full pipeline gives
    // and -w turns off.
    const bool warned = is_static || (function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0 || function->count == 1u;
    bool valid = !is_inline && (!warn_return || tape_cc_unqualified(function->inner) == BUSTER_TAPE_T_INT) && function->count <= 3u;
    for (uint32_t i = 0; i < function->count && valid; i += 1)
    {
        const uint32_t param = tape_cc_unqualified(cc->params[function->first + i]) & ~BUSTER_TAPE_TYPE_CONST;
        valid = param == (i == 0 ? BUSTER_TAPE_T_INT : BUSTER_TAPE_T_CHAR + 2u);
    }
    uint32_t at = cc->pos;
    bool found = false;
    while (valid && !found && at != 0 && cc->pos - at < 256u)
    {
        at -= 1;
        found = cc->kinds[at] == TAPE_IDENT && cc->data[at] == cc->id_main && cc->kinds[at + 1u] == TAPE_LPAREN;
    }
    uint32_t depth = 1;
    for (uint32_t i = at + 2u; found && valid && depth != 0 && i < cc->pos; i += 1)
    {
        const uint32_t kind = cc->kinds[i];
        depth += (kind == TAPE_LPAREN) - (kind == TAPE_RPAREN);
        valid = kind != TAPE_KW_VOLATILE && !(kind == TAPE_IDENT && cc->bindings[cc->data[i]].kind == TAPE_VALUE_TYPEDEF);
    }
    if (!valid || !found)
    {
        tape_cc_bail(cc, "a main the full pipeline checks: inline, of another result, or with other parameters");
    }
    else if (warned)
    {
        tape_cc_bail_warning(cc, "a static, variadic or one-parameter main (-Wmain)");
    }
}

// The GNU attributes between a function definition's declarator and its body (#4252): one GCC knows (a GCC spelling
// in clang's Attr.td) is clang's -Wgcc-compat there, since GCC doesn't take an attribute in that place; clang's own
// (no_builtin, no_sanitize, ...) and the names it doesn't know say nothing. The declaration's tokens up to the body are
// the ones tape_cc_header_take kept (cc->header_kinds): the attributes are the groups at their end, each a parenthesized
// operand of __attribute__, an asm label's asm or _Alignas, walked back from it. An attribute's name is a token right
// inside its `((` or after a comma there; an asm label's string never is. A header the path doesn't keep leaves (wider).
static __attribute__((noinline, cold)) void tape_cc_definition_attributes(TapeCC* cc)
{
    static const char* const clang_own[] = {
        "align_value",
        "min_vector_width",
        "no_builtin",
        "no_sanitize",
        "noescape",
        "unavailable",
        "maybe_unused",
        "nodiscard",
        "access",
        "optimize",
    };
    const uint8_t* const kinds = cc->header_kinds;
    const uint32_t* const data = cc->header_data;
    const uint32_t end = cc->header_missing == NULL ? cc->header_count : 0u;
    uint32_t start = end;
    bool more = start != 0 && kinds[start - 1u] == TAPE_RPAREN;
    while (more)
    {
        // (The group's close, then its open where the depth returns to 0.)
        uint32_t at = start - 1u;
        uint32_t open = 1;
        while (open != 0 && at != 0)
        {
            at -= 1u;
            open += (uint32_t)(kinds[at] == TAPE_RPAREN) - (uint32_t)(kinds[at] == TAPE_LPAREN);
        }
        const uint32_t keyword = open == 0 && at != 0 ? kinds[at - 1u] : TAPE_EOF;
        more = keyword == TAPE_KW_ATTRIBUTE || keyword == TAPE_KW_ASM || keyword == TAPE_KW_ALIGNAS;
        start = more ? at - 1u : start;
        more = more && start != 0 && kinds[start - 1u] == TAPE_RPAREN;
    }
    bool gcc = false;
    uint32_t depth = 0;
    uint32_t previous = TAPE_EOF;
    for (uint32_t at = start; at < end && !gcc; at += 1u)
    {
        const uint32_t kind = kinds[at];
        if (depth == 2u && (previous == TAPE_LPAREN || previous == TAPE_COMMA) && kind != TAPE_RPAREN && kind != TAPE_COMMA)
        {
            gcc = true;
            if (kind == TAPE_IDENT)
            {
                const char* name = tape_ident_text(cc->tape->names, data[at]);
                uint32_t length = tape_ident_length(cc->tape->names, data[at]);
                if (length > 4u && name[0] == '_' && name[1] == '_' && name[length - 2u] == '_' && name[length - 1u] == '_')
                {
                    name += 2u;
                    length -= 4u;
                }
                for (uint32_t i = 0; i < sizeof(clang_own) / sizeof(clang_own[0]) && gcc; i += 1u)
                {
                    gcc = strlen(clang_own[i]) != length || memcmp(clang_own[i], name, length) != 0;
                }
            }
        }
        depth += (uint32_t)(kind == TAPE_LPAREN) - (uint32_t)(kind == TAPE_RPAREN);
        previous = kind;
    }
    if (cc->header_missing != NULL)
    {
        tape_cc_bail(cc, "attributes after a function definition's declarator whose tokens the path doesn't keep");
    }
    else if (gcc)
    {
        tape_cc_bail_warning(cc, "an attribute GCC knows after a function definition's declarator (-Wgcc-compat)");
    }
}

// A function definition's declarator without TapeDeclarator.function_params: the path refuses a block's, and one
// through a typedef; else attributes ended a declarator after its own suffix (attributes_after), the declarator's own
// perhaps (tape_cc_definition_attributes). Whether it was refused.
static __attribute__((noinline, cold)) bool tape_cc_definition_refused(TapeCC* cc, bool local, uint32_t attributes_after)
{
    const bool refused = local || attributes_after == 0;
    if (refused)
    {
        tape_cc_bail(cc, "a function defined inside a function, or through a typedef");
    }
    else
    {
        tape_cc_definition_attributes(cc);
    }
    return refused;
}

// A file-scope declaration's first declarator read. Where a body follows, the tokens from the declaration's first,
// held since tape_cc_compile began it (cc->hold), are the definition's for __PRETTY_FUNCTION__ (c_tape_pretty.c);
// either way the window lets them go here, before an initializer or the next declarator, as a definition's body is
// compiled after the declaration returns.
static void tape_cc_header_take(TapeCC* cc)
{
    cc->header_held = 0;
    cc->pretty_ready = 0;
    cc->header_missing = BUSTER_TAPE_PRETTY_LEAVE_SHAPE;
    if (tape_cc_peek(cc, 0) == TAPE_LBRACE)
    {
        // (Read after the peek, which may have moved the window.)
        const uint32_t first = cc->hold;
        const uint32_t count = cc->pos - first;
        if (count > BUSTER_TAPE_PRETTY_HEADER)
        {
            cc->header_missing = BUSTER_TAPE_PRETTY_LEAVE_SIZE;
#if BUSTER_TAPE_WALL && BUSTER_TAPE_REPORT
            tape_wall_header(cc, 0, 0);
#endif
        }
        else
        {
            memcpy(cc->header_kinds, cc->kinds + first, count);
            memcpy(cc->header_data, cc->data + first, (size_t)count * 4u);
            cc->header_count = count;
            cc->header_missing = NULL;
#if BUSTER_TAPE_WALL && BUSTER_TAPE_REPORT
            // (The -Wall variant that reports, #4647: their places, for the parameters' names it says.)
            tape_wall_header(cc, first, count);
#endif
        }
    }
#if BUSTER_TAPE_WALL && BUSTER_TAPE_REPORT
    else
    {
        tape_wall_header(cc, 0, 0);
    }
#endif
    cc->hold = UINT32_MAX;
}

// Whether a type is a pointer to a character, as format_arg's parameter and result must be (#4351).
static bool tape_cc_character_pointer(const TapeCC* cc, uint32_t type)
{
    const uint32_t basic = (type & BUSTER_TAPE_TYPE_DEPTH) != 0 ? tape_cc_format_basic(cc, tape_cc_pointee(cc, type)) : TAPE_BASIC_COUNT;
    return basic == TAPE_BASIC_CHAR || basic == TAPE_BASIC_SCHAR || basic == TAPE_BASIC_UCHAR;
}

// A declaration that declares no function with an alias or a format attribute (#4717): an alias is a function's or a
// global variable's alone (clang's error on a typedef or a block's object), and a format attribute's indices on a
// typedef of a function's type or on a pointer to a function are that function's parameters, as a function's are
// (tape_cc_format_attribute_check: "out of bounds" and the rest).
static __attribute__((noinline, cold)) void tape_cc_declaration_aliased(TapeCC* cc, const TapeSpec* spec, const TapeAttributes* attributes, uint32_t type, bool local)
{
    if ((spec->attributes.alias | attributes->alias) != 0 &&
        (spec->storage == TAPE_STORAGE_TYPEDEF || (local && spec->storage != TAPE_STORAGE_EXTERN)))
    {
        tape_cc_bail(cc, "an alias attribute on something that isn't a function or a global variable");
    }
    const uint32_t cls = tape_cc_class(cc, type);
    const uint32_t function = cls == TAPE_CLASS_FUNCTION ? type : cls == TAPE_CLASS_PTR && tape_cc_class(cc, tape_cc_pointee(cc, type)) == TAPE_CLASS_FUNCTION ? tape_cc_pointee(cc, type) : 0u;
    for (uint32_t k = 0; k < 2u && function != 0; k += 1)
    {
        const uint32_t format_args = k == 0 ? spec->attributes.format_args : attributes->format_args;
        if (format_args != 0)
        {
            tape_cc_format_attribute_check(cc, tape_cc_unqualified(function), format_args);
        }
    }
}

// What a declaration's attributes ask of what it declares that clang refuses otherwise (BUSTER_TAPE_ATTR_REFUSED,
// #4351): hot beside cold; error, warning, alloc_size, alloc_align or format_arg on anything but a function (a typedef
// of a function type too); unavailable there, whose use the path doesn't ask (wider: an unused one leaves too);
// alloc_size's and alloc_align's parameters past the function's or not of an integer type, format_arg's not a pointer
// to a character or the result not one. A variadic or unprototyped function's indices aren't compared: wider, they
// leave. (Those clang ignores with a warning are tape_cc_attribute_subject's, #4344.)
static __attribute__((noinline, cold)) void tape_cc_attribute_refusals(TapeCC* cc, const TapeSpec* spec, const TapeAttributes* attributes, uint32_t type)
{
    const uint32_t flags = spec->attributes.flags | attributes->flags;
    const bool function = (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && tape_cc_class(cc, type) == TAPE_CLASS_FUNCTION && spec->storage != TAPE_STORAGE_TYPEDEF;
    const TapeType* const shape = function ? cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT) : NULL;
    const bool fixed = function && (shape->flags & (BUSTER_TAPE_TYPE_VARIADIC | BUSTER_TAPE_TYPE_OLD_STYLE)) == 0;
    const uint32_t integers = tape_cc_rare(cc, &spec->attributes)->integer_params | tape_cc_rare(cc, attributes)->integer_params;
    const uint32_t strings = tape_cc_rare(cc, &spec->attributes)->string_params | tape_cc_rare(cc, attributes)->string_params;
    bool valid = (flags & (BUSTER_TAPE_ATTR_HOT | BUSTER_TAPE_ATTR_COLD)) != (BUSTER_TAPE_ATTR_HOT | BUSTER_TAPE_ATTR_COLD) &&
                 (function || (flags & (BUSTER_TAPE_ATTR_FUNCTION_ALONE | BUSTER_TAPE_ATTR_UNAVAILABLE)) == 0);
    if (valid && (flags & BUSTER_TAPE_ATTR_PARAMETERS) != 0)
    {
        const uint32_t count = fixed ? shape->count : 0u;
        valid = fixed && count < 32u ? ((integers | strings) >> count) == 0 : fixed;
        for (uint32_t i = 0; i < count && i < 32u && valid; i += 1)
        {
            const uint32_t param = cc->params[shape->first + i];
            valid = (((integers >> i) & 1u) == 0 || tape_class_in(tape_cc_class(cc, param), BUSTER_TAPE_CLASSES_INTEGER)) &&
                    (((strings >> i) & 1u) == 0 || tape_cc_character_pointer(cc, param));
        }
        // (An allocation's function returns a pointer: another's alloc_size is -Wignored-attributes', wider here.)
        valid = valid && (strings == 0 || tape_cc_character_pointer(cc, shape->inner)) && (integers == 0 || (shape->inner & BUSTER_TAPE_TYPE_DEPTH) != 0);
    }
    if (!valid)
    {
        tape_cc_bail(cc, "an attribute its declaration doesn't take: hot with cold, a function's on another, or parameters clang refuses");
    }
}

// Whether clang certainly can't fold a const local's initializer, its tokens [start, end) (#4252): before its first
// conditional, logical operator or comma at any depth (where all that is evaluated), it calls a function the unit
// declared that isn't a library function clang knows, or reads an object that isn't const, a parameter, or a const
// local clang can't fold either (an array's element's index too); outside sizeof, _Alignof, typeof and _Generic's
// operands and a unary &'s, which read nothing. A builtin's call, an address taken, or any of those operators without a
// parenthesized operand, make it unknown, as does anything this doesn't recognize, so that the read keeps leaving;
// but not where the tokens before it showed it unfoldable already.
static bool tape_cc_initializer_unfoldable(const TapeCC* cc, uint32_t start, uint32_t end)
{
    const uint8_t* const kinds = cc->kinds;
    bool unfoldable = false;
    bool unknown = false;
    bool ordered = true;
    // (What the tokens before the one that made it unknown showed: a call's argument's address, `f(&x)`, can't make
    // the call foldable, #4252.)
    bool settled = false;
    for (uint32_t at = start; at < end && !unknown && ordered; at += 1)
    {
        settled = unfoldable;
        const uint32_t kind = kinds[at];
        const uint32_t previous = at > start ? kinds[at - 1u] : TAPE_LPAREN;
        if (kind == TAPE_KW_SIZEOF || kind == TAPE_KW_ALIGNOF || kind == TAPE_KW_TYPEOF || kind == TAPE_KW_GENERIC)
        {
            // Its operand, unevaluated: a parenthesized one is passed over.
            const uint32_t close = kinds[at + 1u] == TAPE_LPAREN ? tape_cc_group_close(kinds, at + 1u) : UINT32_MAX;
            unknown = close == UINT32_MAX || close >= end;
            at = unknown ? at : close;
        }
        else if (kind == TAPE_AMP)
        {
            // A unary & takes an address, which reads nothing: unknown. A binary one is an operator.
            unknown = !(previous == TAPE_IDENT || previous == TAPE_INT || previous == TAPE_NUMBER || previous == TAPE_RPAREN || previous == TAPE_RBRACKET);
        }
        else if (kind == TAPE_QUESTION || kind == TAPE_AMPAMP || kind == TAPE_PIPEPIPE || kind == TAPE_COMMA)
        {
            ordered = false;
        }
        else if (kind == TAPE_IDENT && previous != TAPE_ARROW && previous != TAPE_DOT)
        {
            // (A member's name, after -> or ., is no object's.)
            const TapeValue* const binding = cc->bindings + cc->data[at];
            const uint32_t cls = binding->kind == TAPE_VALUE_LOCAL || binding->kind == TAPE_VALUE_GLOBAL || binding->kind == TAPE_VALUE_GLOBAL_GOT ? tape_cc_class(cc, binding->type) : TAPE_CLASS_VOID;
            const bool constant = (tape_cc_own_qualifiers(binding->type) & BUSTER_TAPE_QUALIFIER_CONST) != 0;
            if (cls == TAPE_CLASS_FUNCTION)
            {
                // A call of a function clang doesn't know as a library one (it folds strlen of a literal) is never a
                // constant to it; a function's name otherwise is an address.
                const TapeIdents* const names = cc->tape->names;
                const char* const text = tape_ident_text(names, cc->data[at]);
                uint32_t descriptor_length = 0;
                bool unchecked = false;
                const uint32_t text_length = tape_ident_length(names, cc->data[at]);
                const bool explicit_builtin = text_length > 10u && memcmp(text, "__builtin_", 10u) == 0;
                const bool library = cc->request->library_prototype != NULL &&
                                     cc->request->library_prototype(cc->request->feature_context, (const uint8_t*)text + (explicit_builtin ? 10u : 0u), text_length - (explicit_builtin ? 10u : 0u), &descriptor_length, &unchecked, explicit_builtin) != NULL;
                unfoldable = unfoldable || (kinds[at + 1u] == TAPE_LPAREN && !library);
                unknown = kinds[at + 1u] != TAPE_LPAREN;
            }
            else if (cls == TAPE_CLASS_ARRAY)
            {
                // An element's read goes on to its index, which clang can't fold where it reads what clang can't
                // (main_unit_backend.c's `op = operations[kind]` of a `kind` from a loop's counter); the array's name
                // otherwise is an address.
                unknown = kinds[at + 1u] != TAPE_LBRACKET;
            }
            else if (binding->kind == TAPE_VALUE_LOCAL && (binding->sym & BUSTER_TAPE_LOCAL_PARAM) != 0)
            {
                unfoldable = true;
            }
            else if (binding->kind == TAPE_VALUE_LOCAL && constant)
            {
                const TapeConstLocal* const note = tape_cc_const_local_find(cc, binding);
                unfoldable = unfoldable || (note != NULL && note->state == BUSTER_TAPE_CONST_LOCAL_RUNTIME);
            }
            else if (cls != TAPE_CLASS_VOID && !constant)
            {
                unfoldable = true;
            }
            else if (binding->kind == TAPE_VALUE_BUILTIN || binding->kind == TAPE_VALUE_NONE)
            {
                // A builtin's call folds where its arguments do (__builtin_ctzll(x) of a variable doesn't), but those
                // clang folds whatever their operands: __builtin_constant_p, _choose_expr, _object_size,
                // _dynamic_object_size, _classify_type and _types_compatible_p.
                static const char* const folded[] = { "__builtin_constant_p", "__builtin_choose_expr", "__builtin_object_size", "__builtin_dynamic_object_size",
                                                      "__builtin_classify_type", "__builtin_types_compatible_p" };
                const char* const text = tape_ident_text(cc->tape->names, cc->data[at]);
                for (uint32_t f = 0; f < sizeof(folded) / sizeof(folded[0]); f += 1)
                {
                    unknown = unknown || strcmp(text, folded[f]) == 0;
                }
                unknown = unknown || strncmp(text, "__builtin_", 10) != 0;
            }
        }
    }
    return unfoldable && (!unknown || settled);
}

// A const aggregate local's initializer of constants, its tokens [start, end) (#4252: main_unit_backend.c's
// `const IrSizes sizes = { .instruction_count = 6, ... }`, whose member a narrowing reads): a brace list of a
// structure's members, each in its order or designated by its name, or of an array's elements, in order or designated
// by a literal index. An integer member's value that is a literal, a negated one or an enumerator (or those or'd,
// tape_cc_init_row_parse_val) is known; another value (an operator's, a float's, a braced list's or a string's) is
// passed over to its comma, its member kept as one the path doesn't know. Kept in TapeCC.const_members from `*first`;
// false, and nothing kept, where it reads otherwise: a union's, a designator of more than one step, an aggregate member
// without its braces (whose elided braces would move the members after it).
static __attribute__((noinline, cold)) bool tape_cc_const_local_members(TapeCC* cc, uint32_t type, uint32_t start, uint32_t end, uint32_t* first)
{
    const uint8_t* const kinds = cc->kinds;
    const uint32_t* const data = cc->data;
    const TapeType* const entry = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const bool plain = (type & BUSTER_TAPE_TYPE_DEPTH) == 0;
    const bool array = plain && entry->kind == TAPE_TYPE_ARRAY;
    const bool record = plain && entry->kind == TAPE_TYPE_STRUCT;
    uint32_t count = cc->const_member_count;
    uint32_t pos = start;
    uint32_t index = 0;
    bool ok = (array || record) && kinds[pos] == TAPE_LBRACE;
    bool open = ok;
    pos += 1;
    *first = count;
    while (ok && open && pos < end)
    {
        if (kinds[pos] == TAPE_RBRACE)
        {
            open = false;
            pos += 1;
        }
        else
        {
            if (record && kinds[pos] == TAPE_DOT && kinds[pos + 1u] == TAPE_IDENT && kinds[pos + 2u] == TAPE_ASSIGN)
            {
                uint32_t found = UINT32_MAX;
                for (uint32_t m = 0; m < entry->count; m += 1)
                {
                    found = found == UINT32_MAX && cc->members[entry->first + m].name == data[pos + 1u] ? m : found;
                }
                index = found;
                pos += 3u;
            }
            else if (array && kinds[pos] == TAPE_LBRACKET && (kinds[pos + 1u] == TAPE_INT || kinds[pos + 1u] == TAPE_INT_PATTERN) && kinds[pos + 2u] == TAPE_RBRACKET &&
                     kinds[pos + 3u] == TAPE_ASSIGN)
            {
                index = data[pos + 1u];
                pos += 4u;
            }
            else if (kinds[pos] == TAPE_DOT || kinds[pos] == TAPE_LBRACKET)
            {
                ok = false;
            }
            const uint32_t member_type = !ok || index >= entry->count ? 0u : (record ? cc->members[entry->first + index].type : entry->inner);
            const uint32_t member_class = tape_cc_class(cc, member_type);
            const bool aggregate = member_class == TAPE_CLASS_RECORD || member_class == TAPE_CLASS_ARRAY;
            ok = ok && index < entry->count && count < BUSTER_TAPE_CONST_MEMBERS && (!aggregate || kinds[pos] == TAPE_LBRACE || kinds[pos] == TAPE_STRING);
            const uint32_t value_start = pos;
            int64_t value = 0;
            uint32_t value_type = 0;
            bool known = false;
            if (ok && tape_class_in(member_class, BUSTER_TAPE_CLASSES_INTEGER))
            {
#if BUSTER_TAPE_DWARF
                // (The enumerators' uses the initializer's own walk recorded.)
                uint32_t used_enums[128];
                uint32_t used_enum_count = 0;
                known = tape_cc_init_row_parse_val(cc, kinds, data, cc->bindings, &pos, &value, &value_type, used_enums, &used_enum_count);
#else
                known = tape_cc_init_row_parse_val(cc, kinds, data, cc->bindings, &pos, &value, &value_type);
#endif
                known = known && (kinds[pos] == TAPE_COMMA || kinds[pos] == TAPE_RBRACE);
            }
            if (ok && !known)
            {
                // Passed over to its comma or the list's end, at its own depth.
                uint32_t depth = 0;
                pos = value_start;
                while (pos < end && !(depth == 0 && (kinds[pos] == TAPE_COMMA || kinds[pos] == TAPE_RBRACE)))
                {
                    depth += (uint32_t)(kinds[pos] == TAPE_LBRACE || kinds[pos] == TAPE_LPAREN || kinds[pos] == TAPE_LBRACKET);
                    depth -= (uint32_t)(depth != 0 && (kinds[pos] == TAPE_RBRACE || kinds[pos] == TAPE_RPAREN || kinds[pos] == TAPE_RBRACKET));
                    pos += 1;
                }
                ok = pos < end && pos != value_start;
            }
            if (ok)
            {
                const uint32_t size = tape_cc_size(cc, member_type);
                const uint32_t offset = record ? cc->members[entry->first + index].offset : index * size;
                cc->const_members[count] = (TapeConstMember){ .value = known ? tape_imm_normalize(member_class, value) : 0, .offset = offset, .size = size, .known = known };
                count += 1;
                index += 1;
                pos += (uint32_t)(kinds[pos] == TAPE_COMMA);
            }
        }
    }
    ok = ok && !open && pos == end;
    cc->const_member_count = ok ? count : cc->const_member_count;
    return ok;
}

// A const local's note (#4252, TapeConstLocal), at its declaration's end: a scalar integer's constant initializer gives
// its value (in the local's class), an aggregate's of constants its members' (tape_cc_const_local_members), one clang
// can't fold says so (tape_cc_initializer_unfoldable over its tokens, [start, end)), and every other const local is
// noted unknown, so that its slot's older note isn't found for it.
// A local pointer const itself, its initializer's tokens [start, end) (#4252): its binding marked
// BUSTER_TAPE_LOCAL_CONST_POINTER unless the initializer is surely a run-time value, a call's or one made from a
// local's or a parameter's name (a member's name, after `.` or `->`, is none), which clang can't fold a read through.
// Any other initializer keeps the read a folded one, which a narrowing conversion of it leaves for (#4584).
static __attribute__((noinline, cold)) void tape_cc_const_pointer_note(TapeCC* cc, uint32_t name, uint32_t start, uint32_t end)
{
    bool runtime = false;
    for (uint32_t k = start; k < end && !runtime; k += 1)
    {
        if (cc->kinds[k] == TAPE_IDENT && (k == start || (cc->kinds[k - 1u] != TAPE_DOT && cc->kinds[k - 1u] != TAPE_ARROW)))
        {
            runtime = cc->kinds[k + 1u] == TAPE_LPAREN || cc->bindings[cc->data[k]].kind == TAPE_VALUE_LOCAL;
        }
    }
    cc->bindings[name].sym |= runtime ? 0u : BUSTER_TAPE_LOCAL_CONST_POINTER;
}

static __attribute__((noinline, cold)) void tape_cc_const_local_note(TapeCC* cc, uint32_t name, uint32_t type, uint32_t start, uint32_t end)
{
    const TapeValue* const local = cc->bindings + name;
    const uint32_t cls = tape_cc_class(cc, type);
    uint32_t state = BUSTER_TAPE_CONST_LOCAL_UNKNOWN;
    int64_t value = 0;
    uint32_t first = 0;
    // (The function's first note restarts its members, as the function's start restarted the notes.)
    cc->const_member_count = cc->const_local_count == 0 ? 0u : cc->const_member_count;
    // (A record's or an array's, all of whose members and elements clang folds or none: its initializer is one constant to
    // clang, which a value that isn't makes none.)
    if (tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) && cc->init_runtime == 0 && tape_class_in(tape_cc_class(cc, cc->init_type), BUSTER_TAPE_CLASSES_INTEGER))
    {
        state = BUSTER_TAPE_CONST_LOCAL_VALUE;
        value = tape_imm_normalize(cls, cc->init_imm);
    }
    else if ((tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) || cls == TAPE_CLASS_RECORD || cls == TAPE_CLASS_ARRAY) && cc->init_runtime != 0 &&
             tape_cc_initializer_unfoldable(cc, start, end))
    {
        state = BUSTER_TAPE_CONST_LOCAL_RUNTIME;
    }
    else if ((cls == TAPE_CLASS_RECORD || cls == TAPE_CLASS_ARRAY) && cc->init_runtime == 0 && cc->const_local_count < BUSTER_TAPE_CONST_LOCALS &&
             tape_cc_const_local_members(cc, type, start, end, &first))
    {
        state = BUSTER_TAPE_CONST_LOCAL_MEMBERS;
    }
    if (cc->const_local_count < BUSTER_TAPE_CONST_LOCALS)
    {
        cc->const_locals[cc->const_local_count] = (TapeConstLocal){ .value = value, .disp = local->disp, .size = tape_cc_size(cc, type), .reg = local->reg, .state = (uint8_t)state,
                                                                    .first = (uint16_t)first, .count = (uint16_t)(cc->const_member_count - first) };
        cc->const_local_count += 1;
    }
    else
    {
        cc->const_local_count = BUSTER_TAPE_CONST_LOCALS + 1u;
    }
}

// A transparent_union attribute on a declarator (glibc's __SOCKADDR_ARG): a typedef of a union. A parameter of it takes
// any of its members and is passed as its first. Where every member is a pointer, that is the first member's type, which
// the name is given (an argument of another member's type is converted to it, where clang stores it as it is). Other
// members mark the union itself (c_tape_transparent.c, #4243), under its tag and its other names too, and the name
// stays the union's; where clang ignores the attribute (under -w, which keeps its warning quiet) it stays a plain
// union. Out of tape_cc_declaration, whose other declarations never come here.
static __attribute__((noinline, cold)) uint32_t tape_cc_transparent_typedef(TapeCC* cc, const TapeSpec* spec, uint32_t type, uint32_t cls, uint32_t name)
{
    const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    uint32_t result = type;
    bool pointers = false;
    if (spec->storage != TAPE_STORAGE_TYPEDEF || cls != TAPE_CLASS_RECORD || record->kind != TAPE_TYPE_UNION || record->count == 0)
    {
        tape_cc_bail(cc, "a transparent_union attribute on anything but a union's typedef");
    }
    else
    {
        pointers = true;
        for (uint32_t m = 0; m < record->count; m += 1)
        {
            pointers = pointers && tape_cc_class(cc, cc->members[record->first + m].type) == TAPE_CLASS_PTR;
        }
        if (!pointers)
        {
            tape_cc_transparent_mark(cc, type);
        }
    }
    if (pointers && (record->marks & BUSTER_TAPE_MARK_TRANSPARENT) == 0 && cc->bail == NULL)
    {
        result = cc->members[record->first].type;
        if (cc->transparent_count < 4u)
        {
            cc->transparent_types[cc->transparent_count] = result;
            cc->transparent_unions[cc->transparent_count] = type;
            cc->transparent_names[cc->transparent_count] = name;
            cc->transparent_count += 1;
        }
    }
    return result;
}

static bool tape_cc_declaration(TapeCC* cc)
{
    TapeSpec spec;
    const bool local = cc->scope_depth != 0;
    if (tape_cc_peek(cc, 0) == TAPE_KW_STATIC_ASSERT)
    {
        tape_cc_static_assertion(cc);
        return true;
    }
    // A [[gnu::weakref(...)]](s) before the specifiers (#4245, tape_cc_bracket_weakref): the specifiers' attributes,
    // written first, so their name is the first given as __attribute__'s there are (tape_cc_weakref).
    TapeAttributes bracket = { 0 };
    const bool bracketed = tape_cc_peek(cc, 0) == TAPE_LBRACKET && tape_cc_peek(cc, 1) == TAPE_LBRACKET;
    if (bracketed)
    {
        tape_cc_bracket_weakref(cc, &bracket);
    }
    bool specified = tape_cc_specifiers_single(cc, &spec);
    if (!specified)
    {
        // (Where the declaration starts, and the window it starts in, for a typeof or an __auto_type: #4249.)
        // (Where the declaration starts, its tokens held while its specifiers are read, and the types there were, for
        // a typeof or an __auto_type the specifiers leave at, and the tags they define: #4249, #4622.)
        uint32_t start;
        uint32_t outer;
        BUSTER_TAPE_HOLD_BEGIN(cc, start, outer);
        const uint32_t types = cc->type_count;
        specified = tape_cc_specifiers(cc, &spec);
        if (__builtin_expect(cc->bail == tape_cc_typeof_wanted, 0))
        {
            // A typeof or an __auto_type whose type isn't known yet: read ahead, then the specifiers again.
            specified = tape_cc_typeof_retry(cc, &spec, start, types);
        }
        cc->hold = (cc->hold + outer) | (0u - (uint32_t)(outer == UINT32_MAX));
    }
    if (bracketed && !specified && cc->bail == NULL)
    {
        tape_cc_bail(cc, "a [[gnu::weakref]] without declaration specifiers");
    }
    if (bracketed && specified && cc->bail == NULL)
    {
        spec.attributes.alias = bracket.alias | (spec.attributes.alias & BUSTER_TAPE_ALIAS_WEAKREF);
        spec.attributes.flags |= bracket.flags;
    }
    if (!specified)
    {
        return false;
    }
    const bool block_storage = spec.storage == TAPE_STORAGE_AUTO || spec.storage == TAPE_STORAGE_REGISTER;
    if (__builtin_expect(!local && block_storage, 0))
    {
        tape_cc_bail(cc, "auto or register storage at file scope");
        return true;
    }
    if ((spec.flags & BUSTER_TAPE_SPEC_THREAD) != 0)
    {
        tape_cc_thread_declaration(cc, &spec, local);
        return true;
    }
    const bool function_specified = tape_cc_function_specified(&spec);
    bool more = tape_cc_peek(cc, 0) != TAPE_SEMI;
    if (__builtin_expect(!more, 0) && ((spec.flags & (BUSTER_TAPE_SPEC_TAGGED | BUSTER_TAPE_SPEC_ENUMERATORS)) == 0 || spec.storage != TAPE_STORAGE_NONE ||
                                       (spec.flags & (BUSTER_TAPE_SPEC_CONST | BUSTER_TAPE_SPEC_VOLATILE | BUSTER_TAPE_SPEC_RESTRICT)) != 0 ||
                                       (spec.bits & BUSTER_TAPE_SPEC_ATOMIC) != 0 || function_specified))
    {
        // A declaration without declarators declares a tag, an enum's constants or nothing; a storage class or a
        // qualifier (_Atomic's too, #4711) on one is ignored. Both are clang's -Wmissing-declarations (#3820).
        tape_cc_bail(cc, "a declaration that declares nothing, or a tag's with a storage class or a qualifier");
    }
    else if (__builtin_expect(!more, 0) && (spec.attributes.flags | spec.attributes.aligned | spec.attributes.mode | spec.attributes.format | spec.attributes.nonnull) != 0)
    {
        // An attribute or _Alignas before a tag's keyword in a declaration of the tag alone: clang ignores it, "place
        // it after struct" (-Wignored-attributes, #4344).
        tape_cc_bail_warning(cc, "an attribute or _Alignas before a tag's keyword in a declaration without declarators (-Wignored-attributes)");
    }
    bool was_function = false;
    bool later_declarator = false;     // a declarator after the declaration's first: no definition's (#4710)
    cc->register_params = 0;
    cc->array_params = 0;
    cc->const_params = 0;
    while (more && cc->bail == NULL)
    {
        TapeDeclarator declarator;
        const uint32_t star_arrays = cc->star_arrays;
        // (Its outermost array's size the folder doesn't read is read by the engine there, c_tape_constants.c; a block's
        // object's or typedef's may be variable, c_tape_vla.c. Tape_cc_declaration_declarator's pieces, so the plain
        // and fast declarators pay nothing for a typeof in a parameter's type (#4622): only the complex reader's
        // declarators hold their tokens and take the tests below.)
        memset(&declarator, 0, sizeof(declarator));
        declarator.type = spec.type;
        declarator.label = 1;
#if BUSTER_TAPE_DWARF
        cc->dwarf->declarator_base = cc->dwarf->spec_type == spec.type ? cc->dwarf->spec_dtype : spec.type;
#endif
        if (tape_cc_plain_declarator(cc, spec.type, &declarator.type, &declarator.name, &declarator.own_const))
        {
#if BUSTER_TAPE_DWARF
            declarator.dtype = cc->dwarf->declarator_dtype;
            declarator.place = cc->dwarf->declarator_place;
#endif
        }
        else if (!tape_cc_fast_fn_declarator(cc, spec.type, &declarator))
        {
            // (Held while it is read, as the specifiers' were, so a typeof in a parameter's type can be read
            // ahead afterwards and this declarator read again from its start, at any window size (#4622).)
            uint32_t declarator_at;
            uint32_t declarator_outer;
            BUSTER_TAPE_HOLD_BEGIN(cc, declarator_at, declarator_outer);
            const uint32_t declarator_unplaced = cc->cleanups != NULL ? cc->cleanups->unplaced : 0u;
            const uint32_t declarator_named = cc->typeof_named;
            tape_cc_declaration_complex(cc, spec.type, &declarator, &spec);
            if (__builtin_expect(cc->bail == tape_cc_typeof_wanted, 0))
            {
                // A typeof in a parameter's type: read ahead at its token, this declarator again (c_tape_typeof.c, #4622).
                tape_cc_typeof_retry_declarator(cc, spec.type, &declarator, &spec, declarator_at, declarator_unplaced);
            }
            if (__builtin_expect(cc->bail == NULL && cc->typeof_named != declarator_named, 0) &&
                tape_cc_typeof_declarator_named(cc, declarator_at, cc->pos))
            {
                // A typeof of a name the specifier reader took in the declarator named its own parameter: the outer
                // binding isn't clang's there (c_tape_typeof.c, #4622).
                tape_cc_bail(cc, tape_cc_typeof_wanted);
            }
            {
                const uint32_t after = cc->pos;
                BUSTER_TAPE_HOLD_END(cc, declarator_at, declarator_outer);
                cc->pos = after;
            }
        }
        if (cc->header_held != 0)
        {
            tape_cc_header_take(cc);
        }
        const uint32_t name = declarator.name;
        uint32_t type = declarator.type;
        // A pointer const itself, by its declarator or by its specifiers' typedef (`const IP p`), says so on its
        // binding, whose handle can't (#3820).
        const uint8_t own_const = (uint8_t)(((uint32_t)(declarator.own_const != 0) | ((uint32_t)(spec.own_const != 0) & (uint32_t)(type == spec.type))) * BUSTER_TAPE_VALUE_OWN_CONST);
        uint32_t cls = tape_cc_class(cc, type);
        const uint32_t wanted_align = declarator.attributes.aligned > spec.attributes.aligned ? declarator.attributes.aligned : spec.attributes.aligned;
        const uint32_t mode = declarator.attributes.mode != 0 ? declarator.attributes.mode : spec.attributes.mode;
        // _Alignas on a register object is clang's error (#4332).
        if (__builtin_expect(spec.storage == TAPE_STORAGE_REGISTER && ((spec.attributes.flags | declarator.attributes.flags) & BUSTER_TAPE_ATTR_ALIGNAS) != 0, 0))
        {
            tape_cc_bail(cc, "_Alignas on a register object");
        }
        if (__builtin_expect(mode != 0, 0))
        {
            if (spec.auto_type != 0 && (mode & (BUSTER_TAPE_MODE_VECTOR | 0xffu)) != 0)
            {
                // A mode or a vector_size on __auto_type, among its specifiers or on its declarator: clang's error
                // ("mode attribute only supported for integer and floating-point types", "invalid vector element
                // type"), whatever the type it would deduce (#1844's fixtures).
                tape_cc_bail(cc, "a mode or vector_size attribute on an __auto_type (clang's error)");
                type = BUSTER_TAPE_T_UNSUPPORTED;
            }
            else if ((mode & BUSTER_TAPE_MODE_VECTOR) != 0)
            {
                type = tape_cc_vector_typedef(cc, type, &spec, &declarator);
                cls = tape_cc_class(cc, type);
            }
            else if ((mode & BUSTER_TAPE_MODE_TRANSPARENT) != 0)
            {
                type = tape_cc_transparent_typedef(cc, &spec, type, cls, name);
                cls = tape_cc_class(cc, type);
            }
            else if (cls != TAPE_CLASS_UNSUPPORTED)
            {
                // A mode attribute: the integer of that size with the declared type's signedness.
                static const uint8_t signed_basics[9] = { 0, TAPE_BASIC_SCHAR, TAPE_BASIC_SHORT, 0, TAPE_BASIC_INT, 0, 0, 0, TAPE_BASIC_LONG };
                const uint32_t size = mode & 0xffu;
                // A mode whose kind isn't the type's (`int` with DF, `double` with SI, a pointer's) is clang's error
                // (#4351); one the path has no integer for is a type it doesn't have, which a use leaves for.
                const bool matches = (mode & BUSTER_TAPE_MODE_FLOAT) != 0 ? tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT | BUSTER_TAPE_CLASSES_COMPLEX) || cls == TAPE_CLASS_F80 :
                                                                            tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER);
                if (!matches)
                {
                    tape_cc_bail(cc, "a mode attribute whose kind isn't its type's");
                }
                if (!matches || size > 8u || !tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) || cls == TAPE_CLASS_BOOL)
                {
                    type = BUSTER_TAPE_T_UNSUPPORTED;
                }
                else
                {
                    type = BUSTER_TAPE_TYPE(signed_basics[size] + (tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) ? 0u : 1u));
                }
                cls = tape_cc_class(cc, type);
            }
        }
        tape_cc_atomic_annotation(cc, type, wanted_align);
        const uint32_t declared_flags = spec.attributes.flags | declarator.attributes.flags;
        const bool declares_function = cls == TAPE_CLASS_FUNCTION && spec.storage != TAPE_STORAGE_TYPEDEF;
        // An attribute clang refuses on what this declares (#4351), asked first: its reason, an error's, comes before
        // a warning's.
        if (__builtin_expect((declared_flags & BUSTER_TAPE_ATTR_REFUSED) != 0, 0))
        {
            tape_cc_attribute_refusals(cc, &spec, &declarator.attributes, type);
        }
        if (__builtin_expect((spec.attributes.alias | declarator.attributes.alias | spec.attributes.format_args | declarator.attributes.format_args) != 0, 0) && !declares_function)
        {
            tape_cc_declaration_aliased(cc, &spec, &declarator.attributes, type, local);
        }
        // An attribute clang takes on another kind of declaration alone, or a deprecated declaration that isn't a
        // function's (#4344): one test of the declarator's attributes, a function's asking less.
        if (__builtin_expect((declared_flags & ((declares_function ? BUSTER_TAPE_ATTR_FUNCTION_ASKED : BUSTER_TAPE_ATTR_SUBJECT) |
                                                 BUSTER_TAPE_ATTR_PACKED)) != 0 ||
                                 tape_cc_rare(cc, &spec.attributes)->sentinel != 0 || tape_cc_rare(cc, &declarator.attributes)->sentinel != 0,
                             0))
        {
            const TapeSubject subject = declares_function ? TAPE_SUBJECT_FUNCTION :
                                        spec.storage == TAPE_STORAGE_TYPEDEF ? TAPE_SUBJECT_TYPEDEF :
                                        spec.storage == TAPE_STORAGE_EXTERN ? TAPE_SUBJECT_EXTERN :
                                        local && spec.storage != TAPE_STORAGE_STATIC ? TAPE_SUBJECT_AUTOMATIC : TAPE_SUBJECT_OBJECT;
            type = tape_cc_attribute_subject(cc, declared_flags, type, subject, (spec.flags & BUSTER_TAPE_SPEC_INLINE) != 0,
                                             tape_cc_rare(cc, &spec.attributes)->sentinel != 0 ||
                                                 tape_cc_rare(cc, &declarator.attributes)->sentinel != 0);
        }
        // A format on a block's pointer to a function: clang checks the calls through it, which name no symbol the
        // path keeps a mark for (#4725; wider: one never called).
        if (__builtin_expect((spec.attributes.format | declarator.attributes.format) != 0, 0) && !declares_function && local && spec.storage != TAPE_STORAGE_TYPEDEF)
        {
            tape_cc_bail_warning(cc, "a format attribute on a block's pointer to a function, whose calls the path doesn't check (-Wformat)");
        }
        if (__builtin_expect(((spec.attributes.flags | declarator.attributes.flags) & BUSTER_TAPE_ATTR_ALIGNAS) != 0, 0) && spec.storage != TAPE_STORAGE_TYPEDEF &&
            cls != TAPE_CLASS_FUNCTION && wanted_align != 0 && wanted_align < tape_cc_align(cc, type))
        {
            // A local or static local asking less than its type's alignment: clang's error, as at file scope (#4330).
            tape_cc_bail(cc, "_Alignas asking less than the type's alignment");
        }
        if (name == 0)
        {
            tape_cc_bail(cc, "a declaration without a name");
        }
        else if (__builtin_expect(!local && cc->raw_funcs_visible != 0 && cc->bindings[name].kind == TAPE_VALUE_NONE, 0))
        {
            const uint32_t rf_idx = tape_cc_find_raw_func(cc, name);
            if (rf_idx != UINT32_MAX)
            {
                tape_cc_materialize_raw_func(cc, name, rf_idx);
            }
        }
        if (cc->bail != NULL || name == 0)
        {
            // error already recorded
        }
        else if (__builtin_expect(function_specified && (cls != TAPE_CLASS_FUNCTION || spec.storage == TAPE_STORAGE_TYPEDEF), 0))
        {
            tape_cc_bail(cc, "a function specifier outside a function declaration");
        }
        else if (__builtin_expect(local && (spec.storage == TAPE_STORAGE_TYPEDEF || (cls != TAPE_CLASS_FUNCTION && spec.storage != TAPE_STORAGE_EXTERN)) &&
                                  tape_cc_linkage_binding(cc->bindings + name, cc->globals[name]), 0) && tape_cc_binding_in_block(cc, name))
        {
            tape_cc_bail(cc, "a local declaration conflicts with a declaration with linkage in the same scope");
        }
        else if (__builtin_expect(cc->scope_depth == 0 && tape_cc_kind_changes(cc->bindings[name].kind, spec.storage == TAPE_STORAGE_TYPEDEF), 0))
        {
            tape_cc_bail(cc, "a file-scope name declared again as another kind of symbol");
        }
        else if (__builtin_expect((uint32_t)local & (uint32_t)(cc->bindings[name].kind != TAPE_VALUE_NONE), 0) && tape_cc_block_again(cc, name, spec.storage, type, cls))
        {
            // A block's name declared again in its block as another kind, or a typedef or a static again (#4713): it left.
        }
        else if (spec.storage != TAPE_STORAGE_TYPEDEF && spec.storage != TAPE_STORAGE_STATIC && (!local || cls == TAPE_CLASS_FUNCTION || spec.storage == TAPE_STORAGE_EXTERN) &&
                 cc->globals[name] == 0 &&
                 (cls != TAPE_CLASS_FUNCTION || cc->request == NULL || !cc->request->quiet || __builtin_expect(tape_cc_leaf_candidate(cc, name) || tape_cc_builtin_spelled(cc, name), 0)) &&
                 tape_cc_library_declaration(cc, name, type, cls))
        {
            // A first declaration with external linkage that the full pipeline checks against the library or as main (#4383),
            // or of a builtin's name (#4721): it left, with its reason.
        }
        else if (spec.storage == TAPE_STORAGE_TYPEDEF)
        {
            if (__builtin_expect(((spec.attributes.flags | declarator.attributes.flags) & (BUSTER_TAPE_ATTR_WEAK | BUSTER_TAPE_ATTR_MUST_USE | BUSTER_TAPE_ATTR_ALIGNAS)) != 0, 0))
            {
                // weak is a variable's or a function's: on a typedef it is ignored (-Wignored-attributes, #3820). A
                // warn_unused_result typedef makes the calls of the functions that return it must-use ones, which
                // the path's call marks don't carry. _Alignas on a typedef is clang's error.
                tape_cc_bail(cc, "a weak attribute on a typedef (-Wignored-attributes), a warn_unused_result one, or _Alignas");
            }
            if (wanted_align > tape_cc_align(cc, type) && cls == TAPE_CLASS_RECORD && tape_cc_type_complete(cc, type))
            {
                // A record type with a larger alignment of its own: a copy of the record, its members found under it too.
                TapeType copy = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT];
                if (copy.kind == TAPE_TYPE_STRUCT || copy.kind == TAPE_TYPE_UNION)
                {
                    copy.inner = tape_record_origin(&copy, type >> BUSTER_TAPE_TYPE_SHIFT);
                }
                copy.align = wanted_align;
                copy.size = (copy.size + wanted_align - 1u) & ~(wanted_align - 1u);
                copy.abi = copy.size > 16u ? BUSTER_TAPE_ABI_MEMORY : copy.abi;
                const uint32_t aligned = tape_cc_type_new(cc, copy, TAPE_CLASS_RECORD);
                tape_cc_members_flatten(cc, aligned >> BUSTER_TAPE_TYPE_SHIFT, type, 0, (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_PACKED) != 0, UINT32_MAX);
                type = aligned | (type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS);
            }
            else if (wanted_align > tape_cc_align(cc, type) && cls != TAPE_CLASS_UNSUPPORTED)
            {
                tape_cc_bail(cc, "a typedef with an alignment of its own");
            }
            else if (__builtin_expect(wanted_align != 0 && wanted_align < tape_cc_align(cc, type), 0) && cls != TAPE_CLASS_UNSUPPORTED)
            {
                type = tape_cc_aligned_view(cc, type, wanted_align);
            }
            // A file-scope typedef named again must name the same type (#3820): another handle is looked at.
            if (__builtin_expect(cc->scope_depth == 0 && cc->bindings[name].kind == TAPE_VALUE_TYPEDEF && cc->bindings[name].type != type, 0))
            {
                tape_cc_typedef_again(cc, cc->bindings[name].type, type);
            }
            if (__builtin_expect(cc->forward_enum_count != 0, 0))
            {
                tape_cc_enum_forward_typedef(cc, name, type);
            }
            // A typedef of an enum without a tag names it (#3820).
            if (__builtin_expect(type >= BUSTER_TAPE_ENUM_HANDLE, 0))
            {
                tape_cc_enum_name(cc, type, name);
            }
            // A variable array's typedef is in scope as its objects are (c_tape_vla.c).
            if (__builtin_expect(cls == TAPE_CLASS_ARRAY && tape_cc_is_variable(cc, type), 0))
            {
                tape_cc_vla_typedef(cc);
            }
#if BUSTER_TAPE_DWARF
            // (A type the declaration changed after its declarator, a vector's or an aligned record's, is spelled by its handle;
            // a scalar's aligned view, which -g's types don't tell from its scalar, by the declarator's type.)
            const bool spelled = type == declarator.type || tape_cc_unview(cc, type) != type;
            tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_TYPEDEF, .flags = own_const, .sym = tape_dwarf_typedef(cc, name, spelled ? declarator.dtype : type, declarator.place) });
#else
            // (The typedef its specifiers named where the declarator added nothing to it: the typedefs that spell the
            // whole type, whose names __builtin_dump_struct's formats read, c_tape_dump.c.)
            const uint32_t parent = tape_cc_unqualified(declarator.type) == tape_cc_unqualified(spec.type) ? spec.named : 0u;
            tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_TYPEDEF, .flags = own_const, .sym = parent });
#endif
            // A deprecated typedef's name (#4252) is no type's to any reader from here on: clang speaks where the name
            // is used (-Wdeprecated-declarations), and each such place then leaves the unit, as a name that is no
            // type's where a type is read or as this kind where an operand is (tape_cc_operand_ident_slow). Wider: a
            // use inside a system header, or by another deprecated declaration, is silent in clang. With -w the name
            // is the type's. A block's leaves where it is declared: only a file-scope name's later declarations are
            // asked what they change (tape_cc_kind_changes).
            if (__builtin_expect((declared_flags & BUSTER_TAPE_ATTR_DEPRECATED) != 0, 0) && tape_cc_printable(cc, BUSTER_C_TAPE_QUIET_DEPRECATED_DECLARATIONS))
            {
                if (cc->scope_depth == 0)
                {
                    cc->bindings[name].kind = TAPE_VALUE_DEPRECATED;
                }
                else
                {
                    tape_cc_bail(cc, "a block's deprecated typedef (-Wdeprecated-declarations)");
                }
            }
            if (local)
            {
                BUSTER_TAPE_WALL_LOCAL(cc, name, BUSTER_TAPE_WALL_DECLARE_TYPEDEF, type, false, &spec.attributes, &declarator.attributes);
            }
        }
        else if (cls == TAPE_CLASS_FUNCTION && (block_storage || (local && spec.storage == TAPE_STORAGE_STATIC)))
        {
            // (static on a block's function is clang's error too, #4332.)
            tape_cc_bail(cc, "auto or register storage on a function, or static on a block's");
        }
        else if (cls == TAPE_CLASS_FUNCTION)
        {
            if (__builtin_expect(name == cc->id_main, 0))
            {
                tape_cc_check_main(cc, type, (spec.flags & BUSTER_TAPE_SPEC_INLINE) != 0, spec.storage == TAPE_STORAGE_STATIC,
                                   (spec.attributes.flags & BUSTER_TAPE_ATTR_NORETURN_SPEC) != 0);
            }
            const uint32_t sym = tape_cc_global_symbol(cc, name, type, &spec, &declarator.attributes, true);
            if (__builtin_expect(cc->bail == NULL && (tape_cc_rare(cc, &spec.attributes)->diagnose | tape_cc_rare(cc, &declarator.attributes)->diagnose) != 0, 0))
            {
                // The error or warning attribute (#4744): remember the symbol for its calls' sake; a call of it
                // leaves where clang diagnoses it (tape_cc_call). On anything but a function the refusal above
                // already left.
                if (cc->diagnose_count < sizeof(cc->diagnose_syms) / sizeof(cc->diagnose_syms[0]))
                {
                    cc->diagnose_syms[cc->diagnose_count] = sym + 1u;
                    cc->diagnose_count += 1;
                }
                else
                {
                    tape_cc_bail(cc, "a function declared with the error or warning attribute");
                }
            }
            if (cc->bail == NULL)
            {
                tape_cc_bind(cc, name, tape_cc_global_binding(cc, sym));
                if (!local)
                {
                    BUSTER_TAPE_WALL_FILE(cc, name, (cc->compiled->syms[sym].flags & BUSTER_TAPE_SYM_STATIC) != 0, (spec.flags & BUSTER_TAPE_SPEC_INLINE) != 0,
                                          &spec.attributes, &declarator.attributes, true);
                }
                if (tape_cc_peek(cc, 0) == TAPE_LBRACE)
                {
                    if (__builtin_expect((cc->compiled->sym_calls[sym] & BUSTER_TAPE_CALL_FORMAT) != 0, 0))
                    {
                        tape_cc_nonnull_definition(cc, sym, type);
                    }
                    if (__builtin_expect(later_declarator, 0))
                    {
                        // `int x, f(void) { ... }`: clang's "expected ';' after top level declarator" (#4710).
                        tape_cc_bail(cc, "a function definition after another declarator");
                    }
                    else if (declarator.attributes.asm_name != 0)
                    {
                        // An asm label on the definition (#4744): clang asks for the `;` there.
                        tape_cc_bail(cc, "an asm label on a function definition");
                    }
                    else if ((local || !declarator.function_params) && tape_cc_definition_refused(cc, local, declarator.attributes_after))
                    {
                        // A block's definition, or one through a typedef.
                    }
                    else if (cc->star_arrays != star_arrays)
                    {
                        tape_cc_bail(cc, "a function definition with a [*] parameter");
                    }
                    else if (cc->bail != NULL)
                    {
                        // A nonnull parameter left the unit (tape_cc_nonnull_definition): the body isn't compiled.
                    }
                    else if (__builtin_expect(((spec.attributes.flags | declarator.attributes.flags) & BUSTER_TAPE_ATTR_NODEBUG) != 0, 0) && spec.storage == TAPE_STORAGE_STATIC &&
                             tape_cc_system_token(cc))
                    {
                        // Only a system header's body is set aside unread (#4718): the intrinsic headers define
                        // thousands a unit uses a few of. The user's own is compiled below, at its definition,
                        // referred to or not, as clang checks it there.
                        tape_cc_defer(cc, sym, type, name);
                    }
                    else
                    {
                        // The body is the caller's to compile (tape_cc_compile): a block's declarations come here. A C99
                        // inline definition's is compiled under a symbol of its own (one that an earlier declaration
                        // made static is static: its name has internal linkage).
                        if (__builtin_expect(((spec.attributes.flags | declarator.attributes.flags) & BUSTER_TAPE_ATTR_NODEBUG) != 0, 0) && spec.storage == TAPE_STORAGE_STATIC)
                        {
                            // A deferred body reads with its builtins' names bound (tape_cc_defer_ensure, in
                            // tape_cc_defer); this one's is compiled here, so bind them here (#4718).
                            tape_cc_vector_builtins_bind(cc);
                        }
                        // Under GNU's inline semantics (#4251) it is an extern inline one's, and a plain inline
                        // definition is external.
                        const bool inline_definition = (spec.flags & BUSTER_TAPE_SPEC_INLINE) != 0 &&
                                                       spec.storage == (cc->gnu_inline ? TAPE_STORAGE_EXTERN : TAPE_STORAGE_NONE) &&
                                                       (cc->compiled->syms[sym].flags & BUSTER_TAPE_SYM_STATIC) == 0;
                        cc->pending_function = true;
                        cc->pending_sym = __builtin_expect(inline_definition, 0) ? tape_cc_inline_definition(cc, sym, name) : sym;
                        cc->pending_type = type;
                        cc->pending_name = name;
#if BUSTER_TAPE_DWARF
                        cc->dwarf->function_place = declarator.place;
#endif
                    }
                    was_function = true;
                    more = false;
                }
            }
        }
        else if (local && spec.storage != TAPE_STORAGE_STATIC && spec.storage != TAPE_STORAGE_EXTERN)
        {
            // An automatic object: a slot of the frame. A name that is a local already may be one of this scope's
            // (tape_cc_local_again). A weak one is clang's error, as its name has no linkage (#3820), and a cleanup's is
            // c_tape_cleanup.c's; one test finds all, a stack protector's (#4251) look at the object's type too.
            const uint32_t rare = (spec.attributes.flags | declarator.attributes.flags) & (BUSTER_TAPE_ATTR_WEAK | BUSTER_TAPE_ATTR_CLEANUP);
            const TapeValueKind bound = cc->bindings[name].kind;
            if (__builtin_expect((uint32_t)(bound == TAPE_VALUE_LOCAL) | (uint32_t)(bound == TAPE_VALUE_IND_SLOT) | rare | cc->stack_protector, 0))
            {
                if (rare != 0)
                {
                    tape_cc_local_attributes(cc, &spec, declarator.attributes.flags, name);
                }
                if (cc->stack_protector != 0)
                {
                    // (An array without a size takes its initializer's below, where it is looked at again.)
                    tape_cc_guard_object(cc, type);
                }
                if (bound == TAPE_VALUE_LOCAL || bound == TAPE_VALUE_IND_SLOT)
                {
                    tape_cc_local_again(cc, name);
                }
            }
            const bool flexible = cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0;
            const bool initialized = tape_cc_accept(cc, TAPE_ASSIGN);
            // A const automatic object without an initializer is left uninitialized (-Wdefault-const-init-var-unsafe,
            // #3820), and so is a struct's const field, a union's in it too (-Wdefault-const-init-field-unsafe): one
            // test of both, without a branch.
            const TapeType* const entry = &cc->types[type >> BUSTER_TAPE_TYPE_SHIFT];
            const uint32_t const_field = (uint32_t)(cls == TAPE_CLASS_RECORD) & (uint32_t)(entry->kind == TAPE_TYPE_STRUCT) & (uint32_t)((entry->qualified & BUSTER_TAPE_RECORD_CONST_INIT) != 0);
            if (__builtin_expect(!initialized, 0) && (((type & (BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST)) == BUSTER_TAPE_TYPE_CONST) | (own_const != 0) | const_field | (cls == TAPE_CLASS_ARRAY && tape_cc_const_base(cc, type))))
            {
                tape_cc_bail(cc, const_field != 0 ? "an automatic struct with a const field without an initializer (-Wdefault-const-init-field-unsafe)" :
                                                    "a const automatic object without an initializer (-Wdefault-const-init-var-unsafe)");
            }
            if (flexible && initialized)
            {
                const uint32_t first = tape_cc_peek(cc, 0);
                uint32_t elements = 0;
                if (first == TAPE_STRING || (first == TAPE_LBRACE && tape_cc_peek(cc, 1) == TAPE_STRING && tape_cc_is_char_array(cc, type)))
                {
                    // The literals' bytes, counted over the adjacent tokens.
                    uint32_t ahead = first == TAPE_LBRACE;
                    elements = 1;
                    while (tape_cc_peek(cc, ahead) == TAPE_STRING)
                    {
                        elements += cc->tape->strings[cc->data[cc->pos + ahead]].length;
                        ahead += 1;
                    }
                }
                else if (first == TAPE_LBRACE)
                {
                    elements = tape_cc_count_initializers(cc);
                }
                else
                {
                    tape_cc_bail(cc, "an array without a size initialized by an expression");
                }
#if BUSTER_TAPE_DWARF
                {
                    const uint32_t sized = tape_cc_array_of(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner, elements, false);
                    tape_dwarf_array_sized(cc, sized, type);
                    type = sized;
                }
#else
                type = tape_cc_array_of(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner, elements, false);
#endif
                if (__builtin_expect(cc->stack_protector != 0, 0))
                {
                    // (Its size the initializer's: -fstack-protector's char array of 8 bytes or more, #4251.)
                    tape_cc_guard_object(cc, type);
                }
            }
            if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_VOID || !tape_cc_type_complete(cc, type))
            {
                if (__builtin_expect(cls == TAPE_CLASS_ARRAY && tape_cc_is_variable(cc, type), 0))
                {
                    tape_cc_vla_local(cc, name, type, &spec, &declarator, initialized);
                }
                else
                {
                    tape_cc_bail(cc, "a local object of a type the path doesn't lay out (_Complex, an incomplete type)");
                }
            }
            else
            {
                const uint32_t size = tape_cc_size(cc, type);
                uint32_t align = tape_cc_object_align(cc, type, cls, size, wanted_align);
                if (align > 16u)
                {
                    // A vector's object is at 16: its code moves it unaligned (c_tape_vector.c). Any other is placed
                    // at its alignment at run time, through a slot that holds its address.
                    if (tape_cc_is_vector(cc, type))
                    {
                        align = 16;
                    }
                    else
                    {
                        if (initialized && (spec.storage == TAPE_STORAGE_REGISTER || declarator.attributes.asm_name != 0))
                        {
                            tape_cc_bail(cc, "an over-aligned register or asm-labelled local with an initializer");
                        }
                        tape_cc_overaligned_local(cc, name, type, align);
                        BUSTER_TAPE_WALL_LOCAL(cc, name, BUSTER_TAPE_WALL_DECLARE_AUTOMATIC, type, initialized, &spec.attributes, &declarator.attributes);
                        if (cc->bail == NULL)
                        {
#if BUSTER_TAPE_DWARF
                            tape_dwarf_local(cc, name, type == declarator.type || (declarator.dtype & BUSTER_TAPE_DTYPE_SUGAR) != 0 ? declarator.dtype : type, declarator.place, &cc->bindings[name]);
#endif
                            if (initialized)
                            {
                                TapeInitTarget target = { .indirect = true, .base = (int32_t)cc->bindings[name].sym };
                                cc->init_runtime = 0;
                                const uint32_t known_made = cc->vector_known_stored;
                                const bool braced = tape_cc_peek(cc, 0) == TAPE_LBRACE;
                                TapeSeq seq;
                                BUSTER_TAPE_SEQ_BEGIN(cc, seq);
                                tape_cc_initializer(cc, &target, type, NULL);
                                BUSTER_TAPE_SEQ_END(cc, seq, BUSTER_TAPE_SEQ_SOLE(cc) & (uint32_t)(cc->kinds[cc->seq_start + seq.offset] != TAPE_LBRACE));
                                if (cc->vectors_made != 0)
                                {
                                    tape_cc_vector_declared(cc, name, type, braced ? cc->init_runtime == 0 : cc->vector_known_stored != known_made, false);
                                }
                                BUSTER_TAPE_WALL_INITIALIZED(cc, name);
                            }
                        }
                        align = 0;
                    }
                }
                if (align != 0)
                {
                    // A home (#3820) takes a byte of the frame, its slot's place among the scope's (tape_cc_local_again).
                    // A cleanup's variable is none: its address is its function's argument (c_tape_cleanup.c).
                    const uint32_t allowed = BUSTER_TAPE_HOME_ALLOWED(cls, type) & (uint32_t)(align <= size) & (uint32_t)(declarator.attributes.asm_name == 0) & (uint32_t)(rare == 0);
                    uint32_t home;
                    BUSTER_TAPE_HOME_TAKE(cc, name, allowed, home);
                    const uint32_t homed = 0u - (uint32_t)(home != 0);
                    const uint32_t room = (size & ~homed) | (1u & homed);
                    const uint32_t room_align = (align & ~homed) | (1u & homed);
                    cc->locals = (int32_t)(((uint32_t)cc->locals + room + room_align - 1u) & ~(room_align - 1u));
                    if ((uint32_t)cc->locals > (uint32_t)cc->frame_max)
                    {
                        cc->frame_max = cc->locals;
                    }
                    if (cc->temps < cc->locals)
                    {
                        cc->temps = cc->locals;
                    }
                    const int32_t at = -cc->locals;
                    // A register object's binding says so: its address isn't taken, nor an array's elements (#3820).
                    if (__builtin_expect(spec.storage == TAPE_STORAGE_REGISTER && cls == TAPE_CLASS_ARRAY, 0))
                    {
                        tape_cc_bail(cc, "a register array");
                    }
                    tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = (uint8_t)(home | (TAPE_RBP & ~homed)), .flags = own_const, .disp = at,
                                                        .sym = (uint32_t)(spec.storage == TAPE_STORAGE_REGISTER) * BUSTER_TAPE_LOCAL_REGISTER });
                    BUSTER_TAPE_STREAM_LOCAL(cc, &cc->bindings[name]);
                    BUSTER_TAPE_WALL_LOCAL(cc, name, BUSTER_TAPE_WALL_DECLARE_AUTOMATIC, type, initialized, &spec.attributes, &declarator.attributes);
#if BUSTER_TAPE_DWARF
                    // (An array its initializer sized is spelled by its handle, which has the size.)
                    tape_dwarf_local(cc, name, type == declarator.type || (declarator.dtype & BUSTER_TAPE_DTYPE_SUGAR) != 0 ? declarator.dtype : type, declarator.place, &cc->bindings[name]);
#endif
                    if (declarator.attributes.asm_name != 0)
                    {
                        // Only a register variable's label names its register: clang ignores an automatic one's, with
                        // a warning (#3820).
                        if (spec.storage != TAPE_STORAGE_REGISTER)
                        {
                            tape_cc_bail(cc, "an asm label on an automatic variable, which clang ignores");
                        }
                        tape_cc_asm_local(cc, name, at, declarator.attributes.asm_name);
                    }
                    if (initialized)
                    {
                        TapeInitTarget target = { .is_static = false, .reg = (uint8_t)(home != 0 ? home : TAPE_RBP), .base = at };
                        cc->init_runtime = 0;
                        const uint32_t known_made = cc->vector_known_stored;
                        const bool braced = tape_cc_peek(cc, 0) == TAPE_LBRACE;
                        // One full expression, a brace list's elements unsequenced with each other whatever its value.
                        TapeSeq seq;
                        BUSTER_TAPE_SEQ_BEGIN(cc, seq);
                        tape_cc_initializer(cc, &target, type, NULL);
                        const uint32_t initializer_start = cc->seq_start + seq.offset;
                        BUSTER_TAPE_SEQ_END(cc, seq, BUSTER_TAPE_SEQ_SOLE(cc) & (uint32_t)(cc->kinds[cc->seq_start + seq.offset] != TAPE_LBRACE));
                        if (__builtin_expect(cc->vectors_made != 0, 0))
                        {
                            tape_cc_vector_declared(cc, name, type, braced ? cc->init_runtime == 0 : cc->vector_known_stored != known_made, false);
                        }
                        BUSTER_TAPE_WALL_INITIALIZED(cc, name);
                        // A const object clang folds to zero, as a divisor (tape_cc_const_zero): a scalar the constant 0
                        // initialized, an aggregate (an array's elements const) constants initialized; not a pointer
                        // const itself.
                        // (Without a branch but an array's, which the compile's count would count at each declaration.)
                        uint32_t element = type;
                        if (cls == TAPE_CLASS_ARRAY)
                        {
                            while (tape_cc_class(cc, element) == TAPE_CLASS_ARRAY)
                            {
                                element = cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].inner;
                            }
                        }
                        // (A scalar's one store: the constant 0 where init_runtime is clear and init_imm is 0.)
                        const uint32_t scalar = ((BUSTER_TAPE_CLASSES_INTEGER >> cls) & 1u) & (uint32_t)(cc->init_runtime == 0) & (uint32_t)(cc->init_imm == 0);
                        const uint32_t aggregate = (uint32_t)(cls == TAPE_CLASS_ARRAY || cls == TAPE_CLASS_RECORD) & (cc->init_runtime ^ 1u);
                        const uint32_t constant = (uint32_t)((element & (BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_BASE_QUALIFIERS)) == BUSTER_TAPE_TYPE_CONST);
                        cc->bindings[name].sym |= constant * (scalar | aggregate) * BUSTER_TAPE_LOCAL_CONST_ZERO |
                                                  constant * BUSTER_TAPE_LOCAL_CONST_KNOWN |
                                                  constant * (cc->init_runtime ^ 1u) * BUSTER_TAPE_LOCAL_CONST_FOLDED;
                        // (A pointer const itself shares the test: a read through it may be folded, #4252.)
                        if (__builtin_expect((constant | own_const) != 0, 0))
                        {
                            if (constant != 0)
                            {
                                tape_cc_const_local_note(cc, name, type, initializer_start, cc->pos);
                            }
                            else if (cls == TAPE_CLASS_PTR)
                            {
                                tape_cc_const_pointer_note(cc, name, initializer_start, cc->pos);
                            }
                        }
                    }
                }
            }
        }
        else if (local && spec.storage == TAPE_STORAGE_STATIC)
        {
            // A function's static object: a symbol of its own, named after it. A weak one is clang's error (#3820).
            if (__builtin_expect(((spec.attributes.flags | declarator.attributes.flags) & BUSTER_TAPE_ATTR_WEAK) != 0, 0))
            {
                tape_cc_bail(cc, "a weak declaration with internal linkage");
            }
            const uint32_t sym = tape_cc_local_static_symbol(cc, name, type);
            if (sym != 0)
            {
                tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_GLOBAL, .flags = own_const, .sym = sym });
                BUSTER_TAPE_WALL_LOCAL(cc, name, BUSTER_TAPE_WALL_DECLARE_STATIC, type, false, &spec.attributes, &declarator.attributes);
                const bool initialized = tape_cc_accept(cc, TAPE_ASSIGN);
                if (((declarator.attributes.flags | spec.attributes.flags) & BUSTER_TAPE_ATTR_PLACED) != 0)
                {
                    tape_cc_placed(cc, sym, &spec, &declarator.attributes, false, false);
                }
                tape_cc_define_static(cc, sym, type, tape_cc_object_const(cc, type), initialized, wanted_align);
                cc->bindings[name].type = cc->compiled->syms[sym].type;
                if (__builtin_expect(cc->vectors_made != 0, 0) && initialized)
                {
                    tape_cc_vector_declared(cc, name, cc->bindings[name].type, true, true);
                }
#if BUSTER_TAPE_DWARF
                tape_dwarf_local(cc, name, (declarator.dtype & BUSTER_TAPE_DTYPE_SUGAR) != 0 ? declarator.dtype : cc->bindings[name].type, declarator.place, &cc->bindings[name]);
#endif
            }
        }
        else
        {
            // An object with linkage.
            const uint32_t sym = tape_cc_global_symbol(cc, name, type, &spec, &declarator.attributes, false);
            if (cc->bail == NULL)
            {
                tape_cc_bind(cc, name, tape_cc_global_binding(cc, sym));
                cc->bindings[name].flags = own_const;
                if (!local)
                {
                    BUSTER_TAPE_WALL_FILE(cc, name, (cc->compiled->syms[sym].flags & BUSTER_TAPE_SYM_STATIC) != 0, false, &spec.attributes, &declarator.attributes, false);
                }
                const bool initialized = tape_cc_accept(cc, TAPE_ASSIGN);
                if (initialized || spec.storage != TAPE_STORAGE_EXTERN)
                {
                    // An extern object's initializer at file scope: -Wextern-initializer (#4333).
                    if (__builtin_expect(initialized && spec.storage == TAPE_STORAGE_EXTERN && !local, 0))
                    {
                        tape_cc_bail_warning(cc, "an extern object with an initializer (-Wextern-initializer)");
                    }
                    if (local)
                    {
                        tape_cc_bail(cc, "an object with linkage defined in a block");
                    }
                    else
                    {
                        TapeObjSym* const symbol = cc->compiled->syms + sym;
                        const bool tentative_again = !initialized && (symbol->flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE)) != 0;
                        const uint32_t wanted = (symbol->extra_flags & BUSTER_TAPE_SYM_ARRAY_ALIGN) != 0 ? symbol->align : wanted_align;
                        if (!tentative_again)
                        {
                            tape_cc_define_static(cc, sym, symbol->type, tape_cc_object_const(cc, symbol->type), initialized, wanted);
                        }
                        cc->bindings[name].type = cc->compiled->syms[sym].type;
                        if (__builtin_expect(cc->vectors_made != 0, 0) && initialized)
                        {
                            tape_cc_vector_declared(cc, name, cc->bindings[name].type, true, true);
                        }
                        if (__builtin_expect(cc->compiled->default_visibility != 0 && cc->pic, 0) && (symbol->extra_flags & BUSTER_TAPE_SYM_VISIBLE) == 0 &&
                            cc->bindings[name].kind == TAPE_VALUE_GLOBAL_GOT)
                        {
                            // -fvisibility= (#4251): an object the unit defines without a visibility of its own, which the
                            // option hides, is no other module's: reached directly from here on, as clang's dso_local
                            // definition is (a use before the definition stays a GOT load, which a link relaxes). Only
                            // here, off the common path's bindings.
                            cc->bindings[name].kind = TAPE_VALUE_GLOBAL;
                        }
#if BUSTER_TAPE_DWARF
                        tape_dwarf_object(cc, sym, declarator.dtype, declarator.place, initialized);
#endif
                    }
                }
            }
        }
        if (more)
        {
            more = tape_cc_accept(cc, TAPE_COMMA);
            later_declarator = true;
#if BUSTER_TAPE_DWARF
            if (more)
            {
                // The next declarator's base as spelled is the declaration's, not the last specifiers read: an
                // initializer's type names (a cast's, sizeof's) or an attribute's came since.
                cc->dwarf->spec_type = spec.type;
                cc->dwarf->spec_dtype = spec.dtype;
            }
#endif
        }
    }
    if (!was_function)
    {
        tape_cc_expect(cc, TAPE_SEMI, "expected ; after a declaration");
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Statements.

static inline __attribute__((always_inline)) bool tape_cc_fast_modifiable(uint32_t type)
{
    return (type & (BUSTER_TAPE_TYPE_DEPTH | BUSTER_TAPE_TYPE_CONST)) != BUSTER_TAPE_TYPE_CONST && (type & BUSTER_TAPE_TYPE_VOLATILES) == 0;
}

static inline __attribute__((always_inline)) bool tape_cc_fast_int_fits(uint32_t cls, uint32_t val)
{
    bool fits = false;
    switch (cls)
    {
        case TAPE_CLASS_I32:
        case TAPE_CLASS_U32:
        case TAPE_CLASS_I64:
        case TAPE_CLASS_U64:
            fits = val <= 0x7fffffffu;
            break;
        case TAPE_CLASS_PTR:
            fits = val == 0;
            break;
        case TAPE_CLASS_U8:
            fits = val <= 255u;
            break;
        case TAPE_CLASS_I8:
            fits = val <= 127u;
            break;
        case TAPE_CLASS_U16:
            fits = val <= 65535u;
            break;
        case TAPE_CLASS_I16:
            fits = val <= 32767u;
            break;
        default:
            break;
    }
    return fits;
}

// Resolve `p->field` for direct statement/condition/return fast paths: requires non-volatile LOCAL pointer `p`
// pointing directly to a record, non-volatile GP member (never a bit-field). When `for_write` is true, also requires
// a non-const record and modifiable member type.
static inline __attribute__((always_inline)) bool tape_cc_fast_arrow(const TapeCC* cc, uint32_t ptr_id, uint32_t field_id, bool for_write,
                                                                     const TapeValue** out_p, uint32_t* out_type, uint32_t* out_cls, uint32_t* out_off)
{
    bool ok = false;
    const TapeValue* const p = cc->bindings + ptr_id;
    if (p->kind == TAPE_VALUE_LOCAL && (p->type & BUSTER_TAPE_TYPE_DEPTH) == 1u && (p->type & BUSTER_TAPE_TYPE_VOLATILES) == 0)
    {
        const uint32_t rec_type = p->type - 1u;
        if ((!for_write || ((rec_type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) == 0 &&
                            (cc->types[rec_type >> BUSTER_TAPE_TYPE_SHIFT].qualified & BUSTER_TAPE_RECORD_CONST_ASSIGN) == 0)) &&
            tape_cc_class(cc, rec_type) == TAPE_CLASS_RECORD)
        {
            const uint64_t member = tape_cc_member_find(cc, rec_type >> BUSTER_TAPE_TYPE_SHIFT, field_id);
            if (member != 0 && (member >> 63) == 0)
            {
                const uint32_t mtype = (uint32_t)member;
                const uint32_t mcls = tape_cc_class(cc, mtype);
                if (tape_class_in(mcls, BUSTER_TAPE_CLASSES_GP) && (mtype & BUSTER_TAPE_TYPE_VOLATILES) == 0 &&
                    (!for_write || tape_cc_fast_modifiable(mtype)))
                {
                    *out_p = p;
                    *out_type = mtype;
                    *out_cls = mcls;
                    *out_off = (uint32_t)(member >> 32) & BUSTER_TAPE_MEMBER_OFFSET_MASK;
                    ok = true;
                }
            }
        }
    }
    return ok;
}

// Resolve `s.field` on a local non-volatile struct/union for direct condition/statement fast paths (#3743).
static inline __attribute__((always_inline)) bool tape_cc_fast_dot(const TapeCC* cc, uint32_t rec_id, uint32_t field_id, bool for_write,
                                                                   const TapeValue** out_s, uint32_t* out_type, uint32_t* out_cls, uint32_t* out_off)
{
    bool ok = false;
    const TapeValue* const s = cc->bindings + rec_id;
    if (s->kind == TAPE_VALUE_LOCAL && (s->type & BUSTER_TAPE_TYPE_DEPTH) == 0 && (s->type & BUSTER_TAPE_TYPE_VOLATILES) == 0 &&
        (!for_write || ((s->flags & BUSTER_TAPE_VALUE_OWN_CONST) == 0 && (s->type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) == 0 &&
                        (cc->types[s->type >> BUSTER_TAPE_TYPE_SHIFT].qualified & BUSTER_TAPE_RECORD_CONST_ASSIGN) == 0)) &&
        tape_cc_class(cc, s->type) == TAPE_CLASS_RECORD)
    {
        const uint64_t member = tape_cc_member_find(cc, s->type >> BUSTER_TAPE_TYPE_SHIFT, field_id);
        if (member != 0 && (member >> 63) == 0)
        {
            const uint32_t mtype = (uint32_t)member;
            const uint32_t mcls = tape_cc_class(cc, mtype);
            if (tape_class_in(mcls, BUSTER_TAPE_CLASSES_GP) && (mtype & BUSTER_TAPE_TYPE_VOLATILES) == 0 &&
                (!for_write || tape_cc_fast_modifiable(mtype)))
            {
                *out_s = s;
                *out_type = mtype;
                *out_cls = mcls;
                *out_off = (uint32_t)(member >> 32) & BUSTER_TAPE_MEMBER_OFFSET_MASK;
                ok = true;
            }
        }
    }
    return ok;
}

// Whether an enumerator/immediate identifier binding `y` fits `lhs_type`/`lhs_cls` cleanly without diagnostics (#3743).
static inline __attribute__((always_inline)) bool tape_cc_fast_imm_compat(const TapeCC* cc, uint32_t lhs_type, uint32_t lhs_cls, const TapeValue* y, uint32_t* out_val)
{
    bool ok = false;
    if (y->kind == TAPE_VALUE_IMM && (y->flags & BUSTER_TAPE_VALUE_WIDE_POOL) == 0 && y->imm >= 0 && y->imm <= 0x7fffffff)
    {
        const uint32_t val = (uint32_t)y->imm;
        const uint32_t lbase = lhs_type & ~BUSTER_TAPE_TYPE_BASE_QUALIFIERS;
        const uint32_t rbase = y->type & ~BUSTER_TAPE_TYPE_BASE_QUALIFIERS;
        const bool same_enum = lbase == rbase && lhs_cls != TAPE_CLASS_PTR && lhs_cls != TAPE_CLASS_BOOL && tape_cc_fast_int_fits(lhs_cls, val);
        const bool plain_int = lhs_cls != TAPE_CLASS_PTR && lhs_cls != TAPE_CLASS_BOOL && lhs_type < BUSTER_TAPE_ENUM_HANDLE &&
                               tape_cc_class(cc, y->type) == TAPE_CLASS_I32 && tape_cc_fast_int_fits(lhs_cls, val);
        if (same_enum || plain_int)
        {
            *out_val = val;
            ok = true;
        }
    }
    return ok;
}

// A condition in parentheses at the current token: the chain of the jumps taken where it is false. Its constant, if it
// is one, in cc->condition.
static uint32_t tape_cc_condition(TapeCC* cc)
{
    uint32_t chain = 0;
    bool handled = false;
    cc->unreached_condition = 0;
#if !BUSTER_TAPE_STREAM && !BUSTER_TAPE_WALL
    if (__builtin_expect(cc->kinds[cc->pos] == TAPE_LPAREN && cc->dead == 0, 1))
    {
        uint64_t ks;
        memcpy(&ks, cc->kinds + cc->pos + 1u, 8);
        const uint32_t k0 = (uint8_t)ks;
        const uint32_t k1 = (uint8_t)(ks >> 8);
        const uint32_t k2 = (uint8_t)(ks >> 16);
        const uint32_t k3 = (uint8_t)(ks >> 24);
        const uint32_t k4 = (uint8_t)(ks >> 32);
        const uint32_t k5 = (uint8_t)(ks >> 40);
        if (k0 == TAPE_IDENT && k1 == TAPE_RPAREN)
        {
            const TapeValue* const x = cc->bindings + cc->data[cc->pos + 1u];
            if (x->kind == TAPE_VALUE_LOCAL && (x->type & BUSTER_TAPE_TYPE_VOLATILES) == 0)
            {
                const uint32_t cls = tape_cc_class(cc, x->type);
                if (tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
                {
                    tape_x_alu_mi(cc, TAPE_ALU_CMP, x, 0, tape_class_sizes[cls]);
                    chain = tape_cc_jump_if(cc, TAPE_CC_E, 0);
                    cc->pos += 3u;
                    handled = true;
                }
            }
        }
        else if (k0 == TAPE_BANG && k1 == TAPE_IDENT && k2 == TAPE_RPAREN)
        {
            const TapeValue* const x = cc->bindings + cc->data[cc->pos + 2u];
            if (x->kind == TAPE_VALUE_LOCAL && (x->type & BUSTER_TAPE_TYPE_VOLATILES) == 0)
            {
                const uint32_t cls = tape_cc_class(cc, x->type);
                if (tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
                {
                    tape_x_alu_mi(cc, TAPE_ALU_CMP, x, 0, tape_class_sizes[cls]);
                    chain = tape_cc_jump_if(cc, TAPE_CC_NE, 0);
                    cc->pos += 4u;
                    handled = true;
                }
            }
        }
        else if (k0 == TAPE_IDENT && k1 >= TAPE_LT && k1 <= TAPE_NE && k3 == TAPE_RPAREN)
        {
            const uint32_t x_id = cc->data[cc->pos + 1u];
            const TapeValue* const x = cc->bindings + x_id;
            if (x->kind == TAPE_VALUE_LOCAL && (x->type & BUSTER_TAPE_TYPE_VOLATILES) == 0)
            {
                const uint32_t cls = tape_cc_class(cc, x->type);
                if (BUSTER_TAPE_KIND_INT(k2))
                {
                    const uint32_t val = cc->data[cc->pos + 3u];
                    const bool ptr_ok = cls == TAPE_CLASS_PTR && val == 0 && (k1 == TAPE_EQ || k1 == TAPE_NE);
                    const bool int_ok = cls != TAPE_CLASS_PTR && cls != TAPE_CLASS_BOOL && tape_class_in(cls, BUSTER_TAPE_CLASSES_GP) &&
                                        x->type < BUSTER_TAPE_ENUM_HANDLE && tape_cc_fast_int_fits(cls, val) &&
                                        !(!tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) && val == 0 && (k1 == TAPE_LT || k1 == TAPE_GE));
                    if (ptr_ok || int_ok)
                    {
                        const uint32_t cc_true = tape_cc_of_token[k1][!tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED)];
                        tape_x_alu_mi(cc, TAPE_ALU_CMP, x, (int32_t)val, tape_class_sizes[cls]);
                        chain = tape_cc_jump_if(cc, cc_true ^ 1u, 0);
                        cc->pos += 5u;
                        handled = true;
                    }
                }
                else if (k2 == TAPE_IDENT)
                {
                    const uint32_t y_id = cc->data[cc->pos + 3u];
                    const TapeValue* const y = cc->bindings + y_id;
                    uint32_t eval = 0;
                    if (y_id != x_id && y->kind == TAPE_VALUE_LOCAL && (y->type & BUSTER_TAPE_TYPE_VOLATILES) == 0 &&
                        ((cls >= TAPE_CLASS_I32 && cls <= TAPE_CLASS_U64) || cls == TAPE_CLASS_PTR) &&
                        tape_cc_class(cc, y->type) == cls &&
                        (x->type == y->type || (cls != TAPE_CLASS_PTR && x->type < BUSTER_TAPE_ENUM_HANDLE && y->type < BUSTER_TAPE_ENUM_HANDLE) ||
                         (cls == TAPE_CLASS_PTR && (x->type & BUSTER_TAPE_TYPE_DEPTH) == 1u && (x->type & ~BUSTER_TAPE_TYPE_CONST) == (y->type & ~BUSTER_TAPE_TYPE_CONST))))
                    {
                        const bool wide = tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE);
                        const bool is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
                        tape_x_rm(cc, tape_x_load_ops[cls], TAPE_RAX, x, 0);
                        tape_x_rm(cc, 0x3b | (wide ? BUSTER_TAPE_X_W : 0u), TAPE_RAX, y, 0);
                        chain = tape_cc_jump_if(cc, tape_cc_of_token[k1][!is_signed] ^ 1u, 0);
                        cc->pos += 5u;
                        handled = true;
                    }
                    else if (tape_cc_fast_imm_compat(cc, x->type, cls, y, &eval) &&
                             !(!tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) && eval == 0 && (k1 == TAPE_LT || k1 == TAPE_GE)))
                    {
#if BUSTER_TAPE_DWARF
                        tape_dwarf_enumerator_used(cc, y_id);
#endif
                        const uint32_t cc_true = tape_cc_of_token[k1][!tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED)];
                        tape_x_alu_mi(cc, TAPE_ALU_CMP, x, (int32_t)eval, tape_class_sizes[cls]);
                        chain = tape_cc_jump_if(cc, cc_true ^ 1u, 0);
                        cc->pos += 5u;
                        handled = true;
                    }
                }
            }
        }
        else if (k0 == TAPE_IDENT && k1 == TAPE_ARROW && k2 == TAPE_IDENT)
        {
            const TapeValue* p = NULL;
            uint32_t mtype = 0;
            uint32_t mcls = 0;
            uint32_t moff = 0;
            if (k3 == TAPE_RPAREN && tape_cc_fast_arrow(cc, cc->data[cc->pos + 1u], cc->data[cc->pos + 3u], false, &p, &mtype, &mcls, &moff))
            {
                tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, p, 0);
                TapeValue mem = { .type = mtype, .kind = TAPE_VALUE_IND, .reg = TAPE_RAX, .disp = (int32_t)moff };
                tape_x_alu_mi(cc, TAPE_ALU_CMP, &mem, 0, tape_class_sizes[mcls]);
                chain = tape_cc_jump_if(cc, TAPE_CC_E, 0);
                cc->pos += 5u;
                handled = true;
            }
            else if (k3 >= TAPE_LT && k3 <= TAPE_NE && k5 == TAPE_RPAREN &&
                     (BUSTER_TAPE_KIND_INT(k4) || k4 == TAPE_IDENT) &&
                     tape_cc_fast_arrow(cc, cc->data[cc->pos + 1u], cc->data[cc->pos + 3u], false, &p, &mtype, &mcls, &moff))
            {
                if (BUSTER_TAPE_KIND_INT(k4))
                {
                    const uint32_t val = cc->data[cc->pos + 5u];
                    const bool ptr_ok = mcls == TAPE_CLASS_PTR && val == 0 && (k3 == TAPE_EQ || k3 == TAPE_NE);
                    const bool int_ok = mcls != TAPE_CLASS_PTR && mcls != TAPE_CLASS_BOOL && mtype < BUSTER_TAPE_ENUM_HANDLE && tape_cc_fast_int_fits(mcls, val) &&
                                        !(!tape_class_in(mcls, BUSTER_TAPE_CLASSES_SIGNED) && val == 0 && (k3 == TAPE_LT || k3 == TAPE_GE));
                    if (ptr_ok || int_ok)
                    {
                        const uint32_t cc_true = tape_cc_of_token[k3][!tape_class_in(mcls, BUSTER_TAPE_CLASSES_SIGNED)];
                        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, p, 0);
                        TapeValue mem = { .type = mtype, .kind = TAPE_VALUE_IND, .reg = TAPE_RAX, .disp = (int32_t)moff };
                        tape_x_alu_mi(cc, TAPE_ALU_CMP, &mem, (int32_t)val, tape_class_sizes[mcls]);
                        chain = tape_cc_jump_if(cc, cc_true ^ 1u, 0);
                        cc->pos += 7u;
                        handled = true;
                    }
                }
                else
                {
                    const uint32_t y_id = cc->data[cc->pos + 5u];
                    const TapeValue* const y = cc->bindings + y_id;
                    uint32_t eval = 0;
                    if (tape_cc_fast_imm_compat(cc, mtype, mcls, y, &eval) &&
                        !(!tape_class_in(mcls, BUSTER_TAPE_CLASSES_SIGNED) && eval == 0 && (k3 == TAPE_LT || k3 == TAPE_GE)))
                    {
#if BUSTER_TAPE_DWARF
                        tape_dwarf_enumerator_used(cc, y_id);
#endif
                        const uint32_t cc_true = tape_cc_of_token[k3][!tape_class_in(mcls, BUSTER_TAPE_CLASSES_SIGNED)];
                        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, p, 0);
                        TapeValue mem = { .type = mtype, .kind = TAPE_VALUE_IND, .reg = TAPE_RAX, .disp = (int32_t)moff };
                        tape_x_alu_mi(cc, TAPE_ALU_CMP, &mem, (int32_t)eval, tape_class_sizes[mcls]);
                        chain = tape_cc_jump_if(cc, cc_true ^ 1u, 0);
                        cc->pos += 7u;
                        handled = true;
                    }
                    else if (y->kind == TAPE_VALUE_LOCAL && (y->type & BUSTER_TAPE_TYPE_VOLATILES) == 0 &&
                             ((mcls >= TAPE_CLASS_I32 && mcls <= TAPE_CLASS_U64) || mcls == TAPE_CLASS_PTR) &&
                             tape_cc_class(cc, y->type) == mcls &&
                             (mtype == y->type || (mcls != TAPE_CLASS_PTR && mtype < BUSTER_TAPE_ENUM_HANDLE && y->type < BUSTER_TAPE_ENUM_HANDLE) ||
                              (mcls == TAPE_CLASS_PTR && (mtype & BUSTER_TAPE_TYPE_DEPTH) == 1u && (mtype & ~BUSTER_TAPE_TYPE_CONST) == (y->type & ~BUSTER_TAPE_TYPE_CONST))))
                    {
                        const bool wide = tape_class_in(mcls, BUSTER_TAPE_CLASSES_WIDE);
                        const bool is_signed = tape_class_in(mcls, BUSTER_TAPE_CLASSES_SIGNED);
                        tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, p, 0);
                        tape_x_rb_any(cc, tape_x_load_ops[mcls], TAPE_RAX, TAPE_RAX, (int32_t)moff, 0u);
                        tape_x_rm(cc, 0x3b | (wide ? BUSTER_TAPE_X_W : 0u), TAPE_RAX, y, 0);
                        chain = tape_cc_jump_if(cc, tape_cc_of_token[k3][!is_signed] ^ 1u, 0);
                        cc->pos += 7u;
                        handled = true;
                    }
                }
            }
        }
        else if (k0 == TAPE_IDENT && k1 == TAPE_DOT && k2 == TAPE_IDENT)
        {
            const TapeValue* s = NULL;
            uint32_t mtype = 0;
            uint32_t mcls = 0;
            uint32_t moff = 0;
            if (k3 == TAPE_RPAREN && tape_cc_fast_dot(cc, cc->data[cc->pos + 1u], cc->data[cc->pos + 3u], false, &s, &mtype, &mcls, &moff))
            {
                TapeValue mem = { .type = mtype, .kind = TAPE_VALUE_LOCAL, .reg = s->reg, .disp = s->disp + (int32_t)moff };
                tape_x_alu_mi(cc, TAPE_ALU_CMP, &mem, 0, tape_class_sizes[mcls]);
                chain = tape_cc_jump_if(cc, TAPE_CC_E, 0);
                cc->pos += 5u;
                handled = true;
            }
            else if (k3 >= TAPE_LT && k3 <= TAPE_NE && k5 == TAPE_RPAREN &&
                     (BUSTER_TAPE_KIND_INT(k4) || k4 == TAPE_IDENT) &&
                     tape_cc_fast_dot(cc, cc->data[cc->pos + 1u], cc->data[cc->pos + 3u], false, &s, &mtype, &mcls, &moff))
            {
                uint32_t val = 0;
                bool imm_ok = false;
                if (BUSTER_TAPE_KIND_INT(k4))
                {
                    val = cc->data[cc->pos + 5u];
                    const bool ptr_ok = mcls == TAPE_CLASS_PTR && val == 0 && (k3 == TAPE_EQ || k3 == TAPE_NE);
                    const bool int_ok = mcls != TAPE_CLASS_PTR && mcls != TAPE_CLASS_BOOL && mtype < BUSTER_TAPE_ENUM_HANDLE && tape_cc_fast_int_fits(mcls, val) &&
                                        !(!tape_class_in(mcls, BUSTER_TAPE_CLASSES_SIGNED) && val == 0 && (k3 == TAPE_LT || k3 == TAPE_GE));
                    imm_ok = ptr_ok || int_ok;
                }
                else
                {
                    const uint32_t y_id = cc->data[cc->pos + 5u];
                    const TapeValue* const y = cc->bindings + y_id;
                    imm_ok = tape_cc_fast_imm_compat(cc, mtype, mcls, y, &val) &&
                             !(!tape_class_in(mcls, BUSTER_TAPE_CLASSES_SIGNED) && val == 0 && (k3 == TAPE_LT || k3 == TAPE_GE));
#if BUSTER_TAPE_DWARF
                    if (imm_ok) { tape_dwarf_enumerator_used(cc, y_id); }
#endif
                }
                if (imm_ok)
                {
                    const uint32_t cc_true = tape_cc_of_token[k3][!tape_class_in(mcls, BUSTER_TAPE_CLASSES_SIGNED)];
                    TapeValue mem = { .type = mtype, .kind = TAPE_VALUE_LOCAL, .reg = s->reg, .disp = s->disp + (int32_t)moff };
                    tape_x_alu_mi(cc, TAPE_ALU_CMP, &mem, (int32_t)val, tape_class_sizes[mcls]);
                    chain = tape_cc_jump_if(cc, cc_true ^ 1u, 0);
                    cc->pos += 7u;
                    handled = true;
                }
            }
        }
        else if (k0 == TAPE_BANG && k1 == TAPE_IDENT && k2 == TAPE_ARROW && k3 == TAPE_IDENT && k4 == TAPE_RPAREN)
        {
            const TapeValue* p = NULL;
            uint32_t mtype = 0;
            uint32_t mcls = 0;
            uint32_t moff = 0;
            if (tape_cc_fast_arrow(cc, cc->data[cc->pos + 2u], cc->data[cc->pos + 4u], false, &p, &mtype, &mcls, &moff))
            {
                tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, p, 0);
                TapeValue mem = { .type = mtype, .kind = TAPE_VALUE_IND, .reg = TAPE_RAX, .disp = (int32_t)moff };
                tape_x_alu_mi(cc, TAPE_ALU_CMP, &mem, 0, tape_class_sizes[mcls]);
                chain = tape_cc_jump_if(cc, TAPE_CC_NE, 0);
                cc->pos += 6u;
                handled = true;
            }
        }
    }
#endif
    if (!handled)
    {
        tape_cc_expect(cc, TAPE_LPAREN, "expected ( before a condition");
        const uint8_t* const start = cc->cp;
        TapeSeq seq;
        BUSTER_TAPE_SEQ_BEGIN(cc, seq);
        tape_cc_expr(cc, 0);
        BUSTER_TAPE_SEQ_END(cc, seq, BUSTER_TAPE_SEQ_SOLE(cc));
        if (__builtin_expect(BUSTER_TAPE_CONDITION_QUESTIONED(cc), 0))
        {
            tape_cc_bail_warning(cc, BUSTER_TAPE_CONDITION_QUESTIONED_REASON);
        }
        BUSTER_TAPE_WALL_TRUTH(cc, cc->last);
        BUSTER_TAPE_STREAM_CONDITION(cc, NULL);
        TapeValue* const v = cc->vtop;
        const uint32_t cls = tape_cc_decay_truth(cc, v);
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH))
        {
            tape_cc_bail(cc, "a condition that isn't scalar");
        }
        else
        {
            tape_cc_to_flags(cc, v, cls);
            // A constant whose operand was tested before it, `n && 1` (true, with jumps to false) or `n || 0`, is none
            // clang's CFG knows: both branches are reached, and code after an if whose then-body returns too
            // (-Wreturn-type, #4733).
            // (Read only where the condition is a constant, which few are: G2.)
            cc->condition = BUSTER_TAPE_CONDITION_CONSTANT(v);
            if (__builtin_expect(cc->condition != BUSTER_TAPE_CONDITION_NONE, 0))
            {
                const uint32_t untested = (v->false_list != 0 ? BUSTER_TAPE_CONDITION_TRUE : 0u) | (v->true_list != 0 ? BUSTER_TAPE_CONDITION_FALSE : 0u);
                cc->condition &= ~untested;
            }
            // A constant clang's code doesn't fold (#4590): one of a pointer or a floating type, or one the path made
            // code for (`x && 0`): clang branches on it, and its branches are reached.
            const uint32_t integer = (uint32_t)tape_class_in(cls, BUSTER_TAPE_CLASSES_GP) & (uint32_t)(cls != TAPE_CLASS_PTR);
            cc->unreached_condition = (uint32_t)(cc->condition != BUSTER_TAPE_CONDITION_NONE) & ((integer ^ 1u) | (uint32_t)(cc->cp != start));
            chain = tape_cc_flags_branch_false(cc, v);
        }
        cc->vtop -= 1;
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a condition");
    }
    return chain;
}

static TapeControl* tape_cc_control_push(TapeCC* cc, uint32_t kind)
{
#if BUSTER_TAPE_DWARF
    // (The unit with debug information keeps the entry a full stack's push writes in its own state.)
    TapeControl* control = &cc->dwarf->control_overflow;
#else
    TapeControl* control = &cc->control_overflow;
#endif
    if (cc->control_count >= BUSTER_TAPE_CONTROL_STACK)
    {
        tape_cc_bail(cc, "statements nested too deep for the path");
    }
    else
    {
        control = cc->controls + cc->control_count;
        cc->control_count += 1;
    }
    // Field-wise init avoids a 32-byte YMM zero-store that would emit 85 vzerouppers across tape_cc_function (#3743).
    control->kind = (uint8_t)kind;
    control->flags = 0;
    control->switch_class = 0;
    control->break_list = 0;
    control->continue_list = 0;
    control->top = 0;
    control->a = 0;
    control->b = 0;
    control->c = 0;
    control->undo_mark = cc->undo_count;
    control->locals_mark = (uint32_t)cc->locals;
    control->enumerated = 0;
    control->constant = 0;
    control->serial = ++cc->control_serial;
#if BUSTER_TAPE_DWARF
    control->place = 0;
#endif
    BUSTER_TAPE_STREAM_CONTROL(cc, control);
    BUSTER_TAPE_WALL_CONTROL(cc);
    return control;
}

// An else taken by an if (`control`) that is, without braces, the body of an if, or of loops without braces in one
// (#3820): that if, still waiting for its own else, is marked; if it ends without one, the unit leaves.
static __attribute__((noinline, cold)) void tape_cc_dangling_else(TapeCC* cc, TapeControl* control)
{
    TapeControl* outer = control - 1;
    while (outer > cc->controls && (outer->kind == TAPE_CONTROL_WHILE || outer->kind == TAPE_CONTROL_FOR))
    {
        outer -= 1;
    }
    if (outer->kind == TAPE_CONTROL_IF)
    {
        outer->flags = (uint8_t)(outer->flags | BUSTER_TAPE_CONTROL_DANGLING);
    }
}

// Whether a musttail return's expression, from the token after `return` (at cc->pos) to its `;`, is one call: after
// any `__extension__` and parentheses around the whole, a name or a parenthesized expression that isn't a type name,
// then postfix operators (`[...]`, `.`, `->`), then the call's parentheses. No other call is in it (no `(` after a
// name, a `)` or a `]` but the call's own), so the return's first call is it (tape_cc_tail_call). Wider than clang:
// a cast of a call's operand, or a call in an argument, leaves.
static __attribute__((noinline, cold)) bool tape_cc_musttail_shape(TapeCC* cc)
{
    // The `;`, and each token's depth on the way.
    uint32_t end = 1;
    uint32_t depth = 0;
    bool ok = true;
    while (ok && !(tape_cc_peek(cc, end) == TAPE_SEMI && depth == 0))
    {
        const uint32_t kind = tape_cc_peek(cc, end);
        ok = kind != TAPE_EOF && kind != TAPE_END && end < 4096u;
        depth += (uint32_t)(kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE);
        depth -= (uint32_t)((kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE) && depth != 0);
        end += 1;
    }
    uint32_t low = 1;
    uint32_t high = end - 1u;
    while (ok && low < high && tape_cc_peek(cc, low) == TAPE_KW_EXTENSION)
    {
        low += 1;
    }
    bool wrapped = true;
    while (ok && wrapped && low < high && tape_cc_peek(cc, low) == TAPE_LPAREN && tape_cc_peek(cc, high) == TAPE_RPAREN && !tape_cc_starts_type_at(cc, low + 1u))
    {
        // Parentheses around the whole: the `(` at low closes at high.
        uint32_t open = 0;
        uint32_t at = low;
        bool closed_before = false;
        while (at <= high && !closed_before)
        {
            const uint32_t kind = tape_cc_peek(cc, at);
            open += (uint32_t)(kind == TAPE_LPAREN);
            open -= (uint32_t)(kind == TAPE_RPAREN);
            closed_before = open == 0 && at != high;
            at += 1;
        }
        wrapped = !closed_before;
        low += wrapped;
        high -= wrapped;
    }
    uint32_t calls = 0;
    uint32_t top_call = 0;
    uint32_t previous = TAPE_KW_RETURN;
    depth = 0;
    ok = ok && low <= high && (tape_cc_peek(cc, low) == TAPE_IDENT || (tape_cc_peek(cc, low) == TAPE_LPAREN && !tape_cc_starts_type_at(cc, low + 1u)));
    for (uint32_t at = low; at <= high && ok; at += 1)
    {
        const uint32_t kind = tape_cc_peek(cc, at);
        if (kind == TAPE_LPAREN && (previous == TAPE_IDENT || previous == TAPE_RPAREN || previous == TAPE_RBRACKET))
        {
            calls += 1;
            top_call = depth == 0 ? at : top_call;
        }
        // At the top level only postfix operators and their names join the callee.
        ok = depth != 0 || kind == TAPE_IDENT || kind == TAPE_LPAREN || kind == TAPE_RPAREN || kind == TAPE_LBRACKET || kind == TAPE_RBRACKET ||
             kind == TAPE_DOT || kind == TAPE_ARROW;
        depth += (uint32_t)(kind == TAPE_LPAREN || kind == TAPE_LBRACKET);
        depth -= (uint32_t)((kind == TAPE_RPAREN || kind == TAPE_RBRACKET) && depth != 0);
        previous = kind;
    }
    return ok && calls == 1 && top_call != 0 && tape_cc_peek(cc, high) == TAPE_RPAREN;
}

// A musttail return's own part (#4245), its attribute taken: the checks and the jump (tape_cc_tail_call) of
// tape_cc_musttail and tape_cc_bracket_musttail alike.
static __attribute__((noinline, cold)) void tape_cc_musttail_return(TapeCC* cc)
{
    if (cc->bail != NULL)
    {
    }
    else if (tape_cc_peek(cc, 0) != TAPE_KW_RETURN || tape_cc_peek(cc, 1) == TAPE_SEMI)
    {
        tape_cc_bail(cc, "a musttail attribute on anything but a return of a call (clang's error)");
    }
    else if (!tape_cc_musttail_shape(cc))
    {
        tape_cc_bail(cc, "a musttail return whose expression isn't one call the path makes a jump");
    }
    else if (cc->cleanups != NULL && cc->cleanups->count != 0)
    {
        tape_cc_bail(cc, "a musttail return past a cleanup (clang's error)");
    }
    else if (BUSTER_TAPE_STREAM || cc->stmt_expr_count != 0)
    {
        tape_cc_bail(cc, "a musttail return the typed stream or a statement expression doesn't follow");
    }
    else
    {
        cc->musttail = 1;
        tape_cc_return_value(cc);
        if (cc->musttail != 2)
        {
            tape_cc_bail(cc, "a musttail return whose call the path doesn't make a jump");
        }
        cc->musttail = 0;
        cc->unreachable = 1;
    }
}

// A musttail return (#4245): `__attribute__((musttail)) return f(x);`, the attribute named once or more and alone in
// its lists. The return's call is a jump (tape_cc_tail_call), and a return whose call isn't one the path jumps to (an
// argument's place, a record's result, another signature) leaves. The typed stream's sink doesn't follow it: its
// compile leaves. (-g's frame entries need nothing more: a jump's `leave` is a return's.) Clang's errors leave with it: the attribute on anything but a return of a call.
static __attribute__((noinline, cold)) void tape_cc_musttail(TapeCC* cc)
{
    bool more = true;
    while (more && cc->bail == NULL)
    {
        cc->pos += 3;
        while (tape_cc_peek(cc, 0) == TAPE_IDENT && tape_cc_attr_action(cc, cc->data[cc->pos]) == TAPE_ATTRIBUTE_MUSTTAIL && tape_cc_peek(cc, 1) == TAPE_COMMA)
        {
            cc->pos += 2;
        }
        if (!(tape_cc_peek(cc, 0) == TAPE_IDENT && tape_cc_attr_action(cc, cc->data[cc->pos]) == TAPE_ATTRIBUTE_MUSTTAIL && tape_cc_peek(cc, 1) == TAPE_RPAREN &&
              tape_cc_peek(cc, 2) == TAPE_RPAREN))
        {
            tape_cc_bail(cc, "a musttail attribute beside another, or with arguments");
        }
        cc->pos += 3;
        more = tape_cc_peek(cc, 0) == TAPE_KW_ATTRIBUTE && tape_cc_peek(cc, 1) == TAPE_LPAREN && tape_cc_peek(cc, 2) == TAPE_LPAREN;
    }
    tape_cc_musttail_return(cc);
}

// A [[clang::musttail]] return (#4245), its eight tokens (tape_cc_statement's) taken: the one spelling, alone and
// without arguments. A repeated, empty-argument or sibling form leaves there, where the GNU spelling's repetitions
// are taken above; the return's checks and jump are the same (tape_cc_musttail_return).
static __attribute__((noinline, cold)) void tape_cc_bracket_musttail(TapeCC* cc)
{
    if (!cc->request->c23)
    {
        // Before C23 the full pipeline warns on the list itself (#2409): leave where that warning may print.
        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_C23_EXTENSIONS, "[[]] attributes are a C23 extension (-Wc23-extensions)");
    }
    cc->pos += 8;
    tape_cc_musttail_return(cc);
}

// A fallthrough statement attribute, its semicolon taken (#3820): clang refuses one outside a switch, and one whose next
// statement isn't a case's label. A block's end may come between them (wider than clang where an else or a loop's end
// would lead to the label).
static __attribute__((noinline, cold)) void tape_cc_fallthrough_check(TapeCC* cc)
{
    bool inside = false;
    for (uint32_t i = cc->control_count; i != 0 && cc->controls[i - 1u].kind != TAPE_CONTROL_FUNCTION; i -= 1)
    {
        inside |= cc->controls[i - 1u].kind == TAPE_CONTROL_SWITCH;
    }
    uint32_t next = 0;
    while (tape_cc_peek(cc, next) == TAPE_RBRACE)
    {
        next += 1;
    }
    const uint32_t label = tape_cc_peek(cc, next);
    if (!inside || (label != TAPE_KW_CASE && label != TAPE_KW_DEFAULT))
    {
        tape_cc_bail(cc, "a fallthrough attribute outside a switch, or not before a case's label");
    }
}

// Whether the current token, in a function's body, stands at a block's start (its own or the function's), before the
// block's declarations and statements but after pragmas clang reads there too (pack's, the floating ones): the tokens
// before it, read back past those pragmas, end in the block's `{`. A look back that reaches the window's first token
// goes on in the window before it, as the refill kept its answer (cc->window_block_start); a deferred body's tokens
// start at its `{`. (No store at each `{` for the rare pragma: #4248's G2.)
#if !BUSTER_TAPE_VARIANT
// A test's: the look backs that reached the window's first token.
static uint32_t tape_block_starts_kept;
#endif
static bool tape_cc_block_start(const TapeCC* cc)
{
    uint32_t at = cc->pos;
    while (at != 0 && (cc->kinds[at - 1u] == TAPE_PRAGMA_FP || cc->kinds[at - 1u] == TAPE_PRAGMA_PACK))
    {
        at -= 1;
    }
#if !BUSTER_TAPE_VARIANT
    tape_block_starts_kept += at == 0;
#endif
    const uint32_t top = cc->controls[cc->control_count - 1u].kind;
    const bool braced = at != 0 ? cc->kinds[at - 1u] == TAPE_LBRACE : cc->window_block_start;
    return braced && (top == TAPE_CONTROL_BLOCK || top == TAPE_CONTROL_FUNCTION);
}

// A floating-point pragma (TAPE_PRAGMA_FP, the front's front_pragma_fp; #4248). Its place: file scope, or a block's
// start (tape_cc_block_start); anywhere else it is clang's error. float_control's push and pop are file scope's alone, and a pop
// with nothing pushed is clang's warning, which drops it. Its settings bind the state's slot (BUSTER_TAPE_FP_SLOT) as a
// declaration binds a name, so that a block's end restores the state its start had.
static __attribute__((noinline, cold)) void tape_cc_pragma_fp(TapeCC* cc, bool file_scope)
{
    const uint32_t data = cc->data[cc->pos];
    const uint32_t old = (uint32_t)cc->bindings[BUSTER_TAPE_FP_SLOT].imm;
    cc->fma_pragma |= (uint32_t)((data & BUSTER_TAPE_FP_CONTRACT) != 0);
    uint32_t state = old;
    if (!(file_scope || ((data & (BUSTER_TAPE_FP_PUSH | BUSTER_TAPE_FP_POP)) == 0 && tape_cc_block_start(cc))))
    {
        tape_cc_bail(cc, "a floating-point #pragma that isn't at file scope or a block's start, or a float_control push or pop in a block");
    }
    else if ((data & BUSTER_TAPE_FP_PUSH) != 0 && cc->fp_depth >= sizeof(cc->fp_stack))
    {
        tape_cc_bail(cc, "float_control pushes deeper than the path keeps");
    }
    else if ((data & BUSTER_TAPE_FP_POP) != 0 && cc->fp_depth == 0)
    {
        tape_cc_bail_warning(cc, "a float_control(pop) with nothing pushed (-Wignored-pragmas)");
    }
    else
    {
        if ((data & BUSTER_TAPE_FP_PUSH) != 0)
        {
            cc->fp_stack[cc->fp_depth] = (uint8_t)state;
            cc->fp_depth += 1;
        }
        if ((data & BUSTER_TAPE_FP_POP) != 0)
        {
            cc->fp_depth -= 1;
            state = cc->fp_stack[cc->fp_depth];
        }
        state = (data & BUSTER_TAPE_FP_SET_ENV) != 0 ? (state & ~BUSTER_TAPE_FP_ENV) | (data & BUSTER_TAPE_FP_ENV) : state;
        state = (data & BUSTER_TAPE_FP_SET_STRICT) != 0 ? (state & ~BUSTER_TAPE_FP_STRICT) | (data & BUSTER_TAPE_FP_STRICT) : state;
        state = (data & BUSTER_TAPE_FP_SET_EVAL) != 0 ? (state & ~BUSTER_TAPE_FP_EVAL) | (data & BUSTER_TAPE_FP_EVAL) : state;
        // (Contraction's value, #4252: the unit's for DEFAULT.)
        const uint32_t contraction = (data & BUSTER_TAPE_FP_CONTRACT_DEFAULT) != 0 ? 0u : (data & BUSTER_TAPE_FP_CONTRACT_ON) != 0 ? BUSTER_TAPE_FP_STATE_ON :
                                     (data & BUSTER_TAPE_FP_CONTRACT_FAST) != 0 ? BUSTER_TAPE_FP_STATE_FAST : BUSTER_TAPE_FP_STATE_OFF;
        state = (data & BUSTER_TAPE_FP_CONTRACT) != 0 ? (state & ~BUSTER_TAPE_FP_STATE_CONTRACT) | contraction : state;
        if (state != old)
        {
            tape_cc_bind(cc, BUSTER_TAPE_FP_SLOT, (TapeValue){ .kind = TAPE_VALUE_NONE, .imm = state });
            cc->fp_used = (uint8_t)(cc->fp_used | 1u | (file_scope ? 2u : 0u));
        }
    }
    cc->pos += 1;
}

// #pragma clang loop's tokens before a statement (#3820): their hints joined (tape_loop_hints_combine), and the statement
// a for, a while or a do, as clang requires. The hints change nothing the path makes.
static __attribute__((noinline, cold)) void tape_cc_pragma_loop(TapeCC* cc)
{
    bool refused = false;
    uint32_t mask = 0;
    while (tape_cc_peek(cc, 0) == TAPE_PRAGMA_LOOP)
    {
        mask = tape_loop_hints_combine(mask, cc->data[cc->pos], &refused);
        cc->pos += 1;
    }
    const uint32_t next = tape_cc_peek(cc, 0);
    if (refused || !(next == TAPE_KW_FOR || next == TAPE_KW_WHILE || next == TAPE_KW_DO))
    {
        tape_cc_bail(cc, "a #pragma clang loop without a loop after it, or with hints that don't combine");
    }
}

#if !BUSTER_TAPE_STREAM && !BUSTER_TAPE_WALL
// Fast path for identifier-led expression statements (`x = c;`, `x = y;`, `x = p->f;`, `x = s.f;`, `x++;`, `x += c;`,
// `p->f = c/y;`, `s.f = c/y;`): kept as a lean if-chain (no jump table) and out-of-line from tape_cc_function so the
// statement loop stays op-cache compact and avoids indirect-branch mispredictions (#4594).
static __attribute__((noinline)) bool tape_cc_expr_stmt_ident_fast(TapeCC* cc, uint32_t x_id, const TapeValue* x)
{
    bool handled = false;
    if (__builtin_expect(cc->dead == 0, 1))
    {
        uint64_t ks;
        memcpy(&ks, cc->kinds + cc->pos, 8);
        const uint32_t k1 = (uint8_t)(ks >> 8);
        const uint32_t k2 = (uint8_t)(ks >> 16);
        const uint32_t k3 = (uint8_t)(ks >> 24);
        const uint32_t k4 = (uint8_t)(ks >> 32);
        const uint32_t k5 = (uint8_t)(ks >> 40);
        if (k1 == TAPE_ASSIGN)
        {
            if (k3 == TAPE_SEMI)
            {
                if (x->kind == TAPE_VALUE_LOCAL && (x->flags & BUSTER_TAPE_VALUE_OWN_CONST) == 0 && tape_cc_fast_modifiable(x->type))
                {
                    const uint32_t cls = tape_cc_class(cc, x->type);
                    if (tape_class_in(cls, BUSTER_TAPE_CLASSES_PLAIN_STORE))
                    {
                        if (BUSTER_TAPE_KIND_INT(k2))
                        {
                            const uint32_t val = cc->data[cc->pos + 2u];
                            if ((cls == TAPE_CLASS_PTR ? val == 0 : x->type < BUSTER_TAPE_ENUM_HANDLE && tape_cc_fast_int_fits(cls, val)))
                            {
                                tape_x_mov_mi(cc, x, (int32_t)val, tape_class_sizes[cls]);
                                cc->pos += 4u;
                                handled = true;
                            }
                        }
                        else if (k2 == TAPE_IDENT)
                        {
                            const uint32_t y_id = cc->data[cc->pos + 2u];
                            const TapeValue* const y = cc->bindings + y_id;
                            uint32_t eval = 0;
                            if (y_id != x_id && y->kind == TAPE_VALUE_LOCAL && y->type == x->type)
                            {
                                tape_x_rb_any(cc, tape_x_load_ops[cls], TAPE_RAX, y->reg, y->disp, BUSTER_TAPE_X_HOME(y));
                                tape_x_rb_any(cc, tape_x_store_ops[cls], TAPE_RAX, x->reg, x->disp, BUSTER_TAPE_X_HOME(x));
                                cc->pos += 4u;
                                handled = true;
                            }
                            else if (tape_cc_fast_imm_compat(cc, x->type, cls, y, &eval))
                            {
#if BUSTER_TAPE_DWARF
                                tape_dwarf_enumerator_used(cc, y_id);
#endif
                                tape_x_mov_mi(cc, x, (int32_t)eval, tape_class_sizes[cls]);
                                cc->pos += 4u;
                                handled = true;
                            }
                        }
                    }
                }
            }
            else if (k2 == TAPE_IDENT && k3 == TAPE_ARROW && k4 == TAPE_IDENT && k5 == TAPE_SEMI)
            {
                const TapeValue* p = NULL;
                uint32_t mtype = 0;
                uint32_t mcls = 0;
                uint32_t moff = 0;
                if (x->kind == TAPE_VALUE_LOCAL && (x->flags & BUSTER_TAPE_VALUE_OWN_CONST) == 0 && tape_cc_fast_modifiable(x->type) &&
                    tape_cc_fast_arrow(cc, cc->data[cc->pos + 2u], cc->data[cc->pos + 4u], false, &p, &mtype, &mcls, &moff) &&
                    mtype == x->type && tape_class_in(mcls, BUSTER_TAPE_CLASSES_PLAIN_STORE))
                {
                    tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, p, 0);
                    tape_x_rb_any(cc, tape_x_load_ops[mcls], TAPE_RAX, TAPE_RAX, (int32_t)moff, 0u);
                    tape_x_rb_any(cc, tape_x_store_ops[mcls], TAPE_RAX, x->reg, x->disp, BUSTER_TAPE_X_HOME(x));
                    cc->pos += 6u;
                    handled = true;
                }
            }
            else if (k2 == TAPE_IDENT && k3 == TAPE_DOT && k4 == TAPE_IDENT && k5 == TAPE_SEMI)
            {
                const TapeValue* s = NULL;
                uint32_t mtype = 0;
                uint32_t mcls = 0;
                uint32_t moff = 0;
                if (x->kind == TAPE_VALUE_LOCAL && (x->flags & BUSTER_TAPE_VALUE_OWN_CONST) == 0 && tape_cc_fast_modifiable(x->type) &&
                    tape_cc_fast_dot(cc, cc->data[cc->pos + 2u], cc->data[cc->pos + 4u], false, &s, &mtype, &mcls, &moff) &&
                    mtype == x->type && tape_class_in(mcls, BUSTER_TAPE_CLASSES_PLAIN_STORE))
                {
                    tape_x_rb_any(cc, tape_x_load_ops[mcls], TAPE_RAX, s->reg, s->disp + (int32_t)moff, 0u);
                    tape_x_rb_any(cc, tape_x_store_ops[mcls], TAPE_RAX, x->reg, x->disp, BUSTER_TAPE_X_HOME(x));
                    cc->pos += 6u;
                    handled = true;
                }
            }
        }
        else if (k1 == TAPE_ARROW)
        {
            if (k2 == TAPE_IDENT && k3 == TAPE_ASSIGN && k5 == TAPE_SEMI)
            {
                const TapeValue* p = NULL;
                uint32_t mtype = 0;
                uint32_t mcls = 0;
                uint32_t moff = 0;
                if (tape_cc_fast_arrow(cc, x_id, cc->data[cc->pos + 2u], true, &p, &mtype, &mcls, &moff) &&
                    tape_class_in(mcls, BUSTER_TAPE_CLASSES_PLAIN_STORE))
                {
                    if (BUSTER_TAPE_KIND_INT(k4))
                    {
                        const uint32_t val = cc->data[cc->pos + 4u];
                        if ((mcls == TAPE_CLASS_PTR ? val == 0 : mtype < BUSTER_TAPE_ENUM_HANDLE && tape_cc_fast_int_fits(mcls, val)))
                        {
                            tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, p, 0);
                            const uint32_t sz = tape_class_sizes[mcls];
                            tape_x_rb_any(cc, sz == 1u ? 0xc6u : (sz == 8u ? 0xc7u | BUSTER_TAPE_X_W : 0xc7u), 0, TAPE_RAX, (int32_t)moff, 0u);
                            const int32_t imm = (int32_t)val;
                            memcpy(cc->cp, &imm, 4);
                            cc->cp += sz == 1u ? 1 : 4;
                            cc->pos += 6u;
                            handled = true;
                        }
                    }
                    else if (k4 == TAPE_IDENT)
                    {
                        const uint32_t y_id = cc->data[cc->pos + 4u];
                        const TapeValue* const y = cc->bindings + y_id;
                        uint32_t eval = 0;
                        if (y->kind == TAPE_VALUE_LOCAL && y->type == mtype)
                        {
                            // The value in r10, as the general path loads it: the -Wall unit, which has no fast
                            // statements, writes the plain unit's bytes (#4745).
                            tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, p, 0);
                            tape_x_rb_any(cc, tape_x_load_ops[mcls], TAPE_R10, y->reg, y->disp, BUSTER_TAPE_X_HOME(y));
                            tape_x_rb_any(cc, tape_x_store_ops[mcls], TAPE_R10, TAPE_RAX, (int32_t)moff, 0u);
                            cc->pos += 6u;
                            handled = true;
                        }
                        else if (tape_cc_fast_imm_compat(cc, mtype, mcls, y, &eval))
                        {
#if BUSTER_TAPE_DWARF
                            tape_dwarf_enumerator_used(cc, y_id);
#endif
                            tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, p, 0);
                            const uint32_t sz = tape_class_sizes[mcls];
                            tape_x_rb_any(cc, sz == 1u ? 0xc6u : (sz == 8u ? 0xc7u | BUSTER_TAPE_X_W : 0xc7u), 0, TAPE_RAX, (int32_t)moff, 0u);
                            const int32_t imm = (int32_t)eval;
                            memcpy(cc->cp, &imm, 4);
                            cc->cp += sz == 1u ? 1 : 4;
                            cc->pos += 6u;
                            handled = true;
                        }
                    }
                }
            }
        }
        else if (k1 == TAPE_INC || k1 == TAPE_DEC)
        {
            if (k2 == TAPE_SEMI && x->kind == TAPE_VALUE_LOCAL && (x->flags & BUSTER_TAPE_VALUE_OWN_CONST) == 0 &&
                tape_cc_fast_modifiable(x->type) && x->type < BUSTER_TAPE_ENUM_HANDLE)
            {
                const uint32_t cls = tape_cc_class(cc, x->type);
                if (cls >= TAPE_CLASS_I32 && cls <= TAPE_CLASS_U64)
                {
                    tape_x_alu_mi(cc, k1 == TAPE_INC ? TAPE_ALU_ADD : TAPE_ALU_SUB, x, 1, tape_class_sizes[cls]);
                    cc->pos += 3u;
                    handled = true;
                }
            }
        }
        else if (k1 == TAPE_PLUS_ASSIGN || k1 == TAPE_MINUS_ASSIGN)
        {
            if (k3 == TAPE_SEMI && x->kind == TAPE_VALUE_LOCAL && (x->flags & BUSTER_TAPE_VALUE_OWN_CONST) == 0 &&
                tape_cc_fast_modifiable(x->type) && x->type < BUSTER_TAPE_ENUM_HANDLE)
            {
                const uint32_t cls = tape_cc_class(cc, x->type);
                if (cls >= TAPE_CLASS_I32 && cls <= TAPE_CLASS_U64)
                {
                    uint32_t val = 0;
                    bool ok = false;
                    if (BUSTER_TAPE_KIND_INT(k2))
                    {
                        val = cc->data[cc->pos + 2u];
                        ok = val <= 0x7fffffffu;
                    }
                    else if (k2 == TAPE_IDENT)
                    {
                        const uint32_t y_id = cc->data[cc->pos + 2u];
                        ok = tape_cc_fast_imm_compat(cc, x->type, cls, cc->bindings + y_id, &val);
#if BUSTER_TAPE_DWARF
                        if (ok) { tape_dwarf_enumerator_used(cc, y_id); }
#endif
                    }
                    if (ok)
                    {
                        tape_x_alu_mi(cc, k1 == TAPE_PLUS_ASSIGN ? TAPE_ALU_ADD : TAPE_ALU_SUB, x, (int32_t)val, tape_class_sizes[cls]);
                        cc->pos += 4u;
                        handled = true;
                    }
                }
            }
        }
        else if (k1 == TAPE_DOT)
        {
            if (k2 == TAPE_IDENT && k3 == TAPE_ASSIGN && k5 == TAPE_SEMI)
            {
                const TapeValue* s = NULL;
                uint32_t mtype = 0;
                uint32_t mcls = 0;
                uint32_t moff = 0;
                if (tape_cc_fast_dot(cc, x_id, cc->data[cc->pos + 2u], true, &s, &mtype, &mcls, &moff) &&
                    tape_class_in(mcls, BUSTER_TAPE_CLASSES_PLAIN_STORE))
                {
                    if (BUSTER_TAPE_KIND_INT(k4))
                    {
                        const uint32_t val = cc->data[cc->pos + 4u];
                        if ((mcls == TAPE_CLASS_PTR ? val == 0 : mtype < BUSTER_TAPE_ENUM_HANDLE && tape_cc_fast_int_fits(mcls, val)))
                        {
                            TapeValue mem = { .type = mtype, .kind = TAPE_VALUE_LOCAL, .reg = s->reg, .disp = s->disp + (int32_t)moff };
                            tape_x_mov_mi(cc, &mem, (int32_t)val, tape_class_sizes[mcls]);
                            cc->pos += 6u;
                            handled = true;
                        }
                    }
                    else if (k4 == TAPE_IDENT)
                    {
                        const uint32_t y_id = cc->data[cc->pos + 4u];
                        const TapeValue* const y = cc->bindings + y_id;
                        uint32_t eval = 0;
                        if (y->kind == TAPE_VALUE_LOCAL && y->type == mtype)
                        {
                            tape_x_rb_any(cc, tape_x_load_ops[mcls], TAPE_RAX, y->reg, y->disp, BUSTER_TAPE_X_HOME(y));
                            tape_x_rb_any(cc, tape_x_store_ops[mcls], TAPE_RAX, s->reg, s->disp + (int32_t)moff, 0u);
                            cc->pos += 6u;
                            handled = true;
                        }
                        else if (tape_cc_fast_imm_compat(cc, mtype, mcls, y, &eval))
                        {
#if BUSTER_TAPE_DWARF
                            tape_dwarf_enumerator_used(cc, y_id);
#endif
                            TapeValue mem = { .type = mtype, .kind = TAPE_VALUE_LOCAL, .reg = s->reg, .disp = s->disp + (int32_t)moff };
                            tape_x_mov_mi(cc, &mem, (int32_t)eval, tape_class_sizes[mcls]);
                            cc->pos += 6u;
                            handled = true;
                        }
                    }
                }
            }
        }
    }
    return handled;
}
#endif

static inline __attribute__((always_inline)) bool tape_cc_expr_stmt_fast(TapeCC* cc)
{
    bool handled = false;
#if !BUSTER_TAPE_STREAM && !BUSTER_TAPE_WALL
    if (__builtin_expect(cc->dead == 0, 1))
    {
        const uint32_t k0 = cc->kinds[cc->pos];
        if (k0 == TAPE_IDENT)
        {
            const uint32_t x_id = cc->data[cc->pos];
            if (tape_cc_expr_stmt_ident_fast(cc, x_id, cc->bindings + x_id))
            {
                // Leave pos at TAPE_SEMI for callers that expect it afterwards.
                cc->pos -= 1u;
                handled = true;
            }
        }
        else if ((k0 == TAPE_INC || k0 == TAPE_DEC) && cc->kinds[cc->pos + 1u] == TAPE_IDENT && cc->kinds[cc->pos + 2u] == TAPE_SEMI)
        {
            const TapeValue* const x = cc->bindings + cc->data[cc->pos + 1u];
            if (x->kind == TAPE_VALUE_LOCAL && (x->flags & BUSTER_TAPE_VALUE_OWN_CONST) == 0 && tape_cc_fast_modifiable(x->type) && x->type < BUSTER_TAPE_ENUM_HANDLE)
            {
                const uint32_t cls = tape_cc_class(cc, x->type);
                if (cls >= TAPE_CLASS_I32 && cls <= TAPE_CLASS_U64)
                {
                    tape_x_alu_mi(cc, k0 == TAPE_INC ? TAPE_ALU_ADD : TAPE_ALU_SUB, x, 1, tape_class_sizes[cls]);
                    cc->pos += 2u;
                    handled = true;
                }
            }
        }
    }
#endif
    return handled;
}

static __attribute__((noinline)) void tape_cc_expression_statement_slow(TapeCC* cc)
{
    TapeSeq seq;
    BUSTER_TAPE_SEQ_BEGIN(cc, seq);
    cc->last = 0;
    tape_cc_expr(cc, BUSTER_TAPE_EXPR_DISCARD);
    BUSTER_TAPE_SEQ_END(cc, seq, BUSTER_TAPE_SEQ_SOLE(cc));
    if (__builtin_expect(BUSTER_TAPE_DISCARDED(cc), 0))
    {
        tape_cc_bail_warning(cc, "a statement's value without an effect (-Wunused-value, -Wunused-result)");
    }
    // A call of a noreturn function as the whole statement: no path goes on (#3820).
    if (__builtin_expect((cc->last & BUSTER_TAPE_LAST_NORETURN) != 0, 0))
    {
        cc->unreachable |= 1u;
    }
    BUSTER_TAPE_STREAM_DISCARD(cc, cc->vtop);
    tape_cc_discard(cc, cc->vtop);
    cc->vtop -= 1;
}

static void tape_cc_expression_statement(TapeCC* cc)
{
    if (!tape_cc_expr_stmt_fast(cc))
    {
        tape_cc_expression_statement_slow(cc);
    }
}

// A case constant converted to its switch's type: `value` its low half, as the narrower switches keep it, and
// `high` a 128-bit switch's high half: the constant sign- or zero-extended from its own class (a negative signed
// one's high half is all ones, an unsigned one's zero), or its halves where it is 128 bits itself.
static void tape_cc_case_value(TapeCC* cc, const TapeValue* constant, uint32_t from, bool wide128, int64_t* value, uint64_t* high)
{
    if (wide128 && tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128))
    {
        uint64_t low = 0;
        tape_cc_wide_halves(cc, constant, &low, high);
        *value = (int64_t)low;
    }
    else
    {
        const int64_t normalized = tape_imm_normalize(from, constant->imm);
        *value = normalized;
        *high = wide128 && tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED) && normalized < 0 ? UINT64_MAX : 0u;
    }
}

// Adjacent case labels at one address share a destination. A small span of labels is one unsigned range test,
// or a bounded bit test when the span has holes. RAX remains the switch value for the next group.
static bool tape_cc_switch_group(TapeCC* cc, const TapeCase* cases, uint32_t count, bool wide)
{
    int64_t low = cases[0].value;
    int64_t high = low;
    for (uint32_t i = 1; i < count; i += 1)
    {
        low = cases[i].value < low ? cases[i].value : low;
        high = cases[i].value > high ? cases[i].value : high;
    }
    const uint64_t span = (uint64_t)high - (uint64_t)low;
    bool emitted = false;
    if (span < 64u)
    {
        uint64_t mask = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            mask |= UINT64_C(1) << ((uint64_t)cases[i].value - (uint64_t)low);
        }
        const bool full = mask == (UINT64_MAX >> (63u - span));
        if (full || count >= 6u)
        {
            const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
            const uint32_t index = low == 0 ? TAPE_RAX : TAPE_R11;
            if (low != 0)
            {
                const int64_t displacement = (int64_t)(UINT64_C(0) - (uint64_t)low);
                if (!wide || displacement == (int64_t)(int32_t)displacement)
                {
                    tape_x_rb(cc, 0x8d | w, index, TAPE_RAX, (int32_t)displacement);
                }
                else
                {
                    tape_x_mov_ri(cc, index, displacement, true);
                    tape_x_rr(cc, 0x01 | w, TAPE_RAX, index);
                }
            }
            tape_x_alu_ri(cc, TAPE_ALU_CMP, index, (int32_t)span, wide);
            if (full)
            {
                tape_cc_jump_back_if(cc, TAPE_CC_BE, cases[0].offset);
            }
            else
            {
                const uint32_t miss = tape_cc_jump_if(cc, TAPE_CC_A, 0);
                tape_x_mov_ri(cc, TAPE_RCX, (int64_t)mask, true);
                tape_x_rr(cc, 0xa3 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_W, index, TAPE_RCX);
                tape_cc_jump_back_if(cc, TAPE_CC_B, cases[0].offset);
                tape_cc_patch_chain(cc, miss, tape_cc_here(cc));
            }
            emitted = true;
        }
    }
    return emitted;
}

// A GNU case range (#4252, part 16: c_checker_driver_test.c's `case 0 ... 2:`, in main_unit_checker.c), at its `...`
// after the low bound, whose value as a case's is `low`: the high bound, a constant read as a case's is, and a case of
// each value past `low` up to it, at the case's place, appended here (the caller appends `low`'s), so that the dispatch
// and the duplicates' check take them as they take a list of cases (an overlap is a duplicate, clang's error). The
// bounds are compared as the promoted selector's type holds them. A range of more than 64 values, an empty one
// (clang's warning, which the full pipeline counts for nothing), and in the -Wall variant one -Wpedantic speaks of
// (clang's -Wc2y-extensions), leave; the stream's sink keeps one entry a case, and refuses.
static __attribute__((noinline, cold)) void tape_cc_case_range(TapeCC* cc, const TapeControl* control, int64_t low)
{
    cc->pos += 1;
    BUSTER_TAPE_STREAM_REFUSE(cc, "a case range");
    if ((cc->request->wall_families & BUSTER_C_TAPE_WALL_PEDANTIC) != 0 && !cc->request->quiet)
    {
        tape_cc_bail(cc, "a case range, which -Wpedantic speaks of");
    }
    const uint32_t to = control->switch_class;
    int64_t high = low;
    TapeValue constant = { 0 };
    if (tape_cc_constant(cc, &constant))
    {
        const uint32_t from = tape_cc_class(cc, constant.type);
        if (constant.kind != TAPE_VALUE_IMM || !tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_bail(cc, "an expression that isn't an integer constant where one is needed");
        }
        else
        {
            high = tape_imm_normalize(from, constant.imm);
            if (tape_class_sizes[from] > tape_class_sizes[to] && tape_imm_normalize(to, high) != high)
            {
                tape_cc_bail_warning(cc, "case value conversion at a switch");
            }
        }
    }
    // Each bound as a key that orders as the promoted type does: its width's bits, a signed type's biased by its sign.
    const bool wide = (control->c >> 24) != 0;
    const bool is_unsigned = to == TAPE_CLASS_U32 || to == TAPE_CLASS_U64;
    const uint64_t mask = wide ? UINT64_MAX : UINT64_C(0xffffffff);
    const uint64_t bias = is_unsigned ? 0u : wide ? UINT64_C(1) << 63 : UINT64_C(1) << 31;
    const uint64_t low_key = ((uint64_t)low + bias) & mask;
    const uint64_t high_key = ((uint64_t)high + bias) & mask;
    if (high_key < low_key)
    {
        tape_cc_bail(cc, "an empty case range");
    }
    else if (high_key - low_key > 63u)
    {
        tape_cc_bail(cc, "a case range of more than 64 values");
    }
    else if (cc->case_count + (uint32_t)(high_key - low_key) >= cc->case_capacity)
    {
        tape_cc_bail(cc, "a function with too many cases for the path");
    }
    else
    {
        const uint32_t offset = tape_cc_here(cc);
        for (uint64_t k = 1; k <= high_key - low_key; k += 1)
        {
            const int64_t value = (int64_t)((uint64_t)low + k);
            cc->cases[cc->case_count] = (TapeCase){ .value = wide ? value : (int32_t)value, .offset = offset };
            cc->case_count += 1;
        }
    }
}

// Sort only a completed switch's keys, preserving its dispatch order and the enclosing switches' cases. A
// bottom-up merge bounds the work even when the keys have the same low bits or were written in reverse order.
// A key is its two halves in two columns (a narrower switch's high column is all zero), sorted by the high half
// then the low one: equal neighbours are duplicates.
static __attribute__((noinline)) void tape_cc_switch_check_many(TapeCC* cc, const TapeCase* cases, uint32_t count)
{
    if (cc->case_keys == NULL)
    {
        cc->case_keys = (uint64_t*)tape_arena_span(cc->arena, (uint64_t)cc->case_capacity * 4u * sizeof(uint64_t));
    }
    if (cc->case_keys == NULL)
    {
        tape_cc_bail(cc, "no room to check a switch's cases");
    }
    else
    {
        uint64_t* from_low = cc->case_keys;
        uint64_t* from_high = from_low + count;
        uint64_t* to_low = from_high + count;
        uint64_t* to_high = to_low + count;
        for (uint32_t i = 0; i < count; i += 1)
        {
            from_low[i] = (uint64_t)cases[i].value;
            from_high[i] = (uint64_t)cases[i].value_high;
        }
        for (uint32_t width = 1; width < count; width *= 2u)
        {
            for (uint32_t first = 0; first < count; first += 2u * width)
            {
                const uint32_t middle = first + width < count ? first + width : count;
                const uint32_t end = middle + width < count ? middle + width : count;
                uint32_t a = first;
                uint32_t b = middle;
                for (uint32_t i = first; i < end; i += 1)
                {
                    const bool take_a = a < middle && (b == end || from_high[a] < from_high[b] || (from_high[a] == from_high[b] && from_low[a] <= from_low[b]));
                    const uint32_t at = take_a ? a++ : b++;
                    to_low[i] = from_low[at];
                    to_high[i] = from_high[at];
                }
            }
            uint64_t* swap_low = from_low;
            from_low = to_low;
            to_low = swap_low;
            uint64_t* swap_high = from_high;
            from_high = to_high;
            to_high = swap_high;
        }
        __mmask8 duplicates = 0;
        for (uint32_t i = 1; i < count; i += 8u)
        {
            const __mmask8 live = tape_lanes8(count - i);
            const __mmask8 low_equal = _mm512_mask_cmpeq_epi64_mask(live, _mm512_maskz_loadu_epi64(live, from_low + i - 1u), _mm512_maskz_loadu_epi64(live, from_low + i));
            const __mmask8 high_equal = _mm512_mask_cmpeq_epi64_mask(live, _mm512_maskz_loadu_epi64(live, from_high + i - 1u), _mm512_maskz_loadu_epi64(live, from_high + i));
            duplicates |= low_equal & high_equal;
        }
        if (__builtin_expect(duplicates != 0, 0))
        {
            tape_cc_bail(cc, "duplicate case value");
        }
    }
}

static void tape_cc_switch_check_cases(TapeCC* cc, const TapeCase* cases, uint32_t count, bool wide128)
{
    if (count > 8u)
    {
        tape_cc_switch_check_many(cc, cases, count);
    }
    else if (count > 1u && wide128)
    {
        // Pairwise, on both halves: a repeated low half alone is no duplicate.
        for (uint32_t i = 0; i < count; i += 1)
        {
            for (uint32_t j = i + 1u; j < count; j += 1)
            {
                if (cases[i].value == cases[j].value && cases[i].value_high == cases[j].value_high)
                {
                    tape_cc_bail(cc, "duplicate case value");
                }
            }
        }
    }
    else if (count > 1u)
    {
        _Static_assert(sizeof(TapeCase) == 24 && offsetof(TapeCase, value) == 0, "a case value is its first qword");
        const __mmask8 live = (__mmask8)_bzhi_u32(0xffu, count);
        const __m256i offsets = _mm256_setr_epi32(0, 3, 6, 9, 12, 15, 18, 21);
        const __m512i values = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), live, offsets, cases, 8);
        const __m512i conflicts = _mm512_conflict_epi64(values);
        if (__builtin_expect(_mm512_mask_test_epi64_mask(live, conflicts, conflicts) != 0, 0))
        {
            tape_cc_bail(cc, "duplicate case value");
        }
    }
}

// A switch's end: the jump over its dispatch, the dispatch (a table where the cases are dense, compares otherwise).
static __attribute__((noinline)) void tape_cc_switch_end(TapeCC* cc, TapeControl* control)
{
    const uint32_t first = control->b;
    const uint32_t count = cc->case_count - first;
    const TapeCase* const cases = cc->cases + first;
    // A constant condition no case matches, without a default (#4744): the full pipeline says it, where the
    // command prints it; a match or a default keeps the unit.
    if (__builtin_expect((control->flags & BUSTER_TAPE_CONTROL_SWITCH_CONSTANT) != 0 && control->top == 0, 0))
    {
        bool matches = false;
        for (uint32_t i = 0; i < count; i += 1)
        {
            matches |= cases[i].value == control->constant;
        }
        if (!matches)
        {
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_NO_CASE_MATCHING_SWITCH,
                               "a switch on a constant no case matches, without a default (no case matching constant switch condition)");
        }
    }
    const bool wide128 = ((control->c >> 25) & 1u) != 0;
    tape_cc_switch_check_cases(cc, cases, count, wide128);
    const int32_t slot = (int32_t)(control->c & 0xffffffu) * -1;
    const bool wide = ((control->c >> 24) & 1u) != 0;
    const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
    int64_t low = INT64_MAX;
    int64_t high = INT64_MIN;
    for (uint32_t i = 0; i < count; i += 1)
    {
        low = cases[i].value < low ? cases[i].value : low;
        high = cases[i].value > high ? cases[i].value : high;
    }
    const uint64_t range = count != 0 ? (uint64_t)high - (uint64_t)low : 0;
    if (__builtin_expect(control->enumerated != 0, 0) && !cc->request->quiet)
    {
        tape_cc_switch_enum_check(cc, control, low, range);
    }
    control->break_list = tape_cc_jump(cc, control->break_list);
    tape_cc_patch_chain(cc, control->a, tape_cc_here(cc));
#if BUSTER_TAPE_DWARF
    // The dispatch is the switch's own line's code, though it is made after the body.
    tape_dwarf_row(cc, control->place);
#endif
    if (wide128)
    {
        // Both halves in registers (rax the low one, r11 the high one; rcx a scratch for a 64-bit immediate):
        // equality on each, the high half's test only where the low one matched.
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, slot);
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, TAPE_RBP, slot + 8);
        for (uint32_t i = 0; i < count; i += 1)
        {
            const uint64_t low_half = (uint64_t)cases[i].value;
            const uint64_t high_half = (uint64_t)cases[i].value_high;
            if ((int64_t)low_half == (int64_t)(int32_t)low_half)
            {
                tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_RAX, (int32_t)low_half, true);
            }
            else
            {
                tape_x_mov_ri(cc, TAPE_RCX, (int64_t)low_half, true);
                tape_x_rr(cc, 0x39 | BUSTER_TAPE_X_W, TAPE_RCX, TAPE_RAX);
            }
            const uint32_t miss = tape_cc_jump_if(cc, TAPE_CC_NE, 0);
            if ((int64_t)high_half == (int64_t)(int32_t)high_half)
            {
                tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_R11, (int32_t)high_half, true);
            }
            else
            {
                tape_x_mov_ri(cc, TAPE_RCX, (int64_t)high_half, true);
                tape_x_rr(cc, 0x39 | BUSTER_TAPE_X_W, TAPE_RCX, TAPE_R11);
            }
            tape_cc_jump_back_if(cc, TAPE_CC_E, cases[i].offset);
            tape_cc_patch_chain(cc, miss, tape_cc_here(cc));
        }
        if (control->top != 0)
        {
            tape_cc_jump_back(cc, control->top - 1u);
        }
    }
    else if (count >= 5u && range < (uint64_t)count * 4u + 8u)
    {
        tape_x_rb(cc, 0x8b | w, TAPE_RAX, TAPE_RBP, slot);
        // rax - low, bounded by the range; then the table of offsets from itself.
        if (low != 0)
        {
            if (low == (int64_t)(int32_t)low && -low == (int64_t)(int32_t)-low)
            {
                tape_x_alu_ri(cc, TAPE_ALU_SUB, TAPE_RAX, (int32_t)low, wide);
            }
            else
            {
                tape_x_mov_ri(cc, TAPE_R11, low, true);
                tape_x_rr(cc, 0x29 | w, TAPE_R11, TAPE_RAX);
            }
        }
        tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_RAX, (int32_t)range, wide);
        uint32_t out = tape_cc_jump_if(cc, TAPE_CC_A, 0);
        // lea rcx, [rip + table]; movsxd rax, dword [rcx + rax * 4]; add rax, rcx; jmp rax (notrack jmp rax with
        // -fcf-protection=branch, #4251: the cases have no endbr64)
        uint8_t* const p = cc->cp;
        const uint32_t notrack = cc->cf_branch ? 1u : 0u;
        p[0] = 0x48;
        p[1] = 0x8d;
        p[2] = 0x0d;
        const int32_t table_rel = 4 + 3 + 2 + (int32_t)notrack;
        memcpy(p + 3, &table_rel, 4);
        p[7] = 0x48;
        p[8] = 0x63;
        p[9] = 0x04;
        p[10] = 0x81;
        p[11] = 0x48;
        p[12] = 0x01;
        p[13] = 0xc8;
        p[14] = 0x3e;
        p[14 + notrack] = 0xff;
        p[15 + notrack] = 0xe0;
        cc->cp = p + 16 + notrack;
        const uint32_t table = tape_cc_here(cc);
        const uint32_t entries = (uint32_t)range + 1u;
        if (cc->cp + (uint64_t)entries * 4u > cc->text_limit + BUSTER_TAPE_TEXT_MARGIN / 2u)
        {
            tape_cc_bail(cc, "a switch table past .text's room");
        }
        else
        {
            // Every entry the default's (or the end's, patched below through a chain of the holes) first.
            const uint32_t fallback = control->top != 0 ? control->top - 1u : 0;
            for (uint32_t i = 0; i < entries; i += 1)
            {
                const int32_t rel = (int32_t)(fallback - table);
                memcpy(cc->cp + (uint64_t)i * 4u, &rel, 4);
            }
            for (uint32_t i = 0; i < count; i += 1)
            {
                const int32_t rel = (int32_t)(cases[i].offset - table);
                memcpy(cc->cp + ((uint64_t)cases[i].value - (uint64_t)low) * 4u, &rel, 4);
            }
            cc->cp += (uint64_t)entries * 4u;
            if (control->top == 0)
            {
                // Without a default the holes go to the end, which is here.
                const uint32_t end = tape_cc_here(cc);
                uint8_t* const entries_at = cc->text + table;
                // The cases' own entries are told from the holes by a second pass over the cases.
                for (uint32_t i = 0; i < entries; i += 1)
                {
                    int32_t rel;
                    memcpy(&rel, entries_at + (uint64_t)i * 4u, 4);
                    if (rel == (int32_t)(0u - table))
                    {
                        rel = (int32_t)(end - table);
                        memcpy(entries_at + (uint64_t)i * 4u, &rel, 4);
                    }
                }
            }
        }
        if (control->top != 0)
        {
            tape_cc_patch_chain(cc, out, control->top - 1u);
            out = 0;
        }
        control->break_list = tape_cc_join_chains(cc, control->break_list, out);
    }
    else
    {
        tape_x_rb(cc, 0x8b | w, TAPE_RAX, TAPE_RBP, slot);
        for (uint32_t start = 0; start < count;)
        {
            uint32_t end = start + 1u;
            while (end < count && cases[end].offset == cases[start].offset)
            {
                end += 1u;
            }
            if (end - start < 3u || !tape_cc_switch_group(cc, cases + start, end - start, wide))
            {
                for (uint32_t i = start; i < end; i += 1)
                {
                    if (cases[i].value == (int64_t)(int32_t)cases[i].value)
                    {
                        tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_RAX, (int32_t)cases[i].value, wide);
                    }
                    else
                    {
                        tape_x_mov_ri(cc, TAPE_R11, cases[i].value, true);
                        tape_x_rr(cc, 0x39 | w, TAPE_R11, TAPE_RAX);
                    }
                    tape_cc_jump_back_if(cc, TAPE_CC_E, cases[i].offset);
                }
            }
            start = end;
        }
        if (control->top != 0)
        {
            tape_cc_jump_back(cc, control->top - 1u);
        }
    }
    tape_cc_patch_chain(cc, control->break_list, tape_cc_here(cc));
    cc->case_count = first;
}

// A for statement's third expression, set aside at its head, compiled now.
static void tape_cc_replay(TapeCC* cc, uint32_t first)
{
    const uint8_t* const kinds = cc->kinds;
    const uint32_t* const data = cc->data;
    const uint8_t* const pairs = cc->pairs;
    const uint32_t pos = cc->pos;
    const uint32_t hold = cc->hold;
    const uint32_t seq_start = cc->seq_start;
#if BUSTER_TAPE_DWARF
    const uint32_t* const lines = cc->lines;
    const uint16_t* const line_files = cc->line_files;
    cc->lines = cc->replay_lines + first;
    cc->line_files = cc->replay_files + first;
#endif
    cc->kinds = cc->replay_kinds + first;
    cc->data = cc->replay_data + first;
    cc->pairs = cc->replay_pairs + first;
    cc->pos = 0;
    cc->hold = UINT32_MAX;
    cc->seq_start = UINT32_MAX;
#if BUSTER_TAPE_DWARF
    // The expression's code is made here, after the body's: its row is where it was written, in the statement's head.
    tape_dwarf_row_here(cc);
#endif
    tape_cc_expression_statement_slow(cc);
    if (cc->kinds[cc->pos] != TAPE_RPAREN)
    {
        tape_cc_bail(cc, "a for statement's third expression the path doesn't read");
    }
    cc->kinds = kinds;
    cc->data = data;
    cc->pairs = pairs;
    cc->pos = pos;
    cc->hold = hold;
    cc->seq_start = seq_start;
#if BUSTER_TAPE_DWARF
    cc->lines = lines;
    cc->line_files = line_files;
#endif
}

// A statement ended: every control whose body it was ends too, or goes on to its next part.
// ---------------------------------------------------------------------------------------------------------------------
// Code clang's -O0 doesn't emit (#4590). Clang makes no code for a statement no path reaches from the function's entry
// (after a return, a break, a continue, a goto or a noreturn call, until a label; a branch a constant condition never
// takes), and its backend drops what the entry doesn't reach; nor for an internal function that nothing it emits calls
// or takes the address of. The path compiles them all the same (their checks are the unit's), but drops their
// relocations and fixups, so that the object refers to nothing only they name: a unit that calls an undefined function
// only there links, as clang's does. A dropped relocation's type is 0 (R_X86_64_NONE) and a dropped fixup's 1; the
// unit's end takes them out (tape_cc_unreached_end), whose indices label_refs may hold until then.

// Drop the text relocations and fixups made from the indices given on.
static void tape_cc_unreached_drop(TapeCC* cc, uint32_t relocs, uint32_t fixups)
{
    TapeCompiled* const compiled = cc->compiled;
    TapeReloc* const text = compiled->relocs[TAPE_SECTION_TEXT];
    const uint32_t reloc_count = compiled->reloc_counts[TAPE_SECTION_TEXT];
    const uint8_t internal = BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_FUNCTION;
    for (uint32_t i = relocs; i < reloc_count; i += 1)
    {
        text[i].type = 0;
        cc->unreached_calls |= (uint32_t)((compiled->syms[text[i].sym].flags & internal) == internal);
    }
    for (uint32_t i = fixups; i < compiled->fixup_count; i += 1)
    {
        compiled->fixups[i].type = 1;
        cc->unreached_calls = 1;
    }
    cc->unreached_drops += (reloc_count - relocs) + (compiled->fixup_count - fixups);
}

// A span of code no path reaches opens at a statement's start where the reachability says so (TapeCC.unreachable, but
// in a constant-false loop's body, which clang keeps), and closes at the next statement that is reached, or before a
// statement's end makes code (a loop's step or condition, a switch's dispatch, which a jump may reach), or at the
// function's end: what was made in it is dropped.
static __attribute__((noinline, cold)) void tape_cc_unreached_span(TapeCC* cc)
{
    if (cc->unreached_relocs != 0)
    {
        tape_cc_unreached_drop(cc, cc->unreached_relocs - 1u, cc->unreached_fixups - 1u);
        cc->unreached_relocs = 0;
        cc->unreached_fixups = 0;
    }
    else
    {
        cc->unreached_relocs = cc->compiled->reloc_counts[TAPE_SECTION_TEXT] + 1u;
        cc->unreached_fixups = cc->compiled->fixup_count + 1u;
    }
}

// The function whose code holds a .text offset: its index plus 1, or 0 for none. `cursor` is the last answer's index:
// references come in the order of the code, so the next one is mostly there or past it (a binary search where not).
static uint32_t tape_cc_unreached_function_at(const TapeFunctionRange* functions, uint32_t count, uint32_t offset, uint32_t* cursor)
{
    uint32_t at = *cursor;
    if (at >= count || offset < functions[at].start)
    {
        uint32_t low = 0;
        uint32_t span = count;
        while (span > 1u)
        {
            const uint32_t half = span / 2u;
            low = functions[low + half].start <= offset ? low + half : low;
            span -= half;
        }
        at = low;
    }
    while (at + 1u < count && functions[at + 1u].start <= offset)
    {
        at += 1u;
    }
    *cursor = at;
    const bool inside = count != 0 && offset >= functions[at].start && offset - functions[at].start < functions[at].length;
    return inside ? at + 1u : 0u;
}

// The first of `count` references (in the code's order) at or past `offset`.
static uint32_t tape_cc_unreached_first(const TapeReloc* references, uint32_t count, uint32_t offset)
{
    uint32_t low = 0;
    uint32_t span = count;
    while (span > 0)
    {
        const uint32_t half = span / 2u;
        const bool before = references[low + half].offset < offset;
        low = before ? low + half + 1u : low;
        span = before ? span - half - 1u : half;
    }
    return low;
}

// Whether an internal function nothing names (no reference, no call, sets its mark) makes a reference the graph's
// drops would show: of an undefined symbol, or a call of another internal function (which it may alone reach).
static __attribute__((noinline, cold)) bool tape_cc_unreached_matters(const TapeCC* cc)
{
    const TapeCompiled* const compiled = cc->compiled;
    const TapeReloc* const text = compiled->relocs[TAPE_SECTION_TEXT];
    const uint32_t text_count = compiled->reloc_counts[TAPE_SECTION_TEXT];
    const uint8_t unnamed = BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_REFERENCED;
    const uint8_t undefined = BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE | BUSTER_TAPE_SYM_SECTION;
    bool matters = false;
    for (uint32_t f = 0; f < compiled->function_count && !matters; f += 1)
    {
        const TapeFunctionRange range = compiled->functions[f];
        if (__builtin_expect((compiled->syms[range.sym].flags & unnamed) == BUSTER_TAPE_SYM_STATIC, 0))
        {
            const uint32_t call = tape_cc_unreached_first(compiled->fixups, compiled->fixup_count, range.start);
            matters = call < compiled->fixup_count && compiled->fixups[call].offset - range.start < range.length;
            for (uint32_t r = tape_cc_unreached_first(text, text_count, range.start); !matters && r < text_count && text[r].offset - range.start < range.length; r += 1)
            {
                matters = (compiled->syms[text[r].sym].flags & undefined) == 0;
            }
        }
    }
    return matters;
}

// A symbol's name as the object spells it (an asm label's, a local static's, or its identifier's), and its length.
static const char* tape_cc_unreached_spelling(const TapeCC* cc, const TapeObjSym* symbol, uint32_t* length)
{
    const TapeCompiled* const compiled = cc->compiled;
    const bool own = symbol->name != 0 || symbol->ident == 0;
    const char* const text = own ? (const char*)compiled->names + symbol->name : tape_ident_text(compiled->identifiers, symbol->ident);
    *length = own ? (uint32_t)strlen(text) : tape_ident_length(compiled->identifiers, symbol->ident);
    return text;
}

// Whether symbols may be joined by name to an internal function (tape_cc_labels, tape_object_weakrefs), which this
// graph can't see: an alias or a weakref in the unit, more asm labels than it lists, a labeled internal function, or a
// label that spells a file-scope name that is an internal function's. Labels of declarations alone (glibc's
// redirections) join none.
static bool tape_cc_unreached_joined(const TapeCC* cc)
{
    const TapeCompiled* const compiled = cc->compiled;
    const uint8_t internal = BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_FUNCTION;
    bool joined = compiled->alias_count != 0 || compiled->weakrefs != 0 || compiled->labels > BUSTER_TAPE_LABELED_MAX;
    for (uint32_t l = 0; !joined && l < compiled->labels; l += 1)
    {
        const TapeObjSym* const symbol = compiled->syms + compiled->labeled[l];
        uint32_t length = 0;
        const char* const label = tape_cc_unreached_spelling(cc, symbol, &length);
        const uint32_t ident = tape_ident_find(compiled->identifiers, (const uint8_t*)label, length);
        const uint32_t named = ident != 0 ? cc->globals[ident] : 0u;
        joined = (symbol->flags & internal) == internal || (named != 0 && (compiled->syms[named].flags & internal) == internal);
    }
    return joined;
}

// The internal objects nothing names and that aren't used, which clang doesn't emit (tape_cc_unreached_end): their
// sections and places above their symbols' indices, sorted, and their count; NULL for none.
static __attribute__((noinline, cold)) uint64_t* tape_cc_unreached_objects(TapeCC* cc, uint32_t* count_out)
{
    const TapeObjSym* const syms = cc->compiled->syms;
    const uint32_t sym_count = cc->compiled->sym_count;
    const uint32_t used = cc->used_symbol_count;
    uint64_t* objects = NULL;
    uint32_t object_count = 0;
    uint64_t* const keys = (uint64_t*)tape_arena_bump(cc->arena, (uint64_t)sym_count * 16u + 16u, 64u);
    if (keys != NULL)
    {
        const uint8_t mask = BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_REFERENCED | BUSTER_TAPE_SYM_SECTION;
        for (uint32_t i = 1; i < sym_count; i += 1)
        {
            const TapeObjSym* const symbol = syms + i;
            uint32_t unnamed = (uint32_t)((symbol->flags & mask) == (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED)) & (uint32_t)(symbol->section != TAPE_SECTION_TEXT) &
                               (uint32_t)(symbol->section < TAPE_SECTION_COUNT) & (uint32_t)(symbol->size != 0);
            for (uint32_t u = 0; u < used; u += 1)
            {
                unnamed &= (uint32_t)(cc->used_symbols[u] != i);
            }
            keys[object_count] = (uint64_t)symbol->section << 56 | symbol->value << BUSTER_TAPE_INIT_KEY_BITS | i;
            object_count += unnamed;
        }
        objects = object_count != 0 ? tape_cc_init_sort(keys, keys + object_count, object_count) : NULL;
    }
    *count_out = object_count;
    return objects;
}

// The functions those on the stack (marked live) call, transitively: caller f's callees are sorted[firsts[f]] to
// sorted[firsts[f + 1] - 1].
static void tape_cc_unreached_walk(uint8_t* live, uint32_t* stack, uint32_t top, const uint32_t* firsts, const uint32_t* sorted)
{
    while (top != 0)
    {
        top -= 1u;
        const uint32_t f = stack[top];
        for (uint32_t e = firsts[f]; e < firsts[f + 1u]; e += 1)
        {
            const uint32_t t = sorted[e];
            stack[top] = t;
            top += (uint32_t)(live[t] == 0);
            live[t] = 1;
        }
    }
}

// The unit's end (#4590). Clang emits an internal function where something it emits calls it or takes its address,
// or it is used (the attribute): the functions of external linkage, the used ones and those a data section's
// relocation names (but from inside an internal object nothing names) are the roots, and a function's calls (its
// fixups, each with its caller's index) and addresses (its .text relocations) reach others. A function no root reaches
// has its relocations and fixups dropped, as code no path reaches had (the spans); then the dropped ones are taken out,
// and an undefined symbol that only they named isn't referred to: the object doesn't name it. A unit where a symbol
// may be joined by name to an internal function (tape_cc_unreached_joined) keeps its functions. (A graph's search, cold: the calls first, and the
// .text relocations only where a function the calls don't reach is named at all.)
static __attribute__((noinline, cold)) void tape_cc_unreached_end(TapeCC* cc)
{
    TapeCompiled* const compiled = cc->compiled;
    TapeObjSym* const syms = compiled->syms;
    const uint32_t sym_count = compiled->sym_count;
    const TapeFunctionRange* const functions = compiled->functions;
    const uint32_t function_count = compiled->function_count;
    TapeReloc* const text = compiled->relocs[TAPE_SECTION_TEXT];
    const uint32_t text_count = compiled->reloc_counts[TAPE_SECTION_TEXT];
    const uint32_t fixup_count = compiled->fixup_count;
    uint32_t internal = 0;
    uint32_t ordered = 1;
    for (uint32_t f = 0; f < function_count; f += 1)
    {
        internal |= (uint32_t)((syms[functions[f].sym].flags & BUSTER_TAPE_SYM_STATIC) != 0);
        ordered &= (uint32_t)(f == 0 || functions[f].start >= functions[f - 1u].start + functions[f - 1u].length);
    }
    // (Where no internal function nothing names makes a reference that matters, an undefined symbol's or a call of
    // another internal function, and no dropped code named one, the graph would drop nothing the object shows.)
    const uint32_t matters = (internal & ordered) != 0 && (cc->unreached_calls != 0 || tape_cc_unreached_matters(cc)) ? 1u : 0u;
    const uint32_t joined = matters != 0 ? (uint32_t)tape_cc_unreached_joined(cc) : 1u;
    TapeArena* const arena = cc->arena;
    const uint32_t used = cc->used_symbol_count;
    uint32_t* const of_sym = (internal & ordered & (joined ^ 1u) & (uint32_t)(used <= BUSTER_TAPE_USED_SYMBOLS)) != 0 ? (uint32_t*)tape_arena_bump(arena, (uint64_t)sym_count * 4u, 64u) : NULL;
    uint8_t* const live = of_sym != NULL ? (uint8_t*)tape_arena_bump(arena, (uint64_t)function_count, 64u) : NULL;
    uint32_t* const stack = of_sym != NULL ? (uint32_t*)tape_arena_bump(arena, (uint64_t)function_count * 4u, 64u) : NULL;
    uint32_t* const firsts = of_sym != NULL ? (uint32_t*)tape_arena_bump(arena, ((uint64_t)function_count + 2u) * 4u, 64u) : NULL;
    uint32_t* const targets = of_sym != NULL ? (uint32_t*)tape_arena_bump(arena, ((uint64_t)text_count + fixup_count) * 4u + 4u, 64u) : NULL;
    uint32_t* const sources = of_sym != NULL ? (uint32_t*)tape_arena_bump(arena, ((uint64_t)text_count + fixup_count) * 4u + 4u, 64u) : NULL;
    uint32_t* const sorted = of_sym != NULL ? (uint32_t*)tape_arena_bump(arena, ((uint64_t)text_count + fixup_count) * 4u + 4u, 64u) : NULL;
    if (of_sym != NULL && (live == NULL || stack == NULL || firsts == NULL || targets == NULL || sources == NULL || sorted == NULL))
    {
        tape_cc_bail(cc, "the unit's functions' references don't fit the path's tables");
    }
    else if (of_sym != NULL)
    {
        memset(of_sym, 0, (size_t)sym_count * 4u);
        memset(live, 0, function_count);
        for (uint32_t f = 0; f < function_count; f += 1)
        {
            of_sym[functions[f].sym] = f + 1u;
        }
        uint32_t top = 0;
        for (uint32_t f = 0; f < function_count; f += 1)
        {
            const uint32_t root = (uint32_t)((syms[functions[f].sym].flags & BUSTER_TAPE_SYM_STATIC) == 0);
            stack[top] = f;
            top += root;
            live[f] = (uint8_t)root;
        }
        for (uint32_t u = 0; u < used; u += 1)
        {
            const uint32_t f = of_sym[cc->used_symbols[u]];
            if (f != 0 && live[f - 1u] == 0)
            {
                live[f - 1u] = 1;
                stack[top] = f - 1u;
                top += 1u;
            }
        }
        // An internal object nothing names, and not used, clang doesn't emit: its relocations name no root. Its
        // section and place above its symbol's index, sorted; made at the first data relocation that names a function.
        uint64_t* objects = NULL;
        uint32_t object_count = 0;
        bool objects_made = false;
        // (The unit's named sections too, #4802: a section("...") table's, the constructors' .init_array, a moved
        // function's code, #4252.)
        for (uint32_t section = TAPE_SECTION_TEXT + 1u; section < TAPE_SECTION_COUNT + compiled->extra_count; section += 1)
        {
            const TapeReloc* const relocs = compiled->relocs[section];
            for (uint32_t i = 0; i < compiled->reloc_counts[section]; i += 1)
            {
                uint32_t f = of_sym[relocs[i].sym];
                if (__builtin_expect(f != 0, 0))
                {
                    if (!objects_made)
                    {
                        objects_made = true;
                        objects = tape_cc_unreached_objects(cc, &object_count);
                    }
                    if (objects != NULL)
                    {
                        // The last object at or before the place, in this section: the relocation is its where it lies inside.
                        const uint64_t place = (uint64_t)section << 56 | (uint64_t)relocs[i].offset << BUSTER_TAPE_INIT_KEY_BITS | ((UINT64_C(1) << BUSTER_TAPE_INIT_KEY_BITS) - 1u);
                        uint32_t low = 0;
                        uint32_t span = object_count;
                        while (span > 1u)
                        {
                            const uint32_t half = span / 2u;
                            low = objects[low + half] <= place ? low + half : low;
                            span -= half;
                        }
                        const TapeObjSym* const object = syms + (objects[low] & ((UINT64_C(1) << BUSTER_TAPE_INIT_KEY_BITS) - 1u));
                        const bool inside = objects[low] <= place && object->section == section && relocs[i].offset - object->value < object->size;
                        f = inside ? 0u : f;
                    }
                    if (f != 0 && live[f - 1u] == 0)
                    {
                        live[f - 1u] = 1;
                        stack[top] = f - 1u;
                        top += 1u;
                    }
                }
            }
        }
        // The calls: each fixup's caller (its addend, the function's index when it was made) and callee, by caller
        // (a counting sort). Then the functions the roots reach by them.
        uint32_t edge_count = 0;
        memset(firsts, 0, ((size_t)function_count + 2u) * 4u);
        for (uint32_t r = 0; r < fixup_count; r += 1)
        {
            const TapeReloc fixup = compiled->fixups[r];
            const uint32_t target = of_sym[fixup.sym] & (0u - (uint32_t)(fixup.type == 0));
            const uint32_t source = (uint32_t)fixup.addend;
            const uint32_t edge = (uint32_t)(target != 0) & (uint32_t)(source < function_count) & (uint32_t)(source + 1u != target);
            sources[edge_count] = source;
            targets[edge_count] = target - 1u;
            firsts[source + 2u] += edge;
            edge_count += edge;
        }
        // (firsts[s + 1] the first of caller s's calls, then past them as each is placed: firsts[s] its first.)
        for (uint32_t f = 0; f < function_count; f += 1)
        {
            firsts[f + 2u] += firsts[f + 1u];
        }
        for (uint32_t e = 0; e < edge_count; e += 1)
        {
            sorted[firsts[sources[e] + 1u]] = targets[e];
            firsts[sources[e] + 1u] += 1u;
        }
        tape_cc_unreached_walk(live, stack, top, firsts, sorted);
        // A function the calls don't reach that something names (an address of it, or a call dead code made, sets its
        // mark): the addresses .text's relocations take, each its function's, reach on from the live ones.
        uint32_t named = 0;
        for (uint32_t f = 0; f < function_count; f += 1)
        {
            named |= (uint32_t)(live[f] == 0) & (uint32_t)((syms[functions[f].sym].flags & BUSTER_TAPE_SYM_REFERENCED) != 0);
        }
        if (named != 0)
        {
            // Once: each address's function (or none, code outside every function's, a root) and target, sorted by
            // function as the calls are; then the walk again from the roots, by both.
            uint32_t* const address_firsts = (uint32_t*)tape_arena_bump(arena, ((uint64_t)function_count + 2u) * 4u, 64u);
            uint32_t* const address_sorted = (uint32_t*)tape_arena_bump(arena, (uint64_t)text_count * 4u + 4u, 64u);
            if (address_firsts == NULL || address_sorted == NULL)
            {
                tape_cc_bail(cc, "the unit's functions' references don't fit the path's tables");
            }
            else
            {
                memset(address_firsts, 0, ((size_t)function_count + 2u) * 4u);
                uint32_t address_count = 0;
                uint32_t cursor = 0;
                for (uint32_t r = 0; r < text_count; r += 1)
                {
                    const uint32_t target = of_sym[text[r].sym] & (0u - (uint32_t)(text[r].type != 0));
                    if (__builtin_expect(target != 0, 0))
                    {
                        // (A function's own index plus 1, or 0 outside every function: the root's place, function_count.)
                        const uint32_t source = tape_cc_unreached_function_at(functions, function_count, text[r].offset, &cursor);
                        const uint32_t from = source != 0 ? source - 1u : function_count;
                        sources[address_count] = from;
                        targets[address_count] = target - 1u;
                        address_firsts[from + 2u] += (uint32_t)(from < function_count);
                        address_count += (uint32_t)(from < function_count);
                        if (from == function_count && live[target - 1u] == 0)
                        {
                            live[target - 1u] = 1;
                        }
                    }
                }
                for (uint32_t f = 0; f < function_count; f += 1)
                {
                    address_firsts[f + 2u] += address_firsts[f + 1u];
                }
                for (uint32_t e = 0; e < address_count; e += 1)
                {
                    address_sorted[address_firsts[sources[e] + 1u]] = targets[e];
                    address_firsts[sources[e] + 1u] += 1u;
                }
                // Every function reached so far is on the stack once more, and the walk takes both lists.
                top = 0;
                for (uint32_t f = 0; f < function_count; f += 1)
                {
                    stack[top] = f;
                    top += live[f];
                }
                while (top != 0)
                {
                    top -= 1u;
                    const uint32_t f = stack[top];
                    for (uint32_t list = 0; list < 2u; list += 1)
                    {
                        const uint32_t* const bounds = list == 0 ? firsts : address_firsts;
                        const uint32_t* const callees = list == 0 ? sorted : address_sorted;
                        for (uint32_t e = bounds[f]; e < bounds[f + 1u]; e += 1)
                        {
                            const uint32_t t = callees[e];
                            stack[top] = t;
                            top += (uint32_t)(live[t] == 0);
                            live[t] = 1;
                        }
                    }
                }
            }
        }
        // Each unreached function's references, found by its range in the two lists, which are in the code's order
        // (one out of it is kept: never wrong, only what was).
        for (uint32_t f = 0; f < function_count && cc->bail == NULL; f += 1)
        {
            for (uint32_t list = 0; list < 2u && live[f] == 0; list += 1)
            {
                TapeReloc* const references = list == 0 ? text : compiled->fixups;
                const uint32_t count = list == 0 ? text_count : fixup_count;
                for (uint32_t r = tape_cc_unreached_first(references, count, functions[f].start); r < count && references[r].offset - functions[f].start < functions[f].length; r += 1)
                {
                    const bool kept = list == 0 ? references[r].type != 0 : references[r].type == 0;
                    references[r].type = list == 0 ? 0u : 1u;
                    cc->unreached_drops += (uint32_t)kept;
                }
            }
        }
    }
    if (cc->unreached_drops != 0 && cc->bail == NULL)
    {
        // Take the dropped relocations out; an undefined symbol only they (or dropped fixups) named isn't referred to.
        uint8_t* const named = (uint8_t*)tape_arena_bump(cc->arena, (uint64_t)sym_count + 1u, 64u);
        if (named == NULL)
        {
            tape_cc_bail(cc, "the unit's functions' references don't fit the path's tables");
        }
        else
        {
            memset(named, 0, (size_t)sym_count + 1u);
            const uint8_t undefined = BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE | BUSTER_TAPE_SYM_SECTION;
            uint32_t kept = 0;
            uint32_t candidates = 0;
            for (uint32_t i = 0; i < text_count; i += 1)
            {
                const TapeReloc reloc = text[i];
                const uint8_t candidate = (uint8_t)(reloc.type == 0 && (syms[reloc.sym].flags & undefined) == 0);
                named[reloc.sym] = (uint8_t)(named[reloc.sym] | candidate);
                candidates |= candidate;
                text[kept] = reloc;
                kept += (uint32_t)(reloc.type != 0);
            }
            compiled->reloc_counts[TAPE_SECTION_TEXT] = kept;
            for (uint32_t i = 0; i < fixup_count; i += 1)
            {
                const TapeReloc fixup = compiled->fixups[i];
                const uint8_t candidate = (uint8_t)(fixup.type != 0 && (syms[fixup.sym].flags & undefined) == 0);
                named[fixup.sym] = (uint8_t)(named[fixup.sym] | candidate);
                candidates |= candidate;
            }
            for (uint32_t section = TAPE_SECTION_TEXT; section < TAPE_SECTION_COUNT + compiled->extra_count && candidates != 0; section += 1)
            {
                const TapeReloc* const relocs = compiled->relocs[section];
                for (uint32_t i = 0; i < compiled->reloc_counts[section]; i += 1)
                {
                    named[relocs[i].sym] = 0;
                }
            }
            for (uint32_t i = 0; i < fixup_count && candidates != 0; i += 1)
            {
                named[compiled->fixups[i].sym] = (uint8_t)(named[compiled->fixups[i].sym] & (uint8_t)(compiled->fixups[i].type != 0));
            }
            for (uint32_t i = 1; i < sym_count && candidates != 0; i += 1)
            {
                syms[i].flags = (uint8_t)(syms[i].flags & ~(named[i] != 0 ? BUSTER_TAPE_SYM_REFERENCED : 0u));
            }
        }
    }
}

// A statement's start, where a span of unreached code opens or closes, or a product's marks are left (#4590, #4451).
static __attribute__((noinline, cold)) void tape_cc_statement_marks(TapeCC* cc, uint32_t unreached)
{
    if (unreached != (uint32_t)(cc->unreached_relocs != 0))
    {
        tape_cc_unreached_span(cc);
    }
    if (cc->fma_marked != 0)
    {
        memset(cc->fma_marks, 0, sizeof(cc->fma_marks));
        cc->fma_marked = 0;
    }
}

// A while's or a for's condition read: a constant false one where the loop is reached keeps its body reached for this.
static inline void tape_cc_unreached_loop(TapeCC* cc, TapeControl* control)
{
    if (__builtin_expect(((uint32_t)(cc->condition == BUSTER_TAPE_CONDITION_FALSE) & (uint32_t)(cc->unreachable == 0)) != 0, 0))
    {
        control->flags = (uint8_t)(control->flags | BUSTER_TAPE_REACH_KEPT);
        cc->unreached_kept += 1;
    }
}

// An if's condition read: a constant one clang's code doesn't fold keeps both its branches reached for this.
static inline void tape_cc_unreached_if(TapeCC* cc, TapeControl* control)
{
    if (__builtin_expect((cc->unreached_condition & (uint32_t)(cc->unreachable == 0)) != 0, 0))
    {
        control->flags = (uint8_t)(control->flags | BUSTER_TAPE_REACH_KEPT);
        cc->unreached_kept += 1;
    }
}

static __attribute__((noinline)) void tape_cc_statement_end(TapeCC* cc)
{
    bool closing = true;
    if (__builtin_expect(cc->unreached_relocs != 0, 0))
    {
        tape_cc_unreached_span(cc);
    }
    while (closing && cc->control_count != 0 && cc->bail == NULL)
    {
        TapeControl* const control = cc->controls + cc->control_count - 1u;
        switch (control->kind)
        {
            case TAPE_CONTROL_IF:
            {
                // Reachability (#3820): the else branch is reached where the statement is and its condition can be
                // false; past an if without one, where its branch ends reached or its condition can be false.
                const uint32_t entry = control->flags & BUSTER_TAPE_REACH_ENTRY;
                const uint32_t condition = (control->flags >> BUSTER_TAPE_REACH_CONDITION_SHIFT) & 3u;
                if (tape_cc_peek(cc, 0) == TAPE_KW_ELSE)
                {
                    cc->pos += 1;
                    // (An if, a while or a for without braces around this if: tape_cc_dangling_else, #3820.)
                    const uint32_t parent = control[-1].kind;
                    if (__builtin_expect(((UINT32_C(1) << parent) & ((UINT32_C(1) << TAPE_CONTROL_IF) | (UINT32_C(1) << TAPE_CONTROL_WHILE) | (UINT32_C(1) << TAPE_CONTROL_FOR))) != 0, 0))
                    {
                        tape_cc_dangling_else(cc, control);
                    }
                    BUSTER_TAPE_STREAM_ELSE(cc);
                    const uint32_t over = tape_cc_jump(cc, 0);
                    tape_cc_patch_chain(cc, control->a, tape_cc_here(cc));
                    control->kind = TAPE_CONTROL_ELSE;
                    control->a = over;
                    control->flags = (uint8_t)(control->flags | (cc->unreachable != 0 ? BUSTER_TAPE_REACH_THEN : 0u));
                    cc->unreachable = entry | (uint32_t)(condition == BUSTER_TAPE_CONDITION_TRUE);
                    closing = false;
                    tape_cc_substatement(cc);
                }
                else
                {
                    if (__builtin_expect((control->flags & BUSTER_TAPE_CONTROL_DANGLING) != 0, 0))
                    {
                        tape_cc_bail_warning(cc, "an if whose body's if has the else it could mean (-Wdangling-else)");
                    }
                    tape_cc_patch_chain(cc, control->a, tape_cc_here(cc));
                    cc->unreachable = (uint32_t)(cc->unreachable != 0) & (entry | (uint32_t)(condition == BUSTER_TAPE_CONDITION_TRUE));
                    cc->unreached_kept -= (uint32_t)((control->flags & BUSTER_TAPE_REACH_KEPT) != 0);
                    BUSTER_TAPE_STREAM_CLOSE(cc);
                    cc->control_count -= 1;
                }
                break;
            }
            case TAPE_CONTROL_ELSE:
                tape_cc_patch_chain(cc, control->a, tape_cc_here(cc));
                cc->unreachable = (uint32_t)(cc->unreachable != 0) & (uint32_t)((control->flags & BUSTER_TAPE_REACH_THEN) != 0);
                cc->unreached_kept -= (uint32_t)((control->flags & BUSTER_TAPE_REACH_KEPT) != 0);
                BUSTER_TAPE_STREAM_CLOSE(cc);
                cc->control_count -= 1;
                break;
            case TAPE_CONTROL_WHILE:
                cc->unreached_kept -= (uint32_t)((control->flags & BUSTER_TAPE_REACH_KEPT) != 0);
                tape_cc_jump_back(cc, control->top);
                tape_cc_patch_chain(cc, control->break_list, tape_cc_here(cc));
                // Past a loop: reached where it was, but for one whose condition is always true and that no break leaves.
                cc->unreachable = (control->flags & BUSTER_TAPE_REACH_ENTRY) |
                                  (uint32_t)(((control->flags >> BUSTER_TAPE_REACH_CONDITION_SHIFT) & 3u) == BUSTER_TAPE_CONDITION_TRUE && control->break_list == 0);
                BUSTER_TAPE_STREAM_CLOSE(cc);
                cc->control_count -= 1;
                break;
            case TAPE_CONTROL_DO:
            {
                // Whether the body's end is reached: then the condition is, or by a continue (#3820).
                const uint32_t body_end = (uint32_t)(cc->unreachable != 0 && control->continue_list == 0);
#if BUSTER_TAPE_DWARF
                // The condition's row: its `while`.
                (void)tape_cc_peek(cc, 0);
                tape_dwarf_row_here(cc);
#endif
                tape_cc_expect(cc, TAPE_KW_WHILE, "expected while after a do statement's body");
                BUSTER_TAPE_STREAM_CONTINUE(cc);
                tape_cc_patch_chain(cc, control->continue_list, tape_cc_here(cc));
                tape_cc_expect(cc, TAPE_LPAREN, "expected ( before a condition");
                TapeSeq seq;
                BUSTER_TAPE_SEQ_BEGIN(cc, seq);
                tape_cc_expr(cc, 0);
                BUSTER_TAPE_SEQ_END(cc, seq, BUSTER_TAPE_SEQ_SOLE(cc));
                if (__builtin_expect(BUSTER_TAPE_CONDITION_QUESTIONED(cc), 0))
                {
                    tape_cc_bail_warning(cc, BUSTER_TAPE_CONDITION_QUESTIONED_REASON);
                }
                BUSTER_TAPE_WALL_TRUTH(cc, cc->last);
                BUSTER_TAPE_STREAM_CONDITION(cc, control);
                TapeValue* const v = cc->vtop;
                const uint32_t cls = tape_cc_decay_truth(cc, v);
                if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH))
                {
                    tape_cc_bail(cc, "a condition that isn't scalar");
                }
                else
                {
                    tape_cc_to_flags(cc, v, cls);
                    control->flags = (uint8_t)(control->flags | (BUSTER_TAPE_CONDITION_CONSTANT(v) << BUSTER_TAPE_REACH_CONDITION_SHIFT));
                    if (v->reg == BUSTER_TAPE_CC_TRUE)
                    {
                        tape_cc_jump_back(cc, control->top);
                    }
                    else if (v->reg != BUSTER_TAPE_CC_FALSE)
                    {
                        tape_cc_jump_back_if(cc, v->reg, control->top);
                    }
                    tape_cc_patch_chain(cc, v->true_list, control->top);
                    tape_cc_patch_chain(cc, v->false_list, tape_cc_here(cc));
                }
                cc->vtop -= 1;
                tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a condition");
                tape_cc_expect(cc, TAPE_SEMI, "expected ; after a do statement");
                tape_cc_patch_chain(cc, control->break_list, tape_cc_here(cc));
                // Past it where its condition is reached and can be false, or a break leaves it.
                cc->unreachable = (uint32_t)(control->break_list == 0) &
                                  (body_end | (uint32_t)(((control->flags >> BUSTER_TAPE_REACH_CONDITION_SHIFT) & 3u) == BUSTER_TAPE_CONDITION_TRUE));
                BUSTER_TAPE_STREAM_CLOSE(cc);
                cc->control_count -= 1;
                break;
            }
            case TAPE_CONTROL_FOR:
                cc->unreached_kept -= (uint32_t)((control->flags & BUSTER_TAPE_REACH_KEPT) != 0);
                BUSTER_TAPE_WALL_FOR_BODY(cc, control);
                BUSTER_TAPE_STREAM_CONTINUE(cc);
                tape_cc_patch_chain(cc, control->continue_list, tape_cc_here(cc));
                if (control->c == 1u)
                {
                    tape_cc_replay(cc, control->a);
                }
                else if (control->c >= 2u)
                {
#if BUSTER_TAPE_DWARF
                    tape_dwarf_row(cc, control->place);
#endif
                    const uint32_t step = control->c;
                    const uint32_t alu = (step & 4u) != 0 ? (uint32_t)TAPE_ALU_SUB : (uint32_t)TAPE_ALU_ADD;
                    const uint32_t size = (step & 8u) != 0 ? 8u : 4u;
                    const uint8_t reg = (uint8_t)((step >> 4) & 15u);
                    const int32_t delta = (int32_t)(step >> 8);
                    const TapeValue slot = { .kind = TAPE_VALUE_LOCAL, .reg = reg, .disp = (int32_t)control->a };
                    tape_x_alu_mi(cc, alu, &slot, delta, size);
                }
                cc->replay_used = control->b;
                BUSTER_TAPE_WALL_FOR_END(cc, control);
                tape_cc_jump_back(cc, control->top);
                tape_cc_patch_chain(cc, control->break_list, tape_cc_here(cc));
                cc->unreachable = (control->flags & BUSTER_TAPE_REACH_ENTRY) |
                                  (uint32_t)(((control->flags >> BUSTER_TAPE_REACH_CONDITION_SHIFT) & 3u) == BUSTER_TAPE_CONDITION_TRUE && control->break_list == 0);
                tape_cc_scope_close(cc, control->undo_mark);
                cc->locals = (int32_t)control->locals_mark;
#if BUSTER_TAPE_DWARF
                tape_dwarf_scope_end(cc);
#endif
                cc->scope_depth -= 1;
                BUSTER_TAPE_STREAM_CLOSE(cc);
                cc->control_count -= 1;
                break;
            case TAPE_CONTROL_SWITCH:
            {
                // Past a switch: reached where it was, unless it has a default, its body's end isn't reached and no
                // break leaves it (#3820).
                const uint32_t closed = (uint32_t)(control->top != 0 && cc->unreachable != 0 && control->break_list == 0);
                BUSTER_TAPE_STREAM_CLOSE(cc);
                tape_cc_switch_end(cc, control);
                cc->locals = (int32_t)control->locals_mark;
                cc->unreachable = (control->flags & BUSTER_TAPE_REACH_ENTRY) | closed;
                cc->control_count -= 1;
                break;
            }
            default:
                closing = false;
                break;
        }
    }
}

// The innermost loop or switch (a loop only, for continue), or NULL.
static TapeControl* tape_cc_control_find(TapeCC* cc, bool loop_only)
{
    TapeControl* found = NULL;
    for (uint32_t i = cc->control_count; i != 0 && found == NULL; i -= 1)
    {
        TapeControl* const control = cc->controls + i - 1u;
        if (control->kind == TAPE_CONTROL_WHILE || control->kind == TAPE_CONTROL_DO || control->kind == TAPE_CONTROL_FOR || (!loop_only && control->kind == TAPE_CONTROL_SWITCH))
        {
            found = control;
        }
        else if (control->kind == TAPE_CONTROL_FUNCTION)
        {
            i = 1;
        }
    }
    return found;
}

static TapeLabel* tape_cc_label(TapeCC* cc, uint32_t ident)
{
    const uint32_t count = cc->label_count;
    uint32_t index = tape_cc_label_find(cc, ident);
    TapeLabel* const labels = cc->labels;
    if (index >= count)
    {
        if (count >= BUSTER_TAPE_LABELS_MAX)
        {
            tape_cc_bail(cc, "a function with too many labels for the path");
            index = 0;
        }
        else
        {
            index = count;
            labels[index] = (TapeLabel){ .ident = ident };
            cc->label_idents[index] = ident;
            cc->label_count = count + 1u;
        }
    }
    return labels + index;
}

// A return whose value and function disagree, before its expression: without one in a function that has a result.
// (With a value in a void function the value's type decides, after it.)
static __attribute__((cold, noinline)) void tape_cc_return_mismatch(TapeCC* cc, uint32_t result_class)
{
    if (result_class != TAPE_CLASS_VOID)
    {
        tape_cc_bail(cc, "a return without a value in a function that has one (-Wreturn-mismatch)");
    }
}

// Consume the return statement and place its value where the ABI expects it.
static void tape_cc_return_value(TapeCC* cc)
{
    const uint32_t result_type = cc->types[cc->function_type >> BUSTER_TAPE_TYPE_SHIFT].inner;
    const uint32_t result_class = tape_cc_class(cc, result_type);
    cc->pos += 1;
    cc->stack_arm = false;
    cc->slot_regs = 0;
    cc->stack_cast = false;
    if (__builtin_expect(cc->function_noreturn, 0))
    {
        // A noreturn function's return, wherever it is (-Winvalid-noreturn, #3820).
        tape_cc_bail(cc, "a return in a noreturn function (-Winvalid-noreturn)");
    }
    bool ret_fast = false;
#if !BUSTER_TAPE_STREAM && !BUSTER_TAPE_WALL
    if (__builtin_expect(cc->bail == NULL && cc->dead == 0, 1))
    {
        uint32_t rk;
        memcpy(&rk, cc->kinds + cc->pos, 4);
        const uint32_t k0 = (uint8_t)rk;
        const uint32_t k1 = (uint8_t)(rk >> 8);
        const uint32_t k2 = (uint8_t)(rk >> 16);
        const uint32_t k3 = (uint8_t)(rk >> 24);
        if (k0 == TAPE_SEMI && result_class == TAPE_CLASS_VOID)
        {
            cc->pos += 1u;
            ret_fast = true;
        }
        else if (BUSTER_TAPE_KIND_INT(k0) && k1 == TAPE_SEMI && tape_class_in(result_class, BUSTER_TAPE_CLASSES_GP))
        {
            const uint32_t val = cc->data[cc->pos];
            const bool ptr_ok = result_class == TAPE_CLASS_PTR && val == 0;
            const bool int_ok = result_class != TAPE_CLASS_PTR && result_class != TAPE_CLASS_BOOL && result_type < BUSTER_TAPE_ENUM_HANDLE && tape_cc_fast_int_fits(result_class, val);
            if (ptr_ok || int_ok)
            {
                tape_x_mov_ri(cc, TAPE_RAX, (int64_t)(uint32_t)val, true);
                cc->pos += 2u;
                ret_fast = true;
            }
        }
        else if (k0 == TAPE_IDENT && k1 == TAPE_SEMI && tape_class_in(result_class, BUSTER_TAPE_CLASSES_GP))
        {
            const TapeValue* const x = cc->bindings + cc->data[cc->pos];
            if (x->kind == TAPE_VALUE_LOCAL && x->type == result_type)
            {
                const bool wide = tape_class_in(result_class, BUSTER_TAPE_CLASSES_WIDE);
                BUSTER_TAPE_X_LOCAL(cc, tape_x_extend_ops[wide][result_class], TAPE_RAX, x);
                cc->pos += 2u;
                ret_fast = true;
            }
        }
        else if (k0 == TAPE_IDENT && k1 == TAPE_ARROW && k2 == TAPE_IDENT && k3 == TAPE_SEMI && tape_class_in(result_class, BUSTER_TAPE_CLASSES_GP))
        {
            const TapeValue* p = NULL;
            uint32_t mtype = 0;
            uint32_t mcls = 0;
            uint32_t moff = 0;
            if (tape_cc_fast_arrow(cc, cc->data[cc->pos], cc->data[cc->pos + 2u], false, &p, &mtype, &mcls, &moff) && mtype == result_type)
            {
                const bool wide = tape_class_in(result_class, BUSTER_TAPE_CLASSES_WIDE);
                tape_x_rm(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, p, 0);
                tape_x_rb_any(cc, tape_x_extend_ops[wide][result_class], TAPE_RAX, TAPE_RAX, (int32_t)moff, 0u);
                cc->pos += 4u;
                ret_fast = true;
            }
        }
    }
#endif
    if (!ret_fast)
    {
        // A return without a value in a function that has one, and one with a non-void value in a void function, are clang's
        // -Wreturn-mismatch (an error in C99 and after): the unit is the full pipeline's (#3820).
        if ((tape_cc_peek(cc, 0) == TAPE_SEMI) != (result_class == TAPE_CLASS_VOID))
        {
            tape_cc_return_mismatch(cc, result_class);
        }
        if (tape_cc_peek(cc, 0) != TAPE_SEMI)
        {
        TapeSeq seq;
        BUSTER_TAPE_SEQ_BEGIN(cc, seq);
        tape_cc_expr(cc, 0);
        BUSTER_TAPE_SEQ_END(cc, seq, BUSTER_TAPE_SEQ_SOLE(cc));
        TapeValue* const v = cc->vtop;
        BUSTER_TAPE_STREAM_RETURN(cc, v, result_type);
        uint32_t from = tape_cc_decay(cc, v);
        // The address of an object in this frame (`&x`, a parameter's, a compound literal's, a local array's decay), or a
        // conditional with one as an arm (cc->stack_arm): clang's -Wreturn-stack-address (#4331). A pointer's conversion or
        // arithmetic keeps the address, so it is the same test.
        // (An integer's return of one, `return (long)&x;`, is clang's too, #4730.)
        if (__builtin_expect((result_class == TAPE_CLASS_PTR || result_class == TAPE_CLASS_I64 || result_class == TAPE_CLASS_U64) &&
                                 (cc->stack_arm || (cc->stack_cast && (cc->last & BUSTER_TAPE_LAST_CAST) != 0) ||
                                  (result_class == TAPE_CLASS_PTR && cc->slot_regs != 0) || v->kind == TAPE_VALUE_ADDR_LOCAL ||
                                  (cc->label_addresses && v->kind == TAPE_VALUE_REG && v->type == BUSTER_TAPE_T_VOID + 1u) ||
                                  (v->kind == TAPE_VALUE_LOCAL && tape_cc_class(cc, v->type) == TAPE_CLASS_ARRAY)), 0))
        {
            tape_cc_bail_warning(cc, "the address of stack memory returned (-Wreturn-stack-address)");
        }
        if (__builtin_expect(result_class == TAPE_CLASS_VOID && from != TAPE_CLASS_VOID, 0))
        {
            tape_cc_bail(cc, "a void function's return of a value (-Wreturn-mismatch)");
        }
        if (BUSTER_TAPE_TYPES_DIFFER(v->type, result_type))
        {
            if (BUSTER_TAPE_POINTERS_DIFFER(v->type, result_type, from))
            {
                tape_cc_qualifier_check(cc, v, result_type);
            }
            else if (BUSTER_TAPE_ENUMS_DIFFER(v->type, result_type))
            {
                tape_cc_enum_conversion(cc, v->type, result_type);
            }
            if (__builtin_expect(BUSTER_TAPE_CONVERSION_TARGET(from, result_class), 0) && BUSTER_TAPE_CONVERSION_SUSPECT(v, from, result_class, cc->last))
            {
                tape_cc_conversion_check(cc, v, result_type, cc->last, BUSTER_TAPE_GATE_EVALUATED);
            }
        }
        if (__builtin_expect(from >= TAPE_CLASS_F80, 0) &&
            ((tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128) && tape_class_in(result_class, BUSTER_TAPE_CLASSES_GP)) ||
             ((from == TAPE_CLASS_F80 || tape_class_in(from, BUSTER_TAPE_CLASSES_COMPLEX)) && tape_class_in(result_class, BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80))) ||
             (from == TAPE_CLASS_F128 && tape_class_in(result_class, BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASSES_WIDE128))))
        {
            tape_cc_convert(cc, v, from, result_type);
            from = result_class;
        }
        if (result_class == TAPE_CLASS_VOID)
        {
            tape_cc_discard(cc, v);
        }
        else if (__builtin_expect(result_class == TAPE_CLASS_F128, 0))
        {
            tape_cc_f128_return(cc, v, from);
        }
        else if (tape_class_in(result_class, BUSTER_TAPE_CLASSES_COMPLEX))
        {
            tape_cc_complex_return(cc, v, from, result_class, result_type);
        }
        else if (result_class == TAPE_CLASS_F80)
        {
            // A long double is returned on the x87 stack, where the push leaves it.
            if (!tape_class_in(from, BUSTER_TAPE_CLASSES_ARITHMETIC | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F80) | BUSTER_TAPE_CLASS_BIT(TAPE_CLASS_F128)))
            {
                tape_cc_bail(cc, "a return of a type the path doesn't return");
            }
            else
            {
                tape_cc_f80_push(cc, v, from);
            }
        }
        else if (result_class == TAPE_CLASS_RECORD)
        {
            const TapeType* const record = cc->types + (result_type >> BUSTER_TAPE_TYPE_SHIFT);
            if (from != TAPE_CLASS_RECORD || !tape_cc_record_copy_compatible(cc, v->type, result_type))
            {
                tape_cc_bail(cc, "a return of another type than the function's record");
            }
            else if (__builtin_expect(record->kind == TAPE_TYPE_VECTOR, 0))
            {
                tape_cc_vector_return(cc, v);
            }
            else if (tape_cc_record_holds_vector(cc, result_type) && tape_cc_vector_record(cc, result_type) != BUSTER_TAPE_VECTOR_RECORD_MEMORY)
            {
                // One a vector register returns whole (#4252), or a 16-byte one of other classes.
                if (tape_cc_vector_record(cc, result_type) == BUSTER_TAPE_VECTOR_RECORD_OTHER)
                {
                    tape_cc_bail(cc, "a return of a record that holds a vector and isn't returned as one or in memory");
                }
                else
                {
                    tape_cc_vector_return(cc, v);
                }
            }
            else if ((record->flags & BUSTER_TAPE_TYPE_X87) != 0)
            {
                // Long doubles alone, 16 bytes (#4252: tier0_x87_test.c's): the first on the x87 stack, as a long
                // double's return, where clang's is.
                TapeValue first = *v;
                first.type = BUSTER_TAPE_T_LDOUBLE;
                tape_cc_f80_push(cc, &first, TAPE_CLASS_F80);
                v->kind = TAPE_VALUE_VOID;
            }
            else if (record->abi == BUSTER_TAPE_ABI_MEMORY)
            {
                // Copied to where the caller said; that address is the result.
                tape_cc_gp_evict(cc, TAPE_RAX);
                tape_cc_gp_take(cc, TAPE_RAX);
                tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, cc->return_slot);
                TapeValue target = { .type = result_type, .kind = TAPE_VALUE_IND, .reg = TAPE_RAX };
                tape_cc_copy_record(cc, &target, v, record->size);
                tape_cc_release(cc, v);
                tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, cc->return_slot);
            }
            else
            {
                // Its eightbytes into rax and rdx, xmm0 and xmm1, from a copy that is whole eightbytes long.
                const int32_t slot = tape_cc_temp_slot(cc, 16, 8);
                TapeValue copy = { .type = result_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
                tape_cc_copy_record(cc, &copy, v, record->size);
                tape_cc_release(cc, v);
                // (An eightbyte of no class goes in none: a record of none returns nothing; one whose first has none,
                // its second in rax or xmm0, #4694, #4698.)
                uint32_t first = 0;
                uint32_t second = 0;
                const int32_t at = slot + (int32_t)tape_abi_registers(record->abi, &first, &second);
                if (first == BUSTER_TAPE_ABI_SSE)
                {
                    tape_x_rb(cc, 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, 0, TAPE_RBP, at);
                }
                else if (first != 0)
                {
                    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, at);
                }
                if (second == BUSTER_TAPE_ABI_SSE)
                {
                    tape_x_rb(cc, 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, first == BUSTER_TAPE_ABI_SSE ? 1u : 0u, TAPE_RBP, at + 8);
                }
                else if (second != 0)
                {
                    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, first == BUSTER_TAPE_ABI_INTEGER ? TAPE_RDX : TAPE_RAX, TAPE_RBP, at + 8);
                }
            }
        }
        else if (tape_class_in(result_class, BUSTER_TAPE_CLASSES_WIDE128))
        {
            tape_cc_wide_return(cc, v, from, result_type);
        }
        else if (__builtin_expect(result_class == TAPE_CLASS_BITINT, 0))
        {
            tape_cc_bitint_return(cc, v, from, result_type);
        }
        else if (!tape_class_in(result_class, BUSTER_TAPE_CLASSES_SCALAR) || !tape_class_in(from, BUSTER_TAPE_CLASSES_SCALAR))
        {
            tape_cc_bail(cc, "a return of a type the path doesn't return");
        }
        else if (tape_class_in(result_class, BUSTER_TAPE_CLASSES_FLOAT))
        {
            if (from != result_class)
            {
                tape_cc_convert(cc, v, from, result_type);
            }
            tape_cc_to_xmm(cc, v, result_class);
            if (v->reg != 0)
            {
                tape_x_rr(cc, 0x28 | BUSTER_TAPE_X_0F, 0, v->reg);
            }
            cc->xmm_free |= 1u << v->reg;
        }
        else
        {
            uint32_t value_class = from;
            if (tape_class_in(from, BUSTER_TAPE_CLASSES_FLOAT) || (result_class == TAPE_CLASS_BOOL && from != TAPE_CLASS_BOOL))
            {
                tape_cc_convert(cc, v, from, result_type);
                value_class = result_class;
            }
            if (v->kind == TAPE_VALUE_FLAGS)
            {
                tape_cc_flags_to_reg(cc, v);
            }
            tape_cc_load_into(cc, v, value_class, tape_class_promote(result_class), TAPE_RAX);
        }
        cc->vtop -= 1;
    }
        tape_cc_expect(cc, TAPE_SEMI, "expected ; after return");
    }
    cc->gp_free = BUSTER_TAPE_GP_TEMPS;
    cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
}

// ---------------------------------------------------------------------------------------------------------------------
// Direct local scalar/pointer declaration fast path (`T x;`, `T x = c;`, `T x = y;`, `T *p;`, `T *p = 0;`, `T *p = y;`
// where T is int/long/char or an unqualified typedef): emits byte-identical frame offsets, homes, and init stores (#3743).
#if !BUSTER_TAPE_STREAM && !BUSTER_TAPE_DWARF && !BUSTER_TAPE_WALL
static __attribute__((noinline)) bool tape_cc_declaration_local_fast(TapeCC* cc, uint32_t base_type)
{
    bool handled = false;
    uint64_t ks;
    memcpy(&ks, cc->kinds + cc->pos + 1u, 8);
    const uint32_t a0 = (uint8_t)ks;
    const uint32_t ptr = (uint32_t)(a0 == TAPE_STAR);
    const uint32_t k_name = (uint8_t)(ks >> (ptr * 8u));
    const uint32_t k_after = (uint8_t)(ks >> ((ptr + 1u) * 8u));
    const uint32_t k_init = (uint8_t)(ks >> ((ptr + 2u) * 8u));
    const uint32_t k_end = (uint8_t)(ks >> ((ptr + 3u) * 8u));
    if (k_name == TAPE_IDENT && (k_after == TAPE_SEMI || (k_after == TAPE_ASSIGN && k_end == TAPE_SEMI && (BUSTER_TAPE_KIND_INT(k_init) || k_init == TAPE_IDENT))) &&
        (!ptr || (base_type & BUSTER_TAPE_TYPE_DEPTH) < BUSTER_TAPE_TYPE_DEPTH))
    {
        const uint32_t type = base_type + ptr;
        const uint32_t cls = tape_cc_class(cc, type);
        if (tape_class_in(cls, BUSTER_TAPE_CLASSES_GP) && tape_cc_fast_modifiable(type))
        {
            const uint32_t name = cc->data[cc->pos + 1u + ptr];
            const TapeValue* const existing = cc->bindings + name;
            const TapeValueKind bound = existing->kind;
            // (A local's name again, a typedef's, an enumerator's, or an object's with linkage or a static's, takes the
            // declaration's checks: tape_cc_local_again, tape_cc_block_again, #4713.)
            const uint32_t slow = (1u << TAPE_VALUE_LOCAL) | (1u << TAPE_VALUE_IND_SLOT) | (1u << TAPE_VALUE_TYPEDEF) | (1u << TAPE_VALUE_IMM) | (1u << TAPE_VALUE_DEPRECATED) |
                                  (1u << TAPE_VALUE_GLOBAL) | (1u << TAPE_VALUE_GLOBAL_GOT) | (1u << TAPE_VALUE_TLS);
            if (((slow >> bound) & 1u) == 0)
            {
                const bool initialized = k_after == TAPE_ASSIGN;
                bool init_ok = !initialized;
                bool init_is_int = false;
                uint32_t init_val = 0;
                const TapeValue* init_src = NULL;
                if (initialized && tape_class_in(cls, BUSTER_TAPE_CLASSES_PLAIN_STORE))
                {
                    if (BUSTER_TAPE_KIND_INT(k_init))
                    {
                        init_val = cc->data[cc->pos + 3u + ptr];
                        init_ok = cls == TAPE_CLASS_PTR ? init_val == 0 : (type < BUSTER_TAPE_ENUM_HANDLE && tape_cc_fast_int_fits(cls, init_val));
                        init_is_int = true;
                    }
                    else
                    {
                        const uint32_t src_id = cc->data[cc->pos + 3u + ptr];
                        init_src = cc->bindings + src_id;
                        init_ok = src_id != name && init_src->kind == TAPE_VALUE_LOCAL && init_src->type == type;
                    }
                }
                if (init_ok)
                {
                    const uint32_t size = tape_class_sizes[cls];
                    const uint32_t align = tape_cc_align(cc, type);
                    const uint32_t allowed = BUSTER_TAPE_HOME_ALLOWED(cls, type) & (uint32_t)(align <= size);
                    uint32_t home;
                    BUSTER_TAPE_HOME_TAKE(cc, name, allowed, home);
                    const uint32_t homed = 0u - (uint32_t)(home != 0);
                    const uint32_t room = (size & ~homed) | (1u & homed);
                    const uint32_t room_align = (align & ~homed) | (1u & homed);
                    cc->locals = (int32_t)(((uint32_t)cc->locals + room + room_align - 1u) & ~(room_align - 1u));
                    if ((uint32_t)cc->locals > (uint32_t)cc->frame_max)
                    {
                        cc->frame_max = cc->locals;
                    }
                    if (cc->temps < cc->locals)
                    {
                        cc->temps = cc->locals;
                    }
                    const int32_t at = -cc->locals;
                    tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = (uint8_t)(home | (TAPE_RBP & ~homed)), .disp = at });
                    if (initialized)
                    {
                        const TapeValue* const dst = cc->bindings + name;
                        if (init_is_int)
                        {
                            tape_x_mov_mi(cc, dst, (int32_t)init_val, size);
                        }
                        else
                        {
                            tape_x_rb_any(cc, tape_x_load_ops[cls], TAPE_RAX, init_src->reg, init_src->disp, BUSTER_TAPE_X_HOME(init_src));
                            tape_x_rb_any(cc, tape_x_store_ops[cls], TAPE_RAX, dst->reg, dst->disp, BUSTER_TAPE_X_HOME(dst));
                        }
                        cc->last = 0;
                    }
                    cc->pos += initialized ? (5u + ptr) : (3u + ptr);
                    handled = true;
                }
            }
        }
    }
    return handled;
}
#endif

// A for statement's head: its first clause compiled, its condition, its third expression set aside (or direct-encoded).
// Kept out of line so its replay-pad memset never injects ZMM/vzeroupper across tape_cc_function (#3743).
static __attribute__((noinline)) void tape_cc_for_head(TapeCC* cc)
{
    cc->pos += 1;
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after for");
    TapeControl* const control = tape_cc_control_push(cc, TAPE_CONTROL_FOR);
    cc->scope_depth += 1;
    const uint32_t first = tape_cc_peek(cc, 0);
    if (first == TAPE_SEMI)
    {
        cc->pos += 1;
    }
    else if (tape_cc_starts_type(cc, first, cc->data[cc->pos]) || (first >= TAPE_KW_TYPEDEF && first <= TAPE_KW_ALIGNAS))
    {
        // Before C99 the declaration is in the enclosing block's scope, with clang's -Wgcc-compat warning (#4644),
        // which the checker gives.
        if (cc->request->c89)
        {
            tape_cc_bail(cc, "a for statement's declaration before C99");
        }
        (void)tape_cc_declaration(cc);
    }
    else
    {
        tape_cc_expression_statement(cc);
        tape_cc_expect(cc, TAPE_SEMI, "expected ; in a for statement");
    }
    cc->temps = cc->locals;
    control->top = tape_cc_here(cc);
    BUSTER_TAPE_STREAM_TOP(cc, control);
    // A for without a condition loops as one that is always true (#3820's reachability).
    cc->condition = BUSTER_TAPE_CONDITION_TRUE;
    BUSTER_TAPE_WALL_FOR_CONDITION(cc, control);
    if (tape_cc_peek(cc, 0) != TAPE_SEMI)
    {
        bool cond_fast = false;
#if !BUSTER_TAPE_STREAM
        uint32_t cs;
        memcpy(&cs, cc->kinds + cc->pos, 4);
        const uint32_t c0 = (uint8_t)cs;
        const uint32_t c1 = (uint8_t)(cs >> 8);
        const uint32_t c2 = (uint8_t)(cs >> 16);
        const uint32_t c3 = (uint8_t)(cs >> 24);
        if (c0 == TAPE_IDENT && c1 == TAPE_SEMI)
        {
            const TapeValue* const x = cc->bindings + cc->data[cc->pos];
            if (x->kind == TAPE_VALUE_LOCAL && (x->type & BUSTER_TAPE_TYPE_VOLATILES) == 0)
            {
                const uint32_t cls = tape_cc_class(cc, x->type);
                if (tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
                {
                    BUSTER_TAPE_WALL_USE(cc, cc->data[cc->pos], BUSTER_TAPE_WALL_USE_READ);
                    tape_x_alu_mi(cc, TAPE_ALU_CMP, x, 0, tape_class_sizes[cls]);
                    cc->condition = BUSTER_TAPE_CONDITION_NONE;
                    control->break_list = tape_cc_jump_if(cc, TAPE_CC_E, 0);
                    cc->pos += 2u;
                    cond_fast = true;
                }
            }
        }
        else if (c0 == TAPE_IDENT && c1 >= TAPE_LT && c1 <= TAPE_NE && c3 == TAPE_SEMI)
        {
            const uint32_t x_id = cc->data[cc->pos];
            const TapeValue* const x = cc->bindings + x_id;
            if (x->kind == TAPE_VALUE_LOCAL && (x->type & BUSTER_TAPE_TYPE_VOLATILES) == 0)
            {
                const uint32_t cls = tape_cc_class(cc, x->type);
                if (BUSTER_TAPE_KIND_INT(c2))
                {
                    const uint32_t val = cc->data[cc->pos + 2u];
                    const bool ptr_ok = cls == TAPE_CLASS_PTR && val == 0 && (c1 == TAPE_EQ || c1 == TAPE_NE);
                    const bool int_ok = cls != TAPE_CLASS_PTR && cls != TAPE_CLASS_BOOL && tape_class_in(cls, BUSTER_TAPE_CLASSES_GP) &&
                                        x->type < BUSTER_TAPE_ENUM_HANDLE && tape_cc_fast_int_fits(cls, val) &&
                                        !(!tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) && val == 0 && (c1 == TAPE_LT || c1 == TAPE_GE));
                    if (ptr_ok || int_ok)
                    {
                        BUSTER_TAPE_WALL_USE(cc, x_id, BUSTER_TAPE_WALL_USE_READ);
                        const uint32_t cc_true = tape_cc_of_token[c1][!tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED)];
                        tape_x_alu_mi(cc, TAPE_ALU_CMP, x, (int32_t)val, tape_class_sizes[cls]);
                        cc->condition = BUSTER_TAPE_CONDITION_NONE;
                        control->break_list = tape_cc_jump_if(cc, cc_true ^ 1u, 0);
                        cc->pos += 4u;
                        cond_fast = true;
                    }
                }
                else if (c2 == TAPE_IDENT)
                {
                    const uint32_t y_id = cc->data[cc->pos + 2u];
                    const TapeValue* const y = cc->bindings + y_id;
                    if (y_id != x_id && y->kind == TAPE_VALUE_LOCAL && (y->type & BUSTER_TAPE_TYPE_VOLATILES) == 0 &&
                        ((cls >= TAPE_CLASS_I32 && cls <= TAPE_CLASS_U64) || cls == TAPE_CLASS_PTR) &&
                        tape_cc_class(cc, y->type) == cls &&
                        (x->type == y->type || (cls != TAPE_CLASS_PTR && x->type < BUSTER_TAPE_ENUM_HANDLE && y->type < BUSTER_TAPE_ENUM_HANDLE) ||
                         (cls == TAPE_CLASS_PTR && (x->type & BUSTER_TAPE_TYPE_DEPTH) == 1u && (x->type & ~BUSTER_TAPE_TYPE_CONST) == (y->type & ~BUSTER_TAPE_TYPE_CONST))))
                    {
                        const bool wide = tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE);
                        const bool is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
                        BUSTER_TAPE_WALL_USE(cc, x_id, BUSTER_TAPE_WALL_USE_READ);
                        BUSTER_TAPE_WALL_USE(cc, y_id, BUSTER_TAPE_WALL_USE_READ);
                        tape_x_rm(cc, tape_x_load_ops[cls], TAPE_RAX, x, 0);
                        tape_x_rm(cc, 0x3b | (wide ? BUSTER_TAPE_X_W : 0u), TAPE_RAX, y, 0);
                        cc->condition = BUSTER_TAPE_CONDITION_NONE;
                        control->break_list = tape_cc_jump_if(cc, tape_cc_of_token[c1][!is_signed] ^ 1u, 0);
                        cc->pos += 4u;
                        cond_fast = true;
                    }
                }
            }
        }
#endif
        if (!cond_fast)
        {
            TapeSeq seq;
            BUSTER_TAPE_SEQ_BEGIN(cc, seq);
            tape_cc_expr(cc, 0);
            BUSTER_TAPE_SEQ_END(cc, seq, BUSTER_TAPE_SEQ_SOLE(cc));
            if (__builtin_expect(BUSTER_TAPE_CONDITION_QUESTIONED(cc), 0))
            {
                tape_cc_bail_warning(cc, BUSTER_TAPE_CONDITION_QUESTIONED_REASON);
            }
            BUSTER_TAPE_WALL_TRUTH(cc, cc->last);
            BUSTER_TAPE_STREAM_CONDITION(cc, control);
            TapeValue* const v = cc->vtop;
            const uint32_t cls = tape_cc_decay_truth(cc, v);
            if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_TRUTH))
            {
                tape_cc_bail(cc, "a condition that isn't scalar");
            }
            else
            {
                tape_cc_to_flags(cc, v, cls);
                cc->condition = BUSTER_TAPE_CONDITION_CONSTANT(v);
                control->break_list = tape_cc_flags_branch_false(cc, v);
            }
            cc->vtop -= 1;
            tape_cc_expect(cc, TAPE_SEMI, "expected ; in a for statement");
        }
    }
    else
    {
        cc->pos += 1;
    }
    control->flags = (uint8_t)(cc->unreachable | (cc->condition << BUSTER_TAPE_REACH_CONDITION_SHIFT));
    tape_cc_unreached_loop(cc, control);
    if (cc->condition == BUSTER_TAPE_CONDITION_FALSE)
    {
        cc->unreachable = 1;
    }
    BUSTER_TAPE_WALL_FOR_STEP(cc, control);
    // Fast direct-encoded for-step (`i++`, `++i`, `i--`, `--i`): avoids replay buffer copy and tape_cc_pairs_of (#3743).
    control->a = cc->replay_used;
    control->b = cc->replay_used;
    uint32_t step_enc = 0;
#if !BUSTER_TAPE_STREAM
    {
        uint32_t s3;
        memcpy(&s3, cc->kinds + cc->pos, 4);
        const uint32_t s0 = (uint8_t)s3;
        const uint32_t s1 = (uint8_t)(s3 >> 8);
        const uint32_t s2 = (uint8_t)(s3 >> 16);
        uint32_t var_off = 0;
        uint32_t op_k = 0;
        if (s2 == TAPE_RPAREN && s0 == TAPE_IDENT && (s1 == TAPE_INC || s1 == TAPE_DEC))
        {
            var_off = 0;
            op_k = s1;
        }
        else if (s2 == TAPE_RPAREN && (s0 == TAPE_INC || s0 == TAPE_DEC) && s1 == TAPE_IDENT)
        {
            var_off = 1;
            op_k = s0;
        }
        if (op_k != 0)
        {
            const TapeValue* const v = cc->bindings + cc->data[cc->pos + var_off];
            if (v->kind == TAPE_VALUE_LOCAL && (v->flags & BUSTER_TAPE_VALUE_OWN_CONST) == 0 && tape_cc_fast_modifiable(v->type) && v->type < BUSTER_TAPE_ENUM_HANDLE)
            {
                const uint32_t vcls = tape_cc_class(cc, v->type);
                uint32_t delta = 0;
                uint32_t wide = 0;
                if (vcls >= TAPE_CLASS_I32 && vcls <= TAPE_CLASS_U64)
                {
                    delta = 1;
                    wide = tape_class_in(vcls, BUSTER_TAPE_CLASSES_WIDE) ? 1u : 0u;
                }
                else if (vcls == TAPE_CLASS_PTR)
                {
                    const uint32_t pt = v->type - 1u;
                    if (tape_cc_type_complete(cc, pt) && tape_cc_class(cc, pt) != TAPE_CLASS_VOID && tape_cc_class(cc, pt) != TAPE_CLASS_FUNCTION)
                    {
                        const uint32_t sz = tape_cc_size(cc, pt);
                        if (sz != 0 && sz <= 0x00ffffffu)
                        {
                            delta = sz;
                            wide = 1u;
                        }
                    }
                }
                if (delta != 0)
                {
                    BUSTER_TAPE_WALL_USE(cc, cc->data[cc->pos + var_off], BUSTER_TAPE_WALL_USE_STEP);
                    step_enc = 2u | ((op_k == TAPE_DEC ? 1u : 0u) << 2) | (wide << 3) | ((uint32_t)(v->reg & 15u) << 4) | (delta << 8);
                    control->a = (uint32_t)v->disp;
#if BUSTER_TAPE_DWARF
                    control->place = tape_dwarf_place(cc, cc->pos);
#endif
                    cc->pos += 3u;
                }
            }
        }
    }
#endif
    if (step_enc != 0)
    {
        control->c = step_enc;
    }
    else
    {
        // The third expression's tokens, to its parenthesis, set aside.
        control->c = tape_cc_peek(cc, 0) != TAPE_RPAREN;
        uint32_t depth = 0;
        bool copying = true;
        while (copying && cc->bail == NULL)
        {
            const uint32_t kind = tape_cc_peek(cc, 0);
            if (kind == TAPE_EOF || cc->replay_used + 4u >= cc->replay_capacity)
            {
                tape_cc_bail(cc, kind == TAPE_EOF ? "the unit ends inside a for statement" : "for statements' third expressions too long for the path");
            }
            else if (kind == TAPE_RPAREN && depth == 0)
            {
                copying = false;
            }
            else
            {
                depth += kind == TAPE_LPAREN;
                depth -= kind == TAPE_RPAREN;
                cc->replay_kinds[cc->replay_used] = (uint8_t)kind;
                cc->replay_data[cc->replay_used] = cc->data[cc->pos];
#if BUSTER_TAPE_DWARF
                cc->replay_lines[cc->replay_used] = cc->lines[cc->pos];
                cc->replay_files[cc->replay_used] = cc->line_files[cc->pos];
#endif
                cc->replay_used += 1;
                cc->pos += 1;
            }
        }
#if BUSTER_TAPE_DWARF
        // (The closing parenthesis and the end after it, where an empty expression's row is looked for, are where the
        // parenthesis is. The arrays have the window's pad past what they hold.)
        (void)tape_cc_peek(cc, 0);
        cc->replay_lines[cc->replay_used] = cc->lines[cc->pos];
        cc->replay_files[cc->replay_used] = cc->line_files[cc->pos];
        cc->replay_lines[cc->replay_used + 1u] = cc->lines[cc->pos];
        cc->replay_files[cc->replay_used + 1u] = cc->line_files[cc->pos];
#endif
        cc->pos += 1;
        cc->replay_kinds[cc->replay_used] = TAPE_RPAREN;
        cc->replay_kinds[cc->replay_used + 1u] = TAPE_EOF;
        memset(cc->replay_kinds + cc->replay_used + 2u, TAPE_END, BUSTER_TAPE_WINDOW_PAD);
        cc->replay_used += 2;
        tape_cc_pairs_of(cc->replay_kinds + control->a, cc->replay_pairs + control->a, cc->replay_used - control->a);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Functions.

// The function's parameters leave their registers for the frame, and its names are bound.
static __attribute__((noinline)) void tape_cc_parameters(TapeCC* cc, const TapeType* function)
{
    const uint32_t* const params = cc->params + function->first;
    const uint32_t result_type = function->inner;
    uint32_t gp = 0;
    uint32_t xmm = 0;
    uint32_t stack = 16;
    if (tape_cc_class(cc, result_type) == TAPE_CLASS_RECORD && tape_cc_result_in_memory(cc, result_type))
    {
        cc->locals += 8;
        cc->return_slot = -cc->locals;
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RDI, TAPE_RBP, cc->return_slot);
        gp = 1;
    }
    if (function->count != cc->param_name_count)
    {
        tape_cc_bail(cc, "a function definition whose parameters the path didn't name");
    }
    for (uint32_t i = 0; i < function->count && cc->bail == NULL; i += 1)
    {
        const uint32_t type = params[i];
        const uint32_t cls = tape_cc_class(cc, type);
        const uint32_t name = cc->param_names[i];
        const uint32_t size = tape_cc_size(cc, type);
        // An unnamed parameter in a definition is C23's (-Wc23-extensions before it); a register one's binding is marked,
        // so that its address isn't taken (#3820).
        if (__builtin_expect(name == 0, 0) && !cc->request->c23)
        {
            tape_cc_bail(cc, "a definition's unnamed parameter (-Wc23-extensions)");
        }
        // (A name two parameters have left at the list's end: tape_cc_params_named_twice.)
        TapeValue binding = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .sym = BUSTER_TAPE_LOCAL_PARAM | (i < 32u ? ((cc->register_params >> i) & 1u) * BUSTER_TAPE_LOCAL_REGISTER : 0u) };
        if (cls == TAPE_CLASS_RECORD)
        {
            const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
            uint32_t first = 0;
            uint32_t second = 0;
            const uint32_t skipped = tape_abi_registers(record->abi, &first, &second);
            const uint32_t need_gp = (first == BUSTER_TAPE_ABI_INTEGER) + (second == BUSTER_TAPE_ABI_INTEGER);
            const uint32_t need_xmm = (first == BUSTER_TAPE_ABI_SSE) + (second == BUSTER_TAPE_ABI_SSE);
            if (__builtin_expect((record->marks & BUSTER_TAPE_MARK_TRANSPARENT) != 0, 0))
            {
                // A transparent union's: its first member's convention, into the union's slot (c_tape_transparent.c, #4243).
                tape_cc_transparent_parameter(cc, type, &gp, &xmm, &stack, &binding);
            }
            else if (__builtin_expect(record->kind == TAPE_TYPE_VECTOR, 0) || tape_cc_record_holds_vector(cc, type))
            {
                // A vector, or a record a vector register takes whole, from its register to its slot (c_tape_vector.c);
                // past the eighth register, or a record of memory's class, where the caller left it: at its own
                // alignment from the arguments' start, which the caller aligned as much (#4252).
                const uint32_t passed = tape_cc_vector_passed(cc, type);
                if (passed == BUSTER_TAPE_VECTOR_RECORD_OTHER)
                {
                    tape_cc_bail(cc, "a parameter of a record that holds a vector and isn't passed as one or in memory");
                }
                else if (passed != BUSTER_TAPE_VECTOR_RECORD_MEMORY && xmm < 8u)
                {
                    cc->locals = (int32_t)(((uint32_t)cc->locals + size + 15u) & ~15u);
                    binding.disp = -cc->locals;
                    tape_cc_vector_param(cc, type, xmm++, binding.disp);
                }
                else
                {
                    const uint32_t align = record->align < 16u ? 16u : (record->align > 64u ? 64u : record->align);
                    stack = 16u + ((stack - 16u + align - 1u) & ~(align - 1u));
                    binding.disp = (int32_t)stack;
                    stack += (size + 7u) & ~7u;
                }
            }
            else if ((record->flags & BUSTER_TAPE_TYPE_COMPLETE) == 0 || tape_cc_argument_refused(cc, type, cls))
            {
                tape_cc_bail(cc, "a parameter of an incomplete record type, or of one the path doesn't class");
            }
            else if (record->abi != BUSTER_TAPE_ABI_MEMORY && gp + need_gp <= 6u && xmm + need_xmm <= 8u)
            {
                // Its eightbytes from their registers into a slot of 16 bytes. One of no class came in none: a record
                // of none (#4694) is its slot alone; one whose first has none, its second (#4698).
                cc->locals = (int32_t)(((uint32_t)cc->locals + 16u + 15u) & ~15u);
                binding.disp = -cc->locals;
                const int32_t at = binding.disp + (int32_t)skipped;
                if (first == BUSTER_TAPE_ABI_SSE)
                {
                    tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm++, TAPE_RBP, at);
                }
                else if (first != 0)
                {
                    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[gp++], TAPE_RBP, at);
                }
                if (second == BUSTER_TAPE_ABI_SSE)
                {
                    tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm++, TAPE_RBP, at + 8);
                }
                else if (second != 0)
                {
                    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[gp++], TAPE_RBP, at + 8);
                }
            }
            else
            {
                const uint32_t align = record->align > 8u ? 16u : 8u;
                stack = (stack + align - 1u) & ~(align - 1u);
                binding.disp = (int32_t)stack;
                stack += (size + 7u) & ~7u;
            }
        }
        else if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR))
        {
            if (cls == TAPE_CLASS_F80)
            {
                // A long double is where the caller put it: 16 bytes of its stack arguments, aligned to 16.
                stack = (stack + 15u) & ~15u;
                binding.disp = (int32_t)stack;
                stack += 16;
            }
            else if (cls == TAPE_CLASS_F128)
            {
                tape_cc_f128_parameter(cc, &binding, &xmm, &stack);
            }
            else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_WIDE128))
            {
                tape_cc_wide_parameter(cc, &binding, &gp, &stack);
            }
            else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_COMPLEX))
            {
                tape_cc_complex_param(cc, cls, &xmm, &stack, &binding.disp);
            }
            else if (cls == TAPE_CLASS_BITINT && tape_bitint_width(cc, type) > 64u && gp + 2u <= 6u)
            {
                // A _BitInt past 64 bits (#4252): an __int128's two registers; its reads make its value again.
                tape_cc_wide_parameter(cc, &binding, &gp, &stack);
            }
            else if (cls == TAPE_CLASS_BITINT && tape_bitint_width(cc, type) > 64u)
            {
                // (On the stack aligned to its own 8 bytes, where an __int128's is aligned to 16.)
                binding.disp = (int32_t)stack;
                stack += 16;
            }
            else if (cls == TAPE_CLASS_BITINT && gp < 6u)
            {
                // One to 64 bits: the register's 8 bytes, whose low N bits its reads make the value from.
                cc->locals = (int32_t)(((uint32_t)cc->locals + 8u + 7u) & ~7u);
                binding.disp = -cc->locals;
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[gp++], TAPE_RBP, binding.disp);
            }
            else if (cls == TAPE_CLASS_BITINT)
            {
                binding.disp = (int32_t)stack;
                stack += 8;
            }
            else
            {
                tape_cc_bail(cc, "a parameter of a type the path doesn't pass (_Complex)");
            }
        }
        else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT))
        {
            if (xmm < 8u)
            {
                cc->locals = (int32_t)(((uint32_t)cc->locals + 8u + 7u) & ~7u);
                binding.disp = -cc->locals;
                tape_x_rb(cc, tape_x_store_ops[cls], xmm++, TAPE_RBP, binding.disp);
            }
            else
            {
                binding.disp = (int32_t)stack;
                stack += 8;
            }
        }
        else if (gp < 6u)
        {
            // A home (#3820) takes the register's value and a byte of the frame (tape_cc_declaration's).
            uint32_t home;
            BUSTER_TAPE_HOME_TAKE(cc, name, BUSTER_TAPE_HOME_ALLOWED(cls, type), home);
            const uint32_t homed = 0u - (uint32_t)(home != 0);
            const uint32_t room = (8u & ~homed) | (1u & homed);
            cc->locals = (int32_t)(((uint32_t)cc->locals + room + room - 1u) & ~(room - 1u));
            binding.disp = -cc->locals;
            binding.reg = (uint8_t)(home | (TAPE_RBP & ~homed));
            // Eight bytes whatever the parameter's width: the caller's register holds the value extended as far
            // as its own type went, and the parameter reads its own width back.
            tape_x_rb_any(cc, tape_class_sizes[cls] == 8u ? 0x89u | BUSTER_TAPE_X_W : 0x89u, tape_arg_gp_regs[gp++], binding.reg, binding.disp, (uint32_t)(home != 0));
        }
        else
        {
            uint32_t home;
            BUSTER_TAPE_HOME_TAKE(cc, name, BUSTER_TAPE_HOME_ALLOWED(cls, type), home);
            binding.disp = (int32_t)stack;
            if (home != 0)
            {
                tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, home, TAPE_RBP, binding.disp);
                cc->locals += 1;
                binding.disp = -cc->locals;
                binding.reg = (uint8_t)home;
            }
            stack += 8;
        }
        BUSTER_TAPE_STREAM_PARAMETER(cc, i, &binding);
        if (name != 0)
        {
            tape_cc_bind(cc, name, binding);
            BUSTER_TAPE_WALL_PARAMETER(cc, name);
        }
#if BUSTER_TAPE_DWARF
        if (cc->bail == NULL)
        {
            tape_dwarf_parameter(cc, function, i, name, &binding);
        }
#endif
    }
    // A parameter declared as an array is marked on its binding (#3820): only a definition that has one looks. So is
    // one that is a pointer const itself.
    for (uint32_t marks = cc->array_params; __builtin_expect(marks != 0, 0) && cc->bail == NULL; marks &= marks - 1u)
    {
        const uint32_t i = (uint32_t)__builtin_ctz(marks);
        if (i < function->count && cc->param_names[i] != 0)
        {
            cc->bindings[cc->param_names[i]].sym |= BUSTER_TAPE_LOCAL_ARRAY_PARAM;
        }
    }
    for (uint32_t marks = cc->const_params; __builtin_expect(marks != 0, 0) && cc->bail == NULL; marks &= marks - 1u)
    {
        const uint32_t i = (uint32_t)__builtin_ctz(marks);
        if (i < function->count && cc->param_names[i] != 0)
        {
            cc->bindings[cc->param_names[i]].flags |= BUSTER_TAPE_VALUE_OWN_CONST;
        }
    }
#if BUSTER_TAPE_DWARF
    tape_dwarf_parameters_end(cc, function);
#endif
    if ((function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0)
    {
        // The register save area: the six general registers, then the eight vector ones where al says any came.
        cc->locals = (int32_t)(((uint32_t)cc->locals + 176u + 15u) & ~15u);
        cc->va_save = -cc->locals;
        for (uint32_t i = 0; i < 6u; i += 1)
        {
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[i], TAPE_RBP, cc->va_save + (int32_t)i * 8);
        }
        tape_x_rr(cc, 0x84, TAPE_RAX, TAPE_RAX);
        const uint32_t skip = tape_cc_jump_if(cc, TAPE_CC_E, 0);
        for (uint32_t i = 0; i < 8u; i += 1)
        {
            tape_x_rb(cc, 0x29 | BUSTER_TAPE_X_0F, i, TAPE_RBP, cc->va_save + 48 + (int32_t)i * 16);
        }
        tape_cc_patch_chain(cc, skip, tape_cc_here(cc));
        cc->va_gp = gp;
        cc->va_fp = xmm;
        cc->va_stack = stack;
    }
    if ((uint32_t)cc->locals > (uint32_t)cc->frame_max)
    {
        cc->frame_max = cc->locals;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Homes (#3820): a function's census, before its code. It counts how often the body names each name and marks those
// that can't be homes: a name whose address is taken, an object of a record, an array or a type no register holds (as
// the declarations spell them), a label. The five names named most often (at least BUSTER_TAPE_HOME_USES times) that
// nothing else binds are the function's homes where their declarations let them be (BUSTER_TAPE_HOME_TAKE). A body
// with asm, a call of setjmp's family or BUSTER_TAPE_CENSUS_TOKENS tokens or more has none.
//
// In two parts (#3743). The pass that makes a window's pairs (tape_cc_scan, once a window's refill, 64 tokens a block)
// reads the rules below for every token and leaves lists: the names a body counts, those it marks, and the `}` that
// end the unit's bodies. A function's census (tape_cc_census) then reads only its body's part of the lists, which a
// block's masks and the lists' lengths before it place without a pass over the body.

// The scan reads each token with its neighbours by table, a byte of rules each: the AND of what the token allows
// (tape_census_own), what the tokens just before and after it allow (tape_census_rules, by their categories) and what
// the token two before it allows (tape_census_two).
#define BUSTER_TAPE_CENSUS_COUNTED 0x01u // a name counted: not a member's, a tag's or a label's
#define BUSTER_TAPE_CENSUS_MARKED 0x02u  // a label, a record's object (`s.m`), an object of a type no home has, an array
#define BUSTER_TAPE_CENSUS_ADDRESS 0x04u // a name after a unary & (no operand ends before it), but for `&p->m`, `&a[i]`
#define BUSTER_TAPE_CENSUS_TAGGED 0x08u  // `struct s x`: a record's object
#define BUSTER_TAPE_CENSUS_PAIRED 0x10u  // a name after a name (`T x`, an object of a typedef's type?), but for a tag's
#define BUSTER_TAPE_CENSUS_OPENS 0x20u   // a ( after a unary &
#define BUSTER_TAPE_CENSUS_STOPS 0x40u   // the window's end (a body the window ends in), the unit's end, asm

// The token before a name, a category (a row of tape_census_rules).
#define BUSTER_TAPE_CENSUS_BEFORE_OTHER 0u
#define BUSTER_TAPE_CENSUS_BEFORE_MEMBER 1u    // . -> goto: a member's or a label's name follows
#define BUSTER_TAPE_CENSUS_BEFORE_TAG 2u       // struct union enum: a tag follows
#define BUSTER_TAPE_CENSUS_BEFORE_STATEMENT 3u // ; { }: a name and a colon after them are a label
#define BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME 4u  // a type no home has, or volatile: `double x`
#define BUSTER_TAPE_CENSUS_BEFORE_SPECIFIER 5u // another type specifier or qualifier: `int a[` declares an array
#define BUSTER_TAPE_CENSUS_BEFORE_NAME 6u
#define BUSTER_TAPE_CENSUS_BEFORE_AMP 7u
// The token after a name, a category (a column).
#define BUSTER_TAPE_CENSUS_AFTER_OTHER 0u
#define BUSTER_TAPE_CENSUS_AFTER_COLON 1u
#define BUSTER_TAPE_CENSUS_AFTER_DOT 2u
#define BUSTER_TAPE_CENSUS_AFTER_LBRACKET 3u
#define BUSTER_TAPE_CENSUS_AFTER_ARROW 4u

static const uint8_t tape_census_before[128] = {
    [TAPE_DOT] = BUSTER_TAPE_CENSUS_BEFORE_MEMBER << 3,
    [TAPE_ARROW] = BUSTER_TAPE_CENSUS_BEFORE_MEMBER << 3,
    [TAPE_KW_GOTO] = BUSTER_TAPE_CENSUS_BEFORE_MEMBER << 3,
    [TAPE_KW_STRUCT] = BUSTER_TAPE_CENSUS_BEFORE_TAG << 3,
    [TAPE_KW_UNION] = BUSTER_TAPE_CENSUS_BEFORE_TAG << 3,
    [TAPE_KW_ENUM] = BUSTER_TAPE_CENSUS_BEFORE_TAG << 3,
    [TAPE_SEMI] = BUSTER_TAPE_CENSUS_BEFORE_STATEMENT << 3,
    [TAPE_LBRACE] = BUSTER_TAPE_CENSUS_BEFORE_STATEMENT << 3,
    [TAPE_RBRACE] = BUSTER_TAPE_CENSUS_BEFORE_STATEMENT << 3,
    [TAPE_KW_CHAR] = BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME << 3,
    [TAPE_KW_SHORT] = BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME << 3,
    [TAPE_KW_FLOAT] = BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME << 3,
    [TAPE_KW_DOUBLE] = BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME << 3,
    [TAPE_KW_BOOL] = BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME << 3,
    [TAPE_KW_COMPLEX] = BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME << 3,
    [TAPE_KW_INT128] = BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME << 3,
    [TAPE_KW_FLOAT128] = BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME << 3,
    [TAPE_KW_SMALL_FLOAT] = BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME << 3,
    [TAPE_KW_VOLATILE] = BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME << 3,
    [TAPE_KW_VOID] = BUSTER_TAPE_CENSUS_BEFORE_SPECIFIER << 3,
    [TAPE_KW_INT] = BUSTER_TAPE_CENSUS_BEFORE_SPECIFIER << 3,
    [TAPE_KW_LONG] = BUSTER_TAPE_CENSUS_BEFORE_SPECIFIER << 3,
    [TAPE_KW_SIGNED] = BUSTER_TAPE_CENSUS_BEFORE_SPECIFIER << 3,
    [TAPE_KW_UNSIGNED] = BUSTER_TAPE_CENSUS_BEFORE_SPECIFIER << 3,
    [TAPE_KW_CONST] = BUSTER_TAPE_CENSUS_BEFORE_SPECIFIER << 3,
    [TAPE_KW_RESTRICT] = BUSTER_TAPE_CENSUS_BEFORE_SPECIFIER << 3,
    [TAPE_IDENT] = BUSTER_TAPE_CENSUS_BEFORE_NAME << 3,
    [TAPE_AMP] = BUSTER_TAPE_CENSUS_BEFORE_AMP << 3,
};

static const uint8_t tape_census_after[128] = {
    [TAPE_COLON] = BUSTER_TAPE_CENSUS_AFTER_COLON,
    [TAPE_DOT] = BUSTER_TAPE_CENSUS_AFTER_DOT,
    [TAPE_LBRACKET] = BUSTER_TAPE_CENSUS_AFTER_LBRACKET,
    [TAPE_ARROW] = BUSTER_TAPE_CENSUS_AFTER_ARROW,
};

// A name's rules by the categories of the tokens before (b) and after (n) it. Counted but for a member's, a tag's or a
// label's. Marked: a label; a record's object (`s.m`); after a type no home has; an array after a specifier or a
// typedef's name. An address after a unary &, but for a pointer's member or element. After a name, `struct s x`'s
// object (where two before it is struct or union) or `T x`'s (where T names a typedef). A ( after a unary & opens a run.
#define BUSTER_TAPE_CENSUS_LABEL(b, n) ((b) == BUSTER_TAPE_CENSUS_BEFORE_STATEMENT && (n) == BUSTER_TAPE_CENSUS_AFTER_COLON)
#define BUSTER_TAPE_CENSUS_OBJECT(b) ((b) != BUSTER_TAPE_CENSUS_BEFORE_MEMBER && (b) != BUSTER_TAPE_CENSUS_BEFORE_TAG)
#define BUSTER_TAPE_CENSUS_TYPE(b) \
    ((b) == BUSTER_TAPE_CENSUS_BEFORE_TAG || (b) == BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME || (b) == BUSTER_TAPE_CENSUS_BEFORE_SPECIFIER || (b) == BUSTER_TAPE_CENSUS_BEFORE_NAME)
#define BUSTER_TAPE_CENSUS_RULE(b, n) \
    (((BUSTER_TAPE_CENSUS_OBJECT(b) && !BUSTER_TAPE_CENSUS_LABEL(b, n)) ? BUSTER_TAPE_CENSUS_COUNTED : 0u) | \
     ((BUSTER_TAPE_CENSUS_LABEL(b, n) || ((n) == BUSTER_TAPE_CENSUS_AFTER_DOT && BUSTER_TAPE_CENSUS_OBJECT(b)) || (b) == BUSTER_TAPE_CENSUS_BEFORE_NOT_HOME || \
       ((n) == BUSTER_TAPE_CENSUS_AFTER_LBRACKET && BUSTER_TAPE_CENSUS_TYPE(b))) \
          ? BUSTER_TAPE_CENSUS_MARKED \
          : 0u) | \
     (((b) == BUSTER_TAPE_CENSUS_BEFORE_AMP && (n) != BUSTER_TAPE_CENSUS_AFTER_LBRACKET && (n) != BUSTER_TAPE_CENSUS_AFTER_ARROW) ? BUSTER_TAPE_CENSUS_ADDRESS : 0u) | \
     ((b) == BUSTER_TAPE_CENSUS_BEFORE_NAME ? BUSTER_TAPE_CENSUS_TAGGED | BUSTER_TAPE_CENSUS_PAIRED : 0u) | ((b) == BUSTER_TAPE_CENSUS_BEFORE_AMP ? BUSTER_TAPE_CENSUS_OPENS : 0u))
#define BUSTER_TAPE_CENSUS_ROW(b) \
    BUSTER_TAPE_CENSUS_RULE(b, 0u), BUSTER_TAPE_CENSUS_RULE(b, 1u), BUSTER_TAPE_CENSUS_RULE(b, 2u), BUSTER_TAPE_CENSUS_RULE(b, 3u), BUSTER_TAPE_CENSUS_RULE(b, 4u), \
        BUSTER_TAPE_CENSUS_RULE(b, 0u), BUSTER_TAPE_CENSUS_RULE(b, 0u), BUSTER_TAPE_CENSUS_RULE(b, 0u)
static const uint8_t tape_census_rules[64] = {
    BUSTER_TAPE_CENSUS_ROW(0u),
    BUSTER_TAPE_CENSUS_ROW(1u),
    BUSTER_TAPE_CENSUS_ROW(2u),
    BUSTER_TAPE_CENSUS_ROW(3u),
    BUSTER_TAPE_CENSUS_ROW(4u),
    BUSTER_TAPE_CENSUS_ROW(5u),
    BUSTER_TAPE_CENSUS_ROW(6u),
    BUSTER_TAPE_CENSUS_ROW(7u),
};

// What a token allows itself: a name every rule of a name, a ( a run, the ends and asm a stop.
static const uint8_t tape_census_own[128] = {
    [TAPE_END] = BUSTER_TAPE_CENSUS_STOPS,
    [TAPE_EOF] = BUSTER_TAPE_CENSUS_STOPS,
    [TAPE_KW_ASM] = BUSTER_TAPE_CENSUS_STOPS,
    [TAPE_IDENT] = BUSTER_TAPE_CENSUS_COUNTED | BUSTER_TAPE_CENSUS_MARKED | BUSTER_TAPE_CENSUS_ADDRESS | BUSTER_TAPE_CENSUS_TAGGED | BUSTER_TAPE_CENSUS_PAIRED,
    [TAPE_LPAREN] = BUSTER_TAPE_CENSUS_OPENS,
};

// Two before a name or a (, a token allows BUSTER_TAPE_CENSUS_TWO's rules but those its entry here flips: one an operand
// ends with (the & after it is binary) takes an address and a run away; one a member's, a tag's or a label's name
// follows takes the pair away; struct and union give the tagged object.
#define BUSTER_TAPE_CENSUS_TWO (BUSTER_TAPE_CENSUS_COUNTED | BUSTER_TAPE_CENSUS_MARKED | BUSTER_TAPE_CENSUS_ADDRESS | BUSTER_TAPE_CENSUS_PAIRED | BUSTER_TAPE_CENSUS_OPENS)
#define BUSTER_TAPE_CENSUS_OPERAND (BUSTER_TAPE_CENSUS_ADDRESS | BUSTER_TAPE_CENSUS_OPENS)
static const uint8_t tape_census_two[128] = {
    [TAPE_IDENT] = BUSTER_TAPE_CENSUS_OPERAND,
    [TAPE_INT] = BUSTER_TAPE_CENSUS_OPERAND,
    [TAPE_INT_PATTERN] = BUSTER_TAPE_CENSUS_OPERAND,
    [TAPE_CHAR] = BUSTER_TAPE_CENSUS_OPERAND,
    [TAPE_NUMBER] = BUSTER_TAPE_CENSUS_OPERAND,
    [TAPE_STRING] = BUSTER_TAPE_CENSUS_OPERAND,
    [TAPE_RBRACKET] = BUSTER_TAPE_CENSUS_OPERAND,
    [TAPE_INC] = BUSTER_TAPE_CENSUS_OPERAND,
    [TAPE_DEC] = BUSTER_TAPE_CENSUS_OPERAND,
    [TAPE_KW_FUNC_NAME] = BUSTER_TAPE_CENSUS_OPERAND,
    [TAPE_DOT] = BUSTER_TAPE_CENSUS_PAIRED,
    [TAPE_ARROW] = BUSTER_TAPE_CENSUS_PAIRED,
    [TAPE_KW_GOTO] = BUSTER_TAPE_CENSUS_PAIRED,
    [TAPE_KW_ENUM] = BUSTER_TAPE_CENSUS_PAIRED,
    [TAPE_KW_STRUCT] = BUSTER_TAPE_CENSUS_PAIRED | BUSTER_TAPE_CENSUS_TAGGED,
    [TAPE_KW_UNION] = BUSTER_TAPE_CENSUS_PAIRED | BUSTER_TAPE_CENSUS_TAGGED,
};
_Static_assert(TAPE_KIND_COUNT <= 128u, "a kind's entry is one of 128");

// The padding's 16 names, past the identifiers' slots.
static const uint32_t tape_census_iota[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

// The lanes of a block, for its braces' running sum.
static const uint8_t tape_census_lanes[64] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
};


// The first `n` of a vector's 16 lanes, all of them from 16 on (_bzhi_u32 reads its count's low byte alone: 260 names
// left were 4 lanes, and a census of 272 names or more skipped some, #3743). Without a ?:, whose arms the compile's
// count (G2) counts.
#define BUSTER_TAPE_CENSUS_LANES(n) ((__mmask16)(_bzhi_u32(0xffffu, (n)) | (0u - (uint32_t)((n) >= 16u))))

// The 16 lanes of a block's `chunk` (16 of its 64) of `mask`.
#define BUSTER_TAPE_CENSUS_CHUNK(mask, chunk) ((__mmask16)((mask) >> (16u * (chunk))))

// The `}` of a block's 64 tokens (given their `{` and `}` masks) that bring the braces' depth back to 0, lane by lane
// by their running sum, and the depth after the block. Only a block with as many `}` as the depth before it can end a
// body (the sum's bytes wrap past 127 levels).
#define BUSTER_TAPE_CENSUS_BRACES_MASKS(lbrace_, rbrace_, closes_, lanes, depth, ends) \
    do \
    { \
        __m512i sum_ = _mm512_mask_blend_epi8((rbrace_), _mm512_maskz_set1_epi8((lbrace_), 1), _mm512_set1_epi8(-1)); \
        sum_ = _mm512_add_epi8(sum_, _mm512_maskz_permutexvar_epi8(~UINT64_C(0) << 1, _mm512_sub_epi8((lanes), _mm512_set1_epi8(1)), sum_)); \
        sum_ = _mm512_add_epi8(sum_, _mm512_maskz_permutexvar_epi8(~UINT64_C(0) << 2, _mm512_sub_epi8((lanes), _mm512_set1_epi8(2)), sum_)); \
        sum_ = _mm512_add_epi8(sum_, _mm512_maskz_permutexvar_epi8(~UINT64_C(0) << 4, _mm512_sub_epi8((lanes), _mm512_set1_epi8(4)), sum_)); \
        sum_ = _mm512_add_epi8(sum_, _mm512_maskz_permutexvar_epi8(~UINT64_C(0) << 8, _mm512_sub_epi8((lanes), _mm512_set1_epi8(8)), sum_)); \
        sum_ = _mm512_add_epi8(sum_, _mm512_maskz_permutexvar_epi8(~UINT64_C(0) << 16, _mm512_sub_epi8((lanes), _mm512_set1_epi8(16)), sum_)); \
        sum_ = _mm512_add_epi8(sum_, _mm512_maskz_permutexvar_epi8(~UINT64_C(0) << 32, _mm512_sub_epi8((lanes), _mm512_set1_epi8(32)), sum_)); \
        (ends) = _mm512_cmpeq_epi8_mask(_mm512_add_epi8(sum_, _mm512_set1_epi8((char)(depth))), _mm512_setzero_si512()) & (rbrace_) & (UINT64_C(0) - (uint64_t)((closes_) >= (depth))); \
        (depth) += (uint32_t)__builtin_popcountll(lbrace_) - (closes_); \
    } while (0)

// A census's names past 16 that can be homes: the five greatest keys (count above name) of the `keys` at `list`, in a
// vector.
static __attribute__((noinline, cold)) __m512i tape_cc_census_greatest(const uint32_t* list, uint32_t keys)
{
    __m512i result = _mm512_setzero_si512();
    uint32_t below = UINT32_MAX;
    for (uint32_t r = 0; r < BUSTER_TAPE_HOMES_MAX; r += 1)
    {
        __m512i greatest = _mm512_setzero_si512();
        for (uint32_t i = 0; i < keys; i += 16)
        {
            const __mmask16 k = BUSTER_TAPE_CENSUS_LANES(keys - i);
            const __m512i key = _mm512_maskz_loadu_epi32(k, list + i);
            greatest = _mm512_mask_max_epu32(greatest, _mm512_cmplt_epu32_mask(key, _mm512_set1_epi32((int32_t)below)), greatest, key);
        }
        below = _mm512_reduce_max_epu32(greatest);
        result = _mm512_mask_set1_epi32(result, (__mmask16)(1u << r), (int32_t)below);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The window's scan (#3743): the pass that makes a window's pairs reads what the censuses of its functions need too,
// each token once, 64 a turn, whatever function it is in.

// In the names list, a name after a name (BUSTER_TAPE_CENSUS_PAIRED): the name before it is the entry before it.
#define BUSTER_TAPE_SCAN_PAIRED 0x80000000u
// In the marks list, an asm (BUSTER_TAPE_CENSUS_STOPS): a word past the padding's, marked as a name is.
#define BUSTER_TAPE_CENSUS_STOP (BUSTER_TAPE_CENSUS_PAD + 16u)

// The names and the marks of a block's `chunk` (16 of its 64 tokens) appended to the scan's lists, by one load of
// their ids.
#define BUSTER_TAPE_SCAN_TAKE(names_list, named, counted, paired, marks_list, marked, marks, stops, data, chunk) \
    do \
    { \
        const __m512i ids_ = _mm512_maskz_loadu_epi32(BUSTER_TAPE_CENSUS_CHUNK((counted) | (marks), chunk), (data) + 16u * (chunk)); \
        const __m512i names_ = _mm512_mask_or_epi32(ids_, BUSTER_TAPE_CENSUS_CHUNK(paired, chunk), ids_, _mm512_set1_epi32((int32_t)BUSTER_TAPE_SCAN_PAIRED)); \
        const __m512i marks_ = _mm512_mask_mov_epi32(ids_, BUSTER_TAPE_CENSUS_CHUNK(stops, chunk), _mm512_set1_epi32((int32_t)BUSTER_TAPE_CENSUS_STOP)); \
        _mm512_storeu_si512((names_list) + (named), _mm512_maskz_compress_epi32(BUSTER_TAPE_CENSUS_CHUNK(counted, chunk), names_)); \
        _mm512_storeu_si512((marks_list) + (marked), _mm512_maskz_compress_epi32(BUSTER_TAPE_CENSUS_CHUNK(marks, chunk), marks_)); \
        (named) += (uint32_t)__builtin_popcount(BUSTER_TAPE_CENSUS_CHUNK(counted, chunk)); \
        (marked) += (uint32_t)__builtin_popcount(BUSTER_TAPE_CENSUS_CHUNK(marks, chunk)); \
    } while (0)

// A window's pairs (tape_cc_pairs_of's) and its scan. `kinds` has BUSTER_TAPE_WINDOW_PAD bytes of TAPE_END after its
// `count` tokens and `pairs` room for 64 past them.
static __attribute__((noinline)) void tape_cc_scan(TapeScan* scan, const uint8_t* kinds, const uint32_t* data, uint8_t* pairs, uint32_t count)
{
    const __m512i leads_low = _mm512_loadu_si512(tape_expr_leads);
    const __m512i leads_high = _mm512_loadu_si512(tape_expr_leads + 64);
    const __m512i follows_low = _mm512_loadu_si512(tape_expr_follows);
    const __m512i follows_high = _mm512_loadu_si512(tape_expr_follows + 64);
    const __m512i lanes = _mm512_loadu_si512(tape_census_lanes);
    TapeScanBlock* block = scan->blocks;
    // The lists (tape_cc_scan_init has their places).
    const uint64_t capacity = scan->capacity;
    const uint64_t room = (uint64_t)count + BUSTER_TAPE_SCAN_ROOM;
    uint32_t* const names_list = (uint32_t*)(scan->blocks + (count >> 6) + 2u) + 16;
    uint32_t* const marks_far = (uint32_t*)(scan->blocks + (capacity >> 6) + 2u) + 16u + capacity + BUSTER_TAPE_SCAN_ROOM;
    uint32_t* const marks_list = count < BUSTER_TAPE_SCAN_SHARED ? names_list + room : marks_far;
    uint32_t* const closers_list = count < BUSTER_TAPE_SCAN_SHARED ? marks_list + room : marks_far + capacity + BUSTER_TAPE_SCAN_ROOM;
    scan->names = names_list;
    scan->marks = marks_list;
    scan->closers = closers_list;
    uint32_t named = 0;
    uint32_t marked = 0;
    uint32_t closed = 0;
    uint32_t depth = scan->depth;
    // The window's first token has none before it, and its second none two before.
    uint64_t behind = ~UINT64_C(1);
    uint64_t two_behind = ~UINT64_C(3);
    // A run of parentheses after a unary & that the block before left open.
    unsigned char run = 0;
    uint32_t i = 0;
    // A window that opens with depth > 0 begins inside an already-open top-level `{ ... }` (static initializer,
    // record/enum definition, deferred body, or a function whose census already ran at its `{`): no function body can
    // start until depth returns to 0. Emit only `pairs` and track brace depth until a block closes to 0 (#4640).
    if (depth != 0)
    {
        bool open_prefix = true;
        while (i < count && open_prefix)
        {
            const __m512i v = _mm512_loadu_si512(kinds + i);
            const uint64_t lbrace = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_LBRACE));
            const uint64_t rbrace = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_RBRACE));
            const uint32_t closes = (uint32_t)__builtin_popcountll(rbrace);
            uint32_t next_depth = depth + (uint32_t)__builtin_popcountll(lbrace) - closes;
            if (__builtin_expect(closes >= depth, 0))
            {
                uint32_t d = depth;
                uint64_t ends;
                BUSTER_TAPE_CENSUS_BRACES_MASKS(lbrace, rbrace, closes, lanes, d, ends);
                if (ends != 0)
                {
                    open_prefix = false;
                }
                else
                {
                    next_depth = d;
                }
            }
            if (open_prefix)
            {
                const __m512i after = _mm512_loadu_si512(kinds + i + 1u);
                const uint64_t ident = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_IDENT));
                const __m512i lead = _mm512_permutex2var_epi8(leads_low, v, leads_high);
                const __m512i follow = _mm512_permutex2var_epi8(follows_low, after, follows_high);
                _mm512_storeu_si512(pairs + i, _mm512_mask_add_epi8(lead, ident | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_INT)), lead, follow));
                *block = (TapeScanBlock){ .names_before = 0, .marks_before = 0, .closers_before = 0, .depth = depth };
                depth = next_depth;
                behind = ~UINT64_C(0);
                two_behind = ~UINT64_C(0);
                block += 1;
                i += 64;
            }
        }
    }
    if (i < count)
    {
        const __m512i own_low = _mm512_loadu_si512(tape_census_own);
        const __m512i own_high = _mm512_loadu_si512(tape_census_own + 64);
        const __m512i before_low = _mm512_loadu_si512(tape_census_before);
        const __m512i before_high = _mm512_loadu_si512(tape_census_before + 64);
        const __m512i after_low = _mm512_loadu_si512(tape_census_after);
        const __m512i after_high = _mm512_loadu_si512(tape_census_after + 64);
        const __m512i rules = _mm512_loadu_si512(tape_census_rules);
        const __m512i two_low = _mm512_xor_si512(_mm512_loadu_si512(tape_census_two), _mm512_set1_epi8((char)BUSTER_TAPE_CENSUS_TWO));
        const __m512i two_high = _mm512_xor_si512(_mm512_loadu_si512(tape_census_two + 64), _mm512_set1_epi8((char)BUSTER_TAPE_CENSUS_TWO));
        for (; i < count; i += 64)
        {
            const __m512i v = _mm512_loadu_si512(kinds + i);
            const __m512i after = _mm512_loadu_si512(kinds + i + 1u);
            const uint64_t ident = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_IDENT));
            // The pairs: each token's operand case, with the next token's for a name or a small constant.
            const __m512i lead = _mm512_permutex2var_epi8(leads_low, v, leads_high);
            const __m512i follow = _mm512_permutex2var_epi8(follows_low, after, follows_high);
            _mm512_storeu_si512(pairs + i, _mm512_mask_add_epi8(lead, ident | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_INT)), lead, follow));
            const uint64_t lbrace = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_LBRACE));
            const uint64_t rbrace = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_RBRACE));
            if (depth == 0 && (lbrace | rbrace) == 0)
            {
                *block = (TapeScanBlock){ .names_before = named, .marks_before = marked, .closers_before = closed, .depth = 0 };
                run = 0;
            }
            else
            {
                // The census's rules: each token's with its neighbours'.
                const __m512i before = _mm512_maskz_loadu_epi8(behind, kinds + i - 1u);
                const __m512i two_before = _mm512_maskz_loadu_epi8(two_behind, kinds + i - 2u);
                const __m512i own = _mm512_permutex2var_epi8(own_low, v, own_high);
                const __m512i near = _mm512_permutexvar_epi8(
                    _mm512_or_si512(_mm512_permutex2var_epi8(before_low, before, before_high), _mm512_permutex2var_epi8(after_low, after, after_high)), rules);
                const __m512i rule = _mm512_ternarylogic_epi64(own, near, _mm512_permutex2var_epi8(two_low, two_before, two_high), 0x80);
                const uint64_t counted = _mm512_test_epi8_mask(rule, _mm512_set1_epi8((char)BUSTER_TAPE_CENSUS_COUNTED));
                const uint64_t paired = _mm512_test_epi8_mask(rule, _mm512_set1_epi8((char)BUSTER_TAPE_CENSUS_PAIRED));
                const uint64_t stops = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_KW_ASM));
                // An & before a run of parentheses takes the address of the name after the run where a `)` follows the name
                // (`&((x))`, not Lua's `&((base + i)->val)`: anything else after it is a pointer's or a record's, or no
                // lvalue), but for a member or an element after that `)` (Lua's `&(ra)->val`, which `s2v` writes 127 times in
                // luaV_execute). The run's first parenthesis added to the parentheses' mask carries through the run, to the
                // name, and into the next block where the run goes on there. The token two after the block's last is read
                // alone (the padding's last where the block is the window's last token's).
                const uint64_t opens = _mm512_test_epi8_mask(rule, _mm512_set1_epi8((char)BUSTER_TAPE_CENSUS_OPENS));
                const uint64_t lparen = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_LPAREN));
                unsigned long long carried;
                run = _addcarry_u64(run, lparen, opens, &carried);
                const uint32_t far = i + 65u - (uint32_t)(i + 1u == count);
                const uint64_t member_far = (uint64_t)((uint32_t)(kinds[far] == TAPE_ARROW) | (uint32_t)(kinds[far] == TAPE_LBRACKET)) << 63;
                const uint64_t member = ((_mm512_cmpeq_epi8_mask(after, _mm512_set1_epi8(TAPE_ARROW)) | _mm512_cmpeq_epi8_mask(after, _mm512_set1_epi8(TAPE_LBRACKET))) >> 1) | member_far;
                const uint64_t named_run = ident & carried & _mm512_cmpeq_epi8_mask(after, _mm512_set1_epi8(TAPE_RPAREN)) & ~member;
                const uint64_t marks = _mm512_test_epi8_mask(rule, _mm512_set1_epi8((char)(BUSTER_TAPE_CENSUS_MARKED | BUSTER_TAPE_CENSUS_ADDRESS | BUSTER_TAPE_CENSUS_TAGGED))) | named_run | stops;
                block->names = counted;
                block->marks = marks;
                block->names_before = named;
                block->marks_before = marked;
                block->closers_before = closed;
                block->depth = depth;
                BUSTER_TAPE_SCAN_TAKE(names_list, named, counted, paired, marks_list, marked, marks, stops, data + i, 0u);
                BUSTER_TAPE_SCAN_TAKE(names_list, named, counted, paired, marks_list, marked, marks, stops, data + i, 1u);
                BUSTER_TAPE_SCAN_TAKE(names_list, named, counted, paired, marks_list, marked, marks, stops, data + i, 2u);
                BUSTER_TAPE_SCAN_TAKE(names_list, named, counted, paired, marks_list, marked, marks, stops, data + i, 3u);
                // The } that bring the braces back to the unit's level: branch-free AVX-512 prefix sum and compressed store.
                const uint32_t closes_in = (uint32_t)__builtin_popcountll(rbrace);
                uint64_t ends;
                BUSTER_TAPE_CENSUS_BRACES_MASKS(lbrace, rbrace, closes_in, lanes, depth, ends);
                block->closers = ends;
                const __m512i end_lanes = _mm512_maskz_compress_epi8(ends, lanes);
                _mm512_storeu_si512(closers_list + closed, _mm512_add_epi32(_mm512_cvtepu8_epi32(_mm512_castsi512_si128(end_lanes)), _mm512_set1_epi32((int32_t)i)));
                const uint32_t closes = (uint32_t)__builtin_popcountll(ends);
                if (__builtin_expect(closes > 16u, 0))
                {
                    uint8_t rest[64];
                    _mm512_storeu_si512(rest, end_lanes);
                    for (uint32_t c = 16; c < closes; c += 1)
                    {
                        closers_list[closed + c] = i + rest[c];
                    }
                }
                closed += closes;
            }
            behind = ~UINT64_C(0);
            two_behind = ~UINT64_C(0);
            block += 1;
        }
    }
    // The window's end is its own case, whatever follows it.
    pairs[count] = tape_expr_leads[TAPE_END];
    *block = (TapeScanBlock){ .names_before = named, .marks_before = marked, .closers_before = closed, .depth = depth };
    scan->count = count;
    scan->closer_count = closed;
}

// The braces open before the window's token `at`: a refill's first kept token's, the next window's first.
static uint32_t tape_cc_scan_depth(const TapeScan* scan, const uint8_t* kinds, uint32_t at)
{
    const uint32_t token = at < scan->count ? at : scan->count;
    const __m512i v = _mm512_maskz_loadu_epi8(_bzhi_u64(~UINT64_C(0), token & 63u), kinds + (token & ~63u));
    const uint32_t opened = (uint32_t)__builtin_popcountll(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_LBRACE)));
    const uint32_t closed = (uint32_t)__builtin_popcountll(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(TAPE_RBRACE)));
    return scan->blocks[token >> 6].depth + opened - closed;
}

// ---------------------------------------------------------------------------------------------------------------------
// A function's census.

// The scan's closers before the token `at`.
#define BUSTER_TAPE_CENSUS_CLOSERS(scan, at) \
    ((scan)->blocks[(at) >> 6].closers_before + (uint32_t)__builtin_popcountll(_bzhi_u64((scan)->blocks[(at) >> 6].closers, (at) & 63u)))

// The lane `lane` of 16 ids, and of 4.
#define BUSTER_TAPE_CENSUS_ID(ids, lane) ((uint32_t)_mm_extract_epi32(_mm512_extracti32x4_epi32((ids), (lane) >> 2), (lane) & 3))
#define BUSTER_TAPE_CENSUS_ID4(ids, lane) ((uint32_t)_mm_extract_epi32((ids), (lane)))

// The name in a lane counted: 4 off its word, whose count is 0 minus what was taken. The borrow is the name's first
// in the body (a word under 4 has no count), shifted into `firsts`: one subtraction in memory and one add with carry
// a name. The lanes go from the last to the first, which leaves lane 0 in bit 0.
// (A word at a time, with each id taken out of the register: on the 9700X a histogram of 12 names costs 0.77 ticks of
// the TSC a name this way, 1.51 by vpconflictd and 1.73 by a gather and a scatter; and a 4-byte load from 64 bytes just
// stored waits 11 ticks for the store. tape-homes-cost-3743-2026-12-06's ub.c and fw.c in buster-performance.)
#define BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, lane, firsts) \
    do \
    { \
        uint32_t* const word_ = (census) + BUSTER_TAPE_CENSUS_ID(ids, lane); \
        const uint8_t first_ = _subborrow_u32(0, *word_, BUSTER_TAPE_CENSUS_ONE, word_); \
        (void)_addcarry_u32(first_, (firsts), (firsts), &(firsts)); \
    } while (0)

// The word of the name in a lane taken (`word`) and given back to the census.
#define BUSTER_TAPE_CENSUS_GIVE(census, ids, lane, word) \
    const uint32_t word = (census)[BUSTER_TAPE_CENSUS_ID(ids, lane)]; \
    (census)[BUSTER_TAPE_CENSUS_ID(ids, lane)] = word & BUSTER_TAPE_CENSUS_SPECIAL

// The words of the marks list's 4 names from `at` changed by `op` with `bits`, the padding's names in the lanes past
// the list's `count`: a body marks two names, and most none.
#define BUSTER_TAPE_CENSUS_MARKS4(census, list, at, count, pad, op, bits) \
    do \
    { \
        const __m128i ids_ = _mm_mask_mov_epi32(_mm512_castsi512_si128(pad), (__mmask8)_bzhi_u32(BUSTER_TAPE_CENSUS_LANES((count) - (at)), 4), _mm_loadu_si128((const __m128i*)((list) + (at)))); \
        (census)[BUSTER_TAPE_CENSUS_ID4(ids_, 0)] op (bits); \
        (census)[BUSTER_TAPE_CENSUS_ID4(ids_, 1)] op (bits); \
        (census)[BUSTER_TAPE_CENSUS_ID4(ids_, 2)] op (bits); \
        (census)[BUSTER_TAPE_CENSUS_ID4(ids_, 3)] op (bits); \
    } while (0)

// The greatest key left in `top` taken out of it.
#define BUSTER_TAPE_CENSUS_GREATEST(key) \
    const uint32_t key = _mm512_reduce_max_epu32(top); \
    top = _mm512_maskz_mov_epi32(_mm512_cmpneq_epi32_mask(top, _mm512_set1_epi32((int32_t)key)), top)

// The window refilled, everything from the current token kept, until the body at the current token ends in it; or
// the unit ends, or the body is longer than a census reads.
static __attribute__((noinline, cold)) void tape_cc_census_more(TapeCC* cc)
{
    const TapeScan* const scan = cc->scan;
    bool more = scan->whole == 0;
    while (more)
    {
        const uint32_t pos = cc->pos;
        const bool ended = scan->count != 0 && cc->kinds[scan->count - 1u] == TAPE_EOF;
        more = BUSTER_TAPE_CENSUS_CLOSERS(scan, pos) >= scan->closer_count && !ended && scan->count - pos <= BUSTER_TAPE_CENSUS_TOKENS && cc->bail == NULL;
        if (more)
        {
            // (As tape_cc_peek_slow keeps its tokens.)
            const uint32_t hold = cc->hold;
            const uint32_t held = pos < hold ? pos : hold;
            cc->hold = held;
            cc->pos = scan->count;
            tape_cc_refill(cc);
            const uint32_t moved = held - cc->hold;
            cc->pos = pos - moved;
            cc->hold = hold == UINT32_MAX ? UINT32_MAX : hold - moved;
        }
    }
}

// The homes of the function whose body starts at the current token (its `{`): up to five of the names the body
// counts three times or more, the most counted first, that it doesn't mark and that are bound to nothing before it.
// The window's scan (tape_cc_scan) left the body's end, its names and its marks; the census counts the names, a word
// each, and reads each name's word once.
static __attribute__((noinline)) void tape_cc_census(TapeCC* cc, const TapeType* function)
{
    // A compile's first census marks setjmp's family (by the ids the pipe interned where the front's thread has
    // started).
    if (__builtin_expect(cc->census_ready == 0, 0))
    {
        cc->census_ready = 1;
        if (!tape_cc_census_specials(cc))
        {
            tape_cc_bail(cc, "the identifier table is full");
        }
    }
    // The body's end: the first } at the unit's level after its brace, which the window's scan found. A body the
    // window ends in has the window refilled first.
    const TapeScan* const scan = cc->scan;
    if (__builtin_expect(BUSTER_TAPE_CENSUS_CLOSERS(scan, cc->pos) >= scan->closer_count, 0))
    {
        tape_cc_census_more(cc);
    }
    const uint32_t pos = cc->pos;
    const TapeScanBlock* const first = scan->blocks + (pos >> 6);
    const uint32_t closer = BUSTER_TAPE_CENSUS_CLOSERS(scan, pos);
    const uint32_t found = (uint32_t)(closer < scan->closer_count);
    const uint32_t end = pos + ((scan->closers[closer] - pos) & (0u - found));
    // A body with no end (the unit's end, without its brace) or one too long has no census.
    uint32_t halt = (found ^ 1u) | (uint32_t)(end - pos >= BUSTER_TAPE_CENSUS_TOKENS);
    // Its names and its marks: the scan's lists between its braces.
    const TapeScanBlock* const last = scan->blocks + (end >> 6);
    const uint64_t below = _bzhi_u64(~UINT64_C(0), pos & 63u);
    const uint64_t through = _bzhi_u64(~UINT64_C(0), (end & 63u) + 1u);
    const uint32_t names_first = first->names_before + (uint32_t)__builtin_popcountll(first->names & below);
    const uint32_t marks_first = first->marks_before + (uint32_t)__builtin_popcountll(first->marks & below);
    const uint32_t names = (last->names_before + (uint32_t)__builtin_popcountll(last->names & through) - names_first) & (halt - 1u);
    const uint32_t marked = (last->marks_before + (uint32_t)__builtin_popcountll(last->marks & through) - marks_first) & (halt - 1u);
    const uint32_t* const name_list = scan->names + names_first;
    const uint32_t* const mark_list = scan->marks + marks_first;
    uint32_t* const census = cc->census;
    const TapeValue* const bindings = cc->bindings;
    const __m512i pad = _mm512_add_epi32(_mm512_set1_epi32((int32_t)BUSTER_TAPE_CENSUS_PAD), _mm512_loadu_si512(tape_census_iota));

    // The parameters of types no home has (their declarations are before the body), marked as the body's marks are.
    // Scalar loop over param_count avoids an unconditional microcoded 16-lane vpgatherdd on every function (#4594).
    const uint32_t param_count = function->count < cc->param_name_count ? function->count : cc->param_name_count;
    uint32_t* const param_list = cc->census_params;
    uint32_t param_marks = 0;
    for (uint32_t p = 0; p < param_count; p += 1u)
    {
        const uint32_t id = cc->param_names[p];
        if (id != 0)
        {
            const uint32_t pt = cc->params[function->first + p];
            const uint32_t cls = tape_cc_class(cc, pt);
            const uint32_t qual = (pt & BUSTER_TAPE_TYPE_QUALIFIERS) >> (3u + 2u * (pt & BUSTER_TAPE_TYPE_DEPTH));
            if (((BUSTER_TAPE_CLASSES_HOME >> cls) & 1u) == 0 || (qual & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0)
            {
                census[id] |= BUSTER_TAPE_CENSUS_MARK;
                param_list[param_marks] = id;
                param_marks += 1u;
            }
        }
    }

    // The body's marks, 4 a turn. An asm's is the stop's word's: a body with asm has no homes.
    for (uint32_t marking = 0; marking < marked; marking += 4u)
    {
        BUSTER_TAPE_CENSUS_MARKS4(census, mark_list, marking, marked, pad, |=, BUSTER_TAPE_CENSUS_MARK);
    }
    halt |= (uint32_t)(census[BUSTER_TAPE_CENSUS_STOP] != 0);

    // The counts, a name at a time, 16 names a turn from a register: the padding's names fill the last turn's lanes.
    // A name after a typedef's is an object of its type, which a home may not hold (`T x`, a record's or a double's):
    // marked. The names the turn counted first are the body's distinct names: kept in a register, 16 of them at a
    // time written to the list whole (a store a candidates' turn loads back as it was written, #3743).
    uint32_t* const first_list = scan->closers + scan->closer_count + BUSTER_TAPE_SCAN_ROOM;
    __m512i pending = _mm512_setzero_si512();
    uint32_t held = 0;
    uint32_t listed = 0;
    if (names != 0)
    {
        uint32_t counted = 0;
        do
        {
            const __m512i entries = _mm512_loadu_si512(name_list + counted);
            const __mmask16 k = BUSTER_TAPE_CENSUS_LANES(names - counted);
            const __m512i ids = _mm512_mask_and_epi32(pad, k, entries, _mm512_set1_epi32((int32_t)~BUSTER_TAPE_SCAN_PAIRED));
            for (uint32_t pairs = k & _mm512_test_epi32_mask(entries, _mm512_set1_epi32((int32_t)BUSTER_TAPE_SCAN_PAIRED)); pairs != 0; pairs &= pairs - 1u)
            {
                const uint32_t at = counted + (uint32_t)__builtin_ctz(pairs);
                const TapeValue* const named = bindings + ((name_list + at)[-1] & ~BUSTER_TAPE_SCAN_PAIRED);
                const uint32_t typed = (uint32_t)(named->kind == TAPE_VALUE_TYPEDEF) & (uint32_t)(((BUSTER_TAPE_CLASSES_HOME >> tape_cc_class(cc, named->type)) & 1u) == 0);
                census[name_list[at] & ~BUSTER_TAPE_SCAN_PAIRED] |= BUSTER_TAPE_CENSUS_MARK & (0u - typed);
            }
            uint32_t firsts = 0;
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 15, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 14, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 13, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 12, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 11, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 10, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 9, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 8, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 7, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 6, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 5, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 4, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 3, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 2, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 1, firsts);
            BUSTER_TAPE_CENSUS_COUNT_LANE(census, ids, 0, firsts);
            const __mmask16 fresh_lanes = (__mmask16)(firsts & k);
            const __m512i fresh = _mm512_maskz_compress_epi32(fresh_lanes, ids);
            // The register filled from the lane after its last, written, and where it is full left with the rest.
            pending = _mm512_mask_expand_epi32(pending, (__mmask16)~BUSTER_TAPE_CENSUS_LANES(held), fresh);
            _mm512_storeu_si512(first_list + listed, pending);
            const __m512i rest = _mm512_maskz_compress_epi32((__mmask16)(0xffffu << (16u - held)), fresh);
            held += (uint32_t)__builtin_popcount(fresh_lanes);
            const uint32_t full = 0u - (uint32_t)(held >= 16u);
            pending = _mm512_mask_mov_epi32(pending, (__mmask16)full, rest);
            listed += 16u & full;
            held -= 16u & full;
            counted += 16;
        } while (counted < names);
        _mm512_storeu_si512(first_list + listed, pending);
    }

    // The candidates: each distinct name, counted often enough, not marked, bound to nothing else now (a file-scope
    // name a local would hide stays in the frame). Its word is read and given back. A key is the count above the
    // reversed first-appearance index so tie-breaking depends strictly on the function's own tokens (never on header
    // identifier numbering). The first 16 keys stay in a register.
    const uint32_t distinct = listed + held;
    uint32_t* const key_list = first_list + listed + 16;
    const __m512i lane_step = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    const __m512i key_mask = _mm512_set1_epi32(0x1fffff);
    __m512i top = _mm512_setzero_si512();
    uint32_t keys = 0;
    uint32_t special = 0;
    for (uint32_t read = 0; read < distinct; read += 16u)
    {
        const __m512i named = _mm512_mask_loadu_epi32(pending, (__mmask16)(0u - (uint32_t)(read < listed)), first_list + read);
        const __mmask16 k = BUSTER_TAPE_CENSUS_LANES(distinct - read);
        const __m512i ids = _mm512_mask_mov_epi32(pad, k, named);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 0, word0);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 1, word1);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 2, word2);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 3, word3);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 4, word4);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 5, word5);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 6, word6);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 7, word7);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 8, word8);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 9, word9);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 10, word10);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 11, word11);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 12, word12);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 13, word13);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 14, word14);
        BUSTER_TAPE_CENSUS_GIVE(census, ids, 15, word15);
        const __m512i words = _mm512_setr_epi32(
            (int32_t)word0, (int32_t)word1, (int32_t)word2, (int32_t)word3, (int32_t)word4, (int32_t)word5, (int32_t)word6, (int32_t)word7, (int32_t)word8, (int32_t)word9, (int32_t)word10, (int32_t)word11,
            (int32_t)word12, (int32_t)word13, (int32_t)word14, (int32_t)word15);
        special |= k & _mm512_test_epi32_mask(words, _mm512_set1_epi32(BUSTER_TAPE_CENSUS_SPECIAL));
        // (The word is its two flags less the count's fours: taken from all the flags, the count's fours are left.)
        const __m512i count = _mm512_srli_epi32(_mm512_sub_epi32(_mm512_set1_epi32((int32_t)(BUSTER_TAPE_CENSUS_ONE - 1u)), words), BUSTER_TAPE_CENSUS_COUNT_SHIFT);
        // Filter candidates before gathering bindings: branch-free AVX-512 masked gather touches only eligible
        // lanes (skipping ~90% of gather lanes with zero data-dependent branches, #4594).
        const __mmask16 cand = k & _mm512_testn_epi32_mask(words, _mm512_set1_epi32(BUSTER_TAPE_CENSUS_MARK)) &
                               _mm512_cmpge_epu32_mask(count, _mm512_set1_epi32(BUSTER_TAPE_HOME_USES));
        const __m512i bound = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), cand, _mm512_slli_epi32(ids, 4), (const uint8_t*)bindings + offsetof(TapeValue, kind), 1);
        const __mmask16 eligible = cand & _mm512_testn_epi32_mask(bound, _mm512_set1_epi32(0xff));
        const __m512i rev_pos = _mm512_sub_epi32(key_mask, _mm512_add_epi32(_mm512_set1_epi32((int32_t)read), lane_step));
        const __m512i key = _mm512_maskz_compress_epi32(eligible, _mm512_or_si512(_mm512_slli_epi32(_mm512_min_epu32(count, _mm512_set1_epi32(BUSTER_TAPE_CENSUS_KEY_COUNT)), 21), rev_pos));
        _mm512_storeu_si512(key_list + keys, key);
        top = _mm512_mask_expand_epi32(top, (__mmask16)~BUSTER_TAPE_CENSUS_LANES(keys), key);
        keys += (uint32_t)__builtin_popcount(eligible);
    }
    // The marked names' words given back (those never counted: a label, a parameter the body doesn't name, the stop).
    for (uint32_t unmarking = 0; unmarking < marked; unmarking += 4u)
    {
        BUSTER_TAPE_CENSUS_MARKS4(census, mark_list, unmarking, marked, pad, &=, BUSTER_TAPE_CENSUS_SPECIAL);
    }
    for (uint32_t i = 0; i < param_marks; i += 1)
    {
        census[param_list[i]] &= BUSTER_TAPE_CENSUS_SPECIAL;
    }
    // No homes where the body calls setjmp's family or the census stopped.
    keys &= (uint32_t)((special | halt) != 0) - 1u;
    top = _mm512_maskz_mov_epi32(BUSTER_TAPE_CENSUS_LANES(keys), top);
    uint32_t chosen = keys;
    if (keys > BUSTER_TAPE_HOMES_MAX)
    {
        if (keys > 16u)
        {
            top = tape_cc_census_greatest(key_list, keys);
        }
        // The five greatest, one at a time (unrolled: the compile's count counts a loop's turns), stored at once (a
        // declaration loads them at once, BUSTER_TAPE_HOME_TAKE).
        BUSTER_TAPE_CENSUS_GREATEST(key0);
        BUSTER_TAPE_CENSUS_GREATEST(key1);
        BUSTER_TAPE_CENSUS_GREATEST(key2);
        BUSTER_TAPE_CENSUS_GREATEST(key3);
        BUSTER_TAPE_CENSUS_GREATEST(key4);
        top = _mm512_castsi256_si512(_mm256_setr_epi32((int32_t)key0, (int32_t)key1, (int32_t)key2, (int32_t)key3, (int32_t)key4, 0, 0, 0));
        chosen = BUSTER_TAPE_HOMES_MAX;
    }
    // Five candidates or fewer (82% of sqlite3.c's functions) are all chosen. A slot's order doesn't matter: a
    // declaration takes the next register whatever slot its name has (BUSTER_TAPE_HOME_TAKE).
    const __m256i chosen_idx = _mm256_sub_epi32(_mm256_set1_epi32(0x1fffff), _mm256_and_si256(_mm512_castsi512_si256(top), _mm256_set1_epi32(0x1fffff)));
    const __mmask8 chosen_mask = (__mmask8)((1u << chosen) - 1u);
    const __m256i chosen_ids = _mm256_mmask_i32gather_epi32(_mm256_setzero_si256(), chosen_mask, chosen_idx, first_list, 4);
    _mm256_storeu_si256((__m256i*)cc->home_ids, chosen_ids);
    cc->home_count = chosen;
}

// The prologue's saves of the homes' registers, a push each in tape_home_registers' order (rbx's at [rbp - 8]), and the
// returns' restores, each from its slot: a count of homes takes each string's start.
static const uint8_t tape_home_pushes[16] = { 0x53, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57 };
static const uint8_t tape_home_push_bytes[8] = { 0, 1, 3, 5, 7, 9, 9, 9 };
static const uint8_t tape_home_restores[24] = {
    0x48, 0x8b, 0x5d, 0xf8, 0x4c, 0x8b, 0x65, 0xf0, 0x4c, 0x8b, 0x6d, 0xe8, 0x4c, 0x8b, 0x75, 0xe0, 0x4c, 0x8b, 0x7d, 0xd8,
};
// The one-instruction nops of 1 to 9 bytes.
static const uint8_t tape_home_nops[10][9] = {
    { 0 },
    { 0x90 },
    { 0x66, 0x90 },
    { 0x0f, 0x1f, 0x00 },
    { 0x0f, 0x1f, 0x40, 0x00 },
    { 0x0f, 0x1f, 0x44, 0x00, 0x00 },
    { 0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00 },
    { 0x0f, 0x1f, 0x80, 0x00, 0x00, 0x00, 0x00 },
    { 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00 },
};

// The stack protector (#4251). With one asked for, a function keeps a slot for the canary below its homes' saves, its
// prologue the room for the canary's store and each return the room for its check (nops), which the function's end
// fills where the function asks for a protector (tape_cc_guard_finish): -fstack-protector-all's every function,
// -strong's one with a local array or record (a compound literal's too) or a local whose address is taken, and
// -fstack-protector's one with an array of bytes of 8 or more, or a record that holds one. (Clang's choice is narrower
// where a record's address isn't taken; a function the path guards and clang doesn't costs its checks alone.)
#define BUSTER_TAPE_GUARD_STORE_BYTES 13u
#define BUSTER_TAPE_GUARD_CHECK_BYTES 19u

// A return's room for its check.
static __attribute__((noinline, cold)) void tape_cc_guard_site(TapeCC* cc)
{
    uint8_t* const p = cc->cp;
    if (cc->dead == 0)
    {
        if (cc->guard_site_count < BUSTER_TAPE_GUARD_SITES)
        {
            cc->guard_sites[cc->guard_site_count] = (uint32_t)(p - cc->text);
            cc->guard_site_count += 1;
        }
        else
        {
            tape_cc_bail(cc, "more returns than the stack protector's checks the path keeps");
        }
    }
    memcpy(p, tape_home_nops[9], 9);
    memcpy(p + 9, tape_home_nops[9], 9);
    p[18] = 0x90;
    cc->cp = p + BUSTER_TAPE_GUARD_CHECK_BYTES;
}

// A protected function's start (#4251), after its prologue: the canary's slot below the homes' saves, and its store's
// room, nops until the function's end asks for it. Out of line, as the function's end is, so that a plain unit's
// functions test the option once at each.
static __attribute__((noinline, cold)) void tape_cc_guard_begin(TapeCC* cc)
{
    cc->locals += 8;
    cc->temps = cc->locals;
    cc->frame_max = cc->locals;
    cc->guard_slot = -cc->locals;
    cc->guard = cc->stack_protector == 3u;
    cc->guard_addressed = false;
    cc->guard_site_count = 0;
    cc->guard_store = (uint32_t)(cc->cp - cc->text);
    memcpy(cc->cp, tape_home_nops[9], 9);
    memcpy(cc->cp + 9, tape_home_nops[4], 4);
    cc->cp += BUSTER_TAPE_GUARD_STORE_BYTES;
}

// The function's end where it asks for a protector: the prologue's store of the canary (mov r11, fs:[0x28]; mov
// [rbp + slot], r11), a call of __stack_chk_fail after the last return, and each return's check (mov r11, [rbp + slot];
// xor r11, fs:[0x28]; jne to the call). r11 is no argument's and no result's.
static __attribute__((noinline, cold)) void tape_cc_guard_patch(TapeCC* cc)
{
    TapeCompiled* const compiled = cc->compiled;
    static const uint8_t load_canary[9] = { 0x64, 0x4c, 0x8b, 0x1c, 0x25, 0x28, 0, 0, 0 };
    static const uint8_t xor_canary[9] = { 0x64, 0x4c, 0x33, 0x1c, 0x25, 0x28, 0, 0, 0 };
    uint8_t* const store = cc->text + cc->guard_store;
    memcpy(store, load_canary, 9);
    store[9] = 0x4c;
    store[10] = 0x89;
    store[11] = 0x5d;
    store[12] = (uint8_t)(int8_t)cc->guard_slot;
    uint32_t sym = cc->guard_sym;
    if (sym == 0)
    {
        const uint32_t declared = cc->globals[cc->id_stack_chk_fail];
        sym = declared != 0 && (compiled->syms[declared].flags & BUSTER_TAPE_SYM_FUNCTION) != 0 ? declared : tape_object_symbol(compiled, cc->id_stack_chk_fail, 0, BUSTER_TAPE_SYM_FUNCTION);
        cc->guard_sym = sym;
    }
    uint8_t* const call = cc->cp;
    call[0] = 0xe8;
    memset(call + 1, 0, 4);
    cc->cp = call + 5;
    const uint32_t stub = (uint32_t)(call - cc->text);
    if (sym == 0)
    {
        tape_cc_bail(cc, "the symbol table is full");
    }
    else
    {
        tape_object_reloc(compiled, TAPE_SECTION_TEXT, stub + 1u, sym, -4, R_X86_64_PLT32);
    }
    for (uint32_t i = 0; i < cc->guard_site_count; i += 1)
    {
        uint8_t* const p = cc->text + cc->guard_sites[i];
        p[0] = 0x4c;
        p[1] = 0x8b;
        p[2] = 0x5d;
        p[3] = (uint8_t)(int8_t)cc->guard_slot;
        memcpy(p + 4, xor_canary, 9);
        p[13] = 0x0f;
        p[14] = 0x85;
        const int32_t rel = (int32_t)stub - (int32_t)(cc->guard_sites[i] + BUSTER_TAPE_GUARD_CHECK_BYTES);
        memcpy(p + 15, &rel, 4);
    }
}

// (Whether the function asks for the protector, read at its end: tape_cc_guard_patch's when it does.)
static __attribute__((noinline, cold)) void tape_cc_guard_finish(TapeCC* cc)
{
    if (cc->guard | (cc->guard_addressed & (cc->stack_protector >= 2u)))
    {
        tape_cc_guard_patch(cc);
    }
}

// An epilogue's place for .eh_frame (#4734): its restores at `at` in .text, and `span` bytes after its `leave` that run
// on the caller's frame. Code rewritten from an earlier place takes the places past it out first (the code is written in
// order), and code that isn't kept (cc->dead, elsewhere) has none.
static __attribute__((noinline, cold)) void tape_cc_return_site_rare(TapeCC* cc, uint32_t at, uint32_t span)
{
    TapeCompiled* const compiled = cc->compiled;
    if (cc->dead == 0)
    {
        uint32_t count = compiled->return_count;
        while (count > cc->function_returns && (uint32_t)compiled->returns[count - 1u] >= at)
        {
            count -= 1u;
        }
        if (count < compiled->return_capacity)
        {
            compiled->returns[count] = (uint64_t)at | ((uint64_t)span << 32);
            compiled->return_count = count + 1u;
        }
        else
        {
            tape_cc_bail(cc, "the table of returns is full");
        }
    }
}

static inline void tape_cc_return_site(TapeCC* cc, uint32_t at, uint32_t span)
{
    TapeCompiled* const compiled = cc->compiled;
    const uint32_t count = compiled->return_count;
    // (The usual one: kept code, room, and after the function's last epilogue, or its first. The table's memory is
    // the arena's, zero or an earlier unit's, wherever the read finds no entry of this function's.)
    const bool after = count == cc->function_returns || (uint32_t)compiled->returns[count - (uint32_t)(count != 0)] < at;
    if (__builtin_expect((uint32_t)(cc->dead == 0) & (uint32_t)(count < compiled->return_capacity) & (uint32_t)after, 1))
    {
        compiled->returns[count] = (uint64_t)at | ((uint64_t)span << 32);
        compiled->return_count = count + 1u;
    }
    else
    {
        tape_cc_return_site_rare(cc, at, span);
    }
}

// preserve_most (#4252): the registers its convention keeps past System V's callee-saved ones, every general register
// but r11 and the result's (rax where the function returns in it), in BUSTER_TAPE_PRESERVE_*'s order.
static const uint8_t tape_preserve_registers[8] = { TAPE_RAX, TAPE_RCX, TAPE_RDX, TAPE_RSI, TAPE_RDI, TAPE_R8, TAPE_R9, TAPE_R10 };

// A preserve_most function's start, after its prologue (tape_cc_frame_rare_begin): its slots below the homes' saves
// (and the canary's), and a store of each register to its own. The registers are its caller's still: the parameters
// are read after. A result the path doesn't return in rax or xmm0 alone (rdx's half of a record or a complex value,
// x87's, a 32- or 64-byte vector's) and a variadic function, whose registers' saves the path doesn't place around,
// leave, as clang's convention there isn't one this keeps.
static __attribute__((noinline, cold)) void tape_cc_preserve_begin(TapeCC* cc)
{
    const TapeType* const function = cc->types + (cc->function_type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t result = function->inner;
    const uint32_t cls = tape_cc_class(cc, result);
    const bool vector16 = tape_cc_is_vector(cc, result) && tape_cc_size(cc, result) == 16u;
    const bool in_rax = tape_class_in(cls, BUSTER_TAPE_CLASSES_GP);
    const bool in_xmm0 = cls == TAPE_CLASS_F32 || cls == TAPE_CLASS_F64 || vector16;
    if ((function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0 || !(cls == TAPE_CLASS_VOID || in_rax || in_xmm0))
    {
        tape_cc_bail(cc, "a preserve_most function whose result or variadic parameters the path doesn't keep the registers around");
    }
    const uint32_t mask = in_rax ? 0xfeu : 0xffu;
    const uint32_t count = (uint32_t)__builtin_popcount(mask);
    cc->locals += (int32_t)(8u * count);
    cc->temps = cc->locals;
    cc->frame_max = cc->locals;
    cc->preserve_slot = -cc->locals;
    cc->preserve_mask = (uint16_t)mask;
    int32_t slot = cc->preserve_slot;
    for (uint32_t i = 0; i < 8u; i += 1)
    {
        if (((mask >> i) & 1u) != 0)
        {
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_preserve_registers[i], TAPE_RBP, slot);
            slot += 8;
        }
    }
    cc->preserve_end = tape_cc_here(cc) - cc->function_start;
}

// A preserve_most function's return (tape_cc_frame_rare_exit): each register loaded from its slot, before the homes'.
static __attribute__((noinline, cold)) void tape_cc_preserve_exit(TapeCC* cc)
{
    int32_t slot = cc->preserve_slot;
    for (uint32_t i = 0; i < 8u; i += 1)
    {
        if (((cc->preserve_mask >> i) & 1u) != 0)
        {
            tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, tape_preserve_registers[i], TAPE_RBP, slot);
            slot += 8;
        }
    }
}

// A naked function's start (#4252), after its prologue (tape_cc_frame_rare_begin, the body's `{` the token): clang's
// naked attribute makes its code its body's assembly alone, with no prologue, epilogue, canary or store of a parameter
// (-fcf-protection's endbr64 and -fpatchable-function-entry's nops stay, before the prologue), and any other statement,
// or a parameter's use, its error. The body must be asm statements alone, which its tokens to its closing brace say
// (tape_cc_peek's, across the window's end), each operand an integer constant (tape_cc_asm: any other makes code or
// reads the frame). The function's first asm statement takes back the code before it (TapeCC.naked_rewind), the
// prologue, the protector's slot's nops and the parameters' stores, and refuses a parameter named anywhere in the body
// (`sizeof x` too: clang's error; so no naked function has a home, which only a parameter's use makes); the protector's
// bit is cleared, so its checks aren't made; at its end (tape_cc_naked_end) the code must be the templates' bytes alone
// (TapeCC.naked_bytes). Its end reached is no -Wreturn-type (that branch passes it). It leaves under -g (no frame to
// describe).
static __attribute__((noinline, cold)) void tape_cc_naked_begin(TapeCC* cc)
{
    bool ok = BUSTER_TAPE_DWARF == 0 && tape_cc_peek(cc, 0) == TAPE_LBRACE;
    // (Each token by tape_cc_peek, across the window's end: a body may be longer than the window's rest.)
    uint32_t ahead = 1u;
    while (ok && tape_cc_peek(cc, ahead) != TAPE_RBRACE)
    {
        ok = tape_cc_peek(cc, ahead) == TAPE_KW_ASM;
        ahead += 1u;
        while (ok && (tape_cc_peek(cc, ahead) == TAPE_KW_VOLATILE || tape_cc_peek(cc, ahead) == TAPE_KW_INLINE))
        {
            ahead += 1u;
        }
        ok = ok && tape_cc_peek(cc, ahead) == TAPE_LPAREN;
        // Its parentheses' tokens, to their match (a window's end or a brace stops it).
        uint32_t depth = 1u;
        ahead += 1u;
        while (ok && depth != 0u)
        {
            const uint32_t kind = tape_cc_peek(cc, ahead);
            ok = kind != TAPE_EOF && kind != TAPE_LBRACE && kind != TAPE_RBRACE && kind != TAPE_SEMI;
            depth += (uint32_t)(kind == TAPE_LPAREN) - (uint32_t)(kind == TAPE_RPAREN);
            ahead += 1u;
        }
        ok = ok && tape_cc_peek(cc, ahead) == TAPE_SEMI;
        ahead += 1u;
    }
    if (!ok)
    {
        tape_cc_bail(cc, "a naked function whose body isn't asm statements alone, or one under -g");
    }
    cc->frame_rare = 4u;
    cc->naked_start = cc->home_push_at - 4u;
    cc->naked_bytes = 0;
    cc->naked_rewind = 1;
}

// A naked function's end (#4252), at its epilogue's start (tape_cc_frame_rare_exit): its code its templates' bytes
// alone (a body with no asm statement keeps the prologue's, main's `xor` and a long double's fldz are the end's). The
// epilogue's `leave; ret` and the frame's size, whose patch is put there, fall past it, where tape_cc_frame_rare_end
// ends the function's code.
static __attribute__((noinline, cold)) void tape_cc_naked_end(TapeCC* cc)
{
    if ((uint32_t)(cc->cp - cc->text) - cc->naked_start != cc->naked_bytes)
    {
        tape_cc_bail(cc, "a naked function's code that isn't its templates' (an operand's load, main's or a long double's end), or one with no asm statement");
    }
    cc->frame_patch = (uint32_t)(cc->cp - cc->text);
}

// The function's frame's rarer parts (TapeCC.frame_rare), at its start: the stack protector's slot and room, then
// preserve_most's saves, and a naked function's checks.
static __attribute__((noinline, cold)) void tape_cc_frame_rare_begin(TapeCC* cc)
{
    if ((cc->frame_rare & 1u) != 0)
    {
        tape_cc_guard_begin(cc);
    }
    if ((cc->frame_rare & 2u) != 0)
    {
        tape_cc_preserve_begin(cc);
    }
    if ((cc->frame_rare & 4u) != 0)
    {
        tape_cc_naked_begin(cc);
    }
}

// And at a return: the canary's check, then preserve_most's loads.
static __attribute__((noinline, cold)) void tape_cc_frame_rare_exit(TapeCC* cc)
{
    if ((cc->frame_rare & 1u) != 0)
    {
        tape_cc_guard_site(cc);
    }
    if ((cc->frame_rare & 2u) != 0)
    {
        tape_cc_preserve_exit(cc);
    }
    if ((cc->frame_rare & 4u) != 0)
    {
        tape_cc_naked_end(cc);
    }
}

// And at the function's end: the protector's code where the function asks for it, and preserve_most's record for its
// FDE (TapeCompiled.preserved), `function` its index among the unit's functions.
static __attribute__((noinline, cold)) void tape_cc_frame_rare_end(TapeCC* cc, uint32_t function)
{
    if ((cc->frame_rare & 1u) != 0)
    {
        tape_cc_guard_finish(cc);
    }
    TapeCompiled* const compiled = cc->compiled;
    const bool recorded = (cc->frame_rare & 6u) != 0;
    if ((cc->frame_rare & 4u) != 0)
    {
        // (A naked function's code ends at its templates' bytes, before the epilogue's: tape_cc_naked_end.)
        cc->cp = cc->text + cc->naked_start + cc->naked_bytes;
    }
    if (recorded && compiled->preserved == NULL)
    {
        compiled->preserved = (TapePreserved*)tape_arena_bump(cc->arena, BUSTER_TAPE_PRESERVED_MAX * sizeof(TapePreserved), 64u);
    }
    if (!recorded)
    {
        // (Neither preserve_most's nor naked's.)
    }
    else if (compiled->preserved == NULL || compiled->preserved_count == BUSTER_TAPE_PRESERVED_MAX)
    {
        tape_cc_bail(cc, "more preserve_most or naked functions than the path's records keep");
    }
    else
    {
        // (A naked function's FDE has no rule: tape_elf_fde_rare.)
        compiled->preserved[compiled->preserved_count] = (TapePreserved){ .function = function, .mask = cc->preserve_mask, .slot = cc->preserve_slot, .end = cc->preserve_end,
                                                                          .naked = (uint8_t)((cc->frame_rare & 4u) != 0) };
        compiled->preserved_count += 1;
    }
}

// A return: the homes' registers restored, then `leave; ret`. Its place is kept for tape_cc_homes_trim (not code that
// isn't kept, which is elsewhere). With a stack protector (#4251) the canary's check goes before it, and a
// preserve_most function's loads (#4252).
static inline void tape_cc_epilogue(TapeCC* cc)
{
    if (__builtin_expect(cc->frame_rare != 0, 0))
    {
        tape_cc_frame_rare_exit(cc);
    }
    uint8_t* const p = cc->cp;
    const uint32_t restores = 4u * cc->home_count;
    cc->home_returns[cc->home_return_count % BUSTER_TAPE_HOME_RETURNS] = (uint32_t)(p - cc->text);
    cc->home_return_count += (uint32_t)(cc->dead == 0);
    tape_cc_return_site(cc, (uint32_t)(p - cc->text), 1u);
    memcpy(p, tape_home_restores, 24);
    p[restores] = 0xc9;
    p[restores + 1u] = 0xc3;
    cc->cp = p + restores + 2u;
}

// A musttail return's epilogue (#4245, tape_cc_tail_call): the homes' registers restored and `leave`, the jump after it
// the caller's. Its restores are every chosen home's, so the function's homes aren't trimmed (tape_cc_homes_trim keeps
// them all past BUSTER_TAPE_HOME_RETURNS returns). `jump` is the length of the jump that follows it.
static void tape_cc_tail_epilogue(TapeCC* cc, uint32_t jump)
{
    // (With a stack protector, #4251, the canary's check goes before it, as before a return: clang checks before a
    // musttail call too. r11 is no argument's. A preserve_most function's musttail call leaves, tape_cc_tail_call.)
    if (__builtin_expect(cc->frame_rare != 0, 0))
    {
        tape_cc_frame_rare_exit(cc);
    }
    uint8_t* const p = cc->cp;
    const uint32_t restores = 4u * cc->home_count;
    cc->home_return_count = BUSTER_TAPE_HOME_RETURNS + 1u;
    tape_cc_return_site(cc, (uint32_t)(p - cc->text), jump);
    memcpy(p, tape_home_restores, 24);
    p[restores] = 0xc9;
    cc->cp = p + restores + 1u;
}

// `count` bytes of nops, at most 9 an instruction (-fpatchable-function-entry's, #4251).
static __attribute__((noinline, cold)) void tape_cc_nops(TapeCC* cc, uint32_t count)
{
    uint32_t left = count;
    while (left != 0)
    {
        const uint32_t step = left < 9u ? left : 9u;
        memcpy(cc->cp, tape_home_nops[step], step);
        cc->cp += step;
        left -= step;
    }
}

// -fstack-clash-protection (#4251): a frame of `frame` bytes, a page or more, grown a page at a time with each page
// written before the next, as the full pipeline's probe does, where the prologue's `sub rsp, frame` was: that
// instruction becomes a jump to the probe, here after the function's last return, which jumps back past it. r11 is no
// argument's; the CFA is rbp's by then, so the probe needs no unwind rule of its own.
static __attribute__((noinline, cold)) void tape_cc_probe_frame(TapeCC* cc, uint32_t frame)
{
    uint8_t* const sub = cc->text + cc->frame_patch - 3u;
    const uint32_t back = cc->frame_patch + 4u;
    uint8_t* p = cc->cp;
    const uint32_t probe = (uint32_t)(p - cc->text);
    const uint32_t pages = frame & ~UINT32_C(4095);
    const uint32_t rest = frame & UINT32_C(4095);
    // mov r11, rsp; sub r11, pages
    p[0] = 0x49;
    p[1] = 0x89;
    p[2] = 0xe3;
    p[3] = 0x49;
    p[4] = 0x81;
    p[5] = 0xeb;
    memcpy(p + 6, &pages, 4);
    // loop: sub rsp, 4096; mov qword [rsp], 0; cmp rsp, r11; jne loop
    static const uint8_t page[19] = { 0x48, 0x81, 0xec, 0x00, 0x10, 0x00, 0x00, 0x48, 0xc7, 0x04, 0x24, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x39, 0xdc, 0x75 };
    memcpy(p + 10, page, sizeof(page));
    p[29] = (uint8_t)(int8_t)-(int8_t)(sizeof(page) + 1u);
    // sub rsp, rest; jmp back
    p[30] = 0x48;
    p[31] = 0x81;
    p[32] = 0xec;
    memcpy(p + 33, &rest, 4);
    p[37] = 0xe9;
    const int32_t home = (int32_t)back - (int32_t)(probe + 42u);
    memcpy(p + 38, &home, 4);
    cc->cp = p + 42;
    // The prologue's sub: jmp probe, and a two-byte nop.
    const int32_t there = (int32_t)probe - (int32_t)(cc->frame_patch - 3u + 5u);
    sub[0] = 0xe9;
    memcpy(sub + 1, &there, 4);
    sub[5] = 0x66;
    sub[6] = 0x90;
}

// The function's end where its declarations took fewer homes than the census chose: the prologue's saves and each
// return's restores cut to those taken (a nop after the saves, int3s after a return's `ret`). Past
// BUSTER_TAPE_HOME_RETURNS returns every one chosen stays saved. The homes saved.
static __attribute__((noinline, cold)) uint32_t tape_cc_homes_trim(TapeCC* cc)
{
    uint32_t homes = cc->home_count;
    if (cc->home_return_count <= BUSTER_TAPE_HOME_RETURNS)
    {
        homes = cc->home_used;
        uint8_t* const pushes = cc->text + cc->home_push_at;
        const uint32_t kept = tape_home_push_bytes[homes];
        const uint32_t gap = tape_home_push_bytes[cc->home_count] - kept;
        memcpy(pushes + kept, tape_home_nops[gap], gap);
        for (uint32_t i = 0; i < cc->home_return_count; i += 1)
        {
            uint8_t* const p = cc->text + cc->home_returns[i];
            p[4u * homes] = 0xc9;
            p[4u * homes + 1u] = 0xc3;
            memset(p + 4u * homes + 2u, 0xcc, 4u * (cc->home_count - homes));
        }
    }
    return homes;
}

// The number at `*at` in `text` (decimal, or hexadecimal after 0x), past it; UINT64_MAX where there is none.
// Assembly at file scope (#4252: main.c's, which starts the checker's code section on a page): `asm("...")` of string
// literals, whose directives the path places itself. It takes a code section's `.section NAME,"ax",@progbits`, `.text`,
// and in a named section `.p2align N[, FILL]`, `.balign N[, FILL]` and `.skip N[, FILL]` (`.zero N`, `.space N`): the
// section's bytes and alignment, before the code its functions put after (tape_cc_function_move; clang's module
// assembly comes before the functions too). A padding without its fill is nops (0x90), as an assembler's in code.
// Anything else (instructions, symbols, data directives, another section's kind, bytes in .text) leaves.
// A function whose section is named (#4252: its section attribute, or #pragma clang section's text at its definition),
// at its end: its code, made in .text, goes to the section's end (aligned as .text placed it, int3 between), and .text
// is cut back to the function's start. Its relocations, the last of .text's, go with it; its calls of the unit's static
// functions (fixups, which .text alone resolves) become relocations against their symbols, and calls of it from .text
// become ones at the unit's end (tape_object_finish). Its symbol is the section's, its FDE's start too
// (TapeCompiled.moved), and its range in .text is empty from where it was. The section is code's: SHF_ALLOC |
// SHF_EXECINSTR, which a section of objects of the same name can't be (clang's section type conflict). What the move
// doesn't carry leaves: a label's address (a relocation elsewhere at the function's place in .text), -g's lines and
// ranges, the typed stream's records, and -fpatchable-function-entry's table.
static __attribute__((noinline, cold)) void tape_cc_function_move(TapeCC* cc, uint32_t sym, uint32_t start, uint32_t end)
{
    TapeCompiled* const compiled = cc->compiled;
    const TapeString* const string = cc->tape->strings + (cc->function_section - 1u);
    const char* const name = (const char*)cc->tape->string_bytes + string->offset;
    // (The name's test first: in the -g and stream variants, which keep no moved function, the rest is constant.)
    const bool kept = string->length != 0 && memchr(name, 0, string->length) == NULL && !BUSTER_TAPE_DWARF && !BUSTER_TAPE_STREAM && !cc->label_addresses &&
                      compiled->patchable_count == 0 && compiled->function_count != 0;
    const uint32_t section = kept && cc->bail == NULL ? tape_object_extra_section(compiled, name, string->length, SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, BUSTER_TAPE_EXTRA_CODE) : 0u;
    if (!kept)
    {
        tape_cc_bail(cc, "a function in a section of its own with a label's address, -g, the typed stream or patchable entries");
    }
    if (compiled->moved == NULL && section != 0)
    {
        compiled->moved = (TapeMoved*)tape_arena_bump(cc->arena, BUSTER_TAPE_MOVED_MAX * sizeof(TapeMoved), 64u);
    }
    if (section == 0 || cc->bail != NULL || compiled->bail != NULL)
    {
        // (It left.)
    }
    else
    {
        TapeSectionBytes* const bytes = compiled->sections + section;
        // (Aligned as .text placed it: 16, or its aligned attribute's past that.)
        const TapePlaced* const placed = tape_cc_placed_of(cc, sym);
        const uint32_t align = placed != NULL && placed->align > 16u ? placed->align : 16u;
        const uint64_t at = (bytes->used + (align - 1u)) & ~(uint64_t)(align - 1u);
        if (compiled->moved == NULL || compiled->moved_count == BUSTER_TAPE_MOVED_MAX || at + (end - start) > bytes->capacity)
        {
            tape_cc_bail(cc, "more functions in sections of their own than the path keeps");
        }
        else
        {
            memset(bytes->bytes + bytes->used, 0xcc, (size_t)(at - bytes->used));
            memcpy(bytes->bytes + at, cc->text + start, end - start);
            bytes->used = at + (end - start);
            compiled->section_align[section] = align > compiled->section_align[section] ? align : compiled->section_align[section];
            uint32_t first = compiled->reloc_counts[TAPE_SECTION_TEXT];
            while (first != 0 && compiled->relocs[TAPE_SECTION_TEXT][first - 1u].offset >= start)
            {
                first -= 1u;
            }
            for (uint32_t i = first; i < compiled->reloc_counts[TAPE_SECTION_TEXT]; i += 1)
            {
                const TapeReloc reloc = compiled->relocs[TAPE_SECTION_TEXT][i];
                tape_object_reloc(compiled, section, reloc.offset - start + at, reloc.sym, reloc.addend, reloc.type);
            }
            compiled->reloc_counts[TAPE_SECTION_TEXT] = first;
            uint32_t calls = compiled->fixup_count;
            while (calls != 0 && compiled->fixups[calls - 1u].offset >= start)
            {
                calls -= 1u;
            }
            for (uint32_t i = calls; i < compiled->fixup_count; i += 1)
            {
                // (A dropped call, type 1, is code clang doesn't emit, #4590: never reached, it keeps its 0.)
                const TapeReloc call = compiled->fixups[i];
                if (call.type == 0)
                {
                    tape_object_reloc(compiled, section, call.offset - start + at, call.sym, -4, R_X86_64_PLT32);
                }
            }
            compiled->fixup_count = calls;
            compiled->syms[sym].section = (uint8_t)section;
            compiled->syms[sym].value = at;
            const uint32_t function = compiled->function_count - 1u;
            compiled->moved[compiled->moved_count] = (TapeMoved){ .function = function, .section = section, .at = (uint32_t)at };
            compiled->moved_count += 1;
            compiled->functions[function].length = 0;
            cc->cp = cc->text + start;
        }
    }
}

// A function's definition, from its body's `{` to its `}`.
// The kinds of `( ( void ) ( N ) )` as the eight bytes a load of them gives.
#define BUSTER_TAPE_SHAPE_VOID_CONSTANT ((uint64_t)TAPE_LPAREN | ((uint64_t)TAPE_LPAREN << 8) | ((uint64_t)TAPE_KW_VOID << 16) | ((uint64_t)TAPE_RPAREN << 24) | \
                                         ((uint64_t)TAPE_LPAREN << 32) | ((uint64_t)TAPE_INT << 40) | ((uint64_t)TAPE_RPAREN << 48) | ((uint64_t)TAPE_RPAREN << 56))
_Static_assert(BUSTER_TAPE_WINDOW_PAD >= 9u, "a statement's first nine kinds are read past the window's end");

// The end of a function, in a unit with placed symbols: one with clang's no_builtin attribute (#4252). The path has
// a library function's call for a builtin's wherever the unit's builtins have its name (tape_cc_call_ask: that it
// doesn't return, its format, its warnings), and this function's calls of the names its attribute gives aren't. So a
// reference in its code to an undefined function with external linkage that the driver has for a library builtin
// leaves, whichever name the attribute gave; a function without one is compiled as any (the path makes no call of a
// library function that the source doesn't write).
static __attribute__((noinline, cold)) void tape_cc_no_builtin_end(TapeCC* cc, uint32_t sym, uint32_t start, uint32_t end)
{
    const TapePlaced* const placed = tape_cc_placed_of(cc, sym);
    if (placed != NULL && placed->no_builtin != 0)
    {
        const TapeCompiled* const compiled = cc->compiled;
        const CTapeRequest* const request = cc->request;
        const TapeReloc* const relocs = compiled->relocs[TAPE_SECTION_TEXT];
        for (uint32_t i = 0; i < compiled->reloc_counts[TAPE_SECTION_TEXT] && cc->bail == NULL; i += 1)
        {
            const TapeObjSym* const symbol = compiled->syms + relocs[i].sym;
            if (relocs[i].offset >= start && relocs[i].offset < end && (symbol->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_DEFINED)) == 0 && symbol->ident != 0 &&
                symbol->name == 0)
            {
                const uint32_t marks = request == NULL || request->feature_query == NULL ? BUSTER_C_TAPE_LIBRARY_BUILTIN :
                                       request->feature_query(request->feature_context, C_TAPE_QUERY_LIBRARY_FUNCTION_MARKS,
                                                              (const uint8_t*)tape_ident_text(cc->tape->names, symbol->ident), tape_ident_length(cc->tape->names, symbol->ident));
                if ((marks & BUSTER_C_TAPE_LIBRARY_BUILTIN) != 0)
                {
                    tape_cc_bail(cc, "a library function's use in a function with a no_builtin attribute");
                }
            }
        }
    }
}

// Under -fcf-protection=branch (#4251), whether the body at the current token (its `{`, after its census) names
// setjmp's family, which the census's words keep marked, or is one the census couldn't read (the window's end, or
// BUSTER_TAPE_CENSUS_TOKENS tokens or more). Its own pass over the body, so that a plain unit's census keeps nothing.
static __attribute__((noinline, cold)) bool tape_cc_cf_returns_twice(const TapeCC* cc)
{
    const TapeScan* const scan = cc->scan;
    const uint32_t pos = cc->pos;
    const uint32_t closer = BUSTER_TAPE_CENSUS_CLOSERS(scan, pos);
    bool twice = closer >= scan->closer_count || scan->closers[closer] - pos >= BUSTER_TAPE_CENSUS_TOKENS;
    const uint32_t end = twice ? pos : scan->closers[closer];
    for (uint32_t at = pos; at < end && !twice; at += 1)
    {
        twice = cc->kinds[at] == TAPE_IDENT && (cc->census[cc->data[at]] & BUSTER_TAPE_CENSUS_SPECIAL) != 0;
    }
    return twice;
}

// A declaration or a compound's end right after a label (#4744), just past its colon: clang's -Wc23-extensions
// before C23 ("label followed by a declaration", "label at end of compound statement"), which the full pipeline
// says. An attribute list or __extension__ there is taken as a declaration's start (wider: a fallthrough attribute
// statement leaves too, and the full pipeline reads it). __asm__ there is a statement (#4252: the compiler's own
// `case 3: __asm__ volatile(...)` barriers), whose keyword sits in the declarations' range.
static __attribute__((noinline, cold)) void tape_cc_label_followed(TapeCC* cc)
{
    if (!cc->request->c23)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_RBRACE)
        {
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_C23_EXTENSIONS, "a label at the end of a compound statement (-Wc23-extensions)");
        }
        else if (kind == TAPE_KW_ATTRIBUTE || kind == TAPE_KW_EXTENSION || tape_cc_starts_type_at(cc, 0) ||
                 (kind >= TAPE_KW_TYPEDEF && kind <= TAPE_KW_STATIC_ASSERT && kind != TAPE_KW_ASM) ||
                 (kind == TAPE_IDENT && tape_cc_peek(cc, 1) != TAPE_COLON && cc->bindings[cc->data[cc->pos]].kind == TAPE_VALUE_TYPEDEF))
        {
            tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_C23_EXTENSIONS, "a declaration after a label (-Wc23-extensions)");
        }
    }
}

static void tape_cc_function(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name)
{
    TapeCompiled* const compiled = cc->compiled;
    const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t result_type = function->inner;
    const uint32_t result_class = tape_cc_class(cc, result_type);
    if ((compiled->syms[sym].flags & BUSTER_TAPE_SYM_DEFINED) != 0)
    {
        tape_cc_bail(cc, "a function defined twice");
        return;
    }
    // The target's refusals (#4744): a direct long double result or parameter without the 80387, and a double
    // result without SSE2, are the full pipeline's errors, so the unit leaves here.
    if (cc->request->no_x87 && result_class == TAPE_CLASS_F80)
    {
        tape_cc_bail(cc, "a function definition with a long double result where the target has no 80387");
        return;
    }
    if (cc->request->no_sse2 && result_class == TAPE_CLASS_F64)
    {
        tape_cc_bail(cc, "a function definition returning double where the target has no SSE2");
        return;
    }
    if (cc->request->no_x87)
    {
        for (uint32_t p = 0; p < function->count; p += 1)
        {
            if (tape_cc_class(cc, cc->params[function->first + p]) == TAPE_CLASS_F80)
            {
                tape_cc_bail(cc, "a function definition with a long double parameter where the target has no 80387");
                return;
            }
        }
    }
    if (result_class == TAPE_CLASS_UNSUPPORTED || (result_class == TAPE_CLASS_RECORD && !tape_cc_type_complete(cc, function->inner)) || tape_cc_result_refused(cc, function->inner, result_class))
    {
        tape_cc_bail(cc, "a function whose result's type the path doesn't return");
        return;
    }
    // #4744's: a function whose signature the full pipeline refuses where the unit's features lack x87 (a long
    // double) or lack SSE2 with x87 kept (a double in a register): the path leaves it, and the pipeline errors.
    {
        const uint32_t unit_features = tape_cc_target_unit(cc);
        if ((unit_features & BUSTER_C_TAPE_FEATURE_X87) == 0 && tape_cc_signature_fp_register(cc, function, true))
        {
            tape_cc_bail(cc, "a function whose signature uses long double where x87 is disabled (-mno-80387)");
            return;
        }
        if ((unit_features & BUSTER_C_TAPE_FEATURE_X87) != 0 && (unit_features & BUSTER_C_TAPE_FEATURE_SSE2) == 0 &&
            tape_cc_signature_fp_register(cc, function, false))
        {
            tape_cc_bail(cc, "a function registering a double result or parameter where SSE2 is disabled (-mno-sse2)");
            return;
        }
    }
    // Its place: aligned to 16, the gap filled with int3: one store of 16 bytes and a step over the gap, not a store and a
    // test of cc->cp a byte (the prologue's own writes already reach past cp + 16); -fpatchable-function-entry's nops
    // before its symbol after them (#4251). One aligned past 16 (#4252) fills its larger gap first.
    if (__builtin_expect(cc->placed_count != 0, 0))
    {
        tape_cc_function_place(cc, sym);
    }
    {
        uint8_t* const at = cc->cp;
        memset(at, 0xcc, 16);
        cc->cp = at + ((0u - (uint32_t)(at - cc->text)) & 15u);
    }
    if (__builtin_expect(compiled->patchable_offset != 0, 0))
    {
        tape_cc_nops(cc, compiled->patchable_offset);
    }
    const uint32_t start = tape_cc_here(cc);
    if (__builtin_expect(!cc->arena->huge && start >= (UINT32_C(3) << 19) && (cc->sec_huge_mask & (1u << TAPE_SECTION_TEXT)) == 0, 0))
    {
        cc->sec_huge_mask |= (uint16_t)(1u << TAPE_SECTION_TEXT);
        tape_arena_promote_huge_tail(cc->arena, cc->text, compiled->sections[TAPE_SECTION_TEXT].capacity, start);
    }
    compiled->syms[sym].section = TAPE_SECTION_TEXT;
    compiled->syms[sym].value = start;
    compiled->syms[sym].flags |= BUSTER_TAPE_SYM_DEFINED;
    cc->function_sym = sym;
#if BUSTER_TAPE_DWARF
    // An inline definition's body has no symbol (#4850), so no DIEs either, as clang writes none for it: silent
    // for its compile, as a deferred nodebug body's is (tape_cc_deferred_body).
    if (cc->dwarf != NULL && (compiled->syms[sym].extra_flags & BUSTER_TAPE_SYM_INLINE_BODY) != 0)
    {
        cc->dwarf->silent = true;
    }
#endif
    compiled->syms[sym].type = type;
    cc->function_noreturn = (compiled->sym_calls[sym] & BUSTER_TAPE_CALL_NORETURN) != 0;
    cc->function_popcnt = cc->request->popcnt && (compiled->syms[sym].extra_flags & BUSTER_TAPE_SYM_TARGET) == 0;
    // Its features (#3820): its target attribute's, or the unit's once asked (READ's bit clear until then).
    cc->function_target = cc->target_calls ? cc->sym_targets[sym] : 0u;
    cc->function_features = (cc->function_target & BUSTER_TAPE_TARGET_ATTRIBUTE) != 0 ? (uint32_t)(cc->function_target & BUSTER_TAPE_TARGET_FEATURES) : cc->target_unit;
    cc->function_type = type;
    cc->function_start = start;
    cc->function_returns = compiled->return_count;
    cc->locals = 0;
    // (Whether a local's address was taken: the function's own, which the protector and __builtin_dump_struct's
    // arguments read, c_tape_dump.c.)
    cc->guard_addressed = false;
    // (The values folded at the value stack's places are the function's own, #4252: tape_cc_fold_note.)
    cc->fold_marks = 0;
    cc->const_local_count = 0;
    cc->frame_count = 0;
    cc->frame_overflow = false;
    cc->step_valid = false;
    cc->decayed_sym = 0;
    cc->temps = 0;
    cc->frame_max = 0;
    cc->out_args_max = 0;
    cc->aligned_init_undo = 0;
    cc->aligned_local_count = 0;
    cc->return_slot = 0;
    cc->va_save = 0;
    cc->label_count = 0;
    cc->label_ref_count = 0;
    cc->computed_gotos = false;
    cc->label_addresses = false;
    cc->asm_local_count = 0;
    cc->case_count = 0;
    cc->replay_used = 0;
    cc->gp_free = BUSTER_TAPE_GP_TEMPS;
    cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
    BUSTER_TAPE_STREAM_FUNCTION_BEGIN(cc, sym, type, name);
    BUSTER_TAPE_WALL_FUNCTION_BEGIN(cc, name);
#if BUSTER_TAPE_DWARF
    tape_dwarf_function_begin(cc, sym, type, name);
#endif
    // Its homes (#3820), chosen before its code. push rbp; mov rbp, rsp; a push of each home's register; sub rsp, the
    // frame's rest (patched at the end, as the saves and the returns' restores where fewer homes were taken). The locals
    // start below the saves.
    tape_cc_census(cc, function);
#ifdef BUSTER_TAPE_HOME_CHECK
    cc->home_misuse = 0;
#endif
    cc->home_used = 0;
    cc->home_held = 0;
    memset(cc->home_regs, 0, sizeof(cc->home_regs));
    cc->home_return_count = 0;
    cc->locals = (int32_t)(8u * cc->home_count);
    cc->temps = cc->locals;
    cc->frame_max = cc->locals;
    const uint32_t saves = tape_home_push_bytes[cc->home_count];
    // With -fcf-protection=branch (#4251) every function begins with endbr64, as an indirect call may reach any (clang
    // leaves it out of a static function whose address isn't taken, which the path doesn't know before the unit's end).
    // A call of setjmp's family returns to a place an indirect branch reaches, where clang puts another: such a body
    // leaves, as one the census couldn't read does.
    // (Then -fpatchable-function-entry's nops after the symbol, #4251.)
    if (__builtin_expect(compiled->entry_bytes != 0, 0))
    {
        if (cc->cf_branch)
        {
            static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
            memcpy(cc->cp, endbr64, 4);
            cc->cp += 4;
            if (tape_cc_cf_returns_twice(cc))
            {
                tape_cc_bail(cc, "a call of setjmp's family (or a body the census can't read) under -fcf-protection=branch");
            }
        }
        tape_cc_nops(cc, compiled->patchable_count - compiled->patchable_offset);
    }
    uint8_t* const p = cc->cp;
    p[0] = 0x55;
    p[1] = 0x48;
    p[2] = 0x89;
    p[3] = 0xe5;
    memcpy(p + 4, tape_home_pushes, 16);
    uint8_t* const q = p + 4 + saves;
    q[0] = 0x48;
    q[1] = 0x81;
    q[2] = 0xec;
    memset(q + 3, 0, 4);
    cc->cp = q + 7;
    cc->home_push_at = (uint32_t)(p - cc->text) + 4u;
    cc->frame_patch = (uint32_t)(p - cc->text) + 7u + saves;
    if (__builtin_expect(cc->frame_rare != 0, 0))
    {
        tape_cc_frame_rare_begin(cc);
    }

    cc->pos += 1;
    cc->scope_depth = 1;
    TapeControl* const body = tape_cc_control_push(cc, TAPE_CONTROL_FUNCTION);
    (void)body;
    tape_cc_parameters(cc, function);
    cc->unreachable = 0;
    cc->unreached_kept = 0;

    bool final_return = false;
    bool running = true;
    while (running && cc->bail == NULL)
    {
        cc->temps = cc->locals;
        // .text's room, and a statement while a cleanup is in scope (c_tape_cleanup.c); a statement no path reaches,
        // which opens a span of code clang doesn't emit, or one reached that closes it (#4590); a product's marks, which
        // last a statement (#4451): one test.
        // (A closing brace opens none: the most it makes is a cleanup's call, which is kept. So `return x; }`, the
        // most common, toggles nothing.)
        const uint32_t unreached = (uint32_t)(cc->unreachable != 0) & (uint32_t)(cc->unreached_kept == 0) & (uint32_t)(cc->kinds[cc->pos] != TAPE_RBRACE);
        const uint32_t room = (uint32_t)((uintptr_t)cc->cp > cc->statement_limit);
        if (__builtin_expect((room | cc->fma_marked | (unreached ^ (uint32_t)(cc->unreached_relocs != 0))) != 0, 0))
        {
            if (room != 0)
            {
                tape_cc_statement_rare(cc);
            }
            tape_cc_statement_marks(cc, unreached);
        }
        const uint32_t kind = tape_cc_peek(cc, 0);
        bool ended = false;
        BUSTER_TAPE_STREAM_STATEMENT(cc, kind);
#if BUSTER_TAPE_DWARF
        // A statement's row: its first token's line, from the code made so far. A block's closing brace has none (the
        // jump a loop's end makes there stays the row of the statement before it); the function's own has, below.
        if (kind != TAPE_RBRACE)
        {
            tape_dwarf_row_here(cc);
        }
#endif
        switch (kind)
        {
            case TAPE_LPAREN:
            {
                // `( ( void ) ( N ) ) ;`, what assert expands to under NDEBUG (5,422 statements of sqlite3.c, 6.8% of
                // its tokens): the expression compiler would emit nothing for it. Its first eight kinds are one
                // 64-bit compare; past the window's end they are the padding's and the general way reads on.
                uint64_t shape;
                memcpy(&shape, cc->kinds + cc->pos, 8);
                if (shape == BUSTER_TAPE_SHAPE_VOID_CONSTANT && cc->kinds[cc->pos + 8u] == TAPE_SEMI && !BUSTER_TAPE_STREAM)
                {
                    cc->pos += 9;
                }
                else
                {
                    tape_cc_expression_statement_slow(cc);
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after an expression");
                }
                ended = true;
                break;
            }
            case TAPE_LBRACE:
                (void)tape_cc_control_push(cc, TAPE_CONTROL_BLOCK);
                cc->scope_depth += 1;
                cc->pos += 1;
                break;
            case TAPE_RBRACE:
            {
                TapeControl* const control = cc->controls + cc->control_count - 1u;
                if (control->kind != TAPE_CONTROL_BLOCK && control->kind != TAPE_CONTROL_FUNCTION)
                {
                    tape_cc_bail(cc, "a } where a statement is expected");
                }
                else
                {
#if BUSTER_TAPE_DWARF
                    if (control->kind == TAPE_CONTROL_FUNCTION)
                    {
                        // The function's end is its closing brace's row.
                        tape_dwarf_row_here(cc);
                    }
                    tape_dwarf_scope_end(cc);
#endif
                    tape_cc_scope_close(cc, control->undo_mark);
                    cc->locals = (int32_t)control->locals_mark;
                    cc->scope_depth -= 1;
                    cc->control_count -= 1;
                    cc->pos += 1;
                    running = control->kind != TAPE_CONTROL_FUNCTION;
                    ended = running;
                }
                break;
            }
            case TAPE_KW_IF:
            {
                cc->pos += 1;
                cc->condition = BUSTER_TAPE_CONDITION_NONE;
                const uint32_t chain = tape_cc_condition(cc);
                TapeControl* const control = tape_cc_control_push(cc, TAPE_CONTROL_IF);
                control->a = chain;
                // A branch a constant condition never takes is reached by no path (#3820).
                control->flags = (uint8_t)(cc->unreachable | (cc->condition << BUSTER_TAPE_REACH_CONDITION_SHIFT));
                tape_cc_unreached_if(cc, control);
                cc->unreachable |= (uint32_t)(cc->condition == BUSTER_TAPE_CONDITION_FALSE);
                tape_cc_substatement(cc);
                break;
            }
            case TAPE_KW_WHILE:
            {
                cc->pos += 1;
                const uint32_t top = tape_cc_here(cc);
                cc->condition = BUSTER_TAPE_CONDITION_NONE;
                const uint32_t chain = tape_cc_condition(cc);
                TapeControl* const control = tape_cc_control_push(cc, TAPE_CONTROL_WHILE);
                control->top = top;
                control->break_list = chain;
                control->flags = (uint8_t)(cc->unreachable | (cc->condition << BUSTER_TAPE_REACH_CONDITION_SHIFT));
                tape_cc_unreached_loop(cc, control);
                cc->unreachable |= (uint32_t)(cc->condition == BUSTER_TAPE_CONDITION_FALSE);
                tape_cc_substatement(cc);
                break;
            }
            case TAPE_KW_DO:
            {
                cc->pos += 1;
                TapeControl* const control = tape_cc_control_push(cc, TAPE_CONTROL_DO);
                control->top = tape_cc_here(cc);
                control->flags = (uint8_t)cc->unreachable;
                tape_cc_substatement(cc);
                break;
            }
            case TAPE_KW_FOR:
                tape_cc_for_head(cc);
                tape_cc_substatement(cc);
                break;
            case TAPE_KW_SWITCH:
            {
#if BUSTER_TAPE_DWARF
                const uint64_t place = tape_dwarf_place(cc, cc->pos);
#endif
                cc->pos += 1;
                tape_cc_expect(cc, TAPE_LPAREN, "expected ( after switch");
                const uint32_t cond_start = cc->pos;
                TapeSeq seq;
                BUSTER_TAPE_SEQ_BEGIN(cc, seq);
                tape_cc_expr(cc, 0);
                BUSTER_TAPE_SEQ_END(cc, seq, BUSTER_TAPE_SEQ_SOLE(cc));
                // A const object's read in the condition (#4744): clang folds its initializer's value where
                // the path keeps none (a local's) or reads a symbol's only as the whole value, so the unit
                // leaves for clang's no-case check wherever the command prints it. An enumerator's binding
                // is an immediate, which the end check below reads exactly.
                for (uint32_t at = cond_start; at < cc->pos; at += 1)
                {
                    if (cc->kinds[at] != TAPE_IDENT)
                    {
                        continue;
                    }
                    const TapeValue binding = cc->bindings[cc->data[at]];
                    if ((binding.kind == TAPE_VALUE_LOCAL && (binding.sym & BUSTER_TAPE_LOCAL_CONST_FOLDED) != 0) ||
                        (binding.kind == TAPE_VALUE_GLOBAL && (binding.type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) == BUSTER_TAPE_TYPE_CONST) ||
                        binding.kind == TAPE_VALUE_BUILTIN)
                    {
                        tape_cc_bail_quiet(cc, BUSTER_C_TAPE_QUIET_NO_CASE_MATCHING_SWITCH,
                                           "a switch on a const object clang folds (or a builtin it folds), whose value the path doesn't keep (no case matching constant switch condition)");
                        break;
                    }
                }
                TapeValue* const v = cc->vtop;
                const uint32_t cls = tape_cc_decay(cc, v);
                bool sw_constant = false;
                int64_t sw_value = 0;
                // A value known to be 0 or 1 (a _Bool, a comparison's, a logical operator's): clang's
                // -Wswitch-bool (#3820).
                if (__builtin_expect((cc->last & BUSTER_TAPE_LAST_TRUTH) != 0 || cls == TAPE_CLASS_BOOL, 0))
                {
                    tape_cc_bail(cc, "a switch on a truth (-Wswitch-bool)");
                }
                TapeControl* const control = tape_cc_control_push(cc, TAPE_CONTROL_SWITCH);
                control->switch_class = (uint8_t)cls;
#if BUSTER_TAPE_DWARF
                control->place = place;
#endif
                // A value of an enum's type: its cases are checked against its enumerators at the end (#3820).
                if (__builtin_expect(v->type >= BUSTER_TAPE_ENUM_HANDLE, 0))
                {
                    control->enumerated = tape_cc_enum_object(cc, v->type) ? tape_cc_unqualified(v->type) : 0u;
                }
                if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_WIDE128))
                {
                    tape_cc_bail(cc, "a switch on a value that isn't an integer");
                }
                else
                {
                    // The value waits in a slot of the frame for the dispatch after the body (16 bytes, aligned
                    // to 16, for a 128-bit one's).
                    const uint32_t promoted = tape_class_promote(cls);
                    if (v->kind == TAPE_VALUE_IMM)
                    {
                        // Its value, promoted as the case labels are (#4744): the end check reads it.
                        sw_constant = true;
                        sw_value = tape_imm_normalize(promoted, v->imm);
                        sw_value = tape_class_in(promoted, BUSTER_TAPE_CLASSES_WIDE) ? sw_value : (int64_t)(int32_t)sw_value;
                    }
                    if (v->kind == TAPE_VALUE_FLAGS)
                    {
                        tape_cc_flags_to_reg(cc, v);
                    }
                    const uint32_t slot_size = tape_class_sizes[promoted];
                    const uint32_t slot_align = slot_size > 8u ? 16u : 8u;
                    cc->locals = (int32_t)(((uint32_t)cc->locals + slot_size + slot_align - 1u) & ~(slot_align - 1u));
                    if ((uint32_t)cc->locals > (uint32_t)cc->frame_max)
                    {
                        cc->frame_max = cc->locals;
                    }
                    const uint32_t slot_type = promoted == TAPE_CLASS_I128 ? BUSTER_TAPE_T_INT128 : promoted == TAPE_CLASS_U128 ? BUSTER_TAPE_T_UINT128 : tape_class_types[promoted];
                    TapeValue slot = { .type = slot_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = -cc->locals };
                    tape_cc_store(cc, &slot, v);
                    control->c = (uint32_t)cc->locals | ((uint32_t)tape_class_in(promoted, BUSTER_TAPE_CLASSES_WIDE) << 24) |
                                 ((uint32_t)tape_class_in(promoted, BUSTER_TAPE_CLASSES_WIDE128) << 25);
                    if (cc->locals > 0xffffff)
                    {
                        tape_cc_bail(cc, "a frame too large for a switch");
                    }
                }
                cc->vtop -= 1;
                tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a switch's value");
                control->a = tape_cc_jump(cc, 0);
                control->b = cc->case_count;
                // The body is reached at its cases alone (#3820).
                control->flags = (uint8_t)cc->unreachable;
                if (sw_constant)
                {
                    control->constant = sw_value;
                    control->flags |= BUSTER_TAPE_CONTROL_SWITCH_CONSTANT;
                }
                cc->unreachable = 1;
                tape_cc_substatement(cc);
                break;
            }
            case TAPE_KW_CASE:
            case TAPE_KW_DEFAULT:
            {
                cc->pos += 1;
                TapeControl* control = NULL;
                for (uint32_t i = cc->control_count; i != 0 && control == NULL; i -= 1)
                {
                    if (cc->controls[i - 1u].kind == TAPE_CONTROL_SWITCH)
                    {
                        control = cc->controls + i - 1u;
                    }
                    else if (cc->controls[i - 1u].kind == TAPE_CONTROL_FUNCTION)
                    {
                        i = 1;
                    }
                }
                if (control == NULL)
                {
                    tape_cc_bail(cc, "a case outside a switch");
                }
                else if (kind == TAPE_KW_DEFAULT)
                {
                    // A case is reached where its switch is (#3820).
                    cc->unreachable = control->flags & BUSTER_TAPE_REACH_ENTRY;
                    if (__builtin_expect(control->top != 0, 0))
                    {
                        tape_cc_bail(cc, "multiple default labels in one switch");
                    }
                    else
                    {
                        control->top = tape_cc_here(cc) + 1u;
                    }
                }
                else
                {
                    cc->unreachable = control->flags & BUSTER_TAPE_REACH_ENTRY;
                    int64_t value = 0;
                    uint64_t high_value = 0;
                    const bool wide128 = ((control->c >> 25) & 1u) != 0;
                    const uint32_t to = control->switch_class;
                    const uint32_t ck0 = tape_cc_peek(cc, 0);
                    const uint32_t ck1 = tape_cc_peek(cc, 1);
                    if (__builtin_expect(BUSTER_TAPE_KIND_INT(ck0) && ck1 == TAPE_COLON, 1))
                    {
                        value = (int64_t)cc->data[cc->pos];
                        if (tape_class_sizes[TAPE_CLASS_I32] > tape_class_sizes[to] && tape_imm_normalize(to, value) != value)
                        {
                            tape_cc_bail_warning(cc, "case value conversion at a switch");
                        }
                        cc->pos += 2;
                    }
                    else if (ck0 == TAPE_IDENT && ck1 == TAPE_COLON && cc->bindings[cc->data[cc->pos]].kind == TAPE_VALUE_IMM)
                    {
                        const TapeValue b = cc->bindings[cc->data[cc->pos]];
                        const uint32_t from = tape_cc_class(cc, b.type);
                        if (!tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) && !(wide128 && tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128)))
                        {
                            tape_cc_bail(cc, "an expression that isn't an integer constant where one is needed");
                        }
                        else
                        {
                            tape_cc_case_value(cc, &b, from, wide128, &value, &high_value);
                            if (tape_class_sizes[from] > tape_class_sizes[to] && tape_imm_normalize(to, value) != value)
                            {
                                tape_cc_bail_warning(cc, "case value conversion at a switch");
                            }
                        }
                        cc->pos += 2;
                    }
                    else
                    {
                        TapeValue constant = { 0 };
                        if (tape_cc_constant(cc, &constant))
                        {
                            const uint32_t from = tape_cc_class(cc, constant.type);
                            if (constant.kind != TAPE_VALUE_IMM || (!tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) && !(wide128 && tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128))))
                            {
                                tape_cc_bail(cc, "an expression that isn't an integer constant where one is needed");
                            }
                            else
                            {
                                tape_cc_case_value(cc, &constant, from, wide128, &value, &high_value);
                                if (tape_class_sizes[from] > tape_class_sizes[to] && tape_imm_normalize(to, value) != value)
                                {
                                    tape_cc_bail_warning(cc, "case value conversion at a switch");
                                }
                            }
                        }
                        if (tape_cc_peek(cc, 0) == TAPE_ELLIPSIS)
                        {
                            tape_cc_case_range(cc, control, value);
                        }
                        tape_cc_expect(cc, TAPE_COLON, "expected : after a case");
                    }
                    if ((control->c >> 24) == 0)
                    {
                        value = (int32_t)value;
                    }
                    if (cc->case_count >= cc->case_capacity)
                    {
                        tape_cc_bail(cc, "a function with too many cases for the path");
                    }
                    else
                    {
                        cc->cases[cc->case_count] = (TapeCase){ .value = value, .value_high = (int64_t)high_value, .offset = tape_cc_here(cc) };
                        cc->case_count += 1;
                    }
                    if (__builtin_expect(cc->aligned_init_undo != 0, 0))
                    {
                        tape_cc_aligned_labels(cc);
                    }
                    tape_cc_label_followed(cc);
                    break;
                }
                tape_cc_expect(cc, TAPE_COLON, "expected : after a case");
                tape_cc_label_followed(cc);
                if (__builtin_expect(cc->aligned_init_undo != 0, 0))
                {
                    tape_cc_aligned_labels(cc);
                }
                break;
            }
            case TAPE_KW_BREAK:
            case TAPE_KW_CONTINUE:
            {
                cc->pos += 1;
                if (kind == TAPE_KW_BREAK)
                {
                    BUSTER_TAPE_WALL_JUMP(cc);
                }
                TapeControl* const control = tape_cc_control_find(cc, kind == TAPE_KW_CONTINUE);
                if (control == NULL)
                {
                    tape_cc_bail(cc, "a break or continue outside a loop");
                }
                else if (kind == TAPE_KW_BREAK)
                {
                    control->break_list = tape_cc_jump(cc, control->break_list);
                }
                else if (control->kind == TAPE_CONTROL_WHILE)
                {
                    BUSTER_TAPE_WALL_CONTINUE(cc, control);
                    tape_cc_jump_back(cc, control->top);
                }
                else
                {
                    BUSTER_TAPE_WALL_CONTINUE(cc, control);
                    control->continue_list = tape_cc_jump(cc, control->continue_list);
                }
                tape_cc_expect(cc, TAPE_SEMI, "expected ; after break or continue");
                // No path goes on past a jump (#3820).
                cc->unreachable = 1;
                ended = true;
                break;
            }
            case TAPE_KW_RETURN:
            {
                BUSTER_TAPE_WALL_JUMP(cc);
                uint8_t* const return_start = cc->cp;
                tape_cc_return_value(cc);
                // A final return can use the function's epilogue. A return that emitted no code needs its own
                // instruction for its line row before the closing brace's row.
                final_return = cc->cp != return_start && cc->control_count == 1u && tape_cc_peek(cc, 0) == TAPE_RBRACE;
                if (!final_return)
                {
                    tape_cc_epilogue(cc);
                }
                cc->unreachable = 1;
                ended = true;
                break;
            }
            case TAPE_KW_GOTO:
            {
                BUSTER_TAPE_WALL_JUMP(cc);
                cc->pos += 1;
                if (tape_cc_peek(cc, 0) == TAPE_STAR)
                {
                    // A computed goto (GNU): the address in a register, and a jump through it.
                    cc->pos += 1;
                    cc->computed_gotos = true;
                    TapeSeq seq;
                    BUSTER_TAPE_SEQ_BEGIN(cc, seq);
                    tape_cc_expr(cc, 0);
                    BUSTER_TAPE_SEQ_END(cc, seq, BUSTER_TAPE_SEQ_SOLE(cc));
                    if (cc->bail == NULL)
                    {
                        if (tape_cc_class(cc, cc->vtop->type) != TAPE_CLASS_PTR)
                        {
                            tape_cc_bail(cc, "a computed goto whose operand isn't a pointer");
                        }
                        else
                        {
                            tape_cc_to_reg(cc, cc->vtop, TAPE_CLASS_PTR);
                            tape_cc_jump_reg(cc, cc->vtop->reg);
                        }
                        tape_cc_release(cc, cc->vtop);
                        cc->vtop -= 1;
                    }
                }
                else if (tape_cc_peek(cc, 0) != TAPE_IDENT)
                {
                    tape_cc_bail(cc, "a goto without a label's name");
                }
                else
                {
                    TapeLabel* const label = tape_cc_label(cc, cc->data[cc->pos]);
                    BUSTER_TAPE_WALL_LABEL_USED(cc, label);
                    cc->pos += 1;
                    if (label->offset != 0)
                    {
                        tape_cc_jump_back(cc, label->offset);
                    }
                    else
                    {
                        label->jumps += 1;
                        label->fixups = tape_cc_jump(cc, label->fixups);
                    }
                }
                tape_cc_expect(cc, TAPE_SEMI, "expected ; after goto");
                cc->unreachable = 1;
                ended = true;
                break;
            }
            case TAPE_SEMI:
                if (__builtin_expect(cc->kinds[cc->pos - 1u] == TAPE_RPAREN, 0))
                {
                    tape_cc_empty_body(cc, true);
                }
                cc->pos += 1;
                ended = true;
                break;
            case TAPE_IDENT:
            {
                const uint32_t k1 = cc->kinds[cc->pos + 1u];
                if (__builtin_expect(k1 == TAPE_COLON || (k1 == TAPE_END && tape_cc_peek(cc, 1) == TAPE_COLON), 0))
                {
                    TapeLabel* const label = tape_cc_label(cc, cc->data[cc->pos]);
                    if (label->offset != 0)
                    {
                        tape_cc_bail(cc, "a label defined twice");
                    }
                    label->depth = cc->control_count;
                    label->serial = cc->control_count != 0 ? cc->controls[cc->control_count - 1u].serial : 0u;
                    tape_cc_cleanup_edges(cc, label);
                    label->offset = tape_cc_here(cc);
                    tape_cc_patch_chain(cc, label->fixups, label->offset);
                    label->fixups = 0;
                    // (A label inside a loop is a way into its body past what came before it.)
                    BUSTER_TAPE_WALL_CONTINUE(cc, NULL);
                    BUSTER_TAPE_WALL_LABEL(cc);
                    // A label may be a jump's target: reached (#3820).
                    cc->unreachable = 0;
                    if (__builtin_expect(cc->aligned_init_undo != 0, 0))
                    {
                        tape_cc_aligned_labels(cc);
                    }
#if BUSTER_TAPE_DWARF
                    tape_dwarf_label(cc, cc->data[cc->pos], tape_dwarf_place(cc, cc->pos));
#endif
                    cc->pos += 2;
                    tape_cc_label_followed(cc);
                }
                else
                {
                    const uint32_t x_id = cc->data[cc->pos];
                    const TapeValue* const x = cc->bindings + x_id;
                    if (x->kind == TAPE_VALUE_TYPEDEF)
                    {
#if !BUSTER_TAPE_STREAM && !BUSTER_TAPE_DWARF && !BUSTER_TAPE_WALL
                        if (!((x->flags & BUSTER_TAPE_VALUE_OWN_CONST) == 0 && (x->type & BUSTER_TAPE_TYPE_BASE_QUALIFIERS) == 0 && tape_cc_declaration_local_fast(cc, x->type)))
#endif
                        {
                            (void)tape_cc_declaration(cc);
                        }
                    }
                    else
                    {
#if !BUSTER_TAPE_STREAM && !BUSTER_TAPE_WALL
                        if (cc->kinds[cc->pos + 1u] == TAPE_LPAREN || !tape_cc_expr_stmt_ident_fast(cc, x_id, x))
#endif
                        {
                            tape_cc_expression_statement_slow(cc);
                            tape_cc_expect(cc, TAPE_SEMI, "expected ; after an expression");
                        }
                    }
                    ended = true;
                }
                break;
            }
            case TAPE_KW_INT:
            case TAPE_KW_LONG:
            case TAPE_KW_CHAR:
#if !BUSTER_TAPE_STREAM && !BUSTER_TAPE_DWARF && !BUSTER_TAPE_WALL
                if (!tape_cc_declaration_local_fast(cc, kind == TAPE_KW_INT ? BUSTER_TAPE_T_INT : (kind == TAPE_KW_LONG ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_CHAR)))
#endif
                {
                    (void)tape_cc_declaration(cc);
                }
                ended = true;
                break;
            case TAPE_LBRACKET:
            {
                // A [[clang::musttail]] return alone (#4245, tape_cc_bracket_musttail): every other [[...]] leaves.
                if (tape_cc_peek(cc, 1) == TAPE_LBRACKET && tape_cc_peek(cc, 2) == TAPE_IDENT && tape_cc_ident_is(cc, cc->data[cc->pos + 2u], "clang") &&
                    tape_cc_peek(cc, 3) == TAPE_COLON && tape_cc_peek(cc, 4) == TAPE_COLON && tape_cc_peek(cc, 5) == TAPE_IDENT &&
                    tape_cc_ident_is(cc, cc->data[cc->pos + 5u], "musttail") && tape_cc_peek(cc, 6) == TAPE_RBRACKET && tape_cc_peek(cc, 7) == TAPE_RBRACKET)
                {
                    tape_cc_bracket_musttail(cc);
                }
                else if (tape_cc_peek(cc, 1) == TAPE_LBRACKET)
                {
                    tape_cc_bail(cc, "a [[...]] attribute the path doesn't take");
                }
                else
                {
                    tape_cc_expression_statement(cc);
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after an expression");
                }
                ended = true;
                break;
            }
            case TAPE_KW_ATTRIBUTE:
            {
                // A statement attribute (fallthrough alone) with its semicolon, or a declaration's, where fallthrough
                // leaves the path (tape_cc_attributes).
                const uint32_t hold = cc->hold;
                if (tape_cc_peek(cc, 1) == TAPE_LPAREN && tape_cc_peek(cc, 2) == TAPE_LPAREN && tape_cc_peek(cc, 3) == TAPE_IDENT &&
                    tape_cc_attr_action(cc, cc->data[cc->pos + 3u]) == TAPE_ATTRIBUTE_FALLTHROUGH &&
                    tape_cc_peek(cc, 4) == TAPE_RPAREN && tape_cc_peek(cc, 5) == TAPE_RPAREN)
                {
                    cc->pos += 6;
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after a statement attribute");
                    tape_cc_fallthrough_check(cc);
                }
                else if (tape_cc_peek(cc, 1) == TAPE_LPAREN && tape_cc_peek(cc, 2) == TAPE_LPAREN && tape_cc_peek(cc, 3) == TAPE_IDENT &&
                         tape_cc_attr_action(cc, cc->data[cc->pos + 3u]) == TAPE_ATTRIBUTE_MUSTTAIL)
                {
                    tape_cc_musttail(cc);
                }
                else
                {
                    (void)tape_cc_declaration(cc);
                }
                (void)hold;
                ended = true;
                break;
            }
            case TAPE_KW_EXTENSION:
                // Before a declaration or an expression: what follows says which.
                if (tape_cc_starts_type_at(cc, 1) || (tape_cc_peek(cc, 1) >= TAPE_KW_TYPEDEF && tape_cc_peek(cc, 1) <= TAPE_KW_STATIC_ASSERT))
                {
                    (void)tape_cc_declaration(cc);
                }
                else
                {
                    tape_cc_expression_statement(cc);
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after an expression");
                }
                ended = true;
                break;
            case TAPE_KW_ASM:
                tape_cc_asm(cc);
                tape_cc_expect(cc, TAPE_SEMI, "expected ; after an asm statement");
                ended = true;
                break;
            case TAPE_PRAGMA_PACK:
                // #pragma pack inside a function, for the records it defines: no statement. (At a block's start, the
                // floating-point pragmas may follow it, tape_cc_block_start.)
                cc->pack = cc->data[cc->pos];
                cc->declared_alignment = 1;
                cc->pos += 1;
                break;
            case TAPE_PRAGMA_LOOP:
                tape_cc_pragma_loop(cc);
                break;
            case TAPE_PRAGMA_FP:
                tape_cc_pragma_fp(cc, false);
                break;
            case TAPE_PRAGMA_VISIBILITY:
                // (Clang gives a block's extern declarations the pushed visibility too; not the path's, #4248.)
                tape_cc_bail(cc, "a #pragma GCC visibility inside a function");
                break;
            case TAPE_PRAGMA_NONNULL:
                // (A region that starts or ends inside a function: its declarations aren't clang's to take as nonnull,
                // but a function's parameters declared there are; not the path's, #4248.)
                tape_cc_bail(cc, "a #pragma clang assume_nonnull inside a function");
                break;
            case TAPE_PRAGMA_WEAK:
                // (Clang looks the name up among the block's own: the path takes the file scope's alone, #4248.)
                tape_cc_bail(cc, "a #pragma weak inside a function");
                break;
            case TAPE_PRAGMA_SECTION:
                tape_cc_bail(cc, "a #pragma clang section inside a function");
                break;
            case TAPE_EOF:
                tape_cc_bail(cc, "the unit ends inside a function");
                break;
            default:
                if ((kind >= TAPE_KW_VOID && kind <= TAPE_KW_ALIGNAS) || kind == TAPE_KW_STATIC_ASSERT)
                {
                    (void)tape_cc_declaration(cc);
                }
                else
                {
                    tape_cc_expression_statement(cc);
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after an expression");
                }
                ended = true;
                break;
        }
        // Only an if, else, loop or switch whose body the statement was closes at its end; a statement inside a block
        // (most of them) or the function's own leaves its controls as they are (#3820). A statement that ended is
        // inside the function, whose control stays until its closing brace (which doesn't end one).
        if (ended && cc->controls[cc->control_count - 1u].kind >= TAPE_CONTROL_IF)
        {
            tape_cc_statement_end(cc);
        }
    }

    // (Before the function's end makes code: an open span of code no path reaches ends with its statements, #4590.)
    if (__builtin_expect(cc->unreached_relocs != 0, 0))
    {
        tape_cc_unreached_span(cc);
    }
    // Control that reaches the end of a function with a result but main is clang's -Wreturn-type, and of a noreturn
    // function its -Winvalid-noreturn (#3820). (A naked function's end is its assembly's, #4252: it passes here.)
    if (__builtin_expect(cc->unreachable == 0 && ((result_class != TAPE_CLASS_VOID && name != cc->id_main) || cc->function_noreturn), 0))
    {
        if ((cc->frame_rare & 4u) == 0)
        {
            tape_cc_bail(cc, "control that reaches the end of a function with a result or a noreturn one (-Wreturn-type, -Winvalid-noreturn)");
        }
    }
    // The function's end: main returns 0 where control reaches it; then the frame's size, known at last.
    if (name == cc->id_main && !final_return)
    {
        tape_x_rr(cc, 0x31, TAPE_RAX, TAPE_RAX);
    }
    if ((result_class == TAPE_CLASS_F80 || (result_class == TAPE_CLASS_RECORD && (cc->types[result_type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_X87) != 0)) &&
        !final_return)
    {
        // Control that reaches the end of a function returning a long double (or a record of one) leaves a zero for
        // the caller's pop.
        tape_x_x87(cc, 0xd9, 0xee);
    }
    else if (result_class == TAPE_CLASS_CF80 && !final_return)
    {
        tape_x_x87(cc, 0xd9, 0xee);
        tape_x_x87(cc, 0xd9, 0xee);
    }
    tape_cc_epilogue(cc);
#ifdef BUSTER_TAPE_HOME_CHECK
    // A check build's: no home's register was ever a memory operand's base.
    if (cc->home_misuse != 0)
    {
        __builtin_trap();
    }
#endif
    uint32_t homes = cc->home_count;
    if (__builtin_expect(cc->home_used < cc->home_count, 0))
    {
        homes = tape_cc_homes_trim(cc);
    }
    // A frame of 2 GiB or more leaves (#4684): its size is a sign-extended 32-bit immediate and its objects' places
    // 32-bit displacements below rbp. (Every growth of the frame raises frame_max, compared unsigned: each object is
    // below 2 GiB, so the sum can't pass 4 GiB unseen.)
    if (__builtin_expect((uint64_t)(uint32_t)cc->frame_max + cc->out_args_max + 15u > (uint64_t)INT32_MAX, 0))
    {
        tape_cc_bail(cc, "a frame of 2 GiB or more, which 32-bit displacements can't address");
    }
    // (The saves took the frame's first 8 bytes a home.)
    const uint32_t frame = (((uint32_t)cc->frame_max + cc->out_args_max + 15u) & ~15u) - 8u * homes;
    memcpy(cc->text + cc->frame_patch, &frame, 4);
    if (__builtin_expect(cc->stack_clash && frame >= 4096u, 0))
    {
        tape_cc_probe_frame(cc, frame);
    }
    if (__builtin_expect(cc->vlas != NULL, 0))
    {
        tape_cc_vla_patch(cc);
    }
    for (uint32_t i = 0; i < cc->label_count; i += 1)
    {
        if (cc->labels[i].offset == 0)
        {
            tape_cc_bail(cc, "a goto to a label the function doesn't define");
        }
    }
    if (cc->computed_gotos && !cc->label_addresses)
    {
        // (clang's error: an indirect goto in a function with no address-of-label expression.)
        tape_cc_bail(cc, "a computed goto in a function that takes no label's address");
    }
    BUSTER_TAPE_WALL_FUNCTION_END(cc);
    for (uint32_t i = 0; i < cc->label_ref_count && cc->bail == NULL; i += 1)
    {
        const TapeLabelRef* const ref = cc->label_refs + i;
        compiled->relocs[ref->section][ref->reloc].addend = (int32_t)cc->labels[ref->label].offset + ref->addend;
    }
    cc->label_ref_count = 0;
    cc->scope_depth = 0;
    cc->control_count = 0;
    cc->function_alignment_limit = 0;
    if (__builtin_expect(cc->frame_rare != 0, 0))
    {
        tape_cc_frame_rare_end(cc, compiled->function_count);
    }
    const uint32_t end = tape_cc_here(cc);
    compiled->syms[sym].size = end - start;
#if BUSTER_TAPE_DWARF
    tape_dwarf_function_end(cc);
#endif
    BUSTER_TAPE_STREAM_FUNCTION_END(cc, sym, type, name);
    // Its epilogues (#4734): those still in its code where they were written, `leave` after the homes' restores kept.
    uint32_t returns = cc->function_returns;
    for (uint32_t r = cc->function_returns; r < compiled->return_count; r += 1u)
    {
        const uint64_t site = compiled->returns[r];
        const uint32_t leave = (uint32_t)site + 4u * homes;
        const uint32_t span = (uint32_t)(site >> 32);
        const uint32_t inside = (uint32_t)(leave >= start) & (uint32_t)(leave + 1u + span <= end);
        const uint32_t kept = inside && ((uint32_t)(cc->text[leave] == 0xc9) & (uint32_t)(span != 1u || cc->text[leave + 1u] == 0xc3));
        compiled->returns[returns] = site;
        returns += kept;
    }
    compiled->return_count = returns;
    cc->function_sym = 0;
#if BUSTER_TAPE_DWARF
    if (cc->dwarf != NULL && (compiled->syms[sym].extra_flags & BUSTER_TAPE_SYM_INLINE_BODY) != 0)
    {
        cc->dwarf->silent = false;
    }
#endif
    if (compiled->function_count < compiled->function_capacity)
    {
        compiled->functions[compiled->function_count] = (TapeFunctionRange){ .start = start, .length = end - start, .homes = homes, .sym = sym, .returns = cc->function_returns, .return_count = returns - cc->function_returns };
        compiled->function_count += 1;
    }
    else
    {
        tape_cc_bail(cc, "the function table is full");
    }
    if (__builtin_expect(cc->placed_count != 0, 0))
    {
        tape_cc_no_builtin_end(cc, sym, start, end);
        if (cc->function_section != 0)
        {
            tape_cc_function_move(cc, sym, start, end);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The unit.

// The whole unit compiled into `compiled`, its object's layout made. False where the unit leaves the path, the
// reason at tape->bail.
#ifdef BUSTER_TAPE_DEBUG_STATS
static const TapeCC* tape_cc_debug_last;   // a harness's view of the tables' sizes after a compile
#endif

// A deferred body compiled (tape_cc_defer): its tokens, with the unit's end after them, read in place of the window's.
static void tape_cc_deferred_compile(TapeCC* cc, const TapeDeferred* deferred)
{
    uint8_t* const kinds = cc->deferred_body_kinds;
    uint32_t* const data = cc->deferred_body_data;
    memcpy(kinds, cc->deferred_kinds + deferred->first, deferred->count);
    memcpy(data, cc->deferred_data + deferred->first, (size_t)deferred->count * 4u);
    kinds[deferred->count] = TAPE_EOF;
    data[deferred->count] = 0;
    memset(kinds + deferred->count + 1u, TAPE_END, BUSTER_TAPE_WINDOW_PAD);
    tape_cc_scan(&cc->deferred_scan, kinds, data, cc->deferred_body_pairs, deferred->count + 1u);
    const uint8_t* const window_kinds = cc->kinds;
    const uint32_t* const window_data = cc->data;
    const uint8_t* const window_pairs = cc->pairs;
    TapeScan* const window_scan = cc->scan;
    const uint32_t pos = cc->pos;
    const uint32_t hold = cc->hold;
    const uint32_t seq_start = cc->seq_start;
    cc->kinds = kinds;
    cc->data = data;
    cc->pairs = cc->deferred_body_pairs;
    cc->scan = &cc->deferred_scan;
    cc->pos = 0;
    cc->hold = UINT32_MAX;
    cc->seq_start = UINT32_MAX;
#if BUSTER_TAPE_DWARF
    // The body is a nodebug function's (clang's intrinsic headers'): no rows and no entries, as clang writes none,
    // and its tokens have no places.
    const uint32_t* const window_lines = cc->lines;
    const uint16_t* const window_files = cc->line_files;
    cc->lines = cc->dwarf->no_lines;
    cc->line_files = cc->dwarf->no_files;
    cc->dwarf->silent = true;
#endif
    memcpy(cc->param_names, cc->deferred_names + deferred->names_first, (size_t)deferred->name_count * 4u);
    cc->param_name_count = deferred->name_count;
    cc->pending_name = deferred->name;
    cc->pending_sym = deferred->sym;
    cc->header_missing = BUSTER_TAPE_PRETTY_LEAVE_DEFERRED;
    cc->pretty_ready = 0;
    // The floating-point pragmas' state is the definition's, not the unit's end's (#4248).
    // (And #pragma clang section's text, #4252.)
    const TapeValue fp = cc->bindings[BUSTER_TAPE_FP_SLOT];
    const uint32_t text_section = cc->text_section;
    cc->bindings[BUSTER_TAPE_FP_SLOT].imm = deferred->fp;
    cc->text_section = deferred->text_section;
    tape_cc_function(cc, deferred->sym, deferred->type, deferred->name);
    cc->bindings[BUSTER_TAPE_FP_SLOT] = fp;
    cc->text_section = text_section;
    if (cc->bail == NULL && cc->kinds[cc->pos] != TAPE_EOF)
    {
        tape_cc_bail(cc, "an inline function's body the path didn't read to its end");
    }
    cc->kinds = window_kinds;
    cc->data = window_data;
    cc->pairs = window_pairs;
    cc->scan = window_scan;
    cc->pos = pos;
    cc->hold = hold;
    cc->seq_start = seq_start;
#if BUSTER_TAPE_DWARF
    cc->lines = window_lines;
    cc->line_files = window_files;
    cc->dwarf->silent = false;
#endif
}

// The unit's end for its constructors and destructors (#4252). Before the deferred bodies (`emit` false), a static one
// counts as referred to, so that its body is compiled. After them, each function the unit defines gets its entry: its
// address in .init_array or .fini_array (.init_array.N for a priority N other than the default's 65535), in the order
// of the definitions, which is clang's. A function the unit only declares gets none, as clang gives it none.
static __attribute__((noinline, cold)) void tape_cc_placed_end(TapeCC* cc, bool emit)
{
    TapeCompiled* const compiled = cc->compiled;
    uint32_t previous = 0;
    bool more = emit;
    for (uint32_t i = 0; i < cc->placed_count && !emit; i += 1)
    {
        const TapePlaced* const placed = cc->placed + i;
        TapeObjSym* const symbol = compiled->syms + placed->sym;
        if ((placed->constructor | placed->destructor) != 0 && (symbol->flags & (BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_STATIC)) == (BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_STATIC))
        {
            symbol->flags |= BUSTER_TAPE_SYM_REFERENCED;
        }
    }
    // (The next definition after the previous one's place, each time: the unit's few, in their order.)
    while (more && cc->bail == NULL && compiled->bail == NULL)
    {
        const TapePlaced* next = NULL;
        uint64_t next_value = UINT64_MAX;
        for (uint32_t i = 0; i < cc->placed_count; i += 1)
        {
            const TapePlaced* const placed = cc->placed + i;
            const TapeObjSym* const symbol = compiled->syms + placed->sym;
            const bool defined = (symbol->flags & (BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE)) == (BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_DEFINED);
            if ((placed->constructor | placed->destructor) != 0 && defined && symbol->value + 1u > previous && symbol->value < next_value)
            {
                next = placed;
                next_value = symbol->value;
            }
        }
        more = next != NULL;
        for (uint32_t kind = 0; kind < 2u && more; kind += 1)
        {
            const uint32_t priority = kind == 0 ? next->constructor : next->destructor;
            if (priority != 0)
            {
                char name[32];
                const int length = priority == 65536u ? snprintf(name, sizeof(name), "%s", kind == 0 ? ".init_array" : ".fini_array")
                                                      : snprintf(name, sizeof(name), "%s.%u", kind == 0 ? ".init_array" : ".fini_array", priority - 1u);
                const uint32_t section = tape_object_extra_section(compiled, name, (uint32_t)length, kind == 0 ? SHT_INIT_ARRAY : SHT_FINI_ARRAY, SHF_ALLOC | SHF_WRITE, 0);
                const uint64_t at = section != 0 ? tape_object_reserve(compiled, section, 8, 8) : UINT64_MAX;
                if (at != UINT64_MAX)
                {
                    tape_object_reloc(compiled, section, at, next->sym, 0, R_X86_64_64);
                }
            }
        }
        previous = (uint32_t)next_value + 1u;
    }
}

// The unit's end: every deferred body whose symbol something referred to, until the ones compiled refer to no more.
static __attribute__((noinline, cold)) void tape_cc_deferred_run(TapeCC* cc)
{
#if BUSTER_TAPE_DWARF
    // The line sequence ends where the bodies without debug information begin.
    tape_dwarf_rows_end(cc);
#endif
    bool more = true;
    while (more && cc->bail == NULL)
    {
        more = false;
        for (uint32_t i = 0; i < cc->deferred_count && cc->bail == NULL; i += 1)
        {
            TapeDeferred* const deferred = cc->deferred + i;
            if (deferred->compiled == 0 && (cc->compiled->syms[deferred->sym].flags & BUSTER_TAPE_SYM_REFERENCED) != 0)
            {
                deferred->compiled = 1;
                more = true;
                tape_cc_deferred_compile(cc, deferred);
            }
        }
    }
}

// A file-scope declaration, its tokens held from its first until its first declarator is read (tape_cc_header_take) or
// it ends. Nothing else holds at file scope.
static bool tape_cc_file_declaration(TapeCC* cc)
{
    cc->hold = cc->pos;
    cc->header_held = 1;
    const bool declared = tape_cc_declaration(cc);
    cc->hold = UINT32_MAX;
    cc->header_held = 0;
    return declared;
}

#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
// ---------------------------------------------------------------------------------------------------------------------
// Layer 6: TapeCC file-scope declaration delta cache (record, relocate, verify, replay).

static inline uint32_t tape_decl_reloc_type(uint32_t ref, uint32_t base_type, uint32_t base_enum, const uint32_t* ext_bases)
{
    uint32_t out = ref;
    if ((ref & UINT32_C(0xe0000000)) != 0)
    {
        const uint32_t deco = ref & BUSTER_TAPE_TYPE_DECORATION;
        const uint32_t idx = (ref & UINT32_C(0x1fffffff)) >> BUSTER_TAPE_TYPE_SHIFT;
        if ((ref & UINT32_C(0x80000000)) != 0)
        {
            out = BUSTER_TAPE_TYPE(base_type + idx) | deco;
        }
        else if ((ref & UINT32_C(0x40000000)) != 0)
        {
            out = BUSTER_TAPE_TYPE(BUSTER_TAPE_ENUM_FIRST + base_enum + idx) | deco;
        }
        else
        {
            out = BUSTER_TAPE_TYPE(ext_bases[idx]) | deco;
        }
    }
    return out;
}

static inline uint32_t tape_decl_need_slot(TapeDeclRec* rec, uint32_t lid, uint32_t* need_count)
{
    uint32_t slot = rec->lid_to_slot[lid];
    if (slot == UINT32_MAX)
    {
        slot = *need_count;
        *need_count = slot + 1u;
        rec->lid_to_slot[lid] = slot;
        rec->need_lids[slot] = lid;
    }
    return slot;
}

static inline uint32_t tape_decl_rev_lookup(const uint16_t* rev_hash, const uint32_t* ids, uint32_t orig_id)
{
    uint32_t found = UINT32_MAX;
    uint32_t slot = (orig_id * UINT32_C(2654435761)) & 8191u;
    while (rev_hash[slot] != 0)
    {
        const uint32_t lid = (uint32_t)rev_hash[slot] - 1u;
        if (ids[lid] == orig_id)
        {
            found = lid;
            break;
        }
        slot = (slot + 1u) & 8191u;
    }
    return found;
}

static uint32_t tape_decl_encode_type(const TapeDeclRec* rec, uint32_t ext_type_count, uint32_t cc_type_count, uint32_t cc_enum_count, uint32_t th)
{
    uint32_t out = UINT32_MAX;
    const uint32_t base = th >> BUSTER_TAPE_TYPE_SHIFT;
    const uint32_t deco = th & BUSTER_TAPE_TYPE_DECORATION;
    if (base < TAPE_BASIC_COUNT)
    {
        out = th;
    }
    else if (base >= rec->type_start && base < cc_type_count)
    {
        out = UINT32_C(0x80000000) | ((base - rec->type_start) << BUSTER_TAPE_TYPE_SHIFT) | deco;
    }
    else if (base >= BUSTER_TAPE_ENUM_FIRST + rec->enum_type_start && base < BUSTER_TAPE_ENUM_FIRST + cc_enum_count)
    {
        out = UINT32_C(0x40000000) | ((base - (BUSTER_TAPE_ENUM_FIRST + rec->enum_type_start)) << BUSTER_TAPE_TYPE_SHIFT) | deco;
    }
    else
    {
        for (uint32_t i = 0; i < ext_type_count; i += 1u)
        {
            if (rec->ext_type_bases[i] == base)
            {
                out = UINT32_C(0x20000000) | (i << BUSTER_TAPE_TYPE_SHIFT) | deco;
                break;
            }
        }
    }
    return out;
}

// The bytes and relocations a unit's named sections hold (#4252): a declaration's record takes none of them.
static uint64_t tape_cc_decl_extra_used(const TapeCompiled* obj)
{
    uint64_t used = 0;
    for (uint32_t i = 0; i < obj->extra_count; i += 1u)
    {
        used += obj->sections[TAPE_SECTION_COUNT + i].used + obj->reloc_counts[TAPE_SECTION_COUNT + i];
    }
    return used;
}

static uint64_t tape_decl_type_atom(const TapeCC* cc, uint32_t type)
{
    const uint32_t base = type >> BUSTER_TAPE_TYPE_SHIFT;
    const TapeType* const t = cc->types + base;
    uint64_t h = (uint64_t)(type & BUSTER_TAPE_TYPE_DECORATION) |
                 ((uint64_t)t->kind << 16) | ((uint64_t)t->flags << 24) |
                 ((uint64_t)t->abi << 32) | ((uint64_t)cc->type_classes[base] << 40) |
                 ((uint64_t)t->qualified << 48) | ((uint64_t)t->marks << 56);
    h = _mm_crc32_u64(h, ((uint64_t)t->size << 32) | t->align);
    h = _mm_crc32_u64(h, ((uint64_t)t->count << 32) | t->vector_state);
    if ((t->kind == TAPE_TYPE_STRUCT || t->kind == TAPE_TYPE_UNION) && t->tag != 0u)
    {
        const TapeIdents* const names = cc->tape->names;
        const TapeSlot* const sl = names->slots + names->slot_of[t->tag];
        h = _mm_crc32_u64(h, tape_ident_slot_hash(names, sl));
    }
    return h;
}

static uint64_t tape_decl_type_sig(const TapeCC* cc, uint32_t type)
{
    uint64_t h = tape_decl_type_atom(cc, type);
    const uint32_t base = type >> BUSTER_TAPE_TYPE_SHIFT;
    const TapeType* const t = cc->types + base;
    if (t->kind == TAPE_TYPE_FUNCTION)
    {
        h = _mm_crc32_u64(h, tape_decl_type_atom(cc, t->inner));
        for (uint32_t i = 0; i < t->count; i += 1u)
        {
            h = _mm_crc32_u64(h, tape_decl_type_atom(cc, cc->params[t->first + i]));
        }
    }
    else if (t->kind == TAPE_TYPE_ARRAY || t->kind == TAPE_TYPE_BITFIELD)
    {
        h = _mm_crc32_u64(h, tape_decl_type_atom(cc, t->inner));
    }
    return h;
}

static uint64_t tape_decl_record_layout_hash(const TapeCC* cc, const TapeType* t)
{
    uint64_t h = 0u;
    if ((t->kind == TAPE_TYPE_STRUCT || t->kind == TAPE_TYPE_UNION) && (t->flags & BUSTER_TAPE_TYPE_COMPLETE) != 0u)
    {
        const TapeIdents* const names = cc->tape->names;
        h = _mm_crc32_u64(0x9e3779b97f4a7c15ULL, ((uint64_t)t->count << 32) | t->size);
        for (uint32_t i = 0; i < t->count; i += 1u)
        {
            const TapeMember* const m = cc->members + t->first + i;
            uint64_t nh = 0u;
            if (m->name != 0u)
            {
                const TapeSlot* const sl = names->slots + names->slot_of[m->name];
                nh = tape_ident_slot_hash(names, sl);
            }
            h = _mm_crc32_u64(h, ((uint64_t)m->offset << 32) ^ nh);
            h = _mm_crc32_u64(h, tape_decl_type_atom(cc, m->type));
        }
    }
    return h;
}

static inline uint8_t tape_decl_fn_flags(const TapeCC* cc)
{
    return (uint8_t)((cc->request->popcnt ? 1u : 0u) |
                     (cc->request->pic ? 2u : 0u) |
                     (cc->gnu_inline ? 4u : 0u) |
                     (cc->request->strict_iso ? 8u : 0u) |
                     (cc->request->quiet ? 16u : 0u) |
                     (cc->request->linked ? 32u : 0u));
}

static __attribute__((noinline, cold)) void tape_cc_decl_begin(TapeCC* cc, uint32_t ridx)
{
    CTapeLaneCache* const cache = cc->lane_cache;
    if (cache != NULL && !cc->decl_rec_active && ridx < cache->decl_replay_count)
    {
        const TapeDeclReplaySlot rs = cache->decl_replays[ridx];
        const bool clean = cc->scope_depth == 0 && !cc->pending_function &&
                           cc->pack == 0 && cc->visibility == 0 && !cc->nonnull &&
                           cc->fp_depth == 0 && !cc->fp_used && !cc->visibility_used &&
                           !cc->target_calls &&
                           rs.id_count <= BUSTER_TAPE_HREC_IDENTS_MAX;
        if (clean)
        {
            TapeDeclRec* const rec = cache->decl_rec;
            const TapeCompiled* const obj = cc->compiled;
            _Static_assert(sizeof(TapeValue) == 16u, "TapeValue is 16 bytes");
            _Static_assert(sizeof(TapeType) == 32u, "TapeType is 32 bytes");
            rec->entry_idx = rs.entry_idx;
            rec->id_off = rs.id_off;
            rec->id_count = rs.id_count;
            rec->type_start = cc->type_count;
            rec->enum_type_start = cc->enum_type_count;
            rec->enum_val_start = cc->enum_value_count;
            rec->member_start = cc->member_count;
            rec->param_start = cc->param_count;
            rec->sym_start = obj->sym_count;
            rec->obj_names_start = obj->names_used;
            rec->deferred_start = cc->deferred_count;
            rec->inline_start = cc->inline_definitions;
            rec->tentative_start = cc->incomplete_tentatives;
            rec->weak_name_start = cc->weak_name_count;
            rec->weak_alias_start = cc->weak_alias_count;
            rec->discarded_start = cc->discarded_count;
            rec->format_start = cc->format_count;
            rec->transparent_start = cc->transparent_count;
            rec->packed_view_start = cc->packed_view_count;
            rec->fwd_enum_start = cc->forward_enum_count;
            rec->fwd_td_start = cc->forward_typedef_count;
            rec->vec_made_start = cc->vectors_made;
            rec->vec_pend_start = cc->vector_pending;
            rec->f80_start = cc->f80_count;
            rec->wide_start = cc->wide_offset_count;
            rec->fixup_start = obj->fixup_count;
            rec->func_start = obj->function_count;
            rec->return_start = obj->return_count;
            rec->alias_start = obj->alias_count;
            rec->static_cnt_start = cc->static_counter;
            rec->local_stat_start = cc->local_static_count;
            rec->dotted_start = cc->dotted_label_count;
            rec->placed_start = cc->placed_count;
            rec->extra_start = obj->extra_count;
            rec->extra_used_start = tape_cc_decl_extra_used(obj);
            for (uint32_t s = 0; s < TAPE_SECTION_COUNT; s += 1u)
            {
                rec->sec_used_start[s] = s == TAPE_SECTION_TEXT ? (uint32_t)(cc->cp - cc->text) : (uint32_t)obj->sections[s].used;
                rec->reloc_start[s] = obj->reloc_counts[s];
                rec->sec_align_start[s] = obj->section_align[s];
            }
            rec->decl_align_start = (uint8_t)cc->declared_alignment;
            rec->underaligned_start = (uint8_t)cc->underaligned_members;
            rec->packed_rec_start = (uint8_t)cc->packed_records;
            rec->symbol_hooks_start = (uint8_t)cc->symbol_hooks;
            cc->sym_inline_low = UINT32_MAX;
            rec->obj_tls_start = (uint8_t)obj->tls;
            const uint32_t* const ids = cache->decl_replay_ids + rs.id_off;
            TapeValue* const pre_b = (TapeValue*)rec->pre_bindings;
            TapeType* const pre_tt = (TapeType*)rec->pre_tag_types;
            for (uint32_t i = 0; i < rs.id_count; i += 1u)
            {
                const uint32_t id = ids[i];
                const TapeValue bv = cc->bindings[id];
                pre_b[i] = bv;
                const uint32_t tg = cc->tags[id];
                rec->pre_tags[i] = tg;
                rec->pre_tag_marks[i] = cc->tag_marks[id];
                rec->pre_globals[i] = cc->globals[id];
                if ((bv.kind == TAPE_VALUE_GLOBAL || bv.kind == TAPE_VALUE_GLOBAL_GOT || bv.kind == TAPE_VALUE_TLS) && bv.sym < obj->sym_count)
                {
                    rec->pre_sym_flags[i] = (uint32_t)obj->syms[bv.sym].flags | ((uint32_t)obj->syms[bv.sym].extra_flags << 8);
                    rec->pre_sym_type[i] = obj->syms[bv.sym].type;
                    rec->pre_sym_calls[i] = obj->sym_calls[bv.sym];
                }
                else
                {
                    rec->pre_sym_flags[i] = 0u;
                    rec->pre_sym_type[i] = 0u;
                    rec->pre_sym_calls[i] = 0u;
                }
                if (tg != 0u)
                {
                    pre_tt[i] = cc->types[tg >> BUSTER_TAPE_TYPE_SHIFT];
                }
            }
            cc->decl_rec_ridx = ridx;
            cc->decl_rec_active = true;
        }
        else
        {
            cache->headers[rs.entry_idx].decl_state = BUSTER_TAPE_HDECL_DISABLED;
        }
    }
}

static __attribute__((noinline, cold)) void tape_cc_decl_end(TapeCC* cc, uint32_t ridx)
{
    CTapeLaneCache* const cache = cc->lane_cache;
    if (cache != NULL && cc->decl_rec_active && cc->decl_rec_ridx == ridx)
    {
        cc->decl_rec_active = false;
        TapeDeclRec* const rec = cache->decl_rec;
        TapeHeaderEntry* const e = cache->headers + rec->entry_idx;
        const TapeCompiled* const obj = cc->compiled;
        bool ok = cc->bail == NULL && cc->tape->bail == NULL && obj->bail == NULL &&
                  cache->decl_count < BUSTER_TAPE_CACHE_DECLS_MAX &&
                  cc->scope_depth == 0 && !cc->pending_function &&
                  cc->pack == 0 && cc->visibility == 0 && !cc->nonnull &&
                  cc->fp_depth == 0 && !cc->fp_used && !cc->visibility_used &&
                  !cc->target_calls &&
                  cc->deferred_count == rec->deferred_start &&
                  cc->inline_definitions == rec->inline_start &&
                  cc->incomplete_tentatives == rec->tentative_start &&
                  cc->weak_name_count == rec->weak_name_start &&
                  cc->weak_alias_count == rec->weak_alias_start &&
                  cc->discarded_count == rec->discarded_start &&
                  cc->transparent_count == rec->transparent_start &&
                  cc->packed_view_count == rec->packed_view_start &&
                  cc->forward_enum_count == rec->fwd_enum_start &&
                  cc->forward_typedef_count == rec->fwd_td_start &&
                  cc->vectors_made == rec->vec_made_start &&
                  cc->vector_pending == rec->vec_pend_start &&
                  cc->f80_count == rec->f80_start &&
                  cc->wide_offset_count == rec->wide_start &&
                  obj->fixup_count == rec->fixup_start &&
                  obj->function_count >= rec->func_start &&
                  obj->return_count >= rec->return_start &&
                  obj->alias_count == rec->alias_start &&
                  cc->static_counter == rec->static_cnt_start &&
                  cc->local_static_count == rec->local_stat_start &&
                  cc->dotted_label_count == rec->dotted_start &&
                  cc->placed_count == rec->placed_start && obj->extra_count == rec->extra_start && cc->sym_inline_low >= rec->sym_start &&
                  tape_cc_decl_extra_used(obj) == rec->extra_used_start && cc->vector_const_unit == 0 &&
                  cc->wide_helper_count == 0 && cc->library_builtin_count == 0 &&
                  cc->unreached_drops == 0 && cc->used_symbol_count == 0 &&
                  cc->fma_pragma == 0 && cc->fma_marked == 0 &&
                  cc->x86_bound_count == 0 && cc->rare_count == 0 && obj->preserved_count == 0 &&
                  cc->alignas_count == 0 &&
                  cc->cleanups == NULL && cc->pretty == NULL && cc->vlas == NULL;
        const uint32_t nfn = ok ? obj->function_count - rec->func_start : 0u;
        const uint32_t nret = ok ? obj->return_count - rec->return_start : 0u;
        const uint32_t cur_text = (uint32_t)(cc->cp - cc->text);
        uint32_t first_fn_start = rec->sec_used_start[TAPE_SECTION_TEXT];
        uint32_t text_len = 0u;
        uint32_t nrel = 0u;
        if (ok && nfn != 0u)
        {
            first_fn_start = obj->functions[rec->func_start].start;
            const uint32_t expected_start = (rec->sec_used_start[TAPE_SECTION_TEXT] + 15u) & ~15u;
            text_len = cur_text >= first_fn_start ? cur_text - first_fn_start : UINT32_MAX;
            nrel = obj->reloc_counts[TAPE_SECTION_TEXT] - rec->reloc_start[TAPE_SECTION_TEXT];
            ok = nfn <= 256u && nret <= 1024u && text_len <= 65536u && nrel <= 256u &&
                 first_fn_start == expected_start &&
                 obj->patchable_offset == 0u && obj->entry_bytes == 0u &&
                 cc->stack_protector == 0u && !cc->stack_clash;
        }
        else if (ok)
        {
            ok = nret == 0u && cur_text == rec->sec_used_start[TAPE_SECTION_TEXT] &&
                 obj->reloc_counts[TAPE_SECTION_TEXT] == rec->reloc_start[TAPE_SECTION_TEXT] &&
                 obj->section_align[TAPE_SECTION_TEXT] == rec->sec_align_start[TAPE_SECTION_TEXT];
        }
        const uint32_t ro_start = rec->sec_used_start[TAPE_SECTION_RODATA];
        const uint32_t ro_cur = (uint32_t)obj->sections[TAPE_SECTION_RODATA].used;
        const uint32_t ro_len = ok && ro_cur >= ro_start ? ro_cur - ro_start : 0u;
        if (ok)
        {
            ok = ro_cur >= ro_start && ro_len <= 16384u &&
                 obj->reloc_counts[TAPE_SECTION_RODATA] == rec->reloc_start[TAPE_SECTION_RODATA];
        }
        for (uint32_t s = 0; ok && s < TAPE_SECTION_COUNT; s += 1u)
        {
            if (s != TAPE_SECTION_TEXT && s != TAPE_SECTION_RODATA)
            {
                const uint32_t cur_sec = (uint32_t)obj->sections[s].used;
                ok = cur_sec == rec->sec_used_start[s] &&
                     obj->reloc_counts[s] == rec->reloc_start[s] &&
                     obj->section_align[s] == rec->sec_align_start[s];
            }
        }
        const uint32_t nt = ok ? cc->type_count - rec->type_start : 0u;
        const uint32_t net = ok ? cc->enum_type_count - rec->enum_type_start : 0u;
        const uint32_t nev = ok ? cc->enum_value_count - rec->enum_val_start : 0u;
        const uint32_t nm = ok ? cc->member_count - rec->member_start : 0u;
        const uint32_t np = ok ? cc->param_count - rec->param_start : 0u;
        const uint32_t ns = ok ? obj->sym_count - rec->sym_start : 0u;
        const uint32_t non = ok ? obj->names_used - rec->obj_names_start : 0u;
        const uint32_t nfmt = ok ? cc->format_count - rec->format_start : 0u;
        ok = ok && nt <= BUSTER_TAPE_DECL_TYPES_MAX && net <= BUSTER_TAPE_DECL_ENUMS_MAX &&
             nm <= BUSTER_TAPE_DECL_MEMBERS_MAX && np <= BUSTER_TAPE_DECL_PARAMS_MAX &&
             ns <= BUSTER_TAPE_DECL_SYMS_MAX && nfmt <= 256u;

        if (ok)
        {
            const uint32_t* const ids = cache->decl_replay_ids + rec->id_off;
            const uint32_t icount = rec->id_count;
            uint16_t rev_hash[8192];
            memset(rev_hash, 0, sizeof(rev_hash));
            for (uint32_t i = 0; i < icount; i += 1u)
            {
                rec->lid_to_slot[i] = UINT32_MAX;
                uint32_t sl = (ids[i] * UINT32_C(2654435761)) & 8191u;
                while (rev_hash[sl] != 0)
                {
                    sl = (sl + 1u) & 8191u;
                }
                rev_hash[sl] = (uint16_t)(i + 1u);
            }

            uint32_t need_count = 0u;
            uint32_t ext_type_count = 0u;
            uint32_t ext_val_count = 0u;
            uint32_t ext_glob_count = 0u;
            uint32_t no_tag_count = 0u;
            uint32_t bw_count = 0u;
            uint32_t tw_count = 0u;
            uint32_t gw_count = 0u;
            uint32_t tc_count = 0u;
            const TapeValue* const pre_b = (const TapeValue*)rec->pre_bindings;
            const TapeType* const pre_tt = (const TapeType*)rec->pre_tag_types;

            // Pass 1: Collect external dependencies (pre-existing typedefs, tags, enumerators) and clean in-place forward-tag completions.
            for (uint32_t i = 0; ok && i < icount; i += 1u)
            {
                const uint32_t id = ids[i];
                const TapeValue pb = pre_b[i];
                const TapeValue nb = cc->bindings[id];
                const uint32_t pt = rec->pre_tags[i];
                const uint32_t nt_id = cc->tags[id];
                const uint32_t pg = rec->pre_globals[i];
                const uint32_t ng = cc->globals[id];
                if (ok && pt != 0u)
                {
                    const uint32_t tb = pt >> BUSTER_TAPE_TYPE_SHIFT;
                    const bool unchanged = memcmp(&pre_tt[i], cc->types + tb, sizeof(TapeType)) == 0;
                    const TapeType* const cur_t = cc->types + tb;
                    const bool completed = !unchanged &&
                                           (pre_tt[i].kind == TAPE_TYPE_STRUCT || pre_tt[i].kind == TAPE_TYPE_UNION) &&
                                           (pre_tt[i].flags & BUSTER_TAPE_TYPE_COMPLETE) == 0u &&
                                           (cur_t->flags & BUSTER_TAPE_TYPE_COMPLETE) != 0u &&
                                           cur_t->kind == pre_tt[i].kind && cur_t->marks == 0u &&
                                           (cur_t->count == 0u || cur_t->first >= rec->member_start) &&
                                           tb >= TAPE_BASIC_COUNT && tc_count < 64u;
                    ok = nt_id == pt && cc->tag_marks[id] == rec->pre_tag_marks[i] && (unchanged || completed);
                    if (ok && tb >= TAPE_BASIC_COUNT)
                    {
                        ok = ext_type_count < BUSTER_TAPE_DECL_EXT_MAX;
                        if (ok)
                        {
                            const uint32_t slot = tape_decl_need_slot(rec, i, &need_count);
                            const TapeType* const tt = &pre_tt[i];
                            const uint32_t eidx_t = ext_type_count;
                            rec->ext_type_bases[eidx_t] = tb;
                            rec->ext_types[eidx_t] = (TapeDeclExtType){
                                .slot = slot,
                                .size = tt->size,
                                .align = tt->align,
                                .type_deco = pt & BUSTER_TAPE_TYPE_DECORATION,
                                .layout_hash = nfn != 0u ? tape_decl_record_layout_hash(cc, tt) : 0u,
                                .is_tag = 1u,
                                .kind = tt->kind,
                                .flags = tt->flags,
                                .abi = tt->abi,
                                .cls = completed ? (uint8_t)TAPE_CLASS_RECORD : cc->type_classes[tb],
                                .qualified = tt->qualified,
                                .marks = tt->marks,
                                .vector_state = tt->vector_state,
                            };
                            ext_type_count += 1u;
                            if (completed)
                            {
                                uint32_t tag_slot_p1 = 0u;
                                if (cur_t->tag != 0u)
                                {
                                    const uint32_t tlid = tape_decl_rev_lookup(rev_hash, ids, cur_t->tag);
                                    ok = tlid != UINT32_MAX;
                                    if (ok)
                                    {
                                        tag_slot_p1 = tape_decl_need_slot(rec, tlid, &need_count) + 1u;
                                    }
                                }
                                if (ok)
                                {
                                    rec->tag_complete_bases[tc_count] = tb;
                                    rec->tag_completes[tc_count] = (TapeDeclTagComplete){
                                        .ext_idx = eidx_t,
                                        .size = cur_t->size,
                                        .align = cur_t->align,
                                        .rel_first = cur_t->count != 0u ? cur_t->first - rec->member_start : 0u,
                                        .count = cur_t->count,
                                        .tag_slot_p1 = tag_slot_p1,
                                        .kind = cur_t->kind,
                                        .flags = cur_t->flags,
                                        .abi = cur_t->abi,
                                        .cls = cc->type_classes[tb],
                                        .qualified = cur_t->qualified,
                                        .marks = cur_t->marks,
                                        .vector_state = cur_t->vector_state,
                                    };
                                    tc_count += 1u;
                                }
                            }
                        }
                    }
                }
                if (ok && pb.kind != TAPE_VALUE_NONE)
                {
                    // Pre-existing binding: unchanged TYPEDEF / IMM / BUILTIN, or unchanged GLOBAL / GLOBAL_GOT / TLS.
                    const bool is_glob = pb.kind == TAPE_VALUE_GLOBAL || pb.kind == TAPE_VALUE_GLOBAL_GOT || pb.kind == TAPE_VALUE_TLS;
                    ok = memcmp(&pb, &nb, sizeof(TapeValue)) == 0 && ng == pg &&
                         (pb.kind == TAPE_VALUE_TYPEDEF || pb.kind == TAPE_VALUE_IMM || pb.kind == TAPE_VALUE_BUILTIN || is_glob);
                    if (ok && is_glob)
                    {
                        const uint32_t cur_sf = (uint32_t)obj->syms[pb.sym].flags | ((uint32_t)obj->syms[pb.sym].extra_flags << 8);
                        const uint32_t vis_mask = (uint32_t)BUSTER_TAPE_SYM_HIDDEN | ((uint32_t)(BUSTER_TAPE_SYM_PROTECTED | BUSTER_TAPE_SYM_VISIBLE) << 8);
                        const uint32_t keep_mask = ~((uint32_t)BUSTER_TAPE_SYM_REFERENCED | vis_mask);
                        ok = pb.sym < rec->sym_start && pb.disp == 0 && pg == pb.sym &&
                             obj->syms[pb.sym].type == rec->pre_sym_type[i] &&
                             obj->sym_calls[pb.sym] == rec->pre_sym_calls[i] &&
                             (cur_sf & keep_mask) == (rec->pre_sym_flags[i] & keep_mask) &&
                             ext_glob_count < BUSTER_TAPE_DECL_EXT_MAX;
                        if (ok)
                        {
                            const uint32_t slot = tape_decl_need_slot(rec, i, &need_count);
                            const uint8_t marked_ref = (uint8_t)(((obj->syms[pb.sym].flags & BUSTER_TAPE_SYM_REFERENCED) != 0u) &&
                                                                 ((rec->pre_sym_flags[i] & BUSTER_TAPE_SYM_REFERENCED) == 0u));
                            rec->ext_glob_syms[ext_glob_count] = pb.sym;
                            rec->ext_globs[ext_glob_count] = (TapeDeclExtGlobal){
                                .slot = slot,
                                .sym_flags = rec->pre_sym_flags[i] & ~BUSTER_TAPE_SYM_REFERENCED,
                                .post_sym_flags = cur_sf & ~BUSTER_TAPE_SYM_REFERENCED,
                                .val_type_sig = tape_decl_type_sig(cc, pb.type),
                                .sym_type_sig = tape_decl_type_sig(cc, rec->pre_sym_type[i]),
                                .val_kind = pb.kind,
                                .val_flags = pb.flags,
                                .sym_calls = rec->pre_sym_calls[i],
                                .mark_referenced = marked_ref,
                            };
                            ext_glob_count += 1u;
                        }
                    }
                    else if (ok && pb.kind == TAPE_VALUE_TYPEDEF)
                    {
                        const uint32_t tb = pb.type >> BUSTER_TAPE_TYPE_SHIFT;
                        ok = ext_type_count < BUSTER_TAPE_DECL_EXT_MAX;
                        if (ok)
                        {
                            const uint32_t slot = tape_decl_need_slot(rec, i, &need_count);
                            const TapeType* const tt = cc->types + tb;
                            rec->ext_type_bases[ext_type_count] = tb;
                            rec->ext_types[ext_type_count] = (TapeDeclExtType){
                                .slot = slot,
                                .size = tt->size,
                                .align = tt->align,
                                .type_deco = pb.type & BUSTER_TAPE_TYPE_DECORATION,
                                .layout_hash = nfn != 0u ? tape_decl_record_layout_hash(cc, tt) : 0u,
                                .is_tag = 0u,
                                .kind = tt->kind,
                                .flags = tt->flags,
                                .abi = tt->abi,
                                .cls = cc->type_classes[tb],
                                .qualified = tt->qualified,
                                .marks = tt->marks,
                                .vector_state = tt->vector_state,
                            };
                            ext_type_count += 1u;
                        }
                    }
                }
            }
            // Also record pre-existing IMM enumerator values (after ext_types is populated so their enum type encodes).
            for (uint32_t i = 0; ok && i < icount; i += 1u)
            {
                const TapeValue pb = pre_b[i];
                if (pb.kind == TAPE_VALUE_IMM)
                {
                    const uint32_t tref = tape_decl_encode_type(rec, ext_type_count, cc->type_count, cc->enum_type_count, pb.type);
                    ok = tref != UINT32_MAX && ext_val_count < BUSTER_TAPE_DECL_EXT_MAX;
                    if (ok)
                    {
                        const uint32_t slot = tape_decl_need_slot(rec, i, &need_count);
                        rec->ext_vals[ext_val_count] = (TapeDeclExtVal){
                            .slot = slot,
                            .type_ref = tref,
                            .imm = pb.imm,
                            .flags = pb.flags,
                        };
                        ext_val_count += 1u;
                    }
                }
            }
            // Pass 2: Collect new binding/tag/global writes.
            for (uint32_t i = 0; ok && i < icount; i += 1u)
            {
                const uint32_t id = ids[i];
                if (pre_b[i].kind == TAPE_VALUE_NONE && cc->bindings[id].kind != TAPE_VALUE_NONE)
                {
                    const TapeValue nb = cc->bindings[id];
                    const bool has_sym = nb.kind == TAPE_VALUE_GLOBAL || nb.kind == TAPE_VALUE_GLOBAL_GOT || nb.kind == TAPE_VALUE_TLS;
                    const bool allowed_k = nb.kind == TAPE_VALUE_TYPEDEF || nb.kind == TAPE_VALUE_IMM || nb.kind == TAPE_VALUE_BUILTIN || has_sym;
                    const uint32_t tref = allowed_k ? tape_decl_encode_type(rec, ext_type_count, cc->type_count, cc->enum_type_count, nb.type) : UINT32_MAX;
                    ok = allowed_k && tref != UINT32_MAX && (!has_sym || (nb.sym >= rec->sym_start && nb.sym < obj->sym_count)) &&
                         bw_count < BUSTER_TAPE_DECL_WRITES_MAX;
                    if (ok)
                    {
                        const uint32_t slot = tape_decl_need_slot(rec, i, &need_count);
                        rec->binding_writes[bw_count] = (TapeDeclBinding){
                            .slot = slot,
                            .type_ref = tref,
                            .rel_sym = has_sym ? nb.sym - rec->sym_start : nb.sym,
                            .disp = nb.disp,
                            .imm = nb.imm,
                            .kind = nb.kind,
                            .flags = nb.flags,
                            .reg = nb.reg,
                            .index = nb.index,
                        };
                        bw_count += 1u;
                    }
                }
                if (ok && rec->pre_tags[i] == 0u && cc->tags[id] != 0u)
                {
                    const uint32_t tref = tape_decl_encode_type(rec, ext_type_count, cc->type_count, cc->enum_type_count, cc->tags[id]);
                    ok = tref != UINT32_MAX && tw_count < BUSTER_TAPE_DECL_WRITES_MAX;
                    if (ok)
                    {
                        const uint32_t slot = tape_decl_need_slot(rec, i, &need_count);
                        rec->tag_writes[tw_count] = (TapeDeclTag){
                            .slot = slot,
                            .type_ref = tref,
                            .tag_mark = cc->tag_marks[id],
                        };
                        tw_count += 1u;
                    }
                }
                if (ok && rec->pre_globals[i] == 0u && cc->globals[id] != 0u)
                {
                    ok = cc->globals[id] >= rec->sym_start && cc->globals[id] < obj->sym_count && gw_count < BUSTER_TAPE_DECL_WRITES_MAX;
                    if (ok)
                    {
                        const uint32_t slot = tape_decl_need_slot(rec, i, &need_count);
                        rec->global_writes[gw_count] = (TapeDeclGlobal){
                            .slot = slot,
                            .rel_sym = cc->globals[id] - rec->sym_start,
                        };
                        gw_count += 1u;
                    }
                }
            }
            // Pass 3: Collect newly inserted member_buckets entries for records created by this slice.
            uint32_t bucket_entry_count = 0u;
            if (ok && nm != 0u && cc->member_slot_count != 0u)
            {
                const uint32_t nmask = cc->member_bucket_mask + 1u;
                for (uint32_t b = 0; ok && b < nmask; b += 1u)
                {
                    const TapeMemberBucket* const bk = cc->member_buckets + b;
                    for (uint32_t w = 0; ok && w < 4u; w += 1u)
                    {
                        const uint64_t key = bk->keys[w];
                        if (key != 0u)
                        {
                            const uint32_t rec_idx = (uint32_t)key;
                            uint32_t rec_rel = UINT32_MAX;
                            if (rec_idx >= rec->type_start)
                            {
                                rec_rel = rec_idx - rec->type_start;
                            }
                            else
                            {
                                for (uint32_t tc = 0u; tc < tc_count; tc += 1u)
                                {
                                    if (rec->tag_complete_bases[tc] == rec_idx)
                                    {
                                        rec_rel = 0x80000000u | rec->tag_completes[tc].ext_idx;
                                        break;
                                    }
                                }
                            }
                            if (rec_rel != UINT32_MAX)
                            {
                                const uint32_t mname = (uint32_t)(key >> 32);
                                const uint32_t mlid = tape_decl_rev_lookup(rev_hash, ids, mname);
                                const uint64_t bval = bk->vals[w];
                                const uint32_t tref = mlid != UINT32_MAX ? tape_decl_encode_type(rec, ext_type_count, cc->type_count, cc->enum_type_count, (uint32_t)bval) : UINT32_MAX;
                                ok = mlid != UINT32_MAX && tref != UINT32_MAX && bucket_entry_count < BUSTER_TAPE_DECL_MEMBERS_MAX;
                                if (ok)
                                {
                                    rec->bucket_entries[bucket_entry_count] = (TapeDeclBucketEntry){
                                        .rec_rel = rec_rel,
                                        .slot = tape_decl_need_slot(rec, mlid, &need_count),
                                        .type_ref = tref,
                                        .offset = (uint32_t)(bval >> 32),
                                        .member_index = cc->member_indexes[(uint64_t)b * 4u + w],
                                    };
                                    bucket_entry_count += 1u;
                                }
                            }
                        }
                    }
                }
            }
            // Pass 4: Collect newly inserted format_syms entries.
            uint32_t fmt_found = 0u;
            if (ok && nfmt != 0u)
            {
                for (uint32_t f = 0; ok && f < BUSTER_TAPE_CALL_TABLE; f += 1u)
                {
                    const uint32_t fsym = cc->format_syms[f];
                    if (fsym != 0u && fsym >= rec->sym_start && fsym < obj->sym_count)
                    {
                        ok = fmt_found < 256u;
                        if (ok)
                        {
                            rec->formats[fmt_found] = (TapeDeclFormat){
                                .rel_sym = fsym - rec->sym_start,
                                .mark = cc->format_marks[f],
                                .nonnull = cc->format_nonnull[f],
                            };
                            fmt_found += 1u;
                        }
                    }
                }
                ok = ok && fmt_found == nfmt;
            }
            // Pass 5: Allocate and pack blob arrays, relocating types, enums, members, params, and syms.
            if (ok && cache->blob_used + 4096u < cache->blob_cap)
            {
                const uint64_t blob_base = (cache->blob_used + 63u) & ~UINT64_C(63);
                uint8_t* const blob = cache->blob_pool + blob_base;
                const uint32_t blob_cap = (uint32_t)((cache->blob_cap - blob_base) < UINT32_MAX ? (cache->blob_cap - blob_base) : UINT32_MAX);
                uint32_t boff = 0u;

                const uint32_t types_off = nt != 0u ? tape_snap_push(blob, &boff, blob_cap, cc->types + rec->type_start, nt * (uint32_t)sizeof(TapeType), 8u) : 0u;
                const uint32_t type_classes_off = nt != 0u ? tape_snap_push(blob, &boff, blob_cap, cc->type_classes + rec->type_start, nt, 8u) : 0u;
                const uint32_t enum_types_off = net != 0u ? tape_snap_push(blob, &boff, blob_cap, cc->types + BUSTER_TAPE_ENUM_FIRST + rec->enum_type_start, net * (uint32_t)sizeof(TapeType), 8u) : 0u;
                const uint32_t enum_type_classes_off = net != 0u ? tape_snap_push(blob, &boff, blob_cap, cc->type_classes + BUSTER_TAPE_ENUM_FIRST + rec->enum_type_start, net, 8u) : 0u;
                const uint32_t enum_values_off = nev != 0u && cc->enum_values != NULL ? tape_snap_push(blob, &boff, blob_cap, cc->enum_values + rec->enum_val_start, nev * 8u, 8u) : 0u;
                const uint32_t members_off = nm != 0u ? tape_snap_push(blob, &boff, blob_cap, cc->members + rec->member_start, nm * (uint32_t)sizeof(TapeMember), 8u) : 0u;
                const uint32_t params_off = np != 0u ? tape_snap_push(blob, &boff, blob_cap, cc->params + rec->param_start, np * 4u, 8u) : 0u;
                const uint32_t syms_off = ns != 0u ? tape_snap_push(blob, &boff, blob_cap, obj->syms + rec->sym_start, ns * (uint32_t)sizeof(TapeObjSym), 8u) : 0u;
                const uint32_t sym_calls_off = ns != 0u ? tape_snap_push(blob, &boff, blob_cap, obj->sym_calls + rec->sym_start, ns, 8u) : 0u;
                const uint32_t obj_names_off = non != 0u ? tape_snap_push(blob, &boff, blob_cap, obj->names + rec->obj_names_start, non, 8u) : 0u;
                ok = types_off != UINT32_MAX && type_classes_off != UINT32_MAX && enum_types_off != UINT32_MAX &&
                     enum_type_classes_off != UINT32_MAX && enum_values_off != UINT32_MAX && members_off != UINT32_MAX &&
                     params_off != UINT32_MAX && syms_off != UINT32_MAX && sym_calls_off != UINT32_MAX && obj_names_off != UINT32_MAX;

                // Encode types[].
                if (ok && nt != 0u)
                {
                    TapeType* const tout = (TapeType*)(blob + types_off);
                    for (uint32_t i = 0; ok && i < nt; i += 1u)
                    {
                        TapeType* const t = tout + i;
                        if (t->marks != 0u || t->kind == TAPE_TYPE_VECTOR)
                        {
                            ok = false;
                        }
                        else if (t->kind == TAPE_TYPE_STRUCT || t->kind == TAPE_TYPE_UNION)
                        {
                            if (t->count != 0u)
                            {
                                ok = t->first >= rec->member_start;
                                t->first -= rec->member_start;
                            }
                            if (ok && t->tag != 0u)
                            {
                                const uint32_t orig_tag = t->tag;
                                const uint32_t tlid = tape_decl_rev_lookup(rev_hash, ids, orig_tag);
                                ok = tlid != UINT32_MAX;
                                if (ok)
                                {
                                    const uint32_t tslot = tape_decl_need_slot(rec, tlid, &need_count);
                                    t->tag = tslot + 1u;
                                    if (nfn != 0u && rec->pre_tags[tlid] == 0u && cc->tags[orig_tag] == 0u)
                                    {
                                        ok = no_tag_count < BUSTER_TAPE_DECL_EXT_MAX;
                                        if (ok)
                                        {
                                            rec->no_tag_slots[no_tag_count] = tslot;
                                            no_tag_count += 1u;
                                        }
                                    }
                                }
                            }
                        }
                        else if (t->kind == TAPE_TYPE_ARRAY || t->kind == TAPE_TYPE_BITFIELD)
                        {
                            const uint32_t iref = tape_decl_encode_type(rec, ext_type_count, cc->type_count, cc->enum_type_count, t->inner);
                            ok = iref != UINT32_MAX;
                            t->inner = iref;
                        }
                        else if (t->kind == TAPE_TYPE_FUNCTION)
                        {
                            const uint32_t rref = tape_decl_encode_type(rec, ext_type_count, cc->type_count, cc->enum_type_count, t->inner);
                            ok = rref != UINT32_MAX && (t->count == 0u || t->first >= rec->param_start);
                            t->inner = rref;
                            if (t->count != 0u)
                            {
                                t->first -= rec->param_start;
                            }
                        }
                    }
                }
                // Encode enum_types[].
                if (ok && net != 0u)
                {
                    TapeType* const eout = (TapeType*)(blob + enum_types_off);
                    for (uint32_t i = 0; ok && i < net; i += 1u)
                    {
                        TapeType* const t = eout + i;
                        const uint32_t orig_idx = BUSTER_TAPE_ENUM_FIRST + rec->enum_type_start + i;
                        const uint32_t iref = tape_decl_encode_type(rec, ext_type_count, cc->type_count, cc->enum_type_count, t->inner);
                        ok = iref != UINT32_MAX && t->count >= BUSTER_TAPE_ENUM_FIRST + rec->enum_type_start &&
                             t->count < BUSTER_TAPE_ENUM_FIRST + cc->enum_type_count;
                        if (ok)
                        {
                            const bool is_enumerators = t->count == orig_idx;
                            t->inner = iref;
                            t->count = t->count - (BUSTER_TAPE_ENUM_FIRST + rec->enum_type_start);
                            if (is_enumerators)
                            {
                                ok = t->first >= rec->enum_val_start;
                                t->first -= rec->enum_val_start;
                            }
                            if (ok && t->tag != 0u)
                            {
                                const uint32_t orig_tag = t->tag;
                                const uint32_t tlid = tape_decl_rev_lookup(rev_hash, ids, orig_tag);
                                ok = tlid != UINT32_MAX;
                                if (ok)
                                {
                                    const uint32_t tslot = tape_decl_need_slot(rec, tlid, &need_count);
                                    t->tag = tslot + 1u;
                                    if (nfn != 0u && rec->pre_tags[tlid] == 0u && cc->tags[orig_tag] == 0u)
                                    {
                                        ok = no_tag_count < BUSTER_TAPE_DECL_EXT_MAX;
                                        if (ok)
                                        {
                                            rec->no_tag_slots[no_tag_count] = tslot;
                                            no_tag_count += 1u;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                // Encode members[].
                if (ok && nm != 0u)
                {
                    TapeMember* const mout = (TapeMember*)(blob + members_off);
                    for (uint32_t i = 0; ok && i < nm; i += 1u)
                    {
                        const uint32_t tref = tape_decl_encode_type(rec, ext_type_count, cc->type_count, cc->enum_type_count, mout[i].type);
                        ok = tref != UINT32_MAX;
                        mout[i].type = tref;
                        if (ok && mout[i].name != 0u)
                        {
                            const uint32_t mlid = tape_decl_rev_lookup(rev_hash, ids, mout[i].name);
                            ok = mlid != UINT32_MAX;
                            if (ok)
                            {
                                mout[i].name = tape_decl_need_slot(rec, mlid, &need_count) + 1u;
                            }
                        }
                    }
                }
                // Encode params[].
                if (ok && np != 0u)
                {
                    uint32_t* const pout = (uint32_t*)(blob + params_off);
                    for (uint32_t i = 0; ok && i < np; i += 1u)
                    {
                        const uint32_t tref = tape_decl_encode_type(rec, ext_type_count, cc->type_count, cc->enum_type_count, pout[i]);
                        ok = tref != UINT32_MAX;
                        pout[i] = tref;
                    }
                }
                // Encode syms[].
                if (ok && ns != 0u)
                {
                    TapeObjSym* const sout = (TapeObjSym*)(blob + syms_off);
                    for (uint32_t i = 0; ok && i < ns; i += 1u)
                    {
                        TapeObjSym* const s = sout + i;
                        const uint32_t tref = tape_decl_encode_type(rec, ext_type_count, cc->type_count, cc->enum_type_count, s->type);
                        if (s->section == TAPE_SECTION_TEXT)
                        {
                            ok = nfn != 0u && tref != UINT32_MAX && s->value >= first_fn_start && s->value <= cur_text;
                            s->value -= first_fn_start;
                        }
                        else if (s->section == TAPE_SECTION_RODATA)
                        {
                            ok = ro_len != 0u && tref != UINT32_MAX && s->value >= ro_start && s->value <= ro_cur;
                            s->value -= ro_start;
                        }
                        else
                        {
                            ok = s->section == TAPE_SECTION_UNDEFINED && tref != UINT32_MAX;
                        }
                        s->type = tref;
                        if (ok && s->ident != 0u)
                        {
                            const uint32_t slid = tape_decl_rev_lookup(rev_hash, ids, s->ident);
                            ok = slid != UINT32_MAX;
                            if (ok)
                            {
                                s->ident = tape_decl_need_slot(rec, slid, &need_count) + 1u;
                            }
                        }
                        if (ok && s->name != 0u)
                        {
                            ok = s->name >= rec->obj_names_start;
                            s->name -= rec->obj_names_start;
                        }
                    }
                }
                // Encode text relocs when compiled functions were captured.
                if (ok && nrel != 0u)
                {
                    const TapeReloc* const rels = obj->relocs[TAPE_SECTION_TEXT] + rec->reloc_start[TAPE_SECTION_TEXT];
                    for (uint32_t i = 0; ok && i < nrel; i += 1u)
                    {
                        const TapeReloc* const r = rels + i;
                        ok = r->offset >= first_fn_start && r->offset <= cur_text;
                        uint32_t target = UINT32_MAX;
                        int64_t addend = r->addend;
                        if (ok)
                        {
                            if (r->sym >= rec->sym_start && r->sym < obj->sym_count)
                            {
                                target = r->sym - rec->sym_start;
                            }
                            else if (r->sym == obj->section_syms[TAPE_SECTION_TEXT])
                            {
                                target = 0x80000000u | TAPE_SECTION_TEXT;
                                addend -= (int64_t)first_fn_start;
                            }
                            else if (r->sym == obj->section_syms[TAPE_SECTION_RODATA] && ro_len != 0u)
                            {
                                target = 0x80000000u | TAPE_SECTION_RODATA;
                                addend -= (int64_t)ro_start;
                            }
                            else
                            {
                                for (uint32_t g = 0u; g < ext_glob_count; g += 1u)
                                {
                                    if (rec->ext_glob_syms[g] == r->sym)
                                    {
                                        target = 0x40000000u | g;
                                        break;
                                    }
                                }
                            }
                            ok = target != UINT32_MAX;
                        }
                        if (ok)
                        {
                            rec->text_relocs[i] = (TapeDeclTextReloc){
                                .rel_offset = (uint32_t)(r->offset - first_fn_start),
                                .target = target,
                                .addend = addend,
                                .type = r->type,
                            };
                        }
                    }
                }
                // Push remaining metadata arrays now that need_count is finalized.
                const uint32_t need_lids_off = ok && need_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->need_lids, need_count * 4u, 4u) : 0u;
                const uint32_t ext_types_off = ok && ext_type_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->ext_types, ext_type_count * (uint32_t)sizeof(TapeDeclExtType), 8u) : 0u;
                const uint32_t ext_vals_off = ok && ext_val_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->ext_vals, ext_val_count * (uint32_t)sizeof(TapeDeclExtVal), 8u) : 0u;
                const uint32_t ext_globs_off = ok && ext_glob_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->ext_globs, ext_glob_count * (uint32_t)sizeof(TapeDeclExtGlobal), 8u) : 0u;
                const uint32_t bucket_entries_off = ok && bucket_entry_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->bucket_entries, bucket_entry_count * (uint32_t)sizeof(TapeDeclBucketEntry), 8u) : 0u;
                const uint32_t formats_off = ok && nfmt != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->formats, nfmt * (uint32_t)sizeof(TapeDeclFormat), 8u) : 0u;
                const uint32_t bindings_off = ok && bw_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->binding_writes, bw_count * (uint32_t)sizeof(TapeDeclBinding), 8u) : 0u;
                const uint32_t tags_off = ok && tw_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->tag_writes, tw_count * (uint32_t)sizeof(TapeDeclTag), 8u) : 0u;
                const uint32_t globals_off = ok && gw_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->global_writes, gw_count * (uint32_t)sizeof(TapeDeclGlobal), 8u) : 0u;
                const uint32_t tag_completes_off = ok && tc_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->tag_completes, tc_count * (uint32_t)sizeof(TapeDeclTagComplete), 8u) : 0u;
                const uint32_t functions_off = ok && nfn != 0u ? tape_snap_push(blob, &boff, blob_cap, obj->functions + rec->func_start, nfn * (uint32_t)sizeof(TapeFunctionRange), 8u) : 0u;
                const uint32_t returns_off = ok && nret != 0u ? tape_snap_push(blob, &boff, blob_cap, obj->returns + rec->return_start, nret * (uint32_t)sizeof(uint64_t), 8u) : 0u;
                const uint32_t text_off = ok && text_len != 0u ? tape_snap_push(blob, &boff, blob_cap, cc->text + first_fn_start, text_len, 16u) : 0u;
                const uint32_t text_relocs_off = ok && nrel != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->text_relocs, nrel * (uint32_t)sizeof(TapeDeclTextReloc), 8u) : 0u;
                const uint32_t rodata_off = ok && ro_len != 0u ? tape_snap_push(blob, &boff, blob_cap, obj->sections[TAPE_SECTION_RODATA].bytes + ro_start, ro_len, 16u) : 0u;
                const uint32_t no_tag_slots_off = ok && no_tag_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->no_tag_slots, no_tag_count * 4u, 4u) : 0u;
                ok = ok && need_lids_off != UINT32_MAX && ext_types_off != UINT32_MAX && ext_vals_off != UINT32_MAX &&
                     ext_globs_off != UINT32_MAX && bucket_entries_off != UINT32_MAX && formats_off != UINT32_MAX &&
                     bindings_off != UINT32_MAX && tags_off != UINT32_MAX && globals_off != UINT32_MAX &&
                     tag_completes_off != UINT32_MAX && functions_off != UINT32_MAX && returns_off != UINT32_MAX && text_off != UINT32_MAX &&
                     text_relocs_off != UINT32_MAX && rodata_off != UINT32_MAX && no_tag_slots_off != UINT32_MAX;
                if (ok && nfn != 0u)
                {
                    TapeFunctionRange* const fout = (TapeFunctionRange*)(blob + functions_off);
                    for (uint32_t i = 0; i < nfn; i += 1u)
                    {
                        fout[i].start -= first_fn_start;
                        fout[i].returns -= rec->return_start;
                    }
                    if (nret != 0u)
                    {
                        uint64_t* const rout = (uint64_t*)(blob + returns_off);
                        for (uint32_t i = 0; i < nret; i += 1u)
                        {
                            rout[i] = (uint64_t)((uint32_t)rout[i] - first_fn_start) | (rout[i] & UINT64_C(0xffffffff00000000));
                        }
                    }
                }

                // Build direct permanent-ID Layer 6 replay tables (#4638).
                TapeHeaderIdent* const eidents = (TapeHeaderIdent*)(cache->blob_pool + e->blob_offset + e->idents_off);
                uint32_t td_check_count = 0u;
                if (ok)
                {
                    for (uint32_t k = 0; k < need_count; k += 1u)
                    {
                        const uint32_t lid = rec->need_lids[k];
                        eidents[lid].flags |= BUSTER_HIDENT_DECL_NEED;
                        rec->need_perm_ids[k] = eidents[lid].perm_id;
                    }
                    for (uint32_t k = 0; k < ext_type_count; k += 1u)
                    {
                        if (rec->ext_types[k].is_tag == 0u)
                        {
                            eidents[rec->need_lids[rec->ext_types[k].slot]].flags |= BUSTER_HIDENT_EXT_TD;
                        }
                    }
                    for (uint32_t i = 0u; i < icount; i += 1u)
                    {
                        const uint8_t fl = eidents[i].flags;
                        if ((fl & BUSTER_HIDENT_TOKEN) != 0u && (fl & BUSTER_HIDENT_EXT_TD) == 0u)
                        {
                            rec->td_check_hashes[td_check_count] = eidents[i].name_hash;
                            rec->td_check_ids[td_check_count] = eidents[i].perm_id;
                            td_check_count += 1u;
                        }
                    }
                }
                const uint32_t need_ids_off = ok && need_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->need_perm_ids, need_count * 4u, 4u) : 0u;
                const uint32_t td_check_hashes_off = ok && td_check_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->td_check_hashes, td_check_count * 4u, 32u) : 0u;
                const uint32_t td_check_ids_off = ok && td_check_count != 0u ? tape_snap_push(blob, &boff, blob_cap, rec->td_check_ids, td_check_count * 4u, 4u) : 0u;
                ok = ok && need_ids_off != UINT32_MAX && td_check_hashes_off != UINT32_MAX && td_check_ids_off != UINT32_MAX;

                if (ok)
                {
                    cache->blob_used = blob_base + boff;
                    const uint32_t didx = cache->decl_count;
                    cache->decl_count = didx + 1u;
                    cache->decls[didx] = (TapeHeaderDecl){
                        .blob_offset = blob_base,
                        .entry_idx = rec->entry_idx,
                        .need_count = need_count,
                        .ext_type_count = ext_type_count,
                        .ext_val_count = ext_val_count,
                        .ext_glob_count = ext_glob_count,
                        .type_count = nt,
                        .enum_type_count = net,
                        .enum_value_count = nev,
                        .member_count = nm,
                        .bucket_entry_count = bucket_entry_count,
                        .param_count = np,
                        .sym_count = ns,
                        .obj_names_bytes = non,
                        .format_count = nfmt,
                        .binding_write_count = bw_count,
                        .tag_write_count = tw_count,
                        .global_write_count = gw_count,
                        .tag_complete_count = tc_count,
                        .func_count = nfn,
                        .return_count = nret,
                        .text_len = text_len,
                        .text_reloc_count = nrel,
                        .rodata_len = ro_len,
                        .no_tag_count = no_tag_count,
                        .fn_target_unit = cc->target_unit,
                        .text_align = obj->section_align[TAPE_SECTION_TEXT],
                        .rodata_align = obj->section_align[TAPE_SECTION_RODATA],
                        .need_lids_off = need_lids_off,
                        .ext_types_off = ext_types_off,
                        .ext_vals_off = ext_vals_off,
                        .ext_globs_off = ext_globs_off,
                        .types_off = types_off,
                        .type_classes_off = type_classes_off,
                        .enum_types_off = enum_types_off,
                        .enum_type_classes_off = enum_type_classes_off,
                        .enum_values_off = enum_values_off,
                        .members_off = members_off,
                        .bucket_entries_off = bucket_entries_off,
                        .params_off = params_off,
                        .syms_off = syms_off,
                        .sym_calls_off = sym_calls_off,
                        .obj_names_off = obj_names_off,
                        .formats_off = formats_off,
                        .bindings_off = bindings_off,
                        .tags_off = tags_off,
                        .globals_off = globals_off,
                        .tag_completes_off = tag_completes_off,
                        .functions_off = functions_off,
                        .returns_off = returns_off,
                        .text_off = text_off,
                        .text_relocs_off = text_relocs_off,
                        .rodata_off = rodata_off,
                        .no_tag_slots_off = no_tag_slots_off,
                        .td_check_count = td_check_count,
                        .need_ids_off = need_ids_off,
                        .td_check_hashes_off = td_check_hashes_off,
                        .td_check_ids_off = td_check_ids_off,
                        .declared_alignment = (uint8_t)(cc->declared_alignment != rec->decl_align_start),
                        .underaligned_members = (uint8_t)(cc->underaligned_members != rec->underaligned_start),
                        .packed_records = (uint8_t)(cc->packed_records != rec->packed_rec_start),
                        .symbol_hooks = (uint8_t)(cc->symbol_hooks & ~(uint32_t)rec->symbol_hooks_start),
                        .obj_tls = (uint8_t)(obj->tls != rec->obj_tls_start),
                        .fn_flags = tape_decl_fn_flags(cc),
                        .rodata_align_mod = (uint8_t)(ro_start & 15u),
                    };
                    e->decl_index = didx;
                    e->decl_state = BUSTER_TAPE_HDECL_READY;
                }
            }
            else
            {
                ok = false;
            }
        }
        if (!ok)
        {
            e->decl_state = BUSTER_TAPE_HDECL_DISABLED;
        }
    }
}

static __attribute__((noinline)) bool tape_cc_decl_try_replay(TapeCC* cc, uint32_t eidx)
{
    CTapeLaneCache* const cache = cc->lane_cache;
    // (Not in a unit with placed symbols, #4252: a definition the record holds may be of a symbol an earlier
    // declaration of this unit's placed.)
    bool ok = cache != NULL && eidx < cache->header_count &&
              cc->scope_depth == 0 && !cc->pending_function &&
              cc->pack == 0 && cc->visibility == 0 && !cc->nonnull &&
              cc->fp_depth == 0 && !cc->fp_used && !cc->visibility_used && cc->placed_count == 0;
    const TapeHeaderEntry* const e = ok ? cache->headers + eidx : NULL;
    const TapeHeaderDecl* const decl = ok && e->decl_state == BUSTER_TAPE_HDECL_READY ? cache->decls + e->decl_index : NULL;
    ok = decl != NULL;
    TapeCompiled* const obj = cc->compiled;
    if (ok)
    {
        ok = cc->type_count + decl->type_count < BUSTER_TAPE_ENUM_FIRST &&
             cc->enum_type_count + decl->enum_type_count <= BUSTER_TAPE_ENUM_TYPES &&
             cc->enum_value_count + decl->enum_value_count <= BUSTER_TAPE_ENUM_VALUES &&
             cc->member_count + decl->member_count <= BUSTER_TAPE_MEMBERS_MAX &&
             cc->param_count + decl->param_count <= BUSTER_TAPE_PARAMS_MAX &&
             obj->sym_count + decl->sym_count <= BUSTER_TAPE_SYMS_MAX &&
             obj->names_used + decl->obj_names_bytes < BUSTER_TAPE_NAMES_MAX &&
             cc->format_count + decl->format_count < BUSTER_TAPE_CALL_TABLE - 1u;
        if (ok && decl->func_count != 0u)
        {
            const uint32_t cur_text = (uint32_t)(cc->cp - cc->text);
            ok = !cc->target_calls && obj->patchable_offset == 0u && obj->entry_bytes == 0u &&
                 cc->stack_protector == 0u && !cc->stack_clash &&
                 cc->target_unit == decl->fn_target_unit &&
                 tape_decl_fn_flags(cc) == decl->fn_flags &&
                 obj->function_count + decl->func_count <= obj->function_capacity &&
                 obj->return_count + decl->return_count <= obj->return_capacity &&
                 (uint64_t)cur_text + 16u + decl->text_len + 256u <= obj->sections[TAPE_SECTION_TEXT].capacity &&
                 obj->reloc_counts[TAPE_SECTION_TEXT] + decl->text_reloc_count <= obj->reloc_capacity;
        }
        if (ok && decl->rodata_len != 0u)
        {
            const uint64_t ro_used = obj->sections[TAPE_SECTION_RODATA].used;
            ok = (ro_used & 15u) == decl->rodata_align_mod &&
                 ro_used + decl->rodata_len <= obj->sections[TAPE_SECTION_RODATA].capacity;
        }
    }
    uint32_t ext_bases[BUSTER_TAPE_DECL_EXT_MAX];
    uint32_t ext_syms[BUSTER_TAPE_DECL_EXT_MAX];
    const uint8_t* const dblob = ok ? cache->blob_pool + decl->blob_offset : NULL;
    const uint32_t* const ids = ok && decl->need_count != 0u ? (const uint32_t*)(dblob + decl->need_ids_off) : NULL;
    // 1. Validate external types (typedefs & tags).
    if (ok && decl->ext_type_count != 0u)
    {
        const TapeDeclExtType* const ets = (const TapeDeclExtType*)(dblob + decl->ext_types_off);
        for (uint32_t i = 0; ok && i < decl->ext_type_count; i += 1u)
        {
            const TapeDeclExtType* const et = ets + i;
            const uint32_t id = ids[et->slot];
            uint32_t th = 0u;
            if (et->is_tag != 0u)
            {
                th = cc->tags[id];
                ok = th != 0u && (th & BUSTER_TAPE_TYPE_DECORATION) == et->type_deco;
            }
            else
            {
                const TapeValue* const b = cc->bindings + id;
                th = b->type;
                ok = b->kind == TAPE_VALUE_TYPEDEF && (th & BUSTER_TAPE_TYPE_DECORATION) == et->type_deco;
            }
            if (ok)
            {
                const uint32_t base = th >> BUSTER_TAPE_TYPE_SHIFT;
                const TapeType* const tt = cc->types + base;
                ok = tt->kind == et->kind && tt->flags == et->flags && tt->abi == et->abi &&
                     tt->size == et->size && tt->align == et->align && tt->qualified == et->qualified &&
                     tt->marks == et->marks && tt->vector_state == et->vector_state &&
                     cc->type_classes[base] == et->cls &&
                     (et->layout_hash == 0u || tape_decl_record_layout_hash(cc, tt) == et->layout_hash);
                ext_bases[i] = base;
            }
        }
    }
    // 2. Validate external enum/constant values and pre-existing globals.
    if (ok && decl->ext_val_count != 0u)
    {
        const TapeDeclExtVal* const evs = (const TapeDeclExtVal*)(dblob + decl->ext_vals_off);
        for (uint32_t i = 0; ok && i < decl->ext_val_count; i += 1u)
        {
            const TapeValue* const b = cc->bindings + ids[evs[i].slot];
            const uint32_t want_t = tape_decl_reloc_type(evs[i].type_ref, cc->type_count, cc->enum_type_count, ext_bases);
            ok = b->kind == TAPE_VALUE_IMM && b->imm == evs[i].imm && b->flags == evs[i].flags && b->type == want_t;
        }
    }
    const TapeDeclExtGlobal* const egs = ok && decl->ext_glob_count != 0u ? (const TapeDeclExtGlobal*)(dblob + decl->ext_globs_off) : NULL;
    for (uint32_t i = 0; ok && i < decl->ext_glob_count; i += 1u)
    {
        const TapeDeclExtGlobal* const eg = egs + i;
        const uint32_t id = ids[eg->slot];
        const TapeValue* const b = cc->bindings + id;
        const uint32_t gsym = cc->globals[id];
        const uint32_t cur_sf = (uint32_t)obj->syms[gsym].flags | ((uint32_t)obj->syms[gsym].extra_flags << 8);
        ok = b->kind == eg->val_kind && b->flags == eg->val_flags && b->disp == 0 &&
             gsym == b->sym && gsym < obj->sym_count &&
             (cur_sf & ~BUSTER_TAPE_SYM_REFERENCED) == eg->sym_flags &&
             obj->sym_calls[gsym] == eg->sym_calls &&
             tape_decl_type_sig(cc, b->type) == eg->val_type_sig &&
             tape_decl_type_sig(cc, obj->syms[gsym].type) == eg->sym_type_sig;
        ext_syms[i] = gsym;
    }
    // 3. Validate no collisions on written bindings, tags, globals, or body-local tags.
    const TapeDeclBinding* const bws = ok && decl->binding_write_count != 0u ? (const TapeDeclBinding*)(dblob + decl->bindings_off) : NULL;
    const TapeDeclTag* const tws = ok && decl->tag_write_count != 0u ? (const TapeDeclTag*)(dblob + decl->tags_off) : NULL;
    const TapeDeclGlobal* const gws = ok && decl->global_write_count != 0u ? (const TapeDeclGlobal*)(dblob + decl->globals_off) : NULL;
    for (uint32_t i = 0; ok && i < decl->binding_write_count; i += 1u)
    {
        const TapeValue* const cur_b = cc->bindings + ids[bws[i].slot];
        ok = cur_b->kind == TAPE_VALUE_NONE || (bws[i].kind == TAPE_VALUE_BUILTIN && cur_b->kind == TAPE_VALUE_BUILTIN && cur_b->imm == bws[i].imm);
    }
    for (uint32_t i = 0; ok && i < decl->tag_write_count; i += 1u)
    {
        ok = cc->tags[ids[tws[i].slot]] == 0u;
    }
    for (uint32_t i = 0; ok && i < decl->global_write_count; i += 1u)
    {
        ok = cc->globals[ids[gws[i].slot]] == 0u;
    }
    if (ok && decl->no_tag_count != 0u)
    {
        const uint32_t* const nts = (const uint32_t*)(dblob + decl->no_tag_slots_off);
        for (uint32_t i = 0; ok && i < decl->no_tag_count; i += 1u)
        {
            ok = cc->tags[ids[nts[i]]] == 0u;
        }
    }
    // 4. L1D 8-wide branch-free typedef bloom check using direct permanent lane IDs (#4638).
    if (ok && decl->td_check_count != 0u)
    {
        const uint32_t* const th = (const uint32_t*)(dblob + decl->td_check_hashes_off);
        const uint32_t* const tids = (const uint32_t*)(dblob + decl->td_check_ids_off);
        const uint32_t tcnt = decl->td_check_count;
        const uint64_t* const td_bloom = cc->typedef_bloom;
        uint32_t k = 0u;
        for (; ok && k + 8u <= tcnt; k += 8u)
        {
            uint32_t m = 0u;
#pragma clang loop unroll(disable) vectorize(disable)
            for (uint32_t i = 0; i < 8u; i += 1u)
            {
                const uint32_t h = th[k + i];
                const uint32_t b0 = h & 4095u;
                const uint32_t b1 = (h >> 12) & 4095u;
                m |= (uint32_t)(((td_bloom[b0 >> 6] >> (b0 & 63u)) & (td_bloom[b1 >> 6] >> (b1 & 63u))) & 1u) << i;
            }
            while (ok && m != 0u)
            {
                const uint32_t idx = k + (uint32_t)_tzcnt_u32(m);
                if (cc->bindings[tids[idx]].kind == TAPE_VALUE_TYPEDEF)
                {
                    ok = false;
                }
                m = _blsr_u32(m);
            }
        }
        for (; ok && k < tcnt; k += 1u)
        {
            const uint32_t h = th[k];
            const uint32_t b0 = h & 4095u;
            const uint32_t b1 = (h >> 12) & 4095u;
            if ((((td_bloom[b0 >> 6] >> (b0 & 63u)) & (td_bloom[b1 >> 6] >> (b1 & 63u))) & 1u) != 0u &&
                cc->bindings[tids[k]].kind == TAPE_VALUE_TYPEDEF)
            {
                ok = false;
            }
        }
    }
    // 5. Verified 100% sound — apply declaration delta directly to TapeCC & TapeCompiled!
    if (ok)
    {
        const uint32_t base_type = cc->type_count;
        const uint32_t base_enum = cc->enum_type_count;
        const uint32_t base_eval = cc->enum_value_count;
        const uint32_t base_member = cc->member_count;
        const uint32_t base_param = cc->param_count;
        const uint32_t base_sym = obj->sym_count;
        const uint32_t base_oname = obj->names_used;
        uint32_t base_text = 0u;
        const uint32_t base_rodata = (uint32_t)obj->sections[TAPE_SECTION_RODATA].used;

        if (decl->rodata_len != 0u)
        {
            memcpy(obj->sections[TAPE_SECTION_RODATA].bytes + base_rodata, dblob + decl->rodata_off, decl->rodata_len);
            obj->sections[TAPE_SECTION_RODATA].used = (uint64_t)base_rodata + decl->rodata_len;
            if (decl->rodata_align > obj->section_align[TAPE_SECTION_RODATA])
            {
                obj->section_align[TAPE_SECTION_RODATA] = decl->rodata_align;
            }
        }
        if (decl->func_count != 0u)
        {
            uint8_t* const at = cc->cp;
            memset(at, 0xcc, 16);
            cc->cp = at + ((0u - (uint32_t)(at - cc->text)) & 15u);
            base_text = (uint32_t)(cc->cp - cc->text);
            if (decl->text_len != 0u)
            {
                memcpy(cc->cp, dblob + decl->text_off, decl->text_len);
                cc->cp += decl->text_len;
            }
            if (decl->text_align > obj->section_align[TAPE_SECTION_TEXT])
            {
                obj->section_align[TAPE_SECTION_TEXT] = decl->text_align;
            }
            const uint32_t base_ret = obj->return_count;
            TapeFunctionRange* const dst_f = obj->functions + obj->function_count;
            memcpy(dst_f, dblob + decl->functions_off, (size_t)decl->func_count * sizeof(TapeFunctionRange));
            for (uint32_t i = 0; i < decl->func_count; i += 1u)
            {
                dst_f[i].start += base_text;
                dst_f[i].returns += base_ret;
            }
            obj->function_count += decl->func_count;
            if (decl->return_count != 0u)
            {
                const uint64_t* const src_r = (const uint64_t*)(dblob + decl->returns_off);
                uint64_t* const dst_r = obj->returns + base_ret;
                for (uint32_t i = 0; i < decl->return_count; i += 1u)
                {
                    dst_r[i] = (uint64_t)((uint32_t)src_r[i] + base_text) | (src_r[i] & UINT64_C(0xffffffff00000000));
                }
                obj->return_count = base_ret + decl->return_count;
            }
            if (decl->text_reloc_count != 0u)
            {
                const TapeDeclTextReloc* const trels = (const TapeDeclTextReloc*)(dblob + decl->text_relocs_off);
                TapeReloc* const dst_r = obj->relocs[TAPE_SECTION_TEXT] + obj->reloc_counts[TAPE_SECTION_TEXT];
                for (uint32_t i = 0; i < decl->text_reloc_count; i += 1u)
                {
                    const TapeDeclTextReloc* const tr = trels + i;
                    uint32_t rsym = 0u;
                    int64_t radd = tr->addend;
                    const uint32_t tag = tr->target >> 30;
                    const uint32_t val = tr->target & 0x3fffffffu;
                    if (tag == 0u)
                    {
                        rsym = base_sym + val;
                    }
                    else if (tag == 1u)
                    {
                        rsym = ext_syms[val];
                    }
                    else
                    {
                        rsym = obj->section_syms[val];
                        radd += (int64_t)(val == TAPE_SECTION_TEXT ? base_text : base_rodata);
                    }
                    dst_r[i] = (TapeReloc){
                        .offset = (uint64_t)base_text + tr->rel_offset,
                        .sym = rsym,
                        .addend = radd,
                        .type = tr->type,
                    };
                }
                obj->reloc_counts[TAPE_SECTION_TEXT] += decl->text_reloc_count;
            }
        }
        for (uint32_t i = 0; i < decl->ext_glob_count; i += 1u)
        {
            TapeObjSym* const os = obj->syms + ext_syms[i];
            const uint32_t ref_bit = (os->flags & BUSTER_TAPE_SYM_REFERENCED) | (egs[i].mark_referenced != 0u ? BUSTER_TAPE_SYM_REFERENCED : 0u);
            os->flags = (uint8_t)((egs[i].post_sym_flags & 0xffu) | ref_bit);
            os->extra_flags = (uint8_t)(egs[i].post_sym_flags >> 8);
        }

        if (decl->type_count != 0u)
        {
            TapeType* const dst_t = cc->types + base_type;
            memcpy(dst_t, dblob + decl->types_off, (size_t)decl->type_count * sizeof(TapeType));
            memcpy(cc->type_classes + base_type, dblob + decl->type_classes_off, decl->type_count);
            for (uint32_t i = 0; i < decl->type_count; i += 1u)
            {
                TapeType* const t = dst_t + i;
                if (t->kind == TAPE_TYPE_STRUCT || t->kind == TAPE_TYPE_UNION)
                {
                    if (t->count != 0u)
                    {
                        t->first += base_member;
                    }
                    if (t->tag != 0u)
                    {
                        t->tag = ids[t->tag - 1u];
                    }
                }
                else if (t->kind == TAPE_TYPE_ARRAY || t->kind == TAPE_TYPE_BITFIELD)
                {
                    t->inner = tape_decl_reloc_type(t->inner, base_type, base_enum, ext_bases);
                }
                else if (t->kind == TAPE_TYPE_FUNCTION)
                {
                    t->inner = tape_decl_reloc_type(t->inner, base_type, base_enum, ext_bases);
                    if (t->count != 0u)
                    {
                        t->first += base_param;
                    }
                }
            }
            cc->type_count = base_type + decl->type_count;
        }
        if (decl->enum_type_count != 0u)
        {
            TapeType* const dst_e = cc->types + BUSTER_TAPE_ENUM_FIRST + base_enum;
            memcpy(dst_e, dblob + decl->enum_types_off, (size_t)decl->enum_type_count * sizeof(TapeType));
            memcpy(cc->type_classes + BUSTER_TAPE_ENUM_FIRST + base_enum, dblob + decl->enum_type_classes_off, decl->enum_type_count);
            for (uint32_t i = 0; i < decl->enum_type_count; i += 1u)
            {
                TapeType* const t = dst_e + i;
                const bool is_enumerators = t->count == i;
                t->inner = tape_decl_reloc_type(t->inner, base_type, base_enum, ext_bases);
                t->count = BUSTER_TAPE_ENUM_FIRST + base_enum + t->count;
                if (is_enumerators)
                {
                    t->first += base_eval;
                }
                if (t->tag != 0u)
                {
                    t->tag = ids[t->tag - 1u];
                }
            }
            cc->enum_type_count = base_enum + decl->enum_type_count;
        }
        if (decl->enum_value_count != 0u)
        {
            if (cc->enum_values == NULL)
            {
                cc->enum_values = cache->spans.enum_values;
            }
            memcpy(cc->enum_values + base_eval, dblob + decl->enum_values_off, (size_t)decl->enum_value_count * 8u);
            cc->enum_value_count = base_eval + decl->enum_value_count;
        }
        if (decl->member_count != 0u)
        {
            TapeMember* const dst_m = cc->members + base_member;
            memcpy(dst_m, dblob + decl->members_off, (size_t)decl->member_count * sizeof(TapeMember));
            for (uint32_t i = 0; i < decl->member_count; i += 1u)
            {
                dst_m[i].type = tape_decl_reloc_type(dst_m[i].type, base_type, base_enum, ext_bases);
                if (dst_m[i].name != 0u)
                {
                    dst_m[i].name = ids[dst_m[i].name - 1u];
                }
            }
            cc->member_count = base_member + decl->member_count;
        }
        if (decl->bucket_entry_count != 0u)
        {
            const TapeDeclBucketEntry* const bes = (const TapeDeclBucketEntry*)(dblob + decl->bucket_entries_off);
            for (uint32_t i = 0; i < decl->bucket_entry_count; i += 1u)
            {
                const uint32_t rtype = tape_decl_reloc_type(bes[i].type_ref, base_type, base_enum, ext_bases);
                const uint32_t rec_idx = (bes[i].rec_rel & 0x80000000u) != 0u ? ext_bases[bes[i].rec_rel & 0x7fffffffu] : base_type + bes[i].rec_rel;
                tape_cc_member_insert(cc, rec_idx, ids[bes[i].slot], rtype, bes[i].offset, bes[i].member_index);
            }
        }
        if (decl->tag_complete_count != 0u)
        {
            const TapeDeclTagComplete* const tcs = (const TapeDeclTagComplete*)(dblob + decl->tag_completes_off);
            for (uint32_t i = 0u; i < decl->tag_complete_count; i += 1u)
            {
                const TapeDeclTagComplete* const tc = tcs + i;
                const uint32_t tb = ext_bases[tc->ext_idx];
                tape_cc_note_type_mutated(cc, tb);
                cc->types[tb] = (TapeType){
                    .size = tc->size,
                    .align = tc->align,
                    .first = tc->count != 0u ? base_member + tc->rel_first : 0u,
                    .count = tc->count,
                    .tag = tc->tag_slot_p1 != 0u ? ids[tc->tag_slot_p1 - 1u] : 0u,
                    .kind = tc->kind,
                    .flags = tc->flags,
                    .abi = tc->abi,
                    .qualified = tc->qualified,
                    .marks = tc->marks,
                    .vector_state = tc->vector_state,
                };
                cc->type_classes[tb] = tc->cls;
            }
        }
        if (decl->param_count != 0u)
        {
            const uint32_t* const src_p = (const uint32_t*)(dblob + decl->params_off);
            uint32_t* const dst_p = cc->params + base_param;
            for (uint32_t i = 0; i < decl->param_count; i += 1u)
            {
                dst_p[i] = tape_decl_reloc_type(src_p[i], base_type, base_enum, ext_bases);
            }
            cc->param_count = base_param + decl->param_count;
        }
        if (decl->obj_names_bytes != 0u)
        {
            memcpy(obj->names + base_oname, dblob + decl->obj_names_off, decl->obj_names_bytes);
            obj->names_used = base_oname + decl->obj_names_bytes;
        }
        if (decl->sym_count != 0u)
        {
            TapeObjSym* const dst_s = obj->syms + base_sym;
            memcpy(dst_s, dblob + decl->syms_off, (size_t)decl->sym_count * sizeof(TapeObjSym));
            memcpy(obj->sym_calls + base_sym, dblob + decl->sym_calls_off, decl->sym_count);
            for (uint32_t i = 0; i < decl->sym_count; i += 1u)
            {
                dst_s[i].type = tape_decl_reloc_type(dst_s[i].type, base_type, base_enum, ext_bases);
                if (dst_s[i].section == TAPE_SECTION_TEXT)
                {
                    dst_s[i].value += base_text;
                }
                else if (dst_s[i].section == TAPE_SECTION_RODATA)
                {
                    dst_s[i].value += base_rodata;
                }
                if (dst_s[i].ident != 0u)
                {
                    dst_s[i].ident = ids[dst_s[i].ident - 1u];
                }
                if (dst_s[i].name != 0u)
                {
                    dst_s[i].name += base_oname;
                    if (dst_s[i].ident != 0u)
                    {
                        tape_object_label_record(obj, base_sym + i);
                    }
                }
            }
            obj->sym_count = base_sym + decl->sym_count;
        }
        if (decl->format_count != 0u)
        {
            const TapeDeclFormat* const fmts = (const TapeDeclFormat*)(dblob + decl->formats_off);
            for (uint32_t i = 0; i < decl->format_count; i += 1u)
            {
                const uint32_t sym = base_sym + fmts[i].rel_sym;
                uint32_t at = (sym * 2654435761u) >> 22;
                while (cc->format_syms[at] != sym && cc->format_syms[at] != 0u)
                {
                    at = (at + 1u) & (BUSTER_TAPE_CALL_TABLE - 1u);
                }
                const bool fresh = cc->format_syms[at] == 0u;
                cc->format_syms[at] = sym;
                cc->format_marks[at] = fmts[i].mark;
                cc->format_nonnull[at] = fmts[i].nonnull;
                cc->format_count += (uint32_t)fresh;
            }
        }
        const TapeHeaderIdent* const eidents = e->ident_count != 0u ? (const TapeHeaderIdent*)(cache->blob_pool + e->blob_offset + e->idents_off) : NULL;
        const uint32_t* const need_lids = decl->need_count != 0u ? (const uint32_t*)(dblob + decl->need_lids_off) : NULL;
        for (uint32_t i = 0; i < decl->binding_write_count; i += 1u)
        {
            const TapeDeclBinding* const bw = bws + i;
            const uint32_t id = ids[bw->slot];
            const bool has_sym = bw->kind == TAPE_VALUE_GLOBAL || bw->kind == TAPE_VALUE_GLOBAL_GOT || bw->kind == TAPE_VALUE_TLS;
            TapeValue tv = {
                .type = tape_decl_reloc_type(bw->type_ref, base_type, base_enum, ext_bases),
                .kind = bw->kind,
                .flags = bw->flags,
                .reg = bw->reg,
                .index = bw->index,
            };
            if (bw->kind == TAPE_VALUE_IMM || bw->kind == TAPE_VALUE_BUILTIN)
            {
                tv.imm = bw->imm;
            }
            else
            {
                tv.sym = has_sym ? base_sym + bw->rel_sym : bw->rel_sym;
                tv.disp = bw->disp;
            }
            if (cc->bindings[id].kind == TAPE_VALUE_NONE)
            {
                tape_cc_mark_bind_dirty(cc, id);
            }
            cc->bindings[id] = tv;
            if (bw->kind == TAPE_VALUE_TYPEDEF)
            {
                const uint32_t th = eidents[need_lids[bw->slot]].name_hash;
                const uint32_t b0 = th & 4095u;
                const uint32_t b1 = (th >> 12) & 4095u;
                cc->typedef_bloom[b0 >> 6] |= UINT64_C(1) << (b0 & 63u);
                cc->typedef_bloom[b1 >> 6] |= UINT64_C(1) << (b1 & 63u);
            }
        }
        for (uint32_t i = 0; i < decl->tag_write_count; i += 1u)
        {
            const uint32_t id = ids[tws[i].slot];
            if (cc->tags[id] == 0u)
            {
                tape_cc_mark_tag_dirty(cc, id);
            }
            cc->tags[id] = tape_decl_reloc_type(tws[i].type_ref, base_type, base_enum, ext_bases);
            cc->tag_marks[id] = tws[i].tag_mark;
        }
        for (uint32_t i = 0; i < decl->global_write_count; i += 1u)
        {
            const uint32_t id = ids[gws[i].slot];
            if (cc->globals[id] == 0u)
            {
                tape_cc_mark_global_dirty(cc, id);
            }
            cc->globals[id] = base_sym + gws[i].rel_sym;
        }
        cc->declared_alignment |= decl->declared_alignment;
        cc->underaligned_members |= decl->underaligned_members;
        cc->packed_records |= decl->packed_records;
        cc->symbol_hooks |= decl->symbol_hooks;
        obj->tls |= decl->obj_tls != 0u;
        TapeHeaderEntry* const he = cache->headers + eidx;
        if (he->decl_hits < UINT16_MAX)
        {
            he->decl_hits += 1u;
        }
    }
    return ok;
}
#endif // BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT

static void tape_cc_run_until_eof(TapeCC* cc)
{
    bool running = true;
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
    bool in_decl_replay = false;
    const uint8_t* saved_kinds = NULL;
    const uint32_t* saved_data = NULL;
    const uint8_t* saved_pairs = NULL;
    TapeScan* saved_scan = NULL;
    uint32_t saved_pos = 0u;
#endif
    while (running && cc->bail == NULL)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        BUSTER_TAPE_WALL_FILE_TOKEN(cc, kind);
        if (kind == TAPE_EOF)
        {
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
            if (in_decl_replay)
            {
                cc->kinds = saved_kinds;
                cc->data = saved_data;
                cc->pairs = saved_pairs;
                cc->scan = saved_scan;
                cc->pos = saved_pos;
                in_decl_replay = false;
            }
            else
#endif
            {
                running = false;
            }
        }
        else if (kind == TAPE_SEMI)
        {
            cc->pos += 1;
        }
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
        else if (kind == TAPE_CACHE_DECL_REPLAY)
        {
            const uint32_t eidx = cc->data[cc->pos];
            cc->pos += 1;
            if (!tape_cc_decl_try_replay(cc, eidx))
            {
                CTapeLaneCache* const cache = cc->lane_cache;
                if (cache != NULL && !in_decl_replay && eidx < cache->header_count)
                {
                    TapeHeaderEntry* const fe = cache->headers + eidx;
                    if (fe->decl_fallbacks < 255u)
                    {
                        fe->decl_fallbacks += 1u;
                    }
                    if (fe->decl_fallbacks >= 4u && (uint32_t)fe->decl_fallbacks > (uint32_t)fe->decl_hits * 2u + 3u)
                    {
                        fe->decl_state = BUSTER_TAPE_HDECL_DISABLED;
                    }
                    TapeLaneSpans* const ls = cc->arena->spans;
                    if (cc->deferred_body_kinds == NULL && ls != NULL)
                    {
                        cc->deferred_body_kinds = ls->deferred_body_kinds;
                        cc->deferred_body_data = ls->deferred_body_data;
                        cc->deferred_body_pairs = ls->deferred_body_pairs;
                    }
                    if (cc->deferred_scan.blocks == NULL)
                    {
                        (void)tape_cc_scan_init(&cc->deferred_scan, cc->arena, BUSTER_TAPE_DEFERRED_TOKENS);
                        cc->deferred_scan.whole = 1;
                    }
                    uint32_t ntoks = 0u;
                    if (cc->deferred_body_kinds != NULL && cc->deferred_scan.blocks != NULL &&
                        tape_front_decl_prepare_tokens(cc->tape, eidx,
                                                       cc->deferred_body_kinds, cc->deferred_body_data,
                                                       BUSTER_TAPE_DEFERRED_TOKENS, &ntoks))
                    {
                        tape_cc_scan(&cc->deferred_scan, cc->deferred_body_kinds, cc->deferred_body_data, cc->deferred_body_pairs, ntoks + 1u);
                        saved_kinds = cc->kinds;
                        saved_data = cc->data;
                        saved_pairs = cc->pairs;
                        saved_scan = cc->scan;
                        saved_pos = cc->pos;
                        cc->kinds = cc->deferred_body_kinds;
                        cc->data = cc->deferred_body_data;
                        cc->pairs = cc->deferred_body_pairs;
                        cc->scan = &cc->deferred_scan;
                        cc->pos = 0u;
                        in_decl_replay = true;
                    }
                    else
                    {
                        tape_cc_bail(cc, "cached declaration fallback could not materialize tokens");
                    }
                }
                else
                {
                    tape_cc_bail(cc, "cached declaration replay could not run");
                }
            }
        }
        else if (kind == TAPE_CACHE_DECL_BEGIN)
        {
            const uint32_t ridx = cc->data[cc->pos];
            cc->pos += 1;
            tape_cc_decl_begin(cc, ridx);
        }
        else if (kind == TAPE_CACHE_DECL_END)
        {
            const uint32_t ridx = cc->data[cc->pos];
            cc->pos += 1;
            tape_cc_decl_end(cc, ridx);
        }
#endif
        else if (kind == TAPE_RAW_FUNC)
        {
            cc->raw_funcs_visible = cc->data[cc->pos];
            cc->pos += 1;
        }
        else if (kind == TAPE_KW_ASM)
        {
            tape_cc_file_asm(cc);
            tape_cc_expect(cc, TAPE_SEMI, "expected ; after an asm statement");
        }
        else if (!tape_cc_file_declaration(cc))
        {
            if (kind == TAPE_PRAGMA_PACK)
            {
                cc->pack = cc->data[cc->pos];
                cc->declared_alignment = 1;
                cc->pos += 1;
            }
            else if (kind == TAPE_PRAGMA_WEAK)
            {
                tape_cc_pragma_weak(cc);
            }
            else if (kind == TAPE_PRAGMA_FP)
            {
                tape_cc_pragma_fp(cc, true);
            }
            else if (kind == TAPE_PRAGMA_VISIBILITY)
            {
                tape_cc_pragma_visibility(cc);
            }
            else if (kind == TAPE_PRAGMA_NONNULL)
            {
                cc->nonnull = cc->data[cc->pos] != 0;
                cc->pos += 1;
            }
            else if (kind == TAPE_PRAGMA_SECTION)
            {
                tape_cc_pragma_section(cc);
            }
            else if (kind == TAPE_IDENT && cc->bindings[cc->data[cc->pos]].kind == TAPE_VALUE_DEPRECATED)
            {
                tape_cc_bail(cc, "a deprecated typedef's name (-Wdeprecated-declarations)");
            }
            else
            {
                tape_cc_bail(cc, "expected a declaration at file scope");
            }
        }
        else if (cc->pending_function)
        {
            cc->pending_function = false;
            tape_cc_function(cc, cc->pending_sym, cc->pending_type, cc->pending_name);
        }
    }
}

// Asm labels (tape_cc_global_symbol, #4620): a declaration whose label spells the name of another symbol of the unit is
// that symbol, as clang's object has one symbol of a name. At the unit's end, before the tentative objects are
// placed, each labeled symbol the unit defines or uses is joined with the symbol of the identifier its label spells
// and with each other labeled one of its name (tape_object_label_keeper). A joined symbol is taken out of the symbol
// table (its referenced and tentative marks cleared), and compiled->joins pairs it with the one kept, whose number its
// relocations take (tape_object_finish). A call of a static function the unit defines is resolved in place, with no
// relocation, as clang's. (Only the listed labels are visited, and the relocations of .text where a static function
// is kept: glibc's headers label 49 of sqlite3.c's declarations, which uses 9.)
static __attribute__((noinline, cold)) void tape_cc_labels(TapeCC* cc)
{
    TapeCompiled* const compiled = cc->compiled;
    TapeObjSym* const syms = compiled->syms;
    const uint32_t sym_count = compiled->sym_count;
    const uint8_t used = BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_REFERENCED | BUSTER_TAPE_SYM_TENTATIVE;
    // The listed labels, or every symbol where they didn't fit the list.
    const bool listed = compiled->labels <= BUSTER_TAPE_LABELED_MAX;
    const uint32_t candidates = listed ? compiled->labels : sym_count;
    uint32_t* const labeled = (uint32_t*)tape_arena_bump(compiled->arena, (uint64_t)candidates * sizeof(uint32_t) + 4u, 64u);
    uint32_t label_count = 0;
    for (uint32_t c = 0; c < candidates && labeled != NULL; c += 1)
    {
        // (A local static's name has no identifier: only a label's symbol has both.)
        const uint32_t i = listed ? compiled->labeled[c] : c;
        labeled[label_count] = i;
        label_count += (uint32_t)((i != 0) & (syms[i].name != 0) & (syms[i].ident != 0) & ((syms[i].flags & used) != 0));
    }
    uint32_t* const joins = (uint32_t*)tape_arena_bump(compiled->arena, (uint64_t)label_count * 4u * sizeof(uint32_t) + 8u, 64u);
    uint32_t join_count = 0;
    const uint8_t local = BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_FUNCTION;
    bool local_call = false;
    if (labeled == NULL || joins == NULL)
    {
        tape_cc_bail(cc, "the object's tables don't fit");
    }
    for (uint32_t j = 0; j < label_count && cc->bail == NULL; j += 1)
    {
        const uint32_t i = labeled[j];
        if ((syms[i].flags & used) != 0)
        {
            const char* const wanted = (const char*)compiled->names + syms[i].name;
            const size_t length = strlen(wanted);
            const uint32_t id = length <= BUSTER_TAPE_IDENT_LENGTH_MAX ? tape_ident_find(cc->tape->names, (const uint8_t*)wanted, (uint32_t)length) : 0u;
            const uint32_t named = id != 0 ? cc->globals[id] : 0u;
            uint32_t kept = i;
            for (uint32_t m = j; m < label_count && cc->bail == NULL; m += 1)
            {
                // The identifier's own symbol first, then the later labels.
                const uint32_t k = m == j ? named : labeled[m];
                const TapeObjSym* const sym = syms + k;
                if (k != 0 && k != kept && (sym->flags & used) != 0 && (sym->flags & BUSTER_TAPE_SYM_SECTION) == 0 && strcmp(tape_object_symbol_name(compiled, sym), wanted) == 0)
                {
                    const uint32_t keeper = tape_object_label_keeper(compiled, kept, k);
                    if (keeper == 0)
                    {
                        tape_cc_bail(cc, "an asm label naming a symbol of the unit that its declaration can't be");
                    }
                    else
                    {
                        const uint32_t joined = keeper == kept ? k : kept;
                        syms[keeper].flags |= (uint8_t)(syms[joined].flags & BUSTER_TAPE_SYM_REFERENCED);
                        syms[joined].flags = (uint8_t)(syms[joined].flags & ~(BUSTER_TAPE_SYM_REFERENCED | BUSTER_TAPE_SYM_TENTATIVE));
                        joins[2u * join_count] = joined;
                        joins[2u * join_count + 1u] = keeper;
                        join_count += 1;
                        local_call = local_call || (syms[keeper].flags & local) == local;
                        kept = keeper;
                    }
                }
            }
        }
    }
    // A symbol joined to one later joined to another is that other's.
    for (uint32_t p = 0; p < join_count; p += 1)
    {
        for (uint32_t q = p + 1u; q < join_count; q += 1)
        {
            joins[2u * p + 1u] = joins[2u * q] == joins[2u * p + 1u] ? joins[2u * q + 1u] : joins[2u * p + 1u];
        }
    }
    if (local_call && cc->bail == NULL)
    {
        TapeReloc* const relocs = compiled->relocs[TAPE_SECTION_TEXT];
        uint8_t* const text = compiled->sections[TAPE_SECTION_TEXT].bytes;
        const uint32_t count = compiled->reloc_counts[TAPE_SECTION_TEXT];
        uint32_t kept = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            const TapeReloc reloc = relocs[i];
            uint32_t target = 0;
            for (uint32_t p = 0; p < join_count; p += 1)
            {
                target = joins[2u * p] == reloc.sym ? joins[2u * p + 1u] : target;
            }
            if (target != 0 && reloc.type == R_X86_64_PLT32 && (syms[target].flags & local) == local && syms[target].section == TAPE_SECTION_TEXT)
            {
                const int32_t rel = (int32_t)((int64_t)syms[target].value + reloc.addend - (int64_t)reloc.offset);
                memcpy(text + reloc.offset, &rel, 4);
            }
            else
            {
                relocs[kept] = reloc;
                kept += 1;
            }
        }
        compiled->reloc_counts[TAPE_SECTION_TEXT] = kept;
    }
    compiled->joins = joins;
    compiled->join_count = cc->bail == NULL ? join_count : 0u;
}

static bool tape_cc_finish_unit(TapeCC* cc, Tape* tape, const CTapeRequest* request, TapeCompiled* compiled)
{
    if (cc->bail == NULL)
    {
        if (cc->placed_count != 0)
        {
            tape_cc_placed_end(cc, false);
        }
        if (cc->deferred_count != 0)
        {
            tape_cc_deferred_run(cc);
        }
        if (cc->placed_count != 0)
        {
            tape_cc_placed_end(cc, true);
        }
        if (compiled->alias_count != 0)
        {
            tape_cc_aliases_end(cc);
        }
        if ((cc->weak_name_count | cc->weak_alias_count) != 0)
        {
            tape_cc_weak_end(cc);
        }
        if (cc->inline_definitions != 0)
        {
            tape_cc_inline_definitions_end(cc);
        }
        if (cc->incomplete_tentatives != 0)
        {
            tape_cc_incomplete_tentatives_end(cc);
        }
        if (cc->discarded_count != 0)
        {
            tape_cc_discarded_end(cc);
        }
        if (cc->vector_pending != 0)
        {
            tape_cc_bail(cc, "a vector_size attribute the path doesn't apply (on anything but a typedef)");
        }
        if (cc->cleanups != NULL)
        {
            tape_cc_cleanups_end(cc);
        }
        BUSTER_TAPE_WALL_UNIT_END(cc);
        tape_cc_unreached_end(cc);
    }
    compiled->sections[TAPE_SECTION_TEXT].used = (uint64_t)(cc->cp - cc->text);
#if BUSTER_TAPE_DWARF
    if (cc->bail == NULL && tape->bail == NULL && compiled->bail == NULL && !tape_dwarf_finish(cc))
    {
        cc->bail = "debug information larger than the path's tables";
    }
#endif
#ifdef BUSTER_TAPE_DEBUG_STATS
    tape_cc_debug_last = cc;
#endif
    if (cc->bail == NULL && tape->bail != NULL)
    {
        cc->bail = tape->bail;
    }
    if (cc->bail == NULL && compiled->bail != NULL)
    {
        cc->bail = compiled->bail;
    }
#if BUSTER_TAPE_REPORT
    // What the unit said, to the driver, once nothing has made it leave.
    if (cc->bail == NULL && !tape_report_finish(cc, request))
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("what it said could not be handed over"));
    }
#else
    (void)request;
#endif
    if (__builtin_expect(compiled->labels != 0, 0) && cc->bail == NULL)
    {
        tape_cc_labels(cc);
    }
    if (request != NULL && (request->input_text != NULL || request->input_path != NULL))
    {
        const char* const slash = request->input_text != NULL ? NULL : strrchr(request->input_path, '/');
        compiled->file_name = request->input_text != NULL ? "-" : slash != NULL ? slash + 1 : request->input_path;
    }
    if (cc->bail == NULL && !tape_object_finish(compiled))
    {
        cc->bail = compiled->bail != NULL ? compiled->bail : "the object can't be laid out";
    }
    const bool ok = cc->bail == NULL;
    if (!ok)
    {
        tape->bail = cc->bail;
    }
    return ok;
}

static bool tape_cc_compile(Tape* tape, TapeArena* arena, const CTapeRequest* request, TapeCompiled* compiled)
{
    if (tape->pipe == NULL && arena->spans == NULL)
    {
        tape_front_lend_tail(tape, arena);
    }
    const uint32_t compact_tokens = (tape->pipe == NULL && arena->spans == NULL && !arena->huge && arena->small_base != NULL && tape->count <= 16384u && tape->names->count <= 6144u && tape->raw_funcs_count == 0)
                                        ? (tape->count + 64u)
                                        : 0u;
    TapeCC* const cc = arena->spans != NULL ? (TapeCC*)arena->spans->cc : (TapeCC*)tape_arena_bump(arena, sizeof(TapeCC), 64u);
    bool ok = cc != NULL && tape_object_init(compiled, arena, tape->names, request == NULL || request->unwind_tables, compact_tokens) && tape_cc_init(cc, tape, arena, request, compiled, compact_tokens);
    if (!ok)
    {
        if (tape->bail == NULL)
        {
            tape->bail = "the generator's tables don't fit the reservation";
        }
    }
    else
    {
        tape_cc_run_until_eof(cc);
        ok = tape_cc_finish_unit(cc, tape, request, compiled);
    }
    return ok;
}

#if BUSTER_TAPE_CACHE
// ---------------------------------------------------------------------------------------------------------------------
// Layer 1 & 4 cached CC/Compiled snapshot capture, restore, and fast exact-dirty-prefix reset.

static inline uint32_t tape_cc_snap_push(uint8_t* blob, uint32_t* off_io, uint32_t cap, const void* src, uint32_t bytes, uint32_t align)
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

static bool tape_cc_snap_eligible(const TapeCC* cc)
{
    const TapeCompiled* const obj = cc->compiled;
    const uint64_t text_used = (uint64_t)(cc->cp - cc->text);
    uint64_t total_sec = text_used;
    for (uint32_t s = TAPE_SECTION_RODATA; s < TAPE_SECTION_COUNT; s += 1u)
    {
        if (s != TAPE_SECTION_BSS && s != TAPE_SECTION_TBSS)
        {
            total_sec += obj->sections[s].used;
        }
    }
    uint32_t rej = 0;
    if (cc->bail != NULL) { rej |= 1u << 0; }
    if (cc->tape->bail != NULL) { rej |= 1u << 1; }
    if (obj->bail != NULL) { rej |= 1u << 2; }
    if (cc->scope_depth != 0) { rej |= 1u << 3; }
    if (cc->pending_function) { rej |= 1u << 4; }
    if (cc->deferred_count > 256u || cc->deferred_used > 65536u || cc->deferred_names_used > 4096u) { rej |= 1u << 5; }
    if (cc->inline_definitions != 0) { rej |= 1u << 6; }
    if (cc->incomplete_tentatives != 0) { rej |= 1u << 7; }
    if (cc->weak_name_count != 0) { rej |= 1u << 8; }
    if (cc->weak_alias_count != 0) { rej |= 1u << 9; }
    if (cc->discarded_count != 0) { rej |= 1u << 10; }
    if (cc->vectors_made != 0) { rej |= 1u << 11; }
    if (cc->vector_pending != 0) { rej |= 1u << 12; }
    if (cc->target_calls) { rej |= 1u << 13; }
    if (cc->wide_offset_count != 0) { rej |= 1u << 14; }
    if (cc->f80_count > 1u) { rej |= 1u << 15; }
    if (cc->cleanups != NULL || cc->pretty != NULL || cc->vlas != NULL || cc->overaligned_locals != 0) { rej |= 1u << 16; }
    // The snapshot doesn't hold an unmerged strings section's mark (#4849).
    if (obj->strings_unmerged) { rej |= 1u << 17; }
    if (cc->member_bucket_mask > 2047u) { rej |= 1u << 18; }
    if (cc->type_count > 8192u) { rej |= 1u << 19; }
    if (cc->enum_type_count > 1024u) { rej |= 1u << 20; }
    if (cc->enum_value_count > 8192u) { rej |= 1u << 21; }
    if (cc->member_count > 8192u) { rej |= 1u << 22; }
    if (cc->param_count > 8192u) { rej |= 1u << 23; }
    if (obj->sym_count > 4096u) { rej |= 1u << 24; }
    if (obj->names_used > 16384u) { rej |= 1u << 25; }
    if (obj->fixup_count > 1024u) { rej |= 1u << 26; }
    if (obj->function_count > 512u) { rej |= 1u << 27; }
    if (obj->alias_count > 64u) { rej |= 1u << 28; }
    if (total_sec > 65536u) { rej |= 1u << 29; }
    // #4252's unit state, which the snapshot doesn't hold: named sections, placed symbols, x86 builtins bound (a binding
    // names its row's index), the const objects clang may know.
    if (obj->extra_count != 0 || obj->preserved_count != 0 || cc->placed_count != 0 || cc->x86_bound_count != 0 || cc->vector_const_unit != 0)
    {
        rej |= 1u << 31;
    }
#if BUSTER_TAPE_REPORT
    if (cc->report_pending != 0 || cc->report_str_plus_count != 0) { rej |= 1u << 30; }
#endif
    // (A helper's symbol, c_tape_i128.c, which the snapshot doesn't keep the index of: #4246; and a library builtin's,
    // whose record a later declaration of its name reads, tape_cc_library_builtin_declared: #4642.)
    if (cc->wide_helper_count != 0 || cc->library_builtin_count != 0 || cc->alignas_count != 0) { rej |= 1u << 31; }
    // (Code clang doesn't emit, dropped, and used functions, which the snapshot doesn't keep: #4590.)
    if (cc->unreached_drops != 0 || cc->used_symbol_count != 0 || cc->fma_pragma != 0 || cc->fma_marked != 0) { rej |= 1u << 30; }
    return rej == 0;
}

static bool tape_cc_snap_capture_cc(const TapeCC* cc, CTapeLaneCache* cache, TapePreambleSnap* snap, uint8_t* blob, uint32_t blob_cap, uint32_t* off_io)
{
    const TapeCompiled* const obj = cc->compiled;
    const uint32_t id_n = cc->tape->names->count + 1u;
    // Save fixed builtin ID block once (from root snap[0]).
    if (cache->cc_builtin_ids_len == 0)
    {
        const uint32_t b_start = (uint32_t)offsetof(TapeCC, id_va_start);
        const uint32_t b_end = (uint32_t)(offsetof(TapeCC, mode_ids) + sizeof(cc->mode_ids));
        if (b_end - b_start <= sizeof(cache->cc_builtin_ids))
        {
            memcpy(cache->cc_builtin_ids, (const uint8_t*)cc + b_start, b_end - b_start);
            cache->cc_builtin_ids_len = b_end - b_start;
        }
    }
    snap->cc_type_count = cc->type_count;
    snap->cc_enum_type_count = cc->enum_type_count;
    snap->cc_enum_value_count = cc->enum_value_count;
    snap->cc_member_count = cc->member_count;
    snap->cc_member_bucket_mask = cc->member_bucket_mask;
    snap->cc_member_slot_count = cc->member_slot_count;
    snap->cc_param_count = cc->param_count;
    snap->cc_static_counter = cc->static_counter;
    snap->cc_local_static_count = cc->local_static_count;
    snap->cc_dotted_label_count = cc->dotted_label_count;
    snap->cc_forward_enum_count = cc->forward_enum_count;
    snap->cc_forward_typedef_count = cc->forward_typedef_count;
    snap->cc_format_count = cc->format_count;
    snap->cc_transparent_count = cc->transparent_count;
    memcpy(snap->cc_transparent_types, cc->transparent_types, sizeof(snap->cc_transparent_types));
    memcpy(snap->cc_transparent_unions, cc->transparent_unions, sizeof(snap->cc_transparent_unions));
    memcpy(snap->cc_transparent_names, cc->transparent_names, sizeof(snap->cc_transparent_names));
    snap->cc_declared_alignment = cc->declared_alignment;
    snap->cc_atomic_alignment_limit = cc->atomic_alignment_limit;
    snap->cc_underaligned_members = cc->underaligned_members;
    snap->cc_packed_records = cc->packed_records;
    snap->cc_packed_view_count = cc->packed_view_count;
    memcpy(snap->cc_packed_view_bases, cc->packed_view_bases, sizeof(snap->cc_packed_view_bases));
    memcpy(snap->cc_packed_views, cc->packed_views, sizeof(snap->cc_packed_views));
    snap->cc_pack = cc->pack;
    snap->cc_symbol_hooks = cc->symbol_hooks;
    snap->cc_fp_depth = cc->fp_depth;
    memcpy(snap->cc_fp_stack, cc->fp_stack, sizeof(snap->cc_fp_stack));
    snap->cc_fp_used = (uint8_t)cc->fp_used;
    snap->cc_nonnull = (uint8_t)cc->nonnull;
    snap->cc_visibility = cc->visibility;
    snap->cc_visibility_used = (uint8_t)cc->visibility_used;
    snap->cc_visibility_depth = cc->visibility_depth;
    memcpy(snap->cc_visibility_stack, cc->visibility_stack, sizeof(snap->cc_visibility_stack));
    snap->cc_census_ready = 0u;
    snap->cc_seq_mods = cc->seq_mods;
    snap->cc_calls = cc->calls;
    snap->cc_last = cc->last;
    snap->cc_last_sizeof_type = cc->last_sizeof_type;
#if !BUSTER_TAPE_VARIANT
    memcpy(snap->cc_typedef_bloom, cc->typedef_bloom, sizeof(snap->cc_typedef_bloom));
#else
    memset(snap->cc_typedef_bloom, 0xff, sizeof(snap->cc_typedef_bloom));
#endif

    _Static_assert(sizeof(TapeValue) == 16u, "TapeSnapCCBind holds one TapeValue");
    const TapeIdents* const tnames = cc->tape->names;
    const TapePreambleSnap* const prev_snap = (cache->cc_active_snap != UINT32_MAX && cache->cc_active_snap < cache->snap_count)
                                                ? cache->snaps + cache->cc_active_snap
                                                : NULL;
    const uint8_t* const prev_blob = prev_snap != NULL ? cache->blob_pool + prev_snap->blob_offset : NULL;
    // Pack sparse non-zero file-scope bindings, tags, and globals in O(active) via (prev_snap U cc_dirty_*) (#4638).
    uint32_t bind_start = (*off_io + 15u) & ~15u;
    uint32_t bind_count = 0u;
    bool sparse_ok = true;
    if (__builtin_expect(!cache->cc_dirty_overflow, 1))
    {
        if (cc->bindings[0].kind != TAPE_VALUE_NONE || cc->bindings[0].imm != 0)
        {
            if (bind_start + (uint32_t)sizeof(TapeSnapCCBind) <= blob_cap)
            {
                TapeSnapCCBind* const dst = (TapeSnapCCBind*)(blob + bind_start);
                dst->id = 0u;
                dst->pad = 0u;
                memcpy(dst->val, cc->bindings, sizeof(TapeValue));
                bind_count = 1u;
            }
            else
            {
                sparse_ok = false;
            }
        }
        if (sparse_ok && prev_snap != NULL && prev_snap->cc_bind_count != 0u)
        {
            const TapeSnapCCBind* const pbs = (const TapeSnapCCBind*)(prev_blob + prev_snap->cc_binds_off);
            for (uint32_t i = 0u; sparse_ok && i < prev_snap->cc_bind_count; i += 1u)
            {
                const uint32_t id = pbs[i].id;
                if (id != 0u)
                {
                    const TapeValue v = cc->bindings[id];
                    if (v.kind != TAPE_VALUE_NONE)
                    {
                        if (bind_start + (bind_count + 1u) * (uint32_t)sizeof(TapeSnapCCBind) <= blob_cap)
                        {
                            TapeSnapCCBind* const dst = (TapeSnapCCBind*)(blob + bind_start) + bind_count;
                            dst->id = id;
                            dst->pad = 0u;
                            memcpy(dst->val, &v, sizeof(TapeValue));
                            bind_count += 1u;
                        }
                        else
                        {
                            sparse_ok = false;
                        }
                    }
                }
            }
        }
        const uint32_t dbc = cache->cc_dirty_bind_count;
        const uint32_t* const dbids = cache->cc_dirty_bind_ids;
        for (uint32_t i = 0u; sparse_ok && i < dbc; i += 1u)
        {
            const uint32_t id = dbids[i];
            const TapeValue v = cc->bindings[id];
            if (id != 0u && v.kind != TAPE_VALUE_NONE)
            {
                if (bind_start + (bind_count + 1u) * (uint32_t)sizeof(TapeSnapCCBind) <= blob_cap)
                {
                    TapeSnapCCBind* const dst = (TapeSnapCCBind*)(blob + bind_start) + bind_count;
                    dst->id = id;
                    dst->pad = 0u;
                    memcpy(dst->val, &v, sizeof(TapeValue));
                    bind_count += 1u;
                    tape_cache_seen_bloom_set_hash(snap->seen_ident_bloom, tape_ident_slot_hash(tnames, tnames->slots + tnames->slot_of[id]));
                }
                else
                {
                    sparse_ok = false;
                }
            }
        }
    }
    else
    {
        for (uint32_t id = 0u; sparse_ok && id < id_n; id += 1u)
        {
            const TapeValue v = cc->bindings[id];
            if (v.kind != TAPE_VALUE_NONE || (id == 0u && v.imm != 0))
            {
                if (bind_start + (bind_count + 1u) * (uint32_t)sizeof(TapeSnapCCBind) <= blob_cap)
                {
                    TapeSnapCCBind* const dst = (TapeSnapCCBind*)(blob + bind_start) + bind_count;
                    dst->id = id;
                    dst->pad = 0u;
                    memcpy(dst->val, &v, sizeof(TapeValue));
                    bind_count += 1u;
                    if (id != 0u)
                    {
                        tape_cache_seen_bloom_set_hash(snap->seen_ident_bloom, tape_ident_slot_hash(tnames, tnames->slots + tnames->slot_of[id]));
                    }
                }
                else
                {
                    sparse_ok = false;
                }
            }
        }
    }
    snap->cc_bind_count = bind_count;
    snap->cc_binds_off = sparse_ok ? (bind_count != 0u ? bind_start : 0u) : UINT32_MAX;
    if (sparse_ok && bind_count != 0u)
    {
        *off_io = bind_start + bind_count * (uint32_t)sizeof(TapeSnapCCBind);
    }
    const uint32_t tag_start = (*off_io + 7u) & ~7u;
    uint32_t tag_count = 0u;
    if (__builtin_expect(!cache->cc_dirty_overflow, 1))
    {
        if (sparse_ok && prev_snap != NULL && prev_snap->cc_tag_count != 0u)
        {
            const TapeSnapCCTag* const pts = (const TapeSnapCCTag*)(prev_blob + prev_snap->cc_tags_off);
            for (uint32_t i = 0u; sparse_ok && i < prev_snap->cc_tag_count; i += 1u)
            {
                const uint32_t id = pts[i].id;
                if (cc->tags[id] != 0u)
                {
                    if (tag_start + (tag_count + 1u) * (uint32_t)sizeof(TapeSnapCCTag) <= blob_cap)
                    {
                        TapeSnapCCTag* const dst = (TapeSnapCCTag*)(blob + tag_start) + tag_count;
                        *dst = (TapeSnapCCTag){ .id = id, .tag = cc->tags[id], .mark = cc->tag_marks[id] };
                        tag_count += 1u;
                    }
                    else
                    {
                        sparse_ok = false;
                    }
                }
            }
        }
        const uint32_t dtc = cache->cc_dirty_tag_count;
        const uint32_t* const dtids = cache->cc_dirty_tag_ids;
        for (uint32_t i = 0u; sparse_ok && i < dtc; i += 1u)
        {
            const uint32_t id = dtids[i];
            if (cc->tags[id] != 0u)
            {
                if (tag_start + (tag_count + 1u) * (uint32_t)sizeof(TapeSnapCCTag) <= blob_cap)
                {
                    TapeSnapCCTag* const dst = (TapeSnapCCTag*)(blob + tag_start) + tag_count;
                    *dst = (TapeSnapCCTag){ .id = id, .tag = cc->tags[id], .mark = cc->tag_marks[id] };
                    tag_count += 1u;
                    tape_cache_seen_bloom_set_hash(snap->seen_ident_bloom, tape_ident_slot_hash(tnames, tnames->slots + tnames->slot_of[id]));
                }
                else
                {
                    sparse_ok = false;
                }
            }
        }
    }
    else
    {
        for (uint32_t id = 1u; sparse_ok && id < id_n; id += 1u)
        {
            if (cc->tags[id] != 0u)
            {
                if (tag_start + (tag_count + 1u) * (uint32_t)sizeof(TapeSnapCCTag) <= blob_cap)
                {
                    TapeSnapCCTag* const dst = (TapeSnapCCTag*)(blob + tag_start) + tag_count;
                    *dst = (TapeSnapCCTag){ .id = id, .tag = cc->tags[id], .mark = cc->tag_marks[id] };
                    tag_count += 1u;
                    tape_cache_seen_bloom_set_hash(snap->seen_ident_bloom, tape_ident_slot_hash(tnames, tnames->slots + tnames->slot_of[id]));
                }
                else
                {
                    sparse_ok = false;
                }
            }
        }
    }
    snap->cc_tag_count = tag_count;
    snap->cc_tags_off = sparse_ok ? (tag_count != 0u ? tag_start : 0u) : UINT32_MAX;
    if (sparse_ok && tag_count != 0u)
    {
        *off_io = tag_start + tag_count * (uint32_t)sizeof(TapeSnapCCTag);
    }
    const uint32_t glob_start = (*off_io + 7u) & ~7u;
    uint32_t glob_count = 0u;
    if (__builtin_expect(!cache->cc_dirty_overflow, 1))
    {
        if (sparse_ok && prev_snap != NULL && prev_snap->cc_global_count != 0u)
        {
            const TapeSnapCCGlobal* const pgs = (const TapeSnapCCGlobal*)(prev_blob + prev_snap->cc_globals_off);
            for (uint32_t i = 0u; sparse_ok && i < prev_snap->cc_global_count; i += 1u)
            {
                const uint32_t id = pgs[i].id;
                if (cc->globals[id] != 0u)
                {
                    if (glob_start + (glob_count + 1u) * (uint32_t)sizeof(TapeSnapCCGlobal) <= blob_cap)
                    {
                        TapeSnapCCGlobal* const dst = (TapeSnapCCGlobal*)(blob + glob_start) + glob_count;
                        *dst = (TapeSnapCCGlobal){ .id = id, .sym = cc->globals[id] };
                        glob_count += 1u;
                    }
                    else
                    {
                        sparse_ok = false;
                    }
                }
            }
        }
        const uint32_t dgc = cache->cc_dirty_global_count;
        const uint32_t* const dgids = cache->cc_dirty_global_ids;
        for (uint32_t i = 0u; sparse_ok && i < dgc; i += 1u)
        {
            const uint32_t id = dgids[i];
            if (cc->globals[id] != 0u)
            {
                if (glob_start + (glob_count + 1u) * (uint32_t)sizeof(TapeSnapCCGlobal) <= blob_cap)
                {
                    TapeSnapCCGlobal* const dst = (TapeSnapCCGlobal*)(blob + glob_start) + glob_count;
                    *dst = (TapeSnapCCGlobal){ .id = id, .sym = cc->globals[id] };
                    glob_count += 1u;
                    tape_cache_seen_bloom_set_hash(snap->seen_ident_bloom, tape_ident_slot_hash(tnames, tnames->slots + tnames->slot_of[id]));
                }
                else
                {
                    sparse_ok = false;
                }
            }
        }
    }
    else
    {
        for (uint32_t id = 1u; sparse_ok && id < id_n; id += 1u)
        {
            if (cc->globals[id] != 0u)
            {
                if (glob_start + (glob_count + 1u) * (uint32_t)sizeof(TapeSnapCCGlobal) <= blob_cap)
                {
                    TapeSnapCCGlobal* const dst = (TapeSnapCCGlobal*)(blob + glob_start) + glob_count;
                    *dst = (TapeSnapCCGlobal){ .id = id, .sym = cc->globals[id] };
                    glob_count += 1u;
                    tape_cache_seen_bloom_set_hash(snap->seen_ident_bloom, tape_ident_slot_hash(tnames, tnames->slots + tnames->slot_of[id]));
                }
                else
                {
                    sparse_ok = false;
                }
            }
        }
    }
    snap->cc_global_count = glob_count;
    snap->cc_globals_off = sparse_ok ? (glob_count != 0u ? glob_start : 0u) : UINT32_MAX;
    if (sparse_ok && glob_count != 0u)
    {
        *off_io = glob_start + glob_count * (uint32_t)sizeof(TapeSnapCCGlobal);
    }
    snap->cc_types_off = tape_cc_snap_push(blob, off_io, blob_cap, cc->types, cc->type_count * (uint32_t)sizeof(TapeType), 8u);
    snap->cc_type_classes_off = tape_cc_snap_push(blob, off_io, blob_cap, cc->type_classes, cc->type_count, 8u);
    snap->cc_enum_types_off = cc->enum_type_count != 0
                                ? tape_cc_snap_push(blob, off_io, blob_cap, cc->types + BUSTER_TAPE_ENUM_FIRST, cc->enum_type_count * (uint32_t)sizeof(TapeType), 8u)
                                : 0u;
    snap->cc_enum_type_classes_off = cc->enum_type_count != 0
                                       ? tape_cc_snap_push(blob, off_io, blob_cap, cc->type_classes + BUSTER_TAPE_ENUM_FIRST, cc->enum_type_count, 8u)
                                       : 0u;
    snap->cc_enum_values_off = cc->enum_value_count != 0 && cc->enum_values != NULL
                                 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->enum_values, cc->enum_value_count * 8u, 8u)
                                 : 0u;
    snap->cc_members_off = cc->member_count != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->members, cc->member_count * (uint32_t)sizeof(TapeMember), 8u) : 0u;
    snap->cc_member_bucket_count = 0;
    snap->cc_member_bucket_idx_off = 0;
    snap->cc_member_buckets_off = 0;
    snap->cc_member_indexes_off = 0;
    if (cc->member_slot_count != 0)
    {
        uint16_t bidxs[2048];
        uint32_t nb = 0;
        const uint32_t nmask = cc->member_bucket_mask + 1u;
        for (uint32_t b = 0; b < nmask && nb < 2048u; b += 1u)
        {
            const TapeMemberBucket* const bk = cc->member_buckets + b;
            if ((bk->keys[0] | bk->keys[1] | bk->keys[2] | bk->keys[3]) != 0)
            {
                bidxs[nb++] = (uint16_t)b;
            }
        }
        snap->cc_member_bucket_count = nb;
        if (nb != 0)
        {
            snap->cc_member_bucket_idx_off = tape_cc_snap_push(blob, off_io, blob_cap, bidxs, nb * (uint32_t)sizeof(uint16_t), 4u);
            const uint32_t bstart = (*off_io + 63u) & ~63u;
            const uint32_t bbytes = nb * (uint32_t)sizeof(TapeMemberBucket);
            if (bstart + bbytes <= blob_cap)
            {
                TapeMemberBucket* const dst = (TapeMemberBucket*)(blob + bstart);
                for (uint32_t i = 0; i < nb; i += 1u)
                {
                    dst[i] = cc->member_buckets[bidxs[i]];
                }
                *off_io = bstart + bbytes;
                snap->cc_member_buckets_off = bstart;
            }
            else
            {
                snap->cc_member_buckets_off = UINT32_MAX;
            }
            const uint32_t istart = (*off_io + 15u) & ~15u;
            const uint32_t ibytes = nb * 4u * (uint32_t)sizeof(uint32_t);
            if (istart + ibytes <= blob_cap)
            {
                uint32_t* const idst = (uint32_t*)(blob + istart);
                for (uint32_t i = 0; i < nb; i += 1u)
                {
                    memcpy(idst + (uint64_t)i * 4u, cc->member_indexes + (uint64_t)bidxs[i] * 4u, 4u * sizeof(uint32_t));
                }
                *off_io = istart + ibytes;
                snap->cc_member_indexes_off = istart;
            }
            else
            {
                snap->cc_member_indexes_off = UINT32_MAX;
            }
        }
    }
    snap->cc_deferred_count = cc->deferred_count;
    snap->cc_deferred_used = cc->deferred_used;
    snap->cc_deferred_names_used = cc->deferred_names_used;
    snap->cc_deferred_off = cc->deferred_count != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->deferred, cc->deferred_count * (uint32_t)sizeof(TapeDeferred), 8u) : 0u;
    snap->cc_deferred_kinds_off = cc->deferred_used != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->deferred_kinds, cc->deferred_used, 8u) : 0u;
    snap->cc_deferred_data_off = cc->deferred_used != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->deferred_data, cc->deferred_used * 4u, 8u) : 0u;
    snap->cc_deferred_names_off = cc->deferred_names_used != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->deferred_names, cc->deferred_names_used * 4u, 8u) : 0u;
    snap->cc_params_off = cc->param_count != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->params, cc->param_count * 4u, 8u) : 0u;
    snap->cc_local_statics_off = cc->local_static_count != 0
                                   ? tape_cc_snap_push(blob, off_io, blob_cap, cc->local_statics, (cc->local_static_count < BUSTER_TAPE_LOCAL_STATICS ? cc->local_static_count : BUSTER_TAPE_LOCAL_STATICS) * 8u, 8u)
                                   : 0u;
    snap->cc_dotted_labels_off = cc->dotted_label_count != 0
                                   ? tape_cc_snap_push(blob, off_io, blob_cap, cc->dotted_labels, (cc->dotted_label_count < BUSTER_TAPE_DOTTED_LABELS ? cc->dotted_label_count : BUSTER_TAPE_DOTTED_LABELS) * 4u, 8u)
                                   : 0u;
    snap->cc_forward_enums_off = cc->forward_enum_count != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->forward_enums, cc->forward_enum_count * 4u, 8u) : 0u;
    snap->cc_forward_typedefs_off = cc->forward_typedef_count != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->forward_typedefs, cc->forward_typedef_count * 4u, 8u) : 0u;
    snap->cc_format_off = cc->format_count != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->format_syms, (uint32_t)(sizeof(cc->format_syms) + sizeof(cc->format_marks) + sizeof(cc->format_nonnull)), 8u) : 0u;
    snap->cc_literal_sets_off = obj->sections[TAPE_SECTION_STRINGS].used != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, cc->literal_sets, (uint32_t)sizeof(cc->literal_sets), 8u) : 0u;
    snap->cc_census_off = 0u;

    // TapeCompiled state.
    snap->obj_sym_count = obj->sym_count;
    snap->obj_names_used = obj->names_used;
    snap->obj_fixup_count = obj->fixup_count;
    snap->obj_function_count = obj->function_count;
    snap->obj_return_count = obj->return_count;
    snap->obj_alias_count = obj->alias_count;
    snap->obj_labels = obj->labels;
    _Static_assert(sizeof(snap->obj_labeled) == sizeof(obj->labeled), "a snapshot holds the unit's list of labels");
    memcpy(snap->obj_labeled, obj->labeled, sizeof(obj->labeled));
    snap->obj_tls = (uint8_t)obj->tls;
    // (The snapshot holds the fixed sections alone: one with a named section isn't taken, tape_cc_snap_eligible.)
    _Static_assert(sizeof(snap->obj_section_align) == TAPE_SECTION_COUNT * sizeof(uint32_t), "a snapshot holds the fixed sections' alignments");
    _Static_assert(sizeof(snap->obj_section_syms) == TAPE_SECTION_COUNT * sizeof(uint32_t), "a snapshot holds the fixed sections' symbols");
    memcpy(snap->obj_section_align, obj->section_align, sizeof(snap->obj_section_align));
    memcpy(snap->obj_section_syms, obj->section_syms, sizeof(snap->obj_section_syms));
    snap->obj_syms_off = tape_cc_snap_push(blob, off_io, blob_cap, obj->syms, obj->sym_count * (uint32_t)sizeof(TapeObjSym), 16u);
    snap->obj_sym_calls_off = tape_cc_snap_push(blob, off_io, blob_cap, obj->sym_calls, obj->sym_count, 8u);
    snap->obj_names_off = obj->names_used != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, obj->names, obj->names_used, 8u) : 0u;
    snap->obj_fixups_off = obj->fixup_count != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, obj->fixups, obj->fixup_count * (uint32_t)sizeof(TapeReloc), 8u) : 0u;
    snap->obj_functions_off = obj->function_count != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, obj->functions, obj->function_count * (uint32_t)sizeof(TapeFunctionRange), 8u) : 0u;
    snap->obj_returns_off = obj->return_count != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, obj->returns, obj->return_count * (uint32_t)sizeof(uint64_t), 8u) : 0u;
    snap->obj_aliases_off = obj->alias_count != 0 ? tape_cc_snap_push(blob, off_io, blob_cap, obj->aliases, obj->alias_count * (uint32_t)sizeof(TapeReloc), 8u) : 0u;
    bool ok = snap->cc_binds_off != UINT32_MAX && snap->cc_tags_off != UINT32_MAX &&
              snap->cc_globals_off != UINT32_MAX && snap->cc_types_off != UINT32_MAX &&
              snap->cc_type_classes_off != UINT32_MAX && snap->cc_enum_types_off != UINT32_MAX && snap->cc_enum_type_classes_off != UINT32_MAX &&
              snap->cc_enum_values_off != UINT32_MAX && snap->cc_members_off != UINT32_MAX &&
              snap->cc_member_bucket_idx_off != UINT32_MAX && snap->cc_member_buckets_off != UINT32_MAX && snap->cc_member_indexes_off != UINT32_MAX &&
              snap->cc_deferred_off != UINT32_MAX && snap->cc_deferred_kinds_off != UINT32_MAX &&
              snap->cc_deferred_data_off != UINT32_MAX && snap->cc_deferred_names_off != UINT32_MAX &&
              snap->cc_params_off != UINT32_MAX && snap->cc_local_statics_off != UINT32_MAX && snap->cc_dotted_labels_off != UINT32_MAX &&
              snap->cc_forward_enums_off != UINT32_MAX && snap->cc_forward_typedefs_off != UINT32_MAX && snap->cc_format_off != UINT32_MAX &&
              snap->cc_literal_sets_off != UINT32_MAX && snap->cc_census_off != UINT32_MAX &&
              snap->obj_syms_off != UINT32_MAX && snap->obj_sym_calls_off != UINT32_MAX && snap->obj_names_off != UINT32_MAX &&
              snap->obj_fixups_off != UINT32_MAX && snap->obj_functions_off != UINT32_MAX && snap->obj_returns_off != UINT32_MAX && snap->obj_aliases_off != UINT32_MAX;
    for (uint32_t s = 0; ok && s < TAPE_SECTION_COUNT; s += 1u)
    {
        const uint32_t used = s == TAPE_SECTION_TEXT ? (uint32_t)(cc->cp - cc->text) : (uint32_t)obj->sections[s].used;
        snap->obj_sec_used[s] = used;
        snap->obj_reloc_counts[s] = obj->reloc_counts[s];
        snap->obj_sec_off[s] = 0;
        snap->obj_reloc_off[s] = 0;
        if (used != 0 && s != TAPE_SECTION_BSS && s != TAPE_SECTION_TBSS)
        {
            snap->obj_sec_off[s] = tape_cc_snap_push(blob, off_io, blob_cap, obj->sections[s].bytes, used, 16u);
            ok = snap->obj_sec_off[s] != UINT32_MAX;
        }
        if (ok && obj->reloc_counts[s] != 0)
        {
            snap->obj_reloc_off[s] = tape_cc_snap_push(blob, off_io, blob_cap, obj->relocs[s], obj->reloc_counts[s] * (uint32_t)sizeof(TapeReloc), 8u);
            ok = snap->obj_reloc_off[s] != UINT32_MAX;
        }
    }
    return ok;
}

static void tape_cc_clear_sparse_ids(CTapeLaneCache* cache, uint32_t next_snap_idx)
{
    TapeLaneSpans* const ls = &cache->spans;
    TapeValue* const bindings = (TapeValue*)ls->bindings;
    uint32_t* const tags = ls->tags;
    uint32_t* const tag_marks = ls->tag_marks;
    uint32_t* const globals = ls->globals;
    bindings[0] = (TapeValue){ 0 };
    cache->cc_snap_bind_undo_count = 0u;
    cache->cc_snap_tag_undo_count = 0u;
    cache->cc_snap_global_undo_count = 0u;
    if (__builtin_expect(cache->cc_dirty_overflow, 0))
    {
        const uint32_t n = cache->cc_dirty_id_n;
        if (n != 0u)
        {
            memset(bindings, 0, (size_t)n * sizeof(TapeValue));
            memset(tags, 0, (size_t)n * 4u);
            memset(tag_marks, 0, (size_t)n * 4u);
            memset(globals, 0, (size_t)n * 4u);
        }
        cache->cc_dirty_overflow = false;
        cache->cc_dirty_bind_count = 0u;
        cache->cc_dirty_tag_count = 0u;
        cache->cc_dirty_global_count = 0u;
        cache->cc_dirty_id_n = 0u;
        cache->cc_active_snap = next_snap_idx;
    }
    else
    {
        const TapeValue zero_val = { 0 };
        const uint32_t bc = cache->cc_dirty_bind_count;
        const uint32_t* const bids = cache->cc_dirty_bind_ids;
        for (uint32_t i = 0u; i < bc; i += 1u)
        {
            bindings[bids[i]] = zero_val;
        }
        cache->cc_dirty_bind_count = 0u;
        const uint32_t tc = cache->cc_dirty_tag_count;
        const uint32_t* const tids = cache->cc_dirty_tag_ids;
        for (uint32_t i = 0u; i < tc; i += 1u)
        {
            const uint32_t id = tids[i];
            tags[id] = 0u;
            tag_marks[id] = 0u;
        }
        cache->cc_dirty_tag_count = 0u;
        const uint32_t gc = cache->cc_dirty_global_count;
        const uint32_t* const gids = cache->cc_dirty_global_ids;
        for (uint32_t i = 0u; i < gc; i += 1u)
        {
            globals[gids[i]] = 0u;
        }
        cache->cc_dirty_global_count = 0u;
        const uint32_t prev_snap = cache->cc_active_snap;
        if (prev_snap != UINT32_MAX && prev_snap != next_snap_idx && prev_snap < cache->snap_count)
        {
            const TapePreambleSnap* const ps = cache->snaps + prev_snap;
            const uint8_t* const pblob = cache->blob_pool + ps->blob_offset;
            if (ps->cc_bind_count != 0u)
            {
                const TapeSnapCCBind* const pbs = (const TapeSnapCCBind*)(pblob + ps->cc_binds_off);
                for (uint32_t i = 0u; i < ps->cc_bind_count; i += 1u)
                {
                    bindings[pbs[i].id] = zero_val;
                }
            }
            if (ps->cc_tag_count != 0u)
            {
                const TapeSnapCCTag* const pts = (const TapeSnapCCTag*)(pblob + ps->cc_tags_off);
                for (uint32_t i = 0u; i < ps->cc_tag_count; i += 1u)
                {
                    tags[pts[i].id] = 0u;
                    tag_marks[pts[i].id] = 0u;
                }
            }
            if (ps->cc_global_count != 0u)
            {
                const TapeSnapCCGlobal* const pgs = (const TapeSnapCCGlobal*)(pblob + ps->cc_globals_off);
                for (uint32_t i = 0u; i < ps->cc_global_count; i += 1u)
                {
                    globals[pgs[i].id] = 0u;
                }
            }
        }
        cache->cc_dirty_id_n = 0u;
        cache->cc_active_snap = next_snap_idx;
    }
}

static void tape_cc_flush_dirty(CTapeLaneCache* cache)
{
    TapeLaneSpans* const ls = &cache->spans;
    tape_cc_clear_sparse_ids(cache, UINT32_MAX);
    cache->cc_snap_type_count = 0u;
    cache->cc_snap_enum_type_count = 0u;
    cache->cc_snap_types_dirty = true;
    cache->cc_snap_enum_types_dirty = true;
    cache->cc_snap_members_dirty = true;
    cache->cc_snap_binds_dirty = true;
    cache->cc_snap_tags_dirty = true;
    cache->cc_snap_globals_dirty = true;
    if (cache->cc_dirty_type_count != 0u)
    {
        memset(ls->types, 0, (size_t)cache->cc_dirty_type_count * sizeof(TapeType));
        memset(ls->type_classes, 0, cache->cc_dirty_type_count);
        cache->cc_dirty_type_count = 0u;
    }
    if (cache->cc_dirty_enum_type_count != 0u)
    {
        memset((TapeType*)ls->types + BUSTER_TAPE_ENUM_FIRST, 0, (size_t)cache->cc_dirty_enum_type_count * sizeof(TapeType));
        memset(ls->type_classes + BUSTER_TAPE_ENUM_FIRST, 0, cache->cc_dirty_enum_type_count);
        cache->cc_dirty_enum_type_count = 0u;
    }
    if (cache->cc_dirty_member_buckets != 0u)
    {
        memset(ls->member_buckets, 0, (size_t)cache->cc_dirty_member_buckets * sizeof(TapeMemberBucket));
        cache->cc_dirty_member_buckets = 0u;
    }
    if (cache->cc_dirty_sym_count != 0u)
    {
        memset(ls->syms, 0, (size_t)cache->cc_dirty_sym_count * sizeof(TapeObjSym));
        memset(ls->sym_calls, 0, cache->cc_dirty_sym_count);
        cache->cc_dirty_sym_count = 0u;
    }
    for (uint32_t s = TAPE_SECTION_TEXT; s < TAPE_SECTION_COUNT; s += 1u)
    {
        if (cache->cc_dirty_sec_used[s] != 0u)
        {
            memset(ls->section_bytes[s], 0, cache->cc_dirty_sec_used[s]);
            cache->cc_dirty_sec_used[s] = 0u;
        }
    }
}

static __attribute__((noinline)) void tape_cc_snap_load_full_ids(TapeCC* cc, CTapeLaneCache* cache, const TapePreambleSnap* snap, uint32_t snap_idx, const uint8_t* blob)
{
    tape_cc_clear_sparse_ids(cache, snap_idx);
    cache->cc_snap_binds_dirty = false;
    cache->cc_snap_tags_dirty = false;
    cache->cc_snap_globals_dirty = false;
    if (snap->cc_bind_count != 0u)
    {
        const TapeSnapCCBind* const sbs = (const TapeSnapCCBind*)(blob + snap->cc_binds_off);
        TapeValue* const dst_b = cc->bindings;
        for (uint32_t i = 0u; i < snap->cc_bind_count; i += 1u)
        {
            memcpy(dst_b + sbs[i].id, sbs[i].val, sizeof(TapeValue));
        }
    }
    if (snap->cc_tag_count != 0u)
    {
        const TapeSnapCCTag* const sts = (const TapeSnapCCTag*)(blob + snap->cc_tags_off);
        uint32_t* const dst_t = cc->tags;
        uint32_t* const dst_tm = cc->tag_marks;
        for (uint32_t i = 0u; i < snap->cc_tag_count; i += 1u)
        {
            dst_t[sts[i].id] = sts[i].tag;
            dst_tm[sts[i].id] = sts[i].mark;
        }
    }
    if (snap->cc_global_count != 0u)
    {
        const TapeSnapCCGlobal* const sgs = (const TapeSnapCCGlobal*)(blob + snap->cc_globals_off);
        uint32_t* const dst_g = cc->globals;
        for (uint32_t i = 0u; i < snap->cc_global_count; i += 1u)
        {
            dst_g[sgs[i].id] = sgs[i].sym;
        }
    }
}

static void tape_cc_snap_restore_cc(TapeCC* cc, CTapeLaneCache* cache, const TapePreambleSnap* snap, uint32_t snap_idx)
{
    TapeCompiled* const obj = cc->compiled;
    const uint8_t* const blob = cache->blob_pool + snap->blob_offset;

    // Restore fixed builtin IDs block in one memcpy.
    memcpy((uint8_t*)cc + offsetof(TapeCC, id_va_start), cache->cc_builtin_ids, cache->cc_builtin_ids_len);
    // Restore TapeCC fields.
    cc->type_count = snap->cc_type_count;
    cc->enum_type_count = snap->cc_enum_type_count;
    cc->enum_value_count = snap->cc_enum_value_count;
    cc->member_count = snap->cc_member_count;
    cc->member_bucket_mask = snap->cc_member_bucket_mask;
    cc->member_slot_count = snap->cc_member_slot_count;
    cc->param_count = snap->cc_param_count;
    cc->static_counter = snap->cc_static_counter;
    cc->local_static_count = snap->cc_local_static_count;
    cc->dotted_label_count = snap->cc_dotted_label_count;
    cc->forward_enum_count = snap->cc_forward_enum_count;
    cc->forward_typedef_count = snap->cc_forward_typedef_count;
    cc->format_count = snap->cc_format_count;
    cc->transparent_count = snap->cc_transparent_count;
    memcpy(cc->transparent_types, snap->cc_transparent_types, sizeof(cc->transparent_types));
    memcpy(cc->transparent_unions, snap->cc_transparent_unions, sizeof(cc->transparent_unions));
    memcpy(cc->transparent_names, snap->cc_transparent_names, sizeof(cc->transparent_names));
    cc->declared_alignment = snap->cc_declared_alignment;
    cc->atomic_alignment_limit = snap->cc_atomic_alignment_limit;
    cc->underaligned_members = snap->cc_underaligned_members;
    cc->packed_records = snap->cc_packed_records;
    cc->packed_view_count = snap->cc_packed_view_count;
    memcpy(cc->packed_view_bases, snap->cc_packed_view_bases, sizeof(cc->packed_view_bases));
    memcpy(cc->packed_views, snap->cc_packed_views, sizeof(cc->packed_views));
    cc->pack = snap->cc_pack;
    cc->symbol_hooks = snap->cc_symbol_hooks;
    cc->fp_depth = snap->cc_fp_depth;
    memcpy(cc->fp_stack, snap->cc_fp_stack, sizeof(cc->fp_stack));
    cc->fp_used = snap->cc_fp_used;
    cc->nonnull = snap->cc_nonnull != 0;
    cc->visibility = snap->cc_visibility;
    cc->visibility_used = snap->cc_visibility_used != 0;
    cc->visibility_depth = snap->cc_visibility_depth;
    memcpy(cc->visibility_stack, snap->cc_visibility_stack, sizeof(cc->visibility_stack));
    cc->census_ready = 0u;
    cc->seq_mods = snap->cc_seq_mods;
    cc->calls = snap->cc_calls;
    cc->last = snap->cc_last;
    cc->last_sizeof_type = snap->cc_last_sizeof_type;
#if !BUSTER_TAPE_VARIANT
    memcpy(cc->typedef_bloom, snap->cc_typedef_bloom, sizeof(cc->typedef_bloom));
#endif

    // Sparse O(delta) cleanup + zero-copy same-snapshot restore of persistent TapeCC/TapeCompiled tables (#4638).
    const bool same_cc = snap_idx != UINT32_MAX && snap_idx == cache->cc_active_snap && !cache->cc_dirty_overflow;
    if (same_cc)
    {
        const TapeValue zero_val = { 0 };
        TapeValue* const dst_b = cc->bindings;
        uint32_t* const dst_t = cc->tags;
        uint32_t* const dst_tm = cc->tag_marks;
        uint32_t* const dst_g = cc->globals;
        if (!cache->cc_snap_binds_dirty)
        {
            const uint32_t uc = cache->cc_snap_bind_undo_count;
            for (uint32_t i = uc; i > 0u; i -= 1u)
            {
                const TapeSnapCCBind* const u = cache->cc_snap_bind_undo + (i - 1u);
                memcpy(dst_b + u->id, u->val, sizeof(TapeValue));
            }
            const uint32_t bc = cache->cc_dirty_bind_count;
            const uint32_t* const bids = cache->cc_dirty_bind_ids;
            for (uint32_t i = 0u; i < bc; i += 1u)
            {
                dst_b[bids[i]] = zero_val;
            }
            if (snap->cc_bind_count != 0u)
            {
                const TapeSnapCCBind* const sbs0 = (const TapeSnapCCBind*)(blob + snap->cc_binds_off);
                if (sbs0->id == 0u)
                {
                    memcpy(dst_b, sbs0->val, sizeof(TapeValue));
                }
                else
                {
                    dst_b[0] = zero_val;
                }
            }
            else
            {
                dst_b[0] = zero_val;
            }
        }
        else
        {
            dst_b[0] = zero_val;
            const uint32_t bc = cache->cc_dirty_bind_count;
            const uint32_t* const bids = cache->cc_dirty_bind_ids;
            for (uint32_t i = 0u; i < bc; i += 1u)
            {
                dst_b[bids[i]] = zero_val;
            }
            if (snap->cc_bind_count != 0u)
            {
                const TapeSnapCCBind* const sbs = (const TapeSnapCCBind*)(blob + snap->cc_binds_off);
                for (uint32_t i = 0u; i < snap->cc_bind_count; i += 1u)
                {
                    memcpy(dst_b + sbs[i].id, sbs[i].val, sizeof(TapeValue));
                }
            }
        }
        cache->cc_dirty_bind_count = 0u;
        cache->cc_snap_bind_undo_count = 0u;
        cache->cc_snap_binds_dirty = false;

        if (!cache->cc_snap_tags_dirty)
        {
            const uint32_t uc = cache->cc_snap_tag_undo_count;
            for (uint32_t i = uc; i > 0u; i -= 1u)
            {
                const TapeSnapCCTag u = cache->cc_snap_tag_undo[i - 1u];
                dst_t[u.id] = u.tag;
                dst_tm[u.id] = u.mark;
            }
            const uint32_t tc = cache->cc_dirty_tag_count;
            const uint32_t* const tids = cache->cc_dirty_tag_ids;
            for (uint32_t i = 0u; i < tc; i += 1u)
            {
                const uint32_t id = tids[i];
                dst_t[id] = 0u;
                dst_tm[id] = 0u;
            }
        }
        else
        {
            const uint32_t tc = cache->cc_dirty_tag_count;
            const uint32_t* const tids = cache->cc_dirty_tag_ids;
            for (uint32_t i = 0u; i < tc; i += 1u)
            {
                const uint32_t id = tids[i];
                dst_t[id] = 0u;
                dst_tm[id] = 0u;
            }
            if (snap->cc_tag_count != 0u)
            {
                const TapeSnapCCTag* const sts = (const TapeSnapCCTag*)(blob + snap->cc_tags_off);
                for (uint32_t i = 0u; i < snap->cc_tag_count; i += 1u)
                {
                    dst_t[sts[i].id] = sts[i].tag;
                    dst_tm[sts[i].id] = sts[i].mark;
                }
            }
        }
        cache->cc_dirty_tag_count = 0u;
        cache->cc_snap_tag_undo_count = 0u;
        cache->cc_snap_tags_dirty = false;

        if (!cache->cc_snap_globals_dirty)
        {
            const uint32_t uc = cache->cc_snap_global_undo_count;
            for (uint32_t i = uc; i > 0u; i -= 1u)
            {
                const TapeSnapCCGlobal u = cache->cc_snap_global_undo[i - 1u];
                dst_g[u.id] = u.sym;
            }
            const uint32_t gc = cache->cc_dirty_global_count;
            const uint32_t* const gids = cache->cc_dirty_global_ids;
            for (uint32_t i = 0u; i < gc; i += 1u)
            {
                dst_g[gids[i]] = 0u;
            }
        }
        else
        {
            const uint32_t gc = cache->cc_dirty_global_count;
            const uint32_t* const gids = cache->cc_dirty_global_ids;
            for (uint32_t i = 0u; i < gc; i += 1u)
            {
                dst_g[gids[i]] = 0u;
            }
            if (snap->cc_global_count != 0u)
            {
                const TapeSnapCCGlobal* const sgs = (const TapeSnapCCGlobal*)(blob + snap->cc_globals_off);
                for (uint32_t i = 0u; i < snap->cc_global_count; i += 1u)
                {
                    dst_g[sgs[i].id] = sgs[i].sym;
                }
            }
        }
        cache->cc_dirty_global_count = 0u;
        cache->cc_snap_global_undo_count = 0u;
        cache->cc_snap_globals_dirty = false;
        cache->cc_dirty_id_n = 0u;
    }
    else
    {
        tape_cc_snap_load_full_ids(cc, cache, snap, snap_idx, blob);
    }
    if (!same_cc || cache->cc_snap_types_dirty)
    {
        memcpy(cc->types, blob + snap->cc_types_off, (size_t)snap->cc_type_count * sizeof(TapeType));
        memcpy(cc->type_classes, blob + snap->cc_type_classes_off, snap->cc_type_count);
    }
    cache->cc_snap_type_count = snap->cc_type_count;
    cache->cc_snap_types_dirty = false;
    if (cache->cc_dirty_type_count > snap->cc_type_count)
    {
        const uint32_t tail = cache->cc_dirty_type_count - snap->cc_type_count;
        memset(cc->types + snap->cc_type_count, 0, (size_t)tail * sizeof(TapeType));
        memset(cc->type_classes + snap->cc_type_count, 0, tail);
    }
    cache->cc_dirty_type_count = 0u;
    if (snap->cc_enum_type_count != 0 && (!same_cc || cache->cc_snap_enum_types_dirty))
    {
        memcpy(cc->types + BUSTER_TAPE_ENUM_FIRST, blob + snap->cc_enum_types_off, (size_t)snap->cc_enum_type_count * sizeof(TapeType));
        memcpy(cc->type_classes + BUSTER_TAPE_ENUM_FIRST, blob + snap->cc_enum_type_classes_off, snap->cc_enum_type_count);
    }
    cache->cc_snap_enum_type_count = snap->cc_enum_type_count;
    cache->cc_snap_enum_types_dirty = false;
    if (cache->cc_dirty_enum_type_count > snap->cc_enum_type_count)
    {
        const uint32_t tail = cache->cc_dirty_enum_type_count - snap->cc_enum_type_count;
        memset(cc->types + BUSTER_TAPE_ENUM_FIRST + snap->cc_enum_type_count, 0, (size_t)tail * sizeof(TapeType));
        memset(cc->type_classes + BUSTER_TAPE_ENUM_FIRST + snap->cc_enum_type_count, 0, tail);
    }
    cache->cc_dirty_enum_type_count = 0u;
    if (snap->cc_enum_value_count != 0)
    {
        cc->enum_values = cache->spans.enum_values;
        if (!same_cc)
        {
            memcpy(cc->enum_values, blob + snap->cc_enum_values_off, (size_t)snap->cc_enum_value_count * 8u);
        }
    }
    if (snap->cc_member_count != 0 && !same_cc)
    {
        memcpy(cc->members, blob + snap->cc_members_off, (size_t)snap->cc_member_count * sizeof(TapeMember));
    }
    if (!same_cc || cache->cc_snap_members_dirty)
    {
        if (cache->cc_dirty_member_buckets != 0u)
        {
            memset(cc->member_buckets, 0, (size_t)cache->cc_dirty_member_buckets * sizeof(TapeMemberBucket));
            cache->cc_dirty_member_buckets = 0u;
        }
        if (snap->cc_member_bucket_count != 0)
        {
            const uint16_t* const bidxs = (const uint16_t*)(blob + snap->cc_member_bucket_idx_off);
            const TapeMemberBucket* const bks = (const TapeMemberBucket*)(blob + snap->cc_member_buckets_off);
            const uint32_t* const idxs = (const uint32_t*)(blob + snap->cc_member_indexes_off);
            for (uint32_t i = 0; i < snap->cc_member_bucket_count; i += 1u)
            {
                cc->member_buckets[bidxs[i]] = bks[i];
                memcpy(cc->member_indexes + (uint64_t)bidxs[i] * 4u, idxs + (uint64_t)i * 4u, 4u * sizeof(uint32_t));
            }
        }
        cache->cc_snap_members_dirty = false;
    }
    if (snap->cc_deferred_count != 0)
    {
        const TapeLaneSpans* const ls = &cache->spans;
        cc->deferred = (TapeDeferred*)ls->deferred;
        cc->deferred_kinds = ls->deferred_kinds;
        cc->deferred_data = ls->deferred_data;
        cc->deferred_names = ls->deferred_names;
        cc->deferred_body_kinds = ls->deferred_body_kinds;
        cc->deferred_body_data = ls->deferred_body_data;
        cc->deferred_body_pairs = ls->deferred_body_pairs;
        cc->raw_func_kinds = ls->raw_func_kinds;
        cc->raw_func_data = ls->raw_func_data;
        cc->deferred_scan.capacity = BUSTER_TAPE_DEFERRED_TOKENS;
        cc->deferred_scan.blocks = (TapeScanBlock*)ls->deferred_scan_blocks;
        cc->deferred_scan.whole = 1;
        cc->deferred_capacity = BUSTER_TAPE_DEFERRED_MAX;
        cc->deferred_token_capacity = BUSTER_TAPE_DEFERRED_TOKENS;
        cc->deferred_count = snap->cc_deferred_count;
        cc->deferred_used = snap->cc_deferred_used;
        cc->deferred_names_used = snap->cc_deferred_names_used;
        memcpy(cc->deferred, blob + snap->cc_deferred_off, (size_t)snap->cc_deferred_count * sizeof(TapeDeferred));
        if (!same_cc)
        {
            if (snap->cc_deferred_used != 0)
            {
                memcpy(cc->deferred_kinds, blob + snap->cc_deferred_kinds_off, snap->cc_deferred_used);
                memcpy(cc->deferred_data, blob + snap->cc_deferred_data_off, (size_t)snap->cc_deferred_used * 4u);
            }
            if (snap->cc_deferred_names_used != 0)
            {
                memcpy(cc->deferred_names, blob + snap->cc_deferred_names_off, (size_t)snap->cc_deferred_names_used * 4u);
            }
        }
    }
    if (snap->cc_param_count != 0 && !same_cc)
    {
        memcpy(cc->params, blob + snap->cc_params_off, (size_t)snap->cc_param_count * 4u);
    }
    if (snap->cc_local_static_count != 0)
    {
        const uint32_t lc = snap->cc_local_static_count < BUSTER_TAPE_LOCAL_STATICS ? snap->cc_local_static_count : BUSTER_TAPE_LOCAL_STATICS;
        memcpy(cc->local_statics, blob + snap->cc_local_statics_off, (size_t)lc * 8u);
    }
    if (snap->cc_dotted_label_count != 0)
    {
        const uint32_t dc = snap->cc_dotted_label_count < BUSTER_TAPE_DOTTED_LABELS ? snap->cc_dotted_label_count : BUSTER_TAPE_DOTTED_LABELS;
        memcpy(cc->dotted_labels, blob + snap->cc_dotted_labels_off, (size_t)dc * 4u);
    }
    if (snap->cc_forward_enum_count != 0)
    {
        memcpy(cc->forward_enums, blob + snap->cc_forward_enums_off, (size_t)snap->cc_forward_enum_count * 4u);
    }
    if (snap->cc_forward_typedef_count != 0)
    {
        memcpy(cc->forward_typedefs, blob + snap->cc_forward_typedefs_off, (size_t)snap->cc_forward_typedef_count * 4u);
    }
    if (snap->cc_format_count != 0)
    {
        memcpy(cc->format_syms, blob + snap->cc_format_off, sizeof(cc->format_syms) + sizeof(cc->format_marks) + sizeof(cc->format_nonnull));
    }
    if (snap->cc_literal_sets_off != 0)
    {
        memcpy(cc->literal_sets, blob + snap->cc_literal_sets_off, sizeof(cc->literal_sets));
    }

    // Restore TapeCompiled state.
    obj->sym_count = snap->obj_sym_count;
    obj->names_used = snap->obj_names_used;
    obj->fixup_count = snap->obj_fixup_count;
    obj->function_count = snap->obj_function_count;
    obj->return_count = snap->obj_return_count;
    obj->alias_count = snap->obj_alias_count;
    obj->labels = snap->obj_labels;
    memcpy(obj->labeled, snap->obj_labeled, sizeof(obj->labeled));
    obj->tls = snap->obj_tls != 0;
    memcpy(obj->section_align, snap->obj_section_align, sizeof(snap->obj_section_align));
    memcpy(obj->section_syms, snap->obj_section_syms, sizeof(snap->obj_section_syms));
    memcpy(obj->syms, blob + snap->obj_syms_off, (size_t)snap->obj_sym_count * sizeof(TapeObjSym));
    memcpy(obj->sym_calls, blob + snap->obj_sym_calls_off, snap->obj_sym_count);
    if (cache->cc_dirty_sym_count > snap->obj_sym_count)
    {
        const uint32_t tail = cache->cc_dirty_sym_count - snap->obj_sym_count;
        memset(obj->syms + snap->obj_sym_count, 0, (size_t)tail * sizeof(TapeObjSym));
        memset(obj->sym_calls + snap->obj_sym_count, 0, tail);
    }
    cache->cc_dirty_sym_count = 0u;
    if (snap->obj_names_used != 0 && !same_cc)
    {
        memcpy(obj->names, blob + snap->obj_names_off, snap->obj_names_used);
    }
    if (snap->obj_fixup_count != 0)
    {
        memcpy(obj->fixups, blob + snap->obj_fixups_off, (size_t)snap->obj_fixup_count * sizeof(TapeReloc));
    }
    if (snap->obj_function_count != 0)
    {
        memcpy(obj->functions, blob + snap->obj_functions_off, (size_t)snap->obj_function_count * sizeof(TapeFunctionRange));
    }
    if (snap->obj_return_count != 0)
    {
        memcpy(obj->returns, blob + snap->obj_returns_off, (size_t)snap->obj_return_count * sizeof(uint64_t));
    }
    if (snap->obj_alias_count != 0)
    {
        memcpy(obj->aliases, blob + snap->obj_aliases_off, (size_t)snap->obj_alias_count * sizeof(TapeReloc));
    }
    for (uint32_t s = 0; s < TAPE_SECTION_COUNT; s += 1u)
    {
        obj->sections[s].used = snap->obj_sec_used[s];
        obj->reloc_counts[s] = snap->obj_reloc_counts[s];
        if (s != TAPE_SECTION_BSS && s != TAPE_SECTION_TBSS)
        {
            if (snap->obj_sec_used[s] != 0)
            {
                memcpy(obj->sections[s].bytes, blob + snap->obj_sec_off[s], snap->obj_sec_used[s]);
            }
            if (cache->cc_dirty_sec_used[s] > snap->obj_sec_used[s])
            {
                memset(obj->sections[s].bytes + snap->obj_sec_used[s], 0, cache->cc_dirty_sec_used[s] - snap->obj_sec_used[s]);
            }
            cache->cc_dirty_sec_used[s] = 0u;
        }
        if (snap->obj_reloc_counts[s] != 0)
        {
            memcpy(obj->relocs[s], blob + snap->obj_reloc_off[s], (size_t)snap->obj_reloc_counts[s] * sizeof(TapeReloc));
        }
    }
    cc->cp = cc->text + snap->obj_sec_used[TAPE_SECTION_TEXT];
}

static void tape_cc_reset_cached(TapeCC* cc, TapeCompiled* obj, const Tape* tape, CTapeLaneCache* cache)
{
    TapeLaneSpans* const ls = &cache->spans;
    const uint32_t id_n = tape->names != NULL ? tape->names->count + 32u : 64u;
    const uint64_t cp_used = (cc != NULL && cc->text != NULL && cc->cp > cc->text) ? (uint64_t)(cc->cp - cc->text) : 0u;
    if (cc != NULL)
    {
        if (cc->bail != NULL || cc->scope_depth != 0u || cc->undo_count != 0u)
        {
            cache->cc_dirty_overflow = true;
        }
        // Defer dense table zeroing to next unit's snap restore (tail-only zeroing eliminates redundant memset+memcpy, #4638).
        if (id_n > cache->cc_dirty_id_n)
        {
            cache->cc_dirty_id_n = id_n;
        }
        for (uint32_t i = 0u; i < cc->census_marked_count; i += 1u)
        {
            ls->census[cc->census_marked[i]] = 0u;
        }
        if (cc->type_count + 1u > cache->cc_dirty_type_count)
        {
            cache->cc_dirty_type_count = cc->type_count + 1u;
        }
        if (cc->enum_type_count > cache->cc_dirty_enum_type_count)
        {
            cache->cc_dirty_enum_type_count = cc->enum_type_count;
        }
        const bool cur_is_other = cc->member_buckets == (TapeMemberBucket*)ls->member_buckets_other;
        const uint32_t main_dirty = cur_is_other ? cc->member_buckets_other_used : (cc->member_slot_count != 0 ? cc->member_bucket_mask + 1u : 0u);
        const uint32_t other_dirty = cur_is_other ? (cc->member_bucket_mask + 1u) : cc->member_buckets_other_used;
        if (main_dirty > cache->cc_dirty_member_buckets)
        {
            cache->cc_dirty_member_buckets = main_dirty;
        }
        if (cache->cc_active_snap == UINT32_MAX || cache->cc_active_snap >= cache->snap_count ||
            cc->member_buckets_other_used != 0u ||
            cc->member_slot_count != cache->snaps[cache->cc_active_snap].cc_member_slot_count ||
            cc->member_bucket_mask != cache->snaps[cache->cc_active_snap].cc_member_bucket_mask)
        {
            cache->cc_snap_members_dirty = true;
        }
        if (other_dirty != 0u)
        {
            if (other_dirty <= 4096u)
            {
                memset(ls->member_buckets_other, 0, (size_t)other_dirty * sizeof(TapeMemberBucket));
            }
            else
            {
                (void)madvise(ls->member_buckets_other, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * sizeof(TapeMemberBucket), MADV_DONTNEED);
                (void)madvise(ls->member_indexes_other, (uint64_t)BUSTER_TAPE_MEMBER_BUCKETS_MAX * 4u * 4u, MADV_DONTNEED);
            }
        }
        if (cc->sym_targets_used && obj != NULL && obj->sym_count != 0)
        {
            memset(ls->sym_targets, 0, (size_t)obj->sym_count * 8u);
        }
        // Zero TapeCC header + used tail tables without faulting untouched tail arrays.
        if (cc->asm_local_count != 0)
        {
            const uint32_t n = cc->asm_local_count < BUSTER_TAPE_ASM_LOCALS ? cc->asm_local_count : BUSTER_TAPE_ASM_LOCALS;
            memset(cc->asm_locals, 0, (size_t)n * sizeof(cc->asm_locals[0]));
        }
        if (cc->forward_enum_count != 0)
        {
            const uint32_t n = cc->forward_enum_count < BUSTER_TAPE_FORWARD_ENUMS ? cc->forward_enum_count : BUSTER_TAPE_FORWARD_ENUMS;
            memset(cc->forward_enums, 0, (size_t)n * sizeof(cc->forward_enums[0]));
        }
        if (cc->forward_typedef_count != 0)
        {
            const uint32_t n = cc->forward_typedef_count < BUSTER_TAPE_FORWARD_TYPEDEFS ? cc->forward_typedef_count : BUSTER_TAPE_FORWARD_TYPEDEFS;
            memset(cc->forward_typedefs, 0, (size_t)n * sizeof(cc->forward_typedefs[0]));
        }
        if (cc->local_static_count != 0)
        {
            const uint32_t n = cc->local_static_count < BUSTER_TAPE_LOCAL_STATICS ? cc->local_static_count : BUSTER_TAPE_LOCAL_STATICS;
            memset(cc->local_statics, 0, (size_t)n * sizeof(cc->local_statics[0]));
        }
        if (cc->dotted_label_count != 0)
        {
            const uint32_t n = cc->dotted_label_count < BUSTER_TAPE_DOTTED_LABELS ? cc->dotted_label_count : BUSTER_TAPE_DOTTED_LABELS;
            memset(cc->dotted_labels, 0, (size_t)n * sizeof(cc->dotted_labels[0]));
        }
        if (cc->target_calls)
        {
            memset(cc->target_hashes, 0, sizeof(cc->target_hashes));
            memset(cc->target_answers, 0, sizeof(cc->target_answers));
            memset(cc->target_pair_callers, 0, sizeof(cc->target_pair_callers));
            memset(cc->target_pair_callees, 0, sizeof(cc->target_pair_callees));
            memset(cc->target_pair_answers, 0, sizeof(cc->target_pair_answers));
        }
        if (cc->wide_offset_count != 0)
        {
            memset(cc->wide_offsets, 0, sizeof(cc->wide_offsets));
            memset(cc->wide_owners, 0, sizeof(cc->wide_owners));
            memset(cc->wide_relocs, 0, sizeof(cc->wide_relocs));
        }
        if (cc->format_count != 0)
        {
            memset(cc->format_syms, 0, sizeof(cc->format_syms));
            memset(cc->format_marks, 0, sizeof(cc->format_marks));
            memset(cc->format_nonnull, 0, sizeof(cc->format_nonnull));
        }
        if (obj != NULL && obj->sections[TAPE_SECTION_STRINGS].used != 0)
        {
            memset(cc->literal_sets, 0, sizeof(cc->literal_sets));
        }
        // (#4252's, past format_nonnull: the list of the unit's placed symbols, which lives past persistent_end, and a
        // format's conditional arms.)
        memset((uint8_t*)cc + offsetof(TapeCC, builtin_made_zeros), 0, offsetof(TapeCC, cleanups) - offsetof(TapeCC, builtin_made_zeros));
        cc->aligned_local_count = 0;
        cc->cleanups = NULL;
        cc->pretty = NULL;
        cc->vlas = NULL;
        cc->vla_names = NULL;
        cc->vla_name_count = 0;
#if BUSTER_TAPE_DWARF
        cc->lines = NULL;
        cc->line_files = NULL;
        cc->replay_lines = NULL;
        cc->replay_files = NULL;
        cc->dwarf = NULL;
#endif
#if BUSTER_TAPE_WALL
        cc->wall = NULL;
#endif
#if BUSTER_TAPE_REPORT
        if (cc->report != NULL && cc->report->used != 0)
        {
            memset(cc->report->text, 0, cc->report->used);
        }
        cc->report = NULL;
        cc->report_pending = 0;
        if (cc->report_str_plus_count != 0)
        {
            memset(cc->report_str_plus_types, 0, sizeof(cc->report_str_plus_types));
            cc->report_str_plus_count = 0;
        }
#endif
#if BUSTER_TAPE_CACHE && !BUSTER_TAPE_VARIANT
        if (cc->decl_rec_active)
        {
            cache->headers[cache->decl_rec->entry_idx].decl_state = BUSTER_TAPE_HDECL_DISABLED;
            cc->decl_rec_active = false;
        }
        for (uint32_t ri = 0; ri < cache->decl_replay_count; ri += 1u)
        {
            const uint32_t eidx = cache->decl_replays[ri].entry_idx;
            if (eidx < cache->header_count && cache->headers[eidx].decl_state == BUSTER_TAPE_HDECL_IN_PROGRESS)
            {
                cache->headers[eidx].decl_state = BUSTER_TAPE_HDECL_UNTRIED;
            }
        }
#endif
        memset(cc, 0, offsetof(TapeCC, values));
        memset((uint8_t*)cc + offsetof(TapeCC, vector_pending), 0, offsetof(TapeCC, asm_locals) - offsetof(TapeCC, vector_pending));
    }
    if (obj != NULL)
    {
        if (obj->sym_count > cache->cc_dirty_sym_count)
        {
            cache->cc_dirty_sym_count = obj->sym_count;
        }
        for (uint32_t s = TAPE_SECTION_TEXT; s < TAPE_SECTION_COUNT; s += 1u)
        {
            if (s != TAPE_SECTION_BSS && s != TAPE_SECTION_TBSS)
            {
                uint64_t dirty = obj->sections[s].used;
                if (s == TAPE_SECTION_TEXT && cp_used > dirty)
                {
                    dirty = cp_used;
                }
                if (dirty != 0)
                {
                    const uint64_t pad = s == TAPE_SECTION_TEXT ? 256u : 4096u;
                    const uint64_t z = dirty + pad;
                    if (z <= (UINT64_C(1) << 19))
                    {
                        if ((uint32_t)z > cache->cc_dirty_sec_used[s])
                        {
                            cache->cc_dirty_sec_used[s] = (uint32_t)z;
                        }
                    }
                    else
                    {
                        (void)madvise(ls->section_bytes[s], (z + 4095u) & ~UINT64_C(4095), MADV_DONTNEED);
                        cache->cc_dirty_sec_used[s] = 0u;
                    }
                }
            }
        }
    }
    // Reset any dynamic extra spans allocated past persistent_end: keep <=256 KB warm via memset (zero page faults).
    if (cache->arena.used > ls->persistent_end)
    {
        const uint64_t dirty = cache->arena.used - ls->persistent_end;
        if (dirty <= (UINT64_C(1) << 18))
        {
            memset(cache->arena.base + ls->persistent_end, 0, dirty);
        }
        else
        {
            const uint64_t extra = (dirty + 4095u) & ~UINT64_C(4095);
            (void)madvise(cache->arena.base + ls->persistent_end, extra, MADV_DONTNEED);
        }
        cache->arena.used = ls->persistent_end;
    }
    cache->arena.small_base = NULL;
    cache->arena.small_size = 0;
    cache->arena.small_used = 0;
    cache->arena.huge = false;
}
#endif // BUSTER_TAPE_CACHE

#endif
