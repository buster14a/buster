// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Independent CLI fixtures for #1125's default-deny boundary, not generated from the admission tables. Included by
// c_check_hardening_driver_test.c after its command helper; its source and output sentinels belong to that caller.
//
// #4744's -mno-sse2 / -mno-80387 rows (check_test_driver_no_sse2_80387 below) sit here because they are the
// driver's option contracts: clang refuses a double register result where SSE2 is disabled and long double uses
// where x87 is, on the tape route and the full pipeline alike, and neither on an integer-only unit.

// One -mno-sse2 / -mno-80387 row (#4744): `error` null where clang accepts (status 0, an object written), else
// status 1, that diagnostic, and the sentinel output preserved. `action` is the admission helper's (0 a plain -c,
// whose tape route `scalar` false takes and scalar true leaves; 2 a link; 3 -fsyntax-only).
static void check_test_driver_no_sse2_case(CheckTest* test, const char* executable, const char* output, const char* saved, const char* sentinel, const char* file,
                                           const char* const* options, uint32_t option_count, const char* error, bool scalar, uint32_t action)
{
    unlink(output);
    const bool prepared = parse_test_write(output, sentinel, strlen(sentinel));
    char* text = NULL;
    const int status = check_test_driver_hardening_command(executable, file, output, action, scalar, false, options, option_count, &text);
    const bool preserved = error == NULL ? access(output, F_OK) == 0 : check_test_driver_same_files(saved, output);
    char label[384];
    snprintf(label, sizeof(label), "%s %s scalar=%u action=%u", file, error != NULL ? error : "accepted", scalar, action);
    check_test_expect(test,
                      prepared && status == (error != NULL ? 1 : 0) && preserved && (error == NULL || (text != NULL && strstr(text, error) != NULL)), label);
    free(text);
}

// -mno-sse2 and -mno-80387 (#4744), against clang 23's matrix: a double result (and a float result, a double
// local, an integer unit) under -mno-sse2 at -c and at a link, silent at -fsyntax-only; a long double result and
// use under -mno-80387; the last -m flag of a pair wins, and no -march overrides a disabling one in either order.
static void check_test_driver_no_sse2_80387(CheckTest* test, const char* executable, const char* directory, const char* integer, const char* output, const char* saved,
                                            const char* sentinel)
{
    static const char dblret_text[] = "double f(void) { return 1.0; }\n";
    static const char dblmain_text[] = "double f(void) { return 1.0; }\nint main(void) { return f() != 1.0; }\n";
    static const char fltret_text[] = "float f(void) { return 1.0f; }\n";
    static const char dbllocal_text[] = "int f(void) { double x = 1.0; return x != 0; }\n";
    static const char lduse_text[] = "long double g;\nlong double f(void) { return g; }\n";
    static const char ldmain_text[] = "long double g;\nint main(void) { return g != 0; }\n";
    const char* const no_sse2[] = { "-mno-sse2" };
    const char* const no_80387[] = { "-mno-80387" };
    const char* const sse2_on_then_off[] = { "-msse2", "-mno-sse2" };
    const char* const sse2_off_then_on[] = { "-mno-sse2", "-msse2" };
    const char* const sse2_march[] = { "-mno-sse2", "-march=x86-64" };
    const char* const march_sse2[] = { "-march=x86-64", "-mno-sse2" };
    const char* const x87_on_then_off[] = { "-m80387", "-mno-80387" };
    const char* const x87_off_then_on[] = { "-mno-80387", "-m80387" };
    const char* const x87_march[] = { "-mno-80387", "-march=x86-64" };
    const char* const both_off[] = { "-mno-sse2", "-mno-80387" };
    char dblret[256];
    char dblmain[256];
    char fltret[256];
    char dbllocal[256];
    char lduse[256];
    char ldmain[256];
    snprintf(dblret, sizeof(dblret), "%s/mno-sse2-dblret.c", directory);
    snprintf(dblmain, sizeof(dblmain), "%s/mno-sse2-dblmain.c", directory);
    snprintf(fltret, sizeof(fltret), "%s/mno-sse2-fltret.c", directory);
    snprintf(dbllocal, sizeof(dbllocal), "%s/mno-sse2-dbllocal.c", directory);
    snprintf(lduse, sizeof(lduse), "%s/mno-80387-lduse.c", directory);
    snprintf(ldmain, sizeof(ldmain), "%s/mno-80387-ldmain.c", directory);
    const bool written = parse_test_write(dblret, dblret_text, sizeof(dblret_text) - 1) && parse_test_write(dblmain, dblmain_text, sizeof(dblmain_text) - 1) &&
                         parse_test_write(fltret, fltret_text, sizeof(fltret_text) - 1) && parse_test_write(dbllocal, dbllocal_text, sizeof(dbllocal_text) - 1) &&
                         parse_test_write(lduse, lduse_text, sizeof(lduse_text) - 1) && parse_test_write(ldmain, ldmain_text, sizeof(ldmain_text) - 1);
    check_test_expect(test, written, "-mno-sse2/-mno-80387 fixture sources are written");
    if (written)
    {
        const char* const sse2_error = "SSE2 register return with SSE2 disabled";
        const char* const ld_error = "'g' requires  'long double' type support";
        // A double result: refused on the tape route (action 0, not scalar) and the full pipeline, at a link too;
        // silent at -fsyntax-only, as at clang's code generation check.
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dblret, no_sse2, 1, sse2_error, false, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dblret, no_sse2, 1, sse2_error, true, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dblret, no_sse2, 1, NULL, true, 3);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dblmain, no_sse2, 1, sse2_error, true, 2);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dblmain, no_sse2, 1, sse2_error, false, 2);
        // Ordering: the last of the pair wins, and no -march re-enables what a disabling flag took, in either order.
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dblret, sse2_on_then_off, 2, sse2_error, true, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dblret, sse2_off_then_on, 2, NULL, true, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dblret, sse2_march, 2, sse2_error, true, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dblret, march_sse2, 2, sse2_error, true, 0);
        // Controls clang accepts: an integer unit under either flag, a float result and a double local under
        // -mno-sse2, and a double result with both SSE2 and x87 off.
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, integer, no_sse2, 1, NULL, false, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, integer, no_80387, 1, NULL, false, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, fltret, no_sse2, 1, NULL, true, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dbllocal, no_sse2, 1, NULL, true, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, dblret, both_off, 2, NULL, true, 0);
        // A long double use and result: refused on both routes and at a link, with the pair's last flag winning.
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, lduse, no_80387, 1, ld_error, false, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, lduse, no_80387, 1, ld_error, true, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, ldmain, no_80387, 1, ld_error, true, 2);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, lduse, x87_on_then_off, 2, ld_error, true, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, lduse, x87_off_then_on, 2, NULL, true, 0);
        check_test_driver_no_sse2_case(test, executable, output, saved, sentinel, lduse, x87_march, 2, ld_error, true, 0);
    }
    unlink(dblret);
    unlink(dblmain);
    unlink(fltret);
    unlink(dbllocal);
    unlink(lduse);
    unlink(ldmain);
}

static void check_test_driver_option_admission(CheckTest* test, const char* executable, const char* directory, const char* source, const char* output, const char* saved, const char* reference, const char* sentinel)
{
    static const char* const refused[] = {
        "-fbuster-unknown",
        "-fno-buster-unknown",
        "-mbuster-unknown",
        "-mretpoline",
        "-mspeculative-load-hardening",
        "-mlvi-hardening",
        "-mharden-sls=all",
        "-mfunction-return=thunk-extern",
        "-mstackrealign",
        "-mms-bitfields",
        "-mno-sse2-bogus",
        "-fsanitize-coverage-allowlist=missing.txt",
        "-fsanitize-coverage-ignorelist=missing.txt",
        "-fsanitize-coverage-type=3",
        "-fno-sanitize-coverage-allowlist=missing.txt",
        "-flto",
        "-flto=thin",
        "-fopenacc",
        "-fno-builtin-",
        "-fno-split-stack-bogus",
        "-fdiagnostics-color=bogus",
        "-fdiagnostics-color=never-bogus",
        "-fdiagnostics-buster-unknown",
        "-fsyntax-only-bogus",
        "-fwrapv=bogus",
        "-mpascal-strings",
        "-municode-bogus",
    };
    char label[256];
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(refused); i += 1)
    {
        const char* options[] = { refused[i] };
        char expected[256];
        snprintf(expected, sizeof(expected), "error: unsupported code generation option '%s'", refused[i]);
        // The first four exercise every semantic action, both tiers, with/without an existing destination. The
        // remaining spellings check the independent admission boundary once rather than multiplying subprocesses.
        const uint32_t actions = i < 4 ? 7 : 1;
        const uint32_t tiers = i < 4 ? 2 : 1;
        for (uint32_t tier = 0; tier < tiers; tier += 1)
        {
            for (uint32_t action = 0; action < actions; action += 1)
            {
                for (uint32_t existing = 0; existing < 2; existing += 1)
                {
                    unlink(output);
                    const bool prepared = existing == 0 || parse_test_write(output, sentinel, strlen(sentinel));
                    char* text = NULL;
                    const int status = check_test_driver_hardening_command(executable, source, output, action, tier != 0, tier != 0, options, 1, &text);
                    const bool preserved = existing != 0 ? check_test_driver_same_files(saved, output) : access(output, F_OK) != 0;
                    snprintf(label, sizeof(label), "option admission %s tier=%u action=%u existing=%u", refused[i], tier, action, existing);
                    check_test_expect(test, prepared && status == 1 && text != NULL && strstr(text, expected) != NULL && preserved, label);
                    free(text);
                }
            }
        }
    }
    // Unknown options still cannot turn a missing source into the first error, and the first unknown option wins.
    char missing[256];
    snprintf(missing, sizeof(missing), "%s/option-admission-missing.c", directory);
    unlink(missing);
    unlink(output);
    char* missing_arguments[] = { (char*)executable, "-c", missing, "-fbuster-unknown", "-mbuster-unknown", "-o", (char*)output, NULL };
    char* text = NULL;
    const int missing_status = check_test_driver_spawn(missing_arguments, &text);
    check_test_expect(test, missing_status == 1 && text != NULL && strstr(text, "unsupported code generation option '-fbuster-unknown'") != NULL && access(output, F_OK) != 0,
                      "an unknown codegen option precedes source IO and retains its spelling");
    free(text);
    // An unsupported option cannot be hidden by a later compatibility option. No generic negative-prefix escape.
    const char* mixed[] = { "-mretpoline", "-m64", "-fno-lto" };
    text = NULL;
    const int mixed_status = check_test_driver_hardening_command(executable, source, output, 0, false, false, mixed, BUSTER_ARRAY_LENGTH(mixed), &text);
    check_test_expect(test, mixed_status == 1 && text != NULL && strstr(text, "unsupported code generation option '-mretpoline'") != NULL && access(output, F_OK) != 0,
                      "later admitted options do not erase a codegen refusal");
    free(text);
    // The include's next argument is a value even when the same word would be an unknown option on its own.
    char header[256];
    snprintf(header, sizeof(header), "%s/-fbuster-unknown", directory);
    const bool header_written = parse_test_write(header, "\n", 1);
    const char* include[] = { "-I", directory, "-include", "-fbuster-unknown" };
    text = NULL;
    const int included = check_test_driver_hardening_command(executable, source, output, 0, false, false, include, BUSTER_ARRAY_LENGTH(include), &text);
    check_test_expect(test, header_written && included == 0 && access(output, F_OK) == 0, "unknown codegen spelling consumed as an include filename is a value");
    free(text);
    unlink(header);
    // Every documented compatibility spelling is exact. These ask for default output or permit, but do not require,
    // optimizations. Compare bytes with a fresh baseline in each tier; the fixture has no option-sensitive macros.
    static const char* const compatible[] = {
        "-fno-lto",
        "-fno-split-stack",
        "-fno-trapv",
        "-fno-strict-aliasing",
        "-fno-semantic-interposition",
        "-fdiagnostics-color=never",
        "-m64",
        "-mred-zone",
        "-mno-ms-bitfields",
        // The frame pointer's defaults (#177): none kept, and the leaf rule alone keeps none either.
        "-fomit-frame-pointer",
        "-mno-omit-leaf-frame-pointer",
        "-momit-leaf-frame-pointer",
        // Stack-clash protection's default (#177): no probes.
        "-fno-stack-clash-protection",
    };
    for (uint32_t tier = 0; tier < 2; tier += 1)
    {
        unlink(reference);
        unlink(output);
        text = NULL;
        const int baseline = check_test_driver_hardening_command(executable, source, reference, 0, tier != 0, tier != 0, NULL, 0, &text);
        free(text);
        text = NULL;
        const int status = check_test_driver_hardening_command(executable, source, output, 0, tier != 0, tier != 0, compatible, BUSTER_ARRAY_LENGTH(compatible), &text);
        check_test_expect(test, baseline == 0 && status == 0 && check_test_driver_same_files(reference, output), "admitted compatibility options preserve object bytes");
        free(text);
    }
    // Preprocessing deliberately models flags without promising code generation; it does not use this scanner.
    const char* preprocessed[] = { "-mretpoline", "-fbuster-unknown", "-fsanitize-coverage-allowlist=missing.txt" };
    unlink(output);
    text = NULL;
    const int preprocessing = check_test_driver_hardening_command(executable, source, output, 7, false, false, preprocessed, BUSTER_ARRAY_LENGTH(preprocessed), &text);
    check_test_expect(test, preprocessing == 0 && access(output, F_OK) == 0, "pure preprocessing retains its own option contract");
    free(text);
    check_test_driver_no_sse2_80387(test, executable, directory, source, output, saved, sentinel);
}
