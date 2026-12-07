// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's second sink (#3817's step 3, #4191): the hooks. Where the generator's x86 sink writes an
// instruction for a reduction, the stream sink writes an entry of the typed stream Tier 1 reads (typed_stream.h). The
// sink is chosen where the unit is compiled, as -g's hooks are (BUSTER_TAPE_DWARF): c_tape_stream.c compiles the path's
// files with BUSTER_TAPE_STREAM set, and its hooks call c_tape_stream_sink.c. In the path's other units (c_tape.c, a
// plain -c's, and c_tape_g.c) each hook below is nothing, so their code is what it was before the sink existed (G2).
//
// A hook is one line at a reduction's call site: the function's start and end, a parameter's and a local's binding, a
// statement's start, an operator pushed and reduced, a call, an initializer's and an expression statement's value, a
// return; and one where a construct outside the sink's slices is read (a refusal), an attribute's name among them.
// Control flow has its own: a control pushed and closed, a condition read, a for statement's top, an else, the place a
// continue goes to, and where `&&`, `||`, `?` and `:` decide which code runs. Places have four: a member taken, a
// subscript closed, `++` or `--`, and the comma operator (its left operand a discard, as a statement's value is). The
// sink's file says what each one writes.

#ifndef BUSTER_C_TAPE_STREAM_H
#define BUSTER_C_TAPE_STREAM_H

#ifndef BUSTER_TAPE_STREAM
#define BUSTER_TAPE_STREAM 0
#endif

#if BUSTER_TAPE_STREAM

typedef struct TapeCC TapeCC;
typedef struct TapeValue TapeValue;
typedef struct TapeOp TapeOp;
typedef struct TapeStream TapeStream;
typedef struct TapeControl TapeControl;

static void tape_stream_refuse(TapeCC* cc, const char* reason);
static void tape_stream_attribute(TapeCC* cc);
static void tape_stream_bracket(TapeCC* cc, uint32_t qualifier);
static void tape_stream_function_begin(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name);
static void tape_stream_function_end(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name);
static void tape_stream_parameter(TapeCC* cc, uint32_t index, TapeValue* binding);
static void tape_stream_local(TapeCC* cc, TapeValue* binding);
static void tape_stream_statement(TapeCC* cc, uint32_t kind);
static void tape_stream_operator(TapeCC* cc, const TapeOp* op);
static void tape_stream_reduce(TapeCC* cc, const TapeOp* op);
static void tape_stream_reduced(TapeCC* cc);
static void tape_stream_call(TapeCC* cc, const TapeValue* callee, uint32_t function_type, bool through_pointer);
static void tape_stream_initialize(TapeCC* cc, bool is_static, int32_t base, uint32_t type);
static void tape_stream_discard(TapeCC* cc, const TapeValue* value);
static void tape_stream_return(TapeCC* cc, const TapeValue* value, uint32_t result_type);
static void tape_stream_control(TapeCC* cc, const TapeControl* control);
static void tape_stream_condition(TapeCC* cc, const TapeControl* control);
static void tape_stream_top(TapeCC* cc, const TapeControl* control);
static void tape_stream_else(TapeCC* cc);
static void tape_stream_continue(TapeCC* cc);
static void tape_stream_close(TapeCC* cc);
static void tape_stream_logical(TapeCC* cc, bool is_and);
static void tape_stream_question(TapeCC* cc);
static void tape_stream_colon(TapeCC* cc);
static void tape_stream_member(TapeCC* cc, const TapeValue* value, uint32_t name, bool arrow);
static void tape_stream_index(TapeCC* cc);
static void tape_stream_incdec(TapeCC* cc, uint32_t token, bool postfix);
static void tape_stream_comma(TapeCC* cc);

#define BUSTER_TAPE_STREAM_REFUSE(cc, reason) tape_stream_refuse((cc), (reason))
#define BUSTER_TAPE_STREAM_ATTRIBUTE(cc) tape_stream_attribute((cc))
#define BUSTER_TAPE_STREAM_BRACKET(cc, qualifier) tape_stream_bracket((cc), (qualifier))
#define BUSTER_TAPE_STREAM_FUNCTION_BEGIN(cc, sym, type, name) tape_stream_function_begin((cc), (sym), (type), (name))
#define BUSTER_TAPE_STREAM_FUNCTION_END(cc, sym, type, name) tape_stream_function_end((cc), (sym), (type), (name))
#define BUSTER_TAPE_STREAM_PARAMETER(cc, index, binding) tape_stream_parameter((cc), (index), (binding))
#define BUSTER_TAPE_STREAM_LOCAL(cc, binding) tape_stream_local((cc), (binding))
#define BUSTER_TAPE_STREAM_STATEMENT(cc, kind) tape_stream_statement((cc), (kind))
#define BUSTER_TAPE_STREAM_OPERATOR(cc, op) tape_stream_operator((cc), (op))
#define BUSTER_TAPE_STREAM_REDUCE(cc, op) tape_stream_reduce((cc), (op))
#define BUSTER_TAPE_STREAM_REDUCED(cc) tape_stream_reduced((cc))
#define BUSTER_TAPE_STREAM_CALL(cc, callee, function_type, through_pointer) tape_stream_call((cc), (callee), (function_type), (through_pointer))
#define BUSTER_TAPE_STREAM_INITIALIZE(cc, is_static, base, type) tape_stream_initialize((cc), (is_static), (base), (type))
#define BUSTER_TAPE_STREAM_DISCARD(cc, value) tape_stream_discard((cc), (value))
#define BUSTER_TAPE_STREAM_RETURN(cc, value, result_type) tape_stream_return((cc), (value), (result_type))
#define BUSTER_TAPE_STREAM_CONTROL(cc, control) tape_stream_control((cc), (control))
#define BUSTER_TAPE_STREAM_CONDITION(cc, control) tape_stream_condition((cc), (control))
#define BUSTER_TAPE_STREAM_TOP(cc, control) tape_stream_top((cc), (control))
#define BUSTER_TAPE_STREAM_ELSE(cc) tape_stream_else((cc))
#define BUSTER_TAPE_STREAM_CONTINUE(cc) tape_stream_continue((cc))
#define BUSTER_TAPE_STREAM_CLOSE(cc) tape_stream_close((cc))
#define BUSTER_TAPE_STREAM_LOGICAL(cc, is_and) tape_stream_logical((cc), (is_and))
#define BUSTER_TAPE_STREAM_QUESTION(cc) tape_stream_question((cc))
#define BUSTER_TAPE_STREAM_COLON(cc) tape_stream_colon((cc))
#define BUSTER_TAPE_STREAM_MEMBER(cc, value, name, arrow) tape_stream_member((cc), (value), (name), (arrow))
#define BUSTER_TAPE_STREAM_INDEX(cc) tape_stream_index((cc))
#define BUSTER_TAPE_STREAM_INCDEC(cc, token, postfix) tape_stream_incdec((cc), (token), (postfix))
#define BUSTER_TAPE_STREAM_COMMA(cc) tape_stream_comma((cc))

#else

#define BUSTER_TAPE_STREAM_REFUSE(cc, reason) ((void)0)
#define BUSTER_TAPE_STREAM_ATTRIBUTE(cc) ((void)0)
#define BUSTER_TAPE_STREAM_BRACKET(cc, qualifier) ((void)0)
#define BUSTER_TAPE_STREAM_FUNCTION_BEGIN(cc, sym, type, name) ((void)0)
#define BUSTER_TAPE_STREAM_FUNCTION_END(cc, sym, type, name) ((void)0)
#define BUSTER_TAPE_STREAM_PARAMETER(cc, index, binding) ((void)0)
#define BUSTER_TAPE_STREAM_LOCAL(cc, binding) ((void)0)
#define BUSTER_TAPE_STREAM_STATEMENT(cc, kind) ((void)0)
#define BUSTER_TAPE_STREAM_OPERATOR(cc, op) ((void)0)
#define BUSTER_TAPE_STREAM_REDUCE(cc, op) ((void)0)
#define BUSTER_TAPE_STREAM_REDUCED(cc) ((void)0)
#define BUSTER_TAPE_STREAM_CALL(cc, callee, function_type, through_pointer) ((void)0)
#define BUSTER_TAPE_STREAM_INITIALIZE(cc, is_static, base, type) ((void)0)
#define BUSTER_TAPE_STREAM_DISCARD(cc, value) ((void)0)
#define BUSTER_TAPE_STREAM_RETURN(cc, value, result_type) ((void)0)
#define BUSTER_TAPE_STREAM_CONTROL(cc, control) ((void)0)
#define BUSTER_TAPE_STREAM_CONDITION(cc, control) ((void)0)
#define BUSTER_TAPE_STREAM_TOP(cc, control) ((void)0)
#define BUSTER_TAPE_STREAM_ELSE(cc) ((void)0)
#define BUSTER_TAPE_STREAM_CONTINUE(cc) ((void)0)
#define BUSTER_TAPE_STREAM_CLOSE(cc) ((void)0)
#define BUSTER_TAPE_STREAM_LOGICAL(cc, is_and) ((void)0)
#define BUSTER_TAPE_STREAM_QUESTION(cc) ((void)0)
#define BUSTER_TAPE_STREAM_COLON(cc) ((void)0)
#define BUSTER_TAPE_STREAM_MEMBER(cc, value, name, arrow) ((void)0)
#define BUSTER_TAPE_STREAM_INDEX(cc) ((void)0)
#define BUSTER_TAPE_STREAM_INCDEC(cc, token, postfix) ((void)0)
#define BUSTER_TAPE_STREAM_COMMA(cc) ((void)0)

#endif

#endif
