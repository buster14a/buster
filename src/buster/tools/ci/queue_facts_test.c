// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// queue-facts.c's self-test, part of its one unit. A small repository with a queue, the records and GitHub's answers stand in a temporary
// directory. A program that takes the place of `gh` knows `api PATH` alone and fails for anything else, so a write to GitHub would show.
// With a checkout's root it also compares the names and texts that the collector knows with the sources that have them.

static uint32_t qft_checks;
static uint32_t qft_failures;
static char* qft_directory;

static void qft_check(bool right, const char* what, const char* detail)
{
    qft_checks += 1u;
    qft_failures += right ? 0u : 1u;
    if (!right)
    {
        fprintf(stderr, "FAIL: %s\n%s\n", what, detail);
    }
}

static void qft_same(const char* what, const char* got, const char* wanted)
{
    qft_check(qp_is(got, wanted), what, qp_text("got    %s\nwanted %s", got, wanted));
}

static void qft_write(const char* path, const char* text)
{
    FILE* const file = fopen(path, "w");
    if (file == NULL || fputs(text, file) < 0 || fclose(file) != 0)
    {
        qf_fatal("self-test: cannot write %s", path);
    }
}

// One line of the shell in the fixture's checkout, and what it says.
static char* qft_shell(const char* format, ...) __attribute__((format(printf, 1, 2)));

static char* qft_shell(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* line = NULL;
    if (vasprintf(&line, format, arguments) < 0)
    {
        qp_die("out of memory");
    }
    va_end(arguments);
    char* command[] = { "bash", "-euo", "pipefail", "-c", line, NULL };
    char* output = NULL;
    if (qc_run(command, &output, NULL, false, false) != 0)
    {
        qf_fatal("self-test: failed: %s", line);
    }
    output[strcspn(output, "\n")] = 0;
    return output;
}

// --- Texts ---

static void qft_verdicts(void)
{
    static const char head[] = "0123456789abcdef0123456789abcdef01234567";
    static const struct
    {
        const char* text;
        const char* verdict;
        const char* commit;
    } cases[] = {
        { "**REVIEW CLEAR** — `0123456789abcdef0123456789abcdef01234567`\n\nText", "CLEAR", head },
        { "\n\n**REVIEW BLOCKED** — `0123456789abcdef0123456789abcdef01234567`", "BLOCKED", head },
        { "## REVIEW INCOMPLETE 0123456789abcdef0123456789abcdef01234567", "INCOMPLETE", head },
        { "**REVIEW CLEAR** — `833729bf9`, which is `4a932065b` with main", "CLEAR", "833729bf9" },
        { "**REVIEW BLOCKED**, by one fault", "BLOCKED", "" },
        { "REVIEW CLEAR for the decade facade 1234567890", "CLEAR", "1234567890" },
        { "REVIEW CLEAR of deadbeefx1234567", "CLEAR", "" },
        { "**REVIEW CLEARED** `0123456789abcdef`", "none", "" },
        { "> **REVIEW CLEAR** — `0123456789abcdef`", "none", "" },
        { "Answer to the **REVIEW CLEAR** — `0123456789abcdef`", "none", "" },
        { "Thanks.\n**REVIEW CLEAR** — `0123456789abcdef`", "none", "" },
        { "I looked again.\n\n**REVIEW BLOCKED** — `0123456789abcdef`", "BLOCKED", "0123456789abcdef" },
        { "Two faults.\r\nREVIEW INCOMPLETE — `0123456789abcdef`", "INCOMPLETE", "0123456789abcdef" },
        { "Two faults.\n> REVIEW BLOCKED — `0123456789abcdef`", "none", "" },
        { "review clear 0123456789abcdef", "none", "" },
        { "", "none", "" },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(cases); i += 1)
    {
        char commit[41];
        const char* const verdict = qf_verdict(cases[i].text, commit);
        qft_same(qp_text("the verdict of: %.60s", cases[i].text), qp_text("%s %s", verdict != NULL ? verdict : "none", verdict != NULL ? commit : ""), qp_text("%s %s", cases[i].verdict, cases[i].commit));
    }
}

static void qft_names(void)
{
    static const char* const cases[][2] = {
        { "Agent session: [private session](https://claude.ai/code/session_01AbC)\nModel: x", "claude:session_01AbC" },
        { "Agent session: https://claude.ai/code/session_01AbC", "claude:session_01AbC" },
        { "https://claude.ai/code/session_01AbC", "claude:session_01AbC" },
        { "Agent session: OpenAI Dot (automatic review; no share URL exposed).\nModel: OpenAI", "OpenAI-Dot" },
        { "Agent session: d8cebabf-4cb6-4094 (Antigravity session ID; no share URL)", "d8cebabf-4cb6-4094" },
        { "Agent session: [private session](https://chatgpt.com/c/6b32)", "https://chatgpt.com/c/6b32" },
        { "**Agent session:** `6b32f8b7-35c8`", "6b32f8b7-35c8" },
        { "Agent session: one two\tthree", "one-two-three" },
        { "Agent session: A\nAgent session: [private session](https://claude.ai/code/session_2)\nAgent session: A", "A claude:session_2" },
        { "No footer", "" },
        { "Agent session:", "" },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(cases); i += 1)
    {
        const QfNames names = qf_names(cases[i][0]);
        char* all = qp_text("%s", "");
        for (uint32_t k = 0; k < names.count; k += 1)
        {
            all = qp_text("%s%s%s", all, k != 0u ? " " : "", names.items[k]);
        }
        qft_same(qp_text("who wrote: %.50s", cases[i][0]), all, cases[i][1]);
    }
}

static void qft_logs(void)
{
    static const char a[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    static const char b[] = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    static const char c[] = "cccccccccccccccccccccccccccccccccccccccc";
    static const char shown[] = "Z ##[endgroup]\n9Z [command]/usr/bin/git log -1 --format=%H\n9Z";
    const struct
    {
        const char* log;
        bool named;
    } cases[] = {
        { qp_text("x\n9Z HEAD is now at ccccccc Merge %s into %s\n9%s %s\ny", a, b, shown, c), true },
        // A pull request's own program can print such lines, but only behind the checkout.
        { qp_text("9Z HEAD is now at ccccccc Merge %s into %s\n9%s %s\n9Z HEAD is now at bbbbbbb Merge %s into %s\n9%s %s\n", a, b, shown, c, b, a, shown, b), true },
        { qp_text("9Z HEAD is now at ccccccc Merge %s into %s\n9%s %s\n", a, b, shown, b), false },
        { qp_text("9Z HEAD is now at ccccccc Merge %s into %s\n", a, b), false },
        { qp_text("9Z HEAD is now at ccccccc A title\n9%s %s\n9Z HEAD is now at ccccccc Merge %s into %s\n9%s %s\n", shown, c, a, b, shown, c), false },
        { qp_text("9Z HEAD is now at ccccccc Merge %s into main\n9%s %s\n", a, shown, c), false },
        { "nothing", false },
        { NULL, false },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(cases); i += 1)
    {
        QfCheck check = { 0 };
        const bool named = qf_merge_of(cases[i].log, &check);
        const bool right = named == cases[i].named && qp_is(check.head, named ? a : qf_nobody) && qp_is(check.main, named ? b : qf_nobody) && qp_is(check.merge, named ? c : qf_nobody);
        qft_check(right, "the merge that a log names", cases[i].log != NULL ? cases[i].log : "no log");
    }
}

// --- Reports ---

// A comparison as `wf_bench` leaves it: its manifest, whose hash is its identity, its report, and the receipt of each sample.
typedef struct QftComparison QftComparison;
struct QftComparison
{
    char identity[17];
    char* manifest;
    char* report;
    char* receipts; // each between line ends
};

static void qft_identify(QftComparison* one)
{
    char hash[65];
    (void)perf_sha256(perf_literal(one->manifest), hash);
    qc_format(one->identity, sizeof(one->identity), "%.16s", hash);
}

// The programs of both sides at each placement, for the manifest and for the evidence.
static void qft_places(QftComparison* one, const char* program, const char* const* pads, uint32_t count, char** evidence, uint32_t salt)
{
    *evidence = qp_text("%s", "");
    for (uint32_t i = 0; i < count * 2u; i += 1)
    {
        const char* const side = i < count ? "base" : "head";
        char* const hash = qp_text("%016x%048x", salt * 1000u + i, i);
        one->manifest = qp_text("%s%s  %s/%s/%s\n", one->manifest, hash, side, pads[i % count], program);
        *evidence = qp_text("%sevidence program %s %s+%s %.16s\n", *evidence, side, program, pads[i % count] + 1, hash);
    }
}

static char* qft_revisions(const char* base, const char* head)
{
    return qp_text("evidence base %s 1111111111111111111111111111111111111111\nevidence head %s 2222222222222222222222222222222222222222\n", base, head);
}

// A sweep of two corpora, or of C++'s one. The first was over at one placement at first, and reads `again` there after it was timed again.
static QftComparison qft_sweep(const char* program, const char* base, const char* head, const char* again, uint32_t salt)
{
    const bool cxx = qp_is(program, "buster-cxx");
    const char* const corpora[] = { cxx ? "headers" : "sqlite3", "shell" };
    const uint32_t count = cxx ? 1u : 2u;
    QftComparison one = { .manifest = qp_text("%s %s %s %s\n%064x  wf_bench\n", cxx ? "headers" : "sqlite3,shell", qp_is(program, "buster-opt") ? "-O2" : "-", base, head, salt), .receipts = qp_text("\n") };
    char* evidence = NULL;
    qft_places(&one, program, qf_pads, BUSTER_QP_COUNT(qf_pads), &evidence, salt);
    qft_identify(&one);
    static const char* const rounds[] = { "19", "21", "17", "25", "15", "15", "15", "15" };
    static const char* const ratios[] = { "1.0001", "1.0049", "1.0002", "0.9995", "1.0003", "1.0004", "0.9990", "1.0005" };
    char* rows = qp_text("%s", "");
    char* results = qp_text("%s", "");
    for (uint32_t c = 0; c < count; c += 1)
    {
        rows = qp_text("%s| %s |", rows, corpora[c]);
        for (uint32_t i = 0; i < BUSTER_QP_COUNT(qf_pads); i += 1)
        {
            const bool over = c == 0u && i == 1u;
            rows = qp_text("%s %s%s |", rows, over ? again : ratios[i], over ? " (first 1.0120)" : qp_is(rounds[i], "25") ? "" : qp_text(" (%s rounds)", rounds[i]));
            one.receipts = qp_text("%scomplete sweep=%s cell=%s-%s copies=2 rounds=%s\n", one.receipts, one.identity, qf_pads[i], corpora[c], over ? "25" : rounds[i]);
        }
        const char* const slowest = c == 0u ? again : "1.0049";
        rows = qp_text("%s **1.0010** | %s | 1.0002 |\n", rows, slowest);
        results = qp_text("%sevidence result speed %s %s %s %s\nevidence input %s 14a3058d7a4e2831\n", results, program, corpora[c], qp_ratio(slowest) > BUSTER_QP_LIMIT ? "over" : "within", slowest, corpora[c]);
    }
    one.receipts = qp_text("%scomplete sweep=%s cell=p528-%s-again copies=4 rounds=25\n", one.receipts, one.identity, corpora[0]);
    one.report = qp_text("`%s`, head `%.9s` over its base `%.9s` on the AMD Ryzen 7 9700X (`wf_bench --sweep`, `%s`): after-itself medians in the order main, head, head, main, 4 fresh copies a build, 25 rounds unless marked.\n\n"
                         "| corpus | p0 | p528 | p1056 | p1584 | p2112 | p2640 | p3168 | p3696 | mean | slowest | main again |\n| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n%s\n"
                         "Timed again with twice the copies:\n\n| cell | ratio | main again |\n| --- | --- | --- |\n| %s at p528 | %s | 1.0005 |\n\nA verdict.\n%s\n%s%sevidence end\n",
                         program, head, base, one.identity, rows, corpora[0], again, results, qft_revisions(base, head), evidence);
    return one;
}

static QftComparison qft_linker(const char* base, const char* head)
{
    static const char* const pads[] = { "p0", "p1", "p2", "p3" };
    QftComparison one = { .manifest = qp_text("all %s %s\n%064x  wf_bench\n", base, head, 7), .receipts = qp_text("\n") };
    char* evidence = NULL;
    qft_places(&one, "buster-ld", pads, BUSTER_QP_COUNT(pads), &evidence, 7);
    qft_identify(&one);
    one.report = qp_text("`buster-ld`, head `bbbbbbbbb` over its base `aaaaaaaaa` on the X (`wf_bench --linker`, `%s`). A round has both builds twice, a link's at four places of their code.\n\n"
                         "evidence result speed buster-ld hello_pie-default within 0.9990 0.9900 1.0070\nevidence result speed buster-ld together within 1.0010 0.9980 1.0040\nevidence input links 90cf3d608e2b3d2e\n%s%sevidence program base buster-ldc+0 1111111111111111\nevidence end\n",
                         one.identity, qft_revisions(base, head), evidence);
    for (uint32_t i = 0; i < 5u; i += 1)
    {
        one.receipts = qp_text("%scomplete linker=%s inputs=90cf3d608e2b3d2e cell=hello_pie-default-%u rounds=%u\n", one.receipts, one.identity, i, 400u + i);
    }
    return one;
}

static QftComparison qft_times(const char* base, const char* head)
{
    QftComparison one = { .manifest = qp_text("release,develop,base,arena,import,lower %s %s\n%064x  wf_bench\n%064x  base.tar\n%064x  head.tar\n", base, head, 8, 9, 10), .receipts = qp_text("\n") };
    qft_identify(&one);
    one.report = qp_text("Builds of everything that ships, head `bbbbbbbbb` against its base `aaaaaaaaa` on the X (`wf_bench --build-times`, `%s`). Means of rounds of two builds each, with the 95%% interval.\n\n| Build | |\n| --- | --- |\n"
                         "| Clean, Release | 24.05 | 24.10 | +0.27%% (-1.71 to +2.24) | 153.7 | 154.1 | +0.24%% (-0.11 to +0.58) | 15 | passes, wall time open |\n"
                         "| Clean, Develop | 19.64 | 19.54 | -0.53%% (-1.45 to -0.39) | 80.5 | 79.5 | +1.29%% (+1.08 to +1.51) | 10 | **slower** |\n"
                         "| A declaration in the shared header | 18.73 | 18.76 | +0.19%% (-0.22 to +0.60) | 46.3 | 46.3 | +0.09%% (-0.05 to +0.24) | 5 | passes |\n"
                         "| A declaration beside the arena's | 4.67 | 4.30 | +0.81%% (+0.60 to +1.00) | 26.1 | 24.2 | +0.30%% (-7.39 to +0.40) | 15 | **undecided** |\n"
                         "| A function of the linker | 3.90 | 3.62 | +0.63%% (-0.10 to +1.37) | 14.5 | 11.1 | +0.10%% (-0.10 to +0.64) | 15 | **undecided** |\n"
                         "| A function of the C compiler | 18.59 | 18.61 | +0.10%% (-0.14 to +0.34) | 40.2 | 40.2 | +0.02%% (-0.11 to +0.14) | 5 | passes |\n"
                         "evidence result times release open\nevidence result times develop slower\nevidence result times base within\nevidence result times arena undecided\nevidence result times import undecided\nevidence result times lower within\n"
                         "evidence toolchain builds-on-the-9700X f6dd5c6aa12048f6\n%sevidence end\n",
                         one.identity, qft_revisions(base, head));
    static const uint32_t cells[] = { 30, 20, 5, 15, 15, 5 };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(cells); i += 1)
    {
        const uint32_t parts = i < 2u ? 2u : 1u;
        for (uint32_t k = 0; k < cells[i]; k += 1)
        {
            one.receipts = qp_text("%scomplete times=%s tools=f6dd5c6aa12048f6 cell=%s-%u-%u\n", one.receipts, one.identity, qf_builds[i][0], k / parts, k % parts);
        }
    }
    return one;
}

static char* qft_shown(const QfReport* report)
{
    return qp_text("%s %s %s %u %u %u %s\n%s", report->id, report->program, report->broken != NULL ? report->broken : report->failed ? "void" : report->end ? "finished" : "unfinished", report->placements, report->copies, report->retests, report->rows, report->results);
}

static char* qft_instead(const char* text, const char* what, const char* by)
{
    const char* const at = strstr(text, what);
    qft_check(at != NULL, "the text that a case changes is there", what);
    return at == NULL ? qp_text("%s", text) : qp_text("%.*s%s%s", (int)(at - text), text, by, at + strlen(what));
}

static char* qft_without(const char* text, const char* line)
{
    return qft_instead(text, line, "");
}

// What is wrong with a comparison by its report, its manifest and its receipts together, or an empty text.
static char* qft_wrong(const char* text, const char* manifest, const char* receipts)
{
    const char* const start = qf_next_report(text);
    const QfReport report = qf_read_report(start != NULL ? start : "");
    char* wrong = report.broken != NULL ? report.broken : qf_against_manifest(&report, manifest);
    char* const missing = wrong == NULL ? qf_missing_receipt(&report, receipts) : NULL;
    return wrong != NULL ? wrong : missing != NULL ? qp_text("lacks %s", missing) : qp_text("%s", "");
}

static void qft_reports(void)
{
    static const char a[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    static const char b[] = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    const QftComparison sweep = qft_sweep("buster-cc", a, b, "1.0040", 1);
    const QftComparison slow = qft_sweep("buster-opt", a, b, "1.0101", 2);
    const QftComparison linker = qft_linker(a, b);
    const QftComparison times = qft_times(a, b);
    const char* const id = sweep.identity;
    char* const whole = qp_text("%s buster-cc finished 8 4 1 sqlite3,shell\nresult\t%s\tsqlite3\twithin\t1.0040\nresult\t%s\tshell\twithin\t1.0049\n", id, id, id);
    const char* const t = times.identity;
    char* build = qp_text("%s builds finished 1 2 0 " BUSTER_QP_TIMES "\n", t);
    static const char* const builds[] = {
        "release-wall\topen\t1.0224", "release-cpu\twithin\t1.0058", "develop-wall\twithin\t0.9961", "develop-cpu\tslower\t1.0151", "base-wall\twithin\t1.0060", "base-cpu\twithin\t1.0024",
        // The table rounds an upper end just above 1% to 1.00, and the report still says that it's undecided.
        "arena-wall\tundecided\t1.0100", "arena-cpu\twithin\t1.0040", "import-wall\tundecided\t1.0137", "import-cpu\twithin\t1.0064", "lower-wall\twithin\t1.0034", "lower-cpu\twithin\t1.0014",
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(builds); i += 1)
    {
        build = qp_text("%sresult\t%s\t%s\n", build, t, builds[i]);
    }
    const struct
    {
        const char* what;
        const char* text;
        const char* wanted;
    } cases[] = {
        { "a sweep", sweep.report, whole },
        { "a sweep without its end", qft_without(sweep.report, "evidence end\n"), qft_instead(whole, "finished", "unfinished") },
        { "one whose own control failed", qft_instead(sweep.report, "evidence end\n", "evidence void the control failed\n"), qft_instead(whole, "finished", "void") },
        { "a sweep that is over", slow.report, qp_text("%s buster-opt finished 8 4 1 sqlite3,shell\nresult\t%s\tsqlite3\tover\t1.0101\nresult\t%s\tshell\twithin\t1.0049\n", slow.identity, slow.identity, slow.identity) },
        { "a linker's comparison", linker.report, qp_text("%s buster-ld finished 4 2 0 hello_pie-default,together\nresult\t%s\thello_pie-default\twithin\t0.9990\nresult\t%s\ttogether\twithin\t1.0010\n", linker.identity, linker.identity, linker.identity) },
        { "build times", times.report, build },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(cases); i += 1)
    {
        const char* const start = qf_next_report(cases[i].text);
        const QfReport report = qf_read_report(start != NULL ? start : "");
        qft_same(cases[i].what, qft_shown(&report), cases[i].wanted);
        qft_check(qp_is(report.base, a) && qp_is(report.head, b), "its two commits", cases[i].what);
    }
    qft_same("a sweep with its manifest and receipts", qft_wrong(sweep.report, sweep.manifest, sweep.receipts), "");
    qft_same("the optimizer's", qft_wrong(slow.report, slow.manifest, slow.receipts), "");
    qft_same("the linker's", qft_wrong(linker.report, linker.manifest, linker.receipts), "");
    qft_same("the builds'", qft_wrong(times.report, times.manifest, times.receipts), "");
    const struct
    {
        const char* what;
        const char* text;
        const char* wrong; // the beginning of what is said of it
    } broken[] = {
        { "no base", qft_without(sweep.report, qp_text("evidence base %s 1111111111111111111111111111111111111111\n", a)), "it lacks a commit" },
        { "two heads", qp_text("%sevidence head %s 1111111111111111111111111111111111111111\n", sweep.report, a), "it names no head, or two" },
        { "a short commit", qft_instead(sweep.report, qp_text("evidence head %s", b), "evidence head bbbbbbbbb"), "it names no head, or two" },
        { "one row twice", qp_text("%sevidence result speed buster-cc shell within 1.0049\n", sweep.report), "its row shell has two results" },
        { "rows of two programs", qp_text("%sevidence result speed buster-opt lua33 within 1.0\n", sweep.report), "it has results of two programs" },
        { "a row that the table lacks", qp_text("%sevidence result speed buster-cc lua33 within 1.0\n", sweep.report), "its table says something else of lua33" },
        { "an unknown verdict", qft_instead(sweep.report, "sqlite3 within", "sqlite3 fine"), "its row sqlite3 has two results, or none" },
        { "no ratio", qft_instead(sweep.report, "sqlite3 within 1.0040", "sqlite3 within"), "its row sqlite3 has two results, or none" },
        { "another ratio than the table's", qft_instead(sweep.report, "sqlite3 within 1.0040", "sqlite3 within 1.0030"), "its table says something else of sqlite3" },
        { "a pass that the table doesn't show", qft_instead(slow.report, "sqlite3 over 1.0101", "sqlite3 within 1.0101"), "its table says something else of sqlite3" },
        { "a slowest place that isn't", qft_instead(sweep.report, "| 1.0002 (17 rounds) |", "| 1.0060 (17 rounds) |"), "its table says something else of sqlite3" },
        // What was over at first has to be timed again, and be in both tables.
        { "a retest that lacks", qft_without(sweep.report, "| sqlite3 at p528 | 1.0040 | 1.0005 |\n"), "its table says something else of sqlite3" },
        { "a retest that nobody owns up to", qft_instead(sweep.report, "1.0040 (first 1.0120)", "1.0120"), "its table says something else of sqlite3" },
        { "a place that is over and wasn't timed again", qft_without(qft_instead(slow.report, "1.0101 (first 1.0120)", "1.0101"), "| sqlite3 at p528 | 1.0101 | 1.0005 |\n"), "its table says something else of sqlite3" },
        { "a retest that the first table doesn't mark", qft_instead(sweep.report, "| sqlite3 at p528 |", "| shell at p0 | 1.0001 | 1.0 |\n| sqlite3 at p528 |"), "1 cells were over at first, and 2 were timed again" },
        { "a retest of what wasn't over", qft_instead(sweep.report, "(first 1.0120)", "(first 1.0020)"), "its table says something else of sqlite3" },
        { "a placement less", qft_without(qft_without(qft_without(sweep.report, "| p3696 "), "| 1.0005 (15 rounds) "), "| 1.0005 (15 rounds) "), "its table says something else of sqlite3" },
        { "a placement twice", qft_instead(sweep.report, "| p528 |", "| p0 |"), "its table says something else of sqlite3" },
        { "a placement of its own", qft_instead(sweep.report, "| p1584 |", "| p1648 |"), "its table says something else of sqlite3" },
        { "one program for two placements", qft_instead(sweep.report, "evidence program head buster-cc+528 ", "evidence program head buster-cc+0 "), "it has two programs for head at 0" },
        { "a program less", qft_without(sweep.report, qp_text("evidence program head buster-cc+528 %016x\n", 1009)), "it has no program for the head at p528" },
        { "another program", qft_instead(sweep.report, qp_text("evidence program head buster-cc+528 %016x\n", 1009), "evidence program head buster-cc+528 0123456789abcdef\n"), "its manifest has another program at head/p528/" },
        { "an unknown program", qft_instead(qft_instead(sweep.report, "speed buster-cc sqlite3", "speed gcc sqlite3"), "speed buster-cc shell", "speed gcc shell"), "it has results of two programs, or of an unknown one" },
        { "no identity", qft_instead(sweep.report, id, ""), "its first line lacks its identity" },
        { "no copies", qft_instead(sweep.report, "4 fresh copies", "2 fresh copies"), "its first line lacks its identity or its copies" },
        { "an unknown build", qft_instead(times.report, "times lower within", "times upper within"), "it has an unknown build" },
        { "a build that the table lacks", qft_instead(times.report, "| A function of the C compiler |", "| Another function |"), "its table lacks the build lower" },
        { "a sweep's row among builds", qp_text("%sevidence result speed buster-cc shell within 1.0\n", times.report), "it has results of two programs, or of an unknown one" },
        { "no toolchain", qft_without(times.report, "evidence toolchain builds-on-the-9700X f6dd5c6aa12048f6\n"), "it lacks a commit, its inputs" },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(broken); i += 1)
    {
        const char* const manifest = strstr(broken[i].text, "--build-times") != NULL ? times.manifest : strstr(broken[i].text, "`buster-opt`") != NULL ? slow.manifest : sweep.manifest;
        char* const wrong = qft_wrong(broken[i].text, manifest, qp_text("%s%s%s", sweep.receipts, slow.receipts, times.receipts));
        qft_check(strncmp(wrong, broken[i].wrong, strlen(broken[i].wrong)) == 0, qp_text("a report with %s", broken[i].what), wrong);
    }
    // Each receipt by itself: without it the comparison isn't shown. So is one of another number of rounds, or of another comparison.
    const QftComparison* const all[] = { &sweep, &linker, &times };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(all); i += 1)
    {
        for (const char* at = all[i]->receipts + 1; *at != 0; at += strcspn(at, "\n") + 1u)
        {
            char* const line = qp_text("%.*s", (int)strcspn(at, "\n"), at);
            char* const wrong = qft_wrong(all[i]->report, all[i]->manifest, qft_without(all[i]->receipts, qp_text("%s\n", line)));
            qft_check(strncmp(wrong, "lacks complete ", 15u) == 0 && strncmp(line, wrong + 6, strlen(wrong + 6)) == 0, qp_text("without %s", line), wrong);
        }
    }
    qft_check(qft_wrong(sweep.report, sweep.manifest, qft_instead(sweep.receipts, "p528-sqlite3-again copies=4", "p528-sqlite3-again copies=2"))[0] != 0, "a retest with the first one's copies", "copies=2");
    qft_check(qft_wrong(sweep.report, sweep.manifest, qft_instead(sweep.receipts, "p0-shell copies=2 rounds=19", "p0-shell copies=2 rounds=15"))[0] != 0, "samples of other rounds", "rounds=15");
    qft_check(qft_wrong(sweep.report, sweep.manifest, slow.receipts)[0] != 0, "another comparison's samples", "the optimizer's");
    qft_check(strncmp(qft_wrong(sweep.report, NULL, sweep.receipts), "its manifest isn't", 18u) == 0, "no manifest", "NULL");
    qft_check(strncmp(qft_wrong(sweep.report, slow.manifest, sweep.receipts), "its manifest is of other", 24u) == 0, "a manifest of another driver", slow.manifest);
    qft_check(strncmp(qft_wrong(sweep.report, qft_instead(sweep.manifest, b, a), sweep.receipts), "its manifest is of other", 24u) == 0, "a manifest of another head", "head");
    qft_check(strncmp(qft_wrong(linker.report, qft_instead(linker.manifest, b, a), linker.receipts), "its manifest is of other", 24u) == 0, "a manifest of another linker", "head");
    qft_check(strncmp(qft_wrong(sweep.report, qft_instead(sweep.manifest, "sqlite3,shell", "sqlite3"), sweep.receipts), "its manifest is of other", 24u) == 0, "a manifest of fewer corpora", "corpora");
    // Two reports in one file: each ends where the next one's first line begins.
    char* const both = qp_text("# A record\n\n%s\nText\n\n%s", sweep.report, linker.report);
    const char* const first = qf_next_report(both);
    const char* const second = first != NULL ? qf_next_report(first + strcspn(first, "\n")) : NULL;
    qft_check(second != NULL && strncmp(second, "`buster-ld`", 11u) == 0 && qf_next_report(second + strcspn(second, "\n")) == NULL, "two reports in one file", both);
}

// --- What a change needs timed ---

// The self-test's own repository: programs of five units, their sources, and the build's files.
static void qft_repository(void)
{
    (void)qft_shell("mkdir -p src/buster/app src/buster/compiler/cxx src/buster/compiler/opt src/buster/linker src/buster/tools/ci cmake docs src/samples; "
                    "printf '#include <buster/compiler/unit.c>\\n#include \"cc_start.c\"\\n' > src/buster/app/cc.c; "
                    "printf '#include <buster/compiler/unit.c>\\n#include <buster/compiler/opt/codegen.c>\\n' > src/buster/app/opt.c; "
                    "printf '#include <buster/compiler/unit.c>\\n  #  include <buster/compiler/cxx/print.c>\\n' > src/buster/app/cxx.c; "
                    "printf '#include <stdio.h>\\n#include <buster/linker/link.c>\\n' > src/buster/app/ld.c; "
                    "printf '#include \"../linker/wire.h\"\\n' > src/buster/app/ldc.c; "
                    "printf 'int start;\\n' > src/buster/app/cc_start.c; printf '#include <buster/linker/link.c>\\n' > src/buster/app/main.c; "
                    "printf '#include <buster/compiler/engine.h>\\n#include \"lex.c\"\\n#include <buster/compiler/lower.c>\\n' > src/buster/compiler/unit.c; "
                    "printf '#include <buster/base.h>\\n' > src/buster/compiler/engine.h; seq 1 40 > src/buster/compiler/lex.c; seq 1 40 > src/buster/compiler/lower.c; "
                    "seq 1 9 > src/buster/compiler/opt/codegen.c; seq 1 9 > src/buster/compiler/cxx/print.c; "
                    "printf '#include <buster/base.h>\\n#include \"wire.h\"\\n' > src/buster/linker/link.c; printf 'int wire;\\n' > src/buster/linker/wire.h; printf 'int base;\\n' > src/buster/base.h; "
                    "printf 'buster-cc compile -O3\\nbuster-opt compile -O3\\nbuster-cxx compile -O3\\n' > src/buster/app/drivers.flags; echo x > src/buster/tools/ci/restructure.map; "
                    "echo b > build.sh; echo c > CMakeLists.txt; echo m > cmake/a.cmake; seq 1 40 > docs/guide.md; echo s > src/samples/a.c; "
                    "git add -A; git commit -qm start; git push -q origin main");
}

static char* qft_run(const char* arguments, int* status)
{
    char program[PATH_MAX] = "";
    const ssize_t length = readlink("/proc/self/exe", program, sizeof(program) - 1u);
    char* command[] = { "bash", "-c", qp_text("'%.*s' %s 2> '%s/errors'", (int)length, program, arguments, qft_directory), NULL };
    char* output = NULL;
    *status = qc_run(command, &output, NULL, false, false);
    return output;
}

static char* qft_errors(void)
{
    char* command[] = { "cat", qp_text("%s/errors", qft_directory), NULL };
    char* output = NULL;
    (void)qc_run(command, &output, NULL, false, false);
    return output;
}

static void qft_changes(void)
{
    static const char both[] = "buster-cxx full; runtime full";
    const struct
    {
        const char* what;
        const char* edit;
        const char* wanted; // the programs, `builds` or `-`, and then each program and its profile
    } cases[] = {
        { "a guide", "echo x >> docs/guide.md", "- -;" },
        { "a sample", "echo x >> src/samples/a.c", "- -;" },
        { "a source of the tests' own program", "echo x >> src/buster/app/main.c", "- -;" },
        { "a new file that nobody includes", "echo x > src/buster/compiler/new.c", "- -;" },
        { "the lowering", "echo x >> src/buster/compiler/lower.c", qp_text("buster-cc,buster-opt,buster-cxx -; buster-cc default; buster-opt default; %s", both) },
        { "the lexer", "echo x >> src/buster/compiler/lex.c", qp_text("buster-cc,buster-opt,buster-cxx -; buster-cc text; buster-opt text; %s", both) },
        { "a thousand lines", "seq 1 1000 >> src/buster/compiler/lower.c", qp_text("buster-cc,buster-opt,buster-cxx -; buster-cc default; buster-opt default; %s", both) },
        // How much of a large change is timed is a judgement, so nothing is named and the planner refuses.
        { "a large change", "seq 1 1001 >> src/buster/compiler/lower.c", qp_text("buster-cc,buster-opt,buster-cxx -; %s", both) },
        { "a large change of the lexer", "seq 1 1001 >> src/buster/compiler/lex.c", qp_text("buster-cc,buster-opt,buster-cxx -; %s", both) },
        { "the optimizer's part of a shared file", "printf '#if BUSTER_WF_OPT\\nx\\n#endif\\n' >> src/buster/compiler/lower.c", qp_text("buster-cc,buster-opt,buster-cxx -; buster-cc default; buster-opt default; %s", both) },
        { "a new source of the compiler", "echo x > src/buster/compiler/new.c; echo '#include \"new.c\"' >> src/buster/compiler/unit.c", qp_text("buster-cc,buster-opt,buster-cxx -; buster-cc default; buster-opt default; %s", both) },
        { "a new header of the compiler", "echo x > src/buster/compiler/new.h; echo '#include <buster/compiler/new.h>' >> src/buster/compiler/unit.c", qp_text("buster-cc,buster-opt,buster-cxx -; buster-cc default; buster-opt default; %s", both) },
        { "the optimizer's own", "echo x >> src/buster/compiler/opt/codegen.c", "buster-opt -; buster-opt default; runtime full" },
        { "C++'s own", "echo x >> src/buster/compiler/cxx/print.c", "buster-cxx -; buster-cxx full" },
        { "buster-cc's start", "echo x >> src/buster/app/cc_start.c", "buster-cc -; buster-cc default" },
        { "the linker", "echo x >> src/buster/linker/link.c", "buster-ld -; buster-ld full" },
        { "the linker's client", "echo x >> src/buster/app/ldc.c", "buster-ld -; buster-ld full" },
        { "a header of both", "echo x >> src/buster/base.h", qp_text("buster-cc,buster-opt,buster-cxx,buster-ld -; buster-cc default; buster-opt default; buster-cxx full; buster-ld full; runtime full") },
        { "a new header that units share", "echo x > src/buster/os.h; echo '#include <buster/os.h>' >> src/buster/linker/link.c", "buster-ld builds; buster-ld full; builds full" },
        { "a header less", "printf '#include \"wire.h\"\\n' > src/buster/linker/link.c", "buster-ld builds; buster-ld full; builds full" },
        { "a source that is gone", "git rm -q src/buster/linker/wire.h; echo > src/buster/app/ldc.c; printf '#include <buster/base.h>\\n' > src/buster/linker/link.c", "buster-ld builds; buster-ld full; builds full" },
        { "a source that has moved", "git mv src/buster/compiler/lower.c src/buster/compiler/lower_all.c; sed -i s/lower.c/lower_all.c/ src/buster/compiler/unit.c", qp_text("buster-cc,buster-opt,buster-cxx builds; buster-cc default; buster-opt default; %s; builds full", both) },
        { "the build's script", "echo x >> build.sh", "buster-cc,buster-opt,buster-cxx,buster-ld builds; buster-cc full; buster-opt full; buster-cxx full; buster-ld full; runtime full; builds full" },
        { "CMake", "echo x >> cmake/a.cmake", "buster-ld builds; buster-ld full; builds full" },
        { "one driver's flags", "sed -i 's/buster-opt compile -O3/buster-opt compile -O2/' src/buster/app/drivers.flags", "buster-opt builds; buster-opt full; runtime full; builds full" },
        { "C++'s flags", "sed -i 's/buster-cxx compile -O3/buster-cxx compile -O2/' src/buster/app/drivers.flags", "buster-cxx builds; buster-cxx full; builds full" },
        { "the map of the moves", "echo y >> src/buster/tools/ci/restructure.map", "- builds; builds full" },
        { "an include that only the preprocessor knows", "echo '#include NAME' >> src/buster/compiler/lower.c", "exit 3" },
        { "a program that has another place", "git mv src/buster/app/opt.c src/buster/app/optimizer.c", "exit 3" },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(cases); i += 1)
    {
        (void)qft_shell("git checkout -q --detach origin/main && { %s; } && git add -A && git commit -qm change", cases[i].edit);
        int status = 0;
        char* rest = qft_run("changed origin/main HEAD", &status);
        char* got = qp_text("%s", status != 0 ? qp_text("exit %d", status) : "");
        while (status == 0 && rest != NULL && rest[0] != 0)
        {
            char* const line = strsep(&rest, "\n");
            char* save = NULL;
            const char* const kind = strtok_r(line, "\t", &save);
            const char* const first = strtok_r(NULL, "\t", &save);
            const char* const second = strtok_r(NULL, "\t", &save);
            got = qp_is(kind, "changed") ? qp_text("%s %s;", first, second) : qp_text("%s%s%s %s", got, qf_ends(got, ";") ? " " : "; ", first, second);
        }
        qft_same(cases[i].what, got, cases[i].wanted);
    }
    (void)qft_shell("git checkout -q main");
}

// --- GitHub ---

static void qft_answer(const char* path, const char* text)
{
    char* const name = qp_text("%s/api/%s", qft_directory, path);
    for (char* at = name + strlen(qft_directory) + 5u; *at != 0; at += 1)
    {
        *at = strchr("/?&=%:", *at) != NULL ? '_' : *at;
    }
    qft_write(name, text);
}

static void qft_list(const char* path, const char* items)
{
    qft_answer(qp_text("repos/buster14a/buster/%s%sper_page=100&page=1", path, strchr(path, '?') != NULL ? "&" : "?"), qp_text("[%s]", items));
}

// The pull requests: 10 is a guide, 11 changes the lowering, 12 stands on 10, 13 conflicts with main, and 14 is in the queue.
#define BUSTER_QFT_PULLS 5u
static char* qft_heads[BUSTER_QFT_PULLS];
static char* qft_main;
static char* qft_candidate;
static QftComparison qft_filed[10]; // the comparisons in the records
static char* qft_record; // the records' main
static bool qft_links; // whether 11 links to its record, which costs a third of a second

#define BUSTER_QFT_DOT "\\n\\nAgent session: OpenAI Dot (automatic review)."
#define BUSTER_QFT_NOW "2026-12-29T10:00:00Z"

static char* qft_comment(uint32_t id, const char* text, const char* created, const char* updated, const char* association)
{
    return qp_text("{\"id\": %u, \"body\": \"%s\", \"created_at\": \"%s\", \"updated_at\": \"%s\", \"user\": {\"login\": \"somebody\"}, \"author_association\": \"%s\"}", id, text, created, updated, association);
}

// The merge of a head into main that its run has tested, as GitHub has it: a commit that only its own answers know.
static char* qft_merge(const char* main, const char* head)
{
    char hash[65];
    (void)perf_sha256(perf_literal(qp_text("%s %s", main, head)), hash);
    char* const name = qp_text("%.40s", hash);
    qft_answer(qp_text("repos/buster14a/buster/commits/%s", name), qp_text("{\"sha\": \"%s\", \"parents\": [{\"sha\": \"%s\"}, {\"sha\": \"%s\"}]}", name, main, head));
    return name;
}

static void qft_log(uint32_t job, const char* main, const char* head)
{
    const char* const merge = qft_merge(main, head);
    qft_answer(qp_text("repos/buster14a/buster/actions/jobs/%u/logs", job), qp_text("9Z start\n9Z HEAD is now at %.7s Merge %s into %s\n9Z ##[endgroup]\n9Z [command]/usr/bin/git log -1 --format=%%H\n9Z %s\n9Z end\n", merge, head, main, merge));
}

// One required check of a head: its place in the list, its job and what that has checked out.
static char* qft_one_check(const char* name, const char* head, uint32_t id, uint32_t run, uint32_t attempt, const char* conclusion, const char* app)
{
    const bool pending = qp_is(conclusion, "null");
    qft_answer(qp_text("repos/buster14a/buster/actions/jobs/%u", id), qp_text("{\"id\": %u, \"run_id\": %u, \"run_attempt\": %u, \"name\": \"%s\", \"head_sha\": \"%s\"}", id, run, attempt, name, head));
    if (!pending)
    {
        qft_log(id, qft_main, head);
    }
    return qp_text("{\"id\": %u, \"name\": \"%s\", \"app\": {\"id\": %s}, \"conclusion\": %s, \"started_at\": \"2026-12-29T09:00:00Z\", \"completed_at\": %s}", id, name, app, pending ? "null" : qp_text("\"%s\"", conclusion), pending ? "null" : "\"2026-12-29T09:20:00Z\"");
}

static void qft_checks_of(const char* head, const char* context, uint32_t count, const char* items)
{
    qft_answer(qp_text("repos/buster14a/buster/commits/%s/check-runs?check_name=%s&filter=all&per_page=100", head, context), qp_text("{\"total_count\": %u, \"check_runs\": [%s]}", count, items));
}

static void qft_run_of(uint32_t run, const char* path, const char* event)
{
    qft_answer(qp_text("repos/buster14a/buster/actions/runs/%u", run), qp_text("{\"id\": %u, \"path\": \"%s\", \"event\": \"%s\"}", run, path, event));
}

static char* qft_pull(uint32_t index, const char* body, bool draft)
{
    return qp_text("%s{\"number\": %u, \"draft\": %s, \"body\": \"%s\", \"head\": {\"sha\": \"%s\"}, \"base\": {\"ref\": \"main\", \"repo\": {\"full_name\": \"buster14a/buster\"}}}", index != 0u ? ", " : "", 10u + index, draft ? "true" : "false", body, qft_heads[index]);
}

static char* qft_event(uint32_t id, const char* what, const char* actor, const char* when)
{
    return qp_text("{\"id\": %u, \"event\": \"%s\", \"actor\": {\"login\": \"%s\"}, \"created_at\": \"%s\"}", id, what, actor, when);
}

static void qft_queue_runs(const char* query, const char* items, uint32_t count)
{
    qft_answer(qp_text("repos/buster14a/buster/actions/workflows/9700x.yml/runs?event=merge_group&%s&per_page=100", query), qp_text("{\"total_count\": %u, \"workflow_runs\": [%s]}", count, items));
}

static const char* const qft_bodies[BUSTER_QFT_PULLS] = {
    "A guide.\\n\\nAgent session: [private session](https://claude.ai/code/session_ten)",
    "The lowering. [Record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/lowering-11).\\n\\nAgent session: eleven (some tool)",
    "On top.\\n\\nAgent session: twelve",
    "Old.\\n\\nAgent session: thirteen",
    "Queued.\\n\\nAgent session: fourteen",
};

static void qft_pulls(const char* const* bodies)
{
    char* list = qp_text("%s", "");
    for (uint32_t i = 0; i < BUSTER_QFT_PULLS; i += 1)
    {
        list = qp_text("%s%s", list, qft_pull(i, i == 1u && !qft_links ? "The lowering.\\n\\nAgent session: eleven (some tool)" : bodies[i], i == 3u));
    }
    qft_list("pulls?state=open", list);
}

// The manager's word for the CLEAR of each pull request, as the world has it.
static char* qft_confirmed(void)
{
    char* lines = qp_text("%s", "");
    for (uint32_t i = 0; i < BUSTER_QFT_PULLS; i += 1)
    {
        lines = qp_text("%sreview\t%u\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tOpenAI-Dot\tcomment-%u\n", lines, 10u + i, qft_heads[i], 3000u + i);
    }
    return lines;
}

// The manager's own file: its word for the CLEARs, and these lines.
static void qft_say(const char* lines)
{
    char* const path = qp_text("%s/with", qft_directory);
    qft_write(path, qp_text("%s%s", qft_confirmed(), lines));
    (void)chmod(path, 0600);
}

// Everything as it is before a case changes some of it.
static void qft_world(void)
{
    qft_say("");
    qft_pulls(qft_bodies);
    for (uint32_t i = 0; i < BUSTER_QFT_PULLS; i += 1)
    {
        const uint32_t number = 10u + i;
        const uint32_t run = 100u + i;
        qft_checks_of(qft_heads[i], "Integration%20qualification", 1, qft_one_check("Integration qualification", qft_heads[i], 1000u + i, run, 1, "success", "15368"));
        qft_checks_of(qft_heads[i], "Measurement%20storage%20policy", 1, qft_one_check("Measurement storage policy", qft_heads[i], 2000u + i, run, 1, "success", "15368"));
        qft_run_of(run, ".github/workflows/9700x.yml", "pull_request");
        qft_list(qp_text("issues/%u/comments", number), qft_comment(3000u + i, qp_text("**REVIEW CLEAR** — `%s`" BUSTER_QFT_DOT, qft_heads[i]), BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER"));
        qft_list(qp_text("pulls/%u/reviews", number), "");
        qft_list(qp_text("issues/%u/events", number), i == 4u ? qft_event(41, "added_to_merge_queue", "somebody", "2026-12-29T10:30:00Z") : "");
    }
    qft_queue_runs(qp_text("head_sha=%s", qft_candidate), qp_text("{\"id\": 900, \"run_attempt\": 1, \"status\": \"in_progress\", \"conclusion\": null, \"head_sha\": \"%s\"}", qft_candidate), 1);
}

// The facts of one run, each between line ends, or an empty text where there are none. Without other arguments the manager's file is there.
static char* qft_collect(const char* what, const char* arguments, int wanted)
{
    qft_write(qp_text("%s/calls", qft_directory), "");
    int status = 0;
    char* const output = qft_run(qp_text("collect %s", arguments[0] != 0 ? arguments : "--with \"$QF/with\""), &status);
    qft_check(status == wanted && (wanted == 0) == (output[0] != 0), qp_text("%s: status %d", what, wanted), qp_text("status %d: %s", status, qft_errors()));
    return qp_text("\n%s", output);
}

static void qft_has_line(const char* what, const char* facts, const char* line)
{
    qft_check(strstr(facts, qp_text("\n%s\n", line)) != NULL, qp_text("%s: %.90s", what, line), facts);
}

static void qft_lacks(const char* what, const char* facts, const char* part)
{
    qft_check(strstr(facts, part) == NULL, qp_text("%s: nothing with %.90s", what, part), facts);
}

static char* qft_plan(const char* facts)
{
    char* output = NULL;
    size_t length = 0u;
    FILE* const file = open_memstream(&output, &length);
    static const char record[] = "queue-record\t1\t" BUSTER_QP_REPOSITORY "\t" BUSTER_QP_OWNER "\nend\t0\n";
    (void)qp_plan(facts + 1, strlen(facts + 1), record, strlen(record), time(NULL), file);
    fclose(file);
    return output;
}

static void qft_collected(void)
{
    const char* const cc = qft_heads[1];
    const char* const guide = qft_heads[0];
    qft_world();
    qft_say(qp_text("measure\t11\t%s\truntime\tsame-objects\tobjcheck\n", cc));
    char* const before = qft_shell("git ls-remote origin | sha256sum");
    char* const facts = qft_collect("all of it", "", 0);
    qft_same("the repository is as it was", qft_shell("git ls-remote origin | sha256sum"), before);
    qft_has_line("a guide", facts, qp_text("pr\t10\t%s\t%s\tmain\topen\t-\tclaude:session_ten\t0", guide, qft_shell("git merge-base origin/main %s", guide)));
    qft_has_line("a draft", facts, qp_text("pr\t13\t%s\t%s\tmain\tdraft\t-\tthirteen\t0", qft_heads[3], qft_shell("git merge-base origin/main %s", qft_heads[3])));
    qft_has_line("its check", facts, qp_text("check\t10\t%s\tIntegration qualification\t.github/workflows/9700x.yml\t15368\tsuccess\t2026-12-29T09:20:00Z\t100.1\t1000\t%s\t%s", guide, qft_main, guide));
    qft_has_line("its other check", facts, qp_text("check\t10\t%s\tMeasurement storage policy\t.github/workflows/9700x.yml\t15368\tsuccess\t2026-12-29T09:20:00Z\t100.1\t2000\t%s\t%s", guide, qft_main, guide));
    qft_has_line("its verdict", facts, qp_text("review\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tOpenAI-Dot\tcomment-3000", guide));
    qft_has_line("what it changes", facts, qp_text("changed\t10\t%s\t-\t-\tpaths\tnone of its 1 files is a source of a timed program", guide));
    qft_has_line("its merge", facts, qp_text("merge\t10\t%s\t%s\tclean", guide, qft_main));
    qft_has_line("a conflict", facts, qp_text("merge\t13\t%s\t%s\tconflict", qft_heads[3], qft_main));
    qft_has_line("a pair", facts, qp_text("pair\t10\t%s\t11\t%s\tclean", guide, cc));
    qft_has_line("an entry", facts, qp_text("queued\t1\t14\t%s\t%s\t2026-12-29T10:30:00Z\trunning", qft_heads[4], qft_candidate));
    qft_has_line("a stack", facts, "depends\t12\t10\tstack");
    qft_lacks("a stack has one direction", facts, "depends\t10");
    // Its samples stand beside the report, lie in an archive, or were taken off main with their blobs' names left.
    static const char* const places[] = { "docs/measurements/lowering-11/README.md", "docs/measurements/lowering-11/opt/report.txt", "docs/measurements/lowering-11/cxx/report.txt" };
    for (uint32_t i = 0; i < 3u; i += 1)
    {
        const QftComparison* const one = &qft_filed[i];
        qft_has_line("a comparison", facts, qp_text("comparison\t%s\t%s\t%s\t%s\tfinished\t8\t4\t1/1\t%s\t2026-12-29T11:00:00Z\t%s@%.10s", one->identity, i == 0u ? "buster-cc" : i == 1u ? "buster-opt" : "buster-cxx", cc, qft_main, i == 2u ? "headers" : "sqlite3,shell", places[i], qft_record));
        qft_has_line("its row", facts, qp_text("result\t%s\t%s\twithin\t1.0040", one->identity, i == 2u ? "headers" : "sqlite3"));
    }
    qft_check(strstr(strstr(facts, qp_text("comparison\t%s", qft_filed[0].identity)) + 1, qp_text("comparison\t%s", qft_filed[0].identity)) == NULL, "a report in two files is one", facts);
    qft_lacks("a record that nobody links to", facts, qft_filed[3].identity);
    qft_lacks("a comparison of another head", facts, qft_filed[4].identity);
    // What isn't shown whole doesn't count, and the note says why. One that is over counts against the head all the same.
    qft_has_line("a comparison without a sample", facts, qp_text("# docs/measurements/lowering-11/lost/report.txt has a report for %.10s that doesn't count: no sample in the record ends with `complete sweep=%s cell=p0-shell copies=2 rounds=19`", cc, qft_filed[5].identity));
    qft_has_line("a comparison without its manifest", facts, qp_text("# docs/measurements/lowering-11/bare.txt has a report for %.10s that doesn't count: its manifest isn't in the record", cc));
    qft_lacks("a comparison that isn't whole", facts, qp_text("comparison\t%s", qft_filed[5].identity));
    qft_has_line("a comparison that is over", facts, qp_text("result\t%s\tsqlite3\tover\t1.0200", qft_filed[7].identity));
    qft_has_line("an unfinished comparison", facts, qp_text("comparison\t%s\tbuster-cxx\t%s\t%s\tunfinished\t8\t4\t1/1\theaders\t2026-12-29T11:00:00Z\tdocs/measurements/lowering-11/two.txt@%.10s", qft_filed[8].identity, cc, qft_main, qft_record));
    qft_has_line("a comparison whose control failed", facts, qp_text("comparison\t%s\tbuster-cxx\t%s\t%s\tvoid\t8\t4\t1/1\theaders\t2026-12-29T11:00:00Z\tdocs/measurements/lowering-11/two.txt@%.10s", qft_filed[9].identity, cc, qft_main, qft_record));
    char* const plan = qft_plan(facts);
    qft_check(strstr(plan, "\nadmit\t1\t10\t") != NULL && strstr(plan, "\nadmit\t2\t11\t") != NULL && strstr(plan, "\nwait\t12\t") != NULL && strstr(plan, "\nrefused\t13\t") != NULL && strstr(plan, "\nkeep\t1\t14\t") != NULL, "the planner takes them", plan);
    // The same facts without the manager's word let nobody in, and say what it could confirm.
    qft_write(qp_text("%s/with", qft_directory), "# Nothing\n");
    char* const unsaid = qft_collect("nobody has confirmed a CLEAR", "", 0);
    qft_lacks("nobody has confirmed a CLEAR", unsaid, "\nreview\t");
    qft_has_line("the line that would do it", unsaid, qp_text("#   review\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tOpenAI-Dot\tcomment-3000", guide));
    qft_check(strstr(qft_plan(unsaid), "\nadmit\t") == NULL && strstr(qft_plan(unsaid), "\nrefused\t10\t") != NULL, "a CLEAR on GitHub alone lets nobody in", qft_plan(unsaid));
    // Each request was `api PATH`: the stand-in for gh notes those, and fails for anything else.
    qft_check(strtoul(qft_shell("grep -c '^repos/buster14a/' \"$QF/calls\""), NULL, 10) == strtoul(qft_shell("grep -c '' \"$QF/calls\""), NULL, 10), "all requests read", "calls");
    // A draft that would merge has no pair either: it can't go in.
    qft_answer("repos/buster14a/buster/pulls?state=open&per_page=100&page=1", qp_text("[%s%s]", qft_pull(0, qft_bodies[0], true), qft_pull(1, qft_bodies[1], false)));
    qft_queue_runs(qp_text("head_sha=%s", qft_candidate), "", 0);
    (void)qft_shell("git push -q origin :refs/heads/gh-readonly-queue/main/pr-14-%s", qft_main);
    char* const drafts = qft_collect("a draft", "", 0);
    qft_has_line("a draft that merges", drafts, qp_text("merge\t10\t%s\t%s\tclean", guide, qft_main));
    qft_lacks("a draft that merges", drafts, "\npair\t");
    (void)qft_shell("git push -q origin %s:refs/heads/gh-readonly-queue/main/pr-14-%s", qft_candidate, qft_main);
    // One that shares no history with main is left out, and the others are read.
    qft_world();
    (void)qft_shell("c=$(git commit-tree \"$(git rev-parse 'main^{tree}')\" -m alone); git push -q origin $c:refs/pull/15/head");
    qft_answer("repos/buster14a/buster/pulls?state=open&per_page=100&page=1", qp_text("[%s, {\"number\": 15, \"draft\": false, \"body\": \"\", \"base\": {\"ref\": \"main\", \"repo\": {\"full_name\": \"buster14a/buster\"}}}%s%s%s%s]", qft_pull(0, qft_bodies[0], false), qft_pull(1, qft_bodies[1], false), qft_pull(2, qft_bodies[2], false),
                                                                                                        qft_pull(3, qft_bodies[3], true), qft_pull(4, qft_bodies[4], false)));
    char* const alone = qft_collect("one that stands alone", "", 0);
    qft_has_line("one that stands alone", alone, "# #15 has no history in common with main, so it's left out");
    qft_lacks("one that stands alone", alone, "\npr\t15\t");
    qft_has_line("the stack behind it", alone, "depends\t12\t10\tstack");
    qft_has_line("the last one behind it", alone, qp_text("queued\t1\t14\t%s\t%s\t2026-12-29T10:30:00Z\trunning", qft_heads[4], qft_candidate));
    qft_same("a wrong command has no answer from the stand-in", qft_shell("if \"$QUEUE_FACTS_GH\" api -X POST repos/x; then echo yes; else echo no; fi"), "no");
}

static void qft_verdict_cases(void)
{
    const char* const head = qft_heads[0];
    const char* const none = qp_text("%040d", 0);
    const struct
    {
        const char* what;
        const char* comments;
        const char* reviews;
        const char* line;
        const char* lacks;
        const char* note;
    } cases[] = {
        // All of these are in the manager's file too, word for word. What GitHub has decides.
        { "a stranger's CLEAR", qft_comment(1, qp_text("**REVIEW CLEAR** — `%s`" BUSTER_QFT_DOT, head), BUSTER_QFT_NOW, BUSTER_QFT_NOW, "NONE"), "", NULL, "review\t10\t", "# #10: comment-1 is a verdict of somebody, who has no place in the repository, so it doesn't count" },
        { "a CLEAR of nobody", qft_comment(1, qp_text("**REVIEW CLEAR** — `%s`", head), BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER"), "", qp_text("review\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tunnamed\tcomment-1", head), NULL, NULL },
        { "a BLOCKED of nobody", qft_comment(1, qp_text("**REVIEW BLOCKED** — `%s`", head), BUSTER_QFT_NOW, BUSTER_QFT_NOW, "OWNER"), "", qp_text("review\t10\t%s\tBLOCKED\t" BUSTER_QFT_NOW "\tunnamed\tcomment-1", head), NULL, NULL },
        { "its author's CLEAR", qft_comment(1, qp_text("**REVIEW CLEAR** — `%s`\\n\\nAgent session: [x](https://claude.ai/code/session_ten)", head), BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER"), "", qp_text("review\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tclaude:session_ten\tcomment-1", head), NULL, NULL },
        { "the CLEAR of somebody who has written a commit", qft_comment(1, qp_text("**REVIEW CLEAR** — `%s`\\n\\nhttps://claude.ai/code/session_helper", head), BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER"), "", qp_text("review\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tclaude:session_ten\tcomment-1", head), "session_helper", NULL },
        { "a short name", qft_comment(1, qp_text("**REVIEW CLEAR** — `%.9s`" BUSTER_QFT_DOT, head), BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER"), "", qp_text("review\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tOpenAI-Dot\tcomment-1", head), NULL, NULL },
        { "a short name of another commit", qft_comment(1, qp_text("**REVIEW CLEAR** — `%.9s`" BUSTER_QFT_DOT, qft_main), BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER"), "", qp_text("review\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tOpenAI-Dot\tcomment-1", qft_main), NULL, NULL },
        { "no commit", qft_comment(1, "**REVIEW BLOCKED**, all of it" BUSTER_QFT_DOT, BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER"), "", qp_text("review\t10\t%s\tBLOCKED\t" BUSTER_QFT_NOW "\tOpenAI-Dot\tcomment-1", none), NULL, NULL },
        { "a commit that nobody has", qft_comment(1, "**REVIEW CLEAR** — `123456789`" BUSTER_QFT_DOT, BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER"), "", qp_text("review\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tOpenAI-Dot\tcomment-1", none), NULL, NULL },
        { "an edited CLEAR", qft_comment(1, qp_text("**REVIEW CLEAR** — `%s`" BUSTER_QFT_DOT, head), BUSTER_QFT_NOW, "2026-12-29T11:00:00Z", "MEMBER"), "", qp_text("review\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tOpenAI-Dot\tcomment-1", head), NULL, NULL },
        { "an edited BLOCKED", qft_comment(1, qp_text("**REVIEW BLOCKED** — `%s`" BUSTER_QFT_DOT, head), BUSTER_QFT_NOW, "2026-12-29T11:00:00Z", "MEMBER"), "", qp_text("review\t10\t%s\tBLOCKED\t2026-12-29T11:00:00Z\tOpenAI-Dot\tcomment-1", head), NULL, NULL },
        { "GitHub's own refusal", "", qp_text("{\"id\": 7, \"body\": \"\", \"state\": \"CHANGES_REQUESTED\", \"commit_id\": \"%s\", \"submitted_at\": \"" BUSTER_QFT_NOW "\", \"user\": {\"login\": \"x\"}, \"author_association\": \"MEMBER\"}", head), qp_text("review\t10\t%s\tBLOCKED\t" BUSTER_QFT_NOW "\tunnamed\treview-7", head), NULL, NULL },
        { "GitHub's own approval", "", qp_text("{\"id\": 7, \"body\": \"\", \"state\": \"APPROVED\", \"commit_id\": \"%s\", \"submitted_at\": \"" BUSTER_QFT_NOW "\", \"user\": {\"login\": \"x\"}, \"author_association\": \"MEMBER\"}", head), NULL, "review\t10\t", NULL },
        { "a verdict in a formal review", "", qp_text("{\"id\": 7, \"body\": \"REVIEW CLEAR" BUSTER_QFT_DOT "\", \"state\": \"COMMENTED\", \"commit_id\": \"%s\", \"submitted_at\": \"" BUSTER_QFT_NOW "\", \"user\": {\"login\": \"x\"}, \"author_association\": \"MEMBER\"}", head), qp_text("review\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tOpenAI-Dot\treview-7", head), NULL, NULL },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(cases); i += 1)
    {
        qft_world();
        qft_list("issues/10/comments", cases[i].comments);
        qft_list("pulls/10/reviews", cases[i].reviews);
        char* words = qp_text("%s", "");
        const char* const commits[] = { head, qft_main, none };
        for (uint32_t k = 0; k < 6u; k += 1)
        {
            words = qp_text("%sreview\t10\t%s\tCLEAR\t" BUSTER_QFT_NOW "\tsomebody\t%s\n", words, commits[k / 2u], k % 2u == 0u ? "comment-1" : "review-7");
        }
        qft_say(words);
        char* const facts = qft_collect(cases[i].what, "", 0);
        if (cases[i].line != NULL)
        {
            qft_has_line(cases[i].what, facts, cases[i].line);
        }
        if (cases[i].lacks != NULL)
        {
            qft_lacks(cases[i].what, facts, cases[i].lacks);
        }
        if (cases[i].note != NULL)
        {
            qft_has_line(cases[i].what, facts, cases[i].note);
        }
    }
    // The manager's word counts for this very comment alone: of this head, from this time, and as it is now. Other sessions share its account.
    static const char* const others[][2] = { { "comment-1", BUSTER_QFT_NOW }, { "comment-3000", "2026-12-29T10:00:01Z" } };
    for (uint32_t i = 0; i < 4u; i += 1)
    {
        qft_world();
        const char* const comment = i == 3u ? qp_text("**REVIEW INCOMPLETE** — `%s`" BUSTER_QFT_DOT, head) : qp_text("**REVIEW CLEAR** — `%s`" BUSTER_QFT_DOT, head);
        qft_list("issues/10/comments", qft_comment(3000, comment, BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER"));
        qft_write(qp_text("%s/with", qft_directory), qp_text("review\t10\t%s\tCLEAR\t%s\tOpenAI-Dot\t%s\n", i == 2u ? qft_main : head, i < 2u ? others[i][1] : BUSTER_QFT_NOW, i < 2u ? others[i][0] : "comment-3000"));
        char* const facts = qft_collect("a word about something else", "", 0);
        qft_lacks("a word about something else", facts, qp_text("\nreview\t10\t%s\tCLEAR", head));
        qft_check(strstr(facts, "isn't the CLEAR that the manager's file has") != NULL && strstr(qft_plan(facts), "\nadmit\t1\t10") == NULL, "a word about something else lets nobody in", facts);
    }
    // Two sessions on one account: the one that the manager doesn't know stays a remark, also if it takes the known one's name.
    qft_world();
    qft_list("issues/10/comments", qp_text("%s, %s", qft_comment(3000, qp_text("**REVIEW BLOCKED** — `%s`" BUSTER_QFT_DOT, head), BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER"), qft_comment(3900, qp_text("**REVIEW CLEAR** — `%s`" BUSTER_QFT_DOT, head), "2026-12-29T11:00:00Z", "2026-12-29T11:00:00Z", "MEMBER")));
    qft_write(qp_text("%s/with", qft_directory), "# Nothing\n");
    char* const posed = qft_collect("a CLEAR under another's name", "", 0);
    qft_has_line("the finding is open", posed, qp_text("review\t10\t%s\tBLOCKED\t" BUSTER_QFT_NOW "\tOpenAI-Dot\tcomment-3000", head));
    qft_lacks("the one that would end it", posed, qp_text("\nreview\t10\t%s\tCLEAR", head));
    // A verdict on the second page counts as one on the first.
    qft_world();
    char* items = qp_text("%s", "");
    for (uint32_t i = 0; i < 100u; i += 1)
    {
        items = qp_text("%s%s%s", items, i != 0u ? ", " : "", qft_comment(100u + i, "A remark", BUSTER_QFT_NOW, BUSTER_QFT_NOW, "NONE"));
    }
    qft_list("issues/10/comments", items);
    qft_answer("repos/buster14a/buster/issues/10/comments?per_page=100&page=2", qp_text("[%s]", qft_comment(500, qp_text("**REVIEW BLOCKED** — `%s`" BUSTER_QFT_DOT, head), BUSTER_QFT_NOW, BUSTER_QFT_NOW, "MEMBER")));
    qft_has_line("a second page", qft_collect("a second page", "", 0), qp_text("review\t10\t%s\tBLOCKED\t" BUSTER_QFT_NOW "\tOpenAI-Dot\tcomment-500", head));
    (void)unlink(qp_text("%s/api/repos_buster14a_buster_issues_10_comments_per_page_100_page_2", qft_directory));
    (void)qft_collect("a second page that doesn't come", "", 3);
}

static void qft_check_cases(void)
{
    const char* const head = qft_heads[0];
    const char* const none = qp_text("%040d", 0);
    const char* const name = "Integration qualification";
    const char* const path = ".github/workflows/9700x.yml";
    // A second attempt is running: it counts for this head, though its log can't say so yet.
    qft_world();
    qft_checks_of(head, "Integration%20qualification", 2, qp_text("%s, %s", qft_one_check(name, head, 1000, 100, 1, "success", "15368"), qft_one_check(name, head, 1100, 100, 2, "null", "15368")));
    char* facts = qft_collect("another attempt", "", 0);
    qft_has_line("another attempt", facts, qp_text("check\t10\t%s\t%s\t%s\t15368\tpending\t2026-12-29T09:00:00Z\t100.2\t1100\t%s\t%s", head, name, path, none, head));
    qft_check(strstr(qft_plan(facts), "\nrefused\t10\t") != NULL, "a running attempt keeps it out", facts);
    // Two attempts that checked out different merges: each has its own, and a success of the first doesn't stand for the second.
    qft_world();
    qft_checks_of(head, "Integration%20qualification", 2, qp_text("%s, %s", qft_one_check(name, head, 1000, 100, 1, "success", "15368"), qft_one_check(name, head, 1100, 100, 2, "success", "15368")));
    qft_log(1100, qft_heads[3], qft_heads[1]);
    facts = qft_collect("two merges", "", 0);
    qft_has_line("the first attempt's merge", facts, qp_text("check\t10\t%s\t%s\t%s\t15368\tsuccess\t2026-12-29T09:20:00Z\t100.1\t1000\t%s\t%s", head, name, path, qft_main, head));
    qft_has_line("the second attempt's merge", facts, qp_text("check\t10\t%s\t%s\t%s\t15368\tsuccess\t2026-12-29T09:20:00Z\t100.2\t1100\t%s\t%s", head, name, path, qft_heads[3], qft_heads[1]));
    qft_check(strstr(qft_plan(facts), "\nrefused\t10\t") != NULL, "a stale success keeps it out", qft_plan(facts));
    // A success that nobody can tie to its merge counts for nobody, and a failure for this head all the same: no log, no such commit, other
    // parents than the log says, a job of another name, head or number.
    for (uint32_t i = 0; i < 14u; i += 1)
    {
        const char* const conclusion = i % 2u == 0u ? "success" : "failure";
        qft_world();
        qft_checks_of(head, "Integration%20qualification", 1, qft_one_check(name, head, 1000, 100, 1, conclusion, "15368"));
        char* const merge = qft_merge(qft_main, head);
        const uint32_t kind = i / 2u;
        if (kind == 0u)
        {
            (void)unlink(qp_text("%s/api/repos_buster14a_buster_actions_jobs_1000_logs", qft_directory));
        }
        else if (kind == 1u)
        {
            (void)unlink(qp_text("%s/api/repos_buster14a_buster_commits_%s", qft_directory, merge));
        }
        else if (kind == 2u || kind == 3u)
        {
            qft_answer(qp_text("repos/buster14a/buster/commits/%s", merge), qp_text("{\"sha\": \"%s\", \"parents\": [{\"sha\": \"%s\"}, {\"sha\": \"%s\"}]}", merge, kind == 2u ? qft_heads[3] : qft_main, kind == 2u ? head : qft_heads[3]));
        }
        else
        {
            qft_answer("repos/buster14a/buster/actions/jobs/1000", qp_text("{\"id\": %u, \"run_id\": 100, \"run_attempt\": 1, \"name\": \"%s\", \"head_sha\": \"%s\"}", kind == 4u ? 1001u : 1000u, kind == 5u ? "Another job" : name, kind == 6u ? qft_heads[1] : head));
        }
        facts = qft_collect("a check that nobody can tie to its merge", "", 0);
        qft_has_line(qp_text("%s, case %u", conclusion, kind), facts, qp_text("check\t10\t%s\t%s\t%s\t15368\t%s\t2026-12-29T09:20:00Z\t100.1\t1000\t%s\t%s", head, name, path, conclusion, none, i % 2u == 0u ? none : head));
        qft_check(strstr(qft_plan(facts), "\nrefused\t10\t") != NULL, "and it keeps the pull request out", facts);
        (void)qft_shell("rm -f \"$QF/api/repos_buster14a_buster_commits_%s\"", merge);
    }
    // Another app's check of the same name, another workflow's, and a run that a person started.
    qft_world();
    qft_checks_of(head, "Integration%20qualification", 1, qft_one_check(name, head, 1000, 100, 1, "success", "4711"));
    qft_lacks("another app's check", qft_collect("another app's check", "", 0), "\t1000\t");
    qft_world();
    qft_run_of(100, ".github/workflows/hotfix.yml", "pull_request");
    qft_has_line("the hotfix label", qft_collect("the hotfix label", "", 0), qp_text("check\t10\t%s\t%s\t.github/workflows/hotfix.yml\t15368\tsuccess\t2026-12-29T09:20:00Z\t100.1\t1000\t%s\t%s", head, name, qft_main, head));
    qft_world();
    qft_run_of(100, path, "workflow_dispatch");
    qft_has_line("a run by hand", qft_collect("a run by hand", "", 0), qp_text("check\t10\t%s\t%s\t%s@workflow_dispatch\t15368\tsuccess\t2026-12-29T09:20:00Z\t100.1\t1000\t%s\t%s", head, name, path, qft_main, head));
    // A list that isn't whole, an answer that isn't JSON, one of another kind, and one that doesn't come.
    qft_world();
    qft_checks_of(head, "Integration%20qualification", 2, qft_one_check(name, head, 1000, 100, 1, "success", "15368"));
    (void)qft_collect("a list that isn't whole", "", 3);
    static const char* const answers[] = { "", "{", "{\"message\": \"Not Found\"}", "[1" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(answers); i += 1)
    {
        qft_world();
        qft_answer("repos/buster14a/buster/issues/11/events?per_page=100&page=1", answers[i]);
        (void)qft_collect(qp_text("the answer `%s`", answers[i]), "", 3);
    }
    qft_world();
    (void)unlink(qp_text("%s/api/repos_buster14a_buster_actions_runs_102", qft_directory));
    (void)qft_collect("no answer", "", 3);
    qft_check(strstr(qft_errors(), "GitHub doesn't answer repos/buster14a/buster/actions/runs/102") != NULL, "what is missing is named", qft_errors());
}

static char* qft_queue_run(uint32_t id, uint32_t number, const char* head, const char* conclusion)
{
    return qp_text("{\"id\": %u, \"run_attempt\": 2, \"head_branch\": \"gh-readonly-queue/main/pr-%u-%s\", \"head_sha\": \"%s\", \"status\": \"completed\", \"conclusion\": \"%s\"}", id, number, qft_main, head, conclusion);
}

static void qft_queue_cases(void)
{
    const char* const old = qft_heads[1];
    const char* const events = qp_text("%s, %s", qft_event(51, "added_to_merge_queue", "somebody", "2026-12-29T08:00:00Z"), qft_event(52, "removed_from_merge_queue", BUSTER_QF_BOT, "2026-12-29T08:09:00Z"));
    const char* const window = "created=2026-12-29T08:00:00Z..2026-12-29T08:09:00Z";
    char* const commit = qp_text("{\"sha\": \"%s\", \"parents\": [{\"sha\": \"%s\"}, {\"sha\": \"%s\"}]}", qft_candidate, qft_main, old);
    const struct
    {
        const char* what;
        const char* runs;
        uint32_t count;
        const char* line;
    } cases[] = {
        { "its candidate failed", qft_queue_run(700, 10, qft_candidate, "failure"), 1, qp_text("%s\tCI_FAILURE\t" BUSTER_QF_BOT "\t2026-12-29T08:09:00Z\tevent-52\t%s\t700.2", old, qft_candidate) },
        { "its candidate took too long", qft_queue_run(700, 10, qft_candidate, "timed_out"), 1, qp_text("%s\tCI_TIMEOUT\t" BUSTER_QF_BOT "\t2026-12-29T08:09:00Z\tevent-52\t%s\t700.2", old, qft_candidate) },
        { "its candidate passed", qft_queue_run(700, 10, qft_candidate, "success"), 1, qp_text("%s\tUNKNOWN_REMOVAL_REASON\t" BUSTER_QF_BOT "\t2026-12-29T08:09:00Z\tevent-52\t%s\t700.2", old, qft_candidate) },
        { "the last of two", qp_text("%s, %s, %s", qft_queue_run(690, 10, qft_main, "cancelled"), qft_queue_run(700, 10, qft_candidate, "failure"), qft_queue_run(695, 10, qft_main, "cancelled")), 3, qp_text("%s\tCI_FAILURE\t" BUSTER_QF_BOT "\t2026-12-29T08:09:00Z\tevent-52\t%s\t700.2", old, qft_candidate) },
        { "another one's failure", qft_queue_run(700, 100, qft_candidate, "failure"), 1, "-\tUNKNOWN_REMOVAL_REASON\t" BUSTER_QF_BOT "\t2026-12-29T08:09:00Z\tevent-52\t-\t-" },
        { "no candidate", "", 0, "-\tUNKNOWN_REMOVAL_REASON\t" BUSTER_QF_BOT "\t2026-12-29T08:09:00Z\tevent-52\t-\t-" },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(cases); i += 1)
    {
        qft_world();
        qft_list("issues/10/events", events);
        qft_queue_runs(window, cases[i].runs, cases[i].count);
        qft_answer(qp_text("repos/buster14a/buster/commits/%s", qft_candidate), commit);
        char* const facts = qft_collect(cases[i].what, "", 0);
        qft_has_line(cases[i].what, facts, qp_text("removed\t10\t%s", cases[i].line));
        qft_check(strstr(facts, "\tclaude:session_ten\t1\n") != NULL, "it has left once", facts);
    }
    qft_world();
    qft_list("issues/10/events", qft_instead(events, BUSTER_QF_BOT, "davidgmbb"));
    qft_queue_runs(window, qft_queue_run(700, 10, qft_candidate, "failure"), 1);
    qft_answer(qp_text("repos/buster14a/buster/commits/%s", qft_candidate), commit);
    qft_has_line("a person's hand", qft_collect("a person's hand", "", 0), qp_text("removed\t10\t%s\tMANUAL\tdavidgmbb\t2026-12-29T08:09:00Z\tevent-52\t%s\t700.2", old, qft_candidate));
    qft_world();
    qft_queue_runs(window, "", 1);
    qft_list("issues/10/events", events);
    (void)qft_collect("a list of runs that isn't whole", "", 3);
    // Two that wait behind the entries for a candidate of their own, in the order in which they were added.
    qft_world();
    qft_list("issues/10/events", qft_event(61, "added_to_merge_queue", "somebody", "2026-12-29T10:50:00Z"));
    qft_list("issues/11/events", qft_event(62, "added_to_merge_queue", "somebody", "2026-12-29T10:40:00Z"));
    char* const waiting = qft_collect("entries without a candidate", "", 0);
    qft_has_line("an entry without a candidate", waiting, qp_text("queued\t2\t11\t%s\t-\t2026-12-29T10:40:00Z\twaiting", qft_heads[1]));
    qft_has_line("another one", waiting, qp_text("queued\t3\t10\t%s\t-\t2026-12-29T10:50:00Z\twaiting", qft_heads[0]));
    static const char* const states[][3] = { { "queued", "null", "waiting" }, { "completed", "\"success\"", "passed" }, { "completed", "\"failure\"", "failed" }, { "completed", "\"cancelled\"", "failed" } };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(states); i += 1)
    {
        qft_world();
        qft_queue_runs(qp_text("head_sha=%s", qft_candidate), qp_text("{\"id\": 900, \"status\": \"%s\", \"conclusion\": %s}", states[i][0], states[i][1]), 1);
        qft_has_line("an entry's state", qft_collect("an entry's state", "", 0), qp_text("queued\t1\t14\t%s\t%s\t2026-12-29T10:30:00Z\t%s", qft_heads[4], qft_candidate, states[i][2]));
    }
    // An entry that GitHub doesn't list as added is no reading.
    qft_world();
    qft_list("issues/14/events", "");
    (void)qft_collect("an entry that was never added", "", 3);
    // Main moves while it reads: once is read again, and for ever is no reading.
    for (uint32_t i = 0; i < 2u; i += 1)
    {
        qft_world();
        qft_write(qp_text("%s/move", qft_directory), i == 0u ? "1" : "9");
        char* const facts = qft_collect(i == 0u ? "main moves once" : "main keeps moving", "", i == 0u ? 0 : 3);
        if (i == 0u)
        {
            qft_has_line("the main that it moved to", facts, qp_text("merge\t10\t%s\t%s\tclean", qft_heads[0], qft_shell("git ls-remote origin refs/heads/main | cut -f1")));
        }
        (void)unlink(qp_text("%s/move", qft_directory));
        (void)qft_shell("git push -qf origin %s:refs/heads/main", qft_main);
    }
}

// What the manager says itself, and what the owner has directed.
static void qft_said(void)
{
    char* const with = qp_text("%s/with", qft_directory);
    const char* const head = qft_heads[1];
    qft_world();
    qft_say(qp_text("# A remark\nchanged\t11\t%s\t-\t-\tsame-code\treport-7\ntask\t10\tcorrectness\tissue\t#9\nchanged\t10\t%s\tbuster-ld\t-\tpaths\tof an older head\n", head, qft_main));
    char* const facts = qft_collect("the manager's word", "", 0);
    qft_has_line("a same-code report", facts, qp_text("changed\t11\t%s\t-\t-\tsame-code\treport-7", head));
    qft_has_line("a task", facts, "task\t10\tcorrectness\tissue\t#9");
    qft_lacks("its paths", facts, qp_text("changed\t11\t%s\tbuster-cc", head));
    qft_check(strstr(strstr(facts, qp_text("changed\t11\t%s", head)) + 1, qp_text("changed\t11\t%s", head)) == NULL, "one word on what it changes", facts);
    qft_lacks("its profiles", facts, qp_text("measure\t11\t%s", head));
    qft_has_line("a word about an older head replaces nothing", facts, qp_text("changed\t10\t%s\t-\t-\tpaths\tnone of its 1 files is a source of a timed program", qft_heads[0]));
    qft_check(strstr(qft_plan(facts), qp_text("\nadmit\t1\t10\t%s\tfirst\t", qft_heads[0])) != NULL, "the planner takes it", qft_plan(facts));
    // A word about one profile leaves the others as they are.
    qft_say(qp_text("measure\t11\t%s\truntime\tsame-objects\treport-8\nmeasure\t11\t%s\tbuster-cc\tfull\t-\n", head, head));
    char* const profiles = qft_collect("a word about two profiles", qp_text("--with '%s'", with), 0);
    qft_has_line("their profile", profiles, qp_text("measure\t11\t%s\truntime\tsame-objects\treport-8", head));
    qft_has_line("their other one", profiles, qp_text("measure\t11\t%s\tbuster-cc\tfull\t-", head));
    qft_has_line("a profile of nobody's", profiles, qp_text("measure\t11\t%s\tbuster-opt\tdefault\tneither the lexer nor the preprocessor, 2 changed lines", head));
    qft_has_line("what it changes", profiles, qp_text("changed\t11\t%s\tbuster-cc,buster-opt,buster-cxx\t-\tpaths\t1 of its 1 files are sources of timed programs", head));
    qft_lacks("one profile for a program", profiles, qp_text("measure\t11\t%s\truntime\tfull", head));
    qft_lacks("one profile for another", profiles, qp_text("measure\t11\t%s\tbuster-cc\tdefault", head));
    // A word about what changes brings the profiles for that.
    qft_say(qp_text("changed\t11\t%s\tbuster-opt\tbuilds\tsame-code\treport-9\n", head));
    char* const narrower = qft_collect("a word about what changes", qp_text("--with '%s'", with), 0);
    qft_has_line("a profile for that", narrower, qp_text("measure\t11\t%s\tbuster-opt\tdefault\tneither the lexer nor the preprocessor, 2 changed lines", head));
    qft_has_line("and for the builds", narrower, qp_text("measure\t11\t%s\tbuilds\tfull\t-", head));
    qft_lacks("none for what stays", narrower, qp_text("measure\t11\t%s\tbuster-cc", head));
    // An older comparison counts by the word that both programs are the same.
    const char* const hash = qp_text("%064x", 7);
    const QftComparison* const older = &qft_filed[4];
    qft_say(qp_text("same\t11\t%s\tbuster-cc\t%s\t%s\t%s\t%s\t%s\n", head, older->identity, hash, hash, hash, hash));
    qft_has_line("the comparison that is named", qft_collect("a word about the same programs", "", 0), qp_text("comparison\t%s\tbuster-cc\t%s\t%s\tfinished\t8\t4\t1/1\tsqlite3,shell\t2026-12-29T11:00:00Z\tdocs/measurements/lowering-11/older/report.txt@%.10s", older->identity, qft_main, qft_heads[0], qft_record));
    // The runtime of what the optimizer compiles has no report of `wf_bench`, so it's the only comparison that somebody can write down.
    char* const runtime = qp_text("comparison\t0123456789abcdef\truntime\t%s\t%s\tfinished\t3\t25\t0/0\tradbin\t" BUSTER_QFT_NOW "\trecord\nresult\t0123456789abcdef\tradbin\twithin\t1.0\n", head, qft_main);
    qft_say(runtime);
    qft_has_line("a comparison of the runtime", qft_collect("a comparison of the runtime", "", 0), "result\t0123456789abcdef\tradbin\twithin\t1.0");
    const char* const sweep = qp_text("comparison\t0123456789abcdef\tbuster-cc\t%s\t%s\tfinished\t8\t4\t0/0\tshell\t" BUSTER_QFT_NOW "\trecord\n", head, qft_main);
    const char* const wrong[] = {
        "check\t10\tx\n", "pr\t10\n", "review\t10\t0123456789012345678901234567890123456789\tBLOCKED\t2026-12-29T10:00:00Z\tme\tx\n", sweep, "result\t0123456789abcdef\tshell\twithin\t1.0\n", qp_text("%sresult\tfedcba9876543210\tshell\twithin\t1.0\n", runtime), "removed\t10\t-\tMANUAL\ta\t2026-12-29T10:00:00Z\te\t-\t-\n",
        "merge\t10\t0123456789012345678901234567890123456789\t0123456789012345678901234567890123456789\tclean\n", "queued\t1\n", "landed\t9\t0123456789012345678901234567890123456789\t2026-12-29T10:00:00Z\n", "end\t1\n", "prioritize\t10\n", "task\t10\tcorrectness\tissue\n", "task\t10\tcorrectness\tissue\t#9",
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(wrong); i += 1)
    {
        qft_write(with, wrong[i]);
        (void)qft_collect(qp_text("nobody can say: %.40s", wrong[i]), qp_text("--with '%s'", with), 3);
    }
    qft_write(with, "task\t10\tcorrectness\tissue\t#9\n");
    (void)chmod(with, 0620);
    (void)qft_collect("a file that others can write", qp_text("--with '%s'", with), 3);
    // The owner has said that 11 and 13 go after 9, which has landed, and that 10 goes after 14, which hasn't, and after 12, which has and is open again.
    char* const record = qp_text("%s/record", qft_directory);
    qft_write(record, "queue-record\t1\tbuster14a/buster\tdavidgmbb\n1\t2026-12-29T08:00:00Z\tdavidgmbb\toperator:s\tafter\t11\t9\t-\tr\n2\t2026-12-29T08:00:00Z\tdavidgmbb\toperator:s\tafter\t10\t14\t-\tr\n"
                      "3\t2026-12-29T08:00:00Z\tdavidgmbb\toperator:s\tafter\t13\t9\t-\tr\n4\t2026-12-29T08:00:00Z\tdavidgmbb\toperator:s\tafter\t10\t12\t-\tr\nend\t4\n");
    (void)chmod(record, 0600);
    char* const after = qft_collect("the owner's order", qp_text("--record '%s'", record), 0);
    qft_has_line("what has landed", after, qp_text("landed\t9\t%s\t2026-12-29T07:00:00Z", qft_shell("git rev-parse refs/ninth")));
    qft_has_line("the head that has it", after, qp_text("contains\t11\t%s\t%s", head, qft_shell("git rev-parse refs/ninth")));
    qft_lacks("one that hasn't landed", after, "landed\t14");
    qft_lacks("one that is open again", after, "landed\t12");
    qft_lacks("a head that hasn't what landed", after, "contains\t13");
    qft_write(record, "queue-record\t1\tbuster14a/buster\tdavidgmbb\nend\t2\n");
    (void)qft_collect("a record that isn't whole", qp_text("--record '%s'", record), 3);
}

static void qft_usage(void)
{
    static const struct
    {
        const char* arguments;
        int status;
    } cases[] = {
        { "", 2 }, { "collect --with", 2 }, { "collect --with a --with b", 2 }, { "collect more", 2 }, { "changed HEAD", 2 }, { "changed a b c", 2 }, { "queue 10", 2 }, { "changed HEAD nothing", 3 }, { "collect --with /nowhere", 3 },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(cases); i += 1)
    {
        int status = 0;
        const char* const output = qft_run(cases[i].arguments, &status);
        qft_check(status == cases[i].status && output[0] == 0 && qft_errors()[0] != 0, qp_text("queue-facts %s", cases[i].arguments), qp_text("status %d: %s", status, output));
    }
}

// The names and texts that this file knows, where they are from.
static void qft_sources(const char* root)
{
    const char* const times = qt_file(qp_text("%s/src/buster/tools/dev/bench_times.c", root));
    const char* const sweep = qt_file(qp_text("%s/src/buster/tools/dev/bench_sweep.c", root));
    const char* const linker = qt_file(qp_text("%s/src/buster/tools/dev/bench_linker.c", root));
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(qf_builds); i += 1)
    {
        qft_check(strstr(times, qp_text("\n    { \"%s\", \"%s\", ", qf_builds[i][0], qf_builds[i][1])) != NULL, "a build has this title", qf_builds[i][1]);
    }
    static const char* const texts[] = { "(`wf_bench --sweep`, `%s`)", "%d fresh copies a build", " (first %.4f)", "\\nTimed again with twice the copies:\\n\\n", "| %s at p%s | " };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(texts); i += 1)
    {
        qft_check(strstr(sweep, texts[i]) != NULL, "a sweep's report has this text", texts[i]);
    }
    qft_check(strstr(linker, "(`wf_bench --linker`, `%s`). A round has both builds twice") != NULL, "the linker's report has this text", "A round has both builds twice");
    qft_check(strstr(times, "(`wf_bench --build-times`, `%s`). Means of rounds of two builds each") != NULL, "the builds' report has this text", "rounds of two builds each");
    qft_check(strstr(times, "%+.2f%% (%+.2f to %+.2f)") != NULL, "the builds' report has these intervals", "(LOW to HIGH)");
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(qf_programs) + BUSTER_QP_COUNT(qf_text_sources); i += 1)
    {
        const char* const path = i < BUSTER_QP_COUNT(qf_programs) ? qf_programs[i].root : qf_text_sources[i - BUSTER_QP_COUNT(qf_programs)];
        qft_check(access(qp_text("%s/%s", root, path), R_OK) == 0, "a source that is named here", path);
    }
    const char* const workflow = qt_file(qp_text("%s/.github/workflows/9700x.yml", root));
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(qf_contexts); i += 1)
    {
        qft_check(strstr(workflow, qp_text("name: %s\n", qf_contexts[i])) != NULL, "a job has this name", qf_contexts[i]);
    }
}

static int qft_self_test(const char* root)
{
    if (root != NULL)
    {
        qft_sources(root);
    }
    qft_verdicts();
    qft_names();
    qft_logs();
    qft_reports();
    const char* const parent = getenv("TMPDIR");
    qft_directory = qp_text("%s/queue-facts-test.XXXXXX", parent != NULL && parent[0] != 0 ? parent : "/tmp");
    if (mkdtemp(qft_directory) == NULL)
    {
        qf_fatal("self-test: no temporary directory");
    }
    qc_format(qc_work, sizeof(qc_work), "%s", qft_directory);
    atexit(qc_clean);
    static const char* const settings[][2] = {
        { "GIT_CONFIG_NOSYSTEM", "1" }, { "GIT_AUTHOR_NAME", "Fixture" }, { "GIT_AUTHOR_EMAIL", "fixture@example.invalid" }, { "GIT_COMMITTER_NAME", "Fixture" }, { "GIT_COMMITTER_EMAIL", "fixture@example.invalid" },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(settings); i += 1)
    {
        setenv(settings[i][0], settings[i][1], 1);
    }
    unsetenv("GIT_DIR");
    setenv("QF", qft_directory, 1);
    setenv("GIT_CONFIG_GLOBAL", qp_text("%s/gitconfig", qft_directory), 1);
    setenv("QUEUE_FACTS_GH", qp_text("%s/gh", qft_directory), 1);
    setenv("QUEUE_FACTS_RECORDS", qp_text("file://%s/records.git", qft_directory), 1);
    (void)mkdir(qp_text("%s/tmp", qft_directory), 0700);
    (void)mkdir(qp_text("%s/api", qft_directory), 0700);
    setenv("TMPDIR", qp_text("%s/tmp", qft_directory), 1);
    // The stand-in for gh. With a file `move` it pushes to main once a reading, as often as that says.
    qft_write(qp_text("%s/gh", qft_directory), "#!/bin/bash\nset -eu\n[ $# = 2 ] && [ \"$1\" = api ] || exit 9\nprintf '%s\\n' \"$2\" >> \"$QF/calls\"\n"
                                               "if [ -f \"$QF/move\" ]; then case \"$2\" in *state=open*) n=$(cat \"$QF/move\"); if [ \"$n\" -gt 0 ]; then echo $((n - 1)) > \"$QF/move\"; "
                                               "t=$(git -C \"$QF/origin.git\" rev-parse refs/heads/main); c=$(git -C \"$QF/origin.git\" commit-tree \"$t^{tree}\" -p \"$t\" -m \"move $n\"); git -C \"$QF/origin.git\" update-ref refs/heads/main \"$c\"; fi;; esac; fi\n"
                                               "p=${2//[\\/?&=%:]/_}\n[ -f \"$QF/api/$p\" ] && cat \"$QF/api/$p\"\n");
    (void)chmod(qp_text("%s/gh", qft_directory), 0700);
    (void)qft_shell("cd \"$QF\"; for s in 'uploadpack.allowAnySHA1InWant true' 'uploadpack.allowFilter true' 'protocol.file.allow always' 'commit.gpgsign false'; do git config --file gitconfig $s; done; "
                    "git init -q --bare --initial-branch=main origin.git; git init -q --bare --initial-branch=main records.git; git init -q --initial-branch=main work; git -C work remote add origin \"$QF/origin.git\"");
    if (chdir(qp_text("%s/work", qft_directory)) != 0)
    {
        qf_fatal("self-test: no checkout");
    }
    qft_repository();
    qft_changes();
    // Main has 9 behind the start. 13 is from before that and changes the same line.
    (void)qft_shell("git checkout -qb nine && sed -i '20s/.*/nine/' docs/guide.md && git commit -qam nine && git update-ref refs/ninth HEAD && git checkout -q main && "
                    "GIT_COMMITTER_DATE=2026-12-29T07:00:00Z git merge -q --no-ff -m 'Merge pull request #9 from somebody/nine' nine && git checkout -qb twelve && git commit -q --allow-empty -m twelve && git checkout -q main && "
                    "git merge -q --no-ff -m 'Merge pull request #12 from somebody/twelve' twelve && git push -q origin main");
    qft_main = qft_shell("git rev-parse main");
    static const char* const edits[BUSTER_QFT_PULLS][2] = {
        { "main", "sed -i '1s/.*/ten/' docs/guide.md" },
        { "main", "sed -i '30s/.*/eleven/' src/buster/compiler/lower.c" },
        { "refs/pull/10/head", "echo twelve > docs/twelve.md" },
        { "main~2", "sed -i '20s/.*/thirteen/' docs/guide.md" },
        { "main", "echo fourteen > docs/fourteen.md" },
    };
    for (uint32_t i = 0; i < BUSTER_QFT_PULLS; i += 1)
    {
        (void)qft_shell("git checkout -q --detach %s && { %s; } && git add -A && git commit -qm 'change %u' -m 'Claude-Session: https://claude.ai/code/session_%s' && git update-ref refs/pull/%u/head HEAD && git push -q origin refs/pull/%u/head", edits[i][0], edits[i][1], 10u + i,
                        i == 0u ? "helper" : "own", 10u + i, 10u + i);
        qft_heads[i] = qft_shell("git rev-parse HEAD");
    }
    qft_candidate = qft_shell("t=$(git merge-tree --write-tree main refs/pull/14/head); c=$(git commit-tree $t -p main -p refs/pull/14/head -m 'Merge 14'); git push -q origin $c:refs/heads/gh-readonly-queue/main/pr-14-%s; echo $c", qft_main);
    // The records: what 11 links to, and one that nobody links to.
    const char* const heads[] = { qft_heads[1], qft_heads[1], qft_heads[1], qft_heads[1], qft_main, qft_heads[1], qft_heads[1], qft_heads[2], qft_heads[1], qft_heads[1] };
    static const char* const programs[] = { "buster-cc", "buster-opt", "buster-cxx", "buster-cc", "buster-cc", "buster-opt", "buster-cc", "buster-cc", "buster-cxx", "buster-cxx" };
    static const char* const homes[] = { "cc", "opt", "cxx", "../unlinked", "older", "lost", NULL, NULL, NULL, NULL };
    (void)qft_shell("git clone -q \"$QF/records.git\" \"$QF/filed\" 2> /dev/null; mkdir -p \"$QF/filed/docs/measurements/lowering-11\"");
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(qft_filed); i += 1)
    {
        qft_filed[i] = qft_sweep(programs[i], i == 4u ? qft_heads[0] : qft_main, heads[i], i == 7u ? "1.0200" : "1.0040", 20u + i);
        if (homes[i] != NULL)
        {
            // As wf_bench leaves it: a report, its manifest, and a file of samples for each cell, which ends with its receipt.
            char* const home = qp_text("%s/filed/docs/measurements/lowering-11/%s", qft_directory, homes[i]);
            (void)qft_shell("mkdir -p '%s/raw'", home);
            qft_write(qp_text("%s/report.txt", home), qft_filed[i].report);
            qft_write(qp_text("%s/manifest", home), qft_filed[i].manifest);
            for (const char* at = qft_filed[i].receipts + 1; *at != 0; at += strcspn(at, "\n") + 1u)
            {
                const char* const cell = strstr(at, "cell=") + 5;
                qft_write(qp_text("%s/raw/%.*s.raw", home, (int)strcspn(cell, " "), cell), qp_text("sample round=1 slot=0\nsample round=1 slot=1\n%.*s\n", (int)strcspn(at, "\n"), at));
            }
        }
    }
    char* const record = qp_text("%s/filed/docs/measurements/lowering-11", qft_directory);
    qft_write(qp_text("%s/README.md", record), qp_text("# The lowering\n\n%s\n\nThat was it.\n", qft_filed[0].report));
    qft_write(qp_text("%s/bare.txt", record), qft_filed[6].report);
    qft_write(qp_text("%s/over.txt", record), qft_filed[7].report);
    qft_write(qp_text("%s/two.txt", record), qp_text("%s\n%s", qft_without(qft_filed[8].report, "evidence end\n"), qft_instead(qft_filed[9].report, "evidence end\n", "evidence void it isn't level\n")));
    // One's samples lie in an archive. Another's were on main once, and archive.sh has taken them off and left the names of their blobs.
    (void)qft_shell("cd '%s'; rm lost/raw/p0-shell.raw; tar -cJf opt/raw.tar.xz -C opt raw; rm -r opt/raw; cp cc/report.txt report.log; ln -s ../unlinked/report.txt link.txt; git add -A .. ; git commit -qm records; "
                    "for f in cxx/raw/*; do printf '%%s\\t%%s\\t%%s\\t%%s\\n' \"$f\" 1 \"$(git rev-parse \"HEAD:./$f\")\" \"$(git rev-parse HEAD)\"; done > ../list; { echo '# Files moved off main'; cat ../list; } > ARCHIVED.tsv; rm ../list; git rm -qr cxx/raw; git add -A ..; "
                    "git commit -qm archive; git push -q origin HEAD:main", record);
    qft_record = qft_shell("git -C \"$QF/filed\" rev-parse HEAD");
    static const char* const published[] = { "README.md", "cc/report.txt", "opt/report.txt", "cxx/report.txt", "older/report.txt", "over.txt", "two.txt" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(published); i += 1)
    {
        qft_answer(qp_text("repos/buster14a/buster-performance/commits?sha=%s&path=docs/measurements/lowering-11/%s&per_page=1&page=1", qft_record, published[i]), "[{\"commit\": {\"committer\": {\"date\": \"2026-12-29T11:00:00Z\"}}}]");
    }
    qft_links = true;
    qft_collected();
    qft_said();
    qft_links = false;
    qft_verdict_cases();
    qft_check_cases();
    qft_queue_cases();
    qft_usage();
    qft_same("nothing is left behind", qft_shell("ls -A \"$QF/tmp\" | wc -l"), "0");
    printf("queue-facts --self-test: %u checks, %u failures%s\n", qft_checks, qft_failures, root == NULL ? ", without the repository's names and texts" : "");
    return qft_failures == 0u && qt_failures == 0u ? 0 : 1;
}
