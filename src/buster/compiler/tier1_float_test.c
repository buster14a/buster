// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Independent native fixtures for floating values in Tier 1 (#141), included after tier1_stack_test.c: two functions of
// original IR through tier1_emit_function, which gives them to the CFG consumer's vector class, with
// constants rematerialized and not, with every xmm register and with few, and with and without a kept frame pointer.
// C's own code of the same operations, in the same order, is the oracle: each result is compared bit for bit.
//
// - tier1_float_mixed_function takes thirteen parameters, integers, pointers, F32 and F64 values interleaved, ten of them
//   floating: eight in xmm0 to xmm7 and two past them on the stack, as C passes them. It adds, subtracts, multiplies,
//   divides and negates both widths, converts between them, from 8- to 64-bit integers signed and unsigned and back,
//   compares two of its values by every predicate (equal, unordered and ordered samples among them), moves bits between
//   the classes, and stores every result through its pointer parameter, then loads two of them back, the second into
//   an addition's memory operand, for its F64 result.
// - tier1_float_loop_function runs a loop over an array of doubles, NaNs among them, whose floating values are phis:
//   each element's comparison with 1.5, negated through C's truth values, branches to an addition whose right operand
//   is the element's load or to a subtraction of a constant, and the join calls a C function through a pointer with an
//   F64, an I64 and an F32 argument, a floating value live across the call; the exit calls a variadic C function with
//   three doubles, its al 3. The callees note whether the stack was aligned at their calls.
//
// - tier1_float_undefined_text is a loop, in the IR's text, whose join's phis take undef along one edge (#141): a local
//   a block assigns on one path only and reads on that path, as promotion leaves it after the block's lifetime start.
//   The CFG consumer moves nothing for an undefined operand, and the code computes C's result.
//
// - tier1_float_unsigned_texts are the conversions between an unsigned I64 and the floating classes, each of its
//   parameter (TIER1_RULE_FLOAT_CONVERT_WIDE), run on Tier 0's named values (tier0_test.c's tier0_test_unsigned_*, at
//   2^53, 2^63 and 2^64's edges) under each of MXCSR's rounding modes. Each call must give C's result and raise the
//   invalid and inexact flags C's conversion raises, no others (#2562), as tier0_test_unsigned_oracle computes them
//   under FENV_ACCESS; and every conversion to an unsigned I64 must run with invalid unmasked, in a child of its own,
//   where a spurious invalid would raise SIGFPE.
//
// The code runs in a bounded child (tier1_float_tests).

#define BUSTER_TIER1_FLOAT_SAMPLES 24u
#define BUSTER_TIER1_FLOAT_OUT_BYTES 160u
#define BUSTER_TIER1_FLOAT_ELEMENTS 16u
// Fixtures 0 to 2 are the mixed, loop and undefined operands' ones, then one per unsigned signature (tier0_test.c's order).
#define BUSTER_TIER1_FLOAT_UNSIGNED_FIRST 3u
#define BUSTER_TIER1_FLOAT_FIXTURES (BUSTER_TIER1_FLOAT_UNSIGNED_FIRST + 4u)

// Whether any C callee found the stack misaligned at its call (tier1_stack_check_alignment's test).
static volatile uint32_t tier1_float_misaligned;

static __attribute__((noinline)) double tier1_float_callee(double s, int64_t i, float t)
{
    tier1_float_misaligned |= ((uintptr_t)__builtin_frame_address(0) & 15) != 0;
    const double half = s * 0.5;
    const double index = (double)i;
    const double sum = half + index;
    return sum - (double)t;
}

static __attribute__((noinline)) double tier1_float_callee_variadic(int64_t count, ...)
{
    tier1_float_misaligned |= ((uintptr_t)__builtin_frame_address(0) & 15) != 0;
    double sum = 0.0;
    __builtin_va_list arguments;
    __builtin_va_start(arguments, count);
    for (int64_t k = 0; k < count && k < 8; k += 1)
    {
        const double value = __builtin_va_arg(arguments, double);
        const double weighted = value * (double)(k + 1);
        sum = sum + weighted;
    }
    __builtin_va_end(arguments);
    return sum;
}

// The mixed fixture's parameters' types: a (F64), n (I64), b (F32), c (F64), k (I32), d (F64), e (F32), f (F64), g, h
// and i (F64), j (F32) and out (PTR). a to h are in xmm0 to xmm7, i and j on the stack, n, k and out in rdi, rsi and rdx.
static const uint8_t tier1_float_mixed_types[13] = { IR_F64, IR_I64, IR_F32, IR_F64, IR_I32, IR_F64, IR_F32, IR_F64, IR_F64, IR_F64, IR_F64, IR_F32, IR_PTR };

// The next node, with an address of `base` plus `offset` (a new IrAddress) where `offset` isn't UINT32_MAX.
static uint32_t tier1_float_address(IrFunction* function, uint32_t* next, uint32_t* addresses, uint32_t base, uint32_t offset)
{
    function->addresses[*addresses] = (IrAddress){ .offset = offset, .scale = 1 };
    const uint32_t node = tier1_select_test_append(function, next, IR_ADDRESS, IR_PTR, base, BUSTER_IR_NONE, *addresses);
    *addresses += 1;
    return node;
}

static void tier1_float_store(IrFunction* function, uint32_t* next, uint32_t* addresses, uint32_t base, uint32_t offset, uint32_t value)
{
    const uint32_t address = tier1_float_address(function, next, addresses, base, offset);
    tier1_select_test_append(function, next, IR_STORE, IR_VOID, address, value, BUSTER_IR_NONE);
}

// The mixed fixture (see the header). Its results' offsets in `out` are tier1_float_mixed_oracle's.
static bool tier1_float_mixed_function(Arena* input, IrFunction* function)
{
    const IrSizes sizes = {
        .instruction_count = 128,
        .block_count = 1,
        .constant_count = 1,
        .address_count = 32,
        .parameter_count = 13,
    };
    const bool created = ir_create(input, &sizes, function) == IR_OK;
    if (created)
    {
        function->result_type = IR_F64;
        function->incoming = (AbiCall){ .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2, .integer_registers = 3, .vector_registers = 8, .stack_bytes = 2 * BUSTER_ABI_SLOT_BYTES };
        function->constants[0].low = 0;
        uint32_t next = 0;
        uint32_t addresses = 0;
        for (uint32_t k = 0; k < 13; k += 1)
        {
            function->parameter_types[k] = tier1_float_mixed_types[k];
            tier1_select_test_append(function, &next, IR_PARAM, tier1_float_mixed_types[k], k, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        const uint32_t a = 0;
        const uint32_t n = 1;
        const uint32_t b = 2;
        const uint32_t c = 3;
        const uint32_t k = 4;
        const uint32_t d = 5;
        const uint32_t e = 6;
        const uint32_t f = 7;
        const uint32_t g = 8;
        const uint32_t h = 9;
        const uint32_t i = 10;
        const uint32_t j = 11;
        const uint32_t out = 12;
        const uint32_t x1 = tier1_select_test_append(function, &next, IR_FADD, IR_F64, a, c, BUSTER_IR_NONE);
        const uint32_t x2 = tier1_select_test_append(function, &next, IR_FMUL, IR_F64, x1, d, BUSTER_IR_NONE);
        const uint32_t x3 = tier1_select_test_append(function, &next, IR_FSUB, IR_F64, x2, f, BUSTER_IR_NONE);
        const uint32_t x4 = tier1_select_test_append(function, &next, IR_FDIV, IR_F64, x3, g, BUSTER_IR_NONE);
        const uint32_t eb = tier1_select_test_append(function, &next, IR_FEXT, IR_F64, b, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t ee = tier1_select_test_append(function, &next, IR_FEXT, IR_F64, e, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t s1 = tier1_select_test_append(function, &next, IR_FADD, IR_F64, eb, ee, BUSTER_IR_NONE);
        const uint32_t nf = tier1_select_test_append(function, &next, IR_SITOFP, IR_F64, n, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t kf = tier1_select_test_append(function, &next, IR_SITOFP, IR_F64, k, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t uf = tier1_select_test_append(function, &next, IR_UITOFP, IR_F64, k, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t ng = tier1_select_test_append(function, &next, IR_FNEG, IR_F64, h, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t tr = tier1_select_test_append(function, &next, IR_FTRUNC, IR_F32, x4, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t bk = tier1_select_test_append(function, &next, IR_FEXT, IR_F64, tr, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t ej = tier1_select_test_append(function, &next, IR_FEXT, IR_F64, j, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t x5 = tier1_select_test_append(function, &next, IR_FSUB, IR_F64, i, ej, BUSTER_IR_NONE);
        const uint32_t q = tier1_select_test_append(function, &next, IR_FPTOSI, IR_I64, s1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t r = tier1_select_test_append(function, &next, IR_FPTOSI, IR_I32, x5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t w = tier1_select_test_append(function, &next, IR_FPTOUI, IR_I32, eb, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t s16 = tier1_select_test_append(function, &next, IR_FPTOSI, IR_I16, ej, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t u8 = tier1_select_test_append(function, &next, IR_FPTOUI, IR_I8, eb, BUSTER_IR_NONE, BUSTER_IR_NONE);
        uint32_t compares[6];
        for (uint32_t p = 0; p < 6; p += 1)
        {
            const uint32_t truth = tier1_select_test_append(function, &next, IR_FCMP, IR_I1, a, c, IR_EQ + p);
            compares[p] = tier1_select_test_append(function, &next, IR_ZEXT, IR_I32, truth, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        const uint32_t bits = tier1_select_test_append(function, &next, IR_BITCAST, IR_I64, x4, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t fb = tier1_select_test_append(function, &next, IR_BITCAST, IR_F64, q, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t kf32 = tier1_select_test_append(function, &next, IR_SITOFP, IR_F32, k, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t fs = tier1_select_test_append(function, &next, IR_FMUL, IR_F32, b, e, BUSTER_IR_NONE);
        const uint32_t fs2 = tier1_select_test_append(function, &next, IR_FADD, IR_F32, fs, kf32, BUSTER_IR_NONE);
        const uint32_t fq = tier1_select_test_append(function, &next, IR_FDIV, IR_F32, fs2, j, BUSTER_IR_NONE);
        const uint32_t fn = tier1_select_test_append(function, &next, IR_FNEG, IR_F32, fq, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t bits32 = tier1_select_test_append(function, &next, IR_BITCAST, IR_I32, fn, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t nb = tier1_select_test_append(function, &next, IR_TRUNC, IR_I8, n, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t sb = tier1_select_test_append(function, &next, IR_SITOFP, IR_F64, nb, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t ub = tier1_select_test_append(function, &next, IR_UITOFP, IR_F64, nb, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t nw = tier1_select_test_append(function, &next, IR_TRUNC, IR_I16, n, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t sw = tier1_select_test_append(function, &next, IR_SITOFP, IR_F32, nw, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t fc = tier1_select_test_append(function, &next, IR_COPY, IR_F64, x5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t zero = tier1_select_test_append(function, &next, IR_CONST, IR_F32, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t sz = tier1_select_test_append(function, &next, IR_FSUB, IR_F32, zero, fs, BUSTER_IR_NONE);
        const uint32_t stores[][2] = {
            { 0, x4 }, { 8, s1 }, { 16, bk }, { 24, x5 }, { 32, q }, { 40, r }, { 44, w }, { 48, s16 }, { 50, u8 }, { 52, compares[0] }, { 56, compares[1] }, { 60, compares[2] }, { 64, compares[3] },
            { 68, compares[4] }, { 72, compares[5] }, { 80, bits }, { 88, fb }, { 96, fs2 }, { 100, bits32 }, { 104, sb }, { 112, tr }, { 116, sw }, { 120, uf }, { 128, kf }, { 136, nf },
            { 144, ub }, { 152, fc }, { 76, sz },
        };
        for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(stores); s += 1)
        {
            tier1_float_store(function, &next, &addresses, out, stores[s][0], stores[s][1]);
        }
        // x4 and fs2 back from memory: the first a load of its own, the second, an F32, extended; the result's addition takes
        // the F64 load as its memory operand.
        const uint32_t again = tier1_float_address(function, &next, &addresses, out, 96);
        const uint32_t loaded32 = tier1_select_test_append(function, &next, IR_LOAD, IR_F32, again, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t widened = tier1_select_test_append(function, &next, IR_FEXT, IR_F64, loaded32, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t sum = tier1_select_test_append(function, &next, IR_FADD, IR_F64, ng, widened, BUSTER_IR_NONE);
        const uint32_t first = tier1_float_address(function, &next, &addresses, out, 0);
        const uint32_t loaded = tier1_select_test_append(function, &next, IR_LOAD, IR_F64, first, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t result = tier1_select_test_append(function, &next, IR_FADD, IR_F64, sum, loaded, BUSTER_IR_NONE);
        tier1_select_test_append(function, &next, IR_RET, IR_VOID, result, BUSTER_IR_NONE, BUSTER_IR_NONE);
        function->instruction_count = next;
        function->block_offsets[1] = next;
        function->address_count = addresses;
    }
    return created;
}

static void tier1_float_put(uint8_t* out, uint32_t offset, const void* value, uint32_t bytes)
{
    memcpy(out + offset, value, bytes);
}

// What tier1_float_mixed_function stores and returns, by C's own code of its operations, one per statement so that
// none is contracted with another.
static double tier1_float_mixed_oracle(double a, int64_t n, float b, double c, int32_t k, double d, float e, double f, double g, double h, double i, float j, uint8_t* out)
{
    const double x1 = a + c;
    const double x2 = x1 * d;
    const double x3 = x2 - f;
    const double x4 = x3 / g;
    const double eb = (double)b;
    const double ee = (double)e;
    const double s1 = eb + ee;
    const double nf = (double)n;
    const double kf = (double)k;
    const double uf = (double)(uint32_t)k;
    const double ng = -h;
    const float tr = (float)x4;
    const double bk = (double)tr;
    const double ej = (double)j;
    const double x5 = i - ej;
    const int64_t q = (int64_t)s1;
    const int32_t r = (int32_t)x5;
    const uint32_t w = (uint32_t)eb;
    const int16_t s16 = (int16_t)ej;
    const uint8_t u8 = (uint8_t)eb;
    const uint32_t compares[6] = { a == c, a != c, a < c, a <= c, a > c, a >= c };
    uint64_t bits = 0;
    memcpy(&bits, &x4, 8);
    double fb = 0.0;
    memcpy(&fb, &q, 8);
    const float kf32 = (float)k;
    const float fs = b * e;
    const float fs2 = fs + kf32;
    const float fq = fs2 / j;
    const float fn = -fq;
    uint32_t bits32 = 0;
    memcpy(&bits32, &fn, 4);
    const int8_t nb = (int8_t)n;
    const double sb = (double)nb;
    const double ub = (double)(uint8_t)nb;
    const int16_t nw = (int16_t)n;
    const float sw = (float)nw;
    const float sz = 0.0f - fs;
    tier1_float_put(out, 0, &x4, 8);
    tier1_float_put(out, 8, &s1, 8);
    tier1_float_put(out, 16, &bk, 8);
    tier1_float_put(out, 24, &x5, 8);
    tier1_float_put(out, 32, &q, 8);
    tier1_float_put(out, 40, &r, 4);
    tier1_float_put(out, 44, &w, 4);
    tier1_float_put(out, 48, &s16, 2);
    tier1_float_put(out, 50, &u8, 1);
    for (uint32_t p = 0; p < 6; p += 1)
    {
        tier1_float_put(out, 52 + 4 * p, &compares[p], 4);
    }
    tier1_float_put(out, 80, &bits, 8);
    tier1_float_put(out, 88, &fb, 8);
    tier1_float_put(out, 96, &fs2, 4);
    tier1_float_put(out, 100, &bits32, 4);
    tier1_float_put(out, 104, &sb, 8);
    tier1_float_put(out, 112, &tr, 4);
    tier1_float_put(out, 116, &sw, 4);
    tier1_float_put(out, 120, &uf, 8);
    tier1_float_put(out, 128, &kf, 8);
    tier1_float_put(out, 136, &nf, 8);
    tier1_float_put(out, 144, &ub, 8);
    tier1_float_put(out, 152, &x5, 8);
    tier1_float_put(out, 76, &sz, 4);
    const double widened = (double)fs2;
    const double sum = ng + widened;
    return sum + x4;
}

// The loop fixture (see the header): f(p, n, scale, fn, vfn), its blocks entry (0), header (1), body (2), then (3),
// else (4), join (5) and exit (6).
static bool tier1_float_loop_function(Arena* input, IrFunction* function)
{
    const IrSizes sizes = {
        .instruction_count = 64,
        .block_count = 7,
        .extra_count = 32,
        .constant_count = 8,
        .address_count = 2,
        .call_count = 2,
        .call_type_count = 4,
        .parameter_count = 5,
    };
    const bool created = ir_create(input, &sizes, function) == IR_OK;
    if (created)
    {
        static const uint8_t types[5] = { IR_PTR, IR_I64, IR_F64, IR_PTR, IR_PTR };
        function->result_type = IR_F64;
        function->incoming = (AbiCall){ .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2, .integer_registers = 4, .vector_registers = 1 };
        const double constants[] = { 0.0, 1.5, 0.25, 1.0009765625 };
        for (uint32_t k = 0; k < 4; k += 1)
        {
            memcpy(&function->constants[k].low, &constants[k], 8);
        }
        function->constants[4].low = 0;
        function->constants[5].low = 1;
        function->constants[6].low = 3;
        function->constants[7].low = 0;
        function->addresses[0] = (IrAddress){ .offset = 0, .scale = 8 };
        function->addresses[1] = (IrAddress){ .offset = 0, .scale = 8 };
        uint32_t next = 0;
        uint32_t extra = 0;
        // Entry.
        for (uint32_t k = 0; k < 5; k += 1)
        {
            function->parameter_types[k] = types[k];
            tier1_select_test_append(function, &next, IR_PARAM, types[k], k, BUSTER_IR_NONE, BUSTER_IR_NONE);
        }
        const uint32_t p = 0;
        const uint32_t n = 1;
        const uint32_t scale = 2;
        const uint32_t fn = 3;
        const uint32_t vfn = 4;
        const uint32_t zero = tier1_select_test_append(function, &next, IR_CONST, IR_F64, 0, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t start = tier1_select_test_append(function, &next, IR_CONST, IR_I64, 4, BUSTER_IR_NONE, BUSTER_IR_NONE);
        tier1_select_test_append(function, &next, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        function->block_offsets[1] = next;
        // Header: s, i and t, their back edges' values filled once the join has them.
        const uint32_t s = tier1_select_test_append(function, &next, IR_PHI, IR_F64, extra, 2, BUSTER_IR_NONE);
        const uint32_t s_pairs = extra;
        extra += 4;
        const uint32_t i = tier1_select_test_append(function, &next, IR_PHI, IR_I64, extra, 2, BUSTER_IR_NONE);
        const uint32_t i_pairs = extra;
        extra += 4;
        const uint32_t t = tier1_select_test_append(function, &next, IR_PHI, IR_F64, extra, 2, BUSTER_IR_NONE);
        const uint32_t t_pairs = extra;
        extra += 4;
        const uint32_t more = tier1_select_test_append(function, &next, IR_ICMP, IR_I1, i, n, IR_LT);
        tier1_select_test_append(function, &next, IR_CBR, IR_VOID, more, 2, 6);
        function->block_offsets[2] = next;
        // Body: !(x > 1.5) through C's truth values, to the else block.
        const uint32_t element = tier1_select_test_append(function, &next, IR_ADDRESS, IR_PTR, p, i, 0);
        const uint32_t x = tier1_select_test_append(function, &next, IR_LOAD, IR_F64, element, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t threshold = tier1_select_test_append(function, &next, IR_CONST, IR_F64, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t greater = tier1_select_test_append(function, &next, IR_FCMP, IR_I1, x, threshold, IR_GT);
        const uint32_t extended = tier1_select_test_append(function, &next, IR_ZEXT, IR_I32, greater, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t zero32 = tier1_select_test_append(function, &next, IR_CONST, IR_I32, 7, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t not_greater = tier1_select_test_append(function, &next, IR_ICMP, IR_I1, extended, zero32, IR_EQ);
        tier1_select_test_append(function, &next, IR_CBR, IR_VOID, not_greater, 4, 3);
        function->block_offsets[3] = next;
        // Then: s plus the element again, a load the addition takes as its memory operand.
        const uint32_t element2 = tier1_select_test_append(function, &next, IR_ADDRESS, IR_PTR, p, i, 1);
        const uint32_t y = tier1_select_test_append(function, &next, IR_LOAD, IR_F64, element2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t added = tier1_select_test_append(function, &next, IR_FADD, IR_F64, s, y, BUSTER_IR_NONE);
        tier1_select_test_append(function, &next, IR_BR, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        function->block_offsets[4] = next;
        // Else: s less a quarter.
        const uint32_t quarter = tier1_select_test_append(function, &next, IR_CONST, IR_F64, 2, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t subtracted = tier1_select_test_append(function, &next, IR_FSUB, IR_F64, s, quarter, BUSTER_IR_NONE);
        tier1_select_test_append(function, &next, IR_BR, IR_VOID, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        function->block_offsets[5] = next;
        // Join: r = fn(sj, i, (float)t), t live across the call; s = sj + r, t = t * (1 + 2^-10), i + 1.
        const uint32_t joined = tier1_select_test_append(function, &next, IR_PHI, IR_F64, extra, 2, BUSTER_IR_NONE);
        function->extra[extra] = 3;
        function->extra[extra + 1] = added;
        function->extra[extra + 2] = 4;
        function->extra[extra + 3] = subtracted;
        extra += 4;
        const uint32_t narrowed = tier1_select_test_append(function, &next, IR_FTRUNC, IR_F32, t, BUSTER_IR_NONE, BUSTER_IR_NONE);
        function->extra[extra] = joined;
        function->extra[extra + 1] = i;
        function->extra[extra + 2] = narrowed;
        function->call_types[0] = IR_F64;
        function->call_types[1] = IR_I64;
        function->call_types[2] = IR_F32;
        function->calls[0] = (IrCall){ .argument_first = extra, .argument_count = 3, .type_first = 0, .parameter_count = 3, .result_type = IR_F64 };
        extra += 3;
        const uint32_t returned = tier1_select_test_append(function, &next, IR_CALL_INDIRECT, IR_F64, fn, 0, BUSTER_IR_NONE);
        const uint32_t s2 = tier1_select_test_append(function, &next, IR_FADD, IR_F64, joined, returned, BUSTER_IR_NONE);
        const uint32_t growth = tier1_select_test_append(function, &next, IR_CONST, IR_F64, 3, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t t2 = tier1_select_test_append(function, &next, IR_FMUL, IR_F64, t, growth, BUSTER_IR_NONE);
        const uint32_t one = tier1_select_test_append(function, &next, IR_CONST, IR_I64, 5, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t i2 = tier1_select_test_append(function, &next, IR_ADD, IR_I64, i, one, BUSTER_IR_NONE);
        tier1_select_test_append(function, &next, IR_BR, IR_VOID, 1, BUSTER_IR_NONE, BUSTER_IR_NONE);
        function->block_offsets[6] = next;
        // Exit: vfn(3, s, t, (double)n), variadic, its doubles in xmm0 to xmm2.
        const uint32_t count = tier1_select_test_append(function, &next, IR_CONST, IR_I64, 6, BUSTER_IR_NONE, BUSTER_IR_NONE);
        const uint32_t converted = tier1_select_test_append(function, &next, IR_SITOFP, IR_F64, n, BUSTER_IR_NONE, BUSTER_IR_NONE);
        function->extra[extra] = count;
        function->extra[extra + 1] = s;
        function->extra[extra + 2] = t;
        function->extra[extra + 3] = converted;
        function->call_types[3] = IR_I64;
        function->calls[1] = (IrCall){ .argument_first = extra, .argument_count = 4, .type_first = 3, .parameter_count = 1, .result_type = IR_F64, .variadic = true };
        extra += 4;
        const uint32_t summed = tier1_select_test_append(function, &next, IR_CALL_INDIRECT, IR_F64, vfn, 1, BUSTER_IR_NONE);
        const uint32_t result = tier1_select_test_append(function, &next, IR_FADD, IR_F64, s, summed, BUSTER_IR_NONE);
        tier1_select_test_append(function, &next, IR_RET, IR_VOID, result, BUSTER_IR_NONE, BUSTER_IR_NONE);
        // The header's phis: from the entry, and from the join.
        const uint32_t phis[3][3] = { { s_pairs, zero, s2 }, { i_pairs, start, i2 }, { t_pairs, scale, t2 } };
        for (uint32_t k = 0; k < 3; k += 1)
        {
            function->extra[phis[k][0]] = 0;
            function->extra[phis[k][0] + 1] = phis[k][1];
            function->extra[phis[k][0] + 2] = 5;
            function->extra[phis[k][0] + 3] = phis[k][2];
        }
        function->instruction_count = next;
        function->block_offsets[7] = next;
        function->extra_count = extra;
    }
    return created;
}

// What tier1_float_loop_function returns, from C's own calls of the same callees.
static double tier1_float_loop_oracle(const double* p, int64_t n, double scale)
{
    double s = 0.0;
    double t = scale;
    for (int64_t i = 0; i < n; i += 1)
    {
        const double x = p[i];
        double joined = 0.0;
        if (!(x > 1.5))
        {
            joined = s - 0.25;
        }
        else
        {
            joined = s + p[i];
        }
        const double returned = tier1_float_callee(joined, i, (float)t);
        s = joined + returned;
        t = t * 1.0009765625;
    }
    const double summed = tier1_float_callee_variadic(3, s, t, (double)n);
    return s + summed;
}

static __attribute__((no_sanitize("function"))) double tier1_float_call_mixed(const void* code, double a, int64_t n, float b, double c, int32_t k, double d, float e, double f, double g, double h, double i, float j, uint8_t* out)
{
    double (*function)(double, int64_t, float, double, int32_t, double, float, double, double, double, double, float, uint8_t*);
    memcpy(&function, &code, sizeof(function));
    return function(a, n, b, c, k, d, e, f, g, h, i, j, out);
}

static __attribute__((no_sanitize("function"))) double tier1_float_call_loop(const void* code, const double* p, int64_t n, double scale)
{
    double (*function)(const double*, int64_t, double, const void*, const void*);
    memcpy(&function, &code, sizeof(function));
    return function(p, n, scale, (const void*)tier1_float_callee, (const void*)tier1_float_callee_variadic);
}

// A double from the sequence: a moderate value with a fraction, where `nonnegative` asks it to be 0 or more.
// tier1_float_undefined_oracle's loop in the IR, whose x and k are undefined along b2's edge into b4.
static const char tier1_float_undefined_text[] =
    "function (ptr, i64) -> f64 {\n"
    "b0:\n"
    "  %0 = param.ptr 0\n"
    "  %1 = param.i64 1\n"
    "  %2 = const.i64 0x00000000000000000000000000000000\n"
    "  %3 = const.f64 0x00000000000000000000000000000000\n"
    "  %4 = undef.f64\n"
    "  %5 = undef.i64\n"
    "  %6 = const.i64 0x00000000000000000000000000000001\n"
    "  %7 = br.void b1\n"
    "b1:\n"
    "  %8 = phi.i64 [%2, b0], [%29, b7]\n"
    "  %9 = phi.f64 [%3, b0], [%28, b7]\n"
    "  %10 = icmp.i1 %8, %1 ult\n"
    "  %11 = cbr.void %10, b2, b8\n"
    "b2:\n"
    "  %12 = address.ptr %0 + %8 * 8 offset=0\n"
    "  %13 = load.f64 %12 align=8\n"
    "  %14 = and.i64 %8, %6\n"
    "  %15 = icmp.i1 %14, %2 ne\n"
    "  %16 = cbr.void %15, b3, b4\n"
    "b3:\n"
    "  %17 = fmul.f64 %13, %13\n"
    "  %18 = br.void b4\n"
    "b4:\n"
    "  %19 = phi.f64 [%4, b2], [%17, b3]\n"
    "  %20 = phi.i64 [%5, b2], [%8, b3]\n"
    "  %21 = cbr.void %15, b5, b6\n"
    "b5:\n"
    "  %22 = sitofp.f64 %20\n"
    "  %23 = fadd.f64 %19, %22\n"
    "  %24 = fadd.f64 %9, %23\n"
    "  %25 = br.void b7\n"
    "b6:\n"
    "  %26 = fsub.f64 %9, %13\n"
    "  %27 = br.void b7\n"
    "b7:\n"
    "  %28 = phi.f64 [%24, b5], [%26, b6]\n"
    "  %29 = add.i64 %8, %6\n"
    "  %30 = br.void b1\n"
    "b8:\n"
    "  %31 = ret.void %9\n"
    "}\n";

static double tier1_float_undefined_oracle(const double* p, int64_t n)
{
    double sum = 0.0;
    for (int64_t i = 0; i < n; i += 1)
    {
        const double element = p[i];
        if ((i & 1) != 0)
        {
            const double square = element * element;
            const double term = square + (double)i;
            sum = sum + term;
        }
        else
        {
            sum = sum - element;
        }
    }
    return sum;
}

static __attribute__((no_sanitize("function"))) double tier1_float_call_undefined(const void* code, const double* p, int64_t n)
{
    double (*function)(const double*, int64_t) = (double (*)(const double*, int64_t))code;
    return function(p, n);
}

static double tier1_float_value(uint64_t* random, bool nonnegative)
{
    const uint64_t bits = tier1_emit_test_random(random);
    const double magnitude = (double)(bits & 0xfffff) / 64.0 + (double)((bits >> 20) & 0xff) / 256.0;
    return nonnegative || ((bits >> 40) & 1) == 0 ? magnitude : -magnitude;
}

// A scalar negation preserves a live input in another register. When the input dies in the result register,
// the dedicated scratch holds the sign mask instead.
static void tier1_float_negation_operands(Tier1EmitTest* test)
{
    const uint8_t source = 9;
    for (uint32_t width = 4; width <= 8; width *= 2)
    {
        for (uint32_t same = 0; same < 2; same += 1)
        {
            const uint8_t result = same ? source : 2;
            const uint8_t mask = same ? BUSTER_TIER1_SELECT_FLOAT_SCRATCH : result;
            const Tier1SelectHoles holes = { .rule = TIER1_RULE_FLOAT_NEGATE, .width = (uint8_t)width, .left = source, .destination = result };
            const Tier1SelectRecords records = tier1_select_expand(&holes);
            const bool transfer = records.records[1].form == (width == 4 ? X86_FORM_MOVD_X_RM32 : X86_FORM_MOVQ_X_RM64) &&
                                  records.records[1].reg == mask && records.records[1].rm == BUSTER_TIER1_SELECT_SCRATCH;
            const bool sign = records.records[2].form == X86_FORM_XORPS_X_XM128 && records.records[2].reg == result &&
                              records.records[2].rm == (same ? mask : source);
            tier1_emit_test_expect(test, records.count == 3 && records.requested && transfer && sign,
                                   "float negation toggles the sign with three records and preserves a separate input");
        }
    }
}

static bool tier1_float_same(double left, double right)
{
    return memcmp(&left, &right, sizeof(left)) == 0;
}

// The unsigned I64's conversions, each of its parameter, in tier0_test_unsigned_names' order: to double, to float, from
// double and from float (fixtures BUSTER_TIER1_FLOAT_UNSIGNED_FIRST on).
static const char* const tier1_float_unsigned_texts[4] = {
    "function (i64) -> f64 {\nb0:\n  %0 = param.i64 0\n  %1 = uitofp.f64 %0\n  %2 = ret.void %1\n}\n",
    "function (i64) -> f32 {\nb0:\n  %0 = param.i64 0\n  %1 = uitofp.f32 %0\n  %2 = ret.void %1\n}\n",
    "function (f64) -> i64 {\nb0:\n  %0 = param.f64 0\n  %1 = fptoui.i64 %0\n  %2 = ret.void %1\n}\n",
    "function (f32) -> i64 {\nb0:\n  %0 = param.f32 0\n  %1 = fptoui.i64 %0\n  %2 = ret.void %1\n}\n",
};

// Signature `signature`'s conversion at `code` of Tier 0's named value v: its result's bits. No floating operation but
// the call's own, so the flags after it are the conversion's.
static __attribute__((noinline, no_sanitize("function"))) uint64_t tier1_float_call_unsigned(const void* code, uint32_t signature, uint32_t v)
{
    uint64_t bits = 0;
    if (signature == 0)
    {
        double (*function)(uint64_t) = 0;
        memcpy(&function, &code, sizeof(function));
        const double d = function(tier0_test_unsigned_integers[v]);
        memcpy(&bits, &d, sizeof(d));
    }
    else if (signature == 1)
    {
        float (*function)(uint64_t) = 0;
        memcpy(&function, &code, sizeof(function));
        const float f = function(tier0_test_unsigned_integers[v]);
        uint32_t low = 0;
        memcpy(&low, &f, sizeof(f));
        bits = low;
    }
    else if (signature == 2)
    {
        uint64_t (*function)(double) = 0;
        memcpy(&function, &code, sizeof(function));
        bits = function(tier0_test_unsigned_doubles[v]);
    }
    else
    {
        uint64_t (*function)(float) = 0;
        memcpy(&function, &code, sizeof(function));
        bits = function(tier0_test_unsigned_floats[v]);
    }
    return bits;
}

// An unsigned signature's code on every named value under every rounding mode, each call's result and flags against C's
// conversion's under the same mode (#2562); then, for a conversion to an unsigned I64, every value again with invalid
// unmasked, in a child, which a spurious invalid would stop by SIGFPE. MXCSR is put back after each call.
static void tier1_float_unsigned_run(Tier1EmitTest* test, const void* code, uint32_t signature, bool rematerialize, uint32_t vector_mask, bool keep_pointer)
{
    static const char* const modes[BUSTER_TIER0_TEST_UNSIGNED_MODES] = { "to nearest", "down", "up", "toward zero" };
    const uint32_t csr = _mm_getcsr();
    for (uint32_t mode = 0; mode < BUSTER_TIER0_TEST_UNSIGNED_MODES; mode += 1)
    {
        for (uint32_t v = 0; v < BUSTER_TIER0_TEST_UNSIGNED_VALUES; v += 1)
        {
            const uint32_t environment = (csr & ~(uint32_t)(_MM_EXCEPT_MASK | _MM_ROUND_MASK)) | mode << 13;
            _mm_setcsr(environment);
            const uint64_t seen = tier1_float_call_unsigned(code, signature, v);
            const uint32_t flags = _mm_getcsr() & BUSTER_TIER0_TEST_UNSIGNED_FLAGS;
            _mm_setcsr(environment);
            uint64_t expected = 0;
            const uint32_t oracle = tier0_test_unsigned_oracle(signature, tier0_test_unsigned_integers[v], tier0_test_unsigned_doubles[v], tier0_test_unsigned_floats[v], &expected);
            _mm_setcsr(csr);
            const bool same = seen == expected && flags == oracle;
            if (!same && test->failures < 20)
            {
                fprintf(stderr, "  float unsigned %s remat=%u mask=%x pointer=%u rounding %s: value %u gave 0x%016" PRIx64 " flags 0x%02x, C's 0x%016" PRIx64 " flags 0x%02x\n",
                        tier0_test_unsigned_names[signature], rematerialize, vector_mask, keep_pointer, modes[mode], v, seen, flags, expected, oracle);
            }
            tier1_emit_test_expect(test, same, "an unsigned I64's conversion gives C's result and raises C's invalid and inexact flags, no others");
        }
    }
    if (tier0_test_unsigned_to[signature] == BUSTER_TYPED_CLASS_U64)
    {
        const pid_t child = fork();
        if (child == 0)
        {
            alarm(10);
            _mm_setcsr(csr & ~(uint32_t)(_MM_EXCEPT_MASK | _MM_MASK_INVALID));
            for (uint32_t v = 0; v < BUSTER_TIER0_TEST_UNSIGNED_VALUES; v += 1)
            {
                tier1_float_call_unsigned(code, signature, v);
            }
            _exit(0);
        }
        int status = 0;
        pid_t waited = -1;
        if (child > 0)
        {
            do
            {
                waited = waitpid(child, &status, 0);
            } while (waited < 0 && errno == EINTR);
        }
        const bool ran = child > 0 && waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        if (!ran && test->failures < 20)
        {
            fprintf(stderr, "  float unsigned %s remat=%u mask=%x pointer=%u with invalid unmasked: status %d%s\n", tier0_test_unsigned_names[signature], rematerialize,
                    vector_mask, keep_pointer, status, WIFSIGNALED(status) && WTERMSIG(status) == SIGFPE ? " (SIGFPE)" : "");
        }
        tier1_emit_test_expect(test, ran, "a conversion to an unsigned I64 of a value in its range raises no invalid, which runs unmasked");
    }
}

// A loaded I32 has zero upper bits. A parameter can arrive with arbitrary upper bits.
static void tier1_float_unsigned_i32_storage(Tier1EmitTest* test)
{
    const IrSizes sizes = { .instruction_count = 5, .block_count = 1, .parameter_count = 2 };
    const uint8_t registers[] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RAX, BUSTER_TIER1_EMIT_VECTOR_LOCATION, 0 };
    for (uint32_t target = IR_F32; target <= IR_F64; target += 1)
    {
        IrFunction function;
        const bool created = ir_create(&test->input, &sizes, &function) == IR_OK;
        tier1_emit_test_expect(test, created, "create the unsigned dword conversion");
        if (!created)
        {
            return;
        }
        function.result_type = (uint8_t)target;
        function.block_offsets[1] = 5;
        function.parameter_types[0] = IR_PTR;
        function.parameter_types[1] = IR_I32;
        tier1_emit_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE);
        tier1_emit_test_node(&function, 1, IR_PARAM, IR_I32, 1, BUSTER_IR_NONE);
        tier1_emit_test_node(&function, 2, IR_LOAD, IR_I32, 0, BUSTER_IR_NONE);
        tier1_emit_test_node(&function, 3, IR_UITOFP, target, 1, BUSTER_IR_NONE);
        tier1_emit_test_node(&function, 4, IR_RET, IR_VOID, 3, BUSTER_IR_NONE);
        for (uint32_t source = 1; source <= 2; source += 1)
        {
            function.a[3] = source;
            Tier1SelectPlan plan;
            uint32_t failed = BUSTER_IR_NONE;
            const bool selected = tier1_select_plan(&function, NULL, &test->output, &test->scratch, &plan, &failed) == TIER1_SELECT_OK;
            tier1_emit_test_expect(test, selected, "select the unsigned dword conversion");
            if (selected)
            {
                const Tier1SelectHoles holes = tier1_select_holes(&plan, registers, 3);
                const Tier1SelectRecords result = tier1_select_expand(&holes);
                const bool clear = source == 1;
                const uint16_t form = tier1_select_float_forms(target == IR_F32 ? 4 : 8)->from_integer[1];
                // A parameter's conversion keeps the register path's zero-extending move; a loaded operand's folds into
                // FLOAT_CONVERT_LOAD, whose dword memory reads into the scratch and whose qword converts as signed.
                tier1_emit_test_expect(test, result.count == 3 &&
                                      result.records[0].form == X86_FORM_MOV_R32_RM32 && result.records[0].rm == (clear ? X86_REGISTER_RSI : X86_REGISTER_RDI) &&
                                      result.records[1].form == X86_FORM_XORPS_X_XM128 && result.records[2].form == form &&
                                      result.records[2].rm == BUSTER_TIER1_SELECT_SCRATCH,
                                      "an uncertified or folded I32 operand zero-extends through the scratch before signed qword conversion");
            }
            arena_pop_to(&test->output, 0);
        }
        arena_pop_to(&test->input, 0);
    }
}

#include "tier1_float_unsigned_truncation_test.c"

// One compile of a fixture (0 mixed, 1 the loop, 2 undefined operands, then the unsigned conversions), by one set of
// options, for test->allowed's target, run on the samples, or for an unsigned conversion on Tier 0's named values. At a
// target with the signature's EVEX form (#4235), its conversion is that form alone, and a truncation runs on
// tier1_float_truncation_edges' samples too.
static void tier1_float_compile(Tier1EmitTest* test, uint32_t fixture, bool rematerialize, uint32_t vector_mask, bool keep_pointer)
{
    IrFunction function;
    const bool conversion = fixture >= BUSTER_TIER1_FLOAT_UNSIGNED_FIRST;
    const uint32_t signature = conversion ? fixture - BUSTER_TIER1_FLOAT_UNSIGNED_FIRST : 0;
    const bool truncation = conversion && tier0_test_unsigned_to[signature] == BUSTER_TYPED_CLASS_U64;
    // The signature's bit of the target's unsigned qword forms (tier1_select_unsigned_qword_forms) and its form.
    const uint32_t form_bit = signature == 0 ? 2u : signature == 1 ? 1u : signature == 2 ? 8u : 4u;
    const uint16_t native_form = signature == 0 ? X86_FORM_VCVTUSI2SD_X_X_RM64 : signature == 1 ? X86_FORM_VCVTUSI2SS_X_X_RM64 :
                                 signature == 2 ? X86_FORM_VCVTTSD2USI_R64_XM64 : X86_FORM_VCVTTSS2USI_R64_XM32;
    const bool native = conversion && (tier1_select_unsigned_qword_forms(test->allowed) & form_bit) != 0;
    const char* text = conversion ? tier1_float_unsigned_texts[fixture - BUSTER_TIER1_FLOAT_UNSIGNED_FIRST] : tier1_float_undefined_text;
    const String8 parsed = { .pointer = (char*)text, .length = strlen(text) };
    const bool created = fixture == 0 ? tier1_float_mixed_function(&test->input, &function) : fixture == 1 ? tier1_float_loop_function(&test->input, &function) :
                                                                                            ir_parse(parsed, &test->input, &test->scratch, &function).error == IR_PARSE_OK;
    const bool valid = created && ir_verify(&function, &test->scratch, 0).error == IR_OK;
    tier1_emit_test_expect(test, valid, "the floating fixture is valid IR");
    IrDominance dominance;
    const bool dominated = valid && tier1_terminal_dominance(test, &function, &dominance);
    Tier1SelectPlan plan;
    uint32_t node = BUSTER_IR_NONE;
    const Tier1SelectError selected = dominated ? tier1_select_plan(&function, &dominance, &test->output, &test->scratch, &plan, &node) : TIER1_SELECT_ERROR_INVALID;
    tier1_emit_test_expect(test, selected == TIER1_SELECT_OK, "the floating fixture selects");
    if (selected != TIER1_SELECT_OK && dominated && test->failures < 20)
    {
        fprintf(stderr, "  float selection error=%u node=%u fixture=%u\n", selected, node, fixture);
    }
    const Tier1EmitOptions options = {
        .register_mask = tier1_liveness_register_mask(),
        .vector_register_mask = vector_mask,
        .rematerialize = rematerialize,
        .frame_flags = keep_pointer ? BUSTER_TIER1_FRAME_KEEP_POINTER : 0,
        .symbol_count = function.symbol_count,
    };
    Tier1EmitResult emitted;
    const uint64_t scratch_mark = test->scratch.length;
    const Tier1EmitError error = selected == TIER1_SELECT_OK ? tier1_emit_function(&plan, &options, test->allowed, &test->output, &test->scratch, &emitted, &node) : TIER1_EMIT_INVALID;
    tier1_emit_test_expect(test, error == TIER1_EMIT_OK && test->scratch.length == scratch_mark, "the floating fixture emits through the CFG consumer");
    if (error != TIER1_EMIT_OK && selected == TIER1_SELECT_OK && test->failures < 20)
    {
        fprintf(stderr, "  float emission error=%u node=%u fixture=%u remat=%u mask=%x pointer=%u\n", error, node, fixture, rematerialize, vector_mask, keep_pointer);
    }
    if (error == TIER1_EMIT_OK)
    {
        tier1_emit_test_expect(test, emitted.general, "a floating value takes the CFG consumer");
        tier1_emit_test_expect(test, tier1_emit_test_saves_loaded(&emitted) && tier1_emit_test_saves_seen(&emitted),
                               "every value a call stores, a floating one's xmm row among them, is loaded back (#1116)");
        tier1_emit_test_expect(test, tier1_emit_test_general_rows_used(&emitted), "a general call-save row is a register some call stores (#177)");
        test->vector_saves += emitted.prepared.vector_save_mask != 0;
        // Every floating value's register is an xmm one of the allowed: its fragments' registers are its class's.
        bool classes = true;
        for (uint32_t k = 0; k < emitted.cfg.intervals.count; k += 1)
        {
            const uint32_t value_node = emitted.value_nodes[emitted.cfg.intervals.values[k]];
            const bool floating = tier1_select_float_width(function.type[value_node]) != 0;
            classes &= floating == (emitted.cfg.intervals.classes[k] == BUSTER_TIER1_ALLOCATE_VECTOR);
            for (uint32_t f = emitted.cfg.allocation.fragment_offsets[k]; floating && f < emitted.cfg.allocation.fragment_offsets[k + 1]; f += 1)
            {
                const uint32_t allowed = vector_mask != 0 ? vector_mask : BUSTER_TIER1_EMIT_VECTOR_REGISTERS;
                classes &= emitted.cfg.allocation.kinds[f] != BUSTER_TIER1_ALLOCATE_REGISTER || ((allowed >> emitted.cfg.allocation.registers[f]) & 1) != 0;
            }
        }
        tier1_emit_test_expect(test, classes, "floating values are the vector class's, in the allowed xmm registers");
        if (conversion)
        {
            // The target's EVEX form replaces the software sequence (its cmovns or cmovae) where it has it, and only there.
            const uint16_t sequence_form = truncation ? X86_FORM_CMOVAE_R64_RM64 : X86_FORM_CMOVNS_R64_RM64;
            uint32_t forms = 0;
            uint32_t sequences = 0;
            for (uint32_t r = 0; r < emitted.code.count; r += 1)
            {
                forms += emitted.code.records[r].form == native_form;
                sequences += emitted.code.records[r].form == sequence_form;
            }
            tier1_emit_test_expect(test, forms == (native ? 1u : 0u) && sequences == (native ? 0u : 1u), "an unsigned I64's conversion is the target's single EVEX form or the software sequence");
            if (native && truncation && !keep_pointer)
            {
                // #4235: clang's code, the truncation into rax and the return, 7 bytes.
                const X86Instruction* records = emitted.code.records;
                uint8_t machine[BUSTER_X86_ENCODER_CAPACITY(2)];
                const bool alone = emitted.code.count == 2 && records[0].form == native_form && records[0].reg == X86_REGISTER_RAX && records[0].rm == 0 && records[1].form == X86_FORM_RET;
                const int64_t size = alone ? x86_encode(records, 2, machine, sizeof(machine), 0, 0) : 0;
                tier1_emit_test_expect(test, alone && size == 7, "an unsigned I64's truncation at a target with its EVEX form is that form into rax and the return, 7 bytes");
            }
        }
        void* executable = MAP_FAILED;
        uint64_t bytes = 0;
        tier1_float_misaligned = 0;
        if (tier1_emit_test_load(test, &emitted.code, &executable, &bytes))
        {
            uint64_t random = UINT64_C(0x6a09e667f3bcc909) ^ ((uint64_t)vector_mask << 8) ^ (rematerialize ? 2 : 0) ^ (keep_pointer ? 4 : 0) ^ ((uint64_t)fixture << 40);
            const uint32_t samples = conversion ? 0 : BUSTER_TIER1_FLOAT_SAMPLES;
            for (uint32_t sample = 0; sample < samples; sample += 1)
            {
                if (fixture == 0)
                {
                    double values[8];
                    for (uint32_t v = 0; v < 8; v += 1)
                    {
                        values[v] = tier1_float_value(&random, false);
                    }
                    // Equal, unordered and signed-zero samples among the random ones.
                    const double c = sample == 0 ? values[0] : sample == 1 ? __builtin_nan("") : values[1];
                    const double h = sample == 2 ? 0.0 : values[5];
                    const int64_t n = (int64_t)tier1_emit_test_random(&random);
                    const int32_t k = (int32_t)tier1_emit_test_random(&random);
                    const float b = (float)(tier1_float_value(&random, true) / 4096.0);
                    const float e = (float)tier1_float_value(&random, false);
                    const float j = (float)tier1_float_value(&random, false) / 512.0f + 1.0f;
                    uint8_t expected[BUSTER_TIER1_FLOAT_OUT_BYTES];
                    uint8_t actual[BUSTER_TIER1_FLOAT_OUT_BYTES];
                    memset(expected, 0xa5, sizeof(expected));
                    memset(actual, 0xa5, sizeof(actual));
                    const double oracle = tier1_float_mixed_oracle(values[0], n, b, c, k, values[2], e, values[3], values[4] == 0.0 ? 1.0 : values[4], h, values[6], j, expected);
                    const double got = tier1_float_call_mixed(executable, values[0], n, b, c, k, values[2], e, values[3], values[4] == 0.0 ? 1.0 : values[4], h, values[6], j, actual);
                    const bool same = tier1_float_same(oracle, got) && memcmp(expected, actual, sizeof(expected)) == 0;
                    if (!same && test->failures < 20)
                    {
                        uint32_t first = 0;
                        while (first < sizeof(expected) && expected[first] == actual[first])
                        {
                            first += 1;
                        }
                        fprintf(stderr, "  float mixed remat=%u mask=%x pointer=%u sample=%u result %a vs %a, first differing byte %u\n", rematerialize, vector_mask, keep_pointer, sample, got, oracle, first);
                    }
                    tier1_emit_test_expect(test, same, "every floating rule's result is C's, bit for bit");
                }
                else if (fixture == 2)
                {
                    double elements[BUSTER_TIER1_FLOAT_ELEMENTS];
                    for (uint32_t v = 0; v < BUSTER_TIER1_FLOAT_ELEMENTS; v += 1)
                    {
                        elements[v] = tier1_float_value(&random, false) / 256.0;
                    }
                    const int64_t n = sample % (BUSTER_TIER1_FLOAT_ELEMENTS + 1);
                    const double oracle = tier1_float_undefined_oracle(elements, n);
                    const double got = tier1_float_call_undefined(executable, elements, n);
                    if (!tier1_float_same(oracle, got) && test->failures < 20)
                    {
                        fprintf(stderr, "  float undefined remat=%u mask=%x pointer=%u n=%" PRId64 " result %a vs %a\n", rematerialize, vector_mask, keep_pointer, n, got, oracle);
                    }
                    tier1_emit_test_expect(test, tier1_float_same(oracle, got), "phis with undefined operands give C's result, bit for bit");
                }
                else
                {
                    double elements[BUSTER_TIER1_FLOAT_ELEMENTS];
                    for (uint32_t v = 0; v < BUSTER_TIER1_FLOAT_ELEMENTS; v += 1)
                    {
                        elements[v] = (sample + v) % 5 == 0 ? __builtin_nan("") : tier1_float_value(&random, false) / 256.0;
                    }
                    const int64_t n = sample % (BUSTER_TIER1_FLOAT_ELEMENTS + 1);
                    const double scale = tier1_float_value(&random, false) / 16.0;
                    const double oracle = tier1_float_loop_oracle(elements, n, scale);
                    const double got = tier1_float_call_loop(executable, elements, n, scale);
                    if (!tier1_float_same(oracle, got) && test->failures < 20)
                    {
                        fprintf(stderr, "  float loop remat=%u mask=%x pointer=%u n=%" PRId64 " result %a vs %a\n", rematerialize, vector_mask, keep_pointer, n, got, oracle);
                    }
                    tier1_emit_test_expect(test, tier1_float_same(oracle, got), "floating phis, branches, calls and their saves give C's result, bit for bit");
                }
            }
            if (conversion)
            {
                tier1_float_unsigned_run(test, executable, signature, rematerialize, vector_mask, keep_pointer);
            }
            if (native && truncation)
            {
                tier1_float_truncation_edges(test, executable, signature == 2 ? 8 : 4, 8);
            }
            tier1_emit_test_expect(test, tier1_float_misaligned == 0, "every call keeps the stack 16 bytes aligned");
        }
        if (executable != MAP_FAILED)
        {
            munmap(executable, bytes);
        }
    }
    arena_pop_to(&test->output, 0);
    arena_pop_to(&test->scratch, 0);
    arena_pop_to(&test->input, 0);
}

// Each precision, target bits and address shape: a base and displacement (the memory kind's Zen 5 row) or a scaled index
// too (the indexed kind's), whose every record has measured Zen 5 costs (#3776).
static void tier1_float_unsigned_dword_memory(Tier1EmitTest* test)
{
    for (uint32_t width = 4; width <= 8; width += 4)
    {
        for (uint32_t allowed = 0; allowed < 4; allowed += 1)
        {
            for (uint32_t indexed = 0; indexed < 2; indexed += 1)
            {
                const Tier1SelectHoles holes =
                {
                    .rule = TIER1_RULE_FLOAT_CONVERT_LOAD,
                    .condition = BUSTER_TIER1_FLOAT_FROM_UNSIGNED,
                    .width = (uint8_t)width,
                    .source_width = 4,
                    .destination = BUSTER_TIER1_EMIT_VECTOR_LOCATION + 7,
                    .unsigned_dword_memory_forms = (uint8_t)allowed,
                    .memory = { .rm = X86_REGISTER_RDI, .index = indexed ? X86_REGISTER_RSI : 0, .mode = indexed ? BUSTER_X86_MEMORY_BASE_INDEX(2) : BUSTER_X86_MEMORY_BASE, .displacement = -13 },
                };
                const bool direct = (allowed & (width == 4 ? 1u : 2u)) != 0;
                const Tier1SelectRecords code = tier1_select_expand(&holes);
                const uint32_t convert = direct ? 1 : 2;
                const X86Instruction memory = code.records[direct ? 1 : 0];
                const X86Instruction conversion = code.records[convert];
                const uint16_t form = direct ? (width == 4 ? X86_FORM_VCVTUSI2SS_X_X_RM32 : X86_FORM_VCVTUSI2SD_X_X_RM32) :
                                             tier1_select_float_forms(width)->from_integer[1];
                tier1_emit_test_expect(test, code.count == convert + 1 && conversion.form == form && conversion.reg == 7,
                                       "an unsigned dword memory conversion observes the requested precision's form");
                tier1_emit_test_expect(test, memory.mode == holes.memory.mode && memory.rm == X86_REGISTER_RDI && memory.index == holes.memory.index && memory.displacement == -13,
                                       "the sole dword read preserves the original base, scaled index and displacement");
                tier1_emit_test_expect(test, code.records[convert - 1].form == X86_FORM_XORPS_X_XM128 && code.records[convert - 1].reg == 7 &&
                                             (direct ? conversion.vvvv == 7 : memory.form == X86_FORM_MOV_R32_RM32 && memory.reg == BUSTER_TIER1_SELECT_SCRATCH && conversion.rm == BUSTER_TIER1_SELECT_SCRATCH),
                                       "EVEX reads the zeroed merge source and baseline widens through reserved scratch");
                tier1_emit_test_expect(test, x86_zen5_missing(code.records, code.count, BUSTER_X86_COST_ALL_COLUMNS) == 0, "the unsigned dword memory conversion has measured Zen 5 costs");
            }
        }
    }
}

// The real target can admit each form independently: bits 0 and 1 a qword's conversions to float and double, bits 2 and
// 3 the truncations from them to a qword (#4235), and bits 4 and 5 to a dword (#4271). A register conversion uses neither
// embedded rounding nor a mask, and preserves the software path on targets lacking its form. A native truncation reads
// any of the 32 xmm registers and writes only its integer destination.
static void tier1_float_unsigned_i64_forms(Tier1EmitTest* test)
{
    for (uint32_t mask = 0; mask < 64; mask += 1)
    {
        for (uint32_t width = 4; width <= 8; width += 4)
        {
            const Tier1SelectHoles holes = { .rule = TIER1_RULE_FLOAT_CONVERT_WIDE, .scale = BUSTER_TIER1_FLOAT_FROM_UNSIGNED,
                .source_width = 8, .width = (uint8_t)width, .left = X86_REGISTER_R9, .destination = BUSTER_TIER1_EMIT_VECTOR_LOCATION + 7,
                .unsigned_i64_float_forms = (uint8_t)mask };
            X86Instruction rows[32];
            const uint32_t count = tier1_select_fixed(&holes, rows);
            const bool hardware = (mask & (width == 4 ? 1u : 2u)) != 0;
            const uint16_t form = width == 4 ? X86_FORM_VCVTUSI2SS_X_X_RM64 : X86_FORM_VCVTUSI2SD_X_X_RM64;
            tier1_emit_test_expect(test, !hardware || x86_zen5_missing(rows, count, BUSTER_X86_COST_ALL_COLUMNS) == 0, "the emitted unsigned conversion has measured Zen 5 costs");
            tier1_emit_test_expect(test, hardware ? count == 2 && rows[0].form == X86_FORM_XORPS_X_XM128 &&
                                   rows[0].reg == 7 && rows[0].rm == 7 && rows[1].form == form &&
                                   rows[1].reg == 7 && rows[1].vvvv == 7 && rows[1].rm == X86_REGISTER_R9 :
                                   count > 2 && rows[count - 1].form != form,
                                   "only the admitted unsigned qword register conversion replaces the software sequence");
            const Tier1SelectHoles truncation = { .rule = TIER1_RULE_FLOAT_CONVERT_WIDE, .scale = BUSTER_TIER1_FLOAT_TO_UNSIGNED,
                .source_width = (uint8_t)width, .width = 8, .left = BUSTER_TIER1_EMIT_VECTOR_LOCATION + 23, .destination = X86_REGISTER_R9,
                .unsigned_i64_float_forms = (uint8_t)mask };
            const uint32_t truncated = tier1_select_fixed(&truncation, rows);
            const bool truncates = (mask & (width == 4 ? 4u : 8u)) != 0;
            const uint16_t truncation_form = width == 4 ? X86_FORM_VCVTTSS2USI_R64_XM32 : X86_FORM_VCVTTSD2USI_R64_XM64;
            bool software = true;
            for (uint32_t r = 0; r < truncated; r += 1)
            {
                software &= rows[r].form != truncation_form;
            }
            tier1_emit_test_expect(test, truncates ? truncated == 1 && rows[0].form == truncation_form && rows[0].reg == X86_REGISTER_R9 && rows[0].rm == 23 &&
                                   rows[0].mode == 0 : truncated > 2 && software,
                                   "only the admitted unsigned qword register truncation replaces the software sequence");
            const Tier1SelectHoles dword =
            {
                .rule = TIER1_RULE_FLOAT_CONVERT,
                .scale = BUSTER_TIER1_FLOAT_TO_UNSIGNED,
                .source_width = (uint8_t)width,
                .width = 4,
                .left = BUSTER_TIER1_EMIT_VECTOR_LOCATION + 23,
                .destination = X86_REGISTER_R9,
                .unsigned_i64_float_forms = (uint8_t)mask,
            };
            const Tier1SelectRecords converted = tier1_select_expand(&dword);
            const bool native_dword = (mask & (width == 4 ? 16u : 32u)) != 0;
            const uint16_t dword_form = native_dword ? (width == 4 ? X86_FORM_VCVTTSS2USI_R32_XM32 : X86_FORM_VCVTTSD2USI_R32_XM64) : tier1_select_float_forms(width)->to_integer[1];
            tier1_emit_test_expect(test, converted.count == 1 && converted.records[0].form == dword_form && converted.records[0].reg == X86_REGISTER_R9 && converted.records[0].rm == 23 && converted.records[0].mode == 0,
                                   "only the admitted unsigned dword register truncation replaces the signed qword conversion");
        }
    }
}

static void tier1_float_conversion_loads(Tier1EmitTest* test)
{
    const IrSizes sizes = { .instruction_count = 6, .block_count = 1, .parameter_count = 2, .address_count = 1 };
    const struct
    {
        uint8_t op;
        uint8_t source;
        uint8_t target;
    } cases[] = {
        { IR_SITOFP, IR_I32, IR_F32 }, { IR_SITOFP, IR_I64, IR_F32 },
        { IR_SITOFP, IR_I32, IR_F64 }, { IR_SITOFP, IR_I64, IR_F64 },
        { IR_FPTOSI, IR_F32, IR_I32 }, { IR_FPTOSI, IR_F32, IR_I64 },
        { IR_FPTOSI, IR_F64, IR_I32 }, { IR_FPTOSI, IR_F64, IR_I64 },
        { IR_FPTOUI, IR_F32, IR_I32 }, { IR_FPTOUI, IR_F64, IR_I32 },
    };
    for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(cases); k += 1)
    {
        const bool from_integer = cases[k].op == IR_SITOFP;
        const uint32_t source = cases[k].source;
        const uint32_t target = cases[k].target;
        const uint8_t registers[] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RDX,
                                      from_integer ? X86_REGISTER_RAX : BUSTER_TIER1_EMIT_VECTOR_LOCATION + 3, from_integer ? BUSTER_TIER1_EMIT_VECTOR_LOCATION + 4 : X86_REGISTER_R9, 0 };
        IrFunction function;
        const bool created = ir_create(&test->input, &sizes, &function) == IR_OK;
        tier1_emit_test_expect(test, created, "create a scalar conversion with a loaded operand");
        if (created)
        {
            function.result_type = (uint8_t)target;
            function.block_offsets[1] = 6;
            function.parameter_types[0] = IR_PTR;
            function.parameter_types[1] = IR_I64;
            tier1_emit_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 2, IR_ADDRESS, IR_PTR, 0, 1);
            function.c[2] = 0;
            tier1_emit_test_node(&function, 3, IR_LOAD, source, 2, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 4, cases[k].op, target, 3, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 5, IR_RET, IR_VOID, 4, BUSTER_IR_NONE);
            for (uint32_t address = 0; address <= 4; address += 1)
            {
                const uint8_t shift = address == 0 ? 0 : (uint8_t)(address - 1);
                function.b[2] = address == 0 ? BUSTER_IR_NONE : 1;
                function.addresses[0] = (IrAddress){ .offset = -7, .scale = (uint8_t)(1u << shift) };
                for (uint32_t observable = 0; observable <= 1; observable += 1)
                {
                    function.flags[3] = observable != 0 ? BUSTER_IR_VOLATILE : 0;
                    Tier1SelectPlan plan;
                    uint32_t failed = BUSTER_IR_NONE;
                    const bool selected = tier1_select_plan(&function, 0, &test->output, &test->scratch, &plan, &failed) == TIER1_SELECT_OK;
                    tier1_emit_test_expect(test, selected, "select the loaded scalar conversion");
                    if (selected)
                    {
                        const Tier1SelectHoles holes = tier1_select_holes(&plan, registers, 4);
                        const Tier1SelectRecords records = tier1_select_expand(&holes);
                        const X86Instruction record = records.records[from_integer ? 1 : 0];
                        const bool memory = (record.mode & BUSTER_X86_MODE_MEMORY) != 0;
                        const uint16_t form = from_integer ? tier1_select_float_forms(target == IR_F32 ? 4 : 8)->from_integer[source == IR_I64] :
                                                             tier1_select_float_forms(source == IR_F32 ? 4 : 8)->to_integer[target == IR_I64 || cases[k].op == IR_FPTOUI];
                        tier1_emit_test_expect(test, records.count == (from_integer ? 2 : 1) && record.form == form && record.reg == (from_integer ? 4 : X86_REGISTER_R9),
                                               "convert at the original register width directly into the destination");
                        tier1_emit_test_expect(test, !from_integer || (records.records[0].form == X86_FORM_XORPS_X_XM128 && records.records[0].reg == record.reg),
                                               "clear the upper-lane dependency of an integer-to-float conversion");
                        tier1_emit_test_expect(test, memory == (observable == 0) && (plan.covered[3] != 0) == memory,
                                               "fold an ordinary load and preserve a volatile load at its original node");
                        if (memory)
                        {
                            tier1_emit_test_expect(test, !from_integer || x86_zen5_missing(records.records, records.count, BUSTER_X86_COST_ALL_COLUMNS) == 0, "the signed memory conversion has measured Zen 5 costs");
                            const uint8_t mode = address == 0 ? BUSTER_X86_MEMORY_BASE : BUSTER_X86_MEMORY_BASE_INDEX(shift);
                            tier1_emit_test_expect(test, record.mode == mode && record.rm == X86_REGISTER_RDI && (address == 0 || record.index == X86_REGISTER_RSI) && record.displacement == -7,
                                                   "convert from the selected base, index, scale and displacement");
                        }
                    }
                    arena_pop_to(&test->output, 0);
                }
            }
        }
        arena_pop_to(&test->input, 0);
    }
}

static void tier1_float_fma_addend_addresses(Tier1EmitTest* test)
{
    const IrSizes sizes = { .instruction_count = 8, .block_count = 1, .parameter_count = 4, .address_count = 1 };
    for (uint32_t type = IR_F32; type <= IR_F64; type += 1)
    {
        IrFunction function;
        const bool created = ir_create(&test->input, &sizes, &function) == IR_OK;
        tier1_emit_test_expect(test, created, "create a scalar FMA with an addressed addend");
        if (created)
        {
            function.result_type = (uint8_t)type;
            function.block_offsets[1] = 8;
            function.parameter_types[0] = IR_PTR;
            function.parameter_types[1] = IR_I64;
            function.parameter_types[2] = (uint8_t)type;
            function.parameter_types[3] = (uint8_t)type;
            tier1_emit_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 2, IR_PARAM, type, 2, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 3, IR_PARAM, type, 3, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 4, IR_ADDRESS, IR_PTR, 0, 1);
            function.c[4] = 0;
            tier1_emit_test_node(&function, 5, IR_LOAD, type, 4, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 6, IR_FMA, type, 2, 3);
            function.c[6] = 5;
            tier1_emit_test_node(&function, 7, IR_RET, IR_VOID, 6, BUSTER_IR_NONE);
            for (uint32_t address = 0; address <= 4; address += 1)
            {
                const uint8_t shift = address == 0 ? 0 : (uint8_t)(address - 1);
                function.b[4] = address == 0 ? BUSTER_IR_NONE : 1;
                function.addresses[0] = (IrAddress){ .offset = -7, .scale = (uint8_t)(1u << shift) };
                Tier1SelectPlan plan;
                uint32_t failed = BUSTER_IR_NONE;
                const bool selected = tier1_select_plan(&function, 0, &test->output, &test->scratch, &plan, &failed) == TIER1_SELECT_OK;
                tier1_emit_test_expect(test, selected, "select a folded FMA addend address");
                for (uint8_t x = 1; selected && x <= 3; x += 1)
                {
                    const uint8_t registers[8] = { X86_REGISTER_RDI, X86_REGISTER_RSI, BUSTER_TIER1_EMIT_VECTOR_LOCATION + 1, BUSTER_TIER1_EMIT_VECTOR_LOCATION + 2, X86_REGISTER_RDX,
                                                   BUSTER_TIER1_EMIT_VECTOR_LOCATION + 3, (uint8_t)(BUSTER_TIER1_EMIT_VECTOR_LOCATION + x), 0 };
                    const Tier1SelectHoles holes = tier1_select_holes(&plan, registers, 6);
                    const Tier1SelectRecords records = tier1_select_expand(&holes);
                    const bool separate = x == 1;
                    const uint32_t at = x == 3 ? 1u : 0u;
                    const X86Instruction memory = records.records[at];
                    const uint16_t form = separate ? tier1_select_class_forms(type == IR_F32 ? 4 : 8, tier1_select_holes_encoding(&holes))->load :
                                                     (type == IR_F32 ? X86_FORM_VFMADD213SS_X_X_XM32 : X86_FORM_VFMADD213SD_X_X_XM64);
                    const uint8_t mode = address == 0 ? BUSTER_X86_MEMORY_BASE : BUSTER_X86_MEMORY_BASE_INDEX(shift);
                    tier1_emit_test_expect(test, plan.covered[4] && plan.covered[5] && records.count == (x == 2 ? 1u : 2u) &&
                                          memory.form == form && memory.rm == X86_REGISTER_RDI && memory.mode == mode &&
                                          (address == 0 || memory.index == X86_REGISTER_RSI) && memory.displacement == -7,
                                          "the actual addend load keeps its base, index, scale and displacement");
                }
                arena_pop_to(&test->output, 0);
            }
        }
        arena_pop_to(&test->input, 0);
    }
}

// A load in the first factor can use the existing 132/231 memory forms only when the
// register factor cannot supply a competing NaN. The addend remains the original addend.
static void tier1_float_first_fma_load(Tier1EmitTest* test)
{
    const IrSizes sizes = { .instruction_count = 8, .block_count = 1, .parameter_count = 3, .constant_count = 1 };
    for (uint32_t type = IR_F32; type <= IR_F64; type += 1)
    {
        IrFunction function;
        const bool created = ir_create(&test->input, &sizes, &function) == IR_OK;
        tier1_emit_test_expect(test, created, "create a scalar FMA with a loaded first factor");
        for (uint32_t shape = 0; created && shape < 10; shape += 1)
        {
            const uint64_t bits32[] = { 0x3fa00000, 0xff800000, 0x7fc11234, 0xff800001 };
            const uint64_t bits64[] = { UINT64_C(0x3ff4000000000000), UINT64_C(0xfff0000000000000),
                                        UINT64_C(0x7ff8000000001234), UINT64_C(0xfff0000000000001) };
            function.result_type = (uint8_t)type;
            function.block_offsets[1] = 8;
            function.parameter_types[0] = IR_PTR;
            function.parameter_types[2] = (uint8_t)type;
            tier1_emit_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE);
            function.parameter_types[1] = shape == 6 ? (uint8_t)type : IR_I32;
            tier1_emit_test_node(&function, 1, IR_PARAM, function.parameter_types[1], 1, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 2, IR_PARAM, type, 2, BUSTER_IR_NONE);
            if (shape < 4 || shape >= 7)
            {
                const uint32_t literal = shape < 4 ? shape : 0;
                function.constants[0].low = type == IR_F32 ? bits32[literal] : bits64[literal];
                tier1_emit_test_node(&function, 3, IR_CONST, type, 0, BUSTER_IR_NONE);
            }
            else
            {
                const uint32_t operation = shape == 4 ? IR_SITOFP : shape == 5 ? IR_UITOFP : IR_COPY;
                tier1_emit_test_node(&function, 3, operation, type, 1, BUSTER_IR_NONE);
            }
            tier1_emit_test_node(&function, 4, IR_LOAD, type, 0, BUSTER_IR_NONE);
            function.flags[4] = shape == 7 ? BUSTER_IR_VOLATILE : 0;
            if (shape == 9)
            {
                tier1_emit_test_node(&function, 5, IR_STORE, IR_VOID, 0, 2);
            }
            else
            {
                tier1_emit_test_node(&function, 5, IR_COPY, type, shape == 8 ? 4 : 2, BUSTER_IR_NONE);
            }
            tier1_emit_test_node(&function, 6, IR_FMA, type, 4, 3);
            function.c[6] = 2;
            tier1_emit_test_node(&function, 7, IR_RET, IR_VOID, 6, BUSTER_IR_NONE);
            Tier1SelectPlan plan;
            uint32_t failed = BUSTER_IR_NONE;
            const bool selected = tier1_select_plan(&function, 0, &test->output, &test->scratch, &plan, &failed) == TIER1_SELECT_OK;
            tier1_emit_test_expect(test, selected, "select the scalar FMA first-factor alternatives");
            if (selected)
            {
                const bool fold = shape < 2 || shape == 4 || shape == 5;
                const Tier1SelectPattern pattern = plan.patterns[6];
                tier1_emit_test_expect(test, (pattern.rule == TIER1_RULE_FLOAT_FMA_LOAD) == fold && (plan.covered[4] != 0) == fold &&
                                       (!fold || (pattern.values[0] == 3 && pattern.values[1] == 2 && pattern.condition == 0)),
                                       "only a non-NaN register factor allows the first load to occupy r/m");
            }
            arena_pop_to(&test->output, 0);
        }
        arena_pop_to(&test->input, 0);
    }
}

static void tier1_float_fma_loads(Tier1EmitTest* test)
{
    const IrSizes sizes = { .instruction_count = 7, .block_count = 1, .parameter_count = 3, .constant_count = 1 };
    for (uint32_t type = IR_F32; type <= IR_F64; type += 1)
    {
        IrFunction function;
        const bool created = ir_create(&test->input, &sizes, &function) == IR_OK;
        tier1_emit_test_expect(test, created, "create a scalar FMA with a loaded operand");
        for (uint32_t shape = 0; created && shape < 8; shape += 1)
        {
            function.result_type = (uint8_t)type;
            function.block_offsets[1] = 7;
            function.parameter_types[0] = IR_PTR;
            function.parameter_types[1] = (uint8_t)type;
            function.parameter_types[2] = (uint8_t)type;
            tier1_emit_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 1, IR_PARAM, type, 1, BUSTER_IR_NONE);
            if (shape >= 6)
            {
                function.constants[0].low = type == IR_F32 ? (shape == 6 ? UINT32_C(0x3fc00000) : UINT32_C(0x7fc12345)) :
                                                            (shape == 6 ? UINT64_C(0x3ff8000000000000) : UINT64_C(0x7ff8123456789abc));
                tier1_emit_test_node(&function, 1, IR_CONST, type, 0, BUSTER_IR_NONE);
            }
            tier1_emit_test_node(&function, 2, IR_PARAM, type, 2, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 3, IR_LOAD, type, 0, BUSTER_IR_NONE);
            function.flags[3] = shape == 1 ? BUSTER_IR_VOLATILE : 0;
            if (shape == 4)
            {
                tier1_emit_test_node(&function, 4, IR_STORE, IR_VOID, 0, 2);
            }
            else
            {
                tier1_emit_test_node(&function, 4, IR_COPY, type, shape == 5 ? 3 : 1, BUSTER_IR_NONE);
            }
            tier1_emit_test_node(&function, 5, IR_FMA, type, shape == 2 ? 3 : 1, shape == 2 ? 1 : (shape == 3 || shape >= 6) ? 2 : 3);
            function.c[5] = shape == 3 || shape >= 6 ? 3 : 2;
            tier1_emit_test_node(&function, 6, IR_RET, IR_VOID, 5, BUSTER_IR_NONE);
            Tier1SelectPlan plan;
            uint32_t failed = BUSTER_IR_NONE;
            const bool selected = tier1_select_plan(&function, 0, &test->output, &test->scratch, &plan, &failed) == TIER1_SELECT_OK;
            tier1_emit_test_expect(test, selected, "select scalar FMA load alternatives");
            if (selected)
            {
                const bool folded = plan.patterns[5].rule == TIER1_RULE_FLOAT_FMA_LOAD;
                const bool addend = shape == 3 || shape >= 6;
                tier1_emit_test_expect(test, folded == (shape == 0 || addend) && (plan.covered[3] != 0) == folded,
                                      "only an eligible second multiplicand or addend becomes a memory operand");
                for (uint8_t x = 1; folded && addend && x <= 3; x += 1)
                {
                    const uint8_t registers[7] = { X86_REGISTER_RDI, BUSTER_TIER1_EMIT_VECTOR_LOCATION + 1, BUSTER_TIER1_EMIT_VECTOR_LOCATION + 2, BUSTER_TIER1_EMIT_VECTOR_LOCATION + 3,
                                                   BUSTER_TIER1_EMIT_VECTOR_LOCATION + 4, (uint8_t)(BUSTER_TIER1_EMIT_VECTOR_LOCATION + x), 0 };
                    const Tier1SelectHoles holes = tier1_select_holes(&plan, registers, 5);
                    const Tier1SelectRecords records = tier1_select_expand(&holes);
                    const bool keep_a = x == 1 && shape != 6;
                    const X86Instruction fma = records.records[records.count - 1];
                    const uint16_t form = type == IR_F32 ? (keep_a ? X86_FORM_VFMADD132SS_X_X_XM32 : X86_FORM_VFMADD213SS_X_X_XM32) :
                                                           (keep_a ? X86_FORM_VFMADD132SD_X_X_XM64 : X86_FORM_VFMADD213SD_X_X_XM64);
                    tier1_emit_test_expect(test, records.count == (x == 2 || (x == 1 && !keep_a) ? 1u : 2u) && fma.form == form && fma.reg == x &&
                                          fma.vvvv == (keep_a ? BUSTER_TIER1_SELECT_FLOAT_SCRATCH : x == 1 ? 2 : 1) &&
                                          fma.mode == (keep_a ? BUSTER_X86_REGISTER_DIRECT : BUSTER_X86_MEMORY_BASE) &&
                                          fma.rm == (keep_a ? 2 : X86_REGISTER_RDI), "the loaded addend keeps its mathematical operand position");
                }
                for (uint8_t x = 1; folded && !addend && x <= 3; x += 1)
                {
                    const uint8_t registers[7] = { X86_REGISTER_RDI, BUSTER_TIER1_EMIT_VECTOR_LOCATION + 1, BUSTER_TIER1_EMIT_VECTOR_LOCATION + 2, BUSTER_TIER1_EMIT_VECTOR_LOCATION + 3,
                                                   BUSTER_TIER1_EMIT_VECTOR_LOCATION + 4, (uint8_t)(BUSTER_TIER1_EMIT_VECTOR_LOCATION + x), 0 };
                    const Tier1SelectHoles holes = tier1_select_holes(&plan, registers, 5);
                    const Tier1SelectRecords records = tier1_select_expand(&holes);
                    const bool copy = x == 3;
                    const uint16_t form = type == IR_F32 ? (x == 1 ? X86_FORM_VFMADD132SS_X_X_XM32 : X86_FORM_VFMADD231SS_X_X_XM32) :
                                                          (x == 1 ? X86_FORM_VFMADD132SD_X_X_XM64 : X86_FORM_VFMADD231SD_X_X_XM64);
                    const X86Instruction fma = records.records[copy];
                    tier1_emit_test_expect(test, records.count == 1u + copy && fma.form == form && fma.reg == x && fma.vvvv == (x == 1 ? 2 : 1) &&
                                          fma.rm == X86_REGISTER_RDI && fma.mode == BUSTER_X86_MEMORY_BASE, "132 and 231 preserve a, b, c for every destination");
                    tier1_emit_test_expect(test, !copy || (records.records[0].form == X86_FORM_MOVAPS_X_XM && records.records[0].reg == x && records.records[0].rm == 2), "a fresh FMA destination starts with the addend");
                }
            }
            arena_pop_to(&test->output, 0);
        }
        arena_pop_to(&test->input, 0);
    }
}

static void tier1_float_fma_factor_addresses(Tier1EmitTest* test)
{
    const IrSizes sizes = { .instruction_count = 8, .block_count = 1, .parameter_count = 4, .address_count = 1 };
    for (uint32_t type = IR_F32; type <= IR_F64; type += 1)
    {
        IrFunction function;
        const bool created = ir_create(&test->input, &sizes, &function) == IR_OK;
        tier1_emit_test_expect(test, created, "create a scalar FMA with an addressed factor");
        if (created)
        {
            function.result_type = (uint8_t)type;
            function.block_offsets[1] = 8;
            function.parameter_types[0] = IR_PTR;
            function.parameter_types[1] = IR_I64;
            function.parameter_types[2] = (uint8_t)type;
            function.parameter_types[3] = (uint8_t)type;
            tier1_emit_test_node(&function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 2, IR_PARAM, type, 2, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 3, IR_PARAM, type, 3, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 4, IR_ADDRESS, IR_PTR, 0, 1);
            function.c[4] = 0;
            tier1_emit_test_node(&function, 5, IR_LOAD, type, 4, BUSTER_IR_NONE);
            tier1_emit_test_node(&function, 6, IR_FMA, type, 2, 5);
            function.c[6] = 3;
            tier1_emit_test_node(&function, 7, IR_RET, IR_VOID, 6, BUSTER_IR_NONE);
            for (uint32_t address = 0; address <= 4; address += 1)
            {
                const uint8_t shift = address == 0 ? 0 : (uint8_t)(address - 1);
                function.b[4] = address == 0 ? BUSTER_IR_NONE : 1;
                function.addresses[0] = (IrAddress){ .offset = -7, .scale = (uint8_t)(1u << shift) };
                Tier1SelectPlan plan;
                uint32_t failed = BUSTER_IR_NONE;
                const bool selected = tier1_select_plan(&function, 0, &test->output, &test->scratch, &plan, &failed) == TIER1_SELECT_OK;
                tier1_emit_test_expect(test, selected, "select a folded FMA factor address");
                for (uint8_t x = 1; selected && x <= 3; x += 1)
                {
                    const uint8_t registers[8] = { X86_REGISTER_RDI, X86_REGISTER_RSI, BUSTER_TIER1_EMIT_VECTOR_LOCATION + 1, BUSTER_TIER1_EMIT_VECTOR_LOCATION + 2, X86_REGISTER_RDX,
                                                   BUSTER_TIER1_EMIT_VECTOR_LOCATION + 3, (uint8_t)(BUSTER_TIER1_EMIT_VECTOR_LOCATION + x), 0 };
                    const Tier1SelectHoles holes = tier1_select_holes(&plan, registers, 6);
                    const Tier1SelectRecords records = tier1_select_expand(&holes);
                    const X86Instruction memory = records.records[x == 3];
                    const uint16_t form = type == IR_F32 ? (x == 1 ? X86_FORM_VFMADD132SS_X_X_XM32 : X86_FORM_VFMADD231SS_X_X_XM32) :
                                                          (x == 1 ? X86_FORM_VFMADD132SD_X_X_XM64 : X86_FORM_VFMADD231SD_X_X_XM64);
                    const uint8_t mode = address == 0 ? BUSTER_X86_MEMORY_BASE : BUSTER_X86_MEMORY_BASE_INDEX(shift);
                    tier1_emit_test_expect(test, x86_zen5_missing(records.records, records.count, BUSTER_X86_COST_ALL_COLUMNS) == 0, "the emitted factor load has measured Zen 5 costs");
                    tier1_emit_test_expect(test, plan.covered[4] && plan.covered[5] && records.count == (x == 3 ? 2u : 1u) &&
                                          memory.form == form && memory.rm == X86_REGISTER_RDI && memory.mode == mode &&
                                          (address == 0 || memory.index == X86_REGISTER_RSI) && memory.displacement == -7,
                                          "the actual factor load keeps its base, index, scale and displacement");
                }
                arena_pop_to(&test->output, 0);
            }
        }
        arena_pop_to(&test->input, 0);
    }
}

#include "tier1_float_resize_load_test.c"
#include "tier1_float_unsigned_qword_load_test.c"
#include "tier1_float_constant_conversion_test.c"

// The unsigned conversions' fixtures, by every set of options, for targets above the baseline: x86-64-v3, which keeps the
// software sequences, and x86-64-v4 and znver5, whose EVEX forms replace all six (#4235's and #4271's truncations among them).
static void tier1_float_unsigned_targets(Tier1EmitTest* test)
{
    static const char* targets[] = { "x86-64-v3", "x86-64-v4", "znver5" };
    uint8_t* allowed = malloc(X86_FORM_COUNT);
    uint8_t* original_allowed = test->allowed;
    tier1_emit_test_expect(test, allowed != NULL, "the unsigned conversions' targets have a form table");
    for (uint32_t arch = 0; allowed != NULL && arch < BUSTER_ARRAY_LENGTH(targets); arch += 1)
    {
        X86Target policy = {0};
        const bool parsed = x86_target_parse(targets[arch], strlen(targets[arch]), &policy);
        tier1_emit_test_expect(test, parsed, "an unsigned conversions' target parses");
        if (parsed)
        {
            x86_target_forms(&policy, allowed);
            test->allowed = allowed;
            tier1_emit_test_expect(test, tier1_select_unsigned_qword_forms(allowed) == (arch == 0 ? 0u : 63u), "x86-64-v3 has no native unsigned conversion form, x86-64-v4 and znver5 all six");
            for (uint32_t fixture = BUSTER_TIER1_FLOAT_UNSIGNED_FIRST; fixture < BUSTER_TIER1_FLOAT_FIXTURES; fixture += 1)
            {
                for (uint32_t variant = 0; variant < 8; variant += 1)
                {
                    tier1_float_compile(test, fixture, (variant & 1) != 0, (variant & 2) != 0 ? 0x7u : 0, (variant & 4) != 0);
                }
            }
        }
    }
    test->allowed = original_allowed;
    free(allowed);
}

static void tier1_float_cases(Tier1EmitTest* test)
{
    tier1_float_unsigned_i64_forms(test);
    test->terms = 0;
    test->width = 8;
    test->selects = false;
    tier1_float_conversion_loads(test);
    tier1_float_resize_load_tests(test);
    tier1_float_unsigned_dword_memory(test);
    tier1_float_unsigned_qword_load_tests(test);
    tier1_float_constant_conversion_tests(test);
    tier1_float_truncation_load_tests(test);
    tier1_float_first_fma_load(test);
    tier1_float_fma_loads(test);
    tier1_float_fma_addend_addresses(test);
    tier1_float_fma_factor_addresses(test);
    for (uint32_t fixture = 0; fixture < BUSTER_TIER1_FLOAT_FIXTURES; fixture += 1)
    {
        // Few xmm registers: the mixed fixture's eight parameters, which their definitions take at once, and one more;
        // the loop's three, which its variadic call's doubles take at once (and the undefined operands' and the unsigned
        // conversions' fixtures' too).
        // The other values go to their slots, and those live across a call too.
        const uint32_t few = fixture == 0 ? 0x1ffu : 0x7u;
        for (uint32_t variant = 0; variant < 8; variant += 1)
        {
            tier1_float_compile(test, fixture, (variant & 1) != 0, (variant & 2) != 0 ? few : 0, (variant & 4) != 0);
        }
    }
    tier1_float_unsigned_targets(test);
    tier1_float_unsigned_i32_storage(test);
    tier1_float_negation_operands(test);
    // Some compile saves an xmm register around a call, so the rows' check reads such stores, not none (#1116).
    tier1_emit_test_expect(test, test->vector_saves != 0, "a floating value lives past a call in an xmm register, whose row its call stores and loads");
}

// The cases in a bounded child, as tier1_stack_tests runs its own: a misplaced register or slot can fault or loop, which
// must fail this suite, not stop it. The counter page survives a normal exit.
static void tier1_float_tests(Tier1EmitTest* test)
{
    uint64_t* report = mmap(0, 3 * sizeof(uint64_t), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    const pid_t child = report != MAP_FAILED ? fork() : -1;
    if (child == 0)
    {
        signal(SIGALRM, SIG_DFL);
        alarm(60);
        const uint64_t checks = test->checks;
        const uint64_t failures = test->failures;
        tier1_float_cases(test);
        report[0] = test->checks - checks;
        report[1] = test->failures - failures;
        report[2] = UINT64_C(0x3c6ef372fe94f82b);
        fflush(0);
        _exit(report[1] != 0);
    }
    int status = 0;
    pid_t waited = -1;
    if (child > 0)
    {
        do
        {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
    }
    const bool finished = child > 0 && waited == child && WIFEXITED(status) && WEXITSTATUS(status) <= 1 && report[2] == UINT64_C(0x3c6ef372fe94f82b);
    tier1_emit_test_expect(test, finished, "bounded floating child completes without signal or timeout");
    if (finished)
    {
        test->checks += report[0];
        test->failures += report[1];
        tier1_emit_test_expect(test, WEXITSTATUS(status) == (report[1] != 0), "floating child status agrees with shared test counters");
    }
    else
    {
        fprintf(stderr, "tier1 floating child failed (status=%d)\n", status);
    }
    if (report != MAP_FAILED)
    {
        munmap(report, 3 * sizeof(uint64_t));
    }
}
