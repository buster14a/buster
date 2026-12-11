// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Private fixtures belong to the frontend unit; common test helpers stay at their original positions for other units.
// Standalone source preprocessing, without a unity-unit selector, keeps the whole file.
// test-parser: c_parser.c's checks (AGENTS.md, "Parser tests"). Every unit is parsed in full and tree-only, which must
// agree; on a valid unit the tree must keep its invariants and its postorder must be a depth-first walk's; then the
// kernels' own checks, and the batches' frozen digests of the vector path's outputs (#2924). On:
//   - snippets (parse_test_snippets): valid and invalid code, each with the first error clang gives (or none), which our
//     parser must give at the same line and column with the same message; with --clang, each expectation is checked
//     against clang too.
//   - without files, generated inputs: random streams of tokens, the snippets at every block alignment, and deep
//     nesting; and the driver (run_parse_command): its statuses and messages, runs that must leave nothing behind, and
//     every reservation of a run failed in turn, in children whose address space is limited.
//   - files: every .c file under each path, preprocessed and parsed, must be accepted; with --clang, clang decides,
//     and the parser must accept exactly what `clang -fsyntax-only` accepts.
//   - mutations (--mutations N): N mutated copies of the files (a token deleted, duplicated, or swapped with the next,
//     in the -E text, with spaces kept around the change). With --clang, each is checked against clang: a file clang
//     accepts must be accepted, and one whose first error is a "Parse Issue" must be rejected with its first error on
//     the same line. Without, each takes the unit's checks, as any file.
// The checks that take no input (the snippets, the trees, the workspace, the kernels' tables and the handoff's streams)
// run with files too, but with --files-only, for a run of files beside one without (the correctness list's): those
// checks read neither the files nor their options but --seed and the language, which -std and the -f options of its
// keywords and digraphs give, so a second run with the same would repeat them.
//
// main.c includes this file after c_parser.c. Layout: running the parser on a file (ParseTestOutcome,
// parse_test_parse_file), running clang (parse_test_clang), the snippets, the trees, the kernels, the paths on one
// file, K6's failures on valid code (--explain), a look at a tree (--print-tree), the files and the mutations, the
// generated inputs, the driver, then run_parser_tests.

#include "buster/compiler/test_paths.h"
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

extern char** environ;

// What one file's parse gave: whether it preprocessed and parsed, and its first diagnostic's place and message.
typedef struct ParseTestOutcome ParseTestOutcome;
struct ParseTestOutcome
{
    bool preprocessed;
    bool parsed;
    bool out_of_memory;
    uint32_t errors;
    // The first error's presumed line and column (0 if none), and its message.
    uint32_t line;
    uint32_t column;
    char message[256];
    uint32_t tokens;
};

// The outcome of a parse: its errors, and the first one's presumed line and column and message.
static ParseTestOutcome parse_test_outcome(const Parser* parser, Preprocessor* pp)
{
    ParseTestOutcome result = { .preprocessed = true, .parsed = parser->errors == 0, .errors = parser->errors, .tokens = parser->tokens.count };
    for (uint32_t d = 0; d < parser->diagnostic_count && result.line == 0; d += 1)
    {
        const ParseDiagnostic* diagnostic = &parser->diagnostics[d];
        if (diagnostic->error)
        {
            const uint32_t location = parse_diagnostic_location(parser, pp, diagnostic);
            const uint32_t range = pp_find_range(pp, location);
            if (range != BUSTER_PP_NONE && pp->ranges[range].file != BUSTER_PP_NONE)
            {
                const char* name;
                uint32_t name_length;
                pp_line_of(pp, range, location, &result.column);
                result.line = pp_presumed(pp, location, &name, &name_length);
            }
            parse_diagnostic_message(parser, pp, diagnostic, result.message, sizeof(result.message));
        }
    }
    return result;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_FRONTEND
// Preprocesses and parses `path` with `options`. Diagnostics are not printed.
static ParseTestOutcome parse_test_parse_file(const char* path, const PPOptions* options)
{
    ParseTestOutcome result = { 0 };
    static InternTable table;
    static Preprocessor pp;
    static Parser parser;
    const ParseOptions parse_options = { 0 };
    if (intern_initialize(&table) && pp_initialize(&pp, options, &table) && parse_initialize(&parser, &parse_options, options->language))
    {
        // The preprocessor's own diagnostics go to stderr; a file here is valid C for the preprocessor.
        if (pp_run(&pp, path))
        {
            parse_translation_unit(&parser, &pp);
            result = parse_test_outcome(&parser, &pp);
        }
        parse_release(&parser);
        pp_release(&pp);
        intern_release(&table);
    }
    else
    {
        result.out_of_memory = true;
    }
    return result;
}
#endif
// A run of the tests' pseudo-random numbers (SplitMix64, public domain).
static uint64_t parse_test_random(uint64_t* state)
{
    *state += 0x9e3779b97f4a7c15ull;
    uint64_t z = *state;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

// ---------------------------------------------------------------------------------------------------------------------
// Running clang

// What clang said of one file: whether it rejected it, and its first error's line, column, message and category.
typedef struct ParseTestClang ParseTestClang;
struct ParseTestClang
{
    bool rejected;
    uint32_t line;
    uint32_t column;
    bool parse_issue;
    char message[256];
};

// Starts `clang -fsyntax-only` with `arguments` on `count` files at once, its standard error into `output` (a file in
// memory, test_process_file: a pipe would stall clang while another process's is read). False if it couldn't start.
static bool parse_test_clang_spawn(const char* clang_path, const char* const* arguments, uint32_t argument_count, char** paths, uint32_t count, FILE* output, pid_t* child)
{
    const uint32_t fixed = 8;
    char** argv = malloc(sizeof(char*) * (fixed + argument_count + count + 1));
    bool result = argv != 0;
    if (result)
    {
        uint32_t n = 0;
        argv[n++] = (char*)clang_path;
        argv[n++] = "-fsyntax-only";
        argv[n++] = "-w";
        argv[n++] = "-fdiagnostics-show-category=name";
        argv[n++] = "-fno-caret-diagnostics";
        argv[n++] = "-fno-color-diagnostics";
        argv[n++] = "-ferror-limit=0";
        for (uint32_t a = 0; a < argument_count; a += 1)
        {
            argv[n++] = (char*)arguments[a];
        }
        for (uint32_t i = 0; i < count; i += 1)
        {
            argv[n++] = paths[i];
        }
        argv[n] = 0;
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, fileno(output), 2);
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
        // clang reads CPATH and C_INCLUDE_PATH, which the preprocessor doesn't: without them, both search alike.
        uint32_t variables = 0;
        while (environ[variables] != 0)
        {
            variables += 1;
        }
        char** environment = malloc(sizeof(char*) * (variables + 1));
        uint32_t kept = 0;
        for (uint32_t v = 0; environment != 0 && v < variables; v += 1)
        {
            if (strncmp(environ[v], "CPATH=", 6) != 0 && strncmp(environ[v], "C_INCLUDE_PATH=", 15) != 0)
            {
                environment[kept] = environ[v];
                kept += 1;
            }
        }
        if (environment != 0)
        {
            environment[kept] = 0;
        }
        result = environment != 0 && posix_spawnp(child, clang_path, &actions, 0, argv, environment) == 0;
        free(environment);
        posix_spawn_file_actions_destroy(&actions);
        free(argv);
    }
    return result;
}

// Reads each of `count` files' first error from clang's output (whose wait status is `status`) into `results`: one in
// a header the file includes counts for the file. False if clang didn't parse the files: an error no file accounts for
// (clang's driver's, for an unknown option), or a failing exit with no file rejected.
static bool parse_test_clang_parse(FILE* output, int status, char** paths, uint32_t count, ParseTestClang* results)
{
    bool result = fseek(output, 0, SEEK_SET) == 0;
    char line[4096];
    // The file the last "In file included from" line named, whose header the errors after it are in (clang names the
    // includes again only where they change), and whether an error came that no file accounts for.
    static const char included[] = "In file included from ";
    uint32_t including = BUSTER_PARSE_NONE;
    bool unaccounted = false;
    while (result && fgets(line, sizeof(line), output) != 0)
    {
        bool accounted = false;
        for (uint32_t i = 0; i < count; i += 1)
        {
            const size_t length = strlen(paths[i]);
            const size_t prefix = sizeof(included) - 1;
            if (strncmp(line, included, prefix) == 0 && strncmp(line + prefix, paths[i], length) == 0 && line[prefix + length] == ':')
            {
                including = i;
            }
            accounted |= strncmp(line, paths[i], length) == 0 && line[length] == ':';
        }
        const bool error = strstr(line, "error: ") != 0;
        if (error && !accounted && strncmp(line, included, sizeof(included) - 1) != 0 && including != BUSTER_PARSE_NONE && !results[including].rejected)
        {
            // An error in a header: the file that includes it is rejected, at a place in the header.
            results[including].rejected = true;
            results[including].parse_issue = strstr(line, "Parse Issue]") != 0;
            snprintf(results[including].message, sizeof(results[including].message), "%.*s", (int)strcspn(line, "\n"), line);
        }
        unaccounted |= error && !accounted && including == BUSTER_PARSE_NONE;
        // "path:line:column: error: message [category]"
        for (uint32_t i = 0; i < count; i += 1)
        {
            const size_t length = strlen(paths[i]);
            if (!results[i].rejected && strncmp(line, paths[i], length) == 0 && line[length] == ':')
            {
                unsigned line_number = 0;
                unsigned column = 0;
                int consumed = 0;
                if (sscanf(line + length, ":%u:%u: error: %n", &line_number, &column, &consumed) == 2 && consumed != 0)
                {
                    results[i].rejected = true;
                    results[i].line = line_number;
                    results[i].column = column;
                    results[i].parse_issue = strstr(line, "Parse Issue]") != 0;
                    char* message = line + length + consumed;
                    char* bracket = strrchr(message, '[');
                    const size_t message_length = bracket != 0 && bracket > message ? (size_t)(bracket - message - 1) : strcspn(message, "\n");
                    // "[-Wflag,Category]": the message keeps the flag, as clang prints it without -fdiagnostics-show-category
                    // (#1127); "[Category]" alone goes.
                    const char* comma = bracket != 0 && bracket > message ? strrchr(bracket, ',') : 0;
                    const int flags = comma != 0 ? (int)(comma - bracket + 1) : 0;
                    snprintf(results[i].message, sizeof(results[i].message), "%.*s%s%.*s%s", (int)message_length, message, flags != 0 ? " " : "", flags != 0 ? flags - 1 : 0,
                             flags != 0 ? bracket : "", flags != 0 ? "]" : "");
                }
                else if (strstr(line, ": fatal error: ") != 0)
                {
                    results[i].rejected = true;
                }
            }
        }
    }
    bool rejected = false;
    for (uint32_t i = 0; i < count; i += 1)
    {
        rejected |= results[i].rejected;
    }
    return result && !ferror(output) && WIFEXITED(status) && !unaccounted && (WEXITSTATUS(status) == 0 || rejected);
}

// Waits for a process parse_test_clang_spawn started, and reads its files' first errors (parse_test_clang_parse).
static bool parse_test_clang_read(FILE* output, pid_t child, char** paths, uint32_t count, ParseTestClang* results)
{
    int status = 0;
    pid_t waited = -1;
    do
    {
        waited = waitpid(child, &status, 0);
    }
    while (waited < 0 && errno == EINTR);
    return waited == child && parse_test_clang_parse(output, status, paths, count, results);
}

// How many clang processes parse_test_clang runs its files on: at most one per CPU it may run on and one per
// BUSTER_PARSE_TEST_CLANG_FILES files, and at most BUSTER_PARSE_TEST_CLANG_PROCESSES (#465).
#define BUSTER_PARSE_TEST_CLANG_FILES 8
#define BUSTER_PARSE_TEST_CLANG_PROCESSES 8

static uint32_t parse_test_clang_processes(uint32_t count)
{
    const uint32_t cpus = test_process_cpus();
    uint32_t result = (count + BUSTER_PARSE_TEST_CLANG_FILES - 1) / BUSTER_PARSE_TEST_CLANG_FILES;
    result = result < cpus ? result : cpus;
    result = result < BUSTER_PARSE_TEST_CLANG_PROCESSES ? result : BUSTER_PARSE_TEST_CLANG_PROCESSES;
    return result != 0 ? result : 1;
}

// parse_test_clang's runs through the oracle cache (oracle_cache.c, #542): a clang process (or a run of the clang
// server's, oracle_serve) per file, as many at once as parse_test_clang_processes gives for one file per process, its
// dependencies listed, each one's errors read for its file. A file's result is the one a process on several gives it,
// since clang checks each file on its own.
static bool parse_test_clang_cached(const char* clang_path, const char* const* arguments, uint32_t argument_count, char** paths, uint32_t count, ParseTestClang* results)
{
    uint32_t variables = 0;
    while (environ[variables] != 0)
    {
        variables += 1;
    }
    const uint32_t cpus = test_process_cpus();
    const uint32_t at_once = cpus < BUSTER_PARSE_TEST_CLANG_PROCESSES ? cpus : BUSTER_PARSE_TEST_CLANG_PROCESSES;
    const uint32_t fixed = 7;
    char** environment = calloc((size_t)variables + 1, sizeof(char*));
    char** argvs = calloc((size_t)at_once * (fixed + argument_count + 2), sizeof(char*));
    OracleRun runs[BUSTER_PARSE_TEST_CLANG_PROCESSES];
    bool result = environment != 0 && argvs != 0;
    uint32_t kept = 0;
    for (uint32_t v = 0; result && v < variables; v += 1)
    {
        // clang reads CPATH and C_INCLUDE_PATH, which the preprocessor doesn't: without them, both search alike.
        if (strncmp(environ[v], "CPATH=", 6) != 0 && strncmp(environ[v], "C_INCLUDE_PATH=", 15) != 0)
        {
            environment[kept] = environ[v];
            kept += 1;
        }
    }
    uint32_t started = 0;
    uint32_t finished = 0;
    while (environment != 0 && argvs != 0 && finished < count)
    {
        if (started < count && started - finished < at_once)
        {
            char** argv = argvs + (size_t)(started % at_once) * (fixed + argument_count + 2);
            uint32_t n = 0;
            argv[n++] = (char*)clang_path;
            argv[n++] = "-fsyntax-only";
            argv[n++] = "-w";
            argv[n++] = "-fdiagnostics-show-category=name";
            argv[n++] = "-fno-caret-diagnostics";
            argv[n++] = "-fno-color-diagnostics";
            argv[n++] = "-ferror-limit=0";
            for (uint32_t a = 0; a < argument_count; a += 1)
            {
                argv[n++] = (char*)arguments[a];
            }
            argv[n++] = paths[started];
            argv[n] = 0;
            runs[started % at_once] = (OracleRun){
                .purpose = "parser: clang -fsyntax-only",
                .arguments = argv,
                .environment = environment,
                .dependencies = true,
            };
            result = oracle_run_start(&runs[started % at_once]) && result;
            started += 1;
        }
        else
        {
            OracleRun* run = &runs[finished % at_once];
            result = oracle_run_finish(run) && result;
            FILE* output = result ? test_process_file() : 0;
            result = output != 0 && fwrite(run->errors, 1, run->errors_length, output) == run->errors_length &&
                     parse_test_clang_parse(output, run->status, paths + finished, 1, results + finished) && result;
            if (output != 0)
            {
                fclose(output);
            }
            oracle_run_release(run);
            finished += 1;
        }
    }
    free(environment);
    free(argvs);
    return result && environment != 0 && argvs != 0;
}

// Runs `clang -fsyntax-only` with `arguments` on `count` files, and reads each file's first error into `results`, as
// parse_test_clang_parse does. With the oracle cache on or a clang server (oracle_serve), a file at a time through the
// cache's runs (parse_test_clang_cached); else the files are split in order among parse_test_clang_processes processes
// that run at once, each one's output read for its own files: the same results as one process on them all, since clang
// checks each file on its own. Returns false if a process couldn't be run, or didn't parse its files.
static bool parse_test_clang(const char* clang_path, const char* const* arguments, uint32_t argument_count, char** paths, uint32_t count, ParseTestClang* results)
{
    for (uint32_t i = 0; i < count; i += 1)
    {
        results[i] = (ParseTestClang){ 0 };
    }
    const bool cached = oracle_cache_active(oracle_cache()) || oracle_serving.server.path != 0;
    const uint32_t processes = cached ? 0 : parse_test_clang_processes(count);
    FILE* outputs[BUSTER_PARSE_TEST_CLANG_PROCESSES] = { 0 };
    pid_t children[BUSTER_PARSE_TEST_CLANG_PROCESSES] = { 0 };
    bool started[BUSTER_PARSE_TEST_CLANG_PROCESSES] = { 0 };
    bool result = !cached || parse_test_clang_cached(clang_path, arguments, argument_count, paths, count, results);
    for (uint32_t p = 0; p < processes; p += 1)
    {
        const uint32_t first = (uint32_t)((uint64_t)count * p / processes);
        const uint32_t end = (uint32_t)((uint64_t)count * (p + 1) / processes);
        outputs[p] = result ? test_process_file() : 0;
        started[p] = outputs[p] != 0 && parse_test_clang_spawn(clang_path, arguments, argument_count, paths + first, end - first, outputs[p], &children[p]);
        result = started[p];
    }
    for (uint32_t p = 0; p < processes; p += 1)
    {
        const uint32_t first = (uint32_t)((uint64_t)count * p / processes);
        const uint32_t end = (uint32_t)((uint64_t)count * (p + 1) / processes);
        const bool read = started[p] && parse_test_clang_read(outputs[p], children[p], paths + first, end - first, results + first);
        result = result && read;
        if (outputs[p] != 0)
        {
            fclose(outputs[p]);
        }
    }
    return result;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_FRONTEND
// ---------------------------------------------------------------------------------------------------------------------
// The snippets

// A snippet and the first error clang gives for it ("" for none), as "line:column: message", in gnu17 unless `std`
// says otherwise. clang's first error must be a parse issue, but where `semantic` says it is one of the errors clang's
// semantic analysis gives as the parser hands it a declaration it took as clang's parser does (an unknown type name, a
// missing type specifier, a type name where an expression would be). A `semantic` snippet without an error is one
// clang's semantic analysis rejects and the parser takes.
typedef struct ParseTestSnippet ParseTestSnippet;
struct ParseTestSnippet
{
    const char* source;
    const char* error;
    const char* std;
    bool semantic;
};

static const ParseTestSnippet parse_test_snippets[] =
{
    // Valid code.
    { "int x;\nint f(int a, int b) { return a + b * 2; }\n", "", 0 },
    // Empty array bounds close with `]`; qualifiers and unspecified-size parameters keep that allowance (#1253).
    { "extern int a[]; void f(int a[], int b[const], int c[*], int d[static 3]);\n", "", 0 },
    { "void f(int [], int [const], int [*]);\n", "", 0 },
    // Before any bound, a wrong closer or a semicolon is a missing expression, not a missing `]`.
    { "int a[);\n", "1:7: expected expression", 0 },
    { "int a[;\n", "1:7: expected expression", 0 },
    { "int a[};\n", "1:7: expected expression", 0 },
    { "void f(int a[);\n", "1:14: expected expression", 0 },
    { "void f(const x [);\n", "1:17: expected expression", 0 },
    { "void f(int a[const);\n", "1:19: expected expression", 0 },
    { "void f(int a[const;\n", "1:19: expected expression", 0 },
    { "void f(int a[const};\n", "1:19: expected expression", 0 },
    { "void f(int a[static );\n", "1:21: expected expression", 0 },
    { "void f(int a[static ;\n", "1:21: expected expression", 0 },
    // Starting an expression still requires its operand, even at the matching bracket.
    { "void f(int a[+]);\n", "1:15: expected expression", 0 },
    { "void f(int a[*);\n", "1:15: expected expression", 0 },
    // After a bound the missing bracket is still the error; a subscript never admits an empty expression.
    { "int a[3;\n", "1:8: expected ']'", 0 },
    { "int a[static 3);\n", "1:15: expected ']'", 0 },
    { "void f(int a[3);\n", "1:15: expected ']'", 0 },
    { "int g(int *p) { return p[); }\n", "1:26: expected expression", 0 },
    { "int g(int *p) { return p[]; }\n", "1:26: expected expression", 0 },
    // Other empty expression contexts are unchanged.
    { "void f(void); void g(void) { f(); for (;;) { return; } }\n", "", 0 },
    { "struct S { int a : 3; char *p; } s = { 1, \"x\" };\n", "", 0 },
    { "int x; void g(void) { if (x) x = 1; else { for (int i = 0; i < 3; i++) x += i; } do x--; while (x); switch (x) { case 1: break; default: ; } }\n", "", 0 },
    { "typedef int T; T (x); int f(T (x)); int g(int (x));\n", "", 0 },
    { "typedef int T; void f(void) { int T; T = 1; }\n", "", 0 },
    { "struct S { int x }; struct S2 { int x; int y };\n", "", 0 },
    { "void f(void) { L: }\n", "", 0 },
    { "void f(void) { a: int x; }\n", "", 0 },
    { "[[deprecated]] int x; int y [[maybe_unused]];\n", "", 0 },
    // C23 attributes alone at a block item are a statement's where the token after them starts no declaration, as clang's
    // isDeclarationStatement decides (#147); after GNU ones clang reads no more of them, and before a block's end it expects
    // the statement.
    { "void f(int x) { [[x]] x += 1; [[gnu::y]] f(x); if (x) [[z]] x = 2; [[w]]; [[v]] (void)x; [[u]] *&x = 3; [[t]] asm(\"\"); [[s]] [[r]] x++; }\n", "", 0 },
    { "typedef int T; void f(void) { [[x]] T y = 1; [[x]] const int z = 2; [[x]] __extension__ z; [[x]] return; }\n", "", 0 },
    { "void f(int x) { l: __attribute__((unused)) [[y]] x++; }\n", "", 0 },
    { "void f(int x) { [[x]] }\n", "1:23: expected statement", 0 },
    { "void f(int x) { if (x) [[y]] }\n", "1:30: expected statement", 0 },
    { "void f(int x) { l: [[y]] }\n", "1:26: expected statement", 0 },
    { "void f(int x) { { [[x]] } x++; }\n", "1:25: expected statement", 0 },
    { "void f(int x) { __attribute__((nomerge)) [[y]] x++; }\n", "1:42: expected expression", 0 },
    { "void f(int x) { __attribute__((nomerge)) [[y]] return; }\n", "1:42: expected expression", 0 },
    { "void f(int x) { __attribute__((aligned(4))) [[y]] int z; }\n", "1:45: an attribute list cannot appear here", 0 },
    { "void f(int x) { if (x) __attribute__((aligned(4))) [[y]] x++; }\n", "1:52: expected expression", 0 },
    { "void f(int x) { switch (x) { case 1: __attribute__((nomerge)) [[y]] x++; } }\n", "1:63: expected expression", 0 },
    // With GNU attributes, every attribute of the prefix, C23's too, must be a statement's for a statement (clang's
    // isStmtAttr), whatever the token after them; and specifiers of attributes alone have no type: an implicit int, but
    // a member's error after C23 ones, which clang's specifiers don't hold.
    { "void f(int x) { [[y]] __attribute__((nomerge)) zz++; }\n", "1:48: unknown type name 'zz'", 0, true },
    { "void f(int x) { [[clang::noinline, y]] __attribute__((noinline)) zz++; }\n", "1:66: unknown type name 'zz'", 0, true },
    { "void f(int x) { [[clang::nomerge]] __attribute__(()) x++; [[clang::likely]] __attribute__((nomerge)) x++; [[msvc::noinline, gnu::noinline]] __attribute__((noinline)) x++; }\n", "", 0 },
    { "void f(int x) { [[__gnu__::__noinline__, _Clang::nomerge]] __attribute__((nomerge)) x++; }\n", "", 0 },
    { "struct S { __attribute__((aligned(4))) *p; };\n", "1:41: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "struct S { int a; [[deprecated]] *p; };\n", "1:34: type name requires a specifier or qualifier", 0 },
    { "[[deprecated]] *p;\n", "1:17: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "void f(void) { __attribute__(()) __attribute__(()) *p; }\n", "1:53: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    // A block item's GNU attributes before a name of no type (#147): clang asks what the name is first (TryAnnotateName),
    // and a declared object's, function's, enumerator's or parameter's, or one it declares implicitly before a `(`, starts
    // no declarator, in any standard; an undeclared name is an implicit int's declarator. After a control statement's
    // head, a label's name or `__extension__`, and in a for's first clause, they are no declaration's.
    { "int x; void f(void) { __attribute__(()) x = 1; }\n", "1:41: expected identifier or '('", 0 },
    { "int x; void f(void) { __attribute__((unused)) __attribute__(()) x; }\n", "1:65: expected identifier or '('", 0 },
    { "void g(void); enum { E }; void f(int p) { __attribute__(()) g(); }\n", "1:61: expected identifier or '('", 0 },
    { "enum { E }; void f(void) { __attribute__(()) E; }\n", "1:46: expected identifier or '('", 0 },
    { "void f(int p) { __attribute__(()) p = 1; }\n", "1:35: expected identifier or '('", 0 },
    { "void f(void) { __attribute__(()) f; }\n", "1:34: expected identifier or '('", 0 },
    { "void f(void) { int x; { __attribute__((aligned(4))) x[1]; } }\n", "1:53: expected identifier or '('", 0 },
    { "int x; void f(void) { switch (1) { case 1: __attribute__(()) x = 1; } }\n", "1:62: expected identifier or '('", 0 },
    { "int x; void f(void) { ({ __attribute__(()) x = 1; }); }\n", "1:44: expected identifier or '('", 0 },
    { "int x; void f(void) { __attribute__(()) x = 1; }\n", "1:41: expected identifier or '('", "c89" },
    { "int x; void f(void) { __attribute__(()) x = 1; }\n", "1:41: expected identifier or '('", "c23" },
    { "void f(void) { __attribute__(()) foo(); }\n", "1:34: expected identifier or '('", "c89" },
    { "int f(a) int a; { __attribute__(()) a = 1; return a; }\n", "1:37: expected identifier or '('", 0 },
    { "int x, y; void g(void) { int z = 2; z = 3; } void f(void) { __attribute__(()) x = 1; }\n", "1:79: expected identifier or '('", "c89" },
    { "void f(void) { __attribute__(()) y = 1; y = 2; }\n", "", "c89" },
    { "void g(void) { int z = 2; z = 3; } void f(void) { __attribute__(()) w = 1; w = 2; } int w;\n", "", "c89" },
    { "void f(void) { int x = sizeof(struct { int x; }); __attribute__(()) x = 1; }\n", "1:69: expected identifier or '('", 0 },
    { "void f(void) { { int x; } __attribute__(()) x = 1; }\n", "1:45: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "void f(void) { for (int x = 0;;) { } __attribute__(()) x; }\n", "1:56: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "int x; void f(void) { int x; { typedef int x; __attribute__(()) x y; } }\n", "", 0 },
    { "int x; void f(void) { if (1) __attribute__(()) x = 1; L: __attribute__(()) x = 1; __attribute__(()) x: ; }\n", "", 0 },
    { "int x; void f(void) { __extension__ __attribute__(()) x = 1; }\n", "1:55: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "int x; void f(void) { for (__attribute__(()) x = 1;;) ; }\n", "1:46: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "int x; void f(void) { __attribute__(()) static x = 1; __attribute__(()) *x; }\n", "1:48: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    // A name of no ordinary binding that a tag in scope has, clang's Sema's error first (isTagTypeWithMissingTag), the tag
    // in scope as its scope keeps it (the parser's ParseScalar.tags): an ordinary binding first, a tag of a block that
    // ended none, and a file-scope tag before the fallback's declaration through the whole unit. Before C23 a `(` makes
    // the name an implicit function's; C23 has none.
    { "struct x { int v; }; void f(void) { __attribute__(()) x = 1; }\n", "1:55: must use 'struct' tag to refer to type 'x'", "gnu89", true },
    { "struct x { int v; }; void f(void) { __attribute__((unused)) x; }\n", "1:61: must use 'struct' tag to refer to type 'x'", 0, true },
    { "union u { int v; }; void f(void) { __attribute__(()) u; }\n", "1:54: must use 'union' tag to refer to type 'u'", "c89", true },
    { "enum e { A }; void f(void) { __attribute__(()) e = 1; }\n", "1:48: must use 'enum' tag to refer to type 'e'", "gnu89", true },
    { "struct x; void f(void) { { __attribute__(()) x = 1; } }\n", "1:46: must use 'struct' tag to refer to type 'x'", "gnu89", true },
    { "void g(void) { struct x { int v; }; } void f(void) { __attribute__(()) x = 1; x = 2; }\n", "", "gnu89" },
    { "struct x { int v; }; void f(void) { int x; __attribute__(()) x = 1; }\n", "1:62: expected identifier or '('", "gnu89" },
    { "int y; void g(void) { y = 1; } struct x { int v; }; void h(void) { y = 2; } void f(void) { __attribute__(()) x = 1; }\n",
      "1:110: must use 'struct' tag to refer to type 'x'", "gnu89", true },
    { "struct x { int v; }; void f(void) { __attribute__(()) x(1); }\n", "1:55: must use 'struct' tag to refer to type 'x'", "c23", true },
    // A tag a definition's parameter list declares is in scope in its body (C17 6.2.1p4; #1556's review), a block in it
    // too, behind a parameter of its name none; a prototype's (a declaration's, or a parameter's in the list) ends with
    // its list, a K&R definition's declarations' with them (clang's), and the body's with the body.
    { "void f(struct S *p) { __attribute__(()) S = 1; }\n", "1:41: must use 'struct' tag to refer to type 'S'", "gnu89", true },
    { "void f(struct S { int a; } p) { { __attribute__(()) S = 1; } }\n", "1:53: must use 'struct' tag to refer to type 'S'", 0, true },
    { "void f(union U *p) { __attribute__(()) U; }\n", "1:40: must use 'union' tag to refer to type 'U'", "c89", true },
    { "void f(enum E { A } e) { __attribute__(()) E = 1; }\n", "1:44: must use 'enum' tag to refer to type 'E'", "gnu89", true },
    { "void f(struct S *S) { __attribute__(()) S = 1; }\n", "1:41: expected identifier or '('", "gnu89" },
    { "int f(a) struct S *a; { __attribute__(()) S = 1; return 0; }\n", "", "c89" },
    { "void g(struct S *p); void f(void) { __attribute__(()) S = 1; }\n", "", "c89" },
    { "int f(void (*q)(struct S *r)) { __attribute__(()) S = 1; return 0; }\n", "", "c89" },
    { "void f(struct S *p) { } void g(void) { __attribute__(()) S = 1; }\n", "", "c89" },
    { "void f(void) { __attribute__(()) x(1); }\n", "1:36: expected parameter declarator", "c23" },
    { "void f(__attribute__((aligned(8))) *p);\n", "1:37: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "enum E : int { A }; enum F : unsigned char;\n", "", 0 },
    // A typedef's first declarator after an enum's underlying type and body is a type name (K3 skips the base).
    { "typedef int U; typedef enum E : unsigned short { A } T; typedef enum : const U { B } V, W; int n = sizeof(T) + sizeof(V) + sizeof(W);\n", "", 0 },
    // GNU attributes among an enum's base's specifiers, which clang takes as the base type's (#428's review): before,
    // between and after them, with a body or without, and where a typedef's declarator follows the body (K3 skips them).
    { "enum E : int __attribute__((unused)); enum F : int __attribute__((unused)) { A };\n", "", 0 },
    { "enum G : __attribute__((unused)) unsigned __attribute__((unused)) char __attribute__((unused)) { B };\n", "", 0 },
    { "typedef enum H : int __attribute__((unused)) { C } T; T t = C; int n = sizeof(T);\n", "", 0 },
    { "int x = (int){1}; int a[3] = { [1 ... 2] = 0 };\n", "", 0 },
    // GNU's single array designator may omit '=', including a range, a prefix operand and a braced initializer.
    { "int a[] = { [0] 1, [3] 4, [4] -1, [5] (int)2 };\n", "", 0 },
    { "int a[2] = { [0 ... 1] +1 }; int b[1][2] = { [0] { 1, 2 } };\n", "", "c17" },
    // GNU's old-style field designator uses ':' in place of '.member =', including a typedef-shadowing member.
    { "struct p { int x, y; }; struct p q = { y: 2, x: 1 };\n", "", 0 },
    { "typedef int T; struct p { int T, x; }; struct p q = { T: 1, x: 2 };\n", "", "c17" },
    { "void f(int x) { asm volatile (\"\" : [r] \"=r\" (x) : \"r\" (x) : \"memory\"); }\n", "", 0 },
    { "int f(a, b) int a; char b; { return a + b; }\n", "", 0 },
    { "int x = 1 ? : 2;\n", "", 0 },
    { "void f(int a, int b) { a = a ? b, a : b; for (b = a ? 1, 2 : 3; b; ) b--; }\n", "", 0 },
    { "int f(void) { return ({ int y = 1; y; }); }\n", "", 0 },
    { "void f(void) { __label__ a, b; a: b: ; }\n", "", 0 },
    { "_Static_assert(1, \"x\"); _Static_assert(1); struct S { _Static_assert(1, \"y\"); int x; };\n", "", 0 },
    { "int x = sizeof(int) + _Alignof(int) + __builtin_offsetof(struct { int a; }, a);\n", "", 0 },
    { "int x = _Generic(1, int: 2, default: 3);\n", "", 0 },
    { "static_assert(1); auto x = 1; constexpr int y = 2; bool b = true; void *p = nullptr;\n", "", "c23" },
    // An unnamed bit-field starts with ':', including after a comma on the preceding line.
    { "struct S { unsigned char :1,\n :1,x:1,y:5; };\n", "", 0 },
    { "struct S { unsigned x:1,\n :1,y:1; };\n", "", 0 },
    { "union U { unsigned x,\n :3; };\n", "", 0 },
    { "typedef unsigned T; struct S { T :2,\n :3,x:1; };\n", "", 0 },
    { "struct S { unsigned :1,\n :1 ? 2 : 3,x:4; };\n", "", 0 },
    // GNU's reserved spellings remain keywords in strict C; plain asm and (before C23) typeof do not.
    { "__extension__ typedef __signed__ __int128 Wide;\n__inline __const int *aliases(__const__ int *__restrict p, __volatile__ int *__restrict__ q) { return p; }\n__inline__ int widths(void) { return __alignof__(Wide) + __alignof(__signed int); }\n", "", "c17" },
    { "int asm, typeof; int f(void) { asm = typeof + 1; return asm; }\n", "", "c17" },
    { "int x; __typeof(x) y; __typeof__(const int) z; __typeof__(int (*)(int)) fp;\nint f(void) { __typeof__(&x) p = &x; __typeof__(*p) value = *p; return value; }\n", "", "c17" },
    { "int a[3]; typeof(a) b; typeof(int (*)(int)) f;\nint g(int x) { typeof((x + 1)) y = x; return y; }\n", "", 0 },
    { "const int x = 1; typeof(x) y = 2; typeof_unqual(x) z;\nint f(void) { typeof(int) n = 3; return n + y; }\n", "", "c23" },
    // A typeof operand follows the visible binding; nested statement expressions and __extension__ keep their scope.
    { "typedef int T; int f(void) { int T = 3; __typeof__(T) x = T; { typedef char T; __typeof__(T) y = 1; x += y; } return x; }\n", "", 0 },
    { "int f(int x) { __auto_type y = ({ __auto_type z = x + 1; z; }); return ({ __typeof__(y) z = y; z + 1; }); }\n", "", 0 },
    { "__extension__ typedef __int128 Wide;\nint f(int x) { __extension__ Wide y = x; return __extension__ ({ int z = (int)y; __extension__ (z ?: 1); }); }\n", "", "c17" },
    { "const char *f(void) { const char *names[] = { __func__, __FUNCTION__, __PRETTY_FUNCTION__ }; return names[0]; }\n", "", "c17" },
    { "struct S { int empty[0]; int value; }; int a[4] = { [0 ... 3] = 2 };\nint f(int x) { switch (x) { case -2 ... 2: return a[x + 2]; default: return x ?: 4; } }\n", "", 0 },
    { "__typeof__ int x;\n", "1:12: expected '(' after '__typeof__'", 0 },
    { "__typeof__() x;\n", "1:12: expected expression", 0 },
    { "__typeof__(int, char) x;\n", "1:15: expected ')'", 0 },
    { "__typeof__(int x;\n", "1:16: expected ')'", 0 },
    { "__typeof__(({ int x = 1; x; })) y;\n", "1:12: statement expression not allowed at file scope", 0 },
    // Invalid code, with clang 23's first error.
    { "struct S { unsigned :1,\n :; };\n", "2:3: expected expression", 0 },
    { "int x,\n:1;\n", "1:6: expected ';' at end of declaration", 0 },
    { "struct S {\n  int x;\n  int broken =\n};\n", "3:13: expected ';' at end of declaration list", 0 },
    { "struct T { int member = 1; };\n", "1:22: expected ';' at end of declaration list", 0 },
    { "union U { int (*callback)(void) = 0; };\n", "1:32: expected ';' at end of declaration list", 0 },
    { "struct V { int x:3 = 1; };\n", "1:19: expected ';' at end of declaration list", 0 },
    // GNU attributes after a bit-field's width end it: the member's, more of them, then `,` or `;`, or the body's `}` after
    // the last member (clang's warning). Anything else is a missing `;`, at the token for a `:` (clang's typo for one).
    { "enum { N = 3 }; struct S { int a : 3 __attribute__((aligned(4))), b : N __attribute__((packed)) __attribute__(()); long : 0 __attribute__((aligned(8)));"
      " char c : (1 + 2) __attribute__((unused)) };\n", "", 0 },
    { "struct S { int x : 3 __attribute__((packed)) + 1; };\n", "1:45: expected ';' at end of declaration list", 0 },
    { "struct S { int x : 3 __attribute__((packed)) : 4; };\n", "1:46: expected ';' at end of declaration list", 0 },
    // clang's attributes of a type argument read it as a type name (#147, parse_scalar_type_argument_attribute), by their
    // names in any syntax, unknown ones' too; another attribute's is an expression.
    { "typedef int T; enum E { A }; struct S { unsigned a : 2 __attribute__((preferred_type(int), packed)), b : 1 __attribute__((__preferred_type__(T))); "
      "unsigned c : 2 __attribute__((preferred_type(const enum E *[2]))); }; void f(void) __attribute__((Owner(int (*)(void)), "
      "iboutletcollection(typeof(1.0)), vec_type_hint(struct { int x; } *)));\n", "", 0, true },
    { "struct S { unsigned a : 2 __attribute__((preferred_type(int, int))); };\n", "1:60: expected ')'", 0 },
    { "void f(void) __attribute__((vec_type_hint(int x)));\n", "1:47: expected ')'", 0 },
    { "int x __attribute__((aligned(int)));\n", "1:30: expected expression", 0 },
    { "void f(void) __attribute__((zzz(int)));\n", "1:33: expected expression", 0 },
    // An asm statement's GNU attributes, which clang prohibits there (#147), but a label's.
    { "void f(void) { __attribute__((nomerge)) asm(\"\"); }\n", "1:16: an attribute list cannot appear here", 0 },
    { "void f(void) { L: __attribute__((unused)) asm(\"\"); }\n", "", 0 },
    { "void f(int x) { if (x) __attribute__((cold)) __attribute__((nomerge)) asm(\"\"); }\n", "1:24: an attribute list cannot appear here", 0 },
    { "struct S { int x : 3 __attribute__((packed)) [4]; };\n", "1:45: expected ';' at end of declaration list", 0 },
    { "int x y;\n", "1:6: expected ';' after top level declarator", 0 },
    { "void f(int a) { a + ; }\n", "1:21: expected expression", 0 },
    { "int f(void) { return 1 }\n", "1:23: expected ';' after return statement", 0 },
    { "int f(void) { int x = 1\nreturn x; }\n", "1:24: expected ';' at end of declaration", 0 },
    { "int a[3 4];\n", "1:9: expected ']'", 0 },
    // A parameter list whose first parameter starts with an attribute: the parser marks it a function's, in a definition
    // and in a prototype (#1968).
    { "int h(__attribute__((aligned(8))) int q) { int x; return q; }\n", "", 0 },
    // A block right after a case label, a default label and a label, whose `{` K2's rounds read as after a ternary's
    // middle and K1's second part makes a block's (#2924: no snippet had one, and a mutant that skipped the first lane of
    // every block but the first passed every test).
    { "int f(int x) { switch (x) { case 1: { x = 2; } default: { x = 3; } } l: { x = 4; } return x; }\n", "", 0 },
    { "int p(__attribute__((unused)) int, __attribute__((unused)) char *);\nint (*fp)(__attribute__((unused)) int);\n", "", 0 },
    { "int k([[maybe_unused]] int q);\nint m([[maybe_unused]] int q, __attribute__((unused)) int r) { return q + r; }\n", "", "c23" },
    // A comma at the top of an array declarator's size or an array designator's index (#1867); one in parentheses or a
    // call's arguments, or in a subscript, is an operator's.
    { "void f(int n, int m) { int u[n, m]; }\n", "1:31: expected ']'", 0 },
    { "int f(int a[1 ... 4]);\n", "1:15: expected ']'", 0 },
    { "int f(int (*a)[1 ... 4]);\n", "1:18: expected ']'", 0 },
    { "int get(int *a){return a[1 ... 4];}\n", "1:28: expected ']'", 0 },
    { "int grid[2][4] = { [0][1 ... 3] = 7 };\n", "", 0 },
    { "int w[1, 2];\n", "1:8: expected ']'", 0 },
    { "struct S { int m[1, 2]; };\n", "1:19: expected ']'", 0 },
    { "void g(int n, int p[n, 2]);\n", "1:22: expected ']'", 0 },
    { "int c = sizeof(int[1, 2]);\n", "1:21: expected ']'", 0 },
    { "typedef int T[2, 3];\n", "1:16: expected ']'", 0 },
    { "int d[3] = { [1, 2] = 3 };\n", "1:16: expected ']'", 0 },
    { "void f(void) { int e[2] = { [0, 1] 2 }; }\n", "1:31: expected ']'", 0 },
    { "int z[1, 2;\n", "1:8: expected ']'", 0 },
    { "int f(int, int); void h(void) { int a[(1, 2)]; int b[f(1, 2)]; int d[3] = { [(1, 2)] = 3 }; }\n", "", 0 },
    { "int q[2]; void f(int *p, int i) { p[i, 0] = p[0, i]; int d[3] = { [sizeof q[1, 0] - 2] = 3 }; }\n", "", 0 },
    { "struct { x; } s;\n", "1:10: type name requires a specifier or qualifier", 0 },
    { "void f(void) { if (1) }\n", "1:23: expected statement", 0 },
    { "enum E { A B };\n", "1:11: missing ',' between enumerators", 0 },
    { "enum E { A = 1 2 };\n", "1:16: expected '}' or ','", 0 },
    { "enum E {};\n", "1:9: use of empty enum", 0 },
    { "enum E { 5 };\n", "1:10: expected identifier", 0 },
    { "int f(int a) { return (a; }\n", "1:25: expected ')'", 0 },
    { "void f(int a) { f(a)); }\n", "1:21: extraneous ')' before ';'", 0 },
    { "void f(int a) { a ]; }\n", "1:19: extraneous ']' before ';'", 0 },
    { "struct S { int a; } int y;\n", "1:20: expected ';' after struct", 0 },
    { "struct S { union { int a; }\n};\n", "2:1: expected member name or ';' after declaration specifiers", 0 },
    { "struct T { int a; } }\n", "1:21: expected identifier or '('", 0 },
    { "int ();\n", "1:6: expected identifier or '('", 0 },
    { "int (*);\n", "1:7: expected identifier or '('", 0 },
    { "int *;\n", "1:6: expected identifier or '('", 0 },
    { "int a = 1, ;\n", "1:12: expected identifier or '('", 0 },
    { "void f(void) { int (*)(void); }\n", "1:22: expected identifier or '('", 0 },
    { "5;\n", "1:1: expected identifier or '('", 0 },
    { "}\n", "1:1: extraneous closing brace ('}')", 0 },
    { "int f(int x int y);\n", "1:13: expected ')'", 0 },
    { "int f(int, ..., int);\n", "1:15: expected ')'", 0 },
    { "int a = ;\n", "1:9: expected expression", 0 },
    { "void f(void) { if (1) else; }\n", "1:23: expected expression", 0 },
    { "void f(void) { else ; }\n", "1:16: expected expression", 0 },
    { "void f(void) { for (;) ; }\n", "1:22: expected ';' in 'for' statement specifier", 0 },
    { "void f(void) { for (;;;) ; }\n", "1:23: expected expression", 0 },
    { "void f(void) { goto 5; }\n", "1:21: expected identifier", 0 },
    { "void f(void) { while(1) break 5; }\n", "1:30: expected ';' after break statement", 0 },
    { "void f(void) { while(1) continue x; }\n", "1:34: named 'continue' is only supported in C2y", 0 },
    { "void f(void) { int x; x = (int); }\n", "1:32: expected expression", 0 },
    { "void f(void) { int x; x.; }\n", "1:25: expected identifier", 0 },
    { "void f(int a) { a ? 1; }\n", "1:22: expected ':'", 0 },
    { "void f(void) { f(,); }\n", "1:18: expected expression", 0 },
    { "void f(void) { f(1,); }\n", "1:20: expected expression", 0 },
    { "void f(void) { do ; }\n", "1:21: expected 'while' in do/while loop", 0 },
    { "void f(void) { do ; while (1) }\n", "1:30: expected ';' after do/while statement", 0 },
    { "int (*p)(int;\n", "1:13: expected ')'", 0 },
    // A declarator's group holds one declarator.
    { "int (*f, g);\n", "1:8: expected ')'", 0 },
    { "struct S { int (*f, g); };\n", "1:19: expected ')'", 0 },
    { "void m(void (*f (void *), int a));\n", "1:25: expected ')'", 0 },
    { "int x = sizeof int;\n", "1:15: expected parentheses around type name in sizeof expression", 0 },
    { "void f(void) { if (1) int y; }\n", "1:23: expected expression", 0 },
    { "void f(void) { int g(void) { return 1; } }\n", "1:28: function definition is not allowed here", 0 },
    { "struct S { + };\n", "1:12: type name requires a specifier or qualifier", 0 },
    { "int x = (int y)1;\n", "1:14: expected ')'", 0 },
    { "int x = sizeof(int y);\n", "1:20: expected ')'", 0 },
    { "void f(void) { if 1; }\n", "1:19: expected '(' after 'if'", 0 },
    { "void f(void) { while }\n", "1:22: expected '(' after 'while'", 0 },
    { "struct;\n", "1:1: declaration of anonymous struct must be a definition", 0 },
    { "void f(void) { asm(\"nop\") x; }\n", "1:26: expected ';' after asm statement", 0 },
    { "asm(\"nop\") x;\n", "1:11: expected ';' after top-level asm block", 0 },
    { "_Static_assert(1, \"x\") int y;\n", "1:23: expected ';' after '_Static_assert'", 0 },
    { "void f(void) { goto x y; }\n", "1:22: expected ';' after goto statement", 0 },
    // A computed goto's `*` takes the whole expression after it, as clang's ParseGotoStatement does: a conditional, a
    // sum, a comma, an assignment, a `*` of its own and a group; and an operand must follow it.
    { "void f(int n) { void *p = &&a; goto *p ? &&a : &&b; goto *p + 0; goto *n, p; goto *p = p; goto **(void **)&p; goto *(p); a: b:; }\n", "", 0 },
    { "void f(void) { goto *; }\n", "1:22: expected expression", 0 },
    { "void f(void *p) { goto * const p; }\n", "1:26: expected expression", 0 },
    { "void f(void *p) { goto *p + ; }\n", "1:29: expected expression", 0 },
    // Any other operator after goto is an error: the vector path gives it the `*`'s role, and its checks send it to the
    // scalar parser.
    { "void f(int x) { goto &x; }\n", "1:22: expected identifier", 0 },
    { "void f(void) { a: goto &&a; }\n", "1:24: expected identifier", 0 },
    { "int x = __builtin_offsetof(int y, z);\n", "1:31: expected ','", 0 },
    { "void f(void) { switch(1) { default 1; } }\n", "1:35: expected ':' after 'default'", 0 },
    { "int x = _Generic(1, int 1);\n", "1:24: expected ':'", 0 },
    { "int x = (1 ? 2 : );\n", "1:18: expected expression", 0 },
    { "enum E { A = 1 = 2 };\n", "1:16: expected '}' or ','", 0 },
    { "void f(int a) { switch (a) { case 1 = 2: ; } }\n", "1:36: expected ':' after 'case'", 0 },
    { "void f(int a) { switch (a) { case 1, 2: ; } }\n", "1:36: expected ':' after 'case'", 0 },
    { "struct S { int a : 1 = 2; };\n", "1:21: expected ';' at end of declaration list", 0 },
    { "_Static_assert(1 = 2, \"x\");\n", "1:17: expected ','", 0 },
    { "void f(int a) { a ... 2; }\n", "1:18: expected ';' after expression", 0 },
    { "void f(int x) { asm (\"\" : \"=r\" [r] (x)); }\n", "1:32: expected '(' after 'asm operand'", 0 },
    { "int x = ({ 1; 2; });\n", "1:9: statement expression not allowed at file scope", 0 },
    { "void f(void) { int x; __label__ a; }\n", "1:23: expected expression", 0 },
    { "void f(void) { return }\n", "1:23: expected expression", 0 },
    { "void f(void) { int x }\n", "1:21: expected ';' at end of declaration", 0 },
    { "void f(int x) { x = 1 }\n", "1:22: expected ';' after expression", 0 },
    { "int x = { 1, 2 } }\n", "1:17: expected ';' after top level declarator", 0 },
    { "struct {;\n\n\n", "3:1: expected '}'", 0 },
    { "void f(void) {\n  int x;\n\n", "3:1: expected '}'", 0 },
    { "int x\n\n", "1:6: expected ';' after top level declarator", 0 },
    { "int x = (1 +\n\n", "2:1: expected expression", 0 },
    // sizeof of a compound literal, whose parentheses aren't sizeof's.
    { "int x = sizeof (int){1};\nint y = sizeof (int[]){1,2,3};\nint z = sizeof (int[]){1,2}[0];\n", "", 0 },
    // A declarator's name is in scope once its declarator is complete: the inner T's array size still sees the typedef,
    // its initializer and later declarators the object.
    { "typedef int T; void f(void) { int T[sizeof((T)0)]; }\n", "", 0 },
    { "typedef int T; void m(void) { int T = (T)1; }\n", "1:42: expected ';' at end of declaration", 0 },
    { "typedef int T; void k(int T, int u[sizeof(T)]);\n", "", 0 },
    // A definition's parameters stay in scope through the rest of its declarator and attributes, into its body, and
    // only there: after the body, the typedef is back.
    { "typedef int T;\nint (*h(int T))(int) { (void)T; return 0; }\n", "", 0 },
    { "int g(int x) __attribute__((unused)) { return x; }\n", "", 0 },
    { "typedef int T; int f(int T) { return T; } T g;\n", "", 0 },
    // Whether a body may follow is what the declarator makes its name first: a function through groups and later
    // suffixes, not a pointer to one, and only for a declaration's one declarator.
    { "void (f(void)) {}\nint (*g(void))[3] { return 0; }\n", "", 0 },
    { "int (q)(int x) { return x; }\nint *(r)(void) { return 0; }\n", "", 0 },
    { "int (*p)(int) { return 0; }\n", "1:14: expected ';' after top level declarator", 0 },
    // A function's typedef declaration cannot carry a body, even though the declarator is a function's.
    { "typedef int f(int x) { return x; }\n", "1:1: function definition declared 'typedef'", 0 },
    { "typedef int f(int x) { return x; }\nint g(void) { return f(1); }\n", "1:1: function definition declared 'typedef'", 0 },
    { "int typedef f(void) { return 0; }\n", "1:5: function definition declared 'typedef'", 0 },
    { "int f(int a), g(int b) { return b; }\n", "1:23: expected ';' after top level declarator", 0 },
    { "int (*f(void)) x\n", "1:16: expected function body after function declarator", 0 },
    // The end of an identifier is where its spelling ends: a UCN and a line splice make it longer than its bytes.
    { "int \\u00E9\n", "1:11: expected ';' after top level declarator", 0 },
    { "int ve\\\nctor\n", "2:5: expected ';' after top level declarator", 0 },
    // An enumeration constant's scope begins after its enumerator, value included.
    { "typedef int T; void f(void) { enum { T = sizeof((T)0) }; }\n", "", 0 },
    { "typedef int T; void f(void) { enum { A = sizeof(T), T, B = T }; int y = T; }\n", "", 0 },
    { "typedef int T; void f(void) { enum { A = sizeof(T), T = 2, B = T }; int y = T; }\n", "", 0 },
    { "typedef int T; void f(void) { enum { T = 1 } x; T y; }\n", "1:50: expected ';' after expression", 0 },
    // Selection and iteration statements are blocks, and so is each of their substatements; a labeled statement isn't.
    { "typedef int T; void f(void) { if (sizeof(enum { T = 1 })) { int y = T; } else { int z = T; } T x; }\n", "", 0 },
    { "typedef int T; void f(void) { while (sizeof(enum { T = 1 })) (void)T; switch (sizeof(enum { T = 1 })) { case T: ; } T x; }\n", "", 0 },
    { "typedef int T; void f(void) { do (void)sizeof(enum { T = 1 }); while (0); do {} while (sizeof(enum { T = 1 }) + T); T x; }\n", "", 0 },
    { "typedef int T; void f(void) { if (1) (void)sizeof(enum { T = 1 }); else (void)(T)1; for (;;) (void)sizeof(enum { T = 1 }); T x; }\n", "", 0 },
    { "typedef int T; void f(void) { do (void)sizeof(enum { T = 1 }); while (T); }\n", "1:71: unexpected type name 'T': expected expression", 0, true },
    { "typedef int T; void f(void) { L: (void)sizeof(enum { T = 1 }); T x; }\n", "1:65: expected ';' after expression", 0 },
    // A definition's parameters are in scope in its body, and not in the rest of its declarator or its attributes;
    // what its parameter list declares is.
    { "typedef int T; int (*f(int T))[sizeof((T)0)] { return 0; }\n", "", 0 },
    { "typedef int T; int (*g(int T))(T) { (void)T; return 0; }\n", "", 0 },
    { "typedef int T; int h(int T) __attribute__((aligned(sizeof((T)0)))) { return T; }\n", "", 0 },
    { "typedef int T; int f(enum { T = 1 } a) { return T + a; }\n", "", 0 },
    // __builtin_offsetof's member designator: members' names whatever the ordinary names mean, `.` and subscripts.
    { "typedef int T; struct S { int T; int m[2]; }; int x = __builtin_offsetof(struct S, T) + __builtin_offsetof(struct S, m[1]);\n", "", 0 },
    { "typedef int T; struct U { int T; }; struct S { struct U m[2]; }; int x = __builtin_offsetof(struct S, m[sizeof(T) - 3].T);\n", "", 0 },
    { "struct S { int a; }; int x = __builtin_offsetof(struct S, a + 1);\n", "1:61: expected ')'", 0 },
    { "struct S { int a; }; int x = __builtin_offsetof(struct S, (a));\n", "1:59: expected identifier", 0 },
    { "struct S { int a; }; int x = __builtin_offsetof(struct S, a->b);\n", "1:60: expected ')'", 0 },
    // __builtin_available's specs (#148): a `*`, or a platform's name, whatever the ordinary names mean, and its number;
    // clang's errors where the tokens' kinds don't fit, its `(` expected just after the keyword.
    { "typedef int macos; int f(void) { if (__builtin_available(macos 10.12, ios 10_3, *)) return 1; return __builtin_available(*); }\n", "", 0 },
    { "int f(void) { return __builtin_available; }\n", "1:41: expected '('", 0 },
    { "int f(void) { return __builtin_available x; }\n", "1:41: expected '('", 0 },
    { "int f(void) { return __builtin_available(); }\n", "1:42: expected a platform name here", 0 },
    { "int f(void) { return __builtin_available(*,); }\n", "1:44: expected a platform name here", 0 },
    { "int f(void) { return __builtin_available(int 1, *); }\n", "1:42: expected a platform name here", 0 },
    { "int f(void) { return __builtin_available(macos x, *); }\n", "1:48: expected a version of the form 'major[.minor[.subminor]]'", 0 },
    { "int f(void) { return __builtin_available(macos 'a', *); }\n", "1:48: expected a version of the form 'major[.minor[.subminor]]'", 0 },
    { "int f(void) { return __builtin_available(macos \"1\", *); }\n", "1:48: expected a version of the form 'major[.minor[.subminor]]'", 0 },
    { "int f(void) { return __builtin_available(*, macos 1 ios 2); }\n", "1:53: expected ')'", 0 },
    { "int f(void) { return __builtin_available(* macos); }\n", "1:44: expected ')'", 0 },
    { "int f(void) { return __builtin_available(*; }\n", "1:43: expected ')'", 0 },
    { "int f(void) { return __builtin_available(* ;); }\n", "1:44: unexpected ';' before ')'", 0 },
    // An initializer's designators take `.`, never `->`.
    { "struct S { int a; } s = { ->a = 1 };\n", "1:27: expected expression", 0 },
    { "struct S { struct { int b; } a; } s = { .a->b = 1 };\n", "1:43: expected '=' or another designator", 0 },
    // Only a single array subscript allows GNU's missing '='; field and chained designators still require it.
    { "struct S { int a; } s = { .a 1 };\n", "1:30: expected '=' or another designator", 0 },
    { "int a[1][2] = { [0][1] 1 };\n", "1:24: expected '=' or another designator", 0 },
    { "struct S { int a[1]; } s = { .a[0] 1 };\n", "1:36: expected '=' or another designator", 0 },
    // After a single one, clang reads the value GNU lets follow it: what can't begin one is a missing expression.
    { "int a[2] = { [0] };\n", "1:18: expected expression", 0 },
    { "int a[2] = { [0 ... 1], 1 };\n", "1:23: expected expression", 0 },
    { "int a[2] = { [0] / 2 };\n", "1:18: expected expression", 0 },
    { "void f(int *p) { int a[2] = { [1] -1, [0] (int)2.5 }, b[2] = { [1] sizeof a, [0] *p }; }\n", "", 0 },
    // K&R definitions: the name's own identifier list, through the declarator's groups, in C17 and before.
    { "int (f(x)) int x; { return x; }\nint (*g(y)) int y; { return 0; }\n", "", 0 },
    { "int f(x) int x; 5\n", "1:17: expected function body after function declarator", 0 },
    { "int f(x) int x; { return x; }\n", "1:7: unknown type name 'x'", "c23", true },
    { "int g(const x);\n", "1:13: unknown type name 'x'", "c23", true },
    // A K&R definition's parameter declarations declare its parameters, each once, with `register` at most, without
    // initializers, in a scope of their own, which the body ends; and its identifier list names each once.
    { "int f(a, a) { return 0; }\n", "1:10: redefinition of parameter 'a'", 0 },
    { "int f(a) int a; int b; { return a; }\n", "1:21: parameter named 'b' is missing", 0 },
    { "int f(a, b) int a, b, a; { return 0; }\n", "1:23: redefinition of parameter 'a'", 0 },
    { "int f(a) int a; int; { return 0; }\n", "1:17: declaration does not declare a parameter", 0 },
    { "int f(a) static int a; { return 0; }\n", "1:10: invalid storage class specifier in function declarator", 0 },
    { "int f(a, b) register int a; int b; { return a + b; }\n", "", 0 },
    { "int f(a) int a = 1, b; { return 0; }\n", "1:15: expected ';' at end of declaration", 0 },
    { "int f(a) int g(void) { return 0; }\n", "1:14: parameter named 'g' is missing", 0 },
    { "int f(a) int a __attribute__((unused)), b; { return 0; }\n", "1:41: parameter named 'b' is missing", 0 },
    { "typedef int B; int f(a) enum { B } a; { B x; return 0; }\n", "", 0 },
    { "int f(a, b) int a,\n{ return 0; }\n", "2:1: expected identifier or '('", 0 },
    { "int f(a) 5\n", "1:10: expected function body after function declarator", 0 },
    { "int f(a) int a; __extension__ int b; { return 0; }\n", "1:17: expected function body after function declarator", 0 },
    // The list's names are ordinary identifiers in the body, where a K&R list may name them again (which only clang's
    // semantic analysis rejects, there).
    { "int f(a) { int g(a, b); return 0; }\n", "", 0, true },
    // An attribute list where clang takes none: after a K&R identifier list, an operand or a designator's member.
    { "int f(a) [[deprecated]] int a; { return a; }\n", "1:10: an attribute list cannot appear here", 0 },
    { "int a[2]; int b = a[[0]];\n", "1:20: an attribute list cannot appear here", 0 },
    { "struct S { int a; }; int x = __builtin_offsetof(struct S, a [[x]]);\n", "1:61: an attribute list cannot appear here", 0 },
    // An identifier where a type would be is the name, with an implicit int, if what follows may follow a name, and
    // else an unknown type name.
    { "int f(int a, x);\n", "", "c89" },
    { "int f(x y);\n", "1:7: unknown type name 'x'", 0, true },
    { "int f(int a, x);\n", "1:14: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "x y;\n", "1:1: unknown type name 'x'", 0, true },
    { "struct S { x *y; };\n", "1:12: unknown type name 'x'", 0, true },
    { "struct S { [[deprecated]] x; };\n", "1:27: type name requires a specifier or qualifier", 0 },
    { "x;\n", "1:1: a type specifier is required for all declarations", "c23", true },
    { "__extension__ x;\n", "1:15: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "__extension__;\n", "", 0 },
    // A declarator without specifiers is an implicit int, as an identifier is; its group holds the name.
    { "(x);\n", "1:2: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "(x);\n", "", "c89" },
    { "(\"x\");\n", "1:2: expected identifier or '('", 0 },
    { "static (x);\n", "1:9: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    // Clang finishes the declarator before diagnosing its missing return/type specifier.
    { "f(A,\n12);\n", "2:1: expected identifier", 0 },
    { "typedef BOOLEAN\n(NTAPI *Fn)(int);\n", "2:2: unknown type name 'NTAPI'", 0, true },
    { "f(a)\nextern int x;\n", "2:1: invalid storage class specifier in function declarator", 0 },
    { "f(void);\n", "1:1: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "f(a) int a; {return a;}\n", "1:1: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    // The primary diagnostic belongs to the invocation; macro spelling remains available as an expansion note.
    { "#define TYPE Missing\nTYPE x;\n", "2:1: unknown type name 'Missing'", 0, true },
    { "#define TYPE Missing\n#define OUTER TYPE\nOUTER x;\n", "3:1: unknown type name 'Missing'", 0, true },
    // Missing separators follow the outer invocation's physical end, including substituted arguments and splices.
    { "#define END return 1\nint f(void){ END }\n", "2:17: expected ';' after return statement", 0 },
    { "#define RET(x) return x\nint f(void){ RET(2) }\n", "2:20: expected ';' after return statement", 0 },
    { "#define ID(x) x\nint f(void){ ID(return 3) }\n", "2:26: expected ';' after return statement", 0 },
    { "#define INNER return 4\n#define OUTER INNER\nint f(void){ OUTER }\n", "3:19: expected ';' after return statement", 0 },
    { "#define RET(x) return x\n#define ALIAS RET\nint f(void){ ALIAS(5) }\n", "3:22: expected ';' after return statement", 0 },
    { "#define RET(x) return x\n#define WRAP(x) RET(x)\nint f(void){ WRAP(6) }\n", "3:21: expected ';' after return statement", 0 },
    { "#define RET(x) return x\n#define ID(x) x\nint f(void){ ID(RET(7)) }\n", "3:24: expected ';' after return statement", 0 },
    { "#define RET(x) return x\n#define CAT(a,b) a##b\n#define VALUE8 8\nint f(void){ RET(CAT(VALUE,8)) }\n", "4:31: expected ';' after return statement", 0 },
    { "#define END return 1\nint f(void){ EN\\\nD }\n", "3:2: expected ';' after return statement", 0 },
    { "#define RET(x) return x\nint f(void){ RET\\\n(9) }\n", "3:4: expected ';' after return statement", 0 },
    // Inside an unfinished expansion, the next token remains the primary location, including argument spelling.
    { "#define M return 1 return 2;\nint f(void){ M }\n", "2:14: expected ';' after return statement", 0 },
    { "#define D int x=1 int y=2;\nint f(void){ D return 0; }\n", "2:14: expected ';' at end of declaration", 0 },
    { "#define E(a) a int y=2;\nint f(void){ E(int x=1) return 0; }\n", "2:14: expected ';' at end of declaration", 0 },
    { "#define A(x) x\nint f(void){ A(return 1 return 2;) }\n", "2:25: expected ';' after return statement", 0 },
    // A _Static_assert's message is string literals.
    { "_Static_assert(1, \"x\" \"y\" \"z\");\n", "", 0 },
    { "_Static_assert(1, identifier);\n", "1:19: expected string literal for diagnostic message in static_assert", 0, true },
    { "_Static_assert(1, \"x\" + 1);\n", "1:23: expected ')'", 0 },
    { "_Static_assert(1, \"x\", 2);\n", "1:22: expected ')'", 0 },
    // A type name where an operand would be.
    { "typedef int T; int y = sizeof T;\n", "1:30: expected parentheses around type name in sizeof expression", 0 },
    { "typedef int T; int y = 1 ? T : 2;\n", "1:28: unexpected type name 'T': expected expression", 0, true },
    // A K&R definition's identifier list is its name's, whatever suffixes its return type has.
    { "int (*f(x))(int) int x; { return 0; }\nint (*g(y))[3] int y; { return 0; }\n", "", 0 },
    // A tag's definition may end a _Generic association's type name.
    { "int x = _Generic(0, struct S { int a; }: 1, default: 0);\nint y = _Generic(0, enum E { A }: 1, default: 0);\n", "", "c17" },
    // A GNU attribute list's items may be empty, the last one too.
    { "int x __attribute__((unused,)); int f(int a __attribute__((unused,))); enum E { A __attribute__((deprecated,)) };\nint y __attribute__((,unused,,deprecated,));\n", "", 0 },
    // C23's attribute lists: names, perhaps in a scope and with arguments, separated by commas, any item empty; clang
    // expects the `,` or the `]` after the token before.
    { "[[]] int a; [[,]] int b; [[deprecated,,maybe_unused]] int c; [[gnu::aligned(8), ]] int d; [[__gnu__::__unused__, x ::y]] int e;\n", "", 0 },
    { "[[123]] int x;\n", "1:3: expected ']'", 0 },
    { "[[gnu::unused gnu::deprecated]] int x;\n", "1:14: expected ','", "c23" },
    { "[[x(1)   (2)]] int x;\n", "1:7: expected ','", 0 },
    { "[[x,  1]] int x;\n", "1:5: expected ']'", 0 },
    { "[[gnu::]] int x;\n", "1:8: expected identifier", 0 },
    // A label's name after `&&`, an asm operand's symbolic name and asm goto's labels are names, whatever the ordinary
    // names mean; asm goto's colons come to its labels, and they to one at least.
    { "typedef int T, L; void f(int x) { void *p = &&T; asm goto(\"\" : [T] \"=r\"(x) : [U] \"r\"(x) : : L); goto *p; T: L:; }\n", "", 0 },
    { "void f(int x) { asm(\"\" : [42] \"=r\"(x)); }\n", "1:27: expected identifier", 0 },
    { "void f(int x) { asm(\"\" : [x + 1] \"=r\"(x)); }\n", "1:29: expected ']'", 0 },
    { "void f(int x) { asm(\"\" : [a]); }\n", "1:29: expected string literal in 'asm'", 0 },
    { "void f(void) { asm goto(\"\" ::::); }\n", "1:32: expected identifier", 0 },
    { "void f(void) { asm goto(\"\" :::: a + b); a: b:; }\n", "1:35: expected ')'", 0 },
    { "void f(void) { asm goto(\"\" :); }\n", "1:29: expected ':'", 0 },
    { "void f(void) { asm goto(\"\" ::: \"memory\"); }\n", "1:40: expected ':'", 0 },
    // An asm statement's template, constraints and clobbers are string literals, its operands in parentheses and its
    // labels names, which nothing continues; an asm label is string literals, and a top-level asm block its template.
    { "int x asm(\"a\" \"b\"), y __asm__(\"c\") = 1; void f(int z) { asm(\"a\" \"b\" : \"=r\" \"m\"(z), [b] \"=r\"(z) : \"r\"(z) : \"memory\", \"cc\"); }\n", "", 0 },
    { "void f(void) { asm(\"\" + 1); }\n", "1:23: expected ')'", 0 },
    { "void f(int p){asm(\"\" : \"=r\"(p) : \"r\"(p)];}\n", "1:40: expected ')'", 0 },
    { "void f(void *p){asm volatile(\"\"::\"m\"(*(void *volatile *)p):\"memory\"};}\n", "1:68: expected ')'", 0 },
    { "int f(int x){return _Generic(x, int:2, default:1];}\n", "1:49: expected ')'", 0 },
    { "int f(int x){return _Generic(0, int:(int]x, default:2);}\n", "1:41: expected ')'", 0 },
    { "void f(void) { asm(\"a\", \"b\"); }\n", "1:23: expected ')'", 0 },
    { "void f(int x) { asm(\"\" : \"=r\"(x) + 1); }\n", "1:34: expected ')'", 0 },
    { "void f(void) { asm(\"\" ::: \"memory\" + 1); }\n", "1:36: expected ')'", 0 },
    { "void f(void) { asm(\"\" ::: \"a\",); }\n", "1:31: expected string literal in 'asm'", 0 },
    { "void f(int x) { asm(\"\" ::: x); }\n", "1:28: expected ')'", 0 },
    { "void f(int x) { asm(\"\" : \"=r\"(x),); }\n", "1:34: expected string literal in 'asm'", 0 },
    { "int x; asm(\"\" : \"=r\"(x));\n", "1:15: expected ')'", 0 },
    { "int x asm(\"y\" + 1);\n", "1:15: expected ')'", 0 },
    { "int x asm(y);\n", "1:11: expected string literal in 'asm'", 0 },
    // Local labels never bind ordinary names, asm qualifiers have exact identities, and only one `::` token is a scope.
    { "typedef int T; void f(void) { __label__ L,T; T x; goto L; L: T:; }\n", "", 0 },
    { "typedef int T; void f(void) { __label__ T; T x; T:; }\n", "", 0 },
    { "void f(void) { __label__ *L; }\n", "1:26: expected identifier", 0 },
    { "void f(void) { __label__ L = 3; }\n", "1:27: expected ';' at end of declaration", 0 },
    { "void f(void) { __label__ L,; }\n", "1:28: expected identifier", 0 },
    { "void f(void) { __label__; }\n", "1:25: expected identifier", 0 },
    { "void f(void) { __label__ int; }\n", "1:26: expected identifier", 0 },
    { "void f(void) { __label__ L(void); }\n", "1:27: expected ';' at end of declaration", 0 },
    { "void f(void) { __label__ L[3]; }\n", "1:27: expected ';' at end of declaration", 0 },
    { "void f(void) { __label__ L M; }\n", "1:27: expected ';' at end of declaration", 0 },
    { "__label__ L;\n", "1:1: expected identifier or '('", 0 },
    { "struct S { __label__ L; };\n", "1:12: type name requires a specifier or qualifier", 0 },
    { "void f(__label__ L);\n", "1:8: expected parameter declarator", 0 },
    { "void f(void) { if (1) __label__ L; }\n", "1:23: expected expression", 0 },
    { "int __label__ L;\n", "1:5: expected identifier or '('", 0 },
    { "void f(void) { asm const(\"\"); }\n", "1:20: expected 'volatile', 'inline', 'goto', or '('", 0, true },
    { "void f(void) { asm static(\"\"); }\n", "1:20: expected 'volatile', 'inline', 'goto', or '('", 0, true },
    { "void f(void) { asm restrict(\"\"); }\n", "1:20: expected 'volatile', 'inline', 'goto', or '('", 0, true },
    { "void f(void) { asm volatile __volatile__(\"\"); }\n", "1:29: duplicate asm qualifier 'volatile'", 0, true },
    { "void f(void) { asm inline __inline__(\"\"); }\n", "1:27: duplicate asm qualifier 'inline'", 0, true },
    { "void f(void) { asm goto goto(\"\" :::: L); L:; }\n", "1:25: duplicate asm qualifier 'goto'", 0, true },
    { "asm volatile(\"\");\n", "1:5: meaningless 'volatile' on asm outside function", 0, true },
    { "int x __asm__ inline(\"y\");\n", "1:15: meaningless 'inline' on asm outside function", 0, true },
    { "__asm__ const(\"\");\n", "1:9: expected '(' after 'asm'", 0 },
    { "void f(void) { asm volatile inline(\"\"); asm __inline __volatile__(\"\"); asm __inline__ __volatile(\"\"); }\n", "", 0 },
    { "#define C :\n[[gnu:C unused]] int x;\n", "2:6: expected ','", "c23" },
    { "#define C ::\n[[gnu C unused]] int x;\n", "", "c23" },
    { "#define C :\n[[gnu C: unused]] int x;\n", "2:6: expected ','", "c23" },
    // GNU label attributes need no empty statement before the next statement, declaration, block or closing brace.
    { "void f(void) { L: __attribute__((unused)) return; }\n", "", 0 },
    { "void f(void) { L: __attribute__((unused)) f(); }\n", "", 0 },
    { "void f(void) { L: __attribute__((cold)) __attribute__((unused)) { return; } }\n", "", 0 },
    { "void f(void) { L: __attribute__((unused)) }\n", "", 0 },
    { "void f(void) { L: __attribute__((unused)) int x; }\n", "", 0 },
    // Statement attributes have the same continuation at a block-item boundary and after a control head.
    { "void f(void) { __attribute__((noinline)) f(); }\n", "", 0 },
    { "void f(void) { __attribute__((always_inline)) f(); }\n", "", 0 },
    { "void f(void) { __attribute__((__noinline__)) f(); }\n", "", 0 },
    { "void f(void) { if (1) __attribute__((noinline)) f(); }\n", "", 0 },
    { "void f(void) { if (1) __attribute__((noinline)) { f(); } }\n", "", 0 },
    { "void f(void) { if (1) __attribute__((unused)) int x; }\n", "1:47: expected expression", 0 },
    { "void f(void) { if (1) __attribute__((noinline)) }\n", "1:49: expected statement", 0 },
    { "void f(void) { __attribute__((noinline)) }\n", "1:42: expected statement", 0 },
    { "void f(int x) { switch (x) { case 0: __attribute__((always_inline)) } }\n", "1:69: expected statement", 0 },
    { "void f(int x) { switch (x) { default: __attribute__((__noinline__)) } }\n", "1:69: expected statement", 0 },
    { "void f(void) { __attribute__((__always_inline__, noinline)) }\n", "1:61: expected statement", 0 },
    { "void f(void) { __attribute__((unknown)) x; }\n", "1:41: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    // An existing ordinary name after a declaration's GNU prefix is an expression annotation, which clang cannot
    // read as a declarator. Unbound names keep implicit int; typedefs, statement attributes and labels keep their paths.
    { "int x; void f(void) { __attribute__(()) x = 1; }\n", "1:41: expected identifier or '('", 0 },
    { "void f(int x) { __attribute__(()) x = 1; }\n", "1:35: expected identifier or '('", 0 },
    { "void f(void) { int x; __attribute__((unused)) x; }\n", "1:47: expected identifier or '('", 0 },
    { "enum { x }; void f(void) { __attribute__((unused)) x; }\n", "1:52: expected identifier or '('", 0 },
    { "void g(void); void f(void) { __attribute__(()) g(); }\n", "1:48: expected identifier or '('", 0 },
    { "void f(void) { { int x; } __attribute__(()) x; }\n", "1:45: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "void f(void) { __attribute__(()) x = 1; }\n", "1:34: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "int x; __attribute__(()) x = 1;\n", "1:26: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "typedef int T; void f(void) { __attribute__(()) T x; }\n", "", 0 },
    { "int x; void f(void) { __attribute__(()) x = 1; }\n", "1:41: expected identifier or '('", "c89" },
    { "void f(void) { __attribute__(()) x = 1; }\n", "", "c89" },
    { "void f(void) { __attribute__((unused)) __extension__ int x; }\n", "1:40: expected identifier or '('", 0 },
    { "void f(void) { L: __attribute__((unused)) __extension__ int x; }\n", "1:57: expected expression", 0 },
    // A file-scope declaration's leading attribute lists (C23's, then GNU's) and the `__extension__`s after them, as clang's
    // ParseTopLevelDecl reads them before ParseExternalDeclaration (#1447), in any order. An `__extension__` after a
    // specifier or after a list after an `__extension__` is none; a C23 list just after an `__extension__` and the lists
    // before a static assertion are clang's error, at the first of them.
    { "__attribute__((unused)) __extension__ int a;\n", "", 0 },
    { "__attribute__((unused)) __attribute__((used)) __extension__ __extension__ int a;\n", "", 0 },
    { "__attribute__((unused)) __extension__ __attribute__((unused)) int a;\n", "", 0 },
    { "__attribute__((unused)) __extension__ static int c(void) { return 0; }\n", "", 0 },
    { "__attribute__((unused)) __extension__ struct S { int x; } s;\n", "", 0 },
    { "__attribute__((unused)) __extension__ typedef int T;\n", "", 0 },
    { "int a; __attribute__((unused)) __extension__ int b(void), c;\n", "", 0 },
    { "[[gnu::unused]] __attribute__((unused)) __extension__ int a;\n", "", "c23" },
    { "[[gnu::unused]] __extension__ __attribute__((unused)) int a;\n", "", "c23" },
    { "__attribute__((unused)) static __extension__ int a;\n", "1:32: expected identifier or '('", 0 },
    { "__attribute__((unused)) __extension__ __attribute__((unused)) __extension__ int a;\n", "1:63: expected identifier or '('", 0 },
    { "__extension__ __attribute__((unused)) __extension__ int a;\n", "1:39: expected identifier or '('", 0 },
    { "__attribute__((unused)) [[gnu::unused]] __extension__ int a;\n", "", "c23" },
    { "__attribute__((unused)) __extension__ [[gnu::unused]] int a;\n", "1:39: an attribute list cannot appear here", "c23" },
    { "__extension__ [[gnu::unused]] int a;\n", "1:15: an attribute list cannot appear here", "c23" },
    { "__attribute__((unused)) _Static_assert(1, \"\");\n", "1:1: an attribute list cannot appear here", 0 },
    { "__attribute__((unused)) __extension__ __extension__ _Static_assert(1, \"\");\n", "1:1: an attribute list cannot appear here", 0 },
    { "[[gnu::unused]] _Static_assert(1, \"\");\n", "1:1: an attribute list cannot appear here", "c23" },
    // A GNU list between a tag's name and its body ends the declaration, as clang's does (a C23 list there is read on,
    // #2268, which the checker's fixtures cover: clang's parser reports it).
    { "struct S __attribute__((packed)) { int a; };\n", "1:34: expected identifier or '('", 0 },
    // `__extension__`s before a static assertion, at file scope and in a block, which clang takes (#1447).
    { "__extension__ _Static_assert(1, \"\");\nvoid f(void) { __extension__ __extension__ _Static_assert(1, \"\"); }\n", "", 0 },
    // Attribute applicability belongs to semantic checking; the parser retains even an invalid statement attribute.
    { "void f(void) { __attribute__((unused)); }\n", "", 0, true },
    // #1127's places and messages. A GNU attribute list's and its arguments' `)` and its second `(` are expected after the
    // token before (clang's ExpectAndConsume); an argument list that starts with what can't is an expression's error.
    { "int x __attribute__ ((unused x));\n", "1:29: expected ')'", 0 },
    { "int x __attribute__ (( (unused)));\n", "1:23: expected ')'", 0 },
    { "int x __attribute__ ((aligned(4 4)));\n", "1:32: expected ')'", 0 },
    { "int x __attribute__ ((aligned(;)));\n", "1:31: expected expression", 0 },
    // Clang classifies the required string's diagnostic as semantic, including an empty or malformed argument.
    { "int x __attribute__((section(,)));\n", "1:30: expected string literal as argument of 'section' attribute", 0, true },
    { "int x __attribute__((section(1,)));\n", "1:30: expected string literal as argument of 'section' attribute", 0, true },
    { "int x __attribute__ ( unused));\n", "1:22: expected '(' after '('", 0 },
    // A for-statement's missing `;` is at the token clang finds instead.
    { "void f(int n) { for (int i = 0; i n < ; i++) { } }\n", "1:35: expected ';' in 'for' statement specifier", 0 },
    { "void f(int n) { for (int i = 0 i < n; i++) ; }\n", "1:32: expected ';' in 'for' statement specifier", 0 },
    { "void f(int n) { for (; n ) ; }\n", "1:26: expected ';' in 'for' statement specifier", 0 },
    // A `;` just before a group's closer, where clang's balanced delimiters close it; a few builtins check theirs apart.
    { "void f(int a) { f(a;); }\n", "1:20: unexpected ';' before ')'", 0 },
    { "int a[2] = {1;};\n", "1:14: unexpected ';' before '}'", 0 },
    { "int x[3;];\n", "1:8: unexpected ';' before ']'", 0 },
    { "void f(__builtin_va_list ap) { int a = __builtin_va_arg(ap, int;); }\n", "1:64: expected ')'", 0 },
    { "int a = __builtin_offsetof(struct { int a[2]; }, a[1;]);\n", "1:53: unexpected ';' before ']'", 0 },
    { "void f(int a) { if (a)) ; }\n", "1:23: extraneous ')' after condition, expected a statement", 0 },
    // A return statement's `;` is expected as any other token; a function declarator's body before its `;`, but after
    // an asm label.
    { "int f(void) { return (1)); }\n", "1:25: expected ';' after return statement", 0 },
    { "int f(void) __attribute__((unused)));\n", "1:36: expected function body after function declarator", 0 },
    { "int f(void) __attribute__((unused)) (void);\n", "1:37: expected function body after function declarator", 0 },
    { "int f(void) __asm__(\"f\"));\n", "1:25: extraneous ')' before ';'", 0 },
    { "int f(int * char p);\n", "1:13: invalid parameter name: 'char' is a keyword", 0 },
    { "enum E { A 1 };\n", "1:12: expected '= constant-expression' or end of enumerator definition", 0 },
    { "union;\n", "1:1: declaration of anonymous union must be a definition", 0 },
    { "enum;\n", "1:5: expected identifier or '{'", 0 },
    // After a tag's definition, a name that can't be the declarator is the next declaration's type, just after the body.
    { "struct S { int a; } x y;\n", "1:20: expected ';' after struct", 0 },
    { "struct S { int a; } __attribute__((packed)) x y;\n", "1:20: expected ';' after struct", 0 },
    { "struct S { int a; union\n int x; long y; } u;\n", "1:24: expected ';' after union", 0 },
    { "void f(int a) { f(;); }\n", "1:19: expected expression", 0 },
    { "void f(int a) { a = a ? ) : 1; }\n", "1:25: expected expression", 0 },
    { "int a = _Generic(1 2, int: 1);\n", "1:19: expected ','", 0 },
    { "int a = __builtin_choose_expr(1 2, 3);\n", "1:32: expected ','", 0 },
    { "int [3] x;\n", "1:10: brackets are not allowed here; to declare an array, place the brackets after the identifier", 0 },
    { "int x, [2] = { 5, 6 };\n", "1:12: expected identifier or '('", 0 },
    { "struct P { int c; } p = { . .c = 1 };\n", "1:29: expected a field designator, such as '.field = 4'", 0 },
    { "void f(int *t, int a) { a = t[[a] + 1]; }\n", "1:30: C++11 only allows consecutive left square brackets when introducing an attribute", 0 },
    { "void f(int a) { do ; while a; }\n", "1:28: expected '(' after 'do/while'", 0 },
    // A braced initializer in a list takes no postfix operator, which the parser took before.
    { "int a[2][1] = { {1}[0] };\n", "1:20: expected '}'", 0 },
    // A `#pragma pack` may follow a tag's body, and the specifiers go on (clang's error is the checker's, "cannot combine
    // with previous 'struct' declaration specifier"); another pragma there is a missing `;`.
    { "#pragma pack(push, 1)\nstruct P { char c; int i; }\n#pragma pack(pop)\nint x;\n", "", 0, true },
    { "struct P { char c; int i; }\n_Pragma(\"pack(pop)\") static int x;\n", "", 0, true },
    { "struct P { char c; int i; }\n#pragma GCC diagnostic push\nint x;\n", "1:28: expected ';' after struct", 0 },
    { "#pragma pack(push, 1)\nstruct P { char c; int i; }\n#pragma pack(pop)\nx y;\n", "2:28: expected ';' after struct", 0 },
    // A string follows no subscript (K6 let it, for asm operands' `[name] "constraint"`, which go to the scalar parser).
    { "void g(const char *, const char *); void f(char **a) { g(a[0] \"x\"); }\n", "1:63: expected ')'", 0 },
    { "void f(int x) { asm volatile (\"\" : [r] \"=r\" (x) : [i] \"r\" (x)); }\n", "", 0 },
    // A parameter's declarator without specifiers is an implicit int, at its name or where its name would be; a typeless
    // abstract declarator's and an unnamed bit-field's are too.
    { "int f(*p);\n", "1:8: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "int f(*);\n", "1:8: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "int f([3]);\n", "1:7: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "int f((void));\n", "1:8: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "int f(int a, (*b)(void));\n", "1:16: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "int f(* char p);\n", "1:9: invalid parameter name: 'char' is a keyword", 0 },
    { "int f((__nonnull__ (1)));\n", "1:21: expected parameter declarator", 0 },
    { "int x = (const)1;\n", "1:15: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "struct S { const : 3; };\n", "1:18: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    // A declarator ends at its attributes and asm label: no suffix after them, nor attributes after its name in its
    // parentheses; a declaration's `(` there is clang's C++-style direct initializer (#1252).
    { "int x __attribute__((unused)) [3];\n", "1:30: expected ';' after top level declarator", 0 },
    { "struct S { int x __attribute__((unused)) [3]; };\n", "1:41: expected ';' at end of declaration list", 0 },
    { "void g(int x __attribute__((unused)) [3]);\n", "1:38: expected ')'", 0 },
    { "int (*p __attribute__((unused)))(void);\n", "1:9: expected ')'", 0 },
    { "int x __attribute__((unused)) (3);\n", "", 0 },
    { "int x __asm__(\"x\") (3), y;\n", "", 0 },
    { "int x __attribute__((unused)) (3) = 4;\n", "1:34: expected ';' after top level declarator", 0 },
    { "int x __attribute__((unused)) (int);\n", "1:32: expected expression", 0 },
    { "struct S { int x __attribute__((unused)) (3); };\n", "1:41: expected ';' at end of declaration list", 0 },
    // An asm label after a declarator's attribute (but a function's first declarator's), a second asm label, and
    // a definition's body after one ask for the `;` there (#4744).
    { "int x __attribute__((unused)) __asm__(\"a\");\n", "1:30: expected ';' after top level declarator", 0 },
    { "int x __asm__(\"a\") __asm__(\"a\");\n", "1:19: expected ';' after top level declarator", 0 },
    { "int f(void) __asm__(\"g\") { return 0; }\n", "1:25: expected ';' after top level declarator", 0 },
    // A declarator's group holds no initializer: clang closes it at the `=`.
    { "int (*fp(int, ...) = 0;\n", "1:20: expected ')'", 0 },
    { "void f(void) { int (*p = 0; }\n", "1:24: expected ')'", 0 },
    // What can't continue a declarator ends it, and clang's Sema takes it, saying a missing type, before the parser
    // looks at what follows: but after it asks for a function's body.
    { "*p 1;\n", "1:2: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "*p }\n", "1:2: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "void f(*p 1);\n", "1:9: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "static const char *name( (int c)\n{\n", "1:27: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "void g(void) { const *p ); }\n", "1:23: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "struct S { const *p ) };\n", "1:19: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    { "*f() 1;\n", "1:6: expected function body after function declarator", 0 },
    { "int f( (a, b);\n", "1:10: expected ')'", 0 },
    { "(*x 1;\n", "1:5: expected ')'", 0 },
    { "(x;\n", "1:3: expected ')'", 0 },
    { "*f() int x;\n", "1:2: type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]", 0, true },
    // At the end of the file: a function's body, a do-statement's while, a head's or a label's statement.
    { "int f(void)\n", "1:12: expected function body after function declarator", 0 },
    { "void f(int a) { do { { a -= 1; } while (a > 0); return; }\n", "1:58: expected 'while' in do/while loop", 0 },
    { "void f(int a) { if (a) do a -= 1;\n", "1:34: expected 'while' in do/while loop", 0 },
    { "void f(int a) { while (a)\n", "1:26: expected expression", 0 },
    { "void f(int a) { switch (a) { case 1:\n", "1:37: expected expression", 0 },
    { "void f(int a) { do { { a -= 1; }\n", "1:33: expected '}'", 0 },
};
#endif
// Writes `text` to `path`. Returns false if it can't.
static bool parse_test_write(const char* path, const char* text, size_t length)
{
    FILE* file = fopen(path, "w");
    const bool result = file != 0 && fwrite(text, 1, length, file) == length;
    if (file != 0)
    {
        fclose(file);
    }
    return result;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_FRONTEND
// The options a snippet is preprocessed with: no system headers, and its language mode.
static PPOptions parse_test_snippet_options(const ParseTestSnippet* snippet)
{
    PPOptions result = { .language = { .standard = 2017, .gnu = true }, .no_standard_includes = true };
    if (snippet->std != 0)
    {
        pp_parse_standard(snippet->std, &result.language);
    }
    return result;
}

// Each snippet's first error (or none) against its expectation, and with `clang` the expectation against clang's.
static uint32_t parse_test_check_snippets(const char* directory, const char* clang)
{
    uint32_t failures = 0;
    const uint32_t count = (uint32_t)(sizeof(parse_test_snippets) / sizeof(parse_test_snippets[0]));
    char path[4096];
    for (uint32_t i = 0; i < count; i += 1)
    {
        const ParseTestSnippet* snippet = &parse_test_snippets[i];
        snprintf(path, sizeof(path), "%s/snippet_%u.c", directory, i);
        bool good = parse_test_write(path, snippet->source, strlen(snippet->source));
        const PPOptions options = parse_test_snippet_options(snippet);
        if (good)
        {
            const ParseTestOutcome outcome = parse_test_parse_file(path, &options);
            char got[320] = "";
            if (outcome.errors != 0)
            {
                snprintf(got, sizeof(got), "%u:%u: %s", outcome.line, outcome.column, outcome.message);
            }
            if (!outcome.preprocessed || strcmp(got, snippet->error) != 0)
            {
                failures += 1;
                printf("snippet %u: expected \"%s\", got \"%s\"%s\n    %s", i, snippet->error, got, outcome.preprocessed ? "" : " (not preprocessed)", snippet->source);
            }
        }
        if (good && clang != 0)
        {
            char standard[32];
            snprintf(standard, sizeof(standard), "-std=%s", snippet->std != 0 ? snippet->std : "gnu17");
            const char* arguments[] = { standard };
            char* paths[] = { path };
            ParseTestClang theirs;
            good = parse_test_clang(clang, arguments, 1, paths, 1, &theirs);
            char expected[320] = "";
            if (good && theirs.rejected)
            {
                snprintf(expected, sizeof(expected), "%u:%u: %s", theirs.line, theirs.column, theirs.message);
            }
            const bool kind_differs = theirs.rejected && theirs.parse_issue == snippet->semantic;
            const bool grammatical = snippet->semantic && snippet->error[0] == 0;
            if (!good || (grammatical ? !theirs.rejected || theirs.parse_issue : strcmp(expected, snippet->error) != 0 || kind_differs))
            {
                failures += 1;
                printf("snippet %u: clang gives \"%s\"%s, the table \"%s\"%s\n    %s", i, expected,
                       kind_differs ? (theirs.parse_issue ? " (a parse issue)" : " (not a parse issue)") : "", snippet->error,
                       grammatical ? " (and a semantic issue from clang)" : "", snippet->source);
            }
        }
        remove(path);
    }
    printf("snippets: %u, %u failures%s\n", count, failures, clang != 0 ? " (with clang)" : "");
    return failures;
}

// Trees checked by hand, which the parser must build: each fixture's parent of every token (-1 for the root). They
// are the cases #127 names: `f(a ? b, c : d, e)` calls f with two arguments, `a ? (b, c) : d` and `e`; `(T) * p` is a
// cast of `*p` where T names a type and a product where it doesn't; an if-statement with an else (c_parser.c's
// example); and the declarator `(*a[3])(double)`, whose spine from the name out is array, pointer, function. Then
// #431's review's computed gotos: each `*` the goto's child and the whole expression after it the `*`'s (the `:` of
// `p ? p : p`, the `+` of `p + 0` and the comma of `p, p`), which the vector path builds without its fallback. Then
// #1127's GNU array designators without their `=`: the `]` and the value siblings where an `=` would have been their
// parent, the value's tree whole (`-f(1)`'s `-` the root of its own, not the `]`'s parent), through the fallback.
typedef struct ParseTestFixture ParseTestFixture;
struct ParseTestFixture
{
    const char* source;
    uint32_t count;
    int32_t parents[64];
    // Whether the vector path must keep every top-level declaration (none for the scalar parser's fallback).
    bool vector;
};

static const ParseTestFixture parse_test_fixtures[] =
{
    { "int r = f(a ? b, c : d, e);\n", 16, { 15, 2, 0, 14, 14, 10, 10, 8, 10, 8, 12, 10, 14, 12, 2, -1 } },
    { "typedef int T;\nint x = (T) * p;\nint y = (U) * p;\n", 22,
      { 3, 0, 1, -1, 12, 6, 4, 9, 9, 6, 9, 10, -1, 21, 15, 13, 18, 18, 19, 15, 19, -1 } },
    { "void g(int a, int b, int c, int x, int y, int z) { if (a) x = b * c; else y = -z; }\n", 39,
      { 38, 20, 20, 5, 3, 8, 5, 6, 11, 8, 9, 14, 11, 12, 17, 14, 15, 20, 17, 18, 0, 38, 25, 25, 25, 38, 27, 31, 29, 27, 29, 25, 25, 34, 37, 34, 35,
        32, -1 } },
    { "void f(int a[__restrict__]);\n", 10, { 9, 8, 8, 8, 7, 7, 7, 3, 0, -1 }, true },
    { "void f(char *p){ g(&(char *){p}); }\n", 21, { 20, 6, 6, 6, 3, 4, 0, 20, 18, 18, 18, 14, 14, 12, 17, 17, 17, 10, 19, 20, -1 }, true },
    { "void (*f(int sig,void (*handler)(int)))(int){return handler;}\n", 26, { 25, 17, 17, 16, 16, 7, 5, 16, 7, 12, 12, 10, 15, 15, 15, 8, 2, 20, 20, 20, 0, 25, 24, 22, 25, -1 }, true },
    { "int f(int x){return _Generic(x, int: 4, default: x+1);}\n", 24, { 23, 5, 5, 5, 3, 0, 23, 22, 21, 21, 11, 15, 13, 11, 13, 21, 17, 15, 19, 17, 19, 7, 23, -1 }, true },
    { "int f(int x){return _Generic(0?(&x):(void*)1, const void*:3, default:4);}\n", 35, { 34, 5, 5, 5, 3, 0, 34, 33, 32, 32, 16, 16, 15, 15, 13, 16, 22, 20, 20, 18, 16, 20, 28, 26, 23, 24, 22, 26, 32, 30, 28, 30, 7, 34, -1 }, true },
    { "void f(int a[static 3 + sizeof(int)]);\n", 16, { 15, 14, 14, 14, 13, 13, 13, 8, 6, 8, 12, 12, 9, 3, 0, -1 }, true },
    { "void g(void *p){ __asm__(\"\" : \"=m\"(*(void *volatile *)p)); }\n", 26, { 25, 6, 6, 6, 3, 4, 0, 25, 23, 23, 11, 23, 22, 22, 22, 20, 20, 16, 17, 17, 14, 20, 11, 24, 25, -1 }, true },
    { "void f(void){ __asm__ volatile (\"\" : : : \"memory\"); }\n", 17, { 16, 4, 4, 4, 0, 16, 14, 14, 14, 10, 11, 12, 14, 12, 15, 16, -1 }, true },
    { "__asm__(\"\" \"two\");\n", 6, { 4, 4, 4, 2, 5, -1 }, true },
    { "int (f)(void) { return 1; }\n", 12, { 11, 3, 3, 6, 6, 6, 0, 11, 10, 8, 11, -1 }, true },
    { "int (*a[3])(double);\n", 12, { 11, 7, 7, 6, 6, 6, 2, 10, 10, 10, 0, -1 } },
    { "void f(void *p) { goto *p ? p : p; goto *p + 0; goto *p, p; }\n", 29,
      { 28, 6, 6, 6, 3, 4, 0, 28, 15, 8, 13, 13, 13, 9, 13, 28, 21, 16, 19, 17, 19, 28, 27, 22, 25, 23, 25, 28, -1 }, true },
    { "int a[2] = { [1] -f(1), 2 };\nint b[2] = { [1] = -f(1), 2 };\nint c[2] = { [1] g(1) + 1 };\n", 57,
      { 18, 4, 4, 4, 5, 0, 17, 9, 9, 15, 15, 14, 14, 14, 10, 17, 15, 5, -1, 38, 23, 23, 23, 24, 19, 37, 28, 28, 29, 35, 29, 34, 34, 34, 30, 37, 35, 24, -1,
        56, 43, 43, 43, 44, 39, 55, 48, 48, 55, 52, 52, 52, 53, 55, 53, 44, -1 } },
};

// Each fixture against its parents.
static uint32_t parse_test_check_fixtures(const char* directory)
{
    uint32_t failures = 0;
    const uint32_t count = (uint32_t)(sizeof(parse_test_fixtures) / sizeof(parse_test_fixtures[0]));
    char path[4096];
    for (uint32_t i = 0; i < count; i += 1)
    {
        const ParseTestFixture* fixture = &parse_test_fixtures[i];
        snprintf(path, sizeof(path), "%s/fixture_%u.c", directory, i);
        const bool written = parse_test_write(path, fixture->source, strlen(fixture->source));
        const ParseTestSnippet snippet = { .source = fixture->source, .error = "", .std = 0 };
        const PPOptions options = parse_test_snippet_options(&snippet);
        static InternTable table;
        static Preprocessor pp;
        static Parser parser;
        const ParseOptions parse_options = { 0 };
        bool parsed = written && intern_initialize(&table) && pp_initialize(&pp, &options, &table) && parse_initialize(&parser, &parse_options, options.language) &&
                      pp_run(&pp, path) && parse_translation_unit(&parser, &pp) && parser.tokens.count == fixture->count;
        uint32_t first = BUSTER_PARSE_NONE;
        for (uint32_t t = 0; parsed && t < fixture->count && first == BUSTER_PARSE_NONE; t += 1)
        {
            const uint32_t expected = fixture->parents[t] < 0 ? BUSTER_PARSE_ROOT : (uint32_t)fixture->parents[t];
            first = parser.tree.parents[t] == expected ? BUSTER_PARSE_NONE : t;
        }
        if (!parsed || first != BUSTER_PARSE_NONE)
        {
            failures += 1;
            printf("fixture %u: %s%s%u\n    %s", i, parsed ? "" : "doesn't parse to its tokens",
                   parsed ? "the parent differs at token " : "", parsed ? first : 0, fixture->source);
        }
        else if (fixture->vector && parser.statistics.fallback_items != 0)
        {
            failures += 1;
            printf("fixture %u: the vector path's checks sent %llu top-level declarations to the fallback\n    %s", i,
                   (unsigned long long)parser.statistics.fallback_items, fixture->source);
        }
        parse_release(&parser);
        pp_release(&pp);
        intern_release(&table);
        remove(path);
    }
    printf("fixtures: %u trees checked by hand, %u failures\n", count, failures);
    return failures;
}

// Exercise expression carries, discarded type tokens and joined string literals across packet boundaries.
static uint32_t parse_test_check_long_declarations(const char* directory)
{
    static const char* const sources[] = {
        "#define FOUR + 1 + 1 + 1 + 1\n"
        "#define SIXTEEN FOUR FOUR FOUR FOUR\n"
        "#define TERMS SIXTEEN SIXTEEN SIXTEEN SIXTEEN\n"
        "#define WORDS \"a\" \"b\" \"c\" \"d\"\n"
        "#define STRINGS WORDS WORDS WORDS WORDS\n"
        "int select_type(int x) { return _Generic(x TERMS, struct S *: 2, default: x TERMS); }\n"
        "void literal(char *p) { use(&(char *){p TERMS}); use(&(char *){STRINGS STRINGS STRINGS STRINGS WORDS}); }\n"
        "void bound(int a[static 1 TERMS + sizeof(int)]) {}\n",
        "#define FOUR + 1 + 1 + 1 + 1\n"
        "#define SIXTEEN FOUR FOUR FOUR FOUR\n"
        "int f(int x) { return _Generic(x SIXTEEN SIXTEEN, struct S *: 2, default: x + ); }\n",
        "void f(int x, void *p){__asm__ volatile(\"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" "
        "\"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" "
        "\"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\"  : "
        "\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile *)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile "
        "*)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile *)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile "
        "*)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile *)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile "
        "*)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile *)p) : \"m\"(*(void *volatile * volatile * volatile * volatile * "
        "volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * "
        "volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * "
        "volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * "
        "volatile * volatile * volatile * volatile * )p) : "
        "\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\");}\n",
        "void f(int x, void *p){__asm__ volatile(\"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" "
        "\"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" "
        "\"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\" \"a\"  : "
        "\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile *)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile "
        "*)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile *)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile "
        "*)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile *)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile "
        "*)p),\"r\"(x),\"m\"(*p),\"m\"(*(void *volatile *)p) : \"m\"(*(void *volatile * volatile * volatile * volatile * "
        "volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * "
        "volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * "
        "volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * volatile * "
        "volatile * volatile * volatile * volatile * 2 )p) : "
        "\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\",\"cc\");}\n",
    };
    uint32_t failures = 0;
    char path[4096];
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(sources); i += 1)
    {
        snprintf(path, sizeof(path), "%s/long_declaration_%u.c", directory, i);
        const ParseTestSnippet snippet = { .source = sources[i], .error = "", .std = 0 };
        const PPOptions options = parse_test_snippet_options(&snippet);
        const ParseOptions parse_options = { 0 };
        static InternTable table;
        static Preprocessor pp;
        static Parser parser;
        bool ok = parse_test_write(path, sources[i], strlen(sources[i])) && intern_initialize(&table) && pp_initialize(&pp, &options, &table) &&
                  parse_initialize(&parser, &parse_options, options.language) && pp_run(&pp, path);
        if (ok)
        {
            parse_translation_unit(&parser, &pp);
            if (i == 0)
            {
                ok = parser.tokens.count == 653 && parser.errors == 0 && parser.fatal == PARSE_MESSAGE_NONE &&
                     parser.statistics.fallback_items == 0 && !parser.statistics.whole;
            }
            else if (i == 1)
            {
                ok = parser.errors == 1 && parser.diagnostic_count == 1 && parser.diagnostics[0].token == 86 &&
                     parser.diagnostics[0].message == PARSE_MESSAGE_EXPECTED_EXPRESSION;
            }
            else if (i == 2)
            {
                ok = parser.tokens.count == 454 && parser.errors == 0 && parser.fatal == PARSE_MESSAGE_NONE &&
                     parser.statistics.fallback_items == 0 && !parser.statistics.whole;
            }
            else
            {
                ok = parser.errors == 1 && parser.diagnostic_count == 1 && parser.diagnostics[0].token == 318 &&
                     parser.diagnostics[0].message == PARSE_MESSAGE_EXPECTED_R_PAREN;
            }
        }
        if (!ok)
        {
            printf("long declaration %u failed\n", i);
            failures += 1;
        }
        parse_release(&parser);
        pp_release(&pp);
        intern_release(&table);
        remove(path);
    }
    return failures;
}

// clang's recovery after a declaration's missing `;` before a declaration specifier (#147, ParseDiagnostic.resumed): it
// reads the specifier as the next declaration's, so that a file-scope declaration's errors after it are its own; a
// `#pragma pack` between, `_Static_assert` and a name that is no type leave the rest skipped. Every diagnostic, its place
// and whether it resumed, as clang 23 places them (test-parser --clang compares the first lines).
static uint32_t parse_test_check_resumed(const char* directory)
{
    static const struct
    {
        const char* source;
        const char* diagnostics;
        uint32_t type_tokens;
    } cases[] = {
        { "int x _Alignas(3);\nint y;\n", "1:6 resumed expected ';' after top level declarator\n" },
        { "int x const y z;\nint w;\n", "1:6 resumed expected ';' after top level declarator\n1:13 unknown type name 'y'\n" },
        { "int x const int y z;\n", "1:6 resumed expected ';' after top level declarator\n1:18 expected ';' after top level declarator\n" },
        { "int x const int y static;\n", "1:6 resumed expected ';' after top level declarator\n1:18 resumed expected ';' after top level declarator\n" },
        { "int x\n#pragma pack(1)\nconst;\n", "1:6 expected ';' after top level declarator\n" },
        { "void f(void) { int x const; int y static; }\n", "1:21 resumed expected ';' at end of declaration\n" },
        { "int x y;\nint z const;\n", "1:6 expected ';' after top level declarator\n2:6 resumed expected ';' after top level declarator\n" },
        { "int x _Static_assert(1, \"\");\n", "1:6 expected ';' after top level declarator\n" },
        { "typedef int T;\nint x T;\n", "2:6 resumed expected ';' after top level declarator\n" },
        { "void f(const p);\n", "1:14 parameter type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]\n" },
        { "const p;\n", "1:7 type specifier missing, defaults to 'int'; ISO C99 and later do not support implicit int [-Wimplicit-int]\n" },
        { "void f(Unknown p);\n", "1:8 parameter unknown type name 'Unknown'\n" },
        // An unknown type's first initializer is read, but later declarators stop before theirs (#2640). The
        // diagnostic follows the later name; its recovery drops the whole later list from the first comma.
        { "unknown_type a = \"x\", b = \"y\";\nint z = ;\n",
          "1:1 unknown type name 'unknown_type'\n1:24 resumed deleting 4 expected ';' after top level declarator\n2:9 resumed expected expression\n" },
        { "unknown_type a = 1, b, c = 2;\n",
          "1:1 unknown type name 'unknown_type'\n1:25 resumed deleting 6 expected ';' after top level declarator\n" },
        { "unknown_type a, b = 2;\n",
          "1:1 unknown type name 'unknown_type'\n1:18 resumed deleting 4 expected ';' after top level declarator\n" },
        // A qualifier makes the block declaration unambiguous to the parser. The driver's semantic probe resolves
        // the plain unknown-name form, which the complete-driver fixtures exercise.
        { "void f(void) { const unknown_type a = 1, b = 2; }\n",
          "1:22 unknown type name 'unknown_type'\n1:43 resumed deleting 4 expected ';' at end of declaration\n" },
        { "unknown_type a = 1, b, c;\nint x = 2, y = 3;\n", "1:1 unknown type name 'unknown_type'\n" },
        { "unknown_type a;\nint x = 2, y = 3;\n", "1:1 unknown type name 'unknown_type'\n" },
        { "typedef int Known;\nKnown a = 1, b = 2;\n", "" },
        // Skips to a closer (resume_delete), #1867 and #1447: a comma in an array's size, and what isn't a name in a GNU
        // attribute list; without the closer before a `;`, none.
        { "int u[1, 2];\nint d[3] = { [1, (2, 3)] = 3 };\n", "1:8 resumed deleting 2 expected ']'\n2:16 resumed deleting 6 expected ']'\n" },
        { "int z[1, 2;\n", "1:8 expected ']'\n" },
        { "int x __attribute__((unused, __clang__::x));\n", "1:29 resumed deleting 4 expected ')'\n" },
        // The ordinary type reader proves a missing sizeof/alignof pair's last token. An incomplete abstract
        // declarator retains the original error but offers no edit without a complete type range (#2376).
        { "int f(void) { return sizeof int; }\n", "1:28 expected parentheses around type name in sizeof expression\n", 1 },
        { "int f(void) { return sizeof unsigned long *; }\n", "1:28 expected parentheses around type name in sizeof expression\n", 3 },
        { "typedef int T;\nint f(void) { return sizeof T; }\n", "2:28 expected parentheses around type name in sizeof expression\n", 1 },
        { "int f(void) { return sizeof int (*)(int); }\n", "1:28 expected parentheses around type name in sizeof expression\n", 7 },
        { "int f(void) { return sizeof int [2; }\n", "1:28 expected parentheses around type name in sizeof expression\n", 0 },
    };
    uint32_t failures = 0;
    char path[4096];
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(cases); i += 1)
    {
        snprintf(path, sizeof(path), "%s/resumed_%u.c", directory, i);
        const bool written = parse_test_write(path, cases[i].source, strlen(cases[i].source));
        const ParseTestSnippet snippet = { .source = cases[i].source, .error = "", .std = 0 };
        const PPOptions options = parse_test_snippet_options(&snippet);
        static InternTable table;
        static Preprocessor pp;
        static Parser parser;
        const ParseOptions parse_options = { 0 };
        const bool ran = written && intern_initialize(&table) && pp_initialize(&pp, &options, &table) && parse_initialize(&parser, &parse_options, options.language) &&
                         pp_run(&pp, path);
        if (ran)
        {
            parse_translation_unit(&parser, &pp);
        }
        char text[1024] = "";
        uint32_t length = 0;
        uint32_t type_tokens = 0;
        for (uint32_t d = 0; ran && d < parser.diagnostic_count; d += 1)
        {
            const ParseDiagnostic* diagnostic = &parser.diagnostics[d];
            type_tokens += diagnostic->fixit_type_end > diagnostic->token ? diagnostic->fixit_type_end - diagnostic->token : 0;
            const uint32_t location = parse_diagnostic_location(&parser, &pp, diagnostic);
            const uint32_t range = pp_find_range(&pp, location);
            uint32_t column = 0;
            const uint32_t line = range != BUSTER_PP_NONE ? pp_line_of(&pp, range, location, &column) : 0;
            char message[256];
            parse_diagnostic_message(&parser, &pp, diagnostic, message, sizeof(message));
            char deleting[32] = "";
            if (diagnostic->resume_delete)
            {
                const uint32_t begin = diagnostic->resume_begin != 0 ? diagnostic->resume_begin : diagnostic->token;
                snprintf(deleting, sizeof(deleting), "deleting %u ", diagnostic->resume_end - begin);
            }
            const int printed = snprintf(text + length, sizeof(text) - length, "%u:%u %s%s%s%s\n", line, column, diagnostic->resumed ? "resumed " : "", deleting,
                                         diagnostic->parameter_type ? "parameter " : "", message);
            length += printed > 0 && (uint32_t)printed < sizeof(text) - length ? (uint32_t)printed : 0;
        }
        if (!ran || strcmp(text, cases[i].diagnostics) != 0 || type_tokens != cases[i].type_tokens)
        {
            failures += 1;
            printf("resumed %u: diagnostics\n%s  not\n%s    %s", i, text, cases[i].diagnostics, cases[i].source);
            if (type_tokens != cases[i].type_tokens)
            {
                printf("    retained type tokens %u, expected %u\n", type_tokens, cases[i].type_tokens);
            }
        }
        parse_release(&parser);
        pp_release(&pp);
        intern_release(&table);
        remove(path);
    }
    printf("resumed declarations: %u cases, %u failures\n", (uint32_t)BUSTER_ARRAY_LENGTH(cases), failures);
    return failures;
}

// The oracle itself: clang that fails before it reads the file (an option it doesn't know) is no answer, and an error
// in a header the file includes rejects the file.
static uint32_t parse_test_check_oracle(const char* directory, const char* clang)
{
    uint32_t failures = 0;
    char path[4096];
    char header[4096];
    snprintf(path, sizeof(path), "%s/oracle.c", directory);
    snprintf(header, sizeof(header), "%s/oracle.h", directory);
    const bool written = parse_test_write(path, "#include \"oracle.h\"\nint y;\n", 27) && parse_test_write(header, "int x\n", 6);
    char* paths[] = { path };
    ParseTestClang result;
    const char* unknown[] = { "--buster-test-unknown-option" };
    const bool refused = written && !parse_test_clang(clang, unknown, 1, paths, 1, &result);
    const bool included = written && parse_test_clang(clang, 0, 0, paths, 1, &result) && result.rejected;
    failures += !refused;
    failures += !included;
    if (!refused || !included)
    {
        printf("oracle: %s%s\n", refused ? "" : "a clang that failed before reading its input counted as an answer; ",
               included ? "" : "an error in an included header didn't reject its file");
    }
    remove(path);
    remove(header);
    printf("oracle: %u failures\n", failures);
    return failures;
}

// ---------------------------------------------------------------------------------------------------------------------
// The trees

// How many more reports of differences the checks print: the mutations' runs can find many, and the first ones say
// enough.
static uint32_t parse_test_report_budget = 200;

static void parse_test_report(const char* format, ...) __attribute__((format(printf, 1, 2)));

static void parse_test_report(const char* format, ...)
{
    if (parse_test_report_budget != 0)
    {
        parse_test_report_budget -= 1;
        va_list arguments;
        va_start(arguments, format);
        vprintf(format, arguments);
        va_end(arguments);
    }
}

// The tree's invariants: every parent is another token or the root, no deeper than its child; every opener's parent is
// a closer after it; and following parents always reaches the root (no cycle). `marks` has a byte per token. Returns
// the first token that breaks one, or BUSTER_PARSE_NONE.
static uint32_t parse_test_check_tree(const ParseTree* tree, uint32_t count, uint8_t* marks)
{
    uint32_t result = BUSTER_PARSE_NONE;
    for (uint32_t i = 0; i < count && result == BUSTER_PARSE_NONE; i += 1)
    {
        const uint32_t parent = tree->parents[i];
        const bool valid = parent == BUSTER_PARSE_ROOT || (parent < count && parent != i && tree->depths[parent] <= tree->depths[i]);
        const bool opener = parse_role_rules[tree->roles[i]] == PARSE_RULE_OPENER;
        if (!valid || (opener && (parent == BUSTER_PARSE_ROOT || parent < i)))
        {
            result = i;
        }
    }
    // 0: not visited; 1: on the current path; 2: reaches the root.
    memset(marks, 0, count);
    for (uint32_t i = 0; i < count && result == BUSTER_PARSE_NONE; i += 1)
    {
        uint32_t node = i;
        while (node != BUSTER_PARSE_ROOT && marks[node] == 0)
        {
            marks[node] = 1;
            node = tree->parents[node];
        }
        if (node != BUSTER_PARSE_ROOT && marks[node] == 1)
        {
            result = node;
        }
        node = i;
        while (node != BUSTER_PARSE_ROOT && marks[node] == 1)
        {
            marks[node] = 2;
            node = tree->parents[node];
        }
    }
    return result;
}

// The postorder of a depth-first walk with an explicit stack, children in source order: the reference for a postorder's
// `written` tokens, and with `sizes` (else 0), for each position's subtree size. The walk also checks the round trip:
// each node's own token comes between its children before it and those after it, so an in-order walk must give the
// tokens back in source order. Returns the first position where they differ (or count for the round trip), or
// BUSTER_PARSE_NONE; *expected gets the walk's token there.
static uint32_t parse_test_check_postorder(const uint32_t* parents, uint32_t count, const uint32_t* postorder, uint32_t written, const uint32_t* sizes, Arena* scratch,
                                           uint32_t* expected)
{
    uint32_t result = BUSTER_PARSE_NONE;
    *expected = BUSTER_PARSE_NONE;
    const uint64_t mark = scratch->length;
    const uint64_t slots = (uint64_t)count + 1;
    uint32_t* offsets = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* cursors = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* children = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* nodes = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* next = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* firsts = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    if (offsets == 0 || cursors == 0 || children == 0 || nodes == 0 || next == 0 || firsts == 0)
    {
        result = 0;
    }
    else
    {
        memset(offsets, 0, slots * sizeof(uint32_t));
        for (uint32_t i = 0; i < count; i += 1)
        {
            offsets[parents[i] != BUSTER_PARSE_NONE ? parents[i] + 1 : 0] += parents[i] != BUSTER_PARSE_NONE;
        }
        for (uint32_t i = 1; i <= count; i += 1)
        {
            offsets[i] += offsets[i - 1];
        }
        memcpy(cursors, offsets, slots * sizeof(uint32_t));
        for (uint32_t i = 0; i < count; i += 1)
        {
            if (parents[i] != BUSTER_PARSE_NONE)
            {
                children[cursors[parents[i]]] = i;
                cursors[parents[i]] += 1;
            }
        }
        uint32_t position = 0;
        // The in-order walk's next token: each node comes before its first child after it.
        uint32_t source = 0;
        bool round_trip = true;
        for (uint32_t root = 0; root < count; root += 1)
        {
            uint32_t depth = 0;
            if (parents[root] == BUSTER_PARSE_NONE)
            {
                nodes[0] = root;
                next[0] = offsets[root];
                firsts[0] = position;
                depth = 1;
            }
            while (depth != 0)
            {
                const uint32_t top = nodes[depth - 1];
                if (next[depth - 1] < offsets[top + 1])
                {
                    const uint32_t child = children[next[depth - 1]];
                    // Before the first child after the node, the node itself in order.
                    if (child > top && (next[depth - 1] == offsets[top] || children[next[depth - 1] - 1] < top))
                    {
                        round_trip &= source == top;
                        source += 1;
                    }
                    next[depth - 1] += 1;
                    nodes[depth] = child;
                    next[depth] = offsets[child];
                    firsts[depth] = position;
                    depth += 1;
                }
                else
                {
                    // A node with no child after it comes after all of them.
                    if (offsets[top] == offsets[top + 1] || children[offsets[top + 1] - 1] < top)
                    {
                        round_trip &= source == top;
                        source += 1;
                    }
                    const uint32_t size = position - firsts[depth - 1] + 1;
                    if (result == BUSTER_PARSE_NONE && (position >= written || postorder[position] != top || (sizes != 0 && sizes[position] != size)))
                    {
                        result = position;
                        *expected = top;
                    }
                    position += 1;
                    depth -= 1;
                }
            }
        }
        // A cycle leaves tokens unwalked.
        result = result == BUSTER_PARSE_NONE && (position != count || written != count) ? position : result;
        result = result == BUSTER_PARSE_NONE && (!round_trip || source != count) ? count : result;
    }
    arena_pop_to(scratch, mark);
    return result;
}

// The tree's columns (Parser.positions, ends, first_children and next_siblings) to check, each count + 1 entries long
// with the sentinel last.
typedef struct ParseTestColumns ParseTestColumns;
struct ParseTestColumns
{
    const uint32_t* positions;
    const uint32_t* ends;
    const uint32_t* first_children;
    const uint32_t* next_siblings;
};

// The tree's columns against a depth-first walk with an explicit stack of its own, over each token's children listed in
// token order: each token's first child and next sibling from the lists (none for a root), its subtree's end, the
// greatest token the walk meets under it, and its position, the walk's count when it leaves it; and the sentinels,
// each token's own end and position at count, no child and no sibling. Returns the first token where a column differs
// (count for a sentinel), or BUSTER_PARSE_NONE.
static uint32_t parse_test_check_columns(const uint32_t* parents, uint32_t count, const ParseTestColumns* columns, Arena* scratch)
{
    uint32_t result = BUSTER_PARSE_NONE;
    const uint64_t mark = scratch->length;
    const uint64_t slots = (uint64_t)count + 1;
    uint32_t* offsets = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* cursors = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* children = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* nodes = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* next = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* greatest = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    if (offsets == 0 || cursors == 0 || children == 0 || nodes == 0 || next == 0 || greatest == 0)
    {
        result = 0;
    }
    else
    {
        memset(offsets, 0, slots * sizeof(uint32_t));
        for (uint32_t i = 0; i < count; i += 1)
        {
            offsets[parents[i] != BUSTER_PARSE_NONE ? parents[i] + 1 : 0] += parents[i] != BUSTER_PARSE_NONE;
        }
        for (uint32_t i = 1; i <= count; i += 1)
        {
            offsets[i] += offsets[i - 1];
        }
        memcpy(cursors, offsets, slots * sizeof(uint32_t));
        for (uint32_t i = 0; i < count; i += 1)
        {
            if (parents[i] != BUSTER_PARSE_NONE)
            {
                children[cursors[parents[i]]] = i;
                cursors[parents[i]] += 1;
            }
        }
        for (uint32_t v = 0; v < count && result == BUSTER_PARSE_NONE; v += 1)
        {
            const uint32_t first = offsets[v] < offsets[v + 1] ? children[offsets[v]] : BUSTER_PARSE_NONE;
            result = columns->first_children[v] != first || (parents[v] == BUSTER_PARSE_NONE && columns->next_siblings[v] != BUSTER_PARSE_NONE) ? v : result;
            for (uint32_t j = offsets[v]; j < offsets[v + 1] && result == BUSTER_PARSE_NONE; j += 1)
            {
                const uint32_t sibling = j + 1 < offsets[v + 1] ? children[j + 1] : BUSTER_PARSE_NONE;
                result = columns->next_siblings[children[j]] != sibling ? children[j] : result;
            }
        }
        uint32_t position = 0;
        for (uint32_t root = 0; root < count && result == BUSTER_PARSE_NONE; root += 1)
        {
            uint32_t depth = 0;
            if (parents[root] == BUSTER_PARSE_NONE)
            {
                nodes[0] = root;
                next[0] = offsets[root];
                greatest[0] = root;
                depth = 1;
            }
            while (depth != 0 && result == BUSTER_PARSE_NONE)
            {
                const uint32_t top = nodes[depth - 1];
                if (next[depth - 1] < offsets[top + 1])
                {
                    const uint32_t child = children[next[depth - 1]];
                    next[depth - 1] += 1;
                    nodes[depth] = child;
                    next[depth] = offsets[child];
                    greatest[depth] = child;
                    depth += 1;
                }
                else
                {
                    result = columns->ends[top] != greatest[depth - 1] || columns->positions[top] != position ? top : result;
                    if (depth >= 2 && greatest[depth - 1] > greatest[depth - 2])
                    {
                        greatest[depth - 2] = greatest[depth - 1];
                    }
                    position += 1;
                    depth -= 1;
                }
            }
        }
        // A cycle leaves tokens unwalked.
        result = result == BUSTER_PARSE_NONE && position != count ? position : result;
        result = result == BUSTER_PARSE_NONE && (columns->positions[count] != count || columns->ends[count] != count || columns->first_children[count] != BUSTER_PARSE_NONE ||
                                                 columns->next_siblings[count] != BUSTER_PARSE_NONE) ? count : result;
    }
    arena_pop_to(scratch, mark);
    return result;
}

// The check of the postorders on trees of its own: `a = b * c;` as the parser builds it passes, with its sizes; the
// same with a parent that makes a subtree two runs, and with a cycle, fails.
// Each helper column has exactly its documented logical extent before an unreadable page, including the sentinel.
// Empty forests, chains and roots exercise every count through 200 independently of the parser's padded arrays.
static uint32_t parse_test_columns_guarded(void)
{
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    uint8_t* mappings[7] = { 0 };
    bool ready = true;
    for (uint32_t column = 0; column < BUSTER_ARRAY_LENGTH(mappings); column += 1)
    {
        mappings[column] = mmap(NULL, page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        ready &= mappings[column] != MAP_FAILED && mprotect(mappings[column] + page, page, PROT_NONE) == 0;
    }
    uint32_t failures = !ready;
    for (uint32_t count = 0; ready && count <= 200; count += 1)
    {
        uint32_t* columns[7];
        for (uint32_t column = 0; column < BUSTER_ARRAY_LENGTH(columns); column += 1)
        {
            const uint32_t length = column == 0 ? count : count + 1;
            columns[column] = (uint32_t*)(mappings[column] + page) - length;
            memset(columns[column], 0xa5, length * sizeof(uint32_t));
        }
        for (uint32_t shape = 0; shape < 2; shape += 1)
        {
            for (uint32_t token = 0; token < count; token += 1)
            {
                columns[0][token] = shape == 0 && token + 1 < count ? token + 1 : BUSTER_PARSE_NONE;
            }
            for (uint32_t sizes = 0; sizes < 2; sizes += 1)
            {
                parse_tree_columns(columns[0], count, columns[1], columns[2], columns[3], columns[4], columns[5],
                                   sizes != 0 ? columns[6] : NULL);
                for (uint32_t token = 0; token <= count; token += 1)
                {
                    const uint32_t child = shape == 0 && token != 0 && token < count ? token - 1 : BUSTER_PARSE_NONE;
                    failures += columns[2][token] != token || columns[3][token] != token || columns[4][token] != child || columns[5][token] != BUSTER_PARSE_NONE;
                    failures += token < count && (columns[1][token] != token || (sizes != 0 && columns[6][token] != (shape == 0 ? token + 1 : 1)));
                }
                parse_tree_links(columns[0], columns[1], count, columns[2], columns[3], columns[4], columns[5]);
                for (uint32_t token = 0; token <= count; token += 1)
                {
                    const uint32_t child = shape == 0 && token != 0 && token < count ? token - 1 : BUSTER_PARSE_NONE;
                    failures += columns[2][token] != token || columns[3][token] != token || columns[4][token] != child || columns[5][token] != BUSTER_PARSE_NONE;
                }
            }
        }
    }
    for (uint32_t column = 0; column < BUSTER_ARRAY_LENGTH(mappings); column += 1)
    {
        if (mappings[column] != MAP_FAILED)
        {
            munmap(mappings[column], page * 2);
        }
    }
    return failures;
}

// A root can occur inside its tree. The first candidate cut here has a 35-deep right child
// chain returning to that root. The following small forests and a long final declaration
// exercise borrowed and in-place postorder storage, with both ends of the range already live.
static uint32_t parse_test_columns_ranges(Arena* scratch)
{
    const uint64_t mark = scratch->length;
    const uint32_t count = 5 * BUSTER_PARSE_COLUMN_TILE + 37;
    const uint32_t slots = count + 1;
    uint32_t* const parents = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, 7 * slots);
    uint32_t failures = parents == NULL;
    if (parents != NULL)
    {
        uint32_t* const postorder = parents + slots;
        uint32_t* const positions = postorder + slots;
        uint32_t* const ends = positions + slots;
        uint32_t* const first = ends + slots;
        uint32_t* const next = first + slots;
        uint32_t* const sizes = next + slots;
        const uint32_t root = BUSTER_PARSE_COLUMN_TILE + 3;
        parents[0] = BUSTER_PARSE_NONE;
        parents[1] = 0;
        parents[2] = 0;
        for (uint32_t v = 3; v <= root + 35; v += 1)
        {
            parents[v] = v == root ? BUSTER_PARSE_NONE : v > root && v < root + 35 ? v + 1 : root;
        }
        for (uint32_t v = root + 36; v < count - 2; v += 1)
        {
            // Many roots to split, then a declaration longer than a tile with its root last.
            parents[v] = v < 3 * BUSTER_PARSE_COLUMN_TILE || v == count - 3 ? BUSTER_PARSE_NONE : v + 1;
        }
        parents[count - 2] = BUSTER_PARSE_NONE;
        parents[count - 1] = count - 2;
        const uint32_t ranges[][2] = { { 0, 3 }, { count - 2, count }, { 3, count - 2 } };
        for (uint32_t sized = 0; sized < 2; sized += 1)
        {
            memset(postorder, 0xa5, (size_t)6 * slots * sizeof(uint32_t));
            for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(ranges); r += 1)
            {
                parse_tree_columns_range(parents, ranges[r][0], ranges[r][1], postorder, positions, ends, first, next, sized ? sizes : NULL);
            }
            parse_tree_columns_sentinel(count, positions, ends, first, next);
            const ParseTestColumns columns = { positions, ends, first, next };
            uint32_t expected;
            failures += parse_test_check_columns(parents, count, &columns, scratch) != BUSTER_PARSE_NONE;
            failures += parse_test_check_postorder(parents, count, postorder, count, sized ? sizes : NULL, scratch, &expected) != BUSTER_PARSE_NONE;
        }
    }
    arena_pop_to(scratch, mark);
    return failures;
}

static uint32_t parse_test_check_postorder_self(Arena* scratch)
{
    uint32_t failures = parse_test_columns_guarded() + parse_test_columns_ranges(scratch);
    // a = b * c ;  ->  ; <- = <- (a, * <- (b, c))
    const uint32_t good[] = { 1, 5, 3, 1, 3, BUSTER_PARSE_NONE };
    const uint32_t postorder[] = { 0, 2, 4, 3, 1, 5 };
    const uint32_t sizes[] = { 1, 1, 1, 3, 5, 6 };
    uint32_t expected;
    failures += parse_test_check_postorder(good, 6, postorder, 6, sizes, scratch, &expected) != BUSTER_PARSE_NONE;
    const uint32_t wrong_sizes[] = { 1, 1, 1, 2, 5, 6 };
    failures += parse_test_check_postorder(good, 6, postorder, 6, wrong_sizes, scratch, &expected) == BUSTER_PARSE_NONE;
    // Its columns as parse_tree_columns (with and without the sizes) and parse_tree_links derive them, and as written out
    // here: the walk must take all three, and refuse each column with one entry changed.
    const uint32_t positions[] = { 0, 4, 1, 3, 2, 5, 6 };
    const uint32_t ends[] = { 0, 4, 2, 4, 4, 5, 6 };
    const uint32_t first_children[] = { BUSTER_PARSE_NONE, 0, BUSTER_PARSE_NONE, 2, BUSTER_PARSE_NONE, 1, BUSTER_PARSE_NONE };
    const uint32_t next_siblings[] = { 3, BUSTER_PARSE_NONE, 4, BUSTER_PARSE_NONE, BUSTER_PARSE_NONE, BUSTER_PARSE_NONE, BUSTER_PARSE_NONE };
    const ParseTestColumns written_out = { positions, ends, first_children, next_siblings };
    failures += parse_test_check_columns(good, 6, &written_out, scratch) != BUSTER_PARSE_NONE;
    for (uint32_t column = 0; column < 4; column += 1)
    {
        for (uint32_t token = 0; token <= 6; token += 1)
        {
            uint32_t changed[4][7];
            memcpy(changed[0], positions, sizeof(positions));
            memcpy(changed[1], ends, sizeof(ends));
            memcpy(changed[2], first_children, sizeof(first_children));
            memcpy(changed[3], next_siblings, sizeof(next_siblings));
            changed[column][token] = changed[column][token] == 1 ? 2 : 1;
            const ParseTestColumns wrong = { changed[0], changed[1], changed[2], changed[3] };
            failures += parse_test_check_columns(good, 6, &wrong, scratch) == BUSTER_PARSE_NONE;
        }
    }
    for (uint32_t way = 0; way < 3; way += 1)
    {
        uint32_t derived_postorder[8];
        uint32_t derived[4][8];
        uint32_t derived_sizes[8];
        if (way == 2)
        {
            parse_tree_links(good, postorder, 6, derived[0], derived[1], derived[2], derived[3]);
            memcpy(derived_postorder, postorder, sizeof(postorder));
        }
        else
        {
            parse_tree_columns(good, 6, derived_postorder, derived[0], derived[1], derived[2], derived[3], way == 1 ? derived_sizes : 0);
        }
        const ParseTestColumns columns = { derived[0], derived[1], derived[2], derived[3] };
        failures += parse_test_check_columns(good, 6, &columns, scratch) != BUSTER_PARSE_NONE;
        failures += memcmp(derived_postorder, postorder, sizeof(postorder)) != 0;
        failures += way == 1 && memcmp(derived_sizes, sizes, sizeof(sizes)) != 0;
    }
    // b's parent the `;`: the `*`'s subtree is c alone and b sits between the `=`'s children.
    const uint32_t split[] = { 1, 5, 5, 1, 3, BUSTER_PARSE_NONE };
    uint32_t last_children[7];
    uint32_t walk[7];
    const uint32_t written = parse_postorder(split, 6, last_children, walk);
    failures += parse_test_check_postorder(split, 6, walk, written, 0, scratch, &expected) == BUSTER_PARSE_NONE;
    const uint32_t cycle[] = { 1, 0, BUSTER_PARSE_NONE };
    failures += parse_test_check_postorder(cycle, 3, postorder, 0, 0, scratch, &expected) == BUSTER_PARSE_NONE;
    if (failures != 0)
    {
        printf("the postorders' check fails on its own trees\n");
    }
    return failures;
}
#endif
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_FRONTEND
// The tokens around `token`, the token itself marked, as one report.
static void parse_test_print_context(const Parser* parser, Preprocessor* pp, uint32_t token)
{
    char text[1024];
    uint32_t length = 0;
    const uint32_t begin = token > 12 ? token - 12 : 0;
    const uint32_t end = token + 12 < parser->tokens.count ? token + 12 : parser->tokens.count;
    for (uint32_t i = begin; i < end && length < sizeof(text) - 64; i += 1)
    {
        const uint32_t start = pp->output.locations[parse_source_index(&parser->tokens, i)];
        const uint32_t stop = parse_token_end(parser, pp, i);
        const uint8_t* bytes = pp_location_bytes(pp, start);
        const uint32_t size = bytes != 0 && stop > start ? (stop - start < 40 ? stop - start : 40) : 0;
        length += (uint32_t)snprintf(text + length, sizeof(text) - length, i == token ? " >>%.*s<<" : " %.*s", (int)size, (const char*)bytes);
    }
    parse_test_report("   %s%s\n", text, token >= parser->tokens.count ? " >><end><<" : "");
}

// The postorders of a tree, the walk's and the parser's own (with its subtree sizes where it has them), against a
// depth-first walk; then the parser's columns, and those parse_tree_links derives from its postorder, against
// parse_test_check_columns'.
static uint32_t parse_test_postorders(const Parser* parser, Preprocessor* pp, const ParseTree* tree, uint32_t count, const char* name, Arena* scratch)
{
    uint32_t failures = 0;
    const uint64_t mark = scratch->length;
    const uint64_t slots = (uint64_t)count + 1;
    uint32_t* last_children = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* postorder = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, slots);
    uint32_t* links = BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, 4 * slots);
    if (last_children != 0 && postorder != 0 && links != 0)
    {
        const ParseTestColumns columns = { parser->positions, parser->ends, parser->first_children, parser->next_siblings };
        parse_tree_links(tree->parents, parser->postorder, count, links, links + slots, links + 2 * slots, links + 3 * slots);
        const ParseTestColumns twin = { links, links + slots, links + 2 * slots, links + 3 * slots };
        const uint32_t own = parse_test_check_columns(tree->parents, count, &columns, scratch);
        const uint32_t twins = parse_test_check_columns(tree->parents, count, &twin, scratch);
        if (own != BUSTER_PARSE_NONE || twins != BUSTER_PARSE_NONE)
        {
            failures += 1;
            parse_test_report("%s: the tree's columns differ from a depth-first walk's at token %d (the parser's) and %d (parse_tree_links')\n", name, (int)own,
                              (int)twins);
        }
        const uint32_t written = parse_postorder(tree->parents, count, last_children, postorder);
        uint32_t expected = BUSTER_PARSE_NONE;
        const uint32_t walk = parse_test_check_postorder(tree->parents, count, postorder, written, 0, scratch, &expected);
        const uint32_t found = walk < written ? postorder[walk] : BUSTER_PARSE_NONE;
        uint32_t sorted_expected = BUSTER_PARSE_NONE;
        const uint32_t sorted = parse_test_check_postorder(tree->parents, count, parser->postorder, count, parser->sizes, scratch, &sorted_expected);
        if (walk != BUSTER_PARSE_NONE || sorted != BUSTER_PARSE_NONE)
        {
            failures += 1;
            parse_test_report("%s: the postorder differs from a depth-first walk's at position %d (walk) and %d (the parser's, with sizes): token %d where the walk has "
                              "%d%s\n",
                              name, (int)walk, (int)sorted, (int)found, (int)expected, sorted == count ? " (the in-order walk isn't the source order)" : "");
            if (expected != BUSTER_PARSE_NONE)
            {
                parse_test_print_context(parser, pp, expected);
                for (uint32_t t = expected > 6 ? expected - 6 : 0; t < expected + 40 && t < count; t += 1)
                {
                    parse_test_report("    %u %s depth %u parent %d\n", t, parse_role_names[tree->roles[t]], tree->depths[t], (int)tree->parents[t]);
                }
            }
        }
    }
    else
    {
        failures += 1;
    }
    arena_pop_to(scratch, mark);
    return failures;
}

// The vector path's tree of a valid unit: its invariants, and its postorders and columns against a depth-first walk's.
// Returns the number of failures.
static uint32_t parse_test_check_trees(const Parser* parser, Preprocessor* pp, const char* name, Arena* scratch)
{
    uint32_t failures = 0;
    const uint32_t count = parser->tokens.count;
    const uint64_t mark = scratch->length;
    uint8_t* marks = arena_push(scratch, (uint64_t)count + 1, 1);
    const uint32_t broken = marks != 0 ? parse_test_check_tree(&parser->tree, count, marks) : 0;
    arena_pop_to(scratch, mark);
    if (broken != BUSTER_PARSE_NONE)
    {
        failures += 1;
        parse_test_report("%s: the tree's invariants break at token %u\n", name, broken);
        parse_test_print_context(parser, pp, broken);
    }
    failures += parse_test_postorders(parser, pp, &parser->tree, count, name, scratch);
    return failures;
}

// ---------------------------------------------------------------------------------------------------------------------
// The kernels

// An arena of `capacity` bytes after a page and before 4 GB and its own size of address space that may not be touched:
// the kernels' checks put every array there, so that a load past an array's padding faults, and so does one whose
// 32-bit index wrapped below 0 (`i - 1` at token 0 is 2^32 - 1 elements on). parse_test_release_guarded releases it.
static Arena parse_test_guarded_arena(uint64_t capacity)
{
    const uint64_t page = 4096;
    const uint64_t bytes = (capacity + page - 1) & ~(page - 1);
    uint8_t* mapping = mmap(0, page + bytes + (4ull << 30) + bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    Arena result = { 0 };
    if (mapping != MAP_FAILED && mprotect(mapping + page, bytes, PROT_READ | PROT_WRITE) == 0)
    {
        result.base = mapping + page;
        result.capacity = bytes;
    }
    else if (mapping != MAP_FAILED)
    {
        munmap(mapping, page + bytes + (4ull << 30) + bytes);
    }
    return result;
}

static void parse_test_release_guarded(Arena* arena)
{
    if (arena->base != 0)
    {
        munmap(arena->base - 4096, 4096 + arena->capacity + (4ull << 30) + arena->capacity);
    }
    *arena = (Arena){ 0 };
}

// What the kernel checks did over every unit: blocks K2's rounds left to its per-block loop from random roles, K4's
// blocks whose depths span more than byte lanes hold and units deeper than its vector kernel takes, units K5 left to its
// stack (parse_statements, which alone decides them), and K6's blocks its block fallback took.
typedef struct ParseTestKernelTally ParseTestKernelTally;
struct ParseTestKernelTally
{
    uint64_t units;
    uint64_t wide_blocks;
    uint64_t deep_units;
    uint64_t statement_twins;
    uint64_t check_twins;
    uint64_t fallback_items;
    // By tiles (#2536, parse_test_check_unit): the tiles the units' parses took, and the units a tile sent to be parsed as
    // one though the parse of the unit as one took it by the vector path, with the first such unit's name.
    uint64_t tiles;
    uint64_t tiles_refused;
    char tiles_refused_first[128];
    // The sum of the units' digests (parse_test_unit_digest, and the vector path's in parse_test_vector_digest),
    // whatever their order: a generated batch's must be its recorded one (parse_kernel_digests).
    uint64_t digest;
};

// The vector path's recorded outputs (#2924): a generated batch's digest at its default seed and count, recorded where
// the vector path and its kernels agreed with the scalar parser and the kernels' twins (test_digest_matches).
#define BUSTER_PARSE_KERNEL_DIGESTS "tests/parser-kernels/digests.tsv"

static TestDigests parse_kernel_digests = { .path = BUSTER_PARSE_KERNEL_DIGESTS, .record = "BUSTER_PARSE_RECORD_DIGESTS" };

// The language a batch ran in, for its digest's key: the standard, and whether GNU's extensions, keywords and digraphs.
static void parse_test_language_key(CLanguage language, char* key, size_t capacity)
{
    snprintf(key, capacity, "c%u%s, keywords %u, digraphs %u", (unsigned)language.standard, language.gnu ? " gnu" : "", (unsigned)language.gnu_keywords, (unsigned)language.digraphs);
}

// Whether a generated batch's digest sum, `tally`'s, is its recorded one, the batch named `batch` in `language`.
static uint32_t parse_test_batch_digest(const ParseTestKernelTally* tally, const char* batch, CLanguage language)
{
    char key[256];
    parse_test_language_key(language, key, sizeof(key));
    const bool same = test_digest_matches(&parse_kernel_digests, tally->digest, batch, key, false);
    printf("%s: the vector path's outputs %s their recorded digest (%s): %llu units; the fallback took %llu top-level declarations, K4 had %llu "
           "blocks in 16-bit lanes and %llu units past its depth, K5 left %llu units to its stack, K6 %llu blocks to its block fallback\n",
           batch, same ? "give" : "don't give", key, (unsigned long long)tally->units, (unsigned long long)tally->fallback_items,
           (unsigned long long)tally->wide_blocks, (unsigned long long)tally->deep_units, (unsigned long long)tally->statement_twins,
           (unsigned long long)tally->check_twins);
    printf("%s: by tiles of a token and of 64 the same tokens, outcomes and trees: %llu tiles, %llu parses a tile sent to the unit as one%s%s\n", batch,
           (unsigned long long)tally->tiles, (unsigned long long)tally->tiles_refused, tally->tiles_refused != 0 ? ", the first of " : "",
           tally->tiles_refused != 0 ? tally->tiles_refused_first : "");
    return same ? 0 : 1;
}

// One unit's digest of the vector path's outputs, FNV-1a: its tokens (kinds, names, flags), its outcome (the errors, the
// first one's place and message), and on a valid unit its tree (roles, depths, parents) and postorder. Every field is a
// count, an id or a position, never an address.
static uint64_t parse_test_unit_digest(const Parser* parser, const ParseTestOutcome* outcome)
{
    const uint32_t count = parser->tokens.count;
    uint64_t digest = pp_kernel_fold(0xcbf29ce484222325ull, parser->tokens.kinds, count);
    digest = pp_kernel_fold(digest, parser->tokens.names, (uint64_t)count * sizeof(uint32_t));
    digest = pp_kernel_fold(digest, parser->tokens.flags, count);
    digest = pp_kernel_fold_u64(digest, (uint64_t)outcome->errors << 32 | count);
    digest = pp_kernel_fold_u64(digest, (uint64_t)outcome->line << 32 | outcome->column);
    digest = pp_kernel_fold(digest, outcome->message, strlen(outcome->message));
    if (outcome->errors == 0)
    {
        digest = pp_kernel_fold(digest, parser->tree.roles, count);
        digest = pp_kernel_fold(digest, parser->tree.depths, (uint64_t)count * sizeof(uint32_t));
        digest = pp_kernel_fold(digest, parser->tree.parents, (uint64_t)count * sizeof(uint32_t));
        digest = parser->postorder != 0 ? pp_kernel_fold(digest, parser->postorder, (uint64_t)count * sizeof(uint32_t)) : digest;
    }
    return digest;
}

// What the checks keep of the kernels' outputs: K3's flags, which K2 starts from; K2's roles, flags, typed states and
// statement contexts from the kinds' guesses, which its other starts must give again, and its typed states from those;
// K4's and K5's parents; and K6's input flags, and its flags and classes with every block in AVX-512.
typedef struct ParseTestCopies ParseTestCopies;
struct ParseTestCopies
{
    uint8_t* classified_flags;
    uint8_t* roles;
    uint8_t* flags;
    uint8_t* typed;
    uint8_t* started_typed;
    uint8_t* random_roles;
    ParseStatementContext* contexts;
    uint32_t* parents;
    ParseStatement* statements;
    uint8_t* check_input;
    uint8_t* check_flags;
    uint8_t* check_classes;
};

// The first token in [0, count) where two byte columns differ, or BUSTER_PARSE_NONE.
static uint32_t parse_test_first_byte(const uint8_t* a, const uint8_t* b, uint32_t count)
{
    uint32_t result = BUSTER_PARSE_NONE;
    for (uint32_t i = 0; i < count && result == BUSTER_PARSE_NONE; i += 1)
    {
        result = a[i] != b[i] ? i : BUSTER_PARSE_NONE;
    }
    return result;
}

// The same for 32-bit columns.
static uint32_t parse_test_first_word(const uint32_t* a, const uint32_t* b, uint32_t count)
{
    uint32_t result = BUSTER_PARSE_NONE;
    for (uint32_t i = 0; i < count && result == BUSTER_PARSE_NONE; i += 1)
    {
        result = a[i] != b[i] ? i : BUSTER_PARSE_NONE;
    }
    return result;
}

// The first token whose block's statement contexts differ between two sets of them, or BUSTER_PARSE_NONE.
static uint32_t parse_test_first_context(const ParseStatementContext* a, const ParseStatementContext* b, uint32_t count)
{
    uint32_t result = BUSTER_PARSE_NONE;
    for (uint32_t block = 0; block < count && result == BUSTER_PARSE_NONE; block += 64)
    {
        const ParseStatementContext* x = &a[block / 64];
        const ParseStatementContext* y = &b[block / 64];
        const uint64_t differ = (x->blocks ^ y->blocks) | (x->ifs ^ y->ifs) | (x->whiles ^ y->whiles);
        result = differ != 0 ? block + (uint32_t)__builtin_ctzll(differ) : BUSTER_PARSE_NONE;
    }
    return result;
}

// Reports one kernel's difference at `token` (if any) and returns 1, or returns 0.
static uint32_t parse_test_kernel_differs(const Parser* parser, Preprocessor* pp, const char* name, const char* kernel, uint32_t token)
{
    uint32_t result = 0;
    if (token != BUSTER_PARSE_NONE)
    {
        parse_test_report("%s: %s differs at token %u\n", name, kernel, token);
        parse_test_print_context(parser, pp, token);
        result = 1;
    }
    return result;
}

// Every role/kind refinement, with either typed state and with both in one block, against the scalar classifier.
// Unused virtual kinds preserve the original role and its typed variant.
static uint32_t parse_test_check_k6_tables(void)
{
    parse_tables_initialize();
    uint32_t failures = 0;
    for (uint32_t r = 0; r < PARSE_ROLE_COUNT; r += 1)
    {
        const __m512i roles = _mm512_set1_epi8((char)r);
        const __m512i role_bits = parse_table8(parse_check_vector.role_bits, roles);
        for (uint32_t first = 0; first < 128; first += 64)
        {
            uint8_t kinds[64];
            for (uint32_t lane = 0; lane < 64; lane += 1)
            {
                kinds[lane] = (uint8_t)(first + lane);
            }
            for (uint32_t state = 0; state < 3; state += 1)
            {
                const __mmask64 typed = state == 0 ? 0 : state == 1 ? ~(__mmask64)0 : 0xaaaaaaaaaaaaaaaaull;
                uint8_t expected[64];
                for (uint32_t lane = 0; lane < 64; lane += 1)
                {
                    const bool is_typed = ((typed >> lane) & 1) != 0;
                    uint8_t value = (uint8_t)r;
                    if (kinds[lane] < BUSTER_PARSE_VKINDS)
                    {
                        value = parse_check_class((uint8_t)r, kinds[lane], 0, is_typed);
                    }
                    else if (is_typed)
                    {
                        value = r == PARSE_ROLE_SPECIFIER ? PARSE_CLASS_TYPED : r == PARSE_ROLE_CLOSE_ATTRIBUTE_SPECIFIER ? PARSE_CLASS_TYPED_ATTRIBUTE : (uint8_t)r;
                    }
                    expected[lane] = value;
                }
                const __m512i actual = parse_check_classes_avx512(roles, _mm512_loadu_si512(kinds), role_bits, typed);
                const uint64_t different = _mm512_cmpneq_epi8_mask(actual, _mm512_loadu_si512(expected));
                if (different != 0)
                {
                    parse_test_report("K6 refinement differs: role %u, kind %u, typed state %u\n", r, first + (uint32_t)__builtin_ctzll(different), state);
                    failures += 1;
                }
            }
        }
    }
    printf("K6 compact tables: %u failures\n", failures);
    return failures;
}

// Both operator runs cross the packet boundary. Start with the opposite prediction to exercise extra K2 rounds.
static uint32_t parse_test_check_role_chains(void)
{
    const uint32_t count = 129;
    Arena arena = parse_test_guarded_arena(2ull << 20);
    ParseKernels kernels;
    ParseVectorBuffers buffers;
    bool matches = arena.capacity != 0 && parse_kernels_reserve(&kernels, &arena, count, 64) &&
                   parse_vector_buffers_reserve(&buffers, &arena, count);
    for (uint32_t postfix = 0; postfix < 2 && matches; postfix += 1)
    {
        const uint8_t expected = postfix ? PARSE_ROLE_POSTFIX : PARSE_ROLE_PREFIX;
        uint8_t starts[192];
        memset(starts, postfix ? PARSE_ROLE_PREFIX : PARSE_ROLE_POSTFIX, sizeof(starts));
        kernels.vkinds[0] = postfix ? PARSE_KIND_IDENTIFIER : PARSE_KIND_RETURN;
        for (uint32_t i = 1; i + 1 < count; i += 1)
        {
            kernels.vkinds[i] = (i & 1) != 0 ? PARSE_KIND_PLUSPLUS : PARSE_KIND_MINUSMINUS;
        }
        kernels.vkinds[count - 1] = postfix ? PARSE_KIND_SEMI : PARSE_KIND_IDENTIFIER;
        matches = parse_brackets_avx512(kernels.vkinds, parse_kind_deltas, count, kernels.enclosing, buffers.open_stack, kernels.bracket_blocks);
        uint64_t rounds[BUSTER_PARSE_ROLE_ROUNDS + 1] = { 0 };
        parse_roles_starting_avx512(&kernels, count, buffers.typed, &buffers.groups, buffers.contexts, rounds, starts);
        matches &= rounds[1] < (count + 63) / 64;
        for (uint32_t i = 1; i + 1 < count; i += 1)
        {
            matches &= kernels.roles[i] == expected;
        }
    }
    parse_test_release_guarded(&arena);
    if (!matches)
    {
        parse_test_report("K2 increment and decrement roles differ across packets\n");
    }
    return !matches;
}

// K5 in AVX-512, from K4's parents in kernels->parents and K2's statement contexts, against parse_statements, which the
// vector path runs on a unit the vector kernel leaves to it: the same verdict, and when it is true, the same parents.
// kernels->parents then holds parse_statements' (the vector kernel's, where both are true). A unit the vector kernel
// leaves counts in the tally. *settled gets whether the vector path settles the statements, as parse_statements_vector
// returns it. Returns 1 if they differ.
static uint32_t parse_test_check_statements(const Parser* parser, Preprocessor* pp, const char* name, ParseKernels* kernels, ParseVectorBuffers* buffers,
                                            ParseTestCopies* copies, uint32_t count, ParseTestKernelTally* tally, bool* settled)
{
    uint32_t result = 0;
    uint32_t* parents = kernels->parents;
    memcpy(copies->parents, parents, (uint64_t)count * sizeof(uint32_t));
    const bool stack_ok = parse_statements(kernels, count, copies->statements);
    kernels->parents = copies->parents;
    const ParseStatementsVerdict verdict = parse_statements_avx512(kernels, count, buffers->contexts, buffers->statement_previous, buffers->statement_owners,
                                                                   buffers->statement_levels, &buffers->statement_counts);
    kernels->parents = parents;
    tally->statement_twins += verdict == PARSE_STATEMENTS_TWIN;
    *settled = verdict == PARSE_STATEMENTS_OK || (verdict == PARSE_STATEMENTS_TWIN && stack_ok);
    const uint32_t first = verdict == PARSE_STATEMENTS_OK && stack_ok ? parse_test_first_word(parents, copies->parents, count) : BUSTER_PARSE_NONE;
    if (verdict != PARSE_STATEMENTS_TWIN && (stack_ok != (verdict == PARSE_STATEMENTS_OK) || first != BUSTER_PARSE_NONE))
    {
        parse_test_report("%s: K5 differs: parse_statements %s, vector %s\n", name, stack_ok ? "true" : "false", verdict == PARSE_STATEMENTS_OK ? "true" : "false");
        if (first != BUSTER_PARSE_NONE)
        {
            parse_test_report("  at token %u: parse_statements %d, vector %d\n", first, (int)parents[first], (int)copies->parents[first]);
            parse_test_print_context(parser, pp, first);
        }
        result = 1;
    }
    return result;
}

// Random starting roles must settle to the same roles, flags, typed states and statement contexts as the ordinary
// guesses. Restore the ordinary outputs after the checks so the following kernels see the same inputs.
static uint32_t parse_test_check_role_starts(const Parser* parser, Preprocessor* pp, const char* name, ParseKernels* kernels, ParseVectorBuffers* buffers,
                                             ParseTestCopies* copies, uint32_t count)
{
    uint32_t result = 0;
    uint64_t state = 0x9E3779B97F4A7C15ull ^ count;
    for (uint32_t trial = 0; trial < 3; trial += 1)
    {
        for (uint32_t i = 0; i < count + 64; i += 1)
        {
            copies->random_roles[i] = (uint8_t)(parse_test_random(&state) % PARSE_ROLE_COUNT);
        }
        memcpy(kernels->flags, copies->classified_flags, count);
        uint64_t rounds[BUSTER_PARSE_ROLE_ROUNDS + 1] = { 0 };
        parse_roles_starting_avx512(kernels, count, copies->started_typed, &buffers->groups, buffers->contexts, rounds, copies->random_roles);
        uint32_t first = BUSTER_PARSE_NONE;
        for (uint32_t i = 0; i < count && first == BUSTER_PARSE_NONE; i += 1)
        {
            first = kernels->roles[i] != copies->roles[i] || kernels->flags[i] != copies->flags[i] ? i : BUSTER_PARSE_NONE;
        }
        if (first == BUSTER_PARSE_NONE && !kernels->unbalanced)
        {
            first = parse_test_first_context(buffers->contexts, copies->contexts, count);
        }
        if (first == BUSTER_PARSE_NONE)
        {
            first = parse_test_first_byte(copies->started_typed, copies->typed, count);
        }
        result += parse_test_kernel_differs(parser, pp, name, "K2 from random roles", first);
    }
    memcpy(kernels->roles, copies->roles, count);
    memcpy(kernels->flags, copies->flags, count);
    memcpy(buffers->contexts, copies->contexts, (uint64_t)(count / 64 + 1) * sizeof(ParseStatementContext));
    return result;
}

// The vector path's outputs on the unit `parser` read, as parse_translation_unit's leaves them: parse_vector, from the
// meanings prepared afresh, its fallback's diagnostics apart (`*outcome` is its result). FNV-1a over the kernels'
// verdicts and counts, and on a unit they keep (not `everything`) over every array a later stage reads: K1's depths,
// enclosing openers and blocks' views, K3's kinds, K2's typed states and statement contexts, the roles, flags, node
// depths and parents the fallback leaves, and K6's classes and groups. A unit sent whole to the scalar parser leaves
// those partly unwritten (#528): only its verdicts count. Every field is a count, an id or a position. Returns 0 (and
// a zeroed `*outcome`) if it can't reserve its memory.
static uint64_t parse_test_vector_digest(Parser* parser, Preprocessor* pp, ParseKernelResult* outcome)
{
    const uint32_t count = parser->tokens.count;
    const uint64_t slots = (uint64_t)count + 2 * BUSTER_PARSE_TOKEN_PADDING;
    Arena arena = parse_test_guarded_arena(slots * 1024 + (uint64_t)parser->meanings.capacity + (64ull << 20));
    ParseKernels kernels;
    ParseVectorBuffers buffers;
    bool reserved = arena.capacity != 0 && parse_kernels_reserve(&kernels, &arena, count, parser->meanings.capacity) && parse_vector_buffers_reserve(&buffers, &arena, count);
    ParseDiagnostic* diagnostics = reserved ? BUSTER_ARENA_PUSH_ARRAY(&arena, ParseDiagnostic, slots) : 0;
    reserved = diagnostics != 0 && parse_prepare_meanings(parser, pp->table);
    uint64_t digest = 0;
    *outcome = (ParseKernelResult){ 0 };
    if (reserved)
    {
        const uint64_t mark = parser->scratch.length;
        const ParseInput input = {
            .kinds = parser->tokens.kinds,
            .names = parser->tokens.names,
            .flags = parser->tokens.flags,
            .count = count,
            .language = parser->language,
            .meanings = &parser->meanings,
            .scratch = &parser->scratch,
            .diagnostics = diagnostics,
            .diagnostic_capacity = (uint32_t)slots,
        };
        const ParseKernelResult result = parse_vector(&kernels, &input, parser->predeclared, &buffers);
        arena_pop_to(&parser->scratch, mark);
        *outcome = result;
        const uint64_t verdicts = (uint64_t)result.everything | (uint64_t)kernels.unbalanced << 1 | (uint64_t)kernels.unsupported << 2 | (uint64_t)result.fallback.errors << 3;
        digest = pp_kernel_fold_u64(0xcbf29ce484222325ull, verdicts);
        digest = pp_kernel_fold_u64(digest, result.flagged_tokens);
        digest = pp_kernel_fold_u64(digest, result.fallback.items);
        digest = pp_kernel_fold_u64(digest, result.fallback.tokens);
        if (!result.everything)
        {
            const uint64_t words = (uint64_t)count * sizeof(uint32_t);
            for (uint32_t i = 0; i < count; ++i)
            {
                const uint32_t depth = parse_bracket_depth(&kernels, i);
                digest = pp_kernel_fold(digest, &depth, sizeof(depth));
            }
            digest = pp_kernel_fold(digest, kernels.enclosing, words);
            for (uint32_t block = 0; block < count; block += 64)
            {
                const ParseBracketBlock* view = &kernels.bracket_blocks[block / 64];
                const ParseStatementContext* context = &buffers.contexts[block / 64];
                digest = pp_kernel_fold(digest, view->opener_lanes, sizeof(view->opener_lanes));
                digest = pp_kernel_fold(digest, view->relative_depths, sizeof(view->relative_depths));
                digest = pp_kernel_fold_u64(digest, view->open);
                digest = pp_kernel_fold_u64(digest, context->blocks);
                digest = pp_kernel_fold_u64(digest, context->ifs);
                digest = pp_kernel_fold_u64(digest, context->whiles);
            }
            digest = pp_kernel_fold(digest, kernels.vkinds, count);
            digest = pp_kernel_fold(digest, buffers.typed, count);
            digest = pp_kernel_fold(digest, kernels.roles, count);
            digest = pp_kernel_fold(digest, kernels.flags, count);
            digest = pp_kernel_fold(digest, kernels.node_depths, words);
            digest = pp_kernel_fold(digest, kernels.parents, words);
            digest = pp_kernel_fold(digest, kernels.check_classes, count);
            digest = pp_kernel_fold(digest, kernels.check_groups, count);
        }
    }
    parse_test_release_guarded(&arena);
    return digest;
}

// The vector kernels' own checks on the unit `parser` read (its tokens), in the pipeline's order, each from the kernels'
// outputs before it, as parse_vector runs them: K2 from other starts (parse_test_check_role_starts); K4 with windows of
// 1, 3 and 8 lanes (whose stacks go through memory) and through its deep fallback, against the stack's top in
// registers; K5 against its fallback (parse_test_check_statements); and K6 with every second or third block through
// its block fallback, against every block in AVX-512. Then the vector path's outputs into the unit's digest
// (parse_test_vector_digest). Returns the number of differences.
static uint32_t parse_test_deep_bracket_clamps(void)
{
    const uint32_t count = 130;
    uint8_t kinds[192];
    uint32_t enclosing[192];
    uint32_t stack[BUSTER_PARSE_DEPTH_PADDING + 192];
    ParseBracketBlock blocks[4];
    memset(kinds, PARSE_KIND_END, sizeof(kinds));
    memset(stack, 0xff, sizeof(stack));
    // An unmatched closer in the preceding shallow packet can leave an opener in the padding.
    kinds[43] = PARSE_KIND_R_PAREN;
    memset(kinds + 44, PARSE_KIND_L_PAREN, 20);
    memset(kinds + 64, PARSE_KIND_R_PAREN, 22);
    memset(kinds + 86, PARSE_KIND_L_PAREN, 3);
    kinds[89] = PARSE_KIND_R_PAREN;
    kinds[91] = PARSE_KIND_R_PAREN;
    kinds[128] = PARSE_KIND_R_PAREN;
    parse_tables_initialize();
    const bool balanced = parse_brackets_avx512(kinds, parse_kind_deltas, count, enclosing, stack + BUSTER_PARSE_DEPTH_PADDING, blocks);
    bool matches = !balanced && blocks[1].base_depth == 19 && blocks[1].clamps == (UINT64_C(7) << 19) &&
                   blocks[1].open == (UINT64_C(1) << 22) && blocks[2].base_depth == 1 && blocks[2].clamps == 0;
    for (uint32_t i = 64; i < 83; i += 1)
    {
        matches &= enclosing[i] == 127 - i;
    }
    static const uint32_t restart[] = { BUSTER_PARSE_NONE, BUSTER_PARSE_NONE, BUSTER_PARSE_NONE, BUSTER_PARSE_NONE, 86, 87, 88, 87, 87 };
    matches &= memcmp(enclosing + 83, restart, sizeof(restart)) == 0;
    for (uint32_t i = 92; i <= 128; i += 1)
    {
        matches &= enclosing[i] == 86;
    }
    // The final packet takes the existing shallow lookup, which reads the opener left in the padding.
    matches &= enclosing[129] == 44;
    if (!matches)
    {
        parse_test_report("K1 deep bracket enclosure or unmatched-closer recovery differs\n");
    }
    return !matches;
}

static uint32_t parse_test_check_kernels(Parser* parser, Preprocessor* pp, const char* name, ParseTestKernelTally* tally)
{
    uint32_t result = 0;
    const uint32_t count = parser->tokens.count;
    const uint8_t* kinds = parser->tokens.kinds;
    const uint32_t* names = parser->tokens.names;
    const uint64_t slots = (uint64_t)count + 2 * BUSTER_PARSE_TOKEN_PADDING;
    const uint64_t words = (uint64_t)count * sizeof(uint32_t);
    Arena arena = parse_test_guarded_arena(slots * 1024 + (uint64_t)parser->meanings.capacity + (64ull << 20));
    ParseKernels kernels_storage;
    ParseKernels* kernels = &kernels_storage;
    ParseVectorBuffers buffers;
    ParseTestCopies copies = { 0 };
    bool reserved = arena.capacity != 0 && parse_kernels_reserve(kernels, &arena, count, parser->meanings.capacity) && parse_vector_buffers_reserve(&buffers, &arena, count);
    if (reserved)
    {
        copies = (ParseTestCopies){
            .classified_flags = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots),
            .roles = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots),
            .flags = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots),
            .typed = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots),
            .started_typed = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots),
            .random_roles = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots),
            .contexts = BUSTER_ARENA_PUSH_ARRAY(&arena, ParseStatementContext, slots / 64 + 2),
            .parents = BUSTER_ARENA_PUSH_ARRAY(&arena, uint32_t, slots),
            .statements = BUSTER_ARENA_PUSH_ARRAY(&arena, ParseStatement, slots),
            .check_input = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots),
            .check_flags = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots),
            .check_classes = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots),
        };
        reserved = copies.classified_flags != 0 && copies.roles != 0 && copies.flags != 0 && copies.typed != 0 && copies.started_typed != 0 && copies.random_roles != 0 &&
                   copies.contexts != 0 && copies.parents != 0 && copies.statements != 0 && copies.check_input != 0 && copies.check_flags != 0 && copies.check_classes != 0;
    }
    if (!reserved)
    {
        parse_test_report("%s: can't reserve the kernel checks' memory\n", name);
        result += 1;
    }
    else
    {
        tally->units += 1;
        kernels->unbalanced = false;
        kernels->unsupported = false;
        parse_kernels_predeclared(kernels, parser->predeclared, true);
        // K1 on ( [ {, and K3: the typedef pass, then the classification.
        kernels->unbalanced = !parse_brackets_avx512(kinds, parse_kind_deltas, count, kernels->enclosing, buffers.open_stack, kernels->bracket_blocks);
        if (!kernels->unbalanced)
        {
            // K1's compressed carry must give each token its scalar absolute depth, including
            // deep groups across block boundaries. Its live rows are the input to K2 and K3.
            int32_t depth = 0;
            for (uint32_t token = 0; token < count; token += 1)
            {
                if (parse_bracket_depth(kernels, token) != (uint32_t)depth)
                {
                    parse_test_report("%s: K1 depth at token %u differs from the scalar prefix\n", name, token);
                    result += 1;
                    break;
                }
                depth += parse_kind_deltas[kinds[token]];
            }
            parse_typedefs(kernels, kinds, names, count);
        }
        parse_classify_mask_avx512(kernels, kinds, names, count);
        memcpy(copies.classified_flags, kernels->flags, count);
        // K2 from the kinds' guesses, then from other starts.
        parse_roles_avx512(kernels, count, copies.typed, &buffers.groups, buffers.contexts, buffers.rounds);
        memcpy(copies.roles, kernels->roles, count);
        memcpy(copies.flags, kernels->flags, count);
        memcpy(copies.contexts, buffers.contexts, (uint64_t)(count / 64 + 1) * sizeof(ParseStatementContext));
        // A unit whose brackets don't balance goes whole to the scalar parser: K1 leaves its arrays partly unwritten
        // (#528), and the vector path keeps nothing of the kernels after it.
        const bool balanced = !kernels->unbalanced;
        if (balanced)
        {
            result += parse_test_check_role_starts(parser, pp, name, kernels, &buffers, &copies, count);
        }
        // K1's second part and the roles after colons.
        parse_secondary_avx512(kernels, count, buffers.secondary);
        parse_after_colons_avx512(kernels, count);
        // K4 as the vector path runs it, then with windows of fewer lanes and through its deep fallback.
        parse_parents_vector(kernels, count, &buffers);
        const bool deep = !kernels->unbalanced && parse_deepest(kernels, count) > BUSTER_PARSE_MAX_VECTOR_DEPTH;
        if (!kernels->unbalanced && kernels->deep_node_depths != deep)
        {
            parse_test_report("%s: K1's depth bound disagrees with the full node-depth column\n", name);
            result += 1;
        }
        tally->deep_units += deep;
        if (!kernels->unbalanced && !deep)
        {
            static const uint32_t reaches[] = { BUSTER_PARSE_TOP_LANES, 1, 3, 8 };
            for (uint32_t r = 0; r < sizeof(reaches) / sizeof(reaches[0]); r += 1)
            {
                uint64_t wide = 0;
                if (reaches[r] == BUSTER_PARSE_TOP_LANES)
                {
                    parse_top_parents8_avx512(kernels->roles, kernels->node_depths, count, buffers.lefts, buffers.left_keys, buffers.works, copies.parents, &buffers.slots,
                                              &wide);
                    tally->wide_blocks += wide;
                }
                else
                {
                    parse_top_parents8_reach(kernels->roles, kernels->node_depths, count, buffers.lefts, buffers.left_keys, buffers.works, copies.parents, &buffers.slots,
                                             reaches[r], &wide);
                }
                const uint32_t first = parse_test_first_word(kernels->parents, copies.parents, count);
                if (first != BUSTER_PARSE_NONE)
                {
                    parse_test_report("%s: K4 with a window of %u lanes differs at token %u: %d, and %d with the stack's top in registers\n", name, reaches[r], first,
                                      (int)copies.parents[first], (int)kernels->parents[first]);
                    parse_test_print_context(parser, pp, first);
                    result += 1;
                }
            }
            memcpy(copies.parents, kernels->parents, words);
            parse_parents_scalar(kernels, count);
            const uint32_t first = parse_test_first_word(kernels->parents, copies.parents, count);
            if (first != BUSTER_PARSE_NONE)
            {
                parse_test_report("%s: K4's deep fallback differs at token %u: %d, and %d in AVX-512\n", name, first, (int)kernels->parents[first], (int)copies.parents[first]);
                parse_test_print_context(parser, pp, first);
                result += 1;
            }
            memcpy(kernels->parents, copies.parents, words);
        }
        // K5, from K4's parents.
        bool settled = false;
        if (!kernels->unbalanced)
        {
            result += parse_test_check_statements(parser, pp, name, kernels, &buffers, &copies, count, tally, &settled);
        }
        // K6 as the vector path runs it, every block in AVX-512, then with every second or third block through its
        // block fallback: the same flags and classes. Only on a unit the kernels keep: on another, the kernels before
        // K6 leave some of what it reads unwritten (#528), and the vector path doesn't run it.
        const bool everything = kernels->unbalanced || kernels->unsupported || !settled;
        memcpy(copies.check_input, kernels->flags, count);
        // Compare the ordinary K4 key path with a complete full-depth K6 pass and then with the forced block fallbacks.
        const ParseBlockWork* depth_work = kernels->depth_work;
        static const uint32_t periods[] = { 0, 0, 2, 3 };
        for (uint32_t p = 0; !everything && p < sizeof(periods) / sizeof(periods[0]); p += 1)
        {
            memcpy(kernels->flags, copies.check_input, count);
            uint64_t blocks = 0;
            kernels->depth_work = p == 1 ? NULL : depth_work;
            parse_check_avx512_period(kernels, names, parser->tokens.flags, count, copies.typed, &blocks, periods[p]);
            kernels->depth_work = depth_work;
            uint32_t first = BUSTER_PARSE_NONE;
            if (p == 0)
            {
                tally->check_twins += blocks;
                memcpy(copies.check_flags, kernels->flags, count);
                memcpy(copies.check_classes, kernels->check_classes, count);
            }
            else
            {
                first = parse_test_first_byte(copies.check_flags, kernels->flags, count);
                first = first != BUSTER_PARSE_NONE ? first : parse_test_first_byte(copies.check_classes, kernels->check_classes, count);
            }
            if (first != BUSTER_PARSE_NONE)
            {
                parse_test_report("%s: K6 (every %u blocks through the block fallback) differs at token %u: flag %u class %s, and in AVX-512 flag %u class %s\n", name,
                                  periods[p], first, kernels->flags[first], parse_class_names[kernels->check_classes[first]], copies.check_flags[first],
                                  parse_class_names[copies.check_classes[first]]);
                parse_test_print_context(parser, pp, first);
                result += 1;
            }
        }
        parse_typedefs_clear(kernels);
        parse_kernels_predeclared(kernels, parser->predeclared, false);
    }
    parse_test_release_guarded(&arena);
    if (reserved)
    {
        // The vector path's outputs, into the unit's digest (the batches' recorded ones).
        ParseKernelResult vector = { 0 };
        tally->digest += parse_test_vector_digest(parser, pp, &vector);
        tally->fallback_items += vector.fallback.items;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The paths on one file

// Whether two parsers read the same tokens from one unit (a full parse and a tree-only one): kinds,
// names, sources, flags and pragmas. Returns the first token that differs, or BUSTER_PARSE_NONE.
static uint32_t parse_test_compare_tokens(const ParseTokens* a, const ParseTokens* b)
{
    uint32_t result = a->count != b->count || a->pragma_count != b->pragma_count ? 0 : BUSTER_PARSE_NONE;
    for (uint32_t i = 0; i < a->count && result == BUSTER_PARSE_NONE; i += 1)
    {
        const bool same = a->kinds[i] == b->kinds[i] && a->names[i] == b->names[i] && parse_source_index(a, i) == parse_source_index(b, i) && a->flags[i] == b->flags[i];
        result = same ? BUSTER_PARSE_NONE : i;
    }
    for (uint32_t i = 0; i < a->pragma_count && result == BUSTER_PARSE_NONE; i += 1)
    {
        const bool same = a->pragma_sources[i] == b->pragma_sources[i] && a->pragma_positions[i] == b->pragma_positions[i];
        result = same ? BUSTER_PARSE_NONE : a->pragma_positions[i];
    }
    return result;
}

// Omitting the later stages' traversal must preserve every parser token, tree and diagnostic. The ordinary runs
// above still build and independently check both traversal columns; this run also proves their arenas stay absent.
// `tree` has `full`'s options with tree_only, and may have parsed other units before (ParseTestUnits).
// (A second parser that isn't tree-only, as one by tiles that derives the columns a tile at a time, must give the full
// parser's columns too, their sentinel among them.)
static uint32_t parse_test_tree_only(const Parser* full, Parser* tree, Preprocessor* pp, const char* path, const char* what)
{
    const bool columns = !tree->options.tree_only;
    bool same = tree->options.sizes == full->options.sizes;
    if (same)
    {
        const bool parsed = parse_translation_unit(tree, pp);
        same = parsed == (full->errors == 0) && tree->errors == full->errors && tree->fatal == full->fatal &&
               tree->recovered_parameter_types == full->recovered_parameter_types &&
               tree->diagnostic_count == full->diagnostic_count && parse_test_compare_tokens(&tree->tokens, &full->tokens) == BUSTER_PARSE_NONE;
        if (!columns)
        {
            same = same && tree->postorder == 0 && tree->sizes == 0 && tree->positions == 0 && tree->ends == 0 && tree->first_children == 0 && tree->next_siblings == 0;
            for (uint32_t column = 11; column < BUSTER_ARRAY_LENGTH(tree->columns); column += 1)
            {
                same &= tree->columns[column].base == 0;
            }
        }
        else if (same && parsed)
        {
            const uint64_t count = full->tokens.count;
            same = tree->postorder != 0 && tree->sizes != 0 && full->postorder != 0 && full->sizes != 0 &&
                   memcmp(tree->postorder, full->postorder, count * sizeof(uint32_t)) == 0 && memcmp(tree->sizes, full->sizes, count * sizeof(uint32_t)) == 0 &&
                   memcmp(tree->positions, full->positions, (count + 1) * sizeof(uint32_t)) == 0 && memcmp(tree->ends, full->ends, (count + 1) * sizeof(uint32_t)) == 0 &&
                   memcmp(tree->first_children, full->first_children, (count + 1) * sizeof(uint32_t)) == 0 &&
                   memcmp(tree->next_siblings, full->next_siblings, (count + 1) * sizeof(uint32_t)) == 0;
        }
        else if (same)
        {
            same = tree->postorder == 0 && tree->sizes == 0 && tree->positions == 0 && tree->ends == 0 && tree->first_children == 0 && tree->next_siblings == 0;
        }
        for (uint32_t d = 0; same && d < full->diagnostic_count; d += 1)
        {
            const ParseDiagnostic* a = &full->diagnostics[d];
            const ParseDiagnostic* b = &tree->diagnostics[d];
            same = a->token == b->token && a->argument == b->argument && a->message == b->message && a->place == b->place && a->error == b->error &&
                   a->note == b->note && a->resumed == b->resumed && a->parameter_type == b->parameter_type && a->resume_delete == b->resume_delete &&
                   a->resume_end == b->resume_end && a->resume_begin == b->resume_begin && a->resume_colon == b->resume_colon;
        }
        if (same && parsed)
        {
            const uint64_t count = full->tokens.count;
            same = memcmp(tree->tree.roles, full->tree.roles, count) == 0 && memcmp(tree->tree.parents, full->tree.parents, count * sizeof(uint32_t)) == 0 &&
                   memcmp(tree->tree.depths, full->tree.depths, count * sizeof(uint32_t)) == 0;
            // The names' meanings each parse leaves (a parse by tiles gives the unit's, #2536).
            same = same && tree->meanings.capacity == full->meanings.capacity &&
                   memcmp(tree->meanings.meanings, full->meanings.meanings, full->meanings.capacity) == 0;
        }
    }
    if (!same)
    {
        parse_test_report("%s: %s differs from the full parser\n", path, what);
    }
    return same ? 0 : 1;
}

// ---------------------------------------------------------------------------------------------------------------------
// The handoff (#335)

// A column of `bytes` bytes ending exactly at a PROT_NONE page, so that a read or write past its last element faults; a
// column of none points at the page itself. parse_test_handoff_release unmaps it.
static uint8_t* parse_test_handoff_column(uint64_t bytes)
{
    const uint64_t page = 4096;
    const uint64_t room = (bytes + page - 1) & ~(page - 1);
    uint8_t* mapping = mmap(0, room + page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    uint8_t* result = 0;
    if (mapping != MAP_FAILED)
    {
        if (room == 0 || mprotect(mapping, room, PROT_READ | PROT_WRITE) == 0)
        {
            result = mapping + room - bytes;
        }
        else
        {
            munmap(mapping, room + page);
        }
    }
    return result;
}

static void parse_test_handoff_release(uint8_t* column, uint64_t bytes)
{
    const uint64_t page = 4096;
    const uint64_t room = (bytes + page - 1) & ~(page - 1);
    if (column != 0)
    {
        munmap(column + bytes - room, room + page);
    }
}

// An output stream's tokens, from `state`: identifiers whose ids are keywords' (below the table), other predefined
// names', and names past them, other tokens, `::`, a '#' inside a line, pragmas ('#' starting a line, its tokens and
// PRAGMA_END) and a '#' that starts a line with no PRAGMA_END before the next line, as a macro may make. `forced`
// puts a special token (by `special`) at token `at`, unless at is past the count.
static void parse_test_handoff_stream(PPTokens* output, uint32_t count, uint64_t* state, uint32_t at, uint32_t special)
{
    const uint8_t others[] = { C_TOKEN_L_PAREN, C_TOKEN_R_PAREN, C_TOKEN_SEMI, C_TOKEN_COMMA, C_TOKEN_COLON, C_TOKEN_NUMERIC_CONSTANT, C_TOKEN_STRING_LITERAL };
    uint32_t i = 0;
    while (i < count)
    {
        const uint64_t r = parse_test_random(state);
        const uint32_t pick = i == at ? 20 + special : (uint32_t)(r % 24);
        uint8_t kind = C_TOKEN_RAW_IDENTIFIER;
        uint32_t value = 0;
        uint8_t flags = (uint8_t)((r >> 8) % 4 == 0 ? BUSTER_PP_START_OF_LINE : 0) | (uint8_t)((r >> 10) % 2 == 0 ? BUSTER_PP_SPACE : 0);
        // PP-only name flags must be cleared at the handoff, where their bits become private recovery markers.
        flags |= (uint8_t)((r >> 11) % 2 == 0 ? BUSTER_PP_NAME_SPACE : 0) | (uint8_t)((r >> 12) % 2 == 0 ? BUSTER_PP_NAME_LINE : 0);
        uint32_t length = 1;
        if (pick < 8)
        {
            value = 1 + (uint32_t)((r >> 16) % (BUSTER_PP_KEYWORD_TABLE + 8));
        }
        else if (pick < 11)
        {
            value = BUSTER_PP_KEYWORD_TABLE + (uint32_t)((r >> 16) % 100000);
        }
        else if (pick < 19)
        {
            kind = others[(r >> 16) % sizeof(others)];
        }
        else if (pick == 19 || pick == 20)
        {
            kind = C_TOKEN_COLONCOLON;
        }
        else if (pick == 21)
        {
            kind = C_TOKEN_HASH;
            flags &= (uint8_t)~BUSTER_PP_START_OF_LINE;
        }
        else
        {
            // A pragma, or a '#' starting a line with none, of up to 70 tokens (past a block), some identifiers.
            kind = C_TOKEN_HASH;
            flags |= BUSTER_PP_START_OF_LINE;
            length = 1 + (uint32_t)((r >> 16) % 70);
        }
        // A group ends before the forced token.
        length = at > i && at < i + length ? at - i : length;
        output->kinds[i] = kind;
        output->values[i] = value;
        output->flags[i] = flags;
        const bool pragma = pick == 22 || (pick == 23 && (r >> 40) % 2 == 0);
        uint32_t j = 1;
        while (j < length && i + j < count)
        {
            const uint64_t t = parse_test_random(state);
            const bool last = j + 1 == length || i + j + 1 == count;
            output->kinds[i + j] = last && pragma ? BUSTER_PP_KIND_PRAGMA_END : t % 3 == 0 ? C_TOKEN_COMMA : C_TOKEN_RAW_IDENTIFIER;
            output->values[i + j] = output->kinds[i + j] == C_TOKEN_RAW_IDENTIFIER ? 1 + (uint32_t)((t >> 8) % (BUSTER_PP_KEYWORD_TABLE + 8)) : 0;
            // A pragma's tokens never start a line; a '#' without PRAGMA_END ends where a token does.
            output->flags[i + j] = !pragma && last ? BUSTER_PP_START_OF_LINE : (uint8_t)((t >> 20) % 2 == 0 ? BUSTER_PP_SPACE : 0);
            output->flags[i + j] |= (uint8_t)((t >> 21) % 2 == 0 ? BUSTER_PP_NAME_SPACE : 0) | (uint8_t)((t >> 22) % 2 == 0 ? BUSTER_PP_NAME_LINE : 0);
            j += 1;
        }
        i += j;
    }
    output->count = count;
}

// The handoff's oracle: the output as the keyword pass and the conversion must leave it and give it to the parser,
// from C's rules for the language mode (c_name_is_keyword, not the preprocessor's table), the pragma's shape, and
// parse_kind_table and parse_keyword_kinds for the kinds. Writes the resolved kinds to `resolved` and the parser's
// tokens to `tokens` (unpadded).
static void parse_test_handoff_oracle(const PPTokens* output, CLanguage language, uint8_t* resolved, ParseTokens* tokens)
{
    for (uint32_t i = 0; i < output->count; i += 1)
    {
        const uint32_t id = output->values[i];
        const bool keyword = output->kinds[i] == C_TOKEN_RAW_IDENTIFIER && id != 0 && id < BUSTER_PP_KEYWORD_TABLE && id < C_NAME_COUNT && c_name_is_keyword(id, language);
        resolved[i] = keyword ? (uint8_t)(BUSTER_PP_KIND_KEYWORD + id - 1) : output->kinds[i];
    }
    uint32_t w = 0;
    tokens->pragma_count = 0;
    uint32_t i = 0;
    while (i < output->count)
    {
        const uint8_t kind = resolved[i];
        uint32_t end = i + 1;
        bool pragma = false;
        if (kind == C_TOKEN_HASH && (output->flags[i] & BUSTER_PP_START_OF_LINE) != 0)
        {
            while (end < output->count && resolved[end] != BUSTER_PP_KIND_PRAGMA_END && (output->flags[end] & BUSTER_PP_START_OF_LINE) == 0)
            {
                end += 1;
            }
            pragma = end < output->count && resolved[end] == BUSTER_PP_KIND_PRAGMA_END;
        }
        if (pragma)
        {
            tokens->pragma_sources[tokens->pragma_count] = i;
            tokens->pragma_positions[tokens->pragma_count] = w;
            tokens->pragma_count += 1;
            i = end + 1;
        }
        else
        {
            uint8_t parse_kind = parse_kind_table[kind];
            const bool is_keyword = kind >= BUSTER_PP_KIND_KEYWORD && kind < BUSTER_PP_KIND_PRAGMA_END;
            if (is_keyword)
            {
                parse_kind = PARSE_KIND_UNKNOWN;
                for (uint32_t k = 0; k < sizeof(parse_keyword_kinds) / sizeof(parse_keyword_kinds[0]); k += 1)
                {
                    parse_kind = parse_keyword_kinds[k].name == output->values[i] ? parse_keyword_kinds[k].kind : parse_kind;
                }
            }
            tokens->kinds[w] = kind == C_TOKEN_COLONCOLON ? PARSE_KIND_COLON : parse_kind;
            tokens->names[w] = kind == C_TOKEN_RAW_IDENTIFIER || is_keyword ? output->values[i] : 0;
            tokens->sources[w] = i;
            tokens->flags[w] = output->flags[i] & BUSTER_PARSE_PP_FLAGS;
            w += 1;
            if (kind == C_TOKEN_COLONCOLON)
            {
                tokens->kinds[w] = PARSE_KIND_COLON;
                tokens->names[w] = 0;
                tokens->sources[w] = i;
                tokens->flags[w] = BUSTER_PARSE_COLONCOLON_SECOND;
                w += 1;
            }
            i += 1;
        }
    }
    tokens->count = w;
}

// Whether the conversion's tokens are the oracle's, the padding around them PARSE_KIND_END and zeros.
static bool parse_test_handoff_same(const ParseTokens* got, const ParseTokens* expected)
{
    bool same = parse_test_compare_tokens(got, expected) == BUSTER_PARSE_NONE;
    for (uint32_t p = 0; same && p < BUSTER_PARSE_TOKEN_PADDING; p += 1)
    {
        const int64_t before = -1 - (int64_t)p;
        const uint64_t after = (uint64_t)got->count + p;
        same = got->kinds[before] == PARSE_KIND_END && got->kinds[after] == PARSE_KIND_END && got->names[before] == 0 && got->names[after] == 0 &&
               parse_source_index(got, before) == 0 && parse_source_index(got, after) == 0 && got->flags[before] == 0 && got->flags[after] == 0;
    }
    return same;
}

// The handoff on generated output streams: every count from 0 to 200 and some to 5,000, with a special token ('#'
// inside a line, a pragma's '#', a '#' with no PRAGMA_END, or `::`) forced at each of the blocks' edges (0, 62 to 66,
// 126 to 130, 190 to 194), each stream's columns ending at a PROT_NONE page. The keyword pass and the conversion start
// from the stream as the preprocessor left it, and must give the oracle's resolved kinds and parser tokens, with the
// padding; a read or a write past an input column faults.
static uint32_t parse_test_check_handoff(CLanguage language, uint64_t seed)
{
    uint32_t failures = 0;
    uint64_t cases = 0;
    static Preprocessor pp;
    static Parser parser;
    memset(&pp, 0, sizeof(pp));
    for (uint32_t id = 0; id < BUSTER_PP_KEYWORD_TABLE; id += 1)
    {
        pp.keyword_kinds[id] = id < C_NAME_COUNT && c_name_is_keyword(id, language) ? (uint8_t)(BUSTER_PP_KIND_KEYWORD + id - 1) : C_TOKEN_RAW_IDENTIFIER;
    }
    const ParseOptions options = { 0 };
    const uint32_t edges[] = { 0, 62, 63, 64, 65, 66, 126, 127, 128, 129, 130, 190, 191, 192, 193, 194, BUSTER_PARSE_NONE };
    uint64_t state = seed ^ 0x335335335ull;
    const bool ready = parse_initialize(&parser, &options, language);
    failures += !ready;
    for (uint32_t count = 0; ready && count <= 5000 && failures < 8; count += count < 200 ? 1 : 397)
    {
        const uint64_t capacity = 2 * (uint64_t)count + 64;
        uint8_t* kinds = parse_test_handoff_column(count);
        uint8_t* flags = parse_test_handoff_column(count);
        uint8_t* values = parse_test_handoff_column((uint64_t)count * 4);
        uint8_t* resolved = malloc((uint64_t)count + 1);
        ParseTokens expected = {
            .kinds = malloc(capacity),
            .names = malloc(capacity * 4),
            .sources = malloc(capacity * 4),
            .flags = malloc(capacity),
            .pragma_sources = malloc(((uint64_t)count + 1) * 4),
            .pragma_positions = malloc(((uint64_t)count + 1) * 4),
        };
        ParseTokens got = {
            .kinds = parse_column(&parser, 0, capacity, 1),
            .names = parse_column(&parser, 1, capacity, 4),
            .sources = parse_column(&parser, 2, capacity, 4),
            .pragma_sources = parse_column(&parser, 3, (uint64_t)count + 1, 4),
            .pragma_positions = parse_column(&parser, 4, (uint64_t)count + 1, 4),
            .flags = parse_column(&parser, 10, capacity, 1),
            .capacity = (uint32_t)capacity,
        };
        const bool allocated = kinds != 0 && flags != 0 && values != 0 && resolved != 0 && expected.kinds != 0 && expected.names != 0 && expected.sources != 0 &&
                               expected.flags != 0 && expected.pragma_sources != 0 && expected.pragma_positions != 0 && got.kinds != 0 && got.names != 0 && got.sources != 0 &&
                               got.pragma_sources != 0 && got.pragma_positions != 0 && got.flags != 0;
        failures += !allocated;
        for (uint32_t e = 0; allocated && e < sizeof(edges) / sizeof(edges[0]) && failures < 8; e += 1)
        {
            for (uint32_t special = 0; special < (edges[e] == BUSTER_PARSE_NONE ? 1u : 4u); special += 1)
            {
                pp.output = (PPTokens){ .kinds = kinds, .flags = flags, .values = (uint32_t*)values, .count = count, .capacity = count };
                parse_test_handoff_stream(&pp.output, count, &state, edges[e], special);
                parse_test_handoff_oracle(&pp.output, language, resolved, &expected);
                const uint64_t padded = capacity + 2 * BUSTER_PARSE_TOKEN_PADDING;
                memset(got.kinds - BUSTER_PARSE_TOKEN_PADDING, 0x5a, padded);
                memset(got.names - BUSTER_PARSE_TOKEN_PADDING, 0x5a, padded * sizeof(*got.names));
                memset(got.sources - BUSTER_PARSE_TOKEN_PADDING, 0x5a, padded * sizeof(*got.sources));
                memset(got.flags - BUSTER_PARSE_TOKEN_PADDING, 0x5a, padded);
                memset(got.pragma_sources, 0x5a, ((uint64_t)count + 1) * sizeof(*got.pragma_sources));
                memset(got.pragma_positions, 0x5a, ((uint64_t)count + 1) * sizeof(*got.pragma_positions));
                pp_resolve_keywords_range(&pp, 0, pp.output.count);
                parse_tokens_from_output(&pp.output, &got);
                const uint32_t kind = parse_test_first_byte(kinds, resolved, count);
                bool straight = true;
                for (uint32_t t = 0; t < count && straight; t += 1)
                {
                    straight = kinds[t] != C_TOKEN_HASH && kinds[t] != C_TOKEN_COLONCOLON && kinds[t] != BUSTER_PP_KIND_PRAGMA_END;
                }
                bool sources = straight == got.identity_sources;
                if (got.identity_sources)
                {
                    // The handoff must leave the initialized backing poison intact for every implicit row.
                    for (uint32_t t = 0; t < got.count && sources; t += 1)
                    {
                        sources = got.sources[t] == UINT32_C(0x5a5a5a5a) && expected.sources[t] == t;
                    }
                    for (uint32_t t = 0; t < got.count + 16 && sources; t += 16)
                    {
                        const __mmask16 lanes = 0xc56b;
                        int32_t offsets[16];
                        uint32_t gathered[16];
                        uint32_t vector[16];
                        for (uint32_t l = 0; l < 16; l += 1)
                        {
                            offsets[l] = (int32_t)t + (int32_t)l - 1;
                            const bool live = ((lanes >> l) & 1u) != 0;
                            gathered[l] = live && (uint32_t)offsets[l] < got.count ? expected.sources[offsets[l]] : 0;
                            vector[l] = live && t + l < got.count ? expected.sources[t + l] : 0;
                        }
                        const __m512i got_gather = parse_source_gather(&got, _mm512_loadu_si512(offsets), lanes);
                        const __m512i got_vector = parse_source_vector(&got, t, lanes);
                        sources = _mm512_cmpeq_epi32_mask(got_gather, _mm512_loadu_si512(gathered)) == UINT16_MAX &&
                                  _mm512_cmpeq_epi32_mask(got_vector, _mm512_loadu_si512(vector)) == UINT16_MAX;
                    }
                }
                if (kind != BUSTER_PARSE_NONE || !sources || !parse_test_handoff_same(&got, &expected))
                {
                    parse_test_report("handoff: the keyword pass and the conversion differ from the oracle on %u tokens (special %u at %u), first resolved kind at %u\n", count,
                                      special, edges[e], kind);
                    failures += 1;
                }
                cases += 1;
            }
        }
        parse_test_handoff_release(kinds, count);
        parse_test_handoff_release(flags, count);
        parse_test_handoff_release(values, (uint64_t)count * 4);
        free(resolved);
        free(expected.kinds);
        free(expected.names);
        free(expected.sources);
        free(expected.flags);
        free(expected.pragma_sources);
        free(expected.pragma_positions);
    }
    parse_release(&parser);
    memset(&pp, 0, sizeof(pp));
    printf("handoff: %llu streams against the oracle, %u failures\n", (unsigned long long)cases, failures);
    return failures;
}

// What the units of one check share, one unit after another (#2078): the intern table, reset to its predefined names
// before each unit (intern_reset, after which each name gets the id it gets in a fresh table), and the parsers, which
// parse unit after unit in the scratch the units before left, as a lane's do, and as fresh ones would
// (parse_test_reused_scratch and parse_test_borrowed_scratch check that): the parser, and again tree-only. Each unit
// still gets a preprocessor of its own. Setting up a fresh table and the
// fresh parsers for each unit, then releasing them, took most of the alignments' time: their pages faulted in again and
// were unmapped again for each of the 34,624 units. parse_test_units_release releases them.
typedef struct ParseTestUnits ParseTestUnits;
struct ParseTestUnits
{
    InternTable table;
    // The parser, then the same tree-only, and by tiles (#2536, ParseOptions.tile_tokens): tree-only by tiles of a token,
    // which makes every top-level declaration a tile, and with the tree's columns by tiles of 64.
    Parser parsers[4];
    // The thread's pool (arena_pool) while a unit runs, as a units lane's is: the arenas the unit's preprocessor and
    // the parsers' columns release go to it, emptied, for the next unit's, rather than being unmapped and mapped again.
    ArenaPool pool;
    CLanguage language;
    bool table_ready;
    bool parsers_ready;
};

static void parse_test_units_release(ParseTestUnits* units)
{
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(units->parsers); i += 1)
    {
        parse_release(&units->parsers[i]);
    }
    if (units->table_ready)
    {
        intern_release(&units->table);
    }
    arena_pool_release(&units->pool);
    *units = (ParseTestUnits){ 0 };
}

// A parser's scratch back to a fresh one's: empty, and every byte a parse pushed zero again. A few pages, as a generated
// unit's (55 KB at the median), are cleared in place; more, as a file's (up to 480 MB of main.c's), go back to the kernel
// from the scratch's first page boundary, as a fresh parser's mapping would: a clear touches every pushed page, written or not,
// where the kernel frees only those a parse wrote. Then the peak goes back to 0, as no byte past it differs from a fresh
// arena's, so that the next unit's clearing reaches only as far as that unit pushed.
static void parse_test_units_clear(Arena* scratch)
{
    const uint64_t page = BUSTER_ARENA_PAGE_BYTES;
    const uint64_t pushed = scratch->peak > scratch->length ? scratch->peak : scratch->length;
    const uintptr_t base = (uintptr_t)scratch->base;
    const uintptr_t first = (base + page - 1) & ~(uintptr_t)(page - 1);
    const uintptr_t end = (base + pushed + page - 1) & ~(uintptr_t)(page - 1);
    const bool large = scratch->base != 0 && pushed > (1ull << 20) && end > first;
    const bool given = large && madvise((void*)first, end - first, MADV_DONTNEED) == 0;
    if (scratch->base != 0)
    {
        memset(scratch->base, 0, given ? first - base : pushed);
    }
    scratch->length = 0;
    scratch->peak = 0;
}

// The table, as a fresh one, and the parsers for `language`. Returns false if either can't be had.
static bool parse_test_units_prepare(ParseTestUnits* units, CLanguage language)
{
    const bool table = units->table_ready ? intern_reset(&units->table) : intern_initialize(&units->table);
    units->table_ready = units->table_ready || table;
    const bool same_language = units->language.standard == language.standard && units->language.gnu == language.gnu &&
                               units->language.gnu_keywords == language.gnu_keywords && units->language.digraphs == language.digraphs;
    if (!units->parsers_ready || !same_language)
    {
        // The parse also derives the subtree sizes, which parse_test_postorders checks.
        const ParseOptions options[4] = {
            { .sizes = true },
            { .sizes = true, .tree_only = true },
            { .sizes = true, .tree_only = true, .tile_tokens = 1 },
            { .sizes = true, .tile_tokens = 64 },
        };
        bool parsers = true;
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(units->parsers); i += 1)
        {
            parse_release(&units->parsers[i]);
            const bool initialized = parse_initialize(&units->parsers[i], &options[i], language);
            parsers &= initialized;
        }
        units->parsers_ready = parsers;
        units->language = language;
    }
    return table && units->parsers_ready;
}

// One unit: preprocessed once, then parsed, full and tree-only, which must give the same tokens, outcome and tree; on a
// valid unit the tree's invariants and postorders; then the kernels' own checks, and the vector path's digests into the
// tally. The unit is the file at `path`, or with `source` the `length` bytes there under that name. *outcome gets the
// parse's outcome. Returns the number of failures.
static uint32_t parse_test_check_unit(ParseTestUnits* units, const char* path, const char* source, size_t length, const PPOptions* options, ParseTestOutcome* outcome,
                                      ParseTestKernelTally* tally)
{
    uint32_t failures = 0;
    static Preprocessor pp;
    *outcome = (ParseTestOutcome){ 0 };
    ArenaPool* const pool = arena_pool;
    arena_pool = &units->pool;
    if (length <= UINT32_MAX && parse_test_units_prepare(units, options->language) && pp_initialize(&pp, options, &units->table))
    {
        Parser* parser = &units->parsers[0];
        const bool preprocessed = source != 0 ? pp_run_source(&pp, path, (const uint8_t*)source, (uint32_t)length) : pp_run(&pp, path);
        if (preprocessed)
        {
            parse_translation_unit(parser, &pp);
            failures += parse_test_tree_only(parser, &units->parsers[1], &pp, path, "tree-only parsing");
            // By tiles: the same tokens, outcome and tree, whatever the tiles, and a unit of several top-level
            // declarations in more tiles than one unless a tile was refused. A refusal is counted where the unit as one
            // went by the vector path: a tile that parse_tile_end cut short, which the checks' callers bound.
            static const char* const tiled[2] = { "parsing by tiles of a token", "parsing by tiles of 64 tokens, with the tree's columns," };
            for (uint32_t t = 0; t < 2; t += 1)
            {
                Parser* tile = &units->parsers[2 + t];
                failures += parse_test_tree_only(parser, tile, &pp, path, tiled[t]);
                const bool counted = tile->statistics.tiles != 0 || tile->options.scalar || tile->tokens.count == 0 || tile->fatal != PARSE_MESSAGE_NONE;
                if (!counted)
                {
                    parse_test_report("%s: %s took no tile\n", path, tiled[t]);
                    failures += 1;
                }
                tally->tiles += tile->statistics.tiles;
                if (tile->statistics.tiles_refused && !parser->statistics.whole)
                {
                    if (tally->tiles_refused == 0)
                    {
                        snprintf(tally->tiles_refused_first, sizeof(tally->tiles_refused_first), "%s", path);
                    }
                    tally->tiles_refused += 1;
                }
            }
            *outcome = parse_test_outcome(parser, &pp);
            tally->digest += parse_test_unit_digest(parser, outcome);
            if (outcome->errors == 0)
            {
                failures += parse_test_check_trees(parser, &pp, path, &parser->scratch);
            }
            failures += parse_test_check_kernels(parser, &pp, path, tally);
        }
        pp_release(&pp);
    }
    else
    {
        outcome->out_of_memory = true;
        failures += 1;
    }
    arena_pool = pool;
    return failures;
}

// parse_test_check_unit on the file at `path`.
static uint32_t parse_test_check_file(ParseTestUnits* units, const char* path, const PPOptions* options, ParseTestOutcome* outcome, ParseTestKernelTally* tally)
{
    return parse_test_check_unit(units, path, 0, 0, options, outcome, tally);
}

// ---------------------------------------------------------------------------------------------------------------------
// K6's failures on valid code

// K6 on the whole unit by its block fallback (parse_check_range), as parse_check_avx512 runs a block it can't take,
// with each token's `modes` and `reasons` if not null: --explain's view of why a check fails.
static void parse_test_check_whole(ParseKernels* kernels, const uint32_t* names, const uint8_t* line_flags, uint32_t count, const uint8_t* typed,
                                   const ParseCheckFrames* frames, uint8_t* classes, uint8_t* modes, uint8_t* reasons)
{
    ParseCheckCarry carry;
    parse_check_begin(frames, &carry);
    parse_check_range(kernels, names, line_flags, typed, 0, count, frames, &carry, classes, modes, reasons);
    parse_check_end(kernels, count, &carry, reasons);
    for (uint32_t i = 0; i < count; i += 1)
    {
        if (kernels->roles[i] == PARSE_ROLE_OPEN_BODY)
        {
            parse_check_body(kernels, i, reasons);
        }
    }
}

// A failure's signature: which checks failed, the class before, the token's class and its mode.
typedef struct ParseTestFailure ParseTestFailure;
struct ParseTestFailure
{
    uint32_t key;
    uint32_t count;
    char example[1100];
};

#define BUSTER_PARSE_TEST_FAILURES 4096

// `--explain`: every file's units through the vector kernels up to K5, then K6 by its block fallback with its reasons
// (parse_test_check_whole), tallied by signature; the commonest are printed
// with an example each. Valid code that fails a check goes to the scalar parser for nothing, so these say what the
// checks miss.
static uint32_t parse_test_explain(char** files, uint32_t file_count, const PPOptions* options)
{
    static ParseTestFailure failures[BUSTER_PARSE_TEST_FAILURES];
    uint32_t failure_count = 0;
    uint64_t tokens = 0;
    uint64_t flagged = 0;
    uint64_t k3_flagged = 0;
    uint32_t k3_reports = 0;
    for (uint32_t f = 0; f < file_count; f += 1)
    {
        static InternTable table;
        static Preprocessor pp;
        static Parser parser;
        const ParseOptions parse_options = { 0 };
        if (intern_initialize(&table) && pp_initialize(&pp, options, &table) && parse_initialize(&parser, &parse_options, options->language) && pp_run(&pp, files[f]) &&
            parse_translation_unit(&parser, &pp))
        {
            const uint32_t count = parser.tokens.count;
            const uint64_t slots = (uint64_t)count + 2 * BUSTER_PARSE_TOKEN_PADDING;
            Arena arena = arena_reserve(slots * 1024 + (uint64_t)parser.meanings.capacity + (64ull << 20));
            ParseKernels kernels;
            ParseVectorBuffers buffers;
            const bool reserved = parse_kernels_reserve(&kernels, &arena, count, parser.meanings.capacity) && parse_vector_buffers_reserve(&buffers, &arena, count);
            uint8_t* classes = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots);
            uint8_t* modes = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots);
            uint8_t* reasons = BUSTER_ARENA_PUSH_ARRAY(&arena, uint8_t, slots);
            if (reserved && classes != 0 && modes != 0 && reasons != 0)
            {
                const uint8_t* kinds = parser.tokens.kinds;
                const uint32_t* names = parser.tokens.names;
                // The vector kernels up to K5, as parse_vector runs them, then K6 with its reasons.
                parse_kernels_predeclared(&kernels, parser.predeclared, true);
                kernels.unbalanced = !parse_brackets_avx512(kinds, parse_kind_deltas, count, kernels.enclosing, buffers.open_stack, kernels.bracket_blocks);
                if (!kernels.unbalanced)
                {
                    parse_typedefs(&kernels, kinds, names, count);
                }
                parse_classify_mask_avx512(&kernels, kinds, names, count);
                // K3's own flags: uses of names some block declares as typedefs, and uses before a name's typedef.
                for (uint32_t i = 0; i < count; i += 1)
                {
                    if (kernels.flags[i] != 0 && k3_reports < 12)
                    {
                        k3_reports += 1;
                        const uint32_t start = pp.output.locations[parse_source_index(&parser.tokens, i)];
                        const uint32_t stop = parse_token_end(&parser, &pp, i);
                        const uint8_t* bytes = pp_location_bytes(&pp, start);
                        printf("K3 flags token %u, %.*s (first typedef declarator at %u)\n", i, (int)(stop - start < 40 ? stop - start : 40), (const char*)bytes,
                               kernels.typedef_first[names[i]]);
                    }
                    k3_flagged += kernels.flags[i] != 0;
                }
                parse_roles_avx512(&kernels, count, buffers.typed, &buffers.groups, buffers.contexts, buffers.rounds);
                parse_secondary_avx512(&kernels, count, buffers.secondary);
                parse_after_colons_avx512(&kernels, count);
                parse_parents_vector(&kernels, count, &buffers);
                if (!kernels.unbalanced)
                {
                    parse_statements_vector(&kernels, count, &buffers);
                }
                memset(kernels.flags, 0, count);
                const ParseCheckFrames frames = parse_check_frames(&kernels);
                parse_test_check_whole(&kernels, names, parser.tokens.flags, count, buffers.typed, &frames, classes, modes, reasons);
                tokens += count;
                for (uint32_t i = 0; i < count; i += 1)
                {
                    flagged += reasons[i] != 0;
                    if (reasons[i] != 0)
                    {
                        // An END failure is the token before's; its mode and class are its own.
                        const uint32_t at = (reasons[i] & BUSTER_PARSE_CHECK_END) != 0 && i > 0 && reasons[i] == BUSTER_PARSE_CHECK_END ? i - 1 : i;
                        const uint8_t before = at > 0 ? classes[at - 1] : PARSE_ROLE_NONE;
                        const uint32_t key = (uint32_t)reasons[i] << 24 | (uint32_t)before << 16 | (uint32_t)classes[at] << 8 | modes[at];
                        uint32_t k = 0;
                        while (k < failure_count && failures[k].key != key)
                        {
                            k += 1;
                        }
                        if (k == failure_count && failure_count < BUSTER_PARSE_TEST_FAILURES)
                        {
                            failures[k].key = key;
                            failures[k].count = 0;
                            failure_count += 1;
                            const uint32_t budget = parse_test_report_budget;
                            parse_test_report_budget = 0;
                            char text[1024];
                            uint32_t length = 0;
                            for (uint32_t t = at > 10 ? at - 10 : 0; t < at + 6 && t < count && length < sizeof(text) - 64; t += 1)
                            {
                                const uint32_t start = pp.output.locations[parse_source_index(&parser.tokens, t)];
                                const uint32_t stop = parse_token_end(&parser, &pp, t);
                                const uint8_t* bytes = pp_location_bytes(&pp, start);
                                const uint32_t size = bytes != 0 && stop > start ? (stop - start < 30 ? stop - start : 30) : 0;
                                length += (uint32_t)snprintf(text + length, sizeof(text) - length, t == at ? " >>%.*s<<" : " %.*s", (int)size, (const char*)bytes);
                            }
                            parse_test_report_budget = budget;
                            snprintf(failures[k].example, sizeof(failures[k].example), "%s", text);
                        }
                        if (k < failure_count)
                        {
                            failures[k].count += 1;
                        }
                    }
                }
                parse_typedefs_clear(&kernels);
                parse_kernels_predeclared(&kernels, parser.predeclared, false);
            }
            arena_release(&arena);
        }
        parse_release(&parser);
        pp_release(&pp);
        intern_release(&table);
    }
    // The commonest first.
    for (uint32_t a = 0; a < failure_count; a += 1)
    {
        for (uint32_t b = a + 1; b < failure_count; b += 1)
        {
            if (failures[b].count > failures[a].count)
            {
                const ParseTestFailure swap = failures[a];
                failures[a] = failures[b];
                failures[b] = swap;
            }
        }
    }
    printf("K3 flags %llu tokens; K6 on %llu tokens: %llu fail, %u signatures\n", (unsigned long long)k3_flagged, (unsigned long long)tokens, (unsigned long long)flagged,
           failure_count);
    static const char* const check_names[] = { "pair", "mode", "end", "name", "label", "clauses", "error", "tag" };
    for (uint32_t k = 0; k < failure_count && k < 80; k += 1)
    {
        const uint32_t key = failures[k].key;
        char checks[64] = "";
        for (uint32_t bit = 0; bit < 8; bit += 1)
        {
            if ((key >> 24) & (1u << bit))
            {
                strcat(checks, checks[0] != 0 ? "+" : "");
                strcat(checks, check_names[bit]);
            }
        }
        printf("%7u %-10s %-24s %-24s %-24s\n        %s\n", failures[k].count, checks, parse_class_names[(key >> 16) & 0xFF], parse_class_names[(key >> 8) & 0xFF],
               parse_check_mode_names[key & 0xFF], failures[k].example);
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// A look at a tree

// `--print-tree FILE [FIRST LAST]`: each token of the file's unit (from FIRST to LAST, by the main file's lines) with its
// kind, and its role, node depth and parent.
static uint32_t parse_test_print_tree(const char* path, const PPOptions* options, uint32_t first_line, uint32_t last_line)
{
    uint32_t failures = 0;
    static InternTable table;
    static Preprocessor pp;
    static Parser parser;
    const ParseOptions parse_options = { 0 };
    if (intern_initialize(&table) && pp_initialize(&pp, options, &table) && parse_initialize(&parser, &parse_options, options->language) && pp_run(&pp, path))
    {
        parse_translation_unit(&parser, &pp);
        printf("%u errors%s\n", parser.errors, parser.statistics.whole ? " (the whole unit went to the scalar parser)" : "");
        for (uint32_t t = 0; t < parser.tokens.count; t += 1)
        {
            const uint32_t location = pp.output.locations[parse_source_index(&parser.tokens, t)];
            const char* name;
            uint32_t name_length;
            const uint32_t line = pp_presumed(&pp, location, &name, &name_length);
            if (line >= first_line && line <= last_line)
            {
                const uint32_t end = parse_token_end(&parser, &pp, t);
                const uint8_t* bytes = pp_location_bytes(&pp, location);
                const int length = bytes != 0 && end > location ? (int)(end - location < 24 ? end - location : 24) : 0;
                printf("%7u %5u  %-24.*s %-14s | %-24s %3u %7d\n", t, line, length, (const char*)bytes, parse_kind_names[parser.tokens.kinds[t]],
                       parse_role_names[parser.tree.roles[t]], parser.tree.depths[t], (int)parser.tree.parents[t]);
            }
        }
    }
    else
    {
        printf("%s: can't parse\n", path);
        failures += 1;
    }
    parse_release(&parser);
    pp_release(&pp);
    intern_release(&table);
    return failures;
}
#endif
// ---------------------------------------------------------------------------------------------------------------------
// The files and the mutations

// The .c files under `path` (or `path` itself), appended to `paths` (up to `capacity`, each malloc'd): depth first, in
// sorted order within each directory, from a stack of the paths still to visit. Returns how many there are now.
static uint32_t parse_test_collect(const char* path, char** paths, uint32_t count, uint32_t capacity)
{
    uint32_t result = count;
    uint32_t stack_capacity = 64;
    char** stack = malloc(sizeof(char*) * stack_capacity);
    uint32_t depth = stack != 0;
    if (stack != 0)
    {
        stack[0] = strdup(path);
    }
    while (depth != 0)
    {
        depth -= 1;
        char* current = stack[depth];
        struct stat status;
        if (current != 0 && stat(current, &status) == 0 && S_ISDIR(status.st_mode))
        {
            struct dirent** entries = 0;
            const int n = scandir(current, &entries, 0, alphasort);
            // In reverse, so that the first entry is the next visited.
            for (int i = n - 1; i >= 0; i -= 1)
            {
                const char* name = entries[i]->d_name;
                if (name[0] != '.')
                {
                    if (depth == stack_capacity)
                    {
                        char** grown = realloc(stack, sizeof(char*) * 2 * stack_capacity);
                        stack = grown != 0 ? grown : stack;
                        stack_capacity *= grown != 0 ? 2 : 1;
                    }
                    if (depth < stack_capacity)
                    {
                        char child[4096];
                        snprintf(child, sizeof(child), "%s/%s", current, name);
                        stack[depth] = strdup(child);
                        depth += 1;
                    }
                }
                free(entries[i]);
            }
            free(entries);
            free(current);
        }
        else if (current != 0 && strlen(current) > 2 && strcmp(current + strlen(current) - 2, ".c") == 0 && result < capacity)
        {
            paths[result] = current;
            result += 1;
        }
        else
        {
            free(current);
        }
    }
    free(stack);
    return result;
}

// The -E text of `path` with `options` (no line markers): what clang and the parser read for the mutations. Null if the
// file doesn't preprocess; `free` it.
static char* parse_test_preprocessed(const char* path, const PPOptions* options, size_t* length)
{
    static InternTable table;
    static Preprocessor pp;
    char* result = 0;
    *length = 0;
    if (intern_initialize(&table) && pp_initialize(&pp, options, &table) && pp_run(&pp, path))
    {
        FILE* stream = open_memstream(&result, length);
        const bool printed = stream != 0 && pp_print(&pp, stream, false);
        if (stream != 0)
        {
            fclose(stream);
        }
        if (!printed)
        {
            free(result);
            result = 0;
        }
    }
    pp_release(&pp);
    intern_release(&table);
    return result;
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_FRONTEND
// One mutation of `text`: a token deleted, duplicated, or swapped with the next (`kind` 0, 1, 2), with a space on each
// side of what changed, so that no two tokens join. `starts` and `ends` are the text's tokens. The result is malloc'd.
static char* parse_test_mutate(const char* text, size_t length, const uint32_t* starts, const uint32_t* ends, uint32_t token, uint32_t kind, size_t* mutated_length)
{
    const uint32_t start = starts[token];
    const uint32_t end = ends[token];
    const uint32_t next_start = starts[token + 1];
    const uint32_t next_end = ends[token + 1];
    char* result = malloc(length + 2 * (end - start) + 8);
    size_t n = 0;
    memcpy(result, text, start);
    n = start;
    if (kind == 0)
    {
        result[n++] = ' ';
        memcpy(result + n, text + end, length - end);
        n += length - end;
    }
    else if (kind == 1)
    {
        memcpy(result + n, text + start, end - start);
        n += end - start;
        result[n++] = ' ';
        memcpy(result + n, text + start, length - start);
        n += length - start;
    }
    else
    {
        // The next token, the gap, then this one.
        result[n++] = ' ';
        memcpy(result + n, text + next_start, next_end - next_start);
        n += next_end - next_start;
        memcpy(result + n, text + end, next_start - end);
        n += next_start - end;
        memcpy(result + n, text + start, end - start);
        n += end - start;
        result[n++] = ' ';
        memcpy(result + n, text + next_end, length - next_end);
        n += length - next_end;
    }
    *mutated_length = n;
    return result;
}

// What the comparisons with clang found.
typedef struct ParseTestTally ParseTestTally;
struct ParseTestTally
{
    uint64_t files;
    uint64_t accepted;
    uint64_t parse_issues;
    uint64_t other_issues;
    uint64_t other_rejected;
    uint64_t mismatches;
};

// Our outcome for a file against clang's: a file clang accepts must parse; one whose first error is a parse issue must
// fail with the same first error, at the same line and column with the same message (#1127).
static void parse_test_compare(ParseTestTally* tally, const char* label, const ParseTestOutcome* ours, const ParseTestClang* theirs, const char* detail)
{
    bool match = true;
    tally->files += 1;
    if (!theirs->rejected)
    {
        tally->accepted += 1;
        match = ours->preprocessed && ours->errors == 0;
    }
    else if (theirs->parse_issue)
    {
        tally->parse_issues += 1;
        match = ours->preprocessed && ours->errors != 0 && ours->line == theirs->line && ours->column == theirs->column && strcmp(ours->message, theirs->message) == 0;
    }
    else
    {
        tally->other_issues += 1;
        tally->other_rejected += ours->errors != 0 || !ours->preprocessed;
    }
    if (!match)
    {
        tally->mismatches += 1;
        parse_test_report("%s%s: clang: %s%u:%u: %s; ours: %s%u:%u: %s\n", label, detail, theirs->rejected ? "" : "accepted ", theirs->line, theirs->column,
                          theirs->message, ours->errors != 0 ? "" : "accepted ", ours->line, ours->column, ours->message);
    }
}
#endif
#define BUSTER_PARSE_TEST_BATCH 32
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_FRONTEND
// The mutations: `count` mutated copies of the files, spread over them in turn, each checked against clang, or without
// `clang`, through the unit's checks, as any file (parse_test_check_file).
static uint32_t parse_test_mutations(char** files, uint32_t file_count, const PPOptions* options, const char* const* clang_arguments, uint32_t clang_argument_count,
                                     const char* clang, uint64_t count, uint64_t seed, const char* directory, bool keep)
{
    uint32_t failures = 0;
    ParseTestTally tally = { 0 };
    ParseTestKernelTally kernels = { 0 };
    uint64_t rejected = 0;
    uint64_t differ = 0;
    uint64_t state = seed;
    PPOptions plain = *options;
    // The mutated files are -E's text: nothing to include.
    plain.no_standard_includes = true;
    plain.include_count = 0;
    plain.macro_count = 0;
    char* batch_paths[BUSTER_PARSE_TEST_BATCH];
    char batch_details[BUSTER_PARSE_TEST_BATCH][160];
    ParseTestClang batch_results[BUSTER_PARSE_TEST_BATCH];
    static ParseTestUnits units;
    for (uint32_t b = 0; b < BUSTER_PARSE_TEST_BATCH; b += 1)
    {
        batch_paths[b] = malloc(4096);
    }
    uint64_t done = 0;
    for (uint32_t f = 0; done < count && f < file_count * 64; f += 1)
    {
        const char* file = files[f % file_count];
        size_t length = 0;
        char* text = parse_test_preprocessed(file, options, &length);
        uint8_t* kinds = text != 0 ? malloc(BUSTER_C_TOKENIZER_CAPACITY(length)) : 0;
        uint32_t* starts = text != 0 ? malloc(sizeof(uint32_t) * BUSTER_C_TOKENIZER_CAPACITY(length)) : 0;
        uint32_t* ends = text != 0 ? malloc(sizeof(uint32_t) * BUSTER_C_TOKENIZER_CAPACITY(length)) : 0;
        const int64_t tokens = text != 0 ? c_tokenize((const uint8_t*)text, length, kinds, starts, ends, 0) : 0;
        // This file's share of the mutations, at least one batch.
        const uint64_t share = (count - done + file_count - 1 - f % file_count) / (file_count - f % file_count);
        uint64_t mutations = share != 0 ? share : 1;
        while (tokens > 2 && mutations != 0 && done < count)
        {
            const uint32_t in_batch = mutations < BUSTER_PARSE_TEST_BATCH ? (uint32_t)mutations : BUSTER_PARSE_TEST_BATCH;
            for (uint32_t b = 0; b < in_batch; b += 1)
            {
                const uint32_t token = (uint32_t)(parse_test_random(&state) % (uint64_t)(tokens - 1));
                const uint32_t kind = (uint32_t)(parse_test_random(&state) % 3);
                size_t mutated_length = 0;
                char* mutated = parse_test_mutate(text, length, starts, ends, token, kind, &mutated_length);
                snprintf(batch_paths[b], 4096, "%s/mutation_%u.c", directory, b);
                parse_test_write(batch_paths[b], mutated, mutated_length);
                snprintf(batch_details[b], sizeof(batch_details[b]), " (%s token %u, \"%.*s\")", kind == 0 ? "deleted" : kind == 1 ? "duplicated" : "swapped",
                         token, (int)(ends[token] - starts[token] < 40 ? ends[token] - starts[token] : 40), text + starts[token]);
                free(mutated);
            }
            if (clang != 0 && !parse_test_clang(clang, clang_arguments, clang_argument_count, batch_paths, in_batch, batch_results))
            {
                printf("can't run %s\n", clang);
                failures += 1;
                mutations = 0;
            }
            for (uint32_t b = 0; b < in_batch && failures == 0; b += 1)
            {
                const uint64_t mismatches = tally.mismatches;
                if (clang != 0)
                {
                    const ParseTestOutcome ours = parse_test_parse_file(batch_paths[b], &plain);
                    char label[4096];
                    snprintf(label, sizeof(label), "%s", file);
                    parse_test_compare(&tally, label, &ours, &batch_results[b], batch_details[b]);
                }
                else
                {
                    ParseTestOutcome ours;
                    const uint32_t budget = parse_test_report_budget;
                    const uint32_t differences = parse_test_check_file(&units, batch_paths[b], &plain, &ours, &kernels);
                    tally.files += 1;
                    rejected += ours.errors != 0;
                    differ += differences != 0;
                    tally.mismatches += differences != 0;
                    if (differences != 0 && budget != 0)
                    {
                        printf("    in %s%s\n", file, batch_details[b]);
                    }
                }
                if (keep && tally.mismatches != mismatches)
                {
                    // Kept for a look: the mismatch's mutated file.
                    char kept[4200];
                    snprintf(kept, sizeof(kept), "%s/mismatch_%llu.c", directory, (unsigned long long)mismatches);
                    rename(batch_paths[b], kept);
                    printf("    kept as %s\n", kept);
                }
                remove(batch_paths[b]);
            }
            mutations -= in_batch;
            done += in_batch;
        }
        free(kinds);
        free(starts);
        free(ends);
        free(text);
    }
    for (uint32_t b = 0; b < BUSTER_PARSE_TEST_BATCH; b += 1)
    {
        free(batch_paths[b]);
    }
    parse_test_units_release(&units);
    if (clang != 0)
    {
        printf("mutations: %llu (clang accepted %llu, a parse issue first in %llu, another issue first in %llu, of which we rejected %llu), %llu mismatches\n",
               (unsigned long long)tally.files, (unsigned long long)tally.accepted, (unsigned long long)tally.parse_issues, (unsigned long long)tally.other_issues,
               (unsigned long long)tally.other_rejected, (unsigned long long)tally.mismatches);
    }
    else
    {
        printf("mutations: %llu (the parser rejected %llu), %llu where a check fails; the fallback took %llu top-level declarations\n",
               (unsigned long long)tally.files, (unsigned long long)rejected, (unsigned long long)differ, (unsigned long long)kernels.fallback_items);
    }
    return failures + (uint32_t)(tally.mismatches != 0);
}

// The files: each must preprocess and parse, and with `clang`, the parser must accept exactly what clang accepts.
static uint32_t parse_test_files(char** files, uint32_t file_count, const PPOptions* options, const char* const* clang_arguments, uint32_t clang_argument_count,
                                 const char* clang)
{
    uint32_t failures = 0;
    ParseTestTally tally = { 0 };
    ParseTestKernelTally kernels = { 0 };
    uint32_t paths_differ = 0;
    uint64_t tokens = 0;
    static ParseTestUnits units;
    for (uint32_t f = 0; f < file_count; f += BUSTER_PARSE_TEST_BATCH)
    {
        const uint32_t in_batch = file_count - f < BUSTER_PARSE_TEST_BATCH ? file_count - f : BUSTER_PARSE_TEST_BATCH;
        ParseTestClang theirs[BUSTER_PARSE_TEST_BATCH] = { 0 };
        if (clang != 0 && !parse_test_clang(clang, clang_arguments, clang_argument_count, files + f, in_batch, theirs))
        {
            printf("can't run %s\n", clang);
            failures += 1;
        }
        for (uint32_t b = 0; b < in_batch; b += 1)
        {
            ParseTestOutcome ours;
            const uint32_t differences = parse_test_check_file(&units, files[f + b], options, &ours, &kernels);
            failures += differences;
            paths_differ += differences != 0;
            tokens += ours.tokens;
            parse_test_compare(&tally, files[f + b], &ours, &theirs[b], "");
        }
    }
    parse_test_units_release(&units);
    printf("files: %llu (%llu tokens), clang accepted %llu, rejected %llu%s, %llu mismatches\n", (unsigned long long)tally.files, (unsigned long long)tokens,
           (unsigned long long)tally.accepted, (unsigned long long)(tally.parse_issues + tally.other_issues), clang != 0 ? "" : " (without clang: every file must parse)",
           (unsigned long long)tally.mismatches);
    printf("paths: %llu units, %u where a check fails; the fallback took %llu top-level declarations; "
           "K4 had %llu blocks in 16-bit lanes, K5 left %llu units to its stack, K6 %llu blocks to its block fallback\n",
           (unsigned long long)kernels.units, paths_differ, (unsigned long long)kernels.fallback_items,
           (unsigned long long)kernels.wide_blocks, (unsigned long long)kernels.statement_twins, (unsigned long long)kernels.check_twins);
    return failures + (uint32_t)(tally.mismatches != 0);
}

// ---------------------------------------------------------------------------------------------------------------------
// Generated inputs

// The pieces random streams are made of: C's tokens and some runs of them, every one valid on its own.
static const char* const parse_test_pieces[] =
{
    "a", "b", "T", "x", "f", "0", "1", "'c'", "\"s\"", "1.5",
    "int", "char", "long", "unsigned", "const", "static", "extern", "typedef", "struct", "union", "enum", "void",
    "if", "else", "while", "for", "do", "switch", "case", "default", "return", "break", "continue", "goto", "sizeof",
    "__attribute__", "__extension__", "asm", "_Alignas", "_Static_assert", "__builtin_offsetof", "__builtin_va_arg",
    "+", "-", "*", "/", "%", "=", "==", "!=", "<", ">", "<=", ">=", "&&", "||", "!", "~", "&", "|", "^", "<<", ">>",
    "++", "--", "+=", "-=", "?", ":", ",", ";", ".", "->", "...",
    "(", ")", "[", "]", "{", "}",
    "int a;", "T x;", "f(a, b)", "a[0]", "(int)a", "struct S { int a; };", "{ a = 1; }", "if (a) b; else x;", "x = a ? b : 1;",
};

// The opening pieces and their closers, for balanced streams.
static const char parse_test_openers[] = "([{";
static const char parse_test_closers[] = ")]}";

// A random stream of `pieces` pieces into `text` (of `capacity` bytes), with `typedef int T;` first half the time.
// With `balanced`, every opener gets its closer: an opener goes on a stack and a closer comes only for the stack's
// top, and the stack is emptied at the end. Returns the length.
static size_t parse_test_stream(char* text, size_t capacity, uint64_t* state, uint32_t pieces, bool balanced)
{
    size_t length = 0;
    char stack[256];
    uint32_t open = 0;
    if (parse_test_random(state) % 2 == 0)
    {
        length += (size_t)snprintf(text + length, capacity - length, "typedef int T;\n");
    }
    const uint32_t piece_count = sizeof(parse_test_pieces) / sizeof(parse_test_pieces[0]);
    for (uint32_t p = 0; p < pieces && length + 64 < capacity; p += 1)
    {
        const uint32_t pick = (uint32_t)(parse_test_random(state) % (piece_count + 6));
        if (balanced && pick >= piece_count)
        {
            // A bracket: an opener, or the top's closer.
            const uint32_t which = (pick - piece_count) % 3;
            if (pick - piece_count < 3 && open < sizeof(stack))
            {
                stack[open] = parse_test_closers[which];
                open += 1;
                length += (size_t)snprintf(text + length, capacity - length, "%c ", parse_test_openers[which]);
            }
            else if (open != 0)
            {
                open -= 1;
                length += (size_t)snprintf(text + length, capacity - length, "%c ", stack[open]);
            }
        }
        else
        {
            const char* piece = pick < piece_count ? parse_test_pieces[pick] : (pick - piece_count < 3 ? "(" : ")");
            const bool bracket = strlen(piece) == 1 && strchr("()[]{}", piece[0]) != 0;
            if (!balanced || !bracket)
            {
                length += (size_t)snprintf(text + length, capacity - length, "%s%s", piece, parse_test_random(state) % 8 == 0 ? "\n" : " ");
            }
        }
    }
    while (open != 0 && length + 4 < capacity)
    {
        open -= 1;
        length += (size_t)snprintf(text + length, capacity - length, "%c ", stack[open]);
    }
    length += (size_t)snprintf(text + length, capacity - length, "\n");
    return length;
}

// `count` random streams of up to 300 pieces, half of them balanced, each through both paths (parse_test_check_file).
static uint32_t parse_test_streams(uint64_t count, uint64_t seed, const PPOptions* options, const char* directory, bool keep)
{
    uint32_t failures = 0;
    uint64_t state = seed ^ 0x5DEECE66Dull;
    ParseTestKernelTally tally = { 0 };
    uint64_t rejected = 0;
    static char text[1 << 16];
    static ParseTestUnits units;
    char path[4200];
    snprintf(path, sizeof(path), "%s/stream.c", directory);
    for (uint64_t s = 0; s < count; s += 1)
    {
        const uint32_t pieces = 1 + (uint32_t)(parse_test_random(&state) % 300);
        const size_t length = parse_test_stream(text, sizeof(text), &state, pieces, s % 2 == 1);
        // From memory, under the name its file would have (parse_test_check_unit).
        ParseTestOutcome ours;
        const uint32_t differences = parse_test_check_unit(&units, path, text, length, options, &ours, &tally);
        rejected += ours.errors != 0;
        if (differences != 0)
        {
            failures += 1;
            if (keep)
            {
                char kept[4300];
                snprintf(kept, sizeof(kept), "%s/stream_%llu.c", directory, (unsigned long long)s);
                parse_test_write(kept, text, length);
                printf("    kept as %s\n", kept);
            }
        }
    }
    parse_test_units_release(&units);
    printf("streams: %llu random streams (half with balanced brackets), %llu rejected, %u where a check fails\n", (unsigned long long)count,
           (unsigned long long)rejected, failures);
    // At the default seed and count, the batch's digest (parse_test_batch_digest).
    failures += seed == 1 && count == 2000 ? parse_test_batch_digest(&tally, "streams", options->language) : 0;
    return failures;
}

// The first difference between parser `a`'s parse and `b`'s, or null: their tokens, trees, postorders and subtree
// sizes, diagnostics, errors and the vector path's statistics. Every column is a parse's own, so both read alike past
// what a parse writes.
static const char* parse_test_parse_difference(const Parser* a, const Parser* b)
{
    const uint32_t count = a->tokens.count;
    const char* result = count != b->tokens.count ? "token count" :
                         a->errors != b->errors || a->fatal != b->fatal ? "errors" :
                         a->recovered_parameter_types != b->recovered_parameter_types ? "parameter recovery" :
                         a->diagnostic_count != b->diagnostic_count ? "diagnostics' count" :
                         a->statistics.fallback_items != b->statistics.fallback_items || a->statistics.fallback_tokens != b->statistics.fallback_tokens ||
                         a->statistics.flagged_tokens != b->statistics.flagged_tokens || a->statistics.whole != b->statistics.whole ? "statistics" :
                         (a->tree.roles == 0) != (b->tree.roles == 0) ? "whether a tree was made" :
                         (a->postorder == 0) != (b->postorder == 0) ? "whether a postorder was made" : 0;
    for (uint32_t t = 0; result == 0 && t < count; t += 1)
    {
        result = a->tokens.kinds[t] != b->tokens.kinds[t] || a->tokens.names[t] != b->tokens.names[t] || parse_source_index(&a->tokens, t) != parse_source_index(&b->tokens, t) ||
                 a->tokens.flags[t] != b->tokens.flags[t] ? "tokens" :
                 a->tree.roles != 0 && (a->tree.roles[t] != b->tree.roles[t] || a->tree.depths[t] != b->tree.depths[t] || a->tree.parents[t] != b->tree.parents[t]) ? "tree" :
                 a->postorder != 0 && (a->postorder[t] != b->postorder[t] || (a->sizes != 0) != (b->sizes != 0) || (a->sizes != 0 && a->sizes[t] != b->sizes[t])) ? "postorder" :
                 a->postorder != 0 && (a->positions[t] != b->positions[t] || a->ends[t] != b->ends[t] || a->first_children[t] != b->first_children[t] ||
                                       a->next_siblings[t] != b->next_siblings[t]) ? "the tree's columns" : 0;
    }
    for (uint32_t d = 0; result == 0 && d < a->diagnostic_count; d += 1)
    {
        const ParseDiagnostic* x = &a->diagnostics[d];
        const ParseDiagnostic* y = &b->diagnostics[d];
        result = x->token != y->token || x->argument != y->argument || x->message != y->message || x->place != y->place || x->error != y->error ||
                 x->note != y->note || x->resumed != y->resumed || x->parameter_type != y->parameter_type || x->resume_delete != y->resume_delete ||
                 x->resume_end != y->resume_end || x->resume_begin != y->resume_begin || x->resume_colon != y->resume_colon ? "diagnostics" : 0;
    }
    return result;
}

// #528: a parse's temporaries in an arena it borrows (ParseOptions.scratch), as the C driver lends its checker's
// scratch. Units in turn on one Parser, which borrows the arena with the caller's data below its length
// and dirty pages above it: each parse's own temporaries, and a pattern written before each parse. The units: the
// fixtures' sources, valid code of which the vector path sends some declarations to the scalar parser (`_Generic`, a
// declarator's group, a parameter's array qualifier, a K&R definition), an error and an unclosed brace (which it sends
// whole), an empty unit and random streams. Each must parse as it does on a fresh Parser with arenas of its own (parse_test_parse_difference), and
// leave the arena's length and the caller's data as they were. Some valid unit must go through the fallback.
static uint32_t parse_test_borrowed_scratch(const PPOptions* options, const char* directory, uint64_t seed)
{
    static const char* const written[] = {
        "typedef int T;\nint a(int x) { return x + 1; }\nint g(int v) { return _Generic(v, int: 1, default: 0); }\n"
        "void (*signal(int s, void (*h)(int)))(int) { return h; }\nint b(char *const argv[__restrict]) { return argv != 0; }\n"
        "int k(p, q) int p; int q; { return p + q; }\nint c(void) { T t = 2; return t; }\n",
        "int f(void) { return (1 + ; }\n",
        "int g(void) { if (1) { return 2; }\n",
        "",
    };
    const uint32_t fixtures = (uint32_t)(sizeof(parse_test_fixtures) / sizeof(parse_test_fixtures[0]));
    const uint32_t streams = 64;
    const uint32_t units = fixtures + (uint32_t)(sizeof(written) / sizeof(written[0])) + streams;
    const uint64_t held_bytes = 12345;
    const uint64_t dirt_bytes = 8ull << 20;
    uint32_t failures = 0;
    uint32_t fallbacks = 0;
    uint32_t rejected = 0;
    uint64_t state = seed ^ 0x528528528ull;
    static char text[1 << 16];
    char path[4200];
    snprintf(path, sizeof(path), "%s/borrowed.c", directory);
    Arena borrowed = arena_reserve(1ull << 36);
    uint8_t* held = arena_push(&borrowed, held_bytes, 1);
    bool ready = held != 0;
    if (ready)
    {
        memset(held, 0x3c, held_bytes);
    }
    const uint64_t mark = borrowed.length;
    static Parser reused;
    const ParseOptions parse_options = { .scratch = &borrowed };
    ready = ready && parse_initialize(&reused, &parse_options, options->language);
    for (uint32_t u = 0; ready && u < units; u += 1)
    {
        size_t length = 0;
        if (u < fixtures)
        {
            length = (size_t)snprintf(text, sizeof(text), "%s", parse_test_fixtures[u].source);
        }
        else if (u < units - streams)
        {
            length = (size_t)snprintf(text, sizeof(text), "%s", written[u - fixtures]);
        }
        else
        {
            length = parse_test_stream(text, sizeof(text), &state, 1 + (uint32_t)(parse_test_random(&state) % 200), u % 2 == 1);
        }
        ready = parse_test_write(path, text, length);
        static InternTable table;
        static Preprocessor pp;
        static Parser fresh;
        const ParseOptions fresh_options = { 0 };
        const bool preprocessed = ready && intern_initialize(&table) && pp_initialize(&pp, options, &table) && pp_run(&pp, path);
        uint8_t* dirt = preprocessed ? arena_push(&borrowed, dirt_bytes, 64) : 0;
        if (dirt != 0)
        {
            memset(dirt, 0xa5, dirt_bytes);
        }
        arena_pop_to(&borrowed, mark);
        if (dirt != 0)
        {
            parse_translation_unit(&reused, &pp);
            bool kept = borrowed.length == mark;
            for (uint64_t i = 0; i < held_bytes; i += 1)
            {
                kept &= held[i] == 0x3c;
            }
            const bool fresh_ready = parse_initialize(&fresh, &fresh_options, options->language);
            if (fresh_ready)
            {
                parse_translation_unit(&fresh, &pp);
            }
            const char* difference = fresh_ready ? parse_test_parse_difference(&reused, &fresh) : "a fresh parser's reservation";
            if (!kept || difference != 0)
            {
                failures += 1;
                const ParseStatistics* x = &reused.statistics;
                const ParseStatistics* y = &fresh.statistics;
                printf("borrowed scratch: unit %u: %s; fallback %llu items, %llu tokens, %llu flagged, whole %u, %u errors, against a fresh "
                       "parser's %llu, %llu, %llu, %u, %u\n    %s", u, !kept ? "the borrowed arena's length or the caller's data below it changed" : difference,
                       (unsigned long long)x->fallback_items, (unsigned long long)x->fallback_tokens, (unsigned long long)x->flagged_tokens, x->whole, reused.errors,
                       (unsigned long long)y->fallback_items, (unsigned long long)y->fallback_tokens, (unsigned long long)y->flagged_tokens, y->whole, fresh.errors,
                       text);
            }
            parse_release(&fresh);
            fallbacks += reused.errors == 0 && reused.statistics.fallback_items != 0;
            rejected += reused.errors != 0;
        }
        else if (ready)
        {
            failures += 1;
            printf("borrowed scratch: unit %u doesn't preprocess, or the arena has no room\n    %s", u, text);
        }
        if (ready)
        {
            pp_release(&pp);
            intern_release(&table);
        }
    }
    if (!ready || fallbacks == 0 || rejected == 0)
    {
        failures += 1;
        printf("borrowed scratch: %s\n", !ready ? "a parser or the arena couldn't be reserved, or a unit written" :
                                          "no unit was rejected, or no valid unit went through the fallback");
    }
    parse_release(&reused);
    arena_release(&borrowed);
    remove(path);
    printf("borrowed scratch: %u units on one parser, against fresh parsers: %u valid through the fallback, %u rejected, %u failures\n", units,
           fallbacks, rejected, failures);
    return failures;
}

// #2086: a parse reads only the temporaries its own unit wrote. Units in turn on one parser with a scratch of its own,
// which nothing clears or dirties between them, as a lane's units reuse theirs, each against a parser whose scratch
// parse_test_units_clear zeroes before each unit, as a fresh parser's: tokens, tree, postorder, diagnostics and
// statistics alike (parse_test_parse_difference). The units: two random streams (seed 1, streams 20 and 1485), then
// the first `count` streams parse_test_streams checks, in its order (256 of them: all 2,000 took 5% of test-parser's
// time without files). The first stream's brackets don't balance: K2 put its groups on the group stacks below depth 0,
// where a top-level token's group is read (none, in a fresh scratch). The second's top-level tokens took one of them:
// K5 settled its statements, and K6 flagged 77 of its tokens, where on a fresh parser K5 sends it whole to the scalar
// parser.
static uint32_t parse_test_reused_scratch(const PPOptions* options, const char* directory, uint64_t count, uint64_t seed)
{
    static const char* const pair[] = {
        "/ <= { a = 1; } && ~ sizeof \"s\" { a = 1; } if (a) b; else x; ^ ) ! return\n"
        "long f : else ^ ^ ; continue goto . case do <= 1 &&\n"
        ": for ; f(a, b) < __builtin_offsetof T while { static ... ( if (a) b; else x; ) [ __builtin_va_arg default T ( > switch\n"
        "extern static < return switch 0 int ( break -- 1 +=\n"
        "~ ( ) ] do break >= && struct \n",
        "{ a = 1; } for int return\n"
        "continue f(a, b) struct switch ++ +\n"
        "_Alignas extern\n"
        "< & continue const -- + , enum - *\n"
        "'c' char int a; a[0] void __extension__ return int \"s\" a = int a; extern\n"
        "&&\n"
        "__builtin_va_arg if (a) b; else x; T x; ( & :\n"
        "int a; , / (int)a 'c' ++\n"
        ">> \"s\" >> __extension__ ++\n"
        "do void & >= a continue 1.5 1 if a for __extension__ extern , + )\n",
    };
    const uint64_t pairs = BUSTER_ARRAY_LENGTH(pair);
    uint32_t failures = 0;
    uint64_t state = seed ^ 0x5DEECE66Dull;
    static char text[1 << 16];
    static InternTable table;
    static Preprocessor pp;
    // The reused parser, then the cleared one.
    static Parser parsers[2];
    char path[4200];
    snprintf(path, sizeof(path), "%s/stream.c", directory);
    const ParseOptions parse_options = { 0 };
    const bool table_ready = intern_initialize(&table);
    bool ready = table_ready;
    for (uint32_t i = 0; ready && i < BUSTER_ARRAY_LENGTH(parsers); i += 1)
    {
        ready = parse_initialize(&parsers[i], &parse_options, options->language);
    }
    for (uint64_t u = 0; ready && u < pairs + count; u += 1)
    {
        size_t length = 0;
        if (u < pairs)
        {
            length = (size_t)snprintf(text, sizeof(text), "%s", pair[u]);
        }
        else
        {
            const uint32_t pieces = 1 + (uint32_t)(parse_test_random(&state) % 300);
            length = parse_test_stream(text, sizeof(text), &state, pieces, (u - pairs) % 2 == 1);
        }
        ready = intern_reset(&table) && pp_initialize(&pp, options, &table);
        const bool preprocessed = ready && pp_run_source(&pp, path, (const uint8_t*)text, (uint32_t)length);
        if (preprocessed)
        {
            parse_test_units_clear(&parsers[1].scratch);
            parse_translation_unit(&parsers[0], &pp);
            parse_translation_unit(&parsers[1], &pp);
            const char* difference = parse_test_parse_difference(&parsers[0], &parsers[1]);
            if (difference != 0)
            {
                failures += 1;
                const ParseStatistics* x = &parsers[0].statistics;
                const ParseStatistics* y = &parsers[1].statistics;
                parse_test_report("reused scratch: unit %llu: %s; fallback %llu items, %llu tokens, %llu flagged, whole %u, %u errors, against a fresh parser's "
                                  "%llu, %llu, %llu, %u, %u\n    %s", (unsigned long long)u, difference, (unsigned long long)x->fallback_items,
                                  (unsigned long long)x->fallback_tokens, (unsigned long long)x->flagged_tokens, x->whole, parsers[0].errors,
                                  (unsigned long long)y->fallback_items, (unsigned long long)y->fallback_tokens, (unsigned long long)y->flagged_tokens, y->whole,
                                  parsers[1].errors, text);
            }
        }
        else
        {
            failures += 1;
            parse_test_report("reused scratch: unit %llu doesn't preprocess\n    %s", (unsigned long long)u, text);
        }
        if (ready)
        {
            pp_release(&pp);
        }
    }
    if (!ready)
    {
        failures += 1;
        printf("reused scratch: the parsers or the intern table couldn't be set up\n");
    }
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(parsers); i += 1)
    {
        parse_release(&parsers[i]);
    }
    if (table_ready)
    {
        intern_release(&table);
    }
    printf("reused scratch: %llu units on one parser, against a fresh parser's scratch, %u differ\n", (unsigned long long)(pairs + count), failures);
    return failures;
}

// #628: production vector scratch fits 80 bytes/token plus alignment. Benchmark traversal arrays must not put
// live slots and fallback scratch beyond that prefix. Reserve through a dirty arena copy, keeping caller-owned
// bytes below its mark; neither fresh zero pages nor a shared arena high-water mark is part of the contract.
static uint32_t parse_test_workspace_budget(void)
{
    const uint32_t count = 65536;
    Arena guarded = parse_test_guarded_arena((uint64_t)count * 80 + 65536);
    uint8_t* held = arena_push(&guarded, 12345, 1);
    bool valid = held != 0;
    if (valid)
    {
        assert(arena_commit(&guarded, guarded.capacity));
        memset(guarded.base, 0xa5, guarded.capacity);
        memset(held, 0x3c, 12345);
    }
    const uint64_t mark = guarded.length;
    Arena copy = guarded;
    ParseVectorBuffers buffers;
    valid = valid && parse_vector_buffers_reserve(&buffers, &copy, count);
    if (valid)
    {
        valid = guarded.length == mark && buffers.last_children == 0 && buffers.postorder == 0 &&
                buffers.positions == 0 && buffers.subtree_ends == 0 && buffers.first_children == 0 && buffers.next_siblings == 0 &&
                buffers.sizes == 0;
        for (uint32_t i = 0; i < 12345; i += 1)
        {
            valid &= held[i] == 0x3c;
        }
    }
    Arena postorder = arena_reserve((uint64_t)count * 40 + 65536);
    valid = valid && parse_vector_postorder_reserve(&buffers, &postorder, count);
    printf("vector workspace: %u tokens, %llu bytes within 80 bytes/token plus alignment, separate benchmark traversals: %s\n", count,
           (unsigned long long)(copy.length - mark), valid ? "pass" : "FAIL");
    arena_release(&postorder);
    parse_test_release_guarded(&guarded);
    return !valid;
}

// Every block alignment: each snippet's source, and `file`'s -E text if given, after 0 to 63 file-scope `;`.
static uint32_t parse_test_alignments(const char* file, const PPOptions* options, const char* directory)
{
    uint32_t failures = 0;
    ParseTestKernelTally tally = { 0 };
    static ParseTestUnits units;
    uint32_t inputs = 0;
    char path[4200];
    snprintf(path, sizeof(path), "%s/aligned.c", directory);
    size_t file_length = 0;
    char* file_text = file != 0 ? parse_test_preprocessed(file, options, &file_length) : 0;
    PPOptions plain = *options;
    plain.no_standard_includes = true;
    plain.include_count = 0;
    plain.macro_count = 0;
    const uint32_t snippets = sizeof(parse_test_snippets) / sizeof(parse_test_snippets[0]);
    for (uint32_t i = 0; i <= snippets; i += 1)
    {
        const char* source = i < snippets ? parse_test_snippets[i].source : file_text;
        const size_t length = source != 0 ? strlen(source) : 0;
        char* text = source != 0 ? malloc(length + 200) : 0;
        for (uint32_t shift = 0; text != 0 && shift < 64; shift += 1)
        {
            for (uint32_t k = 0; k < shift; k += 1)
            {
                text[2 * k] = ';';
                text[2 * k + 1] = ' ';
            }
            memcpy(text + 2 * shift, source, length);
            // From memory, under the name its file would have: nothing is written (parse_test_check_unit).
            ParseTestOutcome ours;
            failures += parse_test_check_unit(&units, path, text, 2 * shift + length, &plain, &ours, &tally) != 0;
            inputs += 1;
        }
        free(text);
    }
    free(file_text);
    parse_test_units_release(&units);
    printf("alignments: %u inputs (the snippets%s at 64 alignments), %u where a check fails\n", inputs, file != 0 ? " and the file" : "",
           failures);
    // The snippets' alone, the batch's digest (parse_test_batch_digest).
    failures += file == 0 ? parse_test_batch_digest(&tally, "alignments", plain.language) : 0;
    return failures;
}

// Deep nesting, 100,000 levels: parentheses in an initializer and in a function, blocks, declarator groups, subscripts,
// ternaries (and commas inside them), casts and if-statements' heads, and a run of 100,000 attributes, each through the
// unit's checks (and not growing the native stack, nor taking time that grows faster than the input: each token costs
// the parser the same whatever is open around it). Their digests are the batch's. Then each shape again 1,000 levels
// deep, within the vector K4's depth, whose blocks must reach its 16-bit lanes, and K4 there must give its windows' and
// its token-at-a-time parents.
static uint32_t parse_test_nesting(const PPOptions* options, const char* directory)
{
    uint32_t failures = 0;
    ParseTestKernelTally tally = { 0 };
    ParseTestKernelTally within = { 0 };
    static ParseTestUnits units;
    static const uint32_t depths[] = { 100000, 1000 };
    static const char* const shapes[][4] =
    {
        // Before each level, the middle, after each level, and around the whole.
        { "(", "1", ")", "int x = %s;\n" },
        { "(", "0", ")", "int e(void) { return %s; }\n" },
        { "{", "x;", "}", "void f(int x) %s\n" },
        { "(", "y", ")", "int %s;\n" },
        { "a[", "0", "]", "int g(int *a) { return %s; }\n" },
        { "1 ? ", "2", " : 3", "int z = %s;\n" },
        { "1 ? 0, ", "2", " : 3", "int m(void) { return %s; }\n" },
        { "(int)", "w", "", "long h(int w) { return %s; }\n" },
        { "if (q) ", "q = 0;", "", "void k(int q) { %s }\n" },
        { "__attribute__((unused)) ", "a", "", "int %s;\n" },
    };
    char path[4200];
    snprintf(path, sizeof(path), "%s/deep.c", directory);
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(shapes) * BUSTER_ARRAY_LENGTH(depths); i += 1)
    {
        const uint32_t s = i % BUSTER_ARRAY_LENGTH(shapes);
        const uint32_t depth = depths[i / BUSTER_ARRAY_LENGTH(shapes)];
        const size_t before = strlen(shapes[s][0]);
        const size_t middle = strlen(shapes[s][1]);
        const size_t after = strlen(shapes[s][2]);
        const size_t inner_length = depth * (before + after) + middle;
        char* inner = malloc(inner_length + 1);
        char* text = malloc(inner_length + 256);
        size_t n = 0;
        for (uint32_t d = 0; d < depth; d += 1)
        {
            memcpy(inner + n, shapes[s][0], before);
            n += before;
        }
        memcpy(inner + n, shapes[s][1], middle);
        n += middle;
        for (uint32_t d = 0; d < depth; d += 1)
        {
            memcpy(inner + n, shapes[s][2], after);
            n += after;
        }
        inner[n] = 0;
        const int length = snprintf(text, inner_length + 256, shapes[s][3], inner);
        parse_test_write(path, text, (size_t)length);
        ParseTestOutcome ours;
        const uint32_t differences = parse_test_check_file(&units, path, options, &ours, depth == depths[0] ? &tally : &within);
        if (differences != 0)
        {
            printf("nesting: the %s...%s shape differs\n", shapes[s][0], shapes[s][2]);
        }
        failures += differences != 0;
        printf("nesting: %u levels of `%s` ... `%s`: %s\n", depth, shapes[s][0], shapes[s][2], ours.errors != 0 ? ours.message : "parsed");
        free(inner);
        free(text);
    }
    parse_test_units_release(&units);
    remove(path);
    failures += parse_test_batch_digest(&tally, "nesting", options->language);
    printf("nesting: 1000 levels: K4 had %llu blocks in 16-bit lanes and %llu units past its depth\n", (unsigned long long)within.wide_blocks,
           (unsigned long long)within.deep_units);
    failures += within.wide_blocks == 0 || within.deep_units != 0;
    return failures;
}

// ---------------------------------------------------------------------------------------------------------------------
// Tiles (#2536)

// A unit as its top-level declarations, in order, for parse_test_tiles.
#define BUSTER_PARSE_TEST_TILE_PIECES 12
// `x` in 27 pairs of parentheses: three of them nested are 81 deep, past the 64 of a block of tokens.
#define BUSTER_PARSE_TEST_DEEP(x) "(((((((((((((((((((((((((((" x ")))))))))))))))))))))))))))"
typedef struct ParseTestTileCase ParseTestTileCase;
struct ParseTestTileCase
{
    const char* name;
    const char* pieces[BUSTER_PARSE_TEST_TILE_PIECES];
    // A bit a piece: a declaration whose end parse_tile_end can't tell from the kinds alone, which stays in its tile with
    // the piece after it.
    uint32_t joins;
    // A tile is cut short, so the tiles' parses go to the unit as one.
    bool refused;
};

// parse_tile_end's cuts, and the parses by tiles: units given as their top-level declarations, each of which the tiles of
// a token must end at (but those a case says it can't tell, and the ones before an old-style definition's body, which
// are inside the piece), and tiles of 16 tokens at the first such end 16 tokens or more past each tile's start. Each
// piece's tokens are counted by a parse of the piece alone. The unit's parses by tiles then take those tiles
// (ParseStatistics.tiles) and give the unit's tree (parse_test_check_unit), without a refusal but where a case cuts a
// declaration short on purpose, which must give the same tree after it.
static uint32_t parse_test_tiles(const PPOptions* options, const char* directory)
{
    static const ParseTestTileCase cases[] =
    {
        { .name = "declarations and bodies",
          .pieces = { "int a;\n", "int f(void) { return 0; }\n", "struct S { int x; };\n", "typedef struct { int y; } T;\n", "T v = { 1 };\n",
                      "static int g(int b) { if (b) { return 1; } return 0; }\n", "enum E { A, B = 2 };\n", "union U { int i; float f; } u;\n",
                      "int m[2][2] = { { 1, 2 }, { 3, 4 } };\n", "_Static_assert(1, \"one\");\n", "extern int printf(const char*, ...);\n" } },
        { .name = "old-style definitions",
          .pieces = { "int k(a, b) int a; char b; { return a + b; }\n", "int after;\n", "typedef int U;\n", "int o(u) U u; { return u; }\n",
                      "int (p)(q) register int q; { return q; }\n", "long r(s, t) struct S* s; const long t; { return t; }\n", "int last;\n" } },
        { .name = "attributes before a brace",
          .pieces = { "struct __attribute__((packed)) { int x; } s1;\n", "struct __attribute__((packed)) __attribute__((aligned(4))) { int x; } s2;\n",
                      "void h(void) __attribute__((cold));\n", "__attribute__((noinline)) void h(void) { }\n",
                      "enum __attribute__((packed)) { P, Q } e1;\n", "__attribute__((unused)) static int w(void) { return 1; }\n", "int z;\n" } },
        { .name = "compound literals and pointers to functions",
          .pieces = { "int* p = (int[]){ 1, 2 };\n", "struct P { int x; } q = (struct P){ 1 }, r;\n", "int (*fp(int a))(int) { return 0; }\n",
                      "int (*table[2])(void) = { 0, 0 };\n", "void (*signal(int s, void (*f)(int)))(int);\n", "int y;\n" } },
        { .name = "a function that returns a pointer to an array",
          .pieces = { "int (*arr(void))[3] { return 0; }\n", "int x;\n", "int f2(void) { return 2; }\n" },
          .joins = 1u << 0 },
        { .name = "brackets deeper than a block",
          .pieces = { "int deep = " BUSTER_PARSE_TEST_DEEP(BUSTER_PARSE_TEST_DEEP(BUSTER_PARSE_TEST_DEEP("1"))) ";\n", "int shallow;\n",
                      "int f3(int c) { return " BUSTER_PARSE_TEST_DEEP(BUSTER_PARSE_TEST_DEEP(BUSTER_PARSE_TEST_DEEP("c"))) "; }\n", "int end;\n" } },
        { .name = "type names from tile to tile",
          .pieces = { "typedef int T1;\n", "T1 f1(T1 x) { T1 y = x; return y; }\n", "void f2(void) { typedef char T1; T1 c = 0; (void)c; }\n", "T1 after2;\n",
                      "int f3(void) { int T1 = 3; return T1; }\n", "T1 after3;\n", "typedef T1 T2, *T3;\n", "T2 f4(T3 t) { return *t; }\n",
                      "void f5(void) { typedef struct { T2 m; } T2; T2 l = { 0 }; (void)l; }\n", "T2 after5;\n" } },
        { .name = "an old-style parameter declared after an attribute",
          .pieces = { "int f(a) __attribute__((unused)) int a; { return 0; }\n", "int z;\n" },
          .refused = true },
        // A predeclared type's name declared again before and after a function the fallback takes: the unit's parse
        // leaves it ordinary, for the declaration before.
        { .name = "a predeclared type's name around the fallback's declaration",
          .pieces = { "typedef __int128 __int128_t;\n", "int f(int b) { return _Generic(b, int: 1, default: 2); }\n", "typedef __int128 __int128_t;\n",
                      "__int128_t after;\n" } },
        // By tiles of 64 tokens the second tile declares a predeclared type's name and is refused for its old-style
        // definition: the unit as one must read the name in the first tile's cast as the type it was before any tile
        // ran. (The last declaration, in a tile after, sends the unit as one to the scalar parser, which keeps the
        // meanings it is given.)
        { .name = "a refused tile that declared a predeclared type's name",
          .pieces = { "int f(int b) { return (int)(__int128_t)(b); }\n", "int p1(int x) { return x + 1; }\n", "int p2(int x) { return x + 2; }\n",
                      "int p3(int x) { return x + 3; }\n", "int p4(int x) { return x + 4; }\n", "typedef __int128 __int128_t;\n",
                      "int g(a) int a; { return a; }\n", "int p5(int x) { return x + 5; }\n", "int p6(int x) { return x + 6; }\n",
                      "int p7(int x) { return x + 7; }\n", "int p8(int x) { return x + 8; }\n", "__attribute__((unused)) typedef int W;\n" },
          .refused = true },
        { .name = "a refused tile whose block declared a predeclared type's name",
          .pieces = { "int f(int b) { return (int)(__uint128_t)(b); }\n", "int p1(int x) { return x + 1; }\n", "int p2(int x) { return x + 2; }\n",
                      "int p3(int x) { return x + 3; }\n", "int p4(int x) { return x + 4; }\n",
                      "int h(void) { typedef int __uint128_t; __uint128_t v = 1; return v; }\n", "int g(a) int a; { return a; }\n",
                      "int p5(int x) { return x + 5; }\n", "int p6(int x) { return x + 6; }\n", "int p7(int x) { return x + 7; }\n",
                      "__attribute__((unused)) typedef int W;\n" },
          .refused = true },
    };
    uint32_t failures = 0;
    ParseTestKernelTally tally = { 0 };
    static ParseTestUnits units;
    static char text[1 << 14];
    char path[4200];
    snprintf(path, sizeof(path), "%s/tiles.c", directory);
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const ParseTestTileCase* tiles = &cases[c];
        // Each piece's tokens, by a parse of its own, and the unit.
        uint32_t ends[BUSTER_PARSE_TEST_TILE_PIECES] = { 0 };
        uint32_t pieces = 0;
        uint32_t tokens = 0;
        size_t length = 0;
        bool valid = true;
        ParseTestOutcome ours;
        for (; pieces < BUSTER_PARSE_TEST_TILE_PIECES && tiles->pieces[pieces] != NULL; pieces += 1)
        {
            const size_t piece = strlen(tiles->pieces[pieces]);
            parse_test_write(path, tiles->pieces[pieces], piece);
            failures += parse_test_check_file(&units, path, options, &ours, &tally);
            tokens += units.parsers[0].tokens.count;
            ends[pieces] = tokens;
            memcpy(text + length, tiles->pieces[pieces], piece);
            length += piece;
        }
        parse_test_write(path, text, length);
        const uint32_t differences = parse_test_check_file(&units, path, options, &ours, &tally);
        failures += differences;
        const Parser* parser = &units.parsers[0];
        valid = differences == 0 && ours.errors == 0 && parser->tokens.count == tokens;
        // The cuts: by tiles of a token, every piece's end but a joined one's; by 16, the first of those that far.
        static const uint32_t wanted[2] = { 1, 16 };
        uint32_t expected_tiles = 0;
        for (uint32_t w = 0; valid && !tiles->refused && w < 2; w += 1)
        {
            uint32_t begin = 0;
            uint32_t piece = 0;
            uint32_t count = 0;
            while (valid && begin < tokens)
            {
                while (piece + 1 < pieces && (((tiles->joins >> piece) & 1) != 0 || ends[piece] - begin < wanted[w]))
                {
                    piece += 1;
                }
                const uint32_t end = parse_tile_end(parser->tokens.kinds, begin, tokens, wanted[w]);
                valid = end == ends[piece];
                if (!valid)
                {
                    printf("tiles: %s: a tile of %u tokens from token %u ends at %u, where the declarations' ends give %u\n", tiles->name, wanted[w], begin, end, ends[piece]);
                }
                begin = end;
                piece += 1;
                count += 1;
            }
            expected_tiles = w == 0 ? count : expected_tiles;
        }
        // The parses by tiles took those, or went to the unit as one where the case cuts a declaration short.
        // (A unit that goes to the scalar parser whole, as one with an old-style definition whose parameter's type only
        // the declarations before it decide, does so from its tiles too.)
        const ParseStatistics* by_token = &units.parsers[2].statistics;
        const bool refused = tiles->refused || parser->statistics.whole;
        const bool served = valid && by_token->tiles_refused == refused && units.parsers[3].statistics.tiles_refused == refused &&
                            (refused || by_token->tiles == expected_tiles);
        if (!served)
        {
            printf("tiles: %s: %u errors, %u tokens of the pieces' %u, %u tiles of a token (refused %d) where %u were expected (refused %d, the unit whole %d)\n",
                   tiles->name, ours.errors, parser->tokens.count, tokens, by_token->tiles, (int)by_token->tiles_refused, expected_tiles, (int)tiles->refused,
                   (int)parser->statistics.whole);
        }
        failures += served ? 0 : 1;
    }
    parse_test_units_release(&units);
    remove(path);
    printf("tiles: %u units by their top-level declarations, each tile's end where they end and each unit's tree by tiles the unit's: %u failures\n",
           (uint32_t)BUSTER_ARRAY_LENGTH(cases), failures);
    return failures;
}
#endif
// ---------------------------------------------------------------------------------------------------------------------
// The driver

// A figure of /proc/self/status (`key` with its colon, as "VmSize:"), in bytes, or 0 if it can't be read.
static uint64_t parse_test_status_bytes(const char* key)
{
    char text[8192];
    const int fd = open("/proc/self/status", O_RDONLY | O_CLOEXEC);
    const ssize_t length = fd >= 0 ? read(fd, text, sizeof(text) - 1) : -1;
    if (fd >= 0)
    {
        close(fd);
    }
    text[length > 0 ? length : 0] = 0;
    const char* at = strstr(text, key);
    return at != 0 ? 1024 * strtoull(at + strlen(key), 0, 10) : 0;
}

// The lowest free descriptor: one the run left open shows as a higher one.
static int parse_test_lowest_descriptor(void)
{
    const int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (fd >= 0)
    {
        close(fd);
    }
    return fd;
}

// Reads what a run printed to `capture` into `text`, and empties `capture` for the next run.
static void parse_test_read_capture(int capture, char* text, size_t capacity)
{
    const ssize_t length = pread(capture, text, capacity - 1, 0);
    text[length > 0 ? length : 0] = 0;
    if (ftruncate(capture, 0) != 0 || lseek(capture, 0, SEEK_SET) != 0)
    {
        text[0] = 0;
    }
}
#if !defined(BUSTER_UNIT) || BUSTER_UNIT == BUSTER_UNIT_FRONTEND
// Runs the driver on `arguments` (or with `preprocess`, -E's, run_preprocessor_command, whose arguments start with
// "-E") with its stderr in `capture` (an empty file, which it leaves empty), and what it printed in `text`. Returns its
// exit status.
static int parse_test_drive(char** arguments, int count, int capture, char* text, size_t capacity, bool preprocess)
{
    const int saved = dup(2);
    int result = -1;
    if (saved >= 0 && dup2(capture, 2) == 2)
    {
        result = preprocess ? run_preprocessor_command(count, arguments) : run_parse_command(count, arguments);
        dup2(saved, 2);
    }
    if (saved >= 0)
    {
        close(saved);
    }
    parse_test_read_capture(capture, text, capacity);
    return result;
}

// What the driver gets: a file with `text`, no file by the name, a directory, a file past what the preprocessor maps,
// or no argument at all.
typedef enum ParseTestDriverInput
{
    PARSE_TEST_DRIVER_TEXT,
    PARSE_TEST_DRIVER_MISSING,
    PARSE_TEST_DRIVER_DIRECTORY,
    PARSE_TEST_DRIVER_LARGE,
    PARSE_TEST_DRIVER_NOTHING,
} ParseTestDriverInput;

// The driver's cases: its input, an option before it (or none), and what it must do: its exit status and exactly what
// it prints (with %s for the input's path), or with `prefix`, what it prints first.
typedef struct ParseTestDriverCase ParseTestDriverCase;
struct ParseTestDriverCase
{
    ParseTestDriverInput input;
    const char* text;
    const char* option;
    int status;
    const char* message;
    bool prefix;
};

static const ParseTestDriverCase parse_test_driver_cases[] =
{
    { PARSE_TEST_DRIVER_TEXT, "int x;\n", 0, 0, "", false },
    { PARSE_TEST_DRIVER_TEXT, "", 0, 0, "", false },
    // Each located diagnostic with its source line, caret, highlighted range and fix-it insertion (#2376).
    { PARSE_TEST_DRIVER_TEXT, "int x\n", 0, 1, "%s:1:6: error: expected ';' after top level declarator\n    1 | int x\n      |      ^\n      |      ;\n", false },
    { PARSE_TEST_DRIVER_TEXT, "int x;\n", "--scalar", 1, "unknown argument: --scalar\nusage: compiler [-fsyntax-only] ", true },
    { PARSE_TEST_DRIVER_TEXT, "#error stop\n", 0, 1, "%s:1:2: error: stop\n    1 | #error stop\n      |  ^\n", false },
    { PARSE_TEST_DRIVER_TEXT, "#include \"driver-none.h\"\n", 0, 1, "%s:1:10: fatal error: 'driver-none.h' file not found\n    1 | #include \"driver-none.h\"\n      |          ^~~~~~~~~~~~~~~\n",
      false },
    { PARSE_TEST_DRIVER_MISSING, 0, 0, 1, "fatal error: can't read '%s': No such file or directory\n", false },
    { PARSE_TEST_DRIVER_DIRECTORY, 0, 0, 1, "fatal error: can't read '%s': Is a directory\n", false },
    { PARSE_TEST_DRIVER_LARGE, 0, 0, 1, "fatal error: can't read '%s': File too large\n", false },
    { PARSE_TEST_DRIVER_NOTHING, 0, 0, 1, "usage: compiler [-fsyntax-only] ", true },
    { PARSE_TEST_DRIVER_TEXT, "int x;\n", "--bogus", 1, "unknown argument: --bogus\nusage: compiler [-fsyntax-only] ", true },
    { PARSE_TEST_DRIVER_TEXT, "int asm, typeof; __typeof__(int) x; __asm__(\"\");\n", "-fno-gnu-keywords", 0, "", false },
    { PARSE_TEST_DRIVER_TEXT, "int asm, typeof; __typeof__(int) x; __asm__(\"\");\n", "-fno-asm", 0, "", false },
    { PARSE_TEST_DRIVER_TEXT, "_BitInt value;\n", "-std=c23", 1, "%s:1:8: error: expected '('\n    1 | _BitInt value;\n      |        ^\n", false },
    { PARSE_TEST_DRIVER_TEXT, "_ExtInt /* ignored */\nvalue;\n", "-std=c23", 1, "%s:1:8: error: expected '('\n    1 | _ExtInt /* ignored */\n      |        ^\n", false },
    { PARSE_TEST_DRIVER_TEXT, "typeof\nvalue;\n", "-std=c23", 1, "%s:2:1: error: expected '(' after 'typeof'\n    2 | value;\n      | ^\n", false },
    // Errors after a macro's expansion, placed after the invocation by its expansion history, which the driver records
    // only for its diagnostics (PPOptions.defer_history).
    { PARSE_TEST_DRIVER_TEXT, "#define DECL int x\nDECL\n", 0, 1, "%s:2:5: error: expected ';' after top level declarator\n    2 | DECL\n      |     ^\n      |     ;\n", false },
    { PARSE_TEST_DRIVER_TEXT, "#define END(a) a\nint y = END(1)\n", 0, 1, "%s:2:15: error: expected ';' after top level declarator\n    2 | int y = END(1)\n      |               ^\n      |               ;\n",
      false },
    // A warning, which the driver prints by preprocessing the unit again for its history: with code after it; and in a
    // unit of directives alone, whose output is empty, after a #if line of 300 expansions, for which the replay's history
    // grows while it runs (parse_test_driver_limits fails that growth too, which the empty output wouldn't show).
    { PARSE_TEST_DRIVER_TEXT, "#warning only\nint x;\n", 0, 0, "%s:1:2: warning: only [-W#warnings]\n    1 | #warning only\n      |  ^\n", false },
    { PARSE_TEST_DRIVER_TEXT,
      "#define A(x) x\n#define B A(1)+A(1)+A(1)+A(1)+A(1)+A(1)+A(1)+A(1)\n#define C B+B+B+B+B+B+B+B\n#define D C+C+C+C\n#if D\n#endif\n#warning only\n", 0, 0,
      "%s:7:2: warning: only [-W#warnings]\n    7 | #warning only\n      |  ^\n", false },
};

// Whether a run of case `c` did what it must.
static bool parse_test_driver_expected(const ParseTestDriverCase* c, const char* path, int status, const char* text)
{
    char expected[1024];
    snprintf(expected, sizeof(expected), c->message, path);
    return status == c->status && (c->prefix ? strncmp(text, expected, strlen(expected)) == 0 : strcmp(text, expected) == 0);
}

// Reads the file at `path` (a /proc file) into `text`, as much as fits.
static void parse_test_read_proc(const char* path, char* text, size_t capacity)
{
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    size_t length = 0;
    ssize_t got = fd >= 0 ? 1 : 0;
    while (got > 0 && length + 1 < capacity)
    {
        got = read(fd, text + length, capacity - 1 - length);
        length += got > 0 ? (size_t)got : 0;
    }
    if (fd >= 0)
    {
        close(fd);
    }
    text[length] = 0;
}

// Whether `other`, lines ending in '\n', has the line of `length` bytes at `line`.
static bool parse_test_has_line(const char* other, const char* line, size_t length)
{
    bool result = false;
    const char* at = other;
    while (!result && *at != 0)
    {
        const char* end = strchr(at, '\n');
        const size_t other_length = end != 0 ? (size_t)(end - at) : strlen(at);
        result = other_length == length && memcmp(at, line, length) == 0;
        at += other_length + (end != 0);
    }
    return result;
}

// Prints each line of `text` that `other` doesn't have, after `mark`.
static void parse_test_print_lines_missing(const char* text, const char* other, const char* mark)
{
    const char* at = text;
    while (*at != 0)
    {
        const char* end = strchr(at, '\n');
        const size_t length = end != 0 ? (size_t)(end - at) : strlen(at);
        if (!parse_test_has_line(other, at, length))
        {
            dprintf(STDOUT_FILENO, "driver:   %s: %.*s\n", mark, (int)length, at);
        }
        at += length + (end != 0);
    }
}

// What a probe's child prints to the standard output it shares with its parent when its run left the address space at
// `size` bytes, not `base` (`start` when the run began), or the lowest free descriptor at `after`, not `before` (#2089):
// the mappings and the descriptors that differ from the parent's. The parent waits for the child meanwhile, so its own
// are as they were at the fork; the child's standard error is `capture`, which the parent has open too.
static __attribute__((noinline)) void parse_test_report_residue(uint64_t base, uint64_t start, uint64_t size, int before, int after, int capture)
{
    static char parent_maps[1 << 18];
    static char child_maps[1 << 18];
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/maps", (int)getppid());
    parse_test_read_proc(path, parent_maps, sizeof(parent_maps));
    parse_test_read_proc("/proc/self/maps", child_maps, sizeof(child_maps));
    dprintf(STDOUT_FILENO, "driver: a child's run left VmSize %llu, not %llu (%llu when it began; VmStk %llu), the lowest free descriptor %d, not %d\n",
            (unsigned long long)size, (unsigned long long)base, (unsigned long long)start, (unsigned long long)parse_test_status_bytes("VmStk:"), after, before);
    parse_test_print_lines_missing(parent_maps, child_maps, "the parent's mapping, not the child's");
    parse_test_print_lines_missing(child_maps, parent_maps, "the child's mapping, not the parent's");
    for (int fd = 0; fd < 1024; fd += 1)
    {
        char parent_target[4096];
        char child_target[4096];
        snprintf(path, sizeof(path), "/proc/%d/fd/%d", (int)getppid(), fd == 2 ? capture : fd);
        const ssize_t parent_length = readlink(path, parent_target, sizeof(parent_target) - 1);
        snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
        const ssize_t child_length = readlink(path, child_target, sizeof(child_target) - 1);
        parent_target[parent_length > 0 ? parent_length : 0] = 0;
        child_target[child_length > 0 ? child_length : 0] = 0;
        if (strcmp(parent_target, child_target) != 0)
        {
            dprintf(STDOUT_FILENO, "driver:   descriptor %d: the parent's \"%s\", the child's \"%s\"\n", fd, parent_target, child_target);
        }
    }
}

// A run in a child whose address space may grow `limit` bytes past `base` (the parent's): its exit status (-1 if it
// didn't report), how far past `base` its address space grew, and whether it left the address space and the
// descriptors as they were. The child writes them to `shared`, a page both see.
typedef struct ParseTestProbe ParseTestProbe;
struct ParseTestProbe
{
    int status;
    uint64_t peak;
    bool clean;
    char text[1024];
};

// With `warm`, the run is in this process instead, and the caller restores its RLIMIT_AS and standard error after it.
// That run takes the frame and the observations a child's takes, from the same caller (out of line, so the frame is the
// same), so that the stack has grown as far as the children's runs take it. A child's run that reached further than any
// of the parent's grew the stack by a page, though it released everything, when the stack's lowest page boundary fell
// within the bytes it reached past them: run from parse_test_drive's frame, the parent's reached 64 bytes short of a
// child's, and the kernel offsets the stack's top at random within a page, so about one run in 64 of a file that went
// deeper than the files before it failed (#2089). The standard output is flushed first, so that what a child prints
// (parse_test_report_residue) follows what the parent printed.
static __attribute__((noinline, unused)) ParseTestProbe parse_test_probe(char** arguments, int count, int capture, uint64_t base, uint64_t limit, ParseTestProbe* shared, bool preprocess, bool warm)
{
    *shared = (ParseTestProbe){ .status = -1 };
    fflush(stdout);
    const pid_t child = warm ? 0 : fork();
    if (child == 0)
    {
        struct rlimit space;
        bool limited = getrlimit(RLIMIT_AS, &space) == 0 && base + limit <= space.rlim_max;
        space.rlim_cur = base + limit;
        limited = limited && setrlimit(RLIMIT_AS, &space) == 0 && dup2(capture, 2) == 2;
        const int before = parse_test_lowest_descriptor();
        const uint64_t start = parse_test_status_bytes("VmSize:");
        const int status = !limited ? -1 : preprocess ? run_preprocessor_command(count, arguments) : run_parse_command(count, arguments);
        const int after = parse_test_lowest_descriptor();
        shared->peak = parse_test_status_bytes("VmPeak:") - base;
        const uint64_t size = parse_test_status_bytes("VmSize:");
        shared->clean = size == base && after == before;
        shared->status = status;
        if (!warm && !shared->clean)
        {
            parse_test_report_residue(base, start, size, before, after, capture);
        }
        if (!warm)
        {
            _exit(0);
        }
    }
    int child_status = 0;
    pid_t waited = child;
    while (child > 0 && (waited = waitpid(child, &child_status, 0)) < 0 && errno == EINTR)
    {
    }
    ParseTestProbe result = *shared;
    result.status = warm || (child > 0 && waited == child && WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0) ? result.status : -1;
    parse_test_read_capture(capture, result.text, sizeof(result.text));
    return result;
}

// Checks a run with a limit: it either does the unlimited run's work (the compact fallbacks admit smaller address
// spaces) or refuses it with status 1 having said why (one fatal error), stays within the limit, and leaves the
// address space and the descriptors as they were.
static __attribute__((unused)) uint32_t parse_test_check_probe(const ParseTestProbe* probe, uint64_t limit, const char* name, int status,
                                                             const char* expected)
{
    const char* fatal = strstr(probe->text, "fatal error: ");
    const bool admitted = probe->status == status && strcmp(probe->text, expected) == 0;
    const bool refused = probe->status == 1 && fatal != 0 && strstr(fatal + 1, "fatal error: ") == 0;
    const bool failed = (admitted || refused) && probe->peak <= limit;
    const uint32_t result = !failed || !probe->clean;
    if (result != 0)
    {
        parse_test_report("driver: %s with %llu bytes of address space: status %d, peak %llu, %s, printed \"%s\"\n", name, (unsigned long long)limit,
                          probe->status, (unsigned long long)probe->peak, probe->clean ? "clean" : "left memory or a descriptor behind", probe->text);
    }
    return result;
}

// Every reservation and mapping a run of the driver on `arguments` makes, failed in turn, from the last to the first:
// a run stops at the first that fails, so in a child whose address space may grow a page less than a run reached, the
// last fails, and the child's peak is what the run had before it; a page less than that, the one before fails; and so
// on, a run each, down to the first.
// Whether `pointer` is in the bytes `arena` has room for, compared as integers: the arena is another mapping, which C's
// relational operators don't relate to the pointer's.
static bool parse_test_in_arena(const void* pointer, const Arena* arena)
{
    const uintptr_t address = (uintptr_t)pointer;
    const uintptr_t base = (uintptr_t)arena->base;
    return pointer != 0 && base != 0 && address >= base && address - base < arena->capacity;
}

// The diagnostics' place: as the address space says, wrong, or not checked (the host's hard RLIMIT_AS leaves no room for
// the limited run).
typedef enum ParseTestPlace
{
    PARSE_TEST_PLACE_RIGHT,
    PARSE_TEST_PLACE_WRONG,
    PARSE_TEST_PLACE_SKIPPED,
} ParseTestPlace;

// The least address space past the process's own that the limited run takes: under a finite RLIMIT_AS each arena admits
// a 128th of it (arena_address_share), here 512 MB, more than the large unit's columns take.
#define BUSTER_PARSE_TEST_PLACE_BYTES (64ull << 30)

// Whether a parse of `declarations` declarations puts its diagnostics where the address space says (#1279's review): in
// the tokens' arena where it is unbounded, and under a finite RLIMIT_AS in an arena of their own sized by the tokens
// converted, not by the tokens' bound, twice the output's, which would map 12 bytes more for each token of a large unit
// than it can use. Its meanings are in the tokens' arena either way. Run in a child, which sets its soft limit: none, where
// the hard limit allows that, for the unbounded run; for the limited one, 1 TiB past its address space, or the hard
// limit where that is lower but leaves BUSTER_PARSE_TEST_PLACE_BYTES. Where the hard limit allows neither, the run isn't
// checked.
static __attribute__((unused)) ParseTestPlace parse_test_diagnostic_place(uint32_t declarations, bool limited)
{
    // Zero where /proc or getrlimit fails, so that what follows reads defined values and the run reports a wrong place.
    struct rlimit space = {
        .rlim_cur = 0,
        .rlim_max = 0,
    };
    const uint64_t base = parse_test_status_bytes("VmSize:");
    bool result = base != 0 && getrlimit(RLIMIT_AS, &space) == 0;
    const uint64_t hard = space.rlim_max == RLIM_INFINITY ? UINT64_MAX : (uint64_t)space.rlim_max;
    const uint64_t wanted = base + (1ull << 40);
    // The run without a limit lifts the soft one, which a finite hard one forbids.
    const bool skipped = result && (limited ? hard < base + BUSTER_PARSE_TEST_PLACE_BYTES : space.rlim_max != RLIM_INFINITY);
    space.rlim_cur = !limited ? RLIM_INFINITY : wanted < hard ? wanted : hard;
    result = result && !skipped && setrlimit(RLIMIT_AS, &space) == 0;
    const uint64_t bytes = (uint64_t)declarations * 8 + 1;
    char* source = result ? malloc(bytes) : 0;
    for (uint32_t i = 0; source != 0 && i < declarations; i += 1)
    {
        memcpy(source + (uint64_t)i * 8, "int x;\n ", 8);
    }
    InternTable table = { 0 };
    Preprocessor pp = { 0 };
    Parser parser = { 0 };
    const PPOptions options = { .language = { .standard = 2017, .gnu = true }, .no_standard_includes = true };
    const ParseOptions parsing = { 0 };
    result = source != 0 && intern_initialize(&table) && pp_initialize(&pp, &options, &table) && parse_initialize(&parser, &parsing, options.language) &&
             pp_run_source(&pp, "diagnostic-place.c", (const uint8_t*)source, (uint32_t)(bytes - 1));
    // Repeated `int x;` is valid C (tentative definitions), so the parse succeeds without a diagnostic.
    result = result && parse_translation_unit(&parser, &pp) && parser.diagnostic_count == 0 && parser.tokens.count == 3 * declarations;
    const Arena* own = &parser.columns[8];
    const Arena* tokens = &parser.columns[0];
    const bool in_tokens = parse_test_in_arena(parser.diagnostics, tokens);
    const bool in_own = parse_test_in_arena(parser.diagnostics, own);
    const uint64_t needed = ((uint64_t)parser.tokens.count + 16 + 2 * BUSTER_PARSE_TOKEN_PADDING) * sizeof(ParseDiagnostic) + 64;
    result = result && parse_test_in_arena(parser.meanings.meanings, tokens) && parser.diagnostic_capacity == parser.tokens.count + 16 &&
             (limited ? in_own && !in_tokens && own->requested_capacity == needed : in_tokens && !in_own);
    parse_release(&parser);
    pp_release(&pp);
    intern_release(&table);
    free(source);
    return skipped ? PARSE_TEST_PLACE_SKIPPED : result ? PARSE_TEST_PLACE_RIGHT : PARSE_TEST_PLACE_WRONG;
}

// parse_test_diagnostic_place in a child each, unbounded and limited: a small unit and a large one (786,432 tokens).
static uint32_t parse_test_diagnostic_places(void)
{
    uint32_t failures = 0;
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer) || __has_feature(memory_sanitizer)
    printf("parser: the diagnostics' place under RLIMIT_AS isn't checked under a sanitizer, whose shadow takes the address space\n");
#else
    static const uint32_t sizes[] = { 1, 1u << 18 };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(sizes); i += 1)
    {
        for (uint32_t limited = 0; limited < 2; limited += 1)
        {
            const pid_t child = fork();
            if (child == 0)
            {
                _exit((int)parse_test_diagnostic_place(sizes[i], limited != 0));
            }
            int status = 0;
            pid_t waited = child;
            while (child > 0 && (waited = waitpid(child, &status, 0)) < 0 && errno == EINTR)
            {
            }
            const int place = child > 0 && waited == child && WIFEXITED(status) ? WEXITSTATUS(status) : PARSE_TEST_PLACE_WRONG;
            const bool passed = place == PARSE_TEST_PLACE_RIGHT || place == PARSE_TEST_PLACE_SKIPPED;
            if (place == PARSE_TEST_PLACE_SKIPPED)
            {
                printf("parser: %u declarations %s: not checked, the hard RLIMIT_AS %s\n", sizes[i], limited != 0 ? "under a finite RLIMIT_AS" : "without a limit",
                       limited != 0 ? "leaves less than 64 GiB past the address space" : "is finite");
            }
            if (!passed)
            {
                parse_test_report("parser: %u declarations %s: the diagnostics aren't where the address space puts them\n", sizes[i],
                                  limited != 0 ? "under a finite RLIMIT_AS" : "without a limit");
            }
            failures += !passed;
        }
    }
#endif
    return failures;
}

// The places of __clang__'s _Clang reading (parse_clang_scope_numbers) and the expansion history they ask for (#628): with
// the history deferred, as the drivers have it, a unit whose macros' numbers follow commas in calls' arguments and that has
// no `[[` keeps it deferred, where every such unit replayed its preprocessing for it; one with a `[[` before
// such a comma asks for it, as an attribute list's comma may be one.
static uint32_t parse_test_clang_places_history(void)
{
    // Each source and whether its history stays deferred: a macro's number after a comma is a place only past the unit's
    // first `[[`, as the vector path's mask has it within a block of 64 tokens.
    static const char* const sources[] =
    {
        "#define N 1\n#define M 2\nint f(int, int);\nint g(void) { return f(M, N) + f(2, N); }\n",
        "#define N 1\n[[deprecated]] int a;\nint f(int, int);\nint g(void) { return f(2, N); }\n",
        "#define N 1\nint f(int, int);\nint g(void) { return f(2, N); }\n[[deprecated]] int a;\n",
        "#define N 1\nint f(int, int);\nint g(void) { return f(2, N); }\n[[deprecated]] int a;\nint h(void) { return f(3, N); }\n",
    };
    static const bool deferred_sources[] = { true, false, true, false };
    uint32_t failures = 0;
    for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(sources); s += 1)
    {
        const PPOptions options =
        {
            .language = { .standard = 2023, .gnu = true },
            .defer_history = true,
            .quiet = true,
            .no_standard_includes = true,
        };
        const ParseOptions parse_options = { 0 };
        static InternTable table;
        static Preprocessor pp;
        static Parser parser;
        table = (InternTable){ 0 };
        pp = (Preprocessor){ 0 };
        parser = (Parser){ 0 };
        const bool ready = intern_initialize(&table) && pp_initialize(&pp, &options, &table) && parse_initialize(&parser, &parse_options, options.language) &&
                           pp_run_source(&pp, "places.c", (const uint8_t*)sources[s], strlen(sources[s])) && pp.history_deferred &&
                           parse_translation_unit(&parser, &pp);
        const bool deferred = deferred_sources[s];
        const bool passed = ready && pp.history_deferred == deferred && (pp.history_replay == NULL) == deferred;
        if (!passed)
        {
            parse_test_report("parser: __clang__'s places, source %u: the history is %s, not %s\n", s,
                              pp.history_deferred ? "deferred" : "recorded", deferred ? "deferred" : "recorded");
        }
        failures += !passed;
        parse_release(&parser);
        pp_release(&pp);
        intern_release(&table);
    }
    return failures;
}

static uint32_t parse_test_driver_limits(char** arguments, int count, int capture, ParseTestProbe* shared, const char* name, bool preprocess)
{
    uint32_t failures = 0;
#if __has_feature(thread_sanitizer)
    // ThreadSanitizer maps shadow for the memory a run maps and keeps it, so the address space neither returns to its base
    // nor bounds the run's own reservations. The other detectors' builds and the plain ones check them.
    (void)arguments;
    (void)count;
    (void)capture;
    (void)shared;
    (void)preprocess;
    printf("driver: %s: reservations failed in turn aren't checked under ThreadSanitizer, whose shadow grows the address space\n", name);
#else
    char text[1024];
    // A run without a limit; the same run here through a child's frame and observations, with its limit, which grows the
    // stack as far as the children's runs take it (parse_test_probe); and one in a child, for its peak.
    const int status = parse_test_drive(arguments, count, capture, text, sizeof(text), preprocess);
    struct rlimit space;
    const int errors = dup(2);
    const bool saved = errors >= 0 && getrlimit(RLIMIT_AS, &space) == 0;
    const uint64_t warm_base = parse_test_status_bytes("VmSize:");
    const ParseTestProbe warm = saved ? parse_test_probe(arguments, count, capture, warm_base, 1ull << 46, shared, preprocess, true) : (ParseTestProbe){ .status = -1 };
    const bool restored = saved && setrlimit(RLIMIT_AS, &space) == 0 && dup2(errors, 2) == 2;
    if (errors >= 0)
    {
        close(errors);
    }
    const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
    const uint64_t base = parse_test_status_bytes("VmSize:");
    const ParseTestProbe whole = parse_test_probe(arguments, count, capture, base, 1ull << 46, shared, preprocess, false);
    const bool warmed = restored && warm.status == status && strcmp(warm.text, text) == 0;
    const bool same = warmed && whole.status == status && strcmp(whole.text, text) == 0 && whole.clean && whole.peak != 0 && base != 0;
    if (!warmed)
    {
        parse_test_report("driver: %s: a run through a child's frame here gave status %d and \"%s\"%s, not %d and \"%s\"\n", name, warm.status, warm.text,
                          restored ? "" : " (its limit or standard error not restored)", status, text);
    }
    else if (!same)
    {
        parse_test_report("driver: %s: a run in a child gave status %d and \"%s\" (peak %llu, %s), not %d and \"%s\"\n", name, whole.status, whole.text,
                          (unsigned long long)whole.peak, whole.clean ? "clean" : "left memory or a descriptor behind", status, text);
    }
    failures += !same;
    uint32_t runs = 0;
    uint64_t peak = whole.peak;
    while (failures == 0 && peak > page && runs < 4096)
    {
        // A refused run's peak steps the limit below the reservation that failed; an admitted one (a refused
        // reservation can retry compact, so the run can still finish) halves it, which reaches each tier in turn.
        const uint64_t limit = peak - page;
        const ParseTestProbe probe = parse_test_probe(arguments, count, capture, base, limit, shared, preprocess, false);
        failures += parse_test_check_probe(&probe, limit, name, status, text);
        peak = strstr(probe.text, "fatal error: ") != 0 ? probe.peak : (probe.peak + 1) / 2;
        runs += 1;
    }
    failures += runs >= 4096;
    printf("driver: %s: %u reservations and mappings failed in turn, each reported and released\n", name, runs);
#endif
    return failures;
}

// The driver (run_parse_command, the compiler's default command): each case's status and text, 16 runs of each that
// must leave the process's address space and descriptors as they were, and every reservation of a run on a valid and
// an invalid file, and on files with a warning, whose replay for the history fails too, failed in turn
// (parse_test_driver_limits).
static uint32_t parse_test_driver(const char* directory)
{
    uint32_t failures = 0;
    enum { CASES = BUSTER_ARRAY_LENGTH(parse_test_driver_cases) };
    char paths[CASES][4096];
    char capture_path[4096];
    snprintf(capture_path, sizeof(capture_path), "%s/driver-stderr", directory);
    const int capture = open(capture_path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    failures += capture < 0;
    for (uint32_t c = 0; c < CASES; c += 1)
    {
        const ParseTestDriverCase* driver_case = &parse_test_driver_cases[c];
        snprintf(paths[c], sizeof(paths[c]), "%s/driver-%u.c", directory, c);
        if (driver_case->input == PARSE_TEST_DRIVER_TEXT)
        {
            failures += !parse_test_write(paths[c], driver_case->text, strlen(driver_case->text));
        }
        else if (driver_case->input == PARSE_TEST_DRIVER_DIRECTORY)
        {
            failures += mkdir(paths[c], 0700) != 0;
        }
        else if (driver_case->input == PARSE_TEST_DRIVER_LARGE)
        {
            // A sparse file one byte past the preprocessor's limit: nothing is written or mapped.
            const int fd = open(paths[c], O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
            failures += fd < 0 || ftruncate(fd, (off_t)(UINT32_MAX - BUSTER_C_TOKENIZER_OUTPUT_SLACK) + 1) != 0;
            if (fd >= 0)
            {
                close(fd);
            }
        }
    }
    ParseTestProbe* shared = mmap(0, sizeof(ParseTestProbe), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    failures += shared == MAP_FAILED;
    // Each case once to warm up (the stack, the C library's first calls), then 16 times each.
    uint64_t base = 0;
    int lowest = -1;
    uint32_t runs = 0;
    for (uint32_t round = 0; failures == 0 && round < 17; round += 1)
    {
        for (uint32_t c = 0; c < CASES; c += 1)
        {
            const ParseTestDriverCase* driver_case = &parse_test_driver_cases[c];
            char* arguments[2];
            int count = 0;
            if (driver_case->option != 0)
            {
                arguments[count] = (char*)driver_case->option;
                count += 1;
            }
            if (driver_case->input != PARSE_TEST_DRIVER_NOTHING)
            {
                arguments[count] = paths[c];
                count += 1;
            }
            char text[1024];
            const int status = parse_test_drive(arguments, count, capture, text, sizeof(text), false);
            const bool expected = parse_test_driver_expected(driver_case, paths[c], status, text);
            const uint64_t size = parse_test_status_bytes("VmSize:");
            const int descriptor = parse_test_lowest_descriptor();
            const bool clean = round == 0 || (size == base && descriptor == lowest);
            if (!expected || !clean)
            {
                parse_test_report("driver: case %u (%s%s%s), run %u: status %d, %s, printed \"%s\"\n", c, driver_case->option != 0 ? driver_case->option : "",
                                  driver_case->option != 0 ? " " : "", driver_case->input == PARSE_TEST_DRIVER_NOTHING ? "no file" : paths[c], round, status,
                                  clean ? "clean" : "left memory or a descriptor behind", text);
                failures += 1;
            }
            runs += round != 0;
        }
        if (round == 0)
        {
            base = parse_test_status_bytes("VmSize:");
            lowest = parse_test_lowest_descriptor();
        }
    }
    printf("driver: %u cases, %u runs: the expected statuses and messages, nothing left behind\n", (unsigned)CASES, runs);
    // An invalid SOURCE_DATE_EPOCH: the preprocessor's setup fails with a fatal error, which `parse` and -E must print
    // alone, though they defer the history's diagnostics (#412's review).
    char epoch[256] = { 0 };
    const char* had = getenv("SOURCE_DATE_EPOCH");
    if (had != 0)
    {
        snprintf(epoch, sizeof(epoch), "%s", had);
    }
    for (uint32_t preprocess = 0; failures == 0 && preprocess < 2; preprocess += 1)
    {
        char* arguments[] = { (char*)"-E", (char*)"-o", (char*)"/dev/null", paths[0] };
        char text[1024];
        setenv("SOURCE_DATE_EPOCH", "invalid", 1);
        const int status = parse_test_drive(preprocess != 0 ? arguments : arguments + 3, preprocess != 0 ? 4 : 1, capture, text, sizeof(text), preprocess != 0);
        if (had != 0)
        {
            setenv("SOURCE_DATE_EPOCH", epoch, 1);
        }
        else
        {
            unsetenv("SOURCE_DATE_EPOCH");
        }
        if (status != 1 || strcmp(text, "fatal error: invalid SOURCE_DATE_EPOCH: expected a nonnegative decimal integer in range\n") != 0)
        {
            parse_test_report("driver: %s with an invalid SOURCE_DATE_EPOCH: status %d, printed \"%s\"\n", preprocess != 0 ? "-E" : "parse", status, text);
            failures += 1;
        }
    }
    if (failures == 0)
    {
        char* valid[] = { paths[0] };
        char* invalid[] = { paths[2] };
        char* warned[] = { paths[CASES - 2] };
        char* warned_empty[] = { paths[CASES - 1] };
        failures += parse_test_driver_limits(valid, 1, capture, shared, "a valid file", false);
        failures += parse_test_driver_limits(invalid, 1, capture, shared, "an invalid file", false);
        failures += parse_test_driver_limits(warned, 1, capture, shared, "a file with a warning", false);
        failures += parse_test_driver_limits(warned_empty, 1, capture, shared, "a warning and directives alone", false);
        // -E prints the warnings the same way, its status pp_run's (to /dev/null).
        char* preprocess_warned[] = { (char*)"-E", (char*)"-o", (char*)"/dev/null", paths[CASES - 2] };
        char* preprocess_warned_empty[] = { (char*)"-E", (char*)"-o", (char*)"/dev/null", paths[CASES - 1] };
        failures += parse_test_driver_limits(preprocess_warned, 4, capture, shared, "-E of a file with a warning", true);
        failures += parse_test_driver_limits(preprocess_warned_empty, 4, capture, shared, "-E of a warning and directives alone", true);
    }
    if (shared != MAP_FAILED)
    {
        munmap(shared, sizeof(ParseTestProbe));
    }
    for (uint32_t c = 0; c < CASES; c += 1)
    {
        if (parse_test_driver_cases[c].input == PARSE_TEST_DRIVER_DIRECTORY)
        {
            rmdir(paths[c]);
        }
        else
        {
            unlink(paths[c]);
        }
    }
    if (capture >= 0)
    {
        close(capture);
    }
    unlink(capture_path);
    return failures;
}

// ---------------------------------------------------------------------------------------------------------------------
// The command

// `test-parser [--clang [PATH] [--clang-server PATH [--differential]]] [--mutations N] [--seed N] [--keep] [--reports N]
// [options] [file or directory...]`, with -E's options for the files; --reports sets how many differences the checks
// print (200).
static int run_parser_tests(int argument_count, char** arguments)
{
    // SOURCE_DATE_EPOCH fixed where it isn't set, so that the compilers' runs it compares with can be kept
    // (oracle_epoch_begin, oracle_cache.c).
    const bool epoch = oracle_epoch_begin();
    uint32_t failures = 0;
    const char* clang = 0;
    // --clang-server PATH: clang's oracle runs through tools/clang-server (oracle_serve, oracle_cache.c), with
    // --differential each also run as before and compared.
    const char* clang_server = 0;
    bool differential = false;
    uint64_t mutations = 0;
    uint64_t seed = 1;
    bool keep = false;
    const char* print_tree = 0;
    bool explain = false;
    uint64_t streams = 2000;
    uint32_t first_line = 0;
    uint32_t last_line = UINT32_MAX;
    bool files_only = false;
    char** rest = malloc(sizeof(char*) * ((size_t)argument_count + 2));
    int rest_count = 0;
    const char** clang_arguments = malloc(sizeof(char*) * ((size_t)argument_count + 2));
    uint32_t clang_argument_count = 0;
    char** inputs = malloc(sizeof(char*) * ((size_t)argument_count + 1));
    uint32_t input_count = 0;
    bool valid = rest != 0 && clang_arguments != 0 && inputs != 0;
    for (int i = 0; valid && i < argument_count; i += 1)
    {
        const char* argument = arguments[i];
        if (strcmp(argument, "--clang") == 0)
        {
            const bool path = i + 1 < argument_count && arguments[i + 1][0] != '-' && strchr(arguments[i + 1], '/') != 0 && strstr(arguments[i + 1], "clang") != 0;
            clang = path ? arguments[i + 1] : "clang";
            i += path;
        }
        else if (strcmp(argument, "--clang-server") == 0 && i + 1 < argument_count)
        {
            clang_server = arguments[i + 1];
            i += 1;
        }
        else if (strcmp(argument, "--differential") == 0)
        {
            differential = true;
        }
        else if (strcmp(argument, "--mutations") == 0 && i + 1 < argument_count)
        {
            mutations = strtoull(arguments[i + 1], 0, 10);
            i += 1;
        }
        else if (strcmp(argument, "--seed") == 0 && i + 1 < argument_count)
        {
            seed = strtoull(arguments[i + 1], 0, 10);
            i += 1;
        }
        else if (strcmp(argument, "--keep") == 0)
        {
            keep = true;
        }
        else if (strcmp(argument, "--files-only") == 0)
        {
            files_only = true;
        }
        else if (strcmp(argument, "--print-tree") == 0 && i + 1 < argument_count)
        {
            print_tree = arguments[i + 1];
            i += 1;
            if (i + 2 < argument_count && arguments[i + 1][0] >= '0' && arguments[i + 1][0] <= '9')
            {
                first_line = (uint32_t)strtoul(arguments[i + 1], 0, 10);
                last_line = (uint32_t)strtoul(arguments[i + 2], 0, 10);
                i += 2;
            }
        }
        else if (strcmp(argument, "--explain") == 0)
        {
            explain = true;
        }
        else if (strcmp(argument, "--streams") == 0 && i + 1 < argument_count)
        {
            streams = strtoull(arguments[i + 1], 0, 10);
            i += 1;
        }
        else if (strcmp(argument, "--reports") == 0 && i + 1 < argument_count)
        {
            parse_test_report_budget = (uint32_t)strtoul(arguments[i + 1], 0, 10);
            i += 1;
        }
        else if (argument[0] != '-')
        {
            inputs[input_count] = arguments[i];
            input_count += 1;
        }
        else
        {
            // -E's options go to both preprocessors; our own valued options and --scalar stay on our side.
            rest[rest_count] = arguments[i];
            rest_count += 1;
            if (pp_own_option_with_value(argument) && i + 1 < argument_count)
            {
                rest[rest_count] = arguments[i + 1];
                rest_count += 1;
                i += 1;
            }
            else if (strcmp(argument, "--scalar") != 0)
            {
                // Everything but our own options goes to clang too.
                const bool takes = (strcmp(argument, "-I") == 0 || strcmp(argument, "-D") == 0 || strcmp(argument, "-U") == 0 || strcmp(argument, "-isystem") == 0 ||
                                    strcmp(argument, "-include") == 0 || strcmp(argument, "-iquote") == 0 || strcmp(argument, "-idirafter") == 0 ||
                                    strcmp(argument, "-x") == 0 || strcmp(argument, "-target") == 0) && i + 1 < argument_count;
                clang_arguments[clang_argument_count] = argument;
                clang_argument_count += 1;
                if (takes)
                {
                    rest[rest_count] = arguments[i + 1];
                    rest_count += 1;
                    clang_arguments[clang_argument_count] = arguments[i + 1];
                    clang_argument_count += 1;
                    i += 1;
                }
            }
        }
    }
    // The options, through -E's parser, with a placeholder input.
    PPOptions options;
    Arena arena = arena_reserve(1ull << 26);
    const char* placeholder;
    const char* output;
    bool markers;
    rest[rest_count] = "placeholder.c";
    valid = valid && pp_parse_options(rest_count + 1, rest, &options, &arena, &placeholder, &output, &markers);
    char standard[32];
    snprintf(standard, sizeof(standard), "-std=%s%u", options.language.gnu ? "gnu" : "c", options.language.standard % 100);
    clang_arguments[clang_argument_count] = standard;
    clang_argument_count += valid;
    char directory[4096];
    const char* temporary = oracle_temporary_directory();
    snprintf(directory, sizeof(directory), "%s/buster-test-parser-XXXXXX", temporary);
    // --files-only leaves out the checks without input, which only a run with files may do without. The server stands
    // for --clang's clang.
    valid = valid && (!files_only || input_count != 0);
    valid = valid && (clang_server == 0 || clang != 0);
    valid = valid && mkdtemp(directory) != 0;
    if (!valid)
    {
        printf("usage: test-parser [--clang [PATH] [--clang-server PATH [--differential]]] [--mutations N] [--seed N] [--keep] [--reports N] [--files-only] [--print-tree FILE [FIRST LAST]] [-E's options] [file or directory...]\n");
        failures += 1;
    }
    else if (print_tree != 0)
    {
        failures += parse_test_print_tree(print_tree, &options, first_line, last_line);
        rmdir(directory);
    }
    else
    {
        // The process's oracle cache, set up before any part runs clang through it (oracle_cache.c, #542), and its
        // clang server, which takes --clang's runs.
        OracleCache* oracle = oracle_cache();
        if (clang_server != 0)
        {
            oracle_serve(clang_server, clang, differential);
        }
        if (!files_only)
        {
            failures += parse_test_check_postorder_self(&arena);
            failures += parse_test_workspace_budget();
            failures += parse_test_diagnostic_places();
            failures += parse_test_clang_places_history();
            failures += parse_test_check_k6_tables();
            failures += parse_test_deep_bracket_clamps();
            failures += parse_test_check_role_chains();
            failures += parse_test_check_handoff(options.language, seed);
            failures += parse_test_check_snippets(directory, clang);
            failures += clang != 0 ? parse_test_check_oracle(directory, clang) : 0;
            failures += parse_test_check_fixtures(directory);
            failures += parse_test_check_long_declarations(directory);
            failures += parse_test_check_resumed(directory);
        }
        if (input_count == 0)
        {
            // The generated inputs, with -E's options but no includes.
            PPOptions plain = options;
            plain.no_standard_includes = true;
            plain.include_count = 0;
            failures += parse_test_streams(streams, seed, &plain, directory, keep);
            failures += parse_test_borrowed_scratch(&plain, directory, seed);
            failures += parse_test_reused_scratch(&plain, directory, streams < 256 ? streams : 256, seed);
            failures += parse_test_alignments(0, &plain, directory);
            failures += parse_test_nesting(&plain, directory);
            failures += parse_test_tiles(&plain, directory);
            failures += parse_test_driver(directory);
        }
        char** files = malloc(sizeof(char*) * (1u << 20));
        uint32_t file_count = 0;
        for (uint32_t i = 0; i < input_count; i += 1)
        {
            file_count = parse_test_collect(inputs[i], files, file_count, 1u << 20);
        }
        if (file_count != 0 && explain)
        {
            failures += parse_test_explain(files, file_count, &options);
        }
        else if (file_count != 0)
        {
            failures += parse_test_files(files, file_count, &options, clang_arguments, clang_argument_count, clang);
        }
        if (file_count != 0 && mutations != 0)
        {
            failures += parse_test_mutations(files, file_count, &options, clang_arguments, clang_argument_count, clang, mutations, seed, directory, keep);
        }
        else if (mutations != 0)
        {
            printf("--mutations needs files\n");
            failures += 1;
        }
        for (uint32_t i = 0; i < file_count; i += 1)
        {
            free(files[i]);
        }
        free(files);
        if (!keep)
        {
            rmdir(directory);
        }
        oracle_cache_report(oracle, "test-parser");
        failures += !oracle_serve_end("test-parser");
    }
    printf("test-parser: %s\n", failures == 0 ? "passed" : "FAILED");
    arena_release(&arena);
    free(rest);
    free(clang_arguments);
    free(inputs);
    const int returned = failures == 0 ? 0 : 1;
    oracle_epoch_end(epoch);
    return returned;
}
#endif
