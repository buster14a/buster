// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The receipt of a change that only moves code: whether everything that docs/structure.md, "The move", asks for was shown, for
// one base and one tree, and with a good result (docs/commands/receipt.md):
//
//   receipt check DIR --base-commit COMMIT --base-tree TREE --tree TREE [--root DIR]
//   receipt queue STEPS.tsv [--files LIST --base-commit COMMIT] [--root DIR]
//   receipt need COMMIT [--root DIR]
//   receipt run REPORT KIND ITEM COMMAND...
//   receipt make DIR BASE [RENAMED PATCH] HEAD
//   receipt --self-test
//
// DIR is a record of buster-performance. Its receipt.txt names the revisions and each report with its SHA-256. The reports are
// what the tools print, and hold their results in lines that begin with `evidence` (Evidence, below). `check` reads them again
// and compares them with a list of its own: what has to be there doesn't come from the reports. It refuses what is missing,
// there twice or not on the list, a report that has changed, one of another base or tree, a program or a corpus whose hash is
// missing or differs between two reports, and a result that isn't good.
//
// The pairs are fixed. Only machine code is compared with the renamed parent, which is the base with the patch that gives the
// programs' names their new form, and `check` makes that tree itself. All else is compared with the unchanged base. A change that
// renames no program says so (`renamed nothing`), and then its machine code is compared with the unchanged base as well.
//
// Each entry of the inventory has one category (Category): shown in the queue by its steps, shown before by a report, or run only
// under a condition, which `ways` names. An entry without one is refused. `queue` holds the steps of a candidate's run to that:
// a job that succeeded says nothing of a step that it skipped. STEPS.tsv has a line `step`, job, its conclusion, step and its
// conclusion for each step, tab-separated. LIST has the candidate's changed files, and COMMIT is what it starts from: if it moves
// nothing, by its map and its lists of names (moves.h), `queue` only informs.
//
// What it can't show is that the reports are genuine. Whoever reviews the pull request looks at that.
//
// `need` says whether the tree in DIR needs a receipt against the commit that it starts from (moves.h).
//
// Exit status: 0 good, or none needed, 1 needed, or refused with a line for each reason, 2 a wrong use or an input that can't be read.
//
// Layout: Lines and Problems; Evidence, which reads the reports; the list of what has to be there; the receipt's own file and
// `check`; the inventory's categories and `queue`; `run` and `make`; the self-test; main. It is CI tooling outside the compile
// path and has no vector path.

#define _GNU_SOURCE
#include "../dev/corpora.h"
#include "../dev/hot_functions.h"
#include "moves.h"

#define BUSTER_RECEIPT_WORDS 12u

typedef struct Problems Problems;
struct Problems
{
    uint32_t count;
    bool quiet;
    char text[4096]; // of all of them, for the self-test
};

__attribute__((format(printf, 2, 3))) static void problem(Problems* problems, const char* format, ...)
{
    const size_t used = strlen(problems->text);
    va_list arguments;
    va_start(arguments, format);
    if (used < sizeof(problems->text) - 1u)
    {
        vsnprintf(problems->text + used, sizeof(problems->text) - used, format, arguments);
    }
    va_end(arguments);
    if (!problems->quiet)
    {
        printf("receipt: ");
        va_start(arguments, format);
        vprintf(format, arguments);
        va_end(arguments);
        printf("\n");
    }
    problems->count += 1u;
}

__attribute__((format(printf, 1, 2))) static char* text_of(const char* format, ...)
{
    char* text = NULL;
    va_list arguments;
    va_start(arguments, format);
    if (vasprintf(&text, format, arguments) < 0)
    {
        fputs("receipt: out of memory\n", stderr);
        exit(2);
    }
    va_end(arguments);
    return text;
}

typedef struct Lines Lines;
struct Lines
{
    char** items;
    uint32_t count;
};

static void lines_add(Lines* lines, char* line)
{
    char** items = realloc(lines->items, (lines->count + 1u) * sizeof(char*));
    if (items == NULL)
    {
        fputs("receipt: out of memory\n", stderr);
        exit(2);
    }
    items[lines->count] = line;
    lines->items = items;
    lines->count += 1u;
}

// The lines of a file, or false if it can't be read.
static bool lines_read(const char* path, Lines* lines)
{
    FILE* const file = fopen(path, "r");
    char* line = NULL;
    size_t capacity = 0u;
    while (file != NULL && getline(&line, &capacity, file) >= 0)
    {
        line[strcspn(line, "\n")] = '\0';
        lines_add(lines, text_of("%s", line));
    }
    free(line);
    const bool read = file != NULL && ferror(file) == 0;
    if (file != NULL)
    {
        fclose(file);
    }
    return read;
}

static bool lines_have(const Lines* lines, const char* wanted)
{
    bool found = false;
    for (uint32_t i = 0u; i < lines->count && !found; i += 1u)
    {
        found = strcmp(lines->items[i], wanted) == 0;
    }
    return found;
}

// The words of a line, with the last one taking what is left.
static uint32_t words_of(const char* line, char* words[BUSTER_RECEIPT_WORDS])
{
    char* const copy = text_of("%s", line);
    uint32_t count = 0u;
    for (char* word = strtok(copy, " "); word != NULL && count < BUSTER_RECEIPT_WORDS; word = strtok(NULL, " "))
    {
        words[count] = word;
        count += 1u;
    }
    return count;
}

static bool is_hash(const char* text, size_t digits)
{
    return strlen(text) == digits && strspn(text, "0123456789abcdef") == digits;
}

// A name that stands in a shell command and in a path: no directory, and nothing that a shell reads.
static bool is_plain(const char* text)
{
    return text[0] != '\0' && text[0] != '.' && text[0] != '-' && strspn(text, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._+-") == strlen(text);
}

// The first line that a command prints, or an empty text if it fails.
static char* asked(const char* command)
{
    FILE* const stream = popen(command, "r");
    char* line = NULL;
    size_t capacity = 0u;
    const bool read = stream != NULL && getline(&line, &capacity, stream) >= 0;
    const bool good = stream != NULL && pclose(stream) == 0 && read;
    char* const answer = text_of("%.*s", good ? (int)strcspn(line, "\n") : 0, good ? line : "");
    free(line);
    return answer;
}

// ---------------------------------------------------------------------------
// The evidence
// ---------------------------------------------------------------------------

// A report ends with what it saw and what came out, a line for each:
//
//   evidence base COMMIT TREE                    what was compared, if anything was
//   evidence head COMMIT TREE
//   evidence toolchain NAME HASH
//   evidence program base|head NAME[+PLACE] HASH  a program, or one with padding in front of its code
//   evidence input NAME HASH                     a corpus, or `links` for everything that the linker's rows link
//   evidence result KIND ITEM... VERDICT [NUMBER...]
//   evidence void REASON                         instead of the end: the tool's own control has failed, so its results show nothing
//   evidence end                                 so that a report that was cut short doesn't count
//
// Hashes are the first 16 digits of a SHA-256. A program's name is the same with and without `wf-`, which the move takes away.

// Which revision a kind of result compares the candidate with.
typedef enum Against
{
    AGAINST_NOTHING,
    AGAINST_UNCHANGED,
    AGAINST_RENAMED,
} Against;

static const char* const against_names[] = { "nothing", "the unchanged parent", "the renamed parent" };

typedef struct Kind Kind;
struct Kind
{
    const char* name;
    uint32_t words; // of an item
    Against against;
    const char* verdicts[2]; // the good ones
    bool excepted;           // the owner can accept another verdict
    const char* programs[2]; // whose hashes the report has to have, or `%`, the item's first word
    bool padded;             // those with padding count too
    const char* toolchain;   // whose hash the report has to have
};

static const Kind kinds[] = {
    { .name = "move", .words = 1u, .against = AGAINST_NOTHING, .verdicts = { "pass" } },
    { .name = "code", .words = 1u, .against = AGAINST_RENAMED, .verdicts = { "same" }, .programs = { "%" }, .toolchain = "clang" },
    { .name = "hot", .words = 2u, .against = AGAINST_UNCHANGED, .verdicts = { "stays", "moved" }, .programs = { "%" }, .toolchain = "clang" },
    { .name = "objects", .words = 2u, .against = AGAINST_UNCHANGED, .verdicts = { "same" }, .programs = { "buster-cc", "buster-opt" }, .toolchain = "clang" },
    { .name = "linked", .words = 2u, .against = AGAINST_UNCHANGED, .verdicts = { "same" }, .programs = { "buster-ld", "buster-ldc" } },
    { .name = "cxx", .words = 2u, .against = AGAINST_UNCHANGED, .verdicts = { "same" }, .programs = { "buster-cxx" } },
    { .name = "test", .words = 1u, .against = AGAINST_NOTHING, .verdicts = { "pass" } },
    { .name = "speed", .words = 2u, .against = AGAINST_UNCHANGED, .verdicts = { "within" }, .excepted = true, .programs = { "%" }, .padded = true },
    { .name = "times", .words = 1u, .against = AGAINST_UNCHANGED, .verdicts = { "within", "open" }, .excepted = true, .toolchain = "builds-on-the-9700X" },
};

#define BUSTER_RECEIPT_KINDS (sizeof(kinds) / sizeof(kinds[0]))

typedef struct Revision Revision;
struct Revision
{
    char* commit;
    char* tree;
};

typedef struct Result Result;
struct Result
{
    const Kind* kind;
    char* item; // KIND and its words
    char* verdict;
    char* first; // the first number behind it, or an empty text
    const char* report;
    bool wanted; // the list has it
};

// Something with a hash: a program of a revision, a toolchain or a corpus.
typedef struct Hashed Hashed;
struct Hashed
{
    char* name;
    char* hash;
    const char* report;
};

typedef struct Evidence Evidence;
struct Evidence
{
    Result* results;
    uint32_t result_count;
    Hashed* hashes;
    uint32_t hash_count;
};

static char* program_name(const char* name)
{
    return strncmp(name, "buster-wf-", 10u) == 0 ? text_of("buster-%s", name + 10u) : text_of("%s", name);
}

static const Hashed* evidence_hash(const Evidence* evidence, const char* name, const char* report)
{
    const Hashed* found = NULL;
    for (uint32_t i = 0u; i < evidence->hash_count && found == NULL; i += 1u)
    {
        const Hashed* const h = &evidence->hashes[i];
        found = strcmp(h->name, name) == 0 && (report == NULL || strcmp(h->report, report) == 0) ? h : NULL;
    }
    return found;
}

static void evidence_add_hash(Evidence* evidence, Problems* problems, char* name, char* hash, const char* report)
{
    const Hashed* const before = evidence_hash(evidence, name, NULL);
    if (before != NULL && strcmp(before->hash, hash) != 0)
    {
        problem(problems, "%s has %s with the hash %s, and %s had it with %s", report, name, hash, before->report, before->hash);
    }
    evidence->hashes = realloc(evidence->hashes, (evidence->hash_count + 1u) * sizeof(Hashed));
    evidence->hashes[evidence->hash_count] = (Hashed){ .name = name, .hash = hash, .report = report };
    evidence->hash_count += 1u;
}

// Of the build times only the wall time of a clean build may stay open.
static bool verdict_is_good(const Result* result)
{
    const bool may = strcmp(result->verdict, "open") != 0 || strcmp(result->item, "times release") == 0 || strcmp(result->item, "times develop") == 0;
    return strcmp(result->verdict, result->kind->verdicts[0]) == 0 || (may && result->kind->verdicts[1] != NULL && strcmp(result->verdict, result->kind->verdicts[1]) == 0);
}

// Whether a program of one side of a comparison has its hash in a report.
static bool evidence_has_program(const Evidence* evidence, const char* side, const char* program, const char* report, bool padded)
{
    const char* const name = text_of("%s of %s", program, side);
    bool found = evidence_hash(evidence, name, report) != NULL;
    const char* const start = text_of("%s+", program);
    const char* const end = text_of(" of %s", side);
    for (uint32_t i = 0u; i < evidence->hash_count && padded && !found; i += 1u)
    {
        const Hashed* const h = &evidence->hashes[i];
        const size_t length = strlen(h->name);
        found = strcmp(h->report, report) == 0 && strncmp(h->name, start, strlen(start)) == 0 && length > strlen(end) && strcmp(h->name + length - strlen(end), end) == 0;
    }
    return found;
}

// What a result has measured, which its own report has to name: another report's word for it says nothing about this one.
static void evidence_inputs(const Evidence* evidence, Problems* problems, const Result* result)
{
    char* words[BUSTER_RECEIPT_WORDS];
    const uint32_t count = words_of(result->item, words);
    const bool speed = strcmp(result->kind->name, "speed") == 0;
    const char* const input = count == 3u && speed ? words[2] : count == 3u && strcmp(result->kind->name, "objects") == 0 ? words[1] : "";
    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
    {
        const WfCorpusKind* const corpus = &wf_corpus_kinds[c];
        const Hashed* const hash = strcmp(corpus->label, input) == 0 ? evidence_hash(evidence, text_of("input %s", input), result->report) : NULL;
        if (strcmp(corpus->label, input) == 0 && (hash == NULL || strcmp(hash->hash, corpus->hash) != 0))
        {
            problem(problems, "%s in %s %s", result->item, result->report, hash == NULL ? "doesn't say which files of the corpus it saw" : "saw other files than those of the corpus that tools/dev/corpora.h defines");
        }
    }
    if (speed && strcmp(words[1], "buster-ld") == 0 && evidence_hash(evidence, "input links", result->report) == NULL)
    {
        problem(problems, "%s in %s doesn't say what was linked", result->item, result->report);
    }
    if (result->kind->toolchain != NULL && evidence_hash(evidence, text_of("toolchain %s", result->kind->toolchain), result->report) == NULL)
    {
        problem(problems, "%s in %s doesn't say which toolchain made it", result->item, result->report);
    }
}

// What a receipt has in place of a renamed parent if no program has another name.
#define BUSTER_RECEIPT_UNNAMED "nothing"

// What a kind of result has to be compared with, given the renamed parent.
static Against against_wanted(const Kind* kind, const Revision* renamed)
{
    return kind->against == AGAINST_RENAMED && strcmp(renamed->commit, BUSTER_RECEIPT_UNNAMED) == 0 ? AGAINST_UNCHANGED : kind->against;
}

// Reads one report. PARENTS are the unchanged and the renamed parent, and TREE is the candidate's.
static void evidence_read(Evidence* evidence, Problems* problems, const Lines* lines, const char* report, const Revision parents[2], const char* tree)
{
    Revision base = { NULL, NULL };
    Revision head = { NULL, NULL };
    bool ended = false;
    // The revisions first: they say whose programs the others are.
    for (uint32_t i = 0u; i < lines->count; i += 1u)
    {
        char* words[BUSTER_RECEIPT_WORDS];
        const uint32_t count = words_of(lines->items[i], words);
        const bool is_base = count == 4u && strcmp(words[0], "evidence") == 0 && strcmp(words[1], "base") == 0;
        const bool is_head = count == 4u && strcmp(words[0], "evidence") == 0 && strcmp(words[1], "head") == 0;
        Revision* const revision = is_base ? &base : &head;
        if ((is_base || is_head) && revision->commit != NULL)
        {
            problem(problems, "%s names two revisions as its %s", report, words[1]);
        }
        else if (is_base || is_head)
        {
            *revision = (Revision){ .commit = words[2], .tree = words[3] };
        }
    }
    Against against = AGAINST_NOTHING;
    if (base.commit != NULL)
    {
        const bool unchanged = strcmp(base.commit, parents[0].commit) == 0 && strcmp(base.tree, parents[0].tree) == 0;
        const bool renamed = strcmp(base.commit, parents[1].commit) == 0 && strcmp(base.tree, parents[1].tree) == 0;
        against = unchanged ? AGAINST_UNCHANGED : renamed ? AGAINST_RENAMED : AGAINST_NOTHING;
        if (!unchanged && !renamed)
        {
            problem(problems, "%s compares with %s, which is neither the unchanged nor the renamed parent", report, base.commit);
        }
    }
    if (head.commit == NULL || strcmp(head.tree, tree) != 0)
    {
        problem(problems, "%s is of the tree %s, not of the candidate's", report, head.commit != NULL ? head.tree : "that it doesn't name");
    }
    const uint32_t first = evidence->result_count;
    for (uint32_t i = 0u; i < lines->count; i += 1u)
    {
        char* words[BUSTER_RECEIPT_WORDS];
        const uint32_t count = words_of(lines->items[i], words);
        const bool is_evidence = count >= 2u && strcmp(words[0], "evidence") == 0;
        const char* const what = is_evidence ? words[1] : "";
        if (is_evidence && ended)
        {
            problem(problems, "%s has evidence behind its end", report);
        }
        if (!is_evidence || (count == 4u && (strcmp(what, "base") == 0 || strcmp(what, "head") == 0)))
        {
            // What the tool says to people, or a revision.
        }
        else if (strcmp(what, "end") == 0 && count == 2u)
        {
            ended = true;
        }
        else if (strcmp(what, "void") == 0)
        {
            problem(problems, "%s shows nothing by its own word:%s", report, lines->items[i] + strlen("evidence void"));
        }
        else if ((strcmp(what, "toolchain") == 0 || strcmp(what, "input") == 0) && count == 4u && is_hash(words[3], 16u))
        {
            evidence_add_hash(evidence, problems, text_of("%s %s", what, words[2]), words[3], report);
        }
        else if (strcmp(what, "program") == 0 && count == 5u && is_hash(words[4], 16u) && (strcmp(words[2], "head") == 0 || strcmp(words[2], "base") == 0))
        {
            const char* const side = strcmp(words[2], "head") == 0 ? "the candidate" : against_names[against];
            evidence_add_hash(evidence, problems, text_of("%s of %s", program_name(words[3]), side), words[4], report);
        }
        else if (strcmp(what, "result") == 0 && count >= 5u)
        {
            const Kind* kind = NULL;
            for (uint32_t k = 0u; k < BUSTER_RECEIPT_KINDS; k += 1u)
            {
                kind = strcmp(kinds[k].name, words[2]) == 0 ? &kinds[k] : kind;
            }
            if (kind == NULL || count < 4u + kind->words)
            {
                problem(problems, "%s has a result that nobody knows: %s", report, lines->items[i]);
            }
            else
            {
                const char* const name = program_name(words[3]);
                Result result = {
                    .kind = kind,
                    .item = kind->words == 1u ? text_of("%s %s", kind->name, name) : text_of("%s %s %s", kind->name, name, words[4]),
                    .verdict = words[3u + kind->words],
                    .first = count > 4u + kind->words ? words[4u + kind->words] : "",
                    .report = report,
                };
                const Against wanted = against_wanted(kind, &parents[1]);
                if (wanted != against)
                {
                    problem(problems, "%s compares with %s in %s, and has to compare with %s", result.item, against_names[against], report, against_names[wanted]);
                }
                for (uint32_t k = 0u; k < evidence->result_count; k += 1u)
                {
                    if (strcmp(evidence->results[k].item, result.item) == 0)
                    {
                        problem(problems, "%s is there twice, in %s and in %s", result.item, evidence->results[k].report, report);
                    }
                }
                evidence->results = realloc(evidence->results, (evidence->result_count + 1u) * sizeof(Result));
                evidence->results[evidence->result_count] = result;
                evidence->result_count += 1u;
            }
        }
        else
        {
            problem(problems, "%s has a line of evidence that can't be read: %s", report, lines->items[i]);
        }
    }
    if (!ended)
    {
        problem(problems, "%s has no end: it was cut short", report);
    }
    // Which programs, inputs and toolchains these results are about.
    for (uint32_t i = first; i < evidence->result_count; i += 1u)
    {
        const Result* const result = &evidence->results[i];
        evidence_inputs(evidence, problems, result);
        char* words[BUSTER_RECEIPT_WORDS];
        (void)words_of(result->item, words);
        for (uint32_t p = 0u; p < 2u && result->kind->programs[p] != NULL; p += 1u)
        {
            const char* const program = strcmp(result->kind->programs[p], "%") == 0 ? words[1] : result->kind->programs[p];
            for (uint32_t side = 0u; side < 2u; side += 1u)
            {
                const char* const whose = side == 0u ? against_names[against] : "the candidate";
                if (!evidence_has_program(evidence, whose, program, report, result->kind->padded))
                {
                    problem(problems, "%s in %s doesn't say which %s of %s it saw", result->item, report, program, whose);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// What has to be there
// ---------------------------------------------------------------------------

typedef struct ShippedProgram ShippedProgram;
struct ShippedProgram
{
    const char* name;
    const char* const* hot;
    const char* const* rows; // of its comparison on the 9700X, which it needs if a hot function has moved
};

static const char* const hot_cc[] = { BUSTER_WF_HOT_ENGINE, NULL };
static const char* const hot_opt[] = { BUSTER_WF_HOT_OPTIMIZER, NULL };
static const char* const hot_cxx[] = { BUSTER_WF_HOT_CXX, NULL };
static const char* const hot_ld[] = { BUSTER_WF_HOT_LINKER, NULL };
static const char* const hot_ldc[] = { BUSTER_WF_HOT_CLIENT, NULL };

static const char* const linked_inputs[] = {
    "hello_pie", "hello_static", "sqlite_o", "sqlite_g", "synth_o", "synth_g", "synthcpp_o", "synthcpp_g", "raddbg", "buster_self",
};
static const char* const linked_ways[] = { "linker", "daemon", "fallback" };

// The rows of the C drivers' comparison are the corpora.
static const char* const rows_corpora[] = { NULL };
static const char* const rows_cxx[] = { "headers", NULL };
// 20 rows of links, each input on the default lanes and on one, are made from linked_inputs. These are the relinks, and the mean of the noisy rows.
static const char* const rows_linker[] = {
    "text-synth_o", "text-buster_self", "text-synthcpp_g", "fde-synth_o", "fde-buster_self", "letter-synth_o", "letter-buster_self", "letter-synthcpp_g", "shared-synth_o",
    "shared-buster_self", "shared-synthcpp_g", "constant-buster_self", "grown-synth_o", "grown-buster_self", "grown-synthcpp_g", "together", NULL,
};

static const ShippedProgram shipped[] = {
    { "buster-cc", hot_cc, rows_corpora },
    { "buster-opt", hot_opt, rows_corpora },
    { "buster-cxx", hot_cxx, rows_cxx },
    { "buster-ld", hot_ld, rows_linker },
    { "buster-ldc", hot_ldc, rows_linker },
};

#define BUSTER_RECEIPT_PROGRAMS (sizeof(shipped) / sizeof(shipped[0]))

static const char* const build_scenarios[] = { "release", "develop", "base", "system", "arena", "import", "lower" };

// Where the files are that the candidate's tree has, before the move and behind it.
// Before and after Mod 2. The first ones are in two parts, so that the move leaves them as they are.
static const char* const inventory_paths[] = { "tests/" "inventory.txt", "src/tests/inventory.txt" };
static const char* const cxx_directories[] = { "tests/" "wavefront/cxx", "src/samples/compiler/cxx" };

// The lists that this tool is built with. Each name in the base's has to be in the candidate's.
static const char* const list_paths[][2] = {
    { "tools/" "wavefront/wf_hot_functions.h", "src/buster/tools/dev/hot_functions.h" },
    { "tools/" "wavefront/wf_corpora.h", "src/buster/tools/dev/corpora.h" },
};

static void want(Lines* wanted, char* item)
{
    lines_add(wanted, item);
}

static int name_order(const void* a, const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

// The C++ fixtures, also those that are refused: what a driver says of them has to stay the same too.
static Lines cxx_fixtures(const char* root)
{
    Lines names = { 0 };
    for (uint32_t d = 0u; d < sizeof(cxx_directories) / sizeof(cxx_directories[0]) && names.count == 0u; d += 1u)
    {
        DIR* const directory = opendir(text_of("%s/%s", root, cxx_directories[d]));
        errno = 0;
        for (const struct dirent* entry = directory != NULL ? readdir(directory) : NULL; entry != NULL; entry = readdir(directory))
        {
            const size_t length = strlen(entry->d_name);
            if (length > 4u && strcmp(entry->d_name + length - 4u, ".cpp") == 0)
            {
                lines_add(&names, text_of("%.*s", (int)(length - 4u), entry->d_name));
            }
        }
        // A part of them isn't the list.
        names.count = directory != NULL && errno != 0 ? 0u : names.count;
        if (directory != NULL)
        {
            closedir(directory);
        }
    }
    if (names.count != 0u)
    {
        qsort(names.items, names.count, sizeof(char*), name_order);
    }
    return names;
}

// ---------------------------------------------------------------------------
// The inventory's categories
// ---------------------------------------------------------------------------

typedef enum WayClass
{
    WAY_UNKNOWN,
    WAY_STEP,      // a step of the queue's run
    WAY_OWN,       // a step of the job that asks: its success can't be asked for while it runs
    WAY_ACTION,    // a part of a step, which the run's list doesn't show
    WAY_HAND,      // a tool that is run by hand
    WAY_CONDITION, // never in the queue, or only for some changes
} WayClass;

// How a way of the inventory runs: the first whose START it begins with. JOBS are the starts of the jobs' names in the run's
// list, and STEP is the step's name there, if it isn't the way's own.
typedef struct WayRule WayRule;
struct WayRule
{
    const char* start;
    WayClass class;
    const char* jobs[2];
    const char* step;
    const char* why;
};

#define BUSTER_RECEIPT_9700X "the 9700X's jobs never run for a candidate (docs/ci.md)"
#define BUSTER_RECEIPT_BUILD "the queue runs build.yml for a change of the files that it watches, and its coverage check then wants each of its jobs"

static const WayRule ways[] = {
    { "correctness.tests: ", WAY_STEP, { "Tests on Ubuntu" }, "Run correctness tests within the hosted CPU budget", NULL },
    { "wf_gates tsan", WAY_STEP, { "Wavefront gates" }, "Run the wavefront gates under ThreadSanitizer on the two-thread pipeline", NULL },
    { "wf_gates msan", WAY_STEP, { "Wavefront gates" }, "Run the wavefront gates under MemorySanitizer", NULL },
    { "wf_gates ", WAY_STEP, { "Wavefront gates" }, "Run the wavefront gates", NULL },
    { "9700x.yml glue fixture: ", WAY_STEP, { "CI glue fixtures" }, "Test the nightly glue and the 9700X's caches against fixtures", NULL },
    { "9700x.yml policy: Audit the head's commits", WAY_CONDITION, { NULL }, NULL, "the pull request's own run audits its commits before it can enter the queue" },
    { "9700x.yml policy: ", WAY_STEP, { "Measurement storage policy" }, NULL, NULL },
    { "9700x.yml changes: ", WAY_STEP, { "changes" }, NULL, NULL },
    { "9700x.yml analyze: ", WAY_STEP, { "Clang Static Analyzer" }, NULL, NULL },
    { "9700x.yml performance: ", WAY_STEP, { "First-party performance readers" }, NULL, NULL },
    { "9700x.yml qualification: ", WAY_OWN, { NULL }, NULL, NULL },
    { "9700x.yml benchmark", WAY_CONDITION, { "Prepare native campaign", "Native " }, NULL, BUSTER_RECEIPT_9700X },
    { "9700x.yml zen5-bundle-report", WAY_CONDITION, { "zen5-bundle-report" }, NULL, BUSTER_RECEIPT_9700X },
    { "prepare-zen5-bundle.yml ", WAY_CONDITION, { "prepare-zen5" }, NULL, "the bundle for the 9700X is only made in a run that is started by hand" },
    { "hosted-correctness.yml ", WAY_STEP, { "Tests on Ubuntu" }, NULL, NULL },
    { "drawn.yml draw-1: Check the build's regressions", WAY_CONDITION, { NULL }, NULL, BUSTER_RECEIPT_BUILD },
    { "drawn.yml ", WAY_STEP, { "libFuzzer", "Wavefront gates" }, NULL, NULL },
    { "hosts.yml v3: ", WAY_STEP, { "Other hosts / Linux x86-64 AVX2" }, NULL, NULL },
    { "prepare-hosted-tools.yml ", WAY_STEP, { "prepare-hosted-tools / prepare" }, NULL, NULL },
    { "build.yml ", WAY_CONDITION, { NULL }, NULL, BUSTER_RECEIPT_BUILD },
    { "ftlc.yml ", WAY_CONDITION, { NULL }, NULL, "it runs beside the queue's run in one of its own, and isn't required" },
};

typedef struct Way Way;
struct Way
{
    const char* text;
    WayClass class;
    const WayRule* rule;
    const char* why;
};

typedef enum Category
{
    CATEGORY_NONE,
    CATEGORY_QUEUE,
    CATEGORY_BEFORE,
    CATEGORY_CONDITION,
} Category;

typedef struct Entry Entry;
struct Entry
{
    char* name;
    Way* ways;
    uint32_t way_count;
    Category category;
};

typedef struct Inventory Inventory;
struct Inventory
{
    Entry* entries;
    uint32_t count;
};

// Whether a workflow that has a way of the inventory can't run in the queue: the queue doesn't start it, and 9700x.yml doesn't call it.
static bool workflow_is_elsewhere(const char* root, const char* name)
{
    Lines file = { 0 };
    Lines queue = { 0 };
    const bool read = lines_read(text_of("%s/.github/workflows/%s", root, name), &file) && lines_read(text_of("%s/.github/workflows/9700x.yml", root), &queue);
    const char* const call = text_of("./.github/workflows/%s", name);
    bool starts = false;
    for (uint32_t i = 0u; i < file.count; i += 1u)
    {
        starts = starts || strncmp(file.items[i], "  merge_group:", 14u) == 0;
    }
    for (uint32_t i = 0u; i < queue.count; i += 1u)
    {
        starts = starts || strstr(queue.items[i], call) != NULL;
    }
    return read && !starts;
}

static Way way_of(const char* root, const char* text)
{
    Way way = { .text = text, .class = WAY_UNKNOWN };
    for (uint32_t i = 0u; i < sizeof(ways) / sizeof(ways[0]) && way.rule == NULL; i += 1u)
    {
        if (strncmp(text, ways[i].start, strlen(ways[i].start)) == 0)
        {
            way.rule = &ways[i];
            way.class = ways[i].class;
            way.why = ways[i].why;
        }
    }
    const char* const workflow = strstr(text, ".yml ");
    if (way.rule != NULL)
    {
        // The table has it.
    }
    else if (strstr(text, "/action.yml: ") != NULL)
    {
        way.class = WAY_ACTION;
    }
    else if (workflow != NULL && memchr(text, ' ', (size_t)(workflow - text)) == NULL)
    {
        const char* const name = text_of("%.*s", (int)(workflow - text) + 4, text);
        way.class = is_plain(name) && workflow_is_elsewhere(root, name) ? WAY_CONDITION : WAY_UNKNOWN;
        way.why = text_of("the queue doesn't start %s", name);
    }
    else if (strstr(text, ".c: ") != NULL)
    {
        way.class = WAY_HAND;
    }
    return way;
}

// The entries of an inventory, each with its category: by the way that says most.
static bool inventory_read(const char* root, const char* path, Inventory* inventory)
{
    Lines lines = { 0 };
    const bool read = lines_read(path, &lines);
    for (uint32_t i = 0u; i < lines.count; i += 1u)
    {
        const char* const line = lines.items[i];
        Entry* const last = inventory->count != 0u ? &inventory->entries[inventory->count - 1u] : NULL;
        if (line[0] >= 'a' && line[0] <= 'z' && strchr(line, '/') != NULL && strchr(line, ' ') == NULL)
        {
            inventory->entries = realloc(inventory->entries, (inventory->count + 1u) * sizeof(Entry));
            inventory->entries[inventory->count] = (Entry){ .name = lines.items[i] };
            inventory->count += 1u;
        }
        else if (last != NULL && strncmp(line, "  today", 7u) == 0)
        {
            last->ways = realloc(last->ways, (last->way_count + 1u) * sizeof(Way));
            last->ways[last->way_count] = way_of(root, line + 7u + strspn(line + 7u, " "));
            last->way_count += 1u;
        }
    }
    for (uint32_t e = 0u; e < inventory->count; e += 1u)
    {
        Entry* const entry = &inventory->entries[e];
        bool has[WAY_CONDITION + 1] = { false };
        for (uint32_t w = 0u; w < entry->way_count; w += 1u)
        {
            has[entry->ways[w].class] = true;
        }
        entry->category = has[WAY_UNKNOWN]                    ? CATEGORY_NONE
                          : has[WAY_STEP] || has[WAY_OWN]     ? CATEGORY_QUEUE
                          : has[WAY_HAND]                     ? CATEGORY_BEFORE
                          : has[WAY_CONDITION]                ? CATEGORY_CONDITION
                                                              : CATEGORY_NONE;
    }
    return read && inventory->count != 0u;
}

static const char* inventory_path(const char* root)
{
    const char* path = NULL;
    for (uint32_t i = 0u; i < sizeof(inventory_paths) / sizeof(inventory_paths[0]) && path == NULL; i += 1u)
    {
        const char* const here = text_of("%s/%s", root, inventory_paths[i]);
        path = access(here, R_OK) == 0 ? here : NULL;
    }
    return path != NULL ? path : text_of("%s/%s", root, inventory_paths[0]);
}

// The timings show these entries, not a report of their own.
static bool entry_is_timed(const char* name)
{
    return strcmp(name, "speed/compiler-change") == 0 || strcmp(name, "speed/linker-change") == 0 || strcmp(name, "speed/placements") == 0 || strcmp(name, "speed/build") == 0;
}

// ---------------------------------------------------------------------------
// check
// ---------------------------------------------------------------------------

#define BUSTER_RECEIPT_NOTHING "0000000000000000000000000000000000000000"

typedef struct Receipt Receipt;
struct Receipt
{
    Revision parents[2]; // the unchanged and the renamed one
    char* patch;
    char* tree;
    Lines reports;
    Lines exceptions; // the items
    Lines links;      // the owner's words about each
};

static const char* sha256_of(const char* directory, const char* name)
{
    return is_plain(name) ? asked(text_of("sha256sum '%s/%s' 2> /dev/null | cut -c1-64", directory, name)) : "";
}

// A file that the receipt names with its hash.
static bool receipt_file(Problems* problems, const char* directory, const char* name, const char* hash)
{
    const char* const there = sha256_of(directory, name);
    const bool good = is_hash(hash, 64u) && strcmp(there, hash) == 0;
    if (!good)
    {
        problem(problems, "%s %s", name, there[0] == '\0' ? "isn't there" : "isn't the file that the receipt was made for: its hash is another one");
    }
    return good;
}

static Receipt receipt_read(Problems* problems, const char* directory)
{
    Receipt receipt = { 0 };
    Lines lines = { 0 };
    if (!lines_read(text_of("%s/receipt.txt", directory), &lines) || lines.count == 0u || strcmp(lines.items[0], "receipt 1") != 0)
    {
        problem(problems, "%s has no receipt.txt that begins with `receipt 1`", directory);
    }
    for (uint32_t i = 1u; i < lines.count; i += 1u)
    {
        char* words[BUSTER_RECEIPT_WORDS];
        const uint32_t count = words_of(lines.items[i], words);
        if (count == 3u && strcmp(words[0], "base") == 0 && receipt.parents[0].commit == NULL)
        {
            receipt.parents[0] = (Revision){ .commit = words[1], .tree = words[2] };
        }
        else if (count == 5u && strcmp(words[0], "renamed") == 0 && receipt.parents[1].commit == NULL)
        {
            receipt.parents[1] = (Revision){ .commit = words[1], .tree = words[2] };
            receipt.patch = receipt_file(problems, directory, words[3], words[4]) ? words[3] : NULL;
        }
        else if (count == 2u && strcmp(words[0], "renamed") == 0 && strcmp(words[1], BUSTER_RECEIPT_UNNAMED) == 0 && receipt.parents[1].commit == NULL)
        {
            receipt.parents[1] = (Revision){ .commit = BUSTER_RECEIPT_UNNAMED, .tree = BUSTER_RECEIPT_UNNAMED };
        }
        else if (count == 2u && strcmp(words[0], "tree") == 0 && receipt.tree == NULL)
        {
            receipt.tree = words[1];
        }
        else if (count == 3u && strcmp(words[0], "report") == 0)
        {
            if (lines_have(&receipt.reports, words[1]))
            {
                problem(problems, "the receipt names %s twice", words[1]);
            }
            else if (receipt_file(problems, directory, words[1], words[2]))
            {
                lines_add(&receipt.reports, words[1]);
            }
        }
        else if (count >= 4u && count <= 5u && strcmp(words[0], "exception") == 0)
        {
            const char* const link = words[count - 1u];
            lines_add(&receipt.exceptions, count == 4u ? text_of("%s %s", words[1], words[2]) : text_of("%s %s %s", words[1], words[2], words[3]));
            lines_add(&receipt.links, words[count - 1u]);
            if (strncmp(link, "https://github.com/buster14a/buster/", 36u) != 0 || strchr(link, '#') == NULL)
            {
                problem(problems, "the exception for %s doesn't link a comment", receipt.exceptions.items[receipt.exceptions.count - 1u]);
            }
        }
        else if (count != 0u)
        {
            problem(problems, "the receipt has a line that can't be read, or is there twice: %s", lines.items[i]);
        }
    }
    if (receipt.parents[0].commit == NULL || receipt.parents[1].commit == NULL || receipt.tree == NULL)
    {
        problem(problems, "the receipt doesn't name the base, the renamed parent and the candidate's tree");
        receipt.parents[0] = receipt.parents[0].commit != NULL ? receipt.parents[0] : (Revision){ "none", "none" };
        receipt.parents[1] = receipt.parents[1].commit != NULL ? receipt.parents[1] : (Revision){ "none", "none" };
        receipt.tree = receipt.tree != NULL ? receipt.tree : "none";
    }
    return receipt;
}

// The renamed parent is the base with the patch and nothing else: Git makes its tree again.
// The lines that a command prints in the repository. `read` says whether it has ended well: a part of an answer, or none, is no answer.
static Lines asked_lines(const char* root, const char* command, bool* read)
{
    Lines lines = { 0 };
    FILE* const stream = popen(text_of("cd '%s' && %s", root, command), "r");
    char* line = NULL;
    size_t capacity = 0u;
    while (stream != NULL && getline(&line, &capacity, stream) >= 0)
    {
        line[strcspn(line, "\n")] = '\0';
        lines_add(&lines, text_of("%s", line));
    }
    free(line);
    *read = stream != NULL && ferror(stream) == 0;
    if (stream != NULL)
    {
        *read = pclose(stream) == 0 && *read;
    }
    return lines;
}

// A line with the programs' new names, without `wf-`. A longer word that begins with one stays. The caller frees it.
static char* line_renamed(const char* line, size_t length, size_t* renamed)
{
    static const char* const olds[] = { "buster-" "wf-cc", "buster-" "wf-opt", "buster-" "wf-cxx" }; // in two parts for the move
    static const char inside[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
    char* const out = malloc(length + 1u);
    size_t at = 0u;
    size_t to = 0u;
    while (out != NULL && at < length)
    {
        size_t skipped = 0u;
        for (uint32_t i = 0u; i < sizeof(olds) / sizeof(olds[0]); i += 1u)
        {
            const size_t old = strlen(olds[i]);
            const bool there = length - at >= old && memcmp(line + at, olds[i], old) == 0;
            const bool before = at != 0u && line[at - 1u] != '\0' && strchr(inside, line[at - 1u]) != NULL;
            const bool behind = there && length - at > old && line[at + old] != '\0' && strchr(inside, line[at + old]) != NULL;
            skipped = there && !before && !behind ? strlen("buster-") : skipped;
        }
        if (skipped != 0u)
        {
            memcpy(out + to, line + at, skipped);
            to += skipped;
            at += skipped + strlen("wf-");
        }
        else
        {
            out[to] = line[at];
            to += 1u;
            at += 1u;
        }
    }
    *renamed = to;
    return out;
}

// The first line of a file that has changed by more than the programs' names, or 0. A line has all of them changed or is as it was.
static uint32_t line_beyond_names(const char* old_path, const char* new_path)
{
    FILE* const files[2] = { fopen(old_path, "r"), fopen(new_path, "r") };
    char* lines[2] = { NULL, NULL };
    size_t capacities[2] = { 0u, 0u };
    uint32_t number = 0u;
    bool same = files[0] != NULL && files[1] != NULL;
    bool more = same;
    while (more)
    {
        const ssize_t lengths[2] = { getline(&lines[0], &capacities[0], files[0]), getline(&lines[1], &capacities[1], files[1]) };
        number += 1u;
        more = lengths[0] >= 0 && lengths[1] >= 0;
        same = more || (lengths[0] < 0 && lengths[1] < 0 && ferror(files[0]) == 0 && ferror(files[1]) == 0);
        if (more && (lengths[0] != lengths[1] || memcmp(lines[0], lines[1], (size_t)lengths[0]) != 0))
        {
            size_t length = 0u;
            char* const renamed = line_renamed(lines[0], (size_t)lengths[0], &length);
            same = renamed != NULL && length == (size_t)lengths[1] && memcmp(renamed, lines[1], length) == 0;
            more = same;
            free(renamed);
        }
    }
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        free(lines[i]);
        if (files[i] != NULL)
        {
            fclose(files[i]);
        }
    }
    return same ? 0u : number != 0u ? number : 1u;
}

// The patch renames programs and does nothing else. The candidate's code is compared with what it makes, so any other change in it would
// be one that nobody sees.
static void check_names(Problems* problems, const char* root, const char* patch, const char* base, const char* renamed)
{
    const char* const old = asked("mktemp");
    const char* const new = asked("mktemp");
    bool known = false;
    const Lines changes = asked_lines(root, text_of("git diff-tree -r --no-renames %s %s", base, renamed), &known);
    if (!known)
    {
        problem(problems, "what %s changes can't be read", patch);
    }
    for (uint32_t i = 0u; i < changes.count; i += 1u)
    {
        char modes[2][8] = { "", "" };
        char blobs[2][48] = { "", "" };
        char status = '\0';
        const char* const path = strchr(changes.items[i], '\t');
        const bool read = sscanf(changes.items[i], ":%7s %7s %47s %47s %c", modes[0], modes[1], blobs[0], blobs[1], &status) == 5 && path != NULL && is_hash(blobs[0], 40u) && is_hash(blobs[1], 40u);
        if (!read || status != 'M' || strcmp(modes[0], modes[1]) != 0)
        {
            problem(problems, "%s adds, deletes or turns%s into something else, and may only change names", patch, path != NULL ? text_of(" %s", path + 1) : " a file");
        }
        else
        {
            const bool written = system(text_of("cd '%s' && git cat-file blob %s > '%s' && git cat-file blob %s > '%s'", root, blobs[0], old, blobs[1], new)) == 0;
            const uint32_t line = written ? line_beyond_names(old, new) : 1u;
            if (line != 0u)
            {
                problem(problems, "%s changes more than the programs' names in line %u of %s", patch, line, path + 1);
            }
        }
    }
    (void)unlink(old);
    (void)unlink(new);
}

// The names in a list's strings, without those that are more than one word.
static Lines list_names(const Lines* lines)
{
    Lines names = { 0 };
    for (uint32_t i = 0u; i < lines->count; i += 1u)
    {
        for (const char* at = strchr(lines->items[i], '"'); at != NULL;)
        {
            const size_t length = strspn(at + 1, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_");
            const char* const end = strchr(at + 1, '"');
            if (length != 0u && end == at + 1 + length)
            {
                lines_add(&names, text_of("%.*s", (int)length, at + 1));
            }
            at = end != NULL ? strchr(end + 1, '"') : NULL;
        }
    }
    return names;
}

// Nothing that the base has in its lists is gone: the list of what has to be there comes from the candidate's tree, and would shrink with them.
static void check_lists(Problems* problems, const char* root, const char* commit)
{
    const Lines fixtures = cxx_fixtures(root);
    if (fixtures.count == 0u)
    {
        problem(problems, "the candidate's tree has no C++ fixtures in %s", cxx_directories[sizeof(cxx_directories) / sizeof(cxx_directories[0]) - 1u]);
    }
    uint32_t known = 0u;
    bool whole = true;
    for (uint32_t d = 0u; d < sizeof(cxx_directories) / sizeof(cxx_directories[0]) && known == 0u; d += 1u)
    {
        bool read = false;
        const Lines before = asked_lines(root, text_of("git ls-tree --name-only %s '%s/' 2> /dev/null", commit, cxx_directories[d]), &read);
        whole = whole && read;
        for (uint32_t i = 0u; i < before.count; i += 1u)
        {
            const char* const slash = strrchr(before.items[i], '/');
            const char* const name = slash != NULL ? slash + 1 : before.items[i];
            const size_t length = strlen(name);
            if (length > 4u && strcmp(name + length - 4u, ".cpp") == 0)
            {
                known += 1u;
                if (!lines_have(&fixtures, text_of("%.*s", (int)(length - 4u), name)))
                {
                    problem(problems, "the base has the C++ fixture %s, and the candidate has it no more", name);
                }
            }
        }
    }
    if (known == 0u || !whole)
    {
        problem(problems, "the base's C++ fixtures can't be read");
    }
    for (uint32_t l = 0u; l < sizeof(list_paths) / sizeof(list_paths[0]); l += 1u)
    {
        // Each side has the list at one of the two places, and has to be read whole there.
        Lines texts[2] = { { 0 }, { 0 } };
        bool read[2] = { false, false };
        for (uint32_t p = 0u; p < 2u; p += 1u)
        {
            bool looked = false;
            const Lines there = asked_lines(root, text_of("git ls-tree --name-only %s '%s' 2> /dev/null", commit, list_paths[l][p]), &looked);
            if (looked && there.count != 0u)
            {
                texts[0] = asked_lines(root, text_of("git show %s:%s", commit, list_paths[l][p]), &read[0]);
            }
            const char* const here = text_of("%s/%s", root, list_paths[l][p]);
            read[1] = access(here, F_OK) == 0 ? lines_read(here, &texts[1]) : read[1];
        }
        const Lines before = list_names(&texts[0]);
        const Lines now = list_names(&texts[1]);
        if (!read[0] || before.count == 0u)
        {
            problem(problems, "the base's list %s can't be read", list_paths[l][0]);
        }
        if (!read[1])
        {
            problem(problems, "the candidate's list %s can't be read", list_paths[l][0]);
        }
        for (uint32_t i = 0u; i < before.count; i += 1u)
        {
            if (!lines_have(&now, before.items[i]))
            {
                problem(problems, "the base's list %s has %s, and the candidate's has it no more", list_paths[l][0], before.items[i]);
            }
        }
    }
}

static void check_renamed(Problems* problems, const char* directory, const char* root, const Receipt* receipt)
{
    if (receipt->patch != NULL && is_hash(receipt->parents[0].commit, 40u))
    {
        const char* const patch = asked(text_of("realpath '%s/%s'", directory, receipt->patch));
        const char* const tree = asked(text_of("cd '%s' && export GIT_INDEX_FILE=\"$(mktemp -d)/index\" && git read-tree %s 2> /dev/null && git apply --cached '%s' 2> /dev/null && git write-tree", root,
                                               receipt->parents[0].commit, patch));
        if (strcmp(tree, receipt->parents[1].tree) != 0)
        {
            problem(problems, "the base with %s has %s%s, not the tree %s that the renamed parent has", receipt->patch, tree[0] != '\0' ? "the tree " : "no tree, since the patch doesn't apply",
                    tree, receipt->parents[1].tree);
        }
        else
        {
            check_names(problems, root, receipt->patch, text_of("%s^{tree}", receipt->parents[0].commit), tree);
        }
    }
}

typedef struct Asked Asked;
struct Asked
{
    const char* base_commit;
    const char* base_tree;
    const char* tree;
    const char* root;
};

// Everything that has to be there, from this program's own tables, the definition of the corpora and the candidate's tree. What a hot
// function that has moved asks for is known only from the evidence, and what a missing one asks for is asked for too.
static Lines receipt_list(const char* root, const Inventory* inventory, const Evidence* evidence)
{
    Lines wanted = { 0 };
    want(&wanted, "move left");
    want(&wanted, "move again");
    for (uint32_t p = 0u; p < BUSTER_RECEIPT_PROGRAMS; p += 1u)
    {
        const ShippedProgram* const program = &shipped[p];
        bool moved = false;
        want(&wanted, text_of("code %s", program->name));
        for (uint32_t h = 0u; program->hot[h] != NULL; h += 1u)
        {
            const char* const item = text_of("hot %s %s", program->name, program->hot[h]);
            bool stays = false;
            for (uint32_t i = 0u; i < evidence->result_count; i += 1u)
            {
                stays = stays || (strcmp(evidence->results[i].item, item) == 0 && strcmp(evidence->results[i].verdict, "stays") == 0);
            }
            moved = moved || !stays;
            want(&wanted, (char*)item);
        }
        // buster-ldc's comparison is buster-ld's: it starts the daemon and is in every relink.
        const char* const timed = strcmp(program->name, "buster-ldc") == 0 ? "buster-ld" : program->name;
        const bool again = strcmp(timed, program->name) != 0 && lines_have(&wanted, text_of("speed %s text-synth_o", timed));
        for (uint32_t r = 0u; moved && !again && program->rows[r] != NULL; r += 1u)
        {
            want(&wanted, text_of("speed %s %s", timed, program->rows[r]));
        }
        for (uint32_t i = 0u; moved && !again && program->rows == rows_linker && i < sizeof(linked_inputs) / sizeof(linked_inputs[0]); i += 1u)
        {
            want(&wanted, text_of("speed %s %s-default", timed, linked_inputs[i]));
            want(&wanted, text_of("speed %s %s-one", timed, linked_inputs[i]));
        }
        for (uint32_t c = 0u; moved && program->rows == rows_corpora && c < WF_CORPORA; c += 1u)
        {
            want(&wanted, text_of("speed %s %s", timed, wf_corpus_kinds[c].label));
        }
    }
    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
    {
        want(&wanted, text_of("objects %s O0", wf_corpus_kinds[c].label));
        want(&wanted, text_of("objects %s O2", wf_corpus_kinds[c].label));
    }
    for (uint32_t i = 0u; i < sizeof(linked_inputs) / sizeof(linked_inputs[0]); i += 1u)
    {
        for (uint32_t w = 0u; w < sizeof(linked_ways) / sizeof(linked_ways[0]); w += 1u)
        {
            want(&wanted, text_of("linked %s %s", linked_inputs[i], linked_ways[w]));
        }
    }
    const Lines fixtures = cxx_fixtures(root);
    for (uint32_t i = 0u; i < fixtures.count; i += 1u)
    {
        want(&wanted, text_of("cxx %s tokens", fixtures.items[i]));
        want(&wanted, text_of("cxx %s declarations", fixtures.items[i]));
    }
    for (uint32_t i = 0u; i < sizeof(build_scenarios) / sizeof(build_scenarios[0]); i += 1u)
    {
        want(&wanted, text_of("times %s", build_scenarios[i]));
    }
    for (uint32_t e = 0u; e < inventory->count; e += 1u)
    {
        if (inventory->entries[e].category == CATEGORY_BEFORE && !entry_is_timed(inventory->entries[e].name))
        {
            want(&wanted, text_of("test %s", inventory->entries[e].name));
        }
    }
    return wanted;
}

// The good results are printed by kind, and what is an exception by itself.
static void receipt_print(const Evidence* evidence, const Receipt* receipt, const Inventory* inventory)
{
    // Without a renamed parent it is `nothing`.
    printf("receipt: base %.12s, renamed parent %.12s, candidate's tree %.12s, %u reports\n", receipt->parents[0].commit, receipt->parents[1].commit, receipt->tree, receipt->reports.count);
    for (uint32_t k = 0u; k < BUSTER_RECEIPT_KINDS; k += 1u)
    {
        uint32_t good = 0u;
        uint32_t second = 0u;
        uint32_t other = 0u;
        for (uint32_t i = 0u; i < evidence->result_count; i += 1u)
        {
            const Result* const result = &evidence->results[i];
            const bool ours = result->kind == &kinds[k];
            const bool is_good = ours && verdict_is_good(result);
            const bool is_second = is_good && strcmp(result->verdict, result->kind->verdicts[0]) != 0;
            good += is_good && !is_second ? 1u : 0u;
            second += is_second ? 1u : 0u;
            other += ours && !is_good ? 1u : 0u;
        }
        printf("receipt: %-8s %4u %s", kinds[k].name, good, kinds[k].verdicts[0]);
        if (kinds[k].verdicts[1] != NULL)
        {
            printf(", %u %s", second, kinds[k].verdicts[1]);
        }
        printf(", %u other, against %s\n", other, against_names[against_wanted(&kinds[k], &receipt->parents[1])]);
    }
    uint32_t categories[CATEGORY_CONDITION + 1] = { 0u };
    for (uint32_t e = 0u; e < inventory->count; e += 1u)
    {
        categories[inventory->entries[e].category] += 1u;
    }
    printf("receipt: inventory: %u entries shown in the queue, %u before, %u only under a condition\n", categories[CATEGORY_QUEUE], categories[CATEGORY_BEFORE], categories[CATEGORY_CONDITION]);
    for (uint32_t e = 0u; e < inventory->count; e += 1u)
    {
        const Entry* const entry = &inventory->entries[e];
        if (entry->category == CATEGORY_CONDITION)
        {
            printf("receipt:   %s: %s\n", entry->name, entry->ways[0].why);
        }
    }
    for (uint32_t i = 0u; i < receipt->exceptions.count; i += 1u)
    {
        printf("receipt: NOT GOOD, accepted by the owner: %s, %s\n", receipt->exceptions.items[i], receipt->links.items[i]);
    }
}

static void receipt_check(Problems* problems, const char* directory, const Asked* wants)
{
    const Receipt receipt = receipt_read(problems, directory);
    if (strcmp(receipt.parents[0].commit, wants->base_commit) != 0 || strcmp(receipt.parents[0].tree, wants->base_tree) != 0)
    {
        problem(problems, "the receipt is for the base %s, and this candidate starts from %s", receipt.parents[0].commit, wants->base_commit);
    }
    if (strcmp(receipt.tree, wants->tree) != 0)
    {
        problem(problems, "the receipt is for the tree %s, and this candidate has %s", receipt.tree, wants->tree);
    }
    check_renamed(problems, directory, wants->root, &receipt);
    Evidence evidence = { 0 };
    for (uint32_t i = 0u; i < receipt.reports.count; i += 1u)
    {
        Lines lines = { 0 };
        const char* const name = receipt.reports.items[i];
        // One that can't be read has no lines, and so no revision and no end.
        (void)lines_read(text_of("%s/%s", directory, name), &lines);
        evidence_read(&evidence, problems, &lines, name, receipt.parents, receipt.tree);
    }
    // The inventory: each entry has a category, and none of the base's is gone.
    Inventory inventory = { 0 };
    if (!inventory_read(wants->root, inventory_path(wants->root), &inventory))
    {
        problem(problems, "the candidate's tree has no inventory");
    }
    check_lists(problems, wants->root, is_hash(wants->base_commit, 40u) ? wants->base_commit : BUSTER_RECEIPT_NOTHING);
    for (uint32_t e = 0u; e < inventory.count; e += 1u)
    {
        for (uint32_t w = 0u; w < inventory.entries[e].way_count && inventory.entries[e].category == CATEGORY_NONE; w += 1u)
        {
            const Way* const way = &inventory.entries[e].ways[w];
            if (way->class == WAY_UNKNOWN || inventory.entries[e].way_count == 1u)
            {
                problem(problems, "the inventory's %s has no category: nothing says how `%s` is shown", inventory.entries[e].name, way->text);
            }
        }
    }
    Lines before = { 0 };
    const char* const old = asked("mktemp");
    bool found = false;
    for (uint32_t i = 0u; i < sizeof(inventory_paths) / sizeof(inventory_paths[0]) && !found && is_hash(wants->base_commit, 40u); i += 1u)
    {
        found = system(text_of("cd '%s' && git show %s:%s > '%s' 2> /dev/null", wants->root, wants->base_commit, inventory_paths[i], old)) == 0;
    }
    Inventory parent = { 0 };
    if (!found || !lines_read(old, &before) || !inventory_read(wants->root, old, &parent))
    {
        problem(problems, "the base's inventory can't be read");
    }
    (void)unlink(old);
    for (uint32_t p = 0u; p < parent.count; p += 1u)
    {
        bool there = false;
        for (uint32_t e = 0u; e < inventory.count && !there; e += 1u)
        {
            there = strcmp(inventory.entries[e].name, parent.entries[p].name) == 0;
        }
        if (!there)
        {
            problem(problems, "the inventory had %s in the base, and has it no more", parent.entries[p].name);
        }
    }
    // The list, from both sides.
    const Lines wanted = receipt_list(wants->root, &inventory, &evidence);
    uint32_t present = 0u;
    for (uint32_t w = 0u; w < wanted.count; w += 1u)
    {
        bool there = false;
        for (uint32_t i = 0u; i < evidence.result_count; i += 1u)
        {
            const bool it = strcmp(evidence.results[i].item, wanted.items[w]) == 0;
            evidence.results[i].wanted = evidence.results[i].wanted || it;
            there = there || it;
        }
        present += there ? 1u : 0u;
        if (!there)
        {
            problem(problems, "%s is missing", wanted.items[w]);
        }
    }
    for (uint32_t i = 0u; i < evidence.result_count; i += 1u)
    {
        const Result* const result = &evidence.results[i];
        const bool good = verdict_is_good(result);
        const bool accepted = !good && result->kind->excepted && lines_have(&receipt.exceptions, result->item);
        // Timings that no hot function asks for may be there: they have to be good like the others.
        const bool extra = strcmp(result->kind->name, "speed") == 0;
        if (!result->wanted && !extra)
        {
            problem(problems, "%s in %s isn't on the list", result->item, result->report);
        }
        if (!good && !accepted)
        {
            problem(problems, "%s in %s is `%s`", result->item, result->report, result->verdict);
        }
    }
    for (uint32_t x = 0u; x < receipt.exceptions.count; x += 1u)
    {
        bool needed = false;
        for (uint32_t i = 0u; i < evidence.result_count; i += 1u)
        {
            needed = needed || (strcmp(evidence.results[i].item, receipt.exceptions.items[x]) == 0 && !verdict_is_good(&evidence.results[i]) && evidence.results[i].kind->excepted);
        }
        if (!needed)
        {
            problem(problems, "the exception for %s accepts nothing", receipt.exceptions.items[x]);
        }
    }
    // The corpora are those of the one definition, whole.
    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
    {
        const WfCorpusKind* const corpus = &wf_corpus_kinds[c];
        for (uint32_t i = 0u; i < evidence.result_count; i += 1u)
        {
            const Result* const result = &evidence.results[i];
            const bool ours = strncmp(result->item, text_of("objects %s ", corpus->label), strlen(corpus->label) + 9u) == 0;
            if (ours && strcmp(result->first, text_of("%u", corpus->units)) != 0)
            {
                problem(problems, "%s in %s has `%s` units, and the corpus has %u", result->item, result->report, result->first, corpus->units);
            }
        }
    }
    if (!problems->quiet)
    {
        receipt_print(&evidence, &receipt, &inventory);
        printf("receipt: %u of %u required results are there, %s\n", present, wanted.count, problems->count == 0u ? "and all are good" : "REFUSED");
    }
}

// ---------------------------------------------------------------------------
// queue
// ---------------------------------------------------------------------------

typedef struct Step Step;
struct Step
{
    char* job;
    char* job_conclusion;
    char* name;
    char* conclusion;
};

static bool steps_read(const char* path, Step** steps, uint32_t* count)
{
    Lines lines = { 0 };
    bool good = lines_read(path, &lines) && lines.count != 0u;
    for (uint32_t i = 0u; i < lines.count && good; i += 1u)
    {
        char* fields[5];
        uint32_t f = 0u;
        for (char* rest = lines.items[i]; rest != NULL && f < 5u; f += 1u)
        {
            fields[f] = strsep(&rest, "\t");
        }
        good = f == 5u && strcmp(fields[0], "step") == 0;
        if (good)
        {
            *steps = realloc(*steps, (*count + 1u) * sizeof(Step));
            (*steps)[*count] = (Step){ .job = fields[1], .job_conclusion = fields[2], .name = fields[3], .conclusion = fields[4] };
            *count += 1u;
        }
    }
    return good;
}

typedef struct Shown Shown;
struct Shown
{
    uint32_t good;
    uint32_t skipped;
    uint32_t bad;
};

// What a run's list says of a way: how often its step succeeded, was skipped, or did something else.
static Shown way_shown(const Way* way, const Step* steps, uint32_t count)
{
    Shown shown = { 0 };
    const char* const colon = strstr(way->text, ": ");
    const char* const own = colon != NULL ? colon + 2 : "";
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const Step* const step = &steps[i];
        bool job = false;
        for (uint32_t j = 0u; j < 2u && way->rule->jobs[j] != NULL; j += 1u)
        {
            job = job || strncmp(step->job, way->rule->jobs[j], strlen(way->rule->jobs[j])) == 0;
        }
        const bool named = way->rule->step != NULL ? strcmp(step->name, way->rule->step) == 0 : own[0] != '\0' && strncmp(step->name, own, strlen(own)) == 0;
        if (job && named)
        {
            const bool good = strcmp(step->conclusion, "success") == 0;
            const bool skipped = strcmp(step->conclusion, "skipped") == 0;
            shown.good += good ? 1u : 0u;
            shown.skipped += skipped ? 1u : 0u;
            shown.bad += !good && !skipped ? 1u : 0u;
        }
    }
    return shown;
}

static void queue_check(Problems* problems, const char* path, const char* root)
{
    Step* steps = NULL;
    uint32_t count = 0u;
    Inventory inventory = { 0 };
    if (!steps_read(path, &steps, &count))
    {
        problem(problems, "%s isn't a list of steps", path);
    }
    if (!inventory_read(root, inventory_path(root), &inventory))
    {
        problem(problems, "the candidate's tree has no inventory");
    }
    uint32_t by_steps = 0u;
    uint32_t own = 0u;
    uint32_t others = 0u;
    for (uint32_t e = 0u; e < inventory.count; e += 1u)
    {
        const Entry* const entry = &inventory.entries[e];
        bool shown = false;
        bool asks = false;
        for (uint32_t w = 0u; w < entry->way_count; w += 1u)
        {
            const Way* const way = &entry->ways[w];
            if (way->class == WAY_STEP)
            {
                const Shown said = way_shown(way, steps, count);
                shown = shown || said.good != 0u;
                if (said.bad != 0u)
                {
                    problem(problems, "%s: `%s` neither succeeded nor was skipped, in %u jobs", entry->name, way->text, said.bad);
                }
                else if (said.good == 0u && !problems->quiet)
                {
                    printf("receipt: %s: `%s` %s here\n", entry->name, way->text, said.skipped != 0u ? "was skipped" : "isn't in the run");
                }
            }
            else if (way->class == WAY_CONDITION && way->rule != NULL && way->rule->jobs[0] != NULL)
            {
                // What never runs for a candidate didn't run for this one.
                for (uint32_t i = 0u; i < count; i += 1u)
                {
                    const bool job = strncmp(steps[i].job, way->rule->jobs[0], strlen(way->rule->jobs[0])) == 0;
                    if (job && strcmp(steps[i].job_conclusion, "skipped") != 0)
                    {
                        problem(problems, "%s: %s, but %s ended with `%s`", entry->name, way->why, steps[i].job, steps[i].job_conclusion);
                    }
                }
            }
            asks = asks || way->class == WAY_OWN;
        }
        if (entry->category == CATEGORY_NONE)
        {
            problem(problems, "the inventory's %s has no category", entry->name);
        }
        else if (entry->category == CATEGORY_QUEUE && !shown && !asks)
        {
            problem(problems, "%s isn't shown: no step of it succeeded in this run", entry->name);
        }
        by_steps += entry->category == CATEGORY_QUEUE && shown ? 1u : 0u;
        own += entry->category == CATEGORY_QUEUE && !shown && asks ? 1u : 0u;
        others += entry->category == CATEGORY_BEFORE || entry->category == CATEGORY_CONDITION ? 1u : 0u;
    }
    if (!problems->quiet)
    {
        printf("receipt: of %u entries %u are shown by their steps in this run, %u are the job that asks, and %u don't belong to the queue\n", inventory.count, by_steps, own, others);
    }
}

// ---------------------------------------------------------------------------
// run and make
// ---------------------------------------------------------------------------

// Runs a check and writes its report: what it prints, and its result by its exit status. Only what is committed counts.
static int receipt_run(const char* report, const char* kind, const char* item, int count, char** command)
{
    FILE* const file = fopen(report, "w");
    int status = 2;
    if (file == NULL || system("git diff --quiet HEAD") != 0)
    {
        fprintf(stderr, "receipt: %s\n", file == NULL ? "the report can't be written" : "the tree has changes that aren't committed");
    }
    else
    {
        fputc('$', file);
        for (int i = 0; i < count; i += 1)
        {
            fprintf(file, " %s", command[i]);
        }
        fputc('\n', file);
        fflush(file);
        const pid_t child = fork();
        if (child == 0)
        {
            (void)dup2(fileno(file), 1);
            (void)dup2(fileno(file), 2);
            char** const arguments = calloc((size_t)count + 1u, sizeof(char*));
            memcpy(arguments, command, (size_t)count * sizeof(char*));
            execvp(arguments[0], arguments);
            _exit(127);
        }
        int ended = 0;
        const bool good = child > 0 && waitpid(child, &ended, 0) == child && WIFEXITED(ended) && WEXITSTATUS(ended) == 0;
        fseek(file, 0, SEEK_END);
        fprintf(file, "\nevidence head %s %s\nevidence result %s %s %s\nevidence end\n", asked("git rev-parse 'HEAD^{commit}'"), asked("git rev-parse 'HEAD^{tree}'"), kind, item, good ? "pass" : "fail");
        status = good ? 0 : 1;
    }
    if (file != NULL && fclose(file) != 0)
    {
        status = 2;
    }
    return status;
}

// Writes receipt.txt for all files *.report of a directory. REVISIONS are the base, the renamed parent and its patch, both NULL if no program has another name,
// and the candidate.
static int receipt_make(const char* directory, char* const revisions[4])
{
    Lines names = { 0 };
    DIR* const stream = opendir(directory);
    for (const struct dirent* entry = stream != NULL ? readdir(stream) : NULL; entry != NULL; entry = readdir(stream))
    {
        const size_t length = strlen(entry->d_name);
        if (length > 7u && strcmp(entry->d_name + length - 7u, ".report") == 0 && is_plain(entry->d_name))
        {
            lines_add(&names, text_of("%s", entry->d_name));
        }
    }
    if (stream != NULL)
    {
        closedir(stream);
    }
    if (names.count != 0u)
    {
        qsort(names.items, names.count, sizeof(char*), name_order);
    }
    char* trees[3];
    char* commits[3];
    static const uint32_t from[3] = { 0u, 1u, 3u };
    bool good = names.count != 0u;
    for (uint32_t i = 0u; i < 3u && good; i += 1u)
    {
        const char* const revision = revisions[from[i]] != NULL ? revisions[from[i]] : revisions[0];
        good = strspn(revision, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._/~^-") == strlen(revision) && revision[0] != '-';
        commits[i] = good ? asked(text_of("git rev-parse '%s^{commit}'", revision)) : "";
        trees[i] = good ? asked(text_of("git rev-parse '%s^{tree}'", revision)) : "";
        good = good && is_hash(commits[i], 40u) && is_hash(trees[i], 40u);
    }
    FILE* const file = good ? fopen(text_of("%s/receipt.txt", directory), "w") : NULL;
    if (file != NULL)
    {
        const char* const renamed = revisions[1] != NULL ? text_of("%s %s %s %s", commits[1], trees[1], revisions[2], sha256_of(directory, revisions[2])) : BUSTER_RECEIPT_UNNAMED;
        fprintf(file, "receipt 1\nbase %s %s\nrenamed %s\ntree %s\n", commits[0], trees[0], renamed, trees[2]);
        for (uint32_t i = 0u; i < names.count; i += 1u)
        {
            fprintf(file, "report %s %s\n", names.items[i], sha256_of(directory, names.items[i]));
        }
    }
    good = file != NULL && fclose(file) == 0;
    printf("receipt: %s\n", good ? "receipt.txt is written; next: receipt check" : "there are no *.report files, or a revision that Git doesn't know");
    return good ? 0 : 2;
}

// ---------------------------------------------------------------------------
// The self-test
// ---------------------------------------------------------------------------

// A small repository with a parent, its renamed one and a candidate, and a record that shows everything. Then one fault after
// another, each of which has to be refused in its own words.
typedef struct Fault Fault;
struct Fault
{
    const char* what;
    const char* command; // in the record's directory, with $R for the repository
    const char* refusal; // or null if the receipt is still good
    bool before;         // the receipt is made after the command, so that its hashes are right
};

#define BUSTER_RECEIPT_COMMENT "https://github.com/buster14a/buster/pull/1#issuecomment-1"
#define BUSTER_RECEIPT_NONE "0123456789abcdef0123456789abcdef01234567"

static const char test_inventory[] = "# Entries\n\na/row\n  proves   x\n  today    correctness.tests: Test a row\n\na/gate\n  today    wf_gates opt: something\n\na/half\n  today    9700x.yml glue fixture: half\n"
                                     "  today    9700x.yml policy: Qualify the other half\n\na/own\n  today    9700x.yml qualification: Require everything\n\na/native\n  today    9700x.yml benchmark-prepare: Run natively\n\n"
                                     "a/night\n  today    night.yml test: Test at night\n\na/hand\n  today    tools/hand.c: --self-test\n\nspeed/build\n  today    src/buster/tools/dev/bench.c: --build-times\n";

static const Fault faults[] = {
    { "nothing wrong", "true", NULL, true },
    { "a report that has changed since", "echo more >> code.report", "code.report isn't the file that the receipt was made for", false },
    { "a report that is gone", "rm code.report", "code.report isn't there", false },
    { "a report that is named twice", "grep code.report receipt.txt > x; cat x >> receipt.txt", "names code.report twice", false },
    { "another base", "sed -i 's/^base ....../base 000000/' receipt.txt", "this candidate starts from", false },
    { "another tree", "sed -i 's/^tree ....../tree 000000/' receipt.txt", "and this candidate has", false },
    { "a report of another tree", "sed -i 's/^\\(evidence head [^ ]*\\) ....../\\1 000000/' code.report", "code.report is of the tree 000000", true },
    { "a report without its tree", "sed -i '/^evidence head/d' times.report", "times.report is of the tree that it doesn't name", true },
    { "a report of another base", "sed -i 's/^evidence base ....../evidence base 000000/' objects.report", "neither the unchanged nor the renamed parent", true },
    { "a report with two bases", "sed -i 's/^evidence base .*/&\\n&/' objects.report", "objects.report names two revisions as its base", true },
    { "a receipt of another version", "sed -i '1s/.*/receipt 2/' receipt.txt", "has no receipt.txt that begins with", false },
    { "a line of the receipt that can't be read", "echo 'all is well' >> receipt.txt", "the receipt has a line that can't be read", false },
    { "a receipt without the renamed parent", "sed -i '/^renamed/d' receipt.txt", "doesn't name the base, the renamed parent", false },
    { "a patch that does more than the renamed parent has", "sed -i 's/buster-cc,/buster-dd,/' names.patch", "not the tree", true },
    { "a patch that doesn't apply", "sed -i 's/^-.*/-something else/' names.patch", "the patch doesn't apply", true },
    { "a report whose own control has failed, with all its results", "sed -i 's/^evidence end/evidence void the client links without its daemon/' linked.report", "linked.report shows nothing by its own word: the client links", true },
    { "the same, with an end behind it", "sed -i 's/^evidence end/evidence void the client links without its daemon\\n&/' linked.report", "linked.report shows nothing by its own word", true },
    { "a report that was cut short", "sed -i '/^evidence end/d' linked.report", "linked.report has no end", true },
    { "evidence behind the end", "echo 'evidence input more 0123456789abcdef' >> linked.report", "evidence behind its end", true },
    { "a line that can't be read", "sed -i 's/^evidence end/evidence something\\n&/' linked.report", "a line of evidence that can't be read", true },
    { "a kind that nobody knows", "sed -i 's/^evidence end/evidence result luck today good\\n&/' linked.report", "a result that nobody knows", true },
    { "a program that wasn't compared", "sed -i '/result code buster-cxx/d' code.report", "code buster-cxx is missing", true },
    { "other code", "sed -i 's/result code buster-ld same/result code buster-ld different/' code.report", "code buster-ld in code.report is `different`", true },
    { "code with an exception of same-code", "sed -i 's/result code buster-ld same/result code buster-ld excepted/' code.report", "code buster-ld in code.report is `excepted`", true },
    { "code against the unchanged parent", "sed -i \"s/^evidence base .*/$(grep '^evidence base' hot.report)/\" code.report", "compares with the unchanged parent in code.report, and has to compare with the renamed parent", true },
    { "hot functions against the renamed parent", "sed -i \"s/^evidence base .*/$(grep '^evidence base' code.report)/\" hot.report",
      "compares with the renamed parent in hot.report, and has to compare with the unchanged parent", true },
    { "timings against the renamed parent", "sed -i \"s/^evidence base .*/$(grep '^evidence base' code.report)/\" speed.report", "compares with the renamed parent in speed.report", true },
    // The renamed parent and the candidate both moved by 64 bytes, so their code is the same, and nobody timed it.
    { "a hot function that has moved from the unchanged parent, without the timings", "sed -i 's/result hot buster-cc wf_eval_expr stays 0x1000 0x1000/result hot buster-cc wf_eval_expr moved 0x1000 0x0fc0/' hot.report",
      "speed buster-cc sqlite3 is missing", true },
    { "the same for C++", "sed -i 's/result hot buster-cxx wf_lex_tile_core stays/result hot buster-cxx wf_lex_tile_core moved/' hot.report", "speed buster-cxx headers is missing", true },
    { "a hot function that was never looked for", "sed -i '/result hot buster-cxx wf_lex_tile_core/d' hot.report", "hot buster-cxx wf_lex_tile_core is missing", true },
    { "one that has another name", "sed -i 's/result hot buster-opt wf_encode_flush/result hot buster-opt wf_encode_flash/' hot.report", "hot buster-opt wf_encode_flush is missing", true },
    { "a row that wasn't timed", "sed -i '/result speed buster-ld grown-synthcpp_g/d' speed.report", "speed buster-ld grown-synthcpp_g is missing", true },
    { "the noisy rows without their mean", "sed -i '/result speed buster-ld together/d' speed.report", "speed buster-ld together is missing", true },
    { "a row that is there twice", "sed -i 's/^evidence result speed buster-ld raddbg-one .*/&\\n&/' speed.report", "speed buster-ld raddbg-one is there twice", true },
    { "a row that is over", "sed -i 's/buster-ld synth_o-one within/buster-ld synth_o-one over/' speed.report", "speed buster-ld synth_o-one in speed.report is `over`", true },
    { "a row that is undecided", "sed -i 's/buster-ld letter-synth_o within/buster-ld letter-synth_o undecided/' speed.report", "speed buster-ld letter-synth_o in speed.report is `undecided`", true },
    { "the same, accepted by the owner",
      "sed -i 's/buster-ld letter-synth_o within/buster-ld letter-synth_o undecided/' speed.report; sed -i \"s/^report speed.report .*/report speed.report $(sha256sum < speed.report | cut -c1-64)/\" receipt.txt; "
      "echo 'exception speed buster-ld letter-synth_o " BUSTER_RECEIPT_COMMENT "' >> receipt.txt",
      NULL, false },
    { "an exception without a comment",
      "sed -i 's/buster-ld letter-synth_o within/buster-ld letter-synth_o undecided/' speed.report; sed -i \"s/^report speed.report .*/report speed.report $(sha256sum < speed.report | cut -c1-64)/\" receipt.txt; "
      "echo 'exception speed buster-ld letter-synth_o https://example.com/yes' >> receipt.txt",
      "doesn't link a comment", false },
    { "an exception that accepts nothing", "echo 'exception times release " BUSTER_RECEIPT_COMMENT "' >> receipt.txt", "the exception for times release accepts nothing", false },
    { "an exception for other code",
      "sed -i 's/result code buster-ld same/result code buster-ld different/' code.report; sed -i \"s/^report code.report .*/report code.report $(sha256sum < code.report | cut -c1-64)/\" receipt.txt; "
      "echo 'exception code buster-ld " BUSTER_RECEIPT_COMMENT "' >> receipt.txt",
      "code buster-ld in code.report is `different`", false },
    { "a corpus that wasn't compared", "sed -i '/result objects lnk O2/d' objects.report", "objects lnk O2 is missing", true },
    { "a corpus with a unit less", "sed -i 's/objects musl1336 O2 same 1336/objects musl1336 O2 same 1335/' objects.report", "has `1335` units, and the corpus has 1336", true },
    { "a corpus of other files", "sed -i 's/^evidence input lua33 ..../evidence input lua33 0000/' objects.report", "objects lua33 O0 in objects.report saw other files than those of the corpus", true },
    { "a corpus without a hash", "sed -i '/^evidence input lua33/d' objects.report", "objects lua33 O0 in objects.report doesn't say which files of the corpus it saw", true },
    { "the compiler's timings, which a hot function that has moved asks for", "sed -i 's/result hot buster-cc wf_eval_expr stays 0x1000 0x1000/result hot buster-cc wf_eval_expr moved 0x1000 0x0fc0/' hot.report; mv cc.spare speed-cc.report", NULL, true },
    { "timings that don't say which files they are of, although another report does", "sed -i 's/result hot buster-cc wf_eval_expr stays 0x1000 0x1000/result hot buster-cc wf_eval_expr moved 0x1000 0x0fc0/' hot.report; mv cc.spare speed-cc.report; sed -i '/^evidence input lua33/d' speed-cc.report",
      "speed buster-cc lua33 in speed-cc.report doesn't say which files of the corpus it saw", true },
    { "timings of other files", "sed -i 's/result hot buster-cc wf_eval_expr stays 0x1000 0x1000/result hot buster-cc wf_eval_expr moved 0x1000 0x0fc0/' hot.report; mv cc.spare speed-cc.report; sed -i 's/^evidence input lua33 ..../evidence input lua33 0000/' speed-cc.report", "speed buster-cc lua33 in speed-cc.report saw other files", true },
    { "links that don't say what was linked", "sed -i '/^evidence input links/d' speed.report", "speed buster-ld text-synth_o in speed.report doesn't say what was linked", true },
    { "build times without their toolchain", "sed -i '/^evidence toolchain builds/d' times.report", "times release in times.report doesn't say which toolchain made it", true },
    { "code without its toolchain", "sed -i '/^evidence toolchain clang/d' code.report", "code buster-cc in code.report doesn't say which toolchain made it", true },
    { "a corpus that nobody knows", "sed -i 's/^evidence end/evidence result objects doom O2 same 1\\n&/' objects.report", "objects doom O2 in objects.report isn't on the list", true },
    { "an output that differs", "sed -i 's/linked raddbg daemon same/linked raddbg daemon different/' linked.report", "linked raddbg daemon in linked.report is `different`", true },
    { "a program without its hash", "sed -i '/^evidence program base buster-opt/d' objects.report", "doesn't say which buster-opt of the unchanged parent it saw", true },
    { "objects from a different candidate buster-cc", "sed -i 's/^evidence program head buster-cc .*/evidence program head buster-cc 0000000000000000/' objects.report", "objects.report has buster-cc of the candidate with the hash 0000", true },
    { "objects from a different candidate buster-opt", "sed -i 's/^evidence program head buster-opt .*/evidence program head buster-opt 0000000000000000/' objects.report", "objects.report has buster-opt of the candidate with the hash 0000", true },
    { "a program that two reports saw differently", "sed -i 's/^evidence program head buster-ld ..../evidence program head buster-ld 0000/' linked.report", "buster-ld of the candidate with the hash 0000", true },
    { "a padded program without its hash", "sed -i '/^evidence program head buster-ld+/d' speed.report", "doesn't say which buster-ld of the candidate it saw", true },
    { "another clang", "sed -i 's/^evidence toolchain clang ..../evidence toolchain clang 0000/' objects.report", "toolchain clang with the hash 0000", true },
    { "a fixture of C++ that wasn't read", "sed -i '/cxx names declarations/d' cxx.report", "cxx names declarations is missing", true },
    { "a refused fixture of C++ that wasn't read", "sed -i '/cxx refused-names tokens/d' cxx.report", "cxx refused-names tokens is missing", true },
    { "a slower build", "sed -i 's/times develop within/times develop slower/' times.report", "times develop in times.report is `slower`", true },
    { "C++ fixtures that have moved away", "rm \"$R\"/src/samples/compiler/cxx/*.cpp && sed -i '/^evidence result cxx /d' *.report", "the candidate's tree has no C++ fixtures", true },
    { "a C++ fixture less, and none of its evidence", "rm \"$R\"/src/samples/compiler/cxx/names.cpp && sed -i '/^evidence result cxx names /d' cxx.report", "the base has the C++ fixture names.cpp, and the candidate has it no more", true },
    { "a hot function less in the tool's list", "sed -i 's/, \"wf_b\"//' \"$R\"/src/buster/tools/dev/hot_functions.h", "has wf_b, and the candidate's has it no more", true },
    { "a corpus with another hash in the tool's list", "sed -i 's/0123abcd/0123abce/' \"$R\"/src/buster/tools/dev/corpora.h", "has 0123abcd, and the candidate's has it no more", true },
    { "a clean build whose wall time is open", "sed -i 's/times develop within/times develop open/' times.report", NULL, true },
    { "an edit whose wall time is open", "sed -i 's/times import within/times import open/' times.report", "times import in times.report is `open`", true },
    { "a check that failed", "sed -i 's/test a\\/hand pass/test a\\/hand fail/' hand.report", "test a/hand in hand.report is `fail`", true },
    { "a check that wasn't run", "rm hand.report", "test a/hand is missing", true },
    { "a move that isn't finished", "sed -i 's/move left pass/move left fail/' move.report", "move left in move.report is `fail`", true },
    { "an entry of the inventory without a category", "printf '\\na/new\\n  today    new.yml test: Something\\n' >> $R/src/tests/inventory.txt", "a/new has no category", true },
    { "an entry that is in no list of ways", "printf '\\na/new\\n  proves   x\\n' >> $R/src/tests/inventory.txt; printf '  today    9700x.yml unknown: Something\\n' >> $R/src/tests/inventory.txt", "a/new has no category", true },
    { "a tree without an inventory", "rm $R/src/tests/inventory.txt", "the candidate's tree has no inventory", true },
    { "an entry that is gone", "sed -i 's/^a\\/night/a\\/day/' $R/src/tests/inventory.txt", "had a/night in the base", true },
};

// A run in which everything is right, and what else can stand there.
static const char test_steps[] = "step\tTests on Ubuntu 26.04 (vector) / Vector draw 1, candidate 1\tsuccess\tRun correctness tests within the hosted CPU budget\tsuccess\n"
                                 "step\tTests on Ubuntu 26.04 (vector) / Vector draw 1, candidate 2\tsuccess\tRun correctness tests within the hosted CPU budget\tskipped\n"
                                 "step\tWavefront gates / Vector draw 1, candidate 1\tsuccess\tRun the wavefront gates\tsuccess\n"
                                 "step\tCI glue fixtures\tsuccess\tTest the nightly glue and the 9700X's caches against fixtures\tsuccess\n"
                                 "step\tMeasurement storage policy\tsuccess\tQualify the other half\tskipped\n"
                                 "step\tIntegration qualification\t\tRequire everything\t\n"
                                 "step\tPrepare native campaign on Benchpress\tskipped\t\t\n";

static const Fault queue_faults[] = {
    { "nothing wrong", "true", NULL, false },
    { "a job that succeeded and skipped the step", "sed -i 's/Run the wavefront gates\\tsuccess/Run the wavefront gates\\tskipped/' steps.tsv", "a/gate isn't shown", false },
    { "a step that isn't there", "sed -i '/Run the wavefront gates/d' steps.tsv", "a/gate isn't shown", false },
    { "another step of the gates", "sed -i 's/Run the wavefront gates/Run the wavefront gates under MemorySanitizer/' steps.tsv", "a/gate isn't shown", false },
    { "a step that failed in one job", "sed -i 's/budget\\tskipped/budget\\tfailure/' steps.tsv", "a/row: `correctness.tests: Test a row` neither succeeded nor was skipped", false },
    { "a step that hasn't ended", "sed -i 's/budget\\tskipped/budget\\t/' steps.tsv", "neither succeeded nor was skipped", false },
    { "both halves skipped", "sed -i 's/against fixtures\\tsuccess/against fixtures\\tskipped/' steps.tsv", "a/half isn't shown", false },
    { "a native job that ran", "sed -i 's/Benchpress\\tskipped/Benchpress\\tsuccess/' steps.tsv", "never run for a candidate", false },
    { "a list that isn't one", "echo no > steps.tsv", "isn't a list of steps", false },
    { "a tree without an inventory", "rm $R/src/tests/inventory.txt", "the candidate's tree has no inventory", false },
    { "an entry without a category", "printf '\\na/new\\n  today    new.yml test: Something\\n' >> $R/src/tests/inventory.txt", "a/new has no category", false },
};

static bool test_command(const char* directory, const char* root, const char* command)
{
    return system(text_of("cd '%s' && R='%s' && { %s; }", directory, root, command)) == 0;
}

// Writes a report of the good record: the revisions, the programs of both sides, and what LINES has.
static bool test_report(const char* directory, const char* name, const Revision* base, const Revision* head, const char* programs, bool padded, const Lines* lines)
{
    FILE* const file = fopen(text_of("%s/%s.report", directory, name), "w");
    bool good = file != NULL;
    if (good)
    {
        fprintf(file, "what the tool says to people\n");
        if (base != NULL)
        {
            fprintf(file, "evidence base %s %s\n", base->commit, base->tree);
        }
        fprintf(file, "evidence head %s %s\n", head->commit, head->tree);
        char* const copy = text_of("%s", programs);
        for (char* program = strtok(copy, " "); program != NULL; program = strtok(NULL, " "))
        {
            // Each side has a hash of its own, the same wherever that side is, and padding makes it another program.
            const unsigned salt = (unsigned)strlen(program_name(program)) * 16u + (padded ? 8u : 0u);
            fprintf(file, "evidence program base %s%s %.12s%04x\n", program, padded ? "+528" : "", base->commit, salt + 1u);
            fprintf(file, "evidence program head %s%s %.12s%04x\n", program, padded ? "+528" : "", head->commit, salt + 2u);
        }
        for (uint32_t i = 0u; i < lines->count; i += 1u)
        {
            fprintf(file, "%s\n", lines->items[i]);
        }
        fprintf(file, "evidence toolchain clang 0123456789abcdef\nevidence end\n");
        good = fclose(file) == 0;
    }
    return good;
}

// The good record. What stands in it is counted by hand below, so that a list which has lost something is noticed.
static bool test_record(const char* directory, const Revision revisions[3])
{
    Lines code = { 0 };
    Lines hot = { 0 };
    Lines objects = { 0 };
    Lines linked = { 0 };
    Lines cxx = { 0 };
    Lines speed = { 0 };
    Lines times = { 0 };
    Lines move = { 0 };
    Lines hand = { 0 };
    static const char* const programs[] = { "buster-cc", "buster-opt", "buster-cxx", "buster-ld", "buster-ldc" };
    for (uint32_t p = 0u; p < 5u; p += 1u)
    {
        lines_add(&code, text_of("evidence result code %s same", program_name(programs[p])));
        for (uint32_t h = 0u; shipped[p].hot[h] != NULL; h += 1u)
        {
            const bool moved = p == 3u;
            lines_add(&hot, text_of("evidence result hot %s %s %s 0x1000 %s", program_name(programs[p]), shipped[p].hot[h], moved ? "moved" : "stays", moved ? "0x1040" : "0x1000"));
        }
    }
    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
    {
        lines_add(&objects, text_of("evidence input %s %s", wf_corpus_kinds[c].label, wf_corpus_kinds[c].hash));
        lines_add(&objects, text_of("evidence result objects %s O0 same %u", wf_corpus_kinds[c].label, wf_corpus_kinds[c].units));
        lines_add(&objects, text_of("evidence result objects %s O2 same %u", wf_corpus_kinds[c].label, wf_corpus_kinds[c].units));
    }
    for (uint32_t i = 0u; i < 10u; i += 1u)
    {
        lines_add(&linked, text_of("evidence result linked %s linker same", linked_inputs[i]));
        lines_add(&linked, text_of("evidence result linked %s daemon same", linked_inputs[i]));
        lines_add(&linked, text_of("evidence result linked %s fallback same", linked_inputs[i]));
        lines_add(&speed, text_of("evidence result speed buster-ld %s-default within 1.0010 0.9960 1.0060", linked_inputs[i]));
        lines_add(&speed, text_of("evidence result speed buster-ld %s-one within 1.0010 0.9960 1.0060", linked_inputs[i]));
    }
    for (uint32_t i = 0u; rows_linker[i] != NULL; i += 1u)
    {
        lines_add(&speed, text_of("evidence result speed buster-ld %s within 1.0010 0.9960 1.0060", rows_linker[i]));
    }
    lines_add(&cxx, "evidence result cxx names tokens same");
    lines_add(&cxx, "evidence result cxx names declarations same");
    lines_add(&cxx, "evidence result cxx refused-names tokens same");
    lines_add(&cxx, "evidence result cxx refused-names declarations same");
    for (uint32_t i = 0u; i < sizeof(build_scenarios) / sizeof(build_scenarios[0]); i += 1u)
    {
        lines_add(&times, text_of("evidence result times %s within", build_scenarios[i]));
    }
    lines_add(&times, "evidence toolchain builds-on-the-9700X 0123456789abcdef");
    lines_add(&speed, "evidence input links 0123456789abcdef");
    // The compiler's timings, which nobody asks for as long as its hot functions stay: a file that isn't a report yet. As speed-cc.report it's
    // read behind objects.report, which names the same corpora.
    Lines spare = { 0 };
    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
    {
        lines_add(&spare, text_of("evidence input %s %s", wf_corpus_kinds[c].label, wf_corpus_kinds[c].hash));
        lines_add(&spare, text_of("evidence result speed buster-cc %s within 1.0010", wf_corpus_kinds[c].label));
    }
    lines_add(&move, "evidence result move left pass");
    lines_add(&move, "evidence result move again pass");
    lines_add(&hand, "evidence result test a/hand pass");
    const bool counted = code.count == 5u && objects.count == 24u && linked.count == 30u && speed.count == 37u && times.count == 8u && hot.count >= 5u;
    return counted && test_report(directory, "cc", &revisions[0], &revisions[2], "buster-cc", true, &spare) && rename(text_of("%s/cc.report", directory), text_of("%s/cc.spare", directory)) == 0 &&
           test_report(directory, "code", &revisions[1], &revisions[2], "buster-cc buster-opt buster-cxx buster-ld buster-ldc", false, &code) &&
           test_report(directory, "hot", &revisions[0], &revisions[2], "buster-cc buster-opt buster-cxx buster-ld buster-ldc", false, &hot) &&
           test_report(directory, "objects", &revisions[0], &revisions[2], "buster-cc buster-opt", false, &objects) &&
           test_report(directory, "linked", &revisions[0], &revisions[2], "buster-ld buster-ldc", false, &linked) && test_report(directory, "cxx", &revisions[0], &revisions[2], "buster-cxx", false, &cxx) &&
           test_report(directory, "speed", &revisions[0], &revisions[2], "buster-ld", true, &speed) && test_report(directory, "times", &revisions[0], &revisions[2], "", false, &times) &&
           test_report(directory, "move", NULL, &revisions[2], "", false, &move) && test_report(directory, "hand", NULL, &revisions[2], "", false, &hand);
}

static bool test_write(const char* path, const char* text)
{
    const bool there = system(text_of("mkdir -p \"$(dirname '%s')\"", path)) == 0;
    FILE* const file = there ? fopen(path, "w") : NULL;
    const bool written = file != NULL && fputs(text, file) >= 0;
    return file != NULL && fclose(file) == 0 && written;
}

static bool test_judged(const Fault* fault, const Problems* problems)
{
    const bool right = fault->refusal == NULL ? problems->count == 0u : problems->count != 0u && strstr(problems->text, fault->refusal) != NULL;
    if (!right)
    {
        printf("::error::receipt's self-test: %s: %s%s\n", fault->what, problems->count == 0u ? "nothing is refused" : "refused with: ", problems->text);
    }
    return right;
}

// The inventory of the tree that this runs in: a check that nobody has told this tool about would stop the next candidate that needs a receipt,
// long after it came in.
static bool test_own_inventory(void)
{
    Inventory own = { 0 };
    bool good = inventory_read(".", inventory_path("."), &own);
    for (uint32_t e = 0u; e < own.count; e += 1u)
    {
        if (own.entries[e].category == CATEGORY_NONE)
        {
            printf("::error::receipt's self-test: the inventory's %s has no category: `ways` has to say how `%s` is shown\n", own.entries[e].name, own.entries[e].way_count != 0u ? own.entries[e].ways[0].text : "");
            good = false;
        }
    }
    return good || access(inventory_path("."), F_OK) != 0;
}

// Whether a candidate's run has to show everything: it does if the candidate moves code, or if nobody says what it changes. NEED gets why.
static bool queue_asked(const char* files, const char* base, const char* root, const char** need)
{
    const char* const list = files != NULL ? moves_file(files) : NULL;
    *need = files == NULL ? "nobody has said what it changes" : list == NULL ? text_of("%s can't be read", files) : moves_need(root, base, NULL, list);
    return *need != NULL;
}

static int self_test(void)
{
    const bool known = test_own_inventory();
    char* const work = asked("mktemp -d");
    char* const root = text_of("%s/repository", work);
    char* const good_record = text_of("%s/good", work);
    char* const record = text_of("%s/record", work);
    bool ok = work[0] != '\0' &&
              system(text_of("mkdir -p '%s/.github/workflows' '%s/src/samples/compiler/cxx' '%s' && cd '%s' && printf 'runs buster-" "wf-cc, not buster-" "wf-ccx\\nmore\\n' > names.c && for f in src/buster/tools/dev/hot_functions.h src/buster/tools/dev/corpora.h; do mkdir -p \"$(dirname $f)\" || exit 1; done && "
                             "printf '#define HOT \"wf_a\", \"wf_b\" // \"not a name\"\\n' > src/buster/tools/dev/hot_functions.h && printf '{ .label = \"one\", .hash = \"0123abcd\" }\\n' > src/buster/tools/dev/corpora.h && touch src/samples/compiler/cxx/names.cpp src/samples/compiler/cxx/refused-names.cpp && "
                             "printf 'on:\\n  merge_group:\\njobs:\\n' > .github/workflows/9700x.yml && printf 'on:\\n  schedule:\\njobs:\\n' > .github/workflows/night.yml && "
                             "printf 'on:\\n  merge_group:\\njobs:\\n' > .github/workflows/new.yml",
                             root, root, good_record, root)) == 0 &&
              test_write(text_of("%s/src/tests/inventory.txt", root), test_inventory);
    ok = ok && system(text_of("cd '%s' && git init -q -b main . && git config user.name test && git config user.email test@example.com && git config commit.gpgsign false && git config core.hooksPath /dev/null && git add -A && "
                              "git commit -q -m base && git tag base && sed -i 's/buster-" "wf-cc,/buster-cc,/' names.c && git diff > '%s/names.patch' && git commit -q -a -m renamed && git tag renamed && "
                              "git checkout -q base && sed -i 's/buster-" "wf-cc,/buster-cc,/' names.c && git mv names.c moved.c && git commit -q -a -m candidate && git tag candidate",
                              root, good_record)) == 0;
    static char* const names[4] = { "base", "renamed", "names.patch", "candidate" };
    Revision revisions[3] = { 0 };
    static const uint32_t from[3] = { 0u, 1u, 3u };
    for (uint32_t i = 0u; i < 3u && ok; i += 1u)
    {
        revisions[i].commit = asked(text_of("cd '%s' && git rev-parse '%s^{commit}'", root, names[from[i]]));
        revisions[i].tree = asked(text_of("cd '%s' && git rev-parse '%s^{tree}'", root, names[from[i]]));
        ok = is_hash(revisions[i].tree, 40u);
    }
    ok = ok && test_record(good_record, revisions) && chdir(root) == 0;
    if (!ok)
    {
        puts("::error::receipt's self-test: its repository and its good record can't be made");
    }
    uint32_t judged = 0u;
    fflush(stdout);
    const int out = dup(1);
    const int nothing = open("/dev/null", O_WRONLY);
    for (uint32_t f = 0u; f < sizeof(faults) / sizeof(faults[0]) && ok; f += 1u)
    {
        const Fault* const fault = &faults[f];
        Problems problems = { .quiet = true };
        bool made = system(text_of("rm -rf '%s' && cp -r '%s' '%s'", record, good_record, record)) == 0;
        made = made && (!fault->before || test_command(record, root, fault->command));
        // receipt_make says what is next, which nobody has to read here.
        (void)dup2(nothing, 1);
        made = made && receipt_make(record, names) == 0;
        fflush(stdout);
        (void)dup2(out, 1);
        made = made && (fault->before || test_command(record, root, fault->command));
        const Asked wants = { .base_commit = revisions[0].commit, .base_tree = revisions[0].tree, .tree = revisions[2].tree, .root = root };
        receipt_check(&problems, record, &wants);
        ok = made && test_judged(fault, &problems) && system("git checkout -q -- .") == 0;
        judged += 1u;
    }
    for (uint32_t f = 0u; f < sizeof(queue_faults) / sizeof(queue_faults[0]) && ok; f += 1u)
    {
        Problems problems = { .quiet = true };
        const char* const steps = text_of("%s/steps.tsv", work);
        const bool made = test_write(steps, test_steps) && test_command(work, root, queue_faults[f].command);
        queue_check(&problems, steps, root);
        ok = made && test_judged(&queue_faults[f], &problems) && system("git checkout -q -- .") == 0;
        judged += 1u;
    }
    // Renamed parents that do more than their patch should, each with a patch that makes exactly their tree and a report about them.
    static const Fault more[] = {
        { "a renamed parent with another statement", "sed -i 's/more/less/' names.c", "names.patch changes more than the programs' names in line 2 of names.c", true },
        { "one with a name and something else in a line", "sed -i 's/runs/starts/' names.c", "names.patch changes more than the programs' names in line 1 of names.c", true },
        { "one with a longer word's name", "sed -i 's/buster-" "wf-ccx/buster-ccx/' names.c", "names.patch changes more than the programs' names in line 1 of names.c", true },
        { "one with a line more", "echo new >> names.c", "names.patch changes more than the programs' names in line 3 of names.c", true },
        { "one whose last line has no end", "truncate -s -1 names.c", "names.patch changes more than the programs' names in line 2 of names.c", true },
        { "one with a file that can be executed", "chmod +x names.c", "names.patch adds, deletes or turns names.c into something else", true },
        { "one with another file", "echo new > added.c", "names.patch adds, deletes or turns added.c into something else", true },
        { "one that only renames", "true", NULL, true },
    };
    for (uint32_t f = 0u; f < sizeof(more) / sizeof(more[0]) && ok; f += 1u)
    {
        Problems problems = { .quiet = true };
        bool made = system(text_of("rm -rf '%s' && cp -r '%s' '%s' && git checkout -q base && sed -i 's/buster-" "wf-cc,/buster-cc,/' names.c && { %s; } && git add -A && git diff --cached --binary > '%s/names.patch' && "
                                   "git commit -q -m more && git tag -f more > /dev/null && git checkout -q candidate && sed -i \"s/^evidence base .*/evidence base $(git rev-parse more) $(git rev-parse 'more^{tree}')/; "
                                   "s/^\\(evidence program base [^ ]*\\) ............/\\1 $(git rev-parse more | cut -c1-12)/\" '%s/code.report'",
                                   record, good_record, record, more[f].command, record, record)) == 0;
        static char* const with[4] = { "base", "more", "names.patch", "candidate" };
        (void)dup2(nothing, 1);
        made = made && receipt_make(record, with) == 0;
        fflush(stdout);
        (void)dup2(out, 1);
        receipt_check(&problems, record, &(Asked){ .base_commit = revisions[0].commit, .base_tree = revisions[0].tree, .tree = revisions[2].tree, .root = root });
        ok = made && test_judged(&more[f], &problems);
        judged += 1u;
    }
    // No program has another name: the machine code is compared with the unchanged base too.
    static const Fault unnamed[] = {
        { "no program with another name", "true", NULL, true },
        { "code against another parent all the same", "cp good code.report", "compares with", true },
        { "a renamed parent besides", "sed -n 's/^base /renamed /p' receipt.txt | sed 's/$/ names.patch 0/' >> receipt.txt", "is there twice", false },
        { "a word that isn't the one", "sed -i 's/^renamed nothing/renamed something/' receipt.txt", "the receipt has a line that can't be read", false },
    };
    for (uint32_t f = 0u; f < sizeof(unnamed) / sizeof(unnamed[0]) && ok; f += 1u)
    {
        Problems problems = { .quiet = true };
        static char* const with[4] = { "base", NULL, NULL, "candidate" };
        bool made = system(text_of("rm -rf '%s' && cp -r '%s' '%s' && cd '%s' && cp code.report good && sed -i \"s/^evidence base .*/$(grep '^evidence base' hot.report)/\" code.report && "
                                   "{ grep -v '^evidence program base' code.report | sed '/^evidence end/d'; grep '^evidence program base' hot.report; echo 'evidence end'; } > code.new && mv code.new code.report",
                                   record, good_record, record, record)) == 0;
        made = made && (!unnamed[f].before || test_command(record, root, unnamed[f].command));
        (void)dup2(nothing, 1);
        made = made && receipt_make(record, with) == 0;
        fflush(stdout);
        (void)dup2(out, 1);
        made = made && (unnamed[f].before || test_command(record, root, unnamed[f].command));
        receipt_check(&problems, record, &(Asked){ .base_commit = revisions[0].commit, .base_tree = revisions[0].tree, .tree = revisions[2].tree, .root = root });
        ok = made && test_judged(&unnamed[f], &problems);
        judged += 1u;
    }
    // A Git that fails, without a word or after a part of its answer. The good record needs all of it.
    static const Fault broken[] = {
        { "a difference that Git can't make", "*' diff-tree '*) exit 1", "what names.patch changes can't be read", false },
        { "a difference that ends early", "*' diff-tree '*) \"$REAL\" \"$@\" | head -n 1; exit 1", "what names.patch changes can't be read", false },
        { "a part of the base's fixtures", "*' ls-tree '*cxx/*) \"$REAL\" \"$@\" | tail -n 1; exit 1", "the base's C++ fixtures can't be read", false },
        { "a part of the base's list of hot functions", "*' show '*hot_functions.h*) echo '\"wf_a\"'; exit 1", "hot_functions.h can't be read", false },
        { "no word about where the base has its lists", "*' ls-tree '*hot_functions.h*) exit 1", "hot_functions.h can't be read", false },
        { "a Git that only passes on", "nothing) exit 1", NULL, false },
    };
    const char* const path = text_of("%s", getenv("PATH") != NULL ? getenv("PATH") : "/usr/bin:/bin");
    const char* const git = asked("command -v git");
    for (uint32_t f = 0u; f < sizeof(broken) / sizeof(broken[0]) && ok; f += 1u)
    {
        Problems problems = { .quiet = true };
        (void)dup2(nothing, 1);
        bool made = system(text_of("rm -rf '%s' && cp -r '%s' '%s' && mkdir -p '%s/bin'", record, good_record, record, work)) == 0 && receipt_make(record, names) == 0;
        fflush(stdout);
        (void)dup2(out, 1);
        made = made && test_write(text_of("%s/bin/git", work), text_of("#!/bin/sh\nREAL='%s'\ncase \" $* \" in %s;; esac\nexec \"$REAL\" \"$@\"\n", git, broken[f].command)) && chmod(text_of("%s/bin/git", work), 0700) == 0 &&
               setenv("PATH", text_of("%s/bin:%s", work, path), 1) == 0;
        receipt_check(&problems, record, &(Asked){ .base_commit = revisions[0].commit, .base_tree = revisions[0].tree, .tree = revisions[2].tree, .root = root });
        ok = made && test_judged(&broken[f], &problems);
        ok = setenv("PATH", path, 1) == 0 && ok;
        judged += 1u;
    }
    // Which candidates the queue holds to that. The same cases as for `changes`.
    const char* const repository = ok ? moves_test_repository() : NULL;
    ok = ok && repository != NULL && moves_test_staged();
    for (uint32_t i = 0u; i < BUSTER_MOVES_CASES && ok; i += 1u)
    {
        const char* const files = moves_test_files(repository, &moves_cases[i]);
        const char* const list = text_of("%s/files", work);
        const char* need = "its files can't be made";
        bool one = false;
        ok = files != NULL && test_write(list, files) && queue_asked(list, "base", repository, &need) == (moves_cases[i].need != NULL) && moves_test_answer(&moves_cases[i], need);
        ok = ok && moves_test_answer(&moves_cases[i], moves_test_need(repository, files, &one)) && one;
        judged += 1u;
    }
    const char* need = NULL;
    ok = ok && queue_asked(NULL, NULL, repository, &need) && queue_asked(text_of("%s/none", work), "base", repository, &need) && need != NULL;
    ok = repository != NULL && system(text_of("rm -rf '%s'", repository)) == 0 && ok;
    // A base that isn't in the repository.
    static const Fault nowhere = { "a base that isn't there", "", "the base's inventory can't be read", false };
    if (ok)
    {
        Problems problems = { .quiet = true };
        receipt_check(&problems, record, &(Asked){ .base_commit = BUSTER_RECEIPT_NONE, .base_tree = BUSTER_RECEIPT_NONE, .tree = revisions[2].tree, .root = root });
        ok = test_judged(&nowhere, &problems);
    }
    judged += 1u;
    // A check's own report, of one that passes and one that fails, and none of a tree with changes.
    char* passes[] = { "true" };
    char* fails[] = { "false" };
    const char* const report = text_of("%s/run.report", work);
    const char* const seen = text_of("grep -q '^evidence result test a/hand %%s$' '%s' && grep -q '^evidence head %s %s$' '%s'", report, revisions[2].commit, revisions[2].tree, report);
    ok = ok && receipt_run(report, "test", "a/hand", 1, passes) == 0 && system(text_of(seen, "pass")) == 0 && receipt_run(report, "test", "a/hand", 1, fails) == 1 && system(text_of(seen, "fail")) == 0;
    ok = ok && test_write("moved.c", "changed\n");
    const int errors = dup(2);
    (void)dup2(nothing, 2);
    ok = ok && receipt_run(report, "test", "a/hand", 1, passes) == 2;
    (void)dup2(errors, 2);
    ok = ok && chdir("/") == 0;
    ok = system(text_of("rm -rf '%s'", work)) == 0 && ok && known;
    printf("receipt --self-test: %s (%u records and runs of a queue, all but a few with a fault that is refused in its own words)\n", ok ? "PASS" : "FAIL", judged);
    return ok ? 0 : 1;
}

int main(int argc, char** argv)
{
    int result = 2;
    Asked wants = { .root = "." };
    const char* files = NULL;
    const char* words[2] = { NULL, NULL };
    uint32_t count = 0u;
    const char* const command = argc > 1 ? argv[1] : "";
    const bool needs = strcmp(command, "need") == 0;
    const bool reads = strcmp(command, "check") == 0 || strcmp(command, "queue") == 0 || needs;
    bool known = true;
    for (int i = 2; i < argc && reads; i += 1)
    {
        const char** const value = strcmp(argv[i], "--base-commit") == 0 ? &wants.base_commit
                                   : strcmp(argv[i], "--base-tree") == 0 ? &wants.base_tree
                                   : strcmp(argv[i], "--tree") == 0      ? &wants.tree
                                   : strcmp(argv[i], "--root") == 0      ? &wants.root
                                   : strcmp(argv[i], "--files") == 0     ? &files
                                                                         : NULL;
        if (value != NULL && i + 1 < argc)
        {
            i += 1;
            *value = argv[i];
        }
        else if (value == NULL && argv[i][0] != '-' && count < 2u)
        {
            words[count] = argv[i];
            count += 1u;
        }
        else
        {
            known = false;
        }
    }
    if (strcmp(command, "check") == 0 && known && count == 1u && wants.base_commit != NULL && wants.base_tree != NULL && wants.tree != NULL)
    {
        Problems problems = { 0 };
        receipt_check(&problems, words[0], &wants);
        result = problems.count == 0u ? 0 : 1;
    }
    else if (strcmp(command, "queue") == 0 && known && count == 1u && (files == NULL) == (wants.base_commit == NULL) && wants.base_tree == NULL && wants.tree == NULL)
    {
        Problems problems = { 0 };
        const char* need = NULL;
        const bool measured = queue_asked(files, wants.base_commit, wants.root, &need);
        queue_check(&problems, words[0], wants.root);
        printf("receipt: %s%s\n", problems.count == 0u ? "the queue's part is shown" : measured ? "REFUSED, and this candidate needs it: " : "not shown, which this candidate doesn't need: it moves nothing",
               problems.count != 0u && measured ? need : "");
        result = problems.count != 0u && measured ? 1 : 0;
    }
    else if (needs && known && count == 1u && files == NULL && wants.base_commit == NULL && wants.base_tree == NULL && wants.tree == NULL)
    {
        const char* const paths = moves_git(wants.root, 0, text_of("diff --no-renames --name-only '%s'", words[0]));
        const char* const need = paths != NULL ? moves_need(wants.root, words[0], NULL, paths) : text_of("git can't compare it with %s", words[0]);
        printf("receipt: %s%s\n", need != NULL ? "needed, because " : "not needed: it moves nothing", need != NULL ? need : "");
        result = need != NULL ? 1 : 0;
    }
    else if (strcmp(command, "run") == 0 && argc >= 6)
    {
        result = receipt_run(argv[2], argv[3], argv[4], argc - 5, argv + 5);
    }
    else if (strcmp(command, "make") == 0 && argc == 5)
    {
        result = receipt_make(argv[2], (char*[4]){ argv[3], NULL, NULL, argv[4] });
    }
    else if (strcmp(command, "make") == 0 && argc == 7)
    {
        result = receipt_make(argv[2], argv + 3);
    }
    else if (strcmp(command, "--self-test") == 0 && argc == 2)
    {
        result = self_test();
    }
    else
    {
        fputs("usage: receipt check DIR --base-commit COMMIT --base-tree TREE --tree TREE [--root DIR] | queue STEPS.tsv [--files LIST --base-commit COMMIT] [--root DIR]\n"
              "       | need COMMIT [--root DIR] | run REPORT KIND ITEM COMMAND... | make DIR BASE [RENAMED PATCH] HEAD | --self-test\n",
              stderr);
    }
    return result;
}
