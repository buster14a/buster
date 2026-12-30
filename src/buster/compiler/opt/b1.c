// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path B1 shared Frontend -> WfOptIr lowering core (#5520, #5523 Opt-2.2):
//   - Module-level O(N + R) global/rodata/bss/symbol/reloc importer from WfEngine to WfOptModule.
//   - Unified WfB1Val representation and exact C17 semantic IR emission primitives
//     (conversions, arithmetic, pointers, bitfields, aggregates, atomics, variadics, calls, strings).
//   - Zero Sweep 1 optimizations (strict minimal IR construction scope for B1 bake-off).
//   - Compiled ONLY when BUSTER_WF_OPT == 1 (+0 B impact on -O0 buster-cc).
//   - Zero recursion, single return per function, zero extra glibc symbols.
#pragma once

#include <buster/compiler/opt/ir.c>

#if defined(__clang__) && defined(__x86_64__)
#define BUSTER_WF_OPT_B1_HOT __attribute__((noinline, section(".text.wf_opt_b1")))
#define BUSTER_WF_OPT_B1_OS __attribute__((noinline, section(".text.wf_opt_b1"), minsize))
#define BUSTER_WF_OPT_B1_WARM __attribute__((noinline, section(".text.wf_opt_b1_cold")))
#define BUSTER_WF_OPT_B1_COLD_OZ __attribute__((noinline, section(".text.wf_opt_b1_cold"), minsize))
#if defined(__ELF__)
#define BUSTER_WF_OPT_B1_RARE_OZ __attribute__((noinline, cold, preserve_most, aligned(16), section(".wf_opt_agg")))
#define BUSTER_WF_OPT_B1_PROMO_OZ __attribute__((noinline, cold, aligned(16), section(".wf_opt_agg")))
#define BUSTER_WF_OPT_B1_WARM_PM __attribute__((noinline, preserve_most, aligned(16), section(".wf_opt_agg")))
#define BUSTER_WF_OPT_B1_SCAL_OZ __attribute__((noinline, cold, preserve_most, minsize, aligned(16), section(".wf_opt_promo_s")))
#else
#define BUSTER_WF_OPT_B1_RARE_OZ __attribute__((noinline, cold))
#define BUSTER_WF_OPT_B1_PROMO_OZ __attribute__((noinline, cold))
#define BUSTER_WF_OPT_B1_WARM_PM __attribute__((noinline))
#define BUSTER_WF_OPT_B1_SCAL_OZ __attribute__((noinline, cold, preserve_most))
#endif
#else
#define BUSTER_WF_OPT_B1_HOT __attribute__((noinline))
#define BUSTER_WF_OPT_B1_OS __attribute__((noinline))
#define BUSTER_WF_OPT_B1_WARM __attribute__((noinline))
#define BUSTER_WF_OPT_B1_COLD_OZ __attribute__((noinline, cold))
#define BUSTER_WF_OPT_B1_RARE_OZ __attribute__((noinline, cold))
#define BUSTER_WF_OPT_B1_PROMO_OZ __attribute__((noinline, cold))
#define BUSTER_WF_OPT_B1_WARM_PM __attribute__((noinline))
#define BUSTER_WF_OPT_B1_SCAL_OZ __attribute__((noinline, cold))
#endif

// ---------------------------------------------------------------------------
// 1. B1 Refusal Codes, Stats & Module Context
// ---------------------------------------------------------------------------

enum WfB1Refusal
{
    WF_B1_OK = 0,
    WF_B1_REFUSE_OOM = 1,
    WF_B1_REFUSE_COMPLEX_TYPE = 2,
    WF_B1_REFUSE_VECTOR_OP = 3,
    WF_B1_REFUSE_UNSUPPORTED_BUILTIN = 4,
    WF_B1_REFUSE_UNSUPPORTED_EXPR = 5,
    WF_B1_REFUSE_UNSUPPORTED_STMT = 6,
    WF_B1_REFUSE_ADDR_TAKEN_SSA = 7,
    WF_B1_REFUSE_SSA_FINALIZE = 8,
    WF_B1_REFUSE_CAP_EXCEEDED = 9,
    WF_B1_REFUSE_COUNT = 10,
};

typedef struct WfB1Stats WfB1Stats;
struct WfB1Stats
{
    uint32_t total_fns;
    uint32_t covered_fns;
    uint32_t refused_fns;
    uint64_t total_body_toks;
    uint64_t covered_body_toks;
    uint64_t total_ir_insts;
    uint64_t total_ir_blocks;
    uint32_t refusal_counts[WF_B1_REFUSE_COUNT];
};

typedef struct WfB1DataSymSpan WfB1DataSymSpan;
struct WfB1DataSymSpan
{
    uint32_t off;
    uint32_t end;
    uint32_t ir_sym;
};

typedef struct WfB1SpanTable WfB1SpanTable;
struct WfB1SpanTable
{
    WfB1DataSymSpan* spans;
    uint32_t count;
    uint32_t last_off;
    bool unsorted;
};

// 64-byte single-cache-line direct-call callee descriptor (lazily populated once per called function!).
typedef struct WfB1DirectFn WfB1DirectFn;
struct WfB1DirectFn
{
    uint32_t callee_sym;
    uint32_t ret_wty;
    uint32_t ret_opt_ty;
    uint32_t call_meta_base;
    uint32_t ptys[8];
    uint16_t fixed_params;
    uint8_t ret_ir_ty;
    uint8_t fast_ok; // 1 = direct prototyped non-variadic <= 8 non-agg params & non-agg ret; 2 = slow
    bool may_take;   // a call may take the function's body (wf_inl_body)
    bool no_return;  // a call doesn't come back
    uint8_t pad[10];
};
_Static_assert(sizeof(WfB1DirectFn) == 64u, "WfB1DirectFn must fit in one 64-byte cache line");

enum WfInlState
{
    WF_INL_NEW = 0,
    WF_INL_OPEN = 1,   // it or its callees are being lowered: a call of it is recursion
    WF_INL_CALLED = 2, // its calls stay calls
    WF_INL_TAKEN = 3,  // its body goes into its callers, or into some of them (WF_INL_FEW, WF_INL_LOOPS)
};

enum WfInlFlag
{
    WF_INL_GOTO = 1u,     // its blocks may form a loop with two entries
    WF_INL_OWN_DATA = 2u, // it has a static object or its name
    WF_INL_MAY = 4u,      // nothing in its declarations keeps its calls, and it is always_inline or may be small enough
    WF_INL_NEEDED = 8u,   // always_inline, and nothing defines it but inline (C17 6.7.4p7): its calls have nothing to call
    WF_INL_ALWAYS = 16u,  // always_inline: its size and the place of the call don't matter
    WF_INL_FEW = 32u,     // an ordinary one whose calls are so few that those by its name may take it
    WF_INL_LOOPS = 64u,       // an ordinary one that a call in a loop may take
    WF_INL_NOTED = 128u,      // the last two of its masks have been made
    WF_INL_HAS_BACK = 256u,   // has a CFG back-edge (cached once by wf_inl_note_ways)
    WF_INL_NO_UNROLL = 512u,  // wf_inl_find_loops found no unrollable reducible loops
    WF_INL_IRRED = 1024u,     // wf_inl_find_loops saw an irreducible back-edge target
    WF_INL_AGG_HOMES = 2048u, // non-always_inline promoted callee with homes; skip inlining into large callers
    WF_INL_PTR_PARAM = 4096u, // callee has at least one pointer parameter
};

// The masks of a body's rows, one behind the other from WfInlFn.masks on. A body of one block has only the first.
enum WfInlMask
{
    WF_INL_MORE,     // they need more than a copy
    WF_INL_FOLDS,    // their value may follow from their operands'
    WF_INL_CONSTANT, // an integer or a function's address
    WF_INL_ADDRESS,  // the latter
    WF_INL_OBJECT,   // an object in the frame
    // Made once something is known of a row:
    WF_INL_SHARED,   // an operation that folds, a branch or a home's write in another block uses them
    WF_INL_PINNED,   // a two-way phi's operands, which its predecessors must have
    WF_INL_MASKS,
};

// A function of the unit as a callee (compiler/opt/b1_inline.c), by its index in the capture store.
typedef struct WfInlFn WfInlFn;
struct WfInlFn
{
    uint32_t func;    // its finished rows in the module, or UINT32_MAX
    uint32_t masks;   // of its rows (enum WfInlMask), in WfInline.masks, and behind them its ways (wf_inl_note_ways)
    uint32_t returning; // WfInlBody's two for a body of which nothing is known
    uint32_t tail;
    uint32_t lists;   // its vectors made of lanes, in WfInline.lists
    uint32_t list_count;
    uint32_t through; // how many calls through a pointer it has
    uint32_t objects; // and in the frame, the one for its value included
    uint32_t bytes;   // of the frame that they take
    uint32_t uses;    // the calls of it by its name that the unit has
    uint32_t calls;   // the functions of the unit that it calls by their names, in WfInline.calls
    uint32_t call_count;
    uint32_t loops;   // cached reducible-loop tables in WfInline.masks, or 0 if not yet computed
    uint16_t flags;   // enum WfInlFlag
    uint8_t state;    // enum WfInlState
};

// A vector that B1 made of lanes, which are rows, by the rows [first, end).
typedef struct WfInlList WfInlList;
struct WfInlList
{
    uint32_t wty;
    uint32_t lanes; // in WfInline.lanes, all that the type has
    uint32_t first;
    uint32_t end;
    uint32_t ptr;    // the row with its object's address, or BUSTER_WF_IR_VAL_NONE for one in a register
    uint32_t result; // the row that it is, if it is in a register
};

// The rows, blocks and variables that a function's calls may bring.
typedef struct WfInlRoom WfInlRoom;
struct WfInlRoom
{
    uint32_t insts;
    uint32_t blocks;
    uint32_t vars;
    uint32_t objects;
    uint32_t ordinary; // the rows of those that aren't always_inline
};

// One entry into a reducible loop during wf_inl_look_ahead: tracks its unrolled iterations and collapses back to FIRST_STATE if it
// doesn't terminate within the budget or hits an unknown exit branch.
typedef struct WfInlLoopInst WfInlLoopInst;
struct WfInlLoopInst
{
    uint32_t hdr;
    uint32_t parent_gen;
    uint32_t first_state;
    uint32_t first_gen;
    uint32_t next_for_hdr;
    uint32_t iters;
    uint32_t kept_rows;
    uint32_t raw_rows;
    bool merged;
    bool top_exit;
};

// State-specialization tables allocated in WfInline.room only when unrolling a body with reducible loops (#6293).
typedef struct WfInlSpec WfInlSpec;
struct WfInlSpec
{
    uint64_t* dead;         // states abandoned by collapsed loops
    // Per-block scratch for the state currently looked at or copied:
    uint64_t* cur_known;
    uint64_t* cur_address;
    uint64_t* cur_values;
    uint32_t cur_off;
    uint32_t cur_end;
    // State-specialization graph tables:
    uint32_t state_count;
    uint32_t state_cap;
    uint32_t* state_block;  // original block k for state u
    uint32_t* state_gen;
    uint32_t* state_next;   // next state of the same original block
    uint32_t* hdr_next;     // next header state of the same loop instance
    uint32_t* block_first;  // first state of original block k, or UINT32_MAX
    uint32_t* block_copies; // reachable state count per original block
    uint32_t* block_loops;  // first loop instance for header block k, or UINT32_MAX
    uint64_t* block_looked; // original blocks looked at at least once
    uint32_t* edge_off;     // for a WAYS state u, offset into edges[] (length g->blocks[k].succ_count)
    uint32_t* edges;
    uint32_t edge_used;
    uint32_t edge_cap;
    uint8_t* phi_from;      // bit 0: pred0 reaches u; bit 1: pred1 reaches u
    uint32_t* pred0_state;
    uint32_t* pred1_state;
    // Reducible loop tree of g:
    uint32_t* loop_hdr;     // innermost reducible loop header containing block k, or UINT32_MAX
    uint32_t* parent_hdr;   // enclosing reducible loop header of header h, or UINT32_MAX
    uint64_t* is_header;
    uint64_t* hdr_exits;    // loop header or latch blocks that have an edge exiting their loop
    // Dynamic generation and loop-instance tables:
    uint32_t* gen_hdr;
    uint32_t* gen_parent;
    uint32_t* gen_loop;
    uint32_t* gen_next_hdr;
    uint64_t* gen_dead;
    uint32_t gen_count;
    WfInlLoopInst* loops;
    uint32_t loop_count;
    // Copy-out state order and duplicated cross-block/PHI2 SSA variable maps:
    uint32_t cur_state;     // state currently being copied
    uint32_t* rpo;          // reachable head states in RPO order
    uint32_t rpo_count;
    uint32_t rpo_at;
    uint32_t* row_vars;     // caller SSA vars for cross-block rows of duplicated blocks and duplicated/multi-pred PHI2s
    uint64_t* row_vars_mask;
    uint64_t* phi_vars_mask;
    uint64_t* bring_mask;   // left_out | row_vars_mask when unrolled
    uint64_t* base_todo;
    uint64_t* cross_block;
    bool unrolled;          // at least one reachable block has > 1 state
    bool overflow;          // state/edge table cap hit during unrolling
};

// What the arguments of one call say of a body of several blocks (wf_inl_look_ahead). A block can run if a way leads there on which
// each branch on a known value goes the way that it says. Loops with known trip counts create one state per iteration up to a budget.
typedef struct WfInlAhead WfInlAhead;
struct WfInlAhead
{
    uint64_t* reached;      // states that can run (or blocks when spec == NULL)
    uint64_t* again;        // of these, the ones to look at, and those that have been
    uint64_t* looked;
    uint32_t* next;         // the only state that can follow each, BUSTER_WF_INL_WAYS or BUSTER_WF_INL_STOP
    uint32_t* into;         // how many ways lead into each state
    uint64_t* known;        // rows with one value across all states of their block, and of these addresses of functions and places
    uint64_t* address;
    uint64_t* values;       // value of each, function symbol, or BUSTER_WF_INL_PLACE and place. NULL if only constants are known
    uint64_t* home_known;   // of each state, what is known of the homes at its beginning
    uint64_t* home_address;
    uint64_t* home_values;
    uint64_t* out;          // and at the end of the state that is looked at: two masks, then the values
    WfInlSpec* spec;        // loop state-specialization tables, or NULL for 1 state per block
    uint32_t words;         // 0 if the homes aren't followed
    uint32_t lanes;
    bool blind;             // nothing is, neither homes nor arguments
};

// A body that is being copied. The ones that it stands in lie below it on the stack (WfInline.bodies).
typedef struct WfInlBody WfInlBody;
struct WfInlBody
{
    const WfOptFunc* g;
    const uint64_t* masks;
    uint32_t mask_words;
    uint32_t fi;             // by its index in the capture store
    uint32_t mark;           // where its tables begin in WfInline.room
    uint32_t block;          // the block that is being copied, its next row and its last
    uint32_t row;
    uint32_t last;
    uint32_t folds;          // how many constants have had their users looked for
    uint32_t args;           // the arguments of the call that is about to take a body: how many, in the caller's list behind its last call's
    uint32_t value;          // of the whole body, once it is DONE
    uint32_t result;         // the variable that several returns write, or UINT32_MAX
    uint32_t object;         // or the object that they write, OBJECT_OFF bytes behind this row
    uint32_t object_off;
    uint32_t used;           // where its objects begin in WfInline.used
    uint32_t piece; // BUSTER_WF_IR_PIECE if the object holds a vector, else 0
    bool done;
    bool one;                // one block
    bool whole;              // or one after the other, which stand in the caller's current block: the map has the homes' values
    bool first;              // the block that is being copied goes on in the one that the body began in
    uint32_t* map;           // where each row is in the caller, then each home as the caller's current block has it
    uint64_t* todo;          // the rows that need more than a copy
    uint64_t* left_out;      // rows that are constants and get no place until something needs one, or NULL
    const WfInlList* lists;  // its vectors made of lanes, and the next one
    const WfInlList* list;
    const WfInlList* lists_end;
    // For several blocks
    uint32_t* homes;         // the variable that each home is, or UINT32_MAX
    uint32_t* params;        // the caller's variable that each parameter is read from in every block, or UINT32_MAX. NULL if none is
    uint32_t* writes;        // the values that a block's end gives the homes
    uint64_t* often;         // the homes that are written more than once
    uint32_t* held;          // what the map has only for the caller's current block
    uint32_t held_count;
    uint64_t* joined;        // the states that go on where the only one before them ends
    uint64_t* heads;         // the others that are left to copy, but for TAIL
    uint32_t returning;      // the state with the only return that can run, or UINT32_MAX
    uint32_t tail;           // the one from which on it goes there without a branch
    uint32_t exit;           // the caller's block behind the body, if the returns don't lead there by themselves
    uint32_t* starts;        // where each state begins and ends in the caller
    uint32_t* ends;
    WfInlAhead ahead;
};

// An object in the frame of the function that is being lowered, which bodies can use one after the other.
typedef struct WfInlObject WfInlObject;
struct WfInlObject
{
    uint32_t row; // it begins OFF bytes behind this address
    uint32_t off;
    uint32_t size;
    uint32_t align;
};

// Which ordinary functions go into their callers, by their size: the rows that they have, and CALL more for each call that is left in them,
// since that is where the time goes.
typedef struct WfInlRule WfInlRule;
struct WfInlRule
{
    uint32_t call;
    uint32_t rows; // everywhere
    uint32_t loop; // in a loop
    uint32_t few;  // where the unit's calls of it bring no more than COST rows together
    int32_t cost;
};

typedef struct WfInline WfInline;
struct WfInline
{
    WfOptIrArena arena;
    WfInlFn* fns;  // NULL where no function of the unit may go into others
    uint32_t last; // the function that was lowered last
    WfInlRoom needs; // the one being lowered
    const WfInlRule* rule; // NULL where ordinary functions stay calls
    uint64_t* masks;
    uint32_t mask_used;
    uint32_t mask_cap;
    WfInlList* lists;
    uint32_t list_count;
    uint32_t list_cap;
    uint32_t* lanes;
    uint32_t lane_count;
    uint32_t lane_cap;
    uint32_t* calls;     // functions, by their index in FNS
    uint32_t call_used;
    uint32_t call_cap;
    uint32_t* fn_of_sym; // by a symbol of the module, its function in FNS plus one, once that goes into its callers
    WfInlBody* bodies;   // those that are being copied, and room for their tables
    uint64_t* room;
    uint32_t room_used;
    uint8_t fn_flags;    // of the function being lowered
    uint32_t grown;      // the rows that ordinary functions have brought it, and the most that they may
    uint32_t most;
    uint32_t frame;      // and the bytes of its frame
    uint32_t sym_cap;    // how many symbols FN_OF_SYM has: the functions of the unit are among them, and symbols behind them aren't functions of it
    WfInlObject* used;   // the objects of the bodies on the stack
    uint32_t used_count;
    WfInlObject* left;   // those that ended bodies have left
    uint32_t left_count;
};

// Lowers function FNS[AT], whose callers are the ones before it, with wf_inl_lower.
typedef void WfInlRead(void* data, const uint32_t* fns, uint32_t at);

// What a struct's members need when one is looked up.
enum
{
    WF_B1_STRUCT_OPT_TYPES = 1u, // the optimizer's types of them
    WF_B1_STRUCT_LATE = 2u,      // to ask whether its body comes behind the function that is being read
    WF_B1_STRUCT_UNCHECKED = 4u, // its body was still tokens at module init; scan fields once when first read
    WF_B1_STRUCT_VOL_KNOWN = 8u, // wf_b1_struct_has_volatile_cold has cached WF_B1_STRUCT_VOL_YES for this struct
    WF_B1_STRUCT_VOL_YES = 16u,  // direct or nested volatile member present (or bounded walk hit limit)
};

#define BUSTER_WF_B1_LIBRARY 24u

#define BUSTER_WF_B1_SPLIT_MAX_FIELDS 4u
#define BUSTER_WF_B1_SPLIT_MAX_BYTES 16u

typedef struct WfB1StructSplit WfB1StructSplit;
struct WfB1StructSplit
{
    uint8_t state;      // 0 = unchecked, 1 = not scalarizable, 2 = scalarizable
    uint8_t nfields;    // 1 .. BUSTER_WF_B1_SPLIT_MAX_FIELDS
    uint8_t size;       // 1 .. BUSTER_WF_B1_SPLIT_MAX_BYTES
    uint8_t sysv_cls;   // WF_SYSV_INT .. WF_SYSV_PAD_SSE if reg-ABI <= 16B, else 0
    uint8_t has_nested; // 1 if flattened from nested sub-structs
    uint8_t pad0[3];
    uint8_t off[BUSTER_WF_B1_SPLIT_MAX_FIELDS];
    uint8_t ir_ty[BUSTER_WF_B1_SPLIT_MAX_FIELDS];
    uint32_t wf_ty[BUSTER_WF_B1_SPLIT_MAX_FIELDS];
};

// The module before the first static local, which may precede the label table.
// The inliner declines functions with their own data, so no other body can
// refer to these objects when the function has to be retried.
typedef struct WfB1StaticMark WfB1StaticMark;
struct WfB1StaticMark
{
    uint32_t owner; // the function's symbol plus one
    uint32_t syms;
    uint32_t strings;
    uint32_t bytes;
    uint32_t relocs;
    uint32_t libraries;
    uint32_t calls;
    uint32_t params;
    uint32_t funcs;
    uint32_t static_loc_seq;
    uint32_t anon_str_seq;
    WfOptSymbol function;
};

typedef struct WfB1ModuleCtx WfB1ModuleCtx;
struct WfB1ModuleCtx
{
    WfEngine* eng;
    WfOptModule* mod;
    WfOptSsaBuilder* ssa;
    WfOptIrArena map_arena;
    WfOptIrArena saved_ssa_scratch;
    bool ssa_borrowed_tok_kind;

    uint32_t* ident_to_sym;
    uint32_t ident_cap;
    uint32_t* objsym_to_sym;
    uint32_t objsym_cap;
    uint32_t* fn_desc_to_sym;
    uint32_t fn_desc_cap;
    uint32_t* ident_to_fn_desc;
    uint16_t* ident_fn_cache; // 0 = uncached; >= 1 = index into fn_cache[]
    WfB1DirectFn* fn_cache;
    uint32_t fn_cache_count;
    uint32_t fn_cache_cap;
    uint32_t* fn_worklist;
    uint8_t* fn_desc_queued;
    uint32_t fn_work_head;
    uint32_t fn_work_tail;

    WfB1SpanTable data_spans;
    WfB1SpanTable bss_spans;
    WfB1SpanTable tdata_spans;
    bool has_thread_locals; // some symbol is BUSTER_WF_IR_SYM_TLS
    bool has_returns_twice; // or BUSTER_WF_IR_SYM_RETURNS_TWICE
    char refusal[80];       // a refusal's message that names something

    // Persistent O(1) ident_id -> 16-byte local binding array (reset in O(touched) via loc_dirty[] per function!).
    WfB1LocFast* loc_fast;
    uint8_t* struct_has_opt_meta; // WF_B1_STRUCT_OPT_TYPES and WF_B1_STRUCT_LATE for each struct of the file
    uint32_t struct_meta_cap;

    // Reusable per-function label/undo/dirty slab (allocated once per unit -> 0 allocs in wf_b1_fn_ctx_begin!).
    uint32_t* fn_lbl_ident;
    uint32_t* fn_lbl_bb;
    uint8_t* fn_lbl_defined;
    uint8_t* fn_lbl_addr_taken;
    void* fn_loc_undo;
    uint32_t* fn_loc_dirty;
    uint32_t fn_loc_cap;

    uint32_t sym_rodata;
    uint32_t sym_data_anon;
    uint32_t sym_bss_anon;
    uint32_t anon_str_seq;
    uint32_t static_loc_seq;
    const char* last_refusal; // why the last function was refused, or NULL
    uint8_t last_refused;     // enum WfB1Refusal of the last function
    bool last_unread;         // its `unread`
    uint8_t* referred;        // by identifier: whether some function read so far names it (enum WfOptReferred), or NULL
    uint32_t referred_cap;
    bool roomy;               // reserve eight times what a function's tokens say it needs
    uint32_t insts_before;    // mod->insts_used and mod->arena.used before the last function
    size_t arena_before;
    bool log_refusals;
    bool skip_finalize;
    WfB1Stats stats;
    WfInline inl;

    // The library functions that builtins have called, by the address of their name in B1, and their symbols (wf_b1_library_sym). Few units have
    // any, so they are behind what every call reads.
    const char* library_names[BUSTER_WF_B1_LIBRARY];
    uint32_t library_syms[BUSTER_WF_B1_LIBRARY];
    uint32_t library_count;
    WfB1StaticMark statics;
    uint16_t* split_idx;
    WfB1StructSplit* split_pool;
    uint32_t* split_pool_sids;
    uint32_t split_idx_cap;
    uint32_t split_pool_count;
    uint32_t split_pool_cap;
    uint32_t split_slot_count;
    uint32_t split_opt_ty;
    uint32_t asm_scan_gen;
    uint32_t asm_target_count;
    uint64_t asm_len_mask;
    uint64_t asm_b0_mask;
    uint32_t asm_weak_gen;
    uint32_t asm_weak_asm_gen;
    uint32_t asm_weak_count;
    uint64_t asm_weak_len_mask;
    uint64_t asm_weak_b0_mask;
    uint32_t split_sids[16];
    WfB1StructSplit split_slots[16];
    uint32_t asm_target_offs[64];
    uint32_t asm_weak_ids[64];
};

// ---------------------------------------------------------------------------
// 2. Unified 16-Byte B1 Expression Value Representation (2-Register SysV ABI!)
// ---------------------------------------------------------------------------

#ifndef BUSTER_WF_B1_VAL_DEFINED
#define BUSTER_WF_B1_VAL_DEFINED
enum WfB1ValKind
{
    WF_B1_V_NONE = 0,
    WF_B1_V_SSA = 1,      // rvalue SSA draft instruction ID in `u` (lo32)
    WF_B1_V_IMM_I = 2,    // integer immediate in `(int64_t)u`
    WF_B1_V_IMM_F = 3,    // float/double bits in `u`
    WF_B1_V_VAR = 4,      // local variable (`u` lo32 = WfOptSsaBuilder var_id)
    WF_B1_V_ADDR = 5,     // lvalue address (`u` lo32 = SSA ptr draft ID, hi32 = int32_t disp)
    WF_B1_V_SYM = 6,      // global data symbol (`u` lo32 = mod sym_id, hi32 = int32_t disp)
    WF_B1_V_BF_ADDR = 7,  // bitfield at SSA ptr (`u` lo32 = ptr, hi32 = disp; bitfield off/w in `wf_ty`)
    WF_B1_V_BF_SYM = 8,   // bitfield at global symbol (`u` lo32 = sym_id, hi32 = disp; off/w in `wf_ty`)
    WF_B1_V_BF_VAR = 9,   // bitfield at stack-homed local var (`u` lo32 = var_id, hi32 = disp; off/w in `wf_ty`)
    WF_B1_V_FN_SYM = 10,  // function symbol (`u` lo32 = mod sym_id, hi32 = ident_id for WfFnSig lookup)
    WF_B1_V_SSA_I1 = 11,  // lazy i1 boolean comparison result (materializes zext to its int, or long, only when used as a value)
    WF_B1_V_IMM_F80 = 12, // f64_pool index in `u` for an exact long double immediate
};

typedef struct WfB1Val WfB1Val;
struct WfB1Val
{
    uint64_t u;     // IMM_I/F: imm64; SSA/VAR: id; ADDR/SYM/BF_*: (disp << 32) | id; FN_SYM: (ident_id << 32) | sym_id
    uint32_t wf_ty; // Wavefront C17 type handle (encodes bitfield offset/width for BF_*)
    uint32_t meta;  // bits 0..3: kind; bits 4..7: mem_flags (VOLATILE|MO); bits 8..31: opt_ty
};
_Static_assert(sizeof(WfB1Val) == 16u, "WfB1Val must be 16 bytes for SysV 2-register return/pass");
#endif

static inline uint8_t wf_b1_v_kind(WfB1Val v)
{
    return (uint8_t)(v.meta & 0x0Fu);
}
static inline uint16_t wf_b1_v_mfl(WfB1Val v)
{
    return (uint16_t)(v.meta & 0xF0u);
}
static inline uint32_t wf_b1_v_opt_ty(WfB1Val v)
{
    return v.meta >> 8;
}
static inline uint32_t wf_b1_v_id(WfB1Val v)
{
    return (uint32_t)v.u;
}
static inline int32_t wf_b1_v_disp(WfB1Val v)
{
    return (int32_t)(v.u >> 32);
}
static inline uint32_t wf_b1_v_fn_ident(WfB1Val v)
{
    return (uint32_t)(v.u >> 32);
}
static inline int64_t wf_b1_v_imm(WfB1Val v)
{
    return (int64_t)v.u;
}
static inline WfB1Val wf_b1_v_none(void)
{
    WfB1Val v = { 0u, 0u, 0u };
    return v;
}
static inline WfB1Val wf_b1_v_make_addr(uint8_t kind, uint32_t id, int32_t disp, uint32_t wty, uint32_t opt_ty, uint16_t mfl)
{
    WfB1Val v = { ((uint64_t)(uint32_t)disp << 32) | (uint64_t)id, wty,
                  (uint32_t)(kind & 0x0Fu) | ((uint32_t)mfl & 0xF0u) | (opt_ty << 8) };
    return v;
}
// A function's name has the type of its result, for a call. With this bit beside it no path for integers takes the name of a function
// that returns one for such a value. The type words of C end below it.
#define BUSTER_WF_B1_TY_FUNCTION_NAME UINT32_C(0x80000000)
// Set in WfB1Val.meta on a WF_B1_V_FN_SYM after unary `&` of an always_inline function (#6151): keeps `(&f)(x)`
// direct/inlined without emitting a SYMADDR while rejecting `&(&f)` as taking the address of an rvalue.
#define BUSTER_WF_B1_FN_ADDR_TAKEN UINT32_C(0x80)
static inline WfB1Val wf_b1_v_make_fn_sym(uint32_t sym_id, uint32_t ident_id, uint32_t wty, uint32_t opt_ty)
{
    WfB1Val v = { ((uint64_t)ident_id << 32) | (uint64_t)sym_id, wty | BUSTER_WF_B1_TY_FUNCTION_NAME,
                  (uint32_t)WF_B1_V_FN_SYM | (opt_ty << 8) };
    return v;
}
static inline WfB1Val wf_b1_v_with_disp(WfB1Val v, int32_t disp)
{
    v.u = ((uint64_t)(uint32_t)disp << 32) | (uint64_t)(uint32_t)v.u;
    return v;
}
static inline WfB1Val wf_b1_make_cmp_i1(uint32_t i1_id)
{
    return wf_b1_v_make_addr(WF_B1_V_SSA_I1, i1_id, 0, wf_ty_scalar(2u, false), 0u, 0u);
}

// The IR type of the comparison V as a value: i32, or i64 for one that is __builtin_expect's, a long.
static inline uint8_t wf_b1_i1_value_ty(WfB1Val v)
{
    return (uint8_t)(WF_IR_TY_I8 + (v.wf_ty & 3u));
}

typedef struct WfB1LocUndo WfB1LocUndo;
struct WfB1LocUndo
{
    uint32_t ident_id;
    uint32_t entered; // length of the already marked run ending at this binding
    WfB1LocFast prev;
};

typedef struct WfB1FnCtx WfB1FnCtx;
struct WfB1FnCtx
{
    WfEngine* eng;
    WfOptCtx* opt;
    WfB1ModuleCtx* mc;
    WfOptSsaBuilder* ssa;
    const WfOptFnDesc* fn_desc;

    uint32_t ret_wf_ty;
    uint32_t ret_agg_size;
    uint8_t ret_ir_ty;
    uint8_t fn_target_bits;
    bool is_main;
    bool is_variadic;
    bool calls_self;
    uint16_t fp_flags;
    uint16_t int_flags;
    uint64_t need_isa;

    // Function-local label table (ordinary goto labels & GNU &&label targets)
    uint32_t* lbl_ident;
    uint32_t* lbl_bb;
    uint8_t* lbl_defined;
    bool unread;              // some of its tokens were skipped, such as an unevaluated operand, or a constant beside a vector may be none: -O0's copy still has to check it
    uint8_t* lbl_addr_taken;
    uint32_t lbl_count;
    uint32_t lbl_cap;

    // Canonical single-hub computed goto (`goto *expr`) state (avoids K x M edge explosion in luaV_execute!)
    uint32_t ind_hub_bb;
    uint32_t ind_target_var;
    bool has_ind_br;

    // O(1) lexical local undo stack & dirty list (points into mc->loc_* persistent arrays)
    WfB1LocUndo* loc_undo;
    uint32_t loc_undo_count;
    uint32_t loc_undo_cap;
    uint32_t* loc_dirty;
    uint32_t loc_dirty_count;
    uint32_t loc_dirty_cap;
    uint32_t decl_at; // the token of the declaration that binds a name, as wf_declare_local has it

    // The names whose subscript the function assigns to or takes the address of (wf_b1_vec_ident_is_written), once looked for.
    uint32_t vec_written[16];
    uint32_t vec_written_count;
    bool vec_scanned;

    uint32_t decl_align;   // the largest alignment that the attributes of the declaration being read ask for, or 0
    uint32_t decl_alignas; // the largest nonzero `_Alignas(...)` on the declaration being read, or 0
    bool decl_has_alignas; // whether the current attribute run contained `_Alignas(...)`

    // The locals that are bound to a register, by the system call's argument that is in it (wf_sink_read_register_cold).
    uint32_t bound_var[12];
    uint8_t bound_arg[12];
    uint32_t bound_count;

    // Current block terminator tracking (prevents emitting instructions after terminator in a block)
    bool cur_terminated;

    // The next row's number behind a call that doesn't come back or a __builtin_unreachable (#6319): control doesn't get to the end
    // of a statement or an arm that has no row after it.
    uint32_t no_return_at;

    // Module symbol for this function's lazily created __func__ array object.
    uint32_t func_name_mod_sym;

    // Refusal state
    uint8_t refused;
    uint8_t split_fields_used;
    const char* refuse_msg;
};

// ---------------------------------------------------------------------------
// 3. Type, Qualifier, TBAA & Memory Order Helpers
// ---------------------------------------------------------------------------

BUSTER_WF_OPT_B1_COLD_OZ
static uint8_t wf_b1_ir_ty_from_wfty_slow(const WfEngine* eng, uint32_t base)
{
    uint8_t out = WF_IR_TY_I32;
    if ((base & BUSTER_WF_TY_VOID) != 0u && (base & BUSTER_WF_TY_PTR_MASK) == 0u)
    {
        out = WF_IR_TY_VOID;
    }
    else if ((base & BUSTER_WF_TY_STRUCT) != 0u)
    {
        const uint32_t sid = (base & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        if (sid != 0u && sid <= eng->struct_count && eng->structs[sid].is_vector)
        {
            out = eng->structs[sid].size == 16u ? WF_IR_TY_V128 : WF_IR_TY_AGG; // compiler/opt/b1_vec.c
        }
        else
        {
            out = WF_IR_TY_AGG;
        }
    }
    else if (wf_ty_is_ldouble(base))
    {
        out = WF_IR_TY_F80;
    }
    else if (wf_ty_is_f64(base))
    {
        out = WF_IR_TY_F64;
    }
    else if (wf_ty_is_float(base))
    {
        out = WF_IR_TY_F32;
    }
    else if (wf_ty_is_i128(base))
    {
        out = WF_IR_TY_I128;
    }
    else if (wf_ty_is_bool(base))
    {
        out = WF_IR_TY_I8;
    }
    else
    {
        out = (uint8_t)(WF_IR_TY_I8 + (base & 3u));
    }
    return out;
}

static inline __attribute__((always_inline)) uint8_t wf_b1_ir_ty_from_wfty(const WfEngine* eng, uint32_t wty)
{
    uint8_t out;
    const uint32_t base = wf_ty_strip_bitfield(wty);
    if (BUSTER_LIKELY((base & ~UINT32_C(7)) == 0u))
    {
        out = (uint8_t)(WF_IR_TY_I8 + (base & 3u));
    }
    else if (BUSTER_LIKELY((base & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u))
    {
        out = WF_IR_TY_PTR;
    }
    else
    {
        out = wf_b1_ir_ty_from_wfty_slow(eng, base);
    }
    return out;
}

static inline bool wf_b1_wfty_is_agg_val(const WfEngine* eng, uint32_t wty)
{
    return (wty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT &&
           wf_b1_ir_ty_from_wfty(eng, wty) == WF_IR_TY_AGG;
}

static inline bool wf_b1_wfty_is_unsigned(uint32_t wty)
{
    const uint32_t base = wf_ty_strip_bitfield(wty);
    return (base & BUSTER_WF_TY_PTR_MASK) != 0u || (base & BUSTER_WF_TY_UNSIGNED) != 0u || wf_ty_is_bool(base);
}

// The type of an argument of type wty after the default argument promotions (C17 6.5.2.2p6): float becomes double and
// an integer narrower than int becomes int; any other type stays.
static inline uint32_t wf_b1_default_arg_wty(uint32_t wty)
{
    uint32_t out = wty;
    if (wf_ty_is_float(wty) && !wf_ty_is_f64(wty))
    {
        out = wf_ty_float(true);
    }
    else if ((wty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT)) == 0u && !wf_ty_is_float(wty) &&
             !wf_ty_is_ldouble(wty) && !wf_ty_is_i128(wty) && wf_ty_size_log2(wty) < 2u)
    {
        out = wf_ty_scalar(2u, false);
    }
    return out;
}

static inline uint32_t wf_b1_pow2_align(uint32_t a)
{
    uint32_t out = a;
    if (out == 0u)
    {
        out = 1u;
    }
    else if ((out & (out - 1u)) != 0u)
    {
        uint32_t p = 1u;
        while (p < out && p < 4096u)
        {
            p <<= 1u;
        }
        out = p;
    }
    return out;
}

static inline __attribute__((always_inline)) uint32_t wf_b1_v_alias(const WfB1FnCtx* fc, WfB1Val v)
{
    uint32_t a = 0u;
    const uint32_t oty = v.meta >> 8;
    if (BUSTER_UNLIKELY(oty != 0u && fc->opt != NULL && fc->opt->cfg.strict_aliasing && oty < fc->opt->type_count))
    {
        a = fc->opt->types[oty].tbaa_class;
    }
    return a;
}

static inline __attribute__((always_inline)) uint16_t wf_b1_opt_mfl_fast(const WfOptCtx* opt, uint32_t opt_ty)
{
    uint16_t fl = 0u;
    if (BUSTER_UNLIKELY(opt_ty != 0u && opt != NULL && opt_ty < opt->type_count))
    {
        const uint8_t q = opt->types[opt_ty].quals;
        if ((q & BUSTER_WF_OPT_Q_VOLATILE) != 0u)
        {
            fl |= BUSTER_WF_IR_F_VOLATILE;
        }
        if ((q & BUSTER_WF_OPT_Q_ATOMIC) != 0u)
        {
            fl |= wf_ir_pack_mo(WF_IR_MO_SEQ_CST);
        }
    }
    return fl;
}

static inline __attribute__((always_inline)) bool wf_b1_same_ir_wty(uint32_t a, uint32_t b)
{
    const uint32_t both = a | b;
    return a == b ||
           ((a & BUSTER_WF_TY_PTR_MASK) != 0u && (b & BUSTER_WF_TY_PTR_MASK) != 0u &&
            (both & BUSTER_WF_TY_ARRAY) == 0u) ||
           (((a ^ b) == BUSTER_WF_TY_UNSIGNED) && (both & ~UINT32_C(7)) == 0u);
}

// Returns true only when opt_ty carries semantic metadata needed beyond wf_ty (TBAA, volatile/atomic anywhere in a
// pointer/array chain, or a function type / pointer to function type). When false, storing 0u in loc_opt_ty is exact.
static inline __attribute__((always_inline)) bool wf_b1_opt_ty_needs_meta(const WfOptCtx* opt, uint32_t opt_ty)
{
    bool need = false;
    if (BUSTER_UNLIKELY(opt_ty != 0u && opt != NULL && opt_ty < opt->type_count))
    {
        if (BUSTER_UNLIKELY(opt->cfg.strict_aliasing))
        {
            need = true;
        }
        else if (opt_ty > WF_OPT_TY_COMPLEX_LDOUBLE)
        {
            need = opt->types[opt_ty].meta_flags != 0u;
        }
    }
    return need;
}

// What is being read names function ID. Its own body has to be checked for that, also where nothing is left of the reference in
// the code: behind a `return`, in `if (0)`, or as a value that isn't used.
static inline void wf_b1_refer(WfB1ModuleCtx* mc, uint32_t id)
{
    if (id < mc->referred_cap && mc->referred[id] == 0u)
    {
        mc->referred[id] = 1u;
    }
}

// Something that C doesn't allow. -O0's copy of the reader finds and words it (wf_opt_codegen_word_error); if it has no such check,
// it makes the function's code.
BUSTER_WF_COLD
static void wf_b1_invalid(WfEngine* eng, const char* what)
{
    if (wf_checks_on(eng))
    {
        wf_fail_cold(eng, what);
    }
}

// Whether V is a function's name, where one can't be used.
static inline bool wf_b1_fn_name_invalid(WfEngine* eng, WfB1Val v)
{
    const bool name = wf_b1_v_kind(v) == WF_B1_V_FN_SYM;
    if (BUSTER_UNLIKELY(name))
    {
        wf_b1_invalid(eng, "a function's name used as a value");
    }
    return name;
}

// What has failed since FAILED is an error even if -O0's copy of the reader finds none.
static inline void wf_b1_error_holds(WfEngine* eng, bool failed)
{
    if (BUSTER_UNLIKELY(eng->failed != failed) && eng->b1_error == WF_B1_ERROR_ASKS)
    {
        eng->b1_error = WF_B1_ERROR_HOLDS;
    }
}

// An error that -O0's reader has no check for.
BUSTER_WF_COLD
static void wf_b1_error(WfEngine* eng, const char* what)
{
    const bool failed = eng->failed;
    if (wf_checks_on(eng))
    {
        wf_fail_cold(eng, what);
    }
    wf_b1_error_holds(eng, failed);
}

static inline bool wf_b1_is_void(uint32_t wty)
{
    return (wty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_VOID;
}

// The parameters of function ID, whose prototype may still be stored as tokens.
static inline void wf_b1_materialize_proto(WfEngine* eng, uint32_t id)
{
    if (BUSTER_UNLIKELY(eng->fn_proto_idx[id] != 0u && wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC))
    {
        wf_materialize_fn_proto_cold(eng, id);
    }
}

// Whether WTY is an _Atomic integer, float, double or pointer. A bit-field's type has its width where the mark is, and
// wf_b1_refuse_type refuses the wider types.
static inline bool wf_b1_is_atomic(uint32_t wty)
{
    return (wf_ty_is_atomic(wty) && !wf_ty_is_bitfield(wty)) || wf_ty_is_atomic_pointer(wty);
}

// The memory flags of an access to V. Its own come from the optimizer's type of the expression, which `?:`, `&`, __typeof__ and
// some members don't have (#6229). The engine's type is always there. The fast paths take no _Atomic scalar.
static inline uint16_t wf_b1_v_access(WfB1Val v)
{
    return (uint16_t)(wf_b1_v_mfl(v) | (wf_b1_is_atomic(v.wf_ty) ? wf_ir_pack_mo(WF_IR_MO_SEQ_CST) : 0u));
}

// V, an operand that isn't `&`'s, without the _Atomic of a pointer in its type (C17 6.3.2.1p2): its flags have the order of its
// load then, and its type says what it points to.
static inline WfB1Val wf_b1_plain_pointer(const WfEngine* eng, WfB1Val v)
{
    if (BUSTER_UNLIKELY(wf_ty_is_atomic_pointer(v.wf_ty)))
    {
        const uint8_t kind = wf_b1_v_kind(v);
        v.meta |= kind == WF_B1_V_VAR || kind == WF_B1_V_ADDR || kind == WF_B1_V_SYM ? wf_ir_pack_mo(WF_IR_MO_SEQ_CST) : 0u;
        v.wf_ty = wf_ty_unatomic(eng, v.wf_ty);
    }
    return v;
}

static inline void wf_b1_extract_opt_mem_meta(const WfOptCtx* opt, uint32_t opt_ty, uint16_t* out_flags, uint32_t* out_alias)
{
    uint16_t fl = 0u;
    uint32_t alias = 0u;
    if (opt != NULL && opt_ty != 0u && opt_ty < opt->type_count)
    {
        const WfOptType* const t = &opt->types[opt_ty];
        if ((t->quals & BUSTER_WF_OPT_Q_VOLATILE) != 0u)
        {
            fl |= BUSTER_WF_IR_F_VOLATILE;
        }
        if ((t->quals & BUSTER_WF_OPT_Q_ATOMIC) != 0u)
        {
            fl |= wf_ir_pack_mo(WF_IR_MO_SEQ_CST);
        }
        if (opt->cfg.strict_aliasing)
        {
            alias = t->tbaa_class;
        }
    }
    *out_flags = fl;
    *out_alias = alias;
}

static inline uint32_t wf_b1_opt_deref_ty(const WfOptCtx* opt, uint32_t opt_ty)
{
    uint32_t out = 0u;
    if (opt != NULL && opt_ty != 0u && opt_ty < opt->type_count)
    {
        const WfOptType* const t = &opt->types[opt_ty];
        if (t->kind == WF_OPT_TY_POINTER || t->kind == WF_OPT_TY_ARRAY)
        {
            out = t->target;
        }
    }
    return out;
}

static inline uint8_t wf_b1_map_gcc_memorder(int64_t mo_val, bool is_load, bool is_store)
{
    // GCC/Clang __ATOMIC_*: 0=RELAXED, 1=CONSUME, 2=ACQUIRE, 3=RELEASE, 4=ACQ_REL, 5=SEQ_CST.
    uint8_t mo = WF_IR_MO_SEQ_CST;
    switch (mo_val)
    {
        case 0: mo = WF_IR_MO_RELAXED; break;
        case 1: mo = WF_IR_MO_CONSUME; break;
        case 2: mo = WF_IR_MO_ACQUIRE; break;
        case 3: mo = WF_IR_MO_RELEASE; break;
        case 4: mo = WF_IR_MO_ACQ_REL; break;
        case 5: mo = WF_IR_MO_SEQ_CST; break;
        default: mo = WF_IR_MO_SEQ_CST; break;
    }
    if (is_load && (mo == WF_IR_MO_RELEASE || mo == WF_IR_MO_ACQ_REL))
    {
        mo = (mo == WF_IR_MO_ACQ_REL) ? WF_IR_MO_ACQUIRE : WF_IR_MO_RELAXED;
    }
    if (is_store && (mo == WF_IR_MO_CONSUME || mo == WF_IR_MO_ACQUIRE || mo == WF_IR_MO_ACQ_REL))
    {
        mo = (mo == WF_IR_MO_ACQ_REL) ? WF_IR_MO_RELEASE : WF_IR_MO_RELAXED;
    }
    return mo;
}

static inline uint16_t wf_b1_fn_fp_flags(const WfOptFnDesc* fn_desc, const WfOptCfg* cfg)
{
    uint16_t fl = 0u;
    if (fn_desc != NULL)
    {
        if (fn_desc->fp_contract == WF_OPT_FP_CONTRACT_OFF)
        {
            fl |= BUSTER_WF_IR_F_FP_CONTRACT_OFF;
        }
        else if (fn_desc->fp_contract == WF_OPT_FP_CONTRACT_FAST)
        {
            fl |= BUSTER_WF_IR_F_FP_CONTRACT_FAST;
        }
        if (fn_desc->fenv_access != 0u)
        {
            fl |= BUSTER_WF_IR_F_FP_FENV;
        }
    }
    if (cfg != NULL && cfg->fast_math)
    {
        fl |= BUSTER_WF_IR_F_FP_FAST;
    }
    return fl;
}

static inline void wf_b1_refuse(WfB1FnCtx* fc, uint8_t code, const char* msg)
{
    if (fc->refused == WF_B1_OK)
    {
        fc->refused = code;
        fc->refuse_msg = msg;
    }
}

// Refuses with WHAT and the identifier's name.
BUSTER_WF_COLD
static void wf_b1_refuse_named(WfB1FnCtx* fc, uint8_t code, const char* what, uint32_t ident_id)
{
    if (fc->refused == WF_B1_OK)
    {
        WfB1ModuleCtx* const mc = fc->mc;
        const uint32_t len = fc->eng->ident_str_len[ident_id];
        snprintf(mc->refusal, sizeof(mc->refusal), "%s %.*s", what, (int)(len < 48u ? len : 48u), (const char*)wf_ident_ptr(fc->eng, ident_id));
        wf_b1_refuse(fc, code, mc->refusal);
    }
}

// The same with TEXT, as far as it fits.
BUSTER_WF_COLD
static void wf_b1_refuse_text(WfB1FnCtx* fc, uint8_t code, const char* what, const char* text)
{
    if (fc->refused == WF_B1_OK)
    {
        snprintf(fc->mc->refusal, sizeof(fc->mc->refusal), "%s %.48s", what, text);
        wf_b1_refuse(fc, code, fc->mc->refusal);
    }
}

static inline __attribute__((always_inline)) bool wf_b1_ok(const WfB1FnCtx* fc)
{
    return fc->refused == WF_B1_OK;
}

// ---------------------------------------------------------------------------
// 4. Module Importer: WfEngine Globals, Rodata, BSS, Externs & Relocs -> WfOptModule
// ---------------------------------------------------------------------------

// The sizes that the module's tables start with for the unit. They are estimates, on which nothing but memory depends: a table that turns out
// too small grows (wf_opt_mod_grow_cold). The names are the least certain, since str_pool_used counts those that headers brought but not the main
// file's (#6396). Larger ones would move the tables apart, which costs a small unit pages (#6142).
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_opt_mod_set_caps_for_engine(WfOptModule* mod, const WfEngine* eng)
{
    const uint32_t fn_cnt = eng->opt != NULL ? eng->opt->store.fn_count : 0u;
    const uint32_t tok_tot = eng->opt != NULL ? eng->opt->store.tok_kind_used : 0u;
    const uint32_t param_tot = eng->opt != NULL ? (eng->opt->store.param_used + eng->opt->fn_sig_param_used) : 0u;
    // The inliner and the code generator clear a table with a place for each symbol in every unit, so a small one gets less room (#6460).
    const uint32_t few = 256u + (tok_tot >> 2);
    const uint32_t data_cap = mod->globals_in_object
                                  ? ((eng->src_arena_used >> 1) + 65536u)
                                  : (eng->rodata_used * 2u + eng->data_used * 2u + eng->tdata_used + (eng->src_arena_used >> 1) + 524288u);
    const uint32_t reloc_cap = mod->globals_in_object
                                   ? ((tok_tot >> 8) + 256u)
                                   : (eng->data_reloc_count + eng->init_other.reloc_count + eng->tls_reloc_count + (tok_tot >> 8) + 1024u);
    wf_opt_mod_set_caps(mod, fn_cnt + eng->sym_count * 2u + (tok_tot >> 7) + (few < 3584u ? few : 3584u), fn_cnt + 32u, param_tot + fn_cnt * 2u + 512u,
                        eng->str_pool_used + eng->sym_count * 24u + (tok_tot >> 5) + 98304u,
                        data_cap, reloc_cap);
}

// ALL: the module keeps the rows of all functions and full global bytes/relocs. Else it has room for one function at a time
// (wf_b1_drop_rows) and leaves pre-existing unit globals in WfEngine's output object (#6596).
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_opt_mod_init_for_engine(WfOptModule* mod, const WfEngine* eng, size_t arena_bytes, bool all)
{
    const uint32_t tok_tot = eng->opt != NULL ? eng->opt->store.tok_kind_used : 0u;
    memset(mod, 0, sizeof(*mod));
    bool ok = wf_opt_ir_arena_init_ex(&mod->arena, arena_bytes, false);
    if (ok)
    {
        mod->arena_orig_cap = mod->arena.cap;
        mod->globals_in_object = !all;
        wf_opt_mod_set_caps_for_engine(mod, eng);
        ok = wf_opt_mod_setup_pools(mod);
        if (!ok)
        {
            wf_opt_ir_arena_destroy(&mod->arena);
        }
    }
#ifdef MADV_HUGEPAGE
#ifndef BUSTER_WF_MADV_POPULATE_WRITE
#define BUSTER_WF_MADV_POPULATE_WRITE 23
#endif
    if (ok)
    {
        const size_t huge = (size_t)(UINT64_C(2) << 20);
        const size_t half = huge >> 1;
        const bool pop_wr = !eng->lazy_static_fns;
        // What will be touched, as measured: the longest body has more rows for a token than the average one, and the inliner keeps the rows of
        // small functions. In front are B1's tables for the unit, if they aren't behind the tokens, and B2's for one function.
        const size_t longest = eng->opt != NULL ? eng->opt->store.tok_longest : 0u;
        const bool inlines = eng->opt != NULL && !eng->opt->cfg.no_inline;
        const size_t est_rows = all ? (size_t)tok_tot * 2u / 5u : longest * 4u / 5u + (inlines ? tok_tot / 14u : 0u);
        const size_t est_tables = all ? (size_t)tok_tot * 5u : longest * 30u;
        const size_t est_inst = est_rows * sizeof(WfOptInst);
        const size_t huge_inst = est_inst >= half ? ((est_inst + half) & ~(huge - 1u)) : 0u;
        if (huge_inst != 0u && mod->insts_buf != NULL &&
            huge_inst <= (size_t)mod->insts_cap * sizeof(WfOptInst))
        {
            (void)madvise((void*)mod->insts_buf, huge_inst, MADV_HUGEPAGE);
            if (pop_wr)
            {
                (void)madvise((void*)mod->insts_buf, huge_inst, BUSTER_WF_MADV_POPULATE_WRITE);
            }
        }
        const size_t est_aux = est_rows * sizeof(WfOptInstAux);
        const size_t huge_aux = est_aux >= half ? ((est_aux + half) & ~(huge - 1u)) : 0u;
        if (huge_aux != 0u && mod->aux_buf != NULL &&
            huge_aux <= (size_t)mod->insts_cap * sizeof(WfOptInstAux))
        {
            (void)madvise((void*)mod->aux_buf, huge_aux, MADV_HUGEPAGE);
            if (pop_wr)
            {
                (void)madvise((void*)mod->aux_buf, huge_aux, BUSTER_WF_MADV_POPULATE_WRITE);
            }
        }
        const bool tok_huge = eng->opt != NULL && eng->opt->store.tok_huge;
        const size_t est_front = mod->arena.used + est_tables + (tok_huge && all ? 0u : (size_t)eng->ident_count * 26u);
        const size_t huge_front = est_front >= half ? ((est_front + half) & ~(huge - 1u)) : 0u;
        if (huge_front != 0u && huge_front <= mod->arena.cap)
        {
            (void)madvise((void*)mod->arena.base, huge_front, MADV_HUGEPAGE);
            if (pop_wr)
            {
                (void)madvise((void*)mod->arena.base, huge_front, BUSTER_WF_MADV_POPULATE_WRITE);
            }
        }
    }
#endif
    return ok;
}

BUSTER_WF_OPT_B1_COLD_OZ
static __attribute__((unused)) bool wf_opt_mod_reuse_for_engine(WfOptModule* mod, const WfEngine* eng, size_t arena_bytes, bool all)
{
    bool ok = false;
    if (mod->arena.owned && mod->arena.raw_base != NULL && mod->arena_orig_cap >= arena_bytes)
    {
        const WfOptIrArena saved_arena = mod->arena;
        const size_t saved_orig_cap = mod->arena_orig_cap;
        memset(mod, 0, sizeof(*mod));
        mod->arena = saved_arena;
        mod->arena_orig_cap = saved_orig_cap;
        mod->arena.cap = saved_orig_cap;
        wf_opt_ir_arena_reset(&mod->arena);
        mod->globals_in_object = !all;
        wf_opt_mod_set_caps_for_engine(mod, eng);
        ok = wf_opt_mod_setup_pools(mod);
    }
    else
    {
        wf_opt_mod_destroy(mod);
        ok = wf_opt_mod_init_for_engine(mod, eng, arena_bytes, all);
    }
    return ok;
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_rewind_statics(WfB1ModuleCtx* mc)
{
    WfOptModule* const mod = mc->mod;
    const WfB1StaticMark m = mc->statics;
    for (uint32_t i = 0u; i < mc->ident_cap; i += 1u)
    {
        if (mc->ident_to_sym[i] > m.syms)
        {
            mc->ident_to_sym[i] = 0u;
        }
        if (mc->ident_fn_cache[i] >= m.calls)
        {
            mc->ident_fn_cache[i] = 0u;
        }
    }
    mc->fn_cache_count = m.calls;
    mc->library_count = m.libraries;
    mc->static_loc_seq = m.static_loc_seq;
    mc->anon_str_seq = m.anon_str_seq;
    mod->param_used = m.params;
    mod->func_count = m.funcs;
    mod->syms[m.owner - 1u] = m.function;
    mod->sym_count = m.syms;
    mod->str_used = m.strings;
    mod->data_used = m.bytes;
    mod->reloc_count = m.relocs;
    mc->statics.owner = 0u;
}

// Gives back the room of the function that was lowered last. Nothing reads its rows any more.
static inline void wf_b1_drop_rows(WfB1ModuleCtx* mc)
{
    mc->mod->insts_used = mc->insts_before;
    mc->mod->arena.used = mc->arena_before;
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1_mod_ctx_init(WfB1ModuleCtx* mc, WfEngine* eng, WfOptModule* mod, WfOptSsaBuilder* ssa)
{
    bool ok = false;
    memset(mc, 0, offsetof(WfB1ModuleCtx, split_sids));
    mc->eng = eng;
    mc->mod = mod;
    mod->isa = eng->opt->cfg.isa_mask;
    mc->ssa = ssa;
    mc->sym_rodata = BUSTER_WF_IR_SYM_NONE;
    mc->sym_data_anon = BUSTER_WF_IR_SYM_NONE;
    mc->sym_bss_anon = BUSTER_WF_IR_SYM_NONE;

    const uint32_t icap = eng->ident_count + 256u;
    const uint32_t scap = eng->sym_count + 256u;
    const uint32_t fcap = (eng->opt != NULL ? eng->opt->store.fn_count : 0u) + 64u;
    const uint32_t fccap_raw = fcap + scap + 512u;
    const uint32_t fccap = fccap_raw < 65535u ? fccap_raw : 65535u;
    const bool in_obj = mod->globals_in_object;
    const size_t rel_scratch = in_obj
                                   ? 0u
                                   : (size_t)(eng->data_reloc_count + eng->init_other.reloc_count + eng->tls_reloc_count + 64u) * 24u +
                                         (size_t)(mod->sym_cap + 1024u) * 8u;
    const size_t struct_bytes = (size_t)eng->struct_count + 256u;
    const size_t tail_bytes = rel_scratch > struct_bytes ? rel_scratch : struct_bytes;
    const size_t dense_bytes = (size_t)icap * (sizeof(WfB1LocFast) + sizeof(uint32_t) * 2u + sizeof(uint16_t)) +
                               (size_t)scap * sizeof(uint32_t) +
                               (size_t)fcap * (sizeof(uint32_t) * 2u + 1u) + 4096u;
    const size_t span_tables = in_obj ? 2u : 3u;
    const size_t sparse_bytes = (size_t)fccap * sizeof(WfB1DirectFn) +
                                (size_t)scap * sizeof(WfB1DataSymSpan) * span_tables +
                                4096u * (sizeof(WfB1LocUndo) + sizeof(uint32_t)) +
                                1024u * (sizeof(uint32_t) * 2u + 2u) +
                                tail_bytes + 65536u;
    const size_t total_need = dense_bytes + sparse_bytes;
    const size_t huge = (size_t)(UINT64_C(2) << 20);
    bool map_ready = false;
    bool borrowed_data = false;
    WfOptUnitStore* const st = eng->opt != NULL ? &eng->opt->store : NULL;
    const bool tail_dirty = st != NULL && st->tok_tail_dirty;
    if (st != NULL && st->tok_huge && !st->tok_owned && st->tok_data != NULL && st->tok_data_used != 0u)
    {
        const uintptr_t d_used = (uintptr_t)(st->tok_data + st->tok_data_used);
        const uintptr_t d_lo = (d_used + 4096u + 63u) & ~(uintptr_t)63u;
        const uintptr_t d_hi_thp = (d_used + huge - 1u) & ~(uintptr_t)(huge - 1u);
        const uintptr_t d_hi_cap = (uintptr_t)(st->tok_data + st->tok_cap);
        const uintptr_t d_hi = d_hi_thp < d_hi_cap ? d_hi_thp : d_hi_cap;
        if (d_hi > d_lo && (size_t)(d_hi - d_lo) >= total_need)
        {
            const size_t d_cap = (size_t)(d_hi - d_lo);
            mc->map_arena.base = (uint8_t*)d_lo;
            mc->map_arena.cap = d_cap;
            mc->map_arena.used = 0u;
            mc->map_arena.high_water = tail_dirty ? d_cap : 0u;
            mc->map_arena.dirty_top = d_cap;
            mc->map_arena.generation = 1u;
            mc->map_arena.owned = false;
            st->tok_tail_dirty = true;
            map_ready = true;
            borrowed_data = true;
        }
    }
    if (st != NULL && ssa != NULL && ssa->slab_end_used == 0u && st->tok_huge && !st->tok_owned &&
        st->tok_kind != NULL && st->tok_kind_used != 0u)
    {
        const uintptr_t k_used = (uintptr_t)(st->tok_kind + st->tok_kind_used);
        const uintptr_t k_lo = (k_used + 4096u + 63u) & ~(uintptr_t)63u;
        const uintptr_t k_hi_thp = (k_used + huge - 1u) & ~(uintptr_t)(huge - 1u);
        const uintptr_t k_hi_cap = (uintptr_t)(st->tok_kind + st->tok_cap);
        const uintptr_t k_hi = k_hi_thp < k_hi_cap ? k_hi_thp : k_hi_cap;
        if (k_hi > k_lo && (size_t)(k_hi - k_lo) >= (size_t)(UINT64_C(768) << 10))
        {
            const size_t k_cap = (size_t)(k_hi - k_lo);
            mc->saved_ssa_scratch = ssa->scratch;
            mc->ssa_borrowed_tok_kind = true;
            ssa->fallback_scratch = ssa->scratch;
            memset(&ssa->scratch, 0, sizeof(ssa->scratch));
            ssa->scratch.base = (uint8_t*)k_lo;
            ssa->scratch.cap = k_cap;
            ssa->scratch.high_water = tail_dirty ? k_cap : 0u;
            ssa->scratch.dirty_top = k_cap;
            ssa->scratch.generation = 1u;
            ssa->scratch.owned = false;
            st->tok_tail_dirty = true;
        }
    }
    const bool use_front_thp = !borrowed_data && mod->arena.base != NULL && mod->arena.cap > mod->arena.used &&
                               (mod->arena.cap - mod->arena.used) > total_need + (size_t)(UINT64_C(8) << 20);
    const size_t map_need = use_front_thp ? sparse_bytes : total_need;
    if (map_ready || wf_opt_ir_arena_init_sub_top(&mc->map_arena, &mod->arena, map_need, 64u) ||
        wf_opt_ir_arena_init_ex(&mc->map_arena, map_need, false))
    {
        WfOptIrArena* const dense_ar = use_front_thp ? &mod->arena : &mc->map_arena;
        mc->ident_cap = icap;
        mc->objsym_cap = scap;
        mc->fn_desc_cap = fcap;
        mc->fn_cache_cap = fccap;
        mc->fn_cache_count = 1u;
        mc->fn_loc_cap = 4096u;
        // Pack dense hot tables in borrowed tok_data THP or mod->arena front THP.
        mc->loc_fast = (WfB1LocFast*)wf_opt_ir_arena_zalloc(dense_ar, (size_t)icap * sizeof(WfB1LocFast), 64u);
        mc->ident_to_sym = (uint32_t*)wf_opt_ir_arena_zalloc(dense_ar, (size_t)icap * sizeof(uint32_t), 64u);
        mc->ident_to_fn_desc = (uint32_t*)wf_opt_ir_arena_zalloc(dense_ar, (size_t)icap * sizeof(uint32_t), 64u);
        mc->ident_fn_cache = (uint16_t*)wf_opt_ir_arena_zalloc(dense_ar, (size_t)icap * sizeof(uint16_t), 64u);
        mc->objsym_to_sym = (uint32_t*)wf_opt_ir_arena_zalloc(dense_ar, (size_t)scap * sizeof(uint32_t), 64u);
        mc->fn_desc_to_sym = (uint32_t*)wf_opt_ir_arena_zalloc(dense_ar, (size_t)fcap * sizeof(uint32_t), 64u);
        mc->fn_worklist = (uint32_t*)wf_opt_ir_arena_alloc(dense_ar, (size_t)fcap * sizeof(uint32_t), 64u);
        mc->fn_desc_queued = (uint8_t*)wf_opt_ir_arena_zalloc(dense_ar, (size_t)fcap, 64u);
        mc->fn_lbl_ident = (uint32_t*)wf_opt_ir_arena_alloc(&mc->map_arena, 1024u * sizeof(uint32_t), 64u);
        mc->fn_lbl_bb = (uint32_t*)wf_opt_ir_arena_alloc(&mc->map_arena, 1024u * sizeof(uint32_t), 64u);
        mc->fn_lbl_defined = (uint8_t*)wf_opt_ir_arena_alloc(&mc->map_arena, 1024u, 64u);
        mc->fn_lbl_addr_taken = (uint8_t*)wf_opt_ir_arena_alloc(&mc->map_arena, 1024u, 64u);
        mc->fn_loc_undo = wf_opt_ir_arena_alloc(&mc->map_arena, (size_t)mc->fn_loc_cap * sizeof(WfB1LocUndo), 64u);
        mc->fn_loc_dirty = (uint32_t*)wf_opt_ir_arena_alloc(&mc->map_arena, (size_t)mc->fn_loc_cap * sizeof(uint32_t), 64u);
        mc->fn_cache = (WfB1DirectFn*)wf_opt_ir_arena_alloc(&mc->map_arena, (size_t)fccap * sizeof(WfB1DirectFn), 64u);
        mc->data_spans.spans = (WfB1DataSymSpan*)wf_opt_ir_arena_alloc(&mc->map_arena, (size_t)scap * sizeof(WfB1DataSymSpan), 64u);
        mc->bss_spans.spans = (WfB1DataSymSpan*)wf_opt_ir_arena_alloc(&mc->map_arena, (size_t)scap * sizeof(WfB1DataSymSpan), 64u);
        mc->tdata_spans.spans = in_obj ? NULL : (WfB1DataSymSpan*)wf_opt_ir_arena_alloc(&mc->map_arena, (size_t)scap * sizeof(WfB1DataSymSpan), 64u);
        if (mc->ident_to_sym != NULL && mc->objsym_to_sym != NULL && mc->fn_desc_to_sym != NULL &&
            mc->ident_to_fn_desc != NULL && mc->ident_fn_cache != NULL && mc->fn_cache != NULL &&
            mc->fn_worklist != NULL && mc->fn_desc_queued != NULL &&
            mc->data_spans.spans != NULL && mc->bss_spans.spans != NULL && (in_obj || mc->tdata_spans.spans != NULL) && mc->loc_fast != NULL &&
            mc->fn_lbl_ident != NULL && mc->fn_lbl_bb != NULL && mc->fn_lbl_defined != NULL &&
            mc->fn_lbl_addr_taken != NULL && mc->fn_loc_undo != NULL && mc->fn_loc_dirty != NULL)
        {
            wf_opt_ssa_bind_mod(ssa, mod);
            if (ssa != NULL)
            {
                ssa->dedup_default = true;
            }
            ok = true;
        }
        else
        {
            wf_opt_ir_arena_destroy(&mc->map_arena);
        }
    }
    if (!ok && mc->ssa_borrowed_tok_kind && ssa != NULL)
    {
        ssa->scratch = mc->saved_ssa_scratch;
        memset(&ssa->fallback_scratch, 0, sizeof(ssa->fallback_scratch));
        ssa->slab_end_used = 0u;
        mc->ssa_borrowed_tok_kind = false;
    }
    return ok;
}

static void wf_b1_mod_ctx_destroy(WfB1ModuleCtx* mc)
{
    if (mc->ssa != NULL)
    {
        mc->ssa->dedup_default = false;
        if (mc->ssa_borrowed_tok_kind)
        {
            mc->ssa->scratch = mc->saved_ssa_scratch;
            memset(&mc->ssa->fallback_scratch, 0, sizeof(mc->ssa->fallback_scratch));
            mc->ssa->slab_end_used = 0u;
        }
        wf_opt_ssa_bind_mod(mc->ssa, NULL);
    }
    wf_opt_ir_arena_destroy(&mc->inl.arena);
    wf_opt_ir_arena_destroy(&mc->map_arena);
    memset(mc, 0, offsetof(WfB1ModuleCtx, split_sids));
}

static inline void wf_b1_span_push(WfB1SpanTable* tbl, uint32_t off, uint32_t end, uint32_t ir_sym)
{
    tbl->unsorted |= (off < tbl->last_off);
    tbl->last_off = off;
    tbl->spans[tbl->count++] = (WfB1DataSymSpan){
        .off = off,
        .end = end,
        .ir_sym = ir_sym,
    };
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_sift_down_span(WfB1DataSymSpan* spans, uint32_t root, uint32_t limit)
{
    const WfB1DataSymSpan val = spans[root];
    const uint64_t val_key = ((uint64_t)val.off << 32) | (uint64_t)val.ir_sym;
    const uint32_t half = limit >> 1;
    while (root < half)
    {
        uint32_t child = (root << 1) + 1u;
        uint64_t child_key = ((uint64_t)spans[child].off << 32) | (uint64_t)spans[child].ir_sym;
        if (child + 1u < limit)
        {
            const uint64_t right_key = ((uint64_t)spans[child + 1u].off << 32) | (uint64_t)spans[child + 1u].ir_sym;
            if (right_key > child_key)
            {
                child += 1u;
                child_key = right_key;
            }
        }
        if (child_key <= val_key)
        {
            break;
        }
        spans[root] = spans[child];
        root = child;
    }
    spans[root] = val;
}

// In-place O(N log N) fallback if scratch allocation fails under OOM; ir_sym increases strictly in import order,
// so ordering by (off, ir_sym) preserves arrival order of equal offsets.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_heapsort_spans(WfB1DataSymSpan* spans, uint32_t count)
{
    for (uint32_t start = count >> 1; start > 0u; start -= 1u)
    {
        wf_b1_sift_down_span(spans, start - 1u, count);
    }
    for (uint32_t end = count; end > 1u; end -= 1u)
    {
        const WfB1DataSymSpan top = spans[0];
        spans[0] = spans[end - 1u];
        spans[end - 1u] = top;
        wf_b1_sift_down_span(spans, 0u, end - 1u);
    }
}

// Stable ascending sort by offset, run lazily on a section's first lookup when out of order (#6594).
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_sort_spans_cold(WfB1ModuleCtx* mc, WfB1SpanTable* tbl)
{
    const uint32_t count = tbl->count;
    WfB1DataSymSpan* const spans = tbl->spans;
    if (count > 1u)
    {
        if (count <= 32u)
        {
            for (uint32_t i = 1u; i < count; i += 1u)
            {
                const WfB1DataSymSpan key = spans[i];
                uint32_t j = i;
                while (j > 0u && spans[j - 1u].off > key.off)
                {
                    spans[j] = spans[j - 1u];
                    j -= 1u;
                }
                spans[j] = key;
            }
        }
        else
        {
            WfB1DataSymSpan stack_tmp[256];
            WfOptIrArena tmp_arena;
            memset(&tmp_arena, 0, sizeof(tmp_arena));
            WfOptIrArena* borrowed_ar = NULL;
            size_t borrowed_mark = 0u;
            const size_t need = (size_t)count * sizeof(WfB1DataSymSpan);
            WfB1DataSymSpan* tmp = NULL;
            if (count <= 256u)
            {
                tmp = stack_tmp;
            }
            else
            {
                if (mc != NULL && mc->ssa != NULL)
                {
                    borrowed_mark = mc->ssa->scratch.used;
                    tmp = (WfB1DataSymSpan*)wf_opt_ir_arena_alloc(&mc->ssa->scratch, need, 64u);
                    if (tmp != NULL)
                    {
                        borrowed_ar = &mc->ssa->scratch;
                    }
                }
                if (tmp == NULL && mc != NULL)
                {
                    borrowed_mark = mc->map_arena.used;
                    tmp = (WfB1DataSymSpan*)wf_opt_ir_arena_alloc(&mc->map_arena, need, 64u);
                    if (tmp != NULL)
                    {
                        borrowed_ar = &mc->map_arena;
                    }
                }
                if (tmp == NULL && wf_opt_ir_arena_init_ex(&tmp_arena, need, false))
                {
                    tmp = (WfB1DataSymSpan*)wf_opt_ir_arena_alloc(&tmp_arena, need, 64u);
                }
            }
            if (tmp != NULL)
            {
                uint32_t hist[4][256];
                memset(hist, 0, sizeof(hist));
                for (uint32_t i = 0u; i < count; i += 1u)
                {
                    const uint32_t k = spans[i].off;
                    hist[0][k & 255u] += 1u;
                    hist[1][(k >> 8) & 255u] += 1u;
                    hist[2][(k >> 16) & 255u] += 1u;
                    hist[3][k >> 24] += 1u;
                }
                WfB1DataSymSpan* src = spans;
                WfB1DataSymSpan* dst = tmp;
                for (uint32_t pass = 0u; pass < 4u; pass += 1u)
                {
                    const uint32_t shift = pass * 8u;
                    const uint32_t b0 = (src[0].off >> shift) & 255u;
                    if (hist[pass][b0] != count)
                    {
                        uint32_t sum = 0u;
                        for (uint32_t b = 0u; b < 256u; b += 1u)
                        {
                            const uint32_t c = hist[pass][b];
                            hist[pass][b] = sum;
                            sum += c;
                        }
                        for (uint32_t i = 0u; i < count; i += 1u)
                        {
                            const WfB1DataSymSpan sp = src[i];
                            const uint32_t bucket = (sp.off >> shift) & 255u;
                            dst[hist[pass][bucket]++] = sp;
                        }
                        WfB1DataSymSpan* const swap = src;
                        src = dst;
                        dst = swap;
                    }
                }
                if (src != spans)
                {
                    memcpy(spans, src, need);
                }
                if (borrowed_ar != NULL)
                {
                    borrowed_ar->used = borrowed_mark;
                }
            }
            else
            {
                wf_b1_heapsort_spans(spans, count);
            }
            wf_opt_ir_arena_destroy(&tmp_arena);
        }
    }
    tbl->unsorted = false;
}

static uint32_t wf_b1_find_span(WfB1ModuleCtx* mc, WfB1SpanTable* tbl, uint32_t off, uint32_t* out_base_off)
{
    uint32_t found = BUSTER_WF_IR_SYM_NONE;
    const uint32_t count = tbl->count;
    if (count != 0u)
    {
        if (BUSTER_UNLIKELY(tbl->unsorted))
        {
            wf_b1_sort_spans_cold(mc, tbl);
        }
        const WfB1DataSymSpan* const spans = tbl->spans;
        uint32_t lo = 0u;
        uint32_t hi = count;
        while (lo < hi)
        {
            const uint32_t mid = lo + ((hi - lo) >> 1);
            if (spans[mid].off <= off)
            {
                lo = mid + 1u;
            }
            else
            {
                hi = mid;
            }
        }
        if (lo > 0u)
        {
            const WfB1DataSymSpan sp = spans[lo - 1u];
            if (off >= sp.off && off < sp.end)
            {
                found = sp.ir_sym;
                if (out_base_off != NULL)
                {
                    *out_base_off = sp.off;
                }
            }
        }
    }
    return found;
}

static uint32_t wf_b1_sym_name_from_obj(const WfEngine* eng, const WfObjSym* s, char* tmp, size_t tmp_cap, const char** out_ptr)
{
    uint32_t len = 0u;
    const char* ptr = NULL;
    const uint32_t noff = s->name_off;
    if (noff != 0u)
    {
        if ((noff & BUSTER_WF_IDENT_SRC_BIT) != 0u)
        {
            const uint32_t id = noff & ~BUSTER_WF_IDENT_SRC_BIT;
            ptr = (const char*)wf_ident_ptr(eng, id);
            len = (uint32_t)eng->ident_str_len[id];
        }
        else if (noff < eng->str_pool_used || noff >= eng->asm_str_top)
        {
            ptr = (const char*)(eng->str_pool + noff);
            len = (uint32_t)strlen(ptr);
        }
    }
    if (ptr == NULL || len == 0u)
    {
        int n = snprintf(tmp, tmp_cap, "__wf_sym_%u", (unsigned)(s - eng->syms));
        ptr = tmp;
        len = n > 0 ? (uint32_t)n : 0u;
    }
    *out_ptr = ptr;
    return len;
}

static inline void wf_b1_enqueue_fn_desc(WfB1ModuleCtx* mc, uint32_t fi)
{
    if (fi < mc->fn_desc_cap && mc->fn_desc_queued[fi] == 0u)
    {
        mc->fn_desc_queued[fi] = 1u;
        mc->fn_worklist[mc->fn_work_tail++] = fi;
    }
}

static void wf_b1_mark_thread_local(WfB1ModuleCtx* mc, uint32_t sym)
{
    mc->mod->syms[sym].flags |= BUSTER_WF_IR_SYM_TLS;
    mc->has_thread_locals = true;
}

// Whether the identifier's file-scope declaration has thread storage duration.
static bool wf_b1_ident_is_thread_local(const WfEngine* eng, uint32_t ident_id)
{
    return ident_id != 0u && ident_id <= eng->ident_count && wf_bind_sym_kind(eng->binds[ident_id]) == WF_SYM_TLS;
}

// Whether calls of the identifier's function can return twice: one of its declarations says so, or it has one of the names that clang
// takes for it.
static bool wf_b1_ident_returns_twice(WfEngine* eng, uint32_t ident_id)
{
    static const char names[7][12] = { "setjmp", "_setjmp", "sigsetjmp", "__sigsetjmp", "savectx", "vfork", "getcontext" };
    wf_opt_ensure_ident_meta(eng, ident_id);
    const WfOptCtx* const opt = eng->opt;
    const uint32_t len = eng->ident_str_len[ident_id];
    const char* const name = (const char*)wf_ident_ptr(eng, ident_id);
    bool result = opt != NULL && ident_id < opt->ident_meta_cap && (opt->ident_meta[ident_id].attr_flags & BUSTER_WF_OPT_ATTR_RETURNS_TWICE) != 0u;
    for (uint32_t k = 0u; k < 7u && !result && len >= 5u && len <= 11u; k += 1u)
    {
        result = len == strlen(names[k]) && memcmp(name, names[k], len) == 0;
    }
    return result;
}

// Caches the weak declarations of the current unit on MC (invalidated if link_log/pragma_weak/attr_weak/asm_rename_gen changes) (#6659).
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_asm_weak_refresh_cold(WfB1ModuleCtx* mc)
{
    const WfEngine* const eng = mc->eng;
    mc->asm_weak_gen = eng->link_log_count + eng->pragma_weak_count + eng->attr_weak_count + 1u;
    mc->asm_weak_asm_gen = eng->asm_rename_gen + 1u;
    mc->asm_weak_count = 0u;
    mc->asm_weak_len_mask = 0u;
    mc->asm_weak_b0_mask = 0u;
    for (uint32_t i = 0u; i < eng->pragma_weak_count && mc->asm_weak_count <= 64u; i += 1u)
    {
        const uint32_t wid = eng->pragma_weak_ids[i];
        if (eng->binds[wid] != 0u || eng->ident_sym_idx[wid] != 0u || eng->ident_asm_off[wid] != 0u)
        {
            uint32_t wlen = 0u;
            const char* const wname = wf_ident_elf_name_cold(eng, wid, &wlen);
            if (wname != NULL && wlen != 0u)
            {
                if (mc->asm_weak_count < 64u)
                {
                    mc->asm_weak_ids[mc->asm_weak_count++] = wid;
                    mc->asm_weak_len_mask |= UINT64_C(1) << (wlen & 63u);
                    mc->asm_weak_b0_mask |= UINT64_C(1) << ((uint8_t)wname[0] & 63u);
                }
                else
                {
                    mc->asm_weak_count = 65u;
                }
            }
        }
    }
    for (uint32_t i = 0u; i < eng->link_log_count && mc->asm_weak_count <= 64u; i += 1u)
    {
        const uint32_t entry = eng->link_log[i];
        if ((entry & BUSTER_WF_LINK_LOG_WEAK) != 0u)
        {
            const uint32_t wid = entry & BUSTER_WF_LINK_LOG_ID_MASK;
            uint32_t wlen = 0u;
            const char* const wname = wf_ident_elf_name_cold(eng, wid, &wlen);
            if (wname != NULL && wlen != 0u)
            {
                if (mc->asm_weak_count < 64u)
                {
                    mc->asm_weak_ids[mc->asm_weak_count++] = wid;
                    mc->asm_weak_len_mask |= UINT64_C(1) << (wlen & 63u);
                    mc->asm_weak_b0_mask |= UINT64_C(1) << ((uint8_t)wname[0] & 63u);
                }
                else
                {
                    mc->asm_weak_count = 65u;
                }
            }
        }
    }
}

// Whether any weak identifier shares the ELF linker name of IDENT_ID when the unit has asm renames (#6659).
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1_asm_ident_may_be_weak_cold(WfB1ModuleCtx* mc, uint32_t ident_id)
{
    const WfEngine* const eng = mc->eng;
    const uint32_t gen = eng->link_log_count + eng->pragma_weak_count + eng->attr_weak_count + 1u;
    const uint32_t agen = eng->asm_rename_gen + 1u;
    if (mc->asm_weak_gen != gen || mc->asm_weak_asm_gen != agen)
    {
        wf_b1_asm_weak_refresh_cold(mc);
    }
    bool weak = false;
    uint32_t len = 0u;
    const char* const name = mc->asm_weak_count != 0u ? wf_ident_elf_name_cold(eng, ident_id, &len) : NULL;
    if (name != NULL && len != 0u)
    {
        if (mc->asm_weak_count <= 64u)
        {
            if (((mc->asm_weak_len_mask >> (len & 63u)) & 1u) != 0u && ((mc->asm_weak_b0_mask >> ((uint8_t)name[0] & 63u)) & 1u) != 0u)
            {
                for (uint32_t i = 0u; i < mc->asm_weak_count && !weak; i += 1u)
                {
                    uint32_t wlen = 0u;
                    const char* const wname = wf_ident_elf_name_cold(eng, mc->asm_weak_ids[i], &wlen);
                    weak = wname != NULL && wlen == len && memcmp(wname, name, len) == 0;
                }
            }
        }
        else
        {
            for (uint32_t i = 0u; i < eng->pragma_weak_count && !weak; i += 1u)
            {
                const uint32_t wid = eng->pragma_weak_ids[i];
                if (eng->binds[wid] != 0u || eng->ident_sym_idx[wid] != 0u || eng->ident_asm_off[wid] != 0u)
                {
                    uint32_t wlen = 0u;
                    const char* const wname = wf_ident_elf_name_cold(eng, wid, &wlen);
                    weak = wname != NULL && wlen == len && memcmp(wname, name, len) == 0;
                }
            }
            for (uint32_t i = 0u; i < eng->link_log_count && !weak; i += 1u)
            {
                const uint32_t entry = eng->link_log[i];
                if ((entry & BUSTER_WF_LINK_LOG_WEAK) != 0u)
                {
                    uint32_t wlen = 0u;
                    const char* const wname = wf_ident_elf_name_cold(eng, entry & BUSTER_WF_LINK_LOG_ID_MASK, &wlen);
                    weak = wname != NULL && wlen == len && memcmp(wname, name, len) == 0;
                }
            }
        }
    }
    return weak;
}

// Whether an attribute or a pragma makes the identifier's symbol weak, or a function's body that isn't read yet may.
static bool wf_b1_ident_may_be_weak(WfB1ModuleCtx* mc, uint32_t ident_id)
{
    const WfEngine* const eng = mc->eng;
    bool weak = (wf_ident_link(eng, ident_id) & BUSTER_WF_LINK_LOG_WEAK) != 0u || eng->opt->store.weak_in_body;
    for (uint32_t i = 0u; i < eng->pragma_weak_count && !weak; i += 1u)
    {
        weak = eng->pragma_weak_ids[i] == ident_id;
    }
    if (BUSTER_UNLIKELY(!weak && eng->has_asm_renames && (eng->attr_weak_count != 0u || eng->pragma_weak_count != 0u)))
    {
        weak = wf_b1_asm_ident_may_be_weak_cold(mc, ident_id);
    }
    return weak;
}

// Caches the non-zero ident_asm_off offsets of the current unit on MC (invalidated if asm_rename_gen changes) (#6659).
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_asm_targets_refresh_cold(WfB1ModuleCtx* mc)
{
    const WfEngine* const eng = mc->eng;
    mc->asm_scan_gen = eng->asm_rename_gen + 1u;
    mc->asm_target_count = 0u;
    mc->asm_len_mask = 0u;
    mc->asm_b0_mask = 0u;
    if (eng->asm_dirty_count <= 1024u)
    {
        const uint32_t na = eng->asm_dirty_count;
        const uint32_t* const aids = eng->asm_dirty_ids;
        for (uint32_t i = 0u; i < na; i += 1u)
        {
            const uint32_t aoff = eng->ident_asm_off[aids[i]];
            if (aoff != 0u)
            {
                const char* const aname = (const char*)eng->str_pool + aoff;
                const uint32_t alen = (uint32_t)strlen(aname);
                if (alen != 0u)
                {
                    if (mc->asm_target_count < 64u)
                    {
                        mc->asm_target_offs[mc->asm_target_count++] = aoff;
                        mc->asm_len_mask |= UINT64_C(1) << (alen & 63u);
                        mc->asm_b0_mask |= UINT64_C(1) << ((uint8_t)aname[0] & 63u);
                    }
                    else
                    {
                        mc->asm_target_count = 65u;
                        break;
                    }
                }
            }
        }
    }
    else
    {
        const uint32_t* const aoffs = eng->ident_asm_off;
        const uint32_t n = eng->ident_count;
        for (uint32_t base = 0u; base < n && mc->asm_target_count <= 64u; base += 16u)
        {
            const uint32_t rem = n - base;
            const __mmask16 km = rem >= 16u ? (__mmask16)0xffffu : (__mmask16)((1u << rem) - 1u);
            const __m512i v = _mm512_maskz_loadu_epi32(km, (const void*)(aoffs + base));
            uint32_t nz = (uint32_t)_mm512_mask_test_epi32_mask(km, v, v);
            while (nz != 0u)
            {
                const uint32_t bit = (uint32_t)__builtin_ctz(nz);
                nz &= nz - 1u;
                const uint32_t aoff = aoffs[base + bit];
                const char* const aname = (const char*)eng->str_pool + aoff;
                const uint32_t alen = (uint32_t)strlen(aname);
                if (alen != 0u)
                {
                    if (mc->asm_target_count < 64u)
                    {
                        mc->asm_target_offs[mc->asm_target_count++] = aoff;
                        mc->asm_len_mask |= UINT64_C(1) << (alen & 63u);
                        mc->asm_b0_mask |= UINT64_C(1) << ((uint8_t)aname[0] & 63u);
                    }
                    else
                    {
                        mc->asm_target_count = 65u;
                        break;
                    }
                }
            }
        }
    }
}

// Whether an extern object IDENT_ID has an asm label of its own or shares its name with another identifier's asm label (#6659).
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1_asm_ident_needs_addr_cold(WfB1ModuleCtx* mc, uint32_t ident_id)
{
    const WfEngine* const eng = mc->eng;
    bool needs = eng->ident_asm_off[ident_id] != 0u || eng->opt->store.asm_in_body;
    if (!needs)
    {
        if (mc->asm_scan_gen != eng->asm_rename_gen + 1u)
        {
            wf_b1_asm_targets_refresh_cold(mc);
        }
        const uint32_t len = (uint32_t)eng->ident_str_len[ident_id];
        const char* const name = (const char*)wf_ident_ptr(eng, ident_id);
        if (mc->asm_target_count <= 64u)
        {
            if (len != 0u && mc->asm_target_count != 0u && ((mc->asm_len_mask >> (len & 63u)) & 1u) != 0u &&
                ((mc->asm_b0_mask >> ((uint8_t)name[0] & 63u)) & 1u) != 0u)
            {
                for (uint32_t i = 0u; i < mc->asm_target_count && !needs; i += 1u)
                {
                    const char* const aname = (const char*)eng->str_pool + mc->asm_target_offs[i];
                    needs = strlen(aname) == len && memcmp(aname, name, len) == 0;
                }
            }
        }
        else
        {
            const uint32_t* const aoffs = eng->ident_asm_off;
            const uint32_t n = eng->ident_count;
            for (uint32_t base = 0u; base < n && !needs; base += 16u)
            {
                const uint32_t rem = n - base;
                const __mmask16 km = rem >= 16u ? (__mmask16)0xffffu : (__mmask16)((1u << rem) - 1u);
                const __m512i v = _mm512_maskz_loadu_epi32(km, (const void*)(aoffs + base));
                uint32_t nz = (uint32_t)_mm512_mask_test_epi32_mask(km, v, v);
                while (nz != 0u && !needs)
                {
                    const uint32_t bit = (uint32_t)__builtin_ctz(nz);
                    nz &= nz - 1u;
                    const char* const aname = (const char*)eng->str_pool + aoffs[base + bit];
                    needs = strlen(aname) == len && memcmp(aname, name, len) == 0;
                }
            }
        }
    }
    return needs;
}

// Symbol SYM is the identifier's from here on.
static void wf_b1_name_sym(WfB1ModuleCtx* mc, uint32_t ident_id, uint32_t sym)
{
    mc->ident_to_sym[ident_id] = sym + 1u;
    if (wf_b1_ident_may_be_weak(mc, ident_id))
    {
        mc->mod->syms[sym].flags |= BUSTER_WF_IR_SYM_WEAK | (mc->mod->syms[sym].kind == WF_IR_SYM_GLOBAL_EXTERN ? BUSTER_WF_IR_SYM_ADDRESS_FIRST : 0u);
    }
    else if (BUSTER_UNLIKELY((mc->eng->has_asm_renames || mc->eng->opt->store.asm_in_body) &&
                             mc->mod->syms[sym].kind == WF_IR_SYM_GLOBAL_EXTERN &&
                             wf_b1_asm_ident_needs_addr_cold(mc, ident_id)))
    {
        // An extern object may join with a function of the same assembler name (#6659), whose address comes from the GOT in PIE.
        mc->mod->syms[sym].flags |= BUSTER_WF_IR_SYM_ADDRESS_FIRST;
    }
    if (wf_b1_ident_returns_twice(mc->eng, ident_id))
    {
        mc->mod->syms[sym].flags |= BUSTER_WF_IR_SYM_RETURNS_TWICE;
        mc->has_returns_twice = true;
    }
}

// The module's symbol of the library function NAME, which returns RET. An object (or an asm-renamed declaration) can have the same name (#6555, #6659).
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_add_library_fn(WfB1ModuleCtx* mc, const char* name, uint8_t ret)
{
    WfEngine* const eng = mc->eng;
    WfOptModule* const mod = mc->mod;
    const uint32_t len = (uint32_t)strlen(name);
    const uint32_t id = BUSTER_UNLIKELY(eng->has_asm_renames) ? wf_pp_intern_raw(eng, (const uint8_t*)name, len) : 0u;
    const uint32_t aoff = id != 0u ? eng->ident_asm_off[id] : 0u;
    const bool renamed = aoff != 0u && strcmp((const char*)eng->str_pool + aoff, name) != 0;
    const bool asm_shared = !renamed && id != 0u && BUSTER_UNLIKELY(eng->has_asm_renames) && wf_b1_asm_ident_needs_addr_cold(mc, id);
    const uint32_t sym = renamed ? wf_opt_mod_add_sym_unique(mod, name, len, WF_IR_SYM_FUNC_EXTERN, ret)
                                 : wf_opt_mod_add_sym(mod, name, WF_IR_SYM_FUNC_EXTERN, ret);
    const bool other = !renamed && sym != BUSTER_WF_IR_SYM_NONE && mod->syms[sym].kind != WF_IR_SYM_FUNC_EXTERN && mod->syms[sym].kind != WF_IR_SYM_FUNC_DEF;
    const uint32_t res = other ? wf_opt_mod_add_sym_unique(mod, name, len, WF_IR_SYM_FUNC_EXTERN, ret) : sym;
    if (res != BUSTER_WF_IR_SYM_NONE && (renamed || other || asm_shared))
    {
        mod->syms[res].flags |= BUSTER_WF_IR_SYM_LIBRARY;
    }
    return res;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_get_or_add_ident_sym_slow_cold(WfB1ModuleCtx* mc, uint32_t ident_id, bool is_func, uint8_t ret_ty)
{
    uint32_t sym = BUSTER_WF_IR_SYM_NONE;
    if (ident_id != 0u && ident_id < mc->ident_cap)
    {
        const uint32_t fdi_raw = mc->ident_to_fn_desc[ident_id];
        if (fdi_raw != 0u)
        {
            wf_b1_enqueue_fn_desc(mc, fdi_raw - 1u);
        }
        const uint32_t sym_raw = mc->ident_to_sym[ident_id];
        sym = sym_raw != 0u ? sym_raw - 1u : BUSTER_WF_IR_SYM_NONE;
        if (sym == BUSTER_WF_IR_SYM_NONE)
        {
            const uint32_t osym = mc->eng->ident_sym_idx[ident_id];
            if (osym != 0u && osym < mc->objsym_cap && mc->objsym_to_sym[osym] != 0u)
            {
                sym = mc->objsym_to_sym[osym] - 1u;
                wf_b1_name_sym(mc, ident_id, sym);
            }
            else
            {
                const char* const nm = (const char*)wf_ident_ptr(mc->eng, ident_id);
                const uint32_t nlen = (uint32_t)mc->eng->ident_str_len[ident_id];
                const uint8_t sk = is_func ? WF_IR_SYM_FUNC_EXTERN : WF_IR_SYM_GLOBAL_EXTERN;
                // A builtin's name for a library function is no symbol's. The function may have one already, by its own name.
                const WfLibraryBuiltin* const library = is_func ? wf_library_builtin_of(mc->eng, ident_id) : NULL;
                sym = library != NULL ? wf_b1_add_library_fn(mc, library->name, ret_ty)
                                      : wf_opt_mod_add_sym_unique(mc->mod, nm, nlen, sk, is_func ? ret_ty : WF_IR_TY_PTR);
                if (sym != BUSTER_WF_IR_SYM_NONE)
                {
                    if (wf_b1_ident_is_thread_local(mc->eng, ident_id))
                    {
                        wf_b1_mark_thread_local(mc, sym);
                    }
                    wf_b1_name_sym(mc, ident_id, sym);
                }
            }
        }
    }
    return sym;
}

static inline __attribute__((always_inline)) uint32_t wf_b1_get_or_add_ident_sym(WfB1ModuleCtx* mc, uint32_t ident_id, bool is_func, uint8_t ret_ty)
{
    uint32_t sym = BUSTER_WF_IR_SYM_NONE;
    if (BUSTER_LIKELY(ident_id != 0u && ident_id < mc->ident_cap))
    {
        const uint32_t sym_raw = mc->ident_to_sym[ident_id];
        const uint32_t fdi_raw = mc->ident_to_fn_desc[ident_id];
        if (BUSTER_LIKELY(sym_raw != 0u && (fdi_raw == 0u || mc->fn_desc_queued[fdi_raw - 1u] != 0u)))
        {
            sym = sym_raw - 1u;
        }
        else
        {
            sym = wf_b1_get_or_add_ident_sym_slow_cold(mc, ident_id, is_func, ret_ty);
        }
    }
    return sym;
}

// The symbol of the library function NAME, which returns RET, for a builtin that calls it. The module is searched for it once: a search looks at
// every symbol, and each of a unit's functions may ask (#6396).
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_library_sym(WfB1ModuleCtx* mc, const char* name, uint8_t ret)
{
    uint32_t at = 0u;
    while (at < mc->library_count && mc->library_names[at] != name)
    {
        at += 1u;
    }
    const bool is_atomic = name[0] == '_' && memcmp(name, "__atomic_", 9u) == 0;
    const uint32_t sym = at < mc->library_count
                             ? mc->library_syms[at]
                             : (is_atomic ? wf_opt_mod_add_sym_unique(mc->mod, name, (uint32_t)strlen(name), WF_IR_SYM_FUNC_EXTERN, ret)
                                          : wf_b1_add_library_fn(mc, name, ret));
    if (at == mc->library_count && sym != BUSTER_WF_IR_SYM_NONE)
    {
        if (is_atomic)
        {
            mc->mod->syms[sym].flags |= BUSTER_WF_IR_SYM_LIBRARY;
        }
        if (at < BUSTER_WF_B1_LIBRARY)
        {
            mc->library_names[at] = name;
            mc->library_syms[at] = sym;
            mc->library_count = at + 1u;
        }
    }
    return sym;
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1_import_unit_globals(WfB1ModuleCtx* mc)
{
    bool ok = true;
    WfEngine* const eng = mc->eng;
    WfOptModule* const mod = mc->mod;
    const bool in_obj = mod->globals_in_object;

    // 1. Import contiguous .rodata pool (for string literals & read-only tables referenced via section relocs).
    // When globals stay in WfEngine's object (in_obj), register the symbol without copying its bytes (#6596).
    if (eng->rodata_used != 0u)
    {
        mc->sym_rodata = wf_opt_mod_add_global_unique(mod, "__wf_rodata", 11u, WF_IR_SYM_GLOBAL_RODATA, 16u,
                                                      in_obj ? NULL : eng->rodata, eng->rodata_used);
        if (mc->sym_rodata == BUSTER_WF_IR_SYM_NONE)
        {
            ok = false;
        }
    }

    // 2. Import all WfEngine ELF symbols (globals, static data, bss, tls, externs, and declared functions).
    const uint32_t nsyms = eng->sym_count;
    for (uint32_t si = 1u; si < nsyms && ok; si += 1u)
    {
        const WfObjSym* const s = &eng->syms[si];
        char tmp_nm[64];
        const char* nm = NULL;
        const uint32_t nlen = wf_b1_sym_name_from_obj(eng, s, tmp_nm, sizeof(tmp_nm), &nm);
        const uint16_t sh = s->shndx;
        const uint8_t stype = wf_sym_type(s);
        const bool is_ident_sym = (s->name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u;
        const uint32_t ident_id = is_ident_sym ? (s->name_off & ~BUSTER_WF_IDENT_SRC_BIT) : 0u;

        uint32_t ir_sym = BUSTER_WF_IR_SYM_NONE;
        if (!in_obj && sh == BUSTER_WF_SH_RODATA && mc->sym_rodata != BUSTER_WF_IR_SYM_NONE &&
            s->size != 0u && s->value + s->size <= eng->rodata_used)
        {
            ir_sym = wf_opt_mod_add_sym_unique(mod, nm, nlen, WF_IR_SYM_GLOBAL_RODATA, WF_IR_TY_PTR);
            if (ir_sym != BUSTER_WF_IR_SYM_NONE)
            {
                mod->syms[ir_sym].align = 8u;
                mod->syms[ir_sym].data_size = s->size;
                mod->syms[ir_sym].data_off = mod->syms[mc->sym_rodata].data_off + s->value;
                if (s->bind == STB_LOCAL)
                {
                    mod->syms[ir_sym].flags |= BUSTER_WF_IR_SYM_STATIC;
                }
            }
        }
        else if (sh == BUSTER_WF_SH_DATA || sh == BUSTER_WF_SH_RODATA || sh == BUSTER_WF_SH_BSS ||
                 sh == BUSTER_WF_SH_TDATA || sh == BUSTER_WF_SH_TBSS)
        {
            uint8_t ir_sk = WF_IR_SYM_GLOBAL_DATA;
            const uint8_t* bytes = NULL;
            uint32_t sz = s->size;
            if (sh == BUSTER_WF_SH_RODATA)
            {
                ir_sk = WF_IR_SYM_GLOBAL_RODATA;
                if (!in_obj && s->value + sz <= eng->rodata_used)
                {
                    bytes = eng->rodata + s->value;
                }
            }
            else if (sh == BUSTER_WF_SH_DATA)
            {
                ir_sk = WF_IR_SYM_GLOBAL_DATA;
                if (!in_obj && s->value + sz <= eng->data_used)
                {
                    bytes = eng->data_sec + s->value;
                }
            }
            else if (sh == BUSTER_WF_SH_TDATA)
            {
                ir_sk = WF_IR_SYM_GLOBAL_DATA;
                if (!in_obj && s->value + sz <= eng->tdata_used)
                {
                    bytes = eng->tdata + s->value;
                }
            }
            else
            {
                ir_sk = WF_IR_SYM_GLOBAL_BSS;
                bytes = NULL;
            }
            if (sz == 0u)
            {
                sz = 1u;
                bytes = NULL;
            }
            ir_sym = wf_opt_mod_add_global_unique(mod, nm, nlen, ir_sk, 8u, bytes, sz);
            if (ir_sym != BUSTER_WF_IR_SYM_NONE)
            {
                if (s->bind == STB_LOCAL)
                {
                    mod->syms[ir_sym].flags |= BUSTER_WF_IR_SYM_STATIC;
                }
                if (sh == BUSTER_WF_SH_DATA && s->size != 0u)
                {
                    wf_b1_span_push(&mc->data_spans, s->value, s->value + s->size, ir_sym);
                }
                else if (!in_obj && sh == BUSTER_WF_SH_TDATA && s->size != 0u)
                {
                    wf_b1_span_push(&mc->tdata_spans, s->value, s->value + s->size, ir_sym);
                }
                else if (sh == BUSTER_WF_SH_BSS && s->size != 0u)
                {
                    wf_b1_span_push(&mc->bss_spans, s->value, s->value + s->size, ir_sym);
                }
            }
        }
        else
        {
            const bool is_fn = (sh == BUSTER_WF_SH_TEXT) || (stype == STT_FUNC) ||
                               (ident_id != 0u && ident_id <= eng->ident_count &&
                                wf_bind_sym_kind(eng->binds[ident_id]) == WF_SYM_FUNC);
            uint8_t rty = WF_IR_TY_I32;
            if (is_fn && ident_id != 0u && ident_id <= eng->ident_count &&
                wf_bind_sym_kind(eng->binds[ident_id]) == WF_SYM_FUNC)
            {
                rty = wf_b1_ir_ty_from_wfty(eng, wf_val_type(eng->binds[ident_id]));
            }
            ir_sym = wf_opt_mod_add_sym_unique(mod, nm, nlen,
                                               is_fn ? WF_IR_SYM_FUNC_EXTERN : WF_IR_SYM_GLOBAL_EXTERN,
                                               is_fn ? rty : WF_IR_TY_PTR);
            if (ir_sym != BUSTER_WF_IR_SYM_NONE && s->bind == STB_LOCAL)
            {
                mod->syms[ir_sym].flags |= BUSTER_WF_IR_SYM_STATIC;
            }
        }

        if (ir_sym == BUSTER_WF_IR_SYM_NONE)
        {
            ok = false;
        }
        else
        {
            const bool names_ident = ident_id != 0u && ident_id < mc->ident_cap && eng->ident_sym_idx[ident_id] == si;
            // An alias has neither a section nor a type yet, only its declaration.
            if (sh == BUSTER_WF_SH_TDATA || sh == BUSTER_WF_SH_TBSS || stype == STT_TLS ||
                (names_ident && wf_b1_ident_is_thread_local(eng, ident_id)))
            {
                wf_b1_mark_thread_local(mc, ir_sym);
            }
            mc->objsym_to_sym[si] = ir_sym + 1u;
            if (names_ident)
            {
                wf_b1_name_sym(mc, ident_id, ir_sym);
            }
        }
    }

    // 3. Ensure every captured function in WfOptUnitStore has a unique WfOptSymbol ready before any call sites!
    if (ok && eng->opt != NULL)
    {
        const WfOptUnitStore* const store = &eng->opt->store;
        for (uint32_t fi = 0u; fi < store->fn_count && ok; fi += 1u)
        {
            const WfOptFnDesc* const fd = &store->fns[fi];
            const uint8_t rty = wf_b1_ir_ty_from_wfty(eng, fd->wf_ret_ty);
            const uint32_t ir_sym = wf_b1_get_or_add_ident_sym(mc, fd->name_id, true, rty);
            if (ir_sym == BUSTER_WF_IR_SYM_NONE)
            {
                ok = false;
            }
            else
            {
                mc->fn_desc_to_sym[fi] = ir_sym + 1u;
                if (fd->name_id < mc->ident_cap)
                {
                    mc->ident_to_fn_desc[fd->name_id] = fi + 1u;
                }
                mod->syms[ir_sym].ret_ty = rty;
                if ((fd->flags & BUSTER_WF_OPT_FN_STATIC) != 0u)
                {
                    mod->syms[ir_sym].flags |= BUSTER_WF_IR_SYM_STATIC;
                }
            }
        }
    }

    // 4. Span tables stay unsorted until a section is queried by wf_b1_find_span (#6594).
    // 5. Import all .data relocations, then .tdata's (#5850), grouped contiguously per owning global symbol in O(N + R)!
    // Skipped when globals stay in WfEngine's object (in_obj): their relocations are already in the output object (#6596).
    const uint32_t ndata_rel = eng->data_reloc_count;
    const uint32_t ndrel = ndata_rel + eng->init_other.reloc_count;
    if (ok && !in_obj && ndrel != 0u)
    {
        const uint32_t sc = mod->sym_count + 4u;
        const size_t rel_need = (size_t)ndrel * 24u + (size_t)sc * 8u + 4096u;
        WfOptIrArena* const rel_ar =
            (mc->ssa != NULL && mc->ssa->scratch.base != NULL && mc->ssa->scratch.cap > mc->ssa->scratch.used &&
             (mc->ssa->scratch.cap - mc->ssa->scratch.used) >= rel_need)
                ? &mc->ssa->scratch
                : &mc->map_arena;
        const size_t mark = rel_ar->used;
        uint32_t* const r_owner = (uint32_t*)wf_opt_ir_arena_alloc(rel_ar, (size_t)ndrel * sizeof(uint32_t), 64u);
        uint32_t* const r_boff = (uint32_t*)wf_opt_ir_arena_alloc(rel_ar, (size_t)ndrel * sizeof(uint32_t), 64u);
        uint32_t* const r_tsym = (uint32_t*)wf_opt_ir_arena_alloc(rel_ar, (size_t)ndrel * sizeof(uint32_t), 64u);
        int64_t* const r_add = (int64_t*)wf_opt_ir_arena_alloc(rel_ar, (size_t)ndrel * sizeof(int64_t), 64u);
        uint32_t* const sym_cnt = (uint32_t*)wf_opt_ir_arena_zalloc(rel_ar, (size_t)sc * sizeof(uint32_t), 64u);
        uint32_t* const sym_cur = (uint32_t*)wf_opt_ir_arena_alloc(rel_ar, (size_t)sc * sizeof(uint32_t), 64u);
        if (r_owner != NULL && r_boff != NULL && r_tsym != NULL && r_add != NULL && sym_cnt != NULL && sym_cur != NULL)
        {
            uint32_t valid_rels = 0u;
            for (uint32_t i = 0u; i < ndrel; i += 1u)
            {
                const bool in_tdata = i >= ndata_rel;
                const WfObjReloc* const r = in_tdata ? &eng->init_other.relocs[i - ndata_rel] : &eng->data_relocs[i];
                uint32_t base_off = 0u;
                uint32_t owner = wf_b1_find_span(mc, in_tdata ? &mc->tdata_spans : &mc->data_spans, r->offset, &base_off);
                if (owner == BUSTER_WF_IR_SYM_NONE && !in_tdata && eng->data_used != 0u)
                {
                    if (mc->sym_data_anon == BUSTER_WF_IR_SYM_NONE)
                    {
                        mc->sym_data_anon = wf_opt_mod_add_global_unique(mod, "__wf_data_anon", 14u,
                                                                         WF_IR_SYM_GLOBAL_DATA, 16u,
                                                                         eng->data_sec, eng->data_used);
                    }
                    owner = mc->sym_data_anon;
                    base_off = 0u;
                }
                uint32_t tsym = BUSTER_WF_IR_SYM_NONE;
                int64_t tadd = (int64_t)r->addend;
                if ((r->sym_idx & UINT32_C(0x80000000)) != 0u)
                {
                    const uint32_t sec = r->sym_idx & UINT32_C(0x7fffffff);
                    if (sec == BUSTER_WF_SH_RODATA)
                    {
                        tsym = mc->sym_rodata;
                    }
                    else if (sec == BUSTER_WF_SH_DATA)
                    {
                        uint32_t tb = 0u;
                        tsym = wf_b1_find_span(mc, &mc->data_spans, (uint32_t)r->addend, &tb);
                        if (tsym != BUSTER_WF_IR_SYM_NONE)
                        {
                            tadd = (int64_t)r->addend - (int64_t)tb;
                        }
                        else if (eng->data_used != 0u)
                        {
                            if (mc->sym_data_anon == BUSTER_WF_IR_SYM_NONE)
                            {
                                mc->sym_data_anon = wf_opt_mod_add_global_unique(mod, "__wf_data_anon", 14u,
                                                                                 WF_IR_SYM_GLOBAL_DATA, 16u,
                                                                                 eng->data_sec, eng->data_used);
                            }
                            tsym = mc->sym_data_anon;
                        }
                    }
                    else if (sec == BUSTER_WF_SH_BSS)
                    {
                        uint32_t tb = 0u;
                        tsym = wf_b1_find_span(mc, &mc->bss_spans, (uint32_t)r->addend, &tb);
                        if (tsym != BUSTER_WF_IR_SYM_NONE)
                        {
                            tadd = (int64_t)r->addend - (int64_t)tb;
                        }
                        else if (eng->bss_used != 0u)
                        {
                            if (mc->sym_bss_anon == BUSTER_WF_IR_SYM_NONE)
                            {
                                mc->sym_bss_anon = wf_opt_mod_add_global_unique(mod, "__wf_bss_anon", 13u,
                                                                                WF_IR_SYM_GLOBAL_BSS, 16u,
                                                                                NULL, eng->bss_used);
                            }
                            tsym = mc->sym_bss_anon;
                        }
                    }
                }
                else if (r->sym_idx < mc->objsym_cap && mc->objsym_to_sym[r->sym_idx] != 0u)
                {
                    tsym = mc->objsym_to_sym[r->sym_idx] - 1u;
                }
                if (owner != BUSTER_WF_IR_SYM_NONE && owner < sc && tsym != BUSTER_WF_IR_SYM_NONE)
                {
                    r_owner[i] = owner;
                    r_boff[i] = r->offset - base_off;
                    r_tsym[i] = tsym;
                    r_add[i] = tadd;
                    sym_cnt[owner] += 1u;
                    valid_rels += 1u;
                }
                else
                {
                    r_owner[i] = BUSTER_WF_IR_SYM_NONE;
                }
            }
            if (wf_opt_mod_fit_relocs(mod, valid_rels))
            {
                uint32_t base_r = mod->reloc_count;
                for (uint32_t si = 0u; si < mod->sym_count && si < sc; si += 1u)
                {
                    if (sym_cnt[si] != 0u)
                    {
                        mod->syms[si].reloc_off = base_r;
                        mod->syms[si].reloc_count = sym_cnt[si];
                        sym_cur[si] = base_r;
                        base_r += sym_cnt[si];
                    }
                }
                for (uint32_t i = 0u; i < ndrel; i += 1u)
                {
                    const uint32_t ow = r_owner[i];
                    if (ow != BUSTER_WF_IR_SYM_NONE)
                    {
                        const uint32_t dst_r = sym_cur[ow]++;
                        mod->relocs[dst_r] = (WfOptGlobalReloc){
                            .byte_off = r_boff[i],
                            .target_sym = r_tsym[i],
                            .addend = r_add[i],
                        };
                    }
                }
                mod->reloc_count = base_r;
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
        rel_ar->used = mark;
    }

    // Precompute O(1) per-struct flag for whether any field carries volatile/atomic/TBAA opt_ty metadata!
    if (ok && eng->opt != NULL && eng->opt->field_meta != NULL && eng->struct_count != 0u)
    {
        const uint32_t sm_cap = eng->struct_count + 1u;
        mc->struct_has_opt_meta = (uint8_t*)wf_opt_ir_arena_zalloc(&mc->map_arena, (size_t)sm_cap, 16u);
        ok = mc->struct_has_opt_meta != NULL;
        if (ok)
        {
            mc->struct_meta_cap = sm_cap;
            const bool want_tbaa = eng->opt->cfg.strict_aliasing;
            for (uint32_t sid = 1u; sid <= eng->struct_count; sid += 1u)
            {
                mc->struct_has_opt_meta[sid] = eng->opt->struct_from[sid] != 0u ? WF_B1_STRUCT_LATE : 0u;
                if (want_tbaa)
                {
                    mc->struct_has_opt_meta[sid] |= WF_B1_STRUCT_OPT_TYPES;
                }
                else if ((eng->structs[sid].complete & 1u) == 0u)
                {
                    mc->struct_has_opt_meta[sid] |= WF_B1_STRUCT_UNCHECKED;
                }
                else
                {
                    for (uint32_t fi = eng->structs[sid].first_field; fi != 0u; fi = eng->struct_fields[fi].next_field)
                    {
                        bool has_meta = false;
                        if (fi < eng->opt->field_meta_cap)
                        {
                            const uint32_t oty = eng->opt->field_meta[fi].opt_ty;
                            if (oty != 0u && oty < eng->opt->type_count && (eng->opt->types[oty].meta_flags & 1u) != 0u)
                            {
                                has_meta = true;
                            }
                        }
                        if (!has_meta)
                        {
                            const WfStructField* const sf = &eng->struct_fields[fi];
                            const WfTypeCode fcode = (WfTypeCode)(sf->bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT);
                            if (BUSTER_UNLIKELY(fcode != 0u) && wf_type_has_volatile_cold(eng, wf_type_make(sf->field_type, fcode)))
                            {
                                has_meta = true;
                            }
                        }
                        if (has_meta)
                        {
                            mc->struct_has_opt_meta[sid] |= WF_B1_STRUCT_OPT_TYPES;
                            break;
                        }
                    }
                }
            }
        }
    }

    return ok;
}

// ---------------------------------------------------------------------------
// 5. Function-Local Label & Scope Binding Helpers
// ---------------------------------------------------------------------------

static bool wf_b1_fn_ctx_begin(WfB1FnCtx* fc, WfB1ModuleCtx* mc, const WfOptFnDesc* fn_desc,
                               uint32_t max_blocks, uint32_t max_insts, uint32_t max_vars)
{
    bool ok = false;
    fc->eng = mc->eng;
    fc->opt = mc->eng->opt;
    fc->mc = mc;
    fc->ssa = mc->ssa;
    fc->fn_desc = fn_desc;
    fc->ret_wf_ty = fn_desc->wf_ret_ty;
    fc->ret_ir_ty = wf_b1_ir_ty_from_wfty(mc->eng, fn_desc->wf_ret_ty);
    fc->ret_agg_size = fc->ret_ir_ty == WF_IR_TY_AGG ? wf_type_byte_size(mc->eng, fn_desc->wf_ret_ty) : 0u;
    fc->fn_target_bits = wf_fn_target_of(mc->eng, fn_desc->name_id);
    fc->need_isa = 0u;
    fc->is_main = wf_ident_is_main(mc->eng, fn_desc->name_id);
    fc->calls_self = false;
    fc->is_variadic = (fn_desc->flags & BUSTER_WF_OPT_FN_VARIADIC) != 0u;
    fc->fp_flags = wf_b1_fn_fp_flags(fn_desc, fc->opt != NULL ? &fc->opt->cfg : NULL);
    fc->int_flags = (fc->opt != NULL && fc->opt->cfg.wrapv) ? BUSTER_WF_IR_F_WRAP : 0u;
    fc->lbl_count = 0u;
    fc->ind_hub_bb = BUSTER_WF_IR_BB_NONE;
    fc->ind_target_var = UINT32_MAX;
    fc->has_ind_br = false;
    fc->loc_undo_count = 0u;
    fc->loc_dirty_count = 0u;
    fc->vec_written_count = 0u;
    fc->vec_scanned = false;
    fc->decl_align = 0u;
    fc->decl_alignas = 0u;
    fc->decl_has_alignas = false;
    fc->bound_count = 0u;
    fc->decl_at = 0u; // the body's `{`, for the parameters
    fc->split_fields_used = 0u;
    fc->cur_terminated = false;
    fc->no_return_at = UINT32_MAX;
    fc->func_name_mod_sym = BUSTER_WF_IR_SYM_NONE;
    fc->refused = WF_B1_OK;
    fc->unread = false;
    fc->refuse_msg = NULL;

    if (wf_opt_ssa_begin_func(fc->ssa, max_blocks, max_insts, max_vars))
    {
        fc->lbl_cap = 1024u;
        fc->lbl_ident = mc->fn_lbl_ident;
        fc->lbl_bb = mc->fn_lbl_bb;
        fc->lbl_defined = mc->fn_lbl_defined;
        fc->lbl_addr_taken = mc->fn_lbl_addr_taken;
        const uint32_t need_loc = max_vars + 512u;
        if (BUSTER_LIKELY(need_loc <= mc->fn_loc_cap))
        {
            fc->loc_undo_cap = mc->fn_loc_cap;
            fc->loc_dirty_cap = mc->fn_loc_cap;
            fc->loc_undo = (WfB1LocUndo*)mc->fn_loc_undo;
            fc->loc_dirty = mc->fn_loc_dirty;
            ok = true;
        }
        else
        {
            fc->loc_undo_cap = need_loc;
            fc->loc_dirty_cap = need_loc;
            const size_t loc_bytes = (size_t)need_loc * (sizeof(WfB1LocUndo) + sizeof(uint32_t)) + 64u;
            WfOptIrArena* loc_ar = &fc->ssa->scratch;
            if ((loc_ar->used >= loc_ar->cap || (loc_ar->cap - loc_ar->used) < loc_bytes) &&
                fc->ssa->fallback_scratch.base != NULL)
            {
                loc_ar = &fc->ssa->fallback_scratch;
                loc_ar->used = 0u;
            }
            fc->loc_undo = (WfB1LocUndo*)wf_opt_ir_arena_alloc(loc_ar, (size_t)need_loc * sizeof(WfB1LocUndo), 16u);
            fc->loc_dirty = (uint32_t*)wf_opt_ir_arena_alloc(loc_ar, (size_t)need_loc * sizeof(uint32_t), 16u);
            ok = (fc->loc_undo != NULL && fc->loc_dirty != NULL);
        }
    }
    return ok;
}

// Whether WTY is an _Atomic type whose accesses the IR has no operations for: a struct, a union, or one of 16 bytes (#5754). A pointer
// has them, as an integer of its size does.
static inline bool wf_b1_is_atomic_memory(const WfEngine* eng, uint32_t wty)
{
    return wf_has_atomic_objects(eng) && (wf_ty_is_atomic_wide(wty) || wf_ty_is_atomic_record(eng, wty));
}

// Refuses a value of a type that the IR doesn't have: binary128 (#5600), a complex number (#5956) or one in such an _Atomic object.
// The function takes -O0's code.
static inline __attribute__((always_inline)) bool wf_b1_refuse_type(WfB1FnCtx* fc, uint32_t wf_ty)
{
    const bool binary128 = wf_ty_is_float128(wf_ty);
    const bool complex = !binary128 && wf_ty_is_complex(fc->eng, wf_ty);
    const bool atomic = wf_b1_is_atomic_memory(fc->eng, wf_ty);
    if (BUSTER_UNLIKELY(binary128 || complex || atomic))
    {
        wf_b1_refuse(fc, complex ? WF_B1_REFUSE_COMPLEX_TYPE : WF_B1_REFUSE_UNSUPPORTED_EXPR,
                     atomic ? "an _Atomic object of more than 8 bytes or of a struct or union type" : binary128 ? "a binary128 value" : "a complex value");
    }
    return binary128 || complex || atomic;
}

// The name id has a meaning already where fc->decl_at declares it. The words of an error are those of -O0's copy, which reads the function
// again.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_declare_again_cold(WfB1FnCtx* fc, uint32_t id, WfBind bind, WfTypeCode code)
{
    if (wf_undo_of(fc->eng, id) != UINT32_MAX)
    {
        wf_declare_local_again_cold(fc->eng, id, bind, code, fc->decl_at);
    }
}

// Declares a name in the function: a local variable, or a typedef, whose var_id and sym_id are UINT32_MAX and whose flags
// have BUSTER_WF_B1_LOC_TYPEDEF. The engine's own evaluators and parsers, which constant expressions, typeof and local types
// go through, find it in binds as bind; wf_bind_pop_to takes it back where wf_b1_loc_pop_to does.
#ifndef BUSTER_WF_B1_LOC_TYPEDEF
#define BUSTER_WF_B1_LOC_TYPEDEF 8u
#endif
#ifndef BUSTER_WF_B1_LOC_HAS_MFL
#define BUSTER_WF_B1_LOC_HAS_MFL 16u
#endif
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_loc_push(WfB1FnCtx* fc, uint32_t ident_id, WfBind bind, WfTypeCode code, uint32_t var_id, uint32_t sym_id,
                           uint32_t wf_ty, uint32_t opt_ty, uint8_t flags)
{
    WfB1ModuleCtx* const mc = fc->mc;
    if (BUSTER_LIKELY(ident_id != 0u && ident_id < mc->ident_cap))
    {
        WfB1LocFast* const slot = &mc->loc_fast[ident_id];
        const uint32_t paux = slot->aux;
        const bool is_dirty = (paux & BUSTER_WF_B1_LOC_DIRTY) != 0u;
        if (BUSTER_LIKELY(!is_dirty))
        {
            if (BUSTER_LIKELY(fc->loc_dirty_count < fc->loc_dirty_cap))
            {
                fc->loc_dirty[fc->loc_dirty_count++] = ident_id;
            }
            if (BUSTER_LIKELY(fc->loc_undo_count < fc->loc_undo_cap))
            {
                WfB1LocUndo* const u = &fc->loc_undo[fc->loc_undo_count++];
                u->ident_id = ident_id;
                u->entered = 0u;
                u->prev.var_id = 0u;
                u->prev.wf_ty = 0u;
                u->prev.meta_fast = 0u;
                u->prev.aux = 0u;
            }
            else
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "too many locals");
            }
        }
        else if (BUSTER_LIKELY(fc->loc_undo_count < fc->loc_undo_cap))
        {
            WfB1LocUndo* const u = &fc->loc_undo[fc->loc_undo_count++];
            u->ident_id = ident_id;
            u->entered = 0u;
            u->prev.var_id = slot->var_id;
            u->prev.wf_ty = slot->wf_ty;
            u->prev.meta_fast = slot->meta_fast;
            u->prev.aux = paux & ~BUSTER_WF_B1_LOC_DIRTY;
        }
        else
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "too many locals");
        }
        if (BUSTER_UNLIKELY(mc->eng->binds[ident_id] != 0u))
        {
            wf_b1_declare_again_cold(fc, ident_id, bind, code);
        }
        wf_bind_push(mc->eng, ident_id, bind, code);
        mc->eng->undo_at[mc->eng->undo_count - 1u] = fc->decl_at + 1u;
        const bool has_var = var_id != UINT32_MAX;
        const bool has_sym = sym_id != UINT32_MAX;
        uint32_t fl = ((uint32_t)flags & (BUSTER_WF_B1_LOC_VLA | BUSTER_WF_B1_LOC_STATIC | BUSTER_WF_B1_LOC_TYPEDEF)) |
                      BUSTER_WF_B1_LOC_DIRTY | (has_var ? BUSTER_WF_B1_LOC_HAS_VAR : 0u) |
                      (has_sym ? BUSTER_WF_B1_LOC_HAS_SYM : 0u);
        if (BUSTER_UNLIKELY(opt_ty != 0u && wf_b1_opt_mfl_fast(fc->opt, opt_ty) != 0u))
        {
            fl |= BUSTER_WF_B1_LOC_HAS_MFL;
        }
        const bool fast_ssa_var = has_var && (fl & BUSTER_WF_B1_LOC_HAS_MFL) == 0u &&
                                  fc->ssa->vars[var_id].is_stack_homed == 0u;
        const uint32_t mfast = fast_ssa_var ? ((opt_ty << 8) | (uint32_t)WF_B1_V_VAR) : 0u;
        const uint32_t vs = has_var ? var_id : (has_sym ? sym_id : 0u);
        slot->var_id = vs;
        slot->wf_ty = wf_ty;
        slot->meta_fast = mfast;
        slot->aux = fl | (opt_ty << 8);
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_loc_bind_slow_cold(WfB1FnCtx* fc, uint32_t ident_id, uint32_t var_id, uint32_t wf_ty,
                                     WfTypeCode code, uint32_t opt_ty)
{
    (void)wf_b1_refuse_type(fc, wf_ty);
    wf_b1_loc_push(fc, ident_id, wf_bind_local_stack(0, wf_ty), code, var_id, UINT32_MAX, wf_ty, opt_ty, 0u);
}

// 6-arg leaf fast path for normal parameters and locals (flags == 0, sym_id == UINT32_MAX, opt_ty == 0): tail-calls slow path on rare cases.
BUSTER_WF_OPT_B1_HOT
static void wf_b1_loc_bind_local(WfB1FnCtx* fc, uint32_t ident_id, uint32_t var_id, uint32_t wf_ty,
                                 WfTypeCode code, uint32_t opt_ty)
{
    WfEngine* const eng = fc->eng;
    WfB1ModuleCtx* const mc = fc->mc;
#if BUSTER_WF_ENABLE_TRACE
    const bool trace_ok = eng->trace_on == 0u;
#else
    const bool trace_ok = true;
#endif
    if (BUSTER_LIKELY(opt_ty == 0u && ident_id != 0u && ident_id < mc->ident_cap && var_id != UINT32_MAX &&
                      (wf_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != BUSTER_WF_TY_STRUCT &&
                      !wf_ty_is_float128(wf_ty) &&
                      fc->loc_undo_count < fc->loc_undo_cap && fc->loc_dirty_count < fc->loc_dirty_cap &&
                      eng->undo_count < BUSTER_WF_MAX_UNDO && eng->binds[ident_id] == 0u && trace_ok))
    {
        const uint32_t uc = eng->undo_count;
        WfUndo* const eu = &eng->undo[uc];
        eu->ident_id = ident_id;
        eu->prev_next_callee = eng->fn_next_callee;
        eu->prev = 0u;
        eu->prev_code = wf_swap_local_ex(eng, ident_id, code);
        eng->undo_at[uc] = fc->decl_at + 1u;
        eng->undo_count = uc + 1u;
        eng->binds[ident_id] = wf_bind_local_stack(0, wf_ty);

        WfB1LocFast* const slot = &mc->loc_fast[ident_id];
        const uint32_t paux = slot->aux;
        const uint32_t ucnt = fc->loc_undo_count;
        WfB1LocUndo* const u = &fc->loc_undo[ucnt];
        fc->loc_undo_count = ucnt + 1u;
        u->ident_id = ident_id;
        u->entered = 0u;
        if (BUSTER_LIKELY((paux & BUSTER_WF_B1_LOC_DIRTY) == 0u))
        {
            const uint32_t dcnt = fc->loc_dirty_count;
            fc->loc_dirty[dcnt] = ident_id;
            fc->loc_dirty_count = dcnt + 1u;
            u->prev = (WfB1LocFast){ 0u, 0u, 0u, 0u };
        }
        else
        {
            u->prev = *slot;
            u->prev.aux = paux & ~BUSTER_WF_B1_LOC_DIRTY;
        }
        slot->var_id = var_id;
        slot->wf_ty = wf_ty;
        slot->meta_fast = fc->ssa->vars[var_id].is_stack_homed == 0u ? (uint32_t)WF_B1_V_VAR : 0u;
        slot->aux = BUSTER_WF_B1_LOC_DIRTY | BUSTER_WF_B1_LOC_HAS_VAR;
    }
    else
    {
        wf_b1_loc_bind_slow_cold(fc, ident_id, var_id, wf_ty, code, opt_ty);
    }
}

// Declares a local variable, of which only the type counts in binds.
static inline void wf_b1_loc_bind(WfB1FnCtx* fc, uint32_t ident_id, uint32_t var_id, uint32_t sym_id,
                                  uint32_t wf_ty, WfTypeCode code, uint32_t opt_ty, uint8_t flags)
{
    if (flags == 0u && sym_id == UINT32_MAX)
    {
        wf_b1_loc_bind_local(fc, ident_id, var_id, wf_ty, code, opt_ty);
    }
    else
    {
        (void)wf_b1_refuse_type(fc, wf_ty);
        wf_b1_loc_push(fc, ident_id, wf_bind_local_stack(0, wf_ty), code, var_id, sym_id, wf_ty, opt_ty, flags);
    }
}

static inline void wf_b1_loc_pop_to(WfB1FnCtx* fc, uint32_t mark)
{
    WfB1ModuleCtx* const mc = fc->mc;
    while (fc->loc_undo_count > mark)
    {
        fc->loc_undo_count -= 1u;
        const WfB1LocUndo u = fc->loc_undo[fc->loc_undo_count];
        const uint32_t id = u.ident_id;
        WfB1LocFast restored = u.prev;
        restored.aux |= mc->loc_fast[id].aux & BUSTER_WF_B1_LOC_DIRTY;
        mc->loc_fast[id] = restored;
    }
}

BUSTER_WF_OPT_B1_RARE_OZ
static void wf_b1_loc_entered_split_cold(WfB1FnCtx* fc, const WfOptSsaVar* sv)
{
    for (uint32_t k = 0u; k < sv->align; k += 1u)
    {
        fc->ssa->vars[sv->alloca_inst + k].read_flags &= (uint8_t)~BUSTER_WF_SSA_VAR_DECLARED;
    }
}

static inline void wf_b1_loc_entered(WfB1FnCtx* fc, WfB1LocFast at)
{
    if ((at.aux & BUSTER_WF_B1_LOC_HAS_VAR) != 0u)
    {
        WfOptSsaVar* const sv = &fc->ssa->vars[at.var_id];
        sv->read_flags &= (uint8_t)~BUSTER_WF_SSA_VAR_DECLARED;
        if (BUSTER_UNLIKELY(sv->is_stack_homed == 2u))
        {
            wf_b1_loc_entered_split_cold(fc, sv);
        }
    }
}

// A label can bypass the declarations from MARK on. A case starts at its switch, a named label at zero.
// Walk backwards, linking each visited row straight to MARK. A pop leaves every surviving link valid.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_label_enters(WfB1FnCtx* fc, uint32_t mark)
{
    for (uint32_t i = fc->loc_undo_count; i > mark;)
    {
        BUSTER_WF_JUMP_COUNT(fc->eng, jump_steps, 1u);
        WfB1LocUndo* const u = &fc->loc_undo[i - 1u];
        const uint32_t skip = u->entered;
        if (skip == 0u)
        {
            wf_b1_loc_entered(fc, fc->mc->loc_fast[u->ident_id]);
            wf_b1_loc_entered(fc, u->prev); // the binding this one hides
        }
        if (skip < i - mark)
        {
            u->entered = i - mark;
        }
        i -= skip == 0u ? 1u : skip;
    }
}

static inline void wf_b1_loc_clear_all(WfB1FnCtx* fc)
{
    WfB1ModuleCtx* const mc = fc->mc;
    for (uint32_t i = 0u; i < fc->loc_dirty_count; i += 1u)
    {
        mc->loc_fast[fc->loc_dirty[i]] = (WfB1LocFast){ 0u, 0u, 0u, 0u };
    }
    fc->loc_dirty_count = 0u;
    fc->loc_undo_count = 0u;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_label_bb(WfB1FnCtx* fc, uint32_t ident_id, WfJumpName* name, bool mark_addr_taken)
{
    const uint32_t i = name->b1_slot;
    uint32_t bb = BUSTER_WF_IR_BB_NONE;
    if (i < fc->lbl_count && fc->lbl_ident[i] == ident_id)
    {
        bb = fc->lbl_bb[i];
        if (mark_addr_taken)
        {
            fc->lbl_addr_taken[i] = 1u;
            wf_opt_ssa_mark_bb_addr_taken_cold(fc->ssa, bb);
        }
    }
    if (bb == BUSTER_WF_IR_BB_NONE)
    {
        if (fc->lbl_count >= fc->lbl_cap)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "goto label table capacity exceeded");
        }
        else
        {
            bb = wf_opt_ssa_new_block(fc->ssa);
            if (bb == BUSTER_WF_IR_BB_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "basic block capacity exceeded");
            }
            else
            {
                const uint32_t idx = fc->lbl_count++;
                name->b1_slot = (uint16_t)idx;
                fc->lbl_ident[idx] = ident_id;
                fc->lbl_bb[idx] = bb;
                fc->lbl_defined[idx] = 0u;
                fc->lbl_addr_taken[idx] = mark_addr_taken ? 1u : 0u;
                if (mark_addr_taken)
                {
                    wf_opt_ssa_mark_bb_addr_taken_cold(fc->ssa, bb);
                }
            }
        }
    }
    return bb;
}

static inline uint32_t wf_b1_get_label_bb(WfB1FnCtx* fc, uint32_t ident_id, bool mark_addr_taken)
{
    return wf_b1_label_bb(fc, ident_id, wf_jump_name_cold(fc->eng, ident_id), mark_addr_taken);
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_emit_slow_cold(WfB1FnCtx* fc, uint8_t op, uint8_t ty, uint16_t flags,
                                     uint32_t op0, uint32_t op1, uint32_t op2, uint64_t imm_u64,
                                     uint32_t alias_id, uint32_t meta)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (wf_b1_ok(fc))
    {
        id = wf_opt_ssa_emit(fc->ssa, op, ty, flags, op0, op1, op2, imm_u64, alias_id, meta);
        if (id == BUSTER_WF_IR_VAL_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA draft instruction capacity exceeded");
        }
    }
    return id;
}

// Leaf-fast emitter: 0 pushes, 0 stack frame, tail-calls slow path only on refusal/non-contig/special!
BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_emit_checked(WfB1FnCtx* fc, uint8_t op, uint8_t ty, uint16_t flags,
                                   uint32_t op0, uint32_t op1, uint32_t op2, uint64_t imm_u64,
                                   uint32_t alias_id, uint32_t meta)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t dc = ssa->draft_count;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && ssa->cur_bb_contig && dc < ssa->draft_cap &&
                      (wf_ir_op_special_tbl[op] | (flags & BUSTER_WF_IR_F_IMPLICIT_HELPER)) == 0u))
    {
        id = dc;
        ssa->draft_count = dc + 1u;
        ssa->draft_inst[dc] = (WfOptInst){ op, ty, flags, op0, op1, op2 };
        ssa->draft_aux[dc] = (WfOptInstAux){ imm_u64, alias_id, meta };
    }
    else
    {
        id = wf_b1_emit_slow_cold(fc, op, ty, flags, op0, op1, op2, imm_u64, alias_id, meta);
    }
    return id;
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_emit_imm(WfB1FnCtx* fc, uint8_t op, uint8_t ty, uint64_t imm_u64)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t dc = ssa->draft_count;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && ssa->cur_bb_contig && dc < ssa->draft_cap &&
                      op != WF_IR_OP_BLOCKADDR))
    {
        id = dc;
        ssa->draft_count = dc + 1u;
        ssa->draft_inst[dc] = (WfOptInst){ op, ty, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        ssa->draft_aux[dc] = (WfOptInstAux){ imm_u64, 0u, 0u };
    }
    else
    {
        id = wf_b1_emit_slow_cold(fc, op, ty, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                  BUSTER_WF_IR_VAL_NONE, imm_u64, 0u, 0u);
    }
    return id;
}

// The value of draft row ID, zero-extended from its type, when it is an integer constant of at most 64 bits.
static inline bool wf_b1_const_int(const WfOptSsaBuilder* ssa, uint32_t id, uint64_t* value)
{
    const bool known = id < ssa->draft_count && ssa->draft_inst[id].op == WF_IR_OP_ICONST && ssa->draft_inst[id].ty >= WF_IR_TY_I1 &&
                       ssa->draft_inst[id].ty <= WF_IR_TY_I64;
    *value = known ? _bzhi_u64(ssa->draft_aux[id].imm_u64, wf_ir_type_bits(ssa->draft_inst[id].ty)) : 0u;
    return known;
}

// A sign-extended from its low BITS.
static inline int64_t wf_b1_sext(uint64_t a, uint32_t bits)
{
    return (int64_t)(a << (64u - bits)) >> (64u - bits);
}

static bool wf_b1_fold_icmp(uint8_t pred, uint64_t a, uint64_t b, int64_t sa, int64_t sb)
{
    const bool holds[WF_IR_ICMP_COUNT] = {
        [WF_IR_ICMP_EQ] = a == b,    [WF_IR_ICMP_NE] = a != b,    [WF_IR_ICMP_SLT] = sa < sb, [WF_IR_ICMP_SLE] = sa <= sb,
        [WF_IR_ICMP_SGT] = sa > sb,  [WF_IR_ICMP_SGE] = sa >= sb, [WF_IR_ICMP_ULT] = a < b,   [WF_IR_ICMP_ULE] = a <= b,
        [WF_IR_ICMP_UGT] = a > b,    [WF_IR_ICMP_UGE] = a >= b,
    };
    return pred < WF_IR_ICMP_COUNT && holds[pred];
}

// Folds the integer operation OP of type TY on constants, as -O0's lowering folds what it parses: *VALUE gets the result. The
// ones without a defined result (a division by 0 or of the least value by -1, a shift past the width) are left for the code.
static inline __attribute__((always_inline)) bool wf_b1_fold_const(uint8_t op, uint32_t bits, uint32_t from, uint64_t a, uint64_t b, uint64_t* value)
{
    const int64_t sa = wf_b1_sext(a, from);
    const int64_t sb = wf_b1_sext(b, from);
    const bool shifts = op == WF_IR_OP_SHL || op == WF_IR_OP_LSHR || op == WF_IR_OP_ASHR;
    const bool divides = op == WF_IR_OP_SDIV || op == WF_IR_OP_SREM || op == WF_IR_OP_UDIV || op == WF_IR_OP_UREM;
    const bool least = sb == -1 && sa == wf_b1_sext(UINT64_C(1) << (from - 1u), from) && (op == WF_IR_OP_SDIV || op == WF_IR_OP_SREM);
    bool known = shifts ? b < bits : divides ? b != 0u && !least : true;
    uint64_t v = 0u;
    if (known)
    {
        switch (op)
        {
            case WF_IR_OP_ADD: v = a + b; break;
            case WF_IR_OP_SUB: v = a - b; break;
            case WF_IR_OP_MUL: v = a * b; break;
            case WF_IR_OP_AND: v = a & b; break;
            case WF_IR_OP_OR: v = a | b; break;
            case WF_IR_OP_XOR: v = a ^ b; break;
            case WF_IR_OP_SHL: v = a << b; break;
            case WF_IR_OP_LSHR: v = a >> b; break;
            case WF_IR_OP_ASHR: v = (uint64_t)(sa >> b); break;
            case WF_IR_OP_SDIV: v = (uint64_t)(sa / sb); break;
            case WF_IR_OP_SREM: v = (uint64_t)(sa % sb); break;
            case WF_IR_OP_UDIV: v = a / b; break;
            case WF_IR_OP_UREM: v = a % b; break;
            case WF_IR_OP_NEG: v = 0u - a; break;
            case WF_IR_OP_NOT: v = ~a; break;
            case WF_IR_OP_ZEXT: v = a; break;
            case WF_IR_OP_TRUNC: v = a; break;
            case WF_IR_OP_SEXT: v = (uint64_t)sa; break;
            default: known = false; break;
        }
    }
    *value = (uint64_t)wf_b1_sext(v, bits);
    return known;
}

// Whether draft row ID is a constant, the first test of what might fold.
static inline bool wf_b1_is_iconst(const WfOptSsaBuilder* ssa, uint32_t id)
{
    return id < ssa->draft_count && ssa->draft_inst[id].op == WF_IR_OP_ICONST;
}

static inline bool wf_b1_op2_might_fold(const WfOptSsaBuilder* ssa, uint8_t op, uint8_t ty, uint32_t op0, uint32_t op1)
{
    bool res = false;
    const uint32_t dc = ssa->draft_count;
    if (BUSTER_LIKELY(dc != 0u))
    {
        const uint32_t ok1 = (uint32_t)(op1 < dc);
        const uint32_t ok0 = (uint32_t)(op0 < dc);
        uint32_t i1 = ok1 != 0u ? op1 : 0u;
        uint32_t i0 = ok0 != 0u ? op0 : 0u;
        __asm__("" : "+r"(i1), "+r"(i0));
        const uint32_t c1 = ok1 & (uint32_t)(ssa->draft_inst[i1].op == WF_IR_OP_ICONST);
        const uint32_t c0 = ok0 & (uint32_t)(ssa->draft_inst[i0].op == WF_IR_OP_ICONST);
        const uint64_t bv = ssa->draft_aux[i1].imm_u64;
        const uint64_t bm = ty <= WF_IR_TY_I32 ? (uint64_t)(uint32_t)bv : bv;
        const uint32_t is_z = (uint32_t)(bv == 0u) | ((uint32_t)(ty <= WF_IR_TY_I16) & (uint32_t)((uint8_t)bv == 0u));
        const uint32_t is_mul_p2 = (uint32_t)(op == WF_IR_OP_MUL) & (uint32_t)((bm & (bm - 1u)) == 0u);
        const uint32_t is_and_all = (uint32_t)(op == WF_IR_OP_AND) &
                                    ((uint32_t)((uint32_t)bv == UINT32_MAX) |
                                     ((uint32_t)(ty <= WF_IR_TY_I16) & (uint32_t)((uint8_t)bv == UINT8_MAX)));
        const uint32_t is_div1 = (uint32_t)((uint8_t)bv == 1u) &
                                 ((uint32_t)(op == WF_IR_OP_SDIV) | (uint32_t)(op == WF_IR_OP_UDIV) |
                                  (uint32_t)(op == WF_IR_OP_SREM) | (uint32_t)(op == WF_IR_OP_UREM));
        uint32_t fold = c1 & (c0 | is_z | is_mul_p2 | is_and_all | is_div1);
        __asm__("" : "+r"(fold));
        res = fold != 0u;
    }
    return res;
}

// The row that OP of type TY on OP0 and OP1 comes to without a new operation: a constant, or OP0 when OP1 leaves it as it is.
// A remainder by one is 0; OP0 has run already.
// BUSTER_WF_IR_VAL_NONE when there is none. *OP and *OP1 may change to a cheaper operation: a multiplication by a power of two
// is a shift, which an address can hold.
BUSTER_WF_OPT_B1_WARM
static uint32_t wf_b1_fold(WfB1FnCtx* fc, uint8_t* op, uint8_t ty, uint32_t op0, uint32_t* op1, uint8_t pred)
{
    const WfOptSsaBuilder* const ssa = fc->ssa;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    uint64_t a = 0u;
    uint64_t b = 0u;
    const bool two = *op1 != BUSTER_WF_IR_VAL_NONE;
    const bool known_b = two && wf_b1_const_int(ssa, *op1, &b);
    const bool known_a = (!two || known_b) && wf_b1_const_int(ssa, op0, &a);
    if (known_a && fc->refused == WF_B1_OK)
    {
        const uint32_t from = wf_ir_type_bits(ssa->draft_inst[op0].ty);
        uint64_t v = 0u;
        if (*op == WF_IR_OP_ICMP)
        {
            id = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, WF_IR_TY_I1, wf_b1_fold_icmp(pred, a, b, wf_b1_sext(a, from), wf_b1_sext(b, from)) ? 1u : 0u);
        }
        else if (ty >= WF_IR_TY_I8 && ty <= WF_IR_TY_I64 && wf_b1_fold_const(*op, wf_ir_type_bits(ty), from, a, b, &v))
        {
            id = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, ty, v);
        }
    }
    else if (known_b && ty >= WF_IR_TY_I8 && ty <= WF_IR_TY_I64)
    {
        const uint32_t bits = wf_ir_type_bits(ty);
        const uint32_t by_zero = (UINT32_C(1) << WF_IR_OP_ADD) | (UINT32_C(1) << WF_IR_OP_SUB) | (UINT32_C(1) << WF_IR_OP_OR) |
                                 (UINT32_C(1) << WF_IR_OP_XOR) | (UINT32_C(1) << WF_IR_OP_SHL) | (UINT32_C(1) << WF_IR_OP_LSHR) |
                                 (UINT32_C(1) << WF_IR_OP_ASHR);
        const bool same = (b == 0u && *op < 32u && ((by_zero >> *op) & 1u) != 0u) || (*op == WF_IR_OP_AND && b == _bzhi_u64(UINT64_MAX, bits)) ||
                          (b == 1u && (*op == WF_IR_OP_MUL || *op == WF_IR_OP_SDIV || *op == WF_IR_OP_UDIV));
        if (same)
        {
            id = op0;
        }
        else if (b == 1u && (*op == WF_IR_OP_SREM || *op == WF_IR_OP_UREM))
        {
            id = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, ty, 0u);
        }
        else if (*op == WF_IR_OP_MUL && b != 0u && (b & (b - 1u)) == 0u)
        {
            *op = WF_IR_OP_SHL;
            *op1 = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, ty, (uint64_t)_tzcnt_u64(b));
        }
    }
    return id;
}

BUSTER_WF_OPT_B1_COLD_OZ static bool wf_b1_const_ptr(const WfOptSsaBuilder* ssa, uint32_t id, uint64_t* value);
BUSTER_WF_OPT_B1_COLD_OZ static bool wf_b1_const_i128_pair(const WfOptSsaBuilder* ssa, uint32_t id, uint64_t* lo, uint64_t* hi);
BUSTER_WF_OPT_B1_COLD_OZ static uint32_t wf_b1_fold_i128_cold(WfB1FnCtx* fc, uint8_t op, uint8_t ty, uint32_t op0, uint32_t op1);
BUSTER_WF_OPT_B1_COLD_OZ static bool wf_b1_const_fp(const WfOptSsaBuilder* ssa, uint32_t id, WfReal* out, WfRealFormat* out_fmt);
BUSTER_WF_OPT_B1_COLD_OZ static uint32_t wf_b1_emit_fconst_real(WfB1FnCtx* fc, uint8_t ir_ty, WfReal val);
BUSTER_WF_OPT_B1_COLD_OZ static uint32_t wf_b1_emit_fcmp(WfB1FnCtx* fc, uint32_t pred_raw, uint32_t op0, uint32_t op1);
static BUSTER_WF_OPT_B1_COLD_OZ uint32_t wf_b1_emit_iconst128_pair_cold(WfB1FnCtx* fc, uint64_t lo_val, uint64_t hi_val);

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_emit_op2_slow_cold(WfB1FnCtx* fc, uint8_t op, uint8_t ty, uint32_t op0, uint32_t op1)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (wf_b1_ok(fc))
    {
        WfOptSsaBuilder* const ssa = fc->ssa;
        if (ty == WF_IR_TY_I128 && op != WF_IR_OP_I128_MAKE)
        {
            id = wf_b1_fold_i128_cold(fc, op, ty, op0, op1);
        }
        else if (wf_b1_op2_might_fold(ssa, op, ty, op0, op1))
        {
            id = wf_b1_fold(fc, &op, ty, op0, &op1, 0u);
        }
        if (id == BUSTER_WF_IR_VAL_NONE)
        {
            id = wf_b1_emit_checked(fc, op, ty, 0u, op0, op1, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        }
    }
    return id;
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_emit_op2(WfB1FnCtx* fc, uint8_t op, uint8_t ty, uint32_t op0, uint32_t op1)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t dc = ssa->draft_count;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    bool fast_ok = false;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && ssa->cur_bb_contig && dc < ssa->draft_cap))
    {
        if (op1 < dc && ssa->draft_inst[op1].op == WF_IR_OP_ICONST)
        {
            const uint64_t bv = ssa->draft_aux[op1].imm_u64;
            const uint64_t bm = ty <= WF_IR_TY_I32 ? (uint64_t)(uint32_t)bv : bv;
            const bool c0 = op0 < dc && ssa->draft_inst[op0].op == WF_IR_OP_ICONST;
            const bool might = c0 || bv == 0u || (ty <= WF_IR_TY_I16 && (uint8_t)bv == 0u) ||
                               (op == WF_IR_OP_MUL && (bm & (bm - 1u)) == 0u) ||
                               (op == WF_IR_OP_AND &&
                                ((uint32_t)bv == UINT32_MAX || (ty <= WF_IR_TY_I16 && (uint8_t)bv == UINT8_MAX))) ||
                               ((uint8_t)bv == 1u && (op == WF_IR_OP_SDIV || op == WF_IR_OP_UDIV || op == WF_IR_OP_SREM || op == WF_IR_OP_UREM));
            fast_ok = !might;
        }
        else if (BUSTER_UNLIKELY(ty == WF_IR_TY_I128 && op != WF_IR_OP_I128_MAKE))
        {
            fast_ok = false;
        }
        else
        {
            fast_ok = true;
        }
    }
    if (BUSTER_LIKELY(fast_ok))
    {
        id = dc;
        ssa->draft_count = dc + 1u;
        ssa->draft_inst[dc] = (WfOptInst){ op, ty, 0u, op0, op1, BUSTER_WF_IR_VAL_NONE };
        ssa->draft_aux[dc] = (WfOptInstAux){ 0u, 0u, 0u };
    }
    else
    {
        id = wf_b1_emit_op2_slow_cold(fc, op, ty, op0, op1);
    }
    return id;
}

// Integer arithmetic with overflow FLAGS, which a cheaper operation in its place doesn't need: without them it wraps. A unary
// operation has no OP1.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_emit_int(WfB1FnCtx* fc, uint8_t op, uint8_t ty, uint16_t flags, uint32_t op0, uint32_t op1)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    uint8_t as = op;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_UNLIKELY(ty == WF_IR_TY_I128))
    {
        id = wf_b1_fold_i128_cold(fc, op, ty, op0, op1);
    }
    else
    {
        const bool might_fold = op1 != BUSTER_WF_IR_VAL_NONE ? wf_b1_op2_might_fold(ssa, op, ty, op0, op1)
                                                             : wf_b1_is_iconst(ssa, op0);
        id = BUSTER_UNLIKELY(might_fold) ? wf_b1_fold(fc, &as, ty, op0, &op1, 0u) : BUSTER_WF_IR_VAL_NONE;
    }
    if (BUSTER_LIKELY(id == BUSTER_WF_IR_VAL_NONE))
    {
        id = wf_b1_emit_checked(fc, as, ty, as == op ? flags : 0u, op0, op1, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
    }
    return id;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_emit_op1_slow_cold(WfB1FnCtx* fc, uint8_t op, uint8_t ty, uint32_t op0)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (wf_b1_ok(fc))
    {
        WfOptSsaBuilder* const ssa = fc->ssa;
        uint32_t none = BUSTER_WF_IR_VAL_NONE;
        if (ty == WF_IR_TY_I128 || (op == WF_IR_OP_TRUNC && op0 < ssa->draft_count && ssa->draft_inst[op0].ty == WF_IR_TY_I128))
        {
            id = wf_b1_fold_i128_cold(fc, op, ty, op0, none);
        }
        else if (wf_b1_is_iconst(ssa, op0))
        {
            id = wf_b1_fold(fc, &op, ty, op0, &none, 0u);
        }
        if (id == BUSTER_WF_IR_VAL_NONE)
        {
            id = wf_b1_emit_checked(fc, op, ty, 0u, op0, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        }
    }
    return id;
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_emit_op1(WfB1FnCtx* fc, uint8_t op, uint8_t ty, uint32_t op0)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t dc = ssa->draft_count;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    const bool might_fold = op0 < dc && (ssa->draft_inst[op0].op == WF_IR_OP_ICONST || ssa->draft_inst[op0].op == WF_IR_OP_I128_MAKE ||
                                         ty == WF_IR_TY_I128);
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && ssa->cur_bb_contig && dc < ssa->draft_cap && !might_fold))
    {
        id = dc;
        ssa->draft_count = dc + 1u;
        ssa->draft_inst[dc] = (WfOptInst){ op, ty, 0u, op0, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        ssa->draft_aux[dc] = (WfOptInstAux){ 0u, 0u, 0u };
    }
    else
    {
        id = wf_b1_emit_op1_slow_cold(fc, op, ty, op0);
    }
    return id;
}

// The complement is another condition. Never edit the original one, which can still be an expression's value.
// For a floating relation both its sense and its answer for unordered operands change.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_not_bit(WfB1FnCtx* fc, uint32_t bit, uint32_t after)
{
    static const uint8_t integer[WF_IR_ICMP_COUNT] = {
        [WF_IR_ICMP_EQ] = WF_IR_ICMP_NE,
        [WF_IR_ICMP_NE] = WF_IR_ICMP_EQ,
        [WF_IR_ICMP_SLT] = WF_IR_ICMP_SGE,
        [WF_IR_ICMP_SLE] = WF_IR_ICMP_SGT,
        [WF_IR_ICMP_SGT] = WF_IR_ICMP_SLE,
        [WF_IR_ICMP_SGE] = WF_IR_ICMP_SLT,
        [WF_IR_ICMP_ULT] = WF_IR_ICMP_UGE,
        [WF_IR_ICMP_ULE] = WF_IR_ICMP_UGT,
        [WF_IR_ICMP_UGT] = WF_IR_ICMP_ULE,
        [WF_IR_ICMP_UGE] = WF_IR_ICMP_ULT,
    };
    static const uint8_t real[WF_IR_FCMP_COUNT] = {
        [WF_IR_FCMP_OEQ] = WF_IR_FCMP_UNE,
        [WF_IR_FCMP_ONE] = WF_IR_FCMP_UEQ,
        [WF_IR_FCMP_OLT] = WF_IR_FCMP_UGE,
        [WF_IR_FCMP_OLE] = WF_IR_FCMP_UGT,
        [WF_IR_FCMP_OGT] = WF_IR_FCMP_ULE,
        [WF_IR_FCMP_OGE] = WF_IR_FCMP_ULT,
        [WF_IR_FCMP_ORD] = WF_IR_FCMP_UNO,
        [WF_IR_FCMP_UNO] = WF_IR_FCMP_ORD,
        [WF_IR_FCMP_UEQ] = WF_IR_FCMP_ONE,
        [WF_IR_FCMP_UNE] = WF_IR_FCMP_OEQ,
        [WF_IR_FCMP_ULT] = WF_IR_FCMP_OGE,
        [WF_IR_FCMP_ULE] = WF_IR_FCMP_OGT,
        [WF_IR_FCMP_UGT] = WF_IR_FCMP_OLE,
        [WF_IR_FCMP_UGE] = WF_IR_FCMP_OLT,
    };
    WfOptSsaBuilder* const ssa = fc->ssa;
    // Only re-emit a comparison at the point where it was evaluated. Otherwise its inputs
    // could have to stay live across a call, or a floating operation could be repeated.
    const uint8_t op = bit < after && bit + 1u == after ? ssa->draft_inst[bit].op : WF_IR_OP_COUNT;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    uint64_t bit_val = 0u;
    const bool sig_fcmp = op == WF_IR_OP_FCMP && (wf_ir_aux_lo(ssa->draft_aux[bit].imm_u64) & BUSTER_WF_IR_FCMP_SIGNAL) != 0u;
    if (wf_b1_const_int(ssa, bit, &bit_val))
    {
        id = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, WF_IR_TY_I1, bit_val == 0u ? 1u : 0u);
    }
    else if ((op == WF_IR_OP_ICMP || op == WF_IR_OP_FCMP) && !sig_fcmp)
    {
        const WfOptInst cmp = ssa->draft_inst[bit];
        const uint32_t pred = wf_ir_aux_lo(ssa->draft_aux[bit].imm_u64);
        const uint8_t inv = op == WF_IR_OP_ICMP ? integer[pred] : real[pred & BUSTER_WF_IR_FCMP_PRED_MASK];
        id = wf_b1_emit_checked(fc, op, WF_IR_TY_I1, cmp.flags, cmp.op0, cmp.op1, BUSTER_WF_IR_VAL_NONE, inv, 0u, 0u);
    }
    else
    {
        const uint32_t one = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, WF_IR_TY_I1, 1u);
        id = wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I1, bit, one);
    }
    return id;
}

static bool wf_b1_fold_i128_icmp(uint8_t pred, uint64_t alo, uint64_t ahi, uint64_t blo, uint64_t bhi)
{
    const unsigned __int128 ua = ((unsigned __int128)ahi << 64) | (unsigned __int128)alo;
    const unsigned __int128 ub = ((unsigned __int128)bhi << 64) | (unsigned __int128)blo;
    const __int128 sa = (__int128)ua;
    const __int128 sb = (__int128)ub;
    const bool holds[WF_IR_ICMP_COUNT] = {
        [WF_IR_ICMP_EQ] = ua == ub,  [WF_IR_ICMP_NE] = ua != ub,  [WF_IR_ICMP_SLT] = sa < sb, [WF_IR_ICMP_SLE] = sa <= sb,
        [WF_IR_ICMP_SGT] = sa > sb,  [WF_IR_ICMP_SGE] = sa >= sb, [WF_IR_ICMP_ULT] = ua < ub, [WF_IR_ICMP_ULE] = ua <= ub,
        [WF_IR_ICMP_UGT] = ua > ub,  [WF_IR_ICMP_UGE] = ua >= ub,
    };
    return pred < WF_IR_ICMP_COUNT && holds[pred];
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_emit_icmp_slow_cold(WfB1FnCtx* fc, uint8_t pred, uint32_t op0, uint32_t op1)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (wf_b1_ok(fc))
    {
        WfOptSsaBuilder* const ssa = fc->ssa;
        uint8_t op = WF_IR_OP_ICMP;
        uint64_t p0 = 0u;
        uint64_t p1 = 0u;
        uint64_t lo0 = 0u;
        uint64_t hi0 = 0u;
        uint64_t lo1 = 0u;
        uint64_t hi1 = 0u;
        if (wf_b1_is_iconst(ssa, op0) && wf_b1_is_iconst(ssa, op1))
        {
            id = wf_b1_fold(fc, &op, WF_IR_TY_I1, op0, &op1, pred);
        }
        if (id == BUSTER_WF_IR_VAL_NONE && op0 < ssa->draft_count && ssa->draft_inst[op0].ty == WF_IR_TY_PTR &&
            wf_b1_const_ptr(ssa, op0, &p0) && wf_b1_const_ptr(ssa, op1, &p1))
        {
            id = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, WF_IR_TY_I1, wf_b1_fold_icmp(pred, p0, p1, (int64_t)p0, (int64_t)p1) ? 1u : 0u);
        }
        else if (id == BUSTER_WF_IR_VAL_NONE && op0 < ssa->draft_count && ssa->draft_inst[op0].ty == WF_IR_TY_I128 &&
                 wf_b1_const_i128_pair(ssa, op0, &lo0, &hi0) && wf_b1_const_i128_pair(ssa, op1, &lo1, &hi1))
        {
            id = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, WF_IR_TY_I1, wf_b1_fold_i128_icmp(pred, lo0, hi0, lo1, hi1) ? 1u : 0u);
        }
        else if (id == BUSTER_WF_IR_VAL_NONE && pred <= WF_IR_ICMP_NE && op0 < ssa->draft_count && op0 + 1u == op1 &&
                 op1 + 1u == ssa->draft_count && ssa->draft_inst[op0].op == WF_IR_OP_ZEXT)
        {
            // A widened i1 is exactly zero or one. Reuse the comparison even through an assignment to an int.
            const uint32_t bit = ssa->draft_inst[op0].op0;
            uint64_t k = 0u;
            if (bit < op0 && bit + 1u == op0 && ssa->draft_inst[bit].ty == WF_IR_TY_I1 && wf_b1_const_int(ssa, op1, &k) && k <= 1u)
            {
                id = (pred == WF_IR_ICMP_NE) != (k != 0u) ? bit : wf_b1_not_bit(fc, bit, op0);
            }
        }
        if (id == BUSTER_WF_IR_VAL_NONE)
        {
            id = wf_b1_emit_checked(fc, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, op0, op1, BUSTER_WF_IR_VAL_NONE,
                                    (uint64_t)pred, 0u, 0u);
        }
    }
    return id;
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_emit_icmp(WfB1FnCtx* fc, uint8_t pred, uint32_t op0, uint32_t op1)
{
    static const uint64_t const_like = (UINT64_C(1) << WF_IR_OP_ICONST) | (UINT64_C(1) << WF_IR_OP_I128_MAKE) |
                                       (UINT64_C(1) << WF_IR_OP_ZEXT) | (UINT64_C(1) << WF_IR_OP_SEXT) |
                                       (UINT64_C(1) << WF_IR_OP_INTTOPTR) | (UINT64_C(1) << WF_IR_OP_BITCAST) |
                                       (UINT64_C(1) << WF_IR_OP_PTRADD);
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t dc = ssa->draft_count;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    const uint8_t o0 = op0 < dc ? ssa->draft_inst[op0].op : WF_IR_OP_COUNT;
    const uint8_t o1 = op1 < dc ? ssa->draft_inst[op1].op : WF_IR_OP_COUNT;
    const bool might_fold = o0 < 64u && o1 < 64u && (((const_like >> o0) & (const_like >> o1) & 1u) != 0u);
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && ssa->cur_bb_contig && dc < ssa->draft_cap && !might_fold))
    {
        id = dc;
        ssa->draft_count = dc + 1u;
        ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, op0, op1, BUSTER_WF_IR_VAL_NONE };
        ssa->draft_aux[dc] = (WfOptInstAux){ (uint64_t)pred, 0u, 0u };
    }
    else
    {
        id = wf_b1_emit_icmp_slow_cold(fc, pred, op0, op1);
    }
    return id;
}

// Whether ID is the address of a symbol that isn't weak, so that it is never null.
BUSTER_WF_COLD_END
static bool wf_b1_is_never_null(const WfB1FnCtx* fc, uint32_t id)
{
    const WfOptSsaBuilder* const ssa = fc->ssa;
    uint64_t off = 0u;
    if (id < ssa->draft_count && ssa->draft_inst[id].op == WF_IR_OP_PTRADD && wf_b1_const_int(ssa, ssa->draft_inst[id].op1, &off) && off == 0u)
    {
        id = ssa->draft_inst[id].op0;
    }
    const bool is_symbol = id < ssa->draft_count && ssa->draft_inst[id].op == WF_IR_OP_SYMADDR;
    return is_symbol && (fc->mc->mod->syms[wf_ir_aux_lo(ssa->draft_aux[id].imm_u64)].flags & BUSTER_WF_IR_SYM_WEAK) == 0u;
}

// Whether ID is a null pointer: a constant 0, or that converted to a pointer.
BUSTER_WF_COLD_END
static bool wf_b1_is_null(const WfOptSsaBuilder* ssa, uint32_t id)
{
    uint64_t ptr = 1u;
    return wf_b1_const_ptr(ssa, id, &ptr) && ptr == 0u;
}

// wf_b1_emit_icmp for the places where a function's name can come: a comparison of its address with null is known, and then nothing needs the
// address. So `if (f)` leaves no symbol for a function of another unit, as in clang (#6423).
BUSTER_WF_COLD_END
static uint32_t wf_b1_emit_icmp_name(WfB1FnCtx* fc, uint8_t pred, uint32_t op0, uint32_t op1)
{
    const WfOptSsaBuilder* const ssa = fc->ssa;
    const bool known = fc->refused == WF_B1_OK && pred <= WF_IR_ICMP_NE &&
                       ((wf_b1_is_null(ssa, op1) && wf_b1_is_never_null(fc, op0)) || (wf_b1_is_null(ssa, op0) && wf_b1_is_never_null(fc, op1)));
    return known ? wf_b1_emit_imm(fc, WF_IR_OP_ICONST, WF_IR_TY_I1, pred == WF_IR_ICMP_NE ? 1u : 0u) : wf_b1_emit_icmp(fc, pred, op0, op1);
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_emit_load(WfB1FnCtx* fc, uint8_t ty, uint16_t flags, uint32_t ptr, uint32_t alias_id, uint32_t meta)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t dc = ssa->draft_count;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && ssa->cur_bb_contig && dc < ssa->draft_cap))
    {
        id = dc;
        ssa->draft_count = dc + 1u;
        ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_LOAD, ty, flags, ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        ssa->draft_aux[dc] = (WfOptInstAux){ 0u, alias_id, meta };
    }
    else
    {
        id = wf_b1_emit_slow_cold(fc, WF_IR_OP_LOAD, ty, flags, ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                  0u, alias_id, meta);
    }
    return id;
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_emit_store(WfB1FnCtx* fc, uint16_t flags, uint32_t ptr, uint32_t val, uint32_t alias_id, uint32_t meta)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t dc = ssa->draft_count;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && ssa->cur_bb_contig && dc < ssa->draft_cap))
    {
        id = dc;
        ssa->draft_count = dc + 1u;
        ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_STORE, WF_IR_TY_VOID, flags, ptr, val, BUSTER_WF_IR_VAL_NONE };
        ssa->draft_aux[dc] = (WfOptInstAux){ 0u, alias_id, meta };
    }
    else
    {
        id = wf_b1_emit_slow_cold(fc, WF_IR_OP_STORE, WF_IR_TY_VOID, flags, ptr, val, BUSTER_WF_IR_VAL_NONE,
                                  0u, alias_id, meta);
    }
    return id;
}

static BUSTER_WF_OPT_B1_COLD_OZ uint32_t wf_b1_emit_iconst128_pair_cold(WfB1FnCtx* fc, uint64_t lo_val, uint64_t hi_val)
{
    const uint32_t lo = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, WF_IR_TY_I64, lo_val);
    const uint32_t hi = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, WF_IR_TY_I64, hi_val);
    return wf_b1_emit_checked(fc, WF_IR_OP_I128_MAKE, WF_IR_TY_I128, 0u, lo, hi, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
}

static BUSTER_WF_OPT_B1_COLD_OZ uint32_t wf_b1_emit_iconst128_cold(WfB1FnCtx* fc, uint64_t val)
{
    return wf_b1_emit_iconst128_pair_cold(fc, val, 0u);
}

static inline uint32_t wf_b1_emit_iconst(WfB1FnCtx* fc, uint8_t ir_ty, uint64_t val)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_UNLIKELY(ir_ty == WF_IR_TY_I128))
    {
        id = wf_b1_emit_iconst128_cold(fc, val);
    }
    else
    {
        id = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, ir_ty, val);
    }
    return id;
}

static uint32_t wf_b1_emit_fconst_bytes(WfB1FnCtx* fc, uint64_t lo, uint64_t hi)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (fc->ssa->const_pool_count >= fc->ssa->const_pool_cap)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "f80 const pool capacity exceeded");
    }
    else
    {
        const uint32_t cidx = fc->ssa->const_pool_count++;
        fc->ssa->const_pool[cidx].lo = lo;
        fc->ssa->const_pool[cidx].hi = hi;
        id = wf_b1_emit_checked(fc, WF_IR_OP_FCONST, WF_IR_TY_F80, 0u,
                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                wf_ir_aux_pack(cidx, 0u), 0u, 0u);
    }
    return id;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_emit_fconst(WfB1FnCtx* fc, uint8_t ir_ty, uint64_t bits_u64)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (ir_ty == WF_IR_TY_F80)
    {
        double d = 0.0;
        memcpy(&d, &bits_u64, 8u);
        const WfF80 ld = wf_f80_from_f64(d);
        uint64_t lo = 0u;
        uint16_t hi = 0u;
        wf_ldouble_split(ld, &lo, &hi);
        id = wf_b1_emit_fconst_bytes(fc, lo, (uint64_t)hi);
    }
    else
    {
        id = wf_b1_emit_checked(fc, WF_IR_OP_FCONST, ir_ty, 0u,
                                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                bits_u64, 0u, 0u);
    }
    return id;
}

// The 64-bit address of draft row ID when it is a constant pointer (#6454).
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1_const_ptr(const WfOptSsaBuilder* ssa, uint32_t id, uint64_t* value)
{
    bool known = false;
    uint64_t delta = 0u;
    uint32_t cur = id;
    for (uint32_t depth = 0u; depth < 8u && cur < ssa->draft_count; depth += 1u)
    {
        const WfOptInst ins = ssa->draft_inst[cur];
        if (ins.op == WF_IR_OP_ICONST)
        {
            const uint64_t raw = ins.ty == WF_IR_TY_PTR ? ssa->draft_aux[cur].imm_u64
                                                        : _bzhi_u64(ssa->draft_aux[cur].imm_u64, wf_ir_type_bits(ins.ty));
            *value = raw + delta;
            known = true;
            break;
        }
        else if (ins.op == WF_IR_OP_INTTOPTR || ins.op == WF_IR_OP_BITCAST)
        {
            cur = ins.op0;
        }
        else if (ins.op == WF_IR_OP_PTRADD)
        {
            uint64_t off = 0u;
            if (!wf_b1_const_int(ssa, ins.op1, &off))
            {
                break;
            }
            delta += off;
            cur = ins.op0;
        }
        else
        {
            break;
        }
    }
    return known;
}

// The 128-bit integer value of draft row ID when it is a constant (#6454).
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1_const_i128_pair(const WfOptSsaBuilder* ssa, uint32_t id, uint64_t* lo, uint64_t* hi)
{
    bool known = false;
    if (id < ssa->draft_count && ssa->draft_inst[id].ty == WF_IR_TY_I128)
    {
        const WfOptInst ins = ssa->draft_inst[id];
        if (ins.op == WF_IR_OP_I128_MAKE)
        {
            known = wf_b1_const_int(ssa, ins.op0, lo) && wf_b1_const_int(ssa, ins.op1, hi);
        }
        else if (ins.op == WF_IR_OP_ZEXT)
        {
            known = wf_b1_const_int(ssa, ins.op0, lo);
            *hi = 0u;
        }
        else if (ins.op == WF_IR_OP_SEXT)
        {
            uint64_t v = 0u;
            if (wf_b1_const_int(ssa, ins.op0, &v))
            {
                const int64_t sv = wf_b1_sext(v, wf_ir_type_bits(ssa->draft_inst[ins.op0].ty));
                *lo = (uint64_t)sv;
                *hi = sv < 0 ? UINT64_MAX : 0u;
                known = true;
            }
        }
    }
    return known;
}

// Folds 128-bit constant conversions and arithmetic into I128_MAKE / ICONST (#6454).
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_fold_i128_cold(WfB1FnCtx* fc, uint8_t op, uint8_t ty, uint32_t op0, uint32_t op1)
{
    const WfOptSsaBuilder* const ssa = fc->ssa;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (fc->refused == WF_B1_OK)
    {
        if (ty == WF_IR_TY_I128 && (op == WF_IR_OP_SEXT || op == WF_IR_OP_ZEXT))
        {
            uint64_t v = 0u;
            if (wf_b1_const_int(ssa, op0, &v))
            {
                const int64_t sv = wf_b1_sext(v, wf_ir_type_bits(ssa->draft_inst[op0].ty));
                const uint64_t lo = op == WF_IR_OP_SEXT ? (uint64_t)sv : v;
                const uint64_t hi = op == WF_IR_OP_SEXT && sv < 0 ? UINT64_MAX : 0u;
                id = wf_b1_emit_iconst128_pair_cold(fc, lo, hi);
            }
        }
        else if (op == WF_IR_OP_TRUNC && ty >= WF_IR_TY_I8 && ty <= WF_IR_TY_I64)
        {
            uint64_t lo = 0u;
            uint64_t hi = 0u;
            if (wf_b1_const_i128_pair(ssa, op0, &lo, &hi))
            {
                id = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, ty, (uint64_t)wf_b1_sext(lo, wf_ir_type_bits(ty)));
            }
        }
        else if (ty == WF_IR_TY_I128)
        {
            uint64_t alo = 0u;
            uint64_t ahi = 0u;
            uint64_t blo = 0u;
            uint64_t bhi = 0u;
            const bool two = op1 != BUSTER_WF_IR_VAL_NONE;
            if (wf_b1_const_i128_pair(ssa, op0, &alo, &ahi) && (!two || wf_b1_const_i128_pair(ssa, op1, &blo, &bhi)))
            {
                const unsigned __int128 ua = ((unsigned __int128)ahi << 64) | (unsigned __int128)alo;
                const unsigned __int128 ub = ((unsigned __int128)bhi << 64) | (unsigned __int128)blo;
                const __int128 sa = (__int128)ua;
                const __int128 sb = (__int128)ub;
                const __int128 smin = (__int128)((unsigned __int128)1u << 127);
                const bool shifts = op == WF_IR_OP_SHL || op == WF_IR_OP_LSHR || op == WF_IR_OP_ASHR;
                const bool divides = op == WF_IR_OP_SDIV || op == WF_IR_OP_SREM || op == WF_IR_OP_UDIV || op == WF_IR_OP_UREM;
                const bool least = sb == -1 && sa == smin && (op == WF_IR_OP_SDIV || op == WF_IR_OP_SREM);
                bool ok = shifts ? ub < 128u : divides ? ub != 0u && !least : true;
                unsigned __int128 r = 0u;
                if (ok)
                {
                    switch (op)
                    {
                        case WF_IR_OP_ADD: r = ua + ub; break;
                        case WF_IR_OP_SUB: r = ua - ub; break;
                        case WF_IR_OP_MUL: r = ua * ub; break;
                        case WF_IR_OP_AND: r = ua & ub; break;
                        case WF_IR_OP_OR: r = ua | ub; break;
                        case WF_IR_OP_XOR: r = ua ^ ub; break;
                        case WF_IR_OP_SHL: r = ua << (uint32_t)ub; break;
                        case WF_IR_OP_LSHR: r = ua >> (uint32_t)ub; break;
                        case WF_IR_OP_ASHR: r = sa < 0 ? ~((~ua) >> (uint32_t)ub) : (ua >> (uint32_t)ub); break;
                        case WF_IR_OP_SDIV: r = (unsigned __int128)(sa / sb); break;
                        case WF_IR_OP_SREM: r = (unsigned __int128)(sa % sb); break;
                        case WF_IR_OP_UDIV: r = ua / ub; break;
                        case WF_IR_OP_UREM: r = ua % ub; break;
                        case WF_IR_OP_NEG: r = 0u - ua; break;
                        case WF_IR_OP_NOT: r = ~ua; break;
                        default: ok = false; break;
                    }
                }
                if (ok)
                {
                    id = wf_b1_emit_iconst128_pair_cold(fc, (uint64_t)r, (uint64_t)(r >> 64));
                }
            }
        }
    }
    return id;
}

static inline WfRealFormat wf_b1_real_format(uint8_t ir_ty)
{
    return ir_ty == WF_IR_TY_F32 ? WF_REAL_F32 : (ir_ty == WF_IR_TY_F64 ? WF_REAL_F64 : WF_REAL_F80);
}

static bool wf_b1_fp_is_snan(WfRealFormat fmt, WfReal a)
{
    bool snan = false;
    if (fmt == WF_REAL_F32)
    {
        uint32_t b = 0u;
        memcpy(&b, &a.f32, 4u);
        snan = (b & UINT32_C(0x00400000)) == 0u;
    }
    else if (fmt == WF_REAL_F64)
    {
        uint64_t b = 0u;
        memcpy(&b, &a.f64, 8u);
        snan = (b & UINT64_C(0x0008000000000000)) == 0u;
    }
    else if (fmt == WF_REAL_F80)
    {
        snan = (a.f80.significand & (UINT64_C(1) << 62)) == 0u;
    }
    else
    {
        snan = (a.f128.high & (UINT64_C(1) << 47)) == 0u;
    }
    return snan;
}

BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1_const_fp(const WfOptSsaBuilder* ssa, uint32_t id, WfReal* out, WfRealFormat* out_fmt)
{
    bool known = false;
    if (id < ssa->draft_count && ssa->draft_inst[id].op == WF_IR_OP_FCONST && wf_ir_type_is_fp(ssa->draft_inst[id].ty))
    {
        const uint8_t ty = ssa->draft_inst[id].ty;
        memset(out, 0, sizeof(*out));
        if (ty == WF_IR_TY_F32)
        {
            const uint32_t b = (uint32_t)ssa->draft_aux[id].imm_u64;
            memcpy(&out->f32, &b, 4u);
            *out_fmt = WF_REAL_F32;
            known = true;
        }
        else if (ty == WF_IR_TY_F64)
        {
            const uint64_t b = ssa->draft_aux[id].imm_u64;
            memcpy(&out->f64, &b, 8u);
            *out_fmt = WF_REAL_F64;
            known = true;
        }
        else
        {
            const uint32_t cidx = wf_ir_aux_lo(ssa->draft_aux[id].imm_u64);
            if (cidx < ssa->const_pool_count)
            {
                out->f80 = wf_ldouble_join(ssa->const_pool[cidx].lo, (uint16_t)ssa->const_pool[cidx].hi);
                *out_fmt = WF_REAL_F80;
                known = true;
            }
        }
    }
    return known;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_emit_fconst_real(WfB1FnCtx* fc, uint8_t ir_ty, WfReal val)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (ir_ty == WF_IR_TY_F32)
    {
        uint32_t b = 0u;
        memcpy(&b, &val.f32, 4u);
        id = wf_b1_emit_fconst(fc, WF_IR_TY_F32, (uint64_t)b);
    }
    else if (ir_ty == WF_IR_TY_F64)
    {
        uint64_t b = 0u;
        memcpy(&b, &val.f64, 8u);
        id = wf_b1_emit_fconst(fc, WF_IR_TY_F64, b);
    }
    else
    {
        uint64_t lo = 0u;
        uint16_t hi = 0u;
        wf_ldouble_split(val.f80, &lo, &hi);
        id = wf_b1_emit_fconst_bytes(fc, lo, (uint64_t)hi);
    }
    return id;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_emit_fcmp(WfB1FnCtx* fc, uint32_t pred_raw, uint32_t op0, uint32_t op1)
{
    static const uint8_t masks[WF_IR_FCMP_COUNT] = {
        [WF_IR_FCMP_OEQ] = WF_REAL_EQUAL,
        [WF_IR_FCMP_ONE] = WF_REAL_LESS | WF_REAL_GREATER,
        [WF_IR_FCMP_OLT] = WF_REAL_LESS,
        [WF_IR_FCMP_OLE] = WF_REAL_LESS | WF_REAL_EQUAL,
        [WF_IR_FCMP_OGT] = WF_REAL_GREATER,
        [WF_IR_FCMP_OGE] = WF_REAL_GREATER | WF_REAL_EQUAL,
        [WF_IR_FCMP_ORD] = WF_REAL_LESS | WF_REAL_EQUAL | WF_REAL_GREATER,
        [WF_IR_FCMP_UNO] = WF_REAL_UNORDERED,
        [WF_IR_FCMP_UEQ] = WF_REAL_EQUAL | WF_REAL_UNORDERED,
        [WF_IR_FCMP_UNE] = WF_REAL_LESS | WF_REAL_GREATER | WF_REAL_UNORDERED,
        [WF_IR_FCMP_ULT] = WF_REAL_LESS | WF_REAL_UNORDERED,
        [WF_IR_FCMP_ULE] = WF_REAL_LESS | WF_REAL_EQUAL | WF_REAL_UNORDERED,
        [WF_IR_FCMP_UGT] = WF_REAL_GREATER | WF_REAL_UNORDERED,
        [WF_IR_FCMP_UGE] = WF_REAL_GREATER | WF_REAL_EQUAL | WF_REAL_UNORDERED,
    };
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (wf_b1_ok(fc))
    {
        WfReal a;
        WfReal b;
        WfRealFormat fa = WF_REAL_F64;
        WfRealFormat fb = WF_REAL_F64;
        const uint32_t pred = pred_raw & BUSTER_WF_IR_FCMP_PRED_MASK;
        if (pred < WF_IR_FCMP_COUNT && wf_b1_const_fp(fc->ssa, op0, &a, &fa) && wf_b1_const_fp(fc->ssa, op1, &b, &fb) && fa == fb)
        {
            const bool fenv = (fc->fp_flags & BUSTER_WF_IR_F_FP_FENV) != 0u;
            const bool a_nan = wf_real_compare(fa, a, a) == WF_REAL_UNORDERED;
            const bool b_nan = wf_real_compare(fa, b, b) == WF_REAL_UNORDERED;
            const bool snan = (a_nan && wf_b1_fp_is_snan(fa, a)) || (b_nan && wf_b1_fp_is_snan(fa, b));
            const bool sig = (pred_raw & BUSTER_WF_IR_FCMP_SIGNAL) != 0u;
            if (!fenv || (!snan && !(sig && (a_nan || b_nan))))
            {
                const WfRealOrder ord = wf_real_compare(fa, a, b);
                id = wf_b1_emit_imm(fc, WF_IR_OP_ICONST, WF_IR_TY_I1, ((uint8_t)ord & masks[pred]) != 0u ? 1u : 0u);
            }
        }
        if (id == BUSTER_WF_IR_VAL_NONE)
        {
            id = wf_b1_emit_checked(fc, WF_IR_OP_FCMP, WF_IR_TY_I1, fc->fp_flags, op0, op1, BUSTER_WF_IR_VAL_NONE, pred_raw, 0u, 0u);
        }
    }
    return id;
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_emit_br_id(WfB1FnCtx* fc, uint32_t target_bb)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && !fc->cur_terminated))
    {
        WfOptSsaBuilder* const ssa = fc->ssa;
        if (BUSTER_UNLIKELY(ssa->cur_bb == 0u && ssa->late_alloca_id == UINT32_MAX))
        {
            wf_opt_ssa_ensure_late_stack(ssa);
        }
        const uint32_t dc = ssa->draft_count;
        if (BUSTER_LIKELY(ssa->cur_bb_contig && dc < ssa->draft_cap))
        {
            id = dc;
            ssa->draft_count = dc + 1u;
            ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE,
                                               BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
            ssa->draft_aux[dc] = (WfOptInstAux){ wf_ir_aux_pack(target_bb, 0u), 0u, 0u };
        }
        else
        {
            id = wf_b1_emit_slow_cold(fc, WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE,
                                      BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(target_bb, 0u), 0u, 0u);
        }
        fc->cur_terminated = true;
    }
    return id;
}

static inline void wf_b1_emit_br(WfB1FnCtx* fc, uint32_t target_bb)
{
    (void)wf_b1_emit_br_id(fc, target_bb);
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_emit_cond_br_id(WfB1FnCtx* fc, uint32_t cond_i1, uint32_t true_bb, uint32_t false_bb)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && !fc->cur_terminated))
    {
        WfOptSsaBuilder* const ssa = fc->ssa;
        if (BUSTER_UNLIKELY(ssa->cur_bb == 0u && ssa->late_alloca_id == UINT32_MAX))
        {
            wf_opt_ssa_ensure_late_stack(ssa);
        }
        if (BUSTER_UNLIKELY((cond_i1 & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG))
        {
            cond_i1 = wf_opt_ssa_freeze_clobbered_read(ssa, cond_i1);
        }
        const uint32_t dc = ssa->draft_count;
        if (BUSTER_LIKELY(ssa->cur_bb_contig && dc < ssa->draft_cap))
        {
            id = dc;
            ssa->draft_count = dc + 1u;
            ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, cond_i1, true_bb, false_bb };
            ssa->draft_aux[dc] = (WfOptInstAux){ 0u, 0u, 0u };
        }
        else
        {
            id = wf_b1_emit_slow_cold(fc, WF_IR_OP_COND_BR, WF_IR_TY_VOID, 0u, cond_i1, true_bb, false_bb, 0u, 0u, 0u);
        }
        fc->cur_terminated = true;
    }
    return id;
}

static inline void wf_b1_emit_cond_br(WfB1FnCtx* fc, uint32_t cond_i1, uint32_t true_bb, uint32_t false_bb)
{
    (void)wf_b1_emit_cond_br_id(fc, cond_i1, true_bb, false_bb);
}

// What the condition of a branch is known to be. The blocks that nothing leads to then have no code (#6319).
typedef enum WfB1Known WfB1Known;
enum WfB1Known
{
    WF_B1_UNKNOWN,
    WF_B1_NEVER,
    WF_B1_ALWAYS,
};

// Makes the conditional branch ID, whose condition is KNOWN, a jump.
BUSTER_WF_COLD
static void wf_b1_decide_br_cold(WfB1FnCtx* fc, uint32_t id, WfB1Known known)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    if (id < ssa->draft_count && ssa->draft_inst[id].op == WF_IR_OP_COND_BR)
    {
        const uint32_t target = known == WF_B1_ALWAYS ? ssa->draft_inst[id].op1 : ssa->draft_inst[id].op2;
        ssa->draft_inst[id] = (WfOptInst){ WF_IR_OP_BR, WF_IR_TY_VOID, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        ssa->draft_aux[id] = (WfOptInstAux){ wf_ir_aux_pack(target, 0u), 0u, 0u };
    }
}

static inline WfB1Known wf_b1_known_cond(const WfB1FnCtx* fc, uint32_t cond_i1)
{
    uint64_t holds = 0u;
    return !wf_b1_const_int(fc->ssa, cond_i1, &holds) ? WF_B1_UNKNOWN : holds != 0u ? WF_B1_ALWAYS : WF_B1_NEVER;
}

// A branch on COND_I1, or a jump if that is known.
static inline void wf_b1_emit_known_br(WfB1FnCtx* fc, uint32_t cond_i1, uint32_t true_bb, uint32_t false_bb)
{
    const WfB1Known known = wf_b1_known_cond(fc, cond_i1);
    if (BUSTER_UNLIKELY(known != WF_B1_UNKNOWN))
    {
        wf_b1_emit_br(fc, known == WF_B1_ALWAYS ? true_bb : false_bb);
    }
    else
    {
        wf_b1_emit_cond_br(fc, cond_i1, true_bb, false_bb);
    }
}

// The end of a statement or of an arm: control doesn't get there behind a call that doesn't come back.
static inline void wf_b1_end_no_return(WfB1FnCtx* fc)
{
    if (BUSTER_UNLIKELY(fc->no_return_at == fc->ssa->draft_count) && !fc->cur_terminated && wf_b1_ok(fc))
    {
        (void)wf_b1_emit_imm(fc, WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u);
        fc->cur_terminated = true;
    }
}

static inline void wf_b1_switch_bb(WfB1FnCtx* fc, uint32_t next_bb)
{
    if (wf_b1_ok(fc))
    {
        if (!fc->cur_terminated)
        {
            wf_b1_emit_br(fc, next_bb);
        }
        wf_opt_ssa_set_block(fc->ssa, next_bb);
        fc->cur_terminated = false;
    }
}

static void wf_b1_ensure_open_bb(WfB1FnCtx* fc)
{
    if (wf_b1_ok(fc) && fc->cur_terminated)
    {
        const uint32_t dead_bb = wf_opt_ssa_new_block(fc->ssa);
        if (dead_bb == BUSTER_WF_IR_BB_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "basic block capacity exceeded");
        }
        else
        {
            wf_opt_ssa_set_block(fc->ssa, dead_bb);
            fc->cur_terminated = false;
        }
    }
}

// ---------------------------------------------------------------------------
// 6. C17 Conversions, Address-Of & Materialization
// ---------------------------------------------------------------------------

static void wf_b1_peel_ptradd_const_cold(const WfOptSsaBuilder* ssa, uint32_t* base_io, int64_t* disp_io);

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_emit_ptradd_const_nz(WfB1FnCtx* fc, uint32_t base_ptr, int64_t disp)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t dc = ssa->draft_count;
    if (BUSTER_UNLIKELY(fc->refused == WF_B1_OK && base_ptr < dc && ssa->draft_inst[base_ptr].op == WF_IR_OP_PTRADD))
    {
        wf_b1_peel_ptradd_const_cold(ssa, &base_ptr, &disp);
    }
    uint32_t out = base_ptr;
    if (BUSTER_UNLIKELY(disp == 0))
    {
        // Combined constant offsets cancel back to the inner base pointer.
    }
    else if (BUSTER_LIKELY(fc->refused == WF_B1_OK && ssa->cur_bb_contig && dc + 2u <= ssa->draft_cap))
    {
        ssa->draft_count = dc + 2u;
        ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                           BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
        ssa->draft_aux[dc] = (WfOptInstAux){ (uint64_t)disp, 0u, 0u };
        ssa->draft_inst[dc + 1u] = (WfOptInst){ WF_IR_OP_PTRADD, WF_IR_TY_PTR, 0u, base_ptr, dc, BUSTER_WF_IR_VAL_NONE };
        ssa->draft_aux[dc + 1u] = (WfOptInstAux){ 0u, 0u, 0u };
        out = dc + 1u;
    }
    else if (wf_b1_ok(fc))
    {
        const uint32_t off_v = wf_b1_emit_slow_cold(fc, WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                                    BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, (uint64_t)disp, 0u, 0u);
        out = wf_b1_emit_slow_cold(fc, WF_IR_OP_PTRADD, WF_IR_TY_PTR, 0u, base_ptr, off_v, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
    }
    return out;
}

static inline uint32_t wf_b1_emit_ptradd_const(WfB1FnCtx* fc, uint32_t base_ptr, int64_t disp)
{
    return disp != 0 ? wf_b1_emit_ptradd_const_nz(fc, base_ptr, disp) : base_ptr;
}

// 2^63 and 2^64 as the bits of FP_TY, whose long double form lives in the constant pool.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_emit_pow2_cold(WfB1FnCtx* fc, uint8_t fp_ty, uint32_t power)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (fp_ty == WF_IR_TY_F80)
    {
        id = wf_b1_emit_fconst_bytes(fc, UINT64_C(0x8000000000000000), 16383u + power);
    }
    else
    {
        const uint64_t bits = fp_ty == WF_IR_TY_F32 ? (uint64_t)(127u + power) << 23 : (uint64_t)(1023u + power) << 52;
        id = wf_b1_emit_fconst(fc, fp_ty, bits);
    }
    return id;
}

#include <buster/compiler/opt/ops.c>

// The kind that a value of C type WTY is held as.
static inline WfOpKind wf_b1_kind(const WfEngine* eng, uint32_t wty)
{
    return (WfOpKind){ .ir_ty = wf_b1_ir_ty_from_wfty(eng, wty), .is_unsigned = wf_b1_wfty_is_unsigned(wty), .is_bool = wf_ty_is_bool(wty) };
}

BUSTER_WF_OPT_B1_WARM
static uint32_t wf_b1_convert_id_slow(WfB1FnCtx* fc, uint32_t val_id, uint32_t src_wty, uint32_t dst_wty)
{
    uint32_t out = val_id;
    if (!wf_b1_refuse_type(fc, src_wty) && !wf_b1_refuse_type(fc, dst_wty) && BUSTER_LIKELY(wf_b1_ok(fc) && val_id != BUSTER_WF_IR_VAL_NONE))
    {
        out = wf_op_convert(fc, val_id, wf_b1_wfty_is_unsigned(src_wty), wf_b1_kind(fc->eng, dst_wty));
    }
    return out;
}

static inline __attribute__((always_inline)) uint32_t wf_b1_convert_id(WfB1FnCtx* fc, uint32_t val_id, uint32_t src_wty, uint32_t dst_wty)
{
    uint32_t out = val_id;
    if (BUSTER_UNLIKELY(!wf_b1_same_ir_wty(src_wty, dst_wty) || wf_ty_is_bool(dst_wty)))
    {
        out = wf_b1_convert_id_slow(fc, val_id, src_wty, dst_wty);
    }
    return out;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_addr_of_off(WfB1FnCtx* fc, WfB1Val v, int64_t extra_disp)
{
    uint32_t ptr = BUSTER_WF_IR_VAL_NONE;
    if (wf_b1_ok(fc))
    {
        const uint8_t vk = wf_b1_v_kind(v);
        const uint32_t vid = wf_b1_v_id(v);
        const int64_t disp = (int64_t)((uint64_t)(int64_t)wf_b1_v_disp(v) + (uint64_t)extra_disp);
        if (vk == WF_B1_V_ADDR || vk == WF_B1_V_BF_ADDR)
        {
            ptr = wf_b1_emit_ptradd_const(fc, vid, disp);
        }
        else if (vk == WF_B1_V_FN_SYM)
        {
            fc->mc->mod->syms[vid].flags |= BUSTER_WF_IR_SYM_ADDRESS_FIRST;
            fc->eng->outside_fns += 1u;
            ptr = wf_b1_emit_checked(fc, WF_IR_OP_SYMADDR, WF_IR_TY_PTR, 0u,
                                     BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                     wf_ir_aux_pack(vid, 0u), 0u, 0u);
        }
        else if (vk == WF_B1_V_SYM || vk == WF_B1_V_BF_SYM)
        {
            const uint32_t base = wf_b1_emit_checked(fc, WF_IR_OP_SYMADDR, WF_IR_TY_PTR, 0u,
                                                     BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                     wf_ir_aux_pack(vid, 0u), 0u, 0u);
            ptr = wf_b1_emit_ptradd_const(fc, base, disp);
        }
        else if (vk == WF_B1_V_VAR || vk == WF_B1_V_BF_VAR)
        {
            if (vid < fc->ssa->var_count && fc->ssa->vars[vid].is_stack_homed == 1u)
            {
                ptr = wf_b1_emit_ptradd_const(
                    fc, fc->ssa->vars[vid].alloca_inst,
                    (int64_t)((uint64_t)disp + (uint64_t)fc->ssa->vars[vid].alloca_off));
            }
            else
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_ADDR_TAKEN_SSA, "address taken of non-stack-homed Tier-1 SSA local");
            }
        }
        else
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "cannot take address of non-lvalue");
        }
    }
    return ptr;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_addr_of(WfB1FnCtx* fc, WfB1Val v)
{
    return wf_b1_addr_of_off(fc, v, 0);
}

// Packing starts a bit-field at any bit of its first byte (#5558), so one that doesn't fit its unit ends in the byte after it,
// and in no later one. The rest of the field is read there, and nothing past it: the object may end with that byte.
// UNIT_V is the unit at PTR; the result is the field's value in its declared type.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_load_split_bf_cold(WfB1FnCtx* fc, uint32_t unit_v, uint32_t ptr, uint32_t wty, uint16_t mfl, uint32_t alias_id)
{
    const uint32_t base_wty = wf_ty_strip_bitfield(wty);
    const uint8_t unit_ty = wf_b1_ir_ty_from_wfty(fc->eng, base_wty);
    const uint32_t ubits = wf_ir_type_bits(unit_ty);
    const uint32_t bw = wf_ty_bf_width(wty);
    const uint32_t bo = wf_ty_bf_off(wty);
    const uint32_t end_ptr = wf_b1_emit_ptradd_const(fc, ptr, (int64_t)(ubits / 8u));
    const uint32_t end_v = wf_b1_emit_checked(fc, WF_IR_OP_LOAD, WF_IR_TY_I8, mfl, end_ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                              0u, alias_id, wf_ir_meta_pack(1u, 0u));
    const uint32_t unit64 = ubits < 64u ? wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I64, unit_v) : unit_v;
    const uint32_t end64 = wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, WF_IR_TY_I64, end_v);
    const uint32_t low = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, WF_IR_TY_I64, unit64, wf_b1_emit_iconst(fc, WF_IR_TY_I64, bo));
    const uint32_t high = wf_b1_emit_op2(fc, WF_IR_OP_SHL, WF_IR_TY_I64, end64, wf_b1_emit_iconst(fc, WF_IR_TY_I64, ubits - bo));
    uint32_t cur = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I64, low, high);
    if (bw < 64u)
    {
        const uint32_t sh = wf_b1_emit_iconst(fc, WF_IR_TY_I64, 64u - bw);
        cur = wf_b1_emit_op2(fc, WF_IR_OP_SHL, WF_IR_TY_I64, cur, sh);
        cur = wf_b1_emit_op2(fc, wf_b1_wfty_is_unsigned(base_wty) ? WF_IR_OP_LSHR : WF_IR_OP_ASHR, WF_IR_TY_I64, cur, sh);
    }
    return ubits < 64u ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, unit_ty, cur) : cur;
}

// Writes the bits of MASKED, a split field's value without bits above its width, that lie in the byte after its unit at PTR.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_store_split_bf_cold(WfB1FnCtx* fc, uint32_t masked, uint32_t ptr, uint32_t lty, uint16_t mfl, uint32_t alias_id)
{
    const uint8_t unit_ty = wf_b1_ir_ty_from_wfty(fc->eng, wf_ty_strip_bitfield(lty));
    const uint32_t ubits = wf_ir_type_bits(unit_ty);
    const uint32_t in_unit = ubits - wf_ty_bf_off(lty);
    const uint32_t kept_mask = 0xffu & ~((1u << (wf_ty_bf_width(lty) - in_unit)) - 1u);
    const uint32_t end_ptr = wf_b1_emit_ptradd_const(fc, ptr, (int64_t)(ubits / 8u));
    const uint32_t old = wf_b1_emit_checked(fc, WF_IR_OP_LOAD, WF_IR_TY_I8, mfl, end_ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                            0u, alias_id, wf_ir_meta_pack(1u, 0u));
    const uint32_t kept = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I8, old, wf_b1_emit_iconst(fc, WF_IR_TY_I8, kept_mask));
    const uint32_t rest = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, unit_ty, masked, wf_b1_emit_iconst(fc, unit_ty, in_unit));
    const uint32_t rest8 = ubits > 8u ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, WF_IR_TY_I8, rest) : rest;
    const uint32_t merged = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I8, kept, rest8);
    (void)wf_b1_emit_checked(fc, WF_IR_OP_STORE, WF_IR_TY_VOID, mfl, end_ptr, merged, BUSTER_WF_IR_VAL_NONE, 0u, alias_id, wf_ir_meta_pack(1u, 0u));
}

// The IR's type of a part of 1 << LOG2 bytes, at most 4, of a narrow field (#6006, #6255).
static inline uint8_t wf_b1_bf_part_ty(uint32_t log2)
{
    return log2 == 2u ? WF_IR_TY_I32 : (log2 == 1u ? WF_IR_TY_I16 : WF_IR_TY_I8);
}

// Reads a narrow field, whose access covers fewer bytes than its unit has, from those bytes alone. The result is the field's
// value in its declared type.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_load_narrow_bf_cold(WfB1FnCtx* fc, uint32_t ptr, uint32_t wty, uint16_t mfl, uint32_t alias_id)
{
    const uint32_t base_wty = wf_ty_strip_bitfield(wty);
    const bool uns = wf_b1_wfty_is_unsigned(base_wty);
    const uint32_t unit_bits = wf_ir_type_bits(wf_b1_ir_ty_from_wfty(fc->eng, base_wty));
    const uint32_t total = wf_ty_bf_bytes(wty);
    const uint32_t bw = wf_ty_bf_width(wty);
    const uint32_t bo = wf_ty_bf_off(wty);
    // One part is worked on in 32 bits, more in 64.
    const uint32_t bits = total <= 4u && total != 3u ? 32u : 64u;
    const uint8_t ty = bits == 32u ? WF_IR_TY_I32 : WF_IR_TY_I64;
    uint32_t cur = BUSTER_WF_IR_VAL_NONE;
    uint32_t at = 0u;
    while (at < total)
    {
        const uint32_t log2 = wf_bitfield_part_log2(total - at);
        const uint8_t part_ty = wf_b1_bf_part_ty(log2);
        const uint32_t part_ptr = wf_b1_emit_ptradd_const(fc, ptr, (int64_t)at);
        const uint32_t part = wf_b1_emit_checked(fc, WF_IR_OP_LOAD, part_ty, mfl, part_ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                 0u, alias_id, wf_ir_meta_pack(1u, 0u));
        uint32_t wide = part_ty != ty ? wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, ty, part) : part;
        if (at != 0u)
        {
            wide = wf_b1_emit_op2(fc, WF_IR_OP_SHL, ty, wide, wf_b1_emit_iconst(fc, ty, at * 8u));
            wide = wf_b1_emit_op2(fc, WF_IR_OP_OR, ty, cur, wide);
        }
        cur = wide;
        at += 1u << log2;
    }
    if (uns)
    {
        cur = bo != 0u ? wf_b1_emit_op2(fc, WF_IR_OP_LSHR, ty, cur, wf_b1_emit_iconst(fc, ty, bo)) : cur;
        cur = bo + bw < total * 8u ? wf_b1_emit_op2(fc, WF_IR_OP_AND, ty, cur, wf_b1_emit_iconst(fc, ty, (UINT64_C(1) << bw) - 1u)) : cur;
    }
    else
    {
        cur = bo + bw < bits ? wf_b1_emit_op2(fc, WF_IR_OP_SHL, ty, cur, wf_b1_emit_iconst(fc, ty, bits - bw - bo)) : cur;
        cur = bw < bits ? wf_b1_emit_op2(fc, WF_IR_OP_ASHR, ty, cur, wf_b1_emit_iconst(fc, ty, bits - bw)) : cur;
    }
    return unit_bits < bits   ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, wf_b1_ir_ty_from_wfty(fc->eng, base_wty), cur)
           : unit_bits > bits ? wf_b1_emit_op1(fc, uns ? WF_IR_OP_ZEXT : WF_IR_OP_SEXT, WF_IR_TY_I64, cur)
                              : cur;
}

// Writes MASKED, a narrow field's value in its declared type without bits above its width, to the bytes of its access alone.
BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_store_narrow_bf_cold(WfB1FnCtx* fc, uint32_t masked, uint32_t ptr, uint32_t lty, uint16_t mfl, uint32_t alias_id)
{
    const uint32_t unit_bits = wf_ir_type_bits(wf_b1_ir_ty_from_wfty(fc->eng, wf_ty_strip_bitfield(lty)));
    const uint32_t total = wf_ty_bf_bytes(lty);
    const uint32_t bo = wf_ty_bf_off(lty);
    const uint64_t field = ((UINT64_C(1) << wf_ty_bf_width(lty)) - 1u) << bo;
    const uint32_t bits = total <= 4u && total != 3u ? 32u : 64u;
    const uint8_t ty = bits == 32u ? WF_IR_TY_I32 : WF_IR_TY_I64;
    uint32_t placed = unit_bits != bits ? wf_b1_emit_op1(fc, unit_bits < bits ? WF_IR_OP_ZEXT : WF_IR_OP_TRUNC, ty, masked) : masked;
    if (bo != 0u)
    {
        placed = wf_b1_emit_op2(fc, WF_IR_OP_SHL, ty, placed, wf_b1_emit_iconst(fc, ty, bo));
    }
    uint32_t at = 0u;
    while (at < total)
    {
        const uint32_t log2 = wf_bitfield_part_log2(total - at);
        const uint8_t part_ty = wf_b1_bf_part_ty(log2);
        const uint64_t part_mask = (UINT64_C(1) << (8u << log2)) - 1u;
        const uint64_t kept_mask = part_mask & ~(field >> (at * 8u));
        const uint32_t part_ptr = wf_b1_emit_ptradd_const(fc, ptr, (int64_t)at);
        uint32_t part = placed;
        if (at != 0u)
        {
            part = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, ty, part, wf_b1_emit_iconst(fc, ty, at * 8u));
        }
        part = part_ty != ty ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, part_ty, part) : part;
        if (kept_mask != 0u)
        {
            const uint32_t old = wf_b1_emit_checked(fc, WF_IR_OP_LOAD, part_ty, mfl, part_ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                    0u, alias_id, wf_ir_meta_pack(1u, 0u));
            const uint32_t kept = wf_b1_emit_op2(fc, WF_IR_OP_AND, part_ty, old, wf_b1_emit_iconst(fc, part_ty, kept_mask));
            part = wf_b1_emit_op2(fc, WF_IR_OP_OR, part_ty, kept, part);
        }
        (void)wf_b1_emit_checked(fc, WF_IR_OP_STORE, WF_IR_TY_VOID, mfl, part_ptr, part, BUSTER_WF_IR_VAL_NONE, 0u, alias_id,
                                 wf_ir_meta_pack(1u, 0u));
        at += 1u << log2;
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_materialize_unit_bf_cold(WfB1FnCtx* fc, WfB1Val v, uint32_t wty, uint16_t mfl, uint32_t alias_id)
{
    const uint32_t ptr = wf_b1_addr_of(fc, v);
    const uint32_t base_wty = wf_ty_strip_bitfield(wty);
    const uint8_t unit_ty = wf_b1_ir_ty_from_wfty(fc->eng, base_wty);
    const uint32_t ubits = wf_ir_type_bits(unit_ty);
    const uint16_t al = (uint16_t)wf_ir_type_bytes(unit_ty);
    const uint8_t mo = wf_ir_get_mo(mfl);
    const uint8_t lop = mo != WF_IR_MO_NONE ? WF_IR_OP_ATOMIC_LOAD : WF_IR_OP_LOAD;
    uint16_t lfl = mfl;
    if (mo != WF_IR_MO_NONE)
    {
        lfl = (uint16_t)((lfl & ~BUSTER_WF_IR_F_MO_MASK) | wf_ir_pack_mo(mo == WF_IR_MO_RELEASE ? WF_IR_MO_RELAXED :
                                                                         (mo == WF_IR_MO_ACQ_REL ? WF_IR_MO_ACQUIRE : mo)));
    }
    const uint32_t raw = wf_b1_emit_checked(fc, lop, unit_ty, lfl, ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                            0u, alias_id, wf_ir_meta_pack(al, 0u));
    const uint32_t bw = wf_ty_bf_width(wty);
    const uint32_t bo = wf_ty_bf_off(wty);
    uint32_t cur = raw;
    if (bo + bw > ubits)
    {
        cur = wf_b1_load_split_bf_cold(fc, raw, ptr, wty, (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE), alias_id);
    }
    else if (wf_b1_wfty_is_unsigned(base_wty))
    {
        if (bo != 0u)
        {
            const uint32_t sh = wf_b1_emit_iconst(fc, unit_ty, (uint64_t)bo);
            cur = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, unit_ty, cur, sh);
        }
        if (bw < ubits)
        {
            const uint64_t mask = (UINT64_C(1) << bw) - 1u;
            const uint32_t mv = wf_b1_emit_iconst(fc, unit_ty, mask);
            cur = wf_b1_emit_op2(fc, WF_IR_OP_AND, unit_ty, cur, mv);
        }
    }
    else
    {
        const uint32_t shl_amt = ubits > (bo + bw) ? (ubits - (bo + bw)) : 0u;
        const uint32_t ashr_amt = ubits > bw ? (ubits - bw) : 0u;
        if (shl_amt != 0u)
        {
            const uint32_t s1 = wf_b1_emit_iconst(fc, unit_ty, (uint64_t)shl_amt);
            cur = wf_b1_emit_op2(fc, WF_IR_OP_SHL, unit_ty, cur, s1);
        }
        if (ashr_amt != 0u)
        {
            const uint32_t s2 = wf_b1_emit_iconst(fc, unit_ty, (uint64_t)ashr_amt);
            cur = wf_b1_emit_op2(fc, WF_IR_OP_ASHR, unit_ty, cur, s2);
        }
    }
    return cur;
}

// What a copy of an object of type WTY may assume of its address. A vector's object may have no more than 16 (wf_b1_vec_ident_align).
static inline uint16_t wf_b1_copy_align(WfB1FnCtx* fc, uint32_t wty)
{
    const uint32_t align = wf_b1_pow2_align(wf_type_align(fc->eng, wty));
    return (uint16_t)(align < 16u ? align : 16u);
}

// The size of an object of type WTY for a row that copies it, and whether it is written and read 16 bytes at a time: a vector, aligned
// or not, and what holds a vector, a long double or an __int128 and so is aligned to 16.
static inline uint64_t wf_b1_copy_size(WfB1FnCtx* fc, uint32_t wty)
{
    const uint32_t size = wf_type_byte_size(fc->eng, wty);
    const bool whole = wf_b1_copy_align(fc, wty) >= 16u || wf_ty_is_vector(fc->eng, wty);
    return wf_ir_aux_pack(size == 0u ? 1u : size, whole ? BUSTER_WF_IR_PIECE : 0u);
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_materialize_bf_cold(WfB1FnCtx* fc, WfB1Val v, uint32_t wty, uint16_t mfl, uint32_t alias_id)
{
    return wf_ty_bf_is_narrow(wty) ? wf_b1_load_narrow_bf_cold(fc, wf_b1_addr_of(fc, v), wty, (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE), alias_id)
                                   : wf_b1_materialize_unit_bf_cold(fc, v, wty, mfl, alias_id);
}

// The type of an atomic access to a value of type TY. The IR's are of integers and pointers, so a float or double goes as an
// integer of its size. VOID is for the wider types, whose accesses are plain (#5754).
static inline uint8_t wf_b1_atomic_ty(uint8_t ty)
{
    const bool as_it_is = ty == WF_IR_TY_I8 || ty == WF_IR_TY_I16 || ty == WF_IR_TY_I32 || ty == WF_IR_TY_I64 || ty == WF_IR_TY_PTR;
    return ty == WF_IR_TY_F32 ? WF_IR_TY_I32 : (ty == WF_IR_TY_F64 ? WF_IR_TY_I64 : (as_it_is ? ty : WF_IR_TY_VOID));
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_load_atomic_cold(WfB1FnCtx* fc, uint8_t ty, uint16_t fl, uint32_t ptr, uint32_t alias_id)
{
    const uint8_t as = wf_b1_atomic_ty(ty);
    const uint32_t v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_LOAD, as, fl, ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                          0u, alias_id, wf_ir_meta_pack((uint16_t)wf_ir_type_bytes(as), 0u));
    return as != ty ? wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, ty, v) : v;
}

// Block-scoped refinement (#5759) when a same-name local had its address taken elsewhere in the function.
// Checks 64 tokens for their brace depth and for `&` at a time, so in-scope &x exits on chunk 0.
BUSTER_WF_OPT_B1_WARM_PM
static bool wf_b1_is_addr_taken_in_scope_cold(const WfB1FnCtx* fc, uint32_t id, uint32_t decl_p, uint32_t body_end)
{
    bool result = false;
    const WfTile* const tile = fc->eng->tile;
    const uint8_t* const kinds = tile->kind;
    const uint32_t* const datas = tile->data;
    const uint32_t lo = decl_p + 1u;
    const uint8_t d = decl_p < body_end ? tile->brace_depth[decl_p] : 0u;
    if (lo >= body_end || d < 2u || d >= 250u)
    {
        result = true;
    }
    else
    {
        const bool big_fn = fc->fn_desc->tok_count > 2048u;
        const uint32_t max_scan = big_fn ? 256u : 1024u;
        const uint32_t scan_lim = lo + max_scan < body_end ? lo + max_scan : body_end;
        const uint32_t first_w = lo >> 6;
        const uint32_t last_w = (scan_lim - 1u) >> 6;
        bool found_end = (scan_lim == body_end);
        const __m512i v_d = _mm512_set1_epi8((char)d);
        const __m512i v_wrap = _mm512_set1_epi8((char)250u);
        const __m512i v_amp = _mm512_set1_epi8((char)WF_TOK_AMP);
        for (uint32_t w = first_w; w <= last_w; w += 1u)
        {
            const uint32_t base = w << 6;
            const uint32_t valid_lo = base < lo ? lo - base : 0u;
            const uint32_t valid_hi = base + 64u <= scan_lim ? 64u : scan_lim - base;
            const uint64_t hi_mask = valid_hi == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << valid_hi) - UINT64_C(1));
            const uint64_t km = hi_mask & (~UINT64_C(0) << valid_lo);
            const __m512i bd = _mm512_maskz_loadu_epi8((__mmask64)km, tile->brace_depth + base);
            if (BUSTER_UNLIKELY((uint64_t)_mm512_mask_cmpge_epu8_mask((__mmask64)km, bd, v_wrap) != 0u))
            {
                result = true;
                break;
            }
            const uint64_t lt = (uint64_t)_mm512_mask_cmplt_epu8_mask((__mmask64)km, bd, v_d);
            uint64_t amp_km = km;
            uint32_t lim = scan_lim;
            bool hit_end = false;
            if (lt != 0u)
            {
                const uint32_t end_bit = (uint32_t)__builtin_ctzll(lt);
                lim = base + end_bit;
                amp_km = km & ((UINT64_C(1) << end_bit) - UINT64_C(1));
                hit_end = true;
                found_end = true;
            }
            uint64_t bits = (uint64_t)_mm512_mask_cmpeq_epi8_mask((__mmask64)amp_km, _mm512_maskz_loadu_epi8((__mmask64)amp_km, (const void*)(kinds + base)), v_amp);
            while (bits != 0u)
            {
                const uint32_t ai = base + (uint32_t)__builtin_ctzll(bits);
                bits &= bits - 1u;
                if (ai > 0u && ai + 1u < lim)
                {
                    const uint8_t pk = kinds[ai - 1u];
                    const bool is_bin_amp =
                        (pk == WF_TOK_IDENT || pk == WF_TOK_INT || pk == WF_TOK_INT64 ||
                         pk == WF_TOK_RBRACKET || pk == WF_TOK_INC || pk == WF_TOK_DEC);
                    if (!is_bin_amp)
                    {
                        uint32_t q = ai + 1u;
                        uint32_t lp = 0u;
                        while (q < lim && (kinds[q] == WF_TOK_LPAREN || kinds[q] == WF_TOK_KW_EXTENSION))
                        {
                            lp += kinds[q] == WF_TOK_LPAREN ? 1u : 0u;
                            q += 1u;
                        }
                        if (q < lim && kinds[q] == WF_TOK_KW_GENERIC)
                        {
                            result = true;
                            break;
                        }
                        if (q < lim && kinds[q] == WF_TOK_IDENT && datas[q] == id)
                        {
                            uint32_t r = q + 1u;
                            uint32_t closed = 0u;
                            while (closed < lp && r < lim && kinds[r] == WF_TOK_RPAREN)
                            {
                                r += 1u;
                                closed += 1u;
                            }
                            const uint8_t rk = r < lim ? kinds[r] : WF_TOK_EOF;
                            const bool pointee = (rk == WF_TOK_ARROW || rk == WF_TOK_LBRACKET);
                            if (!pointee && (lp <= 1u || closed == lp || rk == WF_TOK_DOT))
                            {
                                result = true;
                                break;
                            }
                        }
                    }
                }
            }
            if (result || hit_end)
            {
                break;
            }
        }
        if (!result && !found_end)
        {
            result = true;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// B1 Native Small-Struct SSA Scalarization (#6315)
// ---------------------------------------------------------------------------

static inline uint32_t wf_b1_split_key(const WfB1ModuleCtx* mc, uint32_t sid, const WfB1StructSplit* sp)
{
    return (mc->split_idx != NULL && sid < mc->split_idx_cap && mc->split_idx[sid] != 0u)
               ? (16u + (uint32_t)(mc->split_idx[sid] - 1u))
               : (uint32_t)(sp - mc->split_slots);
}

static inline const WfB1StructSplit* wf_b1_split_from_key(const WfB1ModuleCtx* mc, uint32_t key)
{
    return key < 16u ? &mc->split_slots[key] : &mc->split_pool[key - 16u];
}

static inline uint32_t wf_b1_split_sid_from_key(const WfB1ModuleCtx* mc, uint32_t key)
{
    return key < 16u ? mc->split_sids[key] : mc->split_pool_sids[key - 16u];
}

static inline const WfB1StructSplit* wf_b1_split_for_sid(const WfB1ModuleCtx* mc, uint32_t sid,
                                                         const WfB1StructSplit* fallback_sp)
{
    return (mc->split_idx != NULL && sid < mc->split_idx_cap && mc->split_idx[sid] != 0u)
               ? &mc->split_pool[mc->split_idx[sid] - 1u]
               : fallback_sp;
}

BUSTER_WF_OPT_B1_RARE_OZ
static const WfB1StructSplit* wf_b1_get_struct_split(WfB1FnCtx* fc, uint32_t wty)
{
    const WfB1StructSplit* out = NULL;
    WfEngine* const eng = fc->eng;
    if ((wty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_BITFIELD)) ==
            BUSTER_WF_TY_STRUCT &&
        !wf_ty_is_vector(eng, wty) && !wf_ty_is_complex(eng, wty) && !wf_b1_is_atomic(wty))
    {
        const uint32_t sid = (wty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        WfB1ModuleCtx* const mc = fc->mc;
        const WfStructInfo* const root_st = sid != 0u && sid <= eng->struct_count ? &eng->structs[sid] : NULL;
        const bool fast_ok =
            root_st != NULL && (root_st->complete & 1u) != 0u && !root_st->is_vector &&
            (sid >= mc->struct_meta_cap || (mc->struct_has_opt_meta[sid] & WF_B1_STRUCT_LATE) == 0u) &&
            (root_st->overlap_flags &
             (BUSTER_WF_STRUCT_HAS_OVERLAP | BUSTER_WF_STRUCT_HAS_UNION | BUSTER_WF_STRUCT_HAS_ANON)) == 0u &&
            root_st->first_field != 0u && root_st->first_field <= eng->struct_field_count &&
            (eng->struct_fields[root_st->first_field].field_type & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_BITFIELD)) == 0u;
        const uint32_t total_sz = fast_ok ? wf_type_byte_size(eng, wty) : 0u;
        if (total_sz >= 1u && total_sz <= BUSTER_WF_B1_SPLIT_MAX_BYTES)
        {
            WfB1StructSplit* sp = NULL;
            if (mc->split_idx == NULL)
            {
                const uint32_t n = mc->split_slot_count;
                const __mmask16 m0 = (__mmask16)((1u << n) - 1u);
                const uint32_t hit = (uint32_t)_mm512_mask_cmpeq_epi32_mask(
                    m0, _mm512_maskz_loadu_epi32(m0, (const void*)mc->split_sids), _mm512_set1_epi32((int)sid));
                if (hit != 0u)
                {
                    sp = &mc->split_slots[(uint32_t)__builtin_ctz(hit)];
                }
                else if (n < 16u)
                {
                    mc->split_sids[n] = sid;
                    mc->split_slot_count = n + 1u;
                    sp = &mc->split_slots[n];
                    memset(sp, 0, sizeof(*sp));
                }
                else
                {
                    const uint32_t cap = eng->struct_count + 16u;
                    const uint32_t pcap = 128u;
                    uint16_t* const idx = (uint16_t*)wf_opt_ir_arena_alloc(&mc->map_arena, (size_t)cap * sizeof(uint16_t), 64u);
                    WfB1StructSplit* const pool =
                        (WfB1StructSplit*)wf_opt_ir_arena_alloc(&mc->map_arena, (size_t)pcap * sizeof(WfB1StructSplit), 64u);
                    uint32_t* const psids =
                        (uint32_t*)wf_opt_ir_arena_alloc(&mc->map_arena, (size_t)pcap * sizeof(uint32_t), 64u);
                    if (idx != NULL && pool != NULL && psids != NULL)
                    {
                        memset(idx, 0, (size_t)cap * sizeof(uint16_t));
                        mc->split_idx = idx;
                        mc->split_idx_cap = cap;
                        mc->split_pool = pool;
                        mc->split_pool_sids = psids;
                        mc->split_pool_cap = pcap;
                        mc->split_pool_count = 16u;
                        for (uint32_t k = 0u; k < 16u; k += 1u)
                        {
                            pool[k] = mc->split_slots[k];
                            psids[k] = mc->split_sids[k];
                            if (mc->split_sids[k] < cap)
                            {
                                idx[mc->split_sids[k]] = (uint16_t)(k + 1u);
                            }
                        }
                    }
                }
            }
            if (sp == NULL && mc->split_idx != NULL && sid < mc->split_idx_cap)
            {
                const uint16_t eidx = mc->split_idx[sid];
                if (eidx != 0u)
                {
                    sp = &mc->split_pool[eidx - 1u];
                }
                else if (mc->split_pool_count < 65534u)
                {
                    if (mc->split_pool_count == mc->split_pool_cap)
                    {
                        const uint32_t ncap = mc->split_pool_cap * 2u;
                        WfB1StructSplit* const npool = (WfB1StructSplit*)wf_opt_ir_arena_alloc(
                            &mc->map_arena, (size_t)ncap * sizeof(WfB1StructSplit), 64u);
                        uint32_t* const npsids =
                            (uint32_t*)wf_opt_ir_arena_alloc(&mc->map_arena, (size_t)ncap * sizeof(uint32_t), 64u);
                        if (npool != NULL && npsids != NULL)
                        {
                            memcpy(npool, mc->split_pool, (size_t)mc->split_pool_count * sizeof(WfB1StructSplit));
                            memcpy(npsids, mc->split_pool_sids, (size_t)mc->split_pool_count * sizeof(uint32_t));
                            mc->split_pool = npool;
                            mc->split_pool_sids = npsids;
                            mc->split_pool_cap = ncap;
                        }
                    }
                    if (mc->split_pool_count < mc->split_pool_cap)
                    {
                        const uint32_t pi = mc->split_pool_count++;
                        mc->split_idx[sid] = (uint16_t)(pi + 1u);
                        mc->split_pool_sids[pi] = sid;
                        sp = &mc->split_pool[pi];
                        memset(sp, 0, sizeof(*sp));
                    }
                }
            }
            if (sp != NULL)
            {
                if (sp->state == 0u)
                {
                    const WfStructInfo* const root_st = &eng->structs[sid];
                    bool valid = (root_st->complete & 1u) != 0u && !root_st->is_vector &&
                                 (root_st->overlap_flags &
                                  (BUSTER_WF_STRUCT_HAS_OVERLAP | BUSTER_WF_STRUCT_HAS_UNION |
                                   BUSTER_WF_STRUCT_HAS_ANON)) == 0u;
                    uint32_t nf = 0u;
                    uint32_t prev_end = 0u;
                    bool has_nested = false;
                    uint32_t stk_fi[8];
                    uint32_t stk_off[8];
                    uint32_t sp_top = 0u;
                    if (valid)
                    {
                        stk_fi[0] = root_st->first_field;
                        stk_off[0] = 0u;
                        sp_top = 1u;
                    }
                    uint32_t steps = 0u;
                    while (sp_top != 0u && valid && steps < 64u)
                    {
                        steps += 1u;
                        const uint32_t fi = stk_fi[sp_top - 1u];
                        const uint32_t base_off = stk_off[sp_top - 1u];
                        if (fi == 0u || fi > eng->struct_field_count)
                        {
                            sp_top -= 1u;
                            continue;
                        }
                        const WfStructField* const sf = &eng->struct_fields[fi];
                        stk_fi[sp_top - 1u] = sf->next_field;
                        const uint32_t fty = sf->field_type;
                        const uint32_t foff = base_off + sf->byte_off;
                        bool field_vol_atom = false;
                        if (fc->opt != NULL && fc->opt->field_meta != NULL && fi < fc->opt->field_meta_cap)
                        {
                            const uint32_t oty = fc->opt->field_meta[fi].opt_ty;
                            if (oty != 0u && oty < fc->opt->type_count &&
                                (fc->opt->types[oty].quals & (BUSTER_WF_OPT_Q_VOLATILE | BUSTER_WF_OPT_Q_ATOMIC)) != 0u)
                            {
                                field_vol_atom = true;
                            }
                        }
                        if (!field_vol_atom)
                        {
                            const WfTypeCode fcode = (WfTypeCode)(sf->bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT);
                            if (BUSTER_UNLIKELY(fcode != 0u) &&
                                (wf_type_own_quals(eng, fcode) & BUSTER_WF_TYPE_VOLATILE) != 0u)
                            {
                                field_vol_atom = true;
                            }
                        }
                        if (field_vol_atom || sf->field_id == 0u || ((sf->bf_meta >> 8) & 0xffu) != 0u ||
                            wf_ty_is_bitfield(fty) || (fty & BUSTER_WF_TY_ARRAY) != 0u || wf_b1_is_atomic(fty) ||
                            wf_ty_is_complex(eng, fty) || wf_ty_is_vector(eng, fty))
                        {
                            valid = false;
                        }
                        else if ((fty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
                        {
                            const uint32_t sub_sid = (fty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                            const uint32_t sub_sz = wf_type_byte_size(eng, fty);
                            if (sp_top >= 8u || sub_sid == 0u || sub_sid > eng->struct_count || sub_sz == 0u ||
                                (sub_sid < mc->struct_meta_cap &&
                                 (mc->struct_has_opt_meta[sub_sid] & WF_B1_STRUCT_LATE) != 0u) ||
                                (eng->structs[sub_sid].complete & 1u) == 0u || eng->structs[sub_sid].is_vector ||
                                (eng->structs[sub_sid].overlap_flags &
                                 (BUSTER_WF_STRUCT_HAS_OVERLAP | BUSTER_WF_STRUCT_HAS_UNION |
                                  BUSTER_WF_STRUCT_HAS_ANON)) != 0u)
                            {
                                valid = false;
                            }
                            else
                            {
                                has_nested = true;
                                stk_fi[sp_top] = eng->structs[sub_sid].first_field;
                                stk_off[sp_top] = foff;
                                sp_top += 1u;
                            }
                        }
                        else
                        {
                            const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(eng, fty);
                            const bool ok_ty = (ir_ty >= WF_IR_TY_I8 && ir_ty <= WF_IR_TY_I64) ||
                                               ir_ty == WF_IR_TY_PTR || ir_ty == WF_IR_TY_F32 || ir_ty == WF_IR_TY_F64;
                            const uint32_t fsz = ok_ty ? wf_ir_type_bytes(ir_ty) : 0u;
                            if (!ok_ty || nf >= BUSTER_WF_B1_SPLIT_MAX_FIELDS || foff < prev_end ||
                                foff + fsz > total_sz || (foff >> 3) != ((foff + fsz - 1u) >> 3))
                            {
                                valid = false;
                            }
                            else
                            {
                                sp->off[nf] = (uint8_t)foff;
                                sp->ir_ty[nf] = ir_ty;
                                sp->wf_ty[nf] = fty;
                                prev_end = foff + fsz;
                                nf += 1u;
                            }
                        }
                    }
                    if (valid && nf >= 1u && sp_top == 0u)
                    {
                        const uint32_t raw_cls = wf_sysv_struct_class(eng, wty);
                        sp->nfields = (uint8_t)nf;
                        sp->size = (uint8_t)total_sz;
                        sp->sysv_cls = (raw_cls >= WF_SYSV_INT && raw_cls <= WF_SYSV_PAD_SSE && total_sz <= 16u)
                                           ? (uint8_t)raw_cls
                                           : 0u;
                        sp->has_nested = has_nested ? 1u : 0u;
                        sp->state = 2u;
                    }
                    else
                    {
                        sp->state = 1u;
                    }
                }
                if (sp->state == 2u)
                {
                    out = sp;
                }
            }
        }
    }
    return out;
}

BUSTER_WF_OPT_B1_PROMO_OZ
static uint32_t wf_b1_split_opt_ty_cold(WfB1FnCtx* fc)
{
    uint32_t out = fc->mc->split_opt_ty;
    if (out == 0u && fc->opt != NULL && fc->opt->type_count < fc->opt->type_cap)
    {
        out = fc->opt->type_count++;
        fc->opt->types[out] = (WfOptType){
            .kind = WF_OPT_TY_STRUCT,
            .quals = 0u,
            .flags = 0u,
            .meta_flags = 2u,
            .target = 0u,
            .aux = 0u,
            .tbaa_class = 0u,
            .align = 1u,
        };
        fc->mc->split_opt_ty = out;
    }
    return out;
}

BUSTER_WF_OPT_B1_RARE_OZ
static uint32_t wf_b1_decl_split_agg_cold(WfB1FnCtx* fc, uint32_t sid, const WfB1StructSplit* sp)
{
    uint32_t vid = UINT32_MAX;
    WfOptSsaBuilder* const b = fc->ssa;
    const uint32_t nf = sp->nfields;
    if (wf_b1_split_opt_ty_cold(fc) != 0u && b->var_count + 1u + nf + 16u <= b->var_cap)
    {
        vid = b->var_count++;
        WfOptSsaVar* const dv = &b->vars[vid];
        dv->ir_ty = WF_IR_TY_AGG;
        dv->is_stack_homed = 2u;
        dv->read_flags = 0u;
        dv->def_count = 0u;
        dv->alloca_inst = vid + 1u;
        dv->alloca_off = wf_b1_split_key(fc->mc, sid, sp);
        dv->align = nf;
        dv->cur_bb_gen = 0u;
        dv->cur_bb_val = BUSTER_WF_IR_VAL_NONE;
        dv->last_write_epoch = 0u;
        dv->last_write_ev = UINT32_MAX;
        fc->split_fields_used = (uint8_t)(fc->split_fields_used <= 255u - nf ? fc->split_fields_used + nf : 255u);
        b->promo_cost_adj = (uint16_t)(b->promo_cost_adj <= UINT16_MAX - 10u ? b->promo_cost_adj + 10u : UINT16_MAX);
        b->promo_flags |= BUSTER_WF_SSA_PF_HAS_COST_ADJ;
        for (uint32_t k = 0u; k < nf; k += 1u)
        {
            const uint32_t cid = b->var_count++;
            WfOptSsaVar* const cv = &b->vars[cid];
            cv->ir_ty = sp->ir_ty[k];
            cv->is_stack_homed = 0u;
            cv->read_flags = 0u;
            cv->def_count = 0u;
            cv->last_def_bb = UINT32_MAX;
            cv->shared_ridx = UINT32_MAX;
            cv->last_def_val = BUSTER_WF_IR_VAL_NONE;
            cv->cur_bb_gen = 0u;
            cv->cur_bb_val = BUSTER_WF_IR_VAL_NONE;
            cv->last_write_epoch = 0u;
            cv->last_write_ev = UINT32_MAX;
        }
    }
    return vid;
}

static inline void wf_b1_ssa_var_declared_any(WfOptSsaBuilder* b, uint32_t vid)
{
    WfOptSsaVar* const sv = &b->vars[vid];
    if (BUSTER_UNLIKELY(sv->is_stack_homed == 2u))
    {
        for (uint32_t k = 0u; k < sv->align; k += 1u)
        {
            wf_opt_ssa_var_declared(b, sv->alloca_inst + k);
        }
    }
    else
    {
        wf_opt_ssa_var_declared(b, vid);
    }
}

BUSTER_WF_OPT_B1_PROMO_OZ
static uint32_t wf_b1_emit_zero_const_cold(WfB1FnCtx* fc, uint8_t ir_ty)
{
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (ir_ty == WF_IR_TY_PTR)
    {
        const uint32_t z = wf_b1_emit_iconst(fc, WF_IR_TY_I64, 0u);
        id = wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, z);
    }
    else if (ir_ty == WF_IR_TY_F32 || ir_ty == WF_IR_TY_F64)
    {
        id = wf_b1_emit_fconst(fc, ir_ty, 0u);
    }
    else
    {
        id = wf_b1_emit_iconst(fc, ir_ty, 0u);
    }
    return id;
}

BUSTER_WF_OPT_B1_PROMO_OZ
static uint32_t wf_b1_cast_bits_cold(WfB1FnCtx* fc, uint32_t val, uint8_t to_ty)
{
    uint32_t res = val;
    const uint8_t from_ty = wf_opt_ssa_val_ty(fc->ssa, val);
    if (from_ty != to_ty && val != BUSTER_WF_IR_VAL_NONE)
    {
        if (from_ty == WF_IR_TY_PTR && to_ty == WF_IR_TY_I64)
        {
            res = wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, val);
        }
        else if (from_ty == WF_IR_TY_I64 && to_ty == WF_IR_TY_PTR)
        {
            res = wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, val);
        }
        else if (from_ty == WF_IR_TY_PTR && to_ty == WF_IR_TY_F64)
        {
            const uint32_t bits = wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, val);
            res = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_F64, bits);
        }
        else if (from_ty == WF_IR_TY_F64 && to_ty == WF_IR_TY_PTR)
        {
            const uint32_t bits = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, WF_IR_TY_I64, val);
            res = wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, bits);
        }
        else
        {
            res = wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, to_ty, val);
        }
    }
    return res;
}

static inline __attribute__((always_inline)) bool wf_b1_val_safe_for_fold(const WfOptSsaBuilder* ssa, uint32_t v)
{
    bool safe = false;
    if (v != BUSTER_WF_IR_VAL_NONE)
    {
        if ((v & BUSTER_WF_IR_SSA_READ_TAG) == 0u)
        {
            safe = true;
        }
        else
        {
            const uint32_t r = v & ~BUSTER_WF_IR_SSA_READ_TAG;
            safe = r < ssa->ssa_read_count && ssa->ssa_read_bb[r] == ssa->cur_bb &&
                   ssa->vars[ssa->ssa_read_var[r]].last_write_epoch != ssa->cur_bb_epoch;
        }
    }
    return safe;
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_peel_ptradd_const_cold(const WfOptSsaBuilder* ssa, uint32_t* base_io, int64_t* disp_io)
{
    const uint32_t dc = ssa->draft_count;
    const uint32_t bb_head = ssa->cur_bb_contig ? ssa->cur_bb_head : dc;
    uint32_t cur = *base_io;
    uint64_t d = (uint64_t)*disp_io;
    for (uint32_t hops = 0u; hops < 8u && cur < dc && ssa->draft_inst[cur].op == WF_IR_OP_PTRADD; hops += 1u)
    {
        const uint32_t op0 = ssa->draft_inst[cur].op0;
        const uint32_t op1 = ssa->draft_inst[cur].op1;
        const bool op0_safe = op0 != BUSTER_WF_IR_VAL_NONE &&
                              ((op0 & BUSTER_WF_IR_SSA_READ_TAG) == 0u ||
                               (cur >= bb_head && wf_b1_val_safe_for_fold(ssa, op0)));
        if (op1 < dc && ssa->draft_inst[op1].op == WF_IR_OP_ICONST && op0_safe)
        {
            d += ssa->draft_aux[op1].imm_u64;
            cur = op0;
        }
        else
        {
            break;
        }
    }
    *base_io = cur;
    *disp_io = (int64_t)d;
}

BUSTER_WF_OPT_B1_WARM_PM
static uint32_t wf_b1_emit_agg_get(WfB1FnCtx* fc, uint8_t ty, uint32_t agg_id, uint32_t off)
{
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    WfOptSsaBuilder* const ssa = fc->ssa;
    if (agg_id < ssa->draft_count)
    {
        const WfOptInst din = ssa->draft_inst[agg_id];
        uint32_t cand = BUSTER_WF_IR_VAL_NONE;
        if (din.op == WF_IR_OP_AGG_MAKE && wf_ir_aux_hi(ssa->draft_aux[agg_id].imm_u64) == off)
        {
            cand = din.op0;
        }
        else if (din.op == WF_IR_OP_AGG_MAKE2 && (off == 0u || off == 8u))
        {
            cand = off == 0u ? din.op0 : din.op1;
        }
        if (cand != BUSTER_WF_IR_VAL_NONE && wf_b1_val_safe_for_fold(ssa, cand) &&
            wf_ir_type_bytes(wf_opt_ssa_val_ty(ssa, cand)) == wf_ir_type_bytes(ty))
        {
            out = wf_b1_cast_bits_cold(fc, cand, ty);
        }
    }
    if (out == BUSTER_WF_IR_VAL_NONE)
    {
        ssa->promo_flags |= BUSTER_WF_SSA_PF_HAS_AGG_OPS;
        out = wf_b1_emit_checked(fc, WF_IR_OP_AGG_GET, ty, 0u, agg_id, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                 wf_ir_aux_pack(off, 0u), 0u, 0u);
    }
    return out;
}

BUSTER_WF_OPT_B1_PROMO_OZ
static uint32_t wf_b1_extract_part_bits_cold(WfB1FnCtx* fc, uint32_t raw_val, uint8_t raw_ty, uint32_t rel,
                                             uint8_t dst_ty)
{
    uint32_t val = BUSTER_WF_IR_VAL_NONE;
    const uint32_t raw_bytes = wf_ir_type_bytes(raw_ty);
    const uint32_t dst_bytes = wf_ir_type_bytes(dst_ty);
    if (rel == 0u && dst_bytes == raw_bytes)
    {
        val = wf_b1_cast_bits_cold(fc, raw_val, dst_ty);
    }
    else
    {
        const uint8_t bits_ty = wf_promo_int_ty_for_bytes(raw_bytes);
        uint32_t iv = wf_b1_cast_bits_cold(fc, raw_val, bits_ty);
        if (rel != 0u)
        {
            const uint32_t sh = wf_b1_emit_iconst(fc, bits_ty, (uint64_t)(rel * 8u));
            iv = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, bits_ty, iv, sh);
        }
        const uint8_t sub_ty = wf_promo_int_ty_for_bytes(dst_bytes);
        if (sub_ty != bits_ty)
        {
            iv = wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, sub_ty, iv);
        }
        val = wf_b1_cast_bits_cold(fc, iv, dst_ty);
    }
    return val;
}

BUSTER_WF_OPT_B1_PROMO_OZ
static void wf_b1_unpack_part_to_split_cold(WfB1FnCtx* fc, const WfB1StructSplit* sp, uint32_t base_vid,
                                            uint32_t dst_disp, uint32_t part_base, uint32_t part_lim,
                                            uint32_t raw_val, uint8_t raw_ty)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t raw_bytes = wf_ir_type_bytes(raw_ty);
    const uint8_t bits_ty = wf_promo_int_ty_for_bytes(raw_bytes);
    uint32_t bits_val = BUSTER_WF_IR_VAL_NONE;
    for (uint32_t k = 0u; k < (uint32_t)sp->nfields && wf_b1_ok(fc); k += 1u)
    {
        const uint32_t foff = sp->off[k];
        const uint8_t fty = sp->ir_ty[k];
        const uint32_t fsz = wf_ir_type_bytes(fty);
        if (foff >= dst_disp + part_base && foff + fsz <= dst_disp + part_lim)
        {
            const uint32_t rel = foff - (dst_disp + part_base);
            uint32_t v = BUSTER_WF_IR_VAL_NONE;
            if (rel == 0u && fsz == raw_bytes)
            {
                v = wf_b1_cast_bits_cold(fc, raw_val, fty);
            }
            else
            {
                if (bits_val == BUSTER_WF_IR_VAL_NONE)
                {
                    bits_val = wf_b1_cast_bits_cold(fc, raw_val, bits_ty);
                }
                uint32_t iv = bits_val;
                if (rel != 0u)
                {
                    const uint32_t sh = wf_b1_emit_iconst(fc, bits_ty, (uint64_t)(rel * 8u));
                    iv = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, bits_ty, iv, sh);
                }
                const uint8_t sub_ty = wf_promo_int_ty_for_bytes(fsz);
                if (sub_ty != bits_ty)
                {
                    iv = wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, sub_ty, iv);
                }
                v = wf_b1_cast_bits_cold(fc, iv, fty);
            }
            if (wf_b1_ok(fc))
            {
                v = wf_opt_ssa_freeze_read(ssa, v);
                if (!wf_opt_ssa_write_var(ssa, base_vid + k, v, 0u, 0u))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var write capacity exceeded");
                }
            }
        }
    }
}

BUSTER_WF_OPT_B1_PROMO_OZ
static void wf_b1_unpack_agg_to_split_cold(WfB1FnCtx* fc, uint32_t vid, uint32_t dst_disp, uint32_t dst_wty,
                                           uint32_t agg_id)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfOptSsaVar sv = ssa->vars[vid];
    const uint32_t split_key = sv.alloca_off;
    const WfB1StructSplit* const sp = wf_b1_split_from_key(fc->mc, split_key);
    const uint32_t base_vid = sv.alloca_inst;
    const uint32_t sz = wf_type_byte_size(fc->eng, dst_wty);
    bool unpacked = false;

    if (agg_id < ssa->draft_count)
    {
        const WfOptInst din = ssa->draft_inst[agg_id];
        if (din.op == WF_IR_OP_AGG_MAKE)
        {
            const uint32_t off0 = wf_ir_aux_hi(ssa->draft_aux[agg_id].imm_u64);
            if (wf_b1_val_safe_for_fold(ssa, din.op0) && (off0 == 0u || off0 == 8u))
            {
                const uint8_t t0 = wf_opt_ssa_val_ty(ssa, din.op0);
                const uint32_t lim = off0 + 8u < sz ? off0 + 8u : sz;
                wf_b1_unpack_part_to_split_cold(fc, sp, base_vid, dst_disp, off0, lim, din.op0, t0);
                unpacked = true;
            }
        }
        else if (din.op == WF_IR_OP_AGG_MAKE2)
        {
            if (wf_b1_val_safe_for_fold(ssa, din.op0) && wf_b1_val_safe_for_fold(ssa, din.op1))
            {
                const uint8_t t0 = wf_opt_ssa_val_ty(ssa, din.op0);
                const uint8_t t1 = wf_opt_ssa_val_ty(ssa, din.op1);
                wf_b1_unpack_part_to_split_cold(fc, sp, base_vid, dst_disp, 0u, 8u, din.op0, t0);
                wf_b1_unpack_part_to_split_cold(fc, sp, base_vid, dst_disp, 8u, sz, din.op1, t1);
                unpacked = true;
            }
        }
        else if (agg_id + 1u == ssa->draft_count && (din.op == WF_IR_OP_CALL || din.op == WF_IR_OP_CALL_IND))
        {
            uint32_t raw_cls = wf_sysv_struct_class(fc->eng, dst_wty);
            if (raw_cls == WF_SYSV_DOUBLE1)
            {
                raw_cls = WF_SYSV_SSE;
            }
            if (raw_cls >= WF_SYSV_INT && raw_cls <= WF_SYSV_PAD_SSE && sz <= 16u)
            {
                const uint8_t cls = (uint8_t)raw_cls;
                const bool has0 = wf_ir_abi_part(cls, 0u) != 0u;
                const bool has1 = wf_ir_abi_part(cls, 1u) != 0u;
                const uint8_t t0 = has0 ? wf_promo_abi_part_ty(cls, 0u, sz) : (uint8_t)WF_IR_TY_VOID;
                const uint8_t t1 = has1 ? wf_promo_abi_part_ty(cls, 1u, sz) : (uint8_t)WF_IR_TY_VOID;
                // Emit both AGG_GETs consecutively immediately after CALL before any unpack arithmetic.
                const uint32_t r0 = has0 ? wf_b1_emit_agg_get(fc, t0, agg_id, 0u) : BUSTER_WF_IR_VAL_NONE;
                const uint32_t r1 = has1 ? wf_b1_emit_agg_get(fc, t1, agg_id, 8u) : BUSTER_WF_IR_VAL_NONE;
                if (has0 && wf_b1_ok(fc))
                {
                    wf_b1_unpack_part_to_split_cold(fc, sp, base_vid, dst_disp, 0u, sz < 8u ? sz : 8u, r0, t0);
                }
                if (has1 && wf_b1_ok(fc))
                {
                    wf_b1_unpack_part_to_split_cold(fc, sp, base_vid, dst_disp, 8u, sz, r1, t1);
                }
                unpacked = true;
            }
        }
    }

    if (!unpacked && wf_b1_ok(fc))
    {
        const uint16_t al = wf_b1_copy_align(fc, dst_wty);
        const uint32_t tmp = wf_opt_ssa_emit_stack(ssa, sz == 0u ? 1u : sz, al);
        if (tmp == BUSTER_WF_IR_VAL_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "temp alloca capacity exceeded");
        }
        else
        {
            (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u, tmp, agg_id, BUSTER_WF_IR_VAL_NONE,
                                     wf_b1_copy_size(fc, dst_wty), 0u, wf_ir_meta_pack(al, 0u));
            for (uint32_t k = 0u; k < (uint32_t)sp->nfields && wf_b1_ok(fc); k += 1u)
            {
                const uint32_t foff = sp->off[k];
                const uint8_t fty = sp->ir_ty[k];
                const uint32_t fsz = wf_ir_type_bytes(fty);
                if (foff >= dst_disp && foff + fsz <= dst_disp + sz)
                {
                    const uint32_t p = wf_b1_emit_ptradd_const(fc, tmp, (int64_t)(foff - dst_disp));
                    const uint32_t lv = wf_b1_emit_load(fc, fty, 0u, p, 0u, wf_ir_meta_pack((uint16_t)fsz, 0u));
                    if (wf_b1_ok(fc) && !wf_opt_ssa_write_var(ssa, base_vid + k, lv, 0u, 0u))
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var write capacity exceeded");
                    }
                }
            }
        }
    }
}

BUSTER_WF_OPT_B1_PROMO_OZ
static uint32_t wf_b1_pack_part_from_split_cold(WfB1FnCtx* fc, const WfB1StructSplit* sp, const uint32_t* vals,
                                                uint32_t src_disp, uint32_t part_base, uint32_t part_lim, uint8_t cls,
                                                uint32_t part_idx, uint32_t agg_sz)
{
    uint32_t res = BUSTER_WF_IR_VAL_NONE;
    uint8_t want_ty = wf_promo_abi_part_ty(cls, part_idx, agg_sz);
    uint32_t single_k = UINT32_MAX;
    uint32_t covered = 0u;
    for (uint32_t k = 0u; k < (uint32_t)sp->nfields; k += 1u)
    {
        const uint32_t foff = sp->off[k];
        const uint32_t fsz = wf_ir_type_bytes(sp->ir_ty[k]);
        if (foff >= src_disp + part_base && foff + fsz <= src_disp + part_lim)
        {
            single_k = k;
            covered += 1u;
        }
    }
    if (covered == 1u)
    {
        const uint32_t foff = sp->off[single_k];
        const uint8_t fty = sp->ir_ty[single_k];
        const uint32_t fsz = wf_ir_type_bytes(fty);
        if (foff == src_disp + part_base && fsz >= (part_lim - part_base) &&
            wf_promo_abi_ty_matches(cls, part_idx, fty))
        {
            want_ty = fty;
        }
        if (foff == src_disp + part_base && fsz == wf_ir_type_bytes(want_ty))
        {
            res = wf_b1_cast_bits_cold(fc, vals[single_k], want_ty);
        }
    }
    if (res == BUSTER_WF_IR_VAL_NONE)
    {
        const uint32_t want_bytes = wf_ir_type_bytes(want_ty);
        const uint8_t acc_ty = wf_promo_int_ty_for_bytes(want_bytes);
        const uint32_t acc_bytes = wf_ir_type_bytes(acc_ty);
        uint32_t acc = BUSTER_WF_IR_VAL_NONE;
        for (uint32_t k = 0u; k < (uint32_t)sp->nfields && wf_b1_ok(fc); k += 1u)
        {
            const uint32_t foff = sp->off[k];
            const uint8_t fty = sp->ir_ty[k];
            const uint32_t fsz = wf_ir_type_bytes(fty);
            if (foff >= src_disp + part_base && foff + fsz <= src_disp + part_lim)
            {
                const uint32_t rel = foff - (src_disp + part_base);
                const uint8_t iv_ty = wf_promo_int_ty_for_bytes(fsz);
                uint32_t iv = wf_b1_cast_bits_cold(fc, vals[k], iv_ty);
                if (fsz < acc_bytes)
                {
                    iv = wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, acc_ty, iv);
                }
                if (rel != 0u)
                {
                    const uint32_t sh = wf_b1_emit_iconst(fc, acc_ty, (uint64_t)(rel * 8u));
                    iv = wf_b1_emit_op2(fc, WF_IR_OP_SHL, acc_ty, iv, sh);
                }
                acc = acc == BUSTER_WF_IR_VAL_NONE ? iv : wf_b1_emit_op2(fc, WF_IR_OP_OR, acc_ty, acc, iv);
            }
        }
        res = acc == BUSTER_WF_IR_VAL_NONE ? wf_b1_emit_zero_const_cold(fc, want_ty)
                                           : wf_b1_cast_bits_cold(fc, acc, want_ty);
    }
    return res;
}

BUSTER_WF_OPT_B1_PROMO_OZ
static uint32_t wf_b1_pack_split_to_agg_cold(WfB1FnCtx* fc, uint32_t vid, uint32_t src_disp, uint32_t wty)
{
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const WfOptSsaVar sv = ssa->vars[vid];
    const WfB1StructSplit* const sp = wf_b1_split_from_key(fc->mc, sv.alloca_off);
    const uint32_t base_vid = sv.alloca_inst;
    const uint32_t sz = wf_type_byte_size(fc->eng, wty);
    uint32_t vals[BUSTER_WF_B1_SPLIT_MAX_FIELDS];
    for (uint32_t k = 0u; k < (uint32_t)sp->nfields && wf_b1_ok(fc); k += 1u)
    {
        const uint32_t foff = sp->off[k];
        const uint32_t fsz = wf_ir_type_bytes(sp->ir_ty[k]);
        vals[k] = BUSTER_WF_IR_VAL_NONE;
        if (foff >= src_disp && foff + fsz <= src_disp + sz)
        {
            vals[k] = wf_opt_ssa_read_var(ssa, base_vid + k, 0u, 0u);
            if (vals[k] == BUSTER_WF_IR_VAL_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var read capacity exceeded");
            }
        }
    }
    if (wf_b1_ok(fc))
    {
        const uint32_t raw_cls = wf_sysv_struct_class(fc->eng, wty);
        if (raw_cls >= WF_SYSV_INT && raw_cls <= WF_SYSV_PAD_SSE && sz <= 16u)
        {
            const uint8_t cls = (uint8_t)raw_cls;
            const bool has0 = wf_ir_abi_part(cls, 0u) != 0u;
            const bool has1 = wf_ir_abi_part(cls, 1u) != 0u;
            if (has0 && has1)
            {
                const uint32_t v0 =
                    wf_b1_pack_part_from_split_cold(fc, sp, vals, src_disp, 0u, 8u, cls, 0u, sz);
                const uint32_t v1 =
                    wf_b1_pack_part_from_split_cold(fc, sp, vals, src_disp, 8u, sz, cls, 1u, sz);
                ssa->promo_flags |= BUSTER_WF_SSA_PF_HAS_AGG_OPS;
                out = wf_b1_emit_checked(fc, WF_IR_OP_AGG_MAKE2, WF_IR_TY_AGG, 0u, v0, v1, BUSTER_WF_IR_VAL_NONE,
                                         wf_ir_aux_pack(sz, 0u), 0u, 0u);
            }
            else if (has0)
            {
                const uint32_t v0 = wf_b1_pack_part_from_split_cold(fc, sp, vals, src_disp, 0u,
                                                                    sz < 8u ? sz : 8u, cls, 0u, sz);
                ssa->promo_flags |= BUSTER_WF_SSA_PF_HAS_AGG_OPS;
                out = wf_b1_emit_checked(fc, WF_IR_OP_AGG_MAKE, WF_IR_TY_AGG, 0u, v0, BUSTER_WF_IR_VAL_NONE,
                                         BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(sz, 0u), 0u, 0u);
            }
            else if (has1)
            {
                const uint32_t v1 =
                    wf_b1_pack_part_from_split_cold(fc, sp, vals, src_disp, 8u, sz, cls, 1u, sz);
                ssa->promo_flags |= BUSTER_WF_SSA_PF_HAS_AGG_OPS;
                out = wf_b1_emit_checked(fc, WF_IR_OP_AGG_MAKE, WF_IR_TY_AGG, 0u, v1, BUSTER_WF_IR_VAL_NONE,
                                         BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(sz, 8u), 0u, 0u);
            }
        }
        else
        {
            const uint16_t al = wf_b1_copy_align(fc, wty);
            const uint32_t tmp = wf_opt_ssa_emit_stack(ssa, sz == 0u ? 1u : sz, al);
            if (tmp == BUSTER_WF_IR_VAL_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "temp alloca capacity exceeded");
            }
            else
            {
                for (uint32_t k = 0u; k < (uint32_t)sp->nfields && wf_b1_ok(fc); k += 1u)
                {
                    if (vals[k] != BUSTER_WF_IR_VAL_NONE)
                    {
                        const uint32_t fsz = wf_ir_type_bytes(sp->ir_ty[k]);
                        const uint32_t p = wf_b1_emit_ptradd_const(fc, tmp, (int64_t)(sp->off[k] - src_disp));
                        (void)wf_b1_emit_store(fc, 0u, p, vals[k], 0u, wf_ir_meta_pack((uint16_t)fsz, 0u));
                    }
                }
                out = wf_b1_emit_checked(fc, WF_IR_OP_AGG_LOAD, WF_IR_TY_AGG, 0u, tmp, BUSTER_WF_IR_VAL_NONE,
                                         BUSTER_WF_IR_VAL_NONE, wf_b1_copy_size(fc, wty), 0u, wf_ir_meta_pack(al, 0u));
            }
        }
    }
    return out;
}

BUSTER_WF_OPT_B1_RARE_OZ
static WfB1Val wf_b1_member_split_var_cold(WfB1FnCtx* fc, uint32_t bid, int32_t bdisp, uint32_t byte_off,
                                           uint32_t fty, uint32_t f_opt_ty, uint16_t f_mfl)
{
    WfB1Val res = wf_b1_v_none();
    const WfOptSsaVar sv = fc->ssa->vars[bid];
    const uint32_t total_off = (uint32_t)bdisp + byte_off;
    if (wf_b1_ir_ty_from_wfty(fc->eng, fty) == WF_IR_TY_AGG)
    {
        res = wf_b1_v_make_addr(WF_B1_V_VAR, bid, (int32_t)total_off, fty, fc->mc->split_opt_ty, f_mfl);
    }
    else
    {
        const WfB1StructSplit* const sp = wf_b1_split_from_key(fc->mc, sv.alloca_off);
        uint32_t hit = UINT32_MAX;
        for (uint32_t k = 0u; k < (uint32_t)sp->nfields; k += 1u)
        {
            if ((uint32_t)sp->off[k] == total_off)
            {
                hit = k;
                break;
            }
        }
        if (hit != UINT32_MAX)
        {
            res = wf_b1_v_make_addr(WF_B1_V_VAR, sv.alloca_inst + hit, 0, fty, f_opt_ty, f_mfl);
        }
        else
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "split struct member offset mismatch");
        }
    }
    return res;
}

BUSTER_WF_OPT_B1_PROMO_OZ
static WfB1Val wf_b1_store_agg_split_cold(WfB1FnCtx* fc, WfB1Val lhs, WfB1Val rhs, uint32_t lty, uint16_t lmfl,
                                          uint32_t lalias)
{
    WfB1Val res = lhs;
    WfOptSsaBuilder* const ssa = fc->ssa;
    const bool lhs_split = wf_b1_v_kind(lhs) == WF_B1_V_VAR && ssa->vars[wf_b1_v_id(lhs)].is_stack_homed == 2u;
    const bool rhs_split = wf_b1_v_kind(rhs) == WF_B1_V_VAR && ssa->vars[wf_b1_v_id(rhs)].is_stack_homed == 2u;
    const uint32_t sz = wf_type_byte_size(fc->eng, lty);
    if (lhs_split && rhs_split)
    {
        const uint32_t lvid = wf_b1_v_id(lhs);
        const uint32_t rvid = wf_b1_v_id(rhs);
        const uint32_t ldisp = (uint32_t)wf_b1_v_disp(lhs);
        const uint32_t rdisp = (uint32_t)wf_b1_v_disp(rhs);
        const WfOptSsaVar lsv = ssa->vars[lvid];
        const WfOptSsaVar rsv = ssa->vars[rvid];
        const WfB1StructSplit* const lsp = wf_b1_split_from_key(fc->mc, lsv.alloca_off);
        const WfB1StructSplit* const rsp = wf_b1_split_from_key(fc->mc, rsv.alloca_off);
        uint32_t vals[BUSTER_WF_B1_SPLIT_MAX_FIELDS];
        uint32_t cnt = 0u;
        for (uint32_t rk = 0u; rk < (uint32_t)rsp->nfields && wf_b1_ok(fc); rk += 1u)
        {
            const uint32_t roff = rsp->off[rk];
            const uint32_t rsz = wf_ir_type_bytes(rsp->ir_ty[rk]);
            if (roff >= rdisp && roff + rsz <= rdisp + sz)
            {
                const uint32_t rv = wf_opt_ssa_read_var(ssa, rsv.alloca_inst + rk, 0u, 0u);
                if (rv == BUSTER_WF_IR_VAL_NONE)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var read capacity exceeded");
                }
                else
                {
                    vals[cnt++] = rv;
                }
            }
        }
        uint32_t widx = 0u;
        for (uint32_t lk = 0u; lk < (uint32_t)lsp->nfields && wf_b1_ok(fc); lk += 1u)
        {
            const uint32_t loff = lsp->off[lk];
            const uint32_t lsz = wf_ir_type_bytes(lsp->ir_ty[lk]);
            if (loff >= ldisp && loff + lsz <= ldisp + sz && widx < cnt)
            {
                uint32_t v = wf_b1_cast_bits_cold(fc, vals[widx++], lsp->ir_ty[lk]);
                if (wf_b1_ok(fc))
                {
                    v = wf_opt_ssa_freeze_read(ssa, v);
                    if (!wf_opt_ssa_write_var(ssa, lsv.alloca_inst + lk, v, 0u, 0u))
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var write capacity exceeded");
                    }
                }
            }
        }
    }
    else if (lhs_split && wf_b1_v_kind(rhs) == WF_B1_V_SSA &&
             wf_opt_ssa_val_ty(ssa, wf_b1_v_id(rhs)) == WF_IR_TY_AGG)
    {
        wf_b1_unpack_agg_to_split_cold(fc, wf_b1_v_id(lhs), (uint32_t)wf_b1_v_disp(lhs), lty, wf_b1_v_id(rhs));
        res = rhs;
    }
    else if (lhs_split)
    {
        const uint16_t rmfl = (uint16_t)(wf_b1_v_access(rhs) & (BUSTER_WF_IR_F_VOLATILE | BUSTER_WF_IR_F_MO_MASK));
        if (BUSTER_UNLIKELY(rmfl != 0u))
        {
            const uint32_t sptr = wf_b1_addr_of(fc, rhs);
            const uint32_t ralias = wf_b1_v_alias(fc, rhs);
            const uint16_t sal = wf_b1_copy_align(fc, lty);
            const uint32_t rid = wf_b1_emit_checked(
                fc, WF_IR_OP_AGG_LOAD, WF_IR_TY_AGG, (uint16_t)(rmfl & BUSTER_WF_IR_F_VOLATILE), sptr,
                BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, wf_b1_copy_size(fc, lty), ralias,
                wf_ir_meta_pack(sal, 0u));
            if (wf_b1_ok(fc) && rid != BUSTER_WF_IR_VAL_NONE)
            {
                wf_b1_unpack_agg_to_split_cold(fc, wf_b1_v_id(lhs), (uint32_t)wf_b1_v_disp(lhs), lty, rid);
            }
        }
        else
        {
            const uint32_t lvid = wf_b1_v_id(lhs);
            const uint32_t ldisp = (uint32_t)wf_b1_v_disp(lhs);
            const WfOptSsaVar lsv = ssa->vars[lvid];
            const WfB1StructSplit* const lsp = wf_b1_split_from_key(fc->mc, lsv.alloca_off);
            const uint32_t sptr = wf_b1_addr_of(fc, rhs);
            const uint32_t ralias = wf_b1_v_alias(fc, rhs);
            const uint16_t sal = wf_b1_copy_align(fc, lty);
            for (uint32_t k = 0u; k < (uint32_t)lsp->nfields && wf_b1_ok(fc); k += 1u)
            {
                const uint32_t foff = lsp->off[k];
                const uint8_t fty = lsp->ir_ty[k];
                const uint32_t fsz = wf_ir_type_bytes(fty);
                if (foff >= ldisp && foff + fsz <= ldisp + sz)
                {
                    const uint32_t rel = foff - ldisp;
                    const uint16_t fal = ((rel & (fsz - 1u)) == 0u && sal >= fsz) ? (uint16_t)fsz : 1u;
                    const uint32_t p = wf_b1_emit_ptradd_const(fc, sptr, (int64_t)rel);
                    const uint32_t lv = wf_b1_emit_load(fc, fty, 0u, p, ralias, wf_ir_meta_pack(fal, 0u));
                    if (wf_b1_ok(fc) && !wf_opt_ssa_write_var(ssa, lsv.alloca_inst + k, lv, 0u, 0u))
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var write capacity exceeded");
                    }
                }
            }
        }
    }
    else
    {
        const uint16_t vfl = (uint16_t)(lmfl & (BUSTER_WF_IR_F_VOLATILE | BUSTER_WF_IR_F_MO_MASK));
        if (BUSTER_UNLIKELY(vfl != 0u))
        {
            const uint32_t dptr = wf_b1_addr_of(fc, lhs);
            const uint32_t rv = wf_b1_pack_split_to_agg_cold(fc, wf_b1_v_id(rhs), (uint32_t)wf_b1_v_disp(rhs), lty);
            const uint16_t dal = wf_b1_copy_align(fc, lty);
            if (wf_b1_ok(fc))
            {
                (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID,
                                         (uint16_t)(vfl & BUSTER_WF_IR_F_VOLATILE), dptr, rv, BUSTER_WF_IR_VAL_NONE,
                                         wf_b1_copy_size(fc, lty), lalias, wf_ir_meta_pack(dal, 0u));
                res = (WfB1Val){ (uint64_t)rv, lty, (uint32_t)WF_B1_V_SSA };
            }
        }
        else
        {
            const uint32_t rvid = wf_b1_v_id(rhs);
            const uint32_t rdisp = (uint32_t)wf_b1_v_disp(rhs);
            const WfOptSsaVar rsv = ssa->vars[rvid];
            const WfB1StructSplit* const rsp = wf_b1_split_from_key(fc->mc, rsv.alloca_off);
            const uint32_t dptr = wf_b1_addr_of(fc, lhs);
            const uint16_t dal = wf_b1_copy_align(fc, lty);
            for (uint32_t k = 0u; k < (uint32_t)rsp->nfields && wf_b1_ok(fc); k += 1u)
            {
                const uint32_t foff = rsp->off[k];
                const uint8_t fty = rsp->ir_ty[k];
                const uint32_t fsz = wf_ir_type_bytes(fty);
                if (foff >= rdisp && foff + fsz <= rdisp + sz)
                {
                    const uint32_t rv = wf_opt_ssa_read_var(ssa, rsv.alloca_inst + k, 0u, 0u);
                    if (rv == BUSTER_WF_IR_VAL_NONE)
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var read capacity exceeded");
                    }
                    else
                    {
                        const uint32_t rel = foff - rdisp;
                        const uint16_t fal = ((rel & (fsz - 1u)) == 0u && dal >= fsz) ? (uint16_t)fsz : 1u;
                        const uint32_t p = wf_b1_emit_ptradd_const(fc, dptr, (int64_t)rel);
                        (void)wf_b1_emit_store(fc, 0u, p, rv, lalias, wf_ir_meta_pack(fal, 0u));
                    }
                }
            }
            res = rhs;
        }
    }
    return res;
}

// Whether struct/union type WTY has (or may have, if the bounded walk stops early) any direct or nested volatile member.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1_struct_has_volatile_cold(WfB1FnCtx* fc, uint32_t wty)
{
    bool has = false;
    const uint32_t root_sid = (wty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    if ((wty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT &&
        root_sid != 0u)
    {
        WfB1ModuleCtx* const mc = fc->mc;
        if (BUSTER_LIKELY(root_sid < mc->struct_meta_cap &&
                          (mc->struct_has_opt_meta[root_sid] & WF_B1_STRUCT_VOL_KNOWN) != 0u))
        {
            has = (mc->struct_has_opt_meta[root_sid] & WF_B1_STRUCT_VOL_YES) != 0u;
        }
        else if (root_sid <= fc->eng->struct_count)
        {
            WfEngine* const eng = fc->eng;
            wf_ensure_struct_parsed(eng, root_sid);
            bool any_late = root_sid >= mc->struct_meta_cap || (eng->structs[root_sid].complete & 1u) == 0u ||
                            (mc->struct_has_opt_meta[root_sid] & WF_B1_STRUCT_LATE) != 0u;
            uint32_t stk_fi[8];
            uint32_t sp = 1u;
            stk_fi[0] = eng->structs[root_sid].first_field;
            uint32_t steps = 0u;
            while (sp != 0u && !has && steps < 128u)
            {
                steps += 1u;
                const uint32_t fi = stk_fi[sp - 1u];
                if (fi == 0u || fi > eng->struct_field_count)
                {
                    sp -= 1u;
                    continue;
                }
                const WfStructField* const sf = &eng->struct_fields[fi];
                stk_fi[sp - 1u] = sf->next_field;
                const uint32_t fty = sf->field_type;
                const WfTypeCode fcode = (WfTypeCode)(sf->bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT);
                if (BUSTER_UNLIKELY(fcode != 0u))
                {
                    WfType ft = wf_type_make(fty, fcode);
                    while (wf_type_is_array(ft))
                    {
                        ft = wf_type_element(eng, ft);
                    }
                    if ((wf_type_own_quals(eng, ft.code) & BUSTER_WF_TYPE_VOLATILE) != 0u)
                    {
                        has = true;
                        break;
                    }
                }
                uint32_t inner = fty;
                while ((inner & BUSTER_WF_TY_ARRAY) != 0u)
                {
                    inner = wf_ty_deref_ext(eng, inner);
                }
                if ((inner & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
                {
                    const uint32_t sub_sid = (inner & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    if (sub_sid != 0u && sub_sid <= eng->struct_count)
                    {
                        if (sp >= 8u)
                        {
                            has = true;
                            break;
                        }
                        wf_ensure_struct_parsed(eng, sub_sid);
                        if (sub_sid >= mc->struct_meta_cap || (eng->structs[sub_sid].complete & 1u) == 0u ||
                            (mc->struct_has_opt_meta[sub_sid] & WF_B1_STRUCT_LATE) != 0u)
                        {
                            any_late = true;
                        }
                        stk_fi[sp++] = eng->structs[sub_sid].first_field;
                    }
                }
            }
            if (sp != 0u)
            {
                has = true;
            }
            if (!any_late)
            {
                mc->struct_has_opt_meta[root_sid] |=
                    (uint8_t)(WF_B1_STRUCT_VOL_KNOWN | (has ? WF_B1_STRUCT_VOL_YES : 0u));
            }
        }
    }
    return has;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_materialize_rval_cold(WfB1FnCtx* fc, WfB1Val v)
{
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    const uint8_t vk = wf_b1_v_kind(v);
    const uint32_t wty = v.wf_ty;
    const uint8_t ir_ty = wf_b1_ir_ty_from_wfty(fc->eng, wty);
    const uint16_t mfl = wf_b1_v_access(v);
    const uint32_t alias_id = wf_b1_v_alias(fc, v);
    if (wf_b1_refuse_type(fc, wty))
    {
        // Nothing to load.
    }
    else if (vk == WF_B1_V_IMM_I)
    {
        const int64_t imm = wf_b1_v_imm(v);
        if (BUSTER_LIKELY(ir_ty != WF_IR_TY_PTR && ir_ty != WF_IR_TY_F32 && ir_ty != WF_IR_TY_F64 && ir_ty != WF_IR_TY_F80))
        {
            out = wf_b1_emit_iconst(fc, ir_ty == WF_IR_TY_VOID ? WF_IR_TY_I32 : ir_ty, (uint64_t)imm);
        }
        else if (ir_ty == WF_IR_TY_PTR)
        {
            const uint32_t c64 = wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)imm);
            out = wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, c64);
        }
        else
        {
            const double dv = wf_b1_wfty_is_unsigned(wty) ? (double)(uint64_t)imm : (double)imm;
            if (ir_ty == WF_IR_TY_F32)
            {
                const float fv = (float)dv;
                uint32_t fb = 0u;
                memcpy(&fb, &fv, 4u);
                out = wf_b1_emit_fconst(fc, WF_IR_TY_F32, (uint64_t)fb);
            }
            else
            {
                uint64_t db = 0u;
                memcpy(&db, &dv, 8u);
                out = wf_b1_emit_fconst(fc, ir_ty, db);
            }
        }
    }
    else if (vk == WF_B1_V_IMM_F)
    {
        const uint8_t fty = wf_ir_type_is_fp(ir_ty) ? ir_ty : WF_IR_TY_F64;
        out = wf_b1_emit_fconst(fc, fty, v.u);
    }
    else if (vk == WF_B1_V_IMM_F80)
    {
        const uint32_t fid = (uint32_t)v.u;
        uint64_t lo = 0u;
        uint64_t hi = 0u;
        if (fid < fc->eng->f64_count)
        {
            lo = fc->eng->f64_pool[fid];
            hi = (uint64_t)fc->eng->f64_ld_hi[fid];
        }
        out = wf_b1_emit_fconst_bytes(fc, lo, hi);
    }
    else if (BUSTER_UNLIKELY(vk == WF_B1_V_BF_ADDR || vk == WF_B1_V_BF_SYM || vk == WF_B1_V_BF_VAR))
    {
        out = wf_b1_materialize_bf_cold(fc, v, wty, mfl, alias_id);
    }
    else if ((wty & BUSTER_WF_TY_ARRAY) != 0u || vk == WF_B1_V_FN_SYM)
    {
        out = wf_b1_addr_of(fc, v);
    }
    else if (vk == WF_B1_V_VAR)
    {
        const uint32_t vid = wf_b1_v_id(v);
        if (ir_ty == WF_IR_TY_AGG)
        {
            if (fc->ssa->vars[vid].is_stack_homed == 2u)
            {
                out = wf_b1_pack_split_to_agg_cold(fc, vid, (uint32_t)wf_b1_v_disp(v), wty);
            }
            else
            {
                const uint32_t ptr = wf_b1_addr_of(fc, v);
                const uint16_t al = wf_b1_copy_align(fc, wty);
                uint16_t vfl = (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE);
                if (vfl == 0u && wf_b1_struct_has_volatile_cold(fc, wty))
                {
                    vfl = BUSTER_WF_IR_F_VOLATILE;
                }
                out = wf_b1_emit_checked(fc, WF_IR_OP_AGG_LOAD, WF_IR_TY_AGG,
                                         vfl,
                                         ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                         wf_b1_copy_size(fc, wty), alias_id, wf_ir_meta_pack(al, 0u));
            }
        }
        else if (wf_b1_v_disp(v) != 0 || wf_ir_get_mo(mfl) != WF_IR_MO_NONE)
        {
            const uint32_t ptr = wf_b1_addr_of(fc, v);
            if (wf_ir_get_mo(mfl) != WF_IR_MO_NONE && wf_b1_atomic_ty(ir_ty) != WF_IR_TY_VOID)
            {
                out = wf_b1_load_atomic_cold(fc, ir_ty, mfl, ptr, alias_id);
            }
            else
            {
                const uint8_t lop = wf_ir_get_mo(mfl) != WF_IR_MO_NONE ? WF_IR_OP_ATOMIC_LOAD : WF_IR_OP_LOAD;
                out = wf_b1_emit_checked(fc, lop, ir_ty, mfl, ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                         0u, alias_id, wf_ir_meta_pack((uint16_t)wf_ir_type_bytes(ir_ty), 0u));
            }
        }
        else
        {
            out = wf_opt_ssa_read_var(fc->ssa, vid, (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE), alias_id);
            if (out == BUSTER_WF_IR_VAL_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var read capacity exceeded");
            }
        }
    }
    else if (vk == WF_B1_V_ADDR || vk == WF_B1_V_SYM)
    {
        const uint32_t ptr = wf_b1_addr_of(fc, v);
        if (BUSTER_UNLIKELY(ptr == BUSTER_WF_IR_VAL_NONE))
        {
            // A full draft can leave the address without a value. Keep the refusal for the retry.
        }
        else if (ir_ty == WF_IR_TY_AGG)
        {
            if (wf_ty_is_incomplete(fc->eng, wty))
            {
                wf_b1_error(fc->eng, BUSTER_WF_INCOMPLETE_VALUE);
            }
            const uint16_t al = wf_b1_copy_align(fc, wty);
            uint16_t vfl = (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE);
            if (vfl == 0u && wf_b1_struct_has_volatile_cold(fc, wty))
            {
                vfl = BUSTER_WF_IR_F_VOLATILE;
            }
            out = wf_b1_emit_checked(fc, WF_IR_OP_AGG_LOAD, WF_IR_TY_AGG,
                                     vfl,
                                     ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                     wf_b1_copy_size(fc, wty), alias_id, wf_ir_meta_pack(al, 0u));
        }
        else if (ir_ty == WF_IR_TY_VOID)
        {
            out = ptr;
        }
        else if (BUSTER_UNLIKELY(wf_opt_ssa_val_ty(fc->ssa, ptr) != WF_IR_TY_PTR ||
                                 (!wf_ir_type_is_int(ir_ty) && !wf_ir_type_is_fp(ir_ty) &&
                                  ir_ty != WF_IR_TY_PTR && !wf_ir_type_is_vec(ir_ty))))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "invalid load operand/result type");
        }
        else
        {
            out = wf_ir_get_mo(mfl) != WF_IR_MO_NONE && wf_b1_atomic_ty(ir_ty) != WF_IR_TY_VOID
                      ? wf_b1_load_atomic_cold(fc, ir_ty, mfl, ptr, alias_id)
                      : wf_b1_emit_load(fc, ir_ty, (uint16_t)(mfl & BUSTER_WF_IR_F_VOLATILE), ptr, alias_id,
                                        wf_ir_meta_pack((uint16_t)wf_ir_type_bytes(ir_ty), 0u));
        }
    }
    else if (vk == WF_B1_V_SSA_I1)
    {
        out = wf_b1_emit_op1(fc, WF_IR_OP_ZEXT, wf_b1_i1_value_ty(v), wf_b1_v_id(v));
    }
    return out;
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_materialize_rval_other(WfB1FnCtx* fc, WfB1Val v)
{
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    uint32_t vk = (uint32_t)wf_b1_v_kind(v);
    const uint32_t wty = v.wf_ty;
    WfOptSsaBuilder* const ssa = fc->ssa;
    if (BUSTER_LIKELY(vk == WF_B1_V_ADDR))
    {
        if (BUSTER_LIKELY(wf_b1_v_mfl(v) == 0u &&
                          ((wty & ~UINT32_C(7)) == 0u ||
                           ((wty & BUSTER_WF_TY_PTR_MASK) != 0u && (wty & BUSTER_WF_TY_ARRAY) == 0u))))
        {
            const bool is_ptr = (wty & BUSTER_WF_TY_PTR_MASK) != 0u;
            const uint8_t ir_ty = is_ptr ? WF_IR_TY_PTR : (uint8_t)(WF_IR_TY_I8 + (wty & 3u));
            const uint32_t base_ptr = wf_b1_v_id(v);
            const uint32_t dc = ssa->draft_count;
            if (BUSTER_LIKELY(ssa->cur_bb_contig && dc + 3u <= ssa->draft_cap &&
                              wf_opt_ssa_val_ty(ssa, base_ptr) == WF_IR_TY_PTR))
            {
                const int32_t disp = wf_b1_v_disp(v);
                const uint32_t alias_id = wf_b1_v_alias(fc, v);
                const uint16_t al = is_ptr ? 8u : (uint16_t)(UINT32_C(1) << (wty & 3u));
                const uint32_t meta = wf_ir_meta_pack(al, 0u);
                const uint32_t has_d = (uint32_t)(disp != 0);
                uint32_t dm = 0u - has_d;
                __asm__("" : "+r"(dm));
                ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                                   BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                ssa->draft_aux[dc] = (WfOptInstAux){ (uint64_t)(int64_t)disp, 0u, 0u };
                ssa->draft_inst[dc + 1u] = (WfOptInst){ WF_IR_OP_PTRADD, WF_IR_TY_PTR, 0u, base_ptr, dc,
                                                        BUSTER_WF_IR_VAL_NONE };
                ssa->draft_aux[dc + 1u] = (WfOptInstAux){ 0u, 0u, 0u };
                const uint32_t ptr = ((dc + 1u) & dm) | (base_ptr & ~dm);
                const uint32_t cur = dc + (has_d << 1);
                ssa->draft_inst[cur] = (WfOptInst){ WF_IR_OP_LOAD, ir_ty, 0u, ptr, BUSTER_WF_IR_VAL_NONE,
                                                    BUSTER_WF_IR_VAL_NONE };
                ssa->draft_aux[cur] = (WfOptInstAux){ 0u, alias_id, meta };
                ssa->draft_count = cur + 1u;
                out = cur;
            }
            else
            {
                out = wf_b1_materialize_rval_cold(fc, v);
            }
        }
        else
        {
            out = wf_b1_materialize_rval_cold(fc, v);
        }
    }
    else
    {
        __asm__("" : "+r"(vk));
        if (BUSTER_LIKELY(vk == WF_B1_V_IMM_I))
        {
            const uint32_t dc = ssa->draft_count;
            if (BUSTER_LIKELY((wty & ~UINT32_C(7)) == 0u && ssa->cur_bb_contig && dc < ssa->draft_cap))
            {
                out = dc;
                ssa->draft_count = dc + 1u;
                ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_ICONST, (uint8_t)(WF_IR_TY_I8 + (wty & 3u)), 0u,
                                                   BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                ssa->draft_aux[dc] = (WfOptInstAux){ v.u, 0u, 0u };
            }
            else if ((wty & BUSTER_WF_TY_PTR_MASK) != 0u && ssa->cur_bb_contig && dc + 2u <= ssa->draft_cap)
            {
                ssa->draft_count = dc + 2u;
                ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                                   BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                ssa->draft_aux[dc] = (WfOptInstAux){ v.u, 0u, 0u };
                ssa->draft_inst[dc + 1u] = (WfOptInst){ WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, 0u, dc, BUSTER_WF_IR_VAL_NONE,
                                                        BUSTER_WF_IR_VAL_NONE };
                ssa->draft_aux[dc + 1u] = (WfOptInstAux){ 0u, 0u, 0u };
                out = dc + 1u;
            }
            else
            {
                out = wf_b1_materialize_rval_cold(fc, v);
            }
        }
        else
        {
            __asm__("" : "+r"(vk));
            if (vk == WF_B1_V_SYM)
            {
                const uint32_t dc = ssa->draft_count;
                if (BUSTER_LIKELY((wty & BUSTER_WF_TY_ARRAY) != 0u && wf_b1_v_disp(v) == 0 && ssa->cur_bb_contig &&
                                  dc < ssa->draft_cap))
                {
                    out = dc;
                    ssa->draft_count = dc + 1u;
                    ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_SYMADDR, WF_IR_TY_PTR, 0u, BUSTER_WF_IR_VAL_NONE,
                                                       BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                    ssa->draft_aux[dc] = (WfOptInstAux){ (uint64_t)wf_b1_v_id(v), 0u, 0u };
                }
                else
                {
                    out = wf_b1_materialize_rval_cold(fc, v);
                }
            }
            else if (vk == WF_B1_V_SSA_I1)
            {
                const uint32_t dc = ssa->draft_count;
                const uint32_t vid = wf_b1_v_id(v);
                if (BUSTER_LIKELY(ssa->cur_bb_contig && dc < ssa->draft_cap && !wf_b1_is_iconst(ssa, vid)))
                {
                    out = dc;
                    ssa->draft_count = dc + 1u;
                    ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_ZEXT, wf_b1_i1_value_ty(v), 0u, vid,
                                                       BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                    ssa->draft_aux[dc] = (WfOptInstAux){ 0u, 0u, 0u };
                }
                else
                {
                    out = wf_b1_materialize_rval_cold(fc, v);
                }
            }
            else
            {
                out = wf_b1_materialize_rval_cold(fc, v);
            }
        }
    }
    return out;
}

BUSTER_WF_OPT_B1_HOT
static uint32_t wf_b1_materialize_rval_var(WfB1FnCtx* fc, WfB1Val v)
{
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    const uint32_t bad_var = (v.wf_ty & BUSTER_WF_TY_ARRAY) | (uint32_t)wf_b1_v_mfl(v);
    if (BUSTER_LIKELY(bad_var == 0u))
    {
        WfOptSsaBuilder* const ssa = fc->ssa;
        const uint32_t vid = wf_b1_v_id(v);
        WfOptSsaVar* const sv = &ssa->vars[vid];
        if (BUSTER_LIKELY(sv->is_stack_homed == 0u))
        {
            const uint32_t epoch = ssa->cur_bb_epoch;
            const uint32_t ridx = sv->shared_ridx;
            const bool same_bb = (sv->cur_bb_gen == epoch);
            if (BUSTER_LIKELY(((uint32_t)same_bb | (uint32_t)(ridx != UINT32_MAX)) != 0u))
            {
                uint32_t m = 0u - (uint32_t)same_bb;
                __asm__("" : "+r"(m));
                const uint32_t cur_v = sv->cur_bb_val;
                const uint32_t tag_v = BUSTER_WF_IR_SSA_READ_TAG | ridx;
                out = (cur_v & m) | (tag_v & ~m);
                const intptr_t bb_idx = (intptr_t)(ridx & ~m) - (intptr_t)(m & 1u);
                ssa->ssa_read_bb[bb_idx] = ssa->cur_bb;
                sv->cur_bb_gen = epoch;
                sv->cur_bb_val = out;
            }
            else if (BUSTER_LIKELY(ssa->ssa_read_count < ssa->ssa_read_cap))
            {
                const uint32_t bb = ssa->cur_bb;
                const uint32_t nr = ssa->ssa_read_count;
                if (nr == 0u)
                {
                    ssa->first_ssa_read_inst = ssa->draft_count;
                }
                ssa->ssa_read_count = nr + 1u;
                ssa->ssa_read_ty[nr] = sv->ir_ty;
                ssa->ssa_read_escaped[nr] = 0u;
                ssa->ssa_read_var[nr] = vid;
                ssa->ssa_read_bb[nr] = bb;
                sv->shared_ridx = nr;
                sv->read_flags |= (uint8_t)(1u | ((bb == 0u && sv->def_count == 0u) ? 2u : 0u));
                out = BUSTER_WF_IR_SSA_READ_TAG | nr;
                sv->cur_bb_gen = epoch;
                sv->cur_bb_val = out;
            }
            else
            {
                out = wf_b1_materialize_rval_cold(fc, v);
            }
        }
        else
        {
            out = wf_b1_materialize_rval_cold(fc, v);
        }
    }
    else
    {
        out = wf_b1_materialize_rval_cold(fc, v);
    }
    return out;
}

static inline __attribute__((always_inline)) uint32_t wf_b1_materialize_rval(WfB1FnCtx* fc, WfB1Val v)
{
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK))
    {
        const uint8_t vk = wf_b1_v_kind(v);
        if (vk == WF_B1_V_SSA)
        {
            out = wf_b1_v_id(v);
        }
        else if (vk == WF_B1_V_VAR)
        {
            out = wf_b1_materialize_rval_var(fc, v);
        }
        else
        {
            out = wf_b1_materialize_rval_other(fc, v);
        }
    }
    return out;
}

// Whether a vector and another type can't be converted to each other: only a vector and an integer can. wf_b1_vec_cast refuses the
// ones of another size.
BUSTER_WF_COLD
static bool wf_b1_vec_cast_invalid(WfB1FnCtx* fc, uint32_t src, uint32_t dst)
{
    const uint32_t other = wf_ty_is_vector(fc->eng, src) ? dst : src;
    const bool invalid = !wf_ty_is_vector(fc->eng, other) && !wf_ty_is_vec_cast_int(other);
    if (invalid)
    {
        wf_b1_invalid(fc->eng, wf_b1_is_void(src) ? "a void expression cannot be used as a value" : BUSTER_WF_VEC_CAST_ERROR);
    }
    return invalid;
}

static uint32_t wf_b1_fn_ptr_type(WfB1FnCtx* fc, WfB1Val v);

// The same for a conversion that no cast asks for: only one vector becomes another.
BUSTER_WF_COLD_END
static bool wf_b1_vec_convert_invalid(WfB1FnCtx* fc, uint32_t src, uint32_t dst)
{
    bool invalid = wf_b1_vec_cast_invalid(fc, src, dst);
    if (!invalid && wf_ty_is_vector(fc->eng, src) != wf_ty_is_vector(fc->eng, dst))
    {
        wf_b1_invalid(fc->eng, wf_type_byte_size(fc->eng, src) == wf_type_byte_size(fc->eng, dst) ? BUSTER_WF_VEC_IMPLICIT_ERROR : BUSTER_WF_VEC_CAST_ERROR);
        invalid = true;
    }
    return invalid;
}

BUSTER_WF_COLD
static bool wf_b1_cast_invalid_cold(WfB1FnCtx* fc, WfB1Val v, uint32_t dst)
{
    const uint32_t src = wf_b1_v_kind(v) == WF_B1_V_FN_SYM ? wf_b1_fn_ptr_type(fc, v) : v.wf_ty;
    return !wf_b1_is_void(dst) && !wf_ty_is_complex(fc->eng, src) &&
           (wf_ty_is_vector(fc->eng, src) || wf_ty_is_vector(fc->eng, dst) ? wf_b1_vec_convert_invalid(fc, src, dst) : wf_cast_invalid_cold(fc->eng, src, dst));
}

// Whether C has no conversion of V to the scalar type DST: from a struct or a void expression, or between a floating value and a
// pointer. That fails the unit in -O0's words. A function's name is a pointer here, though it has its result's type.
static inline bool wf_b1_cast_invalid(WfB1FnCtx* fc, WfB1Val v, uint32_t dst)
{
    const uint32_t src = v.wf_ty;
    if (BUSTER_UNLIKELY(wf_b1_is_atomic_memory(fc->eng, src)))
    {
        (void)wf_b1_refuse_type(fc, src);
    }
    const bool pointer = ((src | dst) & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_B1_TY_FUNCTION_NAME)) != 0u;
    const bool odd = ((src & BUSTER_WF_TY_PTR_MASK) == 0u && (src & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) != 0u) ||
                     (pointer && ((src | dst) & BUSTER_WF_TY_FLOAT) != 0u);
    return BUSTER_UNLIKELY(odd) && wf_b1_ok(fc) && wf_b1_cast_invalid_cold(fc, v, dst);
}

// Whether V is the integer constant 0, folded or not.
static bool wf_b1_v_is_zero(const WfB1FnCtx* fc, WfB1Val v)
{
    uint64_t bits = 1u;
    return wf_b1_v_kind(v) == WF_B1_V_IMM_I ? v.u == 0u : wf_b1_v_kind(v) == WF_B1_V_SSA && wf_b1_const_int(fc->ssa, wf_b1_v_id(v), &bits) && bits == 0u;
}

BUSTER_WF_COLD
static bool wf_b1_convert_invalid_cold(WfB1FnCtx* fc, WfB1Val v, uint32_t dst, bool argument)
{
    const uint32_t own = wf_b1_v_kind(v) == WF_B1_V_FN_SYM ? wf_b1_fn_ptr_type(fc, v) : v.wf_ty;
    const uint32_t src = wf_ty_decay_array(fc->eng, own); // most that come here are arrays for a pointer to their elements
    const bool zero = wf_b1_v_is_zero(fc, v);
    return wf_convert_may_fail(dst, src) && (argument ? wf_convert_arg_type_invalid_cold(fc->eng, dst, src, zero) : wf_convert_invalid_cold(fc->eng, dst, src, zero));
}

// Whether C doesn't convert V to the type DST without a cast: where an assignment, an argument, an initializer or a return does it. That
// fails the unit (wf_convert_invalid_cold).
static inline __attribute__((always_inline)) bool wf_b1_convert_invalid(WfB1FnCtx* fc, WfB1Val v, uint32_t dst)
{
    return BUSTER_UNLIKELY(wf_convert_differs(dst, v.wf_ty) || wf_b1_v_kind(v) == WF_B1_V_FN_SYM) && wf_b1_convert_invalid_cold(fc, v, dst, false);
}

// The same for an argument, whose parameter can be a transparent union.
static inline __attribute__((always_inline)) bool wf_b1_convert_arg_invalid(WfB1FnCtx* fc, WfB1Val v, uint32_t dst)
{
    return BUSTER_UNLIKELY(wf_convert_differs(dst, v.wf_ty)) && wf_b1_convert_invalid_cold(fc, v, dst, true);
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_materialize_as_slow(WfB1FnCtx* fc, WfB1Val v, uint32_t dst_wty)
{
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    const bool name = wf_b1_v_kind(v) == WF_B1_V_FN_SYM;
    if (wf_b1_cast_invalid(fc, v, dst_wty))
    {
        // An error.
    }
    else if (name && (dst_wty & BUSTER_WF_TY_PTR_MASK) == 0u && !wf_ty_is_bool(dst_wty))
    {
        // V has the type of the function's result. An operator that takes it for that would compute with 32 bits of the address.
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "arithmetic on a function's name");
    }
    else
    {
        out = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, v), name ? wf_b1_fn_ptr_type(fc, v) : v.wf_ty, dst_wty);
    }
    return out;
}

// BITS as a plain integer of C type WTY has them, extended to 64.
static inline uint64_t wf_b1_imm_as(uint64_t bits, uint32_t wty)
{
    const uint32_t width = UINT32_C(8) << (wty & 3u);
    return (wty & BUSTER_WF_TY_UNSIGNED) != 0u ? _bzhi_u64(bits, width) : (uint64_t)wf_b1_sext(bits, width);
}

// V as a value of C type DST_WTY: an operand, an argument, or what is assigned or returned.
static inline __attribute__((always_inline)) uint32_t wf_b1_materialize_as(WfB1FnCtx* fc, WfB1Val v, uint32_t dst_wty)
{
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK))
    {
        const uint8_t vk = wf_b1_v_kind(v);
        if (vk == WF_B1_V_IMM_I && (v.wf_ty & ~UINT32_C(7)) == 0u && ((dst_wty & ~UINT32_C(7)) == 0u || (dst_wty & BUSTER_WF_TY_PTR_MASK) != 0u))
        {
            // A constant is converted here, without a row for it.
            v.u = wf_b1_imm_as(v.u, v.wf_ty);
            v.u = (dst_wty & BUSTER_WF_TY_PTR_MASK) != 0u ? v.u : wf_b1_imm_as(v.u, dst_wty);
            v.wf_ty = dst_wty;
            out = wf_b1_materialize_rval_other(fc, v);
        }
        else if (BUSTER_LIKELY(wf_b1_same_ir_wty(v.wf_ty, dst_wty) && vk != WF_B1_V_IMM_I && vk != WF_B1_V_FN_SYM))
        {
            out = wf_b1_materialize_rval(fc, v);
        }
        else
        {
            out = wf_b1_materialize_as_slow(fc, v, dst_wty);
        }
    }
    return out;
}

// Whether floating constant V has a foldable truth value *HOLDS under the current FENV_ACCESS mode (#6454).
// Under FENV_ACCESS ON, a signaling NaN raises FE_INVALID even on an unordered test against 0.0, so leave it to runtime.
BUSTER_WF_OPT_B1_COLD_OZ
static bool wf_b1_fp_imm_truth(const WfB1FnCtx* fc, WfB1Val v, bool* holds)
{
    bool known = false;
    const uint8_t vk = wf_b1_v_kind(v);
    WfReal rv = { 0 };
    WfRealFormat fmt = WF_REAL_F64;
    bool have = false;
    if (vk == WF_B1_V_IMM_F)
    {
        if (wf_ty_is_f64(v.wf_ty))
        {
            fmt = WF_REAL_F64;
            memcpy(&rv.f64, &v.u, sizeof(rv.f64));
        }
        else
        {
            fmt = WF_REAL_F32;
            const uint32_t u32 = (uint32_t)v.u;
            memcpy(&rv.f32, &u32, sizeof(rv.f32));
        }
        have = true;
    }
    else if (vk == WF_B1_V_IMM_F80)
    {
        const uint32_t fid = (uint32_t)v.u;
        const uint64_t lo = fid < fc->eng->f64_count ? fc->eng->f64_pool[fid] : 0u;
        const uint16_t hi = fid < fc->eng->f64_count ? fc->eng->f64_ld_hi[fid] : 0u;
        fmt = WF_REAL_F80;
        rv.f80 = wf_ldouble_join(lo, hi);
        have = true;
    }
    if (have)
    {
        const bool fenv = (fc->fp_flags & BUSTER_WF_IR_F_FP_FENV) != 0u;
        const bool snan = fenv && wf_real_compare(fmt, rv, rv) == WF_REAL_UNORDERED && wf_b1_fp_is_snan(fmt, rv);
        if (!snan)
        {
            const WfReal zero = { 0 };
            *holds = wf_real_compare(fmt, rv, zero) != WF_REAL_EQUAL;
            known = true;
        }
    }
    return known;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_convert_to_cold(WfB1FnCtx* fc, WfB1Val v, uint32_t dst)
{
    const bool may = wf_convert_differs(dst, v.wf_ty) || wf_b1_v_kind(v) == WF_B1_V_FN_SYM;
    (void)(may && fc->refused == WF_B1_OK && wf_b1_convert_invalid_cold(fc, v, dst, false));
    return wf_b1_materialize_as(fc, v, dst);
}

// V as a value of type DST, which an object gets without a cast: a conversion that C doesn't have fails the unit.
static inline __attribute__((always_inline)) uint32_t wf_b1_convert_to(WfB1FnCtx* fc, WfB1Val v, uint32_t dst)
{
    const uint8_t kind = wf_b1_v_kind(v);
    return BUSTER_LIKELY(v.wf_ty == dst && kind != WF_B1_V_IMM_I && kind != WF_B1_V_FN_SYM) ? wf_b1_materialize_rval(fc, v) : wf_b1_convert_to_cold(fc, v, dst);
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_to_cond_i1(WfB1FnCtx* fc, WfB1Val v)
{
    uint32_t out = BUSTER_WF_IR_VAL_NONE;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK))
    {
        const uint8_t vk = wf_b1_v_kind(v);
        bool fp_holds = false;
        const bool odd = (v.wf_ty & BUSTER_WF_TY_PTR_MASK) == 0u && (v.wf_ty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID)) != 0u && vk != WF_B1_V_FN_SYM;
        if (BUSTER_UNLIKELY(odd) && wf_operand_invalid_cold(fc->eng, v.wf_ty, WF_OPERAND_SCALAR, BUSTER_WF_VEC_CAST_ERROR))
        {
            out = wf_b1_emit_iconst(fc, WF_IR_TY_I1, 0u);
        }
        else if (vk == WF_B1_V_SSA_I1)
        {
            out = wf_b1_v_id(v);
        }
        else if (vk == WF_B1_V_IMM_I)
        {
            out = wf_b1_emit_iconst(fc, WF_IR_TY_I1, wf_b1_v_imm(v) != 0 ? 1u : 0u);
        }
        else if ((vk == WF_B1_V_IMM_F || vk == WF_B1_V_IMM_F80) && wf_b1_fp_imm_truth(fc, v, &fp_holds))
        {
            out = wf_b1_emit_iconst(fc, WF_IR_TY_I1, fp_holds ? 1u : 0u);
        }
        else
        {
            const uint32_t rv = wf_b1_materialize_rval(fc, v);
            if (wf_b1_ok(fc) && rv != BUSTER_WF_IR_VAL_NONE)
            {
                const uint8_t ty = wf_opt_ssa_val_ty(fc->ssa, rv);
                if (ty == WF_IR_TY_I1)
                {
                    out = rv;
                }
                else if (wf_ir_type_is_fp(ty))
                {
                    const uint32_t zf = wf_b1_emit_fconst(fc, ty, 0u);
                    out = wf_b1_emit_fcmp(fc, WF_IR_FCMP_UNE, rv, zf);
                }
                else if (wf_ir_type_is_int(ty) || ty == WF_IR_TY_PTR)
                {
                    const uint32_t zi = wf_b1_emit_iconst(fc, ty, 0u);
                    out = wf_b1_emit_icmp_name(fc, WF_IR_ICMP_NE, rv, zi);
                }
                else
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "non-scalar condition value");
                }
            }
        }
    }
    return out;
}

static inline WfB1Val wf_b1_make_rval(uint32_t id, uint32_t wf_ty, uint32_t opt_ty)
{
    WfB1Val v = { (uint64_t)id, wf_ty, (uint32_t)WF_B1_V_SSA | (opt_ty << 8) };
    return v;
}

static inline WfB1Val wf_b1_make_imm_i(int64_t imm, uint32_t wf_ty)
{
    WfB1Val v = { (uint64_t)imm, wf_ty, (uint32_t)WF_B1_V_IMM_I };
    return v;
}

static inline WfB1Val wf_b1_make_imm_f(uint64_t bits, uint32_t wf_ty)
{
    WfB1Val v = { bits, wf_ty, (uint32_t)WF_B1_V_IMM_F };
    return v;
}

static inline WfB1Val wf_b1_make_imm_f80(uint32_t pool_index, uint32_t wf_ty)
{
    WfB1Val v = { (uint64_t)pool_index, wf_ty, (uint32_t)WF_B1_V_IMM_F80 };
    return v;
}

// ---------------------------------------------------------------------------
// 7. Store & Assignment Primitives (Scalars, Bitfields, Aggregates, Atomics)
// ---------------------------------------------------------------------------

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_store_bf_cold(WfB1FnCtx* fc, WfB1Val lhs, WfB1Val rhs, uint32_t lty, uint16_t lmfl, uint32_t loty, uint32_t lalias)
{
    const uint32_t base_lty = wf_ty_strip_bitfield(lty);
    const uint8_t unit_ty = wf_b1_ir_ty_from_wfty(fc->eng, base_lty);
    const uint32_t ubits = wf_ir_type_bits(unit_ty);
    const uint16_t al = (uint16_t)wf_ir_type_bytes(unit_ty);
    const uint32_t ptr = wf_b1_addr_of(fc, lhs);
    const uint32_t rv = wf_b1_materialize_as(fc, rhs, base_lty);
    const uint16_t bfl = (uint16_t)(lmfl & BUSTER_WF_IR_F_VOLATILE);
    const uint32_t bw = wf_ty_bf_width(lty);
    const uint32_t bo = wf_ty_bf_off(lty);
    const uint64_t fmask = bw >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << bw) - 1u);
    uint32_t masked_rv;
    if (wf_ty_bf_is_narrow(lty))
    {
        masked_rv = wf_b1_emit_op2(fc, WF_IR_OP_AND, unit_ty, rv, wf_b1_emit_iconst(fc, unit_ty, fmask));
        wf_b1_store_narrow_bf_cold(fc, masked_rv, ptr, lty, bfl, lalias);
    }
    else
    {
        const uint32_t old_u = wf_b1_emit_checked(fc, WF_IR_OP_LOAD, unit_ty, bfl,
                                                  ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                  0u, lalias, wf_ir_meta_pack(al, 0u));
        const uint64_t clr_mask = ~(fmask << bo);
        const uint32_t cm_v = wf_b1_emit_iconst(fc, unit_ty, clr_mask);
        const uint32_t fm_v = wf_b1_emit_iconst(fc, unit_ty, fmask);
        const uint32_t kept = wf_b1_emit_op2(fc, WF_IR_OP_AND, unit_ty, old_u, cm_v);
        masked_rv = wf_b1_emit_op2(fc, WF_IR_OP_AND, unit_ty, rv, fm_v);
        uint32_t ins = masked_rv;
        if (bo != 0u)
        {
            const uint32_t sh = wf_b1_emit_iconst(fc, unit_ty, (uint64_t)bo);
            ins = wf_b1_emit_op2(fc, WF_IR_OP_SHL, unit_ty, ins, sh);
        }
        const uint32_t merged = wf_b1_emit_op2(fc, WF_IR_OP_OR, unit_ty, kept, ins);
        (void)wf_b1_emit_checked(fc, WF_IR_OP_STORE, WF_IR_TY_VOID, bfl,
                                 ptr, merged, BUSTER_WF_IR_VAL_NONE, 0u, lalias, wf_ir_meta_pack(al, 0u));
        if (bo + bw > ubits)
        {
            wf_b1_store_split_bf_cold(fc, masked_rv, ptr, lty, bfl, lalias);
        }
    }
    uint32_t ret_v = masked_rv;
    if (!wf_b1_wfty_is_unsigned(base_lty) && bw < ubits)
    {
        const uint32_t sh = wf_b1_emit_iconst(fc, unit_ty, (uint64_t)(ubits - bw));
        ret_v = wf_b1_emit_op2(fc, WF_IR_OP_SHL, unit_ty, ret_v, sh);
        ret_v = wf_b1_emit_op2(fc, WF_IR_OP_ASHR, unit_ty, ret_v, sh);
    }
    return wf_b1_make_rval(ret_v, lty, loty);
}

BUSTER_WF_OPT_B1_PROMO_OZ
static WfB1Val wf_b1_store_agg_ssa_cold(WfB1FnCtx* fc, WfB1Val lhs, WfB1Val rhs, uint32_t lty, uint16_t lmfl,
                                        uint32_t lalias)
{
    WfB1Val res = rhs;
    const uint32_t rv_id = wf_b1_v_id(rhs);
    const uint32_t sz = wf_type_byte_size(fc->eng, lty);
    const uint16_t al = wf_b1_copy_align(fc, lty);
    uint16_t vfl = (uint16_t)(lmfl & BUSTER_WF_IR_F_VOLATILE);
    if (vfl == 0u && wf_b1_struct_has_volatile_cold(fc, lty))
    {
        vfl = BUSTER_WF_IR_F_VOLATILE;
    }
    bool direct_done = false;
    if (vfl == 0u && wf_b1_v_kind(lhs) == WF_B1_V_ADDR &&
        fc->fn_desc->tok_count <= 96u && rv_id + 1u == fc->ssa->draft_count &&
        (fc->ssa->draft_inst[rv_id].op == WF_IR_OP_CALL || fc->ssa->draft_inst[rv_id].op == WF_IR_OP_CALL_IND) &&
        sz >= 1u && sz <= 16u)
    {
        uint32_t raw_cls = wf_sysv_struct_class(fc->eng, lty);
        if (raw_cls == WF_SYSV_DOUBLE1)
        {
            raw_cls = WF_SYSV_SSE;
        }
        if (raw_cls >= WF_SYSV_INT && raw_cls <= WF_SYSV_SSE_INT)
        {
            const uint8_t cls = (uint8_t)raw_cls;
            const bool has0 = wf_ir_abi_part(cls, 0u) != 0u;
            const bool has1 = wf_ir_abi_part(cls, 1u) != 0u;
            const uint8_t t0 = has0 ? wf_promo_abi_part_ty(cls, 0u, sz) : (uint8_t)WF_IR_TY_VOID;
            const uint8_t t1 = has1 ? wf_promo_abi_part_ty(cls, 1u, sz) : (uint8_t)WF_IR_TY_VOID;
            const uint32_t w0 = has0 ? wf_ir_type_bytes(t0) : 0u;
            const uint32_t w1 = has1 ? wf_ir_type_bytes(t1) : 0u;
            if (has0 && ((!has1 && w0 == sz) || (has1 && w0 == 8u && 8u + w1 == sz)))
            {
                const uint32_t r0 = wf_b1_emit_agg_get(fc, t0, rv_id, 0u);
                const uint32_t r1 = has1 ? wf_b1_emit_agg_get(fc, t1, rv_id, 8u) : BUSTER_WF_IR_VAL_NONE;
                const uint32_t dptr = wf_b1_addr_of(fc, lhs);
                if (wf_b1_ok(fc))
                {
                    const uint16_t al0 = al >= w0 ? (uint16_t)w0 : al;
                    (void)wf_b1_emit_store(fc, 0u, dptr, r0, lalias, wf_ir_meta_pack(al0, 0u));
                    if (has1 && wf_b1_ok(fc))
                    {
                        const uint16_t al1 = al >= w1 ? (uint16_t)w1 : al;
                        const uint32_t p1 = wf_b1_emit_ptradd_const(fc, dptr, 8);
                        (void)wf_b1_emit_store(fc, 0u, p1, r1, lalias, wf_ir_meta_pack(al1, 0u));
                    }
                    if (wf_b1_ok(fc))
                    {
                        fc->ssa->promo_flags |= BUSTER_WF_SSA_PF_HAS_AGG_OPS;
                        const uint32_t mk =
                            has1 ? wf_b1_emit_checked(fc, WF_IR_OP_AGG_MAKE2, WF_IR_TY_AGG, 0u, r0, r1,
                                                      BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(sz, 0u), 0u, 0u)
                                 : wf_b1_emit_checked(fc, WF_IR_OP_AGG_MAKE, WF_IR_TY_AGG, 0u, r0,
                                                      BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                      wf_ir_aux_pack(sz, 0u), 0u, 0u);
                        res = wf_b1_make_rval(mk, lty, 0u);
                        direct_done = true;
                    }
                }
            }
        }
    }
    if (!direct_done && sz != 0u && wf_b1_ok(fc)) // an empty structure has no byte of its own: the next member's is there
    {
        const uint32_t dptr = wf_b1_addr_of(fc, lhs);
        (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID,
                                 vfl,
                                 dptr, rv_id, BUSTER_WF_IR_VAL_NONE,
                                 wf_b1_copy_size(fc, lty), lalias, wf_ir_meta_pack(al, 0u));
        res = rhs;
    }
    return res;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_store_agg_cold(WfB1FnCtx* fc, WfB1Val lhs, WfB1Val rhs, uint32_t lty, uint16_t lmfl, uint32_t lalias)
{
    WfB1Val res = rhs;
    (void)(wf_b1_refuse_type(fc, lty) || wf_b1_refuse_type(fc, rhs.wf_ty)); // two complex types convert, and the copy wouldn't
    if (BUSTER_UNLIKELY(wf_b1_is_void(rhs.wf_ty)))
    {
        (void)wf_cast_invalid_cold(fc->eng, rhs.wf_ty, wf_ty_scalar(2u, false));
    }
    else if (!wf_b1_wfty_is_agg_val(fc->eng, wf_ty_strip_atomic(rhs.wf_ty)))
    {
        wf_b1_invalid(fc->eng, "a struct or union assigned from something else");
    }
    else if (wf_ty_is_incomplete(fc->eng, lty) || wf_ty_is_incomplete(fc->eng, rhs.wf_ty))
    {
        wf_b1_error(fc->eng, BUSTER_WF_INCOMPLETE_VALUE);
    }
    if (wf_b1_ok(fc) &&
        ((wf_b1_v_kind(lhs) == WF_B1_V_VAR && fc->ssa->vars[wf_b1_v_id(lhs)].is_stack_homed == 2u) ||
         (wf_b1_v_kind(rhs) == WF_B1_V_VAR && fc->ssa->vars[wf_b1_v_id(rhs)].is_stack_homed == 2u)))
    {
        res = wf_b1_store_agg_split_cold(fc, lhs, rhs, lty, lmfl, lalias);
    }
    else if (wf_b1_v_kind(rhs) == WF_B1_V_SSA && wf_opt_ssa_val_ty(fc->ssa, wf_b1_v_id(rhs)) == WF_IR_TY_AGG)
    {
        res = wf_b1_store_agg_ssa_cold(fc, lhs, rhs, lty, lmfl, lalias);
    }
    else
    {
        const uint32_t sz = wf_type_byte_size(fc->eng, lty);
        if (sz != 0u)
        {
            const uint16_t al = wf_b1_copy_align(fc, lty);
            const uint32_t dptr = wf_b1_addr_of(fc, lhs);
            const uint32_t sptr = wf_b1_addr_of(fc, rhs);
            const uint32_t sz_v = wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)sz);
            uint16_t vfl = (uint16_t)((lmfl | wf_b1_v_access(rhs)) & BUSTER_WF_IR_F_VOLATILE);
            if (vfl == 0u && wf_b1_struct_has_volatile_cold(fc, lty))
            {
                vfl = BUSTER_WF_IR_F_VOLATILE;
            }
            (void)wf_b1_emit_checked(fc, WF_IR_OP_MEMCPY, WF_IR_TY_VOID,
                                     vfl,
                                     dptr, sptr, sz_v, wf_ir_aux_pack(0u, wf_ir_aux_hi(wf_b1_copy_size(fc, lty))), lalias, wf_ir_meta_pack(al, 0u));
            res = lhs;
        }
    }
    return res;
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_store_atomic_cold(WfB1FnCtx* fc, uint8_t l_irty, uint16_t lmfl, uint32_t ptr, uint32_t rv,
                                    uint32_t lalias, uint16_t al)
{
    const uint8_t as = wf_b1_atomic_ty(l_irty);
    if (as != WF_IR_TY_VOID)
    {
        const uint32_t word = as != l_irty ? wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, as, rv) : rv;
        (void)wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_STORE, WF_IR_TY_VOID, lmfl, ptr, word, BUSTER_WF_IR_VAL_NONE, 0u,
                                 lalias, wf_ir_meta_pack(al, 0u));
    }
    else
    {
        (void)wf_b1_emit_store(fc, (uint16_t)(lmfl & BUSTER_WF_IR_F_VOLATILE), ptr, rv, lalias, wf_ir_meta_pack(al, 0u));
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_store_to_lval_slow_cold(WfB1FnCtx* fc, WfB1Val lhs, WfB1Val rhs)
{
    WfB1Val res = rhs;
    if (BUSTER_LIKELY(wf_b1_ok(fc)))
    {
        const uint32_t lty = lhs.wf_ty;
        const uint8_t lk = wf_b1_v_kind(lhs);
        const uint16_t lmfl = wf_b1_v_access(lhs);
        const uint32_t loty = wf_b1_v_opt_ty(lhs);
        const uint32_t lalias = wf_b1_v_alias(fc, lhs);
        if (BUSTER_UNLIKELY(wf_b1_is_atomic_memory(fc->eng, lty)))
        {
            (void)wf_b1_refuse_type(fc, lty);
        }
        if (BUSTER_UNLIKELY(lk == WF_B1_V_FN_SYM))
        {
            wf_b1_invalid(fc->eng, "an assignment to a function");
        }
        else if (BUSTER_UNLIKELY((lty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT) &&
                 wf_record_value_invalid_cold(fc->eng, wf_ty_strip_bitfield(rhs.wf_ty), lty) && !wf_ty_is_complex(fc->eng, lty))
        {
            wf_b1_invalid(fc->eng, wf_b1_is_void(rhs.wf_ty) ? BUSTER_WF_VOID_VALUE : BUSTER_WF_WRONG_VALUE);
        }
        else if (BUSTER_UNLIKELY(lty == wf_ty_void()))
        {
            wf_b1_invalid(fc->eng, "an assignment to an expression of type 'void'");
        }
        else
        {
            (void)wf_b1_convert_invalid(fc, rhs, lty);
        }
        if (BUSTER_UNLIKELY(lk == WF_B1_V_BF_ADDR || lk == WF_B1_V_BF_SYM || lk == WF_B1_V_BF_VAR))
        {
            res = wf_b1_store_bf_cold(fc, lhs, rhs, lty, lmfl, loty, lalias);
        }
        else if (BUSTER_UNLIKELY(wf_b1_wfty_is_agg_val(fc->eng, lty)))
        {
            res = wf_b1_store_agg_cold(fc, lhs, rhs, lty, lmfl, lalias);
        }
        else
        {
            const uint32_t rv = wf_b1_materialize_as(fc, rhs, lty);
            if (BUSTER_LIKELY(wf_b1_ok(fc) && rv != BUSTER_WF_IR_VAL_NONE))
            {
                const uint8_t mo = wf_ir_get_mo(lmfl);
                if (lk == WF_B1_V_VAR && wf_b1_v_disp(lhs) == 0 && mo == WF_IR_MO_NONE)
                {
                    if (!wf_opt_ssa_write_var(fc->ssa, wf_b1_v_id(lhs), rv,
                                              (uint16_t)(lmfl & BUSTER_WF_IR_F_VOLATILE), lalias))
                    {
                        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA var write capacity exceeded");
                    }
                }
                else
                {
                    const uint8_t l_irty = wf_b1_ir_ty_from_wfty(fc->eng, lty);
                    const uint32_t ptr = lk == WF_B1_V_ADDR
                                             ? wf_b1_emit_ptradd_const(fc, wf_b1_v_id(lhs), (int64_t)wf_b1_v_disp(lhs))
                                             : wf_b1_addr_of(fc, lhs);
                    const uint16_t al = (uint16_t)wf_ir_type_bytes(l_irty);
                    if (BUSTER_LIKELY(mo == WF_IR_MO_NONE))
                    {
                        (void)wf_b1_emit_store(fc, (uint16_t)(lmfl & BUSTER_WF_IR_F_VOLATILE), ptr, rv, lalias,
                                               wf_ir_meta_pack(al, 0u));
                    }
                    else
                    {
                        wf_b1_store_atomic_cold(fc, l_irty, lmfl, ptr, rv, lalias, al);
                    }
                }
                res = wf_b1_make_rval(rv, lty, loty);
            }
        }
    }
    return res;
}

// Leaf fast path for scalar int/ptr stores to V_VAR or V_ADDR (0 non-tail calls, tail-calls slow path on rare cases).
BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_b1_store_to_lval(WfB1FnCtx* fc, WfB1Val lhs, WfB1Val rhs)
{
    WfB1Val res = wf_b1_v_none();
    bool fast_ok = false;
    const uint32_t lty = lhs.wf_ty;
    const uint8_t lk = wf_b1_v_kind(lhs);
    const bool l_is_int = (lty & ~UINT32_C(7)) == 0u;
    const bool l_is_ptr = (lty & BUSTER_WF_TY_PTR_MASK) != 0u && (lty & BUSTER_WF_TY_ARRAY) == 0u;
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && wf_b1_v_mfl(lhs) == 0u && (l_is_int || l_is_ptr) &&
                      (lk == WF_B1_V_VAR || lk == WF_B1_V_ADDR)))
    {
        WfOptSsaBuilder* const ssa = fc->ssa;
        const uint32_t dc0 = ssa->draft_count;
        const uint32_t lid = wf_b1_v_id(lhs);
        const bool lhs_ready = lk == WF_B1_V_VAR
                                   ? (wf_b1_v_disp(lhs) == 0 && lid < ssa->var_count &&
                                      ssa->vars[lid].is_stack_homed == 0u &&
                                      (ssa->vars[lid].last_write_epoch == ssa->cur_bb_epoch ||
                                       ssa->write_count < ssa->write_cap))
                                   : (ssa->cur_bb_contig && dc0 + 5u <= ssa->draft_cap &&
                                      wf_opt_ssa_val_ty(ssa, lid) == WF_IR_TY_PTR);
        if (BUSTER_LIKELY(lhs_ready))
        {
            const uint8_t rk = wf_b1_v_kind(rhs);
            uint32_t rv = BUSTER_WF_IR_VAL_NONE;
            if (rk == WF_B1_V_SSA && wf_b1_same_ir_wty(rhs.wf_ty, lty) && !wf_convert_differs(lty, rhs.wf_ty) && wf_b1_v_id(rhs) < dc0)
            {
                rv = wf_b1_v_id(rhs);
            }
            else if (rk == WF_B1_V_IMM_I && ((rhs.wf_ty & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)) == 0u || (l_is_ptr && wf_ty_is_void_pointer(rhs.wf_ty))) &&
                     ssa->cur_bb_contig && dc0 + 5u <= ssa->draft_cap)
            {
                if (l_is_int)
                {
                    const uint32_t dbits = UINT32_C(8) << (lty & 3u);
                    const uint64_t dval = (lty & BUSTER_WF_TY_UNSIGNED) != 0u
                                              ? _bzhi_u64(rhs.u, dbits)
                                              : (uint64_t)wf_b1_sext(rhs.u, dbits);
                    ssa->draft_inst[dc0] = (WfOptInst){ WF_IR_OP_ICONST, (uint8_t)(WF_IR_TY_I8 + (lty & 3u)), 0u,
                                                        BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                        BUSTER_WF_IR_VAL_NONE };
                    ssa->draft_aux[dc0] = (WfOptInstAux){ dval, 0u, 0u };
                    ssa->draft_count = dc0 + 1u;
                    rv = dc0;
                }
                else if (rhs.u == 0u)
                {
                    ssa->draft_inst[dc0] = (WfOptInst){ WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                                        BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                    ssa->draft_aux[dc0] = (WfOptInstAux){ 0u, 0u, 0u };
                    ssa->draft_inst[dc0 + 1u] = (WfOptInst){ WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, 0u, dc0,
                                                             BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                    ssa->draft_aux[dc0 + 1u] = (WfOptInstAux){ 0u, 0u, 0u };
                    ssa->draft_count = dc0 + 2u;
                    rv = dc0 + 1u;
                }
            }
            if (BUSTER_LIKELY(rv != BUSTER_WF_IR_VAL_NONE))
            {
                if (lk == WF_B1_V_VAR)
                {
                    WfOptSsaVar* const v = &ssa->vars[lid];
                    const uint32_t ep = ssa->cur_bb_epoch;
                    if (v->last_write_epoch == ep)
                    {
                        ssa->writes[v->last_write_ev].val_inst = rv;
                        v->last_def_val = rv;
                        v->cur_bb_val = rv;
                    }
                    else
                    {
                        const uint32_t bb = ssa->cur_bb;
                        const uint32_t rec_idx = ssa->write_count;
                        ssa->write_count = rec_idx + 1u;
                        WfOptSsaWriteRec* const wr = &ssa->writes[rec_idx];
                        wr->bb = bb;
                        wr->var_id = lid;
                        wr->val_inst = rv;
                        wr->next_in_bb = ssa->bb_write_head[bb];
                        ssa->bb_write_head[bb] = rec_idx;
                        const uint8_t dcnt = v->def_count;
                        v->def_count = dcnt < 2u ? (uint8_t)(dcnt + 1u) : 2u;
                        v->last_def_bb = bb;
                        v->last_def_val = rv;
                        v->cur_bb_gen = ep;
                        v->cur_bb_val = rv;
                        v->last_write_epoch = ep;
                        v->last_write_ev = rec_idx;
                    }
                }
                else
                {
                    const uint32_t dc = ssa->draft_count;
                    const int32_t disp = wf_b1_v_disp(lhs);
                    const uint32_t lalias = wf_b1_v_alias(fc, lhs);
                    const uint16_t al = l_is_ptr ? 8u : (uint16_t)(UINT32_C(1) << (lty & 3u));
                    const uint32_t meta = wf_ir_meta_pack(al, 0u);
                    const uint32_t has_d = (uint32_t)(disp != 0);
                    uint32_t dm = 0u - has_d;
                    __asm__("" : "+r"(dm));
                    ssa->draft_inst[dc] = (WfOptInst){ WF_IR_OP_ICONST, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE,
                                                       BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE };
                    ssa->draft_aux[dc] = (WfOptInstAux){ (uint64_t)(int64_t)disp, 0u, 0u };
                    ssa->draft_inst[dc + 1u] = (WfOptInst){ WF_IR_OP_PTRADD, WF_IR_TY_PTR, 0u, lid, dc,
                                                            BUSTER_WF_IR_VAL_NONE };
                    ssa->draft_aux[dc + 1u] = (WfOptInstAux){ 0u, 0u, 0u };
                    const uint32_t ptr = ((dc + 1u) & dm) | (lid & ~dm);
                    const uint32_t cur = dc + (has_d << 1);
                    ssa->draft_inst[cur] = (WfOptInst){ WF_IR_OP_STORE, WF_IR_TY_VOID, 0u, ptr, rv,
                                                        BUSTER_WF_IR_VAL_NONE };
                    ssa->draft_aux[cur] = (WfOptInstAux){ 0u, lalias, meta };
                    ssa->draft_count = cur + 1u;
                }
                res = wf_b1_make_rval(rv, lty, wf_b1_v_opt_ty(lhs));
                fast_ok = true;
            }
        }
    }
    if (BUSTER_UNLIKELY(!fast_ok))
    {
        res = wf_b1_store_to_lval_slow_cold(fc, lhs, rhs);
    }
    return res;
}

// ---------------------------------------------------------------------------
// 8. Binary, Unary, Assign, Member, Index & Inc/Dec Primitives
// ---------------------------------------------------------------------------

// The bytes that a pointer of type PTY moves by.
BUSTER_WF_COLD
static uint32_t wf_b1_step_size(WfB1FnCtx* fc, uint32_t pty)
{
    WfStep step = {
        .bytes = wf_type_pointee_size(fc->eng, pty),
    };
    // Only a struct, a union or an array of one can be incomplete, or have no bytes.
    if ((step.bytes <= 1u || (pty & BUSTER_WF_TY_STRUCT) != 0u) && !wf_type_step(fc->eng, pty, &step))
    {
        wf_b1_error(fc->eng, wf_no_step_reason(pty));
    }
    return step.bytes;
}

// A bit-field's value as an operand: integer promotion goes by its width, not by its declared type (C17 6.3.1.1p2).
BUSTER_WF_COLD
static WfB1Val wf_b1_promote_field_cold(WfB1FnCtx* fc, WfB1Val v)
{
    const uint32_t ty = wf_ty_promote_bitfield(v.wf_ty);
    const uint32_t id = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, v), wf_ty_strip_bitfield(v.wf_ty), ty);
    return wf_b1_make_rval(id, ty, wf_b1_v_opt_ty(v));
}

static inline __attribute__((always_inline)) WfB1Val wf_b1_promote_field(WfB1FnCtx* fc, WfB1Val v)
{
    return BUSTER_UNLIKELY(wf_ty_is_bitfield(v.wf_ty)) ? wf_b1_promote_field_cold(fc, v) : v;
}

// The type of a pointer to the function V names.
BUSTER_WF_COLD
static uint32_t wf_b1_fn_ptr_type(WfB1FnCtx* fc, WfB1Val v)
{
    const uint32_t id = wf_b1_v_fn_ident(v);
    const bool bound = id != 0u && id <= fc->eng->ident_count && wf_bind_sym_kind(fc->eng->binds[id]) == WF_SYM_FUNC;
    return bound ? wf_ty_fnptr_fn_bind_cold(fc->eng, id, fc->eng->binds[id])
                 : wf_ty_fnptr_sig_cold(fc->eng, wf_ty_strip_bitfield(v.wf_ty & ~BUSTER_WF_B1_TY_FUNCTION_NAME), 0u);
}

static WfB1Val wf_b1_vec_binop(WfB1FnCtx* fc, uint8_t tok, WfB1Val lhs, WfB1Val rhs);
static WfB1Val wf_b1_vec_unary(WfB1FnCtx* fc, uint8_t tok, WfB1Val v);
static WfB1Val wf_b1_vec_cast(WfB1FnCtx* fc, WfB1Val src, uint32_t dst_wty, uint32_t dst_opt_ty);
static WfB1Val wf_b1_vec_index(WfB1FnCtx* fc, WfB1Val base, WfB1Val idx);

// V as an operand: a bit-field is promoted, and a function's name has the type of a pointer to it.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_operand_cold(WfB1FnCtx* fc, WfB1Val v)
{
    v = wf_b1_promote_field(fc, v);
    v.wf_ty = wf_b1_v_kind(v) == WF_B1_V_FN_SYM ? wf_b1_fn_ptr_type(fc, v) : v.wf_ty;
    return v;
}

// A pointer and an integer: `p + i`, `i + p`, `p - i`.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_emit_step(WfB1FnCtx* fc, WfB1Val pointer, WfB1Val index, uint32_t pty, bool back)
{
    const uint32_t size = wf_b1_step_size(fc, pty); // 0 for an empty structure
    const uint32_t ity = index.wf_ty;
    const bool uns = wf_b1_wfty_is_unsigned(ity);
    uint32_t moved;
    if (wf_b1_v_kind(index) == WF_B1_V_IMM_I)
    {
        const int64_t imm = wf_b1_v_imm(index);
        const int64_t count = uns && wf_ty_size_log2(ity) < 3u ? (int64_t)(uint64_t)(uint32_t)imm : imm;
        const uint64_t ucount = (uint64_t)count;
        const int64_t step = (int64_t)((back ? 0u - ucount : ucount) * (uint64_t)size);
        const uint8_t pk = wf_b1_v_kind(pointer);
        const bool direct_arr =
            (pointer.wf_ty & BUSTER_WF_TY_ARRAY) != 0u &&
            (pk == WF_B1_V_ADDR || pk == WF_B1_V_SYM ||
             (pk == WF_B1_V_VAR && wf_b1_v_id(pointer) < fc->ssa->var_count &&
              fc->ssa->vars[wf_b1_v_id(pointer)].is_stack_homed == 1u));
        if (direct_arr)
        {
            moved = wf_b1_addr_of_off(fc, pointer, step);
        }
        else
        {
            const uint32_t p = wf_b1_materialize_rval(fc, pointer);
            moved = wf_b1_emit_ptradd_const(fc, p, step);
        }
    }
    else
    {
        const uint32_t p = wf_b1_materialize_rval(fc, pointer);
        moved = wf_op_step(fc, p, wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, index), ity, wf_ty_scalar(3u, uns)), size, back);
    }
    return wf_b1_make_rval(moved, pty, wf_b1_v_opt_ty(pointer));
}

BUSTER_WF_OPT_B1_WARM
static WfB1Val wf_b1_emit_binop_warm(WfB1FnCtx* fc, uint8_t tok, WfB1Val lhs, WfB1Val rhs)
{
    WfB1Val res = wf_b1_v_none();
    const uint32_t flags = lhs.wf_ty | rhs.wf_ty; // or of what a pointer points to
    if (BUSTER_UNLIKELY((flags & (BUSTER_WF_TY_BITFIELD | BUSTER_WF_B1_TY_FUNCTION_NAME)) != 0u))
    {
        lhs = wf_b1_operand_cold(fc, lhs);
        rhs = wf_b1_operand_cold(fc, rhs);
    }
    const bool refused = (flags & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_STRUCT)) != 0u && (wf_b1_refuse_type(fc, lhs.wf_ty) || wf_b1_refuse_type(fc, rhs.wf_ty));
    if (wf_b1_ok(fc) && !refused)
    {
        const uint32_t lty = (lhs.wf_ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(fc->eng, lhs.wf_ty) : lhs.wf_ty;
        const uint32_t rty = (rhs.wf_ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(fc->eng, rhs.wf_ty) : rhs.wf_ty;
        const WfArith a = wf_arith(fc->eng, tok, lty, rty);
        if (a.how == WF_ARITH_SCALAR)
        {
            const bool right_first = (rty & BUSTER_WF_TY_PTR_MASK) != 0u && (lty & BUSTER_WF_TY_PTR_MASK) == 0u; // the pointer, as in `0 == p`
            uint32_t r = right_first ? wf_b1_materialize_as(fc, rhs, a.in) : BUSTER_WF_IR_VAL_NONE;
            const uint32_t l = wf_b1_materialize_as(fc, lhs, a.in);
            r = right_first ? r : wf_b1_materialize_as(fc, rhs, a.in);
            const uint32_t id = wf_op_binary_cold(fc, tok, wf_b1_kind(fc->eng, a.in), l, r);
            res = wf_op_compares(tok) ? wf_b1_make_cmp_i1(id) : wf_b1_make_rval(id, a.out, 0u);
        }
        else if (a.how == WF_ARITH_STEP)
        {
            const bool left = (lty & BUSTER_WF_TY_PTR_MASK) != 0u;
            res = wf_b1_emit_step(fc, left ? lhs : rhs, left ? rhs : lhs, a.in, tok == WF_TOK_MINUS);
        }
        else if (a.how == WF_ARITH_DISTANCE)
        {
            wf_check_distance(fc->eng, lty, rty);
            const uint32_t l = wf_b1_materialize_rval(fc, lhs);
            const uint32_t r = wf_b1_materialize_rval(fc, rhs);
            const uint32_t size = wf_b1_step_size(fc, a.in);
            res = wf_b1_make_rval(wf_op_distance(fc, l, r, size == 0u ? 1u : size), a.out, 0u);
        }
        else if (a.how == WF_ARITH_VECTOR)
        {
            res = wf_b1_vec_binop(fc, tok, lhs, rhs);
        }
        else
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "operands that C has no such operator for");
        }
    }
    return res;
}

// Whether TY is a plain integer or a pointer to an object, and no array.
static inline bool wf_b1_is_plain(uint32_t ty)
{
    return (ty & ~UINT32_C(7)) == 0u ||
           ((ty & BUSTER_WF_TY_PTR_MASK) != 0u && (ty & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_BITFIELD | BUSTER_WF_B1_TY_FUNCTION_NAME)) == 0u);
}

// `lhs TOK rhs` for an operator from `|` to `%`.
BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_b1_emit_binop(WfB1FnCtx* fc, uint8_t tok, WfB1Val lhs, WfB1Val rhs)
{
    WfB1Val res;
    const uint32_t lty = lhs.wf_ty;
    const uint32_t rty = rhs.wf_ty;
    const bool pointer = wf_op_compares(tok) && (lty & BUSTER_WF_TY_PTR_MASK) != 0u && wf_b1_is_plain(lty) && wf_b1_is_plain(rty);
    if (BUSTER_LIKELY(((lty | rty) & ~UINT32_C(7)) == 0u || pointer))
    {
        const uint32_t ty = pointer ? lty : wf_arith_plain(tok, lty, rty);
        const uint32_t l = wf_b1_materialize_as(fc, lhs, ty);
        const uint32_t r = wf_b1_materialize_as(fc, rhs, ty);
        const WfOpKind kind = { .ir_ty = pointer ? WF_IR_TY_PTR : (uint8_t)(WF_IR_TY_I8 + (ty & 3u)), .is_unsigned = pointer || (ty & BUSTER_WF_TY_UNSIGNED) != 0u };
        const uint32_t id = wf_op_binary(fc, tok, kind, l, r);
        res = wf_op_compares(tok) ? wf_b1_make_cmp_i1(id) : wf_b1_make_rval(id, ty, 0u);
    }
    else
    {
        res = wf_b1_emit_binop_warm(fc, tok, lhs, rhs);
    }
    return res;
}

// `p += n` or, with BACK, `p -= n` of an atomic pointer at the place LHS, for an integer N of up to 64 bits: one atomic addition to
// its 64 bits, as clang and gcc have it for __atomic_fetch_add. The value is the new pointer, or the old one for a postfix operator.
BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_step_atomic_pointer(WfB1FnCtx* fc, WfB1Val lhs, WfB1Val index, bool back, bool is_post)
{
    WfB1Val res = wf_b1_v_none();
    const uint32_t plain = wf_ty_unatomic(fc->eng, lhs.wf_ty);
    const uint32_t size = wf_b1_step_size(fc, plain); // 0 for an empty structure
    index = wf_b1_promote_field(fc, index);
    if (wf_arith(fc->eng, back ? WF_TOK_MINUS : WF_TOK_PLUS, plain, index.wf_ty).how != WF_ARITH_STEP)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "operands that C has no such operator for");
    }
    if (wf_b1_ok(fc))
    {
        const uint64_t factor = back ? 0u - (uint64_t)size : (uint64_t)size;
        const uint32_t bytes = wf_b1_v_kind(index) == WF_B1_V_IMM_I
                                   ? wf_b1_emit_iconst(fc, WF_IR_TY_I64, wf_b1_imm_as(index.u, index.wf_ty) * factor)
                                   : wf_b1_emit_op2(fc, WF_IR_OP_MUL, WF_IR_TY_I64, wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, index), index.wf_ty, wf_ty_scalar(3u, wf_b1_wfty_is_unsigned(index.wf_ty))),
                                                    wf_b1_emit_iconst(fc, WF_IR_TY_I64, factor));
        const uint32_t old = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, WF_IR_TY_I64, wf_b1_v_access(lhs), wf_b1_addr_of(fc, lhs), bytes, BUSTER_WF_IR_VAL_NONE,
                                                wf_ir_aux_pack(WF_IR_RMW_ADD, 0u), wf_b1_v_alias(fc, lhs), wf_ir_meta_pack(8u, 0u));
        const uint32_t value = is_post ? old : wf_b1_emit_op2(fc, WF_IR_OP_ADD, WF_IR_TY_I64, old, bytes);
        res = wf_b1_make_rval(wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, value), plain, wf_b1_v_opt_ty(lhs));
    }
    return res;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_emit_assign(WfB1FnCtx* fc, uint8_t tok_op, WfB1Val lhs, WfB1Val rhs)
{
    WfB1Val res = wf_b1_v_none();
    if (BUSTER_UNLIKELY(wf_b1_v_kind(lhs) == WF_B1_V_FN_SYM))
    {
        wf_b1_invalid(fc->eng, "an assignment to a function");
    }
    if (wf_b1_ok(fc))
    {
        if (tok_op == WF_TOK_ASSIGN)
        {
            res = wf_b1_store_to_lval(fc, lhs, rhs);
        }
        else
        {
            const uint8_t lk = wf_b1_v_kind(lhs);
            const uint16_t lmfl = wf_b1_v_access(lhs);
            const uint32_t loty = wf_b1_v_opt_ty(lhs);
            WfB1Val stable_lhs = lhs;
            if (lk == WF_B1_V_ADDR || lk == WF_B1_V_SYM)
            {
                const uint32_t p = wf_b1_addr_of(fc, lhs);
                stable_lhs = wf_b1_v_make_addr(WF_B1_V_ADDR, p, 0, lhs.wf_ty, loty, lmfl);
            }
            else if (lk == WF_B1_V_BF_ADDR || lk == WF_B1_V_BF_SYM)
            {
                const uint32_t p = wf_b1_addr_of(fc, lhs);
                stable_lhs = wf_b1_v_make_addr(WF_B1_V_BF_ADDR, p, 0, lhs.wf_ty, loty, lmfl);
            }
            const uint8_t bin_op = wf_arith_of_assign[tok_op - WF_TOK_ADD_ASSIGN];
            const uint8_t mo = wf_ir_get_mo(lmfl);
            const uint8_t l_irty = wf_b1_ir_ty_from_wfty(fc->eng, stable_lhs.wf_ty);
            const uint32_t rhs_wty = wf_ty_strip_bitfield(rhs.wf_ty);
            if (BUSTER_UNLIKELY((rhs_wty & BUSTER_WF_TY_STRUCT) != 0u) && wf_ty_is_vector(fc->eng, rhs_wty) && !wf_ty_is_vector(fc->eng, stable_lhs.wf_ty))
            {
                wf_b1_invalid(fc->eng, "a compound assignment of a vector to a scalar");
            }
            const bool pointer = mo != WF_IR_MO_NONE && l_irty == WF_IR_TY_PTR && (bin_op == WF_TOK_PLUS || bin_op == WF_TOK_MINUS);
            const bool rhs_atomic_integer = wf_b1_v_kind(rhs) != WF_B1_V_FN_SYM && (rhs_wty & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT |
                                                        BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID | BUSTER_WF_TY_I128)) == 0u;
            if (mo != WF_IR_MO_NONE && !rhs_atomic_integer)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR,
                             "atomic compound assignment with a floating-point or wider-than-64-bit operand is not supported");
            }
            else if (mo != WF_IR_MO_NONE &&
                (bin_op == WF_TOK_PLUS || bin_op == WF_TOK_MINUS || bin_op == WF_TOK_AMP ||
                 bin_op == WF_TOK_BITOR || bin_op == WF_TOK_BITXOR) &&
                (l_irty == WF_IR_TY_I8 || l_irty == WF_IR_TY_I16 || l_irty == WF_IR_TY_I32 || l_irty == WF_IR_TY_I64) &&
                (!wf_ty_is_bool(stable_lhs.wf_ty) || bin_op == WF_TOK_BITOR) && // the others' results aren't 0 or 1 (#6186)
                !wf_ty_is_bitfield(stable_lhs.wf_ty))
            {
                const uint32_t ptr = wf_b1_addr_of(fc, stable_lhs);
                uint32_t rv = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, rhs), rhs.wf_ty, stable_lhs.wf_ty);
                const uint8_t rmw_sub = bin_op == WF_TOK_PLUS ? WF_IR_RMW_ADD
                                        : (bin_op == WF_TOK_MINUS ? WF_IR_RMW_SUB
                                           : (bin_op == WF_TOK_AMP ? WF_IR_RMW_AND
                                              : (bin_op == WF_TOK_BITOR ? WF_IR_RMW_OR : WF_IR_RMW_XOR)));
                const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, l_irty, lmfl,
                                                          ptr, rv, BUSTER_WF_IR_VAL_NONE,
                                                          wf_ir_aux_pack(rmw_sub, 0u), wf_b1_v_alias(fc, stable_lhs),
                                                          wf_ir_meta_pack((uint16_t)wf_ir_type_bytes(l_irty), 0u));
                const uint8_t post_op = bin_op == WF_TOK_PLUS ? WF_IR_OP_ADD
                                        : (bin_op == WF_TOK_MINUS ? WF_IR_OP_SUB
                                           : (bin_op == WF_TOK_AMP ? WF_IR_OP_AND
                                              : (bin_op == WF_TOK_BITOR ? WF_IR_OP_OR : WF_IR_OP_XOR)));
                const uint32_t new_v = wf_b1_emit_checked(fc, post_op, l_irty, 0u, old_v, rv, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                res = wf_b1_make_rval(new_v, stable_lhs.wf_ty, loty);
            }
            else if (pointer)
            {
                res = wf_b1_step_atomic_pointer(fc, stable_lhs, rhs, bin_op == WF_TOK_MINUS, false);
            }
            else if (mo != WF_IR_MO_NONE)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "an atomic compound assignment that needs a compare-exchange loop");
            }
            else
            {
                // A vector in memory is read there, piece by piece.
                const bool in_memory = l_irty == WF_IR_TY_AGG && wf_ty_is_vector(fc->eng, stable_lhs.wf_ty);
                const WfB1Val cur_r = in_memory ? stable_lhs : wf_b1_make_rval(wf_b1_materialize_rval(fc, stable_lhs), stable_lhs.wf_ty, loty);
                const WfB1Val computed = wf_b1_emit_binop(fc, bin_op, cur_r, rhs);
                res = wf_b1_store_to_lval(fc, stable_lhs, computed);
            }
        }
    }
    return res;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_emit_incdec(WfB1FnCtx* fc, WfB1Val lhs, bool is_inc, bool is_post)
{
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc))
    {
        const uint8_t lk = wf_b1_v_kind(lhs);
        const uint16_t lmfl = wf_b1_v_access(lhs);
        const uint32_t loty = wf_b1_v_opt_ty(lhs);
        WfB1Val stable_lhs = lhs;
        if (lk == WF_B1_V_ADDR || lk == WF_B1_V_SYM)
        {
            const uint32_t p = wf_b1_addr_of(fc, lhs);
            stable_lhs = wf_b1_v_make_addr(WF_B1_V_ADDR, p, 0, lhs.wf_ty, loty, lmfl);
        }
        else if (lk == WF_B1_V_BF_ADDR || lk == WF_B1_V_BF_SYM)
        {
            const uint32_t p = wf_b1_addr_of(fc, lhs);
            stable_lhs = wf_b1_v_make_addr(WF_B1_V_BF_ADDR, p, 0, lhs.wf_ty, loty, lmfl);
        }
        const WfB1Val one_v = wf_b1_make_imm_i(1, wf_ty_scalar(2u, false));
        if (wf_ty_is_atomic_pointer(stable_lhs.wf_ty))
        {
            res = wf_b1_step_atomic_pointer(fc, stable_lhs, one_v, !is_inc, is_post);
        }
        else if (wf_ir_get_mo(lmfl) != WF_IR_MO_NONE)
        {
            // One atomic addition, whose new value gives the old one back.
            res = wf_b1_emit_assign(fc, is_inc ? WF_TOK_ADD_ASSIGN : WF_TOK_SUB_ASSIGN, stable_lhs, one_v);
            if (is_post && wf_b1_ok(fc))
            {
                const uint32_t ty = stable_lhs.wf_ty;
                const WfB1Val old_v = wf_b1_emit_binop(fc, is_inc ? WF_TOK_MINUS : WF_TOK_PLUS, res, one_v);
                res = wf_b1_make_rval(wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, old_v), old_v.wf_ty, ty), ty, loty);
            }
        }
        else
        {
            const uint32_t old_id = wf_b1_materialize_rval(fc, stable_lhs);
            const WfB1Val old_v = wf_b1_make_rval(old_id, stable_lhs.wf_ty, loty);
            const WfB1Val next_v = wf_b1_emit_binop(fc, is_inc ? WF_TOK_PLUS : WF_TOK_MINUS, old_v, one_v);
            const WfB1Val stored = wf_b1_store_to_lval(fc, stable_lhs, next_v);
            // The old value of a bit-field isn't a bit-field: it has the declared type, as in clang.
            res = is_post ? wf_b1_make_rval(old_id, wf_ty_strip_bitfield(stable_lhs.wf_ty), loty) : stored;
        }
    }
    return res;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_emit_unary_other_cold(WfB1FnCtx* fc, uint8_t tok_op, WfB1Val rhs, uint32_t rty)
{
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_fn_name_invalid(fc->eng, rhs))
    {
        // An error.
    }
    else if (tok_op == WF_TOK_INC || tok_op == WF_TOK_DEC)
    {
        res = wf_b1_emit_incdec(fc, rhs, tok_op == WF_TOK_INC, false);
    }
    else if (tok_op == WF_TOK_PLUS)
    {
        if (wf_ty_is_float(rty) || wf_ty_is_ldouble(rty) || wf_ty_is_i128(rty) || wf_ty_size_log2(rty) >= 2u)
        {
            res = wf_b1_make_rval(wf_b1_materialize_rval(fc, rhs), rty, 0u);
        }
        else
        {
            const uint32_t pty = wf_ty_scalar(2u, false);
            const uint32_t v = wf_b1_materialize_as(fc, rhs, pty);
            res = wf_b1_make_rval(v, pty, 0u);
        }
    }
    else if (tok_op == WF_TOK_MINUS)
    {
        if (wf_ty_is_float(rty) || wf_ty_is_ldouble(rty))
        {
            const uint8_t fty = wf_b1_ir_ty_from_wfty(fc->eng, rty);
            const uint32_t rv = wf_b1_materialize_rval(fc, rhs);
            WfReal a;
            WfRealFormat fa = WF_REAL_F64;
            const uint32_t nv = wf_b1_const_fp(fc->ssa, rv, &a, &fa)
                                    ? wf_b1_emit_fconst_real(fc, fty, wf_real_negate(fa, a))
                                    : wf_b1_emit_checked(fc, WF_IR_OP_FNEG, fty, fc->fp_flags, rv, BUSTER_WF_IR_VAL_NONE,
                                                         BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            res = wf_b1_make_rval(nv, rty, 0u);
        }
        else
        {
            const uint32_t pty = (!wf_ty_is_i128(rty) && wf_ty_size_log2(rty) < 2u) ? wf_ty_scalar(2u, false) : rty;
            const uint8_t ity = wf_b1_ir_ty_from_wfty(fc->eng, pty);
            const uint32_t rv = wf_b1_materialize_as(fc, rhs, pty);
            const uint32_t nv = wf_b1_emit_int(fc, WF_IR_OP_NEG, ity, fc->int_flags, rv, BUSTER_WF_IR_VAL_NONE);
            res = wf_b1_make_rval(nv, pty, 0u);
        }
    }
    else if (tok_op == WF_TOK_BITNOT)
    {
        const uint32_t pty = (!wf_ty_is_i128(rty) && wf_ty_size_log2(rty) < 2u) ? wf_ty_scalar(2u, false) : rty;
        const uint8_t ity = wf_b1_ir_ty_from_wfty(fc->eng, pty);
        const uint32_t rv = wf_b1_materialize_as(fc, rhs, pty);
        const uint32_t nv = wf_b1_emit_op1(fc, WF_IR_OP_NOT, ity, rv);
        res = wf_b1_make_rval(nv, pty, 0u);
    }
    else
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "unsupported unary operator");
    }
    return res;
}

BUSTER_WF_OPT_B1_SCAL_OZ
static void wf_b1_note_alloca_deref_cold(WfB1FnCtx* fc, uint32_t ptr, uint32_t src_wty, uint32_t dst_wty)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    if ((src_wty & BUSTER_WF_TY_PTR_MASK) != 0u && !wf_ty_is_void_pointer(dst_wty))
    {
        if ((ptr & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG)
        {
            const uint32_t r = ptr & ~BUSTER_WF_IR_SSA_READ_TAG;
            if (r < ssa->ssa_read_count)
            {
                const WfOptSsaVar* const sv = &ssa->vars[ssa->ssa_read_var[r]];
                if (sv->is_stack_homed == 0u && sv->def_count == 1u)
                {
                    ptr = sv->last_def_val;
                }
            }
        }
        if (ptr < ssa->draft_count)
        {
            const WfOptInst pin = ssa->draft_inst[ptr];
            uint32_t base_aid = BUSTER_WF_IR_VAL_NONE;
            uint64_t base_off = 0u;
            if (pin.op == WF_IR_OP_ALLOCA)
            {
                const uint32_t asz = wf_ir_aux_lo(ssa->draft_aux[ptr].imm_u64);
                if (ptr == ssa->late_alloca_id || (asz >= 1u && asz <= 16u && (asz & (asz - 1u)) == 0u))
                {
                    base_aid = ptr;
                }
            }
            else if (pin.op == WF_IR_OP_PTRADD && pin.op0 == ssa->late_alloca_id &&
                     pin.op1 < ssa->draft_count && ssa->draft_inst[pin.op1].op == WF_IR_OP_ICONST)
            {
                base_aid = pin.op0;
                base_off = ssa->draft_aux[pin.op1].imm_u64;
            }
            if (base_aid != BUSTER_WF_IR_VAL_NONE)
            {
                const uint32_t dty = wf_ty_deref_ext(fc->eng, dst_wty);
                if (!wf_b1_wfty_is_agg_val(fc->eng, dty))
                {
                    const uint8_t d_irty = wf_b1_ir_ty_from_wfty(fc->eng, dty);
                    const uint32_t dsz = wf_ir_type_bytes(d_irty);
                    if (dsz != 0u && dsz <= 8u)
                    {
                        if (base_aid == ssa->late_alloca_id)
                        {
                            const uint32_t v = wf_opt_ssa_find_late_vid(ssa, base_off);
                            if (v < ssa->var_count)
                            {
                                WfOptSsaVar* const sv = &ssa->vars[v];
                                if ((sv->read_flags & BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL) != 0u &&
                                    wf_ir_type_bytes(sv->ir_ty) == dsz)
                                {
                                    sv->read_flags =
                                        (uint8_t)((sv->read_flags & ~BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL) |
                                                  BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL |
                                                  BUSTER_WF_SSA_VAR_REARMED_SMALL);
                                    ssa->unaddressed_small_scalars += 1u;
                                    ssa->addr_taken_small_scalars -= 1u;
                                }
                            }
                        }
                        else if (ssa->addr_scal_count != 0u)
                        {
                            const bool use_list = ssa->addr_scal_count <= 64u;
                            const uint32_t nscan = use_list ? (uint32_t)ssa->addr_scal_count : ssa->var_count;
                            uint32_t rem = ssa->addr_taken_small_scalars;
                            for (uint32_t k = 0u; k < nscan && rem != 0u; k += 1u)
                            {
                                const uint32_t v = use_list ? (uint32_t)ssa->addr_scal_vids[k] : k;
                                WfOptSsaVar* const sv = &ssa->vars[v];
                                if ((sv->read_flags & BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL) != 0u)
                                {
                                    if (sv->alloca_inst == base_aid && (uint64_t)sv->alloca_off == base_off)
                                    {
                                        if (wf_ir_type_bytes(sv->ir_ty) == dsz)
                                        {
                                            sv->read_flags =
                                                (uint8_t)((sv->read_flags & ~BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL) |
                                                          BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL |
                                                          BUSTER_WF_SSA_VAR_REARMED_SMALL);
                                            ssa->unaddressed_small_scalars += 1u;
                                            ssa->addr_taken_small_scalars -= 1u;
                                            if (use_list)
                                            {
                                                ssa->addr_scal_count -= 1u;
                                                ssa->addr_scal_vids[k] = ssa->addr_scal_vids[ssa->addr_scal_count];
                                            }
                                            if (ssa->small_scal_count < 128u && v <= UINT16_MAX)
                                            {
                                                ssa->small_scal_vids[ssa->small_scal_count++] = (uint16_t)v;
                                            }
                                            else
                                            {
                                                ssa->small_scal_count = 129u;
                                            }
                                        }
                                        break;
                                    }
                                    rem -= 1u;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

BUSTER_WF_OPT_B1_SCAL_OZ
static void wf_b1_clear_unaddressed_scalar_cold(WfB1FnCtx* fc, WfB1Val rhs)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint8_t rk = wf_b1_v_kind(rhs);
    uint32_t hit_v = UINT32_MAX;
    uint32_t hit_slot = UINT32_MAX;
    bool hit_is_late = false;
    if (rk == WF_B1_V_ADDR)
    {
        const uint32_t aid = wf_b1_v_id(rhs);
        if (aid == ssa->late_alloca_id)
        {
            const uint32_t v = wf_opt_ssa_find_late_vid(ssa, (uint64_t)(uint32_t)wf_b1_v_disp(rhs));
            if (v < ssa->var_count && (ssa->vars[v].read_flags & BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) != 0u)
            {
                hit_v = v;
                hit_is_late = true;
            }
        }
        else if (ssa->small_scal_count != 0u && aid < ssa->draft_count && ssa->draft_inst[aid].op == WF_IR_OP_ALLOCA)
        {
            const uint32_t asz = wf_ir_aux_lo(ssa->draft_aux[aid].imm_u64);
            if (asz >= 1u && asz <= 16u && (asz & (asz - 1u)) == 0u)
            {
                const uint32_t disp = (uint32_t)wf_b1_v_disp(rhs);
                const bool use_list = ssa->small_scal_count <= 128u;
                const uint32_t nscan = use_list ? (uint32_t)ssa->small_scal_count : ssa->var_count;
                uint32_t rem = ssa->unaddressed_small_scalars;
                for (uint32_t k = nscan; k > 0u && rem != 0u; k -= 1u)
                {
                    const uint32_t v = use_list ? (uint32_t)ssa->small_scal_vids[k - 1u] : (k - 1u);
                    const WfOptSsaVar* const sv = &ssa->vars[v];
                    if ((sv->read_flags & BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) != 0u)
                    {
                        if (sv->alloca_inst == aid && sv->alloca_off == disp)
                        {
                            hit_v = v;
                            hit_slot = use_list ? (k - 1u) : UINT32_MAX;
                            break;
                        }
                        rem -= 1u;
                    }
                }
            }
        }
    }
    else if (rk == WF_B1_V_VAR)
    {
        const uint32_t vid = wf_b1_v_id(rhs);
        if (vid < ssa->var_count && (ssa->vars[vid].read_flags & BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) != 0u)
        {
            hit_v = vid;
            hit_is_late = ssa->vars[vid].alloca_inst == ssa->late_alloca_id;
            if (!hit_is_late && ssa->small_scal_count <= 128u)
            {
                for (uint32_t k = ssa->small_scal_count; k > 0u; k -= 1u)
                {
                    if ((uint32_t)ssa->small_scal_vids[k - 1u] == vid)
                    {
                        hit_slot = k - 1u;
                        break;
                    }
                }
            }
        }
    }
    if (hit_v != UINT32_MAX)
    {
        const bool track_rearm = fc->fn_desc->tok_count <= 512u;
        ssa->vars[hit_v].read_flags =
            (uint8_t)((ssa->vars[hit_v].read_flags & ~BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) |
                      (track_rearm ? BUSTER_WF_SSA_VAR_ADDR_TAKEN_SMALL : 0u));
        ssa->unaddressed_small_scalars -= 1u;
        if (track_rearm)
        {
            ssa->addr_taken_small_scalars += 1u;
        }
        if (!hit_is_late)
        {
            if (ssa->unaddressed_small_scalars == 0u)
            {
                ssa->small_scal_count = 0u;
            }
            else if (hit_slot != UINT32_MAX && ssa->small_scal_count <= 128u)
            {
                ssa->small_scal_count -= 1u;
                ssa->small_scal_vids[hit_slot] = ssa->small_scal_vids[ssa->small_scal_count];
            }
            if (track_rearm)
            {
                if (ssa->addr_scal_count < 64u && hit_v <= UINT16_MAX)
                {
                    ssa->addr_scal_vids[ssa->addr_scal_count++] = (uint16_t)hit_v;
                }
                else
                {
                    ssa->addr_scal_count = 65u;
                }
            }
        }
    }
}

// The optimizer's type of a pointer to the function type FUNCTION if a call of it returns a pointer to something volatile or atomic, or else 0.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_fn_ptr_opt_type(WfOptCtx* opt, uint32_t function)
{
    uint32_t type = 0u;
    if (function < opt->type_count && opt->types[function].kind == WF_OPT_TY_FUNC)
    {
        const uint32_t sig = opt->types[function].target;
        const uint32_t result = sig != 0u && sig < opt->fn_sig_count ? opt->fn_sigs[sig].ret_ty : 0u;
        type = result < opt->type_count && (opt->types[result].meta_flags & 1u) != 0u ? wf_opt_make_ptr(opt, function, 0u, 0u, 0u) : 0u;
    }
    return type;
}

// The optimizer's type of the address of V. It matters only for what is volatile or atomic there, and is 0 otherwise. A member of a
// volatile structure has the mark on its place alone.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_address_opt_type(WfB1FnCtx* fc, WfB1Val v)
{
    WfOptCtx* const opt = fc->opt;
    const uint32_t own = wf_b1_v_opt_ty(v);
    const uint32_t name = wf_b1_v_kind(v) == WF_B1_V_FN_SYM ? wf_b1_v_fn_ident(v) : 0u;
    const bool is_volatile = (wf_b1_v_mfl(v) & BUSTER_WF_IR_F_VOLATILE) != 0u;
    uint32_t type = 0u;
    if (opt == NULL)
    {
        // Nothing keeps types.
    }
    else if (name != 0u)
    {
        wf_opt_ensure_ident_meta(fc->eng, name);
        type = name < opt->ident_meta_cap ? wf_b1_fn_ptr_opt_type(opt, opt->ident_meta[name].opt_ty) : 0u;
    }
    else if (own < opt->type_count && (is_volatile || (opt->types[own].meta_flags & 1u) != 0u))
    {
        const uint32_t target = own != 0u ? own : wf_opt_type_from_wftype(fc->eng, opt, wf_ty_strip_bitfield(v.wf_ty));
        type = wf_opt_make_ptr(opt, wf_opt_add_quals(opt, target, is_volatile ? BUSTER_WF_OPT_Q_VOLATILE : 0u, BUSTER_WF_OPT_TF_MAY_ALIAS, 0u), 0u, 0u, 0u);
    }
    return type;
}

// Whether the type T is a pointer to a function, and not one to such a pointer.
static inline bool wf_b1_points_to_function(uint32_t t)
{
    return wf_ty_is_fnptr(t) && (t & 3u) == 3u && (t & BUSTER_WF_TY_PTR_MASK) == (UINT32_C(1) << BUSTER_WF_TY_PTR_SHIFT);
}

// Unary `&` or `*` on a function name: keep `(&f)` lazy for always_inline functions so `(&f)(x)` inlines directly
// without emitting SYMADDR or forcing an out-of-line copy, clear the mark on `*`, and refuse `&(&f)` (#6151).
BUSTER_WF_COLD_END
static WfB1Val wf_b1_fn_sym_unary_cold(WfB1FnCtx* fc, uint8_t tok_op, WfB1Val rhs)
{
    WfB1Val res = rhs;
    if (tok_op == WF_TOK_STAR)
    {
        res.meta &= ~BUSTER_WF_B1_FN_ADDR_TAKEN;
    }
    else if ((rhs.meta & BUSTER_WF_B1_FN_ADDR_TAKEN) != 0u)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "cannot take address of non-lvalue");
        res = wf_b1_v_none();
    }
    else if ((fc->eng->binds[wf_b1_v_fn_ident(rhs)] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u)
    {
        res.meta |= BUSTER_WF_B1_FN_ADDR_TAKEN;
    }
    else
    {
        const uint32_t ptr = wf_b1_addr_of(fc, rhs);
        res = wf_b1_make_rval(ptr, wf_b1_fn_ptr_type(fc, rhs), wf_b1_address_opt_type(fc, rhs));
    }
    return res;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_emit_unary(WfB1FnCtx* fc, uint8_t tok_op, WfB1Val rhs)
{
    WfB1Val res = wf_b1_v_none();
    const bool steps = tok_op == WF_TOK_INC || tok_op == WF_TOK_DEC;
    rhs = steps ? rhs : wf_b1_promote_field(fc, rhs);
    rhs = steps || tok_op == WF_TOK_AMP ? rhs : wf_b1_plain_pointer(fc->eng, rhs);
    if (wf_b1_ok(fc))
    {
        const uint32_t rty = wf_ty_strip_bitfield(rhs.wf_ty);
        const uint8_t rk = wf_b1_v_kind(rhs);
        const bool plain = (rty & ~UINT32_C(7)) == 0u && tok_op != WF_TOK_STAR;
        if (BUSTER_UNLIKELY(!plain && rk != WF_B1_V_FN_SYM) && wf_unary_invalid_cold(fc->eng, tok_op, rty))
        {
            res = wf_b1_make_imm_i(0, wf_ty_scalar(2u, false));
        }
        else if (tok_op == WF_TOK_AMP)
        {
            if (BUSTER_UNLIKELY(rk == WF_B1_V_FN_SYM))
            {
                res = wf_b1_fn_sym_unary_cold(fc, WF_TOK_AMP, rhs);
            }
            else
            {
                if (BUSTER_UNLIKELY(fc->ssa->unaddressed_small_scalars != 0u &&
                                    ((rk == WF_B1_V_VAR && wf_b1_v_id(rhs) < fc->ssa->var_count &&
                                      (fc->ssa->vars[wf_b1_v_id(rhs)].read_flags & BUSTER_WF_SSA_VAR_UNADDRESSED_SMALL) != 0u) ||
                                     (rk == WF_B1_V_ADDR &&
                                      (wf_b1_v_id(rhs) == fc->ssa->late_alloca_id ||
                                       (fc->ssa->small_scal_count != 0u && wf_b1_v_id(rhs) < fc->ssa->draft_count &&
                                        fc->ssa->draft_inst[wf_b1_v_id(rhs)].op == WF_IR_OP_ALLOCA &&
                                        wf_ir_aux_lo(fc->ssa->draft_aux[wf_b1_v_id(rhs)].imm_u64) <= 16u))))))
                {
                    wf_b1_clear_unaddressed_scalar_cold(fc, rhs);
                }
                const uint32_t ptr = wf_b1_addr_of(fc, rhs);
                const uint32_t pty = (rty & BUSTER_WF_TY_ARRAY) != 0u
                                         ? ((rty & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR)
                                         : wf_ty_pointer_to(fc->eng, rty);
                res = wf_b1_make_rval(ptr, pty, wf_b1_address_opt_type(fc, rhs));
            }
        }
        else if (tok_op == WF_TOK_STAR && rk == WF_B1_V_FN_SYM)
        {
            res = wf_b1_fn_sym_unary_cold(fc, WF_TOK_STAR, rhs);
        }
        else if (tok_op == WF_TOK_STAR)
        {
            const uint32_t decayed = (rty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(fc->eng, rty) : rty;
            const uint32_t ptr = wf_b1_materialize_rval(fc, rhs);
            const uint32_t roty = wf_b1_v_opt_ty(rhs);
            if (wf_b1_points_to_function(decayed))
            {
                uint32_t fn_oty = roty;
                if (fc->opt != NULL && roty != 0u && roty < fc->opt->type_count &&
                    fc->opt->types[roty].kind == WF_OPT_TY_ARRAY)
                {
                    fn_oty = fc->opt->types[roty].target;
                }
                res = wf_b1_make_rval(ptr, decayed, fn_oty);
            }
            else
            {
                // The word of a `void *` doesn't say what it points to (#6157).
                const uint32_t dty = wf_ty_is_void_pointer(decayed) ? wf_ty_void() : wf_ty_deref_ext(fc->eng, decayed);
                const uint32_t d_opt = wf_b1_opt_deref_ty(fc->opt, roty);
                const uint16_t dmfl = wf_b1_opt_mfl_fast(fc->opt, d_opt);
                res = wf_b1_v_make_addr(WF_B1_V_ADDR, ptr, 0, dty, d_opt, dmfl);
            }
        }
        else if (BUSTER_UNLIKELY((rty & BUSTER_WF_TY_STRUCT) != 0u) && tok_op != WF_TOK_INC && tok_op != WF_TOK_DEC &&
                 wf_ty_is_vector(fc->eng, rty))
        {
            res = wf_b1_vec_unary(fc, tok_op, rhs);
        }
        else if (tok_op == WF_TOK_LNOT)
        {
            uint64_t bit = 0u;
            bool fp_holds = false;
            if (rk == WF_B1_V_SSA_I1 && wf_b1_const_int(fc->ssa, wf_b1_v_id(rhs), &bit))
            {
                res = wf_b1_make_imm_i(bit == 0u ? 1 : 0, wf_ty_scalar(2u, false));
            }
            else if (rk == WF_B1_V_SSA_I1)
            {
                res = wf_b1_make_cmp_i1(wf_b1_not_bit(fc, wf_b1_v_id(rhs), fc->ssa->draft_count));
            }
            else if (rk == WF_B1_V_IMM_I)
            {
                res = wf_b1_make_imm_i(wf_b1_v_imm(rhs) == 0 ? 1 : 0, wf_ty_scalar(2u, false));
            }
            else if ((rk == WF_B1_V_IMM_F || rk == WF_B1_V_IMM_F80) && wf_b1_fp_imm_truth(fc, rhs, &fp_holds))
            {
                res = wf_b1_make_imm_i(fp_holds ? 0 : 1, wf_ty_scalar(2u, false));
            }
            else
            {
                const uint32_t rv = wf_b1_materialize_rval(fc, rhs);
                if (wf_b1_ok(fc) && rv != BUSTER_WF_IR_VAL_NONE)
                {
                    const uint8_t rirty = wf_opt_ssa_val_ty(fc->ssa, rv);
                    if (wf_ir_type_is_int(rirty) || rirty == WF_IR_TY_PTR)
                    {
                        const uint32_t zi = wf_b1_emit_iconst(fc, rirty, 0u);
                        const bool name = rirty == WF_IR_TY_PTR && rv < fc->ssa->draft_count && fc->ssa->draft_inst[rv].op == WF_IR_OP_SYMADDR;
                        res = wf_b1_make_cmp_i1(BUSTER_UNLIKELY(name) ? wf_b1_emit_icmp_name(fc, WF_IR_ICMP_EQ, rv, zi) : wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, rv, zi));
                    }
                    else
                    {
                        const uint32_t c_i1 = wf_b1_to_cond_i1(fc, wf_b1_make_rval(rv, rty, 0u));
                        res = wf_b1_make_cmp_i1(wf_b1_not_bit(fc, c_i1, fc->ssa->draft_count));
                    }
                }
            }
        }
        else
        {
            res = wf_b1_emit_unary_other_cold(fc, tok_op, rhs, rty);
        }
    }
    return res;
}

static WfB1Val wf_b1_emit_cast(WfB1FnCtx* fc, WfB1Val src, uint32_t dst_wty, uint32_t dst_opt_ty)
{
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc))
    {
        // Vectors of some sizes are aggregates to B1, too.
        const bool to_record = BUSTER_UNLIKELY(wf_b1_wfty_is_agg_val(fc->eng, dst_wty)) && !wf_ty_is_vector(fc->eng, dst_wty);
        if (!to_record && BUSTER_UNLIKELY(((dst_wty | src.wf_ty) & BUSTER_WF_TY_STRUCT) != 0u) &&
                 (wf_ty_is_vector(fc->eng, dst_wty) || wf_ty_is_vector(fc->eng, wf_ty_strip_bitfield(src.wf_ty))))
        {
            // A function's name has its result's type, and is a pointer.
            const bool invalid = wf_b1_v_kind(src) == WF_B1_V_FN_SYM && wf_b1_cast_invalid(fc, src, dst_wty);
            res = invalid ? res : wf_b1_vec_cast(fc, src, dst_wty, dst_opt_ty);
        }
        else if (to_record && !wf_ty_is_complex(fc->eng, dst_wty) && wf_struct_cast_invalid_cold(fc->eng, wf_ty_strip_bitfield(src.wf_ty), dst_wty))
        {
            // An error.
        }
        else if (to_record && (wf_b1_v_kind(src) == WF_B1_V_FN_SYM || !wf_b1_wfty_is_agg_val(fc->eng, src.wf_ty) ||
                               ((src.wf_ty ^ dst_wty) & BUSTER_WF_TY_SID_MASK) != 0u))
        {
            // GNU C's cast to a union, or a mistake (#6241). -O0's code gives a member the value.
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "a cast of another type to a struct or union");
        }
        else if (to_record)
        {
            const uint32_t soty = wf_b1_v_opt_ty(src);
            const bool keep_split = soty != 0u && soty == fc->mc->split_opt_ty &&
                                    (dst_opt_ty == 0u || fc->opt == NULL || (fc->opt->types[dst_opt_ty].meta_flags & 1u) == 0u);
            res = src;
            res.wf_ty = dst_wty;
            res.meta = (res.meta & 0xFFu) | ((keep_split ? soty : dst_opt_ty) << 8);
        }
        else if (!wf_b1_cast_invalid(fc, src, dst_wty))
        {
            const uint32_t sv = wf_b1_materialize_rval(fc, src);
            const uint32_t cv = wf_b1_convert_id(fc, sv, src.wf_ty, dst_wty);
            if (BUSTER_UNLIKELY(fc->ssa->addr_taken_small_scalars != 0u && ((dst_wty & BUSTER_WF_TY_PTR_MASK) != 0u) &&
                                ((src.wf_ty & BUSTER_WF_TY_PTR_MASK) != 0u) && !wf_ty_is_void_pointer(dst_wty) &&
                                (cv < fc->ssa->draft_count
                                     ? (fc->ssa->draft_inst[cv].op == WF_IR_OP_ALLOCA ||
                                        (fc->ssa->draft_inst[cv].op == WF_IR_OP_PTRADD &&
                                         fc->ssa->draft_inst[cv].op0 == fc->ssa->late_alloca_id))
                                     : ((cv & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG))))
            {
                wf_b1_note_alloca_deref_cold(fc, cv, src.wf_ty, dst_wty);
            }
            res = wf_b1_make_rval(cv, dst_wty, dst_opt_ty);
        }
    }
    return res;
}

// The optimizer's type of member FIELD_ID, for fields without one in field_meta at the cached index: in a struct whose body was
// read lazily or twice, in an anonymous/nested struct, or in a local struct. Synthesizes and caches volatile opt_ty from WfTypeCode.
BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_member_field_opt_ty_cold(WfB1FnCtx* fc, uint32_t sid, uint32_t field_id, uint32_t cached_fi)
{
    uint32_t f_opt_ty = 0u;
    uint32_t hit_fi = cached_fi;
    WfEngine* const eng = fc->eng;
    if (hit_fi != 0u && hit_fi <= eng->struct_field_count && eng->struct_fields[hit_fi].field_id == field_id &&
        fc->opt != NULL && hit_fi < fc->opt->field_meta_cap)
    {
        f_opt_ty = fc->opt->field_meta[hit_fi].opt_ty;
    }
    if (f_opt_ty == 0u)
    {
        for (uint32_t fi = eng->structs[sid].first_field; fi != 0u; fi = eng->struct_fields[fi].next_field)
        {
            if (eng->struct_fields[fi].field_id == field_id)
            {
                hit_fi = fi;
                if (fc->opt != NULL && fi < fc->opt->field_meta_cap)
                {
                    f_opt_ty = fc->opt->field_meta[fi].opt_ty;
                }
                break;
            }
        }
    }
    if (f_opt_ty == 0u && fc->opt != NULL && hit_fi != 0u && hit_fi <= eng->struct_field_count)
    {
        const WfStructField* const sf = &eng->struct_fields[hit_fi];
        const WfTypeCode fcode = (WfTypeCode)(sf->bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT);
        if (fcode != 0u)
        {
            f_opt_ty = wf_opt_volatile_type_cold(eng, fc->opt, wf_type_make(sf->field_type, fcode));
            if (f_opt_ty != 0u && hit_fi < fc->opt->field_meta_cap)
            {
                wf_opt_touch_field(fc->opt, hit_fi);
                fc->opt->field_meta[hit_fi].opt_ty = f_opt_ty;
            }
        }
    }
    return f_opt_ty;
}

// Scans a lazy struct's fields once after parsing so plain structs return to the hot fast path.
BUSTER_WF_OPT_B1_COLD_OZ
static uint8_t wf_b1_scan_struct_opt_meta_cold(WfB1FnCtx* fc, uint32_t sid)
{
    WfEngine* const eng = fc->eng;
    WfOptCtx* const opt = fc->opt;
    uint8_t marks = fc->mc->struct_has_opt_meta[sid];
    if ((eng->structs[sid].complete & 1u) != 0u)
    {
        marks &= (uint8_t)~WF_B1_STRUCT_UNCHECKED;
        for (uint32_t fi = eng->structs[sid].first_field; fi != 0u; fi = eng->struct_fields[fi].next_field)
        {
            bool has_meta = false;
            if (opt != NULL && fi < opt->field_meta_cap)
            {
                const uint32_t oty = opt->field_meta[fi].opt_ty;
                if (oty != 0u && oty < opt->type_count && (opt->types[oty].meta_flags & 1u) != 0u)
                {
                    has_meta = true;
                }
            }
            if (!has_meta)
            {
                const WfStructField* const sf = &eng->struct_fields[fi];
                const WfTypeCode fcode = (WfTypeCode)(sf->bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT);
                if (BUSTER_UNLIKELY(fcode != 0u) && wf_type_has_volatile_cold(eng, wf_type_make(sf->field_type, fcode)))
                {
                    has_meta = true;
                }
            }
            if (has_meta)
            {
                marks |= WF_B1_STRUCT_OPT_TYPES;
                break;
            }
        }
        fc->mc->struct_has_opt_meta[sid] = marks;
    }
    return marks;
}

// The optimizer's type of the field with number FI, or 0.
static inline uint32_t wf_b1_field_opt_ty(const WfOptCtx* opt, uint32_t fi)
{
    return fi < opt->field_meta_cap ? opt->field_meta[fi].opt_ty : 0u;
}

BUSTER_WF_OPT_B1_PROMO_OZ
static bool wf_b1_member_agg_rval_extract_cold(WfB1FnCtx* fc, uint32_t bty, uint32_t bid, uint32_t ssz,
                                               uint32_t byte_off, uint32_t fty, uint32_t f_opt_ty, uint16_t f_mfl,
                                               bool is_bf, WfB1Val* out_res)
{
    bool extracted = false;
    WfOptSsaBuilder* const ssa = fc->ssa;
    if (!is_bf && (f_mfl & BUSTER_WF_IR_F_VOLATILE) == 0u && (fty & BUSTER_WF_TY_ARRAY) == 0u &&
        !wf_b1_is_atomic(fty) && !wf_ty_is_vector(fc->eng, fty) && !wf_ty_is_complex(fc->eng, fty) &&
        bid < ssa->draft_count)
    {
        const uint8_t f_ir = wf_b1_ir_ty_from_wfty(fc->eng, fty);
        const bool scalar_leaf = (f_ir >= WF_IR_TY_I8 && f_ir <= WF_IR_TY_I64) || f_ir == WF_IR_TY_PTR ||
                                 f_ir == WF_IR_TY_F32 || f_ir == WF_IR_TY_F64;
        if (scalar_leaf)
        {
            const uint32_t fsz = wf_ir_type_bytes(f_ir);
            const WfOptInst din = ssa->draft_inst[bid];
            if (din.op == WF_IR_OP_AGG_MAKE)
            {
                const uint32_t off0 = wf_ir_aux_hi(ssa->draft_aux[bid].imm_u64);
                if (wf_b1_val_safe_for_fold(ssa, din.op0) && (off0 == 0u || off0 == 8u))
                {
                    const uint8_t t0 = wf_opt_ssa_val_ty(ssa, din.op0);
                    const uint32_t b0 = wf_ir_type_bytes(t0);
                    if (byte_off >= off0 && byte_off + fsz <= off0 + b0)
                    {
                        const uint32_t val =
                            wf_b1_extract_part_bits_cold(fc, din.op0, t0, byte_off - off0, f_ir);
                        *out_res = wf_b1_make_rval(val, fty, f_opt_ty);
                        extracted = true;
                    }
                }
            }
            else if (din.op == WF_IR_OP_AGG_MAKE2)
            {
                const uint32_t part = byte_off >= 8u ? 1u : 0u;
                const uint32_t rel = byte_off - part * 8u;
                const uint32_t raw = part == 0u ? din.op0 : din.op1;
                if (wf_b1_val_safe_for_fold(ssa, raw))
                {
                    const uint8_t rt = wf_opt_ssa_val_ty(ssa, raw);
                    if (rel + fsz <= wf_ir_type_bytes(rt))
                    {
                        const uint32_t val = wf_b1_extract_part_bits_cold(fc, raw, rt, rel, f_ir);
                        *out_res = wf_b1_make_rval(val, fty, f_opt_ty);
                        extracted = true;
                    }
                }
            }
            else if (bid + 1u == ssa->draft_count && (din.op == WF_IR_OP_CALL || din.op == WF_IR_OP_CALL_IND))
            {
                uint32_t raw_cls = wf_sysv_struct_class(fc->eng, bty);
                if (raw_cls == WF_SYSV_DOUBLE1)
                {
                    raw_cls = WF_SYSV_SSE;
                }
                if (raw_cls >= WF_SYSV_INT && raw_cls <= WF_SYSV_PAD_SSE && ssz <= 16u)
                {
                    const uint8_t cls = (uint8_t)raw_cls;
                    const uint32_t part = byte_off >= 8u ? 1u : 0u;
                    const uint32_t part_base = part * 8u;
                    const uint32_t part_lim = part == 0u ? (ssz < 8u ? ssz : 8u) : ssz;
                    if (wf_ir_abi_part(cls, part) != 0u && byte_off >= part_base && byte_off + fsz <= part_lim)
                    {
                        const uint8_t part_ty = wf_promo_abi_part_ty(cls, part, ssz);
                        const uint32_t raw = wf_b1_emit_agg_get(fc, part_ty, bid, part_base);
                        const uint32_t val =
                            wf_b1_extract_part_bits_cold(fc, raw, part_ty, byte_off - part_base, f_ir);
                        *out_res = wf_b1_make_rval(val, fty, f_opt_ty);
                        extracted = true;
                    }
                }
            }
        }
    }
    return extracted;
}

BUSTER_WF_OPT_B1_PROMO_OZ
static WfB1Val wf_b1_member_agg_rval_cold(WfB1FnCtx* fc, uint32_t bty, uint32_t bid, uint32_t byte_off, uint32_t fty,
                                          uint32_t f_opt_ty, uint16_t f_mfl, bool is_bf)
{
    WfB1Val res = wf_b1_v_none();
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t ssz = wf_type_byte_size(fc->eng, bty);
    if (!wf_b1_member_agg_rval_extract_cold(fc, bty, bid, ssz, byte_off, fty, f_opt_ty, f_mfl, is_bf, &res))
    {
        const uint16_t sal = (uint16_t)wf_b1_pow2_align(wf_type_align(fc->eng, bty));
        const uint32_t tmp = wf_opt_ssa_emit_stack(ssa, ssz == 0u ? 1u : ssz, sal);
        if (tmp == BUSTER_WF_IR_VAL_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "temp alloca capacity exceeded");
        }
        else
        {
            (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u, tmp, bid, BUSTER_WF_IR_VAL_NONE,
                                     wf_b1_copy_size(fc, bty), 0u, wf_ir_meta_pack(sal, 0u));
            res = wf_b1_v_make_addr(is_bf ? WF_B1_V_BF_ADDR : WF_B1_V_ADDR, tmp, (int32_t)byte_off, fty, f_opt_ty,
                                    f_mfl);
        }
    }
    return res;
}

BUSTER_WF_OPT_B1_WARM
static WfVal wf_b1_member_lookup_l2_warm(WfEngine* eng, uint32_t fkey)
{
    WfVal result = 0u;
    bool found = false;
    const uint32_t sid = fkey >> 19;
    if (BUSTER_LIKELY(sid != 0u && sid <= eng->struct_count &&
                      (eng->structs[sid].overlap_flags & BUSTER_WF_STRUCT_MEMBERS_INDEXED) != 0u))
    {
        const __m128i vfk = _mm_set1_epi32((int)fkey);
        const uint32_t h = fkey * UINT32_C(0x9e3779b1);
        const uint32_t idx = h >> eng->memb_rshift;
        const WfMemberSet* const set = eng->members + idx;
        const __m128i keys = _mm_load_si128((const __m128i*)set->full_key);
        const uint32_t eq = (uint32_t)_mm_cmpeq_epi32_mask(keys, vfk);
        if (BUSTER_LIKELY(eq != 0u))
        {
            const uint32_t w = (uint32_t)__builtin_ctz(eq);
            result = wf_val_pack(0u, BUSTER_WF_VAL_LVAL, set->field_type[w], (int32_t)set->byte_off[w]);
            wf_member_l1_put(eng, h, fkey, result, set->field_idx[w]);
            found = true;
        }
    }
    if (BUSTER_UNLIKELY(!found))
    {
        result = wf_member_lookup_l2(eng, fkey);
    }
    return result;
}

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1Val wf_b1_emit_member_slow_cold(WfB1FnCtx* fc, WfB1Val base, bool is_arrow, uint32_t field_id)
{
    WfB1Val res = wf_b1_v_none();
    base = wf_b1_plain_pointer(fc->eng, base);
    uint32_t bty = wf_ty_strip_bitfield(base.wf_ty);
    if (BUSTER_UNLIKELY(is_arrow && (bty & BUSTER_WF_TY_ARRAY) != 0u))
    {
        bty = wf_ty_decay_array(fc->eng, bty);
    }
    const uint32_t sid = (bty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    const bool invalid = wf_b1_fn_name_invalid(fc->eng, base) || (wf_b1_ok(fc) && wf_member_base_invalid_cold(fc->eng, bty, is_arrow));
    if (BUSTER_LIKELY(wf_b1_ok(fc) && !invalid && sid <= fc->eng->struct_count))
    {
        const uint32_t fkey = ((sid & 0x1fffu) << 19) | (field_id & 0x7ffffu);
        const WfMemberCache* const mc1 =
            fc->eng->member_l1 + ((fkey * UINT32_C(0x9e3779b1)) >> fc->eng->member_l1_shift);
        uint8_t marks = fc->mc->struct_has_opt_meta != NULL && sid < fc->mc->struct_meta_cap
                            ? fc->mc->struct_has_opt_meta[sid]
                            : WF_B1_STRUCT_UNCHECKED;
        const bool late = (marks & WF_B1_STRUCT_LATE) != 0u && wf_opt_struct_is_late(fc->eng, sid);
        const WfVal mf = BUSTER_UNLIKELY(late)                    ? wf_member_of_late_cold(fc->eng, fkey)
                         : BUSTER_LIKELY(mc1->full_key == fkey) ? mc1->packed_val
                                                                 : wf_b1_member_lookup_l2_warm(fc->eng, fkey);
        const uint32_t byte_off = (uint32_t)wf_val_disp(mf);
        const uint32_t fty = wf_val_type(mf);
        if (BUSTER_UNLIKELY((marks & WF_B1_STRUCT_UNCHECKED) != 0u) && fc->mc->struct_has_opt_meta != NULL &&
            sid < fc->mc->struct_meta_cap)
        {
            marks = wf_b1_scan_struct_opt_meta_cold(fc, sid);
        }
        const uint32_t cached_fi = mc1->full_key == fkey ? mc1->field_idx : 0u;
        uint32_t f_opt_ty = 0u;
        if ((marks & (WF_B1_STRUCT_OPT_TYPES | WF_B1_STRUCT_UNCHECKED)) != 0u)
        {
            // The lookup has written the field's number there.
            f_opt_ty = cached_fi != 0u ? wf_b1_field_opt_ty(fc->opt, cached_fi) : 0u;
            if (BUSTER_UNLIKELY(f_opt_ty == 0u))
            {
                f_opt_ty = wf_b1_member_field_opt_ty_cold(fc, sid, field_id, cached_fi);
            }
        }

        uint16_t f_mfl = BUSTER_UNLIKELY(f_opt_ty != 0u) ? wf_b1_opt_mfl_fast(fc->opt, f_opt_ty) : 0u;
        const uint32_t b_oty = wf_b1_v_opt_ty(base);
        if (!is_arrow)
        {
            f_mfl |= (uint16_t)(wf_b1_v_mfl(base) & BUSTER_WF_IR_F_VOLATILE);
        }
        else if (BUSTER_UNLIKELY(b_oty != 0u && fc->opt != NULL))
        {
            const uint32_t pt = wf_b1_opt_deref_ty(fc->opt, b_oty);
            if (pt != 0u && pt < fc->opt->type_count && (fc->opt->types[pt].quals & BUSTER_WF_OPT_Q_VOLATILE) != 0u)
            {
                f_mfl |= BUSTER_WF_IR_F_VOLATILE;
            }
        }
        if (BUSTER_UNLIKELY((f_mfl & BUSTER_WF_IR_F_VOLATILE) != 0u &&
                            ((fty & BUSTER_WF_TY_ARRAY) != 0u ||
                             (fty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT) &&
                            fc->opt != NULL))
        {
            if (f_opt_ty != 0u)
            {
                f_opt_ty = wf_opt_add_quals(fc->opt, f_opt_ty, BUSTER_WF_OPT_Q_VOLATILE, 0u, 0u);
            }
            else
            {
                const WfTypeCode fcode = cached_fi != 0u && cached_fi <= fc->eng->struct_field_count
                                             ? (WfTypeCode)(fc->eng->struct_fields[cached_fi].bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT)
                                             : 0u;
                const WfType qt = wf_type_qualify(fc->eng, wf_type_make(wf_ty_strip_bitfield(fty), fcode), BUSTER_WF_TYPE_VOLATILE);
                f_opt_ty = wf_opt_volatile_type_cold(fc->eng, fc->opt, qt);
            }
        }

        const bool is_bf = wf_ty_is_bitfield(fty);
        const uint8_t bk = wf_b1_v_kind(base);
        const uint32_t bid = wf_b1_v_id(base);
        const int32_t bdisp = wf_b1_v_disp(base);
        if (BUSTER_UNLIKELY(!wf_b1_ok(fc)))
        {
            // There is no such member.
        }
        else if (is_arrow)
        {
            uint32_t ptr;
            if (bk == WF_B1_V_VAR)
            {
                ptr = wf_b1_materialize_rval_var(fc, base);
            }
            else if (bk == WF_B1_V_SSA)
            {
                ptr = bid;
            }
            else
            {
                ptr = wf_b1_materialize_rval_other(fc, base);
            }
            res = wf_b1_v_make_addr(is_bf ? WF_B1_V_BF_ADDR : WF_B1_V_ADDR, ptr, (int32_t)byte_off, fty, f_opt_ty, f_mfl);
        }
        else if (BUSTER_UNLIKELY(bk == WF_B1_V_SSA && wf_opt_ssa_val_ty(fc->ssa, bid) == WF_IR_TY_AGG))
        {
            res = wf_b1_member_agg_rval_cold(fc, bty, bid, byte_off, fty, f_opt_ty, f_mfl, is_bf);
        }
        else if (bk == WF_B1_V_VAR)
        {
            if (BUSTER_LIKELY(fc->ssa->vars[bid].is_stack_homed == 1u))
            {
                res = wf_b1_v_make_addr(is_bf ? WF_B1_V_BF_ADDR : WF_B1_V_ADDR, fc->ssa->vars[bid].alloca_inst,
                                        bdisp + (int32_t)fc->ssa->vars[bid].alloca_off + (int32_t)byte_off, fty,
                                        f_opt_ty, f_mfl);
            }
            else
            {
                res = wf_b1_member_split_var_cold(fc, bid, bdisp, byte_off, fty, f_opt_ty, f_mfl);
            }
        }
        else if (bk == WF_B1_V_SYM)
        {
            res = wf_b1_v_make_addr(is_bf ? WF_B1_V_BF_SYM : WF_B1_V_SYM, bid, bdisp + (int32_t)byte_off, fty, f_opt_ty, f_mfl);
        }
        else
        {
            res = wf_b1_v_make_addr(is_bf ? WF_B1_V_BF_ADDR : WF_B1_V_ADDR, bid, bdisp + (int32_t)byte_off, fty, f_opt_ty, f_mfl);
        }
    }
    return res;
}

// Leaf fast path for member lookup (. and ->): 0 non-tail calls, tail-calls slow path on L1 miss / agg / volatile / atomic.
BUSTER_WF_OPT_B1_HOT
static WfB1Val wf_b1_emit_member(WfB1FnCtx* fc, WfB1Val base, bool is_arrow, uint32_t field_id)
{
    WfB1Val res = wf_b1_v_none();
    bool fast_ok = false;
    const uint32_t bty = base.wf_ty;
    const WfEngine* const eng = fc->eng;
    const uint32_t sid = (bty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    const uint32_t shape = (bty ^ wf_member_shape(is_arrow)) & (BUSTER_WF_TY_SHAPE | BUSTER_WF_TY_BITFIELD | BUSTER_WF_B1_TY_FUNCTION_NAME);
    if (BUSTER_LIKELY(fc->refused == WF_B1_OK && shape == 0u && sid != 0u && sid <= eng->struct_count))
    {
        const uint32_t fkey = ((sid & 0x1fffu) << 19) | (field_id & 0x7ffffu);
        const WfMemberCache* const mc1 =
            eng->member_l1 + ((fkey * UINT32_C(0x9e3779b1)) >> eng->member_l1_shift);
        const WfB1ModuleCtx* const mc = fc->mc;
        const WfOptCtx* const opt = fc->opt;
        const uint8_t marks = BUSTER_LIKELY(sid < mc->struct_meta_cap) ? mc->struct_has_opt_meta[sid] : WF_B1_STRUCT_UNCHECKED;
        const bool typed = (marks & WF_B1_STRUCT_OPT_TYPES) != 0u;
        // The entry can be another field's. Each number in it is below field_meta_cap or read as none, and each type there is one of this unit
        // or 0, so what comes from it can be looked up, and isn't used.
        const uint32_t f_oty = typed ? wf_b1_field_opt_ty(opt, mc1->field_idx) : 0u;
        // Nothing volatile or atomic, neither the field nor on the way to it. Type 0 is empty.
        const uint32_t odd = (uint32_t)(marks & (WF_B1_STRUCT_LATE | WF_B1_STRUCT_UNCHECKED)) | opt->types[wf_b1_v_opt_ty(base)].meta_flags |
                             (uint32_t)(wf_b1_v_mfl(base) & BUSTER_WF_IR_F_VOLATILE) |
                             (uint32_t)(opt->types[f_oty].quals & (BUSTER_WF_OPT_Q_VOLATILE | BUSTER_WF_OPT_Q_ATOMIC));
        if (BUSTER_LIKELY(mc1->full_key == fkey && odd == 0u && typed == (f_oty != 0u)))
        {
            const WfVal mf = mc1->packed_val;
            const uint32_t byte_off = (uint32_t)wf_val_disp(mf);
            const uint32_t fty = wf_val_type(mf);
            const bool is_bf = wf_ty_is_bitfield(fty);
            const uint8_t bk = wf_b1_v_kind(base);
            const uint32_t bid = wf_b1_v_id(base);
            if (is_arrow)
            {
                if (bk == WF_B1_V_VAR)
                {
                    WfOptSsaBuilder* const ssa = fc->ssa;
                    WfOptSsaVar* const sv = &ssa->vars[bid];
                    const uint32_t epoch = ssa->cur_bb_epoch;
                    const uint32_t ridx = sv->shared_ridx;
                    const bool same_bb = (sv->cur_bb_gen == epoch);
                    const uint32_t bad = (uint32_t)wf_b1_v_mfl(base) | (uint32_t)sv->is_stack_homed;
                    if (BUSTER_LIKELY(bad == 0u && ((uint32_t)same_bb | (uint32_t)(ridx != UINT32_MAX)) != 0u))
                    {
                        uint32_t m = 0u - (uint32_t)same_bb;
                        __asm__("" : "+r"(m));
                        const uint32_t cur_v = sv->cur_bb_val;
                        const uint32_t tag_v = BUSTER_WF_IR_SSA_READ_TAG | ridx;
                        const uint32_t ptr = (cur_v & m) | (tag_v & ~m);
                        const intptr_t bb_idx = (intptr_t)(ridx & ~m) - (intptr_t)(m & 1u);
                        ssa->ssa_read_bb[bb_idx] = ssa->cur_bb;
                        sv->cur_bb_gen = epoch;
                        sv->cur_bb_val = ptr;
                        res = wf_b1_v_make_addr(is_bf ? WF_B1_V_BF_ADDR : WF_B1_V_ADDR, ptr, (int32_t)byte_off, fty, f_oty, 0u);
                        fast_ok = true;
                    }
                }
                else if (bk == WF_B1_V_SSA)
                {
                    res = wf_b1_v_make_addr(is_bf ? WF_B1_V_BF_ADDR : WF_B1_V_ADDR, bid, (int32_t)byte_off, fty, f_oty, 0u);
                    fast_ok = true;
                }
            }
            else if (bk != WF_B1_V_SSA)
            {
                const uint16_t f_mfl = (uint16_t)(wf_b1_v_mfl(base) & BUSTER_WF_IR_F_VOLATILE);
                const int32_t bdisp = wf_b1_v_disp(base);
                if (bk == WF_B1_V_VAR)
                {
                    const WfOptSsaVar* const sv = &fc->ssa->vars[bid];
                    res = wf_b1_v_make_addr(is_bf ? WF_B1_V_BF_ADDR : WF_B1_V_ADDR, sv->alloca_inst,
                                            bdisp + (int32_t)sv->alloca_off + (int32_t)byte_off, fty, f_oty, f_mfl);
                }
                else
                {
                    const uint8_t kind = bk == WF_B1_V_SYM ? (is_bf ? WF_B1_V_BF_SYM : WF_B1_V_SYM)
                                                           : (is_bf ? WF_B1_V_BF_ADDR : WF_B1_V_ADDR);
                    res = wf_b1_v_make_addr(kind, bid, bdisp + (int32_t)byte_off, fty, f_oty, f_mfl);
                }
                fast_ok = true;
            }
        }
    }
    if (BUSTER_UNLIKELY(!fast_ok))
    {
        res = wf_b1_emit_member_slow_cold(fc, base, is_arrow, field_id);
    }
    return res;
}

static WfB1Val wf_b1_emit_index(WfB1FnCtx* fc, WfB1Val base, WfB1Val idx)
{
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc))
    {
        const bool b_is_ptr = ((base.wf_ty & BUSTER_WF_TY_PTR_MASK) != 0u || (base.wf_ty & BUSTER_WF_TY_ARRAY) != 0u);
        if (BUSTER_UNLIKELY(((base.wf_ty | idx.wf_ty) & BUSTER_WF_B1_TY_FUNCTION_NAME) != 0u))
        {
            wf_b1_invalid(fc->eng, "a subscript with a function's name");
        }
        else if (BUSTER_UNLIKELY(!b_is_ptr && wf_ty_is_vector(fc->eng, wf_ty_strip_bitfield(base.wf_ty))))
        {
            res = wf_b1_vec_index(fc, base, idx);
        }
        else if (BUSTER_UNLIKELY(wf_b1_points_to_function(b_is_ptr ? base.wf_ty : idx.wf_ty)))
        {
            // `*` gives such a pointer back, so without this any number of subscripts would pass (#5564).
            wf_b1_invalid(fc->eng, "a subscript with a pointer to a function");
        }
        else
        {
            WfB1Val pv = b_is_ptr ? base : idx;
            WfB1Val iv = b_is_ptr ? idx : base;
            const uint32_t other = (pv.wf_ty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != 0u ? iv.wf_ty : pv.wf_ty;
            const bool plain = pv.wf_ty != other && (other & ~UINT32_C(7)) == 0u && !wf_ty_is_fnptr(pv.wf_ty);
            if (BUSTER_LIKELY(plain) || !wf_subscript_invalid_cold(fc->eng, wf_ty_promote_bitfield(base.wf_ty), wf_ty_promote_bitfield(idx.wf_ty)))
            {
                const WfB1Val sum = wf_b1_emit_binop(fc, WF_TOK_PLUS, pv, iv);
                res = wf_b1_emit_unary(fc, WF_TOK_STAR, sum);
            }
        }
    }
    return res;
}

// ---------------------------------------------------------------------------
// 9. String Literal Decoder (Concatenated Narrow & Wide C17 Literals)
// ---------------------------------------------------------------------------

// The string literal whose adjacent pieces start at *POS_IO, decoded by the engine as for -O0, in .rodata with its
// terminator. *OUT_LEN is its size with that, and *OUT_WIDTH the size of an element.
BUSTER_WF_COLD
static uint32_t wf_b1_decode_str_to_rodata(WfB1FnCtx* fc, const uint8_t* kinds, const uint32_t* datas,
                                           uint32_t* pos_io, uint32_t limit, uint32_t* out_len, uint32_t* out_width)
{
    WfEngine* const eng = fc->eng;
    uint32_t sym_id = BUSTER_WF_IR_SYM_NONE;
    const uint32_t width = wf_str_adj_width(eng, *pos_io, limit);
    const size_t mark = fc->ssa->scratch.used;
    // An element takes at least one byte of the source.
    size_t cap = 64u;
    for (uint32_t q = *pos_io; q < limit && kinds[q] == WF_TOK_STR; q += 1u)
    {
        cap += (size_t)(wf_scan_string(eng->src, datas[q], eng->src_arena_cap) - datas[q]) * width;
    }
    uint8_t* const buf = cap <= UINT32_MAX ? (uint8_t*)wf_opt_ir_arena_alloc(&fc->ssa->scratch, cap, 16u) : NULL;
    if (buf == NULL)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "string literal decode scratch exhausted");
    }
    else
    {
        const uint32_t used = wf_unescape_adj_str_cold(eng, pos_io, limit, buf, (uint32_t)cap - 8u);
        memset(buf + used, 0, width);
        char sname[32];
        const int sn = snprintf(sname, sizeof(sname), ".str.%u", fc->mc->anon_str_seq++);
        sym_id = wf_opt_mod_add_global_unique(fc->mc->mod, sname, sn > 0 ? (uint32_t)sn : 5u,
                                              WF_IR_SYM_GLOBAL_RODATA, width, buf, used + width);
        if (sym_id == BUSTER_WF_IR_SYM_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for the module's string literals");
        }
        if (out_len != NULL)
        {
            *out_len = used + width;
        }
        if (out_width != NULL)
        {
            *out_width = width;
        }
        fc->ssa->scratch.used = mark;
    }
    return sym_id;
}

// ---------------------------------------------------------------------------
// 10. Call, Atomic & Builtin IR Lowering
// ---------------------------------------------------------------------------

// The WfType a fixed argument converts to when a direct call knows its callee only by the canonical opt signature: a
// function binding that the front end made without a WfFnSig, such as one whose prototype was `static inline` before
// a plain definition (memfun.h's MemFind in RAD's raddbg_main.c, #5711). Every scalar parameter kind converts, the
// narrow ones included, so the call's argument types match the callee's parameters. UINT32_MAX leaves the argument as
// it is (an enum, whose width the opt type does not record, an aggregate or anything else); plain char's WfType is 0.
static uint32_t wf_b1_opt_param_wfty(uint8_t kind)
{
    uint32_t result = UINT32_MAX;
    switch (kind)
    {
        case WF_OPT_TY_BOOL:
            result = wf_ty_bool();
            break;
        case WF_OPT_TY_CHAR:
        case WF_OPT_TY_SCHAR:
            result = wf_ty_scalar(0u, false);
            break;
        case WF_OPT_TY_UCHAR:
            result = wf_ty_scalar(0u, true);
            break;
        case WF_OPT_TY_SHORT:
            result = wf_ty_scalar(1u, false);
            break;
        case WF_OPT_TY_USHORT:
            result = wf_ty_scalar(1u, true);
            break;
        case WF_OPT_TY_INT:
            result = wf_ty_scalar(2u, false);
            break;
        case WF_OPT_TY_UINT:
            result = wf_ty_scalar(2u, true);
            break;
        case WF_OPT_TY_LONG:
        case WF_OPT_TY_LLONG:
            result = wf_ty_scalar(3u, false);
            break;
        case WF_OPT_TY_ULONG:
        case WF_OPT_TY_ULLONG:
            result = wf_ty_scalar(3u, true);
            break;
        case WF_OPT_TY_INT128:
            result = wf_ty_i128(false);
            break;
        case WF_OPT_TY_UINT128:
            result = wf_ty_i128(true);
            break;
        case WF_OPT_TY_FLOAT:
            result = wf_ty_float(false);
            break;
        case WF_OPT_TY_DOUBLE:
            result = wf_ty_float(true);
            break;
        case WF_OPT_TY_LDOUBLE:
            result = wf_ty_ldouble();
            break;
        case WF_OPT_TY_POINTER:
            result = wf_ty_ptr(wf_ty_scalar(0u, false), 0u);
            break;
        default:
            result = UINT32_MAX;
            break;
    }
    return result;
}

// Where an aggregate is passed: some have another class for each (#5849, #6048).
enum WfB1AbiPlace
{
    WF_B1_ABI_ARGUMENT,
    WF_B1_ABI_UNNAMED, // an argument of a variadic function past its parameters: never in a ymm or zmm register
    WF_B1_ABI_RESULT,
};

// System V's class of the aggregate WTY at PLACE, with its size in *SIZE; refuses the ones the IR can't say.
BUSTER_WF_COLD
static uint8_t wf_b1_abi_class(WfB1FnCtx* fc, uint32_t wty, uint32_t place, uint8_t target_bits, uint32_t* size)
{
    _Static_assert((uint32_t)WF_SYSV_EMPTY == WF_IR_ABI_EMPTY && (uint32_t)WF_SYSV_MEMORY == WF_IR_ABI_MEMORY &&
                       (uint32_t)WF_SYSV_X87 == WF_IR_ABI_X87 && (uint32_t)WF_SYSV_INT == WF_IR_ABI_INT &&
                       (uint32_t)WF_SYSV_SSE_INT == WF_IR_ABI_SSE_INT && (uint32_t)WF_SYSV_VEC16 == WF_IR_ABI_VEC16,
                   "the IR's classes are the engine's");
    uint32_t cls = place == WF_B1_ABI_RESULT ? wf_sysv_ret_class(fc->eng, wty, target_bits) : wf_sysv_struct_class(fc->eng, wty);
    const uint32_t align = wf_sysv_stack_align(fc->eng, wty, cls);
    *size = wf_type_byte_size(fc->eng, wty);
    if (cls == WF_SYSV_DOUBLE1)
    {
        cls = place == WF_B1_ABI_RESULT ? WF_SYSV_SSE : WF_SYSV_MEMORY;
    }
    else if (cls == WF_SYSV_WIDE && place == WF_B1_ABI_UNNAMED)
    {
        cls = WF_SYSV_MEMORY;
    }
    else if (cls == WF_SYSV_X87 && place != WF_B1_ABI_RESULT && align < 16u)
    {
        cls = WF_SYSV_MEMORY; // a packed structure of a long double takes the next eightbytes
    }
    const bool wide = cls == WF_SYSV_WIDE && (align == *size || align <= 16u || place == WF_B1_ABI_RESULT);
    if (wide)
    {
        fc->need_isa |= *size == 64u ? (BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_AVX512F) : BUSTER_WF_ISA_AVX;
    }
    if (cls == WF_SYSV_NONE || (cls > WF_SYSV_VEC16 && !wide))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "an aggregate that System V passes in no way the IR has");
        cls = WF_SYSV_MEMORY;
    }
    if ((cls == WF_SYSV_MEMORY && align > 64u) || (cls == WF_SYSV_X87 && align > 16u))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "an aggregate argument aligned to more than 64 bytes");
    }
    // Where an argument in registers goes on the stack once they have run out, if that isn't the class's own place.
    const uint32_t at = place == WF_B1_ABI_RESULT || cls < WF_SYSV_INT     ? 0u
                        : align <= 8u && (wide || cls == WF_SYSV_VEC16) ? BUSTER_WF_IR_ABI_AT8
                        : align == 16u && cls != WF_SYSV_VEC16          ? BUSTER_WF_IR_ABI_AT16
                                                                          : 0u;
    return wide || at != 0u                       ? (uint8_t)((!wide ? cls : *size == 64u ? WF_IR_ABI_VEC64 : WF_IR_ABI_VEC32) | at)
           : cls != WF_SYSV_MEMORY || align < 16u ? (uint8_t)cls
           : align < 32u                        ? (uint8_t)WF_IR_ABI_MEMORY16
           : align < 64u                        ? (uint8_t)WF_IR_ABI_MEMORY32
                                                : (uint8_t)WF_IR_ABI_MEMORY64;
}

// Whether a value of type WTY is a char or a short with a sign.
static bool wf_b1_narrow_signed(const WfB1FnCtx* fc, uint32_t wty)
{
    const uint8_t ty = wf_b1_ir_ty_from_wfty(fc->eng, wty);
    return wf_ir_type_is_narrow(ty) && !wf_b1_wfty_is_unsigned(wty);
}

// Appends the descriptor of an aggregate that a call passes or returns, by PLACE. *FIRST is 1 + the first one's index.
BUSTER_WF_COLD
static void wf_b1_abi_describe(WfB1FnCtx* fc, uint32_t wty, uint32_t place, uint8_t target_bits, uint32_t* first)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    uint32_t size = 0u;
    const uint8_t cls = wf_b1_abi_class(fc, wty, place, target_bits, &size);
    if (ssa->const_pool_count >= ssa->const_pool_cap || ssa->const_pool_count >= (UINT32_C(1) << (32u - BUSTER_WF_IR_CALL_ABI_SHIFT)) - 2u)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "too many aggregate arguments");
    }
    else
    {
        ssa->const_pool[ssa->const_pool_count] = (WfOptConst128){ .lo = size, .hi = cls };
        ssa->const_pool_count += 1u;
        *first = *first != 0u ? *first : ssa->const_pool_count;
    }
}

typedef struct WfB1IndSig WfB1IndSig;
struct WfB1IndSig
{
    const WfFnSig* wf_sig;
    const WfOptFnSig* opt_sig;
    uint32_t fn_ptr_id;
    uint32_t ret_wty;
    uint32_t ret_opt_ty;
    uint32_t fixed_params;
    bool is_variadic;
    bool fnptr_void_opt;
};

BUSTER_WF_OPT_B1_COLD_OZ
static WfB1IndSig wf_b1_call_ind_sig_cold(WfB1FnCtx* fc, WfB1Val callee, uint32_t nargs)
{
    wf_call_through_check_cold(fc->eng, callee.wf_ty, nargs);
    WfB1IndSig sig = {
        .wf_sig = NULL,
        .opt_sig = NULL,
        .fn_ptr_id = BUSTER_WF_IR_VAL_NONE,
        .ret_wty = wf_ty_scalar(2u, false),
        .ret_opt_ty = 0u,
        .fixed_params = 0u,
        .is_variadic = false,
        .fnptr_void_opt = false,
    };
    if (wf_ty_is_fnptr(callee.wf_ty))
    {
        sig.ret_wty = wf_ty_deref_ext(fc->eng, callee.wf_ty);
        uint32_t desc_ret = 0u;
        if (wf_ty_fnptr_desc_get(fc->eng, callee.wf_ty, &desc_ret))
        {
            const uint32_t sidx = fc->eng->arr_info[wf_ty_fnptr_desc_id(callee.wf_ty)].elem_stride;
            sig.wf_sig = sidx != 0u && sidx <= fc->eng->fn_sig_count ? &fc->eng->fn_sigs[sidx] : NULL;
            sig.fixed_params = sig.wf_sig != NULL ? sig.wf_sig->nparams : 0u;
            sig.is_variadic = sig.wf_sig != NULL && wf_fn_sig_is_variadic(sig.wf_sig);
        }
    }
    const uint32_t c_oty = wf_b1_v_opt_ty(callee);
    if (fc->opt != NULL && c_oty != 0u && c_oty < fc->opt->type_count)
    {
        sig.fnptr_void_opt = wf_ty_is_fnptr(callee.wf_ty) &&
                             (fc->opt->types[c_oty].kind == WF_OPT_TY_VOID ||
                              (fc->opt->types[c_oty].kind == WF_OPT_TY_FUNC &&
                               (fc->opt->types[c_oty].flags & BUSTER_WF_OPT_TF_RETURNS_VOID) != 0u));
        uint32_t fty_id = c_oty;
        if (fc->opt->types[fty_id].kind == WF_OPT_TY_POINTER)
        {
            fty_id = fc->opt->types[fty_id].target;
        }
        if (fty_id != 0u && fty_id < fc->opt->type_count && fc->opt->types[fty_id].kind == WF_OPT_TY_FUNC)
        {
            const uint32_t osidx = fc->opt->types[fty_id].target;
            if (osidx != 0u && osidx < fc->opt->fn_sig_count)
            {
                sig.opt_sig = &fc->opt->fn_sigs[osidx];
                sig.ret_opt_ty = sig.opt_sig->ret_ty;
                if (sig.wf_sig == NULL)
                {
                    sig.fixed_params = sig.opt_sig->nparams;
                    sig.is_variadic = sig.opt_sig->is_variadic != 0u;
                }
            }
        }
    }
    uint32_t fn_ptr_id = wf_b1_materialize_rval(fc, callee);
    if (wf_b1_ok(fc) && wf_opt_ssa_val_ty(fc->ssa, fn_ptr_id) != WF_IR_TY_PTR)
    {
        const uint8_t ft = wf_opt_ssa_val_ty(fc->ssa, fn_ptr_id);
        if (wf_ir_type_is_int(ft))
        {
            fn_ptr_id = wf_b1_convert_id(fc, fn_ptr_id, callee.wf_ty, wf_ty_ptr(wf_ty_void(), 0u));
        }
        else
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "non-pointer indirect call target");
        }
    }
    sig.fn_ptr_id = fn_ptr_id;
    return sig;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_call_arg_other_cold(WfB1FnCtx* fc, uint32_t aid, uint32_t aty, uint32_t i, uint32_t fixed_params,
                                          const WfOptFnSig* opt_sig, uint32_t* io_passed_ty)
{
    if (i >= fixed_params)
    {
        const uint32_t pty = wf_b1_default_arg_wty(aty);
        if (pty != aty)
        {
            aid = wf_b1_convert_id(fc, aid, aty, pty);
        }
    }
    else if (opt_sig != NULL && i < opt_sig->nparams)
    {
        const uint32_t poty = fc->opt->fn_sig_params[opt_sig->param_off + i];
        const uint32_t pwty =
            (poty != 0u && poty < fc->opt->type_count) ? wf_b1_opt_param_wfty(fc->opt->types[poty].kind) : UINT32_MAX;
        const WfOptType* const vector = wf_ty_is_vector(fc->eng, aty) && poty != 0u && poty < fc->opt->type_count &&
                                                fc->opt->types[poty].kind == WF_OPT_TY_VECTOR
                                            ? &fc->opt->types[poty]
                                            : NULL;
        if (pwty != UINT32_MAX)
        {
            aid = wf_b1_convert_id(fc, aid, aty, pwty);
            *io_passed_ty = pwty;
        }
        *io_passed_ty = vector != NULL ? wf_make_vector_type_cold(fc->eng, wf_vec_elem_ty(fc->eng, aty), wf_type_byte_size(fc->eng, aty), vector->align) : *io_passed_ty;
    }
    return aid;
}

BUSTER_WF_OPT_B1_COLD_OZ
static uint32_t wf_b1_call_abi_describe_cold(WfB1FnCtx* fc, uint8_t ret_irty, uint32_t ret_wty, uint8_t call_target_bits,
                                             const uint32_t* passed, const uint32_t* mat_args, uint32_t nargs, bool is_variadic,
                                             uint32_t fixed_params)
{
    uint32_t described = 0u;
    if (ret_irty == WF_IR_TY_AGG)
    {
        wf_b1_abi_describe(fc, ret_wty, WF_B1_ABI_RESULT, call_target_bits, &described);
        const bool wide_mem_vec = call_target_bits != 0u && wf_ty_is_vector(fc->eng, ret_wty) &&
                                  (wf_fn_vec_ret_mask(fc->eng, call_target_bits) & BUSTER_WF_TGT_AVX_ON) != 0u &&
                                  (wf_ty_is_i128(wf_vec_elem_ty(fc->eng, ret_wty)) ||
                                   wf_ty_is_float128(wf_vec_elem_ty(fc->eng, ret_wty)));
        if (wf_type_align(fc->eng, ret_wty) > 16u && (!wf_ty_is_vector(fc->eng, ret_wty) || wide_mem_vec) &&
            wf_sysv_ret_class(fc->eng, ret_wty, call_target_bits) != WF_SYSV_WIDE)
        {
            // The room for it has the frame's alignment, which is what a vector's moves need.
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "an aggregate result aligned to more than 16 bytes");
        }
    }
    for (uint32_t i = 0u; i < nargs; i += 1u)
    {
        if (wf_opt_ssa_val_ty(fc->ssa, mat_args[i]) == WF_IR_TY_AGG)
        {
            // An old-style function counts as variadic, but has no fixed parameters.
            const bool unnamed = is_variadic && fixed_params != 0u && i >= fixed_params;
            wf_b1_abi_describe(fc, passed[i], unnamed ? WF_B1_ABI_UNNAMED : WF_B1_ABI_ARGUMENT, 0u, &described);
        }
    }
    return described;
}

static uint32_t wf_inl_body(WfB1FnCtx* fc, uint32_t id, const uint32_t* args, const uint32_t* wtys, uint32_t nargs, uint8_t ret);
static WfB1Val wf_inl_take(WfB1FnCtx* fc, uint32_t fi, const uint32_t* args, uint32_t nargs, uint32_t ret_wty, uint32_t ret_opt_ty);

// The argument AV, whose type ATY isn't PTY, for a parameter of the structure or vector type PTY, which must be a transparent union with
// such a member (#6261), or a complex type. Returns the union with AV in it.
BUSTER_WF_COLD_END
static WfB1Val wf_b1_transparent_union_cold(WfB1FnCtx* fc, WfB1Val av, uint32_t aty, uint32_t pty)
{
    WfEngine* const eng = fc->eng;
    WfB1Val result = av;
    if (wf_b1_is_atomic_memory(eng, aty) || wf_b1_is_atomic_memory(eng, pty))
    {
        (void)(wf_b1_refuse_type(fc, aty) || wf_b1_refuse_type(fc, pty));
    }
    else if (!wf_ty_is_complex(eng, pty))
    {
        const uint32_t member = wf_transparent_member_cold(eng, pty, aty, wf_b1_v_kind(av) == WF_B1_V_IMM_I && av.u == 0u);
        if (member == UINT32_MAX)
        {
            wf_b1_invalid(eng, "an argument's type is incompatible with its structure, union or vector parameter");
        }
        else if (wf_b1_wfty_is_agg_val(eng, member))
        {
            if (wf_b1_v_kind(av) == WF_B1_V_VAR && fc->ssa->vars[wf_b1_v_id(av)].is_stack_homed == 2u)
            {
                const uint32_t rv =
                    wf_b1_pack_split_to_agg_cold(fc, wf_b1_v_id(av), (uint32_t)wf_b1_v_disp(av), member);
                const uint16_t align = (uint16_t)wf_b1_pow2_align(wf_type_align(eng, pty));
                const uint32_t psz = wf_type_byte_size(eng, pty);
                const uint32_t msz = wf_type_byte_size(eng, member);
                const uint32_t vid = wf_opt_ssa_decl_local(fc->ssa, wf_b1_ir_ty_from_wfty(eng, pty), true, true,
                                                           psz > msz ? psz : msz, align);
                if (vid == UINT32_MAX)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "transparent union alloca cap");
                }
                else if (wf_b1_ok(fc))
                {
                    (void)wf_b1_emit_checked(fc, WF_IR_OP_AGG_STORE, WF_IR_TY_VOID, 0u,
                                             wf_opt_ssa_var_addr(fc->ssa, vid), rv, BUSTER_WF_IR_VAL_NONE,
                                             wf_b1_copy_size(fc, member), 0u, wf_ir_meta_pack(align, 0u));
                    result = wf_b1_v_make_addr(WF_B1_V_VAR, vid, 0, pty, 0u, 0u);
                }
            }
            else
            {
                result.wf_ty = pty; // where the member is
            }
        }
        else
        {
            const uint32_t v = wf_b1_materialize_as(fc, av, member);
            const uint16_t align = (uint16_t)wf_b1_pow2_align(wf_type_align(eng, pty));
            const uint32_t vid = wf_opt_ssa_decl_local(fc->ssa, wf_b1_ir_ty_from_wfty(eng, pty), true, true, wf_type_byte_size(eng, pty), align);
            if (vid == UINT32_MAX)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "transparent union alloca cap");
            }
            else
            {
                (void)wf_b1_emit_store(fc, 0u, wf_opt_ssa_var_addr(fc->ssa, vid), v, 0u, wf_ir_meta_pack(align, 0u));
                result = wf_b1_v_make_addr(WF_B1_V_VAR, vid, 0, pty, 0u, 0u);
            }
        }
    }
    return result;
}

// Checks a direct call in B1 when eng->fn_target_max != 0 (#6252). Leaves b1_error at WF_B1_ERROR_ASKS so
// constant-dead branches in B1 ask -O0's reader before refusing.
BUSTER_WF_COLD_END
static void wf_b1_check_ai_target_cold(WfB1FnCtx* fc, uint32_t callee_id)
{
    if (wf_b1_ok(fc) && !fc->cur_terminated && callee_id != 0u && callee_id < BUSTER_WF_MAX_IDENTS &&
        ((fc->eng->binds[callee_id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT) != 0u ||
         (wf_ident_link(fc->eng, callee_id) & BUSTER_WF_LINK_LOG_ALWAYS_INLINE) != 0u))
    {
        const uint32_t caller_id = fc->fn_desc->name_id;
        wf_check_ai_target_for_cold(fc->eng, caller_id, wf_fn_target_idx_of(fc->eng, caller_id), callee_id);
    }
}

BUSTER_WF_OPT_B1_WARM
static WfB1Val wf_b1_emit_call(WfB1FnCtx* fc, WfB1Val callee, const WfB1Val* args, uint32_t nargs)
{
    WfB1Val res = wf_b1_v_none();
    if (BUSTER_LIKELY(wf_b1_ok(fc)))
    {
        bool is_direct = false;
        uint32_t callee_sym = BUSTER_WF_IR_SYM_NONE;
        uint32_t fn_ptr_id = BUSTER_WF_IR_VAL_NONE;
        uint32_t ret_wty = wf_ty_scalar(2u, false);
        uint32_t ret_opt_ty = 0u;
        const WfFnSig* wf_sig = NULL;
        uint32_t plain = 0u; // 1 and the place in fn_sig_ext_words of a compact signature's parameters (wf_bind_func_plain_sig), which has no WfFnSig
        const WfOptFnSig* opt_sig = NULL;
        bool is_variadic = false;
        bool fnptr_void_opt = false;
        uint32_t fixed_params = 0u;

        if (BUSTER_LIKELY(wf_b1_v_kind(callee) == WF_B1_V_FN_SYM))
        {
            is_direct = true;
            callee_sym = wf_b1_v_id(callee);
            if (BUSTER_UNLIKELY(callee_sym == BUSTER_WF_IR_SYM_NONE))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_OOM, "no memory for the module's symbols");
            }
            ret_wty = callee.wf_ty & ~BUSTER_WF_B1_TY_FUNCTION_NAME;
            const uint32_t fid = wf_b1_v_fn_ident(callee);
            fc->calls_self |= fid == fc->fn_desc->name_id;
            if (BUSTER_LIKELY(fid != 0u && fid <= fc->eng->ident_count))
            {
                const WfBind fb = fc->eng->binds[fid];
                if (BUSTER_LIKELY(wf_bind_sym_kind(fb) == WF_SYM_FUNC))
                {
                    ret_wty = wf_val_type(fb);
                    const uint32_t sidx = wf_bind_fn_sig(fb);
                    if (sidx != 0u && sidx <= fc->eng->fn_sig_count)
                    {
                        wf_sig = &fc->eng->fn_sigs[sidx];
                        fixed_params = wf_sig->nparams;
                        is_variadic = wf_fn_sig_is_variadic(wf_sig);
                    }
                    else if (wf_bind_fn_has_plain_sig(fb))
                    {
                        plain = wf_bind_fn_plain_off(fb) + 1u;
                        fixed_params = wf_bind_fn_plain_nparams(fb);
                    }
                    if (BUSTER_UNLIKELY(nargs < fixed_params || (nargs != fixed_params && !is_variadic)))
                    {
                        wf_call_count_check_cold(fc->eng, fb, nargs);
                    }
                }
                if (fc->opt != NULL && fid < fc->opt->ident_meta_cap)
                {
                    wf_opt_ensure_ident_meta(fc->eng, fid);
                    const uint32_t f_oty = fc->opt->ident_meta[fid].opt_ty;
                    if (f_oty != 0u && f_oty < fc->opt->type_count && fc->opt->types[f_oty].kind == WF_OPT_TY_FUNC)
                    {
                        const uint32_t osidx = fc->opt->types[f_oty].target;
                        if (osidx != 0u && osidx < fc->opt->fn_sig_count)
                        {
                            opt_sig = &fc->opt->fn_sigs[osidx];
                            ret_opt_ty = opt_sig->ret_ty;
                            if (wf_sig == NULL && plain == 0u)
                            {
                                fixed_params = opt_sig->nparams;
                                is_variadic = opt_sig->is_variadic != 0u;
                            }
                        }
                    }
                }
            }
        }
        else
        {
            const WfB1IndSig sig = wf_b1_call_ind_sig_cold(fc, callee, nargs);
            fn_ptr_id = sig.fn_ptr_id;
            ret_wty = sig.ret_wty;
            ret_opt_ty = sig.ret_opt_ty;
            wf_sig = sig.wf_sig;
            opt_sig = sig.opt_sig;
            fixed_params = sig.fixed_params;
            is_variadic = sig.is_variadic;
            fnptr_void_opt = sig.fnptr_void_opt;
        }

        if (fc->opt != NULL && (ret_wty & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == 0u &&
            (fnptr_void_opt || (opt_sig != NULL && ret_opt_ty != 0u && ret_opt_ty < fc->opt->type_count &&
                                fc->opt->types[ret_opt_ty].kind == WF_OPT_TY_VOID)))
        {
            ret_wty = wf_ty_void();
        }
        (void)wf_b1_refuse_type(fc, ret_wty);

        WfOptSsaBuilder* const ssa = fc->ssa;
        if (BUSTER_UNLIKELY(nargs > BUSTER_WF_MAX_PARAMS || ssa->call_arg_count + nargs > ssa->call_arg_cap))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA call_args capacity exceeded");
        }
        else if (BUSTER_LIKELY(wf_b1_ok(fc)))
        {
            const uint32_t arg_off = ssa->call_arg_count;
            uint32_t* const dst_args = ssa->call_args + arg_off;
            uint32_t passed[BUSTER_WF_MAX_PARAMS]; // the type that says how an aggregate is passed: a vector parameter's own, whatever the argument's
            uint32_t signed_args = 0u;
            uint32_t narrow = 0u;
            bool any_agg = false;
            const uint32_t cur_bb = ssa->cur_bb;
            const bool has_sig_types = (wf_sig != NULL || plain != 0u);
            for (uint32_t i = 0u; i < nargs && BUSTER_LIKELY(wf_b1_ok(fc)); i += 1u)
            {
                WfB1Val av = wf_b1_promote_field(fc, args[i]);
                if (BUSTER_UNLIKELY(wf_b1_v_kind(av) == WF_B1_V_FN_SYM))
                {
                    av.wf_ty = wf_b1_fn_ptr_type(fc, av);
                }
                const uint32_t aty = wf_ty_strip_bitfield(av.wf_ty);
                uint32_t passed_ty = aty;
                uint32_t aid = BUSTER_WF_IR_VAL_NONE;
                (void)wf_b1_refuse_type(fc, aty);
                if (BUSTER_LIKELY(i < fixed_params && has_sig_types))
                {
                    const uint32_t pty = wf_sig != NULL ? wf_fn_sig_param_type(fc->eng, wf_sig, i)
                                                        : wf_param_word_type(fc->eng, fc->eng->fn_sig_ext_words[plain - 1u + i]);
                    const bool scalar = (pty & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) != BUSTER_WF_TY_STRUCT;
                    (void)(!is_direct && wf_b1_convert_arg_invalid(fc, av, pty)); // -O0 doesn't look at a direct call's either (#6492)
                    if (BUSTER_UNLIKELY(!scalar && wf_ty_is_complex(fc->eng, pty) && wf_b1_is_void(aty)))
                    {
                        (void)wf_cast_invalid_cold(fc->eng, aty, wf_ty_scalar(2u, false));
                    }
                    else if (BUSTER_UNLIKELY(!scalar && wf_arg_is_member(fc->eng, pty, aty)))
                    {
                        av = wf_b1_transparent_union_cold(fc, av, aty, pty);
                        passed_ty = av.wf_ty;
                    }
                    if (BUSTER_LIKELY(scalar || !wf_b1_wfty_is_agg_val(fc->eng, pty)))
                    {
                        aid = wf_b1_materialize_as(fc, av, pty);
                        passed_ty = pty;
                    }
                    else
                    {
                        if (BUSTER_UNLIKELY(wf_ty_is_incomplete(fc->eng, pty)))
                        {
                            wf_b1_error(fc->eng, BUSTER_WF_INCOMPLETE_CALL);
                        }
                        aid = wf_b1_materialize_rval(fc, av);
                        passed_ty = wf_ty_is_vector(fc->eng, pty) ? pty : passed_ty;
                    }
                }
                else
                {
                    wf_check_open_arg(fc->eng, aty);
                    aid = wf_b1_materialize_rval(fc, av);
                    aid = wf_b1_call_arg_other_cold(fc, aid, aty, i, fixed_params, opt_sig, &passed_ty);
                }
                dst_args[i] = aid;
                passed[i] = passed_ty;
                if (BUSTER_LIKELY(wf_b1_ok(fc)))
                {
                    const uint32_t pb = wf_ty_strip_bitfield(passed_ty);
                    if (BUSTER_UNLIKELY((pb & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_STRUCT))
                    {
                        any_agg = true;
                    }
                    else if (BUSTER_UNLIKELY(narrow < 6u && wf_ir_type_is_narrow(wf_opt_ssa_val_ty(ssa, aid))))
                    {
                        signed_args |= wf_b1_narrow_signed(fc, passed_ty) ? UINT32_C(1) << narrow : 0u;
                        narrow += 1u;
                    }
                    if (BUSTER_UNLIKELY(ssa->has_expr_bb_switch &&
                                        (aid & UINT32_C(0xC0000000)) == BUSTER_WF_IR_SSA_READ_TAG))
                    {
                        const uint32_t r = aid & ~BUSTER_WF_IR_SSA_READ_TAG;
                        if (r < ssa->ssa_read_count && ssa->ssa_read_bb[r] != cur_bb)
                        {
                            ssa->ssa_read_escaped[r] = 1u;
                            ssa->any_ssa_read_escaped = true;
                        }
                    }
                }
            }
            if (BUSTER_UNLIKELY(is_direct && fc->eng->fn_target_max != 0u))
            {
                wf_b1_check_ai_target_cold(fc, wf_b1_v_fn_ident(callee));
            }
            const uint32_t body = wf_b1_ok(fc) && is_direct && fc->mc->inl.fns != NULL
                                      ? wf_inl_body(fc, wf_b1_v_fn_ident(callee), dst_args, passed, nargs, wf_b1_ir_ty_from_wfty(fc->eng, ret_wty))
                                      : UINT32_MAX;
            if (body != UINT32_MAX)
            {
                uint32_t mine[BUSTER_WF_MAX_PARAMS]; // the body's own calls go where the arguments are
                memcpy(mine, dst_args, (size_t)nargs * sizeof(uint32_t));
                res = wf_inl_take(fc, body, mine, nargs, ret_wty, ret_opt_ty);
            }
            else if (BUSTER_LIKELY(wf_b1_ok(fc)))
            {
                ssa->call_arg_count = arg_off + nargs;
                const uint8_t ret_irty = wf_b1_ir_ty_from_wfty(fc->eng, ret_wty);
                const bool prototyped = (has_sig_types || opt_sig != NULL) && !(opt_sig != NULL && opt_sig->is_kr != 0u);
                const uint8_t call_target_bits = is_direct ? wf_fn_target_of(fc->eng, wf_b1_v_fn_ident(callee)) : fc->fn_target_bits;
                const uint32_t described = BUSTER_UNLIKELY(ret_irty == WF_IR_TY_AGG || any_agg)
                                               ? wf_b1_call_abi_describe_cold(fc, ret_irty, ret_wty, call_target_bits, passed, dst_args, nargs,
                                                                              is_variadic, fixed_params)
                                               : 0u;
                const uint32_t call_meta = (described << BUSTER_WF_IR_CALL_ABI_SHIFT) |
                                           (is_variadic || !prototyped ? BUSTER_WF_IR_CALL_MAYBE_VARIADIC : 0u) |
                                           (signed_args << BUSTER_WF_IR_CALL_SIGNED_SHIFT);
                ssa->call_site_count += 1u;
                const uint32_t cid =
                    wf_opt_ssa_emit_fast(ssa, is_direct ? WF_IR_OP_CALL : WF_IR_OP_CALL_IND, ret_irty, 0u,
                                         is_direct ? BUSTER_WF_IR_VAL_NONE : fn_ptr_id, BUSTER_WF_IR_VAL_NONE,
                                         BUSTER_WF_IR_VAL_NONE, wf_ir_aux_pack(arg_off, nargs),
                                         is_direct ? callee_sym : 0u, call_meta);
                if (BUSTER_UNLIKELY(cid == BUSTER_WF_IR_VAL_NONE))
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "SSA draft instruction capacity exceeded");
                }
                else if (ret_irty == WF_IR_TY_VOID)
                {
                    res = wf_b1_make_imm_i(0, wf_ty_void());
                }
                else
                {
                    res = wf_b1_make_rval(cid, ret_wty, ret_opt_ty);
                }
            }
        }
    }
    return res;
}

// The x86-64 instruction INSN of A, whose type is the result's, and, when it takes two operands, of B.
BUSTER_WF_COLD
static uint32_t wf_b1_emit_x86(WfB1FnCtx* fc, uint32_t insn, uint32_t a, uint32_t b)
{
    const uint8_t ty = wf_b1_ok(fc) ? wf_opt_ssa_val_ty(fc->ssa, a) : WF_IR_TY_VOID;
    return wf_b1_emit_checked(fc, insn <= WF_X86_LAST_UN ? WF_IR_OP_X86_UN : WF_IR_OP_X86_BIN, ty, 0u, a, b, BUSTER_WF_IR_VAL_NONE,
                              wf_ir_aux_pack(insn, 0u), 0u, 0u);
}

// INSN of the address PTR, without a result.
BUSTER_WF_COLD
static void wf_b1_emit_x86_sys(WfB1FnCtx* fc, uint32_t insn, uint32_t ptr)
{
    (void)wf_b1_emit_checked(fc, WF_IR_OP_X86_SYS, WF_IR_TY_VOID, 0u, ptr, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                             wf_ir_aux_pack(insn, 0u), 0u, 0u);
}

// The system call whose number and arguments the COUNT values at WORDS are, all i64. What it returns.
BUSTER_WF_COLD
static uint32_t wf_b1_emit_syscall(WfB1FnCtx* fc, const uint32_t* words, uint32_t count)
{
    WfOptSsaBuilder* const ssa = fc->ssa;
    const uint32_t at = ssa->call_arg_count;
    uint32_t id = BUSTER_WF_IR_VAL_NONE;
    if (wf_b1_ok(fc) && at + count > ssa->call_arg_cap)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "too many arguments of calls");
    }
    else if (wf_b1_ok(fc))
    {
        memcpy(ssa->call_args + at, words, (size_t)count * sizeof(uint32_t));
        ssa->call_arg_count = at + count;
        id = wf_b1_emit_checked(fc, WF_IR_OP_SYSCALL, WF_IR_TY_I64, 0u, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                wf_ir_aux_pack(at, count), 0u, 0u);
    }
    return id;
}

// The 8 bytes at PTR + AT.
BUSTER_WF_COLD
static uint32_t wf_b1_word_at(WfB1FnCtx* fc, uint32_t ptr, uint32_t at)
{
    return wf_b1_emit_load(fc, WF_IR_TY_I64, 0u, wf_b1_emit_ptradd_const(fc, ptr, at), 0u, wf_ir_meta_pack(8u, 0u));
}

// Goes on with a block that only a compare-exchange which failed reaches, SAME being whether it succeeded, and returns the one where both
// ways meet. After a success the memory at `expected` may be another thread's, or the object itself, so nothing may be stored there (#6259).
// What waits for the exchange's value is read behind that block, so it must be frozen (wf_sink_freeze_all_live).
BUSTER_WF_COLD
static uint32_t wf_b1_begin_failed(WfB1FnCtx* fc, uint32_t same)
{
    const uint32_t failed = wf_opt_ssa_new_block(fc->ssa);
    const uint32_t met = wf_opt_ssa_new_block(fc->ssa);
    if (failed == BUSTER_WF_IR_BB_NONE || met == BUSTER_WF_IR_BB_NONE)
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for a compare-exchange's blocks");
    }
    else
    {
        wf_b1_emit_cond_br(fc, same, met, failed);
        wf_opt_ssa_set_block(fc->ssa, failed);
        fc->cur_terminated = false;
    }
    return met;
}

// Clamps an alignment in bytes to a power of two that fits in uint16_t IR metadata.
static inline uint16_t wf_b1_clamp_align(uint32_t align)
{
    return (uint16_t)(align == 0u ? 1u : (align > 32768u ? 32768u : align));
}

static inline uint16_t wf_b1_clamp_align_cap(uint32_t align, uint32_t cap)
{
    uint32_t a = align != 0u ? align : 1u;
    if (a > cap)
    {
        a = cap;
    }
    while (a > 1u && (a & (a - 1u)) != 0u)
    {
        a &= a - 1u;
    }
    return (uint16_t)(a != 0u ? a : 1u);
}

// The compare-exchange of 16 bytes at OBJECT with those at EXPECTED (aligned to EXP_AL), which get what was there if it differs, for DESIRED of type TY.
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_cmpxchg16b(WfB1FnCtx* fc, uint32_t object, uint32_t expected, uint16_t exp_al, WfB1Val desired, uint32_t ty)
{
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint16_t word_al = exp_al < 8u ? exp_al : 8u;
    const uint32_t value = wf_b1_materialize_as(fc, desired, ty);
    expected = wf_opt_ssa_freeze_read(fc->ssa, expected);
    const uint32_t block = wf_opt_ssa_emit_stack(fc->ssa, 40u, 16u);
    const uint32_t old_lo = wf_b1_emit_load(fc, WF_IR_TY_I64, 0u, expected, 0u, wf_ir_meta_pack(word_al, 0u));
    const uint32_t old_hi = wf_b1_emit_load(fc, WF_IR_TY_I64, 0u, wf_b1_emit_ptradd_const(fc, expected, 8), 0u, wf_ir_meta_pack(word_al, 0u));
    const uint32_t words[5] = {
        old_lo,
        old_hi,
        wf_b1_emit_op1(fc, WF_IR_OP_I128_LO, WF_IR_TY_I64, value),
        wf_b1_emit_op1(fc, WF_IR_OP_I128_HI, WF_IR_TY_I64, value),
        wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, object),
    };
    for (uint32_t i = 0u; i < 5u; i += 1u)
    {
        (void)wf_b1_emit_store(fc, 0u, wf_b1_emit_ptradd_const(fc, block, 8 * (int64_t)i), words[i], 0u, wf_ir_meta_pack(8u, 0u));
    }
    wf_b1_emit_x86_sys(fc, WF_X86_CMPXCHG16B, block);
    const uint32_t lo = wf_b1_word_at(fc, block, 0u);
    const uint32_t hi = wf_b1_word_at(fc, block, 8u);
    const uint32_t differ = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I64, wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I64, lo, old_lo),
                                           wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I64, hi, old_hi));
    const uint32_t same = wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, differ, wf_b1_emit_iconst(fc, WF_IR_TY_I64, 0u));
    const uint32_t met = wf_b1_begin_failed(fc, same);
    (void)wf_b1_emit_store(fc, 0u, expected, lo, 0u, wf_ir_meta_pack(word_al, 0u));
    (void)wf_b1_emit_store(fc, 0u, wf_b1_emit_ptradd_const(fc, expected, 8), hi, 0u, wf_ir_meta_pack(word_al, 0u));
    wf_b1_switch_bb(fc, met);
    return wf_b1_make_rval(wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, same, none, none, 0u, 0u, 0u), wf_ty_bool(), 0u);
}

// Lowers an under-aligned (align < size) 2, 4, 8 or 16-byte __atomic_* value builtin via libatomic in B1 (#5565).
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_atomic_unaligned_cold(
    WfB1FnCtx* fc, WfAtomicValOp op, uint32_t ptr_id, uint32_t elem_wty, uint8_t elem_irty, uint32_t obj_size, uint16_t exp_al, const WfB1Val* args, uint32_t nargs)
{
    WfB1Val res = wf_b1_make_imm_i(0, wf_ty_void());
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t size_ty = wf_ty_scalar(3u, true);
    const uint32_t void_ptr_ty = wf_ty_ptr(wf_ty_void(), 0u);
    const uint32_t int_ty = wf_ty_scalar(2u, false);
    const uint32_t sz_id = wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)obj_size);
    const uint16_t slot_al = (uint16_t)obj_size;

    if (op == WF_AV_LOAD)
    {
        const uint32_t r_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t mo_id = nargs >= 2u ? wf_b1_materialize_as(fc, args[1], int_ty) : wf_b1_emit_iconst(fc, WF_IR_TY_I32, (uint64_t)__ATOMIC_SEQ_CST);
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_load", WF_IR_TY_VOID);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_void(), 0u);
        const WfB1Val cargs[4] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(r_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, cal, cargs, 4u);
        const uint32_t v = wf_b1_emit_load(fc, elem_irty, 0u, r_slot, 0u, wf_ir_meta_pack(slot_al, 0u));
        res = wf_b1_make_rval(v, elem_wty, 0u);
    }
    else if (op == WF_AV_STORE)
    {
        const uint32_t v_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t val_id = wf_b1_materialize_as(fc, args[1], elem_wty);
        const uint32_t mo_id = nargs >= 3u ? wf_b1_materialize_as(fc, args[2], int_ty) : wf_b1_emit_iconst(fc, WF_IR_TY_I32, (uint64_t)__ATOMIC_SEQ_CST);
        (void)wf_b1_emit_store(fc, 0u, v_slot, val_id, 0u, wf_ir_meta_pack(slot_al, 0u));
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_store", WF_IR_TY_VOID);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_void(), 0u);
        const WfB1Val cargs[4] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(v_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, cal, cargs, 4u);
    }
    else if (op == WF_AV_XCHG)
    {
        const uint32_t v_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t r_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t val_id = wf_b1_materialize_as(fc, args[1], elem_wty);
        const uint32_t mo_id = nargs >= 3u ? wf_b1_materialize_as(fc, args[2], int_ty) : wf_b1_emit_iconst(fc, WF_IR_TY_I32, (uint64_t)__ATOMIC_SEQ_CST);
        (void)wf_b1_emit_store(fc, 0u, v_slot, val_id, 0u, wf_ir_meta_pack(slot_al, 0u));
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_exchange", WF_IR_TY_VOID);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_void(), 0u);
        const WfB1Val cargs[5] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(v_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(r_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, cal, cargs, 5u);
        const uint32_t v = wf_b1_emit_load(fc, elem_irty, 0u, r_slot, 0u, wf_ir_meta_pack(slot_al, 0u));
        res = wf_b1_make_rval(v, elem_wty, 0u);
    }
    else if (op == WF_AV_CMPXCHG)
    {
        const uint32_t exp_ptr = wf_opt_ssa_freeze_read(fc->ssa, wf_b1_materialize_as(fc, args[1], void_ptr_ty));
        const uint32_t des_id = wf_b1_materialize_as(fc, args[2], elem_wty);
        if (nargs >= 4u && wf_b1_v_kind(args[3]) != WF_B1_V_IMM_I)
        {
            (void)wf_b1_materialize_as(fc, args[3], wf_ty_bool());
        }
        const uint32_t succ_id = nargs >= 5u ? wf_b1_materialize_as(fc, args[4], int_ty) : wf_b1_emit_iconst(fc, WF_IR_TY_I32, (uint64_t)__ATOMIC_SEQ_CST);
        const uint32_t fail_id = nargs >= 6u ? wf_b1_materialize_as(fc, args[5], int_ty) : wf_b1_emit_iconst(fc, WF_IR_TY_I32, (uint64_t)__ATOMIC_SEQ_CST);
        const uint32_t e_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t d_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t exp_v = wf_b1_emit_load(fc, elem_irty, 0u, exp_ptr, 0u, wf_ir_meta_pack(exp_al, 0u));
        (void)wf_b1_emit_store(fc, 0u, e_slot, exp_v, 0u, wf_ir_meta_pack(slot_al, 0u));
        (void)wf_b1_emit_store(fc, 0u, d_slot, des_id, 0u, wf_ir_meta_pack(slot_al, 0u));
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_compare_exchange", WF_IR_TY_I8);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_bool(), 0u);
        const WfB1Val cargs[6] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(e_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(d_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(succ_id, int_ty, 0u),
            wf_b1_make_rval(fail_id, int_ty, 0u),
        };
        const WfB1Val ok_b = wf_b1_emit_call(fc, cal, cargs, 6u);
        const uint32_t ok_v = wf_b1_materialize_rval(fc, ok_b);
        const uint32_t ok1 = wf_b1_emit_icmp(fc, WF_IR_ICMP_NE, ok_v, wf_b1_emit_iconst(fc, WF_IR_TY_I8, 0u));
        const uint32_t met = wf_b1_begin_failed(fc, ok1);
        const uint32_t cur_v = wf_b1_emit_load(fc, elem_irty, 0u, e_slot, 0u, wf_ir_meta_pack(slot_al, 0u));
        (void)wf_b1_emit_store(fc, 0u, exp_ptr, cur_v, 0u, wf_ir_meta_pack(exp_al, 0u));
        wf_b1_switch_bb(fc, met);
        res = wf_b1_make_rval(wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, ok1, none, none, 0u, 0u, 0u), wf_ty_bool(), 0u);
    }
    else
    {
        const bool ptr_arith = elem_irty == WF_IR_TY_PTR;
        const uint8_t rmw_irty = ptr_arith ? WF_IR_TY_I64 : elem_irty;
        const uint32_t val_id = wf_b1_materialize_as(fc, args[1], ptr_arith ? wf_ty_scalar(3u, false) : elem_wty);
        const uint32_t mo_id = nargs >= 3u ? wf_b1_materialize_as(fc, args[2], int_ty) : wf_b1_emit_iconst(fc, WF_IR_TY_I32, (uint64_t)__ATOMIC_SEQ_CST);
        const uint32_t old_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t new_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t load_sym = wf_b1_library_sym(fc->mc, "__atomic_load", WF_IR_TY_VOID);
        const WfB1Val load_cal = wf_b1_v_make_fn_sym(load_sym, 0u, wf_ty_void(), 0u);
        const uint32_t rel_id = wf_b1_emit_iconst(fc, WF_IR_TY_I32, (uint64_t)__ATOMIC_RELAXED);
        const WfB1Val largs[4] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(old_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(rel_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, load_cal, largs, 4u);
        const uint32_t loop_bb = wf_opt_ssa_new_block(fc->ssa);
        const uint32_t done_bb = wf_opt_ssa_new_block(fc->ssa);
        if (loop_bb == BUSTER_WF_IR_BB_NONE || done_bb == BUSTER_WF_IR_BB_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for atomic retry blocks");
        }
        else
        {
            const bool is_add = op == WF_AV_ADD_FETCH || op == WF_AV_FETCH_ADD;
            const bool is_sub = op == WF_AV_SUB_FETCH || op == WF_AV_FETCH_SUB;
            const bool is_or = op == WF_AV_OR_FETCH || op == WF_AV_FETCH_OR;
            const bool is_xor = op == WF_AV_XOR_FETCH || op == WF_AV_FETCH_XOR;
            const bool is_nand = op == WF_AV_NAND_FETCH || op == WF_AV_FETCH_NAND;
            const bool ret_new = op >= WF_AV_ADD_FETCH && op <= WF_AV_NAND_FETCH;
            const uint8_t alu_op = is_add ? WF_IR_OP_ADD : (is_sub ? WF_IR_OP_SUB : (is_or ? WF_IR_OP_OR : (is_xor ? WF_IR_OP_XOR : WF_IR_OP_AND)));
            wf_b1_switch_bb(fc, loop_bb);
            const uint32_t old_v = wf_b1_emit_load(fc, rmw_irty, 0u, old_slot, 0u, wf_ir_meta_pack(slot_al, 0u));
            uint32_t new_v = wf_b1_emit_op2(fc, alu_op, rmw_irty, old_v, val_id);
            if (is_nand)
            {
                new_v = wf_ty_is_bool(elem_wty) ? wf_b1_emit_iconst(fc, rmw_irty, 1u) : wf_b1_emit_op1(fc, WF_IR_OP_NOT, rmw_irty, new_v);
            }
            (void)wf_b1_emit_store(fc, 0u, new_slot, new_v, 0u, wf_ir_meta_pack(slot_al, 0u));
            const uint32_t cx_sym = wf_b1_library_sym(fc->mc, "__atomic_compare_exchange", WF_IR_TY_I8);
            const WfB1Val cx_cal = wf_b1_v_make_fn_sym(cx_sym, 0u, wf_ty_bool(), 0u);
            const WfB1Val cargs[6] = {
                wf_b1_make_rval(sz_id, size_ty, 0u),
                wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
                wf_b1_make_rval(old_slot, void_ptr_ty, 0u),
                wf_b1_make_rval(new_slot, void_ptr_ty, 0u),
                wf_b1_make_rval(mo_id, int_ty, 0u),
                wf_b1_make_rval(rel_id, int_ty, 0u),
            };
            const WfB1Val ok_b = wf_b1_emit_call(fc, cx_cal, cargs, 6u);
            const uint32_t ok_v = wf_b1_materialize_rval(fc, ok_b);
            const uint32_t ok1 = wf_b1_emit_icmp(fc, WF_IR_ICMP_NE, ok_v, wf_b1_emit_iconst(fc, WF_IR_TY_I8, 0u));
            wf_b1_emit_cond_br(fc, ok1, done_bb, loop_bb);
            wf_opt_ssa_set_block(fc->ssa, done_bb);
            fc->cur_terminated = false;
            uint32_t out_v = wf_b1_emit_load(fc, rmw_irty, 0u, ret_new ? new_slot : old_slot, 0u, wf_ir_meta_pack(slot_al, 0u));
            if (ptr_arith)
            {
                out_v = wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, out_v);
            }
            res = wf_b1_make_rval(out_v, elem_wty, 0u);
        }
    }
    return res;
}

// The libatomic function name for a 16-byte __atomic_* builtin KW, with a stable pointer for wf_b1_library_sym (#6679).
BUSTER_WF_COLD
static const char* wf_b1_atomic16_name(uint8_t kw)
{
    static const char* const names[8] = {
        "__atomic_load_16",
        "__atomic_store_16",
        "__atomic_exchange_16",
        "__atomic_fetch_add_16",
        "__atomic_fetch_sub_16",
        "__atomic_fetch_or_16",
        "__atomic_fetch_and_16",
        "__atomic_fetch_xor_16",
    };
    uint32_t idx = 0u;
    switch (kw)
    {
        case WF_TOK_KW_ATOMIC_LOAD_N: idx = 0u; break;
        case WF_TOK_KW_ATOMIC_STORE_N: idx = 1u; break;
        case WF_TOK_KW_ATOMIC_EXCHANGE_N: idx = 2u; break;
        case WF_TOK_KW_ATOMIC_ADD_FETCH:
        case WF_TOK_KW_ATOMIC_FETCH_ADD: idx = 3u; break;
        case WF_TOK_KW_ATOMIC_SUB_FETCH:
        case WF_TOK_KW_ATOMIC_FETCH_SUB: idx = 4u; break;
        case WF_TOK_KW_ATOMIC_FETCH_OR: idx = 5u; break;
        case WF_TOK_KW_ATOMIC_FETCH_AND: idx = 6u; break;
        case WF_TOK_KW_ATOMIC_FETCH_XOR: idx = 7u; break;
        default: break;
    }
    return names[idx];
}

// Lowers a 16-byte __int128 / unsigned __int128 __atomic_* builtin (other than cmpxchg) via a libatomic call (#6679).
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_atomic16_call(WfB1FnCtx* fc, uint8_t kw, uint32_t ptr_id, uint32_t elem_wty, const WfB1Val* args, uint32_t nargs)
{
    WfB1Val res = wf_b1_v_none();
    const uint32_t void_ptr_ty = wf_ty_ptr(wf_ty_void(), 0u);
    const uint32_t int_ty = wf_ty_scalar(2u, false);
    if (kw == WF_TOK_KW_ATOMIC_LOAD_N)
    {
        const uint32_t sym = wf_b1_library_sym(fc->mc, wf_b1_atomic16_name(kw), WF_IR_TY_I128);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, elem_wty, 0u);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[1], int_ty);
        const WfB1Val cargs[2] = {
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        res = wf_b1_emit_call(fc, cal, cargs, 2u);
    }
    else if (kw == WF_TOK_KW_ATOMIC_STORE_N && nargs >= 3u)
    {
        const uint32_t sym = wf_b1_library_sym(fc->mc, wf_b1_atomic16_name(kw), WF_IR_TY_VOID);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_void(), 0u);
        const uint32_t val_id = wf_b1_materialize_as(fc, args[1], elem_wty);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[2], int_ty);
        const WfB1Val cargs[3] = {
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(val_id, elem_wty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, cal, cargs, 3u);
        res = wf_b1_make_imm_i(0, wf_ty_void());
    }
    else if (nargs >= 3u)
    {
        const uint32_t sym = wf_b1_library_sym(fc->mc, wf_b1_atomic16_name(kw), WF_IR_TY_I128);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, elem_wty, 0u);
        const uint32_t val_id = wf_b1_materialize_as(fc, args[1], elem_wty);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[2], int_ty);
        const WfB1Val cargs[3] = {
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(val_id, elem_wty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        res = wf_b1_emit_call(fc, cal, cargs, 3u);
        if (wf_b1_ok(fc) && (kw == WF_TOK_KW_ATOMIC_ADD_FETCH || kw == WF_TOK_KW_ATOMIC_SUB_FETCH))
        {
            const uint8_t post_op = kw == WF_TOK_KW_ATOMIC_ADD_FETCH ? WF_IR_OP_ADD : WF_IR_OP_SUB;
            const uint32_t old_id = wf_b1_materialize_rval(fc, res);
            res = wf_b1_make_rval(wf_b1_emit_op2(fc, post_op, WF_IR_TY_I128, old_id, val_id), elem_wty, 0u);
        }
    }
    else
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_BUILTIN, "malformed atomic builtin argument count");
    }
    return res;
}

// Materializes non-immediate trailing arguments (weak and memory orders) of an __atomic_* builtin so volatile or
// atomic reads and type checks are never dropped (#6675).
BUSTER_WF_COLD
static void wf_b1_materialize_atomic_tail(WfB1FnCtx* fc, const WfB1Val* args, uint32_t start, uint32_t nargs, bool first_is_bool)
{
    for (uint32_t i = start; i < nargs; i += 1u)
    {
        if (wf_b1_v_kind(args[i]) != WF_B1_V_IMM_I)
        {
            const uint32_t dst_ty = (first_is_bool && i == start) ? wf_ty_bool() : wf_ty_scalar(2u, false);
            (void)wf_b1_materialize_as(fc, args[i], dst_ty);
        }
    }
}

BUSTER_WF_COLD
static WfB1Val wf_b1_emit_atomic_builtin(
    WfB1FnCtx* fc, uint8_t kw, const WfB1Val* args, const uint32_t* as, const uint32_t* ae, uint32_t nargs)
{
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc))
    {
        const uint32_t want = wf_atomic_kw_arity(kw);
        if (nargs != want)
        {
            const bool failed_before = fc->eng->failed;
            wf_b1_invalid(fc->eng, nargs < want ? "too few arguments to function call" : "too many arguments to function call");
            wf_b1_error_holds(fc->eng, failed_before);
        }
        else if (kw == WF_TOK_KW_SYNC_SYNCHRONIZE)
        {
            (void)wf_b1_emit_checked(fc, WF_IR_OP_FENCE, WF_IR_TY_VOID, wf_ir_pack_mo(WF_IR_MO_SEQ_CST),
                                     BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            res = wf_b1_make_imm_i(0, wf_ty_void());
        }
        else if (!wf_b1_fn_name_invalid(fc->eng, args[0]))
        {
            const uint32_t pty = (args[0].wf_ty & BUSTER_WF_TY_ARRAY) != 0u
                                     ? wf_ty_decay_array(fc->eng, args[0].wf_ty)
                                     : args[0].wf_ty;
            uint32_t elem_wty = 0u;
            const bool failed_before = fc->eng->failed;
            bool ok_ty = wf_b1_ok(fc) && !fc->eng->failed && wf_atomic_builtin_check_cold(fc->eng, kw, wf_ty_strip_bitfield(pty), &elem_wty);
            WfAtomicPtrInfo pinfo = { 0 };
            WfAtomicPtrInfo einfo = { 0 };
            if (ok_ty)
            {
                pinfo = wf_atomic_expr_pointee_info_cold(fc->eng, as[0], ae[0], elem_wty);
                ok_ty = wf_atomic_require_ptr_info_cold(fc->eng, pinfo);
                if (ok_ty && kw != WF_TOK_KW_ATOMIC_LOAD_N && wf_atomic_reject_const_cold(fc->eng, pinfo.is_const))
                {
                    ok_ty = false;
                }
            }
            if (ok_ty)
            {
                const WfType base_plain = wf_atomic_strip_pointee_cold(fc->eng, pinfo.target);
                const bool is_ptr_arith = (wf_type_is_pointer(base_plain) || wf_atomic_is_deep_ptr(fc->eng, base_plain.word)) &&
                                          (kw == WF_TOK_KW_ATOMIC_ADD_FETCH || kw == WF_TOK_KW_ATOMIC_SUB_FETCH ||
                                           kw == WF_TOK_KW_ATOMIC_FETCH_ADD || kw == WF_TOK_KW_ATOMIC_FETCH_SUB);
                if (kw == WF_TOK_KW_ATOMIC_CMPXCHG_N && nargs >= 6u)
                {
                    ok_ty = wf_atomic_check_aux_ptr_cold(fc->eng, as[1], ae[1], base_plain,
                                                         "atomic compare-exchange expected pointer has incompatible pointee type", &einfo) &&
                            wf_atomic_expr_assign_compat_cold(fc->eng, as[2], ae[2], base_plain,
                                                              "incompatible value type for atomic builtin") &&
                            wf_atomic_expr_assign_compat_cold(fc->eng, as[3], ae[3], wf_type_int(WF_RANK_BOOL, false),
                                                              "incompatible weak argument type for atomic builtin") &&
                            wf_atomic_expr_assign_compat_cold(fc->eng, as[4], ae[4], wf_type_int(WF_RANK_INT, false),
                                                              "incompatible memory order type for atomic builtin") &&
                            wf_atomic_expr_assign_compat_cold(fc->eng, as[5], ae[5], wf_type_int(WF_RANK_INT, false),
                                                              "incompatible memory order type for atomic builtin");
                }
                else if (kw == WF_TOK_KW_ATOMIC_LOAD_N)
                {
                    ok_ty = wf_atomic_expr_assign_compat_cold(fc->eng, as[1], ae[1], wf_type_int(WF_RANK_INT, false),
                                                              "incompatible memory order type for atomic builtin");
                }
                else if (nargs >= 3u)
                {
                    const WfType want_val = is_ptr_arith ? wf_type_of_word(wf_ty_scalar(3u, false)) : base_plain;
                    ok_ty = wf_atomic_expr_assign_compat_cold(fc->eng, as[1], ae[1], want_val,
                                                              "incompatible value type for atomic builtin") &&
                            wf_atomic_expr_assign_compat_cold(fc->eng, as[2], ae[2], wf_type_int(WF_RANK_INT, false),
                                                              "incompatible memory order type for atomic builtin");
                }
            }
            wf_b1_error_holds(fc->eng, failed_before);
            const uint32_t obj_align = ok_ty ? pinfo.align : 1u;
            const uint16_t exp_al = (ok_ty && kw == WF_TOK_KW_ATOMIC_CMPXCHG_N) ? wf_b1_clamp_align(einfo.align) : 1u;
            const uint8_t elem_irty = ok_ty ? wf_b1_ir_ty_from_wfty(fc->eng, elem_wty) : WF_IR_TY_VOID;
            const uint32_t obj_size = ok_ty ? wf_type_byte_size(fc->eng, elem_wty) : 0u;
            const uint16_t al = wf_b1_clamp_align(obj_align);
            const uint16_t vfl = (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[0]))) &
                                            BUSTER_WF_IR_F_VOLATILE);
            const int64_t raw_mo = (wf_b1_v_kind(args[nargs - 1u]) == WF_B1_V_IMM_I) ? wf_b1_v_imm(args[nargs - 1u]) : 5;
            if (!ok_ty)
            {
                res = wf_b1_v_none();
            }
            else if (obj_align < obj_size)
            {
                const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
                WfAtomicValOp op = WF_AV_LOAD;
                switch (kw)
                {
                    case WF_TOK_KW_ATOMIC_LOAD_N: op = WF_AV_LOAD; break;
                    case WF_TOK_KW_ATOMIC_STORE_N: op = WF_AV_STORE; break;
                    case WF_TOK_KW_ATOMIC_EXCHANGE_N: op = WF_AV_XCHG; break;
                    case WF_TOK_KW_ATOMIC_CMPXCHG_N: op = WF_AV_CMPXCHG; break;
                    case WF_TOK_KW_ATOMIC_ADD_FETCH: op = WF_AV_ADD_FETCH; break;
                    case WF_TOK_KW_ATOMIC_SUB_FETCH: op = WF_AV_SUB_FETCH; break;
                    case WF_TOK_KW_ATOMIC_FETCH_ADD: op = WF_AV_FETCH_ADD; break;
                    case WF_TOK_KW_ATOMIC_FETCH_SUB: op = WF_AV_FETCH_SUB; break;
                    case WF_TOK_KW_ATOMIC_FETCH_OR: op = WF_AV_FETCH_OR; break;
                    case WF_TOK_KW_ATOMIC_FETCH_AND: op = WF_AV_FETCH_AND; break;
                    case WF_TOK_KW_ATOMIC_FETCH_XOR: op = WF_AV_FETCH_XOR; break;
                    default: break;
                }
                res = wf_b1_emit_atomic_unaligned_cold(fc, op, ptr_id, elem_wty, elem_irty, obj_size, exp_al, args, nargs);
            }
            else if (kw == WF_TOK_KW_ATOMIC_CMPXCHG_N && nargs >= 6u && elem_irty == WF_IR_TY_I128)
            {
                const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
                const uint32_t exp_id = wf_b1_materialize_as(fc, args[1], wf_ty_ptr(wf_ty_void(), 0u));
                wf_b1_materialize_atomic_tail(fc, args, 3u, nargs, true);
                res = wf_b1_emit_cmpxchg16b(fc, ptr_id, exp_id, exp_al, args[2], elem_wty);
            }
            else if (elem_irty == WF_IR_TY_I128)
            {
                const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
                res = wf_b1_emit_atomic16_call(fc, kw, ptr_id, elem_wty, args, nargs);
            }
            else if (!(elem_irty == WF_IR_TY_I8 || elem_irty == WF_IR_TY_I16 || elem_irty == WF_IR_TY_I32 ||
                       elem_irty == WF_IR_TY_I64 || elem_irty == WF_IR_TY_PTR))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_BUILTIN, "unsupported atomic operand width");
            }
            else if (kw == WF_TOK_KW_ATOMIC_LOAD_N)
            {
                const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
                wf_b1_materialize_atomic_tail(fc, args, 1u, nargs, false);
                const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, true, false);
                const uint32_t v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_LOAD, elem_irty, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                                      ptr_id, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                      0u, 0u, wf_ir_meta_pack(al, 0u));
                res = wf_b1_make_rval(v, elem_wty, 0u);
            }
            else if (kw == WF_TOK_KW_ATOMIC_STORE_N && nargs >= 3u)
            {
                const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
                const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, true);
                const uint32_t val = wf_b1_materialize_as(fc, args[1], elem_wty);
                wf_b1_materialize_atomic_tail(fc, args, 2u, nargs, false);
                (void)wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_STORE, WF_IR_TY_VOID, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                         ptr_id, val, BUSTER_WF_IR_VAL_NONE, 0u, 0u, wf_ir_meta_pack(al, 0u));
                res = wf_b1_make_imm_i(0, wf_ty_void());
            }
            else if (kw == WF_TOK_KW_ATOMIC_CMPXCHG_N && nargs >= 6u)
            {
                const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
                const uint32_t exp_ptr = wf_opt_ssa_freeze_read(fc->ssa, wf_b1_materialize_as(fc, args[1], wf_ty_ptr(wf_ty_void(), 0u)));
                const uint16_t exp_vfl = (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[1]))) &
                                                    BUSTER_WF_IR_F_VOLATILE);
                const uint32_t des_v = wf_b1_materialize_as(fc, args[2], elem_wty);
                wf_b1_materialize_atomic_tail(fc, args, 3u, nargs, true);
                const uint32_t exp_v = wf_b1_emit_checked(fc, WF_IR_OP_LOAD, elem_irty, exp_vfl, exp_ptr,
                                                          BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                          0u, 0u, wf_ir_meta_pack(exp_al, 0u));
                const bool is_weak = (wf_b1_v_kind(args[3]) == WF_B1_V_IMM_I && wf_b1_v_imm(args[3]) != 0);
                const int64_t succ_mo_raw = wf_b1_v_kind(args[4]) == WF_B1_V_IMM_I ? wf_b1_v_imm(args[4]) : 5;
                const uint8_t mo = wf_b1_map_gcc_memorder(succ_mo_raw, false, false);
                const uint16_t fl = (uint16_t)(wf_ir_pack_mo(mo) | vfl | (is_weak ? BUSTER_WF_IR_F_ATOMIC_WEAK : 0u));
                const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_CAS, elem_irty, fl,
                                                          ptr_id, exp_v, des_v, 0u, 0u, wf_ir_meta_pack(al, 0u));
                const uint32_t eq1 = wf_b1_emit_checked(fc, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u,
                                                        old_v, exp_v, BUSTER_WF_IR_VAL_NONE, WF_IR_ICMP_EQ, 0u, 0u);
                const uint32_t met = wf_b1_begin_failed(fc, eq1);
                (void)wf_b1_emit_checked(fc, WF_IR_OP_STORE, WF_IR_TY_VOID, exp_vfl, exp_ptr, old_v, BUSTER_WF_IR_VAL_NONE,
                                         0u, 0u, wf_ir_meta_pack(exp_al, 0u));
                wf_b1_switch_bb(fc, met);
                const uint32_t b8 = wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u,
                                                       eq1, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                res = wf_b1_make_rval(b8, wf_ty_bool(), 0u);
            }
            else if (nargs >= 3u)
            {
                const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
                const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, false);
                uint8_t sub = WF_IR_RMW_XCHG;
                bool ret_new = false;
                uint8_t post_op = WF_IR_OP_ADD;
                switch (kw)
                {
                    case WF_TOK_KW_ATOMIC_EXCHANGE_N: sub = WF_IR_RMW_XCHG; break;
                    case WF_TOK_KW_ATOMIC_ADD_FETCH:
                        sub = WF_IR_RMW_ADD;
                        ret_new = true;
                        post_op = WF_IR_OP_ADD;
                        break;
                    case WF_TOK_KW_ATOMIC_SUB_FETCH:
                        sub = WF_IR_RMW_SUB;
                        ret_new = true;
                        post_op = WF_IR_OP_SUB;
                        break;
                    case WF_TOK_KW_ATOMIC_FETCH_ADD: sub = WF_IR_RMW_ADD; break;
                    case WF_TOK_KW_ATOMIC_FETCH_SUB: sub = WF_IR_RMW_SUB; break;
                    case WF_TOK_KW_ATOMIC_FETCH_OR: sub = WF_IR_RMW_OR; break;
                    case WF_TOK_KW_ATOMIC_FETCH_AND: sub = WF_IR_RMW_AND; break;
                    case WF_TOK_KW_ATOMIC_FETCH_XOR: sub = WF_IR_RMW_XOR; break;
                    default: break;
                }
                if (wf_ty_is_bool(elem_wty) && (sub == WF_IR_RMW_ADD || sub == WF_IR_RMW_SUB))
                {
                    const bool is_add = sub == WF_IR_RMW_ADD;
                    sub = is_add ? WF_IR_RMW_OR : WF_IR_RMW_XOR;
                    post_op = is_add ? WF_IR_OP_OR : WF_IR_OP_XOR;
                }
                const bool ptr_arith = elem_irty == WF_IR_TY_PTR && sub != WF_IR_RMW_XCHG;
                const uint8_t rmw_irty = ptr_arith ? WF_IR_TY_I64 : elem_irty;
                const uint32_t val = wf_b1_materialize_as(fc, args[1], ptr_arith ? wf_ty_scalar(3u, false) : elem_wty);
                wf_b1_materialize_atomic_tail(fc, args, 2u, nargs, false);
                const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, rmw_irty, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                                          ptr_id, val, BUSTER_WF_IR_VAL_NONE,
                                                          wf_ir_aux_pack(sub, 0u), 0u, wf_ir_meta_pack(al, 0u));
                uint32_t out_v = old_v;
                if (ret_new)
                {
                    out_v = wf_b1_emit_checked(fc, post_op, rmw_irty, 0u, old_v, val, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                }
                if (ptr_arith)
                {
                    out_v = wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, out_v);
                }
                res = wf_b1_make_rval(out_v, elem_wty, 0u);
            }
            else
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_BUILTIN, "malformed atomic builtin argument count");
            }
        }
        else
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_BUILTIN, "atomic builtin missing arguments");
        }
    }
    return res;
}

// Emits a libatomic call for generic sized __atomic_load, __atomic_store, __atomic_exchange, or __atomic_compare_exchange in B1 (#5565).
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_named_atomic_generic_lib(
    WfB1FnCtx* fc, WfAtomicBuiltinKind kind, uint32_t obj_size, const uint32_t* ptr_ids, const WfB1Val* args)
{
    WfB1Val res = wf_b1_make_imm_i(0, wf_ty_void());
    const uint32_t size_ty = wf_ty_scalar(3u, true);
    const uint32_t void_ptr_ty = wf_ty_ptr(wf_ty_void(), 0u);
    const uint32_t int_ty = wf_ty_scalar(2u, false);
    const uint32_t sz_id = wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)obj_size);
    if (kind == WF_AB_LOAD || kind == WF_AB_STORE)
    {
        const uint32_t sym = wf_b1_library_sym(fc->mc, kind == WF_AB_LOAD ? "__atomic_load" : "__atomic_store", WF_IR_TY_VOID);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_void(), 0u);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[2], int_ty);
        const WfB1Val cargs[4] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_ids[0], void_ptr_ty, 0u),
            wf_b1_make_rval(ptr_ids[1], void_ptr_ty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, cal, cargs, 4u);
    }
    else if (kind == WF_AB_EXCHANGE)
    {
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_exchange", WF_IR_TY_VOID);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_void(), 0u);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[3], int_ty);
        const WfB1Val cargs[5] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_ids[0], void_ptr_ty, 0u),
            wf_b1_make_rval(ptr_ids[1], void_ptr_ty, 0u),
            wf_b1_make_rval(ptr_ids[2], void_ptr_ty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, cal, cargs, 5u);
    }
    else
    {
        wf_b1_materialize_atomic_tail(fc, args, 3u, 4u, true);
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_compare_exchange", WF_IR_TY_I8);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_bool(), 0u);
        const uint32_t succ_id = wf_b1_materialize_as(fc, args[4], int_ty);
        const uint32_t fail_id = wf_b1_materialize_as(fc, args[5], int_ty);
        const WfB1Val cargs[6] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_ids[0], void_ptr_ty, 0u),
            wf_b1_make_rval(ptr_ids[1], void_ptr_ty, 0u),
            wf_b1_make_rval(ptr_ids[2], void_ptr_ty, 0u),
            wf_b1_make_rval(succ_id, int_ty, 0u),
            wf_b1_make_rval(fail_id, int_ty, 0u),
        };
        res = wf_b1_emit_call(fc, cal, cargs, 6u);
    }
    return res;
}

// Lowers a named GNU __atomic_* builtin (other than always_lock_free/is_lock_free) to B1 SSA IR (#5565).
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_named_atomic_cold(
    WfB1FnCtx* fc, const WfAtomicBuiltin* ab, const WfB1Val* args, const uint32_t* as, const uint32_t* ae, uint32_t nargs)
{
    WfB1Val res = wf_b1_make_imm_i(0, ab->ret == WF_AB_RET_VOID ? wf_ty_void() : wf_ty_bool());
    const WfAtomicBuiltinKind kind = (WfAtomicBuiltinKind)ab->kind;
    const uint32_t int_ty = wf_ty_scalar(2u, false);
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const bool failed_before = fc->eng->failed;

    if (!wf_b1_ok(fc) || fc->eng->failed)
    {
        res = wf_b1_v_none();
    }
    else if (kind == WF_AB_THREAD_FENCE || kind == WF_AB_SIGNAL_FENCE)
    {
        if (wf_atomic_expr_assign_compat_cold(fc->eng, as[0], ae[0], wf_type_int(WF_RANK_INT, false),
                                              "incompatible memory order type for atomic builtin"))
        {
            const bool is_imm = wf_b1_v_kind(args[0]) == WF_B1_V_IMM_I;
            const int64_t raw_mo = is_imm ? wf_b1_v_imm(args[0]) : 5;
            wf_b1_materialize_atomic_tail(fc, args, 0u, 1u, false);
            if (kind == WF_AB_THREAD_FENCE && (!is_imm || raw_mo == __ATOMIC_SEQ_CST))
            {
                (void)wf_b1_emit_checked(fc, WF_IR_OP_FENCE, WF_IR_TY_VOID, wf_ir_pack_mo(WF_IR_MO_SEQ_CST),
                                         none, none, none, 0u, 0u, 0u);
            }
            else
            {
                (void)wf_b1_emit_checked(fc, WF_IR_OP_INLINE_ASM, WF_IR_TY_VOID, BUSTER_WF_IR_F_VOLATILE,
                                         none, none, none, 0u, 0u, 0u);
            }
        }
        else
        {
            res = wf_b1_v_none();
        }
    }
    else if (kind == WF_AB_TEST_AND_SET || kind == WF_AB_CLEAR)
    {
        const bool is_fn_sym = wf_b1_v_kind(args[0]) == WF_B1_V_FN_SYM;
        const uint32_t pty = is_fn_sym
                                 ? wf_b1_fn_ptr_type(fc, args[0])
                                 : ((args[0].wf_ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(fc->eng, args[0].wf_ty) : args[0].wf_ty);
        const bool ok_ptr = wf_atomic_any_ptr_check_cold(fc->eng, wf_ty_strip_bitfield(pty), true);
        WfAtomicPtrInfo pinfo = { 0 };
        bool ok_ts = ok_ptr;
        if (ok_ts)
        {
            pinfo = wf_atomic_expr_pointee_info_cold(fc->eng, as[0], ae[0], 0u);
            ok_ts = wf_atomic_require_ptr_info_cold(fc->eng, pinfo) &&
                    !wf_atomic_reject_const_cold(fc->eng, pinfo.is_const) &&
                    wf_atomic_expr_assign_compat_cold(fc->eng, as[1], ae[1], wf_type_int(WF_RANK_INT, false),
                                                      "incompatible memory order type for atomic builtin");
        }
        if (ok_ts)
        {
            const uint32_t ptr_id = is_fn_sym ? wf_b1_addr_of(fc, args[0]) : wf_b1_materialize_rval(fc, args[0]);
            const uint16_t vfl = (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[0]))) &
                                            BUSTER_WF_IR_F_VOLATILE);
            const bool is_imm = wf_b1_v_kind(args[1]) == WF_B1_V_IMM_I;
            const int64_t raw_mo = is_imm ? wf_b1_v_imm(args[1]) : 5;
            wf_b1_materialize_atomic_tail(fc, args, 1u, 2u, false);
            if (kind == WF_AB_TEST_AND_SET)
            {
                const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, false);
                const uint32_t one = wf_b1_emit_iconst(fc, WF_IR_TY_I8, 1u);
                const uint32_t old = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, WF_IR_TY_I8, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                                        ptr_id, one, none, wf_ir_aux_pack(WF_IR_RMW_XCHG, 0u), 0u, wf_ir_meta_pack(1u, 0u));
                const uint32_t zero = wf_b1_emit_iconst(fc, WF_IR_TY_I8, 0u);
                const uint32_t nz = wf_b1_emit_checked(fc, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, old, zero, none, WF_IR_ICMP_NE, 0u, 0u);
                res = wf_b1_make_rval(wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, nz, none, none, 0u, 0u, 0u), wf_ty_bool(), 0u);
            }
            else
            {
                const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, true);
                const uint32_t zero = wf_b1_emit_iconst(fc, WF_IR_TY_I8, 0u);
                (void)wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_STORE, WF_IR_TY_VOID, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                         ptr_id, zero, none, 0u, 0u, wf_ir_meta_pack(1u, 0u));
            }
        }
        else
        {
            res = wf_b1_v_none();
        }
    }
    else if (kind <= WF_AB_FETCH_NAND)
    {
        const uint32_t pty = (args[0].wf_ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(fc->eng, args[0].wf_ty) : args[0].wf_ty;
        uint32_t elem_wty = 0u;
        WfAtomicPtrInfo pinfo = { 0 };
        bool ok_rmw = !wf_b1_fn_name_invalid(fc->eng, args[0]) && wf_atomic_bitrmw_check_cold(fc->eng, wf_ty_strip_bitfield(pty), &elem_wty);
        if (ok_rmw)
        {
            pinfo = wf_atomic_expr_pointee_info_cold(fc->eng, as[0], ae[0], elem_wty);
            ok_rmw = wf_atomic_require_ptr_info_cold(fc->eng, pinfo) && !wf_atomic_reject_const_cold(fc->eng, pinfo.is_const);
        }
        if (ok_rmw)
        {
            const WfType base_plain = wf_atomic_strip_pointee_cold(fc->eng, pinfo.target);
            ok_rmw = wf_atomic_expr_assign_compat_cold(fc->eng, as[1], ae[1], base_plain,
                                                       "incompatible value type for atomic builtin") &&
                     wf_atomic_expr_assign_compat_cold(fc->eng, as[2], ae[2], wf_type_int(WF_RANK_INT, false),
                                                       "incompatible memory order type for atomic builtin");
        }
        if (ok_rmw)
        {
            const uint32_t obj_align = pinfo.align;
            const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
            const uint8_t elem_irty = wf_b1_ir_ty_from_wfty(fc->eng, elem_wty);
            const uint32_t obj_size = wf_type_byte_size(fc->eng, elem_wty);
            if (obj_align < obj_size)
            {
                static const WfAtomicValOp map_op[5] = {
                    WF_AV_AND_FETCH, WF_AV_OR_FETCH, WF_AV_XOR_FETCH, WF_AV_NAND_FETCH, WF_AV_FETCH_NAND,
                };
                res = wf_b1_emit_atomic_unaligned_cold(fc, map_op[kind], ptr_id, elem_wty, elem_irty, obj_size, 1u, args, nargs);
            }
            else if (elem_irty == WF_IR_TY_I128)
            {
                static const char* const fn16[5] = {
                    "__atomic_fetch_and_16",
                    "__atomic_fetch_or_16",
                    "__atomic_fetch_xor_16",
                    "__atomic_fetch_nand_16",
                    "__atomic_fetch_nand_16",
                };
                const uint32_t void_ptr_ty = wf_ty_ptr(wf_ty_void(), 0u);
                const uint32_t sym = wf_b1_library_sym(fc->mc, fn16[kind], WF_IR_TY_I128);
                const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, elem_wty, 0u);
                const uint32_t val_id = wf_b1_materialize_as(fc, args[1], elem_wty);
                const uint32_t mo_id = wf_b1_materialize_as(fc, args[2], int_ty);
                const WfB1Val cargs[3] = {
                    wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
                    wf_b1_make_rval(val_id, elem_wty, 0u),
                    wf_b1_make_rval(mo_id, int_ty, 0u),
                };
                res = wf_b1_emit_call(fc, cal, cargs, 3u);
                if (wf_b1_ok(fc) && kind != WF_AB_FETCH_NAND)
                {
                    const uint32_t old_id = wf_b1_materialize_rval(fc, res);
                    const uint8_t post_op = kind == WF_AB_OR_FETCH ? WF_IR_OP_OR : (kind == WF_AB_XOR_FETCH ? WF_IR_OP_XOR : WF_IR_OP_AND);
                    uint32_t out_v = wf_b1_emit_op2(fc, post_op, WF_IR_TY_I128, old_id, val_id);
                    if (kind == WF_AB_NAND_FETCH)
                    {
                        out_v = wf_b1_emit_op1(fc, WF_IR_OP_NOT, WF_IR_TY_I128, out_v);
                    }
                    res = wf_b1_make_rval(out_v, elem_wty, 0u);
                }
            }
            else if (wf_ty_is_bool(elem_wty) && (kind == WF_AB_NAND_FETCH || kind == WF_AB_FETCH_NAND))
            {
                const uint16_t al = wf_b1_clamp_align(obj_align);
                const uint16_t vfl = (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[0]))) &
                                                BUSTER_WF_IR_F_VOLATILE);
                (void)wf_b1_materialize_as(fc, args[1], elem_wty);
                const bool is_imm = wf_b1_v_kind(args[2]) == WF_B1_V_IMM_I;
                const int64_t raw_mo = is_imm ? wf_b1_v_imm(args[2]) : 5;
                wf_b1_materialize_atomic_tail(fc, args, 2u, 3u, false);
                const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, false);
                const uint32_t one = wf_b1_emit_iconst(fc, WF_IR_TY_I8, 1u);
                const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, WF_IR_TY_I8, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                                          ptr_id, one, none, wf_ir_aux_pack(WF_IR_RMW_XCHG, 0u), 0u, wf_ir_meta_pack(al, 0u));
                uint32_t out_v = one;
                if (kind == WF_AB_FETCH_NAND)
                {
                    const uint32_t zero = wf_b1_emit_iconst(fc, WF_IR_TY_I8, 0u);
                    const uint32_t nz = wf_b1_emit_checked(fc, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, old_v, zero, none, WF_IR_ICMP_NE, 0u, 0u);
                    out_v = wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, nz, none, none, 0u, 0u, 0u);
                }
                res = wf_b1_make_rval(out_v, elem_wty, 0u);
            }
            else
            {
                const uint16_t al = wf_b1_clamp_align(obj_align);
                const uint16_t vfl = (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[0]))) &
                                                BUSTER_WF_IR_F_VOLATILE);
                const uint32_t val = wf_b1_materialize_as(fc, args[1], elem_wty);
                const bool is_imm = wf_b1_v_kind(args[2]) == WF_B1_V_IMM_I;
                const int64_t raw_mo = is_imm ? wf_b1_v_imm(args[2]) : 5;
                wf_b1_materialize_atomic_tail(fc, args, 2u, 3u, false);
                const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, false);
                const uint8_t sub = kind == WF_AB_AND_FETCH ? WF_IR_RMW_AND
                                    : (kind == WF_AB_OR_FETCH ? WF_IR_RMW_OR
                                       : (kind == WF_AB_XOR_FETCH ? WF_IR_RMW_XOR : WF_IR_RMW_NAND));
                const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, elem_irty, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                                          ptr_id, val, none, wf_ir_aux_pack(sub, 0u), 0u, wf_ir_meta_pack(al, 0u));
                uint32_t out_v = old_v;
                if (kind != WF_AB_FETCH_NAND)
                {
                    const uint8_t post_op = kind == WF_AB_OR_FETCH ? WF_IR_OP_OR : (kind == WF_AB_XOR_FETCH ? WF_IR_OP_XOR : WF_IR_OP_AND);
                    out_v = wf_b1_emit_op2(fc, post_op, elem_irty, old_v, val);
                    if (kind == WF_AB_NAND_FETCH)
                    {
                        out_v = wf_b1_emit_op1(fc, WF_IR_OP_NOT, elem_irty, out_v);
                    }
                }
                res = wf_b1_make_rval(out_v, elem_wty, 0u);
            }
        }
    }
    else
    {
        // Generic pointer forms: load, store, exchange, compare_exchange.
        const uint32_t nptrs = (kind == WF_AB_LOAD || kind == WF_AB_STORE) ? 2u : 3u;
        const uint32_t void_ptr_ty = wf_ty_ptr(wf_ty_void(), 0u);
        uint32_t ptr_ids[3] = { none, none, none };
        uint32_t ptr_aligns[3] = { 1u, 1u, 1u };
        uint32_t obj_size = 0u;
        WfType base_plain = wf_type_of_word(0u);
        const uint32_t pty0 = (args[0].wf_ty & BUSTER_WF_TY_ARRAY) != 0u ? wf_ty_decay_array(fc->eng, args[0].wf_ty) : args[0].wf_ty;
        uint32_t elem_ty0 = 0u;
        bool ok = !wf_b1_fn_name_invalid(fc->eng, args[0]) &&
                  wf_atomic_generic_check_cold(fc->eng, wf_ty_strip_bitfield(pty0), &elem_ty0, &obj_size);
        if (ok)
        {
            const WfAtomicPtrInfo p0 = wf_atomic_expr_pointee_info_cold(fc->eng, as[0], ae[0], elem_ty0);
            ok = wf_atomic_require_ptr_info_cold(fc->eng, p0);
            if (ok && kind != WF_AB_LOAD && wf_atomic_reject_const_cold(fc->eng, p0.is_const))
            {
                ok = false;
            }
            if (ok)
            {
                ptr_aligns[0] = p0.align;
                base_plain = wf_atomic_strip_pointee_cold(fc->eng, p0.target);
                ptr_ids[0] = wf_b1_materialize_rval(fc, args[0]);
            }
        }
        for (uint32_t k = 1u; k < nptrs && ok && wf_b1_ok(fc) && !fc->eng->failed; k += 1u)
        {
            WfAtomicPtrInfo ak = { 0 };
            ok = wf_atomic_check_aux_ptr_cold(fc->eng, as[k], ae[k], base_plain,
                                              "atomic builtin pointer operands have incompatible pointee types", &ak);
            if (ok)
            {
                ptr_aligns[k] = ak.align;
                ptr_ids[k] = wf_b1_materialize_as(fc, args[k], void_ptr_ty);
            }
        }
        for (uint32_t k = nptrs; k < nargs && ok && wf_b1_ok(fc) && !fc->eng->failed; k += 1u)
        {
            const WfType want = (kind == WF_AB_COMPARE_EXCHANGE && k == 3u) ? wf_type_int(WF_RANK_BOOL, false) : wf_type_int(WF_RANK_INT, false);
            ok = wf_atomic_expr_assign_compat_cold(fc->eng, as[k], ae[k], want, "incompatible memory order type for atomic builtin");
        }
        if (ok && wf_b1_ok(fc) && !fc->eng->failed)
        {
            const bool is_inline = (obj_size == 1u || obj_size == 2u || obj_size == 4u || obj_size == 8u) && ptr_aligns[0] >= obj_size;
            if (is_inline)
            {
                const uint8_t irty = obj_size == 1u ? WF_IR_TY_I8 : (obj_size == 2u ? WF_IR_TY_I16 : (obj_size == 4u ? WF_IR_TY_I32 : WF_IR_TY_I64));
                const uint16_t al0 = wf_b1_clamp_align(ptr_aligns[0]);
                const uint16_t al1 = wf_b1_clamp_align(ptr_aligns[1]);
                const uint16_t al2 = nptrs > 2u ? wf_b1_clamp_align(ptr_aligns[2]) : 1u;
                const uint16_t vfl0 = (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[0]))) & BUSTER_WF_IR_F_VOLATILE);
                const uint16_t vfl1 = (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[1]))) & BUSTER_WF_IR_F_VOLATILE);
                const uint16_t vfl2 = nptrs > 2u ? (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[2]))) & BUSTER_WF_IR_F_VOLATILE) : 0u;
                if (kind == WF_AB_COMPARE_EXCHANGE)
                {
                    const uint32_t exp_ptr = wf_opt_ssa_freeze_read(fc->ssa, ptr_ids[1]);
                    wf_b1_materialize_atomic_tail(fc, args, 3u, 6u, true);
                    const uint32_t des_v = wf_b1_emit_checked(fc, WF_IR_OP_LOAD, irty, vfl2, ptr_ids[2], none, none, 0u, 0u, wf_ir_meta_pack(al2, 0u));
                    const uint32_t exp_v = wf_b1_emit_checked(fc, WF_IR_OP_LOAD, irty, vfl1, exp_ptr, none, none, 0u, 0u, wf_ir_meta_pack(al1, 0u));
                    const bool is_weak = wf_b1_v_kind(args[3]) == WF_B1_V_IMM_I && wf_b1_v_imm(args[3]) != 0;
                    const int64_t succ_raw = wf_b1_v_kind(args[4]) == WF_B1_V_IMM_I ? wf_b1_v_imm(args[4]) : 5;
                    const uint8_t mo = wf_b1_map_gcc_memorder(succ_raw, false, false);
                    const uint16_t fl = (uint16_t)(wf_ir_pack_mo(mo) | vfl0 | (is_weak ? BUSTER_WF_IR_F_ATOMIC_WEAK : 0u));
                    const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_CAS, irty, fl, ptr_ids[0], exp_v, des_v, 0u, 0u, wf_ir_meta_pack(al0, 0u));
                    const uint32_t eq1 = wf_b1_emit_checked(fc, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, old_v, exp_v, none, WF_IR_ICMP_EQ, 0u, 0u);
                    const uint32_t met = wf_b1_begin_failed(fc, eq1);
                    (void)wf_b1_emit_checked(fc, WF_IR_OP_STORE, WF_IR_TY_VOID, vfl1, exp_ptr, old_v, none, 0u, 0u, wf_ir_meta_pack(al1, 0u));
                    wf_b1_switch_bb(fc, met);
                    res = wf_b1_make_rval(wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, eq1, none, none, 0u, 0u, 0u), wf_ty_bool(), 0u);
                }
                else
                {
                    const bool is_imm = wf_b1_v_kind(args[nptrs]) == WF_B1_V_IMM_I;
                    const int64_t raw_mo = is_imm ? wf_b1_v_imm(args[nptrs]) : 5;
                    wf_b1_materialize_atomic_tail(fc, args, nptrs, nptrs + 1u, false);
                    if (kind == WF_AB_LOAD)
                    {
                        const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, true, false);
                        const uint32_t v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_LOAD, irty, (uint16_t)(wf_ir_pack_mo(mo) | vfl0), ptr_ids[0], none, none, 0u, 0u, wf_ir_meta_pack(al0, 0u));
                        (void)wf_b1_emit_store(fc, vfl1, ptr_ids[1], v, 0u, wf_ir_meta_pack(al1, 0u));
                    }
                    else if (kind == WF_AB_STORE)
                    {
                        const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, true);
                        const uint32_t v = wf_b1_emit_checked(fc, WF_IR_OP_LOAD, irty, vfl1, ptr_ids[1], none, none, 0u, 0u, wf_ir_meta_pack(al1, 0u));
                        (void)wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_STORE, WF_IR_TY_VOID, (uint16_t)(wf_ir_pack_mo(mo) | vfl0), ptr_ids[0], v, none, 0u, 0u, wf_ir_meta_pack(al0, 0u));
                    }
                    else
                    {
                        const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, false);
                        const uint32_t v = wf_b1_emit_checked(fc, WF_IR_OP_LOAD, irty, vfl1, ptr_ids[1], none, none, 0u, 0u, wf_ir_meta_pack(al1, 0u));
                        const uint32_t old = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, irty, (uint16_t)(wf_ir_pack_mo(mo) | vfl0),
                                                                ptr_ids[0], v, none, wf_ir_aux_pack(WF_IR_RMW_XCHG, 0u), 0u, wf_ir_meta_pack(al0, 0u));
                        (void)wf_b1_emit_store(fc, vfl2, ptr_ids[2], old, 0u, wf_ir_meta_pack(al2, 0u));
                    }
                }
            }
            else
            {
                res = wf_b1_emit_named_atomic_generic_lib(fc, kind, obj_size, ptr_ids, args);
            }
        }
    }
    wf_b1_error_holds(fc->eng, failed_before);
    return res;
}

// Lowers a 16-byte __int128 / unsigned __int128 __sync_* builtin via WF_X86_CMPXCHG16B when cx16 is enabled (#5565).
// Caller must freeze enclosing live values before calling when a loop block will be created (non-CAS ops).
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_sync16_cold(WfB1FnCtx* fc, const WfSyncBuiltin* sb, uint32_t ptr_id, uint32_t elem_wty,
                                      const WfB1Val* args, uint32_t nargs)
{
    WfB1Val res = wf_b1_v_none();
    const WfSyncBuiltinKind kind = (WfSyncBuiltinKind)sb->kind;
    if ((fc->mc->mod->isa & BUSTER_WF_ISA_CX16) == 0u)
    {
        const bool was_failed = fc->eng->failed;
        wf_fail_cold(fc->eng, "__sync builtin on 16-byte operand requires cmpxchg16b");
        wf_b1_error_holds(fc->eng, was_failed);
    }
    else if ((kind == WF_SYNC_BOOL_CAS || kind == WF_SYNC_VAL_CAS) && nargs >= 3u)
    {
        const uint32_t old_v = wf_b1_materialize_as(fc, args[1], elem_wty);
        const uint32_t new_v = wf_b1_materialize_as(fc, args[2], elem_wty);
        const uint32_t old_lo = wf_b1_emit_op1(fc, WF_IR_OP_I128_LO, WF_IR_TY_I64, old_v);
        const uint32_t old_hi = wf_b1_emit_op1(fc, WF_IR_OP_I128_HI, WF_IR_TY_I64, old_v);
        const uint32_t block = wf_opt_ssa_emit_stack(fc->ssa, 40u, 16u);
        const uint32_t words[5] = {
            old_lo,
            old_hi,
            wf_b1_emit_op1(fc, WF_IR_OP_I128_LO, WF_IR_TY_I64, new_v),
            wf_b1_emit_op1(fc, WF_IR_OP_I128_HI, WF_IR_TY_I64, new_v),
            wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, ptr_id),
        };
        for (uint32_t i = 0u; i < 5u; i += 1u)
        {
            (void)wf_b1_emit_store(fc, 0u, wf_b1_emit_ptradd_const(fc, block, 8 * (int64_t)i), words[i], 0u, wf_ir_meta_pack(8u, 0u));
        }
        wf_b1_emit_x86_sys(fc, WF_X86_CMPXCHG16B, block);
        const uint32_t lo = wf_b1_word_at(fc, block, 0u);
        const uint32_t hi = wf_b1_word_at(fc, block, 8u);
        if (kind == WF_SYNC_BOOL_CAS)
        {
            const uint32_t differ = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I64,
                                                   wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I64, lo, old_lo),
                                                   wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I64, hi, old_hi));
            const uint32_t same = wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, differ, wf_b1_emit_iconst(fc, WF_IR_TY_I64, 0u));
            const uint32_t b8 = wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, same,
                                                   BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            res = wf_b1_make_rval(b8, wf_ty_bool(), 0u);
        }
        else
        {
            res = wf_b1_make_rval(wf_b1_emit_op2(fc, WF_IR_OP_I128_MAKE, WF_IR_TY_I128, lo, hi), elem_wty, 0u);
        }
    }
    else
    {
        ptr_id = wf_opt_ssa_freeze_read(fc->ssa, ptr_id);
        const uint32_t rhs = kind != WF_SYNC_LOCK_RELEASE && nargs >= 2u
                                 ? wf_opt_ssa_freeze_read(fc->ssa, wf_b1_materialize_as(fc, args[1], elem_wty))
                                 : BUSTER_WF_IR_VAL_NONE;
        const uint32_t block = wf_opt_ssa_emit_stack(fc->ssa, 40u, 16u);
        const uint32_t seed_lo = wf_b1_word_at(fc, ptr_id, 0u);
        const uint32_t seed_hi = wf_b1_word_at(fc, ptr_id, 8u);
        (void)wf_b1_emit_store(fc, 0u, block, seed_lo, 0u, wf_ir_meta_pack(8u, 0u));
        (void)wf_b1_emit_store(fc, 0u, wf_b1_emit_ptradd_const(fc, block, 8), seed_hi, 0u, wf_ir_meta_pack(8u, 0u));
        (void)wf_b1_emit_store(fc, 0u, wf_b1_emit_ptradd_const(fc, block, 32),
                               wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, ptr_id), 0u, wf_ir_meta_pack(8u, 0u));
        const uint32_t loop_bb = wf_opt_ssa_new_block(fc->ssa);
        const uint32_t done_bb = wf_opt_ssa_new_block(fc->ssa);
        if (loop_bb == BUSTER_WF_IR_BB_NONE || done_bb == BUSTER_WF_IR_BB_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for a 16-byte __sync loop");
        }
        else
        {
            wf_b1_switch_bb(fc, loop_bb);
            const uint32_t cur_lo = wf_b1_word_at(fc, block, 0u);
            const uint32_t cur_hi = wf_b1_word_at(fc, block, 8u);
            const uint32_t cur = wf_b1_emit_op2(fc, WF_IR_OP_I128_MAKE, WF_IR_TY_I128, cur_lo, cur_hi);
            uint32_t next = cur;
            uint32_t next_lo = 0u;
            uint32_t next_hi = 0u;
            if (kind == WF_SYNC_LOCK_RELEASE)
            {
                next_lo = wf_b1_emit_iconst(fc, WF_IR_TY_I64, 0u);
                next_hi = next_lo;
            }
            else
            {
                if (kind == WF_SYNC_LOCK_TEST_AND_SET)
                {
                    next = rhs;
                }
                else if (kind == WF_SYNC_FETCH_AND_ADD || kind == WF_SYNC_ADD_AND_FETCH)
                {
                    next = wf_b1_emit_op2(fc, WF_IR_OP_ADD, WF_IR_TY_I128, cur, rhs);
                }
                else if (kind == WF_SYNC_FETCH_AND_SUB || kind == WF_SYNC_SUB_AND_FETCH)
                {
                    next = wf_b1_emit_op2(fc, WF_IR_OP_SUB, WF_IR_TY_I128, cur, rhs);
                }
                else if (kind == WF_SYNC_FETCH_AND_OR || kind == WF_SYNC_OR_AND_FETCH)
                {
                    next = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I128, cur, rhs);
                }
                else if (kind == WF_SYNC_FETCH_AND_AND || kind == WF_SYNC_AND_AND_FETCH)
                {
                    next = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I128, cur, rhs);
                }
                else if (kind == WF_SYNC_FETCH_AND_XOR || kind == WF_SYNC_XOR_AND_FETCH)
                {
                    next = wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I128, cur, rhs);
                }
                else
                {
                    const uint32_t andv = wf_b1_emit_op2(fc, WF_IR_OP_AND, WF_IR_TY_I128, cur, rhs);
                    next = wf_b1_emit_op1(fc, WF_IR_OP_NOT, WF_IR_TY_I128, andv);
                }
                next_lo = wf_b1_emit_op1(fc, WF_IR_OP_I128_LO, WF_IR_TY_I64, next);
                next_hi = wf_b1_emit_op1(fc, WF_IR_OP_I128_HI, WF_IR_TY_I64, next);
            }
            (void)wf_b1_emit_store(fc, 0u, wf_b1_emit_ptradd_const(fc, block, 16), next_lo, 0u, wf_ir_meta_pack(8u, 0u));
            (void)wf_b1_emit_store(fc, 0u, wf_b1_emit_ptradd_const(fc, block, 24), next_hi, 0u, wf_ir_meta_pack(8u, 0u));
            wf_b1_emit_x86_sys(fc, WF_X86_CMPXCHG16B, block);
            const uint32_t obs_lo = wf_b1_word_at(fc, block, 0u);
            const uint32_t obs_hi = wf_b1_word_at(fc, block, 8u);
            const uint32_t differ = wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I64,
                                                   wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I64, obs_lo, cur_lo),
                                                   wf_b1_emit_op2(fc, WF_IR_OP_XOR, WF_IR_TY_I64, obs_hi, cur_hi));
            const uint32_t same = wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, differ, wf_b1_emit_iconst(fc, WF_IR_TY_I64, 0u));
            wf_b1_emit_cond_br(fc, same, done_bb, loop_bb);
            wf_opt_ssa_set_block(fc->ssa, done_bb);
            fc->cur_terminated = false;
            if (kind == WF_SYNC_LOCK_RELEASE)
            {
                res = wf_b1_make_imm_i(0, wf_ty_void());
            }
            else
            {
                const bool ret_new = kind >= WF_SYNC_ADD_AND_FETCH && kind <= WF_SYNC_NAND_AND_FETCH;
                res = wf_b1_make_rval(ret_new ? next : cur, elem_wty, 0u);
            }
        }
    }
    return res;
}

// Lowers one of the 16 legacy __sync_* builtins in B1 (#5565).
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_sync_builtin_cold(
    WfB1FnCtx* fc, const WfSyncBuiltin* sb, const WfB1Val* args, const uint32_t* as, const uint32_t* ae, uint32_t nargs)
{
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc) && nargs >= (uint32_t)sb->least && !wf_b1_fn_name_invalid(fc->eng, args[0]))
    {
        const WfSyncBuiltinKind kind = (WfSyncBuiltinKind)sb->kind;
        const uint32_t pty = (args[0].wf_ty & BUSTER_WF_TY_ARRAY) != 0u
                                 ? wf_ty_decay_array(fc->eng, args[0].wf_ty)
                                 : args[0].wf_ty;
        uint32_t elem_wty = 0u;
        const bool was_failed = fc->eng->failed;
        bool ok_ty = wf_b1_ok(fc) && !fc->eng->failed && wf_sync_builtin_check_cold(fc->eng, kind, wf_ty_strip_bitfield(pty), &elem_wty);
        WfAtomicPtrInfo pinfo = { 0 };
        if (ok_ty)
        {
            pinfo = wf_atomic_expr_pointee_info_cold(fc->eng, as[0], ae[0], elem_wty);
            ok_ty = wf_atomic_require_ptr_info_cold(fc->eng, pinfo) && !wf_atomic_reject_const_cold(fc->eng, pinfo.is_const);
            if (ok_ty && pinfo.is_atomic)
            {
                wf_fail_cold(fc->eng, "atomic builtin operand type is not supported");
                ok_ty = false;
            }
            if (ok_ty)
            {
                const WfType base_plain = wf_atomic_strip_pointee_cold(fc->eng, pinfo.target);
                for (uint32_t k = 1u; k < (uint32_t)sb->least && ok_ty; k += 1u)
                {
                    ok_ty = wf_atomic_expr_assign_compat_cold(fc->eng, as[k], ae[k], base_plain,
                                                              "incompatible value type for atomic builtin");
                }
            }
        }
        wf_b1_error_holds(fc->eng, was_failed);
        const uint8_t elem_irty = ok_ty ? wf_b1_ir_ty_from_wfty(fc->eng, elem_wty) : WF_IR_TY_VOID;
        const uint32_t obj_size = ok_ty ? (uint32_t)wf_ir_type_bytes(elem_irty) : 1u;
        const uint16_t al = wf_b1_clamp_align_cap(pinfo.align, obj_size != 0u ? obj_size : 1u);
        const uint16_t vfl = (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[0]))) &
                                        BUSTER_WF_IR_F_VOLATILE);
        if (!ok_ty)
        {
            res = wf_b1_v_none();
        }
        else if (elem_irty == WF_IR_TY_I128)
        {
            const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
            res = wf_b1_emit_sync16_cold(fc, sb, ptr_id, elem_wty, args, nargs);
        }
        else if (!(elem_irty == WF_IR_TY_I8 || elem_irty == WF_IR_TY_I16 || elem_irty == WF_IR_TY_I32 ||
                   elem_irty == WF_IR_TY_I64 || elem_irty == WF_IR_TY_PTR))
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_BUILTIN, "unsupported atomic operand width");
        }
        else if (kind == WF_SYNC_LOCK_RELEASE)
        {
            const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
            const uint32_t zero = wf_b1_materialize_as(fc, wf_b1_make_imm_i(0, wf_ty_scalar(2u, false)), elem_wty);
            (void)wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_STORE, WF_IR_TY_VOID, (uint16_t)(wf_ir_pack_mo(WF_IR_MO_RELEASE) | vfl),
                                     ptr_id, zero, BUSTER_WF_IR_VAL_NONE, 0u, 0u, wf_ir_meta_pack(al, 0u));
            res = wf_b1_make_imm_i(0, wf_ty_void());
        }
        else if (kind == WF_SYNC_BOOL_CAS || kind == WF_SYNC_VAL_CAS)
        {
            const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
            const uint32_t exp_v = wf_b1_materialize_as(fc, args[1], elem_wty);
            const uint32_t des_v = wf_b1_materialize_as(fc, args[2], elem_wty);
            const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_CAS, elem_irty, (uint16_t)(wf_ir_pack_mo(WF_IR_MO_SEQ_CST) | vfl),
                                                      ptr_id, exp_v, des_v, 0u, 0u, wf_ir_meta_pack(al, 0u));
            if (kind == WF_SYNC_BOOL_CAS)
            {
                const uint32_t eq1 = wf_b1_emit_checked(fc, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, old_v, exp_v,
                                                        BUSTER_WF_IR_VAL_NONE, WF_IR_ICMP_EQ, 0u, 0u);
                const uint32_t b8 = wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, eq1,
                                                       BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                res = wf_b1_make_rval(b8, wf_ty_bool(), 0u);
            }
            else
            {
                res = wf_b1_make_rval(old_v, elem_wty, 0u);
            }
        }
        else if (wf_ty_is_bool(elem_wty) && (kind == WF_SYNC_FETCH_AND_NAND || kind == WF_SYNC_NAND_AND_FETCH))
        {
            const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
            (void)wf_b1_materialize_as(fc, args[1], elem_wty);
            const uint32_t one = wf_b1_emit_iconst(fc, WF_IR_TY_I8, 1u);
            const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, WF_IR_TY_I8, (uint16_t)(wf_ir_pack_mo(WF_IR_MO_SEQ_CST) | vfl),
                                                      ptr_id, one, BUSTER_WF_IR_VAL_NONE,
                                                      wf_ir_aux_pack(WF_IR_RMW_XCHG, 0u), 0u, wf_ir_meta_pack(al, 0u));
            uint32_t out_v = one;
            if (kind == WF_SYNC_FETCH_AND_NAND)
            {
                const uint32_t zero = wf_b1_emit_iconst(fc, WF_IR_TY_I8, 0u);
                const uint32_t nz = wf_b1_emit_checked(fc, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, old_v, zero,
                                                       BUSTER_WF_IR_VAL_NONE, WF_IR_ICMP_NE, 0u, 0u);
                out_v = wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, nz,
                                           BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            }
            res = wf_b1_make_rval(out_v, elem_wty, 0u);
        }
        else
        {
            const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
            uint8_t sub = WF_IR_RMW_XCHG;
            bool ret_new = false;
            uint8_t mo = WF_IR_MO_SEQ_CST;
            switch (kind)
            {
                case WF_SYNC_LOCK_TEST_AND_SET:
                    sub = WF_IR_RMW_XCHG;
                    mo = WF_IR_MO_ACQUIRE;
                    break;
                case WF_SYNC_FETCH_AND_ADD: sub = WF_IR_RMW_ADD; break;
                case WF_SYNC_FETCH_AND_SUB: sub = WF_IR_RMW_SUB; break;
                case WF_SYNC_FETCH_AND_OR: sub = WF_IR_RMW_OR; break;
                case WF_SYNC_FETCH_AND_AND: sub = WF_IR_RMW_AND; break;
                case WF_SYNC_FETCH_AND_XOR: sub = WF_IR_RMW_XOR; break;
                case WF_SYNC_FETCH_AND_NAND: sub = WF_IR_RMW_NAND; break;
                case WF_SYNC_ADD_AND_FETCH:
                    sub = WF_IR_RMW_ADD;
                    ret_new = true;
                    break;
                case WF_SYNC_SUB_AND_FETCH:
                    sub = WF_IR_RMW_SUB;
                    ret_new = true;
                    break;
                case WF_SYNC_OR_AND_FETCH:
                    sub = WF_IR_RMW_OR;
                    ret_new = true;
                    break;
                case WF_SYNC_AND_AND_FETCH:
                    sub = WF_IR_RMW_AND;
                    ret_new = true;
                    break;
                case WF_SYNC_XOR_AND_FETCH:
                    sub = WF_IR_RMW_XOR;
                    ret_new = true;
                    break;
                case WF_SYNC_NAND_AND_FETCH:
                    sub = WF_IR_RMW_NAND;
                    ret_new = true;
                    break;
                default: break;
            }
            if (wf_ty_is_bool(elem_wty) && (sub == WF_IR_RMW_ADD || sub == WF_IR_RMW_SUB))
            {
                sub = sub == WF_IR_RMW_ADD ? WF_IR_RMW_OR : WF_IR_RMW_XOR;
            }
            const bool ptr_arith = elem_irty == WF_IR_TY_PTR && sub != WF_IR_RMW_XCHG;
            const uint8_t rmw_irty = ptr_arith ? WF_IR_TY_I64 : elem_irty;
            uint32_t val = wf_b1_materialize_as(fc, args[1], elem_wty);
            if (ptr_arith)
            {
                val = wf_b1_emit_op1(fc, WF_IR_OP_PTRTOINT, WF_IR_TY_I64, val);
            }
            const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, rmw_irty, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                                      ptr_id, val, BUSTER_WF_IR_VAL_NONE,
                                                      wf_ir_aux_pack(sub, 0u), 0u, wf_ir_meta_pack(al, 0u));
            uint32_t out_v = old_v;
            if (ret_new)
            {
                if (sub == WF_IR_RMW_NAND)
                {
                    const uint32_t andv = wf_b1_emit_checked(fc, WF_IR_OP_AND, rmw_irty, 0u, old_v, val,
                                                             BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                    out_v = wf_b1_emit_checked(fc, WF_IR_OP_NOT, rmw_irty, 0u, andv,
                                               BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                }
                else
                {
                    const uint8_t post_op = sub == WF_IR_RMW_ADD ? WF_IR_OP_ADD
                                            : sub == WF_IR_RMW_SUB ? WF_IR_OP_SUB
                                            : sub == WF_IR_RMW_OR ? WF_IR_OP_OR
                                            : sub == WF_IR_RMW_AND ? WF_IR_OP_AND
                                                                   : WF_IR_OP_XOR;
                    out_v = wf_b1_emit_checked(fc, post_op, rmw_irty, 0u, old_v, val, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                }
            }
            if (ptr_arith)
            {
                out_v = wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, out_v);
            }
            res = wf_b1_make_rval(out_v, elem_wty, 0u);
        }
    }
    return res;
}

// Lowers a __c11_atomic_* operation on an under-aligned 2/4/8/16-byte object (or a 16-byte compare-exchange) via
// libatomic's generic routines (__atomic_load, __atomic_store, __atomic_exchange, __atomic_compare_exchange) (#5565).
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_c11_atomic_libcall_cold(
    WfB1FnCtx* fc, WfC11AtomicKind kind, uint32_t ptr_id, uint32_t atomic_ty, uint32_t plain_wty, uint8_t plain_irty,
    uint32_t obj_size, uint16_t exp_al, const WfB1Val* args)
{
    WfB1Val res = wf_b1_make_imm_i(0, wf_ty_void());
    const uint32_t none = BUSTER_WF_IR_VAL_NONE;
    const uint32_t size_ty = wf_ty_scalar(3u, true);
    const uint32_t void_ptr_ty = wf_ty_ptr(wf_ty_void(), 0u);
    const uint32_t int_ty = wf_ty_scalar(2u, false);
    const uint32_t sz_id = wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)obj_size);
    const uint16_t slot_al = (uint16_t)obj_size;

    if (kind == WF_C11_LOAD)
    {
        const uint32_t r_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[1], int_ty);
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_load", WF_IR_TY_VOID);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_void(), 0u);
        const WfB1Val cargs[4] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(r_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, cal, cargs, 4u);
        const uint32_t v = wf_b1_emit_load(fc, plain_irty, 0u, r_slot, 0u, wf_ir_meta_pack(slot_al, 0u));
        res = wf_b1_make_rval(v, plain_wty, 0u);
    }
    else if (kind == WF_C11_STORE)
    {
        const uint32_t v_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t val_id = wf_b1_materialize_as(fc, args[1], plain_wty);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[2], int_ty);
        (void)wf_b1_emit_store(fc, 0u, v_slot, val_id, 0u, wf_ir_meta_pack(slot_al, 0u));
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_store", WF_IR_TY_VOID);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_void(), 0u);
        const WfB1Val cargs[4] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(v_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, cal, cargs, 4u);
    }
    else if (kind == WF_C11_EXCHANGE)
    {
        const uint32_t v_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t r_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t val_id = wf_b1_materialize_as(fc, args[1], plain_wty);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[2], int_ty);
        (void)wf_b1_emit_store(fc, 0u, v_slot, val_id, 0u, wf_ir_meta_pack(slot_al, 0u));
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_exchange", WF_IR_TY_VOID);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_void(), 0u);
        const WfB1Val cargs[5] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(v_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(r_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, cal, cargs, 5u);
        const uint32_t v = wf_b1_emit_load(fc, plain_irty, 0u, r_slot, 0u, wf_ir_meta_pack(slot_al, 0u));
        res = wf_b1_make_rval(v, plain_wty, 0u);
    }
    else if (kind == WF_C11_CMPXCHG_STRONG || kind == WF_C11_CMPXCHG_WEAK)
    {
        const uint32_t exp_ptr = wf_opt_ssa_freeze_read(fc->ssa, wf_b1_materialize_as(fc, args[1], void_ptr_ty));
        const uint32_t des_id = wf_b1_materialize_as(fc, args[2], plain_wty);
        const uint32_t succ_id = wf_b1_materialize_as(fc, args[3], int_ty);
        const uint32_t fail_id = wf_b1_materialize_as(fc, args[4], int_ty);
        const uint32_t e_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t d_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t exp_v = wf_b1_emit_load(fc, plain_irty, 0u, exp_ptr, 0u, wf_ir_meta_pack(exp_al, 0u));
        (void)wf_b1_emit_store(fc, 0u, e_slot, exp_v, 0u, wf_ir_meta_pack(slot_al, 0u));
        (void)wf_b1_emit_store(fc, 0u, d_slot, des_id, 0u, wf_ir_meta_pack(slot_al, 0u));
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_compare_exchange", WF_IR_TY_I8);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_bool(), 0u);
        const WfB1Val cargs[6] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(e_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(d_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(succ_id, int_ty, 0u),
            wf_b1_make_rval(fail_id, int_ty, 0u),
        };
        const WfB1Val ok_b = wf_b1_emit_call(fc, cal, cargs, 6u);
        const uint32_t ok_v = wf_b1_materialize_rval(fc, ok_b);
        const uint32_t ok1 = wf_b1_emit_icmp(fc, WF_IR_ICMP_NE, ok_v, wf_b1_emit_iconst(fc, WF_IR_TY_I8, 0u));
        const uint32_t met = wf_b1_begin_failed(fc, ok1);
        const uint32_t cur_v = wf_b1_emit_load(fc, plain_irty, 0u, e_slot, 0u, wf_ir_meta_pack(slot_al, 0u));
        (void)wf_b1_emit_store(fc, 0u, exp_ptr, cur_v, 0u, wf_ir_meta_pack(exp_al, 0u));
        wf_b1_switch_bb(fc, met);
        res = wf_b1_make_rval(wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, ok1, none, none, 0u, 0u, 0u), wf_ty_bool(), 0u);
    }
    else
    {
        const bool ptr_step = wf_ty_is_atomic_pointer(atomic_ty) && (kind == WF_C11_FETCH_ADD || kind == WF_C11_FETCH_SUB);
        const uint8_t rmw_irty = ptr_step ? WF_IR_TY_I64 : plain_irty;
        uint32_t val_id = none;
        if (ptr_step)
        {
            const uint32_t step = wf_b1_step_size(fc, plain_wty);
            const uint32_t raw_idx = wf_b1_materialize_as(fc, args[1], wf_ty_scalar(3u, false));
            val_id = step == 1u ? raw_idx
                                : wf_b1_emit_op2(fc, WF_IR_OP_MUL, WF_IR_TY_I64, raw_idx, wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)step));
        }
        else
        {
            val_id = wf_b1_materialize_as(fc, args[1], plain_wty);
        }
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[2], int_ty);
        const uint32_t old_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t new_slot = wf_opt_ssa_emit_stack(fc->ssa, obj_size, obj_size);
        const uint32_t load_sym = wf_b1_library_sym(fc->mc, "__atomic_load", WF_IR_TY_VOID);
        const WfB1Val load_cal = wf_b1_v_make_fn_sym(load_sym, 0u, wf_ty_void(), 0u);
        const uint32_t rel_id = wf_b1_emit_iconst(fc, WF_IR_TY_I32, (uint64_t)__ATOMIC_RELAXED);
        const WfB1Val largs[4] = {
            wf_b1_make_rval(sz_id, size_ty, 0u),
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(old_slot, void_ptr_ty, 0u),
            wf_b1_make_rval(rel_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, load_cal, largs, 4u);
        const uint32_t loop_bb = wf_opt_ssa_new_block(fc->ssa);
        const uint32_t done_bb = wf_opt_ssa_new_block(fc->ssa);
        if (loop_bb == BUSTER_WF_IR_BB_NONE || done_bb == BUSTER_WF_IR_BB_NONE)
        {
            wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "no room for atomic retry blocks");
        }
        else
        {
            const uint8_t alu_op = kind == WF_C11_FETCH_ADD ? WF_IR_OP_ADD
                                   : (kind == WF_C11_FETCH_SUB ? WF_IR_OP_SUB
                                                               : (kind == WF_C11_FETCH_OR ? WF_IR_OP_OR
                                                                                          : (kind == WF_C11_FETCH_XOR ? WF_IR_OP_XOR : WF_IR_OP_AND)));
            wf_b1_switch_bb(fc, loop_bb);
            const uint32_t old_v = wf_b1_emit_load(fc, rmw_irty, 0u, old_slot, 0u, wf_ir_meta_pack(slot_al, 0u));
            uint32_t new_v = wf_b1_emit_op2(fc, alu_op, rmw_irty, old_v, val_id);
            if (kind == WF_C11_FETCH_NAND)
            {
                new_v = wf_b1_emit_op1(fc, WF_IR_OP_NOT, rmw_irty, new_v);
            }
            (void)wf_b1_emit_store(fc, 0u, new_slot, new_v, 0u, wf_ir_meta_pack(slot_al, 0u));
            const uint32_t cx_sym = wf_b1_library_sym(fc->mc, "__atomic_compare_exchange", WF_IR_TY_I8);
            const WfB1Val cx_cal = wf_b1_v_make_fn_sym(cx_sym, 0u, wf_ty_bool(), 0u);
            const WfB1Val cargs[6] = {
                wf_b1_make_rval(sz_id, size_ty, 0u),
                wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
                wf_b1_make_rval(old_slot, void_ptr_ty, 0u),
                wf_b1_make_rval(new_slot, void_ptr_ty, 0u),
                wf_b1_make_rval(mo_id, int_ty, 0u),
                wf_b1_make_rval(rel_id, int_ty, 0u),
            };
            const WfB1Val ok_b = wf_b1_emit_call(fc, cx_cal, cargs, 6u);
            const uint32_t ok_v = wf_b1_materialize_rval(fc, ok_b);
            const uint32_t ok1 = wf_b1_emit_icmp(fc, WF_IR_ICMP_NE, ok_v, wf_b1_emit_iconst(fc, WF_IR_TY_I8, 0u));
            wf_b1_emit_cond_br(fc, ok1, done_bb, loop_bb);
            wf_opt_ssa_set_block(fc->ssa, done_bb);
            fc->cur_terminated = false;
            uint32_t out_v = wf_b1_emit_load(fc, rmw_irty, 0u, old_slot, 0u, wf_ir_meta_pack(slot_al, 0u));
            if (ptr_step)
            {
                out_v = wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, out_v);
            }
            res = wf_b1_make_rval(out_v, plain_wty, 0u);
        }
    }
    return res;
}

// Lowers an aligned 16-byte _Atomic __int128 / unsigned __int128 __c11_atomic_* builtin in B1 via non-atomic store (init)
// or libatomic (*_16 and generic __atomic_compare_exchange) (#5565).
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_c11_atomic16_cold(
    WfB1FnCtx* fc, WfC11AtomicKind kind, uint32_t ptr_id, uint32_t atomic_ty, uint32_t plain_wty, uint16_t exp_al, const WfB1Val* args)
{
    WfB1Val res = wf_b1_v_none();
    const uint32_t void_ptr_ty = wf_ty_ptr(wf_ty_void(), 0u);
    const uint32_t int_ty = wf_ty_scalar(2u, false);
    if (kind == WF_C11_INIT)
    {
        const uint32_t val = wf_b1_materialize_as(fc, args[1], plain_wty);
        (void)wf_b1_emit_store(fc, 0u, ptr_id, val, 0u, wf_ir_meta_pack(16u, 0u));
        res = wf_b1_make_imm_i(0, wf_ty_void());
    }
    else if (kind == WF_C11_LOAD)
    {
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_load_16", WF_IR_TY_I128);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, plain_wty, 0u);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[1], int_ty);
        const WfB1Val cargs[2] = {
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        res = wf_b1_emit_call(fc, cal, cargs, 2u);
    }
    else if (kind == WF_C11_STORE)
    {
        const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_store_16", WF_IR_TY_VOID);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_void(), 0u);
        const uint32_t val_id = wf_b1_materialize_as(fc, args[1], plain_wty);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[2], int_ty);
        const WfB1Val cargs[3] = {
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(val_id, plain_wty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        (void)wf_b1_emit_call(fc, cal, cargs, 3u);
        res = wf_b1_make_imm_i(0, wf_ty_void());
    }
    else if (kind == WF_C11_CMPXCHG_STRONG || kind == WF_C11_CMPXCHG_WEAK)
    {
        res = wf_b1_emit_c11_atomic_libcall_cold(fc, kind, ptr_id, atomic_ty, plain_wty, WF_IR_TY_I128, 16u, exp_al, args);
    }
    else
    {
        const char* fn_name = "__atomic_exchange_16";
        switch (kind)
        {
            case WF_C11_EXCHANGE: fn_name = "__atomic_exchange_16"; break;
            case WF_C11_FETCH_ADD: fn_name = "__atomic_fetch_add_16"; break;
            case WF_C11_FETCH_SUB: fn_name = "__atomic_fetch_sub_16"; break;
            case WF_C11_FETCH_OR: fn_name = "__atomic_fetch_or_16"; break;
            case WF_C11_FETCH_XOR: fn_name = "__atomic_fetch_xor_16"; break;
            case WF_C11_FETCH_AND: fn_name = "__atomic_fetch_and_16"; break;
            case WF_C11_FETCH_NAND: fn_name = "__atomic_fetch_nand_16"; break;
            default: break;
        }
        const uint32_t sym = wf_b1_library_sym(fc->mc, fn_name, WF_IR_TY_I128);
        const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, plain_wty, 0u);
        const uint32_t val_id = wf_b1_materialize_as(fc, args[1], plain_wty);
        const uint32_t mo_id = wf_b1_materialize_as(fc, args[2], int_ty);
        const WfB1Val cargs[3] = {
            wf_b1_make_rval(ptr_id, void_ptr_ty, 0u),
            wf_b1_make_rval(val_id, plain_wty, 0u),
            wf_b1_make_rval(mo_id, int_ty, 0u),
        };
        res = wf_b1_emit_call(fc, cal, cargs, 3u);
    }
    return res;
}

// Lowers one of the 15 C11 __c11_atomic_* builtins in B1 (#5565).
// _Atomic structs/unions/complex/long double/vectors fall back cleanly to -O0 via wf_b1_refuse_type (matching #5754).
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_c11_atomic_cold(
    WfB1FnCtx* fc, const WfC11AtomicBuiltin* cb, const WfB1Val* args, const uint32_t* arg_s, const uint32_t* arg_e, uint32_t nargs)
{
    WfB1Val res = wf_b1_v_none();
    const WfC11AtomicKind kind = (WfC11AtomicKind)cb->kind;
    if (wf_b1_ok(fc) && nargs == (uint32_t)cb->nargs)
    {
        const bool was_failed = fc->eng->failed;
        if (kind == WF_C11_THREAD_FENCE || kind == WF_C11_SIGNAL_FENCE)
        {
            const bool mo_ok = wf_atomic_expr_assign_compat_cold(fc->eng, arg_s[0], arg_e[0], wf_type_int(WF_RANK_INT, false),
                                                                 "incompatible memory order type for atomic builtin");
            wf_b1_error_holds(fc->eng, was_failed);
            if (mo_ok)
            {
                const bool is_imm = wf_b1_v_kind(args[0]) == WF_B1_V_IMM_I;
                const int64_t raw_mo = is_imm ? wf_b1_v_imm(args[0]) : __ATOMIC_SEQ_CST;
                wf_b1_materialize_atomic_tail(fc, args, 0u, 1u, false);
                if (kind == WF_C11_THREAD_FENCE && (!is_imm || raw_mo >= __ATOMIC_SEQ_CST))
                {
                    (void)wf_b1_emit_checked(fc, WF_IR_OP_FENCE, WF_IR_TY_VOID, wf_ir_pack_mo(WF_IR_MO_SEQ_CST),
                                             BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                }
                else
                {
                    (void)wf_b1_emit_checked(fc, WF_IR_OP_INLINE_ASM, WF_IR_TY_VOID, BUSTER_WF_IR_F_VOLATILE,
                                             BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                }
                res = wf_b1_make_imm_i(0, wf_ty_void());
            }
        }
        else if (kind == WF_C11_IS_LOCK_FREE)
        {
            const bool sz_ok = wf_atomic_expr_assign_compat_cold(fc->eng, arg_s[0], arg_e[0], wf_type_of_word(wf_ty_scalar(3u, true)),
                                                                 "incompatible argument type for atomic builtin");
            wf_b1_error_holds(fc->eng, was_failed);
            if (sz_ok)
            {
                if (wf_b1_v_kind(args[0]) == WF_B1_V_IMM_I && wf_c11_is_lock_free_size((uint64_t)wf_b1_v_imm(args[0])))
                {
                    res = wf_b1_make_imm_i(1, wf_ty_bool());
                }
                else
                {
                    const uint32_t sz_ty = wf_ty_scalar(3u, true);
                    const uint32_t void_ptr_ty = wf_ty_ptr(wf_ty_void(), 0u);
                    const uint32_t sym = wf_b1_library_sym(fc->mc, "__atomic_is_lock_free", WF_IR_TY_I8);
                    const WfB1Val cal = wf_b1_v_make_fn_sym(sym, 0u, wf_ty_bool(), 0u);
                    const uint32_t sz_id = wf_b1_materialize_as(fc, args[0], sz_ty);
                    const uint32_t null_id = wf_b1_materialize_as(fc, wf_b1_make_imm_i(0, sz_ty), void_ptr_ty);
                    const WfB1Val cargs[2] = {
                        wf_b1_make_rval(sz_id, sz_ty, 0u),
                        wf_b1_make_rval(null_id, void_ptr_ty, 0u),
                    };
                    res = wf_b1_emit_call(fc, cal, cargs, 2u);
                }
            }
        }
        else if (!wf_b1_fn_name_invalid(fc->eng, args[0]))
        {
            const uint32_t pty = (args[0].wf_ty & BUSTER_WF_TY_ARRAY) != 0u
                                     ? wf_ty_decay_array(fc->eng, args[0].wf_ty)
                                     : args[0].wf_ty;
            uint32_t atomic_ty = 0u;
            uint32_t plain_ty = 0u;
            bool ok_ty = wf_b1_ok(fc) && !fc->eng->failed &&
                         wf_c11_atomic_check_cold(fc->eng, kind, wf_ty_strip_bitfield(pty), &atomic_ty, &plain_ty);
            WfAtomicPtrInfo pinfo = { 0 };
            WfAtomicPtrInfo einfo = { 0 };
            if (ok_ty)
            {
                pinfo = wf_atomic_expr_pointee_info_cold(fc->eng, arg_s[0], arg_e[0], atomic_ty);
                ok_ty = wf_atomic_require_ptr_info_cold(fc->eng, pinfo);
                if (ok_ty && kind != WF_C11_LOAD && pinfo.is_const)
                {
                    wf_fail_cold(fc->eng, "atomic builtin requires a pointer to a non-const _Atomic object");
                    ok_ty = false;
                }
            }
            const bool is_ptr_step = ok_ty && wf_ty_is_atomic_pointer(atomic_ty) && (kind == WF_C11_FETCH_ADD || kind == WF_C11_FETCH_SUB);
            if (ok_ty)
            {
                const WfType base_plain = wf_atomic_strip_pointee_cold(fc->eng, pinfo.target);
                if (kind == WF_C11_CMPXCHG_STRONG || kind == WF_C11_CMPXCHG_WEAK)
                {
                    ok_ty = wf_atomic_check_aux_ptr_cold(fc->eng, arg_s[1], arg_e[1], base_plain,
                                                         "atomic compare-exchange expected pointer has incompatible pointee type", &einfo) &&
                            wf_atomic_expr_assign_compat_cold(fc->eng, arg_s[2], arg_e[2], base_plain,
                                                              "incompatible value type for atomic builtin") &&
                            wf_atomic_expr_assign_compat_cold(fc->eng, arg_s[3], arg_e[3], wf_type_int(WF_RANK_INT, false),
                                                              "incompatible memory order type for atomic builtin") &&
                            wf_atomic_expr_assign_compat_cold(fc->eng, arg_s[4], arg_e[4], wf_type_int(WF_RANK_INT, false),
                                                              "incompatible memory order type for atomic builtin");
                }
                else if (kind == WF_C11_LOAD)
                {
                    ok_ty = wf_atomic_expr_assign_compat_cold(fc->eng, arg_s[1], arg_e[1], wf_type_int(WF_RANK_INT, false),
                                                              "incompatible memory order type for atomic builtin");
                }
                else
                {
                    const WfType want_val = is_ptr_step ? wf_type_of_word(wf_ty_scalar(3u, false)) : base_plain;
                    const char* const val_msg = is_ptr_step ? "atomic pointer fetch delta requires an arithmetic type"
                                                            : "incompatible value type for atomic builtin";
                    ok_ty = wf_atomic_expr_assign_compat_cold(fc->eng, arg_s[1], arg_e[1], want_val, val_msg);
                    if (ok_ty && kind != WF_C11_INIT)
                    {
                        ok_ty = wf_atomic_expr_assign_compat_cold(fc->eng, arg_s[2], arg_e[2], wf_type_int(WF_RANK_INT, false),
                                                                  "incompatible memory order type for atomic builtin");
                    }
                }
            }
            wf_b1_error_holds(fc->eng, was_failed);
            const uint32_t obj_align = ok_ty ? pinfo.align : 1u;
            const uint32_t exp_align = ok_ty ? einfo.align : 1u;
            if (!ok_ty)
            {
                res = wf_b1_v_none();
            }
            else if (wf_ty_is_i128(plain_ty))
            {
                const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
                const uint16_t exp_al = wf_b1_clamp_align_cap(exp_align, 16u);
                if (obj_align < 16u)
                {
                    if (kind == WF_C11_INIT)
                    {
                        const uint32_t val = wf_b1_materialize_as(fc, args[1], plain_ty);
                        (void)wf_b1_emit_store(fc, 0u, ptr_id, val, 0u, wf_ir_meta_pack(wf_b1_clamp_align_cap(obj_align, 16u), 0u));
                        res = wf_b1_make_imm_i(0, wf_ty_void());
                    }
                    else
                    {
                        res = wf_b1_emit_c11_atomic_libcall_cold(fc, kind, ptr_id, atomic_ty, plain_ty, WF_IR_TY_I128, 16u, exp_al, args);
                    }
                }
                else
                {
                    res = wf_b1_emit_c11_atomic16_cold(fc, kind, ptr_id, atomic_ty, plain_ty, exp_al, args);
                }
            }
            else if (wf_b1_is_atomic_memory(fc->eng, atomic_ty))
            {
                (void)wf_b1_refuse_type(fc, atomic_ty);
            }
            else
            {
                const uint32_t ptr_id = wf_b1_materialize_rval(fc, args[0]);
                const uint8_t plain_irty = wf_b1_ir_ty_from_wfty(fc->eng, plain_ty);
                const uint8_t as_ty = wf_b1_atomic_ty(plain_irty);
                const uint32_t obj_size = as_ty != WF_IR_TY_VOID ? (uint32_t)wf_ir_type_bytes(as_ty) : 0u;
                const uint16_t al = (uint16_t)obj_size;
                const uint16_t vfl = (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[0]))) &
                                                BUSTER_WF_IR_F_VOLATILE);
                if (as_ty == WF_IR_TY_VOID)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_BUILTIN, "unsupported C11 atomic operand width");
                }
                else if (kind == WF_C11_INIT)
                {
                    const uint32_t val = wf_b1_materialize_as(fc, args[1], plain_ty);
                    (void)wf_b1_emit_store(fc, vfl, ptr_id, val, 0u, wf_ir_meta_pack(wf_b1_clamp_align_cap(obj_align, obj_size), 0u));
                    res = wf_b1_make_imm_i(0, wf_ty_void());
                }
                else if (obj_align < obj_size)
                {
                    const uint16_t exp_al = wf_b1_clamp_align_cap(exp_align, obj_size);
                    res = wf_b1_emit_c11_atomic_libcall_cold(fc, kind, ptr_id, atomic_ty, plain_ty, plain_irty, obj_size, exp_al, args);
                }
                else if (kind == WF_C11_LOAD)
                {
                    wf_b1_materialize_atomic_tail(fc, args, 1u, 2u, false);
                    const int64_t raw_mo = wf_b1_v_kind(args[1]) == WF_B1_V_IMM_I ? wf_b1_v_imm(args[1]) : __ATOMIC_SEQ_CST;
                    const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, true, false);
                    const uint32_t raw_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_LOAD, as_ty, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                                              ptr_id, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                                              0u, 0u, wf_ir_meta_pack(al, 0u));
                    const uint32_t out_v = as_ty != plain_irty ? wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, plain_irty, raw_v) : raw_v;
                    res = wf_b1_make_rval(out_v, plain_ty, 0u);
                }
                else if (kind == WF_C11_STORE)
                {
                    const uint32_t val_r = wf_b1_materialize_as(fc, args[1], plain_ty);
                    wf_b1_materialize_atomic_tail(fc, args, 2u, 3u, false);
                    const int64_t raw_mo = wf_b1_v_kind(args[2]) == WF_B1_V_IMM_I ? wf_b1_v_imm(args[2]) : __ATOMIC_SEQ_CST;
                    const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, true);
                    const uint32_t val = as_ty != plain_irty ? wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, as_ty, val_r) : val_r;
                    (void)wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_STORE, WF_IR_TY_VOID, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                             ptr_id, val, BUSTER_WF_IR_VAL_NONE, 0u, 0u, wf_ir_meta_pack(al, 0u));
                    res = wf_b1_make_imm_i(0, wf_ty_void());
                }
                else if (kind == WF_C11_CMPXCHG_STRONG || kind == WF_C11_CMPXCHG_WEAK)
                {
                    const uint16_t exp_al = wf_b1_clamp_align_cap(exp_align, obj_size);
                    const uint16_t exp_vfl = (uint16_t)(wf_b1_opt_mfl_fast(fc->opt, wf_b1_opt_deref_ty(fc->opt, wf_b1_v_opt_ty(args[1]))) &
                                                        BUSTER_WF_IR_F_VOLATILE);
                    const uint32_t exp_ptr = wf_opt_ssa_freeze_read(fc->ssa, wf_b1_materialize_as(fc, args[1], wf_ty_ptr(wf_ty_void(), 0u)));
                    const uint32_t exp_raw = wf_b1_emit_load(fc, plain_irty, exp_vfl, exp_ptr, 0u, wf_ir_meta_pack(exp_al, 0u));
                    const uint32_t exp_v = as_ty != plain_irty ? wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, as_ty, exp_raw) : exp_raw;
                    const uint32_t des_raw = wf_b1_materialize_as(fc, args[2], plain_ty);
                    const uint32_t des_v = as_ty != plain_irty ? wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, as_ty, des_raw) : des_raw;
                    wf_b1_materialize_atomic_tail(fc, args, 3u, 5u, false);
                    const int64_t succ_raw = wf_b1_v_kind(args[3]) == WF_B1_V_IMM_I ? wf_b1_v_imm(args[3]) : __ATOMIC_SEQ_CST;
                    const uint8_t mo = wf_b1_map_gcc_memorder(succ_raw, false, false);
                    const uint16_t fl = (uint16_t)(wf_ir_pack_mo(mo) | vfl | (kind == WF_C11_CMPXCHG_WEAK ? BUSTER_WF_IR_F_ATOMIC_WEAK : 0u));
                    const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_CAS, as_ty, fl,
                                                              ptr_id, exp_v, des_v, 0u, 0u, wf_ir_meta_pack(al, 0u));
                    const uint32_t eq1 = wf_b1_emit_checked(fc, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, old_v, exp_v,
                                                            BUSTER_WF_IR_VAL_NONE, WF_IR_ICMP_EQ, 0u, 0u);
                    const uint32_t met = wf_b1_begin_failed(fc, eq1);
                    const uint32_t obs = as_ty != plain_irty ? wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, plain_irty, old_v) : old_v;
                    (void)wf_b1_emit_store(fc, exp_vfl, exp_ptr, obs, 0u, wf_ir_meta_pack(exp_al, 0u));
                    wf_b1_switch_bb(fc, met);
                    const uint32_t b8 = wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, eq1,
                                                           BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                    res = wf_b1_make_rval(b8, wf_ty_bool(), 0u);
                }
                else if (kind == WF_C11_EXCHANGE)
                {
                    const uint32_t val_r = wf_b1_materialize_as(fc, args[1], plain_ty);
                    wf_b1_materialize_atomic_tail(fc, args, 2u, 3u, false);
                    const int64_t raw_mo = wf_b1_v_kind(args[2]) == WF_B1_V_IMM_I ? wf_b1_v_imm(args[2]) : __ATOMIC_SEQ_CST;
                    const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, false);
                    const uint32_t val = as_ty != plain_irty ? wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, as_ty, val_r) : val_r;
                    const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, as_ty, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                                              ptr_id, val, BUSTER_WF_IR_VAL_NONE,
                                                              wf_ir_aux_pack(WF_IR_RMW_XCHG, 0u), 0u, wf_ir_meta_pack(al, 0u));
                    const uint32_t out_v = as_ty != plain_irty ? wf_b1_emit_op1(fc, WF_IR_OP_BITCAST, plain_irty, old_v) : old_v;
                    res = wf_b1_make_rval(out_v, plain_ty, 0u);
                }
                else if (wf_ty_is_bool(plain_ty) && kind == WF_C11_FETCH_NAND)
                {
                    (void)wf_b1_materialize_as(fc, args[1], plain_ty);
                    wf_b1_materialize_atomic_tail(fc, args, 2u, 3u, false);
                    const int64_t raw_mo = wf_b1_v_kind(args[2]) == WF_B1_V_IMM_I ? wf_b1_v_imm(args[2]) : __ATOMIC_SEQ_CST;
                    const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, false);
                    const uint32_t one = wf_b1_emit_iconst(fc, WF_IR_TY_I8, 1u);
                    const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, WF_IR_TY_I8, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                                              ptr_id, one, BUSTER_WF_IR_VAL_NONE,
                                                              wf_ir_aux_pack(WF_IR_RMW_XCHG, 0u), 0u, wf_ir_meta_pack(al, 0u));
                    const uint32_t zero = wf_b1_emit_iconst(fc, WF_IR_TY_I8, 0u);
                    const uint32_t nz = wf_b1_emit_checked(fc, WF_IR_OP_ICMP, WF_IR_TY_I1, 0u, old_v, zero,
                                                           BUSTER_WF_IR_VAL_NONE, WF_IR_ICMP_NE, 0u, 0u);
                    const uint32_t b8 = wf_b1_emit_checked(fc, WF_IR_OP_ZEXT, WF_IR_TY_I8, 0u, nz,
                                                           BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
                    res = wf_b1_make_rval(b8, plain_ty, 0u);
                }
                else
                {
                    // fetch_{add,sub,or,xor,and,nand} on aligned 1/2/4/8B integer or _Atomic(T*) (scaled by sizeof(T)).
                    uint8_t sub = WF_IR_RMW_ADD;
                    switch (kind)
                    {
                        case WF_C11_FETCH_ADD: sub = WF_IR_RMW_ADD; break;
                        case WF_C11_FETCH_SUB: sub = WF_IR_RMW_SUB; break;
                        case WF_C11_FETCH_OR: sub = WF_IR_RMW_OR; break;
                        case WF_C11_FETCH_XOR: sub = WF_IR_RMW_XOR; break;
                        case WF_C11_FETCH_AND: sub = WF_IR_RMW_AND; break;
                        case WF_C11_FETCH_NAND: sub = WF_IR_RMW_NAND; break;
                        default: break;
                    }
                    if (wf_ty_is_bool(plain_ty) && (sub == WF_IR_RMW_ADD || sub == WF_IR_RMW_SUB))
                    {
                        sub = sub == WF_IR_RMW_ADD ? WF_IR_RMW_OR : WF_IR_RMW_XOR;
                    }
                    uint32_t val = BUSTER_WF_IR_VAL_NONE;
                    uint8_t rmw_irty = as_ty;
                    if (is_ptr_step)
                    {
                        rmw_irty = WF_IR_TY_I64;
                        const uint32_t step = wf_b1_step_size(fc, plain_ty);
                        const uint32_t raw_idx = wf_b1_materialize_as(fc, args[1], wf_ty_scalar(3u, false));
                        val = step == 1u ? raw_idx
                                         : wf_b1_emit_op2(fc, WF_IR_OP_MUL, WF_IR_TY_I64, raw_idx, wf_b1_emit_iconst(fc, WF_IR_TY_I64, (uint64_t)step));
                    }
                    else
                    {
                        val = wf_b1_materialize_as(fc, args[1], plain_ty);
                    }
                    wf_b1_materialize_atomic_tail(fc, args, 2u, 3u, false);
                    const int64_t raw_mo = wf_b1_v_kind(args[2]) == WF_B1_V_IMM_I ? wf_b1_v_imm(args[2]) : __ATOMIC_SEQ_CST;
                    const uint8_t mo = wf_b1_map_gcc_memorder(raw_mo, false, false);
                    const uint32_t old_v = wf_b1_emit_checked(fc, WF_IR_OP_ATOMIC_RMW, rmw_irty, (uint16_t)(wf_ir_pack_mo(mo) | vfl),
                                                              ptr_id, val, BUSTER_WF_IR_VAL_NONE,
                                                              wf_ir_aux_pack(sub, 0u), 0u, wf_ir_meta_pack(al, 0u));
                    const uint32_t out_v = is_ptr_step ? wf_b1_emit_op1(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, old_v) : old_v;
                    res = wf_b1_make_rval(out_v, plain_ty, 0u);
                }
            }
        }
    }
    return res;
}

// V as an integer of 32 bits, or 64 when IS64.
BUSTER_WF_COLD
static uint32_t wf_b1_word(WfB1FnCtx* fc, WfB1Val v, bool is64)
{
    return wf_b1_materialize_as(fc, v, wf_ty_scalar(is64 ? 3u : 2u, true));
}

// V, 64 bits wide when IS64 and else 32, as an int.
BUSTER_WF_COLD
static WfB1Val wf_b1_int_of(WfB1FnCtx* fc, uint32_t v, bool is64)
{
    return wf_b1_make_rval(is64 ? wf_b1_emit_op1(fc, WF_IR_OP_TRUNC, WF_IR_TY_I32, v) : v, wf_ty_scalar(2u, false), 0u);
}

BUSTER_WF_COLD
static WfB1Val wf_b1_emit_bswap(WfB1FnCtx* fc, uint8_t kw, WfB1Val arg)
{
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc) && kw == WF_TOK_KW_BUILTIN_BSWAP16)
    {
        const uint32_t ty = wf_ty_scalar(1u, true);
        const uint32_t x = wf_b1_materialize_as(fc, arg, ty);
        const uint32_t by = wf_b1_emit_iconst(fc, WF_IR_TY_I16, 8u);
        const uint32_t up = wf_b1_emit_op2(fc, WF_IR_OP_SHL, WF_IR_TY_I16, x, by);
        res = wf_b1_make_rval(wf_b1_emit_op2(fc, WF_IR_OP_OR, WF_IR_TY_I16, up, wf_b1_emit_op2(fc, WF_IR_OP_LSHR, WF_IR_TY_I16, x, by)), ty, 0u);
    }
    else if (wf_b1_ok(fc))
    {
        const bool is64 = kw == WF_TOK_KW_BUILTIN_BSWAP64;
        res = wf_b1_make_rval(wf_b1_emit_x86(fc, WF_X86_BSWAP, wf_b1_word(fc, arg, is64), BUSTER_WF_IR_VAL_NONE), wf_ty_scalar(is64 ? 3u : 2u, true), 0u);
    }
    return res;
}

// __builtin_clz and __builtin_ctz, which leave a zero undefined, as bsr and bsf do.
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_bitscan(WfB1FnCtx* fc, uint8_t kw, WfB1Val arg)
{
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc))
    {
        const bool is64 = kw == WF_TOK_KW_BUILTIN_CLZLL || kw == WF_TOK_KW_BUILTIN_CTZLL;
        const bool is_clz = kw == WF_TOK_KW_BUILTIN_CLZ || kw == WF_TOK_KW_BUILTIN_CLZLL;
        const bool has_lzcnt = is_clz && BUSTER_WF_TARGET_HAS(fc->eng, BUSTER_WF_ISA_LZCNT);
        uint32_t n = wf_b1_emit_x86(fc, has_lzcnt ? WF_X86_LZCNT : is_clz ? WF_X86_BSR : WF_X86_BSF, wf_b1_word(fc, arg, is64), BUSTER_WF_IR_VAL_NONE);
        if (is_clz && !has_lzcnt)
        {
            const uint8_t ty = is64 ? WF_IR_TY_I64 : WF_IR_TY_I32;
            n = wf_b1_emit_op2(fc, WF_IR_OP_XOR, ty, n, wf_b1_emit_iconst(fc, ty, is64 ? 63u : 31u));
        }
        res = wf_b1_int_of(fc, n, is64);
    }
    return res;
}

// How many bits of X, 32 or 64 wide, are set: popcnt, or without it the sums over pairs, fours and eights of bits.
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_popcount(WfB1FnCtx* fc, uint32_t x, bool is64)
{
    if (BUSTER_WF_TARGET_HAS(fc->eng, BUSTER_WF_ISA_POPCNT))
    {
        x = wf_b1_emit_x86(fc, WF_X86_POPCNT, x, BUSTER_WF_IR_VAL_NONE);
    }
    else
    {
        static const uint64_t low[3] = { UINT64_C(0x5555555555555555), UINT64_C(0x3333333333333333), UINT64_C(0x0F0F0F0F0F0F0F0F) };
        const uint8_t ty = is64 ? WF_IR_TY_I64 : WF_IR_TY_I32;
        const uint64_t all = is64 ? UINT64_MAX : UINT32_MAX;
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            const uint32_t mask = wf_b1_emit_iconst(fc, ty, low[i] & all);
            const uint32_t by = wf_b1_emit_iconst(fc, ty, UINT64_C(1) << i);
            const uint32_t up = wf_b1_emit_op2(fc, WF_IR_OP_AND, ty, wf_b1_emit_op2(fc, WF_IR_OP_LSHR, ty, x, by), mask);
            x = wf_b1_emit_op2(fc, WF_IR_OP_ADD, ty, wf_b1_emit_op2(fc, WF_IR_OP_AND, ty, x, mask), up);
        }
        x = wf_b1_emit_op2(fc, WF_IR_OP_MUL, ty, x, wf_b1_emit_iconst(fc, ty, UINT64_C(0x0101010101010101) & all));
        x = wf_b1_emit_op2(fc, WF_IR_OP_LSHR, ty, x, wf_b1_emit_iconst(fc, ty, is64 ? 56u : 24u));
    }
    return wf_b1_int_of(fc, x, is64);
}

// The place of X's lowest set bit, 32 or 64 wide, counted from 1; 0 where it has none.
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_ffs(WfB1FnCtx* fc, uint32_t x, bool is64)
{
    WfB1Val res = wf_b1_v_none();
    if (wf_b1_ok(fc))
    {
        const uint8_t ty = is64 ? WF_IR_TY_I64 : WF_IR_TY_I32;
        const uint32_t at = wf_b1_emit_op2(fc, WF_IR_OP_ADD, ty, wf_b1_emit_x86(fc, WF_X86_BSF, x, BUSTER_WF_IR_VAL_NONE), wf_b1_emit_iconst(fc, ty, 1u));
        const uint32_t zero = wf_b1_emit_iconst(fc, ty, 0u);
        const uint32_t none = wf_b1_emit_icmp(fc, WF_IR_ICMP_EQ, x, zero);
        res = wf_b1_int_of(fc, wf_b1_emit_checked(fc, WF_IR_OP_SELECT, ty, 0u, none, zero, at, 0u, 0u, 0u), is64);
    }
    return res;
}

// __builtin_add_overflow and its like: A TOK B is stored through POINTER as its type, and the result is whether that changed the value.
// The exact result is computed in a type that holds it: a `long` for operands of up to 32 bits, and else an __int128, except where two
// numbers of the result's own 64-bit type are added or subtracted. A product of two unsigned numbers can look negative in either,
// but never as if it were extended from half as many bits. In a `long` an exact result of up to 32-bit operands goes into 64 bits unless its
// sign says otherwise: that of a product of two unsigned ones stands for 2^63.
BUSTER_WF_COLD
static WfB1Val wf_b1_emit_overflow(WfB1FnCtx* fc, uint8_t tok, WfB1Val a, WfB1Val b, WfB1Val pointer)
{
    WfB1Val res = wf_b1_v_none();
    const uint32_t aty = wf_ty_strip_bitfield(a.wf_ty);
    const uint32_t bty = wf_ty_strip_bitfield(b.wf_ty);
    const uint32_t to = (pointer.wf_ty & BUSTER_WF_TY_PTR_MASK) != 0u ? wf_ty_strip_bitfield(wf_ty_deref_ext(fc->eng, pointer.wf_ty)) : 0u;
    if (wf_b1_ok(fc) && !wf_overflow_invalid_cold(fc->eng, aty, bty, pointer.wf_ty, to))
    {
        const uint32_t size = wf_type_byte_size(fc->eng, to);
        const uint32_t from = wf_type_byte_size(fc->eng, aty) > wf_type_byte_size(fc->eng, bty) ? wf_type_byte_size(fc->eng, aty) : wf_type_byte_size(fc->eng, bty);
        // The object by way of `*`, so that the store has its qualifiers. The pointer is read here, before the operands.
        const WfB1Val object = wf_b1_emit_unary(fc, WF_TOK_STAR, pointer);
        const bool same = size == 8u && tok != WF_TOK_STAR && wf_type_byte_size(fc->eng, aty) == 8u && wf_type_byte_size(fc->eng, bty) == 8u &&
                          ((aty ^ to) & BUSTER_WF_TY_UNSIGNED) == 0u && ((bty ^ to) & BUSTER_WF_TY_UNSIGNED) == 0u;
        const uint32_t wide = same ? to : from <= 4u ? wf_ty_scalar(3u, false) : wf_ty_i128(false);
        const WfB1Val x = wf_b1_make_rval(wf_b1_materialize_as(fc, a, wide), wide, 0u);
        const WfB1Val y = wf_b1_make_rval(wf_b1_materialize_as(fc, b, wide), wide, 0u);
        const uint32_t unsigned_long = wf_ty_scalar(3u, true);
        // A signed `long` wraps as an unsigned one.
        WfB1Val exact = wf_b1_v_none();
        if (wide == wf_ty_i128(false))
        {
            exact = wf_b1_emit_binop(fc, tok, x, y);
        }
        else
        {
            exact = wf_b1_emit_binop(fc, tok, wf_b1_make_rval(wf_b1_materialize_as(fc, x, unsigned_long), unsigned_long, 0u), wf_b1_make_rval(wf_b1_materialize_as(fc, y, unsigned_long), unsigned_long, 0u));
            exact = wf_b1_make_rval(wf_b1_materialize_as(fc, exact, wide), wide, 0u);
        }
        const uint32_t cut = wf_b1_materialize_as(fc, exact, to);
        if (same && (to & BUSTER_WF_TY_UNSIGNED) != 0u)
        {
            res = tok == WF_TOK_PLUS ? wf_b1_emit_binop(fc, WF_TOK_LT, exact, x) : wf_b1_emit_binop(fc, WF_TOK_LT, x, y);
        }
        else if (same)
        {
            // The operands' signs, equal for a sum and different for a difference, and the result's other than the first one's.
            const uint8_t ty = WF_IR_TY_I64;
            const uint32_t turned = wf_b1_emit_op2(fc, WF_IR_OP_XOR, ty, wf_b1_v_id(x), cut);
            const uint32_t other = wf_b1_emit_op2(fc, WF_IR_OP_XOR, ty, tok == WF_TOK_PLUS ? wf_b1_v_id(y) : wf_b1_v_id(x), tok == WF_TOK_PLUS ? cut : wf_b1_v_id(y));
            res = wf_b1_make_cmp_i1(wf_b1_emit_icmp(fc, WF_IR_ICMP_SLT, wf_b1_emit_op2(fc, WF_IR_OP_AND, ty, turned, other), wf_b1_emit_iconst(fc, ty, 0u)));
        }
        else if (size == 8u && from <= 4u)
        {
            const bool product = tok == WF_TOK_STAR && (aty & bty & BUSTER_WF_TY_UNSIGNED) != 0u;
            const bool sign_matters = product != ((to & BUSTER_WF_TY_UNSIGNED) != 0u);
            res = sign_matters ? wf_b1_emit_binop(fc, WF_TOK_LT, exact, wf_b1_make_imm_i(0, wide)) : wf_b1_make_imm_i(0, wf_ty_scalar(2u, false));
        }
        else
        {
            res = wf_b1_emit_binop(fc, WF_TOK_NE, wf_b1_make_rval(wf_b1_materialize_as(fc, wf_b1_make_rval(cut, to, 0u), wide), wide, 0u), exact);
        }
        (void)wf_b1_store_to_lval(fc, object, wf_b1_make_rval(cut, to, 0u));
        res = wf_b1_make_rval(wf_b1_materialize_as(fc, res, wf_ty_bool()), wf_ty_bool(), 0u);
    }
    return res;
}

// ---------------------------------------------------------------------------
// 11. Computed Goto Hub Finalization & Function Finalization
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static void wf_b1_emit_computed_goto(WfB1FnCtx* fc, WfB1Val target_val)
{
    if (wf_b1_ok(fc) && !fc->cur_terminated)
    {
        if (!fc->has_ind_br)
        {
            fc->ind_hub_bb = wf_opt_ssa_new_block(fc->ssa);
            fc->ind_target_var = wf_opt_ssa_decl_local(fc->ssa, WF_IR_TY_PTR, false, false, 8u, 8u);
            if (fc->ind_hub_bb == BUSTER_WF_IR_BB_NONE || fc->ind_target_var == UINT32_MAX)
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "computed goto hub allocation failed");
            }
            else
            {
                fc->has_ind_br = true;
            }
        }
        if (wf_b1_ok(fc))
        {
            const uint32_t ptr_id = wf_b1_convert_id(fc, wf_b1_materialize_rval(fc, target_val),
                                                     target_val.wf_ty, wf_ty_ptr(wf_ty_void(), 0u));
            if (!wf_opt_ssa_write_var(fc->ssa, fc->ind_target_var, ptr_id, 0u, 0u))
            {
                wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "computed goto target write failed");
            }
            else
            {
                wf_b1_emit_br(fc, fc->ind_hub_bb);
            }
        }
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_emit_return_val(WfB1FnCtx* fc, bool has_val, WfB1Val rv)
{
    if (wf_b1_ok(fc) && !fc->cur_terminated)
    {
        if (fc->ret_ir_ty == WF_IR_TY_VOID)
        {
            if (has_val && (wf_b1_v_mfl(rv) & BUSTER_WF_IR_F_VOLATILE) != 0u)
            {
                (void)wf_b1_materialize_rval(fc, rv);
            }
            (void)wf_b1_emit_checked(fc, WF_IR_OP_RET, WF_IR_TY_VOID, 0u,
                                     BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
        }
        else if (BUSTER_UNLIKELY(has_val && wf_b1_is_atomic_memory(fc->eng, rv.wf_ty)))
        {
            (void)wf_b1_refuse_type(fc, rv.wf_ty);
        }
        else if (has_val && wf_b1_convert_invalid(fc, rv, fc->ret_wf_ty))
        {
            // An error.
        }
        else if (has_val)
        {
            const uint32_t rid = fc->ret_ir_ty != WF_IR_TY_AGG ? wf_b1_materialize_as(fc, rv, fc->ret_wf_ty)
                                                               : wf_b1_materialize_rval(fc, rv);
            uint32_t meta = wf_b1_narrow_signed(fc, fc->ret_wf_ty) ? BUSTER_WF_IR_RET_SIGNED : 0u;
            if (BUSTER_UNLIKELY(fc->ret_ir_ty == WF_IR_TY_AGG))
            {
                uint32_t size = 0u;
                meta = (uint32_t)wf_b1_abi_class(fc, fc->ret_wf_ty, WF_B1_ABI_RESULT, fc->fn_target_bits, &size) << BUSTER_WF_IR_ABI_SHIFT;
            }
            (void)wf_b1_emit_checked(fc, WF_IR_OP_RET, WF_IR_TY_VOID, 0u, rid, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                     0u, 0u, meta);
        }
        else
        {
            // Fallthrough or bare `return;` in non-void function (C17 §5.1.2.2.3: main returns 0; else 0/undef).
            uint32_t z = BUSTER_WF_IR_VAL_NONE;
            uint32_t meta = 0u;
            if (fc->ret_ir_ty == WF_IR_TY_AGG)
            {
                uint32_t size = 0u;
                meta = (uint32_t)wf_b1_abi_class(fc, fc->ret_wf_ty, WF_B1_ABI_RESULT, fc->fn_target_bits, &size) << BUSTER_WF_IR_ABI_SHIFT;
                z = wf_b1_emit_checked(fc, WF_IR_OP_UNDEF, WF_IR_TY_AGG, 0u,
                                       BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            }
            else if (wf_ir_type_is_fp(fc->ret_ir_ty))
            {
                z = wf_b1_emit_fconst(fc, fc->ret_ir_ty, 0u);
            }
            else if (fc->ret_ir_ty == WF_IR_TY_PTR)
            {
                const uint32_t z64 = wf_b1_emit_iconst(fc, WF_IR_TY_I64, 0u);
                z = wf_b1_emit_checked(fc, WF_IR_OP_INTTOPTR, WF_IR_TY_PTR, 0u,
                                       z64, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            }
            else if (wf_ir_type_is_int(fc->ret_ir_ty))
            {
                z = wf_b1_emit_iconst(fc, fc->ret_ir_ty, 0u);
            }
            else
            {
                z = wf_b1_emit_checked(fc, WF_IR_OP_UNDEF, fc->ret_ir_ty, 0u,
                                       BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, 0u);
            }
            (void)wf_b1_emit_checked(fc, WF_IR_OP_RET, WF_IR_TY_VOID, 0u,
                                     z, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, 0u, 0u, meta);
        }
        fc->cur_terminated = true;
    }
}

BUSTER_WF_OPT_B1_COLD_OZ
static void wf_b1_finalize_func_rare_cold(WfB1FnCtx* fc)
{
    if (wf_b1_ok(fc) && fc->has_ind_br)
    {
        wf_opt_ssa_set_block(fc->ssa, fc->ind_hub_bb);
        fc->cur_terminated = false;
        uint32_t n_at = 0u;
        const uint32_t off = fc->ssa->ind_target_count;
        for (uint32_t i = 0u; i < fc->lbl_count; i += 1u)
        {
            if (fc->lbl_addr_taken[i] != 0u)
            {
                if (fc->ssa->ind_target_count >= fc->ssa->ind_target_cap)
                {
                    wf_b1_refuse(fc, WF_B1_REFUSE_CAP_EXCEEDED, "indirect_br target list capacity exceeded");
                    break;
                }
                fc->ssa->ind_targets[fc->ssa->ind_target_count++] = (WfOptIndTarget){
                    .target_bb = fc->lbl_bb[i],
                    .edge_ord = 0u,
                };
                n_at += 1u;
            }
        }
        if (wf_b1_ok(fc))
        {
            if (n_at == 0u)
            {
                (void)wf_b1_emit_checked(fc, WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u,
                                         BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                         0u, 0u, 0u);
            }
            else
            {
                wf_opt_ssa_ensure_late_stack(fc->ssa);
                uint32_t tgt = wf_opt_ssa_read_var(fc->ssa, fc->ind_target_var, 0u, 0u);
                tgt = wf_opt_ssa_freeze_clobbered_read(fc->ssa, tgt);
                (void)wf_b1_emit_checked(fc, WF_IR_OP_INDIRECT_BR, WF_IR_TY_VOID, 0u,
                                         tgt, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                         wf_ir_aux_pack(off, n_at), 0u, 0u);
            }
            fc->cur_terminated = true;
        }
    }
    wf_opt_ssa_flush_cur_bb(fc->ssa);
    for (uint32_t bb = 0u; bb < fc->ssa->block_count && wf_b1_ok(fc); bb += 1u)
    {
        const uint32_t tail = fc->ssa->bb_tail[bb];
        if (tail == UINT32_MAX || !wf_ir_op_is_terminator(fc->ssa->draft_inst[tail].op))
        {
            (void)wf_opt_ssa_emit_in_bb(fc->ssa, bb, WF_IR_OP_UNREACHABLE, WF_IR_TY_VOID, 0u,
                                        BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE, BUSTER_WF_IR_VAL_NONE,
                                        0u, 0u, 0u);
        }
    }
}

static bool wf_opt_promote_func(WfOptModule* mod, WfOptFunc* fn, WfOptIrArena* scratch,
                                const WfOptSsaBuilder* ssa);

BUSTER_WF_OPT_B1_SCAL_OZ
static void wf_b1_finalize_promote_cold(WfB1FnCtx* fc, uint32_t fn_idx)
{
    const uint8_t pf = fc->ssa->promo_flags;
    WfOptFunc* const pfn = &fc->mc->mod->funcs[fn_idx];
    if ((pf & BUSTER_WF_SSA_PF_HAS_AGG_OPS) != 0u)
    {
        pfn->flags |= BUSTER_WF_IR_FN_HAS_AGG_OPS;
    }
    pfn->promo_cost_adj = fc->ssa->promo_cost_adj;
    const bool allow_small_union = (pf & BUSTER_WF_SSA_PF_SMALL_UNION) != 0u && fc->fn_desc->tok_count <= 512u;
    const bool giant_fn = pfn->inst_count > 8192u || (pfn->block_count > 512u && pfn->home_count >= 96u);
    const bool want_scalar =
        !giant_fn && (pf & BUSTER_WF_SSA_PF_SMALL_ALLOCA) != 0u &&
        (fc->ssa->unaddressed_small_scalars != 0u || allow_small_union);
    if (want_scalar)
    {
        if (wf_opt_promote_func(fc->mc->mod, pfn, &fc->ssa->scratch, fc->ssa))
        {
            fc->ssa->draft_inst = NULL;
        }
    }
}

BUSTER_WF_OPT_B1_WARM
static bool wf_b1_finalize_func(WfB1FnCtx* fc, uint32_t sym_id, const uint8_t* param_ir_tys,
                                const uint32_t* param_agg_sizes, uint32_t nparams, uint32_t* out_fn_idx)
{
    bool ok = false;
    if (BUSTER_UNLIKELY(fc->eng->failed))
    {
        wf_b1_refuse(fc, WF_B1_REFUSE_UNSUPPORTED_EXPR, "engine failed");
    }
    if (wf_b1_ok(fc))
    {
        if (!fc->cur_terminated)
        {
            wf_b1_emit_return_val(fc, false, (WfB1Val){ 0 });
        }
        wf_opt_ssa_flush_cur_bb(fc->ssa);
        if (BUSTER_UNLIKELY(fc->has_ind_br || fc->ssa->emit_order_cnt != fc->ssa->block_count ||
                            (fc->ssa->cur_bb < fc->ssa->block_count && fc->ssa->bb_count[fc->ssa->cur_bb] == 0u) ||
                            fc->lbl_count != 0u))
        {
            wf_b1_finalize_func_rare_cold(fc);
        }
        if (wf_b1_ok(fc))
        {
            uint32_t fn_flags = 0u;
            if (fc->is_variadic)
            {
                fn_flags |= BUSTER_WF_IR_FN_VARIADIC;
            }
            if ((fc->fn_desc->flags & BUSTER_WF_OPT_FN_STATIC) != 0u)
            {
                fn_flags |= BUSTER_WF_IR_FN_STATIC;
            }
            if (BUSTER_UNLIKELY(fc->ret_ir_ty == WF_IR_TY_AGG))
            {
                uint32_t size = 0u;
                const uint8_t cls = wf_b1_abi_class(fc, fc->ret_wf_ty, WF_B1_ABI_RESULT, fc->fn_target_bits, &size);
                fn_flags |= BUSTER_WF_IR_FN_RETURNS_AGG;
                fn_flags |= wf_ir_abi_in_memory(cls) ? BUSTER_WF_IR_FN_RETURNS_IN_MEMORY : 0u;
            }
            if (!wf_opt_ssa_finalize(fc->ssa, fc->mc->mod, sym_id, fc->ret_ir_ty, fc->ret_agg_size, fn_flags,
                                     param_ir_tys, param_agg_sizes, nparams, out_fn_idx))
            {
                const bool full = fc->mc->mod->param_used + nparams > fc->mc->mod->param_cap;
                wf_b1_refuse(fc, full ? WF_B1_REFUSE_OOM : WF_B1_REFUSE_SSA_FINALIZE, full ? "no memory for the module's parameters" : "wf_opt_ssa_finalize failed");
            }
            else
            {
                if (BUSTER_UNLIKELY(fc->need_isa != 0u))
                {
                    fc->mc->mod->funcs[*out_fn_idx].isa |= fc->need_isa;
                }
                if (BUSTER_UNLIKELY((((uint32_t)fc->ssa->promo_flags &
                                      (BUSTER_WF_SSA_PF_HAS_AGG_OPS | BUSTER_WF_SSA_PF_SMALL_UNION |
                                       BUSTER_WF_SSA_PF_HAS_COST_ADJ)) |
                                     (uint32_t)fc->ssa->unaddressed_small_scalars) != 0u))
                {
                    wf_b1_finalize_promote_cold(fc, *out_fn_idx);
                }
                ok = true;
            }
        }
    }
    return ok;
}

#include <buster/compiler/opt/b1_c17.c>
#include <buster/compiler/opt/b1_vec.c>
#include <buster/compiler/opt/promote.c>
