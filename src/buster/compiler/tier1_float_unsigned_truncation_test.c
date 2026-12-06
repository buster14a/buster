// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4235 and #4271: a floating value's truncation to an unsigned I32 or I64 as the target's single vcvttss2usi or vcvttsd2usi, from a
// register (tier1_select_fixed) or, folded by a plan for the target, from its single-use load. Included by
// tier1_float_test.c, whose register fixtures (tier1_float_compile) call tier1_float_truncation_edges at each target
// with the form, and run in its bounded child.
//
// The external hardware oracle is the register form itself, vcvtts*2usi of an xmm register, under each MXCSR rounding
// mode, with DAZ and FTZ: its bits and all six of its flags. C's own arithmetic checks each sample apart from it: a value
// whose integral part is in the result's range, [0, 2^32) or [0, 2^64), converts to C's (uint64_t) of it and raises no invalid; any other
// value (a negative of -1 or less, the upper limit or more, an infinity or a NaN) raises invalid, which Annex F requires, and with
// invalid unmasked stops the code by SIGFPE. A target without the forms keeps the software sequence: its loads run on
// the samples in range alone, whose results and invalid and inexact flags are the same, while its results past the range
// are its own (C leaves them undefined).

#define BUSTER_TIER1_TRUNCATION_SAMPLES 38u
_Static_assert(BUSTER_TIER1_TRUNCATION_SAMPLES <= 64, "the samples in range fit one mask");
// The load fixture's shapes (tier1_float_truncation_function), #3767's, and the integer its stores write.
#define BUSTER_TIER1_TRUNCATION_SHAPES 5u
#define BUSTER_TIER1_TRUNCATION_STORED UINT64_C(0x5a5aa5a55a5aa5a5)
#define BUSTER_TIER1_TRUNCATION_DEEP 63u

// Each precision's samples: zeros, denormals, fractions either side of zero, integers either side of 2^53 or 2^24 and of
// 2^63, the largest value below 2^64; values outside U64's range; the U32 and negative boundaries; signaling NaNs.
static const double tier1_float_truncation_doubles[BUSTER_TIER1_TRUNCATION_SAMPLES] = {
    0.0, -0.0, 0x1p-1074, -0x1p-1074, 0.5, -0.5, 0.999, -0.999, 1.0, 1.75, 0x1p53 - 1.0, 0x1p53 + 2.0, 0x1p63 - 1024.0, 0x1p63,
    0x1p63 + 2048.0, 0x1.fffffffffffffp63, 1e19,
    -1.0, -1.5, -0x1p63, -1e300, 0x1p64, 1e300, __builtin_inf(), -__builtin_inf(), __builtin_nan(""), -__builtin_nan(""),
    -0x1.fffffffffffffp-1, -0x1.0000000000001p0, 0x1p31 - 1.0, 0x1p31, 0x1p31 + 1.0, 0x1p32 - 1.0, 0x1.fffffffffffffp31, 0x1p32, 0x1p32 + 1.0,
    __builtin_nans(""), -__builtin_nans(""),
};
static const float tier1_float_truncation_floats[BUSTER_TIER1_TRUNCATION_SAMPLES] = {
    0.0f, -0.0f, 0x1p-149f, -0x1p-149f, 0.5f, -0.5f, 0.999f, -0.999f, 1.0f, 3.5f, 0x1p24f - 1.0f, 0x1p24f + 2.0f, 0x1.fffffep62f, 0x1p63f,
    0x1.000002p63f, 0x1.fffffep63f, 1e19f,
    -1.0f, -1.5f, -0x1p63f, -1e38f, 0x1p64f, 1e38f, __builtin_inff(), -__builtin_inff(), __builtin_nanf(""), -__builtin_nanf(""),
    -0x1.fffffep-1f, -0x1.000002p0f, 0x1.fffffep30f, 0x1p31f, 0x1.000002p31f, 0x1p32f - 512.0f, 0x1.fffffep31f, 0x1p32f, 0x1.000002p32f,
    __builtin_nansf(""), -__builtin_nansf(""),
};

// The sample as a double, exact for a float's.
static double tier1_float_truncation_value(uint32_t width, uint32_t sample)
{
    return width == 4 ? (double)tier1_float_truncation_floats[sample] : tier1_float_truncation_doubles[sample];
}

// Whether the sample's integral part is in the result's range, by C's comparisons: false for a NaN.
static bool tier1_float_truncation_in_range(uint32_t width, uint32_t result_width, uint32_t sample)
{
    const double value = tier1_float_truncation_value(width, sample);
    return value > -1.0 && value < (result_width == 4 ? 0x1p32 : 0x1p64);
}

// The register form's truncation of the sample under the MXCSR in force.
static uint64_t tier1_float_truncation_oracle(uint32_t width, uint32_t result_width, uint32_t sample)
{
    uint64_t result = 0;
    if (result_width == 4)
    {
        uint32_t low = 0;
        if (width == 4)
        {
            const float value = tier1_float_truncation_floats[sample];
            __asm__ volatile("vcvttss2usi %1, %0" : "=r"(low) : "x"(value));
        }
        else
        {
            const double value = tier1_float_truncation_doubles[sample];
            __asm__ volatile("vcvttsd2usi %1, %0" : "=r"(low) : "x"(value));
        }
        result = low;
    }
    else if (width == 4)
    {
        const float value = tier1_float_truncation_floats[sample];
        __asm__ volatile("vcvttss2usi %1, %0" : "=r"(result) : "x"(value));
    }
    else
    {
        const double value = tier1_float_truncation_doubles[sample];
        __asm__ volatile("vcvttsd2usi %1, %0" : "=r"(result) : "x"(value));
    }
    return result;
}

// One sample's result and flags against the oracle's under `control`, and against C's arithmetic: in range, C's
// conversion and no invalid; out of it, invalid. `flags` selects the flags compared with the oracle's.
static void tier1_float_truncation_expect(Tier1EmitTest* test, const char* label, uint32_t width, uint32_t result_width, uint32_t sample, uint32_t control, uint64_t actual, uint32_t actual_flags,
                                          uint64_t expected, uint32_t expected_flags, uint32_t flags)
{
    const bool in_range = tier1_float_truncation_in_range(width, result_width, sample);
    const double value = tier1_float_truncation_value(width, sample);
    const bool oracle = actual == expected && (actual_flags & flags) == (expected_flags & flags);
    const bool annex = in_range ? actual == (uint64_t)value && (actual_flags & _MM_EXCEPT_INVALID) == 0 : (actual_flags & _MM_EXCEPT_INVALID) != 0;
    if ((!oracle || !annex) && test->failures < 20)
    {
        fprintf(stderr, "  unsigned truncation %s width=%u result=%u mxcsr=%#x value=%a: %#" PRIx64 " flags %#x, register form's %#" PRIx64 " flags %#x\n", label, width, result_width, control, value, actual,
                actual_flags, expected, expected_flags);
    }
    tier1_emit_test_expect(test, oracle, "an unsigned truncation gives the register form's bits and flags");
    tier1_emit_test_expect(test, annex, "an unsigned truncation gives C's value in range and raises invalid out of it");
}

// The MXCSR control words: each rounding mode, with and without DAZ and FTZ, every exception masked.
static uint32_t tier1_float_truncation_control(uint32_t mode)
{
    return UINT32_C(0x1f80) | ((mode & 3) << 13) | ((mode & 4) << 4) | ((mode & 8) << 12);
}

static __attribute__((noinline, no_sanitize("function"))) uint64_t tier1_float_truncation_call(const void* code, uint32_t width, uint32_t result_width, uint32_t sample, bool indirect)
{
    uint64_t result = 0;
    if (indirect)
    {
        const void* value = width == 4 ? (const void*)&tier1_float_truncation_floats[sample] : (const void*)&tier1_float_truncation_doubles[sample];
        if (result_width == 4)
        {
            uint32_t (*function)(const void*) = NULL;
            memcpy(&function, &code, sizeof(function));
            result = function(value);
        }
        else
        {
            uint64_t (*function)(const void*) = NULL;
            memcpy(&function, &code, sizeof(function));
            result = function(value);
        }
    }
    else if (result_width == 4)
    {
        if (width == 4)
        {
            uint32_t (*function)(float) = NULL;
            memcpy(&function, &code, sizeof(function));
            result = function(tier1_float_truncation_floats[sample]);
        }
        else
        {
            uint32_t (*function)(double) = NULL;
            memcpy(&function, &code, sizeof(function));
            result = function(tier1_float_truncation_doubles[sample]);
        }
    }
    else if (width == 4)
    {
        uint64_t (*function)(float) = NULL;
        memcpy(&function, &code, sizeof(function));
        result = function(tier1_float_truncation_floats[sample]);
    }
    else
    {
        uint64_t (*function)(double) = NULL;
        memcpy(&function, &code, sizeof(function));
        result = function(tier1_float_truncation_doubles[sample]);
    }
    return result;
}

// Whether the code, run in a child with invalid unmasked on the samples `out_of_range` selects, ends as it should: by
// SIGFPE for each sample out of the range, each in a child of its own, or normally for those in it, all in one child.
static void tier1_float_truncation_unmasked(Tier1EmitTest* test, const void* code, uint32_t width, uint32_t result_width, uint32_t sample, bool out_of_range, bool indirect)
{
    const uint32_t csr = _mm_getcsr();
    // The samples in range, worked out before invalid is unmasked: the range's own comparisons, ordered ones on NaN
    // samples, raise invalid where a compiler makes them signaling (#4233), and must not trap in the child.
    uint64_t in_range = 0;
    for (uint32_t s = 0; s < BUSTER_TIER1_TRUNCATION_SAMPLES; s += 1)
    {
        in_range |= (uint64_t)tier1_float_truncation_in_range(width, result_width, s) << s;
    }
    fflush(0);
    const pid_t parent = getpid();
    const pid_t child = fork();
    if (child == 0)
    {
        // As tier1_terminal_test.c's trapped children: RLIMIT_CORE alone doesn't stop a dump where core_pattern pipes to
        // a handler (the hosted Ubuntu runners' systemd-coredump), and a trapped child is reaped only once that handler
        // has taken it. An earlier run trapped 320 of these children, which ran the bounded floating child past its 60 s on a hosted
        // runner (status 14, PR #4272); a child that isn't dumpable never starts a dump. And as tier1_masks_test.c's: a
        // sanitizer build's runtime handles SIGFPE (handle_sigfpe), which the child inherits, and would report the trap
        // and exit 86 rather than stop by the signal. One not set up so exits 125, which fails the expectation either way.
        const struct rlimit cores = {0};
        const bool ready = setrlimit(RLIMIT_CORE, &cores) == 0 && prctl(PR_SET_DUMPABLE, 0) == 0 && prctl(PR_SET_PDEATHSIG, SIGKILL) == 0 && getppid() == parent && signal(SIGFPE, SIG_DFL) != SIG_ERR;
        if (ready)
        {
            alarm(10);
            _mm_setcsr(csr & ~(uint32_t)(_MM_EXCEPT_MASK | _MM_MASK_INVALID));
            for (uint32_t s = out_of_range ? sample : 0; s < (out_of_range ? sample + 1 : BUSTER_TIER1_TRUNCATION_SAMPLES); s += 1)
            {
                if (out_of_range || ((in_range >> s) & 1) != 0)
                {
                    tier1_float_truncation_call(code, width, result_width, s, indirect);
                }
            }
        }
        _exit(ready ? 0 : 125);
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
    const bool ended = child > 0 && waited == child;
    const bool trapped = ended && WIFSIGNALED(status) && WTERMSIG(status) == SIGFPE;
    const bool exited = ended && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if ((out_of_range ? !trapped : !exited) && test->failures < 20)
    {
        fprintf(stderr, "  unsigned truncation width=%u result=%u %s with invalid unmasked: status %d\n", width, result_width, out_of_range ? "a value out of range" : "the values in range", status);
    }
    tier1_emit_test_expect(test, out_of_range ? trapped : exited, "with invalid unmasked, an unsigned truncation traps exactly out of its range");
}

// The register path's code, at a target with the precision's form (tier1_float_compile's): every sample under every MXCSR
// mode against the register form, and with invalid unmasked.
static void tier1_float_truncation_check(Tier1EmitTest* test, const char* label, const void* code, uint32_t width, uint32_t result_width, bool native, bool indirect)
{
    const uint32_t saved = _mm_getcsr();
    for (uint32_t mode = 0; mode < 16; mode += 1)
    {
        const uint32_t control = tier1_float_truncation_control(mode);
        for (uint32_t sample = 0; sample < BUSTER_TIER1_TRUNCATION_SAMPLES; sample += 1)
        {
            if (native || tier1_float_truncation_in_range(width, result_width, sample))
            {
                _mm_setcsr(control);
                const uint64_t expected = tier1_float_truncation_oracle(width, result_width, sample);
                const uint32_t expected_flags = _mm_getcsr() & _MM_EXCEPT_MASK;
                _mm_setcsr(control);
                const uint64_t actual = tier1_float_truncation_call(code, width, result_width, sample, indirect);
                const uint32_t actual_flags = _mm_getcsr() & _MM_EXCEPT_MASK;
                _mm_setcsr(saved);
                const uint32_t flags = native ? (uint32_t)_MM_EXCEPT_MASK : (uint32_t)(_MM_EXCEPT_INVALID | _MM_EXCEPT_INEXACT);
                tier1_float_truncation_expect(test, label, width, result_width, sample, control, actual, actual_flags, expected, expected_flags, flags);
            }
        }
    }
    tier1_float_truncation_unmasked(test, code, width, result_width, 0, false, indirect);
    for (uint32_t sample = 0; sample < BUSTER_TIER1_TRUNCATION_SAMPLES; sample += 1)
    {
        if (native && !tier1_float_truncation_in_range(width, result_width, sample))
        {
            tier1_float_truncation_unmasked(test, code, width, result_width, sample, true, indirect);
        }
    }
    _mm_setcsr(saved);
}

static void tier1_float_truncation_edges(Tier1EmitTest* test, const void* code, uint32_t width, uint32_t result_width)
{
    tier1_float_truncation_check(test, "register", code, width, result_width, true, false);
}

static __attribute__((noinline, no_sanitize("function"))) uint64_t tier1_float_truncation_load_call(void* code, const void* pointer, void* stored, uint32_t result_width)
{
    uint64_t result = 0;
    if (result_width == 4)
    {
        uint32_t (*function)(const void*, uint64_t, void*, uint64_t) = NULL;
        memcpy(&function, &code, sizeof(function));
        result = function(pointer, 3, stored, BUSTER_TIER1_TRUNCATION_STORED);
    }
    else
    {
        uint64_t (*function)(const void*, uint64_t, void*, uint64_t) = NULL;
        memcpy(&function, &code, sizeof(function));
        result = function(pointer, 3, stored, BUSTER_TIER1_TRUNCATION_STORED);
    }
    return result;
}

// The load fixture, #3767's with the truncation: p, i, q and v the parameters (v an integer of the loaded value's width);
// the load of p + 8i - 13, truncated to an unsigned I32 or I64 and returned. `shape` (BUSTER_TIER1_TRUNCATION_SHAPES) puts a
// store of v or of the loaded value through q before or after the truncation, or makes the load volatile.
static bool tier1_float_truncation_function(Tier1EmitTest* test, uint32_t source, uint32_t result_width, uint32_t shape, IrFunction* function)
{
    const IrSizes sizes = { .instruction_count = 10, .block_count = 1, .parameter_count = 4, .address_count = 1 };
    const bool created = ir_create(&test->input, &sizes, function) == IR_OK;
    if (created)
    {
        const uint32_t integer = source == IR_F32 ? IR_I32 : IR_I64;
        const uint8_t result_type = result_width == 4 ? IR_I32 : IR_I64;
        function->result_type = result_type;
        function->block_offsets[1] = 10;
        function->parameter_types[0] = IR_PTR;
        function->parameter_types[1] = IR_I64;
        function->parameter_types[2] = IR_PTR;
        function->parameter_types[3] = (uint8_t)integer;
        function->addresses[0] = (IrAddress){ .offset = -13, .scale = 8 };
        tier1_emit_test_node(function, 0, IR_PARAM, IR_PTR, 0, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 1, IR_PARAM, IR_I64, 1, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 2, IR_PARAM, IR_PTR, 2, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 3, IR_PARAM, integer, 3, BUSTER_IR_NONE);
        tier1_emit_test_node(function, 4, IR_ADDRESS, IR_PTR, 0, 1);
        function->c[4] = 0;
        tier1_emit_test_node(function, 5, IR_LOAD, source, 4, BUSTER_IR_NONE);
        function->flags[5] = shape == 1 ? BUSTER_IR_VOLATILE : 0;
        if (shape == 2)
        {
            tier1_emit_test_node(function, 6, IR_STORE, IR_VOID, 2, 3);
        }
        else
        {
            tier1_emit_test_node(function, 6, IR_COPY, integer, 3, BUSTER_IR_NONE);
        }
        tier1_emit_test_node(function, 7, IR_FPTOUI, result_type, 5, BUSTER_IR_NONE);
        if (shape >= 3)
        {
            tier1_emit_test_node(function, 8, IR_STORE, IR_VOID, 2, shape == 3 ? 3 : 5);
        }
        else
        {
            tier1_emit_test_node(function, 8, IR_COPY, integer, 3, BUSTER_IR_NONE);
        }
        tier1_emit_test_node(function, 9, IR_RET, IR_VOID, 7, BUSTER_IR_NONE);
    }
    return created;
}

// The expansion of a folded truncation, whatever the other target bits say: the precision's EVEX form from the selected
// address into the destination, alone.
static void tier1_float_truncation_load_expansion(Tier1EmitTest* test)
{
    for (uint32_t signature = 0; signature < 4; signature += 1)
    {
        const uint32_t width = (signature & 1) != 0 ? 8 : 4;
        const uint32_t result_width = (signature & 2) != 0 ? 8 : 4;
        for (uint32_t bits = 0; bits < 256; bits += 1)
        {
            const Tier1SelectHoles holes =
            {
                .rule = TIER1_RULE_FLOAT_CONVERT_LOAD,
                .condition = BUSTER_TIER1_FLOAT_TO_UNSIGNED,
                .width = (uint8_t)result_width,
                .source_width = (uint8_t)width,
                .destination = X86_REGISTER_R9,
                .unsigned_dword_memory_forms = (uint8_t)(bits & 3),
                .unsigned_i64_float_forms = (uint8_t)(bits >> 2),
                .memory = { .rm = X86_REGISTER_RDI, .index = X86_REGISTER_RSI, .mode = BUSTER_X86_MEMORY_BASE_INDEX(3), .displacement = -13 },
            };
            const Tier1SelectRecords code = tier1_select_expand(&holes);
            const X86Instruction conversion = code.records[0];
            const uint32_t form_bit = width == 4 ? 16u : 32u;
            const bool native = result_width == 8 || ((bits >> 2) & form_bit) != 0;
            const uint16_t form = result_width == 8 ? (width == 4 ? X86_FORM_VCVTTSS2USI_R64_XM32 : X86_FORM_VCVTTSD2USI_R64_XM64) :
                                  native ? (width == 4 ? X86_FORM_VCVTTSS2USI_R32_XM32 : X86_FORM_VCVTTSD2USI_R32_XM64) :
                                           (width == 4 ? X86_FORM_CVTTSS2SI_R64_XM32 : X86_FORM_CVTTSD2SI_R64_XM64);
            tier1_emit_test_expect(test, code.count == 1 && conversion.form == form && conversion.reg == X86_REGISTER_R9 && conversion.mode == holes.memory.mode &&
                                         conversion.rm == X86_REGISTER_RDI && conversion.index == X86_REGISTER_RSI && conversion.displacement == -13,
                                   "a folded unsigned truncation uses its target form and the original base, scaled index and displacement");
        }
    }
}

// New r32 forms, and the old signed qword fallback's indexed form newly covered here, still lack measured rows. Permit
// only that exact form/kind in this fixture: every other frame and body record keeps the normal coverage assertion.
static bool tier1_float_truncation_load_code(Tier1EmitTest* test, Tier1SelectCode* code, void** executable, uint64_t* bytes, uint16_t pending_form, bool indexed_only)
{
    bool loaded = false;
    if (pending_form == X86_FORM_NONE)
    {
        loaded = tier1_emit_test_load(test, code, executable, bytes);
    }
    else
    {
        bool measured = true;
        for (uint32_t r = 0; r < code->count; r += 1)
        {
            const X86Instruction* record = &code->records[r];
            const uint32_t form = record->form & BUSTER_X86_FORM_NUMBER;
            const bool pending = form == pending_form && (!indexed_only || x86_zen5_operands(record, form) == X86_COST_MEMORY_INDEX);
            measured &= pending || x86_zen5_missing(record, 1, BUSTER_X86_COST_ALL_COLUMNS) == 0;
        }
        tier1_emit_test_expect(test, measured, "only the truncation fixture's explicitly unmeasured form/kind lacks a Zen 5 row");
        loaded = tier1_emit_test_load_unmeasured(test, code, executable, bytes);
    }
    return loaded;
}

// Tier 0's complete typed stream, with its input in a register, in a forced frame home, loaded through a pointer, or
// converted above 63 live integer zeros that are added away afterwards, forcing the deferred/deep path and placing the
// conversion at the first entry of the next 64-entry window, with its source class in the preceding window.
// The target's AVX bit alone must not enable AVX512F's conversions. The same oracle as Tier 1's checks both widths.
static void tier1_float_truncation_tier0(Tier1EmitTest* test, uint32_t arch, uint32_t width, uint32_t result_width)
{
    const bool initialized = tier0_initialize();
    tier1_emit_test_expect(test, initialized, "Tier 0's unsigned truncation templates initialize");
    const uint8_t from = width == 4 ? BUSTER_TYPED_CLASS_F32 : BUSTER_TYPED_CLASS_F64;
    const uint8_t to = result_width == 4 ? BUSTER_TYPED_CLASS_U32 : BUSTER_TYPED_CLASS_U64;
    const uint16_t form = result_width == 4 ? (width == 4 ? X86_FORM_VCVTTSS2USI_R32_XM32 : X86_FORM_VCVTTSD2USI_R32_XM64) :
                                            (width == 4 ? X86_FORM_VCVTTSS2USI_R64_XM32 : X86_FORM_VCVTTSD2USI_R64_XM64);
    for (uint32_t shape = 0; initialized && shape < 4; shape += 1)
    {
        const bool indirect = shape == 2;
        const uint32_t deep = shape == 3 ? BUSTER_TIER1_TRUNCATION_DEEP : 0;
        uint8_t kinds[2 * BUSTER_TIER1_TRUNCATION_DEEP + 4];
        uint8_t classes[2 * BUSTER_TIER1_TRUNCATION_DEEP + 4];
        const uint64_t values[2 * BUSTER_TIER1_TRUNCATION_DEEP + 4] = {0};
        const uint8_t local_classes[1] = { indirect ? BUSTER_TYPED_CLASS_U64 : from };
        const uint8_t local_flags[1] = { shape == 1 ? BUSTER_TYPED_LOCAL_ADDRESS_TAKEN : 0 };
        uint32_t count = 0;
        for (uint32_t i = 0; i < deep; i += 1)
        {
            kinds[count] = BUSTER_TYPED_CONST;
            classes[count] = to;
            count += 1;
        }
        kinds[count] = BUSTER_TYPED_LOCAL;
        classes[count] = local_classes[0];
        count += 1;
        if (indirect)
        {
            kinds[count] = BUSTER_TYPED_LOAD;
            classes[count] = from;
            count += 1;
        }
        kinds[count] = BUSTER_TYPED_CONVERT;
        classes[count] = to;
        count += 1;
        for (uint32_t i = 0; i < deep; i += 1)
        {
            kinds[count] = BUSTER_TYPED_ADD;
            classes[count] = to;
            count += 1;
        }
        kinds[count] = BUSTER_TYPED_RETURN;
        classes[count] = to;
        count += 1;
        const AbiLocation parameter =
        {
            .registers = { indirect ? BUSTER_ABI_RDI : BUSTER_ABI_REGISTER_VECTOR, BUSTER_ABI_REGISTER_NONE },
            .kind = BUSTER_ABI_LOCATION_REGISTERS,
        };
        const Tier0Function function =
        {
            .kinds = kinds,
            .classes = classes,
            .values = values,
            .count = count,
            .local_classes = local_classes,
            .local_flags = local_flags,
            .local_count = 1,
            .parameter_count = 1,
            .parameters = &parameter,
            .result =
            {
                .kind = BUSTER_ABI_RESULT_REGISTERS,
                .part_bytes = (uint8_t)result_width,
                .registers = { BUSTER_ABI_RAX, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE },
            },
            .avx = arch != 0,
            .avx512f = arch >= 2,
        };
        const Tier0Check valid = tier0_validate(&function);
        const Tier0Code emitted = tier0_compile(&function, &test->output);
        const bool compiled = valid.error == TIER0_OK && emitted.error == TIER0_OK;
        tier1_emit_test_expect(test, compiled, "Tier 0's unsigned truncation validates and compiles");
        if (compiled)
        {
            uint32_t native = 0;
            for (uint32_t r = 0; r < emitted.count; r += 1)
            {
                native += emitted.records[r].form == form;
            }
            tier1_emit_test_expect(test, native == (arch >= 2 ? 1u : 0u), "Tier 0 uses one unsigned truncation only where the output target admits it");
            tier1_emit_test_expect(test, deep == 0 || emitted.deep != 0, "the deep unsigned truncation uses Tier 0's deferred path");
            Tier1SelectCode code =
            {
                .records = emitted.records,
                .count = emitted.count,
                .branches = emitted.branches,
                .targets = emitted.targets,
                .branch_count = emitted.branch_count,
            };
            void* executable = MAP_FAILED;
            uint64_t bytes = 0;
            // The new r32 forms have no measured Zen 5 row yet. Keep the existing r64 and fallback row assertions.
            const uint16_t pending_form = result_width == 4 && arch >= 2 ? form : X86_FORM_NONE;
            const bool loaded = tier1_float_truncation_load_code(test, &code, &executable, &bytes, pending_form, false);
            if (loaded)
            {
                tier1_float_truncation_check(test, shape == 0 ? "Tier 0 register" : shape == 1 ? "Tier 0 home" : shape == 2 ? "Tier 0 load" : "Tier 0 deep", executable, width, result_width, arch >= 2, indirect);
            }
            if (executable != MAP_FAILED)
            {
                munmap(executable, bytes);
            }
        }
        arena_pop_to(&test->output, 0);
    }
}

// A U32 register argument, selected and emitted through Tier 1. Its U64 counterpart is already exercised under every
// allocation/frame combination by tier1_float_compile; this adds the narrower boundary and its invalid-unmasked traps.
static void tier1_float_truncation_dword(Tier1EmitTest* test, uint8_t bits, uint32_t width)
{
    const uint8_t source = width == 4 ? IR_F32 : IR_F64;
    const uint32_t form_bit = width == 4 ? 16u : 32u;
    const bool native = (bits & form_bit) != 0;
    const IrSizes sizes = { .instruction_count = 3, .block_count = 1, .parameter_count = 1 };
    IrFunction function;
    const bool created = ir_create(&test->input, &sizes, &function) == IR_OK;
    if (created)
    {
        function.result_type = IR_I32;
        function.block_offsets[1] = 3;
        function.parameter_types[0] = source;
        tier1_emit_test_node(&function, 0, IR_PARAM, source, 0, BUSTER_IR_NONE);
        tier1_emit_test_node(&function, 1, IR_FPTOUI, IR_I32, 0, BUSTER_IR_NONE);
        tier1_emit_test_node(&function, 2, IR_RET, IR_VOID, 1, BUSTER_IR_NONE);
    }
    Tier1SelectPlan plan;
    uint32_t node = BUSTER_IR_NONE;
    const bool planned = created && tier1_select_plan_access(&function, NULL, NULL, 0, bits, &test->output, &test->scratch, &plan, &node) == TIER1_SELECT_OK;
    tier1_emit_test_expect(test, planned, "select a register's truncation to U32");
    const Tier1EmitOptions options =
    {
        .register_mask = tier1_liveness_register_mask(),
        .vector_register_mask = 3,
        .rematerialize = true,
        .certify = true,
    };
    Tier1EmitResult emitted;
    const Tier1EmitError error = planned ? tier1_emit_function(&plan, &options, test->allowed, &test->output, &test->scratch, &emitted, &node) : TIER1_EMIT_INVALID;
    const bool certified = error == TIER1_EMIT_OK && emitted.code_checked && emitted.code_reason == TIER1_CERT_EMITTED_OK;
    tier1_emit_test_expect(test, certified, "a register's truncation to U32 certifies");
    void* executable = MAP_FAILED;
    uint64_t bytes = 0;
    const uint16_t pending_form = native ? (width == 4 ? X86_FORM_VCVTTSS2USI_R32_XM32 : X86_FORM_VCVTTSD2USI_R32_XM64) : X86_FORM_NONE;
    const bool loaded = certified && tier1_float_truncation_load_code(test, &emitted.code, &executable, &bytes, pending_form, false);
    if (loaded)
    {
        tier1_float_truncation_check(test, "Tier 1 U32 register", executable, width, 4, native, false);
    }
    if (executable != MAP_FAILED)
    {
        munmap(executable, bytes);
    }
    arena_pop_to(&test->output, 0);
    arena_pop_to(&test->scratch, 0);
    arena_pop_to(&test->input, 0);
}

// Each target's plans of the load fixture's shapes, emitted, certified and run with the value at a guard page's end.
// U32 loads can fold at every target, using a signed qword truncation without AVX512F; U64 loads fold only where the
// target has the native unsigned form. Both require an ordinary single-use load with no intervening write.
static void tier1_float_truncation_load_tests(Tier1EmitTest* test)
{
    static const char* targets[] = { "x86-64", "x86-64-v3", "x86-64-v4", "znver5" };
    tier1_float_truncation_load_expansion(test);
    const long queried_page = sysconf(_SC_PAGESIZE);
    const uint64_t page = queried_page > 0 ? (uint64_t)queried_page : 4096;
    uint8_t* memory = mmap(NULL, page * 2, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint8_t* allowed = malloc(X86_FORM_COUNT);
    uint8_t* original_allowed = test->allowed;
    const bool ready = memory != MAP_FAILED && allowed != NULL && mprotect(memory, page, PROT_READ | PROT_WRITE) == 0;
    tier1_emit_test_expect(test, ready, "unsigned truncation inputs have an inaccessible following page");
    const uint32_t saved_mxcsr = _mm_getcsr();
    for (uint32_t arch = 0; ready && arch < BUSTER_ARRAY_LENGTH(targets); arch += 1)
    {
        X86Target policy = {0};
        const bool parsed = x86_target_parse(targets[arch], strlen(targets[arch]), &policy);
        tier1_emit_test_expect(test, parsed, "unsigned truncation output target parses");
        if (parsed)
        {
            x86_target_forms(&policy, allowed);
            test->allowed = allowed;
        }
        const uint8_t bits = parsed ? tier1_select_unsigned_qword_forms(allowed) : 0;
        // The EVEX forms are AVX512F's: x86-64-v4's and znver5's, all six, and none below them.
        tier1_emit_test_expect(test, !parsed || bits == (arch >= 2 ? 63u : 0u), "a target allows every unsigned conversion form or none");
        for (uint32_t precision = 0; parsed && precision < 4; precision += 1)
        {
            const uint32_t width = (precision & 1) == 0 ? 4 : 8;
            const uint32_t source = width == 4 ? IR_F32 : IR_F64;
            const uint32_t result_width = precision < 2 ? 4 : 8;
            const uint32_t form_bit = result_width == 4 ? (width == 4 ? 16u : 32u) : (width == 4 ? 4u : 8u);
            const bool native = (bits & form_bit) != 0;
            const uint16_t folded_form = result_width == 8 ? (width == 4 ? X86_FORM_VCVTTSS2USI_R64_XM32 : X86_FORM_VCVTTSD2USI_R64_XM64) :
                                          native ? (width == 4 ? X86_FORM_VCVTTSS2USI_R32_XM32 : X86_FORM_VCVTTSD2USI_R32_XM64) :
                                          arch == 0 ? (width == 4 ? X86_FORM_CVTTSS2SI_R64_XM32 : X86_FORM_CVTTSD2SI_R64_XM64) :
                                                      (width == 4 ? X86_FORM_VCVTTSS2SI_R64_XM32 : X86_FORM_VCVTTSD2SI_R64_XM64);
            const uint32_t register_rule = result_width == 4 ? TIER1_RULE_FLOAT_CONVERT : TIER1_RULE_FLOAT_CONVERT_WIDE;
            tier1_float_truncation_tier0(test, arch, width, result_width);
            if (result_width == 4)
            {
                tier1_float_truncation_dword(test, bits, width);
            }
            for (uint32_t shape = 0; shape < BUSTER_TIER1_TRUNCATION_SHAPES; shape += 1)
            {
                IrFunction function;
                const bool created = tier1_float_truncation_function(test, source, result_width, shape, &function);
                tier1_emit_test_expect(test, created, "create an indexed unsigned truncation");
                Tier1SelectPlan plan;
                uint32_t node = BUSTER_IR_NONE;
                const bool planned = created && tier1_select_plan_access(&function, NULL, NULL, 0, bits, &test->output, &test->scratch, &plan, &node) == TIER1_SELECT_OK;
                tier1_emit_test_expect(test, planned, "select an indexed unsigned truncation");
                // Only an ordinary single-use load with no intervening write folds. An unsigned qword additionally
                // needs its target's native form; the software sequence uses its source several times.
                const bool fold = (native || result_width == 4) && (shape == 0 || shape == 3);
                if (planned)
                {
                    tier1_emit_test_expect(test, (plan.covered[5] != 0) == fold && plan.patterns[7].rule == (fold ? TIER1_RULE_FLOAT_CONVERT_LOAD : register_rule),
                                           "an unsigned truncation folds only its target's ordinary single-use load");
                    tier1_emit_test_expect(test, plan.patterns[7].intrinsic_cost == (native || result_width == 4 ? 2u : 10u), "a target's single unsigned truncation costs a signed one's");
                    // A plan without the target's bits is tier1_select_plan's, which every target takes.
                    Tier1SelectPlan baseline;
                    const bool replanned = tier1_select_plan(&function, NULL, &test->output, &test->scratch, &baseline, &node) == TIER1_SELECT_OK;
                    const bool baseline_fold = result_width == 4 && (shape == 0 || shape == 3);
                    tier1_emit_test_expect(test, replanned && (baseline.covered[5] != 0) == baseline_fold && baseline.patterns[7].rule == (baseline_fold ? TIER1_RULE_FLOAT_CONVERT_LOAD : register_rule),
                                           "a plan for no target keeps the baseline conversion's load-folding rules");
                }
                const Tier1EmitOptions options =
                {
                    .register_mask = tier1_liveness_register_mask(),
                    .vector_register_mask = 3,
                    .rematerialize = true,
                    .certify = true,
                };
                Tier1EmitResult emitted;
                const Tier1EmitError error = planned ? tier1_emit_function(&plan, &options, allowed, &test->output, &test->scratch, &emitted, &node) : TIER1_EMIT_INVALID;
                const bool certified = error == TIER1_EMIT_OK && emitted.code_checked && emitted.code_reason == TIER1_CERT_EMITTED_OK;
                tier1_emit_test_expect(test, certified, "unsigned truncation allocation and emitted code certify at each target");
                if (certified)
                {
                    // The folded form reads the value once; an unfolded truncation's load is its own record, and its
                    // conversion the register form's at a target with it, the software sequence's (no EVEX form) at any
                    // other.
                    uint32_t folded = 0;
                    uint32_t registers = 0;
                    for (uint32_t r = 0; r < emitted.code.count; r += 1)
                    {
                        const X86Instruction record = emitted.code.records[r];
                        const bool memory_operand = (record.mode & BUSTER_X86_MODE_MEMORY) != 0;
                        folded += memory_operand && record.form == folded_form;
                        registers += !memory_operand && record.form == folded_form;
                    }
                    tier1_emit_test_expect(test, folded == (fold ? 1u : 0u) && registers == ((native || result_width == 4) && !fold ? 1u : 0u),
                                           "emission truncates the value exactly where the plan put it, by the target's form");
                }
                void* executable = MAP_FAILED;
                uint64_t bytes = 0;
                // #4235's r64 register, memory and indexed rows were measured. The new r32 forms are checked for exact
                // semantics and target legality here, with their Zen 5 costs still explicitly unmeasured. The U32
                // fallback's signed qword forms have register/base rows, but no indexed rows for the new load fixture.
                const uint16_t pending_form = result_width == 4 && (native || fold) ? folded_form : X86_FORM_NONE;
                const bool loaded = certified && tier1_float_truncation_load_code(test, &emitted.code, &executable, &bytes, pending_form, !native);
                if (loaded)
                {
                    uint8_t* input = memory + page - width;
                    const uint64_t stored = BUSTER_TIER1_TRUNCATION_STORED;
                    // The software sequence's comparison may also raise denormal: compare its invalid and inexact.
                    const uint32_t flags = native ? (uint32_t)_MM_EXCEPT_MASK : (uint32_t)(_MM_EXCEPT_INVALID | _MM_EXCEPT_INEXACT);
                    for (uint32_t mode = 0; mode < 16; mode += 1)
                    {
                        const uint32_t control = tier1_float_truncation_control(mode);
                        for (uint32_t sample = 0; sample < BUSTER_TIER1_TRUNCATION_SAMPLES; sample += 1)
                        {
                            // The software sequence's results past the range are its own: it runs in range alone.
                            if (native || tier1_float_truncation_in_range(width, result_width, sample))
                            {
                                const void* value = width == 4 ? (const void*)&tier1_float_truncation_floats[sample] : (const void*)&tier1_float_truncation_doubles[sample];
                                memcpy(input, value, width);
                                _mm_setcsr(control);
                                const uint64_t expected = tier1_float_truncation_oracle(width, result_width, sample);
                                const uint32_t expected_flags = _mm_getcsr() & _MM_EXCEPT_MASK;
                                _mm_setcsr(control);
                                const uint64_t actual = tier1_float_truncation_load_call(executable, input - 11, input, result_width);
                                const uint32_t actual_flags = _mm_getcsr() & _MM_EXCEPT_MASK;
                                _mm_setcsr(saved_mxcsr);
                                tier1_float_truncation_expect(test, targets[arch], width, result_width, sample, control, actual, actual_flags, expected, expected_flags, flags);
                                uint64_t left = 0;
                                uint64_t kept = 0;
                                memcpy(&left, input, width);
                                memcpy(&kept, shape == 2 || shape == 3 ? (const void*)&stored : value, width);
                                tier1_emit_test_expect(test, left == kept, "the truncation's stores leave the bytes their order gives");
                            }
                        }
                    }
                }
                if (executable != MAP_FAILED)
                {
                    munmap(executable, bytes);
                }
                arena_pop_to(&test->output, 0);
                arena_pop_to(&test->scratch, 0);
                arena_pop_to(&test->input, 0);
            }
        }
    }
    _mm_setcsr(saved_mxcsr);
    test->allowed = original_allowed;
    if (memory != MAP_FAILED)
    {
        munmap(memory, page * 2);
    }
    free(allowed);
}
