// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original command-line policy controls checked against Clang 23.1.4. Each pair states a visible result; the tests
// deliberately distinguish Everything's enabling fallback, ordered group mappings and global error promotion.

static void check_test_warning_policy(CheckTest* test)
{
    static const struct
    {
        uint32_t id;
        const char* first;
        const char* second;
        CheckWarningSeverity expected;
    } cases[] = {
        { CHECK_WARNING_ID_VISIBILITY_PRAGMA, "-Wno-ignored-pragmas", NULL, CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_VISIBILITY_PRAGMA, "-Wno-pragmas", NULL, CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_VISIBILITY_PRAGMA, "-Wno-visibility", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_KR_DEFINITION, "-Wno-deprecated-non-prototype", NULL, CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_NON_PROTOTYPE_CALL, "-Werror=deprecated-non-prototype", NULL, CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_KR_TOO_FEW, "-Wno-everything", NULL, CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_KR_TOO_FEW, "-Werror", NULL, CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_KR_TOO_MANY, "-Wno-deprecated-non-prototype", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Wno-literal-range", "-Weverything", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Weverything", "-Wno-literal-range", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Wno-everything", "-Wliteral-range", CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Wliteral-range", "-Wno-everything", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Wno-everything", "-Weverything", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Weverything", "-Wno-everything", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Wno-everything", "-Werror=literal-range", CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Werror=literal-range", "-Wno-everything", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Wno-error=literal-range", "-Werror", CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Werror", "-Wno-error=literal-range", CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Werror=literal-range", "-Wno-error", CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Wno-error", "-Werror=literal-range", CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Werror=literal-range", "-Wno-literal-range", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-Wno-literal-range", "-Werror=literal-range", CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_VARIABLE_SIZED_MEMBER, "-Wno-gnu-variable-sized-type-not-at-end", "-Wgnu", CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_VARIABLE_SIZED_MEMBER, "-Wgnu", "-Wno-gnu-variable-sized-type-not-at-end", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_MISSING_DECLARATIONS, "-pedantic-errors", "-Wno-error=missing-declarations", CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_MISSING_DECLARATIONS, "-Wno-error=missing-declarations", "-pedantic-errors", CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_MISSING_DECLARATIONS, "-Werror=pedantic", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_ORDERED_POINTER_INTEGER, "-Werror=pedantic", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_PLAIN_COMPLEX, "-Wno-pedantic", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_PLAIN_COMPLEX, "-pedantic-errors", NULL, CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_ORDERED_POINTER_INTEGER, "-Wno-pointer-integer-compare", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_C23_PARAMETER, "-Wno-c2x-extensions", NULL, CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_C23_PARAMETER, "-Werror=pedantic", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_C23_ATTRIBUTES, "-Wpedantic", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_C23_ATTRIBUTES, "-Werror=pedantic", NULL, CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_C23_ATTRIBUTES, "-Wpedantic", "-Wno-c23-extensions", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_C23_ATTRIBUTES, "-Wno-c23-extensions", "-Wpedantic", CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_C23_ATTRIBUTES, "-Wc2x-extensions", "-Wno-pedantic", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_C23_ATTRIBUTES, "-Wno-pedantic", "-Wc2x-extensions", CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_NON_LITERAL_NULL, "-Wno-conversion", NULL, CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_INITIALIZER_OVERRIDES, "-Wno-override-init", NULL, CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_INITIALIZER_OVERRIDES, "-Wno-extra", NULL, CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_STATIC_LOCAL_INLINE, "-Wno-static-in-inline", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_LITERAL_RANGE, "-w", "-Werror=literal-range", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_PLAIN_COMPLEX, "-Wno-everything", "-Werror=pedantic", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_FORMAT_SIGNEDNESS, "-Wformat-signedness", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_FORMAT_NONLITERAL, "-Wformat-nonliteral", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_MISSING_FORMAT_ATTRIBUTE, "-Wmissing-format-attribute", NULL, CHECK_WARNING_WARNING },
        // The two string-addition warnings are independent, even when both diagnose one operator (#2406).
        { CHECK_WARNING_ID_STRING_PLUS_CHAR, "-Wno-string-plus-int", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_STRING_PLUS_INT, "-Wno-string-plus-char", NULL, CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_STRING_PLUS_CHAR, "-Wno-string-plus-char", "-Wstring-plus-int", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_STRING_PLUS_CHAR, "-Wstring-plus-int", "-Wno-string-plus-char", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_STRING_PLUS_INT, "-Wno-string-plus-int", "-Wstring-plus-char", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_STRING_PLUS_INT, "-Wstring-plus-char", "-Wno-string-plus-int", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_STRING_PLUS_CHAR, "-Werror=string-plus-char", "-Wno-error=string-plus-int", CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_STRING_PLUS_CHAR, "-Wno-error=string-plus-int", "-Werror=string-plus-char", CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_STRING_PLUS_INT, "-Werror=string-plus-char", "-Wno-error=string-plus-int", CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_STRING_PLUS_INT, "-Wno-error=string-plus-int", "-Werror=string-plus-char", CHECK_WARNING_WARNING },
        // _ExtInt's deprecation (#4882): on by default, in -Wdeprecated, suppressible and promotable by its own name.
        { CHECK_WARNING_ID_DEPRECATED_TYPE, "-Wno-deprecated-type", NULL, CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_DEPRECATED_TYPE, "-Wno-deprecated", NULL, CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_DEPRECATED_TYPE, "-Wdeprecated-type", "-Wno-deprecated-type", CHECK_WARNING_IGNORE },
        { CHECK_WARNING_ID_DEPRECATED_TYPE, "-Wno-deprecated-type", "-Wdeprecated-type", CHECK_WARNING_WARNING },
        { CHECK_WARNING_ID_DEPRECATED_TYPE, "-Werror=deprecated-type", NULL, CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_DEPRECATED_TYPE, "-Werror", NULL, CHECK_WARNING_ERROR },
        { CHECK_WARNING_ID_DEPRECATED_TYPE, "-Wno-error=deprecated-type", "-Werror", CHECK_WARNING_WARNING },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(cases); i += 1)
    {
        const char* arguments[] = { cases[i].first, cases[i].second };
        const PPOptions options = {
            .semantic_warning_options = arguments,
            .semantic_warning_option_count = cases[i].second != NULL ? 2 : 1,
        };
        const bool default_ignored = cases[i].id == CHECK_WARNING_ID_C23_ATTRIBUTES;
        const CheckWarningCommandLine actual = check_warning_command_line(&options, cases[i].id, default_ignored, false);
        check_test_expect(test, actual.severity == cases[i].expected, "sparse warning options follow independently observed Clang group and global policy");
    }
    const PPOptions empty = { 0 };
    static const struct
    {
        const char* option;
        CheckWarningSeverity mapped;
    } atomic[] = {
        { NULL, CHECK_WARNING_ERROR },
        { "-w", CHECK_WARNING_ERROR },
        { "-Wno-error=atomic-access", CHECK_WARNING_WARNING },
        { "-Wno-atomic-access", CHECK_WARNING_IGNORE },
        { "-Werror=atomic-access", CHECK_WARNING_ERROR },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(atomic); i += 1)
    {
        const PPOptions options = {
            .semantic_warning_options = &atomic[i].option,
            .semantic_warning_option_count = atomic[i].option != NULL ? 1 : 0,
        };
        const CheckWarningCommandLine actual = check_warning_command_line(&options, CHECK_WARNING_ID_ATOMIC_ACCESS, false, true);
        check_test_expect(test, actual.mapped == atomic[i].mapped, "atomic member access has Clang's default-error, demotion and suppression mappings");
    }
    for (uint32_t id = CHECK_WARNING_ID_NON_LITERAL_NULL; id < CHECK_WARNING_ID_COUNT; id += 1)
    {
        const CheckWarningCommandLine enabled = check_warning_command_line(&empty, id, false, false);
        const CheckWarningCommandLine ignored = check_warning_command_line(&empty, id, true, false);
        const bool format_opt_in = id == CHECK_WARNING_ID_FORMAT_SIGNEDNESS || id == CHECK_WARNING_ID_FORMAT_NONLITERAL ||
                                   id == CHECK_WARNING_ID_MISSING_FORMAT_ATTRIBUTE;
        const CheckWarningSeverity expected = format_opt_in ? CHECK_WARNING_IGNORE : CHECK_WARNING_WARNING;
        check_test_expect(test, enabled.severity == expected && ignored.severity == CHECK_WARNING_IGNORE,
                          "high policy IDs preserve their default severity and each event's suppression");
    }
    const char* arguments[] = { "-Wsystem-headers", "-Wno-system-headers" };
    PPOptions options = { .semantic_warning_options = arguments, .semantic_warning_option_count = 1 };
    check_test_expect(test, check_warning_command_line(&options, CHECK_WARNING_ID_LITERAL_RANGE, false, false).system_headers,
                      "source warning visibility can explicitly include system headers");
    options.semantic_warning_option_count = 2;
    check_test_expect(test, !check_warning_command_line(&options, CHECK_WARNING_ID_LITERAL_RANGE, false, false).system_headers,
                      "the last system-header visibility option controls the sparse warnings");
    Arena arena = arena_reserve(UINT64_C(1) << 20);
    char* ordered[] = { "-Wno-everything", "-include", "-Werror=literal-range", "-Wliteral-range", "source.c", "-o", "-Werror", "-pedantic-errors" };
    const char* input = NULL;
    const char* output = NULL;
    bool markers = false;
    PPOptions parsed = { 0 };
    const bool captured = pp_parse_options(BUSTER_ARRAY_LENGTH(ordered), ordered, &parsed, &arena, &input, &output, &markers);
    check_test_expect(test, captured && parsed.semantic_warning_option_count == 3 &&
                           strcmp(parsed.semantic_warning_options[0], "-Wno-everything") == 0 &&
                           strcmp(parsed.semantic_warning_options[1], "-Wliteral-range") == 0 &&
                           strcmp(parsed.semantic_warning_options[2], "-pedantic-errors") == 0 &&
                           check_warning_command_line(&parsed, CHECK_WARNING_ID_LITERAL_RANGE, false, false).severity == CHECK_WARNING_WARNING,
                      "actual CLI capture keeps option order and never mistakes an include or output filename for warning policy");
    arena_release(&arena);
}
