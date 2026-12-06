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
// The sink's file says what each one writes.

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

static void tape_stream_refuse(TapeCC* cc, const char* reason);
static void tape_stream_attribute(TapeCC* cc);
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

#define BUSTER_TAPE_STREAM_REFUSE(cc, reason) tape_stream_refuse((cc), (reason))
#define BUSTER_TAPE_STREAM_ATTRIBUTE(cc) tape_stream_attribute((cc))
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

#else

#define BUSTER_TAPE_STREAM_REFUSE(cc, reason) ((void)0)
#define BUSTER_TAPE_STREAM_ATTRIBUTE(cc) ((void)0)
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

#endif

#endif
