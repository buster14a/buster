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

static char* qt_ci(uint32_t number, uint32_t head, int64_t minutes, const char* conclusion)
{
    const char* const commit = qt_commit(number, head);
    char* const first = qp_text("check\t%u\t%s\tIntegration qualification\t" BUSTER_QP_WORKFLOW "\t%s\t%s\t%u01\n", number, commit, conclusion, qt_ago(minutes), number + head);
    return qp_text("%scheck\t%u\t%s\tMeasurement storage policy\t" BUSTER_QP_WORKFLOW "\tsuccess\t%s\t%u01\n", first, number, commit, qt_ago(minutes), number + head);
}

static char* qt_verdict(uint32_t number, uint32_t head, int64_t minutes, const char* verdict, const char* reviewer)
{
    return qp_text("review\t%u\t%s\t%s\t%s\t%s\tcomment-%u-%s-%d\n", number, qt_commit(number, head), verdict, qt_ago(minutes), reviewer, number, reviewer, (int)minutes);
}

static char* qt_pr(uint32_t number, uint32_t head)
{
    return qp_text("pr\t%u\t%s\t%s\tmain\topen\t-\tauthor-%u\n", number, qt_commit(number, head), qt_commit(0, 1), number);
}

static char* qt_merged(uint32_t number, uint32_t head, const char* how)
{
    return qp_text("merge\t%u\t%s\t%s\t%s\n", number, qt_commit(number, head), qt_commit(0, 1), how);
}

// A pull request with this head that shows all it has to, the last of it so many minutes ago. It touches no program that is timed.
static char* qt_ready(uint32_t number, uint32_t head, int64_t minutes)
{
    char* const none = qp_text("unmeasured\t%u\t%s\tpaths\tdocs\n", number, qt_commit(number, head));
    return qp_text("%s%s%s%s%s", qt_pr(number, head), qt_ci(number, head, minutes + 3, "success"), qt_verdict(number, head, minutes, "CLEAR", "dot"), none, qt_merged(number, head, "clean"));
}

static char* qt_receipt(uint32_t number, uint32_t head, const char* program, const char* row, const char* verdict, const char* ratio, const char* run)
{
    return qp_text("receipt\t%u\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", number, qt_commit(number, head), qt_commit(0, 1), program, row, verdict, ratio, qt_ago(5), run);
}

// The same for one that changes the compiler: a sweep of two corpora instead of the reason for none.
static char* qt_timed(uint32_t number, uint32_t head, int64_t minutes, const char* sqlite, const char* shell)
{
    const char* const run = qp_text("sweep-%u-%u", number, head);
    char* const need = qp_text("measure\t%u\t%s\tbuster-cc\tsqlite3,shell\n", number, qt_commit(number, head));
    char* const receipts = qt_join(qt_receipt(number, head, "buster-cc", "sqlite3", "within", sqlite, run), qt_receipt(number, head, "buster-cc", "shell", "within", shell, run));
    return qp_text("%s%s%s%s%s%s", qt_pr(number, head), qt_ci(number, head, minutes + 3, "success"), qt_verdict(number, head, minutes, "CLEAR", "dot"), need, receipts, qt_merged(number, head, "clean"));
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

static char* qt_removed(uint32_t number, const char* head, const char* reason, int64_t minutes, const char* event)
{
    return qp_text("removed\t%u\t%s\t%s\tsomebody\t%s\t%s\n", number, head, reason, qt_ago(minutes), event);
}

static char* qt_landed(uint32_t number, uint32_t head, int64_t minutes)
{
    char* const closed = qp_text("pr\t%u\t%s\t%s\tmain\tclosed\t-\tauthor-%u\n", number, qt_commit(number, head), qt_commit(0, 1), number);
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

static char* qt_run(const char* facts, const char* record, QpStatus* status)
{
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
    qt_case("cleared again after a refusal", back, none, "admit 11 first; admit 12 ordinary; admit 10 ordinary");
}

// Takes each line of a qualifying pull request away, then gives it to another head: it's never admitted, and always says why.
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
                char* const head = strstr(line, qt_commit(10, 1));
                taken = i == skip ? qp_text("%s", line) : taken;
                if (i == skip && mode == 1u && head != NULL)
                {
                    memcpy(head, qt_commit(10, 2), 40u);
                }
                changed = i == skip && mode == 0u ? changed : qp_text("%s%s\n", changed, line);
            }
            for (uint32_t k = 0; k < 2u; k += 1)
            {
                QpStatus status = QP_USAGE;
                const char* const output = qt_run(changed, k == 0u ? none : qt_record(urgent, 1), &status);
                const bool gone = skip == 1u && mode == 0u;
                qt_check(status == QP_PLANNED && strstr(output, "\nadmit\t") == NULL && (gone || strstr(output, "\nrefused\t10\t") != NULL), qp_text("%s: %.70s", mode == 0u ? "without" : "of another head", taken), output);
            }
        }
    }
}

static void qt_evidence(void)
{
    const char* const none = qt_record(NULL, 0);
    char* const start = qt_observed();
    char* const pr = qt_pr(10, 1);
    char* const rest = qp_text("%sunmeasured\t10\t%s\tpaths\tdocs\n", qt_merged(10, 1, "clean"), qt_commit(10, 1));
    char* const clear = qt_verdict(10, 1, 30, "CLEAR", "dot");
    char* const green = qt_ci(10, 1, 40, "success");
    char* const base = qp_text("%s%s%s", start, pr, rest);
    static const char* const conclusions[] = { "failure", "cancelled", "skipped", "timed_out", "neutral", "action_required", "stale", "startup_failure", "pending" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(conclusions); i += 1)
    {
        qt_case(qp_text("a check that ended as %s", conclusions[i]), qp_text("%s%s%s", base, clear, qt_ci(10, 1, 40, conclusions[i])), none, "refused 10 ci");
        qt_case(qp_text("a green check, and later %s", conclusions[i]), qp_text("%s%s%s%s", base, clear, green, qt_ci(10, 1, 35, conclusions[i])), none, "refused 10 ci");
        qt_case(qp_text("a green check and %s at once", conclusions[i]), qp_text("%s%s%scheck\t10\t%s\tIntegration qualification\t" BUSTER_QP_WORKFLOW "\t%s\t%s\t1101\n", base, clear, green, qt_commit(10, 1), conclusions[i], qt_ago(40)), none, "refused 10 ci");
        qt_case(qp_text("a later run, %s before the green one ended", conclusions[i]), qp_text("%s%s%scheck\t10\t%s\tIntegration qualification\t" BUSTER_QP_WORKFLOW "\t%s\t%s\t1102\n", base, clear, green, qt_commit(10, 1), conclusions[i], qt_ago(50)), none, "refused 10 ci");
        qt_case(qp_text("an older run that ends as %s after it", conclusions[i]), qp_text("%s%s%scheck\t10\t%s\tIntegration qualification\t" BUSTER_QP_WORKFLOW "\t%s\t%s\t1100\n", base, clear, green, qt_commit(10, 1), conclusions[i], qt_ago(5)), none, "admit 10 ordinary");
        qt_case(qp_text("%s, and later green", conclusions[i]), qp_text("%s%s%s%s", base, clear, qt_ci(10, 1, 45, conclusions[i]), green), none, "admit 10 ordinary");
    }
    char* const hotfix = qp_text("check\t10\t%s\tIntegration qualification\t.github/workflows/hotfix.yml\tsuccess\t%s\t9999\n", qt_commit(10, 1), qt_ago(2));
    qt_case("the hotfix label's report is no test", qp_text("%s%s%s%s", base, clear, qt_ci(10, 1, 40, "failure"), hotfix), none, "refused 10 ci");
    qt_case("and doesn't hide a real one", qp_text("%s%s%s%s", base, clear, green, hotfix), none, "admit 10 ordinary");
    char* const checked = qt_join(base, green);
    qt_case("a green check of the head before", qp_text("%s%s%s", base, clear, qt_ci(10, 2, 40, "success")), none, "refused 10 ci; refused 10 ci");
    qt_case("its own author's verdict", qt_join(checked, qt_verdict(10, 1, 30, "CLEAR", "author-10")), none, "refused 10 review");
    qt_case("the author's CLEAR doesn't lift another's word", qp_text("%s%s%s", checked, qt_verdict(10, 1, 40, "INCOMPLETE", "dot"), qt_verdict(10, 1, 30, "CLEAR", "author-10")), none, "refused 10 review");
    qt_case("a verdict on the head before", qt_join(checked, qt_verdict(10, 2, 30, "CLEAR", "dot")), none, "refused 10 review");
    qt_case("CLEAR and then INCOMPLETE", qp_text("%s%s%s", checked, clear, qt_verdict(10, 1, 20, "INCOMPLETE", "dot")), none, "refused 10 review");
    qt_case("CLEAR and BLOCKED at once", qp_text("%s%s%s", checked, clear, qt_verdict(10, 1, 30, "BLOCKED", "dot")), none, "refused 10 review");
    qt_case("BLOCKED by one and then CLEAR by another", qp_text("%s%s%s", checked, qt_verdict(10, 1, 40, "BLOCKED", "other"), clear), none, "refused 10 review");
    qt_case("BLOCKED and then CLEAR by the same", qp_text("%s%s%s", checked, qt_verdict(10, 1, 40, "BLOCKED", "dot"), clear), none, "admit 10 ordinary");
    qt_case("INCOMPLETE by one and then CLEAR by another", qp_text("%s%s%s", checked, qt_verdict(10, 1, 40, "INCOMPLETE", "other"), clear), none, "admit 10 ordinary");
    char* const qualified = qt_join(start, qp_text("%s%s%s", green, clear, qt_merged(10, 1, "clean")));
    qt_case("a draft", qp_text("%spr\t10\t%s\t%s\tmain\tdraft\t-\ta\nunmeasured\t10\t%s\tpaths\tdocs\n", qualified, qt_commit(10, 1), qt_commit(0, 1), qt_commit(10, 1)), none, "refused 10 state");
    qt_case("into another branch", qp_text("%spr\t10\t%s\t%s\tother\topen\t-\ta\nunmeasured\t10\t%s\tpaths\tdocs\n", qualified, qt_commit(10, 1), qt_commit(0, 1), qt_commit(10, 1)), none, "refused 10 state");
    qt_case("a conflict with main", qp_text("%s%s", qt_join(start, qt_ready(10, 1, 30)), qt_merged(10, 1, "conflict")), none, "refused 10 main");
    qt_case("merged with an older main", qp_text("%s%s%s%sunmeasured\t10\t%s\tpaths\tdocs\nmerge\t10\t%s\t%s\tclean\n", start, pr, green, clear, qt_commit(10, 1), qt_commit(10, 1), qt_commit(0, 9)), none, "refused 10 main");
}

static void qt_receipts(void)
{
    const char* const none = qt_record(NULL, 0);
    char* const start = qt_observed();
    char* const need = qp_text("measure\t10\t%s\tbuster-cc\tsqlite3,shell\n", qt_commit(10, 1));
    char* const others = qp_text("%s%s%s%s%s%s", start, qt_pr(10, 1), qt_ci(10, 1, 40, "success"), qt_verdict(10, 1, 30, "CLEAR", "dot"), qt_merged(10, 1, "clean"), need);
    char* const shell = qt_receipt(10, 1, "buster-cc", "shell", "within", "1.0000", "s");
    char* const good = qt_receipt(10, 1, "buster-cc", "sqlite3", "within", "1.0100", "s");
    char* const over = qt_receipt(10, 1, "buster-cc", "sqlite3", "within", "1.0101", "s");
    qt_case("exactly 1% is within the gate", qp_text("%s%s%s", others, shell, good), none, "admit 10 ordinary");
    qt_case("a ten-thousandth over it isn't", qp_text("%s%s%s", others, shell, over), none, "refused 10 9700x");
    static const char* const verdicts[] = { "over", "undecided", "fault" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(verdicts); i += 1)
    {
        qt_case(qp_text("a report that says %s, whatever the ratio", verdicts[i]), qp_text("%s%s%s", others, shell, qt_receipt(10, 1, "buster-cc", "sqlite3", verdicts[i], "1.0000", "s")), none, "refused 10 9700x");
    }
    qt_case("a second sweep doesn't hide the first one", qp_text("%s%s%s%s", others, shell, over, qt_receipt(10, 1, "buster-cc", "sqlite3", "within", "1.0010", "s2")), none, "refused 10 9700x");
    qt_case("one comparison with two results", qp_text("%s%s%s%s", others, shell, good, qt_receipt(10, 1, "buster-cc", "sqlite3", "within", "1.0010", "s")), none, "refused 10 9700x");
    char* const copied = qp_text("receipt\t11\t%s\t%s\tbuster-cc\tsqlite3\twithin\t1.0100\t%s\ts\n", qt_commit(11, 1), qt_commit(0, 1), qt_ago(5));
    qt_case("one comparison for two heads", qp_text("%s%s%s%s", others, shell, good, copied), none, "refused 10 9700x; refused 10 9700x");
    char* const old_base = qp_text("receipt\t10\t%s\t%s\tbuster-cc\tsqlite3\twithin\t1.0000\t%s\ts\n", qt_commit(10, 1), qt_commit(0, 7), qt_ago(5));
    qt_case("a comparison with another base", qp_text("%s%s%s", others, qt_receipt(10, 1, "buster-cc", "shell", "within", "1.0000", "t"), old_base), none, "refused 10 9700x");
    qt_case("too few corpora", qp_text("%s%s%s%s%smeasure\t10\t%s\tbuster-opt\tlua33\n%s", start, qt_pr(10, 1), qt_ci(10, 1, 40, "success"), qt_verdict(10, 1, 30, "CLEAR", "dot"), qt_merged(10, 1, "clean"), qt_commit(10, 1), qt_receipt(10, 1, "buster-opt", "lua33", "within", "1.0000", "s")), none, "refused 10 9700x");
    qt_case("said to need one and none", qp_text("%s%s%sunmeasured\t10\t%s\tpaths\tdocs\n", others, shell, good, qt_commit(10, 1)), none, "refused 10 9700x");
    // The head has moved, and the two programs are byte for byte those that were timed. Or one of them isn't.
    char* const hash = qp_text("%064x", 1);
    char* const other_hash = qp_text("%064x", 2);
    char* const before = qt_join(qt_receipt(10, 2, "buster-cc", "shell", "within", "1.0000", "s"), qt_receipt(10, 2, "buster-cc", "sqlite3", "within", "1.0000", "s"));
    qt_case("timed at the head before", qt_join(others, before), none, "refused 10 9700x; refused 10 9700x");
    qt_case("the same two programs", qp_text("%s%ssame\t10\t%s\tbuster-cc\t%s\t%s\t%s\t%s\t%s\n", others, before, qt_commit(10, 1), qt_commit(10, 2), hash, other_hash, hash, other_hash), none, "admit 10 ordinary");
    qt_case("another program than the timed one", qp_text("%s%ssame\t10\t%s\tbuster-cc\t%s\t%s\t%s\t%s\t%s\n", others, before, qt_commit(10, 1), qt_commit(10, 2), hash, other_hash, hash, hash), none, "refused 10 9700x; refused 10 9700x");
    qt_case("the same optimizer says nothing of the compiler", qp_text("%s%ssame\t10\t%s\tbuster-opt\t%s\t%s\t%s\t%s\t%s\n", others, before, qt_commit(10, 1), qt_commit(10, 2), hash, hash, hash, hash), none, "refused 10 9700x; refused 10 9700x");
    // The owner's exceptions: one row of one program of one head.
    const char* const scope = qp_text("%s,buster-cc,sqlite3", qt_commit(10, 1));
    const QtDirective accepted[] = { { 4, "exception", "10", scope, 0 } };
    qt_case("a row that the owner has accepted", qp_text("%s%s%s", others, shell, over), qt_record(accepted, 1), "admit 10 ordinary");
    qt_case("not another row", qp_text("%s%s%s", others, good, qt_receipt(10, 1, "buster-cc", "shell", "within", "1.0101", "s")), qt_record(accepted, 1), "refused 10 9700x");
    qt_case("nor one that nobody has timed", qt_join(others, shell), qt_record(accepted, 1), "refused 10 9700x");
    const QtDirective elsewhere[] = { { 4, "exception", "10", qp_text("%s,buster-cc,sqlite3", qt_commit(10, 2)), 0 }, { 4, "exception", "11", scope, 0 } };
    qt_case("nor another head or pull request", qp_text("%s%s%s", others, shell, over), qt_record(elsewhere, 2), "refused 10 9700x");
    const QtDirective taken_back[] = { { 4, "exception", "10", scope, 0 }, { 3, "withdraw", "-", "1", 0 } };
    qt_case("nor after it was withdrawn", qp_text("%s%s%s", others, shell, over), qt_record(taken_back, 2), "refused 10 9700x");
    // The linker's noisy rows have 2% each, and together 1%. A row has the limit that the planner knows for it, and no other.
    char* const linker = qp_text("%s%s%s%s%s", start, qt_pr(10, 1), qt_ci(10, 1, 40, "success"), qt_verdict(10, 1, 30, "CLEAR", "dot"), qt_merged(10, 1, "clean"));
    char* const two = qp_text("%smeasure\t10\t%s\tbuster-ld\thello_pie-one,letter-synth_o\n", linker, qt_commit(10, 1));
    char* const quiet = qt_receipt(10, 1, "buster-ld", "hello_pie-one", "within", "1.0100", "l");
    qt_case("a noisy row of the linker", qp_text("%s%s%s", two, quiet, qt_receipt(10, 1, "buster-ld", "letter-synth_o", "within", "1.0200", "l")), none, "admit 10 ordinary");
    qt_case("one over 2%", qp_text("%s%s%s", two, quiet, qt_receipt(10, 1, "buster-ld", "letter-synth_o", "within", "1.0201", "l")), none, "refused 10 9700x");
    qt_case("an undecided one", qp_text("%s%s%s", two, quiet, qt_receipt(10, 1, "buster-ld", "letter-synth_o", "undecided", "1.0000", "l")), none, "refused 10 9700x");
    qt_case("another row at 2%", qp_text("%s%s%s", two, qt_receipt(10, 1, "buster-ld", "hello_pie-one", "within", "1.0200", "l"), qt_receipt(10, 1, "buster-ld", "letter-synth_o", "within", "1.0000", "l")), none, "refused 10 9700x");
    char* all = qp_text("%s", "");
    char* rows = qp_text("%s", "");
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(qp_noisy); i += 1)
    {
        rows = qp_text("%s%s%s", rows, i != 0u ? "," : "", qp_noisy[i]);
        all = qt_join(all, qt_receipt(10, 1, "buster-ld", qp_noisy[i], "within", "1.0150", "l"));
    }
    qt_case("all noisy rows without their mean", qp_text("%s%smeasure\t10\t%s\tbuster-ld\t%s\n", linker, all, qt_commit(10, 1), rows), none, "refused 10 9700x");
    char* const whole = qp_text("%s%smeasure\t10\t%s\tbuster-ld\t%s,together\n", linker, all, qt_commit(10, 1), rows);
    qt_case("asked for, and not there", whole, none, "refused 10 9700x");
    qt_case("over 1% together", qt_join(whole, qt_receipt(10, 1, "buster-ld", "together", "within", "1.0101", "l")), none, "refused 10 9700x");
    qt_case("within it", qt_join(whole, qt_receipt(10, 1, "buster-ld", "together", "within", "1.0100", "l")), none, "admit 10 ordinary");
}

static void qt_stacks(void)
{
    static const uint32_t all[] = { 10, 11, 12, 13 };
    const char* const none = qt_record(NULL, 0);
    char* const start = qt_join(qt_observed(), qt_apart(all, BUSTER_QP_COUNT(all)));
    char* const two = qp_text("%s%s", qt_ready(10, 1, 30), qt_ready(11, 1, 60));
    // A pull request that is more urgent and doesn't qualify keeps nobody.
    char* const red = qp_text("%s%s%s%sunmeasured\t12\t%s\tpaths\tdocs\ntask\t12\tbreakage\trun\t100\n", qt_pr(12, 1), qt_ci(12, 1, 9, "failure"), qt_verdict(12, 1, 9, "CLEAR", "dot"), qt_merged(12, 1, "clean"), qt_commit(12, 1));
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
    char* const closed = qp_text("pr\t11\t%s\t%s\tmain\tclosed\t-\ta\n", qt_commit(11, 1), qt_commit(0, 1));
    qt_case("its lower half was closed", qp_text("%s%s%s%s", start, qt_ready(10, 1, 30), stack, closed), none, "wait 10 after; refused 11 state; refused 11 ci; refused 11 ci; refused 11 review; refused 11 9700x; refused 11 main");
    const QtDirective after[] = { { 9, "after", "10", "11", 0 } };
    qt_case("the owner's order of two", qp_text("%s%s", start, two), qt_record(after, 1), "admit 11 ordinary; wait 10 after");
    qt_case("both have to be integrated then, too", qp_text("%s%s%s", start, qt_ready(10, 1, 30), qt_landed(11, 1, 50)), qt_record(after, 1), "wait 10 after");
    const QtDirective no_more[] = { { 9, "after", "10", "11", 0 }, { 8, "withdraw", "-", "1", 0 } };
    qt_case("until the owner withdraws it", qp_text("%s%s", start, two), qt_record(no_more, 2), "admit 11 ordinary; admit 10 ordinary");
    // A change of the restructuring's map: its evidence is for one main and one tree, so its candidate starts from exactly that main.
    char* const moved = qp_text("pr\t10\t%s\t%s\tmain\topen\tmap\ta\n%s%s%sunmeasured\t10\t%s\tsame-code\treceipt\n", qt_commit(10, 1), qt_commit(0, 1), qt_ci(10, 1, 70, "success"), qt_verdict(10, 1, 70, "CLEAR", "dot"), qt_merged(10, 1, "clean"), qt_commit(10, 1));
    char* const shown = qp_text("%smeasured\t10\t%s\t%s\t%s\t%s\n", moved, qt_commit(10, 1), qt_commit(0, 1), qt_commit(9, 9), qt_commit(9, 9));
    qt_case("no measured base", qt_join(start, moved), none, "refused 10 measured-base");
    qt_case("a measured base, alone", qt_join(start, shown), none, "admit 10 ordinary");
    qt_case("another base", qp_text("%s%smeasured\t10\t%s\t%s\t%s\t%s\n", start, moved, qt_commit(10, 1), qt_commit(0, 2), qt_commit(9, 9), qt_commit(9, 9)), none, "refused 10 measured-base");
    qt_case("another tree", qp_text("%s%smeasured\t10\t%s\t%s\t%s\t%s\n", start, moved, qt_commit(10, 1), qt_commit(0, 1), qt_commit(9, 9), qt_commit(9, 8)), none, "refused 10 measured-base");
    qt_case("others behind it", qp_text("%s%s%s", start, shown, qt_ready(11, 1, 30)), none, "admit 10 ordinary; admit 11 ordinary");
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
    qt_case("and used once it was in the queue", qp_text("%s%s", pair, qt_removed(11, qt_commit(11, 2), "CI_FAILURE", 40, "e1")), qt_record(priority, 1), "admit 10 ordinary; admit 11 ordinary");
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
    char* const failed = qt_join(ready, qt_removed(10, qt_commit(10, 1), "CI_FAILURE", 40, "e1"));
    qt_case("a failed candidate", failed, none, "refused 10 candidate");
    const QtDirective urgent[] = { { 5, "prioritize", "10", "-", 0 }, { 4, "resume", "10", "-", 0 } };
    qt_case("neither a priority nor a resume says why it failed", failed, qt_record(urgent, 2), "refused 10 candidate");
    char* const shown = qp_text("retry\t10\t%s\t500\ttransient\t%s\tcomment\n", qt_commit(10, 1), qt_ago(20));
    qt_case("a transient failure that somebody has confirmed", qt_join(failed, shown), none, "admit 10 ordinary");
    qt_case("a confirmation from before the failure", qp_text("%sretry\t10\t%s\t500\ttransient\t%s\tcomment\n", failed, qt_commit(10, 1), qt_ago(50)), none, "refused 10 candidate");
    qt_case("one of another head", qp_text("%sretry\t10\t%s\t500\ttransient\t%s\tcomment\n", failed, qt_commit(10, 2), qt_ago(20)), none, "refused 10 candidate");
    char* const twice = qp_text("%s%s%s", failed, shown, qt_removed(10, qt_commit(10, 1), "CI_TIMEOUT", 10, "e2"));
    qt_case("it fails again", twice, none, "refused 10 candidate");
    qt_case("a second transient failure is a loop", qp_text("%sretry\t10\t%s\t501\ttransient\t%s\tcomment\n", twice, qt_commit(10, 1), qt_ago(5)), none, "refused 10 candidate");
    qt_case("the entry before it was at fault", qp_text("%sretry\t10\t%s\t501\telsewhere\t%s\tcomment\n", twice, qt_commit(10, 1), qt_ago(5)), none, "admit 10 ordinary");
    qt_case("an older head's failure", qt_join(ready, qt_removed(10, qt_commit(10, 2), "CI_FAILURE", 40, "e1")), none, "admit 10 ordinary");
    qt_case("a failure of nobody knows which head", qt_join(ready, qt_removed(10, "-", "CI_FAILURE", 40, "e1")), none, "refused 10 candidate");
    char* const taken = qt_join(ready, qt_removed(10, qt_commit(10, 1), "MANUAL", 40, "e1"));
    qt_case("taken out on purpose", taken, none, "held 10 taken-out");
    qt_case("a priority doesn't put it back", taken, qt_record(urgent, 1), "held 10 taken-out");
    qt_case("the owner's resume does", taken, qt_record(urgent, 2), "admit 10 owner");
    const QtDirective before[] = { { 50, "resume", "10", "-", 0 } };
    qt_case("not one from before", taken, qt_record(before, 1), "held 10 taken-out");
    qt_case("a new head after that", qt_join(ready, qt_removed(10, qt_commit(10, 2), "MANUAL", 40, "e1")), none, "admit 10 ordinary");
    static const char* const unexplained[] = { "QUEUE_CLEARED", "ROLL_BACK", "BRANCH_PROTECTIONS", "GIT_TREE_INVALID", "INVALID_MERGE_COMMIT", "UNKNOWN_REMOVAL_REASON" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(unexplained); i += 1)
    {
        qt_case(unexplained[i], qt_join(ready, qt_removed(10, qt_commit(10, 1), unexplained[i], 40, "e1")), none, "held 10 taken-out");
    }
    qt_case("a conflict in the queue, and it merges now", qt_join(ready, qt_removed(10, qt_commit(10, 1), "MERGE_CONFLICT", 40, "e1")), none, "admit 10 ordinary");
    qt_case("it has landed, and the pull request reads open", qt_join(ready, qt_removed(10, qt_commit(10, 1), "MERGE", 40, "e1")), none, "refused 10 landed");
    qt_case("one event delivered twice", qp_text("%s%s%s", failed, qt_removed(10, qt_commit(10, 1), "CI_FAILURE", 40, "e1"), shown), none, "admit 10 ordinary");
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
    static const char* const wrong[] = { "pr\t010\t", "contains\t10\tabc\tdef\n", "depends\t10\t11\n", "depends\t10\t11\tstack\tmore\n", "depends\t10\t0\tstack\n", "landed\t11\t0123456789012345678901234567890123456789\t2026-13-01T00:00:00Z\n", "landed\t11\t0123456789012345678901234567890123456789\t2026-12-30T00:00:00Z\n" };
    for (uint32_t i = 0; i < BUSTER_QP_COUNT(wrong); i += 1)
    {
        qt_case(qp_text("not a fact: %.30s", wrong[i]), qt_join(ready, wrong[i][strlen(wrong[i]) - 1u] == '\n' ? wrong[i] : qp_text("%s\n", wrong[i])), none, "void");
    }
    qt_case("two heads", qp_text("%s%s", ready, qt_pr(10, 2)), none, "void");
    qt_case("a gap in the queue", qp_text("%s%s%s", ready, qt_queued(1, 20, 1, "running"), qt_queued(3, 21, 1, "running")), none, "void");
    qt_case("one place twice", qp_text("%s%s%s", ready, qt_queued(1, 20, 1, "running"), qt_queued(1, 21, 1, "running")), none, "void");
    qt_case("in the queue twice", qp_text("%s%s%s", ready, qt_queued(1, 10, 1, "running"), qt_queued(2, 10, 1, "waiting")), none, "void");
    qt_case("in the queue, and it has left since", qp_text("%s%s%s", ready, qt_queued(1, 10, 1, "running"), qt_removed(10, qt_commit(10, 1), "MANUAL", 10, "e1")), none, "void");
    qt_case("in the queue again after it had left", qp_text("%s%s%s", ready, qt_queued(1, 10, 1, "running"), qt_removed(10, qt_commit(10, 1), "MANUAL", 30, "e1")), none, "keep 10 healthy");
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
        { "an exception for every head", "1", 5, BUSTER_QP_OWNER, "operator:s", "exception\t10\tall,buster-cc,shell\t-\tr" },
        { "an exception for a whole head", "1", 5, BUSTER_QP_OWNER, "operator:s", "exception\t10\t0123456789012345678901234567890123456789\t-\tr" },
        { "an exception from the review", "1", 5, BUSTER_QP_OWNER, "operator:s", "exception\t10\t0123456789012345678901234567890123456789,review,clear\t-\tr" },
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
                const uint32_t line = 1u + qt_random(&state) % 7u;
                char* rest = text;
                char* changed = qp_text("%s", "");
                for (uint32_t k = 0; rest != NULL && *rest != 0; k += 1)
                {
                    char* const one = strsep(&rest, "\n");
                    char* const head = strstr(one, qt_commit(number, 1));
                    if (k == line && flaw % 2u == 0u && head != NULL)
                    {
                        memcpy(head, qt_commit(number, 2), 40u);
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
                facts = qt_join(facts, qt_removed(number, qt_commit(number, 1), "CI_FAILURE", 5, "e"));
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
        { "facts", qt_join(qt_observed(), qt_ready(10, 1, 30)) },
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
    return length > 0 ? bytes : qp_text("%s", "");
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
    qt_check(strstr(linker, qp_text("#define BUSTER_LINKER_TOGETHER %uu ", BUSTER_QP_TOGETHER)) != NULL, "how many have a mean", "BUSTER_LINKER_TOGETHER");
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
    qt_receipts();
    qt_stacks();
    qt_holds();
    qt_exits();
    qt_places();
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
