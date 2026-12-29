// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// queue-plan.c's self-test. Everything here is made up, and nothing is read from a network. Each case says every decision of its plan, so
// one that admits too much, or for another reason, fails.

#define BUSTER_QT_PULLS 6u

static uint32_t qt_checks;
static uint32_t qt_failures;
static int64_t qt_now;

static void qt_check(bool right, const char* what, const char* output)
{
    qt_checks += 1u;
    qt_failures += right ? 0u : 1u;
    if (!right)
    {
        fprintf(stderr, "FAIL: %s\n%s\n", what, output);
    }
}

// --- What a scenario is made of ---

static char* qt_ago(int64_t minutes)
{
    return qp_when(qt_now - minutes * 60);
}

// Commit N of a pull request, or of main for 0.
static char* qt_commit(uint32_t number, uint32_t commit)
{
    return qp_text("%032x%08x", number, commit);
}

static char* qt_join(const char* a, const char* b)
{
    return qp_text("%s%s", a, b);
}

static char* qt_observed(void)
{
    return qp_text("observed\t1\t%s\t" BUSTER_QP_REPOSITORY "\t%s\tcomplete\n", qt_ago(1), qt_commit(0, 1));
}

// One required check of a head, as it stands after run RUN's attempt.
static char* qt_one(uint32_t number, uint32_t head, const char* name, int64_t minutes, const char* conclusion, const char* run)
{
    const char* const commit = qt_commit(number, head);
    return qp_text("check\t%u\t%s\t%s\t" BUSTER_QP_WORKFLOW "\t" BUSTER_QP_APP "\t%s\t%s\t%s\t77\t%s\t%s\n", number, commit, name, conclusion, qt_ago(minutes), run, qt_commit(0, 1), commit);
}

static char* qt_ci(uint32_t number, uint32_t head, int64_t minutes, const char* conclusion)
{
    const char* const run = qp_text("%u01.1", number + head);
    return qt_join(qt_one(number, head, "Integration qualification", minutes, conclusion, run), qt_one(number, head, "Measurement storage policy", minutes, "success", run));
}

static char* qt_verdict(uint32_t number, uint32_t head, int64_t minutes, const char* verdict, const char* reviewer)
{
    return qp_text("review\t%u\t%s\t%s\t%s\t%s\tcomment-%u-%s-%d\n", number, qt_commit(number, head), verdict, qt_ago(minutes), reviewer, number, reviewer, (int)minutes);
}

static char* qt_pr(uint32_t number, uint32_t head)
{
    return qp_text("pr\t%u\t%s\t%s\tmain\topen\t-\tauthor-%u\t?\n", number, qt_commit(number, head), qt_commit(0, 1), number);
}

static char* qt_merged(uint32_t number, uint32_t head, const char* how)
{
    return qp_text("merge\t%u\t%s\t%s\t%s\n", number, qt_commit(number, head), qt_commit(0, 1), how);
}

// It changes the code of no program that is timed.
static char* qt_untimed(uint32_t number, uint32_t head)
{
    return qp_text("changed\t%u\t%s\t-\t-\tpaths\tdocs\n", number, qt_commit(number, head));
}

// A pull request with this head that shows all it has to, the last of it so many minutes ago. It touches no program that is timed.
static char* qt_ready(uint32_t number, uint32_t head, int64_t minutes)
{
    return qp_text("%s%s%s%s%s", qt_pr(number, head), qt_ci(number, head, minutes + 3, "success"), qt_verdict(number, head, minutes, "CLEAR", "dot"), qt_untimed(number, head), qt_merged(number, head, "clean"));
}

// Comparison ID of a program, which timed this head against main, and its results: `ROW VERDICT RATIO` for each row, with commas.
static char* qt_compared(uint32_t id, const char* program, const char* pair, const char* shape, const char* results)
{
    char* rows = qp_text("%s", "");
    char* lines = qp_text("%s", "");
    char* rest = qp_text("%s", results);
    while (rest != NULL)
    {
        char* one = strsep(&rest, ",");
        const char* const row = strsep(&one, " ");
        const char* const verdict = strsep(&one, " ");
        rows = qp_text("%s%s%s", rows, rows[0] != 0 ? "," : "", row);
        lines = qp_text("%sresult\t%016x\t%s\t%s\t%s\n", lines, id, row, verdict, one);
    }
    return qp_text("comparison\t%016x\t%s\t%s\t%s\t%s\t%s\trecord-%u\n%s", id, program, pair, shape, rows, qt_ago(5), id, lines);
}

#define BUSTER_QT_WHOLE "finished\t8\t4\t0/0"

static char* qt_heads(uint32_t number, uint32_t head)
{
    return qp_text("%s\t%s", qt_commit(number, head), qt_commit(0, 1));
}

// What a head changes, `builds` last, and the profiles for it.
static char* qt_needs(uint32_t number, uint32_t head, const char* programs, const char* profiles)
{
    const char* const build = strstr(programs, "builds");
    const int length = build == NULL ? (int)strlen(programs) : build == programs ? 0 : (int)(build - programs) - 1;
    char* text = qp_text("changed\t%u\t%s\t%s\t%s\tpaths\tsource\n", number, qt_commit(number, head), length == 0 ? "-" : qp_text("%.*s", length, programs), build != NULL ? "builds" : "-");
    char* rest = qp_text("%s", profiles);
    while (rest != NULL)
    {
        char* one = strsep(&rest, ",");
        const char* const program = strsep(&one, " ");
        text = qp_text("%smeasure\t%u\t%s\t%s\t%s\t%s\n", text, number, qt_commit(number, head), program, one, qp_is(one, "full") ? "-" : qp_word(one, "same-objects|shared-code") ? "objcheck" : "a small change");
    }
    return text;
}

// The build times of a head: 12 rows, all well within 1% but for `row`, which has this verdict and upper end.
static char* qt_builds(uint32_t id, const char* pair, const char* shape, const char* row, const char* result)
{
    char* results = qp_text("%s", "");
    char* rest = qp_text("%s", BUSTER_QP_TIMES);
    while (rest != NULL)
    {
        const char* const one = strsep(&rest, ",");
        results = qp_text("%s%s%s %s", results, results[0] != 0 ? "," : "", one, qp_is(one, row) ? result : "within 1.0040");
    }
    return qt_compared(id, "builds", pair, shape, results);
}

#define BUSTER_QT_BUILT "finished\t1\t2\t0/0"

// The same for one that changes the compiler: a sweep of two corpora instead of the word that none is needed.
static char* qt_timed(uint32_t number, uint32_t head, int64_t minutes, const char* sqlite, const char* shell)
{
    char* const need = qt_needs(number, head, "buster-cc", "buster-cc default");
    char* const sweep = qt_compared(number * 16u + head, "buster-cc", qt_heads(number, head), BUSTER_QT_WHOLE, qp_text("sqlite3 within %s,shell within %s", sqlite, shell));
    return qp_text("%s%s%s%s%s%s", qt_pr(number, head), qt_ci(number, head, minutes + 3, "success"), qt_verdict(number, head, minutes, "CLEAR", "dot"), need, sweep, qt_merged(number, head, "clean"));
}

static char* qt_pair(uint32_t a, uint32_t a_head, uint32_t b, uint32_t b_head, const char* how)
{
    return qp_text("pair\t%u\t%s\t%u\t%s\t%s\n", a, qt_commit(a, a_head), b, qt_commit(b, b_head), how);
}

// Every two of these, with their first heads, merge.
static char* qt_apart(const uint32_t* numbers, uint32_t count)
{
    char* text = qp_text("%s", "");
    for (uint32_t i = 0; i < count; i += 1)
    {
        for (uint32_t k = i + 1u; k < count; k += 1)
        {
            text = qt_join(text, qt_pair(numbers[i], 1, numbers[k], 1, "clean"));
        }
    }
    return text;
}

static char* qt_queued(uint32_t place, uint32_t number, uint32_t head, const char* state)
{
    return qp_text("queued\t%u\t%u\t%s\tcandidate-%u\t%s\t%s\n", place, number, qt_commit(number, head), number, qt_ago(20), state);
}

// This head left the queue: its candidate and run have the event's number.
static char* qt_removed(uint32_t number, const char* head, const char* reason, int64_t minutes, uint32_t event)
{
    return qp_text("removed\t%u\t%s\t%s\tsomebody\t%s\tevent-%u-%u\t%s\t%u.1\n", number, head, reason, qt_ago(minutes), number, event, qt_commit(number, 100 + event), 500 + event);
}

// What run RUN of event EVENT failed over.
static char* qt_diagnosed(uint32_t number, uint32_t head, uint32_t event, uint32_t run, const char* kind, const char* cause, int64_t minutes)
{
    return qp_text("retry\t%u\t%s\tevent-%u-%u\t%u.1\t%s\t%s\t%s\tcomment\n", number, qt_commit(number, head), number, event, run, kind, cause, qt_ago(minutes));
}

static char* qt_landed(uint32_t number, uint32_t head, int64_t minutes)
{
    char* const closed = qp_text("pr\t%u\t%s\t%s\tmain\tclosed\t-\tauthor-%u\t0\n", number, qt_commit(number, head), qt_commit(0, 1), number);
    return qp_text("%slanded\t%u\t%s\t%s\n", closed, number, qt_commit(number, head), qt_ago(minutes));
}

typedef struct QtDirective QtDirective;
struct QtDirective
{
    int64_t minutes;
    const char* action;
    const char* number;
    const char* argument;
    int64_t expires; // so many minutes ago, or 0 never
};

static char* qt_record(const QtDirective* directives, uint32_t count)
{
    char* text = qp_text("queue-record\t1\t" BUSTER_QP_REPOSITORY "\t" BUSTER_QP_OWNER "\n");
    for (uint32_t i = 0; i < count; i += 1)
    {
        const QtDirective* const d = &directives[i];
        text = qp_text("%s%u\t%s\t" BUSTER_QP_OWNER "\toperator:session-1\t%s\t%s\t%s\t%s\tbecause\n", text, i + 1u, qt_ago(d->minutes), d->action, d->number, d->argument, d->expires != 0 ? qt_ago(d->expires) : "-");
    }
    return qp_text("%send\t%u\n", text, count);
}

// --- Running one ---

// The facts with their end, unless they have one, and with GitHub's own count of a pull request's exits where a `?` stands for it.
static char* qt_ended(const char* facts)
{
    QpPlan plan = { .now = qt_now };
    const size_t length = strlen(facts);
    char* text = qp_text("%s", facts);
    if (length != 0u && facts[length - 1u] == '\n')
    {
        qp_read_facts(&plan, facts, length);
        text = qp_text("%s", "");
        char* rest = qp_text("%.*s", (int)length - 1, facts);
        while (rest != NULL)
        {
            char* const line = strsep(&rest, "\n");
            char* const count = strstr(line, "\t?");
            uint32_t exits = 0u;
            for (uint32_t i = 0; count != NULL && i < plan.facts.count; i += 1)
            {
                const QpLine* const other = &plan.facts.items[i];
                exits += other->kind == QP_REMOVED && strncmp(line + 3, qp_text("%s\t", other->fields[1]), strlen(other->fields[1]) + 1u) == 0 ? 1u : 0u;
            }
            text = count != NULL ? qp_text("%s%.*s\t%u\n", text, (int)(count - line), line, exits) : qp_text("%s%s\n", text, line);
        }
        text = qp_first(&plan, QP_END, NULL, NULL) == NULL ? qp_text("%send\t%u\n", text, plan.facts.count) : text;
    }
    return text;
}

static char* qt_run(const char* given, const char* record, QpStatus* status)
{
    const char* const facts = qt_ended(given);
    char* output = NULL;
    size_t length = 0u;
    FILE* const stream = open_memstream(&output, &length);
    if (stream == NULL)
    {
        qp_die("out of memory");
    }
    *status = qp_plan(facts, strlen(facts), record, strlen(record), qt_now, stream);
    fclose(stream);
    return output;
}

// Every decision in one line: `keep 5 healthy; admit 10 owner; wait 11 conflict`.
static char* qt_decisions(const char* output)
{
    char* text = qp_text("%s", "");
    char* rest = qp_text("%s", output);
    for (char* line = strsep(&rest, "\n"); line != NULL; line = strsep(&rest, "\n"))
    {
        char* fields[8] = { "", "", "", "", "", "", "", "" };
        uint32_t count = 0u;
        for (char* field = strsep(&line, "\t"); field != NULL && count < 8u; field = strsep(&line, "\t"))
        {
            fields[count] = field;
            count += 1u;
        }
        const bool placed = qp_is(fields[0], "keep") || qp_is(fields[0], "admit");
        if (placed || qp_word(fields[0], "wait|held|refused"))
        {
            text = qp_text("%s%s%s %s %s", text, text[0] != 0 ? "; " : "", fields[0], fields[placed ? 2 : 1], fields[placed ? 4 : 3]);
        }
        else if (qp_is(fields[0], "void"))
        {
            text = qp_text("void");
        }
    }
    return text;
}

static uint32_t qt_random(uint64_t* state)
{
    *state ^= *state << 13u;
    *state ^= *state >> 7u;
    *state ^= *state << 17u;
    return (uint32_t)(*state >> 11u);
}

// The same facts in another order, some of them delivered twice.
static char* qt_shuffled(const char* facts, uint64_t* state)
{
    char* lines[512];
    uint32_t count = 0u;
    char* rest = qp_text("%s", facts);
    for (char* line = strsep(&rest, "\n"); line != NULL && count < 256u; line = strsep(&rest, "\n"))
    {
        if (line[0] != 0)
        {
            lines[count] = line;
            count += 1u;
        }
    }
    const uint32_t once = count;
    for (uint32_t i = 0; i < once; i += 1)
    {
        if (qt_random(state) % 4u == 0u)
        {
            lines[count] = lines[i];
            count += 1u;
        }
    }
    char* text = qp_text("# another order\n");
    while (count != 0u)
    {
        const uint32_t pick = qt_random(state) % count;
        text = qp_text("%s%s\n", text, lines[pick]);
        count -= 1u;
        lines[pick] = lines[count];
    }
    return text;
}

static void qt_case(const char* what, const char* facts, const char* record, const char* wanted)
{
    static uint64_t state = 0x9e3779b97f4a7c15u;
    QpStatus status = QP_USAGE;
    const char* const output = qt_run(facts, record, &status);
    const char* const got = qt_decisions(output);
    qt_check(qp_is(got, wanted) && status == (qp_is(wanted, "void") ? QP_VOID : QP_PLANNED), what, qp_text("wanted %s\ngot    %s\n%s", wanted, got, output));
    for (uint32_t i = 0; i < 3u && status == QP_PLANNED; i += 1)
    {
        QpStatus again = QP_USAGE;
        const char* const other = qt_run(qt_shuffled(facts, &state), record, &again);
        qt_check(again == status && qp_is(other, output), qp_text("%s, in another order", what), other);
    }
}

// --- The cases ---

static void qt_classes(void)
{
    static const uint32_t all[] = { 10, 11, 12, 13, 14, 15, 16, 17 };
    const char* const none = qt_record(NULL, 0);
    char* const start = qt_join(qt_observed(), qt_apart(all, BUSTER_QP_COUNT(all)));
    // The most urgent one is the newest and has the highest number, so nothing else can explain the order.
    char* facts = qp_text("%s%s%s%s%s%s%s", start, qt_ready(10, 1, 60), qt_ready(11, 1, 50), qt_ready(12, 1, 40), qt_ready(13, 1, 30), qt_ready(14, 1, 20), qt_ready(15, 1, 10));
    facts = qp_text("%s%s", facts, "task\t15\tbreakage\trun\t100\ntask\t14\tcorrectness\tissue\t#1\ntask\t13\tperformance\trecord\tr\ntask\t12\tcompatibility\tissue\t#2\n");
    qt_case("each class before the next one, and the oldest first within one", facts, none, "admit 15 breakage; admit 14 first; admit 12 next; admit 13 next; admit 10 ordinary; admit 11 ordinary");
    const QtDirective asked[] = { { 9, "prioritize", "11", "-", 0 }, { 8, "prioritize", "10", "-", 0 } };
    qt_case("the owner's priorities first, in the order in which they were given", facts, qt_record(asked, 2), "admit 11 owner; admit 10 owner; admit 15 breakage; admit 14 first; admit 12 next; admit 13 next");
    facts = qp_text("%s%s%s%s", start, qt_ready(12, 1, 30), qt_ready(11, 1, 30), qt_ready(10, 1, 30));
    qt_case("equal ones by their number", facts, none, "admit 10 ordinary; admit 11 ordinary; admit 12 ordinary");
    // What an author says of its own change lifts nothing, and neither does a breakage that no run shows.
    facts = qp_text("%s%s%s%s%s", start, qt_ready(10, 1, 60), qt_ready(11, 1, 50), qt_ready(12, 1, 40), "task\t11\tbreakage\tauthor\tmine\ntask\t12\tbreakage\tissue\t#3\ntask\t10\tperformance\treview\tfast\n");
    qt_case("claims that nobody can see", facts, none, "admit 12 first; admit 10 ordinary; admit 11 ordinary");
    // #10 has two others behind it, one of them through the other. #11 has two as well, but only by their author's word.
    facts = qp_text("%s%s%s%s%s", start, qt_ready(10, 1, 20), qt_ready(11, 1, 30), qt_ready(12, 1, 40), "depends\t13\t10\tstack\ndepends\t14\t13\treview\ndepends\t15\t11\tauthor\ndepends\t16\t11\tauthor\n");
    facts = qp_text("%s%s%s%s%s", facts, qt_ready(13, 1, 50), qt_ready(14, 1, 50), qt_ready(15, 1, 50), qt_ready(16, 1, 50));
    qt_case("what two others wait for", facts, none, "admit 10 first; admit 12 ordinary; admit 11 ordinary; wait 13 after; wait 14 after; wait 15 after; wait 16 after");
    facts = qp_text("%s%s%s%s", start, qt_ready(10, 1, 20), qt_ready(11, 1, 30), "depends\t10\t11\tstack\ndepends\t11\t10\tstack\n");
    qt_case("two that wait for each other", facts, none, "wait 10 after; wait 11 after");
}

static void qt_aging(void)
{
    static const uint32_t all[] = { 10, 11, 12, 13 };
    const char* const none = qt_record(NULL, 0);
    char* const start = qp_text("%s%s%s%s", qt_observed(), qt_apart(all, BUSTER_QP_COUNT(all)), qt_ready(11, 1, 30), "task\t11\tcorrectness\tissue\t#1\n");
    const int64_t step = BUSTER_QP_AGING / 60;
    qt_case("ready a minute too short to age", qp_text("%s%s%s%s", start, qt_ready(10, 1, step - 1), qt_ready(12, 1, 30), "task\t12\tcompatibility\tissue\t#2\n"), none, "admit 11 first; admit 12 next; admit 10 ordinary");
    qt_case("one step up, and older than those there", qp_text("%s%s%s%s", start, qt_ready(10, 1, step), qt_ready(12, 1, 30), "task\t12\tcompatibility\tissue\t#2\n"), none, "admit 11 first; admit 10 next; admit 12 next");
    // The bound: after two steps nothing that is ready later goes first any more, but for a breakage and the owner's word.
    qt_case("two steps up", qp_text("%s%s%s%s", start, qt_ready(10, 1, 2 * step), qt_ready(12, 1, 30), "task\t12\tbreakage\trun\t100\n"), none, "admit 12 breakage; admit 10 first; admit 11 first");
    qt_case("no further than that, however long", qp_text("%s%s%s%s", start, qt_ready(10, 1, 90 * step), qt_ready(12, 1, 30), "task\t12\tbreakage\trun\t100\n"), none, "admit 12 breakage; admit 10 first; admit 11 first");
    // A second CLEAR on the same head, and a refusal that was taken back, don't make it look younger or older than it is.
    char* const twice = qp_text("%s%s%s%s", start, qt_ready(10, 1, step), qt_verdict(10, 1, 5, "CLEAR", "dot"), qt_ready(12, 1, 30));
    qt_case("cleared once more", twice, none, "admit 11 first; admit 10 next; admit 12 ordinary");
    char* const back = qp_text("%s%s%s%s%s", start, qt_ready(10, 1, step), qt_verdict(10, 1, 9, "BLOCKED", "dot"), qt_verdict(10, 1, 5, "CLEAR", "dot"), qt_ready(12, 1, 30));
    // A BLOCKED of the head before that is resolved later than this one was cleared: only then is it ready.
    char* const settled = qp_text("%s%s%s%sresolved\t10\tcomment-10-other-900\tdot\t%s\tc\n", start, qt_ready(10, 1, step), qt_verdict(10, 2, 900, "BLOCKED", "other"), qt_ready(12, 1, 30), qt_ago(5));
    qt_case("a finding that was resolved last", settled, none, "admit 11 first; admit 12 ordinary; admit 10 ordinary");
    qt_case("cleared again after a refusal", back, none, "admit 11 first; admit 12 ordinary; admit 10 ordinary");
}

// Makes a line of a pull request's facts one about its head before, and a result, which names no head, one of another comparison.
static void qt_misplace(char* line, uint32_t number)
{
    char* const head = strstr(line, qt_commit(number, 1));
    if (strncmp(line, "result\t", 7u) == 0)
    {
        line[7] = 'f';
    }
    else if (head != NULL)
    {
        memcpy(head, qt_commit(number, 2), 40u);
    }
}

// Takes each line of a qualifying pull request away, then gives it to another head or comparison: it's never admitted, and always says why.
static void qt_missing(void)
{
    const char* const none = qt_record(NULL, 0);
    const QtDirective urgent[] = { { 9, "prioritize", "10", "-", 0 } };
    char* const facts = qt_join(qt_observed(), qt_timed(10, 1, 30, "1.0100", "0.99"));
    qt_case("all that is needed", facts, none, "admit 10 ordinary");
    uint32_t line_count = 0u;
    for (const char* at = facts; *at != 0; at += 1)
    {
        line_count += *at == '\n' ? 1u : 0u;
    }
    for (uint32_t skip = 1; skip < line_count; skip += 1)
    {
        for (uint32_t mode = 0; mode < 2u; mode += 1)
        {
            char* changed = qp_text("%s", "");
            char* rest = qp_text("%s", facts);
            char* taken = "";
            for (uint32_t i = 0; i < line_count; i += 1)
            {
                char* const line = strsep(&rest, "\n");
                taken = i == skip ? qp_text("%s", line) : taken;
                if (i == skip && mode == 1u)
                {
                    qt_misplace(line, 10);
                }
                changed = i == skip && mode == 0u ? changed : qp_text("%s%s\n", changed, line);
            }
            for (uint32_t k = 0; k < 2u; k += 1)
            {
                QpStatus status = QP_USAGE;
                const char* const output = qt_run(changed, k == 0u ? none : qt_record(urgent, 1), &status);
                const bool gone = skip == 1u && mode == 0u;
                qt_check(status == QP_PLANNED && strstr(output, "\nadmit\t") == NULL && (gone || strstr(output, "\nrefused\t10\t") != NULL), qp_text("%s: %.70s", mode == 0u ? "without" : "of another head or comparison", taken), output);
            }
        }
    }
}

static void qt_evidence(void)
{
    const char* const none = qt_record(NULL, 0);
    char* const start = qt_observed();
    char* const pr = qt_pr(10, 1);
    char* const rest = qt_join(qt_merged(10, 1, "clean"), qt_untimed(10, 1));
    char* const clear = qt_verdict(10, 1, 30, "CLEAR", "dot");
    char* const green = qt_ci(10, 1, 40, "success");
    char* const base = qp_text("%s%s%s", start, pr, rest);
    const char* const name = "Integration qualification";
    static const char* const conclusions[] = { "failure", "cancelled", "skipped", "timed_out", "neutral", "action_required", "stale", "startup_failure", "pending" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(conclusions); i += 1)
    {
        const char* const how = conclusions[i];
        qt_case(qp_text("a check that ended as %s", how), qp_text("%s%s%s", base, clear, qt_ci(10, 1, 40, how)), none, "refused 10 ci");
        qt_case(qp_text("a green check, and later %s", how), qp_text("%s%s%s%s", base, clear, green, qt_ci(10, 1, 35, how)), none, "refused 10 ci");
        qt_case(qp_text("a green check and %s at once", how), qp_text("%s%s%s%s", base, clear, green, qt_one(10, 1, name, 40, how, "1101.1")), none, "refused 10 ci");
        qt_case(qp_text("another attempt of the green run, %s", how), qp_text("%s%s%s%s", base, clear, green, qt_one(10, 1, name, 50, how, "1101.2")), none, "refused 10 ci");
        qt_case(qp_text("the green attempt after one that was %s", how), qp_text("%s%s%s%s", base, clear, qt_ci(10, 1, 20, how), qt_one(10, 1, name, 30, "success", "1101.2")), none, "admit 10 ordinary");
        qt_case(qp_text("a later run, %s before the green one ended", how), qp_text("%s%s%s%s", base, clear, green, qt_one(10, 1, name, 50, how, "1102.1")), none, "refused 10 ci");
        qt_case(qp_text("an older run that ends as %s after it", how), qp_text("%s%s%s%s", base, clear, green, qt_one(10, 1, name, 5, how, "1100.3")), none, "admit 10 ordinary");
    }
    const char* const head = qt_commit(10, 1);
    char* const hotfix = qp_text("check\t10\t%s\t%s\t.github/workflows/hotfix.yml\t" BUSTER_QP_APP "\tsuccess\t%s\t9999.1\t7\t%s\t%s\n", head, name, qt_ago(2), qt_commit(0, 1), head);
    char* const app = qp_text("check\t10\t%s\t%s\t" BUSTER_QP_WORKFLOW "\t4711\tsuccess\t%s\t9999.1\t7\t%s\t%s\n", head, name, qt_ago(2), qt_commit(0, 1), head);
    char* const merge = qp_text("check\t10\t%s\t%s\t" BUSTER_QP_WORKFLOW "\t" BUSTER_QP_APP "\tsuccess\t%s\t9999.1\t7\t%s\t%s\n", head, name, qt_ago(2), qt_commit(0, 1), qt_commit(10, 2));
    char* const others[] = { hotfix, app, merge };
    static const char* const what[] = { "the hotfix label's report", "another app's report of that name", "a run that tested the merge of another head" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(others); i += 1)
    {
        qt_case(qp_text("%s is no test", what[i]), qp_text("%s%s%s%s", base, clear, qt_ci(10, 1, 40, "failure"), others[i]), none, "refused 10 ci");
        qt_case(qp_text("%s doesn't hide a real one", what[i]), qp_text("%s%s%s%s", base, clear, green, others[i]), none, "admit 10 ordinary");
    }
    char* const checked = qt_join(base, green);
    qt_case("a green check of the head before", qp_text("%s%s%s", base, clear, qt_ci(10, 2, 40, "success")), none, "refused 10 ci; refused 10 ci");
    qt_case("its own author's verdict", qt_join(checked, qt_verdict(10, 1, 30, "CLEAR", "author-10")), none, "refused 10 review");
    qt_case("the author's CLEAR doesn't lift another's word", qp_text("%s%s%s", checked, qt_verdict(10, 1, 40, "INCOMPLETE", "dot"), qt_verdict(10, 1, 30, "CLEAR", "author-10")), none, "refused 10 review");
    qt_case("a verdict on the head before", qt_join(checked, qt_verdict(10, 2, 30, "CLEAR", "dot")), none, "refused 10 review");
    qt_case("CLEAR and then INCOMPLETE", qp_text("%s%s%s", checked, clear, qt_verdict(10, 1, 20, "INCOMPLETE", "dot")), none, "refused 10 review");
    qt_case("CLEAR and BLOCKED at once", qp_text("%s%s%s", checked, clear, qt_verdict(10, 1, 30, "BLOCKED", "dot")), none, "refused 10 review");
    qt_case("INCOMPLETE by one and then CLEAR by another", qp_text("%s%s%s", checked, qt_verdict(10, 1, 40, "INCOMPLETE", "other"), clear), none, "admit 10 ordinary");
    // A BLOCKED stands until its own reviewer clears the pull request or somebody else has seen it resolved.
    char* const block = qt_verdict(10, 1, 50, "BLOCKED", "other");
    char* const before = qt_verdict(10, 2, 50, "BLOCKED", "other");
    qt_case("BLOCKED by one and then CLEAR by another", qp_text("%s%s%s", checked, block, clear), none, "refused 10 review");
    qt_case("with INCOMPLETE by the first one between", qp_text("%s%s%s%s", checked, block, qt_verdict(10, 1, 40, "INCOMPLETE", "other"), clear), none, "refused 10 review");
    qt_case("BLOCKED on the head before", qp_text("%s%s%s", checked, before, clear), none, "refused 10 review");
    qt_case("and INCOMPLETE by that reviewer on this one", qp_text("%s%s%s%s", checked, before, qt_verdict(10, 1, 40, "INCOMPLETE", "other"), clear), none, "refused 10 review");
    qt_case("cleared by the first one before it blocked", qp_text("%s%s%s%s", checked, qt_verdict(10, 1, 60, "CLEAR", "other"), block, clear), none, "refused 10 review");
    qt_case("BLOCKED and then CLEAR by the same", qp_text("%s%s%s", checked, qt_verdict(10, 1, 40, "BLOCKED", "dot"), clear), none, "admit 10 ordinary");
    qt_case("BLOCKED on the head before, and CLEAR by the same", qp_text("%s%s%s", checked, qt_verdict(10, 2, 50, "BLOCKED", "dot"), clear), none, "admit 10 ordinary");
    qt_case("cleared by the first one too", qp_text("%s%s%s%s", checked, before, qt_verdict(10, 1, 40, "CLEAR", "other"), clear), none, "admit 10 ordinary");
    qt_case("somebody has seen the finding resolved", qp_text("%s%s%sresolved\t10\tcomment-10-other-50\tdot\t%s\tc\n", checked, before, clear, qt_ago(20)), none, "admit 10 ordinary");
    qt_case("its author has", qp_text("%s%s%sresolved\t10\tcomment-10-other-50\tauthor-10\t%s\tc\n", checked, before, clear, qt_ago(20)), none, "refused 10 review");
    qt_case("before it was found", qp_text("%s%s%sresolved\t10\tcomment-10-other-50\tdot\t%s\tc\n", checked, before, clear, qt_ago(60)), none, "refused 10 review");
    qt_case("another finding was", qp_text("%s%s%sresolved\t10\tcomment-10-other-49\tdot\t%s\tc\n", checked, before, clear, qt_ago(20)), none, "refused 10 review");
    char* const qualified = qp_text("%s%s%s%s%s", start, green, clear, qt_merged(10, 1, "clean"), qt_untimed(10, 1));
    qt_case("a draft", qp_text("%spr\t10\t%s\t%s\tmain\tdraft\t-\ta\t0\n", qualified, head, qt_commit(0, 1)), none, "refused 10 state");
    qt_case("into another branch", qp_text("%spr\t10\t%s\t%s\tother\topen\t-\ta\t0\n", qualified, head, qt_commit(0, 1)), none, "refused 10 state");
    qt_case("a conflict with main", qp_text("%s%s%s", start, qt_ready(10, 1, 30), qt_merged(10, 1, "conflict")), none, "refused 10 main");
    qt_case("merged with an older main", qp_text("%s%s%s%s%smerge\t10\t%s\t%s\tclean\n", start, pr, green, clear, qt_untimed(10, 1), head, qt_commit(0, 9)), none, "refused 10 main");
}

#define BUSTER_QT_EIGHT(verdict) "sqlite3 " verdict ",shell within 1.0,lua33 within 1.0,musl1336 within 1.0,ctest220 within 1.0,raddbg within 1.0,radbin within 1.0,lnk within 1.0"

static void qt_comparisons(void)
{
    const char* const none = qt_record(NULL, 0);
    char* const bare = qp_text("%s%s%s%s%s", qt_observed(), qt_pr(10, 1), qt_ci(10, 1, 40, "success"), qt_verdict(10, 1, 30, "CLEAR", "dot"), qt_merged(10, 1, "clean"));
    char* const small = qt_join(bare, qt_needs(10, 1, "buster-cc", "buster-cc default"));
    const char* const heads = qt_heads(10, 1);
    const char* const cc = "buster-cc";
    qt_case("exactly 1% is within the gate", qt_join(small, qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 within 1.0100,shell within 0.9")), none, "admit 10 ordinary");
    qt_case("a ten-thousandth over it isn't", qt_join(small, qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 within 1.0101,shell within 1.0")), none, "refused 10 9700x");
    static const char* const verdicts[] = { "over", "undecided", "fault" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(verdicts); i += 1)
    {
        qt_case(qp_text("a report that says %s, whatever the ratio", verdicts[i]), qt_join(small, qt_compared(1, cc, heads, BUSTER_QT_WHOLE, qp_text("sqlite3 %s 1.0,shell within 1.0", verdicts[i]))), none, "refused 10 9700x");
    }
    char* const good = qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 within 1.0,shell within 1.0");
    // Both drivers with all eight corpora: nothing less stands for it.
    char* const large = qt_join(bare, qt_needs(10, 1, "buster-cc,buster-opt", "buster-cc full,buster-opt full,runtime same-objects"));
    char* const cc_all = qt_compared(2, cc, heads, BUSTER_QT_WHOLE, BUSTER_QT_EIGHT("within 1.0"));
    char* const opt_all = qt_compared(3, "buster-opt", heads, BUSTER_QT_WHOLE, BUSTER_QT_EIGHT("within 1.0"));
    qt_case("both drivers in full", qp_text("%s%s%s", large, cc_all, opt_all), none, "admit 10 ordinary");
    qt_case("without the optimizer's", qt_join(large, cc_all), none, "refused 10 9700x");
    qt_case("with two corpora for the compiler", qp_text("%s%s%s", large, good, opt_all), none, "refused 10 9700x");
    char* const three = qt_compared(4, cc, heads, BUSTER_QT_WHOLE, "sqlite3 within 1.0,shell within 1.0,lua33 within 1.0,musl1336 within 1.0");
    char* const four = qt_compared(5, cc, heads, BUSTER_QT_WHOLE, "ctest220 within 1.0,raddbg within 1.0,radbin within 1.0,lnk within 1.0");
    qt_case("put together from two halves", qp_text("%s%s%s%s", large, three, four, opt_all), none, "refused 10 9700x");
    qt_case("a profile for one of the two programs that change", qp_text("%schanged\t10\t%s\tbuster-cc,buster-opt\t-\tpaths\tx\nmeasure\t10\t%s\tbuster-cc\tfull\t-\nmeasure\t10\t%s\truntime\tsame-objects\tr\n%s%s", bare, qt_commit(10, 1), qt_commit(10, 1), qt_commit(10, 1), cc_all, opt_all), none, "refused 10 9700x");
    qt_case("a profile for one that doesn't change", qp_text("%s%s%s", bare, qt_needs(10, 1, "buster-cc", "buster-cc full,buster-opt full"), cc_all), none, "refused 10 9700x");
    qt_case("two profiles for one program", qp_text("%s%s%s", bare, qt_needs(10, 1, "buster-cc", "buster-cc full,buster-cc default"), cc_all), none, "refused 10 9700x");
    qt_case("a profile that nobody knows", qp_text("%s%s%s", bare, qt_needs(10, 1, "buster-cc", "buster-cc quick"), cc_all), none, "refused 10 9700x");
    qt_case("a program that nobody knows", qp_text("%schanged\t10\t%s\tbuster-new\t-\tpaths\tx\n", bare, qt_commit(10, 1)), none, "refused 10 9700x");
    qt_case("a narrow profile without its reason", qp_text("%schanged\t10\t%s\tbuster-cc\t-\tpaths\tx\nmeasure\t10\t%s\tbuster-cc\tdefault\t-\n%s", bare, qt_commit(10, 1), qt_commit(10, 1), good), none, "refused 10 9700x");
    qt_case("a larger comparison than the profile's", qt_join(small, cc_all), none, "admit 10 ordinary");
    qt_case("and what is over there counts", qt_join(small, qt_compared(2, cc, heads, BUSTER_QT_WHOLE, "sqlite3 within 1.0,shell within 1.0,lnk over 1.02")), none, "refused 10 9700x");
    qt_case("a corpus that nobody knows", qt_join(small, qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 within 1.0,shell within 1.0,sqlite4 within 1.0")), none, "refused 10 9700x");
    qt_case("a row of another program", qt_join(small, qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 within 1.0,shell within 1.0,headers within 1.0")), none, "refused 10 9700x");
    qt_case("said to change something and nothing", qp_text("%s%s%s", small, qt_untimed(10, 1), good), none, "refused 10 9700x");
    qt_case("said to change one program and two", qp_text("%s%schanged\t10\t%s\tbuster-cc,buster-opt\t-\tpaths\tsource\n", small, good, qt_commit(10, 1)), none, "refused 10 9700x");
    // One run with one manifest, whole.
    static const char* const parts[] = { "unfinished\t8\t4\t0/0", "void\t8\t4\t0/0", "finished\t7\t4\t0/0", "finished\t8\t2\t0/0", "finished\t8\t4\t1/2" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(parts); i += 1)
    {
        qt_case(qp_text("a comparison that is %s", parts[i]), qt_join(small, qt_compared(1, cc, heads, parts[i], "sqlite3 within 1.0,shell within 1.0")), none, "refused 10 9700x");
    }
    qt_case("one with its retests", qt_join(small, qt_compared(1, cc, heads, "finished\t8\t4\t2/2", "sqlite3 within 1.0,shell within 1.0")), none, "admit 10 ordinary");
    qt_case("a result too many", qp_text("%s%sresult\t%016x\tlua33\twithin\t1.0\n", small, good, 1), none, "refused 10 9700x");
    qt_case("a row with two results", qp_text("%s%sresult\t%016x\tshell\twithin\t1.001\n", small, good, 1), none, "refused 10 9700x");
    qt_case("a row without one", qp_text("%scomparison\t%016x\tbuster-cc\t%s\t" BUSTER_QT_WHOLE "\tsqlite3,shell\t%s\tr\nresult\t%016x\tshell\twithin\t1.0\n", small, 1, heads, qt_ago(5), 1), none, "refused 10 9700x");
    qt_case("a row with two results and one without", qp_text("%scomparison\t%016x\tbuster-cc\t%s\t" BUSTER_QT_WHOLE "\tsqlite3,shell\t%s\tr\nresult\t%016x\tshell\twithin\t1.0\nresult\t%016x\tshell\twithin\t1.001\n", small, 1, heads, qt_ago(5), 1, 1), none, "refused 10 9700x");
    qt_case("an unfinished one that is over already", qp_text("%s%s%s", small, good, qt_compared(2, cc, heads, "unfinished\t8\t4\t0/0", "sqlite3 over 1.02,shell undecided 1.0")), none, "refused 10 9700x");
    qt_case("an unfinished one beside a whole one", qp_text("%s%s%s", small, good, qt_compared(2, cc, heads, "unfinished\t8\t4\t0/0", "sqlite3 undecided 1.0,shell undecided 1.0")), none, "admit 10 ordinary");
    qt_case("a second sweep doesn't hide the first one", qp_text("%s%s%s", small, good, qt_compared(2, cc, heads, BUSTER_QT_WHOLE, "sqlite3 over 1.0101,shell within 1.0")), none, "refused 10 9700x");
    qt_case("one comparison for two heads", qp_text("%s%scomparison\t%016x\tbuster-cc\t%s\t" BUSTER_QT_WHOLE "\tsqlite3,shell\t%s\tr\n", small, good, 1, qt_heads(11, 1), qt_ago(5)), none, "refused 10 9700x");
    qt_case("another base", qt_join(small, qt_compared(1, cc, qp_text("%s\t%s", qt_commit(10, 1), qt_commit(0, 7)), BUSTER_QT_WHOLE, "sqlite3 within 1.0,shell within 1.0")), none, "refused 10 9700x");
    // The head has moved, and the two programs are byte for byte those that were timed. Or one of them isn't.
    const char* const hash = qp_text("%064x", 1);
    const char* const other = qp_text("%064x", 2);
    char* const old = qt_join(small, qt_compared(1, cc, qt_heads(10, 2), BUSTER_QT_WHOLE, "sqlite3 within 1.0,shell within 1.0"));
    const char* const same = qp_text("%ssame\t10\t%s", old, qt_commit(10, 1));
    qt_case("timed at the head before", old, none, "refused 10 9700x");
    qt_case("the same two programs", qp_text("%s\tbuster-cc\t%016x\t%s\t%s\t%s\t%s\n", same, 1, hash, other, hash, other), none, "admit 10 ordinary");
    qt_case("another program than the timed one", qp_text("%s\tbuster-cc\t%016x\t%s\t%s\t%s\t%s\n", same, 1, hash, other, hash, hash), none, "refused 10 9700x");
    qt_case("another base program", qp_text("%s\tbuster-cc\t%016x\t%s\t%s\t%s\t%s\n", same, 1, hash, other, other, other), none, "refused 10 9700x");
    qt_case("the same optimizer says nothing of the compiler", qp_text("%s\tbuster-opt\t%016x\t%s\t%s\t%s\t%s\n", same, 1, hash, hash, hash, hash), none, "refused 10 9700x");
    qt_case("nor does another comparison", qp_text("%s\tbuster-cc\t%016x\t%s\t%s\t%s\t%s\n", same, 2, hash, other, hash, other), none, "refused 10 9700x");
    // The owner's exception: one result of one comparison, as it is.
    char* const over = qt_join(small, qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 over 1.0130,shell within 1.0"));
    const QtDirective accepted[] = { { 4, "exception", "10", qp_text("%s,%016x,sqlite3,over,1.0130", qt_commit(10, 1), 1), 0 } };
    const char* const record = qt_record(accepted, 1);
    qt_case("a result that the owner has accepted", over, record, "admit 10 ordinary");
    qt_case("another ratio", qt_join(small, qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 over 1.0131,shell within 1.0")), record, "refused 10 9700x");
    qt_case("another verdict", qt_join(small, qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 undecided 1.0130,shell within 1.0")), record, "refused 10 9700x");
    qt_case("a fault", qt_join(small, qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 fault 1.0130,shell within 1.0")), record, "refused 10 9700x");
    qt_case("another row", qt_join(small, qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 over 1.0130,shell over 1.0130")), record, "refused 10 9700x");
    qt_case("a later comparison", qp_text("%s%s", over, qt_compared(2, cc, heads, BUSTER_QT_WHOLE, "sqlite3 over 1.0130,shell within 1.0")), record, "refused 10 9700x");
    qt_case("of the next head", qp_text("%s%s%s%s%s%s%s", qt_observed(), qt_pr(10, 2), qt_ci(10, 2, 40, "success"), qt_verdict(10, 2, 30, "CLEAR", "dot"), qt_merged(10, 2, "clean"), qt_needs(10, 2, "buster-cc", "buster-cc default"), qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 over 1.0130,shell within 1.0")), record, "refused 10 9700x");
    // The next head has byte for byte the same programs, so what was timed still counts. What the owner accepted was for the head before.
    char* const next = qp_text("%s%s%s%s%s%s%ssame\t10\t%s\tbuster-cc\t%016x\t%s\t%s\t%s\t%s\n", qt_observed(), qt_pr(10, 2), qt_ci(10, 2, 40, "success"), qt_verdict(10, 2, 30, "CLEAR", "dot"), qt_merged(10, 2, "clean"), qt_needs(10, 2, "buster-cc", "buster-cc default"), qt_compared(1, cc, heads, BUSTER_QT_WHOLE, "sqlite3 over 1.0130,shell within 1.0"), qt_commit(10, 2), 1, hash, other, hash, other);
    qt_case("of the next head, whose programs are the same", next, record, "refused 10 9700x");
    const QtDirective renewed[] = { accepted[0], { 3, "exception", "10", qp_text("%s,%016x,sqlite3,over,1.0130", qt_commit(10, 2), 1), 0 } };
    qt_case("which the owner has accepted as well", next, qt_record(renewed, 2), "admit 10 ordinary");
    qt_case("an unfinished comparison", qt_join(small, qt_compared(1, cc, heads, "unfinished\t8\t4\t0/1", "sqlite3 over 1.0130,shell within 1.0")), record, "refused 10 9700x");
    qt_case("no comparison", small, record, "refused 10 9700x");
    const QtDirective wrong_one[] = { { 4, "exception", "11", accepted[0].argument, 0 } };
    qt_case("another pull request's exception", over, qt_record(wrong_one, 1), "refused 10 9700x");
    const QtDirective taken_back[] = { accepted[0], { 3, "withdraw", "-", "1", 0 } };
    qt_case("a withdrawn one", over, qt_record(taken_back, 2), "refused 10 9700x");
    const QtDirective urgent[] = { { 4, "prioritize", "10", "-", 0 }, { 3, "resume", "10", "-", 0 } };
    qt_case("a priority and a resume are no exception", over, qt_record(urgent, 2), "refused 10 9700x");
    // The linker's noisy rows have 2% each, and together 1%. A row has the limit that the planner knows for it, and no other.
    char* full = qp_text("%s", "");
    char* links = qp_text("%s", "");
    char* rest = qp_text("%s", qp_named("buster-ld", "full")->rows);
    while (rest != NULL)
    {
        const char* const row = strsep(&rest, ",");
        const char* const one = qp_text("%s%s within %s", full[0] != 0 ? "," : "", row, qp_is_noisy("buster-ld", row) ? "1.0200" : "1.0100");
        links = qp_listed(BUSTER_QP_LINKS, row) ? qp_text("%s%s%s within 1.0100", links, links[0] != 0 ? "," : "", row) : links;
        full = qt_join(full, one);
    }
    const char* const ld = "finished\t4\t2\t0/0";
    char* const linker = qt_join(bare, qt_needs(10, 1, "buster-ld", "buster-ld full"));
    char* const no_relinks = qt_join(bare, qt_needs(10, 1, "buster-ld", "buster-ld links"));
    qt_case("the linker's rows at their limits", qt_join(linker, qt_compared(1, "buster-ld", heads, ld, full)), none, "admit 10 ordinary");
    qt_case("its links alone, for one that needs no more", qt_join(no_relinks, qt_compared(1, "buster-ld", heads, ld, links)), none, "admit 10 ordinary");
    // Without the mean of all 18 a noisy row has the limit of any other.
    char* const loose = qp_text("%s", links);
    memcpy(strstr(loose, "synth_o-default within ") + strlen("synth_o-default within "), "1.0101", 6u);
    qt_case("a noisy link without the mean, over 1%", qt_join(no_relinks, qt_compared(1, "buster-ld", heads, ld, loose)), none, "refused 10 9700x");
    qt_case("its links alone, for one that needs all", qt_join(linker, qt_compared(1, "buster-ld", heads, ld, links)), none, "refused 10 9700x");
    char* const mean = strstr(full, ",together");
    qt_case("no mean of the noisy rows", qt_join(linker, qt_compared(1, "buster-ld", heads, ld, qp_text("%.*s", (int)(mean - full), full))), none, "refused 10 9700x");
    qt_case("their mean over 1%", qt_join(linker, qt_compared(1, "buster-ld", heads, ld, qp_text("%.*s,together within 1.0101", (int)(mean - full), full))), none, "refused 10 9700x");
    // Twenty links and a mean, without the twelve relinks that it has to be of: no row has 2% by it, and it is no evidence.
    qt_case("a mean without all of its rows", qt_join(no_relinks, qt_compared(1, "buster-ld", heads, ld, qp_text("%s,together within 1.0", links))), none, "refused 10 9700x");
    qt_case("which gives no noisy row its 2%", qt_join(no_relinks, qt_compared(1, "buster-ld", heads, ld, qp_text("%s,together within 1.0", loose))), none, "refused 10 9700x");
    qt_case("nor does one beside a comparison of the links", qp_text("%s%s%s", no_relinks, qt_compared(1, "buster-ld", heads, ld, links), qt_compared(2, "buster-ld", heads, ld, qp_text("%s,together within 1.0", loose))), none, "refused 10 9700x");
    char* const fewer = qp_text("%s", full);
    char* const relink = strstr(fewer, ",letter-synth_o within 1.0200");
    memmove(relink, relink + strlen(",letter-synth_o within 1.0200"), strlen(relink + strlen(",letter-synth_o within 1.0200")) + 1u);
    qt_case("all rows but one that the mean is of", qt_join(linker, qt_compared(1, "buster-ld", heads, ld, fewer)), none, "refused 10 9700x");
    qt_case("a row that the linker doesn't have", qt_join(linker, qt_compared(1, "buster-ld", heads, ld, qp_text("%s,sqlite3 within 1.0", full))), none, "refused 10 9700x");
    qt_case("a sweep's placements", qt_join(linker, qt_compared(1, "buster-ld", heads, BUSTER_QT_WHOLE, full)), none, "refused 10 9700x");
    for (uint32_t i = 0; i < 2u; i += 1)
    {
        const char* const row = i == 0u ? "letter-synth_o within 1.0200" : "hello_pie-one within 1.0100";
        char* const worse = qp_text("%s", full);
        memcpy(strstr(worse, row) + strlen(row) - 6u, i == 0u ? "1.0201" : "1.0101", 6u);
        qt_case(qp_text("a ten-thousandth more than %s", row), qt_join(linker, qt_compared(1, "buster-ld", heads, ld, worse)), none, "refused 10 9700x");
    }
}

static void qt_stacks(void)
{
    static const uint32_t all[] = { 10, 11, 12, 13 };
    const char* const none = qt_record(NULL, 0);
    char* const start = qt_join(qt_observed(), qt_apart(all, BUSTER_QP_COUNT(all)));
    char* const two = qp_text("%s%s", qt_ready(10, 1, 30), qt_ready(11, 1, 60));
    // A pull request that is more urgent and doesn't qualify keeps nobody.
    char* const red = qp_text("%s%s%s%s%stask\t12\tbreakage\trun\t100\n", qt_pr(12, 1), qt_ci(12, 1, 9, "failure"), qt_verdict(12, 1, 9, "CLEAR", "dot"), qt_merged(12, 1, "clean"), qt_untimed(12, 1));
    const QtDirective urgent[] = { { 5, "prioritize", "12", "-", 0 } };
    qt_case("an urgent one that doesn't qualify", qp_text("%s%s%s", start, two, red), none, "admit 11 ordinary; admit 10 ordinary; refused 12 ci");
    qt_case("also with the owner's priority", qp_text("%s%s%s", start, two, red), qt_record(urgent, 1), "admit 11 ordinary; admit 10 ordinary; refused 12 ci");
    char* const clash = qt_pair(10, 1, 11, 1, "conflict");
    qt_case("two that conflict go one after the other", qp_text("%s%s%s", start, two, clash), none, "admit 11 ordinary; wait 10 conflict");
    qt_case("the more urgent of them first", qp_text("%s%s%s%s", start, two, clash, "task\t10\tcorrectness\treview\tc\n"), none, "admit 10 first; wait 11 conflict");
    qt_case("two whose merge nobody has tried", qp_text("%s%s", qt_observed(), two), none, "admit 11 ordinary; wait 10 unmerged");
    qt_case("their merge with an older head doesn't count", qp_text("%s%s%s", qt_observed(), two, qt_pair(10, 2, 11, 1, "clean")), none, "admit 11 ordinary; wait 10 unmerged");
    qt_case("two that do the same", qp_text("%s%s%s", start, two, "alternative\t11\t10\treview\n"), none, "admit 11 ordinary; wait 10 alternative");
    qt_case("an author's word for that holds back its own", qp_text("%s%s%s", start, two, "alternative\t10\t11\tauthor\n"), none, "admit 11 ordinary; wait 10 alternative");
    qt_case("and not the other one", qp_text("%s%s%s", start, two, "alternative\t11\t10\tauthor\n"), none, "admit 11 ordinary; admit 10 ordinary");
    qt_case("the other one has landed", qp_text("%s%s%s%s", start, qt_ready(10, 1, 30), qt_landed(11, 1, 50), "alternative\t11\t10\tissue\n"), none, "wait 10 alternative");
    qt_case("which its author alone says", qp_text("%s%s%s%s", start, qt_ready(10, 1, 30), qt_landed(11, 1, 50), "alternative\t11\t10\tauthor\n"), none, "admit 10 ordinary");
    // The queue's entries come first, whoever wants in.
    char* const queue = qp_text("%s%s", qt_pr(12, 1), qt_queued(1, 12, 1, "running"));
    qt_case("a conflict with the queue", qp_text("%s%s%s%s", start, two, queue, qt_pair(11, 1, 12, 1, "conflict")), none, "keep 12 healthy; admit 10 ordinary; wait 11 conflict");
    // #11 waits for the queue. #10 conflicts with #11 alone, and would make it start over.
    qt_case("a conflict with a better one that waits", qp_text("%s%s%s%s%s", start, two, queue, clash, qt_pair(11, 1, 12, 1, "conflict")), none, "keep 12 healthy; wait 10 conflict; wait 11 conflict");
    // A stack: its lower half has to land first, and the upper half to have it.
    char* const stack = "depends\t10\t11\tstack\n";
    qt_case("a stack", qp_text("%s%s%s", start, two, stack), none, "admit 11 ordinary; wait 10 after");
    char* const upper = qp_text("%s%s%s%s", start, qt_ready(10, 1, 30), stack, qt_landed(11, 1, 50));
    qt_case("its lower half has landed, and the head isn't known to have it", upper, none, "wait 10 after");
    qt_case("the head has an older head of it", qp_text("%scontains\t10\t%s\t%s\n", upper, qt_commit(10, 1), qt_commit(11, 2)), none, "wait 10 after");
    qt_case("the head has what landed", qp_text("%scontains\t10\t%s\t%s\n", upper, qt_commit(10, 1), qt_commit(11, 1)), none, "admit 10 ordinary");
    qt_case("an older head had it", qp_text("%scontains\t10\t%s\t%s\n", upper, qt_commit(10, 2), qt_commit(11, 1)), none, "wait 10 after");
    char* const closed = qp_text("pr\t11\t%s\t%s\tmain\tclosed\t-\ta\t0\n", qt_commit(11, 1), qt_commit(0, 1));
    qt_case("its lower half was closed", qp_text("%s%s%s%s", start, qt_ready(10, 1, 30), stack, closed), none, "wait 10 after; refused 11 state; refused 11 ci; refused 11 ci; refused 11 review; refused 11 9700x; refused 11 main");
    const QtDirective after[] = { { 9, "after", "10", "11", 0 } };
    qt_case("the owner's order of two", qp_text("%s%s", start, two), qt_record(after, 1), "admit 11 ordinary; wait 10 after");
    qt_case("both have to be integrated then, too", qp_text("%s%s%s", start, qt_ready(10, 1, 30), qt_landed(11, 1, 50)), qt_record(after, 1), "wait 10 after");
    const QtDirective no_more[] = { { 9, "after", "10", "11", 0 }, { 8, "withdraw", "-", "1", 0 } };
    qt_case("until the owner withdraws it", qp_text("%s%s", start, two), qt_record(no_more, 2), "admit 11 ordinary; admit 10 ordinary");
    // A change of the restructuring's map: its evidence is for one main and one tree, so its candidate starts from exactly that main.
    char* const moved = qp_text("pr\t10\t%s\t%s\tmain\topen\tmap\ta\t0\n%s%s%s%s%s", qt_commit(10, 1), qt_commit(0, 1), qt_ci(10, 1, 70, "success"), qt_verdict(10, 1, 70, "CLEAR", "dot"), qt_merged(10, 1, "clean"), qt_needs(10, 1, "builds", "builds full"), qt_builds(1, qt_heads(10, 1), BUSTER_QT_BUILT, "", ""));
    char* const shown = qp_text("%smeasured\t10\t%s\t%s\t%s\t%s\n", moved, qt_commit(10, 1), qt_commit(0, 1), qt_commit(9, 9), qt_commit(9, 9));
    // The two lines say for which main and tree it was measured, not that its builds are as fast.
    char* const unsaid = qp_text("pr\t10\t%s\t%s\tmain\topen\tmap\ta\t0\n%s%s%s%smeasured\t10\t%s\t%s\t%s\t%s\n", qt_commit(10, 1), qt_commit(0, 1), qt_ci(10, 1, 70, "success"), qt_verdict(10, 1, 70, "CLEAR", "dot"), qt_merged(10, 1, "clean"), qt_untimed(10, 1), qt_commit(10, 1), qt_commit(0, 1), qt_commit(9, 9), qt_commit(9, 9));
    qt_case("a measured base without the build times", qt_join(start, unsaid), none, "refused 10 9700x");
    char* const slow = qp_text("%s", shown);
    memcpy(strstr(slow, "arena-cpu\twithin\t1.0040") + strlen("arena-cpu\twithin\t"), "1.0140", 6u);
    qt_case("a measured base and a slower build", qt_join(start, slow), none, "refused 10 9700x");
    qt_case("no measured base", qt_join(start, moved), none, "refused 10 measured-base");
    qt_case("a measured base, alone", qt_join(start, shown), none, "admit 10 ordinary");
    qt_case("another base", qp_text("%s%smeasured\t10\t%s\t%s\t%s\t%s\n", start, moved, qt_commit(10, 1), qt_commit(0, 2), qt_commit(9, 9), qt_commit(9, 9)), none, "refused 10 measured-base");
    qt_case("another tree", qp_text("%s%smeasured\t10\t%s\t%s\t%s\t%s\n", start, moved, qt_commit(10, 1), qt_commit(0, 1), qt_commit(9, 9), qt_commit(9, 8)), none, "refused 10 measured-base");
    qt_case("others behind it", qp_text("%s%s%s", start, shown, qt_ready(11, 1, 3)), none, "admit 10 ordinary; admit 11 ordinary");
    qt_case("one before it", qp_text("%s%s%s", start, shown, qt_ready(11, 1, 90)), none, "admit 11 ordinary; wait 10 measured-base");
    qt_case("a queue before it", qp_text("%s%s%s", start, shown, queue), none, "keep 12 healthy; wait 10 measured-base");
    const QtDirective drain[] = { { 9, "drain", "10", "-", 0 } };
    qt_case("the queue is drained for it", qp_text("%s%s%s%s", start, shown, queue, qt_ready(11, 1, 90)), qt_record(drain, 1), "keep 12 healthy; wait 10 measured-base; wait 10 drain; wait 11 drain");
    qt_case("and empty", qp_text("%s%s%s", start, shown, qt_ready(11, 1, 90)), qt_record(drain, 1), "admit 10 owner; wait 11 drain");
    qt_case("it's in, so the others follow", qp_text("%s%s%s%s", start, qt_pr(10, 1), qt_queued(1, 10, 1, "running"), qt_ready(11, 1, 90)), qt_record(drain, 1), "keep 10 healthy; admit 11 ordinary");
    const QtDirective all_out[] = { { 9, "drain", "-", "-", 0 } };
    qt_case("a drain for nobody", qp_text("%s%s%s", start, two, queue), qt_record(all_out, 1), "keep 12 healthy; wait 10 drain; wait 11 drain");
}

static void qt_holds(void)
{
    static const uint32_t all[] = { 10, 11 };
    char* const start = qt_join(qt_observed(), qt_apart(all, BUSTER_QP_COUNT(all)));
    char* const first = qp_text("%s%s", start, qt_ready(10, 1, 30));
    char* const second = qp_text("%s%s", start, qt_ready(10, 2, 30));
    const QtDirective hold[] = { { 90, "hold", "10", "all", 0 } };
    qt_case("a hold", first, qt_record(hold, 1), "held 10 hold");
    qt_case("it stays for the next head", second, qt_record(hold, 1), "held 10 hold");
    const QtDirective both[] = { { 90, "hold", "10", "all", 0 }, { 80, "prioritize", "10", "-", 0 } };
    qt_case("a priority doesn't lift it", first, qt_record(both, 2), "held 10 hold");
    const QtDirective resumed[] = { { 90, "hold", "10", "all", 0 }, { 5, "resume", "10", "-", 0 } };
    qt_case("resumed", first, qt_record(resumed, 2), "admit 10 ordinary");
    qt_case("which qualifies nothing", qt_join(start, qt_pr(10, 1)), qt_record(resumed, 2), "refused 10 ci; refused 10 ci; refused 10 review; refused 10 9700x; refused 10 main");
    const QtDirective again[] = { { 90, "hold", "10", "all", 0 }, { 50, "resume", "10", "-", 0 }, { 5, "hold", "10", "all", 0 } };
    qt_case("held once more", first, qt_record(again, 3), "held 10 hold");
    const QtDirective other[] = { { 90, "hold", "10", "all", 0 }, { 5, "resume", "11", "-", 0 } };
    qt_case("another one's resume", first, qt_record(other, 2), "held 10 hold");
    const QtDirective one_head[] = { { 90, "hold", "10", qt_commit(10, 1), 0 } };
    qt_case("a hold of one head", first, qt_record(one_head, 1), "held 10 hold");
    qt_case("ends with that head", second, qt_record(one_head, 1), "admit 10 ordinary");
    const QtDirective until[] = { { 90, "hold", "10", qt_commit(10, 1), 1 } };
    qt_case("or when it expires", first, qt_record(until, 1), "admit 10 ordinary");
    const QtDirective priority[] = { { 90, "prioritize", "11", "-", 0 } };
    const char* const pair = qp_text("%s%s", first, qt_ready(11, 1, 10));
    qt_case("a priority is for one admission", pair, qt_record(priority, 1), "admit 11 owner; admit 10 ordinary");
    qt_case("and used once it was in the queue", qp_text("%s%s", pair, qt_removed(11, qt_commit(11, 2), "CI_FAILURE", 40, 1)), qt_record(priority, 1), "admit 10 ordinary; admit 11 ordinary");
    const QtDirective expired[] = { { 90, "prioritize", "11", "-", 5 } };
    qt_case("or expired", pair, qt_record(expired, 1), "admit 10 ordinary; admit 11 ordinary");
    char* const inside = qp_text("%s%s%s%s", start, qt_pr(10, 1), qt_queued(1, 10, 1, "running"), qt_ready(11, 1, 10));
    qt_case("a hold on an entry of the queue takes nothing out", inside, qt_record(hold, 1), "keep 10 held; admit 11 ordinary");
}

static void qt_exits(void)
{
    static const uint32_t all[] = { 10, 11 };
    const char* const none = qt_record(NULL, 0);
    char* const start = qt_join(qt_observed(), qt_apart(all, BUSTER_QP_COUNT(all)));
    char* const ready = qp_text("%s%s", start, qt_ready(10, 1, 90));
    char* const failed = qt_join(ready, qt_removed(10, qt_commit(10, 1), "CI_FAILURE", 40, 1));
    qt_case("a failed candidate", failed, none, "refused 10 candidate");
    const QtDirective urgent[] = { { 5, "prioritize", "10", "-", 0 }, { 4, "resume", "10", "-", 0 } };
    qt_case("neither a priority nor a resume says why it failed", failed, qt_record(urgent, 2), "refused 10 candidate");
    char* const shown = qt_diagnosed(10, 1, 1, 501, "transient", "checkout", 20);
    qt_case("a transient failure that somebody has confirmed", qt_join(failed, shown), none, "admit 10 ordinary");
    qt_case("a diagnosis from before the failure", qt_join(failed, qt_diagnosed(10, 1, 1, 501, "transient", "checkout", 50)), none, "refused 10 candidate");
    qt_case("one of another head", qt_join(failed, qt_diagnosed(10, 2, 1, 501, "transient", "checkout", 20)), none, "refused 10 candidate");
    qt_case("one of another run", qt_join(failed, qt_diagnosed(10, 1, 1, 777, "elsewhere", "pr-9", 20)), none, "refused 10 candidate");
    qt_case("one of another event", qt_join(failed, qt_diagnosed(10, 1, 2, 501, "elsewhere", "pr-9", 20)), none, "refused 10 candidate");
    char* const twice = qt_join(failed, qt_removed(10, qt_commit(10, 1), "CI_TIMEOUT", 10, 2));
    char* const second = qt_diagnosed(10, 1, 2, 502, "transient", "checkout", 5);
    qt_case("it fails again, and only the first time is explained", qt_join(twice, shown), none, "refused 10 candidate");
    qt_case("only the second time is", qt_join(twice, second), none, "refused 10 candidate");
    qt_case("the same transient cause twice is a loop", qp_text("%s%s%s", twice, shown, second), none, "refused 10 candidate; refused 10 candidate");
    qt_case("two causes", qp_text("%s%s%s", twice, shown, qt_diagnosed(10, 1, 2, 502, "transient", "runner", 5)), none, "admit 10 ordinary");
    qt_case("the entry before it was at fault", qp_text("%s%s%s", twice, shown, qt_diagnosed(10, 1, 2, 502, "elsewhere", "pr-9", 5)), none, "admit 10 ordinary");
    qt_case("an older head's failure", qt_join(ready, qt_removed(10, qt_commit(10, 2), "CI_FAILURE", 40, 1)), none, "admit 10 ordinary");
    qt_case("a failure of nobody knows which head", qt_join(ready, qt_removed(10, "-", "CI_FAILURE", 40, 1)), none, "refused 10 candidate");
    char* const unknown = qp_text("%sremoved\t10\t%s\tCI_FAILURE\ta\t%s\tevent-10-1\t-\t-\n", ready, qt_commit(10, 1), qt_ago(40));
    qt_case("a failure whose run isn't known", qt_join(unknown, qt_diagnosed(10, 1, 1, 501, "transient", "checkout", 20)), none, "refused 10 candidate");
    // GitHub's own count of the exits, against those that are here.
    char* const counted = qp_text("%s%s%s%s%spr\t10\t%s\t%s\tmain\topen\t-\ta\t1\n", start, qt_ci(10, 1, 93, "success"), qt_verdict(10, 1, 90, "CLEAR", "dot"), qt_untimed(10, 1), qt_merged(10, 1, "clean"), qt_commit(10, 1), qt_commit(0, 1));
    qt_case("an exit that the facts don't have", counted, none, "refused 10 candidate");
    qt_case("they have it", qt_join(counted, qt_removed(10, qt_commit(10, 2), "MANUAL", 40, 1)), none, "admit 10 ordinary");
    qt_case("one event that is told in two ways", qp_text("%s%s%s", ready, qt_removed(10, qt_commit(10, 1), "CI_FAILURE", 40, 1), qt_removed(10, qt_commit(10, 1), "MANUAL", 40, 1)), none, "void");
    char* const taken = qt_join(ready, qt_removed(10, qt_commit(10, 1), "MANUAL", 40, 1));
    qt_case("taken out on purpose", taken, none, "held 10 taken-out");
    qt_case("a priority doesn't put it back", taken, qt_record(urgent, 1), "held 10 taken-out");
    qt_case("the owner's resume does", taken, qt_record(urgent, 2), "admit 10 owner");
    const QtDirective before[] = { { 50, "resume", "10", "-", 0 } };
    qt_case("not one from before", taken, qt_record(before, 1), "held 10 taken-out");
    qt_case("a new head after that", qt_join(ready, qt_removed(10, qt_commit(10, 2), "MANUAL", 40, 1)), none, "admit 10 ordinary");
    static const char* const unexplained[] = { "QUEUE_CLEARED", "ROLL_BACK", "BRANCH_PROTECTIONS", "GIT_TREE_INVALID", "INVALID_MERGE_COMMIT", "UNKNOWN_REMOVAL_REASON" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(unexplained); i += 1)
    {
        qt_case(unexplained[i], qt_join(ready, qt_removed(10, qt_commit(10, 1), unexplained[i], 40, 1)), none, "held 10 taken-out");
    }
    qt_case("a conflict in the queue, and it merges now", qt_join(ready, qt_removed(10, qt_commit(10, 1), "MERGE_CONFLICT", 40, 1)), none, "admit 10 ordinary");
    qt_case("it has landed, and the pull request reads open", qt_join(ready, qt_removed(10, qt_commit(10, 1), "MERGE", 40, 1)), none, "refused 10 landed");
    qt_case("one event delivered twice", qp_text("%s%s%s", failed, qt_removed(10, qt_commit(10, 1), "CI_FAILURE", 40, 1), shown), none, "admit 10 ordinary");
    // The states of the queue's own entries. None of them asks for anything to be done to it.
    char* const queue = qp_text("%s%s%s%s", qt_queued(1, 20, 1, "passed"), qt_queued(2, 21, 1, "failed"), qt_queued(3, 22, 1, "waiting"), qt_queued(4, 23, 1, "running"));
    qt_case("the queue keeps its order and its entries", qp_text("%s%s%s", qt_observed(), queue, qt_pr(22, 2)), none, "keep 20 healthy; keep 21 failed; keep 22 superseded; keep 23 healthy");
}

static void qt_places(void)
{
    const char* const none = qt_record(NULL, 0);
    static const uint32_t all[] = { 10, 11, 20, 21, 22, 23, 24, 25, 26, 27 };
    char* facts = qt_join(qt_observed(), qt_apart(all, BUSTER_QP_COUNT(all)));
    char* kept = qp_text("%s", "");
    for (uint32_t i = 0; i < BUSTER_QP_BUILDS; i += 1)
    {
        if (i == BUSTER_QP_BUILDS - 1u)
        {
            qt_case("one place is left, and the more urgent one gets it", qp_text("%s%s%s%s", facts, qt_ready(10, 1, 60), qt_ready(11, 1, 30), "task\t11\tcorrectness\trun\t1\n"), none, qp_text("%s; admit 11 first; wait 10 place", kept));
        }
        facts = qt_join(facts, qt_queued(i + 1u, 20u + i, 1, "running"));
        kept = qp_text("%s%skeep %u healthy", kept, i != 0u ? "; " : "", 20u + i);
    }
    const QtDirective urgent[] = { { 5, "prioritize", "11", "-", 0 } };
    const char* const full = qp_text("%s%s%s", facts, qt_ready(10, 1, 60), qt_ready(11, 1, 30));
    qt_case("a full queue", full, none, qp_text("%s; wait 10 place; wait 11 place", kept));
    qt_case("the owner's priority is no jump", full, qt_record(urgent, 1), qp_text("%s; wait 10 place; wait 11 place", kept));
    QpStatus status = QP_USAGE;
    const char* const output = qt_run(full, qt_record(urgent, 1), &status);
    qt_check(strstr(output, "number 1 of those that qualify") != NULL && strstr(output, "note\t11\ta jump isn't planned: it would throw away every build of the queue (8)") != NULL, "what a jump would cost", output);
}

// Facts that lack one line, wherever it stood, or were cut after any of them.
static void qt_incomplete(void)
{
    const char* const none = qt_record(NULL, 0);
    const char* const facts = qt_ended(qp_text("%s%s%s", qt_observed(), qt_timed(10, 1, 30, "1.0", "1.0"), qt_removed(10, qt_commit(10, 1), "CI_FAILURE", 5, 1)));
    qt_case("facts with their end", facts, none, "refused 10 candidate");
    for (const char* at = facts; *at != 0; at = strchr(at, '\n') + 1)
    {
        const char* const next = strchr(at, '\n') + 1;
        qt_case(qp_text("without %.40s", at), qp_text("%.*s%s%s", (int)(at - facts), facts, next, *next != 0 ? "" : "end\t99\n"), none, "void");
        // Up to here, with an end that is too high as the whole's was.
        qt_case(qp_text("cut before %.40s", at), qp_text("%.*send\t99\n", (int)(at - facts), facts), none, "void");
    }
    qt_case("two ends", qt_join(facts, "end\t1\n"), none, "void");
}

// What can't be relied on gives no plan at all.
static void qt_voids(void)
{
    const char* const none = qt_record(NULL, 0);
    char* const start = qt_observed();
    char* const ready = qt_join(start, qt_ready(10, 1, 30));
    qt_case("no facts", "", none, "void");
    qt_case("nothing observed", qt_ready(10, 1, 30), none, "void");
    qt_case("two observations", qp_text("%sobserved\t1\t%s\t" BUSTER_QP_REPOSITORY "\t%s\tcomplete\n", ready, qt_ago(2), qt_commit(0, 1)), none, "void");
    qt_case("cut short", qp_text("%.*s", (int)strlen(ready) - 1, ready), none, "void");
    qt_case("an old observation", qp_text("%sobserved\t1\t%s\t" BUSTER_QP_REPOSITORY "\t%s\tcomplete\n", qt_ready(10, 1, 30), qt_ago(16), qt_commit(0, 1)), none, "void");
    qt_case("a partial one", qp_text("%sobserved\t1\t%s\t" BUSTER_QP_REPOSITORY "\t%s\tpartial\n", qt_ready(10, 1, 30), qt_ago(1), qt_commit(0, 1)), none, "void");
    qt_case("another repository", qp_text("%sobserved\t1\t%s\tbuster14a/other\t%s\tcomplete\n", qt_ready(10, 1, 30), qt_ago(1), qt_commit(0, 1)), none, "void");
    // Directives in what was read from GitHub, whoever wrote them there.
    static const char* const directives[] = { "prioritize\t10\n", "hold\t10\n", "resume\t10\n", "after\t10\t11\n", "exception\t10\n", "task\t10\tpriority\tauthor\tnow\n", "label\t10\thotfix\n", "jump\t10\n" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(directives); i += 1)
    {
        qt_case("a directive among the facts", qt_join(ready, directives[i]), none, "void");
    }
    static const char* const wrong[] = { "task\t10\tbreakage\t5.1\tx\n", "removed\t10\t@sha\tMANUAL\ta\t2026-12-29T10:00:00Z\te\t-\t-\n", "removed\t10\t-\tMANUAL\ta\t2026-12-29T10:00:00Z\te\t-\t@run\n", "depends\t10\t11\t5.1\n", "pr\t010\t", "contains\t10\tabc\tdef\n", "depends\t10\t11\n", "depends\t10\t11\tstack\tmore\n", "depends\t10\t0\tstack\n", "landed\t11\t0123456789012345678901234567890123456789\t2026-13-01T00:00:00Z\n", "landed\t11\t0123456789012345678901234567890123456789\t2026-12-30T00:00:00Z\n" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(wrong); i += 1)
    {
        qt_case(qp_text("not a fact: %.30s", wrong[i]), qt_join(ready, wrong[i][strlen(wrong[i]) - 1u] == '\n' ? wrong[i] : qp_text("%s\n", wrong[i])), none, "void");
    }
    qt_case("two heads", qp_text("%s%s", ready, qt_pr(10, 2)), none, "void");
    qt_case("a gap in the queue", qp_text("%s%s%s", ready, qt_queued(1, 20, 1, "running"), qt_queued(3, 21, 1, "running")), none, "void");
    qt_case("one place twice", qp_text("%s%s%s", ready, qt_queued(1, 20, 1, "running"), qt_queued(1, 21, 1, "running")), none, "void");
    qt_case("in the queue twice", qp_text("%s%s%s", ready, qt_queued(1, 10, 1, "running"), qt_queued(2, 10, 1, "waiting")), none, "void");
    qt_case("in the queue, and it has left since", qp_text("%s%s%s", ready, qt_queued(1, 10, 1, "running"), qt_removed(10, qt_commit(10, 1), "MANUAL", 10, 1)), none, "void");
    qt_case("in the queue again after it had left", qp_text("%s%s%s", ready, qt_queued(1, 10, 1, "running"), qt_removed(10, qt_commit(10, 1), "MANUAL", 30, 1)), none, "keep 10 healthy");
    qt_case("in the queue, and landed", qp_text("%s%s%s", start, qt_queued(1, 10, 1, "running"), qt_landed(10, 1, 5)), none, "void");
    qt_case("landed and open", qp_text("%slanded\t10\t%s\t%s\n", ready, qt_commit(10, 1), qt_ago(5)), none, "void");
}

static void qt_records(void)
{
    char* const ready = qt_join(qt_observed(), qt_ready(10, 1, 30));
    const char* const head = "queue-record\t1\t" BUSTER_QP_REPOSITORY "\t" BUSTER_QP_OWNER "\n";
    static const struct
    {
        const char* what;
        const char* id;
        int64_t minutes;
        const char* author;
        const char* source;
        const char* rest; // action, pull request, argument, expiry, reason
    } wrong[] = {
        { "another author", "1", 5, "somebody", "operator:s", "hold\t10\tall\t-\tr" },
        { "a comment", "1", 5, BUSTER_QP_OWNER, "https://github.com/buster14a/buster/pull/10#issuecomment-1", "hold\t10\tall\t-\tr" },
        { "a label", "1", 5, BUSTER_QP_OWNER, "label", "prioritize\t10\t-\t-\tr" },
        { "a pull request's text", "1", 5, BUSTER_QP_OWNER, "pr:10", "prioritize\t10\t-\t-\tr" },
        { "an operator without a session", "1", 5, BUSTER_QP_OWNER, "operator:", "prioritize\t10\t-\t-\tr" },
        { "a number that isn't next", "2", 5, BUSTER_QP_OWNER, "operator:s", "hold\t10\tall\t-\tr" },
        { "a time to come", "1", -5, BUSTER_QP_OWNER, "operator:s", "hold\t10\tall\t-\tr" },
        { "an action that isn't known", "1", 5, BUSTER_QP_OWNER, "operator:s", "jump\t10\t-\t-\tr" },
        { "a merge", "1", 5, BUSTER_QP_OWNER, "operator:s", "merge\t10\t-\t-\tr" },
        { "a hold of nobody", "1", 5, BUSTER_QP_OWNER, "operator:s", "hold\t-\tall\t-\tr" },
        { "a hold of a part of a head", "1", 5, BUSTER_QP_OWNER, "operator:s", "hold\t10\tabc\t-\tr" },
        { "a hold of every head that expires", "1", 5, BUSTER_QP_OWNER, "operator:s", "hold\t10\tall\t2026-12-30T00:00:00Z\tr" },
        { "an exception for every comparison", "1", 5, BUSTER_QP_OWNER, "operator:s", "exception\t10\t0123456789012345678901234567890123456789,all,shell,over,1.02\t-\tr" },
        { "an exception for a whole comparison", "1", 5, BUSTER_QP_OWNER, "operator:s", "exception\t10\t0123456789012345678901234567890123456789,0123456789abcdef\t-\tr" },
        { "an exception for a row without its result", "1", 5, BUSTER_QP_OWNER, "operator:s", "exception\t10\t0123456789012345678901234567890123456789,0123456789abcdef,shell\t-\tr" },
        { "an exception for a fault", "1", 5, BUSTER_QP_OWNER, "operator:s", "exception\t10\t0123456789012345678901234567890123456789,0123456789abcdef,shell,fault,1.02\t-\tr" },
        { "an exception for any head", "1", 5, BUSTER_QP_OWNER, "operator:s", "exception\t10\tall,0123456789abcdef,shell,over,1.02\t-\tr" },
        { "an exception without its head", "1", 5, BUSTER_QP_OWNER, "operator:s", "exception\t10\t0123456789abcdef,shell,over,1.02\t-\tr" },
        { "an exception that expires", "1", 5, BUSTER_QP_OWNER, "operator:s", "exception\t10\t0123456789012345678901234567890123456789,0123456789abcdef,shell,over,1.02\t2026-12-30T00:00:00Z\tr" },
        { "after itself", "1", 5, BUSTER_QP_OWNER, "operator:s", "after\t10\t10\t-\tr" },
        { "no reason", "1", 5, BUSTER_QP_OWNER, "operator:s", "hold\t10\tall\t-\t" },
        { "one field too many", "1", 5, BUSTER_QP_OWNER, "operator:s", "hold\t10\tall\t-\tr\tmore" },
        { "a withdrawal of nothing", "1", 5, BUSTER_QP_OWNER, "operator:s", "withdraw\t-\t1\t-\tr" },
    };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(wrong); i += 1)
    {
        const char* const record = qp_text("%s%s\t%s\t%s\t%s\t%s\nend\t1\n", head, wrong[i].id, qt_ago(wrong[i].minutes), wrong[i].author, wrong[i].source, wrong[i].rest);
        qt_case(qp_text("a record with %s", wrong[i].what), ready, record, "void");
    }
    const QtDirective hold[] = { { 9, "hold", "10", "all", 0 }, { 8, "withdraw", "-", "1", 0 } };
    qt_case("a hold can't be withdrawn by its number", ready, qt_record(hold, 2), "void");
    const QtDirective backwards[] = { { 8, "hold", "10", "all", 0 }, { 9, "resume", "10", "-", 0 } };
    qt_case("directives that go back in time", ready, qt_record(backwards, 2), "void");
    qt_case("no record", ready, "", "void");
    qt_case("a head and nothing else", ready, head, "void");
    qt_case("no end", ready, qp_text("%s1\t%s\t" BUSTER_QP_OWNER "\toperator:s\thold\t10\tall\t-\tr\n", head, qt_ago(5)), "void");
    qt_case("an end that counts more", ready, qt_join(head, "end\t1\n"), "void");
    qt_case("one without directives", ready, qt_join(head, "end\t0\n"), "admit 10 ordinary");
}

// Pull requests with one flaw or none, drawn at random, some in conflict and some held. The generator knows who may go in, by what it left
// out, and shares nothing with the planner.
static void qt_drawn(void)
{
    uint64_t state = 0x2545f4914f6cdd1du;
    uint32_t good = 0u;
    uint32_t admitted = 0u;
    bool right = true;
    for (uint32_t round = 0; round < 1500u && right; round += 1)
    {
        bool whole[BUSTER_QT_PULLS] = { false };
        bool clash[BUSTER_QT_PULLS][BUSTER_QT_PULLS] = { { false } };
        QtDirective holds[BUSTER_QT_PULLS];
        uint32_t held = 0u;
        char* facts = qt_observed();
        for (uint32_t i = 0; i < BUSTER_QT_PULLS; i += 1)
        {
            const uint32_t number = 10u + i;
            const uint32_t flaw = qt_random(&state) % 12u;
            const int64_t minutes = 10 + (int64_t)(qt_random(&state) % 900u);
            char* text = qt_timed(number, 1, minutes, flaw == 1u ? "1.0200" : "1.0050", "0.9990");
            if (flaw >= 2u && flaw <= 6u)
            {
                // One of its other lines goes, or is about the head before.
                const uint32_t line = 1u + qt_random(&state) % 9u;
                char* rest = text;
                char* changed = qp_text("%s", "");
                for (uint32_t k = 0; rest != NULL && *rest != 0; k += 1)
                {
                    char* const one = strsep(&rest, "\n");
                    if (k == line && flaw % 2u == 0u)
                    {
                        qt_misplace(one, number);
                    }
                    changed = k == line && flaw % 2u == 1u ? changed : qp_text("%s%s\n", changed, one);
                }
                text = changed;
            }
            whole[i] = flaw == 0u || flaw > 6u;
            facts = qt_join(facts, text);
            if (flaw == 7u)
            {
                holds[held] = (QtDirective){ 9, "hold", qp_text("%u", number), "all", 0 };
                held += 1u;
                whole[i] = false;
            }
            if (flaw == 8u)
            {
                facts = qt_join(facts, qt_removed(number, qt_commit(number, 1), "CI_FAILURE", 5, 1));
                whole[i] = false;
            }
            for (uint32_t k = 0; k < i; k += 1)
            {
                clash[i][k] = qt_random(&state) % 8u == 0u;
                clash[k][i] = clash[i][k];
                facts = qt_join(facts, qt_pair(number, 1, 10u + k, 1, clash[i][k] ? "conflict" : "clean"));
            }
        }
        QpStatus status = QP_USAGE;
        const char* const output = qt_run(facts, qt_record(holds, held), &status);
        bool in[BUSTER_QT_PULLS];
        for (uint32_t i = 0; i < BUSTER_QT_PULLS; i += 1)
        {
            const char* const line = qp_text("\t%u\t%s\t", 10u + i, qt_commit(10u + i, 1));
            const char* const at = strstr(output, qp_text("\nevidence%s", line));
            in[i] = at != NULL;
        }
        right = status == QP_PLANNED;
        for (uint32_t i = 0; i < BUSTER_QT_PULLS; i += 1)
        {
            bool blocked = false;
            for (uint32_t k = 0; k < BUSTER_QT_PULLS; k += 1)
            {
                blocked = blocked || (whole[k] && clash[i][k]);
                right = right && !(in[i] && in[k] && clash[i][k]);
            }
            // Who may go in and conflicts with nobody who may does go in, and nobody else.
            right = right && (!in[i] || whole[i]) && (in[i] || !whole[i] || blocked);
            good += whole[i] ? 1u : 0u;
            admitted += in[i] ? 1u : 0u;
        }
        qt_check(right, qp_text("drawn scenario %u", round), qp_text("%s\n%s", facts, output));
    }
    qt_check(good > 2000u && admitted > 1500u && admitted < good, "the drawn scenarios have both kinds", qp_text("%u may go in, %u do", good, admitted));
}

// A change of the build or of the files' structure: its programs can stay as they are, and every build be slower.
static void qt_build_times(void)
{
    const char* const none = qt_record(NULL, 0);
    char* const bare = qp_text("%s%s%s%s%s", qt_observed(), qt_pr(10, 1), qt_ci(10, 1, 40, "success"), qt_verdict(10, 1, 30, "CLEAR", "dot"), qt_merged(10, 1, "clean"));
    char* const only = qt_join(bare, qt_needs(10, 1, "builds", "builds full"));
    const char* const heads = qt_heads(10, 1);
    qt_case("the builds of a change that leaves the programs", qt_join(only, qt_builds(1, heads, BUSTER_QT_BUILT, "", "")), none, "admit 10 ordinary");
    qt_case("nobody has timed them", only, none, "refused 10 9700x");
    qt_case("nobody has named them", qp_text("%schanged\t10\t%s\t-\tbuilds\tsame-code\treport\n%s", bare, qt_commit(10, 1), qt_builds(1, heads, BUSTER_QT_BUILT, "", "")), none, "refused 10 9700x");
    qt_case("named, and nobody says that they change", qp_text("%s%smeasure\t10\t%s\tbuilds\tfull\t-\n%s", bare, qt_untimed(10, 1), qt_commit(10, 1), qt_builds(1, heads, BUSTER_QT_BUILT, "", "")), none, "refused 10 9700x");
    // Each row by itself, in each way that it can fail. Only the wall time of a clean build may stay open.
    static const char* const failed[] = { "undecided 1.0120", "slower 1.0300", "over 1.0120", "fault 1.0", "within 1.0101", "undecided 1.0" };
    uint32_t rows = 0u;
    char* rest = qp_text("%s", BUSTER_QP_TIMES);
    while (rest != NULL)
    {
        const char* const row = strsep(&rest, ",");
        for (uint32_t i = 0; i < BUSTER_QP_COUNT(failed); i += 1)
        {
            qt_case(qp_text("the build row %s %s", row, failed[i]), qt_join(only, qt_builds(1, heads, BUSTER_QT_BUILT, row, failed[i])), none, "refused 10 9700x");
        }
        qt_case(qp_text("the build row %s at its limit", row), qt_join(only, qt_builds(1, heads, BUSTER_QT_BUILT, row, "within 1.0100")), none, "admit 10 ordinary");
        const bool clean = rows == 0u || rows == 2u;
        qt_case(qp_text("the build row %s is open", row), qt_join(only, qt_builds(1, heads, BUSTER_QT_BUILT, row, "open 1.0210")), none, clean ? "admit 10 ordinary" : "refused 10 9700x");
        char* const less = qt_builds(1, heads, BUSTER_QT_BUILT, "", "");
        char* const one = strstr(less, qp_text("result\t%016x\t%s\t", 1, row));
        memmove(one, strchr(one, '\n') + 1, strlen(strchr(one, '\n') + 1) + 1u);
        qt_case(qp_text("the build row %s has no result", row), qt_join(only, less), none, "refused 10 9700x");
        rows += 1u;
    }
    qt_check(rows == 12u, "six builds by wall and CPU time", qp_text("%u", rows));
    qt_case("an open wall time before the last round", qt_join(only, qt_builds(1, heads, "unfinished\t1\t2\t0/0", "release-wall", "open 1.0210")), none, "refused 10 9700x");
    qt_case("a corpus that is open", qp_text("%s%s%s", bare, qt_needs(10, 1, "buster-cc", "buster-cc default"), qt_compared(1, "buster-cc", heads, BUSTER_QT_WHOLE, "sqlite3 open 1.0,shell within 1.0")), none, "refused 10 9700x");
    qt_case("four of the six builds", qt_join(only, qt_compared(1, "builds", heads, BUSTER_QT_BUILT, "release-wall within 1.0,release-cpu within 1.0,develop-wall within 1.0,develop-cpu within 1.0,base-wall within 1.0,base-cpu within 1.0,arena-wall within 1.0,arena-cpu within 1.0")), none, "refused 10 9700x");
    qt_case("wall times alone", qt_join(only, qt_compared(1, "builds", heads, BUSTER_QT_BUILT, "release-wall within 1.0,develop-wall within 1.0,base-wall within 1.0,arena-wall within 1.0,import-wall within 1.0,lower-wall within 1.0")), none, "refused 10 9700x");
    qt_case("the build times of the head before", qt_join(only, qt_builds(1, qt_heads(10, 2), BUSTER_QT_BUILT, "", "")), none, "refused 10 9700x");
    qt_case("equal programs don't carry build times over", qp_text("%s%ssame\t10\t%s\tbuilds\t%016x\t%064x\t%064x\t%064x\t%064x\n", only, qt_builds(1, qt_heads(10, 2), BUSTER_QT_BUILT, "", ""), qt_commit(10, 1), 1, 1, 2, 1, 2), none, "void");
    // As #6939 was: all 35 rows of the linker are within their limits, and one edit's build isn't.
    char* linker = qp_text("%s", "");
    rest = qp_text("%s", qp_named("buster-ld", "full")->rows);
    while (rest != NULL)
    {
        linker = qp_text("%s%s%s within 1.0", linker, linker[0] != 0 ? "," : "", strsep(&rest, ","));
    }
    char* const both = qp_text("%s%s%s", bare, qt_needs(10, 1, "buster-ld,builds", "buster-ld full,builds full"), qt_compared(2, "buster-ld", heads, "finished\t4\t2\t0/0", linker));
    qt_case("the linker's rows and the builds", qt_join(both, qt_builds(1, heads, BUSTER_QT_BUILT, "", "")), none, "admit 10 ordinary");
    qt_case("the linker's rows without the builds", both, none, "refused 10 9700x");
    char* const slower = qt_join(both, qt_builds(1, heads, BUSTER_QT_BUILT, "import-wall", "undecided 1.0130"));
    qt_case("the linker's rows and one slower build", slower, none, "refused 10 9700x");
    const QtDirective accepted[] = { { 4, "exception", "10", qp_text("%s,%016x,import-wall,undecided,1.0130", qt_commit(10, 1), 1), 0 } };
    qt_case("which the owner has accepted", slower, qt_record(accepted, 1), "admit 10 ordinary");
}

// What buster-opt compiles has to stay as fast, too: that is asked of each head that changes it, and of no other.
static void qt_runtime(void)
{
    const char* const none = qt_record(NULL, 0);
    char* const bare = qp_text("%s%s%s%s%s", qt_observed(), qt_pr(10, 1), qt_ci(10, 1, 40, "success"), qt_verdict(10, 1, 30, "CLEAR", "dot"), qt_merged(10, 1, "clean"));
    const char* const heads = qt_heads(10, 1);
    char* const sweep = qt_join(bare, qt_compared(1, "buster-opt", heads, BUSTER_QT_WHOLE, "sqlite3 within 1.0,shell within 1.0"));
    char* const full = qt_join(sweep, qt_needs(10, 1, "buster-opt", "buster-opt default,runtime full"));
    const char* const shape = "finished\t3\t25\t0/0";
    const char* const scripts = "lua-arithmetic within 1.0200,lua-calls within 1.0200,lua-closures within 1.0200,lua-strings within 1.0200,lua-tables within 1.0200";
    char* const good = qp_text("speedtest1 within 1.0100,radbin within 1.0100,%s", scripts);
    qt_case("what it compiles is as fast", qt_join(full, qt_compared(2, "runtime", heads, shape, good)), none, "admit 10 ordinary");
    qt_case("nobody has timed what it compiles", full, none, "refused 10 9700x");
    qt_case("nobody has said whether that changes", qt_join(sweep, qt_needs(10, 1, "buster-opt", "buster-opt default")), none, "refused 10 9700x");
    qt_case("it's the same", qt_join(sweep, qt_needs(10, 1, "buster-opt", "buster-opt default,runtime same-objects")), none, "admit 10 ordinary");
    qt_case("without what shows it", qp_text("%schanged\t10\t%s\tbuster-opt\t-\tpaths\tx\nmeasure\t10\t%s\tbuster-opt\tfull\t-\nmeasure\t10\t%s\truntime\tsame-objects\t-\n%s", bare, qt_commit(10, 1), qt_commit(10, 1), qt_commit(10, 1), qt_compared(1, "buster-opt", heads, BUSTER_QT_WHOLE, BUSTER_QT_EIGHT("within 1.0"))), none, "refused 10 9700x");
    // A change of what buster-cc has too: neither C++'s sweep nor these programs' times are asked for, and that is said with its reason.
    char* const three = qt_join(sweep, qt_compared(3, "buster-cc", heads, BUSTER_QT_WHOLE, "sqlite3 within 1.0,shell within 1.0"));
    qt_case("shared code", qt_join(three, qt_needs(10, 1, "buster-cc,buster-opt,buster-cxx", "buster-cc default,buster-opt default,buster-cxx shared-code,runtime shared-code")), none, "admit 10 ordinary");
    qt_case("shared code, and nothing said of C++", qt_join(three, qt_needs(10, 1, "buster-cc,buster-opt,buster-cxx", "buster-cc default,buster-opt default,runtime shared-code")), none, "refused 10 9700x");
    qt_case("shared code doesn't stand for buster-cc's sweep", qt_join(three, qt_needs(10, 1, "buster-cc,buster-opt,buster-cxx", "buster-cc shared-code,buster-opt default,buster-cxx shared-code,runtime shared-code")), none, "refused 10 9700x");
    qt_case("shared code without its reason", qp_text("%s%smeasure\t10\t%s\tbuster-cxx\tshared-code\t-\n", three, qt_needs(10, 1, "buster-cc,buster-opt,buster-cxx", "buster-cc default,buster-opt default,runtime shared-code"), qt_commit(10, 1)), none, "refused 10 9700x");
    qt_case("it's the same, and a comparison says slower", qp_text("%s%s%s", sweep, qt_needs(10, 1, "buster-opt", "buster-opt default,runtime same-objects"), qt_compared(2, "runtime", heads, shape, qp_text("speedtest1 over 1.0130,radbin within 1.0,%s", scripts))), none, "refused 10 9700x");
    qt_case("the compiler alone has no such programs", qp_text("%s%s%s", bare, qt_needs(10, 1, "buster-cc", "buster-cc default,runtime same-objects"), qt_compared(1, "buster-cc", heads, BUSTER_QT_WHOLE, "sqlite3 within 1.0,shell within 1.0")), none, "refused 10 9700x");
    static const char* const worse[] = { "speedtest1 within 1.0101,radbin within 1.0", "speedtest1 within 1.0,radbin within 1.0101", "speedtest1 within 1.0", "radbin undecided 1.0,speedtest1 within 1.0" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(worse); i += 1)
    {
        qt_case(qp_text("programs of its own: %s", worse[i]), qt_join(full, qt_compared(2, "runtime", heads, shape, qp_text("%s,%s", worse[i], scripts))), none, "refused 10 9700x");
    }
    char* const script = qp_text("%s", good);
    memcpy(strstr(script, "lua-calls within ") + strlen("lua-calls within "), "1.0201", 6u);
    qt_case("a script over its 2%", qt_join(full, qt_compared(2, "runtime", heads, shape, script)), none, "refused 10 9700x");
    qt_case("two placements", qt_join(full, qt_compared(2, "runtime", heads, "finished\t2\t25\t0/0", good)), none, "refused 10 9700x");
    qt_case("ten pairs", qt_join(full, qt_compared(2, "runtime", heads, "finished\t3\t10\t0/0", good)), none, "refused 10 9700x");
    // The same optimizer compiles the same programs, so their times hold for the next head.
    char* const old = qt_join(full, qt_compared(2, "runtime", qt_heads(10, 2), shape, good));
    qt_case("timed at the head before", old, none, "refused 10 9700x");
    for (uint32_t i = 0; i < 2u; i += 1)
    {
        qt_case(qp_text("and it's the same %s", i == 0u ? "optimizer" : "compiler"), qp_text("%ssame\t10\t%s\t%s\t%016x\t%064x\t%064x\t%064x\t%064x\n", old, qt_commit(10, 1), i == 0u ? "buster-opt" : "buster-cc", 2, 1, 2, 1, 2), none, i == 0u ? "admit 10 ordinary" : "refused 10 9700x");
    }
}

// The program itself: its files, and what it says to a wrong command.
static void qt_command(void)
{
    char program[4096] = "";
    char directory[] = "/tmp/queue-plan-test.XXXXXX";
    const bool ready = readlink("/proc/self/exe", program, sizeof(program) - 1u) > 0 && mkdtemp(directory) != NULL;
    qt_check(ready, "a directory for the command's files", strerror(errno));
    const char* const now = qp_when(qt_now);
    const QtDirective hold[] = { { 9, "hold", "10", "all", 0 } };
    const char* const texts[][2] = {
        { "facts", qt_ended(qt_join(qt_observed(), qt_ready(10, 1, 30))) },
        { "record", qt_record(hold, 1) },
        { "open", qt_record(NULL, 0) },
    };
    for (uint32_t i = 0; ready && i < BUSTER_QP_COUNT(texts); i += 1)
    {
        FILE* const file = fopen(qp_text("%s/%s", directory, texts[i][0]), "w");
        const bool written = file != NULL && fputs(texts[i][1], file) >= 0;
        qt_check(file != NULL && fclose(file) == 0 && written && chmod(qp_text("%s/%s", directory, texts[i][0]), qp_is(texts[i][0], "open") ? 0666 : 0600) == 0, "write a file", texts[i][0]);
    }
    const struct
    {
        const char* command;
        int status;
        const char* says;
    } runs[] = {
        { qp_text("plan --now %s facts record", now), 0, "held\t10\t" },
        { qp_text("plan --now %s - record < facts", now), 0, "held\t10\t" },
        { qp_text("record --now %s record", now), 0, "1\tapplies\thold\t10\tall\tbecause" },
        { qp_text("plan --now %s facts open", now), 3, "has to be a file of yours that nobody else can write" },
        { qp_text("plan --now %s facts link", now), 3, "cannot read link" },
        { qp_text("plan --now %s facts -", now), 3, "cannot read -" },
        { qp_text("plan --now %s facts nothing", now), 3, "cannot read nothing" },
        { "plan --now yesterday facts record", 2, "usage" },
        { "plan facts", 2, "usage" },
        { "plan facts record more", 2, "usage" },
        { "admit 10", 2, "usage" },
        { qp_text("plan --now %s facts record > /dev/full", now), 3, "" },
    };
    for (uint32_t i = 0; ready && i < BUSTER_QP_COUNT(runs); i += 1)
    {
        char output[8192] = "";
        FILE* const pipe = popen(qp_text("cd '%s' && ln -sf record link && { '%s' %s; } 2>&1", directory, program, runs[i].command), "r");
        const size_t length = pipe != NULL ? fread(output, 1, sizeof(output) - 1u, pipe) : 0u;
        output[length] = 0;
        const int status = pipe != NULL ? pclose(pipe) : -1;
        qt_check(status == runs[i].status << 8 && strstr(output, runs[i].says) != NULL, runs[i].command, output);
    }
    if (ready)
    {
        static const char* const names[] = { "facts", "record", "open", "link" };
        for (uint32_t i = 0; i < BUSTER_QP_COUNT(names); i += 1)
        {
            (void)unlink(qp_text("%s/%s", directory, names[i]));
        }
        qt_check(rmdir(directory) == 0, "the command leaves nothing behind", directory);
    }
}

static char* qt_file(const char* path)
{
    FILE* const file = fopen(path, "r");
    char* bytes = NULL;
    size_t capacity = 0u;
    const ssize_t length = file != NULL ? getdelim(&bytes, &capacity, 0, file) : -1;
    qt_check(length > 0, "read a file of the repository (run it from its root)", path);
    if (file != NULL)
    {
        fclose(file);
    }
    if (length <= 0)
    {
        free(bytes);
        bytes = qp_text("%s", "");
    }
    return bytes;
}

// The gates are the timing tools' own, and the guide's example is what the planner says.
static void qt_repository(const char* example)
{
    const char* const linker = qt_file("src/buster/tools/dev/bench_linker.c");
    const char* const sweep = qt_file("src/buster/tools/dev/bench_sweep.c");
    char* rows = qp_text("static const char* const linker_noisy[] = {\n");
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(qp_noisy); i += 1)
    {
        rows = qp_text("%s    \"%s\",\n", rows, qp_noisy[i]);
    }
    qt_check(strstr(linker, qt_join(rows, "};\n")) != NULL, "the linker comparison's noisy rows are these", rows);
    qt_check(strstr(linker, "#define BUSTER_LINKER_NOISY_LIMIT 1.02 ") != NULL && BUSTER_QP_LIMIT_NOISY == qp_ratio("1.02"), "their limit", "BUSTER_LINKER_NOISY_LIMIT");
    qt_check(strstr(linker, "#define BUSTER_LINKER_LIMIT 1.01\n") != NULL && strstr(sweep, "#define BUSTER_WFS_LIMIT 1.01\n") != NULL && BUSTER_QP_LIMIT == qp_ratio("1.01"), "the limit of every other row", "BUSTER_LINKER_LIMIT, BUSTER_WFS_LIMIT");
    // The profiles are the corpora, inputs, placements and copies of the tools that time them.
    const char* const corpora = qt_file("src/buster/tools/dev/corpora.h");
    const char* const receipt = qt_file("src/buster/tools/ci/receipt.c");
    uint32_t labels = 0u;
    for (const char* at = strstr(corpora, "        .label = \""); at != NULL; at = strstr(at + 1, "        .label = \""))
    {
        const char* const label = at + strlen("        .label = \"");
        labels += 1u;
        qt_check(qp_listed(BUSTER_QP_EIGHT, qp_text("%.*s", (int)strcspn(label, "\""), label)), "each corpus is in the full profile", qp_text("%.40s", label));
    }
    qt_check(labels == 8u, "there are eight corpora", qp_text("%u", labels));
    qt_check(strstr(sweep, "#define BUSTER_WFS_PADS 8u\n") != NULL && strstr(sweep, "#define BUSTER_WFS_ARMS 4u\n") != NULL && strstr(sweep, "#define BUSTER_WFS_COPIES 2\n") != NULL, "a sweep's eight placements and four copies of a build", "BUSTER_WFS_PADS, BUSTER_WFS_ARMS, BUSTER_WFS_COPIES");
    qt_check(strstr(linker, "#define BUSTER_LINKER_PLACES 4u\n") != NULL && strstr(linker, "#define BUSTER_LINKER_ARMS 4u ") != NULL, "the linker's four placements and two of a build", "BUSTER_LINKER_PLACES, BUSTER_LINKER_ARMS");
    // The builds: each scenario of `--build-times` by both times, the ones without an edit as those that may stay open, and its limit.
    const char* const times = qt_file("src/buster/tools/dev/bench_times.c");
    uint32_t scenarios = 0u;
    for (const char* at = strstr(times, "static const TimesScenario times_scenarios[] = {\n"); at != NULL && strncmp(strchr(at, '\n') + 1, "};", 2u) != 0; at = strchr(at, '\n') + 1)
    {
        const char* const line = strchr(at, '\n') + 1;
        const char* const name = line + strlen("    { \"");
        if (strncmp(line, "    { \"", 7u) == 0)
        {
            const int length = (int)strcspn(name, "\"");
            const bool clean = strstr(line, "{ NULL }, NULL, NULL }") != NULL && strstr(line, "{ NULL }, NULL, NULL }") < strchr(line, '\n');
            scenarios += 1u;
            qt_check(qp_listed(BUSTER_QP_TIMES, qp_text("%.*s-wall", length, name)) && qp_listed(BUSTER_QP_TIMES, qp_text("%.*s-cpu", length, name)), "each build is in the profile by both times", qp_text("%.40s", name));
            qt_check(qp_listed(BUSTER_QP_CLEAN, qp_text("%.*s-wall", length, name)) == clean, "only a clean build's wall time may stay open", qp_text("%.40s", name));
        }
    }
    qt_check(scenarios == 6u, "there are six builds", qp_text("%u", scenarios));
    qt_check(strstr(times, "#define BUSTER_TIMES_LIMIT 1.01\n") != NULL && BUSTER_QP_LIMIT == 1010000u, "the limit of a build is this one's", "BUSTER_TIMES_LIMIT");
    // Lua's scripts are those of the optimizer's own benchmark.
    const char* const scripts = strstr(qt_file("src/buster/tools/dev/opt_bench.c"), "static const char* const scripts[5] = {");
    char* lua = qp_text("%s", BUSTER_QP_SCRIPTS);
    while (lua != NULL)
    {
        const char* const row = strsep(&lua, ",");
        const char* const at = scripts != NULL ? strstr(scripts, qp_text("\"%s\"", row + strlen("lua-"))) : NULL;
        qt_check(at != NULL && at < strchr(scripts, '\n'), "a script of the optimizer's benchmark", row);
    }
    char* rest = qp_text("%s", BUSTER_QP_LINKS "," BUSTER_QP_RELINKS);
    while (rest != NULL)
    {
        const char* const row = strsep(&rest, ",");
        const bool link = qp_listed(BUSTER_QP_LINKS, row);
        const char* const name = link ? qp_text("\"%.*s\",", (int)(strrchr(row, '-') - row), row) : qp_text("\"%s\",", row);
        qt_check(strstr(strstr(receipt, link ? "static const char* const linked_inputs[]" : "static const char* const rows_linker[]"), name) != NULL, "a row that the receipt of a move asks for, too", row);
    }
    const char* const facts = qt_file(qp_text("%s/facts.tsv", example));
    const char* const record = qt_file(qp_text("%s/record.tsv", example));
    const char* const wanted = qt_file(qp_text("%s/plan.tsv", example));
    QpStatus status = QP_USAGE;
    const char* const output = qt_run(facts, record, &status);
    qt_check(status == QP_PLANNED && qp_is(output, wanted), "the example's plan", output);
    const char* const guide = qt_file("docs/commands/ci.md");
    const char* const quoted = strstr(guide, "<!-- queue-plan/plan.tsv -->\n```text\n");
    const char* const body = quoted != NULL ? strchr(strchr(quoted, '\n') + 1, '\n') + 1 : "";
    const char* const second = strchr(wanted, '\n') != NULL ? strchr(wanted, '\n') + 1 : "";
    qt_check(second[0] != 0 && strncmp(body, second, strlen(second)) == 0, "the guide quotes the example's plan, all but its first line", quoted != NULL ? "it differs" : "it doesn't");
}

static int qp_self_test(const char* example)
{
    qt_now = qp_time("2026-12-29T12:00:00Z");
    qt_classes();
    qt_aging();
    qt_missing();
    qt_evidence();
    qt_comparisons();
    qt_build_times();
    qt_runtime();
    qt_stacks();
    qt_holds();
    qt_exits();
    qt_places();
    qt_incomplete();
    qt_voids();
    qt_records();
    qt_drawn();
    qt_command();
    if (example != NULL)
    {
        qt_repository(example);
    }
    printf("queue-plan --self-test: %u checks, %u failures%s\n", qt_checks, qt_failures, example == NULL ? ", without the repository's example and limits" : "");
    return qt_failures == 0u ? 0 : 1;
}
