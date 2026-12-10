// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Original regressions for #4791: a semantic compile in c89 or C94 (a mode without `//` comments, lexed with
// C_TOKENIZER_LATE_LINE_COMMENTS, #4751) warns once a file at its first `//` comment, as clang's -Wcomment
// extension warning does, and not where that comment is in a skipped group. Included by c_preprocessor_test.c.
// The carets catalog (tests/carets) compares the diagnostics' text whole with Clang's; these count them, in
// both kernels, whole-file and windowed, with the history recorded or deferred.

typedef struct PPLineCommentCase PPLineCommentCase;
struct PPLineCommentCase
{
    const char* name;
    const char* source;
    // A header the source includes, or null.
    const char* header;
    uint32_t standard;
    bool gnu;
    bool digraphs;
    const char* options[2];
    bool suppress;
    uint32_t warnings;
    uint32_t errors;
};

static bool pp_test_line_comment_warnings(const char* directory)
{
    static const PPLineCommentCase cases[] =
    {
        {
            .name = "trailing, no options",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
        },
        {
            .name = "trailing, -Wall",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "trailing, -Wextra alone",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .options = { "-Wextra" },
        },
        {
            .name = "trailing, -Wmost",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .options = { "-Wmost" },
            .warnings = 1,
        },
        {
            .name = "trailing, -pedantic",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .options = { "-pedantic" },
            .warnings = 1,
        },
        {
            .name = "trailing, -Wcomment",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .options = { "-Wcomment" },
            .warnings = 1,
        },
        {
            .name = "trailing, -Wall then -Wno-comment",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .options = { "-Wall", "-Wno-comment" },
        },
        {
            .name = "trailing, -Wno-comment then -Wall",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .options = { "-Wno-comment", "-Wall" },
            .warnings = 1,
        },
        {
            .name = "trailing, -Werror=comment",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .options = { "-Werror=comment" },
            .errors = 1,
        },
        {
            .name = "trailing, -pedantic-errors",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .options = { "-pedantic-errors" },
            .errors = 1,
        },
        {
            .name = "trailing, -Wall under -w",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .options = { "-Wall" },
            .suppress = true,
        },
        {
            .name = "C94 trailing, -Wall",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .digraphs = true,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "gnu89 trailing, -Wall",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1989,
            .gnu = true,
            .options = { "-Wall" },
        },
        {
            .name = "c99 trailing, -Wall",
            .source = "int x = 1; // trailing\nint y = 2; // second\n",
            .standard = 1999,
            .options = { "-Wall" },
        },
        {
            .name = "first in a skipped group, then active",
            .source = "#if 0\nint x; // skipped first\n#endif\nint y; // active later\n",
            .standard = 1989,
            .options = { "-Wall" },
        },
        {
            .name = "only in a skipped group",
            .source = "#if 0\n// only skipped\n#endif\nint x;\n",
            .standard = 1989,
            .options = { "-Wall" },
        },
        {
            .name = "own line in a skipped group, then its #else active",
            .source = "#if 0\n// skipped\n#else\nint x; // active in else\n#endif\n",
            .standard = 1989,
            .options = { "-Wall" },
        },
        {
            .name = "first in a skipped #define",
            .source = "#if 0\n#define M 1 // skipped define\n#endif\nint x; // active\n",
            .standard = 1989,
            .options = { "-Wall" },
        },
        {
            .name = "nested skipped groups",
            .source = "#if 0\n#if 1\n// deep skipped\n#endif\n#endif\nint x; // active later\n",
            .standard = 1989,
            .options = { "-Wall" },
        },
        {
            .name = "on a #if 0 line",
            .source = "#if 0 // zero\nint x; // skipped after\n#endif\nint y; // active later\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "on a skipped #elif line",
            .source = "#if 1\nint a;\n#elif 1 // skipped elif\nint x;\n#endif\nint y; // active later\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "trailing #endif at the end",
            .source = "#if 1\nint x;\n#endif // GUARD\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "at the end, no newline",
            .source = "int x; // trailing no newline",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "a file of one comment",
            .source = "// only comment\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "on a #define line",
            .source = "#define M 1 // in define\nint x = M;\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "on a #define line at the end, unused",
            .source = "#define M 1 // def only\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "in a macro argument",
            .source = "#define M(a) a\nint x = M(1 // arg comment\n);\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "//* before the first true one",
            .source = "int x; //* closed */ int y;\n// real second line\nint z;\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "// in a block comment before it",
            .source = "/* // not line */ int x;\nint y; // real\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "// in a string before it",
            .source = "char*s=\"// not comment\";\nint y; // real\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 1,
        },
        {
            .name = "ignored by a pragma before it",
            .source = "#pragma clang diagnostic ignored \"-Wcomment\"\nint x; // hi\n",
            .standard = 1989,
            .options = { "-Wall" },
        },
        {
            .name = "a header included twice, unguarded, and the main file",
            .source = "#include \"line-comment-header.h\"\n#include \"line-comment-header.h\"\nint m; // main first\n",
            .header = "int h; // header first\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 3,
        },
        {
            .name = "a guarded header included twice, and the main file",
            .source = "#include \"line-comment-header.h\"\n#include \"line-comment-header.h\"\nint m; // main first\n",
            .header = "#ifndef LINE_COMMENT_HEADER_H\n#define LINE_COMMENT_HEADER_H\nint h; // header first\n#endif // LINE_COMMENT_HEADER_H\n",
            .standard = 1989,
            .options = { "-Wall" },
            .warnings = 2,
        },
    };
    char path[4096];
    char header_path[4096];
    snprintf(path, sizeof(path), "%s/line-comment.c", directory);
    snprintf(header_path, sizeof(header_path), "%s/line-comment-header.h", directory);
    uint32_t failures = 0;
    uint32_t runs = 0;
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const PPLineCommentCase* test = cases + c;
        const bool written = pp_test_write_file(path, test->source) && (test->header == NULL || pp_test_write_file(header_path, test->header));
        failures += !written;
        uint32_t option_count = 0;
        while (option_count < BUSTER_ARRAY_LENGTH(test->options) && test->options[option_count] != NULL)
        {
            option_count += 1;
        }
        for (uint32_t mode = 0; written && mode < 8; mode += 1)
        {
            static InternTable table;
            static Preprocessor pp;
            const PPOptions options =
            {
                .language = { .standard = test->standard, .gnu = test->gnu, .digraphs = test->digraphs ? C_DIGRAPHS_ON : C_DIGRAPHS_MODE },
                .scalar = (mode & 1) != 0,
                .defer_history = (mode & 2) != 0,
                .quiet = true,
                .no_standard_includes = true,
                .semantic_pragmas = true,
                .window_bytes = (mode & 4) != 0 ? 24 : 0,
                .suppress_warnings = test->suppress,
                .semantic_warning_options = test->options,
                .semantic_warning_option_count = option_count,
            };
            const bool ready = intern_initialize(&table) && pp_initialize(&pp, &options, &table);
            const bool accepted = ready && pp_run(&pp, path);
            const bool passed = accepted == (test->errors == 0) && pp.warnings == test->warnings && pp.errors == test->errors;
            if (!passed)
            {
                printf("line comment %s mode=%u: accepted=%u warnings=%u (expected %u) errors=%u (expected %u)\n", test->name, mode, accepted, pp.warnings,
                       test->warnings, pp.errors, test->errors);
            }
            failures += !passed;
            runs += 1;
            pp_release(&pp);
            intern_release(&table);
        }
    }
    unlink(path);
    unlink(header_path);
    printf("c89 line comments' -Wcomment warning: %u failures in %u runs\n", failures, runs);
    return failures == 0;
}
