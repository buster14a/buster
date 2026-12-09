// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the tape path says (#4403, #3817's step 4): the reporting variant's own (c_tape_r.c, BUSTER_TAPE_REPORT), which
// compiles a unit the plain one left for a warning this file knows, says the warning as clang does and goes on.
// Included by c_tape_cc.c in that variant alone; the unit every silent compile runs has none of it.
//
// One family so far: -Wshift-op-parentheses, clang's DiagnoseAdditionInShift. The generator's reduction of a << or
// a >> whose operand is a + or a - (tape_cc_precedence_check) only counts what the full expression has to say
// (tape_report_pending). At the full expression's end (BUSTER_TAPE_SEQ_END) its tokens, which the window keeps from
// its first one, are looked at again here: each token's depth in the brackets, which + - * & are binary (the token
// before ends an operand), and for each shift its two operands' extents and their roots, the lowest binary operator
// at the shift's depth. That is the rule clang applies to its tree, and it is the tokens' alone. An operand whose
// root is a + or a - is said: the warning at that operator with the operand's range and the shift's token, and the
// note with its two insertions, in clang's layout (pp_diagnostic_snippet's, for one line of plain text). The look
// must find what the generator counted, as many operands of as many >> and as many right ones, or the unit leaves:
// the generator's operands are its values' shapes, this file's are the tokens', and neither reads the other's.
//
// What it can't say exactly leaves the unit, as the plain unit left it, for the full pipeline: a token of the
// warning that was not written where it lies (a macro's expansion's), a file with a #line or made a system header's
// by a pragma, a #pragma that maps diagnostics, tokens it doesn't read (a brace, a keyword other than sizeof, _Alignof
// and a type's), a range over more than one line, a line with a byte that is no plain text, or anything its checks
// of the text against the tokens don't confirm.
//
// It stays a token at a time: it runs for the full expressions that have something to say (236 of musl's units have
// one such expression each), and each is a few dozen tokens.

#ifndef BUSTER_C_TAPE_REPORT_C
#define BUSTER_C_TAPE_REPORT_C

#include "buster/compiler/c_tape_sequence.c"

#include <stdarg.h>
#include <stdio.h>

// Why the variant leaves a unit: what it couldn't say exactly, by what stopped it.
#define BUSTER_TAPE_REPORT_REASON(cause) "a warning the reporting variant can't say exactly (" cause ")"
#define BUSTER_TAPE_REPORT_TOKENS 512u   // a full expression of more tokens isn't looked at
#define BUSTER_TAPE_REPORT_SHIFTS 32u    // nor one with more shifts
#define BUSTER_TAPE_REPORT_DEPTH 64u     // or brackets, or inclusions, nested deeper
#define BUSTER_TAPE_REPORT_LINE 4096u    // or a line longer (clang shows no longer one either)
#define BUSTER_TAPE_REPORT_BYTES (UINT64_C(1) << 22)
#define BUSTER_TAPE_REPORT_TAB 8u
#define BUSTER_TAPE_REPORT_GUTTER 4u
#define BUSTER_TAPE_REPORT_LINES 16u     // clang's -fcaret-diagnostics-max-lines, which the gutter's width allows for
// The key of the include stack last printed, before any (clang's LastIncludeLoc): no inclusion's.
#define BUSTER_TAPE_REPORT_NO_STACK (UINT32_MAX - 1u)

// One operand to say, in TapeCC.report_pending: the count, how many are a >>'s and how many a right operand, ten bits
// each (a full expression past them matches nothing and leaves).
#define BUSTER_TAPE_REPORT_ONE(shr, right) (1u + ((uint32_t)(shr) << 10) + ((uint32_t)(right) << 20))

struct TapeReport
{
    char* text;                // what the unit has said so far
    uint64_t used;
    uint32_t warnings;
    uint32_t last_stack;       // the inclusion whose include stack was printed last
};

// The unit's report, made at its first use.
static TapeReport* tape_report_of(TapeCC* cc)
{
    if (cc->report == NULL)
    {
        TapeReport* const report = (TapeReport*)tape_arena_bump(cc->arena, sizeof(TapeReport), 8);
        char* const text = report != NULL
                               ? ((cc->arena->spans != NULL && cc->arena->spans->report_text != NULL)
                                      ? cc->arena->spans->report_text
                                      : (char*)tape_arena_span(cc->arena, BUSTER_TAPE_REPORT_BYTES))
                               : NULL;
        if (text != NULL)
        {
            *report = (TapeReport){ .text = text, .last_stack = BUSTER_TAPE_REPORT_NO_STACK };
            cc->report = report;
        }
    }
    return cc->report;
}

static void tape_report_bytes(TapeCC* cc, TapeReport* report, const char* bytes, uint64_t count)
{
    if (report->used + count > BUSTER_TAPE_REPORT_BYTES)
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("more text than its buffer holds"));
    }
    else
    {
        memcpy(report->text + report->used, bytes, count);
        report->used += count;
    }
}

static __attribute__((format(printf, 3, 4))) void tape_report_format(TapeCC* cc, TapeReport* report, const char* format, ...)
{
    char buffer[BUSTER_TAPE_REPORT_LINE + 512u];
    va_list arguments;
    va_start(arguments, format);
    const int written = vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    if (written < 0 || (size_t)written >= sizeof(buffer))
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("more text than its buffer holds"));
    }
    else
    {
        tape_report_bytes(cc, report, buffer, (uint64_t)written);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Places.

// A token of the full expression as the text has it.
typedef struct TapeReportSpot TapeReportSpot;
struct TapeReportSpot
{
    uint32_t inclusion;
    uint32_t place;            // its first byte, from Tape.front_text
    uint32_t length;           // its bytes
};

// The newlines of text[from, to): 64 bytes a step.
static uint32_t tape_report_newlines(const uint8_t* text, uint32_t from, uint32_t to)
{
    const __m512i newline = _mm512_set1_epi8('\n');
    uint32_t count = 0;
    for (uint32_t at = from; at < to; at += 64)
    {
        const uint32_t left = to - at;
        const __mmask64 live = left >= 64u ? ~UINT64_C(0) : _bzhi_u64(~UINT64_C(0), left);
        count += (uint32_t)_mm_popcnt_u64(_mm512_mask_cmpeq_epi8_mask(live, _mm512_maskz_loadu_epi8(live, text + at), newline));
    }
    return count;
}

// The bytes of a token of kind `kind` and data `id` at `place` of the inclusion `origin`, as the text has them there:
// its spelling for a punctuator, its name for an identifier, a number's or a literal's bytes to their end. False where
// the token has no place, its inclusion isn't exact, or the text there isn't the token (a splice inside it, a prefix
// the place doesn't start at). tape_report_spot: the token at window index `at`.
static bool tape_report_spot_of(const TapeCC* cc, uint32_t kind, uint32_t id, uint32_t place, uint32_t origin, TapeReportSpot* spot)
{
    const Tape* const tape = cc->tape;
    bool ok = place != BUSTER_TAPE_PLACE_NONE && origin < tape->inclusion_count && tape->inclusions[origin].exact != 0;
    uint32_t length = 0;
    if (ok)
    {
        const TapeInclusion* const inclusion = tape->inclusions + origin;
        const uint8_t* const text = tape->front_text + place;
        const uint32_t left = inclusion->text + inclusion->text_length - place;
        ok = place >= inclusion->text && place < inclusion->text + inclusion->text_length;
        if (!ok)
        {
        }
        else if (kind == TAPE_IDENT)
        {
            length = tape_ident_length(tape->names, id);
            ok = length <= left && memcmp(text, tape_ident_text(tape->names, id), length) == 0;
        }
        else if (BUSTER_TAPE_KIND_INT(kind) || kind == TAPE_NUMBER || kind == TAPE_STRING)
        {
            // A literal's prefix, then to its closing quote; else a number's digits, letters and points, and a sign
            // after an exponent's letter.
            uint32_t i = 0;
            while (i < left && i < 2u && (text[i] == 'L' || text[i] == 'u' || text[i] == 'U' || text[i] == '8'))
            {
                i += 1;
            }
            const bool quoted = i < left && (text[i] == '"' || text[i] == '\'');
            if (quoted)
            {
                const uint8_t quote = text[i];
                i += 1;
                while (i < left && text[i] != quote && text[i] != '\n')
                {
                    i += text[i] == '\\' ? 2u : 1u;
                }
                ok = i < left && text[i] == quote && (kind == TAPE_STRING) == (quote == '"');
                length = i + 1u;
            }
            else
            {
                i = 0;
                bool digits = true;
                while (digits && i < left)
                {
                    const uint8_t c = text[i];
                    const bool sign = (c == '+' || c == '-') && i != 0 && (text[i - 1u] == 'e' || text[i - 1u] == 'E' || text[i - 1u] == 'p' || text[i - 1u] == 'P');
                    digits = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.' || sign;
                    i += digits ? 1u : 0u;
                }
                ok = kind != TAPE_STRING && i != 0 && ((text[0] >= '0' && text[0] <= '9') || text[0] == '.');
                length = i;
            }
            // (A backslash right after it would be a splice inside the token, which the lexer joined.)
            ok = ok && (length >= left || text[length] != '\\');
        }
        else if (kind < TAPE_KW_FIRST)
        {
            const char* const spelling = tape_kind_spellings[kind];
            length = spelling != NULL ? (uint32_t)strlen(spelling) : 0;
            ok = length != 0 && length <= left && memcmp(text, spelling, length) == 0;
        }
        else
        {
            // A keyword: its letters.
            while (length < left && ((text[length] >= 'a' && text[length] <= 'z') || (text[length] >= 'A' && text[length] <= 'Z') || (text[length] >= '0' && text[length] <= '9') || text[length] == '_'))
            {
                length += 1;
            }
            ok = length != 0 && kind <= TAPE_KW_LAST && (length >= left || text[length] != '\\');
        }
    }
    *spot = (TapeReportSpot){ .inclusion = origin, .place = place, .length = length };
    return ok;
}

static bool tape_report_spot(const TapeCC* cc, uint32_t at, TapeReportSpot* spot)
{
    return tape_report_spot_of(cc, cc->kinds[at], cc->data[at], cc->tape->places[at], cc->tape->origins[at], spot);
}

// ---------------------------------------------------------------------------------------------------------------------
// The text, in clang's layout.

// A diagnostic's line of source and the marks under it (clang's emitSnippetAndCaret, as pp_diagnostic_snippet has
// it, for one line of plain text): the gutter with the line's number, the line with its tabs shown as spaces to the
// next stop of eight (counted from the tab before), then `~` under each range, `^` under the caret, and under them
// the insertions at their places. `ranges` and `insertions` are bytes of the line; an insertion widens the marks'
// line to its place, as clang's zero-width range does.
typedef struct TapeReportSnippet TapeReportSnippet;
struct TapeReportSnippet
{
    const uint8_t* line;
    uint32_t length;
    uint32_t number;
    uint32_t caret;            // a byte of the line
    uint32_t range_count;
    uint32_t ranges[2][2];     // bytes [begin, end)
    uint32_t insertion_count;
    uint32_t insertions[3];
    const char* inserted[3];
};

static uint32_t tape_report_digits(uint32_t value)
{
    uint32_t digits = 1;
    for (uint64_t power = 10; power <= value; power *= 10)
    {
        digits += 1;
    }
    return digits;
}

static void tape_report_snippet(TapeCC* cc, TapeReport* report, const TapeReportSnippet* snippet)
{
    // Each byte's column in the line as shown, and the line's width after its last.
    uint16_t columns[BUSTER_TAPE_REPORT_LINE + 1u];
    char shown[BUSTER_TAPE_REPORT_LINE * BUSTER_TAPE_REPORT_TAB + 2u];
    char marks[BUSTER_TAPE_REPORT_LINE * BUSTER_TAPE_REPORT_TAB + 2u];
    const uint32_t length = snippet->length;
    uint32_t column = 0;
    uint32_t tab_end = 0;
    bool plain = length <= BUSTER_TAPE_REPORT_LINE;
    for (uint32_t i = 0; plain && i < length; i += 1)
    {
        const uint8_t byte = snippet->line[i];
        columns[i] = (uint16_t)column;
        if (byte == '\t')
        {
            const uint32_t spaces = BUSTER_TAPE_REPORT_TAB - (i - tab_end) % BUSTER_TAPE_REPORT_TAB;
            memset(shown + column, ' ', spaces);
            column += spaces;
            tab_end = i + 1u;
        }
        else
        {
            plain = byte >= 32u && byte < 127u;
            shown[column] = (char)byte;
            column += 1;
        }
    }
    if (!plain || column > UINT16_MAX)
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("a line that is not plain text"));
    }
    else
    {
        columns[length] = (uint16_t)column;
        const uint32_t widest = tape_report_digits(snippet->number + BUSTER_TAPE_REPORT_LINES);
        const uint32_t gutter = widest > BUSTER_TAPE_REPORT_GUTTER ? widest : BUSTER_TAPE_REPORT_GUTTER;
        const uint32_t digits = tape_report_digits(snippet->number);
        tape_report_format(cc, report, "%*s%u | ", (int)(gutter + 1u > digits ? gutter + 1u - digits : 0u), "", snippet->number);
        tape_report_bytes(cc, report, shown, column);
        tape_report_bytes(cc, report, "\n", 1);
        // The marks: each range's bytes but the blanks at its ends (clang's highlightRange), by their columns.
        uint32_t marked = 0;
        for (uint32_t r = 0; r < snippet->range_count + snippet->insertion_count; r += 1)
        {
            const bool insertion = r >= snippet->range_count;
            uint32_t start = insertion ? snippet->insertions[r - snippet->range_count] : snippet->ranges[r][0];
            uint32_t end = insertion ? start : snippet->ranges[r][1];
            end = end < length ? end : length;
            while (start < length && (snippet->line[start] == ' ' || snippet->line[start] == '\t'))
            {
                start += 1;
            }
            while (end != 0 && (snippet->line[end - 1u] == ' ' || snippet->line[end - 1u] == '\t'))
            {
                end -= 1;
            }
            if (start <= end)
            {
                const uint32_t first = columns[start];
                const uint32_t last = columns[end];
                for (uint32_t i = marked; i < last; i += 1)
                {
                    marks[i] = ' ';
                }
                marked = last > marked ? last : marked;
                memset(marks + first, '~', last - first);
            }
        }
        const uint32_t caret = columns[snippet->caret < length ? snippet->caret : length];
        for (uint32_t i = marked; i < caret; i += 1)
        {
            marks[i] = ' ';
        }
        marks[caret] = '^';
        marked = caret + 1u > marked ? caret + 1u : marked;
        tape_report_format(cc, report, "%*s| ", (int)(gutter + 2u), "");
        tape_report_bytes(cc, report, marks, marked);
        tape_report_bytes(cc, report, "\n", 1);
        // The insertions, in the text's order, each at its place's column (they are a byte each here).
        if (snippet->insertion_count != 0)
        {
            tape_report_format(cc, report, "%*s| ", (int)(gutter + 2u), "");
            uint32_t at = 0;
            for (uint32_t i = 0; i < snippet->insertion_count; i += 1)
            {
                const uint32_t target = columns[snippet->insertions[i] < length ? snippet->insertions[i] : length];
                const uint32_t spaces = target > at ? target - at : 0;
                tape_report_format(cc, report, "%*s%s", (int)spaces, "", snippet->inserted[i]);
                at += spaces + (uint32_t)strlen(snippet->inserted[i]);
            }
            tape_report_bytes(cc, report, "\n", 1);
        }
    }
}

// The line of `place` in its inclusion's text: its number, where it starts and its bytes to the newline or the
// carriage return that ends it. False for a line clang would not show whole.
static bool tape_report_line(const Tape* tape, const TapeInclusion* inclusion, uint32_t place, uint32_t* number, uint32_t* start, uint32_t* length)
{
    const uint8_t* const text = tape->front_text;
    uint32_t begin = place;
    while (begin > inclusion->text && text[begin - 1u] != '\n')
    {
        begin -= 1;
    }
    const uint32_t limit = inclusion->text + inclusion->text_length;
    uint32_t end = place;
    while (end < limit && text[end] != '\n' && text[end] != '\r')
    {
        end += 1;
    }
    *number = tape_report_newlines(text, inclusion->text, begin) + 1u;
    *start = begin;
    *length = end - begin;
    return end - begin <= BUSTER_TAPE_REPORT_LINE;
}

// "In file included from" for each #include between the main file and `origin`'s file, the outermost first, where the
// stack differs from the last one printed (clang's emitIncludeStack; a note prints none, and none follows here).
static void tape_report_stack(TapeCC* cc, TapeReport* report, uint32_t origin)
{
    const Tape* const tape = cc->tape;
    const uint32_t key = tape->inclusions[origin].parent == BUSTER_TAPE_INCLUSION_NONE ? BUSTER_TAPE_INCLUSION_NONE : origin;
    if (report->last_stack != key)
    {
        report->last_stack = key;
        uint32_t chain[BUSTER_TAPE_REPORT_DEPTH];
        uint32_t depth = 0;
        uint32_t at = origin;
        bool ok = true;
        while (ok && tape->inclusions[at].parent != BUSTER_TAPE_INCLUSION_NONE)
        {
            const uint32_t parent = tape->inclusions[at].parent;
            ok = depth < BUSTER_TAPE_REPORT_DEPTH && parent < tape->inclusion_count && tape->inclusions[parent].exact != 0 &&
                 tape->inclusions[at].parent_place != BUSTER_TAPE_PLACE_NONE;
            if (ok)
            {
                chain[depth] = at;
                depth += 1;
                at = parent;
            }
        }
        if (!ok)
        {
            tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("an include stack it doesn't have"));
        }
        for (uint32_t i = depth; ok && i-- > 0;)
        {
            const TapeInclusion* const child = tape->inclusions + chain[i];
            const TapeInclusion* const parent = tape->inclusions + child->parent;
            const uint32_t line = tape_report_newlines(tape->front_text, parent->text, child->parent_place) + 1u;
            tape_report_format(cc, report, "In file included from %.*s:%u:\n", (int)parent->path_length, (const char*)tape->report_names + parent->path, line);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// -Wshift-op-parentheses.

// One operand of a shift that is a + or a -: the warning and its note. `first` and `last` are the operand's first and
// last tokens, `root` its + or -, `shift` the shift's token (window indices).
static void tape_report_shift(TapeCC* cc, uint32_t first, uint32_t last, uint32_t root, uint32_t shift)
{
    const Tape* const tape = cc->tape;
    TapeReport* const report = tape_report_of(cc);
    TapeReportSpot begin;
    TapeReportSpot end;
    TapeReportSpot caret;
    TapeReportSpot outer;
    bool ok = report != NULL && tape_report_spot(cc, first, &begin) && tape_report_spot(cc, last, &end) && tape_report_spot(cc, root, &caret) &&
              tape_report_spot(cc, shift, &outer) && begin.inclusion == caret.inclusion && end.inclusion == caret.inclusion && outer.inclusion == caret.inclusion &&
              !tape->report_mapped;
    const TapeInclusion* const inclusion = ok ? tape->inclusions + caret.inclusion : NULL;
    uint32_t number = 0;
    uint32_t start = 0;
    uint32_t length = 0;
    ok = ok && tape_report_line(tape, inclusion, caret.place, &number, &start, &length);
    // One line holds it all.
    ok = ok && begin.place >= start && begin.place <= caret.place && end.place >= caret.place && end.place + end.length <= start + length &&
         outer.place >= start && outer.place + outer.length <= start + length;
    if (!ok)
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("a token not written where it lies, or not on the caret's line"));
    }
    else if (inclusion->system == 0)
    {
        // (clang says nothing of a system header's.)
        const char* const added = cc->kinds[root] == TAPE_PLUS ? "+" : "-";
        const char* const shifted = cc->kinds[shift] == TAPE_SHL ? "<<" : ">>";
        const char* const path = (const char*)tape->report_names + inclusion->path;
        const uint32_t column = caret.place - start + 1u;
        tape_report_stack(cc, report, caret.inclusion);
        tape_report_format(cc, report, "%.*s:%u:%u: warning: operator '%s' has lower precedence than '%s'; '%s' will be evaluated first [-Wshift-op-parentheses]\n",
                           (int)inclusion->path_length, path, number, column, shifted, added, added);
        TapeReportSnippet snippet = {
            .line = tape->front_text + start,
            .length = length,
            .number = number,
            .caret = caret.place - start,
            .range_count = 2,
            .ranges = { { begin.place - start, end.place + end.length - start }, { outer.place - start, outer.place + outer.length - start } },
        };
        tape_report_snippet(cc, report, &snippet);
        tape_report_format(cc, report, "%.*s:%u:%u: note: place parentheses around the '%s' expression to silence this warning\n", (int)inclusion->path_length, path,
                           number, column, added);
        snippet.range_count = 0;
        snippet.insertion_count = 2;
        snippet.insertions[0] = begin.place - start;
        snippet.insertions[1] = end.place + end.length - start;
        snippet.inserted[0] = "(";
        snippet.inserted[1] = ")";
        tape_report_snippet(cc, report, &snippet);
        report->warnings += 1;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// -Wstring-plus-int: single-line and multi-line concatenated string literal + integer, in clang's exact layout.

static const char* tape_report_int_type_name(uint32_t bare)
{
    const char* name = NULL;
    switch (bare)
    {
        case BUSTER_TAPE_T_INT: name = "int"; break;
        case BUSTER_TAPE_T_UINT: name = "unsigned int"; break;
        case BUSTER_TAPE_T_LONG: name = "long"; break;
        case BUSTER_TAPE_T_ULONG: name = "unsigned long"; break;
        case BUSTER_TAPE_T_LLONG: name = "long long"; break;
        case BUSTER_TAPE_T_ULLONG: name = "unsigned long long"; break;
        default: break;
    }
    return name;
}

// Expand one source line into plain ASCII `shown` + byte-to-column map `columns`. Returns false if not plain text.
static bool tape_report_expand_line(const uint8_t* line, uint32_t length, char* shown, uint16_t* columns, uint32_t* out_col)
{
    uint32_t column = 0u;
    uint32_t tab_end = 0u;
    bool plain = length <= BUSTER_TAPE_REPORT_LINE;
    for (uint32_t i = 0u; plain && i < length; i += 1u)
    {
        const uint8_t byte = line[i];
        columns[i] = (uint16_t)column;
        if (byte == '\t')
        {
            const uint32_t spaces = BUSTER_TAPE_REPORT_TAB - (i - tab_end) % BUSTER_TAPE_REPORT_TAB;
            memset(shown + column, ' ', spaces);
            column += spaces;
            tab_end = i + 1u;
        }
        else
        {
            plain = byte >= 32u && byte < 127u;
            shown[column] = (char)byte;
            column += 1u;
        }
    }
    if (plain && column <= UINT16_MAX)
    {
        columns[length] = (uint16_t)column;
        *out_col = column;
    }
    else
    {
        plain = false;
    }
    return plain;
}

static void tape_report_string_plus_one(TapeCC* cc, uint32_t s_first, uint32_t s_last, uint32_t op_tok, uint32_t r_first, uint32_t r_last, uint32_t bare_type)
{
    const Tape* const tape = cc->tape;
    TapeReport* const report = tape_report_of(cc);
    const char* const tname = tape_report_int_type_name(bare_type);
    TapeReportSpot s0_spot;
    TapeReportSpot sl_spot;
    TapeReportSpot op_spot;
    TapeReportSpot r0_spot;
    TapeReportSpot rl_spot;
    bool ok = report != NULL && tname != NULL && !tape->report_mapped &&
              tape_report_spot(cc, s_first, &s0_spot) && tape_report_spot(cc, s_last, &sl_spot) &&
              tape_report_spot(cc, op_tok, &op_spot) && tape_report_spot(cc, r_first, &r0_spot) &&
              tape_report_spot(cc, r_last, &rl_spot) &&
              s0_spot.inclusion == op_spot.inclusion && sl_spot.inclusion == op_spot.inclusion &&
              r0_spot.inclusion == op_spot.inclusion && rl_spot.inclusion == op_spot.inclusion &&
              s0_spot.place <= sl_spot.place && sl_spot.place + sl_spot.length <= op_spot.place &&
              op_spot.place + op_spot.length <= r0_spot.place && r0_spot.place <= rl_spot.place;
    // Reject any character literal token inside the right operand (would also trigger -Wstring-plus-char).
    for (uint32_t t = r_first; ok && t <= r_last; t += 1u)
    {
        TapeReportSpot rs;
        ok = tape_report_spot(cc, t, &rs) && rs.inclusion == op_spot.inclusion;
        if (ok)
        {
            const uint8_t* const tx = tape->front_text + rs.place;
            uint32_t p = 0u;
            while (p < rs.length && p < 2u && (tx[p] == 'L' || tx[p] == 'u' || tx[p] == 'U' || tx[p] == '8'))
            {
                p += 1u;
            }
            if (p < rs.length && tx[p] == '\'')
            {
                ok = false;
            }
        }
    }
    const TapeInclusion* const inclusion = ok ? tape->inclusions + op_spot.inclusion : NULL;
    uint32_t op_num = 0u;
    uint32_t op_lstart = 0u;
    uint32_t op_llen = 0u;
    uint32_t s0_num = 0u;
    uint32_t s0_lstart = 0u;
    uint32_t s0_llen = 0u;
    ok = ok && tape_report_line(tape, inclusion, op_spot.place, &op_num, &op_lstart, &op_llen) &&
         tape_report_line(tape, inclusion, s0_spot.place, &s0_num, &s0_lstart, &s0_llen);
    ok = ok && r0_spot.place >= op_lstart && rl_spot.place + rl_spot.length <= op_lstart + op_llen &&
         s0_num <= op_num && op_num - s0_num < BUSTER_TAPE_REPORT_LINES;
    // Collect line boundaries for multi-line string literals (e.g. musl iconv.c).
    uint32_t line_starts[BUSTER_TAPE_REPORT_LINES];
    uint32_t line_lens[BUSTER_TAPE_REPORT_LINES];
    const uint32_t nlines = ok ? (op_num - s0_num + 1u) : 0u;
    if (ok && nlines > 1u)
    {
        uint32_t cur = s0_lstart;
        const uint32_t inc_end = inclusion->text + inclusion->text_length;
        for (uint32_t li = 0u; ok && li < nlines; li += 1u)
        {
            uint32_t ln = 0u;
            uint32_t ls = 0u;
            uint32_t ll = 0u;
            ok = cur < inc_end && tape_report_line(tape, inclusion, cur, &ln, &ls, &ll) && ln == s0_num + li;
            if (ok)
            {
                line_starts[li] = ls;
                line_lens[li] = ll;
                cur = ls + ll;
                if (cur < inc_end && tape->front_text[cur] == '\r')
                {
                    cur += 1u;
                }
                if (cur < inc_end && tape->front_text[cur] == '\n')
                {
                    cur += 1u;
                }
            }
        }
        ok = ok && line_starts[nlines - 1u] == op_lstart && line_lens[nlines - 1u] == op_llen;
    }
    if (!ok)
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("a token not written where it lies, or not on the caret's line"));
    }
    else if (inclusion->system == 0u)
    {
        const char* const path = (const char*)tape->report_names + inclusion->path;
        const uint32_t column = op_spot.place - op_lstart + 1u;
        tape_report_stack(cc, report, op_spot.inclusion);
        tape_report_format(cc, report, "%.*s:%u:%u: warning: adding '%s' to a string does not append to the string [-Wstring-plus-int]\n",
                           (int)inclusion->path_length, path, op_num, column, tname);
        if (nlines == 1u)
        {
            TapeReportSnippet snippet = {
                .line = tape->front_text + op_lstart,
                .length = op_llen,
                .number = op_num,
                .caret = op_spot.place - op_lstart,
                .range_count = 1,
                .ranges = { { s0_spot.place - op_lstart, rl_spot.place + rl_spot.length - op_lstart }, { 0, 0 } },
            };
            tape_report_snippet(cc, report, &snippet);
            tape_report_format(cc, report, "%.*s:%u:%u: note: use array indexing to silence this warning\n",
                               (int)inclusion->path_length, path, op_num, column);
            snippet.range_count = 0;
            snippet.insertion_count = 3;
            snippet.insertions[0] = s0_spot.place - op_lstart;
            snippet.insertions[1] = op_spot.place - op_lstart;
            snippet.insertions[2] = rl_spot.place + rl_spot.length - op_lstart;
            snippet.inserted[0] = "&";
            snippet.inserted[1] = "[";
            snippet.inserted[2] = "]";
            tape_report_snippet(cc, report, &snippet);
        }
        else
        {
            uint16_t columns[BUSTER_TAPE_REPORT_LINE + 1u];
            char shown[BUSTER_TAPE_REPORT_LINE * BUSTER_TAPE_REPORT_TAB + 2u];
            char marks[BUSTER_TAPE_REPORT_LINE * BUSTER_TAPE_REPORT_TAB + 2u];
            const uint32_t widest = tape_report_digits(op_num + BUSTER_TAPE_REPORT_LINES);
            const uint32_t gutter = widest > BUSTER_TAPE_REPORT_GUTTER ? widest : BUSTER_TAPE_REPORT_GUTTER;
            bool plain = true;
            // Warning multi-line snippet.
            for (uint32_t li = 0u; plain && li < nlines; li += 1u)
            {
                const uint32_t lnum = s0_num + li;
                const uint32_t ls = line_starts[li];
                const uint32_t ll = line_lens[li];
                const uint8_t* const ltext = tape->front_text + ls;
                uint32_t scol = 0u;
                plain = tape_report_expand_line(ltext, ll, shown, columns, &scol);
                if (plain)
                {
                    const uint32_t digits = tape_report_digits(lnum);
                    tape_report_format(cc, report, "%*s%u | ", (int)(gutter + 1u > digits ? gutter + 1u - digits : 0u), "", lnum);
                    tape_report_bytes(cc, report, shown, scol);
                    tape_report_bytes(cc, report, "\n", 1);
                    uint32_t rstart = li == 0u ? (s0_spot.place - ls) : 0u;
                    uint32_t rend = li + 1u == nlines ? (rl_spot.place + rl_spot.length - ls) : ll;
                    while (rstart < ll && (ltext[rstart] == ' ' || ltext[rstart] == '\t'))
                    {
                        rstart += 1u;
                    }
                    while (rend != 0u && (ltext[rend - 1u] == ' ' || ltext[rend - 1u] == '\t'))
                    {
                        rend -= 1u;
                    }
                    uint32_t marked = 0u;
                    if (rstart < rend)
                    {
                        const uint32_t c0 = columns[rstart];
                        const uint32_t c1 = columns[rend];
                        memset(marks, ' ', c0);
                        memset(marks + c0, '~', c1 - c0);
                        marked = c1;
                    }
                    if (li + 1u == nlines)
                    {
                        const uint32_t caret = columns[op_spot.place - ls];
                        for (uint32_t i = marked; i < caret; i += 1u)
                        {
                            marks[i] = ' ';
                        }
                        marks[caret] = '^';
                        marked = caret + 1u > marked ? caret + 1u : marked;
                    }
                    tape_report_format(cc, report, "%*s| ", (int)(gutter + 2u), "");
                    tape_report_bytes(cc, report, marks, marked);
                    tape_report_bytes(cc, report, "\n", 1);
                }
            }
            if (!plain)
            {
                tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("a line that is not plain text"));
            }
            else
            {
                // Note multi-line snippet with '&' on first line and '[ ... ]' on operator line.
                tape_report_format(cc, report, "%.*s:%u:%u: note: use array indexing to silence this warning\n",
                                   (int)inclusion->path_length, path, op_num, column);
                for (uint32_t li = 0u; li < nlines; li += 1u)
                {
                    const uint32_t lnum = s0_num + li;
                    const uint32_t ls = line_starts[li];
                    const uint32_t ll = line_lens[li];
                    const uint8_t* const ltext = tape->front_text + ls;
                    uint32_t scol = 0u;
                    (void)tape_report_expand_line(ltext, ll, shown, columns, &scol);
                    const uint32_t digits = tape_report_digits(lnum);
                    tape_report_format(cc, report, "%*s%u | ", (int)(gutter + 1u > digits ? gutter + 1u - digits : 0u), "", lnum);
                    tape_report_bytes(cc, report, shown, scol);
                    tape_report_bytes(cc, report, "\n", 1);
                    if (li == 0u)
                    {
                        const uint32_t c_amp = columns[s0_spot.place - ls];
                        memset(marks, ' ', c_amp);
                        tape_report_format(cc, report, "%*s| ", (int)(gutter + 2u), "");
                        tape_report_bytes(cc, report, marks, c_amp);
                        tape_report_bytes(cc, report, "\n", 1);
                        tape_report_format(cc, report, "%*s| %*s&\n", (int)(gutter + 2u), "", (int)c_amp, "");
                    }
                    else if (li + 1u == nlines)
                    {
                        const uint32_t c_op = columns[op_spot.place - ls];
                        const uint32_t c_end = columns[rl_spot.place + rl_spot.length - ls];
                        const uint32_t marked = c_end > c_op + 1u ? c_end : c_op + 1u;
                        memset(marks, ' ', marked);
                        marks[c_op] = '^';
                        tape_report_format(cc, report, "%*s| ", (int)(gutter + 2u), "");
                        tape_report_bytes(cc, report, marks, marked);
                        tape_report_bytes(cc, report, "\n", 1);
                        const uint32_t gap = c_end > c_op + 1u ? c_end - (c_op + 1u) : 0u;
                        tape_report_format(cc, report, "%*s| %*s[%*s]\n", (int)(gutter + 2u), "", (int)c_op, "", (int)gap, "");
                    }
                }
            }
        }
        report->warnings += 1u;
    }
}

static void tape_report_string_plus_expr(TapeCC* cc, uint32_t start, uint32_t end)
{
    const uint8_t* const kinds = cc->kinds;
    const uint32_t count = end - start;
    const uint32_t sp_count = cc->report_str_plus_count;
    uint32_t sp_types[8];
    memcpy(sp_types, cc->report_str_plus_types, sizeof(sp_types));
    cc->report_str_plus_count = 0u;
    uint16_t group[BUSTER_TAPE_REPORT_TOKENS];
    uint16_t partner[BUSTER_TAPE_REPORT_TOKENS];
    bool ends[BUSTER_TAPE_REPORT_TOKENS];
    uint16_t stack[BUSTER_TAPE_REPORT_DEPTH];
    uint32_t depth = 0u;
    bool ok = cc->bail == NULL && kinds == cc->tape->kinds && start < end && count <= BUSTER_TAPE_REPORT_TOKENS;
    for (uint32_t i = 0u; ok && i < count; i += 1u)
    {
        const uint32_t kind = kinds[start + i];
        const bool before = i != 0u && ends[i - 1u];
        group[i] = depth != 0u ? stack[depth - 1u] : UINT16_MAX;
        partner[i] = UINT16_MAX;
        ends[i] = false;
        if (kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE)
        {
            ok = depth < BUSTER_TAPE_REPORT_DEPTH;
            stack[ok ? depth : 0u] = (uint16_t)i;
            depth += 1u;
        }
        else if (kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE)
        {
            const uint32_t want = kind == TAPE_RPAREN ? TAPE_LPAREN : (kind == TAPE_RBRACKET ? TAPE_LBRACKET : TAPE_LBRACE);
            ok = depth != 0u && kinds[start + stack[depth != 0u ? depth - 1u : 0u]] == want;
            if (ok)
            {
                depth -= 1u;
                const uint32_t open = stack[depth];
                partner[i] = (uint16_t)open;
                partner[open] = (uint16_t)i;
                group[i] = depth != 0u ? stack[depth - 1u] : UINT16_MAX;
                if (kind == TAPE_RPAREN)
                {
                    const uint32_t inner = open + 1u < i ? kinds[start + open + 1u] : TAPE_END;
                    bool type = inner >= TAPE_KW_VOID && inner <= TAPE_KW_ATOMIC;
                    if (inner == TAPE_IDENT)
                    {
                        const uint32_t ident = cc->data[start + open + 1u];
                        type = ident < cc->ident_capacity && cc->bindings[ident].kind == TAPE_VALUE_TYPEDEF;
                    }
                    const uint32_t outside = open != 0u ? kinds[start + open - 1u] : TAPE_END;
                    ends[i] = !type || outside == TAPE_KW_SIZEOF || outside == TAPE_KW_ALIGNOF || (open != 0u && ends[open - 1u]);
                }
                else
                {
                    ends[i] = true;
                }
            }
        }
        else if (kind == TAPE_IDENT || BUSTER_TAPE_KIND_INT(kind) || kind == TAPE_NUMBER || kind == TAPE_STRING)
        {
            ends[i] = true;
        }
        else if (kind == TAPE_INC || kind == TAPE_DEC)
        {
            ends[i] = before;
        }
        else
        {
            ok = (kind >= TAPE_COMMA && kind <= TAPE_PIPE_ASSIGN && kind != TAPE_ELLIPSIS) ||
                 (kind >= TAPE_KW_VOID && kind <= TAPE_KW_ATOMIC && kind != TAPE_KW_TYPEOF && kind != TAPE_KW_AUTO_TYPE) ||
                 kind == TAPE_KW_SIZEOF || kind == TAPE_KW_ALIGNOF;
        }
    }
    ok = ok && depth == 0u;
    uint32_t said = 0u;
    for (uint32_t q = 1u; ok && q < count && cc->bail == NULL; q += 1u)
    {
        if (kinds[start + q] == TAPE_PLUS && kinds[start + q - 1u] == TAPE_STRING)
        {
            uint32_t s_first = q - 1u;
            while (s_first > 0u && kinds[start + s_first - 1u] == TAPE_STRING)
            {
                s_first -= 1u;
            }
            const uint32_t prev_k = s_first > 0u ? kinds[start + s_first - 1u] : TAPE_END;
            const bool left_clean = s_first == 0u || prev_k == TAPE_LPAREN || prev_k == TAPE_LBRACE || prev_k == TAPE_LBRACKET ||
                                    prev_k == TAPE_COMMA || prev_k == TAPE_QUESTION || prev_k == TAPE_COLON ||
                                    (prev_k >= TAPE_ASSIGN && prev_k <= TAPE_PIPE_ASSIGN) ||
                                    (prev_k >= TAPE_PLUS && prev_k <= TAPE_PIPEPIPE && s_first >= 2u && ends[s_first - 2u]);
            const uint32_t close = group[q] != UINT16_MAX ? partner[group[q]] : count;
            uint32_t r = q + 1u;
            bool going = left_clean && said < sp_count;
            while (going && r < close)
            {
                const uint32_t k = kinds[start + r];
                if (k == TAPE_LPAREN || k == TAPE_LBRACKET || k == TAPE_LBRACE)
                {
                    r = (uint32_t)partner[r] + 1u;
                }
                else
                {
                    const bool binary = k >= TAPE_STAR && k <= TAPE_PIPEPIPE && ends[r - 1u];
                    going = !((binary && tape_seq_precedence[k - TAPE_STAR] <= tape_seq_precedence[TAPE_PLUS - TAPE_STAR]) ||
                              k == TAPE_QUESTION || k == TAPE_COLON || k == TAPE_COMMA ||
                              (k >= TAPE_ASSIGN && k <= TAPE_PIPE_ASSIGN));
                    r += going ? 1u : 0u;
                }
            }
            const uint32_t r_first = q + 1u;
            const uint32_t r_last = r > q + 1u ? r - 1u : 0u;
            // Require non-empty right operand with no bare identifier (which might carry typedef sugar) or sizeof/_Alignof.
            bool right_clean = left_clean && said < sp_count && r > q + 1u && !(r_first == r_last && kinds[start + r_first] == TAPE_IDENT);
            for (uint32_t ti = r_first; right_clean && ti <= r_last; ti += 1u)
            {
                const uint32_t tk = kinds[start + ti];
                right_clean = tk != TAPE_KW_SIZEOF && tk != TAPE_KW_ALIGNOF;
            }
            ok = right_clean;
            if (ok)
            {
                tape_report_string_plus_one(cc, start + s_first, start + q - 1u, start + q, start + r_first, start + r_last, sp_types[said]);
                said += 1u;
            }
        }
    }
    if (!ok || said != sp_count)
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("a full expression it doesn't read"));
    }
}

static __attribute__((noinline, cold)) void tape_report_string_plus_pending(TapeCC* cc, uint32_t bare_type)
{
    if (cc->seq_start == UINT32_MAX || cc->kinds != cc->tape->kinds || cc->report_str_plus_count >= 8u)
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("outside a full expression of the window"));
    }
    else
    {
        cc->report_str_plus_types[cc->report_str_plus_count] = bare_type;
        cc->report_str_plus_count += 1u;
    }
}

// The full expression at window tokens [start, end) has a shift whose operand is a + or a - (tape_report_pending):
// every such operand of it is said, a shift's left one first, the shifts in the order clang builds them (each when
// its right operand is complete).
static void tape_report_shift_expr(TapeCC* cc, uint32_t start, uint32_t end)
{
    const uint8_t* const kinds = cc->kinds;
    const uint32_t count = end - start;
    const uint32_t counted = cc->report_pending;
    cc->report_pending = 0;
    // Each token's group (the bracket that opens it, or none), each bracket's partner, and whether the token ends an
    // operand: a name, a constant, a closing bracket but a cast's parenthesis, a ++ or -- after an operand.
    uint16_t group[BUSTER_TAPE_REPORT_TOKENS];
    uint16_t partner[BUSTER_TAPE_REPORT_TOKENS];
    bool ends[BUSTER_TAPE_REPORT_TOKENS];
    uint16_t stack[BUSTER_TAPE_REPORT_DEPTH];
    uint32_t depth = 0;
    bool ok = cc->bail == NULL && kinds == cc->tape->kinds && start < end && count <= BUSTER_TAPE_REPORT_TOKENS;
    for (uint32_t i = 0; ok && i < count; i += 1)
    {
        const uint32_t kind = kinds[start + i];
        const bool before = i != 0 && ends[i - 1u];
        group[i] = depth != 0 ? stack[depth - 1u] : UINT16_MAX;
        partner[i] = UINT16_MAX;
        ends[i] = false;
        if (kind == TAPE_LPAREN || kind == TAPE_LBRACKET)
        {
            ok = depth < BUSTER_TAPE_REPORT_DEPTH;
            stack[ok ? depth : 0] = (uint16_t)i;
            depth += 1;
        }
        else if (kind == TAPE_RPAREN || kind == TAPE_RBRACKET)
        {
            ok = depth != 0 && kinds[start + stack[depth != 0 ? depth - 1u : 0]] == (kind == TAPE_RPAREN ? TAPE_LPAREN : TAPE_LBRACKET);
            if (ok)
            {
                depth -= 1;
                const uint32_t open = stack[depth];
                partner[i] = (uint16_t)open;
                partner[open] = (uint16_t)i;
                group[i] = depth != 0 ? stack[depth - 1u] : UINT16_MAX;
                // A parenthesis that closes a type's name closes a cast, whose operand follows, unless sizeof or
                // _Alignof is before it; any other bracket ends an operand.
                const uint32_t inner = open + 1u < i ? kinds[start + open + 1u] : TAPE_END;
                bool type = kind == TAPE_RPAREN && inner >= TAPE_KW_VOID && inner <= TAPE_KW_ATOMIC;
                if (kind == TAPE_RPAREN && inner == TAPE_IDENT)
                {
                    const uint32_t ident = cc->data[start + open + 1u];
                    type = ident < cc->ident_capacity && cc->bindings[ident].kind == TAPE_VALUE_TYPEDEF;
                }
                // (Nor does one after an operand, a call's: the generator reads no type there either.)
                const uint32_t outside = open != 0 ? kinds[start + open - 1u] : TAPE_END;
                ends[i] = !type || outside == TAPE_KW_SIZEOF || outside == TAPE_KW_ALIGNOF || (open != 0 && ends[open - 1u]);
                // (A type's name holds no operator this looks at: one with a shift in it is not read.)
                for (uint32_t j = open + 1u; type && ok && j < i; j += 1)
                {
                    ok = kinds[start + j] != TAPE_SHL && kinds[start + j] != TAPE_SHR;
                }
            }
        }
        else if (kind == TAPE_IDENT || BUSTER_TAPE_KIND_INT(kind) || kind == TAPE_NUMBER || kind == TAPE_STRING)
        {
            ends[i] = true;
        }
        else if (kind == TAPE_INC || kind == TAPE_DEC)
        {
            ends[i] = before;
        }
        else
        {
            // What else it reads: the operators, a conditional's and a comma's tokens, a member's, the assignments,
            // sizeof and _Alignof, and a type's keywords (a cast's, sizeof's). Anything else is not its to read.
            ok = (kind >= TAPE_COMMA && kind <= TAPE_PIPE_ASSIGN && kind != TAPE_ELLIPSIS) || (kind >= TAPE_KW_VOID && kind <= TAPE_KW_ATOMIC && kind != TAPE_KW_TYPEOF && kind != TAPE_KW_AUTO_TYPE) ||
                 kind == TAPE_KW_SIZEOF || kind == TAPE_KW_ALIGNOF;
        }
    }
    ok = ok && depth == 0;
    // The shifts, each with its right operand's last token.
    uint16_t shifts[BUSTER_TAPE_REPORT_SHIFTS];
    uint16_t right_ends[BUSTER_TAPE_REPORT_SHIFTS];
    uint32_t shift_count = 0;
    for (uint32_t q = 0; ok && q < count; q += 1)
    {
        const uint32_t kind = kinds[start + q];
        if (kind == TAPE_SHL || kind == TAPE_SHR)
        {
            // (A shift is binary: an operand before it, one after it.)
            ok = q != 0 && ends[q - 1u] && q + 1u < count && shift_count < BUSTER_TAPE_REPORT_SHIFTS;
            // Its right operand ends before the next binary operator of its group that binds no tighter than a shift
            // (a shift too: they group from the left), a conditional's or a comma's token, an assignment, or the
            // group's end.
            const uint32_t close = group[q] != UINT16_MAX ? partner[group[q]] : count;
            uint32_t r = q + 1u;
            bool going = ok;
            while (going && r < close)
            {
                const uint32_t k = kinds[start + r];
                if (k == TAPE_LPAREN || k == TAPE_LBRACKET)
                {
                    r = (uint32_t)partner[r] + 1u;
                }
                else
                {
                    const bool binary = k >= TAPE_STAR && k <= TAPE_PIPEPIPE && ends[r - 1u];
                    going = !((binary && tape_seq_precedence[k - TAPE_STAR] <= tape_seq_precedence[TAPE_SHL - TAPE_STAR]) || k == TAPE_QUESTION || k == TAPE_COLON || k == TAPE_COMMA ||
                              (k >= TAPE_ASSIGN && k <= TAPE_PIPE_ASSIGN));
                    r += going ? 1u : 0u;
                }
            }
            ok = ok && r > q + 1u;
            if (ok)
            {
                shifts[shift_count] = (uint16_t)q;
                right_ends[shift_count] = (uint16_t)(r - 1u);
                shift_count += 1;
            }
        }
    }
    // In the order of their right operands' ends (an insertion sort of a few: they are nearly in order).
    for (uint32_t i = 1; ok && i < shift_count; i += 1)
    {
        const uint16_t shift = shifts[i];
        const uint16_t right = right_ends[i];
        uint32_t at = i;
        while (at != 0 && right_ends[at - 1u] > right)
        {
            shifts[at] = shifts[at - 1u];
            right_ends[at] = right_ends[at - 1u];
            at -= 1;
        }
        shifts[at] = shift;
        right_ends[at] = right;
    }
    uint32_t said = 0;
    for (uint32_t s = 0; ok && s < shift_count && cc->bail == NULL; s += 1)
    {
        const uint32_t q = shifts[s];
        // Its left operand starts after the nearest token before it, in its group, that binds looser than a shift: a
        // binary operator below the shifts, a conditional's or a comma's token, an assignment; or at the group's start.
        const uint32_t open = group[q] != UINT16_MAX ? group[q] : UINT32_MAX;
        uint32_t l = q;
        bool going = true;
        while (going && l != 0 && l - 1u != open)
        {
            const uint32_t at = l - 1u;
            const uint32_t k = kinds[start + at];
            if (k == TAPE_RPAREN || k == TAPE_RBRACKET)
            {
                l = partner[at];
            }
            else
            {
                const bool binary = k >= TAPE_STAR && k <= TAPE_PIPEPIPE && at != 0 && ends[at - 1u];
                going = !((binary && tape_seq_precedence[k - TAPE_STAR] < tape_seq_precedence[TAPE_SHL - TAPE_STAR]) || k == TAPE_QUESTION || k == TAPE_COLON || k == TAPE_COMMA ||
                          (k >= TAPE_ASSIGN && k <= TAPE_PIPE_ASSIGN));
                l -= going ? 1u : 0u;
            }
        }
        const uint32_t extents[2][2] = { { l, q - 1u }, { q + 1u, right_ends[s] } };
        for (uint32_t side = 0; side < 2 && cc->bail == NULL; side += 1)
        {
            // The operand's root: its last binary operator, in the shift's group, of the lowest precedence it has.
            uint32_t root = UINT32_MAX;
            uint32_t lowest = UINT32_MAX;
            for (uint32_t i = extents[side][0]; i <= extents[side][1]; i += 1)
            {
                const uint32_t k = kinds[start + i];
                if (k == TAPE_LPAREN || k == TAPE_LBRACKET)
                {
                    i = partner[i];
                }
                else if (k >= TAPE_STAR && k <= TAPE_PIPEPIPE && i != 0 && ends[i - 1u] && i > extents[side][0] && tape_seq_precedence[k - TAPE_STAR] <= lowest)
                {
                    lowest = tape_seq_precedence[k - TAPE_STAR];
                    root = i;
                }
            }
            if (root != UINT32_MAX && (kinds[start + root] == TAPE_PLUS || kinds[start + root] == TAPE_MINUS))
            {
                tape_report_shift(cc, start + extents[side][0], start + extents[side][1], start + root, start + q);
                said += BUSTER_TAPE_REPORT_ONE(kinds[start + q] == TAPE_SHR, side);
            }
        }
    }
    // (A look that finds another count than the generator's didn't read the expression as it did.)
    if (!ok || said != counted)
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("a full expression it doesn't read"));
    }
}

static __attribute__((noinline, cold)) void tape_report_expression(TapeCC* cc, uint32_t start, uint32_t end)
{
    if (cc->report_str_plus_count != 0u)
    {
        if (cc->report_pending != 0u)
        {
            cc->report_pending = 0u;
            cc->report_str_plus_count = 0u;
            tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("a full expression it doesn't read"));
        }
        else
        {
            tape_report_string_plus_expr(cc, start, end);
        }
    }
    else
    {
        tape_report_shift_expr(cc, start, end);
    }
}

// The generator's count of what the full expression being compiled has to say: `token`, a shift, with operands of
// the shapes `left` and `right`, each + or - of which clang says (tape_cc_precedence_check). Outside a full expression
// whose tokens the window keeps (a constant's, a type's) nothing can be said.
static __attribute__((noinline, cold)) void tape_report_pending(TapeCC* cc, uint32_t token, uint32_t left, uint32_t right)
{
    if (cc->seq_start == UINT32_MAX || cc->kinds != cc->tape->kinds)
    {
        tape_cc_bail(cc, BUSTER_TAPE_REPORT_REASON("outside a full expression of the window"));
    }
    else
    {
        cc->report_pending += ((left & BUSTER_TAPE_LAST_ADDITIVE) != 0 ? BUSTER_TAPE_REPORT_ONE(token == TAPE_SHR, 0) : 0u) +
                              ((right & BUSTER_TAPE_LAST_ADDITIVE) != 0 ? BUSTER_TAPE_REPORT_ONE(token == TAPE_SHR, 1) : 0u);
    }
}

// The unit is compiled: what it said goes to the driver with clang's count after it, before the object is written. A
// note left unsaid (its full expression never ended) leaves the unit.
static bool tape_report_finish(TapeCC* cc, const CTapeRequest* request)
{
    bool ok = cc->report_pending == 0 && cc->report_str_plus_count == 0;
    TapeReport* const report = cc->report;
    if (ok && report != NULL && report->warnings != 0)
    {
        tape_report_format(cc, report, "%u warning%s generated.\n", report->warnings, report->warnings == 1 ? "" : "s");
        ok = cc->bail == NULL && request->say != NULL && request->say(request->say_context, report->text, report->used);
    }
    return ok;
}

#endif
