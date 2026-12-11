// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's -Wall variant (#4250, #4243's list 3): the hooks. -Wall turns on warnings that are off by default
// (the full pipeline's c_check_warning_policy.c has the groups), and the path leaves a unit wherever one of them could be
// printed, as it does for the default ones (#3820): a unit it writes is one the full pipeline writes silently. The checks
// are passes of their own on the generator's cold sides (c_tape_wall.c): c_tape_w.c compiles the path's files with
// BUSTER_TAPE_WALL set, and its hooks call them. In the path's other units each hook below is nothing, so their code is
// what it was before the variant existed (G2).
//
// The hooks: a name an expression reads or writes, and one read elsewhere (a for statement's condition and step taken
// whole, sizeof and typeof of a name, offsetof's index, an asm operand); a binding made in a block and undone at its
// scope's end; a block's declaration and a file-scope one; a plain assignment's operator and its end; a function's
// start and end and the unit's end; a label's use, a jump; a for statement's condition, step, body and end; && and ||, a
// subscript, a truth's operand; a typedef's name read as a specifier; an expression's bottom (its mode), and a comma's
// left operand discarded; an attribute without arguments read (the unused attribute, #4673). For -Wextra's (#4250's
// third slice): a definition's parameter bound, and an integer comparison's operands. For -Wpedantic's (#4648): a
// construct it speaks of the generator met, and a file-scope token. Each check leaves only for a family the command
// turns on (CTapeRequest.wall_families).

#ifndef BUSTER_C_TAPE_WALL_H
#define BUSTER_C_TAPE_WALL_H

#ifndef BUSTER_TAPE_WALL
#define BUSTER_TAPE_WALL 0
#endif

// How a name is used where no expression's operator says (BUSTER_TAPE_WALL_USE).
#define BUSTER_TAPE_WALL_USE_READ 0u        // its value read
#define BUSTER_TAPE_WALL_USE_UNEVALUATED 1u // named where nothing is evaluated: sizeof's, typeof's operand
#define BUSTER_TAPE_WALL_USE_STEP 2u        // a for statement's step, `i++` taken whole: read and modified
#define BUSTER_TAPE_WALL_USE_OUTPUT 3u      // an asm statement's output ("=r"): written
#define BUSTER_TAPE_WALL_USE_INOUT 4u       // an asm statement's input and output ("+r"): read and written

// What a block's declaration declares (BUSTER_TAPE_WALL_LOCAL).
#define BUSTER_TAPE_WALL_DECLARE_AUTOMATIC 0u // an automatic object
#define BUSTER_TAPE_WALL_DECLARE_STATIC 1u    // a function's static object
#define BUSTER_TAPE_WALL_DECLARE_TYPEDEF 2u   // a block's typedef

#if BUSTER_TAPE_WALL

typedef struct TapeCC TapeCC;
typedef struct TapeOp TapeOp;
typedef struct TapeUndo TapeUndo;
typedef struct TapeValue TapeValue;
typedef struct TapeControl TapeControl;
typedef struct TapeLabel TapeLabel;
typedef struct TapeAttributes TapeAttributes;

static bool tape_wall_reaches_open(const TapeCC* cc);
static inline void tape_wall_name(TapeCC* cc, const uint8_t* at, const uint32_t* data);
static void tape_wall_use(TapeCC* cc, uint32_t ident, uint32_t use);
static inline void tape_wall_bind(TapeCC* cc, uint32_t ident, uint32_t undo);
static inline void tape_wall_unbind(TapeCC* cc, uint32_t ident, uint32_t undo);
static void tape_wall_local(TapeCC* cc, uint32_t ident, uint32_t declare, uint32_t type, bool initialized, const TapeAttributes* a, const TapeAttributes* b);
static void tape_wall_initialized(TapeCC* cc, uint32_t ident);
static void tape_wall_file(TapeCC* cc, uint32_t ident, bool internal, bool is_inline, const TapeAttributes* a, const TapeAttributes* b, bool function);
static void tape_wall_attribute(TapeCC* cc, TapeAttributes* attributes, uint32_t id);
static uint32_t tape_wall_target(TapeCC* cc, uint32_t ident);
static void tape_wall_assigned(TapeCC* cc, const TapeOp* op);
static void tape_wall_function_begin(TapeCC* cc, uint32_t name);
static void tape_wall_function_end(TapeCC* cc);
static void tape_wall_unit_end(TapeCC* cc);
static void tape_wall_label_used(TapeCC* cc, TapeLabel* label);
static void tape_wall_control(TapeCC* cc);
static void tape_wall_label(TapeCC* cc);
static void tape_wall_jump(TapeCC* cc);
static void tape_wall_continue(TapeCC* cc, const TapeControl* control);
static void tape_wall_for_condition(TapeCC* cc, const TapeControl* control);
static void tape_wall_for_step(TapeCC* cc, const TapeControl* control);
static void tape_wall_for_body(TapeCC* cc, const TapeControl* control);
static void tape_wall_for_end(TapeCC* cc, const TapeControl* control);
static void tape_wall_logical(TapeCC* cc, uint32_t token, uint32_t at);
static void tape_wall_equality(TapeCC* cc, uint32_t at);
static void tape_wall_index(TapeCC* cc, const TapeValue* base, const TapeValue* index);
static void tape_wall_truth(TapeCC* cc, uint32_t shape);
static void tape_wall_typedef_named(TapeCC* cc, uint32_t ident);
static void tape_wall_discarded(TapeCC* cc, uint32_t shape);
static void tape_wall_parameter(TapeCC* cc, uint32_t ident);
static void tape_wall_compare(TapeCC* cc, uint32_t token, const TapeValue* a, const TapeValue* b, uint32_t ca, uint32_t cb);
static inline void tape_wall_truths(TapeCC* cc, uint32_t truths);
static void tape_wall_bool(TapeCC* cc, uint32_t shape);
static void tape_wall_argument(TapeCC* cc, const TapeValue* callee, uint32_t argument, uint32_t shape);
static void tape_wall_pedantic(TapeCC* cc, const char* reason);

#define BUSTER_TAPE_WALL_NAME(cc, at, data) tape_wall_name((cc), (at), (data))
#define BUSTER_TAPE_WALL_USE(cc, ident, use) tape_wall_use((cc), (ident), (use))
#define BUSTER_TAPE_WALL_BIND(cc, ident, undo) tape_wall_bind((cc), (ident), (undo))
#define BUSTER_TAPE_WALL_PARAMETER(cc, ident) tape_wall_parameter((cc), (ident))
#define BUSTER_TAPE_WALL_COMPARE(cc, token, a, b, ca, cb) tape_wall_compare((cc), (token), (a), (b), (ca), (cb))
#define BUSTER_TAPE_WALL_UNBIND(cc, ident, undo) tape_wall_unbind((cc), (ident), (undo))
#define BUSTER_TAPE_WALL_LOCAL(cc, ident, declare, type, initialized, a, b) tape_wall_local((cc), (ident), (declare), (type), (initialized), (a), (b))
#define BUSTER_TAPE_WALL_INITIALIZED(cc, ident) tape_wall_initialized((cc), (ident))
#define BUSTER_TAPE_WALL_FILE(cc, ident, internal, is_inline, a, b, function) tape_wall_file((cc), (ident), (internal), (is_inline), (a), (b), (function))
#define BUSTER_TAPE_WALL_ATTRIBUTE(cc, attributes, id) tape_wall_attribute((cc), (attributes), (id))
#define BUSTER_TAPE_WALL_ASSIGN_OP(cc, op, ident) ((op).c = tape_wall_target((cc), (ident)))
#define BUSTER_TAPE_WALL_ASSIGNED(cc, op) tape_wall_assigned((cc), (op))
#define BUSTER_TAPE_WALL_FUNCTION_BEGIN(cc, name) tape_wall_function_begin((cc), (name))
#define BUSTER_TAPE_WALL_FUNCTION_END(cc) tape_wall_function_end((cc))
#define BUSTER_TAPE_WALL_UNIT_END(cc) tape_wall_unit_end((cc))
#define BUSTER_TAPE_WALL_LABEL_USED(cc, label) tape_wall_label_used((cc), (label))
#define BUSTER_TAPE_WALL_CONTROL(cc) tape_wall_control((cc))
#define BUSTER_TAPE_WALL_LABEL(cc) tape_wall_label((cc))
#define BUSTER_TAPE_WALL_JUMP(cc) tape_wall_jump((cc))
#define BUSTER_TAPE_WALL_CONTINUE(cc, control) tape_wall_continue((cc), (control))
#define BUSTER_TAPE_WALL_FOR_CONDITION(cc, control) tape_wall_for_condition((cc), (control))
#define BUSTER_TAPE_WALL_FOR_STEP(cc, control) tape_wall_for_step((cc), (control))
#define BUSTER_TAPE_WALL_FOR_BODY(cc, control) tape_wall_for_body((cc), (control))
#define BUSTER_TAPE_WALL_FOR_END(cc, control) tape_wall_for_end((cc), (control))
#define BUSTER_TAPE_WALL_LOGICAL(cc, token, at) tape_wall_logical((cc), (token), (at))
#define BUSTER_TAPE_WALL_EQUALITY(cc, at) tape_wall_equality((cc), (at))
#define BUSTER_TAPE_WALL_INDEX(cc, base, index) tape_wall_index((cc), (base), (index))
#define BUSTER_TAPE_WALL_TRUTH(cc, shape) tape_wall_truth((cc), (shape))
#define BUSTER_TAPE_WALL_TYPEDEF_NAMED(cc, ident) tape_wall_typedef_named((cc), (ident))
#define BUSTER_TAPE_WALL_BOOL(cc, shape) tape_wall_bool((cc), (shape))
#define BUSTER_TAPE_WALL_ARGUMENT(cc, callee, argument, shape) tape_wall_argument((cc), (callee), (argument), (shape))
#define BUSTER_TAPE_WALL_DISCARDED(cc, shape) tape_wall_discarded((cc), (shape))
#define BUSTER_TAPE_WALL_BASE(op, mode) ((op).c = (mode))
#define BUSTER_TAPE_WALL_PEDANTIC(cc, reason) tape_wall_pedantic((cc), (reason))
#define BUSTER_TAPE_WALL_FILE_TOKEN(cc, kind) ((cc)->wall->tokens |= (uint32_t)((kind) != TAPE_EOF && (kind) != TAPE_RAW_FUNC))

#else

#define BUSTER_TAPE_WALL_NAME(cc, at, data) ((void)0)
#define BUSTER_TAPE_WALL_USE(cc, ident, use) ((void)0)
#define BUSTER_TAPE_WALL_BIND(cc, ident, undo) ((void)0)
#define BUSTER_TAPE_WALL_PARAMETER(cc, ident) ((void)0)
#define BUSTER_TAPE_WALL_COMPARE(cc, token, a, b, ca, cb) ((void)0)
#define BUSTER_TAPE_WALL_UNBIND(cc, ident, undo) ((void)0)
#define BUSTER_TAPE_WALL_LOCAL(cc, ident, declare, type, initialized, a, b) ((void)0)
#define BUSTER_TAPE_WALL_INITIALIZED(cc, ident) ((void)0)
#define BUSTER_TAPE_WALL_FILE(cc, ident, internal, is_inline, a, b, function) ((void)0)
#define BUSTER_TAPE_WALL_ATTRIBUTE(cc, attributes, id) ((void)0)
#define BUSTER_TAPE_WALL_ASSIGN_OP(cc, op, ident) ((void)0)
#define BUSTER_TAPE_WALL_ASSIGNED(cc, op) ((void)0)
#define BUSTER_TAPE_WALL_FUNCTION_BEGIN(cc, name) ((void)0)
#define BUSTER_TAPE_WALL_FUNCTION_END(cc) ((void)0)
#define BUSTER_TAPE_WALL_UNIT_END(cc) ((void)0)
#define BUSTER_TAPE_WALL_LABEL_USED(cc, label) ((void)0)
#define BUSTER_TAPE_WALL_CONTROL(cc) ((void)0)
#define BUSTER_TAPE_WALL_LABEL(cc) ((void)0)
#define BUSTER_TAPE_WALL_JUMP(cc) ((void)0)
#define BUSTER_TAPE_WALL_CONTINUE(cc, control) ((void)0)
#define BUSTER_TAPE_WALL_FOR_CONDITION(cc, control) ((void)0)
#define BUSTER_TAPE_WALL_FOR_STEP(cc, control) ((void)0)
#define BUSTER_TAPE_WALL_FOR_BODY(cc, control) ((void)0)
#define BUSTER_TAPE_WALL_FOR_END(cc, control) ((void)0)
#define BUSTER_TAPE_WALL_LOGICAL(cc, token, at) ((void)0)
#define BUSTER_TAPE_WALL_EQUALITY(cc, at) ((void)0)
#define BUSTER_TAPE_WALL_INDEX(cc, base, index) ((void)0)
#define BUSTER_TAPE_WALL_TRUTH(cc, shape) ((void)0)
#define BUSTER_TAPE_WALL_TYPEDEF_NAMED(cc, ident) ((void)0)
#define BUSTER_TAPE_WALL_BOOL(cc, shape) ((void)0)
#define BUSTER_TAPE_WALL_ARGUMENT(cc, callee, argument, shape) ((void)0)
#define BUSTER_TAPE_WALL_DISCARDED(cc, shape) ((void)0)
#define BUSTER_TAPE_WALL_BASE(op, mode) ((void)0)
#define BUSTER_TAPE_WALL_PEDANTIC(cc, reason) ((void)0)
#define BUSTER_TAPE_WALL_FILE_TOKEN(cc, kind) ((void)0)

#endif

#endif
