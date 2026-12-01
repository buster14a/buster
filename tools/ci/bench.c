// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Fail-closed policy of explicit /bench requests (#1432). API/Actions glue
// supplies bounded facts; this tool does no network access and executes no PR
// code. Comment permission and exact-head code review are separate gates.
// The selector's own tables and decision are shared below, so a comment can
// never introduce a benchmark command or an unknown selection name.
//
//   bench command --body FILE [--output FILE]
//   bench select --mode selected|compare|full|named [--selector NAME]
//       --files FILE --base-workflow FILE --workflow FILE [--root DIR] --output FILE
//   bench admit --facts FILE --reviews FILE --history FILE --now EPOCH [--output FILE]
//   bench current --request FILE --facts FILE --reviews FILE --now EPOCH [--output FILE]
//   bench names
//   bench --self-test [--root DIR]
//
// Facts are one `key<TAB>value` per line, exactly bench_fields below. Reviews
// are `id user_id state commit permission submitted_at attested`, separated by
// tabs. `attested=true` means the review body was exactly `Reviewed for shared
// runner: COMMIT`; an issue comment is not a review. History is `key pr
// comment_id mode requested_at state head base selection`, tab-separated.
// Empty review/history files are valid. Unknown, missing or duplicate fields,
// malformed values and exhausted bounds fail. The glue must fetch every API
// page and preserve the original request snapshot; partial data is not proof.
//
// Output contains fixed reason codes and validated machine values, never API
// text. Exit 0 means the decision was computed, including a refusal. Only
// admitted=true authorizes native admission. Exit 2 means invalid/unavailable
// input, never admission. Administrative tooling outside compiler hot paths.
// Layout: command/selector; facts; review trust; current identity; cost policy;
// CLI. The private fixture implementation is bench_test.c.

#define main changes_tool_main
#include "changes.c"
#undef main

#define BUSTER_BENCH_REPOSITORY UINT64_C(1421805693)
#define BUSTER_BENCH_BODY_BYTES 128u
#define BUSTER_BENCH_FACT_BYTES 16384u
#define BUSTER_BENCH_INPUT_BYTES (4u << 20)
#define BUSTER_BENCH_RECORD_COUNT 4096u
#define BUSTER_BENCH_REQUEST_SECONDS UINT64_C(7200)
#define BUSTER_BENCH_FULL_SECONDS UINT64_C(21600)
#define BUSTER_BENCH_TIME_MAX UINT64_C(253402300799)

typedef enum BenchMode BenchMode;
enum BenchMode
{
    BENCH_SELECTED,
    BENCH_NAMED,
    BENCH_COMPARE,
    BENCH_FULL,
    BENCH_MODE_INVALID,
};

static const char* const bench_mode_names[] = {
    "selected",
    "named",
    "compare",
    "full",
};

typedef struct BenchDecision BenchDecision;
struct BenchDecision
{
    bool admitted;
    bool supersede;
    const char* decision;
    const char* reason;
};

typedef struct BenchCommand BenchCommand;
struct BenchCommand
{
    BenchMode mode;
    Text selector;
    const char* decision;
    const char* reason;
};

static BenchMode bench_mode(Text value)
{
    BenchMode result = BENCH_MODE_INVALID;
    for (size_t i = 0; i < BENCH_MODE_INVALID; i += 1)
    {
        if (text_equal_c(value, bench_mode_names[i]))
        {
            result = (BenchMode)i;
        }
    }
    return result;
}

// These are existing measurement gates; performance and sqlite_stable qualify
// behavior and are not benchmark groups of their own.
static bool bench_name(Text value)
{
    int64_t fixed = changes_fixed_index(value);
    bool valid = changes_benchmark_index(value) >= 0 || changes_module_index(value) >= 0;
    valid = valid || (fixed >= 0 && fixed != CHANGES_PERFORMANCE && fixed != CHANGES_SQLITE_STABLE);
    return valid;
}

static bool bench_read(const char* path, size_t limit, Text* result)
{
    FILE* file = fopen(path, "rb");
    bool valid = file != NULL;
    if (valid)
    {
        char* bytes = arena_push(limit + 1);
        size_t length = fread(bytes, 1, limit + 1, file);
        valid = length <= limit && !ferror(file) && memchr(bytes, 0, length) == NULL;
        valid = fclose(file) == 0 && valid;
        if (valid)
        {
            bytes[length] = 0;
            *result = (Text){ .data = bytes, .length = length };
        }
    }
    return valid;
}

static BenchCommand bench_command(Text body)
{
    BenchCommand result = {
        .mode = BENCH_MODE_INVALID,
        .selector = { .data = "-", .length = 1 },
        .decision = "ignore",
        .reason = "not-command",
    };
    // One terminal newline is common when a body is delivered as a text file;
    // it does not permit a second command, indentation or surrounding prose.
    if (body.length > 0 && body.data[body.length - 1] == '\n')
    {
        body.length -= 1;
        if (body.length > 0 && body.data[body.length - 1] == '\r')
        {
            body.length -= 1;
        }
    }
    if (text_starts_with(body, "/bench"))
    {
        result.decision = "reject";
        result.reason = "malformed-command";
        if (text_equal_c(body, "/bench"))
        {
            result.mode = BENCH_SELECTED;
        }
        else if (text_equal_c(body, "/bench compare"))
        {
            result.mode = BENCH_COMPARE;
        }
        else if (text_equal_c(body, "/bench full"))
        {
            result.mode = BENCH_FULL;
        }
        else if (text_starts_with(body, "/bench "))
        {
            Text name = { .data = body.data + 7, .length = body.length - 7 };
            bool syntax = name.length != 0 && name.length <= 64;
            for (size_t i = 0; i < name.length && syntax; i += 1)
            {
                char c = name.data[i];
                syntax = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
            }
            if (syntax && bench_name(name))
            {
                result.mode = BENCH_NAMED;
                result.selector = name;
            }
            else if (syntax)
            {
                result.reason = "unknown-selector";
            }
        }
        if (result.mode != BENCH_MODE_INVALID)
        {
            result.decision = "command";
            result.reason = "valid-command";
        }
    }
    return result;
}

static ChangesResult bench_named_selection(Text name)
{
    ChangesResult result = { .code = true };
    int64_t benchmark = changes_benchmark_index(name);
    if (benchmark >= 0)
    {
        result.benchmarks[benchmark] = true;
    }
    changes_set_gate(&result, name);
    // Plain command names use hyphens; several matching group gates use
    // underscores. Both spellings already occur in selector vocabulary.
    char normalized[65];
    if (name.length < sizeof(normalized))
    {
        for (size_t i = 0; i < name.length; i += 1)
        {
            normalized[i] = name.data[i] == '-' ? '_' : name.data[i];
        }
        normalized[name.length] = 0;
        changes_set_gate(&result, text_c(normalized));
        for (size_t i = 0; i < name.length; i += 1)
        {
            normalized[i] = name.data[i] == '_' ? '-' : name.data[i];
        }
        benchmark = changes_benchmark_index(text_c(normalized));
        if (benchmark >= 0)
        {
            result.benchmarks[benchmark] = true;
        }
    }
    return result;
}

static ChangesResult bench_selection(BenchMode mode, Text selector, const ChangesInput* input)
{
    ChangesResult result = { 0 };
    if (mode == BENCH_FULL)
    {
        result.code = true;
        result.all = true;
        for (size_t i = 0; i < CHANGES_FIXED_COUNT; i += 1)
        {
            result.fixed[i] = true;
        }
        for (size_t i = 0; i < BUSTER_CHANGES_MODULE_COUNT; i += 1)
        {
            result.modules[i] = true;
        }
    }
    else if (mode == BENCH_NAMED)
    {
        result = bench_named_selection(selector);
    }
    else
    {
        result = changes_decide(input);
    }
    return result;
}

typedef enum BenchField BenchField;
enum BenchField
{
    BENCH_REPOSITORY,
    BENCH_PR,
    BENCH_COMMENT,
    BENCH_REQUESTER,
    BENCH_PERMISSION,
    BENCH_AUTHOR,
    BENCH_STATE,
    BENCH_DRAFT,
    BENCH_HEAD_REPOSITORY,
    BENCH_BASE_REPOSITORY,
    BENCH_BASE_REF,
    BENCH_HEAD,
    BENCH_HEAD_TREE,
    BENCH_BASE,
    BENCH_BASE_TREE,
    BENCH_CONTROLLER,
    BENCH_RECIPE,
    BENCH_CORPUS,
    BENCH_SELECTION,
    BENCH_MODE,
    BENCH_SELECTOR,
    BENCH_REQUESTED_AT,
    BENCH_KEY,
    BENCH_FIELD_COUNT,
};

static const char* const bench_fields[] = {
    "repository_id",
    "pr",
    "comment_id",
    "requester_id",
    "requester_permission",
    "author_id",
    "state",
    "draft",
    "head_repository_id",
    "base_repository_id",
    "base_ref",
    "head",
    "head_tree",
    "base",
    "base_tree",
    "controller",
    "recipe",
    "corpus",
    "selection",
    "mode",
    "selector",
    "requested_at",
    "key",
};

typedef struct BenchFacts BenchFacts;
struct BenchFacts
{
    Text values[BENCH_FIELD_COUNT];
    uint64_t numbers[BENCH_FIELD_COUNT];
    BenchMode mode;
};

static bool bench_number(Text text, uint64_t limit, uint64_t* result)
{
    bool valid = text.length != 0 && (text.length == 1 || text.data[0] != '0');
    uint64_t value = 0;
    for (size_t i = 0; i < text.length && valid; i += 1)
    {
        unsigned digit = (unsigned char)text.data[i] - (unsigned)'0';
        valid = digit <= 9 && value <= limit / 10 && (value < limit / 10 || digit <= limit % 10);
        if (valid)
        {
            value = value * 10 + digit;
        }
    }
    if (valid)
    {
        *result = value;
    }
    return valid;
}

static bool bench_hex(Text text, size_t bytes)
{
    bool valid = text.length == bytes;
    for (size_t i = 0; i < text.length && valid; i += 1)
    {
        char c = text.data[i];
        valid = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    return valid;
}

static bool bench_permission(Text value)
{
    bool valid = text_equal_c(value, "admin") || text_equal_c(value, "maintain") || text_equal_c(value, "write");
    return valid;
}

static bool bench_permission_known(Text value)
{
    bool valid = bench_permission(value) || text_equal_c(value, "read") || text_equal_c(value, "triage") || text_equal_c(value, "none");
    return valid;
}

static bool bench_columns(Text line, Text* columns, size_t count)
{
    bool valid = line.length != 0;
    size_t start = 0;
    size_t field = 0;
    for (size_t i = 0; i <= line.length && valid; i += 1)
    {
        if (i == line.length || line.data[i] == '\t')
        {
            valid = field < count && i != start;
            if (valid)
            {
                columns[field] = (Text){ .data = line.data + start, .length = i - start };
                field += 1;
                start = i + 1;
            }
        }
        else
        {
            unsigned char c = (unsigned char)line.data[i];
            valid = c >= 32 && c <= 126;
        }
    }
    return valid && field == count;
}

static bool bench_facts_parse(Text text, BenchFacts* facts)
{
    *facts = (BenchFacts){ 0 };
    bool valid = text.length <= BUSTER_BENCH_FACT_BYTES;
    Text line;
    size_t offset = 0;
    size_t seen = 0;
    while (text_next_line(text, &offset, &line) && valid)
    {
        Text columns[2];
        valid = bench_columns(line, columns, 2);
        size_t field = BENCH_FIELD_COUNT;
        for (size_t i = 0; i < BENCH_FIELD_COUNT && valid; i += 1)
        {
            if (text_equal_c(columns[0], bench_fields[i]))
            {
                field = i;
            }
        }
        valid = valid && field < BENCH_FIELD_COUNT && facts->values[field].length == 0;
        if (valid)
        {
            facts->values[field] = columns[1];
            seen += 1;
        }
    }
    valid = valid && seen == BENCH_FIELD_COUNT;
    const BenchField integers[] = {
        BENCH_REPOSITORY,
        BENCH_PR,
        BENCH_COMMENT,
        BENCH_REQUESTER,
        BENCH_AUTHOR,
        BENCH_HEAD_REPOSITORY,
        BENCH_BASE_REPOSITORY,
        BENCH_REQUESTED_AT,
    };
    for (size_t i = 0; i < sizeof(integers) / sizeof(integers[0]) && valid; i += 1)
    {
        BenchField field = integers[i];
        uint64_t limit = field == BENCH_REQUESTED_AT ? BUSTER_BENCH_TIME_MAX : INT64_MAX;
        valid = bench_number(facts->values[field], limit, &facts->numbers[field]);
        valid = valid && (facts->numbers[field] != 0 || field == BENCH_HEAD_REPOSITORY);
    }
    for (size_t field = BENCH_HEAD; field <= BENCH_CONTROLLER && valid; field += 1)
    {
        valid = bench_hex(facts->values[field], 40);
    }
    for (size_t field = BENCH_RECIPE; field <= BENCH_SELECTION && valid; field += 1)
    {
        valid = bench_hex(facts->values[field], 64);
    }
    facts->mode = bench_mode(facts->values[BENCH_MODE]);
    valid = valid && facts->mode != BENCH_MODE_INVALID && bench_hex(facts->values[BENCH_KEY], 64);
    valid = valid && bench_permission_known(facts->values[BENCH_PERMISSION]);
    valid = valid && (text_equal_c(facts->values[BENCH_STATE], "open") || text_equal_c(facts->values[BENCH_STATE], "closed"));
    valid = valid && (text_equal_c(facts->values[BENCH_DRAFT], "true") || text_equal_c(facts->values[BENCH_DRAFT], "false"));
    valid = valid && facts->values[BENCH_BASE_REF].length <= 255;
    valid = valid && (facts->mode == BENCH_NAMED ? bench_name(facts->values[BENCH_SELECTOR]) : text_equal_c(facts->values[BENCH_SELECTOR], "-"));
    return valid;
}

typedef enum BenchReviewState BenchReviewState;
enum BenchReviewState
{
    BENCH_APPROVED,
    BENCH_CHANGES_REQUESTED,
    BENCH_COMMENTED,
    BENCH_DISMISSED,
    BENCH_PENDING,
    BENCH_REVIEW_INVALID,
};

static const char* const bench_review_states[] = {
    "APPROVED",
    "CHANGES_REQUESTED",
    "COMMENTED",
    "DISMISSED",
    "PENDING",
};

typedef struct BenchReview BenchReview;
struct BenchReview
{
    uint64_t id;
    uint64_t user;
    uint64_t submitted;
    BenchReviewState state;
    Text commit;
    Text permission;
    bool attested;
};

typedef struct BenchReviews BenchReviews;
struct BenchReviews
{
    BenchReview* items;
    size_t count;
};

static BenchReviewState bench_review_state(Text value)
{
    BenchReviewState result = BENCH_REVIEW_INVALID;
    for (size_t i = 0; i < BENCH_REVIEW_INVALID; i += 1)
    {
        if (text_equal_c(value, bench_review_states[i]))
        {
            result = (BenchReviewState)i;
        }
    }
    return result;
}

static bool bench_reviews_parse(Text text, BenchReviews* reviews)
{
    reviews->items = arena_push(sizeof(BenchReview) * BUSTER_BENCH_RECORD_COUNT);
    reviews->count = 0;
    bool valid = true;
    size_t offset = 0;
    Text line;
    while (text_next_line(text, &offset, &line) && valid)
    {
        Text columns[7];
        BenchReview review = { 0 };
        valid = reviews->count < BUSTER_BENCH_RECORD_COUNT && bench_columns(line, columns, 7);
        valid = valid && bench_number(columns[0], INT64_MAX, &review.id) && review.id != 0;
        valid = valid && bench_number(columns[1], INT64_MAX, &review.user) && review.user != 0;
        valid = valid && bench_number(columns[5], BUSTER_BENCH_TIME_MAX, &review.submitted);
        if (valid)
        {
            review.state = bench_review_state(columns[2]);
            review.commit = columns[3];
            review.permission = columns[4];
            review.attested = text_equal_c(columns[6], "true");
            valid = review.state != BENCH_REVIEW_INVALID && bench_hex(review.commit, 40) && bench_permission_known(review.permission);
            valid = valid && (review.attested || text_equal_c(columns[6], "false"));
            valid = valid && (!review.attested || review.state == BENCH_COMMENTED);
            valid = valid && (review.submitted != 0 || review.state == BENCH_PENDING);
        }
        for (size_t i = 0; i < reviews->count && valid; i += 1)
        {
            // Duplicate IDs or inconsistent current permission for one user
            // cannot establish one complete trust snapshot.
            valid = reviews->items[i].id != review.id;
            valid = valid && (reviews->items[i].user != review.user || text_equal(reviews->items[i].permission, review.permission));
        }
        if (valid)
        {
            reviews->items[reviews->count] = review;
            reviews->count += 1;
        }
    }
    return valid;
}

static bool bench_review_decisive(const BenchReview* review)
{
    bool decisive = review->state == BENCH_APPROVED || review->state == BENCH_CHANGES_REQUESTED || review->state == BENCH_DISMISSED || review->attested;
    return decisive;
}

static BenchDecision bench_refuse(const char* reason)
{
    BenchDecision result = {
        .decision = "reject",
        .reason = reason,
    };
    return result;
}

static BenchDecision bench_trust(const BenchFacts* facts, const BenchReviews* reviews)
{
    BenchDecision result = bench_refuse("requires-exact-head-review");
    bool approved = false;
    bool blocked = false;
    for (size_t i = 0; i < reviews->count; i += 1)
    {
        const BenchReview* review = &reviews->items[i];
        bool latest = bench_review_decisive(review) && bench_permission(review->permission);
        for (size_t j = 0; j < reviews->count && latest; j += 1)
        {
            const BenchReview* other = &reviews->items[j];
            bool newer = other->submitted > review->submitted || (other->submitted == review->submitted && other->id > review->id);
            if (other->user == review->user && bench_review_decisive(other) && newer)
            {
                latest = false;
            }
        }
        if (latest)
        {
            blocked = blocked || review->state == BENCH_CHANGES_REQUESTED;
            bool exact = text_equal(review->commit, facts->values[BENCH_HEAD]);
            bool before_request = review->submitted <= facts->numbers[BENCH_REQUESTED_AT];
            bool ordinary = review->state == BENCH_APPROVED && review->user != facts->numbers[BENCH_AUTHOR];
            approved = approved || (exact && before_request && (ordinary || review->attested));
        }
    }
    if (blocked)
    {
        result.reason = "changes-requested";
    }
    else if (approved)
    {
        result.admitted = true;
        result.decision = "admit";
        result.reason = "reviewed-exact-head";
    }
    return result;
}

static BenchDecision bench_snapshot(const BenchFacts* facts, const BenchReviews* reviews, uint64_t now)
{
    BenchDecision result;
    if (facts->numbers[BENCH_REPOSITORY] != BUSTER_BENCH_REPOSITORY)
    {
        result = bench_refuse("wrong-repository");
    }
    else if (!bench_permission(facts->values[BENCH_PERMISSION]))
    {
        result = bench_refuse("unauthorized-requester");
    }
    else if (!text_equal_c(facts->values[BENCH_STATE], "open"))
    {
        result = bench_refuse("closed-pr");
    }
    else if (!text_equal_c(facts->values[BENCH_DRAFT], "false"))
    {
        result = bench_refuse("draft-pr");
    }
    else if (facts->numbers[BENCH_HEAD_REPOSITORY] != BUSTER_BENCH_REPOSITORY || facts->numbers[BENCH_BASE_REPOSITORY] != BUSTER_BENCH_REPOSITORY)
    {
        result = bench_refuse("fork-pr");
    }
    else if (!text_equal_c(facts->values[BENCH_BASE_REF], "main"))
    {
        result = bench_refuse("target-not-main");
    }
    else if (now < facts->numbers[BENCH_REQUESTED_AT])
    {
        result = bench_refuse("future-request");
    }
    else if (now - facts->numbers[BENCH_REQUESTED_AT] > BUSTER_BENCH_REQUEST_SECONDS)
    {
        result = bench_refuse("expired-request");
    }
    else
    {
        result = bench_trust(facts, reviews);
    }
    return result;
}

static BenchDecision bench_current(const BenchFacts* request, const BenchFacts* current, const BenchReviews* reviews, uint64_t now)
{
    BenchDecision result = bench_snapshot(current, reviews, now);
    for (size_t i = 0; i < BENCH_FIELD_COUNT && result.admitted; i += 1)
    {
        // These are current predicates, not immutable request identity. Loss
        // of permission/closed/draft is already refused by bench_snapshot.
        bool mutable = i == BENCH_PERMISSION || i == BENCH_STATE || i == BENCH_DRAFT;
        if (!mutable && !text_equal(request->values[i], current->values[i]))
        {
            const char* reason = "request-identity-changed";
            if (i == BENCH_HEAD || i == BENCH_HEAD_TREE)
            {
                reason = "head-changed";
            }
            else if (i == BENCH_BASE || i == BENCH_BASE_TREE || i == BENCH_BASE_REF)
            {
                reason = "base-changed";
            }
            result = bench_refuse(reason);
        }
    }
    return result;
}

typedef struct BenchHistoryItem BenchHistoryItem;
struct BenchHistoryItem
{
    Text key;
    uint64_t pr;
    uint64_t comment;
    BenchMode mode;
    uint64_t requested;
    Text state;
    Text head;
    Text base;
    Text selection;
};

typedef struct BenchHistory BenchHistory;
struct BenchHistory
{
    BenchHistoryItem* items;
    size_t count;
};

static bool bench_history_active(Text state)
{
    bool active = text_equal_c(state, "pending") || text_equal_c(state, "running");
    return active;
}

static bool bench_history_parse(Text text, BenchHistory* history)
{
    history->items = arena_push(sizeof(BenchHistoryItem) * BUSTER_BENCH_RECORD_COUNT);
    history->count = 0;
    bool valid = true;
    size_t offset = 0;
    Text line;
    while (text_next_line(text, &offset, &line) && valid)
    {
        Text columns[9];
        BenchHistoryItem item = { 0 };
        valid = history->count < BUSTER_BENCH_RECORD_COUNT && bench_columns(line, columns, 9);
        valid = valid && bench_number(columns[1], INT64_MAX, &item.pr) && item.pr != 0;
        valid = valid && bench_number(columns[2], INT64_MAX, &item.comment) && item.comment != 0;
        valid = valid && bench_number(columns[4], BUSTER_BENCH_TIME_MAX, &item.requested) && item.requested != 0;
        if (valid)
        {
            item.key = columns[0];
            item.mode = bench_mode(columns[3]);
            item.state = columns[5];
            item.head = columns[6];
            item.base = columns[7];
            item.selection = columns[8];
            valid = bench_hex(item.key, 64) && bench_hex(item.head, 40) && bench_hex(item.base, 40) && bench_hex(item.selection, 64);
            valid = valid && item.mode != BENCH_MODE_INVALID;
            valid = valid && (bench_history_active(item.state) || text_equal_c(item.state, "completed") || text_equal_c(item.state, "cancelled") || text_equal_c(item.state, "failed"));
        }
        if (valid)
        {
            history->items[history->count] = item;
            history->count += 1;
        }
    }
    return valid;
}

static BenchDecision bench_admit(const BenchFacts* facts, const BenchReviews* reviews, const BenchHistory* history, uint64_t now)
{
    BenchDecision result = bench_snapshot(facts, reviews, now);
    for (size_t i = 0; i < history->count && result.admitted; i += 1)
    {
        const BenchHistoryItem* item = &history->items[i];
        if (item->comment == facts->numbers[BENCH_COMMENT])
        {
            result = bench_refuse("comment-already-used");
            result.decision = "duplicate";
        }
        else if (item->pr == facts->numbers[BENCH_PR])
        {
            bool newer = item->requested > facts->numbers[BENCH_REQUESTED_AT] ||
                         (item->requested == facts->numbers[BENCH_REQUESTED_AT] && item->comment > facts->numbers[BENCH_COMMENT]);
            bool live = item->requested <= now && now - item->requested <= BUSTER_BENCH_REQUEST_SECONDS;
            if (newer)
            {
                // Actions concurrency is not FIFO: a delayed older command
                // must never replace a newer accepted request or revive after
                // it completes. History contains admitted requests only.
                result = bench_refuse("superseded-request");
            }
            else if (live && bench_history_active(item->state) && text_equal(item->key, facts->values[BENCH_KEY]))
            {
                result = bench_refuse("identical-request-pending");
                result.decision = "duplicate";
            }
            else if (facts->mode == BENCH_FULL && item->mode == BENCH_FULL && (item->requested > now || now - item->requested < BUSTER_BENCH_FULL_SECONDS))
            {
                result = bench_refuse("full-cooldown");
            }
            else if (bench_history_active(item->state))
            {
                // Per-PR Actions concurrency replaces this obsolete request;
                // there is no second priority queue or scheduler here. An
                // expired authorization cannot run another block, even if an
                // upload/report failure left its receipt pending. A fresh
                // comment can recover it; the consumed comment stays refused
                // and the independent full-request cooldown still applies.
                result.supersede = true;
            }
        }
    }
    return result;
}

static void bench_print_decision(FILE* file, const BenchDecision* decision)
{
    fprintf(file, "admitted=%s\ndecision=%s\nreason=%s\nsupersede=%s\n", changes_bool(decision->admitted), decision->decision, decision->reason, changes_bool(decision->supersede));
}

static void bench_print_command(FILE* file, const BenchCommand* command)
{
    fprintf(file, "decision=%s\nreason=%s\n", command->decision, command->reason);
    if (command->mode < BENCH_MODE_INVALID)
    {
        fprintf(file, "mode=%s\nselector=%.*s\n", bench_mode_names[command->mode], (int)command->selector.length, command->selector.data);
    }
}

static void bench_print_names(FILE* file)
{
    for (size_t i = 0; i < BUSTER_CHANGES_BENCHMARK_COUNT; i += 1)
    {
        fprintf(file, "%s\n", changes_benchmarks[i].name);
    }
    for (size_t i = 0; i < BUSTER_CHANGES_MODULE_COUNT; i += 1)
    {
        Text name = text_c(changes_modules[i].name);
        if (changes_benchmark_index(name) < 0)
        {
            fprintf(file, "%s\n", changes_modules[i].name);
        }
    }
    for (size_t i = 0; i < CHANGES_FIXED_COUNT; i += 1)
    {
        Text name = text_c(changes_fixed_names[i]);
        if (bench_name(name) && changes_benchmark_index(name) < 0 && changes_module_index(name) < 0)
        {
            fprintf(file, "%s\n", changes_fixed_names[i]);
        }
    }
}

#include "bench_test.c"

int main(int argc, char** argv)
{
    void* memory = mmap(NULL, BUSTER_CHANGES_ARENA_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    changes_arena.base = memory != MAP_FAILED ? memory : NULL;
    changes_arena.capacity = memory != MAP_FAILED ? BUSTER_CHANGES_ARENA_BYTES : 0;
    const char* command = argc > 1 ? argv[1] : "";
    const char* body = NULL;
    const char* facts = NULL;
    const char* request = NULL;
    const char* reviews = NULL;
    const char* history = NULL;
    const char* files = NULL;
    const char* base_workflow = NULL;
    const char* workflow = NULL;
    const char* root = ".";
    const char* output = NULL;
    const char* mode_string = NULL;
    const char* selector = NULL;
    const char* now_string = NULL;
    bool valid = memory != MAP_FAILED && argc > 1;
    // Each option appears once. No abbreviations or positional values can
    // silently change which untrusted snapshot is being checked.
    uint32_t seen = 0;
    const char* const names[] = { "--body", "--facts", "--request", "--reviews", "--history", "--files", "--base-workflow", "--workflow", "--root", "--output", "--mode", "--selector", "--now" };
    const char** values[] = { &body, &facts, &request, &reviews, &history, &files, &base_workflow, &workflow, &root, &output, &mode_string, &selector, &now_string };
    for (int i = 2; i < argc && valid; i += 2)
    {
        size_t option = sizeof(names) / sizeof(names[0]);
        for (size_t j = 0; j < sizeof(names) / sizeof(names[0]); j += 1)
        {
            if (strcmp(argv[i], names[j]) == 0)
            {
                option = j;
            }
        }
        valid = option < sizeof(names) / sizeof(names[0]) && i + 1 < argc;
        valid = valid && (seen & (1u << option)) == 0;
        if (valid)
        {
            seen |= 1u << option;
            *values[option] = argv[i + 1];
        }
    }
    int status = 2;
    bool computed = false;
    BenchCommand parsed = { .mode = BENCH_MODE_INVALID };
    BenchDecision decision = { 0 };
    ChangesResult selection = { 0 };
    if (valid && strcmp(command, "--self-test") == 0 && (seen & ~(1u << 8)) == 0)
    {
        status = bench_self_test(root);
    }
    else if (valid && strcmp(command, "names") == 0 && seen == 0)
    {
        bench_print_names(stdout);
        status = fflush(stdout) == 0 ? 0 : 2;
    }
    else if (valid && strcmp(command, "command") == 0 && body != NULL && (seen & ~((1u << 0) | (1u << 9))) == 0)
    {
        Text text;
        valid = bench_read(body, BUSTER_BENCH_BODY_BYTES, &text);
        if (valid)
        {
            parsed = bench_command(text);
            computed = true;
        }
    }
    else if (valid && strcmp(command, "select") == 0 && mode_string != NULL && output != NULL && (seen & ~((1u << 5) | (1u << 6) | (1u << 7) | (1u << 8) | (1u << 9) | (1u << 10) | (1u << 11))) == 0)
    {
        BenchMode mode = bench_mode(text_c(mode_string));
        valid = mode != BENCH_MODE_INVALID && (mode == BENCH_NAMED ? selector != NULL && bench_name(text_c(selector)) : selector == NULL || strcmp(selector, "-") == 0);
        ChangesInput input = { .root = root };
        if (valid && (mode == BENCH_SELECTED || mode == BENCH_COMPARE))
        {
            Text list;
            valid = files != NULL && base_workflow != NULL && workflow != NULL;
            valid = valid && bench_read(files, BUSTER_BENCH_INPUT_BYTES, &list);
            valid = valid && bench_read(base_workflow, BUSTER_BENCH_INPUT_BYTES, &input.base_workflow);
            valid = valid && bench_read(workflow, BUSTER_BENCH_INPUT_BYTES, &input.head_workflow);
            if (valid)
            {
                input.files = text_lines(list);
            }
        }
        if (valid)
        {
            selection = bench_selection(mode, text_c(selector != NULL ? selector : "-"), &input);
            computed = true;
        }
    }
    else if (valid && (strcmp(command, "admit") == 0 || strcmp(command, "current") == 0) && facts != NULL && reviews != NULL && now_string != NULL && (seen & ~((1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 9) | (1u << 12))) == 0)
    {
        bool current = strcmp(command, "current") == 0;
        valid = current ? request != NULL && history == NULL : history != NULL && request == NULL;
        Text facts_text;
        Text reviews_text;
        Text other_text;
        BenchFacts snapshot;
        BenchReviews review_list;
        uint64_t now = 0;
        valid = valid && bench_number(text_c(now_string), BUSTER_BENCH_TIME_MAX, &now) && now != 0;
        valid = valid && bench_read(facts, BUSTER_BENCH_FACT_BYTES, &facts_text) && bench_facts_parse(facts_text, &snapshot);
        valid = valid && bench_read(reviews, BUSTER_BENCH_INPUT_BYTES, &reviews_text) && bench_reviews_parse(reviews_text, &review_list);
        valid = valid && bench_read(current ? request : history, current ? BUSTER_BENCH_FACT_BYTES : BUSTER_BENCH_INPUT_BYTES, &other_text);
        if (valid && current)
        {
            BenchFacts pinned;
            valid = bench_facts_parse(other_text, &pinned);
            if (valid)
            {
                decision = bench_current(&pinned, &snapshot, &review_list, now);
            }
        }
        else if (valid)
        {
            BenchHistory history_list;
            valid = bench_history_parse(other_text, &history_list);
            if (valid)
            {
                decision = bench_admit(&snapshot, &review_list, &history_list, now);
            }
        }
        computed = valid;
    }
    else
    {
        valid = false;
    }
    if (computed)
    {
        FILE* destination = output != NULL ? fopen(output, "w") : stdout;
        if (destination != NULL)
        {
            if (strcmp(command, "command") == 0)
            {
                bench_print_command(destination, &parsed);
            }
            else if (strcmp(command, "select") == 0)
            {
                changes_write_outputs(destination, &selection);
            }
            else
            {
                bench_print_decision(destination, &decision);
                fprintf(stderr, "bench: %s (%s)\n", decision.decision, decision.reason);
            }
            status = (destination == stdout ? fflush(stdout) : fclose(destination)) == 0 ? 0 : 2;
        }
    }
    if (status == 2)
    {
        fprintf(stderr, "bench: invalid or unavailable input; no request is admitted\n");
    }
    if (memory != MAP_FAILED)
    {
        munmap(memory, BUSTER_CHANGES_ARENA_BYTES);
    }
    return status;
}
