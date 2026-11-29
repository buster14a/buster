// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Original system-header warning fixtures; Clang is an external diagnostic oracle.

typedef struct PPSystemWarningCase PPSystemWarningCase;
struct PPSystemWarningCase
{
    const char* name;
    const char* source;
    const char* header;
    bool system;
    uint32_t hidden_warnings;
    uint32_t shown_warnings;
    uint32_t errors;
    // Zero leaves dependency checks to other suites; 1 expects a user header, 2 a system-only header.
    uint8_t dependency;
};

// Clang's diagnostics for a fixture, preprocessed with `directory` as a system (or with `system` false, an -I) directory
// and its system headers' warnings shown or not, without CPATH and C_INCLUDE_PATH, its output discarded: null unless it
// exits with status 1 where the fixture has `errors`, else 0. Through the clang server where test-preprocessor has one
// (oracle_serve_child), else as a child.
static char* pp_test_system_warning_clang(const char* path, const char* directory, const char* absolute_macro, bool system, bool show, uint32_t errors)
{
    char* const arguments[] = { "clang", "-E", "-std=gnu17", "-nostdinc", "-fno-caret-diagnostics", "-fmacro-backtrace-limit=0",
                                "-D__INT64_C(c)=c##L", (char*)absolute_macro, show ? "-Wsystem-headers" : "-Wno-system-headers", system ? "-isystem" : "-I", (char*)directory, (char*)path, NULL };
    char** environment = pp_test_clang_environment();
    char* output = NULL;
    char* text = NULL;
    uint64_t output_length = 0;
    uint64_t length = 0;
    const int status = environment != NULL ? oracle_serve_child("preprocessor: system warnings' clang diagnostics", arguments, environment, 2, &output, &output_length, &text, &length)
                                           : -1;
    if (status != (errors != 0) || length >= BUSTER_PP_TEST_MAX_OUTPUT)
    {
        free(text);
        text = NULL;
    }
    free(output);
    free(environment);
    return text;
}

static bool pp_test_system_warning_options(void)
{
    static const struct
    {
        const char* arguments[3];
        bool shown;
    } cases[] = {
        { { NULL }, false },
        { { "-Wsystem-headers" }, true },
        { { "-Wno-system-headers" }, false },
        { { "-Wsystem-headers", "-Wno-system-headers" }, false },
        { { "-Wno-system-headers", "-Wsystem-headers" }, true },
        { { "-Wsystem-headers", "-Wno-system-headers", "-Wsystem-headers" }, true },
        { { "-Wno-system-headers", "-Wsystem-headers", "-Wno-system-headers" }, false },
        { { "-Wsystem-headers", "-w" }, true },
        { { "-Wno-error=implicit", "-Wsystem-headers" }, true },
    };
    uint32_t failures = 0;
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        Arena arena = arena_reserve(UINT64_C(1) << 24);
        PPOptions options = { 0 };
        const char* input = NULL;
        const char* output = NULL;
        bool markers = false;
        char* arguments[4] = { "system-warning-options.c" };
        uint32_t count = 1;
        for (uint32_t a = 0; a < BUSTER_ARRAY_LENGTH(cases[c].arguments) && cases[c].arguments[a] != NULL; a += 1)
        {
            arguments[count++] = (char*)cases[c].arguments[a];
        }
        const bool passed = arena.base != NULL && pp_parse_options(count, arguments, &options, &arena, &input, &output, &markers) &&
                            options.system_header_warnings == cases[c].shown && options.implicit_function_system == cases[c].shown;
        failures += !passed;
        if (!passed)
        {
            fprintf(stderr, "system warning option case %u: preprocessing=%u implicit=%u expected=%u\n", c,
                    options.system_header_warnings, options.implicit_function_system, cases[c].shown);
        }
        arena_release(&arena);
    }
    printf("system warning options: %u cases, %u failures\n", (uint32_t)BUSTER_ARRAY_LENGTH(cases), failures);
    return failures == 0;
}

static bool pp_test_include_classification_row(PPTestFixtures* table, const char* directory, char** fields, uint32_t line)
{
    (void)line;
    PPSystemWarningCase* row = pp_test_fixture_row(table, fields[0]);
    uint64_t hidden = 0;
    uint64_t shown = 0;
    bool valid = row != NULL && pp_test_number(fields[1], &hidden) && hidden <= UINT32_MAX &&
                 pp_test_number(fields[2], &shown) && shown <= UINT32_MAX &&
                 (strcmp(fields[3], "user") == 0 || strcmp(fields[3], "system") == 0);
    if (valid)
    {
        row->name = fields[4];
        row->system = true;
        row->hidden_warnings = (uint32_t)hidden;
        row->shown_warnings = (uint32_t)shown;
        row->dependency = strcmp(fields[3], "user") == 0 ? 1 : 2;
        valid = pp_test_fixture_text(table, directory, fields[0], ".c", &row->source) &&
                pp_test_fixture_text(table, directory, fields[0], ".h", &row->header);
    }
    return valid;
}

// Clang wraps a Make rule past 75 columns, each break " \\\n  ", where buster writes the rule on one line
// (docs/driver-dependency-rules.md); the fixtures' scratch paths are long enough to wrap on CI's runners. Each break
// in Clang's rule becomes the single space buster writes, in place; the rule's length shrinks to match.
static uint64_t pp_test_unwrap_rule(char* text, uint64_t length)
{
    uint64_t kept = 0;
    for (uint64_t i = 0; text != NULL && i < length; i += 1)
    {
        const bool wrap = i + 4 < length && text[i] == ' ' && text[i + 1] == '\\' && text[i + 2] == '\n' && text[i + 3] == ' ' && text[i + 4] == ' ';
        text[kept] = text[i];
        kept += 1;
        i += wrap ? 4u : 0u;
    }
    if (text != NULL && kept < length)
    {
        text[kept] = 0;
    }
    return text != NULL ? kept : length;
}

static bool pp_test_system_warnings(const char* directory, bool with_clang)
{
    static const char messages[] = "#warning kept\n#pragma message(\"message\")\n#pragma GCC warning \"gcc warning\"\n#define VALUE 1\n#define VALUE 2\n#pragma clang diagnostic pop\n";
    const PPSystemWarningCase cases[] =
    {
        { "system directory", "#include <system.h>\n", messages, true, 1, 5, 0, 0 },
        { "pragma system_header", "#include <system.h>\n", "#pragma message(\"before\")\n#pragma GCC system_header\n#warning kept\n#pragma message(\"after\")\n#pragma GCC warning \"after gcc\"\n#define VALUE 1\n#define VALUE 2\n#pragma clang diagnostic pop\n", false, 2, 6, 0, 0 },
        { "predefined macro whitespace", "#include <system.h>\n", "#define __INT64_C(c) c ## L\n", true, 0, 1, 0, 0 },
        { "unmatched pop after trailing comment", "#include <system.h>\n", "#pragma clang diagnostic pop  /* tail */\n", true, 0, 1, 0, 0 },
        { "system macro used in ordinary source", "#include <system.h>\nMESSAGE\n", "#define MESSAGE _Pragma(\"message(\\\"from user\\\")\")\n", true, 1, 1, 0, 0 },
        { "ordinary macro used in a system header", "#define MESSAGE _Pragma(\"message(\\\"from system\\\")\")\n#include <system.h>\n", "MESSAGE\n", true, 0, 1, 0, 0 },
        { "nested system include", "#include <system.h>\n", "#include \"nested.h\"\n", true, 1, 2, 0, 0 },
        { "system errors remain visible", "#include <system.h>\n", "#pragma message(\"hidden\")\n#if 1 abc\n#endif\n", true, 0, 1, 1, 0 },
        { "system invocation closes in user source", "#include <system.h>\nb)\n", "#define F(x) _Pragma(\"message(\\\"cross\\\")\") x\nF(a\n", true, 0, 1, 0, 0 },
        { "user invocation crosses system include", "#define F(x) _Pragma(\"message(\\\"cross\\\")\") x\n#define G() 1\nF(a\n#if G()\n#endif\n#include <system.h>\n)\n", "b\n", true, 1, 1, 0, 0 },
    };
    char path[4096];
    char header[4096];
    char nested[4096];
    char absolute_macro[4096 + 64];
    snprintf(path, sizeof(path), "%s/system-warning.c", directory);
    snprintf(header, sizeof(header), "%s/system.h", directory);
    snprintf(nested, sizeof(nested), "%s/nested.h", directory);
    snprintf(absolute_macro, sizeof(absolute_macro), "-DBUSTER_TEST_ABSOLUTE_HEADER=\"%s\"", header);
    const char* directories[] = { directory };
    const char* macros[] = { "D__INT64_C(c)=c##L", absolute_macro + 1 };
    PPTestFixtures fixtures;
    const bool loaded = pp_test_fixture_table(&fixtures, "include-classification", "buster-fixtures v1 preprocessor-include-classification", 5,
                                              sizeof(PPSystemWarningCase), pp_test_include_classification_row, NULL);
    const PPSystemWarningCase* inclusions = (const PPSystemWarningCase*)fixtures.rows;
    uint32_t failures = !loaded + !pp_test_system_warning_options();
    uint32_t runs = 0;
    for (uint32_t fixture = 0; fixture < BUSTER_ARRAY_LENGTH(cases) + fixtures.count; fixture += 1)
    {
        const PPSystemWarningCase* test = fixture < BUSTER_ARRAY_LENGTH(cases) ? cases + fixture : inclusions + fixture - BUSTER_ARRAY_LENGTH(cases);
        const bool written = pp_test_write_file(path, test->source) && pp_test_write_file(header, test->header) &&
                             pp_test_write_file(nested, "#pragma message(\"nested\")\n#warning nested warning\n");
        failures += !written;
        char* dependency_arguments[] = { "-MM", "-nostdinc", "-isystem", (char*)directory, absolute_macro };
        PPClangOutput rule = written && with_clang && test->dependency != 0
                                 ? pp_test_clang_process("clang", dependency_arguments, BUSTER_ARRAY_LENGTH(dependency_arguments), path, false)
                                 : (PPClangOutput){ 0 };
        failures += with_clang && test->dependency != 0 && rule.status != PP_CLANG_ACCEPTED;
        rule.length = pp_test_unwrap_rule(rule.text, rule.length);
        for (uint32_t show = 0; written && show < 2; show += 1)
        {
            char* oracle = with_clang ? pp_test_system_warning_clang(path, directory, absolute_macro, test->system, show != 0, test->errors) : NULL;
            failures += with_clang && oracle == NULL;
            for (uint32_t mode = 0; mode < 8; mode += 1)
            {
                static InternTable table;
                static Preprocessor pp;
                char* text = NULL;
                size_t length = 0;
                FILE* stream = open_memstream(&text, &length);
                const bool quiet = (mode & 4) != 0;
                const PPOptions options =
                {
                    .language = { .standard = 2017, .gnu = true },
                    .scalar = (mode & 1) != 0,
                    .defer_history = (mode & 2) != 0,
                    .quiet = quiet,
                    .system_header_warnings = show != 0,
                    .no_standard_includes = true,
                    .include_directories = test->system ? NULL : directories,
                    .include_directory_count = test->system ? 0 : 1,
                    .system_directories = test->system ? directories : NULL,
                    .system_directory_count = test->system ? 1 : 0,
                    .macros = macros,
                    .macro_count = BUSTER_ARRAY_LENGTH(macros),
                    .diagnostics = stream,
                    .dependencies = { .enabled = test->dependency != 0, .only = true },
                };
                const bool ready = stream != NULL && intern_initialize(&table) && pp_initialize(&pp, &options, &table);
                const bool accepted = ready && pp_run(&pp, path);
                bool passed = ready && accepted == (test->errors == 0) && pp.errors == test->errors &&
                              pp.warnings == (show != 0 ? test->shown_warnings : test->hidden_warnings);
                if (passed && test->dependency != 0)
                {
                    Arena arena = arena_reserve(UINT64_C(1) << 20);
                    DependencyOutput output = { 0 };
                    passed = pp.dependency_count == 2 && pp.dependencies[1].used &&
                             pp.dependencies[1].system == (test->dependency == 2) && arena.base != NULL &&
                             pp_dependencies(&pp, path, NULL, &arena, &output, stderr);
                    passed = passed && (!with_clang || (rule.status == PP_CLANG_ACCEPTED && output.bytes.length == rule.length &&
                                                        memcmp(output.bytes.pointer, rule.text, rule.length) == 0));
                    if (!passed)
                    {
                        printf("include classification %s: %u dependencies, rule:\n%.*sClang:\n%s", test->name, pp.dependency_count,
                               (int)output.bytes.length, output.bytes.pointer != NULL ? output.bytes.pointer : "", rule.text != NULL ? rule.text : "<not run>\n");
                    }
                    arena_release(&arena);
                }
                if (stream != NULL)
                {
                    passed = fclose(stream) == 0 && passed;
                }
                if (!quiet && text != NULL && oracle != NULL)
                {
                    pp_test_normalize_scratch(text);
                    pp_test_normalize_scratch(oracle);
                }
                passed = passed && text != NULL && (quiet ? length == 0 : !with_clang || (oracle != NULL && strcmp(text, oracle) == 0));
                if (!passed)
                {
                    printf("system warnings %s show=%u mode=%u: errors=%u warnings=%u\nours:\n%sClang:\n%s", test->name, show, mode, pp.errors, pp.warnings,
                           text != NULL ? text : "<failed>\n", oracle != NULL ? oracle : "<not run>\n");
                }
                failures += !passed;
                runs += 1;
                free(text);
                pp_release(&pp);
                intern_release(&table);
            }
            free(oracle);
        }
        free(rule.text);
        free(rule.diagnostics);
    }
    unlink(path);
    unlink(header);
    unlink(nested);
    arena_release(&fixtures.storage);
    printf("system warning policy: %u failures in %u runs%s\n", failures, runs, with_clang ? " (Clang oracle)" : "");
    return failures == 0;
}
