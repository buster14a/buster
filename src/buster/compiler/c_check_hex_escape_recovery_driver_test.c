// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #1447 C8 item 4: a missing hexadecimal digit diagnoses without dropping an unevaluated literal. The runtime sources
// keep attributes, assertion failures, later semantic errors and NUL-containing messages observable against Clang.
// Freeze diagnostic counts as well as complete ordered text; ordinary and deferred readers must agree, and rejected
// object commands must preserve an existing output. The raw, escaped-backslash and evaluated literals are controls.
static void check_test_driver_hex_escape_kept(CheckTest* test)
{
    const Parser parser =
    {
        .tokens = { .count = 16 },
    };
    CheckInputReport reports[] =
    {
        { .token = 5, .message = CHECK_INPUT_UNEVALUATED_KEPT, .recovered = true },
        { .token = 5, .message = CHECK_INPUT_DIAGNOSE_IF_ERROR },
    };
    CheckInput input =
    {
        .reports = reports,
        .report_count = 1,
    };
    // The rejected warning view must keep this declaration. Dropping it also drops bodies that use its name,
    // hiding an independent operand's runtime warning even though the first graph retained that operand.
    check_test_expect(test, check_driver_rejected_recovered(&parser, &input, NULL, 0, 5, false),
                      "hex escape recovery: a retained literal leaves its declaration available to warning rereads");
    input.report_count = 2;
    check_test_expect(test, !check_driver_rejected_recovered(&parser, &input, NULL, 0, 5, false),
                      "hex escape recovery: an ordinary error at the same token still rejects the declaration");
    reports[1].token = 9;
    check_test_expect(test, check_driver_rejected_recovered(&parser, &input, NULL, 0, 5, false) &&
                           !check_driver_rejected_recovered(&parser, &input, NULL, 0, 9, false),
                      "hex escape recovery: another error retains its own rejection without dropping the kept declaration");
    reports[0].recovered = false;
    check_test_expect(test, !check_driver_rejected_recovered(&parser, &input, NULL, 0, 5, false),
                      "hex escape recovery: an unrecovered literal report does not authorize a warning reread");
}

static void check_test_driver_hex_escape_recovery(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    check_test_driver_hex_escape_kept(test);
    static const struct
    {
        const char* file;
        const char* option;
        uint32_t errors[2];
        uint32_t warnings[2];
        uint32_t notes[2];
    } fixtures[] =
    {
        { "attributes.c", NULL, { 8, 8 }, { 3, 3 }, { 3, 3 } },
        { "attributes.c", "-w", { 8, 8 }, { 0, 0 }, { 0, 0 } },
        { "attributes.c", "-Werror", { 11, 11 }, { 0, 0 }, { 3, 3 } },
        { "assertions.c", NULL, { 9, 9 }, { 0, 0 }, { 1, 1 } },
        { "prefixes.c", NULL, { 9, 7 }, { 9, 11 }, { 6, 8 } },
        { "prefixes.c", "-pedantic", { 9, 7 }, { 9, 13 }, { 6, 8 } },
        { "prefixes.c", "-Wno-invalid-unevaluated-string", { 9, 7 }, { 5, 7 }, { 6, 8 } },
        { "prefixes.c", "-Werror=invalid-unevaluated-string", { 13, 11 }, { 5, 7 }, { 6, 8 } },
        { "prefixes.c", "-w", { 9, 7 }, { 0, 0 }, { 1, 1 } },
        { "unavailable.c", NULL, { 2, 2 }, { 0, 0 }, { 1, 1 } },
        { "standard.c", NULL, { 2, 2 }, { 2, 2 }, { 1, 1 } },
        { "standard.c", "-w", { 2, 2 }, { 0, 0 }, { 0, 0 } },
        { "standard.c", "-Werror", { 4, 4 }, { 0, 0 }, { 1, 1 } },
        { "refused.c", NULL, { 5, 5 }, { 0, 0 }, { 0, 0 } },
        { "mixed.c", NULL, { 5, 5 }, { 2, 2 }, { 1, 1 } },
        { "local.c", NULL, { 2, 2 }, { 1, 1 }, { 1, 1 } },
        { "scopes.c", NULL, { 6, 6 }, { 10, 10 }, { 0, 0 } },
        { "scopes.c", "-w", { 6, 6 }, { 0, 0 }, { 0, 0 } },
        { "scopes.c", "-Werror", { 6, 6 }, { 10, 10 }, { 0, 0 } },
        { "conditions.c", NULL, { 8, 8 }, { 1, 1 }, { 3, 3 } },
        { "conditions.c", "-w", { 8, 8 }, { 0, 0 }, { 2, 2 } },
        { "conditions.c", "-Werror", { 9, 9 }, { 0, 0 }, { 3, 3 } },
        { "condition-use-recovery.c", NULL, { 7, 7 }, { 1, 1 }, { 4, 4 } },
        { "condition-use-recovery.c", "-w", { 7, 7 }, { 0, 0 }, { 4, 4 } },
        { "condition-use-recovery.c", "-Werror", { 8, 8 }, { 0, 0 }, { 4, 4 } },
        { "unsupported.c", NULL, { 4, 4 }, { 4, 4 }, { 0, 0 } },
        { "unknown.c", NULL, { 5, 5 }, { 3, 3 }, { 1, 1 } },
        { "unknown.c", "-w", { 5, 5 }, { 0, 0 }, { 0, 0 } },
        { "unknown.c", "-Werror=unknown-escape-sequence", { 7, 7 }, { 1, 1 }, { 1, 1 } },
        { "raw.c", NULL, { 3, 3 }, { 1, 1 }, { 1, 1 } },
        { "evaluated.c", NULL, { 1, 1 }, { 0, 0 }, { 0, 0 } },
        // A walk-ending literal error must not hide the suffix's hard diagnostics when warnings are suppressed.
        { "unread-escapes.c", NULL, { 6, 6 }, { 1, 1 }, { 0, 0 } },
        { "unread-escapes.c", "-w", { 6, 6 }, { 0, 0 }, { 0, 0 } },
        { "unread-escapes.c", "-Werror", { 7, 7 }, { 0, 0 }, { 0, 0 } },
        { "unread-body.c", NULL, { 5, 5 }, { 1, 1 }, { 0, 0 } },
        { "unread-body.c", "-w", { 5, 5 }, { 0, 0 }, { 0, 0 } },
        { "unread-body.c", "-Werror", { 6, 6 }, { 0, 0 }, { 0, 0 } },
        { "unread-macros.c", NULL, { 5, 5 }, { 1, 1 }, { 6, 6 } },
        { "unread-macros.c", "-w", { 5, 5 }, { 0, 0 }, { 5, 5 } },
        { "unread-numbers.c", NULL, { 3, 3 }, { 0, 0 }, { 0, 0 } },
        { "unread-numbers.c", "-w", { 3, 3 }, { 0, 0 }, { 0, 0 } },
        { "unread-valid.c", NULL, { 0, 0 }, { 1, 1 }, { 0, 0 } },
        { "unread-valid.c", "-w", { 0, 0 }, { 0, 0 }, { 0, 0 } },
        { "unread-valid.c", "-Werror", { 1, 1 }, { 0, 0 }, { 0, 0 } },
        { "valid.c", NULL, { 0, 0 }, { 0, 0 }, { 0, 0 } },
    };
    char object[PATH_MAX];
    char saved[PATH_MAX];
    snprintf(object, sizeof(object), "%s/hex-escape.o", directory);
    snprintf(saved, sizeof(saved), "%s/hex-escape.saved", directory);
    static const char sentinel[] = "preserved malformed-hex output\n";
    const bool prepared = parse_test_write(saved, sentinel, sizeof(sentinel) - 1);
    check_test_expect(test, prepared, "hex escape recovery: output sentinel available");
    for (uint32_t f = 0; prepared && f < BUSTER_ARRAY_LENGTH(fixtures); f += 1)
    {
        for (uint32_t language = 0; language < 2; language += 1)
        {
            if (!check_test_driver_takes())
            {
                continue;
            }
            char relative[256];
            char path[PATH_MAX];
            snprintf(relative, sizeof(relative), "driver/hex_escape_recovery/%s", fixtures[f].file);
            const bool present = check_test_fixture_path(path, sizeof(path), relative) && access(path, R_OK) == 0;
            check_test_expect(test, present, "hex escape recovery: runtime fixture available");
            char expected[32768] = { 0 };
            int oracle = -1;
            bool expected_ready = false;
            for (uint32_t route = 0; present && route < 4; route += 1)
            {
                const bool compile = route == 3;
                char* arguments[18] =
                {
                    (char*)(route == 0 ? clang : executable != NULL ? executable : "/proc/self/exe"),
                    language != 0 ? "-std=gnu23" : "-std=gnu17",
                    compile ? "-c" : "-fsyntax-only",
                    "-fno-caret-diagnostics",
                    "-fno-color-diagnostics",
                    "-ferror-limit=0",
                    path,
                };
                uint32_t used = 7;
                if (fixtures[f].option != NULL)
                {
                    arguments[used++] = (char*)fixtures[f].option;
                }
                if (route != 0)
                {
                    arguments[used++] = "--lanes";
                    arguments[used++] = route == 1 ? "1" : "3";
                }
                if (route >= 2)
                {
                    arguments[used++] = "--deferred-bodies";
                }
                if (compile)
                {
                    arguments[used++] = "-o";
                    arguments[used++] = object;
                }
                arguments[used] = NULL;
                const bool output_ready = !compile || parse_test_write(object, sentinel, sizeof(sentinel) - 1);
                char* text = NULL;
                const int status = output_ready ? check_test_driver_spawn(arguments, &text) : -1;
                char actual[32768] = { 0 };
                const bool fits = text != NULL && check_test_driver_common_output(text, actual, sizeof(actual));
                if (route == 0)
                {
                    oracle = status;
                    expected_ready = fits;
                    memcpy(expected, actual, strlen(actual) + 1);
                }
                const CheckDriverDiagnosticCounts counts = check_test_driver_diagnostic_counts(text);
                const bool same = fits && expected_ready && strcmp(actual, expected) == 0;
                bool output = !compile || check_test_driver_same_files(saved, object);
                if (compile && fixtures[f].errors[language] == 0)
                {
                    uint64_t length = 0;
                    uint8_t* bytes = check_test_driver_read_aligned(object, &length);
                    const Elf64_Ehdr* header = (const Elf64_Ehdr*)bytes;
                    output = bytes != NULL && length >= sizeof(*header) && memcmp(header->e_ident, ELFMAG, SELFMAG) == 0 &&
                             header->e_ident[EI_CLASS] == ELFCLASS64 && header->e_type == ET_REL && header->e_machine == EM_X86_64;
                    free(bytes);
                }
                const bool good = status == (fixtures[f].errors[language] != 0) && status == oracle && same && output &&
                                  counts.errors == fixtures[f].errors[language] && counts.warnings == fixtures[f].warnings[language] &&
                                  counts.notes == fixtures[f].notes[language];
                char description[256];
                snprintf(description, sizeof(description), "hex escape recovery %s option=%s language=%u route=%u: complete Clang diagnostics and output",
                         fixtures[f].file, fixtures[f].option != NULL ? fixtures[f].option : "default", language, route);
                check_test_expect(test, good, description);
                if (!good)
                {
                    fprintf(stderr, "  status=%d Clang=%d output=%u errors=%u/%u warnings=%u/%u notes=%u/%u\nClang:\n%s\nActual:\n%s\n",
                            status, oracle, output, counts.errors, fixtures[f].errors[language], counts.warnings, fixtures[f].warnings[language],
                            counts.notes, fixtures[f].notes[language], expected, text != NULL ? text : "(missing)");
                }
                free(text);
            }
        }
    }
    unlink(object);
    unlink(saved);
}
