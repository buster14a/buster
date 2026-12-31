// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Questions about types, one inside the other, and what they answered (#6202, #6967). Part of compiler/lower.c's unit.
//
// What an expression is, or a type name, is a question about the tokens at one place. Answering one asks others, about the operands of `sizeof`
// in it, for example, and more than once: the reader of integers, the one of other constants and the walk for types each read an extent. So each
// level of nesting would double the work (#6967). Therefore the answers are kept until the outermost question is answered: those of questions
// that asked others themselves. Any other one is read again, in the time that its own tokens take.
//
// An answer counts for the same tokens, asked for in the same way, if
// - the question can't end elsewhere this time, because of its limit;
// - what its tokens declare is still declared. Where a trial's names are taken back, the next reading has to declare them again;
// - const_undecided is as it was, either both times something had failed already or neither time, and `&` asked for `register` variables or didn't.
// What the reading did to const_undecided is done again, and it fails again with the same message: a trial that fails is followed by another one.
// wf_type_answers_drop forgets all where the tokens' meaning can change, when a `const` object of a function gets its value: at most twice for each.
//
// There is room for four answers for each token of the largest buffer. A question is known by its first token, its kind and the three things that
// wf_type_state has, of which few change while an outermost question is answered. A unit that needs more has tokens whose names are declared and taken back again and again. It is refused by name.

// How a question is asked: a type name, the operand of `sizeof` or of `_Alignof`, or else the last token of a range, plus this.
#define BUSTER_WF_ASKS_NAME 0u
#define BUSTER_WF_ASKS_UNARY 1u
#define BUSTER_WF_ASKS_UNARY_ALIGNED 2u
#define BUSTER_WF_ASKS_RANGE 3u

typedef struct WfTypeQuestion WfTypeQuestion;
struct WfTypeQuestion
{
    uint32_t at;
    uint32_t how;
    uint32_t limit;
    uint32_t number; // type_questions with it
    uint32_t tags;   // the lengths of the undo logs in front of it
    uint32_t names;
    bool outermost;
    uint8_t from; // how it was in front of it, as in WfTypeAnswer
};

static inline void wf_type_answers_drop(WfEngine* eng)
{
    eng->type_answer_count = 0u;
    eng->type_reason_bytes = 0u;
}

static inline uint8_t wf_type_state(const WfEngine* eng)
{
    return (uint8_t)((eng->const_undecided ? BUSTER_WF_TYPE_UNDECIDED : 0u) | (eng->failed ? BUSTER_WF_TYPE_FAILED : 0u) |
                     ((eng->place_mark & BUSTER_WF_PLACE_REGISTER) != 0u ? BUSTER_WF_TYPE_REGISTER : 0u));
}

// Begins the question HOW about the tokens from AT on, which ends in front of LIMIT.
static inline WfTypeQuestion wf_type_question_begin(WfEngine* eng, uint32_t at, uint32_t how, uint32_t limit)
{
    const bool outermost = eng->type_depth == 0u;
    if (outermost)
    {
        wf_type_answers_drop(eng);
    }
    eng->type_depth += 1u;
    eng->type_questions += 1u;
    return (WfTypeQuestion){
        .at = at,
        .how = how,
        .limit = limit,
        .number = eng->type_questions,
        .tags = eng->tag_undo_count,
        .names = eng->undo_count,
        .outermost = outermost,
        .from = wf_type_state(eng),
    };
}

static inline uint32_t wf_type_slice(const WfEngine* eng)
{
    return eng->tile == eng->lazy_tile ? eng->type_slices + 1u : 0u;
}

// Equal distances between tokens spread over the buckets, too.
static inline uint32_t wf_type_bucket(const WfTypeLog* log, uint32_t at)
{
    return (at * UINT32_C(0x9e3779b1)) >> (32u - log->bucket_bits);
}

// The last answer in BUCKET, or BUSTER_WF_TYPE_NO_ANSWER. Nothing clears LAST: an entry from before leads to an answer of another bucket.
static inline uint32_t wf_type_last_answer(const WfEngine* eng, uint32_t bucket)
{
    const WfTypeLog* const log = &eng->type_log;
    const uint32_t last = log->last[bucket];
    return last < eng->type_answer_count && wf_type_bucket(log, log->answers[last].at) == bucket ? last : BUSTER_WF_TYPE_NO_ANSWER;
}

// Looks for the answer that this question has had, or returns NULL.
BUSTER_WF_PRESERVE_COLD
static const WfTypeAnswer* wf_type_find_answer_cold(WfEngine* eng, uint32_t at, uint32_t how, uint32_t limit)
{
    const WfTypeAnswer* const answers = eng->type_log.answers;
    const uint32_t slice = wf_type_slice(eng);
    const uint8_t from = wf_type_state(eng);
    const WfTypeAnswer* found = NULL;
    uint32_t probes = 0u;
    for (uint32_t i = wf_type_last_answer(eng, wf_type_bucket(&eng->type_log, at)); i != BUSTER_WF_TYPE_NO_ANSWER && found == NULL; i = answers[i].before)
    {
        const WfTypeAnswer* const a = &answers[i];
        const bool same = a->at == at && a->how == how && a->slice == slice && a->from == from;
        const bool ends = a->limit == limit || (a->next < a->limit && a->next < limit);
        const bool tags = a->tag == 0u || (a->tag <= eng->tag_undo_count && eng->tag_undo[a->tag - 1u].at == a->tag_at);
        const bool names = a->name == 0u || (a->name <= eng->undo_count && eng->undo_at[a->name - 1u] == a->name_at);
        found = same && ends && tags && names ? a : NULL;
        probes += 1u;
    }
    eng->type_lookups += 1u;
    eng->type_probes += probes;
    return found;
}

// Fails as the reading that gave ANSWER did, which is all that a WfFailure has. A message that names something goes back to the buffer where that
// one had it.
BUSTER_WF_PRESERVE_COLD
static void wf_type_fail_again_cold(WfEngine* eng, const WfTypeAnswer* answer)
{
    WfFailure failure = answer->failure;
    if ((uintptr_t)failure.reason - (uintptr_t)eng->type_log.reasons < eng->type_log.reason_cap)
    {
        memcpy(eng->fail_text, failure.reason, strlen(failure.reason) + 1u);
        failure.reason = eng->fail_text;
    }
    wf_failure_put(eng, failure);
}

// The answer that the question HOW about the tokens from AT on, up to LIMIT, has had, or NULL.
static inline const WfTypeAnswer* wf_type_asked(WfEngine* eng, uint32_t at, uint32_t how, uint32_t limit)
{
    const WfTypeAnswer* const answer = eng->type_depth != 0u && eng->type_answer_count != 0u ? wf_type_find_answer_cold(eng, at, how, limit) : NULL;
    if (BUSTER_UNLIKELY(answer != NULL))
    {
        eng->const_undecided = (answer->to & BUSTER_WF_TYPE_UNDECIDED) != 0u;
        if (BUSTER_UNLIKELY(answer->failure.failed))
        {
            wf_type_fail_again_cold(eng, answer);
        }
    }
    return answer;
}

// The log's room in WfConstTables, for a new engine.
static void wf_type_log_start(WfEngine* eng)
{
    WfConstTables* const t = eng->constants;
    eng->type_log = (WfTypeLog){
        .last = t->type_last,
        .answers = t->type_answers,
        .reasons = t->type_reasons,
        .bucket_bits = BUSTER_WF_TYPE_BUCKET_BITS,
        .answer_cap = BUSTER_WF_TYPE_ANSWERS,
        .reason_cap = BUSTER_WF_TYPE_REASON_BYTES,
    };
    eng->type_log_pages = NULL;
}

#define BUSTER_WF_TYPE_PAGES_BITS 18u
typedef struct WfTypeLogPages WfTypeLogPages;
struct WfTypeLogPages
{
    uint32_t last[UINT32_C(1) << BUSTER_WF_TYPE_PAGES_BITS];
    WfTypeAnswer answers[4u * BUSTER_WF_TILE_MAX];
    char reasons[UINT32_C(1) << 20];
};

BUSTER_WF_COLD
static void wf_type_log_destroy_cold(WfEngine* eng)
{
    if (eng->type_log_pages != NULL)
    {
        (void)munmap(eng->type_log_pages, sizeof(WfTypeLogPages));
        eng->type_log_pages = NULL;
    }
}

// Moves the log to its mapping, where a page costs nothing before it is needed. The unit fails if it is there already.
BUSTER_WF_COLD
static bool wf_type_log_grow_cold(WfEngine* eng)
{
    const bool first = eng->type_log_pages == NULL;
    void* const mapped = first ? mmap(NULL, sizeof(WfTypeLogPages), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0) : MAP_FAILED;
    const bool ok = mapped != MAP_FAILED;
    if (ok)
    {
        (void)madvise(mapped, sizeof(WfTypeLogPages), MADV_NOHUGEPAGE);
        WfTypeLogPages* const pages = (WfTypeLogPages*)mapped;
        const WfTypeLog small = eng->type_log;
        const uint32_t count = eng->type_answer_count;
        eng->type_log_pages = mapped;
        eng->type_log = (WfTypeLog){
            .last = pages->last,
            .answers = pages->answers,
            .reasons = pages->reasons,
            .bucket_bits = BUSTER_WF_TYPE_PAGES_BITS,
            .answer_cap = 4u * BUSTER_WF_TILE_MAX,
            .reason_cap = sizeof(pages->reasons),
        };
        memcpy(pages->reasons, small.reasons, eng->type_reason_bytes);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            WfTypeAnswer answer = small.answers[i];
            const uint32_t bucket = wf_type_bucket(&eng->type_log, answer.at);
            const uintptr_t offset = (uintptr_t)answer.failure.reason - (uintptr_t)small.reasons;
            eng->type_answer_count = i; // those that are in the new place
            answer.before = wf_type_last_answer(eng, bucket);
            answer.failure.reason = offset < small.reason_cap ? pages->reasons + offset : answer.failure.reason;
            pages->answers[i] = answer;
            pages->last[bucket] = i;
        }
        eng->type_answer_count = count;
    }
    else
    {
        wf_fail_cold(eng, first ? "out of memory for the types of operands inside one another" : "too many operands that are not evaluated inside one another");
        eng->fail_stays = true;
    }
    return ok;
}

// A message that stays as it is: REASON, or a copy if it is in the buffer that the next one overwrites. NULL if the unit has failed for good. What
// lies around an error fails with the same message, which is there once.
BUSTER_WF_PRESERVE_COLD
static const char* wf_type_keep_reason_cold(WfEngine* eng, const char* reason)
{
    if (reason == eng->fail_text)
    {
        const uint32_t bytes = (uint32_t)strlen(eng->fail_text) + 1u;
        const bool again = eng->type_reason_bytes >= bytes && memcmp(eng->type_log.reasons + eng->type_reason_bytes - bytes, eng->fail_text, bytes) == 0 &&
                           (eng->type_reason_bytes == bytes || eng->type_log.reasons[eng->type_reason_bytes - bytes - 1u] == '\0');
        const bool room = again || eng->type_reason_bytes + bytes <= eng->type_log.reason_cap ||
                          (wf_type_log_grow_cold(eng) && eng->type_reason_bytes + bytes <= eng->type_log.reason_cap);
        if (room && !again)
        {
            memcpy(eng->type_log.reasons + eng->type_reason_bytes, eng->fail_text, bytes);
            eng->type_reason_bytes += bytes;
        }
        reason = room ? eng->type_log.reasons + eng->type_reason_bytes - bytes : NULL;
    }
    return reason;
}

// Keeps the answer RECORD, SIZE bytes, to the question Q about the tokens in front of NEXT.
BUSTER_WF_PRESERVE_COLD
static void wf_type_keep_answer_cold(WfEngine* eng, const WfTypeQuestion* q, uint32_t next, const void* record, size_t size)
{
    WfFailure failure = { 0 };
    bool room = true;
    if (eng->failed && (q->from & BUSTER_WF_TYPE_FAILED) == 0u)
    {
        failure = wf_failure_now(eng);
        failure.reason = wf_type_keep_reason_cold(eng, failure.reason);
        room = failure.reason != NULL;
    }
    if (room && eng->type_answer_count >= eng->type_log.answer_cap)
    {
        const uintptr_t offset = (uintptr_t)failure.reason - (uintptr_t)eng->type_log.reasons;
        const bool moves = offset < eng->type_log.reason_cap;
        room = wf_type_log_grow_cold(eng);
        failure.reason = room && moves ? eng->type_log.reasons + offset : failure.reason;
    }
    if (room)
    {
        const uint32_t bucket = wf_type_bucket(&eng->type_log, q->at);
        const uint32_t tags = eng->tag_undo_count;
        const uint32_t names = eng->undo_count;
        WfTypeAnswer* const answer = &eng->type_log.answers[eng->type_answer_count];
        *answer = (WfTypeAnswer){
            .at = q->at,
            .how = q->how,
            .slice = wf_type_slice(eng),
            .limit = q->limit,
            .next = next,
            .tag = tags > q->tags ? tags : 0u,
            .tag_at = tags > q->tags ? eng->tag_undo[tags - 1u].at : 0u,
            .name = names > q->names ? names : 0u,
            .name_at = names > q->names ? eng->undo_at[names - 1u] : 0u,
            .before = wf_type_last_answer(eng, bucket),
            .failure = failure,
            .from = q->from,
            .to = wf_type_state(eng),
        };
        memcpy(answer->record, record, size);
        eng->type_log.last[bucket] = eng->type_answer_count;
        eng->type_answer_count += 1u;
        eng->type_kept += 1u;
    }
}
_Static_assert(sizeof(WfExprInfo) == sizeof(((WfTypeAnswer*)0)->record), "an answer holds a record");

// Ends the question Q, whose answer is RECORD, SIZE bytes, if it is OK, and NEXT the token behind it.
static inline void wf_type_question_end(WfEngine* eng, const WfTypeQuestion* q, bool ok, uint32_t next, const void* record, size_t size)
{
    eng->type_depth -= 1u;
    if (BUSTER_UNLIKELY(!q->outermost && ok && q->number != eng->type_questions))
    {
        wf_type_keep_answer_cold(eng, q, next, record, size);
    }
}
