// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// test-tape's part for the reporting variant (#4403, c_tape_r.c and c_tape_report.c). Included by c_tape_test.c.
//
// Each case is a unit the plain unit must leave for a warning the reporting variant says
// (CTapeRequest.out_bail_reportable). The variant then compiles it at the path's own window sizes and at the tests'
// three: what it says must be clang's text (c_tape_report_test_cases.inc: clang 23.1.4's standard error for the
// case's files, frozen, with the files' directory written $R), said once, and its object must be the plain unit's
// under -w, byte for byte. A case with `leaves` is one the variant can't say exactly: it must leave it for that
// reason, having said nothing and written nothing. With -g (#4613) the -g unit must leave it reportable and the
// reporting variant with debug information (c_tape_rg.c) must say the same text and write the -g unit's object
// under -w, byte for byte, at every window size, or leave it the same way.

#ifndef BUSTER_C_TAPE_REPORT_TEST_C
#define BUSTER_C_TAPE_REPORT_TEST_C

typedef struct TapeTestReport TapeTestReport;
struct TapeTestReport
{
    const char* name;
    const char* source;
    uint32_t blank_lines;      // empty lines before the source
    const char* said;          // what clang says of it (NULL with `leaves`)
    const char* leaves;        // what the variant couldn't say exactly
    const char* leaves_plain;  // the plain reason it leaves for (no wrapping: #4800's user unused static)
};

static const TapeTestReport tape_test_report_cases[] = {
#include "buster/compiler/c_tape_report_test_cases.inc"
};

// The -Wall variant that reports (#4647, c_tape_wr.c): units the -Wall variant leaves, under -Wall -Wextra's families,
// for an unused parameter (and the reporting variant's family) and that one says (c_tape_wall_report_test_cases.inc:
// clang's standard error under -Wall -Wextra, frozen, as above), or leaves; and an empty unit (#4648), with -Wpedantic.
static const TapeTestReport tape_test_wall_report_cases[] = {
#include "buster/compiler/c_tape_wall_report_test_cases.inc"
};
#define BUSTER_TAPE_TEST_WALL_FAMILIES ((BUSTER_C_TAPE_WALL_EMPTY_UNIT << 1) - 1u)

// The headers the cases include, under the cases' directory: beside the unit, through two more includes into a
// search directory, and in a system directory, of which clang says nothing.
static const struct
{
    const char* path;
    const char* text;
} tape_test_report_headers[] = {
    { "beside.h", "static inline long beside(long x)\n{\n\treturn x+1UL<<3;\n}\n" },
    { "sub/one.h", "#include \"two.h\"\n" },
    { "sub/two.h", "#include <found.h>\n" },
    { "inc/found.h", "static inline long found(long x) { return x - 1 >> 2; }\n" },
    { "sys/quiet.h", "static inline long quiet(long x) { return x + 1 << 2; }\n" },
    { "inc/stub.h", "static inline int stub(int fd, int flags)\n{\n\treturn fd;\n}\n" },
    { "sys/stubs.h", "static inline int sys_stub(int fd, int flags) { return flags; }\n" },
    { "sys/unused_sys.h",
      "static void unused_sys_helper(int* p) { *p = 1; }\n"
      "__attribute__((always_inline)) static void unused_sys_inline(int* p) { *p = 2; }\n"
      "static int unused_sys_counter;\n"
      "static const int unused_sys_limit = 4;\n" },
    { "inc/unused_user.h",
      "static void unused_user_helper(int* p) { *p = 1; }\n"
      "__attribute__((always_inline)) static void unused_user_inline(int* p) { *p = 2; }\n"
      "static int unused_user_counter;\n"
      "static const int unused_user_limit = 4;\n" },
};

// A unit named without a directory, compiled where it lies: clang's name for the header beside it starts with "./".
static const char tape_test_report_beside_source[] = "#include \"beside.h\"\nlong f(long a) { return beside(a) - 1 >> 1; }\n";
static const char tape_test_report_beside_said[] =
    "In file included from unit.c:1:\n"
    "./beside.h:3:10: warning: operator '<<' has lower precedence than '+'; '+' will be evaluated first [-Wshift-op-parentheses]\n"
    "    3 |         return x+1UL<<3;\n"
    "      |                ~^~~~~~\n"
    "./beside.h:3:10: note: place parentheses around the '+' expression to silence this warning\n"
    "    3 |         return x+1UL<<3;\n"
    "      |                 ^   \n"
    "      |                (    )\n"
    "unit.c:2:35: warning: operator '>>' has lower precedence than '-'; '-' will be evaluated first [-Wshift-op-parentheses]\n"
    "    2 | long f(long a) { return beside(a) - 1 >> 1; }\n"
    "      |                         ~~~~~~~~~~^~~ ~~\n"
    "unit.c:2:35: note: place parentheses around the '-' expression to silence this warning\n"
    "    2 | long f(long a) { return beside(a) - 1 >> 1; }\n"
    "      |                                   ^\n"
    "      |                         (            )\n"
    "2 warnings generated.\n";

// What a compile said (CTapeRequest.say), kept for the test.
typedef struct TapeTestSaid TapeTestSaid;
struct TapeTestSaid
{
    char* text;
    uint64_t length;
    uint32_t calls;
};

static bool tape_test_report_say(void* context, const char* text, uint64_t length)
{
    TapeTestSaid* const said = (TapeTestSaid*)context;
    char* const copy = (char*)malloc(length + 1u);
    if (copy != NULL)
    {
        memcpy(copy, text, length);
        copy[length] = 0;
        free(said->text);
        said->text = copy;
        said->length = length;
    }
    said->calls += 1;
    return copy != NULL;
}

// `text` with each "$R" written as `root`: a string of malloc's.
static char* tape_test_report_expected(const char* text, const char* root)
{
    const size_t root_length = strlen(root);
    size_t length = 0;
    for (const char* p = text; *p != 0; p += 1)
    {
        const bool marker = p[0] == '$' && p[1] == 'R';
        length += marker ? root_length : 1u;
        p += marker ? 1 : 0;
    }
    char* const out = (char*)malloc(length + 1u);
    size_t at = 0;
    for (const char* p = text; out != NULL && *p != 0; p += 1)
    {
        if (p[0] == '$' && p[1] == 'R')
        {
            memcpy(out + at, root, root_length);
            at += root_length;
            p += 1;
        }
        else
        {
            out[at] = *p;
            at += 1;
        }
    }
    if (out != NULL)
    {
        out[at] = 0;
    }
    return out;
}

// The request every compile of a case makes: the case's two search directories, the second a system one.
static CTapeRequest tape_test_report_request(const char* source, const char* object, const char* const* directories, const uint8_t* systems, bool quiet)
{
    return (CTapeRequest){
        .input_path = source,
        .output_path = object,
        .directories = directories,
        .directory_count = 2,
        .directory_system = systems,
        .predefines_text = "",
        .predefines_length = 0,
        .unwind_tables = true,
        .quiet = quiet,
        .release = true,
        .raw_strings = 1,
        .assemble = c_tape_assemble,
    };
}

// Each case of `cases`: left by the plain unit (by the -Wall variant, under -Wall -Wextra's families, where `wall`) for a
// warning the reporting variant (the -Wall variant that reports) says, written by the plain unit under -w, and then
// said and written, or left, by the reporting one at every window size.
static bool tape_test_report_run(const TapeTestReport* cases, uint32_t count, bool wall, const char* root, const char* source, const char* object,
                                 const char* quiet_object, const char* const* directories, const uint8_t* systems, uint32_t* said_count, uint32_t* left_count,
                                 uint32_t* debug_said_count, uint32_t* debug_left_count)
{
    bool ok = true;
    const uint32_t sizes = 1u + (uint32_t)(sizeof(tape_test_windows) / sizeof(tape_test_windows[0]));
    for (uint32_t c = 0; c < count; c += 1)
    {
        const TapeTestReport* const test = cases + c;
        const size_t text_length = strlen(test->source);
        char* const text = (char*)malloc(test->blank_lines + text_length + 1u);
        bool passed = text != NULL;
        if (passed)
        {
            memset(text, '\n', test->blank_lines);
            memcpy(text + test->blank_lines, test->source, text_length + 1u);
            passed = tape_test_write(source, text, test->blank_lines + text_length);
        }
        free(text);
        // The plain unit leaves it, for a warning the reporting variant says; under -w it writes the object.
        const char* reason = NULL;
        bool reportable = false;
        CTapeRequest loud = tape_test_report_request(source, object, directories, systems, false);
        loud.out_bail_reason = &reason;
        loud.out_bail_reportable = &reportable;
        loud.wall_families = wall ? BUSTER_TAPE_TEST_WALL_FAMILIES : 0u;
        (void)unlink(object);
        if (passed && ((wall ? c_tape_compile_w(&loud, 0, 0) : c_tape_compile(&loud, 0, 0)) != 1 || !reportable))
        {
            fprintf(stderr, "test-tape: %s: the %s did not leave it for the reporting variant (%s)\n", test->name, wall ? "-Wall variant" : "plain unit",
                    reason != NULL ? reason : "it wrote the unit");
            passed = false;
        }
        const CTapeRequest quiet = tape_test_report_request(source, quiet_object, directories, systems, true);
        uint64_t quiet_size = 0;
        uint8_t* const quiet_bytes = passed && c_tape_compile(&quiet, 0, 0) == 0 ? tape_test_read(quiet_object, &quiet_size) : NULL;
        if (passed && quiet_bytes == NULL)
        {
            fprintf(stderr, "test-tape: %s: the plain unit did not write it under -w\n", test->name);
            passed = false;
        }
        char* const expected = test->said != NULL ? tape_test_report_expected(test->said, root) : NULL;
        for (uint32_t w = 0; w < sizes && passed; w += 1)
        {
            const uint32_t window = w == 0 ? 0 : tape_test_windows[w - 1u][0];
            const uint32_t segment = w == 0 ? 0 : tape_test_windows[w - 1u][1];
            TapeTestSaid said = { 0 };
            CTapeRequest request = tape_test_report_request(source, object, directories, systems, false);
            request.out_bail_reason = &reason;
            request.say = tape_test_report_say;
            request.say_context = &said;
            request.wall_families = wall ? BUSTER_TAPE_TEST_WALL_FAMILIES : 0u;
            reason = NULL;
            (void)unlink(object);
            const int status = wall ? c_tape_compile_wr(&request, window, segment) : c_tape_compile_r(&request, window, segment);
            uint64_t size = 0;
            uint8_t* const bytes = tape_test_read(object, &size);
            if (test->leaves != NULL || test->leaves_plain != NULL)
            {
                char wanted[256];
                if (test->leaves_plain != NULL)
                {
                    (void)snprintf(wanted, sizeof(wanted), "%s", test->leaves_plain);
                }
                else
                {
                    (void)snprintf(wanted, sizeof(wanted), "a warning the reporting variant can't say exactly (%s)", test->leaves);
                }
                if (status != 1 || reason == NULL || strcmp(reason, wanted) != 0 || said.calls != 0 || bytes != NULL)
                {
                    fprintf(stderr, "test-tape: %s: at window %u the reporting variant did not leave it for \"%s\" (status %d, %s, said %u times%s)\n", test->name, window,
                            wanted, status, reason != NULL ? reason : "no reason", said.calls, bytes != NULL ? ", an object written" : "");
                    passed = false;
                }
            }
            else
            {
                const bool silent = expected != NULL && expected[0] == 0;
                const bool text_same = expected != NULL && (silent ? said.calls == 0 : said.calls == 1 && said.length == strlen(expected) && memcmp(said.text, expected, said.length) == 0);
                const bool object_same = bytes != NULL && size == quiet_size && memcmp(bytes, quiet_bytes, size) == 0;
                if (status != 0 || !text_same || !object_same)
                {
                    fprintf(stderr, "test-tape: %s: at window %u the reporting variant %s (status %d%s%s)\n", test->name, window,
                            status != 0 ? "left the unit" : !text_same ? "did not say what clang says" : "wrote another object than the plain unit's under -w", status,
                            reason != NULL ? ", " : "", reason != NULL ? reason : "");
                    if (status == 0 && !text_same)
                    {
                        fprintf(stderr, "said (%u times):\n%s\nexpected:\n%s\n", said.calls, said.text != NULL ? said.text : "", expected != NULL ? expected : "");
                    }
                    passed = false;
                }
            }
            free(bytes);
            free(said.text);
        }
        // With -g (#4613, not the -Wall variant's, which has no -g): the -g unit leaves the case reportable, and
        // the reporting variant with debug information says clang's text and writes the -g unit's object under
        // -w, byte for byte, at every window size, or leaves the case as the reporting variant does.
        if (passed && !wall)
        {
            const CTapeRequest quiet_g = tape_test_report_request(source, quiet_object, directories, systems, true);
            uint64_t quiet_g_size = 0;
            uint8_t* const quiet_g_bytes = c_tape_compile_g(&quiet_g, 0, 0) == 0 ? tape_test_read(quiet_object, &quiet_g_size) : NULL;
            if (quiet_g_bytes == NULL)
            {
                fprintf(stderr, "test-tape: %s: the -g unit did not write it under -w\n", test->name);
                passed = false;
            }
            bool g_reportable = false;
            CTapeRequest loud_g = tape_test_report_request(source, object, directories, systems, false);
            loud_g.out_bail_reason = &reason;
            loud_g.out_bail_reportable = &g_reportable;
            (void)unlink(object);
            if (passed && (c_tape_compile_g(&loud_g, 0, 0) != 1 || !g_reportable))
            {
                fprintf(stderr, "test-tape: %s: the -g unit did not leave it for the reporting variant with debug information (%s)\n", test->name,
                        reason != NULL ? reason : "it wrote the unit");
                passed = false;
            }
            for (uint32_t w = 0; w < sizes && passed; w += 1)
            {
                const uint32_t window = w == 0 ? 0 : tape_test_windows[w - 1u][0];
                const uint32_t segment = w == 0 ? 0 : tape_test_windows[w - 1u][1];
                TapeTestSaid said = { 0 };
                CTapeRequest request = tape_test_report_request(source, object, directories, systems, false);
                request.out_bail_reason = &reason;
                request.say = tape_test_report_say;
                request.say_context = &said;
                reason = NULL;
                (void)unlink(object);
                const int status = c_tape_compile_rg(&request, window, segment);
                uint64_t size = 0;
                uint8_t* const bytes = tape_test_read(object, &size);
                if (test->leaves != NULL || test->leaves_plain != NULL)
                {
                    char wanted[256];
                    if (test->leaves_plain != NULL)
                    {
                        (void)snprintf(wanted, sizeof(wanted), "%s", test->leaves_plain);
                    }
                    else
                    {
                        (void)snprintf(wanted, sizeof(wanted), "a warning the reporting variant can't say exactly (%s)", test->leaves);
                    }
                    const bool reason_same = test->leaves_plain != NULL || (reason != NULL && strcmp(reason, wanted) == 0);
                    if (status != 1 || !reason_same || said.calls != 0 || bytes != NULL)
                    {
                        fprintf(stderr, "test-tape: %s: at window %u the reporting variant with debug information did not leave it for \"%s\" (status %d, %s, said %u times%s)\n",
                                test->name, window, wanted, status, reason != NULL ? reason : "no reason", said.calls, bytes != NULL ? ", an object written" : "");
                        passed = false;
                    }
                }
                else
                {
                    const bool silent = expected != NULL && expected[0] == 0;
                    const bool text_same = expected != NULL && (silent ? said.calls == 0 : said.calls == 1 && said.length == strlen(expected) && memcmp(said.text, expected, said.length) == 0);
                    const bool object_same = bytes != NULL && size == quiet_g_size && memcmp(bytes, quiet_g_bytes, size) == 0;
                    if (status != 0 || !text_same || !object_same)
                    {
                        fprintf(stderr, "test-tape: %s: at window %u the reporting variant with debug information %s (status %d%s%s)\n", test->name, window,
                                status != 0 ? "left the unit" : !text_same ? "did not say what clang says" : "wrote another object than the -g unit's under -w", status,
                                reason != NULL ? ", " : "", reason != NULL ? reason : "");
                        if (status == 0 && !text_same)
                        {
                            fprintf(stderr, "said (%u times):\n%s\nexpected:\n%s\n", said.calls, said.text != NULL ? said.text : "", expected != NULL ? expected : "");
                        }
                        passed = false;
                    }
                }
                free(bytes);
                free(said.text);
            }
            if (passed && debug_said_count != NULL && test->leaves == NULL && test->leaves_plain == NULL)
            {
                *debug_said_count += 1u;
            }
            if (passed && debug_left_count != NULL && (test->leaves != NULL || test->leaves_plain != NULL))
            {
                *debug_left_count += 1u;
            }
            free(quiet_g_bytes);
        }
        free(expected);
        free(quiet_bytes);
        *said_count += passed && test->leaves == NULL && test->leaves_plain == NULL;
        *left_count += passed && (test->leaves != NULL || test->leaves_plain != NULL);
        ok = ok && passed;
    }
    return ok;
}

static bool tape_test_reports(const char* directory)
{
    char root[512];
    char path[768];
    char source[768];
    char object[768];
    char quiet_object[768];
    char include[768];
    char system[768];
    const int root_length = snprintf(root, sizeof(root), "%s/buster_tape_test_%ld_reports", directory, (long)getpid());
    bool made = root_length > 0 && (size_t)root_length < sizeof(root) - 64u && mkdir(root, 0700) == 0;
    static const char* const subdirectories[] = { "sub", "inc", "sys" };
    for (uint32_t i = 0; i < sizeof(subdirectories) / sizeof(subdirectories[0]) && made; i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/%s", root, subdirectories[i]);
        made = mkdir(path, 0700) == 0;
    }
    for (uint32_t i = 0; i < sizeof(tape_test_report_headers) / sizeof(tape_test_report_headers[0]) && made; i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/%s", root, tape_test_report_headers[i].path);
        made = tape_test_write(path, tape_test_report_headers[i].text, strlen(tape_test_report_headers[i].text));
    }
    (void)snprintf(source, sizeof(source), "%s/unit.c", root);
    (void)snprintf(object, sizeof(object), "%s/unit.o", root);
    (void)snprintf(quiet_object, sizeof(quiet_object), "%s/quiet.o", root);
    (void)snprintf(include, sizeof(include), "%s/inc", root);
    (void)snprintf(system, sizeof(system), "%s/sys", root);
    const char* const directories[2] = { include, system };
    static const uint8_t systems[2] = { 0, 1 };
    bool ok = made;
    if (!made)
    {
        fprintf(stderr, "test-tape: the reporting variant's files could not be made under %s\n", root);
    }
    uint32_t said_count = 0;
    uint32_t left_count = 0;
    uint32_t debug_said_count = 0;
    uint32_t debug_left_count = 0;
    uint32_t wall_said = 0;
    uint32_t wall_left = 0;
    const uint32_t sizes = 1u + (uint32_t)(sizeof(tape_test_windows) / sizeof(tape_test_windows[0]));
    if (made)
    {
        ok = tape_test_report_run(tape_test_report_cases, (uint32_t)(sizeof(tape_test_report_cases) / sizeof(tape_test_report_cases[0])), false, root, source, object,
                                  quiet_object, directories, systems, &said_count, &left_count, &debug_said_count, &debug_left_count) && ok;
        ok = tape_test_report_run(tape_test_wall_report_cases, (uint32_t)(sizeof(tape_test_wall_report_cases) / sizeof(tape_test_wall_report_cases[0])), true, root,
                                  source, object, quiet_object, directories, systems, &wall_said, &wall_left, NULL, NULL) && ok;
    }
    // The unit named without a directory, in a child whose working directory is the cases': the names clang gives.
    if (made)
    {
        made = tape_test_write(source, tape_test_report_beside_source, sizeof(tape_test_report_beside_source) - 1u);
        (void)snprintf(path, sizeof(path), "%s/said.txt", root);
        fflush(NULL);
        const pid_t child = made ? fork() : -1;
        if (child == 0)
        {
            static const char* const beside_directories[2] = { "inc", "sys" };
            TapeTestSaid said = { 0 };
            CTapeRequest request = tape_test_report_request("unit.c", "unit.o", beside_directories, systems, false);
            request.say = tape_test_report_say;
            request.say_context = &said;
            // With -g (#4613) the reporting variant with debug information says the same text here.
            TapeTestSaid said_g = { 0 };
            CTapeRequest request_g = tape_test_report_request("unit.c", "unit.o", beside_directories, systems, false);
            request_g.say = tape_test_report_say;
            request_g.say_context = &said_g;
            const bool compiled = chdir(root) == 0 && c_tape_compile_r(&request, 0, 0) == 0 && said.calls == 1 && c_tape_compile_rg(&request_g, 0, 0) == 0 &&
                                  said_g.calls == 1 && said_g.length == said.length && memcmp(said_g.text, said.text, said.length) == 0;
            const bool wrote = compiled && tape_test_write(path, said.text, said.length);
            free(said.text);
            free(said_g.text);
            _exit(wrote ? 0 : 1);
        }
        int waited = 0;
        uint64_t size = 0;
        uint8_t* const bytes = child > 0 && waitpid(child, &waited, 0) == child && WIFEXITED(waited) && WEXITSTATUS(waited) == 0 ? tape_test_read(path, &size) : NULL;
        if (bytes == NULL || size != sizeof(tape_test_report_beside_said) - 1u || memcmp(bytes, tape_test_report_beside_said, size) != 0)
        {
            fprintf(stderr, "test-tape: a unit named without a directory: the reporting variant did not say what clang says\nsaid:\n%.*s\nexpected:\n%s\n", (int)size,
                    bytes != NULL ? (const char*)bytes : "", tape_test_report_beside_said);
            ok = false;
        }
        free(bytes);
        (void)unlink(path);
    }
    // The files go; what a failed case left stays beside them for a look.
    (void)unlink(source);
    (void)unlink(object);
    (void)unlink(quiet_object);
    for (uint32_t i = 0; i < sizeof(tape_test_report_headers) / sizeof(tape_test_report_headers[0]); i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/%s", root, tape_test_report_headers[i].path);
        (void)unlink(path);
    }
    for (uint32_t i = 0; i < sizeof(subdirectories) / sizeof(subdirectories[0]); i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/%s", root, subdirectories[i]);
        (void)rmdir(path);
    }
    (void)rmdir(root);
    if (ok)
    {
        printf("test-tape: the reporting variant said %u units as clang does at %u window sizes, each object the plain unit's under -w, and left %u it can't say exactly\n",
               said_count, sizes, left_count);
        printf("test-tape: the reporting variant with -g said %u units as clang does at %u window sizes, each object the -g unit's under -w, and left %u it can't say exactly\n",
               debug_said_count, sizes, debug_left_count);
        printf("test-tape: the -Wall variant that reports said %u units as clang does under -Wall -Wextra at %u window sizes, each object the plain unit's under -w, and left %u it "
               "can't say exactly\n",
               wall_said, sizes, wall_left);
    }
    return ok;
}

#endif
