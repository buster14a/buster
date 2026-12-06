// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #2541's general splice fixtures: callees of any control flow (a diamond, several returns, a loop, a switch, calls of
// their own, stack objects with and without lifetime markers, an unreachable path, parameters that don't begin the body,
// stores to memory, and a callee that never returns) expanded into callers that call them from their entry, from a
// loop's latch, twice from a phi's block, before a branch whose successor's phi names the call's block, under a guard,
// and from a switch's targets. Each unit is generated from text templates with random constants, at two integer types,
// and with each callee as written and with a constant ahead of its parameters (ir_inline_cfg_shift), whose first batch
// the splice packs; and runs on the shared IR interpreter (an oracle independent of the inliner) before
// inlining, after it, and after SROA and SSA promotion of the caller; the inliner's two twins must write the same columns
// (ir_inline_test_run). Callees of up to 40 parameters, first in the body and spread through it and its second block
// (ir_inline_test_general_wide, #3449), take each way the splice maps a value among the parameters. A by-value
// callee with two returns, each of its own object's address, checks the aggregate result's phi and the lifetime ends'
// place after its copy. Include after ir_optimize_inline_simd_test.c, whose parse and run helpers it uses.

#include <stdarg.h>

#define BUSTER_IR_INLINE_CFG_TEXT 8192u
#define BUSTER_IR_INLINE_CFG_CALLEES 9u
#define BUSTER_IR_INLINE_CFG_CALLERS 6u
#define BUSTER_IR_INLINE_CFG_TRIALS 24u
#define BUSTER_IR_INLINE_CFG_MEMORY 64u
// The memory binding's symbol, which the store callee writes through.
#define BUSTER_IR_INLINE_CFG_BUFFER 90u

typedef struct IrInlineCfgText IrInlineCfgText;
struct IrInlineCfgText
{
    char text[BUSTER_IR_INLINE_CFG_TEXT];
    uint32_t length;
    const char* type;
};

static void ir_inline_cfg_line(IrInlineCfgText* text, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    const int written = vsnprintf(text->text + text->length, BUSTER_IR_INLINE_CFG_TEXT - text->length, format, arguments);
    va_end(arguments);
    text->length += written > 0 && (uint32_t)written < BUSTER_IR_INLINE_CFG_TEXT - text->length ? (uint32_t)written : 0;
}

// A constant of the template's type, as the IR's text writes one: 32 hex digits.
static void ir_inline_cfg_constant(char* buffer, uint64_t value)
{
    snprintf(buffer, 40, "0x0000000000000000%016" PRIx64, value);
}

static void ir_inline_cfg_begin(IrInlineCfgText* text, const char* type)
{
    text->length = 0;
    text->type = type;
    ir_inline_cfg_line(text, "function (%s, %s) -> %s {\n", type, type, type);
}

// Callee `shape` of symbol 2 (the file's comment), of two parameters and a result of the text's type; k1 its constant.
static void ir_inline_cfg_callee(IrInlineCfgText* text, uint32_t shape, uint64_t k1)
{
    const char* t = text->type;
    char k[40];
    char zero[40];
    char one[40];
    char two[40];
    char three[40];
    char seven[40];
    ir_inline_cfg_constant(k, k1);
    ir_inline_cfg_constant(zero, 0);
    ir_inline_cfg_constant(one, 1);
    ir_inline_cfg_constant(two, 2);
    ir_inline_cfg_constant(three, 3);
    ir_inline_cfg_constant(seven, 7);
    ir_inline_cfg_begin(text, t);
    if (shape == 5)
    {
        ir_inline_cfg_line(text, "  slot $0 size=8 align=8 type=void flags=0x01\n  slot $1 size=8 align=8 type=void flags=0x01\n");
    }
    if (shape == 7)
    {
        // Its parameters don't begin it: the splice packs its first batch.
        ir_inline_cfg_line(text, "b0:\n  %%0 = const.%s %s\n  %%1 = param.%s 0\n  %%2 = param.%s 1\n", t, k, t, t);
    }
    else
    {
        ir_inline_cfg_line(text, "b0:\n  %%0 = param.%s 0\n  %%1 = param.%s 1\n", t, t);
    }
    switch (shape)
    {
        case 0:
            // A diamond joined by a phi.
            ir_inline_cfg_line(text, "  %%2 = const.%s %s\n  %%3 = icmp.i1 %%0, %%1 ult\n  %%4 = cbr.void %%3, b1, b2\n", t, k);
            ir_inline_cfg_line(text, "b1:\n  %%5 = add.%s %%0, %%2\n  %%6 = br.void b3\n", t);
            ir_inline_cfg_line(text, "b2:\n  %%7 = xor.%s %%1, %%2\n  %%8 = br.void b3\n", t);
            ir_inline_cfg_line(text, "b3:\n  %%9 = phi.%s [%%5, b1], [%%7, b2]\n  %%10 = ret.void %%9\n", t);
            break;
        case 1:
            // Two returns.
            ir_inline_cfg_line(text, "  %%2 = const.%s %s\n  %%3 = icmp.i1 %%0, %%1 ult\n  %%4 = cbr.void %%3, b1, b2\n", t, k);
            ir_inline_cfg_line(text, "b1:\n  %%5 = sub.%s %%1, %%0\n  %%6 = ret.void %%5\n", t);
            ir_inline_cfg_line(text, "b2:\n  %%7 = mul.%s %%0, %%2\n  %%8 = ret.void %%7\n", t);
            break;
        case 2:
            // A loop of p0 & 7 trips whose header's phis name its latch's later values.
            ir_inline_cfg_line(text, "  %%2 = const.%s %s\n  %%3 = const.%s %s\n  %%4 = const.%s %s\n  %%5 = and.%s %%0, %%4\n  %%6 = br.void b1\n", t, zero, t, one, t, seven, t);
            ir_inline_cfg_line(text, "b1:\n  %%7 = phi.%s [%%2, b0], [%%12, b2]\n  %%8 = phi.%s [%%1, b0], [%%11, b2]\n  %%9 = icmp.i1 %%7, %%5 ult\n  %%10 = cbr.void %%9, b2, b3\n", t, t);
            ir_inline_cfg_line(text, "b2:\n  %%11 = xor.%s %%8, %%7\n  %%12 = add.%s %%7, %%3\n  %%13 = br.void b1\n", t, t);
            ir_inline_cfg_line(text, "b3:\n  %%14 = ret.void %%8\n");
            break;
        case 3:
            // A switch whose targets and default each return.
            ir_inline_cfg_line(text, "  %%2 = const.%s %s\n  %%3 = and.%s %%0, %%2\n  %%4 = switch.void %%3, default b4, [%s, b1], [%s, b2], [%s, b3]\n", t, three, t, zero, one, two);
            ir_inline_cfg_line(text, "b1:\n  %%5 = ret.void %%1\n");
            ir_inline_cfg_line(text, "b2:\n  %%6 = const.%s %s\n  %%7 = add.%s %%1, %%6\n  %%8 = ret.void %%7\n", t, k, t);
            ir_inline_cfg_line(text, "b3:\n  %%9 = xor.%s %%0, %%1\n  %%10 = ret.void %%9\n", t);
            ir_inline_cfg_line(text, "b4:\n  %%11 = sub.%s %%0, %%1\n  %%12 = ret.void %%11\n", t);
            break;
        case 4:
            // Calls of its own: an external function's, which stays a call, and a leaf's, expanded first.
            ir_inline_cfg_line(text, "  %%2 = icmp.i1 %%0, %%1 ult\n  %%3 = cbr.void %%2, b1, b2\n");
            ir_inline_cfg_line(text, "b1:\n  %%4 = call.%s @5(%%0, %%1) fixed=(%s, %s) variadic=0\n  %%5 = br.void b3\n", t, t, t);
            ir_inline_cfg_line(text, "b2:\n  %%6 = call.%s @3(%%1, %%0) fixed=(%s, %s) variadic=0\n  %%7 = br.void b3\n", t, t, t);
            ir_inline_cfg_line(text, "b3:\n  %%8 = phi.%s [%%4, b1], [%%6, b2]\n  %%9 = ret.void %%8\n", t);
            break;
        case 5:
            // Stack objects: $0 without lifetime markers, which the expansion brackets, and $1 with its own.
            ir_inline_cfg_line(text, "  %%2 = stack_addr.ptr $0\n  %%3 = store.void %%2, %%0 align=8\n  %%4 = icmp.i1 %%0, %%1 ult\n  %%5 = cbr.void %%4, b1, b2\n");
            ir_inline_cfg_line(text, "b1:\n  %%6 = load.%s %%2 align=8\n  %%7 = add.%s %%6, %%1\n  %%8 = store.void %%2, %%7 align=8\n  %%9 = br.void b2\n", t, t);
            ir_inline_cfg_line(text, "b2:\n  %%10 = lifetime.void $1 start\n  %%11 = stack_addr.ptr $1\n  %%12 = store.void %%11, %%1 align=8\n  %%13 = load.%s %%2 align=8\n", t);
            ir_inline_cfg_line(text, "  %%14 = load.%s %%11 align=8\n  %%15 = xor.%s %%13, %%14\n  %%16 = lifetime.void $1 end\n  %%17 = ret.void %%15\n", t, t);
            break;
        case 6:
            // A path that never runs ends in unreachable.
            ir_inline_cfg_line(text, "  %%2 = const.%s %s\n  %%3 = icmp.i1 %%0, %%2 ult\n  %%4 = cbr.void %%3, b1, b2\n", t, zero);
            ir_inline_cfg_line(text, "b1:\n  %%5 = unreachable.void\n");
            ir_inline_cfg_line(text, "b2:\n  %%6 = add.%s %%0, %%1\n  %%7 = ret.void %%6\n", t);
            break;
        case 7:
            ir_inline_cfg_line(text, "  %%3 = icmp.i1 %%1, %%2 ult\n  %%4 = cbr.void %%3, b1, b2\n");
            ir_inline_cfg_line(text, "b1:\n  %%5 = add.%s %%1, %%0\n  %%6 = ret.void %%5\n", t);
            ir_inline_cfg_line(text, "b2:\n  %%7 = sub.%s %%2, %%0\n  %%8 = ret.void %%7\n", t);
            break;
        default:
            // Stores to memory, at an address row each way, which the comparison reads.
            ir_inline_cfg_line(text, "  %%2 = symbol_addr.ptr @%u\n  %%3 = const.%s %s\n  %%4 = and.%s %%0, %%3\n  %%5 = icmp.i1 %%4, %%3 eq\n  %%6 = cbr.void %%5, b1, b2\n",
                               BUSTER_IR_INLINE_CFG_BUFFER, t, one, t);
            ir_inline_cfg_line(text, "b1:\n  %%7 = address.ptr %%2 offset=8\n  %%8 = store.void %%7, %%1 align=1\n  %%9 = ret.void %%0\n");
            ir_inline_cfg_line(text, "b2:\n  %%10 = address.ptr %%2 offset=24\n  %%11 = store.void %%10, %%0 align=1\n  %%12 = ret.void %%1\n");
            break;
    }
    ir_inline_cfg_line(text, "}\n");
}

// The callee's text with a constant ahead of its parameters (#2924): `k`, as %0, and every value renumbered past it, so
// that its parameters don't begin it and the splice packs its first batch, as it packs shape 7's.
static void ir_inline_cfg_shift(IrInlineCfgText* text, uint64_t k)
{
    char source[BUSTER_IR_INLINE_CFG_TEXT];
    const uint32_t length = text->length;
    memcpy(source, text->text, length);
    char constant[40];
    ir_inline_cfg_constant(constant, k);
    text->length = 0;
    bool inserted = false;
    uint32_t i = 0;
    while (i < length)
    {
        if (source[i] == '%')
        {
            uint32_t value = 0;
            uint32_t end = i + 1;
            while (end < length && source[end] >= '0' && source[end] <= '9')
            {
                value = value * 10 + (uint32_t)(source[end] - '0');
                end += 1;
            }
            ir_inline_cfg_line(text, "%%%u", value + 1);
            i = end;
        }
        else
        {
            ir_inline_cfg_line(text, "%c", source[i]);
            // The entry block's label ends here: the constant is its first instruction.
            if (!inserted && i >= 3 && memcmp(source + i - 3, "b0:\n", 4) == 0)
            {
                ir_inline_cfg_line(text, "  %%0 = const.%s %s\n", text->type, constant);
                inserted = true;
            }
            i += 1;
        }
    }
}

// Caller `shape` of symbol 1 (the file's comment), which calls symbol 2 and, under a guard no argument meets, symbol 4.
static void ir_inline_cfg_caller(IrInlineCfgText* text, uint32_t shape, uint64_t guard)
{
    const char* t = text->type;
    char zero[40];
    char one[40];
    char three[40];
    char never[40];
    ir_inline_cfg_constant(zero, 0);
    ir_inline_cfg_constant(one, 1);
    ir_inline_cfg_constant(three, 3);
    ir_inline_cfg_constant(never, guard);
    ir_inline_cfg_begin(text, t);
    ir_inline_cfg_line(text, "b0:\n  %%0 = param.%s 0\n  %%1 = param.%s 1\n", t, t);
    switch (shape)
    {
        case 0:
            ir_inline_cfg_line(text, "  %%2 = call.%s @2(%%0, %%1) fixed=(%s, %s) variadic=0\n  %%3 = add.%s %%2, %%0\n  %%4 = ret.void %%3\n", t, t, t, t);
            break;
        case 1:
            // From a loop's latch, a phi's predecessor, with the header's phis as its arguments.
            ir_inline_cfg_line(text, "  %%2 = const.%s %s\n  %%3 = const.%s %s\n  %%4 = const.%s %s\n  %%5 = br.void b1\n", t, zero, t, one, t, three);
            ir_inline_cfg_line(text, "b1:\n  %%6 = phi.%s [%%2, b0], [%%12, b2]\n  %%7 = phi.%s [%%1, b0], [%%11, b2]\n  %%8 = icmp.i1 %%6, %%4 ult\n  %%9 = cbr.void %%8, b2, b3\n", t, t);
            ir_inline_cfg_line(text, "b2:\n  %%10 = call.%s @2(%%7, %%0) fixed=(%s, %s) variadic=0\n  %%11 = xor.%s %%7, %%10\n  %%12 = add.%s %%6, %%3\n  %%13 = br.void b1\n", t, t, t, t, t);
            ir_inline_cfg_line(text, "b3:\n  %%14 = ret.void %%7\n");
            break;
        case 2:
            // Twice from a phi's block, the second call taking the first's result.
            ir_inline_cfg_line(text, "  %%2 = const.%s %s\n  %%3 = icmp.i1 %%0, %%1 ult\n  %%4 = cbr.void %%3, b1, b2\n", t, one);
            ir_inline_cfg_line(text, "b1:\n  %%5 = add.%s %%0, %%2\n  %%6 = br.void b3\n", t);
            ir_inline_cfg_line(text, "b2:\n  %%7 = sub.%s %%1, %%2\n  %%8 = br.void b3\n", t);
            ir_inline_cfg_line(text, "b3:\n  %%9 = phi.%s [%%5, b1], [%%7, b2]\n  %%10 = call.%s @2(%%9, %%1) fixed=(%s, %s) variadic=0\n", t, t, t, t);
            ir_inline_cfg_line(text, "  %%11 = call.%s @2(%%10, %%9) fixed=(%s, %s) variadic=0\n  %%12 = ret.void %%11\n", t, t, t);
            break;
        case 3:
            // Before a branch: the successor's phi names the call's block, which the expansion splits.
            ir_inline_cfg_line(text, "  %%2 = call.%s @2(%%0, %%1) fixed=(%s, %s) variadic=0\n  %%3 = icmp.i1 %%2, %%0 eq\n  %%4 = cbr.void %%3, b1, b2\n", t, t, t);
            ir_inline_cfg_line(text, "b1:\n  %%5 = br.void b2\n");
            ir_inline_cfg_line(text, "b2:\n  %%6 = phi.%s [%%2, b0], [%%1, b1]\n  %%7 = ret.void %%6\n", t);
            break;
        case 4:
            // A callee that never returns, under a guard: its continuation is unreachable.
            ir_inline_cfg_line(text, "  %%2 = const.%s %s\n  %%3 = icmp.i1 %%0, %%2 eq\n  %%4 = cbr.void %%3, b1, b2\n", t, never);
            ir_inline_cfg_line(text, "b1:\n  %%5 = call.%s @4(%%0, %%1) fixed=(%s, %s) variadic=0\n  %%6 = br.void b2\n", t, t, t);
            ir_inline_cfg_line(text, "b2:\n  %%7 = phi.%s [%%1, b0], [%%5, b1]\n  %%8 = call.%s @2(%%7, %%0) fixed=(%s, %s) variadic=0\n  %%9 = ret.void %%8\n", t, t, t, t);
            break;
        default:
            // From a switch's targets.
            ir_inline_cfg_line(text, "  %%2 = const.%s %s\n  %%3 = and.%s %%1, %%2\n  %%4 = switch.void %%3, default b3, [%s, b1], [%s, b2]\n", t, three, t, zero, one);
            ir_inline_cfg_line(text, "b1:\n  %%5 = call.%s @2(%%0, %%1) fixed=(%s, %s) variadic=0\n  %%6 = br.void b3\n", t, t, t);
            ir_inline_cfg_line(text, "b2:\n  %%7 = call.%s @2(%%1, %%0) fixed=(%s, %s) variadic=0\n  %%8 = br.void b3\n", t, t, t);
            ir_inline_cfg_line(text, "b3:\n  %%9 = phi.%s [%%0, b0], [%%5, b1], [%%7, b2]\n  %%10 = ret.void %%9\n", t);
            break;
    }
    ir_inline_cfg_line(text, "}\n");
}

// The unit's other functions: a straight-line leaf (symbol 3), a callee that never returns (4) and an external function
// (5), which stays a call.
static void ir_inline_cfg_helper(IrInlineCfgText* text, uint32_t symbol, uint64_t k2)
{
    const char* t = text->type;
    char k[40];
    ir_inline_cfg_constant(k, k2);
    ir_inline_cfg_begin(text, t);
    ir_inline_cfg_line(text, "b0:\n  %%0 = param.%s 0\n  %%1 = param.%s 1\n", t, t);
    if (symbol == 3)
    {
        ir_inline_cfg_line(text, "  %%2 = const.%s %s\n  %%3 = add.%s %%0, %%2\n  %%4 = xor.%s %%3, %%1\n  %%5 = ret.void %%4\n", t, k, t, t);
    }
    else if (symbol == 4)
    {
        ir_inline_cfg_line(text, "  %%2 = br.void b1\nb1:\n  %%3 = br.void b1\n");
    }
    else
    {
        ir_inline_cfg_line(text, "  %%2 = mul.%s %%0, %%1\n  %%3 = ret.void %%2\n", t);
    }
    ir_inline_cfg_line(text, "}\n");
}

static bool ir_inline_cfg_parse(IrInlineTest* test, const IrInlineCfgText* text, Arena* arena, Arena* scratch, IrFunction* function)
{
    const bool parsed = ir_inline_simd_parse(test, text->text, arena, scratch, function);
    if (!parsed)
    {
        fprintf(stderr, "%s", text->text);
    }
    return parsed;
}

typedef struct IrInlineCfgRun IrInlineCfgRun;
struct IrInlineCfgRun
{
    InterpreterResult result;
    uint8_t memory[BUSTER_IR_INLINE_CFG_MEMORY];
};

// Runs symbol 1 of the unit's five functions, `functions`, on two arguments and a memory buffer whose bytes start as `seed`'s.
static IrInlineCfgRun ir_inline_cfg_run(const IrFunction* functions, const InterpreterValue* arguments, const uint8_t* seed, Arena* scratch)
{
    IrInlineCfgRun run = { 0 };
    memcpy(run.memory, seed, sizeof(run.memory));
    IrInterpreterFunction bound[5];
    for (uint32_t f = 0; f < 5; f += 1)
    {
        bound[f] = (IrInterpreterFunction){
            .symbol = f + 1,
            .function = &functions[f],
        };
    }
    const InterpreterBinding buffer = {
        .symbol = BUSTER_IR_INLINE_CFG_BUFFER,
        .bytes = run.memory,
        .size = sizeof(run.memory),
        .writable = true,
    };
    const IrInterpreterProgram program = {
        .functions = bound,
        .function_count = 5,
        .bindings = &buffer,
        .binding_count = 1,
    };
    // The units run a few hundred steps; a bound of 2^20 makes a wrong branch that loops fail at once rather than run the
    // interpreter's default 2 x 10^8 steps.
    InterpreterOptions options = interpreter_default_options();
    options.max_steps = UINT64_C(1) << 20;
    const uint64_t mark = scratch->length;
    run.result = ir_interpret(&program, 1, arguments, 2, &options, scratch);
    arena_pop_to(scratch, mark);
    return run;
}

static bool ir_inline_cfg_same(const IrInlineCfgRun* a, const IrInlineCfgRun* b, uint64_t mask)
{
    return a->result.status == b->result.status && (a->result.value.low & mask) == (b->result.value.low & mask) && memcmp(a->memory, b->memory, sizeof(a->memory)) == 0;
}

// Every callee shape into every caller shape at i32 and i64: decisions, the four runs' agreement, and promotion.
static void ir_inline_test_general_units(IrInlineTest* test, Arena* input, Arena* output, Arena* twin, Arena* scratch)
{
    static const char* const types[2] = {
        "i32",
        "i64",
    };
    IrInlineCfgText text;
    for (uint32_t width = 0; width < 2; width += 1)
    {
        const uint64_t mask = width == 0 ? UINT32_MAX : UINT64_MAX;
        for (uint32_t callee = 0; callee < BUSTER_IR_INLINE_CFG_CALLEES; callee += 1)
        {
            for (uint32_t unit_shape = 0; unit_shape < BUSTER_IR_INLINE_CFG_CALLERS * 2; unit_shape += 1)
            {
                // Each caller with the callee as written, then with a constant ahead of its parameters.
                const uint32_t caller = unit_shape / 2;
                const bool shifted = unit_shape % 2 != 0;
                IrFunction functions[5];
                bool parsed = true;
                const uint64_t k1 = ir_inline_test_random(test) & 0xffff;
                const uint64_t k2 = ir_inline_test_random(test) & 0xffff;
                const uint64_t guard = (mask & UINT64_C(0x7ffffff1)) | 0x10000;
                text.type = types[width];
                ir_inline_cfg_caller(&text, caller, guard);
                parsed = parsed && ir_inline_cfg_parse(test, &text, input, scratch, &functions[0]);
                ir_inline_cfg_callee(&text, callee, k1);
                if (shifted)
                {
                    ir_inline_cfg_shift(&text, k2 ^ 0x5a5a);
                }
                parsed = parsed && ir_inline_cfg_parse(test, &text, input, scratch, &functions[1]);
                for (uint32_t symbol = 3; parsed && symbol <= 5; symbol += 1)
                {
                    text.type = types[width];
                    ir_inline_cfg_helper(&text, symbol, k2);
                    parsed = ir_inline_cfg_parse(test, &text, input, scratch, &functions[symbol - 1]);
                }
                if (parsed)
                {
                    const uint32_t symbols[5] = {
                        1,
                        2,
                        3,
                        4,
                        5,
                    };
                    const uint8_t flags[5] = {
                        0,
                        BUSTER_IR_INLINE_INTERNAL,
                        BUSTER_IR_INLINE_INTERNAL,
                        BUSTER_IR_INLINE_INTERNAL,
                        0,
                    };
                    const IrInlineUnit unit = {
                        .functions = functions,
                        .symbols = symbols,
                        .flags = flags,
                        .count = 5,
                        .symbol_count = 128,
                    };
                    // Without the option a body with control flow keeps its calls (IR_INLINE_BODY); the leaf, one
                    // straight line, is taken either way.
                    IrInlineResult kept = { 0 };
                    if (ir_inline_test_run(test, &unit, ir_inline_options(), output, twin, scratch, &kept))
                    {
                        bool body = true;
                        for (uint32_t call = kept.call_offsets[0]; call < kept.call_offsets[1]; call += 1)
                        {
                            body = body && kept.decisions[call] == IR_INLINE_BODY;
                        }
                        ir_inline_test_expect(test, body, "without control_flow a callee with blocks keeps its calls");
                    }
                    arena_pop_to(output, 0);
                    arena_pop_to(twin, 0);
                    // As c_check_tier1_inline.c offers an always_inline callee: whatever its cost.
                    IrInlineOptions options = ir_inline_options();
                    options.maximum_cost = UINT32_MAX - 1;
                    options.control_flow = true;
                    IrInlineResult result = { 0 };
                    if (ir_inline_test_run(test, &unit, options, output, twin, scratch, &result))
                    {
                        bool selected = result.call_offsets[1] > result.call_offsets[0];
                        for (uint32_t call = result.call_offsets[0]; call < result.call_offsets[1]; call += 1)
                        {
                            selected = selected && result.decisions[call] == IR_INLINE_SELECTED;
                        }
                        uint32_t kept_calls = 0;
                        for (uint32_t node = 0; node < result.functions[0].instruction_count; node += 1)
                        {
                            kept_calls += result.functions[0].op[node] == IR_CALL;
                        }
                        // The callee's call of the external function stays a call wherever it is expanded.
                        ir_inline_test_expect(test, selected && (callee == 4 ? kept_calls != 0 : kept_calls == 0), "every call of a callee with control flow is expanded");
                        ir_inline_test_expect(test, result.functions[0].block_count > functions[0].block_count, "a general expansion splits its call's block");
                        // The caller's SROA and promotion, as the Tier 1 pipeline's next steps.
                        IrSroaOptions sroa = ir_sroa_options();
                        sroa.flagged = true;
                        IrSroaResult split = { 0 };
                        const IrCheck checked = ir_optimize_sroa(&result.functions[0], output, scratch, sroa, &split);
                        IrFunction promoted = { 0 };
                        const IrCheck promotion = checked.error == IR_OK ? ssa_ir_promote(&split.function, twin, scratch, &promoted) : checked;
                        ir_inline_test_expect(test, checked.error == IR_OK && promotion.error == IR_OK, "SROA and promotion take the expanded caller");
                        IrFunction after[5];
                        IrFunction last[5];
                        memcpy(after, result.functions, sizeof(after));
                        memcpy(last, result.functions, sizeof(last));
                        last[0] = promotion.error == IR_OK ? promoted : result.functions[0];
                        for (uint32_t trial = 0; trial < BUSTER_IR_INLINE_CFG_TRIALS; trial += 1)
                        {
                            InterpreterValue arguments[2] = { 0 };
                            arguments[0].low = (trial < 4 ? trial : ir_inline_test_random(test)) & mask;
                            arguments[1].low = (trial < 4 ? 3 - trial : ir_inline_test_random(test)) & mask;
                            uint8_t seed[BUSTER_IR_INLINE_CFG_MEMORY];
                            for (uint32_t b = 0; b < sizeof(seed); b += 1)
                            {
                                seed[b] = (uint8_t)ir_inline_test_random(test);
                            }
                            const IrInlineCfgRun before = ir_inline_cfg_run(functions, arguments, seed, scratch);
                            const IrInlineCfgRun inlined = ir_inline_cfg_run(after, arguments, seed, scratch);
                            const IrInlineCfgRun final = ir_inline_cfg_run(last, arguments, seed, scratch);
                            ir_inline_test_expect(test, before.result.status == INTERPRETER_OK, "the generated unit runs");
                            ir_inline_test_expect(test, ir_inline_cfg_same(&before, &inlined, mask), "before and after the general splice");
                            ir_inline_test_expect(test, ir_inline_cfg_same(&before, &final, mask), "before inlining and after SROA and promotion");
                            if (!ir_inline_cfg_same(&before, &inlined, mask) || !ir_inline_cfg_same(&before, &final, mask))
                            {
                                fprintf(stderr, "ir-inline: general unit callee=%u caller=%u shifted=%u type=%s trial=%u: status %u/%u/%u value %" PRIx64 "/%" PRIx64 "/%" PRIx64 "\n", callee,
                                        caller, shifted, types[width], trial, before.result.status, inlined.result.status, final.result.status, before.result.value.low,
                                        inlined.result.value.low, final.result.value.low);
                            }
                            test->executions += 3;
                        }
                    }
                    else
                    {
                        fprintf(stderr, "ir-inline: general unit callee=%u caller=%u shifted=%u type=%s failed\n", callee, caller, shifted, types[width]);
                    }
                }
                arena_pop_to(input, 0);
                arena_pop_to(output, 0);
                arena_pop_to(twin, 0);
            }
        }
    }
}

// A by-value callee with control flow (#2541 with #1282's records): two vectors' bytes in, and by their first lane's low
// bit the sum's or the xor's bytes out, each from an object of its own whose address its return gives. The expansion
// joins the two addresses in a phi, copies the result's bytes from it, and only then ends the objects' lifetimes.
static void ir_inline_test_general_by_value(IrInlineTest* test, Arena* input, Arena* output, Arena* twin, Arena* scratch)
{
    static const char caller_text[] =
        "function (ptr) -> void {\n"
        "  passed #0 size=64 loc(1,32,255,0,0)\n"
        "  passed #1 size=64 loc(1,33,255,0,0)\n"
        "  abi #0 call(0,4,0,2,ret(1,0,64,32,255,255,255)) passed=#0 result=64\n"
        "  slot $0 size=64 align=16 type=void flags=0x01\n"
        "  slot $1 size=64 align=16 type=void flags=0x01\n"
        "  slot $2 size=64 align=16 type=void flags=0x01\n"
        "b0:\n"
        "  %0 = stack_addr.ptr $0\n"
        "  %1 = stack_addr.ptr $1\n"
        "  %2 = stack_addr.ptr $2\n"
        "  %3 = param.ptr 0\n"
        "  %4 = load.v16i32 %3 align=1\n"
        "  %5 = store.void %0, %4 align=16\n"
        "  %6 = address.ptr %3 offset=64\n"
        "  %7 = load.v16i32 %6 align=1\n"
        "  %8 = store.void %1, %7 align=16\n"
        "  %9 = call.void @2(%0, %1) fixed=(ptr, ptr) variadic=0 abi=#0 into=%2\n"
        "  %10 = load.v16i32 %2 align=16\n"
        "  %11 = address.ptr %3 offset=128\n"
        "  %12 = store.void %11, %10 align=1\n"
        "  %13 = ret.void\n"
        "}\n";
    static const char callee_text[] =
        "function (ptr, ptr) -> ptr {\n"
        "  result size=64 ret(1,0,64,32,255,255,255) passed=#0\n"
        "  passed #0 size=64 loc(1,32,255,0,0)\n"
        "  passed #1 size=64 loc(1,33,255,0,0)\n"
        "  slot $0 size=64 align=64 type=void flags=0x01\n"
        "  slot $1 size=64 align=64 type=void flags=0x01\n"
        "b0:\n"
        "  %0 = param.ptr 0\n"
        "  %1 = param.ptr 1\n"
        "  %2 = load.v16i32 %0 align=1\n"
        "  %3 = load.v16i32 %1 align=1\n"
        "  %4 = load.i32 %0 align=1\n"
        "  %5 = const.i32 0x00000000000000000000000000000001\n"
        "  %6 = and.i32 %4, %5\n"
        "  %7 = icmp.i1 %6, %5 eq\n"
        "  %8 = cbr.void %7, b1, b2\n"
        "b1:\n"
        "  %9 = add.v16i32 %2, %3\n"
        "  %10 = stack_addr.ptr $0\n"
        "  %11 = store.void %10, %9 align=64\n"
        "  %12 = ret.void %10\n"
        "b2:\n"
        "  %13 = xor.v16i32 %2, %3\n"
        "  %14 = stack_addr.ptr $1\n"
        "  %15 = store.void %14, %13 align=64\n"
        "  %16 = ret.void %14\n"
        "}\n";
    IrFunction functions[2];
    if (ir_inline_simd_parse(test, caller_text, input, scratch, &functions[0]) && ir_inline_simd_parse(test, callee_text, input, scratch, &functions[1]))
    {
        const uint32_t symbols[] = {
            1,
            2,
        };
        const uint8_t flags[] = {
            0,
            BUSTER_IR_INLINE_INTERNAL,
        };
        const IrInlineUnit unit = {
            .functions = functions,
            .symbols = symbols,
            .flags = flags,
            .count = 2,
            .symbol_count = 128,
        };
        for (uint32_t trial = 0; trial < 8; trial += 1)
        {
            uint8_t seed[128];
            for (uint32_t i = 0; i < sizeof(seed); i += 1)
            {
                seed[i] = (uint8_t)ir_inline_test_random(test);
            }
            seed[0] = (uint8_t)((seed[0] & ~1u) | (trial & 1));
            uint8_t expected[192];
            memcpy(expected, seed, 128);
            for (uint32_t lane = 0; lane < 16; lane += 1)
            {
                uint32_t a = 0;
                uint32_t b = 0;
                memcpy(&a, seed + lane * 4, 4);
                memcpy(&b, seed + 64 + lane * 4, 4);
                const uint32_t out = (trial & 1) != 0 ? a + b : a ^ b;
                memcpy(expected + 128 + lane * 4, &out, 4);
            }
            uint8_t bytes[192];
            ir_inline_test_expect(test, ir_inline_simd_run(functions, 2, seed, bytes, scratch) && memcmp(bytes, expected, sizeof(bytes)) == 0, "the general by-value unit runs as its lanes say");
            for (uint32_t copies = 0; copies < 2; copies += 1)
            {
                IrInlineOptions options = ir_inline_options();
                options.maximum_cost = UINT32_MAX - 1;
                options.vector_copies = copies == 0 ? 7 : 0;
                options.control_flow = true;
                IrInlineResult result = { 0 };
                if (ir_inline_test_run(test, &unit, options, output, twin, scratch, &result))
                {
                    const IrFunction* out = &result.functions[0];
                    // Two blocks of the callee's three past the caller's one, its two slots and the arguments' two,
                    // each bracketed: four starts and four ends.
                    ir_inline_test_expect(test, result.inlined_calls == 1 && ir_inline_simd_count(out, IR_CALL) == 0 && out->block_count == 1 + 3 + 1 && out->slot_count == 3 + 2 + 2 &&
                                              ir_inline_simd_count(out, IR_LIFETIME) == 8 && ir_inline_simd_count(out, IR_PHI) == 1,
                                          "a by-value callee with two returns is spliced, its result's address a phi");
                    // The interpreter gives each slot bytes of its own, so it can't see a lifetime that ends too soon: the
                    // continuation's lifetime ends must follow the loads that copy the result out of the callee's objects,
                    // through the result's address (the phi that begins the continuation) or an address row off it.
                    uint32_t continuation = BUSTER_IR_NONE;
                    for (uint32_t block = 0; block < out->block_count; block += 1)
                    {
                        continuation = out->op[out->block_offsets[block]] == IR_PHI ? block : continuation;
                    }
                    const uint32_t phi = continuation != BUSTER_IR_NONE ? out->block_offsets[continuation] : BUSTER_IR_NONE;
                    uint32_t last_load = 0;
                    uint32_t first_end = UINT32_MAX;
                    for (uint32_t node = phi; phi != BUSTER_IR_NONE && node < out->block_offsets[continuation + 1]; node += 1)
                    {
                        const uint32_t address = out->op[node] == IR_LOAD ? out->a[node] : BUSTER_IR_NONE;
                        const bool copied = address == phi || (address != BUSTER_IR_NONE && out->op[address] == IR_ADDRESS && out->a[address] == phi);
                        last_load = copied ? node : last_load;
                        first_end = out->op[node] == IR_LIFETIME && out->b[node] == 1 && first_end == UINT32_MAX ? node : first_end;
                    }
                    ir_inline_test_expect(test, continuation != BUSTER_IR_NONE && last_load != 0 && first_end != UINT32_MAX && last_load < first_end,
                                          "the callee's objects' lifetimes end after the result's copy");
                    IrFunction inlined = *out;
                    ir_inline_test_expect(test, ir_inline_simd_run(&inlined, 1, seed, bytes, scratch) && memcmp(bytes, expected, sizeof(bytes)) == 0, "the spliced by-value caller runs as the unit");
                    IrSroaOptions sroa = ir_sroa_options();
                    sroa.simd = true;
                    sroa.flagged = true;
                    IrSroaResult split = { 0 };
                    const uint64_t mark = output->length;
                    const uint64_t twin_mark = twin->length;
                    const IrCheck checked = ir_optimize_sroa(&inlined, output, scratch, sroa, &split);
                    IrFunction promoted = { 0 };
                    const IrCheck promotion = checked.error == IR_OK ? ssa_ir_promote(&split.function, twin, scratch, &promoted) : checked;
                    ir_inline_test_expect(test, promotion.error == IR_OK && ir_inline_simd_run(&promoted, 1, seed, bytes, scratch) && memcmp(bytes, expected, sizeof(bytes)) == 0,
                                          "the spliced by-value caller runs as the unit after SROA and promotion");
                    test->executions += 3;
                    arena_pop_to(twin, twin_mark);
                    arena_pop_to(output, mark);
                }
                arena_pop_to(output, 0);
                arena_pop_to(twin, 0);
            }
        }
    }
    arena_pop_to(input, 0);
}

// #2541 step 1's unit fields: a cost limit per callee (IrInlineUnit.limits), so that one callee of the same cost is
// expanded and another kept, and the caller alone rewritten (IrInlineUnit.only), its callees taken as they are, finished
// summaries: neither verified nor rewritten, their own calls kept even where their callee is in the unit.
static void ir_inline_test_general_limits(IrInlineTest* test, Arena* input, Arena* output, Arena* twin, Arena* scratch)
{
    IrInlineCfgText text;
    IrFunction functions[5];
    bool parsed = true;
    text.type = "i64";
    ir_inline_cfg_begin(&text, "i64");
    ir_inline_cfg_line(&text, "b0:\n  %%0 = param.i64 0\n  %%1 = param.i64 1\n  %%2 = call.i64 @2(%%0, %%1) fixed=(i64, i64) variadic=0\n");
    ir_inline_cfg_line(&text, "  %%3 = call.i64 @3(%%1, %%0) fixed=(i64, i64) variadic=0\n  %%4 = call.i64 @4(%%0, %%0) fixed=(i64, i64) variadic=0\n");
    ir_inline_cfg_line(&text, "  %%5 = add.i64 %%2, %%3\n  %%6 = xor.i64 %%5, %%4\n  %%7 = ret.void %%6\n}\n");
    parsed = parsed && ir_inline_cfg_parse(test, &text, input, scratch, &functions[0]);
    // Two callees of one shape (a diamond), and a third that calls the second.
    ir_inline_cfg_callee(&text, 0, 7);
    parsed = parsed && ir_inline_cfg_parse(test, &text, input, scratch, &functions[1]);
    ir_inline_cfg_callee(&text, 0, 9);
    parsed = parsed && ir_inline_cfg_parse(test, &text, input, scratch, &functions[2]);
    ir_inline_cfg_begin(&text, "i64");
    ir_inline_cfg_line(&text, "b0:\n  %%0 = param.i64 0\n  %%1 = param.i64 1\n  %%2 = call.i64 @3(%%0, %%1) fixed=(i64, i64) variadic=0\n  %%3 = ret.void %%2\n}\n");
    parsed = parsed && ir_inline_cfg_parse(test, &text, input, scratch, &functions[3]);
    text.type = "i64";
    ir_inline_cfg_helper(&text, 5, 0);
    parsed = parsed && ir_inline_cfg_parse(test, &text, input, scratch, &functions[4]);
    if (parsed)
    {
        const uint32_t symbols[5] = {
            1,
            2,
            3,
            4,
            5,
        };
        const uint8_t flags[5] = {
            0,
            BUSTER_IR_INLINE_INTERNAL,
            BUSTER_IR_INLINE_INTERNAL,
            BUSTER_IR_INLINE_INTERNAL,
            0,
        };
        const uint32_t limits[5] = {
            0,
            UINT32_MAX - 1,
            1,
            UINT32_MAX - 1,
            0,
        };
        const IrInlineUnit unit = {
            .functions = functions,
            .symbols = symbols,
            .flags = flags,
            .count = 5,
            .symbol_count = 128,
            .limits = limits,
            .only = 1,
        };
        IrInlineOptions options = ir_inline_options();
        options.control_flow = true;
        IrInlineResult result = { 0 };
        if (ir_inline_test_run(test, &unit, options, output, twin, scratch, &result))
        {
            const uint32_t first = result.call_offsets[0];
            ir_inline_test_expect(test, result.call_offsets[1] - first == 3 && result.decisions[first] == IR_INLINE_SELECTED && result.decisions[first + 1] == IR_INLINE_COST &&
                                      result.decisions[first + 2] == IR_INLINE_SELECTED && result.inlined_calls == 2,
                                  "each callee's own cost limit decides its calls");
            // The third callee's call of the second stays a call in it, and the caller's copy of it keeps that call.
            uint32_t kept = 0;
            for (uint32_t node = 0; node < result.functions[0].instruction_count; node += 1)
            {
                kept += result.functions[0].op[node] == IR_CALL;
            }
            ir_inline_test_expect(test, result.functions[3].op == functions[3].op && result.functions[1].op == functions[1].op && result.decisions[result.call_offsets[3]] == IR_INLINE_DISABLED &&
                                      kept == 2,
                                  "the callees are taken as they are, their calls kept");
            // A saved diamond and the unit's other, uncached callees can feed more than one caller. The
            // builder's immutable shape stays live through both expansions.
            const uint64_t shape_mark = input->length;
            IrInlineBody saved = { 0 };
            const bool shaped = ir_inline_shape(&functions[1], true, input, &saved);
            ir_inline_test_expect(test, shaped && saved.general && saved.supported, "the saved general callee has an admitted shape");
            if (shaped && saved.supported)
            {
                const IrInlineBody* const shapes[5] = { NULL, &saved, NULL, NULL, NULL };
                for (uint32_t caller = 0; caller < 2; caller += 1)
                {
                    const uint64_t other_mark = twin->length;
                    const uint64_t temporary = scratch->length;
                    uint32_t failed = 0;
                    IrInlineResult reused = { 0 };
                    const IrCheck check = ir_inline_with_shapes(&unit, twin, scratch, options, shapes, &reused, &failed);
                    ir_inline_test_expect(test, check.error == IR_OK && failed == BUSTER_IR_NONE && scratch->length == temporary,
                                          "each caller reuses the same immutable callee shape and returns its scratch");
                    if (check.error == IR_OK)
                    {
                        ir_inline_test_same_result(test, &unit, &result, &reused);
                    }
                    arena_pop_to(twin, other_mark);
                }
            }
            // The slot fixture has two slots. Its own marker belongs to slot one and the caller must
            // introduce one around slot zero. Store the marks with the immutable summary.
            ir_inline_cfg_callee(&text, 5, 7);
            IrFunction slotted = { 0 };
            IrInlineBody slots = { 0 };
            const bool parsed_slots = ir_inline_cfg_parse(test, &text, input, scratch, &slotted);
            const bool saved_slots = parsed_slots && ir_inline_shape(&slotted, true, input, &slots);
            ir_inline_test_expect(test, saved_slots && slots.general && slots.supported && slots.unmarked == 1 && slots.marked != NULL &&
                                  slots.marked[0] == 0 && slots.marked[1] == 1, "a summary retains the originating callee's slot lifetime markers");
            if (saved_slots && slots.supported)
            {
                IrFunction members[5];
                memcpy(members, functions, sizeof(members));
                members[1] = slotted;
                IrInlineUnit with_slots = unit;
                with_slots.functions = members;
                const IrInlineBody* const shapes[5] = { NULL, &slots, NULL, NULL, NULL };
                const uint64_t out_mark = output->length;
                const uint64_t other_mark = twin->length;
                IrInlineResult reference = { 0 };
                IrInlineResult cached = { 0 };
                const IrCheck original = ir_optimize_inline(&with_slots, output, scratch, options, &reference, NULL);
                const IrCheck repeated = ir_inline_with_shapes(&with_slots, twin, scratch, options, shapes, &cached, NULL);
                ir_inline_test_expect(test, original.error == IR_OK && repeated.error == IR_OK && cached.inlined_calls != 0,
                                      "a caller expands a slotted body using its saved lifetime markers");
                if (original.error == IR_OK && repeated.error == IR_OK)
                {
                    ir_inline_test_same_result(test, &with_slots, &reference, &cached);
                }
                arena_pop_to(output, out_mark);
                arena_pop_to(twin, other_mark);
            }
            arena_pop_to(input, shape_mark);
            IrInlineCfgRun runs[2];
            for (uint32_t trial = 0; trial < 16; trial += 1)
            {
                InterpreterValue arguments[2] = { 0 };
                arguments[0].low = ir_inline_test_random(test);
                arguments[1].low = ir_inline_test_random(test);
                uint8_t seed[BUSTER_IR_INLINE_CFG_MEMORY] = { 0 };
                runs[0] = ir_inline_cfg_run(functions, arguments, seed, scratch);
                runs[1] = ir_inline_cfg_run(result.functions, arguments, seed, scratch);
                ir_inline_test_expect(test, runs[0].result.status == INTERPRETER_OK && ir_inline_cfg_same(&runs[0], &runs[1], UINT64_MAX), "the caller alone rewritten runs as the unit");
                test->executions += 2;
            }
        }
        // A limit column inside the output arena's free tail is refused, as any borrowed input there is.
        IrInlineUnit tail = unit;
        tail.limits = (const uint32_t*)(output->base + output->length);
        IrInlineResult refused = { 0 };
        uint32_t failed = 0;
        ir_inline_test_expect(test, ir_optimize_inline(&tail, output, scratch, options, &refused, &failed).error == IR_ERROR_STRUCTURE, "a limits column in the output's tail is refused");
        IrInlineUnit beyond = unit;
        beyond.only = 6;
        ir_inline_test_expect(test, ir_optimize_inline(&beyond, output, scratch, options, &refused, &failed).error == IR_ERROR_STRUCTURE, "an only function past the unit is refused");

        // The sole caller's diamond needs no callee summary, even when its slot lifetime marks would exhaust scratch.
        IrFunction caller = functions[1];
        caller.slot_count = 8192;
        caller.slots = BUSTER_ARENA_PUSH_ARRAY(input, IrSlot, caller.slot_count);
        ir_inline_test_expect(test, caller.slots != NULL, "allocate the sole caller's slots");
        if (caller.slots != NULL)
        {
            for (uint32_t slot = 0; slot < caller.slot_count; slot += 1)
            {
                caller.slots[slot] = (IrSlot){ .size = 8, .alignment = 8, .type = IR_I64 };
            }
            IrInlineUnit single = unit;
            single.functions = &caller;
            single.count = 1;
            options.trusted = true;
            const uint64_t capacity = scratch->capacity;
            scratch->capacity = scratch->length + 4096;
            IrInlineResult single_result = { 0 };
            const IrCheck check = ir_optimize_inline(&single, output, scratch, options, &single_result, &failed);
            scratch->capacity = capacity;
            ir_inline_test_expect(test, check.error == IR_OK && single_result.functions[0].slot_count == caller.slot_count, "a sole caller needs no scratch proportional to its slots");
        }
    }
    arena_pop_to(input, 0);
    arena_pop_to(output, 0);
    arena_pop_to(twin, 0);
}

// Where a wide callee's PARAM nodes are (#3449): `lead` mixing steps before the first, `stride` after each, the
// parameters from `split` on (where it is not 0) in a second block and those from `second` on in a third, each of which
// begins with a phi of the running value, and `reversed` their indices counted backwards. `calls` follows each parameter
// with a call of the unit's external function, which the splice rebuilds among the parameters, and `chain` blocks of
// one sum each follow the parameters, so that the blocks past them are more than one vector of offsets.
typedef struct IrInlineCfgLayout IrInlineCfgLayout;
struct IrInlineCfgLayout
{
    uint32_t parameters;
    uint32_t lead;
    uint32_t stride;
    uint32_t split;
    uint32_t second;
    uint32_t chain;
    bool reversed;
    bool calls;
};

#define BUSTER_IR_INLINE_CFG_WIDE 40u

// One mixing step of a wide callee at node *next: the running value times a constant of the step's own plus `with`,
// three nodes; the first step, with no running value yet, is its constant alone. Returns the new running value.
static uint32_t ir_inline_cfg_mix(IrInlineTest* test, IrInlineCfgText* text, uint32_t* next, uint32_t running, uint32_t with)
{
    char constant[40];
    const uint32_t node = *next;
    ir_inline_cfg_constant(constant, ir_inline_test_random(test) | 1);
    ir_inline_cfg_line(text, "  %%%u = const.i64 %s\n", node, constant);
    uint32_t result = node;
    if (running != BUSTER_IR_NONE)
    {
        ir_inline_cfg_line(text, "  %%%u = mul.i64 %%%u, %%%u\n  %%%u = add.i64 %%%u, %%%u\n", node + 1, running, node, node + 2, node + 1, with != BUSTER_IR_NONE ? with : running);
        result = node + 2;
    }
    *next = result + 1;
    return result;
}

// The wide callee of `layout`: its parameters and, between them, mixing steps that each read a parameter before them
// (any, so that some are 16 nodes and more from the body's start), and then a diamond whose arms read the last two
// parameters, the first and the running value. No two parameters can change places without changing the result: each
// step's constant is its own.
static void ir_inline_cfg_wide_callee(IrInlineTest* test, IrInlineCfgText* text, IrInlineCfgLayout layout)
{
    uint32_t nodes[BUSTER_IR_INLINE_CFG_WIDE];
    const uint32_t parameters = layout.parameters;
    text->length = 0;
    ir_inline_cfg_line(text, "function (");
    for (uint32_t p = 0; p < parameters; p += 1)
    {
        ir_inline_cfg_line(text, p == 0 ? "i64" : ", i64");
    }
    ir_inline_cfg_line(text, ") -> i64 {\nb0:\n");
    uint32_t next = 0;
    uint32_t blocks = 0;
    uint32_t running = BUSTER_IR_NONE;
    for (uint32_t step = 0; step < layout.lead; step += 1)
    {
        running = ir_inline_cfg_mix(test, text, &next, running, BUSTER_IR_NONE);
    }
    for (uint32_t p = 0; p < parameters; p += 1)
    {
        if (p != 0 && (p == layout.split || p == layout.second))
        {
            blocks += 1;
            ir_inline_cfg_line(text, "  %%%u = br.void b%u\nb%u:\n  %%%u = phi.i64 [%%%u, b%u]\n", next, blocks, blocks, next + 1, running, blocks - 1);
            running = next + 1;
            next += 2;
        }
        nodes[p] = next;
        ir_inline_cfg_line(text, "  %%%u = param.i64 %u\n", next, layout.reversed ? parameters - 1 - p : p);
        next += 1;
        running = running != BUSTER_IR_NONE ? running : nodes[p];
        if (layout.calls)
        {
            ir_inline_cfg_line(text, "  %%%u = call.i64 @5(%%%u, %%%u) fixed=(i64, i64) variadic=0\n", next, running, nodes[p]);
            running = next;
            next += 1;
        }
        for (uint32_t step = 0; step < layout.stride; step += 1)
        {
            running = ir_inline_cfg_mix(test, text, &next, running, nodes[ir_inline_test_random(test) % (p + 1)]);
        }
    }
    for (uint32_t link = 0; link < layout.chain; link += 1)
    {
        blocks += 1;
        ir_inline_cfg_line(text, "  %%%u = br.void b%u\nb%u:\n  %%%u = add.i64 %%%u, %%%u\n", next, blocks, blocks, next + 1, running, nodes[link % parameters]);
        running = next + 1;
        next += 2;
    }
    const uint32_t last = nodes[parameters - 1];
    const uint32_t previous = nodes[parameters - 2];
    const uint32_t arm = blocks + 1;
    // The branch's flag is a byte that a packed batch must move with its node.
    ir_inline_cfg_line(text, "  %%%u = icmp.i1 %%%u, %%%u ult\n  %%%u = cbr.void %%%u, b%u, b%u predictable\n", next, running, nodes[1], next + 1, next, arm, arm + 1);
    ir_inline_cfg_line(text, "b%u:\n  %%%u = add.i64 %%%u, %%%u\n  %%%u = xor.i64 %%%u, %%%u\n  %%%u = ret.void %%%u\n", arm, next + 2, last, previous, next + 3, next + 2, running, next + 4, next + 3);
    ir_inline_cfg_line(text, "b%u:\n  %%%u = sub.i64 %%%u, %%%u\n  %%%u = xor.i64 %%%u, %%%u\n  %%%u = ret.void %%%u\n}\n", arm + 1, next + 5, last, nodes[0], next + 6, next + 5, running, next + 7,
                       next + 6);
}

// Wide callees (#2924, #3449): parameters that begin the body, 16 (one vector of them), 17 and 40; one parameter first
// and the rest spread; a constant first, with the parameters every fourth node (the last at node 17), every thirteenth
// (the last past node 64) and as nodes 16 to 32 (one batch of parameters alone); parameters in a second block, one
// alone there, half of them, or those past node 64, and in a third; calls among the parameters; and 20 and 33 blocks
// past the parameters. Each argument is its caller's first parameter plus a constant of its own, so that a parameter
// bound to another argument changes the result. With the unit's helpers, the caller runs on the interpreter before and
// after the general splice.
static void ir_inline_test_general_wide(IrInlineTest* test, Arena* input, Arena* output, Arena* twin, Arena* scratch)
{
    static const IrInlineCfgLayout layouts[] = {
        { .parameters = 16 },
        { .parameters = 17 },
        { .parameters = BUSTER_IR_INLINE_CFG_WIDE },
        {
            .parameters = 2,
            .chain = 33,
        },
        {
            .parameters = 3,
            .lead = 1,
            .chain = 20,
        },
        {
            .parameters = 33,
            .stride = 1,
        },
        {
            .parameters = 5,
            .lead = 1,
            .stride = 1,
            .reversed = true,
        },
        {
            .parameters = 7,
            .lead = 1,
            .stride = 1,
            .calls = true,
        },
        {
            .parameters = 6,
            .lead = 1,
            .stride = 4,
        },
        {
            .parameters = 17,
            .lead = 6,
            .reversed = true,
        },
        {
            .parameters = 20,
            .lead = 1,
            .stride = 1,
            .split = 10,
            .second = 15,
            .reversed = true,
        },
        {
            .parameters = 20,
            .lead = 1,
            .stride = 2,
            .split = 12,
            .second = 13,
            .calls = true,
        },
        {
            .parameters = 3,
            .stride = 7,
            .split = 2,
        },
        {
            .parameters = 2,
            .lead = 1,
            .split = 1,
        },
    };
    IrInlineCfgText text;
    for (uint32_t round = 0; round < BUSTER_ARRAY_LENGTH(layouts) * 2; round += 1)
    {
        const IrInlineCfgLayout layout = layouts[round / 2];
        const uint32_t parameters = layout.parameters;
        IrFunction functions[5];
        char constant[40];
        text.type = "i64";
        text.length = 0;
        ir_inline_cfg_line(&text, "function (i64, i64) -> i64 {\nb0:\n  %%0 = param.i64 0\n  %%1 = param.i64 1\n");
        for (uint32_t p = 0; p < parameters; p += 1)
        {
            ir_inline_cfg_constant(constant, UINT64_C(0x1001) * (p + 1) + (ir_inline_test_random(test) & 0xff));
            ir_inline_cfg_line(&text, "  %%%u = const.i64 %s\n  %%%u = add.i64 %%0, %%%u\n", 2 + 2 * p, constant, 3 + 2 * p, 2 + 2 * p);
        }
        ir_inline_cfg_line(&text, "  %%%u = call.i64 @2(", 2 + 2 * parameters);
        for (uint32_t p = 0; p < parameters; p += 1)
        {
            ir_inline_cfg_line(&text, p == 0 ? "%%%u" : ", %%%u", 3 + 2 * p);
        }
        ir_inline_cfg_line(&text, ") fixed=(");
        for (uint32_t p = 0; p < parameters; p += 1)
        {
            ir_inline_cfg_line(&text, p == 0 ? "i64" : ", i64");
        }
        ir_inline_cfg_line(&text, ") variadic=0\n  %%%u = ret.void %%%u\n}\n", 3 + 2 * parameters, 2 + 2 * parameters);
        bool parsed = ir_inline_cfg_parse(test, &text, input, scratch, &functions[0]);
        ir_inline_cfg_wide_callee(test, &text, layout);
        parsed = parsed && ir_inline_cfg_parse(test, &text, input, scratch, &functions[1]);
        for (uint32_t symbol = 3; parsed && symbol <= 5; symbol += 1)
        {
            ir_inline_cfg_helper(&text, symbol, 0x77);
            parsed = ir_inline_cfg_parse(test, &text, input, scratch, &functions[symbol - 1]);
        }
        ir_inline_test_expect(test, parsed, "the wide callee's unit parses");
        if (parsed)
        {
            const uint32_t symbols[5] = {
                1,
                2,
                3,
                4,
                5,
            };
            const uint8_t flags[5] = {
                0,
                BUSTER_IR_INLINE_INTERNAL,
                BUSTER_IR_INLINE_INTERNAL,
                BUSTER_IR_INLINE_INTERNAL,
                0,
            };
            const IrInlineUnit unit = {
                .functions = functions,
                .symbols = symbols,
                .flags = flags,
                .count = 5,
                .symbol_count = 128,
            };
            IrInlineOptions options = ir_inline_options();
            options.maximum_cost = UINT32_MAX - 1;
            options.control_flow = true;
            IrInlineResult result = { 0 };
            if (ir_inline_test_run(test, &unit, options, output, twin, scratch, &result))
            {
                const bool selected = result.call_offsets[1] == result.call_offsets[0] + 1 && result.decisions[result.call_offsets[0]] == IR_INLINE_SELECTED;
                ir_inline_test_expect(test, selected && result.inlined_calls == 1, "the wide callee's call is expanded");
                uint32_t left = 0;
                for (uint32_t node = 0; node < result.functions[0].instruction_count; node += 1)
                {
                    left += result.functions[0].op[node] == IR_PARAM;
                }
                // The head's br, the continuation's phi of the two returned values, and every callee node but its
                // parameters, the two returns becoming brs.
                const uint32_t expected = functions[0].instruction_count + 1 + functions[1].instruction_count - parameters;
                ir_inline_test_expect(test, left == 2 && result.functions[0].instruction_count == expected, "a wide callee's parameters are its arguments and its other nodes one run");
                bool same = true;
                for (uint32_t trial = 0; trial < BUSTER_IR_INLINE_CFG_TRIALS; trial += 1)
                {
                    InterpreterValue arguments[2] = { 0 };
                    arguments[0].low = trial < 2 ? trial : ir_inline_test_random(test);
                    arguments[1].low = trial < 2 ? 1 - trial : ir_inline_test_random(test);
                    uint8_t seed[BUSTER_IR_INLINE_CFG_MEMORY] = { 0 };
                    const IrInlineCfgRun before = ir_inline_cfg_run(functions, arguments, seed, scratch);
                    const IrInlineCfgRun inlined = ir_inline_cfg_run(result.functions, arguments, seed, scratch);
                    same = same && before.result.status == INTERPRETER_OK && ir_inline_cfg_same(&before, &inlined, UINT64_MAX);
                    test->executions += 2;
                }
                ir_inline_test_expect(test, same, "a wide callee runs as before its general splice");
            }
        }
        arena_pop_to(input, 0);
        arena_pop_to(output, 0);
        arena_pop_to(twin, 0);
    }
}

// Calls separated by whole chunks and kept machine calls. Repeated references to one call descriptor are
// separate sites, and selected sites from the next caller must not enter the current block's copied run.
static void ir_inline_test_recorded_sites(IrInlineTest* test)
{
    uint8_t ops[130] = { [0] = IR_CALL, [62] = IR_CALL_INDIRECT, [63] = IR_CALL, [64] = IR_CALL,
                          [65] = IR_CALL, [127] = IR_CALL, [128] = IR_CALL_INDIRECT, [129] = IR_CALL };
    uint32_t targets[130] = { [63] = 11, [64] = 23, [127] = 27 };
    uint32_t descriptors[130] = { [0] = 1, [65] = 2, [129] = 1 };
    IrCall calls[3] = { [1].row = 1, [2].body = 1 };
    IrFunction function = { .instruction_count = BUSTER_ARRAY_LENGTH(ops), .op = ops, .a = targets, .b = descriptors, .calls = calls, .call_count = BUSTER_ARRAY_LENGTH(calls) };
    const uint32_t symbols[] = { 11, 27 };
    const IrInlineUnit unit = { .symbols = symbols, .count = BUSTER_ARRAY_LENGTH(symbols) };
    uint32_t nodes[6] = { 0, 0, 0, 0, 0, 999 };
    uint32_t callees[6] = { 0, 0, 0, 0, 0, 999 };
    const uint32_t expected_nodes[] = { 62, 63, 64, 127, 128, 999 };
    const uint32_t expected_callees[] = { BUSTER_IR_NONE, 0, BUSTER_IR_NONE, 1, BUSTER_IR_NONE, 999 };
    const uint32_t counted = ir_inline_sites(&unit, &function, NULL, NULL);
    const uint32_t written = ir_inline_sites(&unit, &function, nodes, callees);
    ir_inline_test_expect(test, counted == 5 && written == 5 && memcmp(nodes, expected_nodes, sizeof(nodes)) == 0 && memcmp(callees, expected_callees, sizeof(callees)) == 0,
                          "sparse call nodes and targets preserve direct and indirect sites across full chunks and a tail");
    function.instruction_count = 64;
    ir_inline_test_expect(test, ir_inline_sites(&unit, &function, NULL, NULL) == 2, "a call in lane 63 belongs to the complete chunk");
    uint8_t decisions[] = { IR_INLINE_INDIRECT, IR_INLINE_SELECTED, IR_INLINE_UNKNOWN_SYMBOL, IR_INLINE_SELECTED, IR_INLINE_INDIRECT, IR_INLINE_SELECTED };
    IrInlineResult result = { .call_nodes = nodes, .decisions = decisions };
    uint32_t call = 0;
    const uint32_t first = ir_inline_selected_node(&result, &call, 5);
    call += 1;
    const uint32_t second = ir_inline_selected_node(&result, &call, 5);
    call += 1;
    const uint32_t end = ir_inline_selected_node(&result, &call, 5);
    ir_inline_test_expect(test, first == 63 && second == 127 && end == BUSTER_IR_NONE && call == 5, "a copied run stops only at an expanded site in this caller");
}

static void ir_inline_test_general(IrInlineTest* test, Arena* input, Arena* output, Arena* twin, Arena* scratch)
{
    ir_inline_test_recorded_sites(test);
    ir_inline_test_general_units(test, input, output, twin, scratch);
    ir_inline_test_general_wide(test, input, output, twin, scratch);
    ir_inline_test_general_by_value(test, input, output, twin, scratch);
    ir_inline_test_general_limits(test, input, output, twin, scratch);
}
