// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's scalar test front (#3743): already preprocessed text (clang -E -P's output) lexed a byte at a time
// into the tape. It is the generator's bootstrap and its test front: the product's front is c_tape_front.c, and this
// one exists so that the generator can be built, tested and timed alone. Lines that start with `#` (a pragma, a line
// marker) are skipped; there are no directives and no macros.
//
// tape_scalar_open lexes the whole file at once. With `window` 0 the tape is that one window, so a timed compile
// calls tape_refill only at the unit's end; with a window of N tokens each refill moves the kept tokens down and
// appends N more, which exercises the generator's `keep` protocol with windows as small as one token.

#ifndef BUSTER_C_TAPE_SCALAR_FRONT_C
#define BUSTER_C_TAPE_SCALAR_FRONT_C

#include "buster/compiler/c_tape_base.c"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct TapeScalarFront TapeScalarFront;
struct TapeScalarFront
{
    uint8_t* all_kinds;    // every token of the unit, TAPE_EOF last
    uint32_t* all_data;
    uint32_t total;
    uint32_t next;         // the first token no window has held yet
    uint32_t window;       // tokens a refill appends; 0: the unit is one window
};

#define BUSTER_TAPE_SCALAR_NUMBERS (UINT32_C(1) << 22)
#define BUSTER_TAPE_SCALAR_STRINGS (UINT32_C(1) << 22)
#define BUSTER_TAPE_SCALAR_STRING_BYTES (UINT32_C(1) << 28)

static bool tape_scalar_ident_start(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

static bool tape_scalar_ident_char(uint8_t c)
{
    return tape_scalar_ident_start(c) || (c >= '0' && c <= '9');
}

// One escape sequence after its backslash: its value and how many bytes it took (0: one this front doesn't decode).
static uint32_t tape_scalar_escape(const uint8_t* p, const uint8_t* end, uint32_t* value)
{
    uint32_t used = 0;
    if (p < end)
    {
        const uint8_t c = *p;
        used = 1;
        switch (c)
        {
            case 'n': *value = '\n'; break;
            case 't': *value = '\t'; break;
            case 'r': *value = '\r'; break;
            case 'a': *value = 7; break;
            case 'b': *value = 8; break;
            case 'f': *value = 12; break;
            case 'v': *value = 11; break;
            case 'e': *value = 27; break;
            case '\\': *value = '\\'; break;
            case '\'': *value = '\''; break;
            case '"': *value = '"'; break;
            case '?': *value = '?'; break;
            case 'x':
            {
                uint32_t v = 0;
                while (p + used < end && ((p[used] >= '0' && p[used] <= '9') || ((p[used] | 32) >= 'a' && (p[used] | 32) <= 'f')))
                {
                    const uint8_t h = p[used];
                    v = v * 16u + (h <= '9' ? (uint32_t)(h - '0') : (uint32_t)((h | 32) - 'a' + 10));
                    used += 1;
                }
                *value = v;
                used = used == 1 ? 0 : used;
                break;
            }
            default:
            {
                if (c >= '0' && c <= '7')
                {
                    uint32_t v = (uint32_t)(c - '0');
                    while (used < 3 && p + used < end && p[used] >= '0' && p[used] <= '7')
                    {
                        v = v * 8u + (uint32_t)(p[used] - '0');
                        used += 1;
                    }
                    *value = v;
                }
                else
                {
                    used = 0;
                }
                break;
            }
        }
    }
    return used;
}

static uint32_t tape_scalar_number_add(Tape* tape, uint64_t bits, uint32_t type)
{
    uint32_t index = UINT32_MAX;
    if (tape->number_count < tape->number_capacity)
    {
        index = tape->number_count;
        tape->numbers[index] = (TapeNumber){ .bits = bits, .type = type, .text = 0 };
        tape->number_count += 1;
    }
    return index;
}

// A pp-number at p: its token. Returns the byte after it, or NULL for a spelling this front doesn't read.
static const uint8_t* tape_scalar_number(Tape* tape, const uint8_t* p, const uint8_t* end, uint8_t* kind, uint32_t* data)
{
    const uint8_t* q = p;
    bool floating = false;
    const bool hex = q + 1 < end && q[0] == '0' && (q[1] | 32) == 'x';
    while (q < end && (tape_scalar_ident_char(*q) || *q == '.' || ((*q == '+' || *q == '-') && ((q[-1] | 32) == (hex ? 'p' : 'e')))))
    {
        floating = floating || *q == '.' || (!hex && (*q | 32) == 'e') || (hex && (*q | 32) == 'p');
        q += 1;
    }
    const uint32_t length = (uint32_t)(q - p);
    const uint8_t* result = q;
    char text[128];
    if (length >= sizeof(text))
    {
        result = NULL;
    }
    else
    {
        memcpy(text, p, length);
        text[length] = 0;
        char* stop = NULL;
        if (floating)
        {
            const double value = strtod(text, &stop);
            if ((*stop | 32) == 'f' && stop[1] == 0)
            {
                const float narrow = strtof(text, NULL);
                uint32_t bits32;
                memcpy(&bits32, &narrow, 4);
                *kind = TAPE_NUMBER;
                *data = tape_scalar_number_add(tape, bits32, TAPE_NUMBER_FLOAT);
            }
            else if (*stop == 0 || ((*stop | 32) == 'l' && stop[1] == 0))
            {
                uint64_t bits;
                memcpy(&bits, &value, 8);
                *kind = TAPE_NUMBER;
                *data = tape_scalar_number_add(tape, bits, *stop == 0 ? TAPE_NUMBER_DOUBLE : TAPE_NUMBER_LDOUBLE);
            }
            else
            {
                result = NULL;
            }
        }
        else
        {
            const bool octal = !hex && text[0] == '0';
            const unsigned long long value = strtoull(text, &stop, 0);
            bool is_unsigned = false;
            uint32_t longs = 0;
            bool suffix_ok = true;
            for (const char* s = stop; *s != 0; s += 1)
            {
                if ((*s | 32) == 'u' && !is_unsigned) { is_unsigned = true; }
                else if ((*s | 32) == 'l' && longs < 2 && (longs == 0 || s[-1] == *s)) { longs += 1; }
                else { suffix_ok = false; }
            }
            if (!suffix_ok)
            {
                result = NULL;
            }
            else
            {
                // C17 6.4.4.1: the first type of its list that holds the value.
                uint32_t type;
                const bool based = hex || octal;
                if (!is_unsigned && longs == 0 && value <= 0x7fffffffull) { type = TAPE_NUMBER_INT; }
                else if (longs == 0 && (is_unsigned || based) && value <= 0xffffffffull) { type = TAPE_NUMBER_UINT; }
                else if (!is_unsigned && longs < 2 && value <= 0x7fffffffffffffffull) { type = TAPE_NUMBER_LONG; }
                else if (longs < 2 && (is_unsigned || based)) { type = TAPE_NUMBER_ULONG; }
                else if (!is_unsigned && value <= 0x7fffffffffffffffull) { type = TAPE_NUMBER_LLONG; }
                else { type = TAPE_NUMBER_ULLONG; }
                if (type == TAPE_NUMBER_INT)
                {
                    *kind = TAPE_INT;
                    *data = (uint32_t)value;
                }
                else
                {
                    *kind = TAPE_NUMBER;
                    *data = tape_scalar_number_add(tape, value, type);
                }
            }
        }
        if (result != NULL && *kind == TAPE_NUMBER && *data == UINT32_MAX)
        {
            result = NULL;
        }
    }
    return result;
}

// A punctuator at p: its kind and length (0: none).
static uint32_t tape_scalar_punctuator(const uint8_t* p, const uint8_t* end, uint8_t* kind)
{
    const uint8_t a = p[0];
    const uint8_t b = p + 1 < end ? p[1] : 0;
    const uint8_t c = p + 2 < end ? p[2] : 0;
    uint32_t length = 1;
    switch (a)
    {
        case '(': *kind = TAPE_LPAREN; break;
        case ')': *kind = TAPE_RPAREN; break;
        case '[': *kind = TAPE_LBRACKET; break;
        case ']': *kind = TAPE_RBRACKET; break;
        case '{': *kind = TAPE_LBRACE; break;
        case '}': *kind = TAPE_RBRACE; break;
        case ';': *kind = TAPE_SEMI; break;
        case ',': *kind = TAPE_COMMA; break;
        case ':': *kind = TAPE_COLON; break;
        case '?': *kind = TAPE_QUESTION; break;
        case '~': *kind = TAPE_TILDE; break;
        case '.':
            if (b == '.' && c == '.') { *kind = TAPE_ELLIPSIS; length = 3; }
            else { *kind = TAPE_DOT; }
            break;
        case '-':
            if (b == '>') { *kind = TAPE_ARROW; length = 2; }
            else if (b == '-') { *kind = TAPE_DEC; length = 2; }
            else if (b == '=') { *kind = TAPE_MINUS_ASSIGN; length = 2; }
            else { *kind = TAPE_MINUS; }
            break;
        case '+':
            if (b == '+') { *kind = TAPE_INC; length = 2; }
            else if (b == '=') { *kind = TAPE_PLUS_ASSIGN; length = 2; }
            else { *kind = TAPE_PLUS; }
            break;
        case '*':
            if (b == '=') { *kind = TAPE_STAR_ASSIGN; length = 2; }
            else { *kind = TAPE_STAR; }
            break;
        case '/':
            if (b == '=') { *kind = TAPE_SLASH_ASSIGN; length = 2; }
            else { *kind = TAPE_SLASH; }
            break;
        case '%':
            if (b == '=') { *kind = TAPE_PERCENT_ASSIGN; length = 2; }
            else { *kind = TAPE_PERCENT; }
            break;
        case '<':
            if (b == '<' && c == '=') { *kind = TAPE_SHL_ASSIGN; length = 3; }
            else if (b == '<') { *kind = TAPE_SHL; length = 2; }
            else if (b == '=') { *kind = TAPE_LE; length = 2; }
            else { *kind = TAPE_LT; }
            break;
        case '>':
            if (b == '>' && c == '=') { *kind = TAPE_SHR_ASSIGN; length = 3; }
            else if (b == '>') { *kind = TAPE_SHR; length = 2; }
            else if (b == '=') { *kind = TAPE_GE; length = 2; }
            else { *kind = TAPE_GT; }
            break;
        case '=':
            if (b == '=') { *kind = TAPE_EQ; length = 2; }
            else { *kind = TAPE_ASSIGN; }
            break;
        case '!':
            if (b == '=') { *kind = TAPE_NE; length = 2; }
            else { *kind = TAPE_BANG; }
            break;
        case '&':
            if (b == '&') { *kind = TAPE_AMPAMP; length = 2; }
            else if (b == '=') { *kind = TAPE_AMP_ASSIGN; length = 2; }
            else { *kind = TAPE_AMP; }
            break;
        case '|':
            if (b == '|') { *kind = TAPE_PIPEPIPE; length = 2; }
            else if (b == '=') { *kind = TAPE_PIPE_ASSIGN; length = 2; }
            else { *kind = TAPE_PIPE; }
            break;
        case '^':
            if (b == '=') { *kind = TAPE_CARET_ASSIGN; length = 2; }
            else { *kind = TAPE_CARET; }
            break;
        default: length = 0; break;
    }
    return length;
}

// The whole text lexed into the front's arrays. False with tape->bail set for text it doesn't read.
static bool tape_scalar_lex(Tape* tape, TapeScalarFront* front, const uint8_t* text, uint64_t size)
{
    const uint8_t* p = text;
    const uint8_t* const end = text + size;
    uint32_t count = 0;
    bool line_start = true;
    const char* bail = NULL;
    while (p < end && bail == NULL)
    {
        const uint8_t c = *p;
        uint8_t kind = TAPE_END;
        uint32_t data = 0;
        if (c == '\n')
        {
            line_start = true;
            p += 1;
        }
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
        {
            p += 1;
        }
        else if (c == '#' && line_start)
        {
            while (p < end && *p != '\n') { p += 1; }
        }
        else if (tape_scalar_ident_start(c) && !((c == 'L') && p + 1 < end && (p[1] == '"' || p[1] == '\'')))
        {
            const uint8_t* q = p;
            while (q < end && tape_scalar_ident_char(*q)) { q += 1; }
            const TapeSlot* const slot = tape_intern_slot(&tape->idents, p, (uint32_t)(q - p));
            if (slot == NULL)
            {
                bail = "the identifier table is full";
            }
            else
            {
                kind = slot->kind;
                data = slot->id;
            }
            p = q;
        }
        else if ((c >= '0' && c <= '9') || (c == '.' && p + 1 < end && p[1] >= '0' && p[1] <= '9'))
        {
            const uint8_t* const q = tape_scalar_number(tape, p, end, &kind, &data);
            if (q == NULL) { bail = "a number the scalar front doesn't read"; }
            else { p = q; }
        }
        else if (c == '"' || c == '\'' || c == 'L')
        {
            const uint8_t prefix = c == 'L' ? 'L' : 0;
            const uint8_t quote = prefix != 0 ? p[1] : c;
            p += prefix != 0 ? 2 : 1;
            const uint32_t unit = prefix != 0 ? 4u : 1u;
            const uint32_t start = tape->string_bytes_used;
            uint32_t used = start;
            uint64_t char_value = 0;
            uint32_t char_count = 0;
            while (p < end && *p != quote && *p != '\n' && bail == NULL)
            {
                uint32_t value = *p;
                p += 1;
                if (value == '\\')
                {
                    const uint32_t took = tape_scalar_escape(p, end, &value);
                    if (took == 0) { bail = "an escape the scalar front doesn't decode"; }
                    p += took;
                }
                else if (value >= 0x80 && prefix != 0)
                {
                    bail = "a wide literal with a multibyte character";
                }
                if (quote == '\'')
                {
                    char_value = prefix != 0 ? value : (uint64_t)(int64_t)(int8_t)value;
                    char_count += 1;
                }
                else if ((uint64_t)used + unit + 8u >= tape->string_bytes_capacity)
                {
                    bail = "the string table is full";
                }
                else
                {
                    memcpy(tape->string_bytes + used, &value, unit);
                    used += unit;
                }
            }
            if (bail == NULL && (p >= end || *p != quote)) { bail = "an unterminated literal"; }
            p += 1;
            if (bail == NULL && quote == '\'')
            {
                if (char_count != 1) { bail = "a character constant of several characters"; }
                else if ((int64_t)char_value >= 0)
                {
                    kind = TAPE_INT;
                    data = (uint32_t)char_value;
                }
                else
                {
                    kind = TAPE_NUMBER;
                    data = tape_scalar_number_add(tape, char_value, TAPE_NUMBER_INT);
                    if (data == UINT32_MAX) { bail = "the number table is full"; }
                }
            }
            else if (bail == NULL)
            {
                memset(tape->string_bytes + used, 0, 4);
                if (tape->string_count >= tape->string_capacity)
                {
                    bail = "the string table is full";
                }
                else
                {
                    tape->strings[tape->string_count] = (TapeString){ .offset = start, .length = used - start, .prefix = prefix };
                    kind = TAPE_STRING;
                    data = tape->string_count;
                    tape->string_count += 1;
                    tape->string_bytes_used = used + unit;
                }
            }
        }
        else
        {
            const uint32_t length = tape_scalar_punctuator(p, end, &kind);
            if (length == 0) { bail = "a byte the scalar front doesn't read"; }
            p += length;
        }
        if (kind != TAPE_END && bail == NULL)
        {
            front->all_kinds[count] = kind;
            front->all_data[count] = data;
            count += 1;
            line_start = false;
        }
    }
    front->all_kinds[count] = TAPE_EOF;
    front->all_data[count] = 0;
    count += 1;
    memset(front->all_kinds + count, TAPE_END, BUSTER_TAPE_WINDOW_PAD);
    front->total = count;
    tape->bail = bail;
    return bail == NULL;
}

static bool tape_scalar_open(Tape* tape, TapeArena* arena, const char* path, uint32_t window, bool c23)
{
    memset(tape, 0, sizeof(*tape));
    tape->arena = arena;
    bool ok = false;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd >= 0 && fstat(fd, &st) == 0)
    {
        const uint64_t size = (uint64_t)st.st_size;
        uint8_t* const text = (uint8_t*)tape_arena_span(arena, size + 64u);
        TapeScalarFront* const front = (TapeScalarFront*)tape_arena_span(arena, sizeof(TapeScalarFront));
        ok = text != NULL && front != NULL;
        uint64_t got = 0;
        while (ok && got < size)
        {
            const ssize_t n = read(fd, text + got, size - got);
            ok = n > 0;
            got += ok ? (uint64_t)n : 0;
        }
        if (ok)
        {
            front->all_kinds = (uint8_t*)tape_arena_span(arena, size + 2u + BUSTER_TAPE_WINDOW_PAD);
            front->all_data = (uint32_t*)tape_arena_span(arena, (size + 2u + BUSTER_TAPE_WINDOW_PAD) * 4u);
            tape->numbers = (TapeNumber*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_SCALAR_NUMBERS * sizeof(TapeNumber));
            tape->number_capacity = BUSTER_TAPE_SCALAR_NUMBERS;
            tape->strings = (TapeString*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_SCALAR_STRINGS * sizeof(TapeString));
            tape->string_capacity = BUSTER_TAPE_SCALAR_STRINGS;
            tape->string_bytes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_SCALAR_STRING_BYTES);
            tape->string_bytes_capacity = BUSTER_TAPE_SCALAR_STRING_BYTES;
            ok = front->all_kinds != NULL && front->all_data != NULL && tape->numbers != NULL && tape->strings != NULL && tape->string_bytes != NULL &&
                 tape_idents_init(&tape->idents, arena, (uint32_t)(size / 256u)) && tape_idents_keywords(&tape->idents, true, c23);
        }
        if (ok)
        {
            ok = tape_scalar_lex(tape, front, text, size);
        }
        if (ok)
        {
            front->window = window;
            tape->front = front;
            if (window == 0)
            {
                tape->kinds = front->all_kinds;
                tape->data = front->all_data;
                tape->count = front->total;
                tape->capacity = front->total;
                front->next = front->total;
                tape->tokens = front->total;
            }
            else
            {
                // A window's arrays hold every token a reader may keep: the unit's count bounds that.
                tape->kinds = (uint8_t*)tape_arena_span(arena, (uint64_t)front->total + window + BUSTER_TAPE_WINDOW_PAD);
                tape->data = (uint32_t*)tape_arena_span(arena, ((uint64_t)front->total + window + BUSTER_TAPE_WINDOW_PAD) * 4u);
                tape->capacity = front->total + window;
                tape->count = 0;
                front->next = 0;
                ok = tape->kinds != NULL && tape->data != NULL;
                if (ok)
                {
                    memset(tape->kinds, TAPE_END, BUSTER_TAPE_WINDOW_PAD);
                }
            }
        }
    }
    if (fd >= 0)
    {
        (void)close(fd);
    }
    return ok;
}

static uint32_t tape_refill(Tape* tape, uint32_t keep)
{
    TapeScalarFront* const front = (TapeScalarFront*)tape->front;
    const uint32_t kept = keep < tape->count ? tape->count - keep : 0;
    if (kept != 0 && keep != 0)
    {
        memmove(tape->kinds, tape->kinds + keep, kept);
        memmove(tape->data, tape->data + keep, (uint64_t)kept * 4u);
    }
    uint32_t count = kept;
    if (front->next < front->total)
    {
        const uint32_t left = front->total - front->next;
        const uint32_t take = left < front->window ? left : front->window;
        memcpy(tape->kinds + count, front->all_kinds + front->next, take);
        memcpy(tape->data + count, front->all_data + front->next, (uint64_t)take * 4u);
        front->next += take;
        count += take;
        tape->tokens += take;
    }
    else if (kept == 0)
    {
        // The unit's end stays the window's last token.
        tape->kinds[0] = TAPE_EOF;
        tape->data[0] = 0;
        count = 1;
    }
    memset(tape->kinds + count, TAPE_END, BUSTER_TAPE_WINDOW_PAD);
    tape->count = count;
    return count;
}

#endif
