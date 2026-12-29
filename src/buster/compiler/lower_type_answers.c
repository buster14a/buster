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
// - const_undecided is as it was, and either both times something had failed already or neither time.
// What the reading did to const_undecided is done again, and it fails again with the same message: a trial that fails is followed by another one.
// wf_type_answers_drop forgets all where the tokens' meaning can change, when a `const` object of a function gets its value, and where there is no
// room for more.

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
    return (uint8_t)((eng->const_undecided ? BUSTER_WF_TYPE_UNDECIDED : 0u) | (eng->failed ? BUSTER_WF_TYPE_FAILED : 0u));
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

// The last answer with this hash, or BUSTER_WF_TYPE_NO_ANSWER. Nothing clears type_last: an entry from before leads to an answer with another hash.
static inline uint32_t wf_type_last_answer(const WfEngine* eng, uint32_t bucket)
{
    const WfConstTables* const t = eng->constants;
    const uint32_t last = t->type_last[bucket];
    return last < eng->type_answer_count && t->type_answers[last].at % BUSTER_WF_TYPE_BUCKETS == bucket ? last : BUSTER_WF_TYPE_NO_ANSWER;
}

// Looks for the answer that this question has had, or returns NULL.
BUSTER_WF_PRESERVE_COLD
static const WfTypeAnswer* wf_type_find_answer_cold(const WfEngine* eng, uint32_t at, uint32_t how, uint32_t limit)
{
    const WfTypeAnswer* const answers = eng->constants->type_answers;
    const uint32_t slice = wf_type_slice(eng);
    const uint8_t from = wf_type_state(eng);
    const WfTypeAnswer* found = NULL;
    for (uint32_t i = wf_type_last_answer(eng, at % BUSTER_WF_TYPE_BUCKETS); i != BUSTER_WF_TYPE_NO_ANSWER && found == NULL; i = answers[i].before)
    {
        const WfTypeAnswer* const a = &answers[i];
        const bool same = a->at == at && a->how == how && a->slice == slice && a->from == from;
        const bool ends = a->limit == limit || (a->next < a->limit && a->next < limit);
        const bool tags = a->tag == 0u || (a->tag <= eng->tag_undo_count && eng->tag_undo[a->tag - 1u].at == a->tag_at);
        const bool names = a->name == 0u || (a->name <= eng->undo_count && eng->undo_at[a->name - 1u] == a->name_at);
        found = same && ends && tags && names ? a : NULL;
    }
    return found;
}

// Fails as the reading that gave ANSWER did. A message that names something goes back to the buffer where that one had it.
BUSTER_WF_PRESERVE_COLD
static void wf_type_fail_again_cold(WfEngine* eng, const WfTypeAnswer* answer)
{
    const char* const kept = eng->constants->type_reasons;
    const char* reason = answer->reason;
    if ((uintptr_t)reason - (uintptr_t)kept < BUSTER_WF_TYPE_FAIL_BYTES)
    {
        memcpy(eng->fail_text, reason, strlen(reason) + 1u);
        reason = eng->fail_text;
    }
    if ((answer->to & BUSTER_WF_TYPE_UNTYPED) != 0u)
    {
        wf_fail_untyped_cold(eng, reason);
    }
    else
    {
        wf_fail_cold(eng, reason);
    }
}

// The answer that the question HOW about the tokens from AT on, up to LIMIT, has had, or NULL.
static inline const WfTypeAnswer* wf_type_asked(WfEngine* eng, uint32_t at, uint32_t how, uint32_t limit)
{
    const WfTypeAnswer* const answer = eng->type_depth != 0u && eng->type_answer_count != 0u ? wf_type_find_answer_cold(eng, at, how, limit) : NULL;
    if (BUSTER_UNLIKELY(answer != NULL))
    {
        eng->const_undecided = (answer->to & BUSTER_WF_TYPE_UNDECIDED) != 0u;
        if (BUSTER_UNLIKELY(answer->reason != NULL))
        {
            wf_type_fail_again_cold(eng, answer);
        }
    }
    return answer;
}

// A message that stays as it is: REASON, or a copy if it is in the buffer that the next one overwrites. NULL if there is no room.
BUSTER_WF_PRESERVE_COLD
static const char* wf_type_keep_reason_cold(WfEngine* eng, const char* reason)
{
    if (reason == eng->fail_text)
    {
        const uint32_t bytes = (uint32_t)strlen(eng->fail_text);
        const bool room = eng->type_reason_bytes + bytes < BUSTER_WF_TYPE_FAIL_BYTES;
        char* const copy = eng->constants->type_reasons + eng->type_reason_bytes;
        if (room)
        {
            memcpy(copy, eng->fail_text, bytes);
            copy[bytes] = '\0';
            eng->type_reason_bytes += bytes + 1u;
        }
        reason = room ? copy : NULL;
    }
    return reason;
}

// Keeps the answer RECORD, SIZE bytes, to the question Q about the tokens in front of NEXT.
BUSTER_WF_PRESERVE_COLD
static void wf_type_keep_answer_cold(WfEngine* eng, const WfTypeQuestion* q, uint32_t next, const void* record, size_t size)
{
    WfConstTables* const t = eng->constants;
    if (eng->type_answer_count == BUSTER_WF_TYPE_ANSWERS)
    {
        wf_type_answers_drop(eng);
    }
    const bool fails = eng->failed && (q->from & BUSTER_WF_TYPE_FAILED) == 0u;
    const char* const reason = fails ? wf_type_keep_reason_cold(eng, eng->fail_reason) : NULL;
    const uint32_t bucket = q->at % BUSTER_WF_TYPE_BUCKETS;
    const uint32_t tags = eng->tag_undo_count;
    const uint32_t names = eng->undo_count;
    WfTypeAnswer* const answer = &t->type_answers[eng->type_answer_count];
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
        .reason = reason,
        .before = (uint16_t)wf_type_last_answer(eng, bucket),
        .from = q->from,
        .to = (uint8_t)(wf_type_state(eng) | (fails && eng->fail_untyped ? BUSTER_WF_TYPE_UNTYPED : 0u)),
    };
    if (!fails || reason != NULL)
    {
        memcpy(answer->record, record, size);
        t->type_last[bucket] = (uint16_t)eng->type_answer_count;
        eng->type_answer_count += 1u;
    }
}
_Static_assert(sizeof(WfExprInfo) == sizeof(((WfTypeAnswer*)0)->record) && BUSTER_WF_TYPE_ANSWERS < BUSTER_WF_TYPE_NO_ANSWER, "an answer holds a record");

// Ends the question Q, whose answer is RECORD, SIZE bytes, if it is OK, and NEXT the token behind it.
static inline void wf_type_question_end(WfEngine* eng, const WfTypeQuestion* q, bool ok, uint32_t next, const void* record, size_t size)
{
    eng->type_depth -= 1u;
    if (BUSTER_UNLIKELY(!q->outermost && ok && q->number != eng->type_questions))
    {
        wf_type_keep_answer_cold(eng, q, next, record, size);
    }
}
