// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Independent scalar execution expectations, explicit-frame recursion, simultaneous loop phis, checked memory and
// generated typed-stream comparisons. Include after ir_interpreter.c, ir_lower.c, typed_stream_generate.c and tier0_test.c.
// Generated integer/pointer workloads avoid the generator's documented out-of-range floating-conversion cases;
// floating precision, payloads and conversion boundaries have independently expected fixtures here instead.

#include <errno.h>
#include <stdlib.h>

#define BUSTER_IR_INTERPRETER_TEST_BYTES (64ull << 20)

typedef struct IrInterpreterTestTally IrInterpreterTestTally;
struct IrInterpreterTestTally
{
    uint64_t checks;
    uint64_t failures;
};

static void ir_interpreter_test_expect(IrInterpreterTestTally* tally, bool condition, const char* message)
{
    tally->checks += 1;
    if (!condition)
    {
        if (tally->failures < 20)
        {
            fprintf(stderr, "IR interpreter: %s\n", message);
        }
        tally->failures += 1;
    }
}

static void ir_interpreter_test_instruction(IrFunction* function, uint32_t id, IrOp op, IrType type, uint32_t a, uint32_t b, uint32_t c)
{
    function->op[id] = (uint8_t)op;
    function->type[id] = (uint8_t)type;
    function->a[id] = a;
    function->b[id] = b;
    function->c[id] = c;
}

static InterpreterResult ir_interpreter_test_run(IrInterpreterTestTally* tally, const IrInterpreterProgram* program, SymbolId entry, const InterpreterValue* arguments, uint32_t argument_count, const InterpreterOptions* options, Arena* arena, InterpreterStatus expected_status, InterpreterValue expected_value, const char* message)
{
    const uint64_t mark = arena->length;
    const InterpreterResult result = ir_interpret(program, entry, arguments, argument_count, options, arena);
    const bool correct = result.status == expected_status && (expected_status != INTERPRETER_OK || (result.value.low == expected_value.low && result.value.high == expected_value.high));
    ir_interpreter_test_expect(tally, correct, message);
    ir_interpreter_test_expect(tally, arena->length == mark, "execution retained scratch after success or failure");
    if (!correct && tally->failures < 20)
    {
        fprintf(stderr, "  status %u, expected %u; value %016" PRIx64 "%016" PRIx64 ", expected %016" PRIx64 "%016" PRIx64 "; function %u entry %u\n", result.status, expected_status, result.value.high, result.value.low, expected_value.high, expected_value.low, result.function, result.entry);
    }
    return result;
}

typedef struct IrInterpreterTestNumber IrInterpreterTestNumber;
struct IrInterpreterTestNumber
{
    IrOp op;
    IrType type;
    IrType source;
    InterpreterValue a;
    InterpreterValue b;
    uint32_t predicate;
    InterpreterValue expected;
    InterpreterStatus status;
    const char* name;
};

// The interpreters' value masks (interpreter_value_masks, #2758) against each IR type's bits (ir_type_bits, all of
// them from 128 up), and a value's sign extension (interpreter_value_signed) against a 128-bit shift's.
static void ir_interpreter_test_masks(IrInterpreterTestTally* tally)
{
    const InterpreterValue samples[] = {
        { .low = 0 },
        { .low = 1 },
        { .low = 0x7f },
        { .low = 0x80 },
        { .low = 0x8000 },
        { .low = 0x80000000u },
        { .low = UINT64_C(0x8000000000000000) },
        { .low = UINT64_C(0x123456789abcdef0), .high = UINT64_C(0xfedcba9876543210) },
        { .low = 0, .high = 0x8000 },
        { .low = UINT64_MAX, .high = UINT64_MAX },
    };
    for (uint32_t type = 0; type < IR_TYPE_COUNT; type += 1)
    {
        const uint32_t bits = ir_type_bits[type] < 128 ? ir_type_bits[type] : 128;
        const unsigned __int128 mask = bits == 128 ? ~(unsigned __int128)0 : ((unsigned __int128)1 << bits) - 1;
        ir_interpreter_test_expect(tally, interpreter_value_mask((uint8_t)type) == mask, "an IR type's value mask is its bits'");
        for (uint32_t s = 0; bits != 0 && s < sizeof(samples) / sizeof(samples[0]); s += 1)
        {
            const InterpreterValue masked = interpreter_value_from_integer(interpreter_value_integer(samples[s]), (uint8_t)type);
            ir_interpreter_test_expect(tally, interpreter_value_integer(masked) == (interpreter_value_integer(samples[s]) & mask), "a value made of a type keeps its bits alone");
            const unsigned __int128 shifted = (interpreter_value_integer(samples[s]) & mask) << (128 - bits);
            __int128 extended = 0;
            memcpy(&extended, &shifted, sizeof(extended));
            extended >>= 128 - bits;
            ir_interpreter_test_expect(tally, interpreter_value_signed(samples[s], (uint8_t)type) == extended, "a value's sign extension is a 128-bit shift's");
        }
    }
}

static void ir_interpreter_test_numbers(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const IrInterpreterTestNumber cases[] = {
        { IR_NOT, IR_M8, IR_M8, { 1, 0 }, { 0, 0 }, 0, { 254, 0 }, INTERPRETER_OK, "m8 complement stays bounded" },
        { IR_NOT, IR_M16, IR_M16, { 1, 0 }, { 0, 0 }, 0, { 65534, 0 }, INTERPRETER_OK, "m16 complement stays bounded" },
        { IR_XOR, IR_M32, IR_M32, { UINT32_MAX, 0 }, { 1, 0 }, 0, { UINT32_MAX - 1, 0 }, INTERPRETER_OK, "m32 logic stays bounded" },
        { IR_AND, IR_M64, IR_M64, { UINT64_MAX, 0 }, { UINT64_C(1) << 63, 0 }, 0, { UINT64_C(1) << 63, 0 }, INTERPRETER_OK, "m64 logic retains bit 63" },
        { IR_BITCAST, IR_M8, IR_I8, { 0x81, 0 }, { 0, 0 }, 0, { 0x81, 0 }, INTERPRETER_OK, "i8 to m8 keeps every bit" },
        { IR_BITCAST, IR_I16, IR_M16, { 0x8001, 0 }, { 0, 0 }, 0, { 0x8001, 0 }, INTERPRETER_OK, "m16 to i16 keeps every bit" },
        { IR_BITCAST, IR_M32, IR_I32, { UINT32_MAX, 0 }, { 0, 0 }, 0, { UINT32_MAX, 0 }, INTERPRETER_OK, "i32 to m32 keeps every bit" },
        { IR_BITCAST, IR_I64, IR_M64, { UINT64_C(1) << 63 | 1, 0 }, { 0, 0 }, 0, { UINT64_C(1) << 63 | 1, 0 }, INTERPRETER_OK, "m64 to i64 retains bit 63" },
        { IR_ADD, IR_I128, IR_I128, { UINT64_MAX, UINT64_MAX }, { 1, 0 }, 0, { 0, 0 }, INTERPRETER_OK, "i128 addition wraps" },
        { IR_SUB, IR_I128, IR_I128, { 0, 0 }, { 1, 0 }, 0, { UINT64_MAX, UINT64_MAX }, INTERPRETER_OK, "i128 subtraction wraps" },
        { IR_MUL, IR_I128, IR_I128, { 0, 1ull << 63 }, { 2, 0 }, 0, { 0, 0 }, INTERPRETER_OK, "i128 multiplication wraps" },
        { IR_UDIV, IR_I128, IR_I128, { 0, 1ull << 63 }, { 2, 0 }, 0, { 0, 1ull << 62 }, INTERPRETER_OK, "i128 unsigned division" },
        { IR_UREM, IR_I128, IR_I128, { 5, 1 }, { 3, 0 }, 0, { 0, 0 }, INTERPRETER_OK, "i128 unsigned remainder includes high word" },
        { IR_SDIV, IR_I128, IR_I128, { UINT64_MAX - 6, UINT64_MAX }, { 3, 0 }, 0, { UINT64_MAX - 1, UINT64_MAX }, INTERPRETER_OK, "i128 signed division truncates toward zero" },
        { IR_SREM, IR_I128, IR_I128, { UINT64_MAX - 6, UINT64_MAX }, { 3, 0 }, 0, { UINT64_MAX, UINT64_MAX }, INTERPRETER_OK, "i128 signed remainder follows dividend" },
        { IR_UDIV, IR_I128, IR_I128, { 1, 0 }, { 0, 0 }, 0, { 0, 0 }, INTERPRETER_ARITHMETIC, "division by zero rejected" },
        { IR_SDIV, IR_I128, IR_I128, { 0, 1ull << 63 }, { UINT64_MAX, UINT64_MAX }, 0, { 0, 0 }, INTERPRETER_ARITHMETIC, "i128 signed division overflow rejected" },
        { IR_SREM, IR_I8, IR_I8, { 128, 0 }, { 255, 0 }, 0, { 0, 0 }, INTERPRETER_ARITHMETIC, "narrow signed remainder overflow rejected" },
        { IR_AND, IR_I128, IR_I128, { UINT64_MAX, 0x55 }, { 0x42, 0xf0 }, 0, { 0x42, 0x50 }, INTERPRETER_OK, "i128 bitwise and" },
        { IR_OR, IR_I128, IR_I128, { 1, 0x55 }, { 2, 0xf0 }, 0, { 3, 0xf5 }, INTERPRETER_OK, "i128 bitwise or" },
        { IR_XOR, IR_I128, IR_I128, { 1, 0x55 }, { 3, 0xf0 }, 0, { 2, 0xa5 }, INTERPRETER_OK, "i128 bitwise xor" },
        { IR_SHL, IR_I128, IR_I128, { 1, 0 }, { 127, 0 }, 0, { 0, 1ull << 63 }, INTERPRETER_OK, "i128 shift across both words" },
        { IR_LSHR, IR_I128, IR_I128, { 0, 1ull << 63 }, { 127, 0 }, 0, { 1, 0 }, INTERPRETER_OK, "i128 logical shift" },
        { IR_ASHR, IR_I128, IR_I128, { 0, 1ull << 63 }, { 127, 0 }, 0, { UINT64_MAX, UINT64_MAX }, INTERPRETER_OK, "i128 arithmetic shift" },
        { IR_SHL, IR_I128, IR_I128, { 1, 0 }, { 0, 1 }, 0, { 0, 0 }, INTERPRETER_ARITHMETIC, "full i128 shift count checked" },
        { IR_SHL, IR_I8, IR_I8, { 1, 0 }, { 8, 0 }, 0, { 0, 0 }, INTERPRETER_ARITHMETIC, "narrow shift count checked" },
        { IR_ASHR, IR_I8, IR_I8, { 128, 0 }, { 7, 0 }, 0, { 255, 0 }, INTERPRETER_OK, "narrow arithmetic shift sign extends" },
        { IR_ADD, IR_I8, IR_I8, { 255, 0 }, { 1, 0 }, 0, { 0, 0 }, INTERPRETER_OK, "narrow integer arithmetic wraps" },
        { IR_NEG, IR_I1, IR_I1, { 1, 0 }, { 0, 0 }, 0, { 1, 0 }, INTERPRETER_OK, "i1 negation wraps" },
        { IR_NOT, IR_I128, IR_I128, { 0, 1 }, { 0, 0 }, 0, { UINT64_MAX, UINT64_MAX - 1 }, INTERPRETER_OK, "i128 complement" },
        { IR_TRUNC, IR_I8, IR_I128, { 0x1234, 4 }, { 0, 0 }, 0, { 0x34, 0 }, INTERPRETER_OK, "wide truncation" },
        { IR_ZEXT, IR_I128, IR_I8, { 255, 0 }, { 0, 0 }, 0, { 255, 0 }, INTERPRETER_OK, "wide zero extension" },
        { IR_SEXT, IR_I128, IR_I1, { 1, 0 }, { 0, 0 }, 0, { UINT64_MAX, UINT64_MAX }, INTERPRETER_OK, "i1 sign extension" },
        { IR_ICMP, IR_I1, IR_I128, { 0, 1ull << 63 }, { 0, 0 }, IR_LT, { 1, 0 }, INTERPRETER_OK, "signed i128 comparison" },
        { IR_ICMP, IR_I1, IR_I128, { 0, 1ull << 63 }, { 0, 0 }, IR_ULT, { 0, 0 }, INTERPRETER_OK, "unsigned i128 comparison" },
        { IR_FADD, IR_F32, IR_F32, { 0x4b800000, 0 }, { 0x3f800000, 0 }, 0, { 0x4b800000, 0 }, INTERPRETER_OK, "f32 arithmetic rounds at f32 precision" },
        { IR_FADD, IR_F64, IR_F64, { 0x4340000000000000ull, 0 }, { 0x3ff0000000000000ull, 0 }, 0, { 0x4340000000000000ull, 0 }, INTERPRETER_OK, "f64 arithmetic rounds at f64 precision" },
        { IR_FADD, IR_F80, IR_F80, { 1ull << 63, 0x3fff }, { 1ull << 63, 0x3fc0 }, 0, { (1ull << 63) + 1, 0x3fff }, INTERPRETER_OK, "f80 retains sixty fourth significand bit" },
        { IR_FSUB, IR_F64, IR_F64, { 0x4008000000000000ull, 0 }, { 0x3ff0000000000000ull, 0 }, 0, { 0x4000000000000000ull, 0 }, INTERPRETER_OK, "floating subtraction" },
        { IR_FMUL, IR_F32, IR_F32, { 0x40000000, 0 }, { 0x40400000, 0 }, 0, { 0x40c00000, 0 }, INTERPRETER_OK, "floating multiplication" },
        { IR_FDIV, IR_F80, IR_F80, { 0xc000000000000000ull, 0x4000 }, { 1ull << 63, 0x4000 }, 0, { 0xc000000000000000ull, 0x3fff }, INTERPRETER_OK, "f80 division" },
        { IR_FNEG, IR_F80, IR_F80, { 0xc000000000000123ull, 0x7fff }, { 0, 0 }, 0, { 0xc000000000000123ull, 0xffff }, INTERPRETER_OK, "f80 negation preserves NaN payload" },
        { IR_FCMP, IR_I1, IR_F64, { 0x7ff8000000000001ull, 0 }, { 0, 0 }, IR_NE, { 1, 0 }, INTERPRETER_OK, "NaN not equal is true" },
        { IR_FCMP, IR_I1, IR_F64, { 0x7ff8000000000001ull, 0 }, { 0, 0 }, IR_LT, { 0, 0 }, INTERPRETER_OK, "NaN ordered comparison is false" },
        { IR_FTRUNC, IR_F64, IR_F80, { (1ull << 63) + 1, 0x3fff }, { 0, 0 }, 0, { 0x3ff0000000000000ull, 0 }, INTERPRETER_OK, "f80 narrowing rounds" },
        { IR_FEXT, IR_F80, IR_F32, { 0x3fc00000, 0 }, { 0, 0 }, 0, { 0xc000000000000000ull, 0x3fff }, INTERPRETER_OK, "floating extension" },
        { IR_UITOFP, IR_F80, IR_I128, { 0, 1 }, { 0, 0 }, 0, { 1ull << 63, 0x403f }, INTERPRETER_OK, "unsigned i128 to f80 conversion" },
        { IR_SITOFP, IR_F64, IR_I128, { UINT64_MAX, UINT64_MAX }, { 0, 0 }, 0, { 0xbff0000000000000ull, 0 }, INTERPRETER_OK, "signed i128 to floating conversion" },
        { IR_FPTOUI, IR_I8, IR_F64, { 0xbfe0000000000000ull, 0 }, { 0, 0 }, 0, { 0, 0 }, INTERPRETER_OK, "negative fraction truncates to unsigned zero" },
        { IR_FPTOSI, IR_I8, IR_F64, { 0xc060100000000000ull, 0 }, { 0, 0 }, 0, { 128, 0 }, INTERPRETER_OK, "negative fraction near signed minimum truncates first" },
        { IR_FPTOSI, IR_I8, IR_F64, { 0x4060000000000000ull, 0 }, { 0, 0 }, 0, { 0, 0 }, INTERPRETER_ARITHMETIC, "floating signed conversion upper boundary rejected" },
        { IR_FPTOSI, IR_I128, IR_F80, { 1ull << 63, 0xc07e }, { 0, 0 }, 0, { 0, 1ull << 63 }, INTERPRETER_OK, "floating i128 minimum accepted" },
        { IR_FPTOSI, IR_I128, IR_F80, { 1ull << 63, 0x407e }, { 0, 0 }, 0, { 0, 0 }, INTERPRETER_ARITHMETIC, "floating i128 upper boundary rejected" },
        { IR_FPTOUI, IR_I128, IR_F80, { UINT64_MAX, 0x407e }, { 0, 0 }, 0, { 0, UINT64_MAX }, INTERPRETER_OK, "floating to unsigned i128 keeps high word" },
        { IR_FPTOSI, IR_I64, IR_F64, { 0x7ff8000000000001ull, 0 }, { 0, 0 }, 0, { 0, 0 }, INTERPRETER_ARITHMETIC, "NaN integer conversion rejected" },
        { IR_FPTOUI, IR_I128, IR_F80, { 1ull << 63, 0x7fff }, { 0, 0 }, 0, { 0, 0 }, INTERPRETER_ARITHMETIC, "infinite integer conversion rejected" },
        { IR_BITCAST, IR_I64, IR_F64, { 0x8000000000000000ull, 0 }, { 0, 0 }, 0, { 0x8000000000000000ull, 0 }, INTERPRETER_OK, "bitcast preserves negative zero" },
        { IR_INTTOPTR, IR_PTR, IR_I128, { 0x1234, 8 }, { 0, 0 }, 0, { 0x1234, 0 }, INTERPRETER_OK, "integer to pointer truncates to target width" },
        { IR_PTRTOINT, IR_I128, IR_PTR, { 0x1234, 0 }, { 0, 0 }, 0, { 0x1234, 0 }, INTERPRETER_OK, "pointer to integer zero extends" },
        // The intrinsics (#141), their operation in `predicate`, as BMI's instructions give them on a Zen 5.
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_MAX, 0 }, { UINT64_MAX, 0 }, BUSTER_IR_INTRINSIC_MULHU, { UINT64_MAX - 1, 0 }, INTERPRETER_OK, "mulhu's high product" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0xb, 0 }, { 0xf0f0, 0 }, BUSTER_IR_INTRINSIC_PDEP, { 0xb0, 0 }, INTERPRETER_OK, "pdep deposits the low bits at the mask's" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_MAX, 0 }, { UINT64_C(0x8000000000000001), 0 }, BUSTER_IR_INTRINSIC_PDEP, { UINT64_C(0x8000000000000001), 0 }, INTERPRETER_OK, "pdep reaches bit 63" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x80000001, 0 }, { 0x80000001, 0 }, BUSTER_IR_INTRINSIC_PEXT, { 3, 0 }, INTERPRETER_OK, "pext packs bit 31" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_C(0x123456789abcdef0), 0 }, { UINT64_C(0xff00ff00ff00ff00), 0 }, BUSTER_IR_INTRINSIC_PEXT, { 0x12569ade, 0 }, INTERPRETER_OK, "pext extracts the mask's bytes" },
        { IR_INTRINSIC, IR_I32, IR_I32, { UINT32_MAX, 0 }, { 0x105, 0 }, BUSTER_IR_INTRINSIC_BZHI, { 0x1f, 0 }, INTERPRETER_OK, "bzhi's index is its low byte" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x80000001, 0 }, { 0x20, 0 }, BUSTER_IR_INTRINSIC_BZHI, { 0x80000001, 0 }, INTERPRETER_OK, "bzhi at the width keeps every bit" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x80000001, 0 }, { 0xff, 0 }, BUSTER_IR_INTRINSIC_BZHI, { 0x80000001, 0 }, INTERPRETER_OK, "bzhi past the width keeps every bit" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_MAX, 0 }, { 63, 0 }, BUSTER_IR_INTRINSIC_BZHI, { UINT64_MAX >> 1, 0 }, INTERPRETER_OK, "bzhi clears bit 63" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_MAX, 0 }, { 0x100, 0 }, BUSTER_IR_INTRINSIC_BZHI, { 0, 0 }, INTERPRETER_OK, "bzhi of index 0 is zero" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x12345678, 0 }, { 0xc08, 0 }, BUSTER_IR_INTRINSIC_BEXTR, { 0x456, 0 }, INTERPRETER_OK, "bextr's start and length its control's bytes" },
        { IR_INTRINSIC, IR_I32, IR_I32, { UINT32_MAX, 0 }, { 0x820, 0 }, BUSTER_IR_INTRINSIC_BEXTR, { 0, 0 }, INTERPRETER_OK, "bextr from past the width is zero" },
        { IR_INTRINSIC, IR_I32, IR_I32, { UINT32_MAX, 0 }, { 0xff1c, 0 }, BUSTER_IR_INTRINSIC_BEXTR, { 0xf, 0 }, INTERPRETER_OK, "bextr's field past the width has zeros" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_C(0xf000000000000000), 0 }, { 0xa3c, 0 }, BUSTER_IR_INTRINSIC_BEXTR, { 0xf, 0 }, INTERPRETER_OK, "bextr reaches bit 63" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_MAX, 0 }, { 4, 0 }, BUSTER_IR_INTRINSIC_BEXTR, { 0, 0 }, INTERPRETER_OK, "bextr of length 0 is zero" },
        // The bit operations (#1374), of one operand: tzcnt's and lzcnt's 0 the width, as bsf's and bsr's unspecified one.
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x80000000, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_TZCNT, { 31, 0 }, INTERPRETER_OK, "tzcnt counts to bit 31" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_TZCNT, { 32, 0 }, INTERPRETER_OK, "tzcnt of 0 is the width" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_C(0x10000000000), 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_TZCNT, { 40, 0 }, INTERPRETER_OK, "tzcnt reaches past 32 bits" },
        { IR_INTRINSIC, IR_I64, IR_I64, { 0, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_TZCNT, { 64, 0 }, INTERPRETER_OK, "tzcnt of a long's 0 is 64" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x60, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_BSF, { 5, 0 }, INTERPRETER_OK, "bsf indexes the lowest set bit" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_C(0x8000000000000000), 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_BSF, { 63, 0 }, INTERPRETER_OK, "bsf reaches bit 63" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 1, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_LZCNT, { 31, 0 }, INTERPRETER_OK, "lzcnt of 1 is the width less one" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_LZCNT, { 32, 0 }, INTERPRETER_OK, "lzcnt of 0 is the width" },
        { IR_INTRINSIC, IR_I64, IR_I64, { 0x80000000, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_LZCNT, { 32, 0 }, INTERPRETER_OK, "lzcnt counts a long's high half" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x80000001, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_BSR, { 31, 0 }, INTERPRETER_OK, "bsr indexes the highest set bit" },
        { IR_INTRINSIC, IR_I64, IR_I64, { 0x123, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_BSR, { 8, 0 }, INTERPRETER_OK, "bsr of a long" },
        { IR_INTRINSIC, IR_I32, IR_I32, { UINT32_MAX, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_POPCNT, { 32, 0 }, INTERPRETER_OK, "popcnt of every bit" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_C(0x8000000100000001), 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_POPCNT, { 3, 0 }, INTERPRETER_OK, "popcnt of a long" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x12345678, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_BSWAP, { 0x78563412, 0 }, INTERPRETER_OK, "bswap of an int" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_C(0x0102030405060708), 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_BSWAP, { UINT64_C(0x0807060504030201), 0 }, INTERPRETER_OK, "bswap of a long" },
        // The signed overflows (#1385), of two operands: 1 exactly where the exact result leaves the type's signed range.
        { IR_INTRINSIC, IR_I64, IR_I64, { INT64_MAX, 0 }, { 1, 0 }, BUSTER_IR_INTRINSIC_SADDO, { 1, 0 }, INTERPRETER_OK, "saddo past a long's maximum" },
        { IR_INTRINSIC, IR_I64, IR_I64, { INT64_MAX, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_SADDO, { 0, 0 }, INTERPRETER_OK, "saddo at a long's maximum" },
        { IR_INTRINSIC, IR_I64, IR_I64, { (uint64_t)INT64_MIN, 0 }, { UINT64_MAX, 0 }, BUSTER_IR_INTRINSIC_SADDO, { 1, 0 }, INTERPRETER_OK, "saddo below a long's minimum" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_MAX, 0 }, { UINT64_MAX, 0 }, BUSTER_IR_INTRINSIC_SADDO, { 0, 0 }, INTERPRETER_OK, "saddo of -1 and -1, whose unsigned sum carries" },
        { IR_INTRINSIC, IR_I32, IR_I32, { INT32_MAX, 0 }, { 1, 0 }, BUSTER_IR_INTRINSIC_SADDO, { 1, 0 }, INTERPRETER_OK, "saddo past an int's maximum" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x7fffffff, 0 }, { 0xffffffff, 0 }, BUSTER_IR_INTRINSIC_SADDO, { 0, 0 }, INTERPRETER_OK, "saddo of an int's maximum and -1" },
        { IR_INTRINSIC, IR_I64, IR_I64, { 0, 0 }, { (uint64_t)INT64_MIN, 0 }, BUSTER_IR_INTRINSIC_SSUBO, { 1, 0 }, INTERPRETER_OK, "ssubo of a long's minimum from 0" },
        { IR_INTRINSIC, IR_I64, IR_I64, { UINT64_MAX, 0 }, { (uint64_t)INT64_MIN, 0 }, BUSTER_IR_INTRINSIC_SSUBO, { 0, 0 }, INTERPRETER_OK, "ssubo of a long's minimum from -1" },
        { IR_INTRINSIC, IR_I64, IR_I64, { (uint64_t)INT64_MIN, 0 }, { 1, 0 }, BUSTER_IR_INTRINSIC_SSUBO, { 1, 0 }, INTERPRETER_OK, "ssubo below a long's minimum" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x80000000, 0 }, { 0, 0 }, BUSTER_IR_INTRINSIC_SSUBO, { 0, 0 }, INTERPRETER_OK, "ssubo of 0 from an int's minimum" },
        { IR_INTRINSIC, IR_I64, IR_I64, { 3037000499, 0 }, { 3037000499, 0 }, BUSTER_IR_INTRINSIC_SMULO, { 0, 0 }, INTERPRETER_OK, "smulo below the square root of 2^63" },
        { IR_INTRINSIC, IR_I64, IR_I64, { 3037000500, 0 }, { 3037000500, 0 }, BUSTER_IR_INTRINSIC_SMULO, { 1, 0 }, INTERPRETER_OK, "smulo past the square root of 2^63" },
        { IR_INTRINSIC, IR_I64, IR_I64, { (uint64_t)INT64_MIN, 0 }, { UINT64_MAX, 0 }, BUSTER_IR_INTRINSIC_SMULO, { 1, 0 }, INTERPRETER_OK, "smulo of a long's minimum by -1" },
        { IR_INTRINSIC, IR_I64, IR_I64, { (uint64_t)INT64_MIN, 0 }, { 1, 0 }, BUSTER_IR_INTRINSIC_SMULO, { 0, 0 }, INTERPRETER_OK, "smulo of a long's minimum by 1" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x10000, 0 }, { 0x8000, 0 }, BUSTER_IR_INTRINSIC_SMULO, { 1, 0 }, INTERPRETER_OK, "smulo reaching an int's 2^31" },
        { IR_INTRINSIC, IR_I32, IR_I32, { 0x10000, 0 }, { 0xffff8000, 0 }, BUSTER_IR_INTRINSIC_SMULO, { 0, 0 }, INTERPRETER_OK, "smulo reaching an int's -2^31" },
    };
    for (uint32_t t = 0; t < sizeof(cases) / sizeof(cases[0]); t += 1)
    {
        const uint64_t mark = memory->length;
        const IrInterpreterTestNumber test = cases[t];
        IrFunction function = { 0 };
        const IrSizes sizes = {
            .instruction_count = 4,
            .block_count = 1,
            .constant_count = 2,
        };
        const bool created = ir_create(memory, &sizes, &function) == IR_OK;
        ir_interpreter_test_expect(tally, created, "numeric fixture allocation");
        if (created)
        {
            function.result_type = (uint8_t)test.type;
            function.constants[0] = (IrConstant){ .low = test.a.low, .high = test.a.high };
            function.constants[1] = (IrConstant){ .low = test.b.low, .high = test.b.high };
            function.block_offsets[1] = 4;
            ir_interpreter_test_instruction(&function, 0, IR_CONST, test.source, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&function, 1, IR_CONST, test.source, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            const bool unary = test.predicate >= BUSTER_IR_INTRINSIC_TZCNT && test.predicate <= BUSTER_IR_INTRINSIC_BSWAP;
            const uint8_t operands = ir_operand_table[test.op] | (test.op == IR_INTRINSIC && !unary ? 2 : 0);
            const uint32_t b = (operands & 2) != 0 ? 1 : BUSTER_IR_NONE;
            const uint32_t c = test.op == IR_ICMP || test.op == IR_FCMP || test.op == IR_INTRINSIC ? test.predicate : BUSTER_IR_NONE;
            ir_interpreter_test_instruction(&function, 2, test.op, test.type, 0, b, c);
            ir_interpreter_test_instruction(&function, 3, IR_RET, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            const IrInterpreterFunction binding = { .symbol = 91, .function = &function };
            const IrInterpreterProgram program = { .functions = &binding, .function_count = 1 };
            ir_interpreter_test_run(tally, &program, 91, 0, 0, 0, execution, test.status, test.expected, test.name);
        }
        arena_pop_to(memory, mark);
    }
}

static void ir_interpreter_test_control(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const uint64_t mark = memory->length;
    IrFunction loop = { 0 };
    const IrSizes sizes = {
        .instruction_count = 15,
        .block_count = 3,
        .constant_count = 5,
        .extra_count = 12,
    };
    const bool created = ir_create(memory, &sizes, &loop) == IR_OK;
    ir_interpreter_test_expect(tally, created, "loop-phi fixture allocation");
    if (created)
    {
        loop.result_type = IR_I64;
        const uint64_t constants[] = { 1, 2, 0, 10, 2 };
        const uint32_t offsets[] = { 0, 6, 12, 15 };
        const uint32_t incoming[] = { 0, 0, 1, 7, 0, 1, 1, 6, 0, 2, 1, 9 };
        memcpy(loop.block_offsets, offsets, sizeof(offsets));
        memcpy(loop.extra, incoming, sizeof(incoming));
        for (uint32_t c = 0; c < 5; c += 1)
        {
            loop.constants[c].low = constants[c];
            ir_interpreter_test_instruction(&loop, c, IR_CONST, IR_I64, c, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        ir_interpreter_test_instruction(&loop, 5, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&loop, 6, IR_PHI, IR_I64, 0, 2, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&loop, 7, IR_PHI, IR_I64, 4, 2, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&loop, 8, IR_PHI, IR_I64, 8, 2, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&loop, 9, IR_ADD, IR_I64, 8, 0, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&loop, 10, IR_ICMP, IR_I1, 9, 4, IR_LT);
        ir_interpreter_test_instruction(&loop, 11, IR_CBR, IR_VOID, 10, 1, 2);
        ir_interpreter_test_instruction(&loop, 12, IR_MUL, IR_I64, 6, 3, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&loop, 13, IR_ADD, IR_I64, 12, 7, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&loop, 14, IR_RET, IR_VOID, 13, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrInterpreterFunction binding = { .symbol = 71, .function = &loop };
        const IrInterpreterProgram program = { .functions = &binding, .function_count = 1 };
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = 21 }, "loop phis swap values simultaneously");
        InterpreterOptions options = interpreter_default_options();
        options.max_steps = 8;
        const InterpreterResult limited = ir_interpreter_test_run(tally, &program, 71, 0, 0, &options, execution, INTERPRETER_STEP_LIMIT, (InterpreterValue){ 0 }, "phi execution consumes global step budget");
        ir_interpreter_test_expect(tally, limited.steps == 8, "phi budget stops at its exact limit");
    }
    arena_pop_to(memory, mark);
    IrFunction selection = { 0 };
    const IrSizes selection_sizes = {
        .instruction_count = 5,
        .block_count = 1,
        .constant_count = 2,
    };
    if (ir_create(memory, &selection_sizes, &selection) == IR_OK)
    {
        selection.result_type = IR_I64;
        selection.block_offsets[1] = 5;
        selection.constants[0].low = 1;
        selection.constants[1].low = 37;
        ir_interpreter_test_instruction(&selection, 0, IR_CONST, IR_I1, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&selection, 1, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&selection, 2, IR_UNDEF, IR_I64, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&selection, 3, IR_SELECT, IR_I64, 0, 1, 2);
        ir_interpreter_test_instruction(&selection, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrInterpreterFunction binding = { .symbol = 71, .function = &selection };
        const IrInterpreterProgram program = { .functions = &binding, .function_count = 1 };
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = 37 }, "select does not consume its unused undef alternative");
        selection.constants[0].low = 0;
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_UNDEFINED, (InterpreterValue){ 0 }, "return of selected undef diagnosed");
        InterpreterOptions options = interpreter_default_options();
        options.check_undefined = false;
        ir_interpreter_test_run(tally, &program, 71, 0, 0, &options, execution, INTERPRETER_OK, (InterpreterValue){ 0 }, "unchecked undef has deterministic zero payload");
        selection.a[4] = 99;
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_INVALID, (InterpreterValue){ 0 }, "malformed IR is rejected before execution");
    }
    else
    {
        ir_interpreter_test_expect(tally, false, "selection fixture allocation");
    }
    arena_pop_to(memory, mark);
    IrFunction switched = { 0 };
    const IrSizes switch_sizes = {
        .instruction_count = 6,
        .block_count = 3,
        .constant_count = 3,
        .extra_count = 3,
    };
    if (ir_create(memory, &switch_sizes, &switched) == IR_OK)
    {
        switched.result_type = IR_I64;
        switched.constants[0].high = 1;
        switched.constants[1].low = 17;
        switched.constants[2].low = 29;
        const uint32_t offsets[] = { 0, 2, 4, 6 };
        const uint32_t cases[] = { 1, 0, 2 };
        memcpy(switched.block_offsets, offsets, sizeof(offsets));
        memcpy(switched.extra, cases, sizeof(cases));
        ir_interpreter_test_instruction(&switched, 0, IR_CONST, IR_I128, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&switched, 1, IR_SWITCH, IR_VOID, 0, 0, 1);
        ir_interpreter_test_instruction(&switched, 2, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&switched, 3, IR_RET, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&switched, 4, IR_CONST, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&switched, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrInterpreterFunction binding = { .symbol = 71, .function = &switched };
        const IrInterpreterProgram program = { .functions = &binding, .function_count = 1 };
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = 29 }, "switch compares both i128 words");
    }
    else
    {
        ir_interpreter_test_expect(tally, false, "switch fixture allocation");
    }
    arena_pop_to(memory, mark);
}

// A wide run between single-phi blocks, with the carried value in its last position. The two arms of the first
// join supply either a 128-bit constant or undef; all the other phis in the wide run have defined inputs.
static void ir_interpreter_test_phi_runs(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const uint64_t mark = memory->length;
    const uint32_t joins = 65;
    const uint32_t width = 33;
    const uint32_t phis = joins - 1 + width;
    const IrSizes sizes = {
        .instruction_count = 6 + phis + joins,
        .block_count = 3 + joins,
        .constant_count = 1,
        .extra_count = 2 * phis + 2,
        .parameter_count = 1,
    };
    IrFunction function = { 0 };
    const bool created = ir_create(memory, &sizes, &function) == IR_OK;
    ir_interpreter_test_expect(tally, created, "mixed-width phi fixture allocation");
    if (created)
    {
        const InterpreterValue bits = { .low = UINT64_C(0x1122334455667788), .high = UINT64_C(0xfedcba9876543210) };
        function.result_type = IR_I128;
        function.parameter_types[0] = IR_I1;
        function.constants[0] = (IrConstant){ .low = bits.low, .high = bits.high };
        ir_interpreter_test_instruction(&function, 0, IR_PARAM, IR_I1, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 1, IR_CONST, IR_I128, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 2, IR_UNDEF, IR_I128, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 3, IR_CBR, IR_VOID, 0, 1, 2);
        function.block_offsets[1] = 4;
        function.block_offsets[2] = 5;
        ir_interpreter_test_instruction(&function, 4, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 5, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        uint32_t i = 6;
        uint32_t extra = 0;
        uint32_t carried = 1;
        for (uint32_t b = 3; b < function.block_count; b += 1)
        {
            function.block_offsets[b] = i;
            const uint32_t count = b == 3 + joins / 2 ? width : 1;
            for (uint32_t p = 0; p < count; p += 1)
            {
                ir_interpreter_test_instruction(&function, i++, IR_PHI, IR_I128, extra, b == 3 ? 2 : 1, BUSTER_IR_NONE);
                if (b == 3)
                {
                    function.extra[extra++] = 2;
                    function.extra[extra++] = 2;
                }
                function.extra[extra++] = b == 3 ? 1 : b - 1;
                function.extra[extra++] = p + 1 == count ? carried : 1;
            }
            carried = i - 1;
            const bool last = b + 1 == function.block_count;
            ir_interpreter_test_instruction(&function, i++, last ? IR_RET : IR_BR, IR_VOID, last ? carried : b + 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        function.block_offsets[function.block_count] = i;
        const IrInterpreterFunction binding = { .symbol = 71, .function = &function };
        const IrInterpreterProgram program = { .functions = &binding, .function_count = 1 };
        for (uint32_t arm = 0; arm < 2; arm += 1)
        {
            const InterpreterValue argument = { .low = arm };
            const InterpreterResult result = ir_interpreter_test_run(tally, &program, 71, &argument, 1, 0, execution, arm != 0 ? INTERPRETER_OK : INTERPRETER_UNDEFINED, bits, "mixed-width phis carry both words and definedness");
            ir_interpreter_test_expect(tally, result.steps == i - 1 && result.function == 0 && result.entry == i - 1, "both arms reach the final return after the same phi steps");
        }
    }
    arena_pop_to(memory, mark);
}

static void ir_interpreter_test_dominance(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const uint64_t mark = memory->length;
    IrFunction function = { 0 };
    const IrSizes sizes = {
        .instruction_count = 7,
        .block_count = 4,
        .constant_count = 2,
    };
    const bool created = ir_create(memory, &sizes, &function) == IR_OK;
    ir_interpreter_test_expect(tally, created, "cross-block dominance fixture allocation");
    if (created)
    {
        function.result_type = IR_I64;
        function.constants[0].low = 1;
        function.constants[1].low = 7;
        const uint32_t offsets[] = { 0, 2, 4, 6, 7 };
        memcpy(function.block_offsets, offsets, sizeof(offsets));
        ir_interpreter_test_instruction(&function, 0, IR_CONST, IR_I1, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 1, IR_CBR, IR_VOID, 0, 1, 2);
        ir_interpreter_test_instruction(&function, 2, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 3, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 4, IR_COPY, IR_I64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 5, IR_BR, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 6, IR_RET, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrInterpreterFunction code = { .symbol = 71, .function = &function };
        const IrInterpreterProgram program = { .functions = &code, .function_count = 1 };
        // The constant predicate selects the defining arm dynamically, but the CFG still admits the other arm.
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_INVALID, (InterpreterValue){ 0 }, "non-dominating definition rejected before a favorable dynamic path executes");
        ir_interpreter_test_instruction(&function, 1, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = 7 }, "unreachable cross-block use does not invalidate reachable SSA");
        ir_interpreter_test_instruction(&function, 1, IR_BR, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_INVALID, (InterpreterValue){ 0 }, "unreachable definition cannot satisfy a reachable use");
    }
    arena_pop_to(memory, mark);
}

static void ir_interpreter_test_calls(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const uint64_t mark = memory->length;
    IrFunction function = { 0 };
    IrFunction caller = { 0 };
    const IrSizes sizes = {
        .instruction_count = 10,
        .block_count = 3,
        .constant_count = 2,
        .extra_count = 1,
        .call_count = 1,
        .call_type_count = 1,
        .parameter_count = 1,
    };
    const IrSizes caller_sizes = {
        .instruction_count = 4,
        .block_count = 1,
        .extra_count = 1,
        .call_count = 1,
        .call_type_count = 1,
        .parameter_count = 1,
    };
    const bool created = ir_create(memory, &sizes, &function) == IR_OK && ir_create(memory, &caller_sizes, &caller) == IR_OK;
    ir_interpreter_test_expect(tally, created, "recursive/indirect-call fixture allocation");
    if (created)
    {
        function.result_type = IR_I64;
        function.parameter_types[0] = IR_I64;
        function.constants[1].low = 1;
        const uint32_t offsets[] = { 0, 4, 9, 10 };
        memcpy(function.block_offsets, offsets, sizeof(offsets));
        function.extra[0] = 5;
        function.call_types[0] = IR_I64;
        function.calls[0] = (IrCall){
            .argument_count = 1,
            .parameter_count = 1,
            .result_type = IR_I64,
        };
        ir_interpreter_test_instruction(&function, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 1, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 2, IR_ICMP, IR_I1, 0, 1, IR_EQ);
        ir_interpreter_test_instruction(&function, 3, IR_CBR, IR_VOID, 2, 2, 1);
        ir_interpreter_test_instruction(&function, 4, IR_CONST, IR_I64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 5, IR_SUB, IR_I64, 0, 4, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 6, IR_CALL, IR_I64, 10, 0, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 7, IR_ADD, IR_I64, 6, 4, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 8, IR_RET, IR_VOID, 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 9, IR_RET, IR_VOID, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        caller.result_type = IR_I64;
        caller.parameter_types[0] = IR_I64;
        caller.block_offsets[1] = 4;
        caller.extra[0] = 0;
        caller.call_types[0] = IR_I64;
        caller.calls[0] = function.calls[0];
        ir_interpreter_test_instruction(&caller, 0, IR_PARAM, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&caller, 1, IR_SYMBOL_ADDR, IR_PTR, 10, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&caller, 2, IR_CALL_INDIRECT, IR_I64, 1, 0, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&caller, 3, IR_RET, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrInterpreterFunction bindings[] = {
            { .symbol = 10, .function = &function },
            { .symbol = 77, .function = &caller },
        };
        const IrInterpreterProgram program = { .functions = bindings, .function_count = 2 };
        const InterpreterValue argument = { .low = 128 };
        ir_interpreter_test_run(tally, &program, 10, &argument, 1, 0, execution, INTERPRETER_OK, argument, "recursive calls use explicit arena frames");
        ir_interpreter_test_run(tally, &program, 77, &argument, 1, 0, execution, INTERPRETER_OK, argument, "indirect calls resolve internal function pointer tokens");
        InterpreterOptions options = interpreter_default_options();
        // All 129 frames are live at the base case. Their values fit in 80 KiB with the frame and symbol tables;
        // reserving another pair of instruction-sized columns per frame exceeded it.
        options.max_frames = 129;
        options.max_memories = 1;
        const uint64_t capacity = execution->capacity;
        execution->capacity = execution->length + (80u << 10);
        ir_interpreter_test_run(tally, &program, 10, &argument, 1, &options, execution, INTERPRETER_OK, argument, "phi-free recursion fits its bounded arena");
        execution->capacity = capacity;
        options = interpreter_default_options();
        options.max_frames = 8;
        ir_interpreter_test_run(tally, &program, 77, &argument, 1, &options, execution, INTERPRETER_FRAME_LIMIT, (InterpreterValue){ 0 }, "recursive call depth limit");
        options = interpreter_default_options();
        options.max_values = 16;
        ir_interpreter_test_run(tally, &program, 77, &argument, 1, &options, execution, INTERPRETER_VALUE_LIMIT, (InterpreterValue){ 0 }, "active frames share one value limit");
        options = interpreter_default_options();
        options.max_steps = 10;
        const InterpreterResult limited = ir_interpreter_test_run(tally, &program, 77, &argument, 1, &options, execution, INTERPRETER_STEP_LIMIT, (InterpreterValue){ 0 }, "nested calls share one instruction budget");
        ir_interpreter_test_expect(tally, limited.steps == 10, "nested instruction budget exact");
        ir_interpreter_test_run(tally, &program, 11, 0, 0, 0, execution, INTERPRETER_SYMBOL, (InterpreterValue){ 0 }, "unknown entry symbol");
        ir_interpreter_test_run(tally, &program, 10, 0, 0, 0, execution, INTERPRETER_INVALID, (InterpreterValue){ 0 }, "entry argument count checked");
        const uint8_t* saved_types = function.parameter_types;
        function.parameter_types = 0;
        ir_interpreter_test_run(tally, &program, 77, &argument, 1, 0, execution, INTERPRETER_INVALID, (InterpreterValue){ 0 }, "malformed indirect callee rejected before signature access");
        function.parameter_types = (uint8_t*)saved_types;
        caller.a[1] = 88;
        ir_interpreter_test_run(tally, &program, 77, &argument, 1, 0, execution, INTERPRETER_SYMBOL, (InterpreterValue){ 0 }, "unresolved symbol address rejected");
        caller.a[1] = 10;
        ir_interpreter_test_run(tally, &program, 77, &argument, 1, 0, execution, INTERPRETER_OK, argument, "successful execution after fault unwinds all frames");
    }
    arena_pop_to(memory, mark);
}

static uint64_t ir_interpreter_test_native_callback_spy(uint64_t value, uint64_t* calls)
{
    *calls += 1;
    return value;
}

static void ir_interpreter_test_native_callbacks(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const uint64_t mark = memory->length;
    IrFunction caller = { 0 };
    IrFunction callback = { 0 };
    const IrSizes sizes = {
        .instruction_count = 5,
        .block_count = 1,
        .extra_count = 2,
        .call_count = 1,
        .call_type_count = 2,
    };
    const IrSizes callback_sizes = { .instruction_count = 1, .block_count = 1 };
    const bool created = ir_create(memory, &sizes, &caller) == IR_OK && ir_create(memory, &callback_sizes, &callback) == IR_OK;
    ir_interpreter_test_expect(tally, created, "native callback fixture allocation");
    if (created)
    {
        caller.result_type = IR_I64;
        caller.block_offsets[1] = 5;
        caller.extra[0] = 1;
        caller.extra[1] = 2;
        caller.call_types[0] = IR_PTR;
        caller.call_types[1] = IR_PTR;
        caller.calls[0] = (IrCall){ .argument_count = 2, .parameter_count = 2, .result_type = IR_I64 };
        ir_interpreter_test_instruction(&caller, 0, IR_SYMBOL_ADDR, IR_PTR, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&caller, 1, IR_SYMBOL_ADDR, IR_PTR, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&caller, 2, IR_SYMBOL_ADDR, IR_PTR, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&caller, 3, IR_CALL, IR_I64, 3, 0, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&caller, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        callback.block_offsets[1] = 1;
        callback.result_type = IR_VOID;
        ir_interpreter_test_instruction(&callback, 0, IR_RET, IR_VOID, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrInterpreterFunction functions[] = {
            { .symbol = 1, .function = &caller },
            { .symbol = 2, .function = &callback },
            { .symbol = 5, .function = &callback },
        };
        uint64_t calls = 0;
        const InterpreterNativeBinding native = { .symbol = 3, .address = (void*)ir_interpreter_test_native_callback_spy };
        const InterpreterBinding binding = { .symbol = 4, .bytes = (uint8_t*)&calls, .size = sizeof(calls), .writable = true };
        const IrInterpreterProgram program = {
            .functions = functions,
            .function_count = BUSTER_ARRAY_LENGTH(functions),
            .bindings = &binding,
            .binding_count = 1,
            .natives = &native,
            .native_count = 1,
        };
        const SymbolId symbols[] = { 2, 5, 4, 3 };
        for (uint32_t indirect = 0; indirect < 2; indirect += 1)
        {
            caller.op[3] = indirect != 0 ? IR_CALL_INDIRECT : IR_CALL;
            caller.a[3] = indirect != 0 ? 0 : 3;
            for (uint32_t a = 0; a < BUSTER_ARRAY_LENGTH(symbols); a += 1)
            {
                caller.a[1] = symbols[a];
                calls = 0;
                const bool refused = a < 2;
                const uint64_t expected = a == 2 ? (uintptr_t)&calls : (uintptr_t)native.address;
                ir_interpreter_test_run(tally, &program, 1, 0, 0, 0, execution, refused ? INTERPRETER_NATIVE : INTERPRETER_OK,
                                        (InterpreterValue){ .low = expected }, "IR native scalar callback tokens and aliases are refused, ordinary data and native pointers accepted");
                ir_interpreter_test_expect(tally, calls == (uint64_t)!refused, "IR callback refusal precedes host entry");
            }
        }
    }
    arena_pop_to(memory, mark);
}

// The static chain plus a narrow argument's 32 bits as its caller extended them (#1411's review): r10 plus edi
// sign-extended, which reads a byte's -3 as -3 where the caller sign-extended it (0xfffffffd) and 253 where it
// zero-extended it (0x000000fd).
static __attribute__((naked, noinline)) int64_t ir_interpreter_test_chain_extended(signed char value __attribute__((unused)))
{
    __asm__("movslq %edi, %rax\n\taddq %r10, %rax\n\tret\n");
}

static __attribute__((noinline)) int64_t ir_interpreter_test_signed_native(signed char value)
{
    return (int64_t)value * 3;
}

static void ir_interpreter_test_memory(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const uint64_t mark = memory->length;
    const IrType types[] = { IR_I128, IR_F80 };
    const InterpreterValue payloads[] = {
        { .low = 0x0123456789abcdefull, .high = 0xfedcba9876543210ull },
        { .low = 0xc000000000000123ull, .high = 0x7fff },
    };
    for (uint32_t t = 0; t < 2; t += 1)
    {
        IrFunction function = { 0 };
        const IrSizes sizes = {
            .instruction_count = 6,
            .block_count = 1,
            .constant_count = 1,
            .address_count = 1,
        };
        const bool created = ir_create(memory, &sizes, &function) == IR_OK;
        ir_interpreter_test_expect(tally, created, "wide memory fixture allocation");
        if (created)
        {
            const IrType type = types[t];
            const uint32_t bytes = (ir_type_bits[type] + 7) / 8;
            uint8_t data[18];
            memset(data, 0xcc, sizeof(data));
            function.result_type = (uint8_t)type;
            function.block_offsets[1] = 6;
            function.constants[0] = (IrConstant){ .low = payloads[t].low, .high = payloads[t].high };
            function.addresses[0] = (IrAddress){ .offset = 1, .scale = 1 };
            ir_interpreter_test_instruction(&function, 0, IR_SYMBOL_ADDR, IR_PTR, 99, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&function, 1, IR_ADDRESS, IR_PTR, 0, BUSTER_IR_NONE, 0);
            ir_interpreter_test_instruction(&function, 2, IR_CONST, type, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&function, 3, IR_STORE, IR_VOID, 1, 2, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&function, 4, IR_LOAD, type, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&function, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
            const IrInterpreterFunction code = { .symbol = 71, .function = &function };
            InterpreterBinding binding = { .symbol = 99, .bytes = data, .size = bytes + 2, .writable = true };
            const IrInterpreterProgram program = { .functions = &code, .function_count = 1, .bindings = &binding, .binding_count = 1 };
            ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_OK, payloads[t], "unaligned wide load/store preserves exact payload");
            ir_interpreter_test_expect(tally, data[0] == 0xcc && data[bytes + 1] == 0xcc && memcmp(data + 1, &payloads[t], bytes) == 0, "wide memory transfers preserve surrounding bytes");
            function.addresses[0].offset = 3;
            ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_MEMORY, (InterpreterValue){ 0 }, "out-of-bounds wide store rejected");
            function.addresses[0].offset = 1;
            binding.writable = false;
            ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_MEMORY, (InterpreterValue){ 0 }, "read-only global store rejected");
        }
        arena_pop_to(memory, mark);
    }
    IrFunction local = { 0 };
    const IrSizes local_sizes = {
        .instruction_count = 3,
        .block_count = 1,
        .slot_count = 1,
    };
    if (ir_create(memory, &local_sizes, &local) == IR_OK)
    {
        local.result_type = IR_I64;
        local.block_offsets[1] = 3;
        local.slots[0] = (IrSlot){ .size = 8, .alignment = 8, .type = IR_I64 };
        ir_interpreter_test_instruction(&local, 0, IR_STACK_ADDR, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&local, 1, IR_LOAD, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&local, 2, IR_RET, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrInterpreterFunction code = { .symbol = 71, .function = &local };
        const IrInterpreterProgram program = { .functions = &code, .function_count = 1 };
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_UNDEFINED, (InterpreterValue){ 0 }, "uninitialized stack bytes diagnosed");
        InterpreterOptions options = interpreter_default_options();
        options.check_undefined = false;
        ir_interpreter_test_run(tally, &program, 71, 0, 0, &options, execution, INTERPRETER_OK, (InterpreterValue){ 0 }, "optional uninitialized-memory check can be disabled");
        options = interpreter_default_options();
        options.max_locals = 0;
        ir_interpreter_test_run(tally, &program, 71, 0, 0, &options, execution, INTERPRETER_RESOURCE, (InterpreterValue){ 0 }, "local slot limit enforced");
        Arena tiny = arena_reserve(32);
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, &tiny, INTERPRETER_RESOURCE, (InterpreterValue){ 0 }, "tiny execution arena reports resource failure");
        arena_release(&tiny);
    }
    else
    {
        ir_interpreter_test_expect(tally, false, "uninitialized-memory fixture allocation");
    }
    arena_pop_to(memory, mark);
    // A load or store whose address is its frame's slot's stack_addr, which an unchecked run makes without searching
    // the registered memories (ir_interpreter_decode's BUSTER_IR_INTERPRETER_STEP_SLOT): one that fits the slot reads
    // what was stored, one wider than the slot is refused as the search refuses it, checked or not (#2758).
    for (uint32_t wide = 0; wide < 3; wide += 1)
    {
        IrFunction slot = { 0 };
        const IrSizes slot_sizes = {
            .instruction_count = 5,
            .block_count = 1,
            .constant_count = 1,
            .slot_count = 1,
        };
        if (ir_create(memory, &slot_sizes, &slot) == IR_OK)
        {
            const IrType stored = wide == 2 ? IR_I64 : IR_I32;
            const IrType loaded = wide == 1 ? IR_I64 : IR_I32;
            slot.result_type = loaded;
            slot.block_offsets[1] = 5;
            slot.constants[0] = (IrConstant){ .low = 0x12345678 };
            slot.slots[0] = (IrSlot){ .size = 4, .alignment = 4, .type = IR_I32 };
            ir_interpreter_test_instruction(&slot, 0, IR_STACK_ADDR, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&slot, 1, IR_CONST, stored, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&slot, 2, IR_STORE, IR_VOID, 0, 1, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&slot, 3, IR_LOAD, loaded, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&slot, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
            const IrInterpreterFunction code = { .symbol = 71, .function = &slot };
            const IrInterpreterProgram program = { .functions = &code, .function_count = 1 };
            const InterpreterStatus expected = wide == 0 ? INTERPRETER_OK : INTERPRETER_MEMORY;
            const InterpreterValue value = { .low = wide == 0 ? 0x12345678 : 0 };
            for (uint32_t checked = 0; checked < 2; checked += 1)
            {
                InterpreterOptions options = interpreter_default_options();
                options.check_undefined = checked != 0;
                ir_interpreter_test_run(tally, &program, 71, 0, 0, &options, execution, expected, value,
                                        wide == 0 ? "a slot's own load reads its store" : wide == 1 ? "a load wider than its slot is refused" : "a store wider than its slot is refused");
            }
        }
        else
        {
            ir_interpreter_test_expect(tally, false, "slot access fixture allocation");
        }
        arena_pop_to(memory, mark);
    }
    IrFunction callee = { 0 };
    IrFunction caller = { 0 };
    const IrSizes callee_sizes = { .instruction_count = 2, .block_count = 1, .slot_count = 1 };
    const IrSizes caller_sizes = { .instruction_count = 3, .block_count = 1, .call_count = 1 };
    if (ir_create(memory, &callee_sizes, &callee) == IR_OK && ir_create(memory, &caller_sizes, &caller) == IR_OK)
    {
        callee.result_type = IR_PTR;
        callee.block_offsets[1] = 2;
        callee.slots[0] = (IrSlot){ .size = 8, .alignment = 8, .type = IR_I64 };
        ir_interpreter_test_instruction(&callee, 0, IR_STACK_ADDR, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&callee, 1, IR_RET, IR_VOID, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        caller.result_type = IR_I64;
        caller.block_offsets[1] = 3;
        caller.calls[0].result_type = IR_PTR;
        ir_interpreter_test_instruction(&caller, 0, IR_CALL, IR_PTR, 10, 0, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&caller, 1, IR_LOAD, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&caller, 2, IR_RET, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrInterpreterFunction code[] = {
            { .symbol = 10, .function = &callee },
            { .symbol = 71, .function = &caller },
        };
        const IrInterpreterProgram program = { .functions = code, .function_count = 2 };
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_MEMORY, (InterpreterValue){ 0 }, "returned local pointer expires with its frame");
    }
    else
    {
        ir_interpreter_test_expect(tally, false, "dangling-pointer fixture allocation");
    }
    arena_pop_to(memory, mark);
    IrFunction native = { 0 };
    const IrSizes native_sizes = {
        .instruction_count = 3,
        .block_count = 1,
        .constant_count = 1,
        .call_count = 1,
        .call_type_count = 1,
        .extra_count = 1,
    };
    if (ir_create(memory, &native_sizes, &native) == IR_OK)
    {
        native.result_type = IR_I64;
        native.block_offsets[1] = 3;
        native.constants[0].low = 255;
        native.call_types[0] = IR_I8;
        native.calls[0] = (IrCall){ .argument_count = 1, .parameter_count = 1, .result_type = IR_I64 };
        ir_interpreter_test_instruction(&native, 0, IR_CONST, IR_I8, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&native, 1, IR_CALL, IR_I64, 88, 0, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&native, 2, IR_RET, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrInterpreterFunction code = { .symbol = 71, .function = &native };
        const InterpreterNativeBinding binding = { .symbol = 88, .address = (void*)ir_interpreter_test_signed_native };
        IrInterpreterProgram program = { .functions = &code, .function_count = 1, .natives = &binding, .native_count = 1 };
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_NATIVE, (InterpreterValue){ 0 }, "signless narrow IR native argument requires explicit ABI extension");
        const uint8_t extensions[] = { 1 };
        const uint8_t* extension_slices[] = { extensions };
        program.native_extensions = extension_slices;
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = UINT64_MAX - 2 }, "explicit native signed-byte extension follows prototype");
    }
    else
    {
        ir_interpreter_test_expect(tally, false, "native narrow-argument fixture allocation");
    }
    arena_pop_to(memory, mark);
    // A static chain beside a signless i8 argument (#148, #1411's review): the call's records, the chain's in r10 and the
    // byte's in rdi with its extension flag, which the interpreter keeps past the chain's (ir_interpreter_unchained), so
    // that the bridge extends the byte as the flag says, with no extensions of the native's: 40 + -3 sign-extended, and
    // 40 + 253 zero-extended.
    IrFunction chained = { 0 };
    const IrSizes chained_sizes = {
        .instruction_count = 4,
        .block_count = 1,
        .constant_count = 2,
        .call_count = 1,
        .call_type_count = 2,
        .extra_count = 2,
        .abi_call_count = 1,
        .passed_count = 2,
    };
    for (uint32_t flag = 0; flag < 2; flag += 1)
    {
        if (ir_create(memory, &chained_sizes, &chained) == IR_OK)
        {
            chained.result_type = IR_I64;
            chained.block_offsets[1] = 4;
            chained.constants[0].low = 40;
            chained.constants[1].low = 0xfd;
            chained.call_types[0] = IR_I64;
            chained.call_types[1] = IR_I8;
            chained.extra[0] = 0;
            chained.extra[1] = 1;
            chained.passed[0] = (IrPassed){ .location = { .registers = { BUSTER_ABI_R10, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS } };
            chained.passed[1] = (IrPassed){ .location = { .registers = { BUSTER_ABI_RDI, BUSTER_ABI_REGISTER_NONE }, .kind = BUSTER_ABI_LOCATION_REGISTERS,
                                                          .flags = flag == 0 ? BUSTER_ABI_FLAG_SIGN : BUSTER_ABI_FLAG_ZERO } };
            chained.abi_calls[0] = (IrAbiCall){ .call = { .integer_registers = 1, .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2,
                                                          .result = { .kind = BUSTER_ABI_RESULT_REGISTERS, .registers = { BUSTER_ABI_RAX, BUSTER_ABI_REGISTER_NONE } } },
                                                .passed = 0 };
            chained.calls[0] = (IrCall){ .argument_count = 2, .parameter_count = 2, .result_type = IR_I64, .abi = 1 };
            ir_interpreter_test_instruction(&chained, 0, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&chained, 1, IR_CONST, IR_I8, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&chained, 2, IR_CALL, IR_I64, 88, 0, BUSTER_IR_NONE);
            ir_interpreter_test_instruction(&chained, 3, IR_RET, IR_VOID, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
            const IrInterpreterFunction code = { .symbol = 71, .function = &chained };
            const InterpreterNativeBinding binding = { .symbol = 88, .address = (void*)ir_interpreter_test_chain_extended };
            const IrInterpreterProgram program = { .functions = &code, .function_count = 1, .natives = &binding, .native_count = 1 };
            ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = flag == 0 ? 37 : 293 },
                                    flag == 0 ? "a chained native call's signed byte extended by its record's flag" : "a chained native call's byte zero-extended by its record's flag");
        }
        else
        {
            ir_interpreter_test_expect(tally, false, "chained narrow-argument fixture allocation");
        }
        arena_pop_to(memory, mark);
    }
}

// #1059's atomic read/modify/writes, rmw, as one thread runs them: an addition and an exchange of an i32 in a slot return
// its old values and leave the sum and the operand, compare-exchanges the desired value where the old one is the expected
// one alone (an undefined desired value a use either way), and the object is checked as a load's and a store's: its
// undefined bytes reported (or not, when the check is off), and an address misaligned for the access's declared alignment
// refused.
static void ir_interpreter_test_atomic_rmw(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const uint64_t mark = memory->length;
    IrFunction function = { 0 };
    const IrSizes sizes = {
        .instruction_count = 10,
        .block_count = 1,
        .constant_count = 2,
        .slot_count = 1,
        .address_count = 1,
    };
    if (ir_create(memory, &sizes, &function) == IR_OK)
    {
        // x = 5; a = rmw x add 3 (5, x 8); b = rmw x xchg 5 (8, x 5); a + b + x.
        function.result_type = IR_I32;
        function.block_offsets[1] = 10;
        function.slots[0] = (IrSlot){ .size = 8, .alignment = 8, .type = IR_I64 };
        function.constants[0].low = 5;
        function.constants[1].low = 3;
        function.addresses[0] = (IrAddress){ .offset = 1, .scale = 1 };
        ir_interpreter_test_instruction(&function, 0, IR_STACK_ADDR, IR_PTR, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 1, IR_CONST, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 2, IR_STORE, IR_VOID, 0, 1, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 3, IR_CONST, IR_I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 4, IR_ATOMIC_RMW, IR_I32, 0, 3, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 5, IR_ATOMIC_RMW, IR_I32, 0, 1, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 6, IR_ADD, IR_I32, 4, 5, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 7, IR_LOAD, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 8, IR_ADD, IR_I32, 6, 7, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 9, IR_RET, IR_VOID, 8, BUSTER_IR_NONE, BUSTER_IR_NONE);
        for (uint32_t i = 2; i < 8; i += 1)
        {
            function.alignment_log2[i] = i == 2 || i == 4 || i == 5 || i == 7 ? 2 : 0;
        }
        function.flags[4] = BUSTER_IR_ATOMIC | BUSTER_IR_FENCE_SEQ_CST << BUSTER_IR_ORDER_SHIFT | BUSTER_IR_RMW_ADD;
        function.flags[5] = BUSTER_IR_ATOMIC | BUSTER_IR_RMW_EXCHANGE;
        const IrInterpreterFunction code = { .symbol = 71, .function = &function };
        const IrInterpreterProgram program = { .functions = &code, .function_count = 1 };
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = 18 },
                                "atomic addition and exchange return old values and leave the sum and the operand");
        // A store's hardware xchg does not add an old-value read to its IR semantics, even with all memory checks on.
        function.flags[2] = BUSTER_IR_ATOMIC | BUSTER_IR_FENCE_SEQ_CST << BUSTER_IR_ORDER_SHIFT;
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = 18 },
                                "a seq_cst store initializes undefined bytes with memory checks enabled");
        function.flags[2] = 0;
        // a = cas x, 5, 3 (5, x 3); b = cas x, 5, 5 (3, x 3): a + b + x, 13 had the second stored and 15 had the first
        // not.
        ir_interpreter_test_instruction(&function, 4, IR_ATOMIC_RMW, IR_I32, 0, 1, 3);
        ir_interpreter_test_instruction(&function, 5, IR_ATOMIC_RMW, IR_I32, 0, 1, 1);
        function.flags[4] = BUSTER_IR_ATOMIC | BUSTER_IR_FENCE_SEQ_CST << BUSTER_IR_ORDER_SHIFT | BUSTER_IR_RMW_COMPARE;
        function.flags[5] = BUSTER_IR_ATOMIC | BUSTER_IR_RMW_COMPARE;
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = 11 },
                                "atomic compare-exchanges return old values and store the desired one where the old one is the expected one alone");
        // A desired value undefined: diagnosed as a use, as the compare-exchange reads it whether or not it stores it.
        ir_interpreter_test_instruction(&function, 3, IR_UNDEF, IR_I32, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 4, IR_ATOMIC_RMW, IR_I32, 0, 1, 1);
        ir_interpreter_test_instruction(&function, 5, IR_ATOMIC_RMW, IR_I32, 0, 1, 3);
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_UNDEFINED, (InterpreterValue){ 0 },
                                "an atomic compare-exchange of an undefined desired value diagnosed");
        ir_interpreter_test_instruction(&function, 3, IR_CONST, IR_I32, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 4, IR_ATOMIC_RMW, IR_I32, 0, 3, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 5, IR_ATOMIC_RMW, IR_I32, 0, 1, BUSTER_IR_NONE);
        function.flags[4] = BUSTER_IR_ATOMIC | BUSTER_IR_FENCE_SEQ_CST << BUSTER_IR_ORDER_SHIFT | BUSTER_IR_RMW_ADD;
        function.flags[5] = BUSTER_IR_ATOMIC | BUSTER_IR_RMW_EXCHANGE;
        // Its store a constant's in place: the read/modify/writes read undefined bytes.
        ir_interpreter_test_instruction(&function, 2, IR_CONST, IR_I32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        function.alignment_log2[2] = 0;
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_UNDEFINED, (InterpreterValue){ 0 },
                                "an atomic read/modify/write of undefined bytes diagnosed");
        InterpreterOptions options = interpreter_default_options();
        options.check_undefined = false;
        const InterpreterResult unchecked = ir_interpret(&program, 71, 0, 0, &options, execution);
        ir_interpreter_test_expect(tally, unchecked.status == INTERPRETER_OK, "an atomic read/modify/write's undefined-byte check can be disabled");
        // The read/modify/writes at the slot's address plus one, inside it, claiming align=4: refused.
        ir_interpreter_test_instruction(&function, 2, IR_STORE, IR_VOID, 0, 1, BUSTER_IR_NONE);
        function.alignment_log2[2] = 2;
        ir_interpreter_test_instruction(&function, 3, IR_ADDRESS, IR_PTR, 0, BUSTER_IR_NONE, 0);
        ir_interpreter_test_instruction(&function, 4, IR_ATOMIC_RMW, IR_I32, 3, 1, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 5, IR_ATOMIC_RMW, IR_I32, 3, 1, BUSTER_IR_NONE);
        ir_interpreter_test_run(tally, &program, 71, 0, 0, 0, execution, INTERPRETER_MEMORY, (InterpreterValue){ 0 },
                                "a misaligned atomic read/modify/write rejected");
    }
    else
    {
        ir_interpreter_test_expect(tally, false, "atomic read/modify/write fixture allocation");
    }
    arena_pop_to(memory, mark);
}

static void ir_interpreter_test_mappings(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const uint64_t mark = memory->length;
    IrFunction function = { 0 };
    const IrSizes sizes = {
        .instruction_count = 2,
        .block_count = 1,
        .constant_count = 1,
    };
    const bool created = ir_create(memory, &sizes, &function) == IR_OK;
    ir_interpreter_test_expect(tally, created, "symbol mapping fixture allocation");
    if (created)
    {
        function.result_type = IR_I64;
        function.constants[0].low = 7;
        function.block_offsets[1] = 2;
        ir_interpreter_test_instruction(&function, 0, IR_CONST, IR_I64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 1, IR_RET, IR_VOID, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        IrInterpreterFunction code[] = {
            { .symbol = 10, .function = &function },
            { .symbol = 20, .function = &function },
        };
        uint8_t bytes = 0;
        InterpreterBinding data[] = {
            { .symbol = 30, .bytes = &bytes, .size = 1, .writable = true },
            { .symbol = 40, .bytes = &bytes, .size = 1, .writable = true },
        };
        InterpreterNativeBinding native[] = {
            { .symbol = 50, .address = (void*)ir_interpreter_test_signed_native },
            { .symbol = 60, .address = (void*)ir_interpreter_test_signed_native },
        };
        const IrInterpreterProgram program = {
            .functions = code,
            .function_count = 2,
            .bindings = data,
            .binding_count = 2,
            .natives = native,
            .native_count = 2,
        };
        ir_interpreter_test_run(tally, &program, 10, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = 7 }, "distinct symbols may alias function/data/native addresses");
        const SymbolId duplicate_functions[] = { 0, UINT32_MAX, 20 };
        for (uint32_t i = 0; i < sizeof(duplicate_functions) / sizeof(duplicate_functions[0]); i += 1)
        {
            code[0].symbol = duplicate_functions[i];
            ir_interpreter_test_run(tally, &program, 10, 0, 0, 0, execution, INTERPRETER_INVALID, (InterpreterValue){ 0 }, "reserved or duplicate function identity rejected");
        }
        code[0].symbol = 10;
        const SymbolId duplicate_data[] = { 0, UINT32_MAX, 10, 40 };
        for (uint32_t i = 0; i < sizeof(duplicate_data) / sizeof(duplicate_data[0]); i += 1)
        {
            data[0].symbol = duplicate_data[i];
            ir_interpreter_test_run(tally, &program, 10, 0, 0, 0, execution, INTERPRETER_INVALID, (InterpreterValue){ 0 }, "reserved or colliding data identity rejected");
        }
        data[0].symbol = 30;
        const SymbolId duplicate_native[] = { 0, UINT32_MAX, 10, 30, 60 };
        for (uint32_t i = 0; i < sizeof(duplicate_native) / sizeof(duplicate_native[0]); i += 1)
        {
            native[0].symbol = duplicate_native[i];
            ir_interpreter_test_run(tally, &program, 10, 0, 0, 0, execution, INTERPRETER_INVALID, (InterpreterValue){ 0 }, "reserved or colliding native identity rejected");
        }
        native[0].symbol = 50;
        ir_interpreter_test_run(tally, &program, 20, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = 7 }, "valid alias mapping remains usable after rejected mappings");
        ir_interpreter_test_run(tally, &program, 0, 0, 0, 0, execution, INTERPRETER_SYMBOL, (InterpreterValue){ 0 }, "reserved zero entry never resolves");
        ir_interpreter_test_run(tally, &program, UINT32_MAX, 0, 0, 0, execution, INTERPRETER_SYMBOL, (InterpreterValue){ 0 }, "sentinel entry never resolves");
    }
    arena_pop_to(memory, mark);
}

// A run's symbols (IrInterpreterSymbol, #2758) where two data symbols share an entry: their addresses read in turn, each
// filling the entry the other held, give each one's bytes, and a symbol of that entry that names nothing stays
// INTERPRETER_SYMBOL after the entry held a symbol that names something.
static void ir_interpreter_test_symbols(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const uint64_t mark = memory->length;
    const SymbolId first = 30;
    const uint32_t entry = ir_interpreter_symbol_entry(first);
    SymbolId second = first + 1;
    while (ir_interpreter_symbol_entry(second) != entry)
    {
        second += 1;
    }
    SymbolId third = second + 1;
    while (ir_interpreter_symbol_entry(third) != entry)
    {
        third += 1;
    }
    IrFunction function = { 0 };
    const IrSizes sizes = {
        .instruction_count = 10,
        .block_count = 1,
    };
    const bool created = ir_create(memory, &sizes, &function) == IR_OK;
    ir_interpreter_test_expect(tally, created, "shared symbol entry fixture allocation");
    if (created)
    {
        function.result_type = IR_I64;
        function.block_offsets[1] = 10;
        ir_interpreter_test_instruction(&function, 0, IR_SYMBOL_ADDR, IR_PTR, first, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 1, IR_LOAD, IR_I8, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 2, IR_SYMBOL_ADDR, IR_PTR, second, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 3, IR_LOAD, IR_I8, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 4, IR_SYMBOL_ADDR, IR_PTR, first, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 5, IR_LOAD, IR_I8, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 6, IR_ADD, IR_I8, 1, 3, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 7, IR_MUL, IR_I8, 6, 5, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 8, IR_ZEXT, IR_I64, 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_interpreter_test_instruction(&function, 9, IR_RET, IR_VOID, 8, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const IrInterpreterFunction code[] = {
            { .symbol = 10, .function = &function },
        };
        uint8_t bytes[2] = { 3, 5 };
        const InterpreterBinding data[] = {
            { .symbol = first, .bytes = &bytes[0], .size = 1, .writable = false },
            { .symbol = second, .bytes = &bytes[1], .size = 1, .writable = false },
        };
        const IrInterpreterProgram program = {
            .functions = code,
            .function_count = 1,
            .bindings = data,
            .binding_count = 2,
        };
        ir_interpreter_test_run(tally, &program, 10, 0, 0, 0, execution, INTERPRETER_OK, (InterpreterValue){ .low = (3 + 5) * 3 }, "symbols sharing a run's entry each give their own address");
        // The third symbol, which names nothing, at the second's place: the entry the first holds then answers for none.
        function.a[2] = third;
        ir_interpreter_test_run(tally, &program, 10, 0, 0, 0, execution, INTERPRETER_SYMBOL, (InterpreterValue){ 0 }, "a symbol naming nothing stays unresolved in a shared entry");
    }
    arena_pop_to(memory, mark);
}

static bool ir_interpreter_test_roundtrip(const IrFunction* original, Arena* source_memory, Arena* output, Arena* scratch, IrFunction* parsed)
{
    FILE* first = tmpfile();
    FILE* second = tmpfile();
    bool ok = first != 0 && second != 0;
    long bytes = -1;
    if (ok)
    {
        ok = ir_print(original, scratch, first) == IR_OK && fflush(first) == 0;
        bytes = ok ? ftell(first) : -1;
        ok = bytes > 0 && fseek(first, 0, SEEK_SET) == 0;
    }
    if (ok)
    {
        uint8_t* text = arena_push(source_memory, (uint64_t)bytes, 1);
        ok = text != 0 && fread(text, 1, (size_t)bytes, first) == (size_t)bytes;
        if (ok)
        {
            const String8 source = { .pointer = (char*)text, .length = (uint64_t)bytes };
            const IrParseResult read = ir_parse(source, output, scratch, parsed);
            ok = read.error == IR_PARSE_OK && read.consumed == (uint64_t)bytes;
        }
        if (ok)
        {
            ok = ir_print(parsed, scratch, second) == IR_OK && fflush(second) == 0 && fseek(second, 0, SEEK_SET) == 0;
            for (long b = 0; ok && b < bytes; b += 1)
            {
                ok = fgetc(second) == text[b];
            }
            ok = ok && fgetc(second) == EOF && ferror(second) == 0;
        }
    }
    if (first != 0)
    {
        fclose(first);
    }
    if (second != 0)
    {
        fclose(second);
    }
    return ok;
}

static void ir_interpreter_test_generated(IrInterpreterTestTally* tally, uint64_t seed, uint32_t count)
{
    Arena input = arena_reserve(1ull << 30);
    Arena output = arena_reserve(1ull << 30);
    Arena parsed_output = arena_reserve(1ull << 30);
    Arena scratch = arena_reserve(1ull << 30);
    Arena execution = arena_reserve(1ull << 30);
    Tier0Tables tables = { 0 };
    const bool ready = input.base != 0 && output.base != 0 && parsed_output.base != 0 && scratch.base != 0 && execution.base != 0 && tier0_tables_open(&tables);
    ir_interpreter_test_expect(tally, ready, "generated-program arenas and ABI tables");
    for (uint32_t p = 0; ready && p < count; p += 1)
    {
        const uint64_t program_seed = seed + p;
        Tier0Program* generated = BUSTER_ARENA_PUSH_ARRAY(&input, Tier0Program, 1);
        Tier0Functions* sources = BUSTER_ARENA_PUSH_ARRAY(&input, Tier0Functions, 1);
        IrFunction* functions = BUSTER_ARENA_PUSH_ARRAY(&input, IrFunction, BUSTER_TIER0_GENERATE_MAX_FUNCTIONS);
        IrFunction* parsed_functions = BUSTER_ARENA_PUSH_ARRAY(&input, IrFunction, BUSTER_TIER0_GENERATE_MAX_FUNCTIONS);
        IrInterpreterFunction* code = BUSTER_ARENA_PUSH_ARRAY(&input, IrInterpreterFunction, BUSTER_TIER0_GENERATE_MAX_FUNCTIONS);
        IrInterpreterFunction* parsed_code = BUSTER_ARENA_PUSH_ARRAY(&input, IrInterpreterFunction, BUSTER_TIER0_GENERATE_MAX_FUNCTIONS);
        InterpreterBinding* data_bindings = BUSTER_ARENA_PUSH_ARRAY(&input, InterpreterBinding, BUSTER_TIER0_GENERATE_MAX_GLOBALS);
        const uint64_t global_capacity = BUSTER_TIER0_GENERATE_MAX_GLOBALS * BUSTER_TIER0_GENERATE_ARRAY_ELEMENTS * 8 + 64;
        uint8_t* globals = BUSTER_ARENA_PUSH_ARRAY(&input, uint8_t, global_capacity);
        uint8_t* expected_globals = BUSTER_ARENA_PUSH_ARRAY(&input, uint8_t, global_capacity);
        const Tier0ProgramOptions options = {
            .functions = 8,
            .statements = 40,
            .expression_nodes = 30,
            .calls = true,
            .loops = true,
            .floating = false,
            .pointers = true,
            .defined = true,
        };
        bool ok = generated != 0 && sources != 0 && functions != 0 && parsed_functions != 0 && code != 0 && parsed_code != 0 && data_bindings != 0 && globals != 0 && expected_globals != 0;
        ok = ok && tier0_generate_program(generated, &input, program_seed, options, "ir_interpreter_") && tier0_program_functions(generated, &tables, &input, sources);
        ir_interpreter_test_expect(tally, ok, "generated typed workload construction");
        for (uint32_t f = 0; ok && f < sources->count; f += 1)
        {
            const IrType result_type = (IrType)ir_typed_types[generated->functions[f].result_class];
            const IrCheck lowered = ir_lower_typed(&sources->functions[f], result_type, generated->global_count + generated->function_count + 1, &output, &scratch, &functions[f]);
            ok = lowered.error == IR_OK;
            code[f] = (IrInterpreterFunction){ .symbol = generated->global_count + f + 1, .function = &functions[f] };
            ok = ok && ir_interpreter_test_roundtrip(&functions[f], &input, &parsed_output, &scratch, &parsed_functions[f]);
            parsed_code[f] = (IrInterpreterFunction){ .symbol = code[f].symbol, .function = &parsed_functions[f] };
        }
        ir_interpreter_test_expect(tally, ok, "generated IR print/parse/print preserves canonical text");
        if (ok)
        {
            const Tier0TestData layout = tier0_test_layout(generated);
            for (uint32_t g = 0; g < generated->global_count; g += 1)
            {
                const uint64_t size = (uint64_t)generated->global_elements[g] * tier0_class_bytes(generated->global_classes[g]);
                data_bindings[g] = (InterpreterBinding){ .symbol = g + 1, .bytes = globals + layout.offsets[g], .size = size, .writable = true };
            }
            const IrInterpreterProgram program = { .functions = code, .function_count = sources->count, .bindings = data_bindings, .binding_count = generated->global_count };
            const IrInterpreterProgram parsed_program = { .functions = parsed_code, .function_count = sources->count, .bindings = data_bindings, .binding_count = generated->global_count };
            uint64_t inputs[BUSTER_TIER0_TEST_INPUTS][3];
            tier0_test_inputs(program_seed, inputs);
            for (uint32_t r = 0; r < BUSTER_TIER0_TEST_INPUTS; r += 1)
            {
                bool source_fault = false;
                tier0_test_initial(generated, &layout, globals);
                const uint64_t expected = tier0_test_interpret(generated, sources, &layout, globals, inputs[r], &source_fault);
                memcpy(expected_globals, globals, layout.size);
                tier0_test_initial(generated, &layout, globals);
                const InterpreterValue arguments[] = {
                    { .low = inputs[r][0] },
                    { .low = inputs[r][1] },
                    { .low = inputs[r][2] },
                };
                const InterpreterResult result = ir_interpreter_test_run(tally, &program, code[sources->count - 1].symbol, arguments, 3, 0, &execution, INTERPRETER_OK, (InterpreterValue){ .low = expected }, "generated IR agrees with independent typed-stream result");
                ir_interpreter_test_expect(tally, !source_fault && result.status == INTERPRETER_OK && memcmp(expected_globals, globals, layout.size) == 0, "generated IR agrees with independent global-memory effects");
                tier0_test_initial(generated, &layout, globals);
                ir_interpreter_test_run(tally, &parsed_program, code[sources->count - 1].symbol, arguments, 3, 0, &execution, INTERPRETER_OK, (InterpreterValue){ .low = expected }, "parsed generated IR agrees with typed-stream result");
                ir_interpreter_test_expect(tally, memcmp(expected_globals, globals, layout.size) == 0, "parsed generated IR preserves global-memory effects");
                if ((source_fault || result.status != INTERPRETER_OK || result.value.low != expected) && tally->failures < 20)
                {
                    fprintf(stderr, "  generated seed %" PRIu64 ", input %u\n", program_seed, r);
                }
            }
        }
        arena_pop_to(&input, 0);
        arena_pop_to(&output, 0);
        arena_pop_to(&parsed_output, 0);
    }
    tier0_tables_close(&tables);
    arena_release(&input);
    arena_release(&output);
    arena_release(&parsed_output);
    arena_release(&scratch);
    arena_release(&execution);
}

#include "buster/compiler/ir_interpreter_abi_test.c"
#include "buster/compiler/ir_interpreter_simd_test.c"

// Frozen frame extents around the defined column's eight-byte padding boundary. Verify the input in separate
// scratch first, so that exact-capacity failures below measure frame storage rather than verifier workspace.
static void ir_interpreter_test_frame_columns(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    typedef struct FrameCase FrameCase;
    struct FrameCase
    {
        uint32_t instructions;
        uint32_t phis;
        uint32_t parameters;
        uint32_t slots;
        uint32_t defined_offset;
        uint32_t arguments_offset;
        uint32_t slots_offset;
        uint32_t unchecked_bytes;
        uint32_t checked_bytes;
    };
    const FrameCase cases[] = {
        {
            .instructions = 1,
            .defined_offset = 32,
            .arguments_offset = 40,
            .slots_offset = 56,
            .unchecked_bytes = 64,
            .checked_bytes = 64,
        },
        {
            .instructions = 5,
            .phis = 1,
            .parameters = 1,
            .defined_offset = 112,
            .arguments_offset = 120,
            .slots_offset = 152,
            .unchecked_bytes = 160,
            .checked_bytes = 160,
        },
        {
            .instructions = 6,
            .phis = 1,
            .parameters = 2,
            .slots = 1,
            .defined_offset = 128,
            .arguments_offset = 136,
            .slots_offset = 184,
            .unchecked_bytes = 203,
            .checked_bytes = 206,
        },
        {
            .instructions = 6,
            .phis = 2,
            .parameters = 3,
            .slots = 2,
            .defined_offset = 144,
            .arguments_offset = 160,
            .slots_offset = 224,
            .unchecked_bytes = 273,
            .checked_bytes = 290,
        },
    };
    const uint8_t types[] = { IR_I8, IR_I64, IR_I128 };
    const InterpreterValue arguments[] = {
        { .low = UINT64_C(0xfedcba9876543280), .high = UINT64_MAX },
        { .low = UINT64_C(0x1122334455667788), .high = UINT64_MAX },
        { .low = UINT64_C(0x123456789abcdef0), .high = UINT64_C(0xfedcba9876543210) },
    };
    const InterpreterValue normalized[] = {
        { .low = 0x80 },
        { .low = UINT64_C(0x1122334455667788) },
        { .low = UINT64_C(0x123456789abcdef0), .high = UINT64_C(0xfedcba9876543210) },
    };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const FrameCase test = cases[c];
        const uint64_t mark = memory->length;
        const IrSizes sizes = {
            .instruction_count = test.instructions,
            .block_count = test.phis == 0 ? 1 : 2,
            .extra_count = 2 * test.phis,
            .parameter_count = test.parameters,
            .slot_count = test.slots,
        };
        IrFunction function = { 0 };
        const bool created = ir_create(memory, &sizes, &function) == IR_OK;
        ir_interpreter_test_expect(tally, created, "frame-column fixture allocation");
        if (created)
        {
            function.result_type = IR_VOID;
            for (uint32_t p = 0; p < test.parameters; p += 1)
            {
                function.parameter_types[p] = types[p];
            }
            for (uint32_t s = 0; s < test.slots; s += 1)
            {
                function.slots[s] = ir_interpreter_abi_slot(s == 0 ? 3 : 17, 0);
                function.slots[s].alignment = s == 0 ? 1 : 8;
            }
            for (uint32_t i = 0; i + 1 < test.instructions; i += 1)
            {
                ir_interpreter_test_instruction(&function, i, IR_UNDEF, IR_I64, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
            }
            if (test.phis != 0)
            {
                const uint32_t join = test.instructions - test.phis - 1;
                function.block_offsets[1] = join;
                ir_interpreter_test_instruction(&function, join - 1, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
                for (uint32_t p = 0; p < test.phis; p += 1)
                {
                    function.extra[2 * p] = 0;
                    function.extra[2 * p + 1] = 0;
                    ir_interpreter_test_instruction(&function, join + p, IR_PHI, IR_I64, 2 * p, 1, BUSTER_IR_NONE);
                }
            }
            function.block_offsets[function.block_count] = test.instructions;
            ir_interpreter_test_instruction(&function, test.instructions - 1, IR_RET, IR_VOID, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
            IrInterpreterLayout layout = { 0 };
            const IrCheck verified = ir_interpreter_verified(&function, &layout, execution);
            ir_interpreter_test_expect(tally, verified.error == IR_OK && layout.max_phis == test.phis, "frame-column fixture has the expected verified phi prefix");
            // The body doesn't use its parameters. A second immutable function can share its instructions while
            // taking no arguments; two different bindings of the original still need their own function indices.
            IrFunction alternate = function;
            alternate.parameter_count = 0;
            IrInterpreterLayout alternate_layout = { 0 };
            const IrCheck alternate_verified = ir_interpreter_verified(&alternate, &alternate_layout, execution);
            ir_interpreter_test_expect(tally, alternate_verified.error == IR_OK, "frame-column alternate function verifies");
            IrInterpreterLayout alias_layout = layout;
            const IrInterpreterFunction code[] = {
                { .symbol = 71, .function = &function },
                { .symbol = 72, .function = &function },
                { .symbol = 73, .function = &alternate },
            };
            const IrInterpreterProgram program = { .functions = code, .function_count = BUSTER_ARRAY_LENGTH(code) };
            _Alignas(64) uint8_t bytes[512];
            IrInterpreterFrame frame;
            frame.function = 0;
            InterpreterStackAllocation allocation = { 0 };
            InterpreterStackSave saved = { 0 };
            for (uint32_t checked = 0; verified.error == IR_OK && alternate_verified.error == IR_OK && checked < 2; checked += 1)
            {
                InterpreterOptions options = interpreter_default_options();
                options.check_undefined = checked != 0;
                for (uint32_t offset = 0; offset < 8; offset += 1)
                {
                    memset(bytes, 0xa5, sizeof(bytes));
                    uint8_t global[8] = { 0 };
                    InterpreterMemory memories[3];
                    InterpreterRuntime runtime = {
                        .memories = memories,
                        .memory_capacity = BUSTER_ARRAY_LENGTH(memories),
                        .check_memory = true,
                        .check_undefined = checked != 0,
                    };
                    const bool added = interpreter_memory_add(&runtime, global, sizeof(global), 0, false, 0);
                    ir_interpreter_test_expect(tally, added, "frame-column caller registration");
                    const uint64_t frame_mark = 8 + offset;
                    uint8_t* const begin = bytes + (offset == 0 ? 8 : 16);
                    const uint64_t end = (uint64_t)(begin - bytes) + (checked != 0 ? test.checked_bytes : test.unchecked_bytes);
                    Arena bounded = {
                        .base = bytes,
                        .capacity = end,
                        .length = frame_mark,
                    };
                    for (uint32_t repeat = 0; repeat < 2; repeat += 1)
                    {
                        const uint32_t destination = 17 + repeat;
                        IrInterpreterLayout* current_layout = repeat == 0 ? &layout : &alias_layout;
                        const InterpreterStatus status = ir_interpreter_frame(&frame, &program, repeat, arguments, test.parameters, 0, destination, 1, &options, 0, 0, &runtime, current_layout, &bounded);
                        ir_interpreter_test_expect(tally, status == INTERPRETER_OK && bounded.length == end && bounded.peak == end, "frame columns fit their exact frozen extent at every starting alignment");
                        if (status == INTERPRETER_OK)
                        {
                            ir_interpreter_test_expect(tally, frame.function == &function && frame.function_index == repeat && frame.destination == destination && frame.arena_mark == frame_mark && frame.instruction == 0 && frame.block == 0, "a repeated or aliased call resets its control fields and exact entry mark");
                            ir_interpreter_test_expect(tally, frame.dynamic.allocation == 0 && frame.dynamic.saved == 0 && frame.dynamic.position == 0 && frame.vector_indices == 0 && frame.vector_values == 0 && frame.vector_phis == 0, "a scalar call starts without its predecessor's dynamic stack or vector storage");
                            ir_interpreter_test_expect(tally, (uint8_t*)frame.values == begin && frame.defined == begin + test.defined_offset && (uint8_t*)frame.arguments == begin + test.arguments_offset && (uint8_t*)frame.slots == begin + test.slots_offset, "frame columns keep their independently recorded offsets");
                            ir_interpreter_test_expect(tally, frame.phi_values == frame.values + test.instructions + 1 && frame.phi_defined == frame.defined + test.instructions + 1 && frame.value_charge == test.instructions + test.parameters, "phi tails and value charge retain the instruction sentinel");
                            memset(frame.values, 0x3c, (uint64_t)(test.instructions + 1) * sizeof(*frame.values));
                            memset(frame.defined, 0x69, test.instructions + 1);
                            memset(frame.phi_values, 0x77, (uint64_t)test.phis * sizeof(*frame.phi_values));
                            memset(frame.phi_defined, 0x28, test.phis);
                            frame.slots[test.slots] = UINT64_C(0x1122334455667788);
                            bool independent = true;
                            for (uint32_t p = 0; p < test.parameters; p += 1)
                            {
                                independent = independent && frame.arguments[p].low == normalized[p].low && frame.arguments[p].high == normalized[p].high;
                            }
                            ir_interpreter_test_expect(tally, independent, "argument truncation and both i128 words survive writes to every other column");
                            ir_interpreter_test_expect(tally, frame.values[test.instructions].low == UINT64_C(0x3c3c3c3c3c3c3c3c) && frame.values[test.instructions].high == UINT64_C(0x3c3c3c3c3c3c3c3c) && frame.defined[test.instructions] == 0x69, "phi snapshots do not overlap live values or instruction definedness");
                            ir_interpreter_test_expect(tally, runtime.memory_count == 1 + test.slots, "frame columns leave each local with its own registration");
                            for (uint32_t s = 0; s < test.slots; s += 1)
                            {
                                const InterpreterMemory* local = &memories[s + 1];
                                const uint64_t address = frame.slots[s];
                                ir_interpreter_test_expect(tally, address == (uintptr_t)local->bytes && local->size == (s == 0 ? 3 : 17) && ((uintptr_t)local->bytes & (function.slots[s].alignment - 1)) == 0 && (local->defined != 0) == (checked != 0), "local payloads keep alignment, exact bounds and optional maps after the columns");
                                ir_interpreter_test_expect(tally, interpreter_memory_access(&runtime, address, 1, false) == (checked != 0 ? INTERPRETER_UNDEFINED : INTERPRETER_OK) && local->bytes[0] == 0, "reused local payload and definedness are cleared after frame columns");
                                const InterpreterStatus writable = interpreter_memory_access(&runtime, address, local->size, true);
                                ir_interpreter_test_expect(tally, writable == INTERPRETER_OK, "a frame's local remains writable");
                                memset(local->bytes, 0xfe, local->size);
                            }
                            // The next setup must replace call state and arguments when a repeated call uses the same arena address.
                            memset(frame.arguments, 0xfe, (uint64_t)test.parameters * sizeof(*frame.arguments));
                            frame.arena_mark = UINT64_MAX;
                            frame.instruction = UINT32_MAX;
                            frame.block = UINT32_MAX;
                            frame.destination = UINT32_MAX;
                            frame.function_index = UINT32_MAX;
                            frame.dynamic.allocation = &allocation;
                            frame.dynamic.saved = &saved;
                            frame.dynamic.position = UINT64_MAX;
                        }
                        bool guards = true;
                        for (uint32_t i = 0; i < sizeof(bytes); i += 1)
                        {
                            if (i < (uint64_t)(begin - bytes) || i >= end)
                            {
                                guards = guards && bytes[i] == 0xa5;
                            }
                        }
                        ir_interpreter_test_expect(tally, guards, "frame-column alignment padding and trailing canaries are untouched");
                        interpreter_memory_remove_owner(&runtime, 1);
                        arena_pop_to(&bounded, frame_mark);
                        ir_interpreter_test_expect(tally, runtime.memory_count == 1 && memories[0].bytes == global && bounded.length == frame_mark, "frame return retains its caller's memory and arena mark");
                    }
                    if (offset == 0)
                    {
                        // Fail a different function before it can acquire its columns, then retry it at the same
                        // address. Its zero-argument layout must not inherit the previous function's argument extent.
                        bounded.capacity = (uint64_t)(begin - bytes);
                        const InterpreterStatus changed_refused = ir_interpreter_frame(&frame, &program, 2, 0, 0, 0, 29, 1, &options, 0, 0, &runtime, &alternate_layout, &bounded);
                        ir_interpreter_test_expect(tally, changed_refused == INTERPRETER_RESOURCE && bounded.length == frame_mark && runtime.memory_count == 1, "failed changed-function setup retains the caller before a retry");
                        bounded.capacity = end;
                        const InterpreterStatus changed = ir_interpreter_frame(&frame, &program, 2, 0, 0, 0, 29, 1, &options, 0, 0, &runtime, &alternate_layout, &bounded);
                        ir_interpreter_test_expect(tally, changed == INTERPRETER_OK, "a changed function can retry at the previous frame's address");
                        if (changed == INTERPRETER_OK)
                        {
                            ir_interpreter_test_expect(tally, frame.function == &alternate && frame.function_index == 2 && frame.destination == 29 && frame.value_charge == test.instructions && (uint8_t*)frame.values == begin && (uint8_t*)frame.slots == (uint8_t*)(frame.arguments + 1), "changed function identity and argument extent determine the fresh frame");
                        }
                        interpreter_memory_remove_owner(&runtime, 1);
                        arena_pop_to(&bounded, frame_mark);
                        const InterpreterStatus restored = ir_interpreter_frame(&frame, &program, 0, arguments, test.parameters, 0, 31, 1, &options, 0, 0, &runtime, &layout, &bounded);
                        ir_interpreter_test_expect(tally, restored == INTERPRETER_OK && bounded.length == end, "returning to the original function restores its exact footprint");
                        if (restored == INTERPRETER_OK)
                        {
                            ir_interpreter_test_expect(tally, frame.function == &function && frame.value_charge == test.instructions + test.parameters && (uint8_t*)frame.slots == begin + test.slots_offset, "returning function restores its value charge and slot table");
                        }
                        interpreter_memory_remove_owner(&runtime, 1);
                        arena_pop_to(&bounded, frame_mark);
                    }
                    memset(bytes, 0xa5, sizeof(bytes));
                    bounded.capacity = end - 1;
                    const InterpreterStatus refused = ir_interpreter_frame(&frame, &program, 0, arguments, test.parameters, 0, 0, 1, &options, 0, 0, &runtime, &layout, &bounded);
                    ir_interpreter_test_expect(tally, refused == INTERPRETER_RESOURCE && bounded.length == frame_mark && runtime.memory_count == 1 && memories[0].bytes == global, "one-byte-short frame rolls back columns and partial local registrations");
                    bool guards = true;
                    for (uint32_t i = 0; i < sizeof(bytes); i += 1)
                    {
                        if (i < frame_mark || i >= end - 1)
                        {
                            guards = guards && bytes[i] == 0xa5;
                        }
                    }
                    ir_interpreter_test_expect(tally, guards, "failed frame admission preserves the caller prefix and bounded arena's suffix");
                    bounded.capacity = end;
                    const InterpreterStatus retried = ir_interpreter_frame(&frame, &program, 1, arguments, test.parameters, 0, 37, 1, &options, 0, 0, &runtime, &alias_layout, &bounded);
                    ir_interpreter_test_expect(tally, retried == INTERPRETER_OK && bounded.length == end, "the same frame can retry after exact-capacity rejection");
                    if (retried == INTERPRETER_OK)
                    {
                        bool copied = true;
                        for (uint32_t p = 0; p < test.parameters; p += 1)
                        {
                            copied = copied && frame.arguments[p].low == normalized[p].low && frame.arguments[p].high == normalized[p].high;
                        }
                        ir_interpreter_test_expect(tally, copied && frame.function_index == 1 && frame.destination == 37 && frame.arena_mark == frame_mark && (uint8_t*)frame.values == begin && (uint8_t*)frame.slots == begin + test.slots_offset, "retry restores current arguments, alias and fixed columns");
                    }
                    interpreter_memory_remove_owner(&runtime, 1);
                    arena_pop_to(&bounded, frame_mark);
                }
            }
        }
        arena_pop_to(memory, mark);
    }
}

// Inspect live frame registrations, including a variadic overflow anchor past named stack arguments. Disabling
// undefined-byte checks must remove their maps while preserving zero payloads, bounds, permissions and rollback.
static void ir_interpreter_test_frame_maps(IrInterpreterTestTally* tally, Arena* memory, Arena* execution)
{
    const InterpreterValue arguments[] = {
        { .low = 11 },
        { .low = 22 },
        { .low = 33 },
        { .low = 44 },
        { .low = 55 },
        { .low = 66 },
        { .low = 77 },
        { .low = 88 },
    };
    const uint16_t types[] = {
        IR_I64,
        IR_I64,
        IR_I64,
        IR_I64,
        IR_I64,
        IR_I64,
        IR_I64,
        IR_I64,
    };
    const uint8_t registers[] = {
        BUSTER_ABI_RDI,
        BUSTER_ABI_RSI,
        BUSTER_ABI_RDX,
        BUSTER_ABI_RCX,
        BUSTER_ABI_R8,
        BUSTER_ABI_R9,
    };
    IrPassed places[BUSTER_ARRAY_LENGTH(arguments)] = { 0 };
    for (uint32_t p = 0; p < BUSTER_ARRAY_LENGTH(arguments); p += 1)
    {
        places[p].location = p < BUSTER_ARRAY_LENGTH(registers) ? ir_interpreter_abi_registers(registers[p], BUSTER_ABI_REGISTER_NONE) : ir_interpreter_abi_stack((p - BUSTER_ARRAY_LENGTH(registers)) * 8);
    }
    const IrInterpreterIncoming incoming = {
        .values = arguments,
        .types = types,
        .places = places,
        .count = BUSTER_ARRAY_LENGTH(arguments),
        .stack_bytes = 16,
        .stack_alignment_log2 = 4,
    };
    for (uint32_t kind = 0; kind < 3; kind += 1)
    {
        const uint64_t mark = memory->length;
        const bool variadic = kind != 0;
        IrFunction function = { 0 };
        IrInterpreterAbiBuilder builder;
        const IrSizes sizes = {
            .slot_count = kind == 2 ? 0 : 2,
            .parameter_count = variadic ? 7 : 0,
        };
        const bool created = ir_interpreter_abi_create(memory, &function, sizes, IR_VOID, &builder);
        ir_interpreter_test_expect(tally, created, "frame byte-map fixture allocation");
        if (created)
        {
            function.variadic = variadic;
            if (variadic)
            {
                function.incoming = (AbiCall){
                    .stack_bytes = 8,
                    .stack_alignment_log2 = 4,
                    .integer_registers = 6,
                };
            }
            for (uint32_t p = 0; p < function.parameter_count; p += 1)
            {
                function.parameter_types[p] = IR_I64;
            }
            if (function.slot_count != 0)
            {
                function.slots[0] = ir_interpreter_abi_slot(variadic ? BUSTER_ABI_SAVE_AREA_BYTES : 64, variadic ? BUSTER_IR_SLOT_REGISTER_SAVE_AREA : 0);
                function.slots[1] = ir_interpreter_abi_slot(variadic ? 0 : 16, variadic ? BUSTER_IR_SLOT_OVERFLOW_AREA : 0);
            }
            ir_interpreter_abi_emit(&builder, IR_RET, IR_VOID, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_interpreter_abi_finish(&builder);
            const IrInterpreterFunction code = {
                .symbol = 71,
                .function = &function,
            };
            const IrInterpreterProgram program = {
                .functions = &code,
                .function_count = 1,
            };
            uint64_t footprints[2] = { 0 };
            IrInterpreterFrame frame;
            frame.function = 0;
            for (uint32_t checked = 0; checked < 2; checked += 1)
            {
                uint8_t global[8] = { 0 };
                InterpreterMemory memories[3];
                InterpreterRuntime runtime = {
                    .memories = memories,
                    .memory_capacity = BUSTER_ARRAY_LENGTH(memories),
                    .check_memory = true,
                    .check_undefined = checked != 0,
                };
                const bool added = interpreter_memory_add(&runtime, global, sizeof(global), 0, false, 0);
                ir_interpreter_test_expect(tally, added, "frame byte-map read-only binding");
                InterpreterOptions options = interpreter_default_options();
                options.check_undefined = checked != 0;
                IrInterpreterLayout layout = { 0 };
                for (uint32_t repeat = 0; repeat < 2; repeat += 1)
                {
                    const uint64_t frame_mark = execution->length;
                    InterpreterValue current_arguments[BUSTER_ARRAY_LENGTH(arguments)];
                    memcpy(current_arguments, arguments, sizeof(current_arguments));
                    current_arguments[0].low += repeat;
                    IrInterpreterIncoming current_incoming = incoming;
                    current_incoming.values = current_arguments;
                    current_incoming.count -= repeat;
                    current_incoming.stack_bytes += 16 * repeat;
                    const InterpreterStatus status = ir_interpreter_frame(&frame, &program, 0, current_arguments, function.parameter_count, variadic ? &current_incoming : 0, 0, 1, &options, 0, 0, &runtime, &layout, execution);
                    ir_interpreter_test_expect(tally, status == INTERPRETER_OK && runtime.memory_count == 1 + function.slot_count, "frame keeps every local registration with optional byte maps");
                    if (status == INTERPRETER_OK)
                    {
                        footprints[checked] = execution->length - frame_mark;
                        ir_interpreter_test_expect(tally, frame.defined != 0, "instruction definedness remains separate from memory-byte maps");
                        for (uint32_t s = 0; s < function.slot_count; s += 1)
                        {
                            ir_interpreter_test_expect(tally, (memories[s + 1].defined != 0) == (checked != 0), "only checked frame memory has a byte map");
                        }
                        if (function.slot_count != 0)
                        {
                            const uint64_t probe = frame.slots[0] + (variadic ? BUSTER_ABI_SAVE_AREA_VECTOR_OFFSET : 0);
                            const InterpreterStatus unread = checked != 0 ? INTERPRETER_UNDEFINED : INTERPRETER_OK;
                            ir_interpreter_test_expect(tally, interpreter_memory_access(&runtime, probe, 8, false) == unread, "an unwritten frame range is undefined only when checked");
                            ir_interpreter_test_expect(tally, interpreter_load_value(probe, 8, false).low == 0, "reused frame payload starts zero without a byte map");
                            ir_interpreter_test_expect(tally, interpreter_memory_access(&runtime, probe, 4, true) == INTERPRETER_OK, "a partial frame store retains permission checks");
                            interpreter_store_value(probe, (InterpreterValue){ .low = 0x12345678 }, 4, false);
                            ir_interpreter_test_expect(tally, interpreter_memory_access(&runtime, probe, 4, false) == INTERPRETER_OK && interpreter_memory_access(&runtime, probe, 8, false) == unread, "a partial store defines exactly its bytes");
                            const uint64_t last = frame.slots[1] + memories[2].size;
                            ir_interpreter_test_expect(tally, interpreter_memory_access(&runtime, last, 1, true) == INTERPRETER_MEMORY, "frame bounds remain checked without byte maps");
                            if (variadic)
                            {
                                const uint64_t expected = repeat == 0 ? 88 : 0;
                                const InterpreterStatus overflow_status = repeat == 0 || checked == 0 ? INTERPRETER_OK : INTERPRETER_UNDEFINED;
                                ir_interpreter_test_expect(tally, memories[2].size == current_incoming.stack_bytes - 8 && interpreter_load_value(frame.slots[1], 8, false).low == expected, "repeated variadic calls rebuild their current overflow extent and argument bytes");
                                ir_interpreter_test_expect(tally, interpreter_memory_access(&runtime, frame.slots[1], 8, false) == overflow_status, "variadic overflow definedness follows this call's incoming count");
                                ir_interpreter_test_expect(tally, interpreter_load_value(frame.slots[0], 8, false).low == current_arguments[0].low && frame.arguments[0].low == current_arguments[0].low, "repeated variadic calls refresh both named arguments and register anchors");
                            }
                        }
                        ir_interpreter_test_expect(tally, interpreter_memory_access(&runtime, (uintptr_t)global, 1, true) == INTERPRETER_MEMORY, "read-only bindings stay read-only without byte maps");
                    }
                    interpreter_memory_remove_owner(&runtime, 1);
                    arena_pop_to(execution, frame_mark);
                    ir_interpreter_test_expect(tally, runtime.memory_count == 1 && memories[0].bytes == global, "frame return keeps the caller's registration");
                }
                if (function.slot_count != 0)
                {
                    const uint64_t frame_mark = execution->length;
                    runtime.memory_capacity = 2;
                    const InterpreterStatus status = ir_interpreter_frame(&frame, &program, 0, arguments, function.parameter_count, variadic ? &incoming : 0, 0, 1, &options, 0, 0, &runtime, &layout, execution);
                    ir_interpreter_test_expect(tally, status == INTERPRETER_RESOURCE && execution->length == frame_mark && runtime.memory_count == 1 && memories[0].bytes == global, "partial frame registration failure rolls back with either byte-map policy");
                    runtime.memory_capacity = BUSTER_ARRAY_LENGTH(memories);
                    const InterpreterStatus retried = ir_interpreter_frame(&frame, &program, 0, arguments, function.parameter_count, variadic ? &incoming : 0, 0, 1, &options, 0, 0, &runtime, &layout, execution);
                    ir_interpreter_test_expect(tally, retried == INTERPRETER_OK && runtime.memory_count == 1 + function.slot_count, "frame retry rebuilds every local after partial registration failure");
                    if (retried == INTERPRETER_OK)
                    {
                        const uint64_t probe = frame.slots[0] + (variadic ? BUSTER_ABI_SAVE_AREA_VECTOR_OFFSET : 0);
                        ir_interpreter_test_expect(tally, interpreter_load_value(probe, 8, false).low == 0 && interpreter_memory_access(&runtime, probe, 8, false) == (checked != 0 ? INTERPRETER_UNDEFINED : INTERPRETER_OK), "retried frame payloads and optional maps start fresh");
                        if (variadic)
                        {
                            ir_interpreter_test_expect(tally, memories[2].size == 8 && interpreter_load_value(frame.slots[1], 8, false).low == 88 && interpreter_memory_access(&runtime, frame.slots[1], 8, false) == INTERPRETER_OK, "retried variadic frame restores current overflow bytes and definedness");
                        }
                    }
                    interpreter_memory_remove_owner(&runtime, 1);
                    arena_pop_to(execution, frame_mark);
                }
            }
            ir_interpreter_test_expect(tally, footprints[0] < footprints[1], "unchecked static and fallback anchor storage omits byte-map allocation");
        }
        arena_pop_to(memory, mark);
    }
}

// By-value copies keep object bytes and their checked padding, while an unchecked call needs no destination map.
static void ir_interpreter_test_argument_maps(IrInterpreterTestTally* tally, Arena* execution)
{
    uint8_t source[16];
    uint8_t source_defined[16] = { 0 };
    memset(source, 0x5a, sizeof(source));
    memset(source_defined, 1, 8);
    IrPassed place = {
        .location = { .kind = BUSTER_ABI_LOCATION_STACK },
        .size = sizeof(source),
    };
    IrAbiCall records = { .call = { .stack_alignment_log2 = 4 } };
    uint8_t parameter_type = IR_PTR;
    const IrFunction caller = {
        .abi_calls = &records,
        .passed = &place,
    };
    const IrFunction callee = {
        .parameter_types = &parameter_type,
        .parameter_count = 1,
        .parameter_passed = 1,
        .passed = &place,
        .result_type = IR_VOID,
    };
    const IrCall call = {
        .argument_count = 1,
        .parameter_count = 1,
        .result_type = IR_VOID,
        .abi = 1,
    };
    const InterpreterValue argument = { .low = (uintptr_t)source };
    const uint16_t type = IR_PTR;
    for (uint32_t checked = 0; checked < 2; checked += 1)
    {
        const uint64_t mark = execution->length;
        InterpreterMemory memories[2];
        InterpreterRuntime runtime = {
            .memories = memories,
            .memory_capacity = BUSTER_ARRAY_LENGTH(memories),
            .check_memory = true,
            .check_undefined = checked != 0,
        };
        const bool added = interpreter_memory_add(&runtime, source, sizeof(source), source_defined, false, 0);
        ir_interpreter_test_expect(tally, added, "aggregate byte-map source registration");
        InterpreterValue parameter = { 0 };
        IrInterpreterIncoming incoming = { 0 };
        const InterpreterStatus status = ir_interpreter_arguments(&caller, call, 0, &callee, &argument, &type, 0, 1, &runtime, execution, &parameter, &incoming);
        ir_interpreter_test_expect(tally, status == INTERPRETER_OK && runtime.memory_count == 2, "aggregate parameter copy keeps its own registration");
        if (status == INTERPRETER_OK)
        {
            ir_interpreter_test_expect(tally, (memories[1].defined != 0) == (checked != 0), "only checked aggregate copies have byte maps");
            ir_interpreter_test_expect(tally, parameter.low != (uintptr_t)source && (parameter.low & 63) == 0 && memcmp((const void*)(uintptr_t)parameter.low, source, sizeof(source)) == 0, "optional aggregate maps preserve aligned by-value payloads");
            ir_interpreter_test_expect(tally, interpreter_memory_access(&runtime, parameter.low, 8, false) == INTERPRETER_OK && interpreter_memory_access(&runtime, parameter.low + 8, 8, false) == (checked != 0 ? INTERPRETER_UNDEFINED : INTERPRETER_OK), "aggregate copies preserve checked padding definedness");
            ir_interpreter_test_expect(tally, interpreter_memory_access(&runtime, parameter.low + sizeof(source), 1, false) == INTERPRETER_MEMORY, "aggregate bounds remain checked without byte maps");
        }
        interpreter_memory_remove_owner(&runtime, 1);
        arena_pop_to(execution, mark);
        ir_interpreter_test_expect(tally, runtime.memory_count == 1 && memories[0].bytes == source, "aggregate cleanup keeps caller-owned bytes and map");
    }
}

static __attribute__((unused)) int run_ir_interpreter_tests(int argc, char** argv)
{
    uint64_t seed = 0x123456789abcdefull;
    uint32_t count = 8;
    bool valid = true;
    for (int i = 0; valid && i < argc; i += 1)
    {
        const bool is_seed = strcmp(argv[i], "--seed") == 0;
        if ((is_seed || strcmp(argv[i], "--count") == 0) && i + 1 < argc)
        {
            char* end = 0;
            errno = 0;
            i += 1;
            const uint64_t number = strtoull(argv[i], &end, 0);
            valid = errno == 0 && end != argv[i] && *end == 0 && argv[i][0] != '-' && (is_seed || (number != 0 && number <= 100000));
            if (valid && is_seed)
            {
                seed = number;
            }
            else if (valid)
            {
                count = (uint32_t)number;
            }
        }
        else
        {
            valid = false;
        }
    }
    int status = 1;
    if (valid)
    {
        IrInterpreterTestTally tally = { 0 };
        Arena memory = arena_reserve(BUSTER_IR_INTERPRETER_TEST_BYTES);
        Arena execution = arena_reserve(BUSTER_IR_INTERPRETER_TEST_BYTES);
        ir_interpreter_test_expect(&tally, memory.base != 0 && execution.base != 0, "fixture arenas");
        if (memory.base != 0 && execution.base != 0)
        {
            ir_interpreter_test_simd(&tally, &memory, &execution);
            ir_interpreter_test_masks(&tally);
            ir_interpreter_test_numbers(&tally, &memory, &execution);
            ir_interpreter_test_control(&tally, &memory, &execution);
            ir_interpreter_test_phi_runs(&tally, &memory, &execution);
            ir_interpreter_test_dominance(&tally, &memory, &execution);
            ir_interpreter_test_calls(&tally, &memory, &execution);
            ir_interpreter_test_native_callbacks(&tally, &memory, &execution);
            ir_interpreter_test_records(&tally, &memory, &execution);
            ir_interpreter_test_variadic(&tally, &memory, &execution);
            ir_interpreter_test_aligned(&tally, &memory, &execution);
            ir_interpreter_test_eightbytes(&tally, &memory, &execution);
            ir_interpreter_test_native_records(&tally, &memory, &execution);
            ir_interpreter_test_memory(&tally, &memory, &execution);
            ir_interpreter_test_frame_columns(&tally, &memory, &execution);
            ir_interpreter_test_frame_maps(&tally, &memory, &execution);
            ir_interpreter_test_argument_maps(&tally, &execution);
            ir_interpreter_test_atomic_rmw(&tally, &memory, &execution);
            ir_interpreter_test_mappings(&tally, &memory, &execution);
            ir_interpreter_test_symbols(&tally, &memory, &execution);
            ir_interpreter_test_generated(&tally, seed, count);
        }
        arena_release(&memory);
        arena_release(&execution);
        printf("test-ir-interpreter: %" PRIu64 " checks, %" PRIu64 " failed\n", tally.checks, tally.failures);
        status = tally.failures != 0;
    }
    else
    {
        fprintf(stderr, "usage: test-ir-interpreter [--seed N] [--count N]\n");
    }
    return status;
}
