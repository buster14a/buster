// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Independent #180 consumer of the existing selector interfaces, included after their tests in main.c. The Tier 0
// audit covers every compiled template under its selection gate plus generated deferred/ABI/frame records. Tier 1's existing independent
// semantic/native fixtures are replayed with the requested policy, including both covers and both allocation paths.
// This does not change the selectors' implementation or assert full C-source/corpus acceptance.

// Encoder construction is checked in the same backend home as selection and native emission.
static bool x86_target_test_template_segments(void)
{
    bool passed = x86_encoder_initialize();
    uint32_t checks = 0;
    for (uint32_t form = 0; form < BUSTER_X86_FORM_TEMPLATES; form += 1)
    {
        X86TemplateEntry expected;
        memset(&expected, 0, sizeof(expected));
        const bool ready = build_mode_template(form, X86_ENCODER_MODE_64, &expected.template);
        memcpy(expected.layout, expected.template.layout, sizeof(expected.layout));
        memcpy(expected.bytes, expected.template.bytes, sizeof(expected.bytes));
        passed &= ready && memcmp(&expected, &x86_templates[form], sizeof(expected)) == 0;
        passed &= memcmp(&expected, &x86_templates[BUSTER_X86_FORM_FIXUP + form], sizeof(expected)) == 0;
        checks += 2;
    }
    printf("target default64 segment templates: %s (%u complete entries against the direct builder, including fixups)\n", passed ? "pass" : "FAIL", checks);
    return passed;
}

static __attribute__((no_sanitize("function"))) uint64_t x86_target_test_call_kernel(const void* code)
{
    uint64_t (*function)(void);
    memcpy(&function, &code, sizeof(function));
    return function();
}

// An original record-level fixture, not a new selector rule or permission to contract C expressions. Baseline uses
// MULSS/SUBSS; v3 uses VEX VFMSUB; v4 uses EVEX VFMSUB. The exact result (1.5 * 2 - .25 = 2.75) is 0x40300000.
static bool x86_target_test_native_kernel(const X86Target* target, const uint8_t* allowed, const char* profile)
{
    X86Instruction records[11] = {
        { .form = X86_FORM_MOV_R32_IMM32, .rm = X86_REGISTER_RAX, .immediate = 0x3fc00000 },
        { .form = X86_FORM_MOVD_X_RM32, .reg = 0, .rm = X86_REGISTER_RAX },
        { .form = X86_FORM_MOV_R32_IMM32, .rm = X86_REGISTER_RAX, .immediate = 0x40000000 },
        { .form = X86_FORM_MOVD_X_RM32, .reg = 1, .rm = X86_REGISTER_RAX },
        { .form = X86_FORM_MOV_R32_IMM32, .rm = X86_REGISTER_RAX, .immediate = 0x3e800000 },
        { .form = X86_FORM_MOVD_X_RM32, .reg = 2, .rm = X86_REGISTER_RAX },
    };
    const bool evex = (target->features & BUSTER_X86_FEATURE(AVX512F)) != 0;
    const bool vex = (target->features & BUSTER_X86_FEATURE(FMA)) != 0;
    uint32_t count = 6;
    if (vex)
    {
        records[count++] = (X86Instruction){ .form = evex ? X86_FORM_VFMSUB132SS_X_X_XM32_EVEX : X86_FORM_VFMSUB132SS_X_X_XM32, .reg = 0, .vvvv = 2, .rm = 1 };
    }
    else
    {
        records[count++] = (X86Instruction){ .form = X86_FORM_MULSS_X_XM32, .reg = 0, .rm = 1 };
        records[count++] = (X86Instruction){ .form = X86_FORM_SUBSS_X_XM32, .reg = 0, .rm = 2 };
    }
    records[count++] = (X86Instruction){ .form = X86_FORM_MOVD_RM32_X, .reg = 0, .rm = X86_REGISTER_RAX };
    if (vex)
    {
        records[count++] = (X86Instruction){ .form = X86_FORM_VZEROUPPER };
    }
    records[count++] = (X86Instruction){ .form = X86_FORM_RET };
    uint8_t vector[BUSTER_X86_ENCODER_CAPACITY(11)];
    const X86Target native = x86_target_native();
    uint8_t native_allowed[X86_FORM_COUNT];
    x86_target_forms(&native, native_allowed);
    const bool can_execute = x86_target_validate(native_allowed, records, count) == count;
    bool passed = x86_target_validate(allowed, records, count) == count && x86_validate(records, count) == count;
    const int64_t bytes = passed ? x86_encode(records, count, vector, sizeof(vector), 0, 0) : -1;
    passed &= bytes > 0;
    uint8_t lower[X86_FORM_COUNT];
    if (vex)
    {
        X86Target denied;
        passed &= x86_target_parse(evex ? "x86-64-v3" : "x86-64", evex ? 9 : 6, &denied);
        x86_target_forms(&denied, lower);
        passed &= x86_target_validate(lower, records, count) == 6;
    }
    if (passed && can_execute)
    {
        void* code = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        passed &= code != MAP_FAILED;
        if (passed)
        {
            memcpy(code, vector, (size_t)bytes);
            passed &= mprotect(code, 4096, PROT_READ | PROT_EXEC) == 0;
            for (uint32_t i = 0; passed && i < 64; i += 1)
            {
                passed &= x86_target_test_call_kernel(code) == UINT64_C(0x40300000);
            }
        }
        if (code != MAP_FAILED)
        {
            munmap(code, 4096);
        }
    }
    else if (passed)
    {
        printf("target %s %s kernel: execution skipped (host features unavailable)\n", profile, evex ? "EVEX" : vex ? "VEX" : "SSE");
    }
    printf("target %s %s kernel: %s (%lld bytes; lower-profile rejection%s)\n", profile, evex ? "EVEX" : vex ? "VEX" : "SSE", passed ? "pass" : "FAIL", (long long)bytes, can_execute ? "; native execution" : "");
    fflush(stdout);
    return passed;
}

// Only these eight slots require AVX-512F (#4271). Derive their compiled-template ranges from the slots, including
// every home-dependent specialization, and pin each one's single instruction before giving it the conditional gate.
// An unrelated unavailable form, or a new template not named here, must still fail the ordinary target audit.
static bool x86_target_test_tier0_unsigned_templates(uint8_t* conditional, uint32_t* count)
{
    bool passed = true;
    uint32_t variants = 0;
    *count = 0;
    static const uint32_t classes[] = { BUSTER_TYPED_CLASS_U32, BUSTER_TYPED_CLASS_U64 };
    static const uint32_t bases[] = { BUSTER_TIER0_VARIANT_UNSIGNED_FLOAT, BUSTER_TIER0_VARIANT_UNSIGNED_FLOAT_HOME };
    static const uint32_t forms[2][2] = {
        { X86_FORM_VCVTTSS2USI_R32_XM32, X86_FORM_VCVTTSD2USI_R32_XM64 },
        { X86_FORM_VCVTTSS2USI_R64_XM32, X86_FORM_VCVTTSD2USI_R64_XM64 },
    };
    for (uint32_t width = 0; width < BUSTER_ARRAY_LENGTH(classes); width += 1)
    {
        for (uint32_t home = 0; home < BUSTER_ARRAY_LENGTH(bases); home += 1)
        {
            for (uint32_t source = 0; source < 2; source += 1)
            {
                const uint16_t slot = tier0_slot(BUSTER_TYPED_CONVERT, classes[width], bases[home] + source);
                const uint32_t first = slot & BUSTER_TIER0_SLOT_TEMPLATE;
                const uint32_t length = (slot & BUSTER_TIER0_SLOT_HOME_DEPENDENT) != 0 ? 4 : 1;
                const bool valid = slot != BUSTER_TIER0_SLOT_UNSUPPORTED && slot != BUSTER_TIER0_SLOT_DEFERRED &&
                                   first < tier0_template_count && length <= tier0_template_count - first;
                passed &= valid;
                variants += valid ? 1u : 0u;
                for (uint32_t part = 0; valid && part < length; part += 1)
                {
                    const uint32_t index = first + part;
                    const Tier0Template* template = &tier0_templates[index];
                    const bool exact = conditional[index] == 0 && template->length == 1 && template->specs[0].form == forms[width][source];
                    passed &= exact;
                    conditional[index] = exact ? 1 : conditional[index];
                    *count += exact ? 1u : 0u;
                }
            }
        }
    }
    passed &= variants == 8 && *count >= variants;
    if (!passed)
    {
        fprintf(stderr, "target Tier 0 unsigned template gates: %u of 8 variants, %u exact conditional templates\n", variants, *count);
    }
    return passed;
}

// Compile each unsigned width from each floating width, through the plain register template and a forced frame home.
// This checks actual selection as well as the static template audit: AVX alone must keep the signed fallback, while
// AVX-512F must select exactly the unsigned width, even without AVX512VL.
static bool x86_target_test_tier0_unsigned(const X86Target* target, const uint8_t* allowed, const char* profile, Arena* output)
{
    bool passed = true;
    uint32_t checks = 0;
    const bool native = (target->features & BUSTER_X86_FEATURE(AVX512F)) != 0;
    for (uint32_t width = 0; width < 2; width += 1)
    {
        const uint8_t to = width == 0 ? BUSTER_TYPED_CLASS_U32 : BUSTER_TYPED_CLASS_U64;
        for (uint32_t source = 0; source < 2; source += 1)
        {
            const uint8_t from = source == 0 ? BUSTER_TYPED_CLASS_F32 : BUSTER_TYPED_CLASS_F64;
            const uint32_t native_form = width == 0 ? (source == 0 ? X86_FORM_VCVTTSS2USI_R32_XM32 : X86_FORM_VCVTTSD2USI_R32_XM64) :
                                                     (source == 0 ? X86_FORM_VCVTTSS2USI_R64_XM32 : X86_FORM_VCVTTSD2USI_R64_XM64);
            for (uint32_t home = 0; home < 2; home += 1)
            {
                arena_pop_to(output, 0);
                const uint8_t kinds[] = { BUSTER_TYPED_LOCAL, home != 0 ? BUSTER_TYPED_CONVERT : BUSTER_TYPED_NEG,
                                         home != 0 ? BUSTER_TYPED_RETURN : BUSTER_TYPED_CONVERT, BUSTER_TYPED_RETURN };
                const uint8_t classes[] = { from, home != 0 ? to : from, to, to };
                const uint64_t values[4] = {0};
                const uint8_t local_flags[1] = { home != 0 ? BUSTER_TYPED_LOCAL_ADDRESS_TAKEN : 0 };
                const AbiLocation parameter = {
                    .registers = { BUSTER_ABI_REGISTER_VECTOR, BUSTER_ABI_REGISTER_NONE },
                    .kind = BUSTER_ABI_LOCATION_REGISTERS,
                };
                const Tier0Function function = {
                    .kinds = kinds,
                    .classes = classes,
                    .values = values,
                    .count = home != 0 ? 3 : 4,
                    .local_classes = &from,
                    .local_flags = local_flags,
                    .local_count = 1,
                    .parameter_count = 1,
                    .parameters = &parameter,
                    .result = {
                        .kind = BUSTER_ABI_RESULT_REGISTERS,
                        .part_bytes = width == 0 ? 4 : 8,
                        .registers = { BUSTER_ABI_RAX, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE, BUSTER_ABI_REGISTER_NONE },
                    },
                    .avx = (target->features & BUSTER_X86_FEATURE(AVX)) != 0,
                    .avx512f = native,
                };
                const bool valid = tier0_validate(&function).error == TIER0_OK;
                const Tier0Code code = valid ? tier0_compile(&function, output) : (Tier0Code){ .error = TIER0_ERROR_DEPTH };
                bool exact = valid && code.error == TIER0_OK && x86_target_validate(allowed, code.records, code.count) == code.count;
                uint32_t conversions = 0;
                uint32_t matching = 0;
                const uint32_t fallback_form = function.avx ? (source == 0 ? X86_FORM_VCVTTSS2SI_R64_XM32 : X86_FORM_VCVTTSD2SI_R64_XM64) :
                                                            (source == 0 ? X86_FORM_CVTTSS2SI_R64_XM32 : X86_FORM_CVTTSD2SI_R64_XM64);
                for (uint32_t r = 0; code.error == TIER0_OK && r < code.count; r += 1)
                {
                    const X86Instruction record = code.records[r];
                    const uint32_t form = record.form;
                    conversions += form == X86_FORM_VCVTTSS2USI_R32_XM32 || form == X86_FORM_VCVTTSD2USI_R32_XM64 ||
                                   form == X86_FORM_VCVTTSS2USI_R64_XM32 || form == X86_FORM_VCVTTSD2USI_R64_XM64;
                    matching += form == (native ? native_form : fallback_form);
                    if (native && form == native_form)
                    {
                        exact &= (record.mode == BUSTER_X86_REGISTER_DIRECT) == (home == 0);
                    }
                }
                exact &= conversions == (native ? 1u : 0u) && matching == 1;
                if (!exact)
                {
                    fprintf(stderr, "target %s: Tier 0 unsigned width %u source %u home %u has %u native and %u expected conversions\n",
                            profile, width == 0 ? 32 : 64, source == 0 ? 32 : 64, home, conversions, matching);
                }
                passed &= exact;
                checks += 1;
            }
        }
    }
    printf("target %s Tier 0 unsigned truncations: %s (%u register/home selection checks)\n", profile, passed ? "pass" : "FAIL", checks);
    return passed;
}

static bool x86_target_test_tier0(const X86Target* target, const uint8_t* allowed, const char* profile)
{
    uint8_t conditional[BUSTER_TIER0_TEMPLATE_CAPACITY] = {0};
    uint32_t conditional_count = 0;
    bool passed = x86_target_test_tier0_unsigned_templates(conditional, &conditional_count);
    const bool native_unsigned = (target->features & BUSTER_X86_FEATURE(AVX512F)) != 0;
    uint64_t records = 0;
    for (uint32_t t = 0; t < tier0_template_count; t += 1)
    {
        const Tier0Template* template = &tier0_templates[t];
        for (uint32_t r = 0; r < template->length; r += 1)
        {
            const uint32_t form = template->specs[r].form;
            const bool admitted = x86_target_form_allowed(allowed, form);
            if (conditional[t] != 0 && !native_unsigned)
            {
                // These exact alternatives are unreachable without F, and the target policy must reject them too.
                passed &= !admitted;
            }
            else if (!admitted)
            {
                fprintf(stderr, "target %s: Tier 0 template %u record %u has unavailable form %u\n", profile, t, r, form);
                passed = false;
            }
        }
    }
    Tier0Tables tables = {0};
    Arena input = arena_reserve(64u << 20);
    Arena output = arena_reserve(16u << 20);
    bool ready = input.base != 0 && output.base != 0 && tier0_tables_open(&tables);
    passed &= ready && x86_target_test_tier0_unsigned(target, allowed, profile, &output);
    uint32_t functions = 0;
    uint32_t refused = 0;
    for (uint64_t seed = 1; ready && seed <= 24; seed += 1)
    {
        arena_pop_to(&input, 0);
        Tier0Program* program = BUSTER_ARENA_PUSH_ARRAY(&input, Tier0Program, 1);
        Tier0Functions* views = BUSTER_ARENA_PUSH_ARRAY(&input, Tier0Functions, 1);
        const Tier0ProgramOptions options = {
            .functions = 4,
            .statements = 12,
            .expression_nodes = 12,
            .calls = true,
            .loops = true,
            .floating = true,
            .pointers = true,
            .defined = true,
            .objects = true,
            .indirect = seed % 2 != 0,
            .records = seed % 3 != 0 ? &tables.records : 0,
            .access = seed % 3 == 0,
            .vlas = seed % 4 == 0,
        };
        ready = program != 0 && views != 0 && tier0_generate_program(program, &input, seed, options, "isa_") && tier0_program_functions(program, &tables, &input, views);
        for (uint32_t f = 0; ready && f < views->count; f += 1)
        {
            arena_pop_to(&output, 0);
            Tier0Function* function = &views->functions[f];
            function->avx = (target->features & BUSTER_X86_FEATURE(AVX)) != 0;
            function->avx512f = native_unsigned;
            ready = tier0_validate(function).error == TIER0_OK;
            const Tier0Code vector = ready ? tier0_compile(function, &output) : (Tier0Code){ .error = TIER0_ERROR_DEPTH };
            passed &= ready;
            if (vector.error == TIER0_OK)
            {
                const uint32_t valid = x86_target_validate(allowed, vector.records, vector.count);
                if (valid != vector.count)
                {
                    fprintf(stderr, "target %s: Tier 0 seed %llu function %u record %u of %u has unavailable/invalid form %u\n", profile, (unsigned long long)seed, f, valid, vector.count, vector.records[valid].form);
                    passed = false;
                }
                records += vector.count;
                functions += 1;
            }
            else
            {
                // These are bounded generator cases, not permission to accept an ISA failure.
                passed &= vector.error == TIER0_ERROR_DEPTH;
                refused += 1;
            }
        }
    }
    passed &= ready && functions != 0 && refused == 0;
    printf("target %s Tier 0: %s (%u templates, %u conditional on AVX-512F, 8 unsigned variants, %u functions / %llu records, %u explicit depth refusals)\n",
           profile, passed ? "pass" : "FAIL", tier0_template_count, conditional_count, functions, (unsigned long long)records, refused);
    fflush(stdout);
    arena_release(&input);
    arena_release(&output);
    tier0_tables_close(&tables);
    return passed;
}

static bool x86_target_test_tier1(uint8_t* allowed, const char* profile)
{
    uint8_t native_allowed[X86_FORM_COUNT];
    const X86Target native = x86_target_native();
    x86_target_forms(&native, native_allowed);
    Tier1SelectTest selection = { .allowed = allowed, .native_allowed = native_allowed };
    selection.executable = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool ready = selection.executable != MAP_FAILED;
    if (ready)
    {
        tier1_select_test_patterns(&selection);
        tier1_select_test_memory(&selection);
        tier1_select_test_branches(&selection);
        tier1_select_test_plans(&selection);
        tier1_select_test_memory_plans(&selection);
        tier1_select_test_errors(&selection);
        tier1_select_test_guarded(&selection);
        tier1_select_test_calls(&selection);
        tier1_select_test_call_barriers(&selection);
        tier1_select_test_conversions(&selection);
        tier1_select_test_narrow_memory(&selection);
        tier1_select_test_narrow_values(&selection);
        tier1_select_test_narrow_refusals(&selection);
        tier1_select_test_unreachable(&selection);
        munmap(selection.executable, 4096);
    }
    Tier1EmitTest emission = {
        .input = arena_reserve(32u << 20),
        .output = arena_reserve(64u << 20),
        .scratch = arena_reserve(32u << 20),
        .allowed = allowed,
        .native_allowed = native_allowed,
    };
    ready = ready && emission.input.base != 0 && emission.output.base != 0 && emission.scratch.base != 0;
    if (ready)
    {
        tier1_emit_test_pressure(&emission);
        tier1_emit_test_failures(&emission);
        tier1_call_tests(&emission);
        tier1_narrow_tests(&emission);
        tier1_terminal_tests(&emission);
    }
    const bool passed = ready && selection.failures == 0 && emission.failures == 0;
    printf("target %s Tier 1: %s (%llu selection / %llu emission checks; %llu / %llu native-code groups unavailable on host; both covers and allocation paths)\n",
           profile, passed ? "pass" : "FAIL", (unsigned long long)selection.checks, (unsigned long long)emission.checks,
           (unsigned long long)selection.native_skipped, (unsigned long long)emission.native_skipped);
    fflush(stdout);
    arena_release(&emission.input);
    arena_release(&emission.output);
    arena_release(&emission.scratch);
    return passed;
}

// A denied native ISA must still validate against the requested policy and encode the records before it skips the call.
static bool x86_target_test_native_gate(void)
{
    uint8_t requested[X86_FORM_COUNT];
    uint8_t denied[X86_FORM_COUNT] = {0};
    const X86Target baseline = { .architecture = X86_ARCH_BASELINE };
    x86_target_forms(&baseline, requested);
    Tier1SelectTest test = { .allowed = requested, .native_allowed = denied };
    test.executable = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool passed = test.executable != MAP_FAILED;
    if (passed)
    {
        const X86Instruction records[] = {
            { .form = X86_FORM_MOV_R32_IMM32, .rm = X86_REGISTER_RAX, .immediate = 1 },
            { .form = X86_FORM_RET },
        };
        const uint8_t expected[] = { 0xb8, 1, 0, 0, 0, 0xc3 };
        const bool executable = tier1_select_test_load_code(&test, records, BUSTER_ARRAY_LENGTH(records), 1, false);
        passed = !executable && test.failures == 0 && test.native_skipped == 1 && test.emitted_records[1] == 1 &&
                 test.emitted_records[2] == 1 && memcmp(test.executable, expected, sizeof(expected)) == 0;
        munmap(test.executable, 4096);
    }
    printf("target native execution gate: %s (requested policy and encoded bytes checked before an explicit skip)\n", passed ? "pass" : "FAIL");
    return passed;
}

bool run_x86_target_selection_tests(void)
{
    bool passed = x86_target_test_template_segments() && x86_semantics_initialize() && x86_zen5_initialize() && tier0_initialize();
    fflush(0);
    const pid_t child = passed ? fork() : -1;
    if (child == 0)
    {
        static const char* const profiles[] = { "x86-64", "x86-64-v3", "x86-64-v4" };
        uint8_t allowed[X86_FORM_COUNT];
        passed &= x86_target_test_native_gate();
        for (uint32_t p = 0; p < BUSTER_ARRAY_LENGTH(profiles); p += 1)
        {
            X86Target target;
            passed &= x86_target_parse(profiles[p], strlen(profiles[p]), &target);
            x86_target_forms(&target, allowed);
            passed &= x86_target_test_tier0(&target, allowed, profiles[p]);
            passed &= x86_target_test_tier1(allowed, profiles[p]);
            passed &= x86_target_test_native_kernel(&target, allowed, profiles[p]);
        }
        // Scalar unsigned conversions require F alone: exercise the template gates and the emitted Tier 0 records
        // without VL, independently of the full v4 profile and without replaying unrelated Tier 1 fixtures.
        static const char foundation_profile[] = "x86-64-v3+avx512f+noavx512vl";
        X86Target foundation;
        const bool foundation_parsed = x86_target_parse("x86-64-v3", sizeof("x86-64-v3") - 1, &foundation);
        passed &= foundation_parsed;
        if (foundation_parsed)
        {
            foundation.features |= BUSTER_X86_FEATURE(AVX512F);
            foundation.features &= ~BUSTER_X86_FEATURE(AVX512VL);
            passed &= (foundation.features & BUSTER_X86_FEATURE(AVX512F)) != 0 && (foundation.features & BUSTER_X86_FEATURE(AVX512VL)) == 0;
            x86_target_forms(&foundation, allowed);
            passed &= x86_target_test_tier0(&foundation, allowed, foundation_profile);
        }
        fflush(0);
        _exit(passed ? 0 : 1);
    }
    int status = 0;
    pid_t waited;
    do
    {
        waited = child > 0 ? waitpid(child, &status, 0) : -1;
    }
    while (child > 0 && waited < 0 && errno == EINTR);
    passed &= child > 0 && waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (!passed)
    {
        fprintf(stderr, "target selector/native verification failed (child status %d)\n", status);
    }
    return passed;
}
