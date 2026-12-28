// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The nightly's failed attempts by their first failing step, and what a cooldown would have deferred (#6510). A person
// runs it: no workflow does, and it dispatches, cancels and changes nothing.
//
//   nightly-incident collect --ledger FILE --since EPOCH --until EPOCH --evidence FILE     (reads GitHub and Git)
//   nightly-incident report --ledger FILE --states FILE --evidence FILE --since EPOCH --until EPOCH [--cooldown SECONDS]
//   nightly-incident --self-test
//
// It includes the coordinator's own nightly.c, so the replay asks the same planner that dispatches, on the ledger as it
// was at each moment. The coordinator doesn't include this file and knows of no cooldown.
//
// The cooldown is a shadow of a proposal: after an ordinary probe whose build failure the verifier proves to be
// immutable, a retry of the same state against the same base waits until the cooldown ends. A log line proves nothing;
// see incident_proven. What it can't show: how the runs that would have taken the freed time would have ended.

#define main nightly_main
#include "nightly.c"
#undef main

#define BUSTER_INCIDENT_FORMAT "# buster-nightly-incident-evidence 1"
#define BUSTER_INCIDENT_FIELDS 13
#define BUSTER_INCIDENT_TEXT 512
#define BUSTER_INCIDENT_FAILURES 4096
#define BUSTER_INCIDENT_PARALLEL 8
#define BUSTER_INCIDENT_COOLDOWN 86400

// One failed attempt: its first failing step, its times, and the blobs of its state that decide its preparation.
typedef struct IncidentFailure IncidentFailure;
struct IncidentFailure
{
    uint64_t run;
    uint32_t attempt;
    uint64_t job;
    // The last allocated job's end, and the seconds that hosted and 9700X jobs were allocated.
    int64_t finished;
    uint64_t hosted;
    uint64_t native;
    char workflow[41];
    char recipe[41];
    char source[41];
    char name[BUSTER_NIGHTLY_NAME];
    char step[BUSTER_NIGHTLY_NAME];
    // What the log says: shown as advice, and never evidence.
    char message[BUSTER_INCIDENT_TEXT];
};

typedef struct IncidentEvidence IncidentEvidence;
struct IncidentEvidence
{
    IncidentFailure* items;
    uint32_t count;
};

// Immutable build failures that a person proved from the two blobs, version 1. The recipe compiles the source with the
// system's cc and no include directory, and the source includes <buster/base.h>, which only `-Isrc` finds: the compile
// can't succeed on a machine that has no such system header (#5629 fixed the recipe on main). Another recipe, source or
// step isn't this failure, whatever its log says.
typedef struct IncidentProof IncidentProof;
struct IncidentProof
{
    const char* name;
    const char* recipe;
    const char* source;
    const char* step;
};
static const IncidentProof incident_proofs[] = {
    { "missing-include-1", "06a22012e5ca2c857a43204622fe7f5678a667b5", "a0b96fc9b90172bd0cb7e69f1ac4b2c41609546b", "Verify the bundle before executing any of its programs" },
};

static const char* incident_proven(const IncidentFailure* failure)
{
    const char* name = NULL;
    for (size_t i = 0; failure != NULL && i < BUSTER_NIGHTLY_COUNT(incident_proofs); i += 1)
    {
        const IncidentProof* proof = &incident_proofs[i];
        const bool matches = strcmp(failure->recipe, proof->recipe) == 0 && strcmp(failure->source, proof->source) == 0 && strcmp(failure->step, proof->step) == 0;
        name = matches && nightly_sha(failure->workflow) && strcmp(failure->name, BUSTER_NIGHTLY_PREPARE_JOB) == 0 ? proof->name : name;
    }
    return name;
}

static const IncidentFailure* incident_find(const IncidentEvidence* evidence, const NightlyRow* row)
{
    const IncidentFailure* found = NULL;
    for (uint32_t i = 0; i < evidence->count && found == NULL; i += 1)
    {
        const IncidentFailure* item = &evidence->items[i];
        found = item->run == row->run && item->attempt == row->attempt ? item : NULL;
    }
    return found;
}

static bool incident_blob(const char* text, char* output)
{
    const bool absent = strcmp(text, "-") == 0;
    nightly_copy(output, 41, absent ? "" : text);
    return absent || nightly_sha(text);
}

// The evidence file, whole or not at all.
static bool incident_parse(IncidentEvidence* evidence, NightlyText text)
{
    size_t offset = 0;
    char line[BUSTER_NIGHTLY_LINE];
    bool line_valid = true;
    bool valid = nightly_next_line(text, &offset, line, &line_valid) && line_valid && strcmp(line, BUSTER_INCIDENT_FORMAT) == 0;
    while (valid && nightly_next_line(text, &offset, line, &line_valid))
    {
        char* fields[BUSTER_INCIDENT_FIELDS + 1];
        IncidentFailure item = { 0 };
        uint64_t attempt = 0;
        valid = line_valid && nightly_split(line, fields, BUSTER_INCIDENT_FIELDS + 1) == BUSTER_INCIDENT_FIELDS && strcmp(fields[0], "failure") == 0 && evidence->count < BUSTER_INCIDENT_FAILURES;
        valid = valid && nightly_id(fields[1], &item.run) && nightly_number(fields[2], 1000, &attempt) && attempt != 0 && nightly_number(fields[3], UINT64_MAX, &item.job);
        valid = valid && nightly_epoch(fields[4], &item.finished) && nightly_number(fields[5], 10000000, &item.hosted) && nightly_number(fields[6], 10000000, &item.native);
        valid = valid && incident_blob(fields[7], item.workflow) && incident_blob(fields[8], item.recipe) && incident_blob(fields[9], item.source);
        valid = valid && strlen(fields[10]) < sizeof(item.name) && strlen(fields[11]) < sizeof(item.step) && strlen(fields[12]) < sizeof(item.message);
        if (valid)
        {
            const NightlyRow same = { .run = item.run, .attempt = (uint32_t)attempt };
            item.attempt = (uint32_t)attempt;
            nightly_copy(item.name, sizeof(item.name), fields[10]);
            nightly_copy(item.step, sizeof(item.step), fields[11]);
            nightly_copy(item.message, sizeof(item.message), fields[12]);
            valid = incident_find(evidence, &same) == NULL;
            evidence->items[evidence->count] = item;
            evidence->count += valid;
        }
    }
    return valid;
}

// An admitted nightly attempt: a backlog or snapshot run that asked for the 9700X.
static bool incident_admitted(const NightlyRow* row)
{
    char cycle[11] = { 0 };
    bool admit = false;
    const bool requested = nightly_request(row->request, cycle, &admit) && admit;
    return (row->purpose == NIGHTLY_PURPOSE_BACKLOG || row->purpose == NIGHTLY_PURPOSE_SNAPSHOT) && (row->hardware == NIGHTLY_HARDWARE_ADMIT || requested);
}

// It took an attempt and gave neither a measurement nor a verdict on native correctness.
static bool incident_failed(const NightlyRow* row)
{
    return row->outcome == NIGHTLY_OUTCOME_FAILED || row->outcome == NIGHTLY_OUTCOME_INTERRUPTED || row->outcome == NIGHTLY_OUTCOME_INVALID;
}

static bool incident_same_pair(const NightlyRow* left, const NightlyRow* right)
{
    return strcmp(left->commit, right->commit) == 0 && strcmp(left->base, right->base) == 0;
}

// One pair on one machine and toolchain, as the ledger's host identity names them: what a cooldown holds for.
static bool incident_same_work(const NightlyRow* left, const NightlyRow* right)
{
    return incident_same_pair(left, right) && left->host[0] != 0 && strcmp(left->host, right->host) == 0;
}

// --- The replay ---

typedef struct IncidentInput IncidentInput;
struct IncidentInput
{
    const NightlyLedger* ledger;
    const NightlyStates* states;
    const IncidentEvidence* evidence;
    int64_t since;
    int64_t until;
    int64_t cooldown;
    // The first state after the C path's deletion, as in the coordinator's plan.
    const char* retired_before;
};

// What the planner admits next at one moment.
typedef struct IncidentNext IncidentNext;
struct IncidentNext
{
    bool admits;
    bool snapshot;
    // The shadow can't say: a state that is cooling against one base is also wanted against another one.
    bool unknown;
    char sha[41];
    char base[41];
};

typedef struct IncidentResult IncidentResult;
struct IncidentResult
{
    uint32_t retries;
    // Retries whose earlier failure isn't proven, or has no evidence: they keep today's schedule.
    uint32_t unproven;
    uint32_t without_evidence;
    // Proven, but the retry ran on another machine generation or toolchain, after the cooldown, or by an owner's request.
    uint32_t changed;
    uint32_t expired;
    uint32_t owner;
    uint32_t deferred;
    // Pairs with a deferred retry. Each has one retry left once its cooldown ends, so at least deferred - pairs are avoided.
    uint32_t pairs;
    // Deferred retries that in fact gave a measurement or a native verdict: what the cooldown would have cost.
    uint32_t missed;
    // Of the deferred: the planner on the day's ledger picks the very run that was dispatched.
    uint32_t reproduced;
    // Of the deferred: the snapshot's admission differs with the cooldown. Anything but 0 forbids it.
    uint32_t snapshots_changed;
    uint32_t other_work;
    // Of that work: states with the same proven failure, for which the freed time would have gone as well.
    uint32_t other_same;
    uint32_t no_work;
    uint32_t unknown_work;
    uint64_t wall;
    uint64_t native;
    uint64_t hosted;
};

// Whether a refused state is also wanted against a base that it isn't cooling against: by another unresolved span, or as
// a ready state of the backlog. `folded` are the states after a plan.
static bool incident_wanted_elsewhere(const NightlyPlanInput* plan, const NightlyStates* pristine, const NightlyStates* folded, const NightlyRow* const* refused, uint32_t refused_count)
{
    NightlyStates states = {
        .items = nightly_allocate(pristine->count, sizeof(NightlyState)),
        .count = pristine->count,
    };
    memcpy(states.items, pristine->items, pristine->count * sizeof(NightlyState));
    NightlyPlanInput input = *plan;
    input.states = &states;
    NightlyCycleState cycle = {
        .snapshot = -1,
        .spans = nightly_allocate(BUSTER_NIGHTLY_SPANS, sizeof(NightlySpan)),
    };
    nightly_fold(&input, &cycle);
    bool wanted = false;
    for (uint32_t i = 0; i < refused_count; i += 1)
    {
        const int64_t at = nightly_state_index(&states, refused[i]->commit);
        wanted = wanted || (refused[i]->base[0] != 0 && folded->items[at].status == NIGHTLY_STATUS_READY);
        for (uint32_t k = 0; k < cycle.span_count; k += 1)
        {
            const NightlySpan* span = &cycle.spans[k];
            wanted = wanted || (!span->resolved && at > span->low && at <= span->high && strcmp(states.items[span->low].sha, refused[i]->base) != 0);
        }
    }
    free(cycle.spans);
    free(states.items);
    return wanted;
}

// The planner's next admission at `now`, on what the ledger held then. `skipped` rows didn't happen. Where it picks the
// pair of a `cooled` row, that state is refused and it is asked again, so a state that cools against one base stays
// open against any other until then. The snapshot is never refused.
static IncidentNext incident_plan(const IncidentInput* input, int64_t now, const bool* skipped, const NightlyRow* const* cooled, uint32_t cooled_count)
{
    NightlyLedger ledger = nightly_ledger_new();
    NightlyFacts facts = nightly_facts_new();
    for (uint32_t i = 0; i < input->ledger->row_count; i += 1)
    {
        const NightlyRow* row = &input->ledger->rows[i];
        const bool happened = skipped == NULL || !skipped[i];
        if (happened && row->completed <= now)
        {
            ledger.rows[ledger.row_count] = *row;
            ledger.row_count += 1;
        }
        else if (happened && row->created < now && (row->purpose == NIGHTLY_PURPOSE_BACKLOG || row->purpose == NIGHTLY_PURPOSE_SNAPSHOT) && facts.run_count < BUSTER_NIGHTLY_RUNS)
        {
            NightlyRun* run = &facts.runs[facts.run_count];
            *run = (NightlyRun){
                .id = row->run,
                .attempt = row->attempt,
                .event = NIGHTLY_EVENT_DISPATCH,
                .workflow = true,
                .created = row->created,
                .updated = row->created,
                .nightly = true,
                .purpose = row->purpose,
                .admit = incident_admitted(row),
            };
            nightly_copy(run->target, sizeof(run->target), row->commit);
            nightly_copy(run->request, sizeof(run->request), row->request);
            facts.run_count += 1;
        }
    }
    for (uint32_t i = 0; i < input->ledger->cycle_count; i += 1)
    {
        const NightlyCycle* cycle = &input->ledger->cycles[i];
        if (cycle->pinned <= now)
        {
            ledger.cycles[ledger.cycle_count] = *cycle;
            ledger.cycle_count += 1;
        }
    }
    NightlyStates states = {
        .items = nightly_allocate(input->states->count, sizeof(NightlyState)),
        .count = input->states->count,
    };
    char (*refused)[41] = nightly_allocate((size_t)cooled_count + 1, sizeof(*refused));
    const NightlyRow** refused_rows = nightly_allocate((size_t)cooled_count + 1, sizeof(*refused_rows));
    uint32_t refused_count = 0;
    NightlyPlanInput plan = {
        .states = &states,
        .ledger = &ledger,
        .facts = &facts,
        .refused = refused,
        .now = now,
        // The plan's `main`, as the include renamed it.
        .nightly_main = input->states->items[input->states->count - 1].sha,
        .retired_before = input->retired_before,
        .coordinator = 1,
        .sequence = 1,
        .preparations = 3,
        .preparations_per_cycle = 40,
        .attempts = 3,
        .lease = 7200,
        .backlog_bound = 1500,
        .snapshot_bound = 1920,
        .override = "",
    };
    IncidentNext next = { 0 };
    for (bool again = true; again;)
    {
        // The plan folds into the states: a fresh copy for each.
        memcpy(states.items, input->states->items, input->states->count * sizeof(NightlyState));
        plan.refused_count = refused_count;
        char* actions = NULL;
        size_t actions_length = 0;
        char* text = NULL;
        size_t text_length = 0;
        FILE* output = open_memstream(&actions, &actions_length);
        FILE* report = open_memstream(&text, &text_length);
        if (output == NULL || report == NULL)
        {
            nightly_fatal("cannot open the plan's output", NULL);
        }
        nightly_plan(&plan, output, report);
        fclose(output);
        fclose(report);
        next = (IncidentNext){ 0 };
        for (char* line = actions; line != NULL && *line != 0;)
        {
            char* end = strchr(line, '\n');
            if (end != NULL)
            {
                *end = 0;
            }
            char* fields[8];
            if (nightly_split(line, fields, 8) == 7 && strcmp(fields[0], "would-dispatch") == 0 && strcmp(fields[2], "admit") == 0)
            {
                next.admits = true;
                next.snapshot = strcmp(fields[1], "snapshot") == 0;
                nightly_copy(next.sha, sizeof(next.sha), fields[3]);
                nightly_copy(next.base, sizeof(next.base), strcmp(fields[6], "-") == 0 ? "" : fields[6]);
            }
            line = end != NULL ? end + 1 : NULL;
        }
        free(actions);
        free(text);
        again = false;
        for (uint32_t i = 0; i < cooled_count && !again && next.admits && !next.snapshot; i += 1)
        {
            if (strcmp(cooled[i]->commit, next.sha) == 0 && strcmp(cooled[i]->base, next.base) == 0)
            {
                nightly_copy(refused[refused_count], 41, next.sha);
                refused_rows[refused_count] = cooled[i];
                refused_count += 1;
                again = true;
            }
        }
    }
    next.unknown = refused_count != 0 && !next.snapshot && incident_wanted_elsewhere(&plan, input->states, &states, refused_rows, refused_count);
    free(refused);
    free(refused_rows);
    free(states.items);
    nightly_facts_free(&facts);
    nightly_ledger_free(&ledger);
    return next;
}

static int incident_order(const void* left, const void* right)
{
    const NightlyRow* a = *(const NightlyRow* const*)left;
    const NightlyRow* b = *(const NightlyRow* const*)right;
    const int by_time = (a->created > b->created) - (a->created < b->created);
    const int by_run = (a->run > b->run) - (a->run < b->run);
    return by_time != 0 ? by_time : by_run != 0 ? by_run : (a->attempt > b->attempt) - (a->attempt < b->attempt);
}

// How the pair that the freed time would go to did: the same proven failure at any time on `row`'s machine, as its files
// don't change, or its next run's end.
static const char* incident_other(const IncidentInput* input, const IncidentNext* next, const NightlyRow* row, bool* same_failure)
{
    NightlyRow work = { 0 };
    nightly_copy(work.commit, sizeof(work.commit), next->sha);
    nightly_copy(work.base, sizeof(work.base), next->base);
    nightly_copy(work.host, sizeof(work.host), row->host);
    const NightlyRow* first = NULL;
    *same_failure = false;
    for (uint32_t i = 0; i < input->ledger->row_count; i += 1)
    {
        const NightlyRow* other = &input->ledger->rows[i];
        const bool same = incident_admitted(other) && incident_same_pair(other, &work);
        *same_failure = *same_failure || (same && incident_same_work(other, &work) && incident_failed(other) && incident_proven(incident_find(input->evidence, other)) != NULL);
        first = same && other->created > row->created && (first == NULL || other->created < first->created) ? other : first;
    }
    return *same_failure ? "has the same failure" : first == NULL ? "never ran later" : nightly_outcome_names[first->outcome];
}

static IncidentResult incident_replay(const IncidentInput* input, FILE* report)
{
    IncidentResult result = { 0 };
    const NightlyLedger* ledger = input->ledger;
    const NightlyRow** rows = nightly_allocate((size_t)ledger->row_count + 1, sizeof(*rows));
    const NightlyRow** cooled = nightly_allocate((size_t)ledger->row_count + 1, sizeof(*cooled));
    const NightlyRow** paired = nightly_allocate((size_t)ledger->row_count + 1, sizeof(*paired));
    bool* skipped = nightly_allocate((size_t)ledger->row_count + 1, sizeof(*skipped));
    uint32_t count = 0;
    for (uint32_t i = 0; i < ledger->row_count; i += 1)
    {
        if (incident_admitted(&ledger->rows[i]) || ledger->rows[i].hardware == NIGHTLY_HARDWARE_ADMIT)
        {
            rows[count] = &ledger->rows[i];
            count += 1;
        }
    }
    qsort(rows, count, sizeof(*rows), incident_order);
    fprintf(report, "| Deferred retry (UTC) | State | Against | The planner picks it | Next with the cooldown | What that did |\n| --- | --- | --- | --- | --- | --- |\n");
    for (uint32_t i = 0; i < count; i += 1)
    {
        const NightlyRow* row = rows[i];
        const NightlyRow* failure = NULL;
        // The latest attempt of this pair that the shadow let run, and that failed.
        for (uint32_t k = 0; k < i; k += 1)
        {
            const bool earlier = !skipped[rows[k] - ledger->rows] && incident_same_pair(rows[k], row) && rows[k]->completed <= row->created;
            failure = earlier ? (incident_failed(rows[k]) ? rows[k] : NULL) : failure;
        }
        const bool retry = failure != NULL && row->created >= input->since && row->created < input->until && row->purpose != NIGHTLY_PURPOSE_SNAPSHOT;
        const IncidentFailure* evidence = retry ? incident_find(input->evidence, failure) : NULL;
        const bool proven = incident_proven(evidence) != NULL && failure->purpose == NIGHTLY_PURPOSE_BACKLOG;
        const bool owner = !incident_admitted(row) || row->request[0] == 0;
        // Its machine and toolchain, which the ledger's host identity names: another one could have the header.
        const bool changed = retry && !incident_same_work(failure, row);
        const bool cooling = retry && row->created < failure->completed + input->cooldown;
        result.retries += retry;
        result.without_evidence += retry && evidence == NULL;
        result.unproven += retry && evidence != NULL && !proven;
        result.owner += retry && proven && owner;
        result.changed += retry && proven && !owner && changed;
        result.expired += retry && proven && !owner && !changed && !cooling;
        if (retry && proven && !owner && !changed && cooling)
        {
            const int64_t now = row->created;
            const IncidentNext usual = incident_plan(input, now, NULL, NULL, 0);
            skipped[row - ledger->rows] = true;
            // Every pair that is cooling now on this machine, this one among them: its latest attempt failed, proven.
            uint32_t cooled_count = 0;
            for (uint32_t k = 0; k < i; k += 1)
            {
                const NightlyRow* other = rows[k];
                const bool holds = !skipped[other - ledger->rows] && incident_failed(other) && other->purpose == NIGHTLY_PURPOSE_BACKLOG && other->completed <= now && now < other->completed + input->cooldown;
                bool latest = true;
                for (uint32_t later = k + 1; later < i; later += 1)
                {
                    latest = latest && (skipped[rows[later] - ledger->rows] || !incident_same_pair(rows[later], other) || rows[later]->completed > now);
                }
                if (holds && latest && strcmp(other->host, row->host) == 0 && incident_proven(incident_find(input->evidence, other)) != NULL)
                {
                    cooled[cooled_count] = other;
                    cooled_count += 1;
                }
            }
            const IncidentNext with = incident_plan(input, now, skipped, cooled, cooled_count);
            const bool reproduced = usual.admits && !usual.snapshot && strcmp(usual.sha, row->commit) == 0 && strcmp(usual.base, row->base) == 0;
            const bool snapshot_same = usual.snapshot == with.snapshot && (!usual.snapshot || (strcmp(usual.sha, with.sha) == 0 && strcmp(usual.base, with.base) == 0));
            const IncidentFailure* spent = incident_find(input->evidence, row);
            bool known = false;
            for (uint32_t k = 0; k < result.pairs; k += 1)
            {
                known = known || incident_same_pair(paired[k], row);
            }
            if (!known)
            {
                paired[result.pairs] = row;
                result.pairs += 1;
            }
            result.deferred += 1;
            result.missed += !incident_failed(row);
            result.reproduced += reproduced;
            result.snapshots_changed += !snapshot_same;
            result.unknown_work += with.unknown;
            result.other_work += with.admits && !with.unknown;
            result.no_work += !with.admits && !with.unknown;
            result.wall += (uint64_t)((spent != NULL && spent->finished > row->created ? spent->finished : row->completed) - row->created);
            result.native += spent != NULL ? spent->native : 0;
            result.hosted += spent != NULL ? spent->hosted : 0;
            char when[32];
            const time_t created = (time_t)row->created;
            struct tm parts;
            strftime(when, sizeof(when), "%d %b %H:%M", gmtime_r(&created, &parts));
            fprintf(report, "| [%s](https://github.com/buster14a/buster/actions/runs/%llu/attempts/%u) | `%.12s` | `%.12s` | %s | ", when, (unsigned long long)row->run, row->attempt, row->commit, row->base[0] != 0 ? row->base : "first parent", reproduced ? "yes" : "no");
            if (with.unknown)
            {
                fprintf(report, "unknown: a cooling state is also wanted against another base | |\n");
            }
            else if (with.admits)
            {
                bool same_failure = false;
                fprintf(report, "%s `%.12s` against `%.12s` | %s |\n", with.snapshot ? "snapshot" : with.base[0] != 0 ? "probe" : "backlog", with.sha, with.base[0] != 0 ? with.base : "first parent", incident_other(input, &with, row, &same_failure));
                result.other_same += same_failure;
            }
            else
            {
                fprintf(report, "nothing | |\n");
            }
        }
    }
    free(rows);
    free(cooled);
    free(paired);
    free(skipped);
    return result;
}

// --- The report ---

static void incident_time(char* output, size_t capacity, int64_t epoch)
{
    const time_t seconds = (time_t)epoch;
    struct tm parts;
    strftime(output, capacity, "%Y-%m-%d %H:%M", gmtime_r(&seconds, &parts));
}

static bool incident_same_group(const IncidentFailure* left, const IncidentFailure* right)
{
    return strcmp(left->name, right->name) == 0 && strcmp(left->step, right->step) == 0 && strcmp(left->message, right->message) == 0;
}

static const NightlyRow* incident_row(const NightlyLedger* ledger, const IncidentFailure* failure)
{
    const NightlyRow* found = NULL;
    for (uint32_t i = 0; i < ledger->row_count && found == NULL; i += 1)
    {
        const NightlyRow* row = &ledger->rows[i];
        found = row->run == failure->run && row->attempt == failure->attempt ? row : NULL;
    }
    return found;
}

// The attempts that the report is about. Evidence from before them is the replay's history alone.
static bool incident_reported(const IncidentInput* input, const NightlyRow* row)
{
    return row != NULL && row->created >= input->since && row->created < input->until;
}

// One incident: the failures with `first`'s step and message, whose totals and states it prints.
static void incident_group(const IncidentInput* input, const IncidentFailure* first, FILE* report)
{
    const IncidentEvidence* evidence = input->evidence;
    const NightlyRow** members = nightly_allocate((size_t)evidence->count + 1, sizeof(*members));
    uint32_t count = 0;
    uint32_t proven = 0;
    uint64_t native = 0;
    uint64_t hosted = 0;
    bool one_input = true;
    bool one_host = true;
    for (const IncidentFailure* item = first; item < evidence->items + evidence->count; item += 1)
    {
        const NightlyRow* row = incident_same_group(first, item) ? incident_row(input->ledger, item) : NULL;
        if (incident_reported(input, row))
        {
            // The first may be from before the time asked for.
            first = count == 0 ? item : first;
            members[count] = row;
            count += 1;
            proven += incident_proven(item) != NULL;
            native += item->native;
            hosted += item->hosted;
            one_input = one_input && strcmp(item->workflow, first->workflow) == 0 && strcmp(item->recipe, first->recipe) == 0 && strcmp(item->source, first->source) == 0;
            one_host = one_host && strcmp(row->host, members[0]->host) == 0;
        }
    }
    qsort(members, count, sizeof(*members), incident_order);
    uint32_t states = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        bool seen = false;
        for (uint32_t k = 0; k < i; k += 1)
        {
            seen = seen || strcmp(members[k]->commit, members[i]->commit) == 0;
        }
        states += !seen;
    }
    if (count != 0)
    {
        char from[32];
        char to[32];
        incident_time(from, sizeof(from), members[0]->created);
        incident_time(to, sizeof(to), members[count - 1]->created);
        fprintf(report, "### %s\n\n", first->step);
        fprintf(report, "%u attempt%s on %u state%s, from %s to %s UTC. %.1f minutes of 9700X jobs, %.1f of hosted ones.\n\n", count, count == 1 ? "" : "s", states, states == 1 ? "" : "s", from, to, (double)native / 60, (double)hosted / 60);
        fprintf(report, "- Job: %s\n", first->name);
        fprintf(report, "- Its log says, as advice alone: `%s`\n", first->message[0] != 0 ? first->message : "nothing readable");
        fprintf(report, "- Cause: %s\n", proven == count ? "proven from the state's own files, immutable" : proven == 0 ? "not proven, so its retries keep today's schedule" : "proven for some of the attempts alone");
        if (one_input && first->recipe[0] != 0)
        {
            fprintf(report, "- Inputs: the same in every attempt: workflow `%.12s`, bundle recipe `%.12s`, capability source `%.12s`\n", first->workflow, first->recipe, first->source);
        }
        else
        {
            fprintf(report, "- Inputs: %s\n", one_input ? "no hosted bundle" : "not the same in every attempt");
        }
        fprintf(report, "- Machine: %s\n\n", one_host ? (members[0]->host[0] != 0 ? members[0]->host : "none recorded") : "more than one recorded identity");
        fprintf(report, "| State | Against | Attempts |\n| --- | --- | --- |\n");
        for (uint32_t i = 0; i < count; i += 1)
        {
            bool seen = false;
            for (uint32_t k = 0; k < i; k += 1)
            {
                seen = seen || incident_same_pair(members[k], members[i]);
            }
            if (!seen)
            {
                fprintf(report, "| `%.12s` | %s%.12s%s |", members[i]->commit, members[i]->base[0] != 0 ? "`" : "", members[i]->base[0] != 0 ? members[i]->base : "first parent", members[i]->base[0] != 0 ? "`" : "");
                for (uint32_t k = i; k < count; k += 1)
                {
                    if (incident_same_pair(members[k], members[i]))
                    {
                        fprintf(report, " [%llu](https://github.com/buster14a/buster/actions/runs/%llu/attempts/%u)", (unsigned long long)members[k]->run, (unsigned long long)members[k]->run, members[k]->attempt);
                    }
                }
                fprintf(report, " |\n");
            }
        }
        fprintf(report, "\n");
    }
    free(members);
}

// The spans that the failures' bases hang on, as the coordinator's own fold has them at the end of the time looked at.
static void incident_spans(const IncidentInput* input, FILE* report)
{
    NightlyLedger ledger = nightly_ledger_new();
    for (uint32_t i = 0; i < input->ledger->row_count; i += 1)
    {
        if (input->ledger->rows[i].completed <= input->until)
        {
            ledger.rows[ledger.row_count] = input->ledger->rows[i];
            ledger.row_count += 1;
        }
    }
    NightlyFacts facts = nightly_facts_new();
    NightlyStates states = {
        .items = nightly_allocate(input->states->count, sizeof(NightlyState)),
        .count = input->states->count,
    };
    memcpy(states.items, input->states->items, input->states->count * sizeof(NightlyState));
    const NightlyPlanInput plan = {
        .states = &states,
        .ledger = &ledger,
        .facts = &facts,
        .now = input->until,
        .retired_before = input->retired_before,
        .attempts = 3,
    };
    NightlyCycleState cycle = {
        .snapshot = -1,
        .spans = nightly_allocate(BUSTER_NIGHTLY_SPANS, sizeof(NightlySpan)),
    };
    nightly_fold(&plan, &cycle);
    fprintf(report, "## Spans these attempts probed\n\n");
    uint32_t shown = 0;
    for (uint32_t i = 0; i < cycle.span_count; i += 1)
    {
        const NightlySpan* span = &cycle.spans[i];
        uint32_t probes = 0;
        for (uint32_t k = 0; k < input->evidence->count; k += 1)
        {
            const NightlyRow* row = incident_row(&ledger, &input->evidence->items[k]);
            const int64_t at = incident_reported(input, row) && row->purpose == NIGHTLY_PURPOSE_BACKLOG && row->base[0] != 0 ? nightly_state_index(&states, row->commit) : -1;
            const int64_t base = at >= 0 ? nightly_state_index(&states, row->base) : -1;
            probes += base >= span->base && at > base && at <= span->top;
        }
        if (probes != 0)
        {
            const double hours = (double)(input->until - states.items[span->base + 1].committed) / 3600;
            fprintf(report, "- `%.12s`..`%.12s`, [its pair](https://github.com/buster14a/buster/actions/runs/%llu): %u failed probe attempts, %s, its oldest state %.1f hours old at the end.\n", states.items[span->base].sha, states.items[span->top].sha, (unsigned long long)span->run, probes, span->resolved ? "since resolved, or narrowed as far as a probe can" : "unresolved", hours);
            shown += 1;
        }
    }
    fprintf(report, "%s\n", shown == 0 ? "None.\n" : "");
    free(cycle.spans);
    free(states.items);
    nightly_facts_free(&facts);
    nightly_ledger_free(&ledger);
}

static IncidentResult incident_report(const IncidentInput* input, FILE* report)
{
    char from[32];
    char to[32];
    incident_time(from, sizeof(from), input->since);
    incident_time(to, sizeof(to), input->until);
    fprintf(report, "# The nightly's failed attempts, %s to %s UTC\n\n## By first failing step\n\n", from, to);
    const IncidentEvidence* evidence = input->evidence;
    for (uint32_t i = 0; i < evidence->count; i += 1)
    {
        bool seen = false;
        for (uint32_t k = 0; k < i; k += 1)
        {
            seen = seen || incident_same_group(&evidence->items[k], &evidence->items[i]);
        }
        if (!seen)
        {
            incident_group(input, &evidence->items[i], report);
        }
    }
    incident_spans(input, report);
    fprintf(report, "## Replay of a cooldown of %.1f hours\n\nA shadow: nothing was or is scheduled by it.\n\n", (double)input->cooldown / 3600);
    const IncidentResult result = incident_replay(input, report);
    fprintf(report, "\n| | |\n| --- | ---: |\n");
    fprintf(report, "| Retries after a failed attempt of the same pair | %u |\n", result.retries);
    fprintf(report, "| Kept: the failure isn't proven, or has no evidence | %u |\n", result.unproven + result.without_evidence);
    fprintf(report, "| Kept: another machine or toolchain | %u |\n", result.changed);
    fprintf(report, "| Kept: the cooldown was over | %u |\n", result.expired);
    fprintf(report, "| Kept: an owner asked for it | %u |\n", result.owner);
    fprintf(report, "| **Deferred** | **%u** |\n", result.deferred);
    fprintf(report, "| Avoided for good: at least, at most | %u, %u |\n", result.deferred - result.pairs, result.deferred);
    fprintf(report, "| Deferred although it gave a result (must be 0) | %u |\n", result.missed);
    fprintf(report, "| Snapshot admissions changed (must be 0) | %u |\n", result.snapshots_changed);
    fprintf(report, "| Deferred retries that today's planner picks again on that moment's ledger | %u |\n", result.reproduced);
    fprintf(report, "| Other work was ready in their place | %u |\n", result.other_work);
    fprintf(report, "| What would take their place is unknown | %u |\n", result.unknown_work);
    fprintf(report, "| Of that work, a pair with the same failure | %u |\n", result.other_same);
    fprintf(report, "| Minutes from their dispatch to their last job's end | %.1f |\n", (double)result.wall / 60);
    fprintf(report, "| Minutes of their 9700X jobs | %.1f |\n", (double)result.native / 60);
    fprintf(report, "| Minutes of their hosted jobs | %.1f |\n", (double)result.hosted / 60);
    fprintf(report, "\nA pair keeps one retry once its cooldown ends, so one deferred retry of each pair may only be late. The replay can't tell how the work in the freed time would have ended: the last column of the table says how that pair itself did.\n");
    return result;
}

// --- Collection: read-only calls of gh and git ---

typedef struct IncidentCall IncidentCall;
struct IncidentCall
{
    const NightlyRow* row;
    FILE* pipe;
    IncidentFailure failure;
    bool valid;
};

// All of a command's output, or false. The commands are this file's own: every value put into one is a number or a SHA.
static bool incident_drain(FILE* pipe, char** output)
{
    size_t length = 0;
    size_t capacity = 1 << 16;
    char* data = nightly_allocate(capacity, 1);
    size_t got = 0;
    while (pipe != NULL && (got = fread(data + length, 1, capacity - length - 1, pipe)) != 0)
    {
        length += got;
        if (capacity - length < 2)
        {
            char* larger = nightly_allocate(capacity * 2, 1);
            memcpy(larger, data, length);
            free(data);
            data = larger;
            capacity *= 2;
        }
    }
    data[length] = 0;
    *output = data;
    return pipe != NULL && pclose(pipe) == 0;
}

static FILE* incident_start(const char* format, unsigned long long number, unsigned int attempt)
{
    char command[2048];
    const char* at = strstr(format, "RUN");
    snprintf(command, sizeof(command), "%.*s%llu", (int)(at - format), format, number);
    const char* rest = at + 3;
    const char* second = strstr(rest, "ATTEMPT");
    const size_t used = strlen(command);
    if (second != NULL)
    {
        snprintf(command + used, sizeof(command) - used, "%.*s%u%s", (int)(second - rest), rest, attempt, second + 7);
    }
    else
    {
        snprintf(command + used, sizeof(command) - used, "%s", rest);
    }
    return popen(command, "r");
}

// A log's first compiler error, or else its first error line: without its time, its colors and the runner's directory.
static void incident_message(const char* log, char* output, size_t capacity)
{
    output[0] = 0;
    for (uint32_t pass = 0; pass < 2 && output[0] == 0; pass += 1)
    {
        for (const char* line = log; line != NULL && *line != 0 && output[0] == 0;)
        {
            const size_t length = strcspn(line, "\n");
            const char* space = memchr(line, ' ', length);
            char text[2048];
            snprintf(text, sizeof(text), "%.*s", (int)(space != NULL ? length - (size_t)(space + 1 - line) : 0), space != NULL ? space + 1 : "");
            const bool script = strchr(text, '\033') != NULL;
            const char* directory = strstr(text, "/_work/buster/buster/");
            const char* start = directory != NULL ? directory + strlen("/_work/buster/buster/") : strncmp(text, "##[error]", 9) == 0 ? text + 9 : text;
            if (!script && strstr(text, pass == 0 ? " error: " : "##[error]") != NULL)
            {
                nightly_sanitize(start, output, capacity);
                // It is shown between code marks, where a colon starts no command.
                for (size_t i = 0; output[i] != 0; i += 1)
                {
                    output[i] = start[i] == ':' ? ':' : output[i];
                }
            }
            line = line[length] != 0 ? line + length + 1 : NULL;
        }
    }
}

static void incident_state_blob(const char* sha, const char* before, const char* now, char* output)
{
    char command[512];
    char* text = NULL;
    snprintf(command, sizeof(command), "git rev-parse -q --verify '%s:%s' 2> /dev/null || git rev-parse -q --verify '%s:%s' 2> /dev/null", sha, now, sha, before);
    const bool found = incident_drain(popen(command, "r"), &text);
    text[strcspn(text, "\n")] = 0;
    nightly_copy(output, 41, found && nightly_sha(text) ? text : "-");
    free(text);
}

// The jobs of one attempt as `ID TAB CONCLUSION TAB SECONDS TAB END TAB 1 if the 9700X's TAB NAME TAB STEP TAB STEP END`.
static bool incident_jobs(IncidentCall* call, const char* text)
{
    size_t offset = 0;
    const NightlyText input = { .data = (char*)text, .length = strlen(text) };
    char line[BUSTER_NIGHTLY_LINE];
    bool valid = true;
    int64_t first = INT64_MAX;
    uint32_t jobs = 0;
    uint64_t total = UINT64_MAX;
    IncidentFailure* failure = &call->failure;
    while (valid && nightly_next_line(input, &offset, line, &valid))
    {
        char* fields[9];
        const size_t count = nightly_split(line, fields, 9);
        uint64_t id = 0;
        uint64_t seconds = 0;
        int64_t end = 0;
        int64_t step_end = 0;
        if (count == 2 && strcmp(fields[0], "total") == 0)
        {
            valid = nightly_number(fields[1], 100, &total);
            continue;
        }
        valid = count == 8 && nightly_id(fields[0], &id) && nightly_number(fields[2], 1000000, &seconds) && nightly_epoch(fields[3], &end) && nightly_epoch(fields[7], &step_end);
        jobs += 1;
        const bool ran = valid && strcmp(fields[1], "skipped") != 0;
        if (ran)
        {
            failure->finished = end > failure->finished ? end : failure->finished;
            failure->native += strcmp(fields[4], "1") == 0 ? seconds : 0;
            failure->hosted += strcmp(fields[4], "1") == 0 ? 0 : seconds;
        }
        const bool failed = ran && strcmp(fields[1], "success") != 0;
        if (failed && step_end < first)
        {
            first = step_end;
            failure->job = id;
            nightly_copy(failure->name, sizeof(failure->name), fields[5]);
            nightly_copy(failure->step, sizeof(failure->step), fields[6]);
        }
    }
    return valid && total == jobs;
}

static int incident_collect(int argc, char** argv)
{
    static const char jobs_command[] =
        "gh api 'repos/buster14a/buster/actions/runs/RUN/attempts/ATTEMPT/jobs?per_page=100' --jq '"
        "([\"total\", (.total_count | tostring)] | @tsv), (.jobs[] | "
        "([.steps[]? | select(.conclusion != null and .conclusion != \"success\" and .conclusion != \"skipped\")][0]) as $step | "
        "((.completed_at // .started_at) | fromdateiso8601) as $end | "
        "[.id, (.conclusion // \"-\"), ([$end - (.started_at | fromdateiso8601), 0] | max), $end, "
        "(if (.labels | index(\"self-hosted\")) then 1 else 0 end), .name, ($step.name // \"no failing step\"), "
        "(($step.completed_at // .completed_at // .started_at) | fromdateiso8601)] | map(tostring) | @tsv)'";
    static const char log_command[] = "gh api repos/buster14a/buster/actions/jobs/RUN/logs 2> /dev/null";
    NightlyLedger ledger = nightly_load_ledger(nightly_required(argc, argv, "--ledger"));
    const int64_t since = nightly_option_epoch(argc, argv, "--since");
    const int64_t until = nightly_option_epoch(argc, argv, "--until");
    const NightlyRow** rows = nightly_allocate((size_t)ledger.row_count + 1, sizeof(*rows));
    uint32_t count = 0;
    for (uint32_t i = 0; i < ledger.row_count; i += 1)
    {
        const NightlyRow* row = &ledger.rows[i];
        if (incident_admitted(row) && row->outcome != NIGHTLY_OUTCOME_COMPLETE && row->created >= since && row->created < until)
        {
            rows[count] = row;
            count += 1;
        }
    }
    qsort(rows, count, sizeof(*rows), incident_order);
    if (count > BUSTER_INCIDENT_FAILURES)
    {
        nightly_fatal("too many failed attempts", NULL);
    }
    FILE* output = fopen(nightly_required(argc, argv, "--evidence"), "wb");
    if (output == NULL)
    {
        nightly_fatal("cannot write the evidence", NULL);
    }
    fprintf(output, "%s\n", BUSTER_INCIDENT_FORMAT);
    uint32_t unreadable = 0;
    for (uint32_t at = 0; at < count; at += BUSTER_INCIDENT_PARALLEL)
    {
        IncidentCall calls[BUSTER_INCIDENT_PARALLEL] = { 0 };
        const uint32_t batch = count - at < BUSTER_INCIDENT_PARALLEL ? count - at : BUSTER_INCIDENT_PARALLEL;
        for (uint32_t i = 0; i < batch; i += 1)
        {
            calls[i].row = rows[at + i];
            calls[i].pipe = incident_start(jobs_command, calls[i].row->run, calls[i].row->attempt);
        }
        for (uint32_t i = 0; i < batch; i += 1)
        {
            char* text = NULL;
            const bool read = incident_drain(calls[i].pipe, &text);
            calls[i].valid = incident_jobs(&calls[i], text) && read && calls[i].failure.job != 0;
            free(text);
        }
        for (uint32_t i = 0; i < batch; i += 1)
        {
            calls[i].pipe = calls[i].valid ? incident_start(log_command, calls[i].failure.job, 0) : NULL;
        }
        for (uint32_t i = 0; i < batch; i += 1)
        {
            IncidentFailure* failure = &calls[i].failure;
            const NightlyRow* row = calls[i].row;
            unreadable += !calls[i].valid;
            if (calls[i].valid)
            {
                char* text = NULL;
                (void)incident_drain(calls[i].pipe, &text);
                incident_message(text, failure->message, sizeof(failure->message));
                free(text);
                incident_state_blob(row->commit, BUSTER_NIGHTLY_WORKFLOW, BUSTER_NIGHTLY_WORKFLOW, failure->workflow);
                incident_state_blob(row->commit, "tools/ci/zen5-bundle.c", "src/buster/tools/ci/zen5-bundle.c", failure->recipe);
                incident_state_blob(row->commit, "tools/ci/zen5-capabilities.c", "src/buster/tools/ci/zen5-capabilities.c", failure->source);
                fprintf(output, "failure\t%llu\t%u\t%llu\t%lld\t%llu\t%llu\t%s\t%s\t%s\t%s\t%s\t%s\n", (unsigned long long)row->run, row->attempt, (unsigned long long)failure->job, (long long)failure->finished, (unsigned long long)failure->hosted, (unsigned long long)failure->native, failure->workflow, failure->recipe, failure->source, failure->name, failure->step, failure->message[0] != 0 ? failure->message : "-");
            }
            else
            {
                fprintf(stderr, "nightly-incident: the jobs of run %llu, attempt %u, can't be read, so its retries stay unproven\n", (unsigned long long)row->run, row->attempt);
            }
        }
    }
    const bool written = fclose(output) == 0;
    printf("%u attempts, %u unreadable\n", count, unreadable);
    free(rows);
    nightly_ledger_free(&ledger);
    return written && unreadable == 0 ? 0 : 1;
}

static int incident_command_report(int argc, char** argv)
{
    NightlyLedger ledger = nightly_load_ledger(nightly_required(argc, argv, "--ledger"));
    NightlyStates states = nightly_load_states(nightly_required(argc, argv, "--states"));
    IncidentEvidence evidence = {
        .items = nightly_allocate(BUSTER_INCIDENT_FAILURES, sizeof(IncidentFailure)),
    };
    NightlyText text = nightly_read(nightly_required(argc, argv, "--evidence"));
    if (!incident_parse(&evidence, text))
    {
        nightly_fatal("invalid evidence", NULL);
    }
    free(text.data);
    const IncidentInput input = {
        .ledger = &ledger,
        .states = &states,
        .evidence = &evidence,
        .since = nightly_option_epoch(argc, argv, "--since"),
        .until = nightly_option_epoch(argc, argv, "--until"),
        .cooldown = (int64_t)nightly_option_number(argc, argv, "--cooldown", BUSTER_INCIDENT_COOLDOWN, 30 * 86400),
        .retired_before = BUSTER_NIGHTLY_RETIRED_BEFORE,
    };
    const IncidentResult result = incident_report(&input, stdout);
    free(evidence.items);
    free(states.items);
    nightly_ledger_free(&ledger);
    return result.missed == 0 && result.snapshots_changed == 0 ? 0 : 1;
}

// --- The self-test ---

typedef struct IncidentFixture IncidentFixture;
struct IncidentFixture
{
    NightlyScenario* scenario;
    IncidentEvidence evidence;
    int64_t cooldown;
    // 02:00 of the fixture's night.
    int64_t night;
    // When the report begins, after that.
    int64_t since;
};

// Tonight's pair of states 2 and 10 moved, so the planner probes state 6 against 2.
static IncidentFixture incident_fixture(void)
{
    const int64_t night = nightly_test_madrid(2026, 11, 4, 2, 0);
    IncidentFixture fixture = {
        .scenario = nightly_scenario_moved(night - 40 * 3600, "case:time"),
        .evidence = {
            .items = nightly_allocate(16, sizeof(IncidentFailure)),
        },
        .cooldown = BUSTER_INCIDENT_COOLDOWN,
        .night = night,
    };
    return fixture;
}

static void incident_fixture_free(IncidentFixture* fixture)
{
    nightly_scenario_free(fixture->scenario);
    free(fixture->evidence.items);
}

// An attempt at state 6 against state 2, `minute` minutes into the night and five long, with the proven failure's evidence.
static NightlyRow* incident_attempt(IncidentFixture* fixture, uint64_t run, uint32_t minute, NightlyOutcome outcome)
{
    char request[BUSTER_NIGHTLY_TOKEN];
    snprintf(request, sizeof(request), "20261104.900.%llu.admit", (unsigned long long)run);
    NightlyRow* row = nightly_scenario_probe(fixture->scenario, run, 6, 2, request, "");
    row->plain = NIGHTLY_PLAIN_NONE;
    row->outcome = outcome;
    row->created = fixture->night + (int64_t)minute * 60;
    row->completed = row->created + 300;
    nightly_copy(row->host, sizeof(row->host), "9700X/gcc-16");
    if (outcome == NIGHTLY_OUTCOME_FAILED)
    {
        IncidentFailure* failure = &fixture->evidence.items[fixture->evidence.count];
        *failure = (IncidentFailure){
            .run = run,
            .attempt = 1,
            .job = run * 10,
            .finished = row->completed + 60,
            .hosted = 180,
            .native = 30,
        };
        nightly_test_sha(7, failure->workflow);
        nightly_copy(failure->recipe, sizeof(failure->recipe), incident_proofs[0].recipe);
        nightly_copy(failure->source, sizeof(failure->source), incident_proofs[0].source);
        nightly_copy(failure->step, sizeof(failure->step), incident_proofs[0].step);
        nightly_copy(failure->name, sizeof(failure->name), BUSTER_NIGHTLY_PREPARE_JOB);
        nightly_copy(failure->message, sizeof(failure->message), "zen5-capabilities.c:26:10: fatal error: buster/base.h: No such file or directory");
        fixture->evidence.count += 1;
    }
    return row;
}

static IncidentResult incident_run(const IncidentFixture* fixture, char** text)
{
    const IncidentInput input = {
        .ledger = &fixture->scenario->ledger,
        .states = &fixture->scenario->states,
        .evidence = &fixture->evidence,
        .since = fixture->night + fixture->since,
        .until = fixture->night + 6 * 3600,
        .cooldown = fixture->cooldown,
    };
    size_t length = 0;
    FILE* report = open_memstream(text, &length);
    const IncidentResult result = incident_report(&input, report);
    fclose(report);
    return result;
}

typedef enum IncidentCase IncidentCase;
enum IncidentCase
{
    INCIDENT_CASE_PROVEN,
    INCIDENT_CASE_SHORT_COOLDOWN,
    INCIDENT_CASE_FALSE_MATCH,
    INCIDENT_CASE_TRANSIENT,
    INCIDENT_CASE_CHANGED_MACHINE,
    INCIDENT_CASE_NATIVE_FAILURE,
    INCIDENT_CASE_LATER_RECOVERY,
    INCIDENT_CASE_WRONG_PROOF,
    INCIDENT_CASE_IN_FLIGHT,
    INCIDENT_CASE_STALE_LISTING,
    INCIDENT_CASE_OWNER,
    INCIDENT_CASE_OTHER_BASE,
    INCIDENT_CASE_DUE_SNAPSHOT,
    INCIDENT_CASE_OTHER_STATE_BASE,
    INCIDENT_CASE_OTHER_STATE_MACHINE,
    INCIDENT_CASE_OTHER_STATE_COOLING,
    INCIDENT_CASE_OTHER_STATE_RECOVERED,
    INCIDENT_CASE_WANTED_TWICE,
    INCIDENT_CASE_WIDE_EVIDENCE,
    INCIDENT_CASE_COUNT
};

// `retries` through `reproduced` are the result's fields.
typedef struct IncidentExpected IncidentExpected;
struct IncidentExpected
{
    const char* name;
    uint32_t retries;
    uint32_t deferred;
    uint32_t missed;
    uint32_t reproduced;
    uint32_t other_work;
    // What the replay's text has: the state and base that take the freed time.
    const char* next;
};

static int incident_self_test(void)
{
    static const IncidentExpected expected[INCIDENT_CASE_COUNT] = {
        [INCIDENT_CASE_PROVEN] = { "both retries of a proven failure are deferred, for other work", 2, 2, 0, 2, 2, NULL },
        [INCIDENT_CASE_SHORT_COOLDOWN] = { "a retry after the cooldown runs", 2, 1, 0, 1, 1, NULL },
        [INCIDENT_CASE_FALSE_MATCH] = { "the same log line from another recipe defers nothing", 2, 0, 0, 0, 0, NULL },
        [INCIDENT_CASE_TRANSIENT] = { "another step's failure defers nothing", 2, 0, 0, 0, 0, NULL },
        [INCIDENT_CASE_CHANGED_MACHINE] = { "a retry on a changed machine runs", 1, 0, 0, 0, 0, NULL },
        [INCIDENT_CASE_NATIVE_FAILURE] = { "failed native correctness is a verdict and starts no cooldown", 0, 0, 0, 0, 0, NULL },
        [INCIDENT_CASE_LATER_RECOVERY] = { "a recovery after the cooldown isn't missed", 2, 1, 0, 1, 1, NULL },
        [INCIDENT_CASE_WRONG_PROOF] = { "a deferred retry that gave a result is counted against the cooldown", 1, 1, 1, 1, 1, NULL },
        [INCIDENT_CASE_IN_FLIGHT] = { "nothing is admitted beside a run in flight", 1, 1, 0, 0, 0, NULL },
        [INCIDENT_CASE_STALE_LISTING] = { "a failure without evidence defers nothing", 2, 0, 0, 0, 0, NULL },
        [INCIDENT_CASE_OWNER] = { "an owner's retry runs", 1, 0, 0, 0, 0, NULL },
        [INCIDENT_CASE_OTHER_BASE] = { "the same state against another base is no retry", 0, 0, 0, 0, 0, NULL },
        [INCIDENT_CASE_DUE_SNAPSHOT] = { "a due snapshot goes first, even where its own state is cooling", 1, 1, 0, 0, 1, NULL },
        [INCIDENT_CASE_OTHER_STATE_BASE] = { "a state cooling against another base is still the next work", 1, 1, 0, 1, 1, "probe `000003ed" },
        [INCIDENT_CASE_OTHER_STATE_MACHINE] = { "a state that failed on another machine is still the next work", 1, 1, 0, 1, 1, "probe `000003ed" },
        [INCIDENT_CASE_OTHER_STATE_COOLING] = { "a second state cooling against the same base isn't", 1, 1, 0, 1, 1, "probe `000003ef" },
        [INCIDENT_CASE_OTHER_STATE_RECOVERED] = { "a state that later gave a result is cooling no more", 1, 1, 0, 0, 1, "` against `000003ed" },
        [INCIDENT_CASE_WANTED_TWICE] = { "a cooling state wanted against two bases makes the next work unknown", 1, 1, 0, 1, 0, "unknown: a cooling state" },
        [INCIDENT_CASE_WIDE_EVIDENCE] = { "evidence from before the report is history alone", 2, 2, 0, 2, 2, "2 attempts on 1 state," },
    };
    NightlyTest test = { 0 };
    nightly_quiet = true;
    for (uint32_t i = 0; i < INCIDENT_CASE_COUNT; i += 1)
    {
        IncidentFixture fixture = incident_fixture();
        NightlyLedger* ledger = &fixture.scenario->ledger;
        incident_attempt(&fixture, 401, 5, i == INCIDENT_CASE_NATIVE_FAILURE ? NIGHTLY_OUTCOME_BLOCKED_NATIVE : NIGHTLY_OUTCOME_FAILED);
        const bool one = i == INCIDENT_CASE_NATIVE_FAILURE || i == INCIDENT_CASE_CHANGED_MACHINE || i == INCIDENT_CASE_WRONG_PROOF || i == INCIDENT_CASE_IN_FLIGHT || i == INCIDENT_CASE_OWNER || i == INCIDENT_CASE_OTHER_BASE || i == INCIDENT_CASE_DUE_SNAPSHOT || (i >= INCIDENT_CASE_OTHER_STATE_BASE && i <= INCIDENT_CASE_WANTED_TWICE);
        fixture.since = i == INCIDENT_CASE_WIDE_EVIDENCE ? 600 : 0;
        NightlyRow* second = incident_attempt(&fixture, 402, 15, i == INCIDENT_CASE_WRONG_PROOF ? NIGHTLY_OUTCOME_COMPLETE : NIGHTLY_OUTCOME_FAILED);
        if (!one)
        {
            incident_attempt(&fixture, 403, 45, i == INCIDENT_CASE_LATER_RECOVERY ? NIGHTLY_OUTCOME_COMPLETE : NIGHTLY_OUTCOME_FAILED);
        }
        fixture.cooldown = i == INCIDENT_CASE_SHORT_COOLDOWN || i == INCIDENT_CASE_LATER_RECOVERY ? 1200 : fixture.cooldown;
        for (uint32_t k = 0; k < fixture.evidence.count; k += 1)
        {
            IncidentFailure* failure = &fixture.evidence.items[k];
            if (i == INCIDENT_CASE_FALSE_MATCH)
            {
                nightly_test_sha(8, failure->recipe);
            }
            else if (i == INCIDENT_CASE_TRANSIENT)
            {
                nightly_copy(failure->step, sizeof(failure->step), "Download the immutable product");
            }
        }
        if (i == INCIDENT_CASE_CHANGED_MACHINE)
        {
            nightly_copy(second->host, sizeof(second->host), "9700X/gcc-17");
        }
        else if (i == INCIDENT_CASE_STALE_LISTING)
        {
            fixture.evidence.count = 0;
        }
        else if (i == INCIDENT_CASE_OWNER)
        {
            second->request[0] = 0;
        }
        else if (i == INCIDENT_CASE_OTHER_BASE)
        {
            nightly_copy(second->base, sizeof(second->base), fixture.scenario->states.items[4].sha);
        }
        else if (i >= INCIDENT_CASE_OTHER_STATE_BASE && i <= INCIDENT_CASE_OTHER_STATE_RECOVERED)
        {
            // State 5, which the planner takes once 6 is cooling, failed the same way before.
            const bool recovered = i == INCIDENT_CASE_OTHER_STATE_RECOVERED;
            for (uint32_t k = 0; k < 1 + (uint32_t)recovered; k += 1)
            {
                NightlyRow* other = incident_attempt(&fixture, 390 + k, 0, k == 0 ? NIGHTLY_OUTCOME_FAILED : NIGHTLY_OUTCOME_COMPLETE);
                other->created -= 1200 - (int64_t)k * 600;
                other->completed = other->created + 300;
                nightly_copy(other->commit, sizeof(other->commit), fixture.scenario->states.items[5].sha);
                nightly_copy(other->base, sizeof(other->base), fixture.scenario->states.items[i == INCIDENT_CASE_OTHER_STATE_BASE ? 4 : 2].sha);
                nightly_copy(other->host, sizeof(other->host), i == INCIDENT_CASE_OTHER_STATE_MACHINE ? "9700X/gcc-15" : "9700X/gcc-16");
            }
        }
        else if (i == INCIDENT_CASE_WANTED_TWICE)
        {
            // An earlier pair of 4 and 9 moved too: its next probe is 6 as well, against 4.
            nightly_scenario_row(fixture.scenario, 290, 9, NIGHTLY_PURPOSE_SNAPSHOT, "20261103.800.1.admit", NIGHTLY_PLAIN_OK, NIGHTLY_HARDWARE_ADMIT, NIGHTLY_COVERAGE_FULL, NIGHTLY_OUTCOME_COMPLETE);
            NightlyRow* pair = &ledger->rows[ledger->row_count - 1];
            nightly_copy(pair->base, sizeof(pair->base), fixture.scenario->states.items[4].sha);
            nightly_copy(pair->moves, sizeof(pair->moves), "case:time");
        }
        else if (i == INCIDENT_CASE_IN_FLIGHT)
        {
            NightlyRow* flying = nightly_scenario_probe(fixture.scenario, 410, 8, 2, "20261104.900.410.admit", "");
            flying->created = fixture.night + 12 * 60;
            flying->completed = fixture.night + 30 * 60;
        }
        else if (i == INCIDENT_CASE_DUE_SNAPSHOT)
        {
            // Tonight's comprehensive run hasn't been admitted yet, and the failed probes are of its own state.
            for (uint32_t k = 0; k < ledger->row_count; k += 1)
            {
                NightlyRow* row = &ledger->rows[k];
                row->created = row->run == 300 ? fixture.night + 3600 : row->created;
                row->completed = row->run == 300 ? fixture.night + 5400 : row->completed;
                if (row->run == 401 || row->run == 402)
                {
                    nightly_copy(row->commit, sizeof(row->commit), fixture.scenario->states.items[10].sha);
                }
            }
        }
        char* text = NULL;
        const IncidentResult result = incident_run(&fixture, &text);
        const IncidentExpected* want = &expected[i];
        const bool right = result.retries == want->retries && result.deferred == want->deferred && result.missed == want->missed && result.reproduced == want->reproduced && result.other_work == want->other_work && result.snapshots_changed == 0 && (want->next == NULL || strstr(text, want->next) != NULL) && result.unknown_work == (i == INCIDENT_CASE_WANTED_TWICE);
        nightly_expect(&test, right, want->name);
        if (!right)
        {
            fprintf(stderr, "retries %u, deferred %u, missed %u, reproduced %u, other work %u, snapshots changed %u\n%s\n", result.retries, result.deferred, result.missed, result.reproduced, result.other_work, result.snapshots_changed, text);
        }
        if (i == INCIDENT_CASE_PROVEN)
        {
            nightly_expect(&test, result.pairs == 1 && result.native == 60 && result.hosted == 360 && result.wall == 720, "the deferred retries' time is counted once each");
            nightly_expect(&test, strstr(text, "3 attempts on 1 state,") != NULL && strstr(text, "Cause: proven") != NULL, "the incident is one group with its cause");
            nightly_expect(&test, strstr(text, "3 failed probe attempts, unresolved") != NULL, "the cooling span stays unresolved and visible");
        }
        else if (i == INCIDENT_CASE_FALSE_MATCH)
        {
            nightly_expect(&test, result.unproven == 2 && strstr(text, "Cause: not proven") != NULL, "a log line alone is advice");
        }
        else if (i == INCIDENT_CASE_STALE_LISTING)
        {
            nightly_expect(&test, result.without_evidence == 2, "missing evidence is counted");
        }
        else if (i == INCIDENT_CASE_CHANGED_MACHINE || i == INCIDENT_CASE_OWNER)
        {
            nightly_expect(&test, result.changed == (i == INCIDENT_CASE_CHANGED_MACHINE) && result.owner == (i == INCIDENT_CASE_OWNER), "why a retry was kept is counted");
        }
        else if (i == INCIDENT_CASE_DUE_SNAPSHOT)
        {
            nightly_expect(&test, strstr(text, "| snapshot `") != NULL, "the replay admits the snapshot");
        }
        free(text);
        incident_fixture_free(&fixture);
    }
    char blob[41];
    nightly_test_sha(7, blob);
    char line[1024];
    snprintf(line, sizeof(line), "%s\nfailure\t9\t1\t8\t1797990860\t60\t30\t%s\t-\t-\tJob\tStep\ttext\n", BUSTER_INCIDENT_FORMAT, blob);
    char repeated[2048];
    snprintf(repeated, sizeof(repeated), "%s%s", line, strchr(line, '\n') + 1);
    const char* refused[] = { "", "failure\t9\n", BUSTER_INCIDENT_FORMAT "\nfailure\t9\t1\t8\t1\t60\t30\tzz\t-\t-\tJob\tStep\ttext\n", BUSTER_INCIDENT_FORMAT "\nfailure\t9\t0\t8\t1\t60\t30\t-\t-\t-\tJob\tStep\ttext\n", BUSTER_INCIDENT_FORMAT "\nfailure\t9\t1\n", repeated };
    IncidentEvidence evidence = {
        .items = nightly_allocate(4, sizeof(IncidentFailure)),
    };
    nightly_expect(&test, incident_parse(&evidence, nightly_test_text(line)) && evidence.count == 1 && evidence.items[0].native == 30, "evidence is read");
    for (size_t i = 0; i < BUSTER_NIGHTLY_COUNT(refused); i += 1)
    {
        evidence.count = 0;
        nightly_expect(&test, !incident_parse(&evidence, nightly_test_text(refused[i])), "invalid evidence is refused");
    }
    free(evidence.items);
    char message[BUSTER_INCIDENT_TEXT];
    incident_message("2026-12-23T01:57:49.0Z \033[36;1mcc error: x\033[0m\n2026-12-23T01:58:18.2Z /r/_work/buster/buster/tools/a.c:1:2: fatal error: b.h: No such file\n2026-12-23T01:58:19.0Z ##[error]Process completed with exit code 1.\n", message, sizeof(message));
    nightly_expect(&test, strcmp(message, "tools/a.c:1:2: fatal error: b.h: No such file") == 0, "the message is the compiler's");
    incident_message("2026-12-23T01:58:19.0Z ##[error]Process completed with exit code 1.\n", message, sizeof(message));
    nightly_expect(&test, strcmp(message, "Process completed with exit code 1.") == 0, "the message is the step's where no compiler spoke");
    printf("nightly-incident --self-test: %u checks, %u failures\n", test.checks, test.failures);
    return test.failures != 0;
}

int main(int argc, char** argv)
{
    int status = 2;
    nightly_use_madrid();
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        status = incident_self_test();
    }
    else if (argc > 2 && strcmp(argv[1], "collect") == 0)
    {
        status = incident_collect(argc, argv);
    }
    else if (argc > 2 && strcmp(argv[1], "report") == 0)
    {
        status = incident_command_report(argc, argv);
    }
    else
    {
        fprintf(stderr, "usage: nightly-incident collect|report --ledger FILE --since EPOCH --until EPOCH --evidence FILE [--states FILE] [--cooldown SECONDS], or --self-test\n");
    }
    return status;
}
