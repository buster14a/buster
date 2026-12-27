// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Which order C leaves open. In `g + f()` clang's code reads g before the call, and ours may do so after it. That isn't a
// difference if both are in one full expression and no sequence point is between them. The source says so: clang's line table has
// the place of each instruction in the text that its preprocessor wrote, and the operator that joins two places orders them or
// doesn't (C17 6.5p3). Only the brackets, the operators at the level where the two meet and their precedence are needed for
// that, and no types. Where the text leaves a doubt, the answer is that they are ordered.

#define BUSTER_EQ_NOWHERE UINT32_MAX

// ---------------------------------------------------------------------------
// The text
// ---------------------------------------------------------------------------

typedef struct EqMark EqMark;
struct EqMark
{
    uint32_t at;     // in the text
    uint32_t around; // the opening bracket that it is in, or NOWHERE
    uint32_t other;  // of a bracket: the one that belongs to it
    char kind;       // a bracket or ';'
    bool statements; // of an opening bracket: a ';' is directly in it
};

typedef struct EqText EqText;
struct EqText
{
    char* bytes;
    EqMark* marks;
    uint32_t* lines; // where each starts
    uint32_t length;
    uint32_t mark_count;
    uint32_t line_count;
};

static bool eq_is_word_byte(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$';
}

static bool eq_opens(char c)
{
    return c == '(' || c == '[' || c == '{';
}

// Where the string or character that starts at AT ends.
static uint32_t eq_quoted_end(const char* text, uint32_t at)
{
    const char quote = text[at];
    uint32_t end = at + 1u;
    while (text[end] != quote && text[end] != '\0' && text[end] != '\n')
    {
        end += text[end] == '\\' && text[end + 1u] != '\0' ? 2u : 1u;
    }
    return end + (text[end] == quote ? 1u : 0u);
}

// Finds the lines and the marks of BYTES, which T owns from now on. Without memory, or if the brackets don't match, T has none.
static void eq_mark_text(EqText* t, char* bytes)
{
    memset(t, 0, sizeof(*t));
    t->bytes = bytes;
    t->length = (uint32_t)strlen(bytes);
    uint32_t marks = 0u;
    uint32_t lines = 1u;
    for (uint32_t i = 0u; i < t->length; i += 1u)
    {
        const char c = bytes[i];
        marks += c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}' || c == ';' ? 1u : 0u;
        lines += c == '\n' ? 1u : 0u;
    }
    t->marks = (EqMark*)malloc(((size_t)marks + 1u) * sizeof(EqMark));
    t->lines = (uint32_t*)malloc(((size_t)lines + 1u) * sizeof(uint32_t));
    uint32_t open = BUSTER_EQ_NOWHERE;
    bool ok = t->marks != NULL && t->lines != NULL;
    bool fresh = true; // the line has had nothing but spaces
    for (uint32_t i = 0u; i < t->length && ok;)
    {
        const char c = bytes[i];
        uint32_t next = i + 1u;
        if (t->line_count == 0u || bytes[i - 1u] == '\n')
        {
            t->lines[t->line_count] = i;
            t->line_count += 1u;
            fresh = true;
        }
        if (c == '#' && fresh)
        {
            next = i + (uint32_t)strcspn(&bytes[i], "\n");
        }
        else if (c == '"' || c == '\'')
        {
            next = eq_quoted_end(bytes, i);
        }
        else if (eq_opens(c) || c == ';')
        {
            t->marks[t->mark_count] = (EqMark){ .at = i, .around = open, .other = BUSTER_EQ_NOWHERE, .kind = c };
            if (c == ';' && open != BUSTER_EQ_NOWHERE)
            {
                t->marks[open].statements = true;
            }
            open = c == ';' ? open : t->mark_count;
            t->mark_count += 1u;
        }
        else if (c == ')' || c == ']' || c == '}')
        {
            ok = open != BUSTER_EQ_NOWHERE && t->marks[open].kind == (c == ')' ? '(' : c == ']' ? '[' : '{');
            if (ok)
            {
                const uint32_t around = t->marks[open].around;
                t->marks[t->mark_count] = (EqMark){ .at = i, .around = around, .other = open, .kind = c };
                t->marks[open].other = t->mark_count;
                t->mark_count += 1u;
                open = around;
            }
        }
        fresh = fresh && (c == ' ' || c == '\t');
        i = next;
    }
    if (!ok || open != BUSTER_EQ_NOWHERE)
    {
        t->mark_count = 0u;
        t->line_count = 0u;
    }
}

static void eq_free_text(EqText* t)
{
    free(t->bytes);
    free(t->marks);
    free(t->lines);
    memset(t, 0, sizeof(*t));
}

// The last mark before AT, or NOWHERE.
static uint32_t eq_mark_before(const EqText* t, uint32_t at)
{
    uint32_t lo = 0u;
    uint32_t hi = t->mark_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        const bool before = t->marks[mid].at < at;
        lo = before ? mid + 1u : lo;
        hi = before ? hi : mid;
    }
    return lo - 1u; // NOWHERE if there is none
}

// The opening bracket that AT is in, or NOWHERE.
static uint32_t eq_bracket_around(const EqText* t, uint32_t at)
{
    const uint32_t i = eq_mark_before(t, at);
    return i == BUSTER_EQ_NOWHERE ? i : eq_opens(t->marks[i].kind) ? i : t->marks[i].around;
}

// The last character before AT that isn't a space, as a place, or NOWHERE.
static uint32_t eq_byte_before(const EqText* t, uint32_t at)
{
    uint32_t i = at;
    while (i != 0u && (t->bytes[i - 1u] == ' ' || t->bytes[i - 1u] == '\n' || t->bytes[i - 1u] == '\t'))
    {
        i -= 1u;
    }
    return i - 1u;
}

// Whether the word whose last character is at END is one of WORDS, a list with a space before and after each.
static bool eq_is_word_in(const EqText* t, uint32_t end, const char* words)
{
    char word[32] = " ";
    uint32_t start = end + 1u;
    while (start != 0u && eq_is_word_byte(t->bytes[start - 1u]))
    {
        start -= 1u;
    }
    const uint32_t length = end + 1u - start;
    const bool fits = length != 0u && length + 3u <= sizeof(word);
    if (fits)
    {
        memcpy(&word[1], &t->bytes[start], length);
        word[length + 1u] = ' ';
        word[length + 2u] = '\0';
    }
    return fits && strstr(words, word) != NULL;
}

// Whether the bracket is around what an if, while, for or switch tests.
static bool eq_is_control(const EqText* t, uint32_t mark)
{
    const uint32_t before = eq_byte_before(t, t->marks[mark].at);
    return t->marks[mark].kind == '(' && before != BUSTER_EQ_NOWHERE && eq_is_word_in(t, before, " if while for switch ");
}

// Whether the bracket is around statements, and not an initializer's values.
static bool eq_is_block(const EqText* t, uint32_t mark)
{
    uint32_t m = mark;
    uint32_t before = eq_byte_before(t, t->marks[m].at);
    // The kind of one that directly follows the one around it is that one's.
    while (t->marks[m].kind == '{' && !t->marks[m].statements && before != BUSTER_EQ_NOWHERE && t->bytes[before] == '{')
    {
        m = t->marks[m].around;
        before = eq_byte_before(t, t->marks[m].at);
    }
    bool block = t->marks[m].kind == '{';
    if (block && !t->marks[m].statements && before != BUSTER_EQ_NOWHERE)
    {
        const char c = t->bytes[before];
        const uint32_t closed = c == ')' ? eq_mark_before(t, before + 1u) : BUSTER_EQ_NOWHERE;
        // After a ')', a function's body or what an if governs, and otherwise a compound literal.
        block = closed != BUSTER_EQ_NOWHERE ? t->marks[m].around == BUSTER_EQ_NOWHERE || eq_is_control(t, t->marks[closed].other) : c == ';' || c == '}' || c == ':' || c == '(' || eq_is_word_byte(c);
    }
    return block;
}

// Where the full expression with the place AT starts, or NOWHERE: after a ';', a block, or what an if tests.
static uint32_t eq_full_expression(const EqText* t, uint32_t at)
{
    uint32_t inside = at;
    uint32_t around = eq_bracket_around(t, at);
    while (around != BUSTER_EQ_NOWHERE && !eq_is_block(t, around) && !eq_is_control(t, around))
    {
        inside = t->marks[around].at;
        around = t->marks[around].around;
    }
    uint32_t i = around != BUSTER_EQ_NOWHERE ? eq_mark_before(t, inside) : around;
    bool found = false;
    while (i != around && !found)
    {
        const EqMark* const m = &t->marks[i];
        found = m->kind == ';' || (m->kind == '}' && eq_is_block(t, m->other)) || (m->kind == ')' && eq_is_control(t, m->other));
        i = found ? i : m->other - 1u;
    }
    return around != BUSTER_EQ_NOWHERE ? t->marks[i].at + 1u : BUSTER_EQ_NOWHERE;
}

// ---------------------------------------------------------------------------
// Operators
// ---------------------------------------------------------------------------

// How many characters the operator at C has.
static uint32_t eq_operator_length(const char* c)
{
    const bool twice = c[1] == c[0] && strchr("&|<>=+-", c[0]) != NULL;
    const bool shift = twice && (c[0] == '<' || c[0] == '>');
    const bool member = c[0] == '-' && c[1] == '>';
    const bool equals = c[1] == '=' && strchr("+-*/%&|^<>!", c[0]) != NULL;
    return shift && c[2] == '=' ? 3u : twice || member || equals ? 2u : 1u;
}

// Whether the operator at C assigns.
static bool eq_assigns(const char* c)
{
    const uint32_t length = eq_operator_length(c);
    return length == 1u ? c[0] == '=' : c[length - 1u] == '=' && (length == 3u || strchr("<>=!", c[0]) == NULL);
}

// What is between two places at the level where they meet.
typedef struct EqBetween EqBetween;
struct EqBetween
{
    bool comma;
    bool sets;    // the first of the next two kinds is an assignment
    bool chooses; // or it is ? or :
    bool logic;   // && or ||
    bool binary;  // any other operator with two operands
};

// Whether the bracket and its other one may be a cast: a type has only words, '*' and brackets. `(a) * b` can't be told from that.
static bool eq_may_be_cast(const EqText* t, uint32_t mark)
{
    const uint32_t end = t->marks[t->marks[mark].other].at;
    bool may = t->marks[mark].kind == '(';
    for (uint32_t i = t->marks[mark].at + 1u; i < end && may;)
    {
        const char c = t->bytes[i];
        may = eq_is_word_byte(c) || eq_opens(c) || strchr(" \n\t*", c) != NULL;
        i = eq_opens(c) ? t->marks[t->marks[eq_mark_before(t, i + 1u)].other].at + 1u : i + 1u;
    }
    return may;
}

// Reads the operators from FROM to TO, without what is in brackets. OPERAND: whether an operand ends at FROM. Only then can the
// next + - * & or && have two.
static EqBetween eq_operators(const EqText* t, uint32_t from, uint32_t to, bool operand)
{
    EqBetween b = { 0 };
    for (uint32_t i = from; i < to;)
    {
        const char c = t->bytes[i];
        const char d = t->bytes[i + 1u];
        uint32_t length = 1u;
        if (eq_opens(c))
        {
            const uint32_t mark = eq_mark_before(t, i + 1u);
            length = t->marks[t->marks[mark].other].at + 1u - i;
            operand = operand || !eq_may_be_cast(t, mark);
        }
        else if (c == '"' || c == '\'')
        {
            length = eq_quoted_end(t->bytes, i) - i;
            operand = true;
        }
        else if (eq_is_word_byte(c) || (c == '.' && d >= '0' && d <= '9'))
        {
            // The sign in 1e+5 counts as an operator, which there is beside it anyway.
            while (eq_is_word_byte(t->bytes[i + length]) || (t->bytes[i + length] == '.' && c >= '0' && c <= '9'))
            {
                length += 1u;
            }
            operand = !eq_is_word_in(t, i + length - 1u, " sizeof return case _Alignof __alignof__ __extension__ __real__ __imag__ ");
        }
        else if ((c == '-' && d == '>') || ((c == '+' || c == '-') && d == c))
        {
            length = eq_operator_length(&t->bytes[i]); // a member, and a step before its operand or after it
        }
        else if (strchr("+-*/%&|^<>=!?:,", c) != NULL)
        {
            const bool sets = eq_assigns(&t->bytes[i]);
            const bool chooses = c == '?' || c == ':';
            const bool first = !b.sets && !b.chooses;
            length = eq_operator_length(&t->bytes[i]);
            b.comma = b.comma || c == ',';
            b.sets = b.sets || (first && sets);
            b.chooses = b.chooses || (first && chooses);
            b.logic = b.logic || (operand && d == c && (c == '&' || c == '|'));
            b.binary = b.binary || (operand && !sets && !chooses && c != ',');
            operand = false;
        }
        i += length;
    }
    return b;
}

// Whether the bracket is around a call's arguments. After (NAME) it isn't known, which may also be a cast.
static bool eq_has_arguments(const EqText* t, uint32_t mark)
{
    static const char* const others = " if while for switch return sizeof case _Alignof __alignof__ typeof __typeof__ __typeof _Generic __attribute__ __asm__ asm __asm __extension__ __real__ __imag__ else do ";
    const uint32_t before = eq_byte_before(t, t->marks[mark].at);
    const char c = before != BUSTER_EQ_NOWHERE ? t->bytes[before] : ' ';
    bool has = c == ']' || (eq_is_word_byte(c) && !eq_is_word_in(t, before, others));
    if (c == ')')
    {
        // (*f)(...) and f(...)(...)
        const EqMark* const callee = &t->marks[t->marks[eq_mark_before(t, before + 1u)].other];
        const uint32_t name = eq_byte_before(t, callee->at);
        const char first = t->bytes[callee->at + 1u + strspn(&t->bytes[callee->at + 1u], " \n\t")];
        has = first == '*' || (name != BUSTER_EQ_NOWHERE && eq_is_word_byte(t->bytes[name]) && !eq_is_word_in(t, name, others));
    }
    return t->marks[mark].kind == '(' && has;
}

// Whether an operand ends before AT, so that an operator there has two.
static bool eq_ends_operand(const EqText* t, uint32_t at)
{
    uint32_t before = eq_byte_before(t, at);
    while (before != BUSTER_EQ_NOWHERE && before != 0u && (t->bytes[before] == '+' || t->bytes[before] == '-') && t->bytes[before - 1u] == t->bytes[before])
    {
        before = eq_byte_before(t, before - 1u); // n++ and n--
    }
    const char c = before != BUSTER_EQ_NOWHERE ? t->bytes[before] : ';';
    return (c == ')' && !eq_may_be_cast(t, t->marks[eq_mark_before(t, before + 1u)].other)) || c == ']' || c == '"' || c == '\'' || (eq_is_word_byte(c) && !eq_is_word_in(t, before, " return case sizeof else do "));
}

// The opening bracket of the pair that ends right before AT, or NOWHERE.
static uint32_t eq_pair_before(const EqText* t, uint32_t at)
{
    const uint32_t last = eq_byte_before(t, at);
    const bool closes = last != BUSTER_EQ_NOWHERE && (t->bytes[last] == ')' || t->bytes[last] == ']' || t->bytes[last] == '}');
    return closes ? t->marks[eq_mark_before(t, last + 1u)].other : BUSTER_EQ_NOWHERE;
}

// Whether the expression from FROM to TO, which a comma or a bracket ends, is surely no structure in memory: a number that an
// operator gives, or a call's result.
static bool eq_is_result(const EqText* t, uint32_t from, uint32_t to)
{
    const uint32_t start = from + (uint32_t)strspn(&t->bytes[from], " \n\t");
    const uint32_t pair = eq_pair_before(t, to);
    const bool call = eq_is_word_byte(t->bytes[start]) && pair != BUSTER_EQ_NOWHERE && eq_has_arguments(t, pair);
    const EqBetween ops = eq_operators(t, from, to, false);
    return !ops.sets && !ops.chooses && (ops.logic || ops.binary || call);
}

// The argument of the call with the bracket MARK that has the place AT.
static void eq_find_argument(const EqText* t, uint32_t mark, uint32_t at, uint32_t* from, uint32_t* to)
{
    const uint32_t end = t->marks[t->marks[mark].other].at;
    *from = t->marks[mark].at + 1u;
    *to = end;
    for (uint32_t i = *from; i < *to;)
    {
        const char c = t->bytes[i];
        const uint32_t next = eq_opens(c) ? t->marks[t->marks[eq_mark_before(t, i + 1u)].other].at + 1u : c == '"' || c == '\'' ? eq_quoted_end(t->bytes, i) : i + 1u;
        *from = c == ',' && i < at ? next : *from;
        *to = c == ',' && i > at ? i : *to;
        i = next;
    }
}

// Whether the operator at AT changes its operand: it is ++, -- or an assignment.
static bool eq_is_change(const EqText* t, uint32_t at)
{
    const char* const c = &t->bytes[at];
    return ((c[0] == '+' || c[0] == '-') && c[1] == c[0]) || eq_assigns(c);
}

// Whether AT is where an operand starts, or an operator with two that neither changes one nor is a sequence point.
static bool eq_is_operand(const EqText* t, uint32_t at)
{
    const char* const c = &t->bytes[at];
    const bool logic = (c[0] == '&' || c[0] == '|') && c[1] == c[0];
    return eq_is_word_byte(c[0]) || c[0] == '(' || (c[0] != '\0' && strchr("+-*/%&|^<>=!~", c[0]) != NULL && !logic && !eq_is_change(t, at));
}

// Whether something is assigned between FROM and TO, in brackets or not.
static bool eq_has_assignment(const EqText* t, uint32_t from, uint32_t to)
{
    bool has = false;
    for (uint32_t i = from; i < to && !has;)
    {
        const char c = t->bytes[i];
        has = strchr("+-*/%&|^<>=!", c) != NULL && eq_assigns(&t->bytes[i]);
        i = c == '"' || c == '\'' ? eq_quoted_end(t->bytes, i) : i + (strchr("+-*/%&|^<>=!", c) != NULL ? eq_operator_length(&t->bytes[i]) : 1u);
    }
    return has;
}

// Whether an instruction with the place AT, directly in the bracket LEVEL, stands for one read alone. LLVM merges two reads of one
// object if nothing is called or stored in between, and the instruction that is left has the place of the first. C may order
// something between them: at a comma, or at the end of a statement whose value isn't used. So on the way out of the full expression,
// which starts at START, a call or an assignment must take the value before that. And no operand beside it may have a comma in
// brackets after an assignment, which could be the only one to use the second read: g + (local = g, f()).
static bool eq_stands_alone(const EqText* t, uint32_t start, uint32_t level, uint32_t at)
{
    const uint32_t outermost = eq_bracket_around(t, start);
    uint32_t place = at;                 // of what the way out comes from: AT or a bracket around it
    uint32_t inside = BUSTER_EQ_NOWHERE; // that bracket
    bool alone = true;
    bool taken = false;
    for (uint32_t m = level; alone && !taken; m = t->marks[m].around)
    {
        const bool top = m == outermost;
        const uint32_t end = t->marks[t->marks[m].other].at;
        uint32_t from = top ? start : t->marks[m].at + 1u; // of the operand between two commas
        uint32_t to = BUSTER_EQ_NOWHERE;
        uint32_t i = from;
        while (i < end && !(top && t->bytes[i] == ';') && alone)
        {
            const char c = t->bytes[i];
            const uint32_t in = c == ',' ? eq_bracket_around(t, i) : m;
            from = c == ',' && in == m && i < place ? i + 1u : from;
            to = c == ',' && in == m && i > place && to == BUSTER_EQ_NOWHERE ? i : to;
            alone = in == m || t->marks[in].kind == '{' || eq_has_arguments(t, in) || !eq_has_assignment(t, t->marks[in].at, i);
            i = inside != BUSTER_EQ_NOWHERE && i == place ? t->marks[t->marks[inside].other].at + 1u : c == '"' || c == '\'' ? eq_quoted_end(t->bytes, i) : i + 1u;
        }
        const uint32_t first = from + (uint32_t)strspn(&t->bytes[from], " \n\t");
        const bool returns = top && strncmp(&t->bytes[first], "return", 6u) == 0 && !eq_is_word_byte(t->bytes[first + 6u]);
        const bool list = !top && (t->marks[m].kind == '{' || eq_has_arguments(t, m));
        taken = list || returns || (top && eq_is_control(t, m)) || eq_operators(t, from, to != BUSTER_EQ_NOWHERE ? to : i, false).sets;
        alone = alone && (taken || (to == BUSTER_EQ_NOWHERE && !top));
        inside = m;
        place = t->marks[m].at;
    }
    return alone;
}

// Whether C leaves open which comes first: the read at READ, or what is at OTHER, a store or, if CALL, a call or another read.
// Both are run for one evaluation of a full expression, in which clang's code runs the read later if LATER.
//
// A call's place is where the expression for its function starts, and a store's is its operator, or that of its reads if it is
// one of the pieces of a structure. A read's is where its operand starts: in a[f()] that of a and that of the element are one
// place, but clang's code reads a before the call and the element after it. Or it is an operator, if clang's instruction for
// that reads memory: then it is an operand of that. Or it is where a call starts, for a structure that is an argument: clang's
// code reads that after all other arguments. The old value in n++ and n += 1 is read at the operator, too, and C lets no call come
// after that (C17 6.5.2.4p2, 6.5.16.2p3), so READ may not be such a read. At &&, a comma and any other place, both are ordered.
//
// Open are the arguments of a call and its function, both sides of an assignment, both operands of an operator that doesn't
// order them, and p and f() in p[f()]. An initializer's elements are as well, but only as a whole (C17 6.7.9p23), so they count as
// ordered here.
static bool eq_is_unordered(const EqText* t, uint32_t read, uint32_t other, bool call, bool later)
{
    const uint32_t start = eq_full_expression(t, read);
    bool open = false;
    if (read != other && start != BUSTER_EQ_NOWHERE && start == eq_full_expression(t, other) && eq_is_operand(t, read) && (eq_is_operand(t, other) || eq_is_change(t, other)))
    {
        const bool read_first = read < other;
        const uint32_t low = read_first ? read : other;
        const uint32_t high = read_first ? other : read;
        uint32_t a = eq_bracket_around(t, low);
        uint32_t b = eq_bracket_around(t, high);
        uint32_t from = low;
        uint32_t to = high;
        bool low_in = false;
        bool high_in = false;
        uint32_t group = BUSTER_EQ_NOWHERE; // the outermost bracket around HIGH alone
        while (a != b)
        {
            // The later of two brackets isn't around the other place.
            const bool leave_low = b == BUSTER_EQ_NOWHERE || (a != BUSTER_EQ_NOWHERE && a > b);
            const EqMark* const m = &t->marks[leave_low ? a : b];
            from = leave_low ? t->marks[m->other].at + 1u : from;
            to = leave_low ? to : m->at;
            low_in = low_in || leave_low;
            high_in = high_in || !leave_low;
            group = leave_low ? group : b;
            a = leave_low ? m->around : a;
            b = leave_low ? b : m->around;
        }
        const bool alone = eq_stands_alone(t, start, eq_bracket_around(t, read), read);
        const char* const c = &t->bytes[low];
        const bool step = !low_in && (c[0] == '+' || c[0] == '-') && c[1] == c[0];
        const bool word = !low_in && (eq_is_word_byte(c[0]) || c[0] == '(');
        // A step after its operand ends an operand, and any other operator at LOW doesn't.
        from += low_in || word ? 0u : eq_operator_length(c);
        const EqBetween ops = eq_operators(t, from, to, low_in || (step && eq_ends_operand(t, low)));
        if (ops.comma)
        {
            open = a != BUSTER_EQ_NOWHERE && eq_has_arguments(t, a) && alone;
        }
        else if (!low_in && !step && !read_first && !call)
        {
            open = false; // what comes after an assignment's operator, or after the name of what is initialized, is its value
        }
        else if (ops.sets || ops.chooses)
        {
            open = ops.sets && alone;
        }
        else if (ops.logic || ops.binary)
        {
            open = !ops.logic && alone;
        }
        else if (read_first && high_in && word)
        {
            // p[f()] and p(f()), or p(f(), s) if clang's code reads s at last. That may be the argument with the call, unless that one
            // is surely no structure. A builtin reads what an argument points to at its own place, after all arguments.
            open = !later && eq_stands_alone(t, start, group, t->marks[group].at + 1u);
            if (later && to != low && eq_has_arguments(t, group) && strncmp(c, "__", 2u) != 0)
            {
                eq_find_argument(t, group, other, &from, &to);
                open = eq_is_result(t, from, to) && eq_stands_alone(t, start, group, from);
            }
        }
    }
    return open;
}

// ---------------------------------------------------------------------------
// clang's line table
// ---------------------------------------------------------------------------

// A cursor in a section's bytes. Beyond the end it reads zeros.
typedef struct EqBytes EqBytes;
struct EqBytes
{
    const uint8_t* at;
    const uint8_t* end;
};

static uint64_t eq_take(EqBytes* b, uint32_t bytes)
{
    uint64_t value = 0u;
    if ((size_t)(b->end - b->at) >= bytes)
    {
        memcpy(&value, b->at, bytes);
        b->at += bytes;
    }
    else
    {
        b->at = b->end;
    }
    return value;
}

// A number in LEB128.
static uint64_t eq_take_leb(EqBytes* b, bool is_signed)
{
    uint64_t value = 0u;
    uint32_t shift = 0u;
    uint8_t byte = 0x80u;
    while ((byte & 0x80u) != 0u && b->at != b->end)
    {
        byte = (uint8_t)eq_take(b, 1u);
        value |= shift < 64u ? (uint64_t)(byte & 0x7Fu) << shift : 0u;
        shift += 7u;
    }
    return is_signed && shift < 64u && (byte & 0x40u) != 0u ? value | (~UINT64_C(0) << shift) : value;
}

// The place of an instruction of clang's, or NOWHERE, is that of the last row of the table at or before its address.
typedef struct EqRow EqRow;
struct EqRow
{
    uint64_t address;
    uint64_t line; // 0 if it isn't known
    uint64_t column;
};

// Gives the instructions between ROW and the next one, at TO, the place that ROW says. FIRST is the first that may be there.
// Returns the first after them.
static uint32_t eq_place_insns(const EqText* t, const EqInsn* insns, uint32_t count, uint32_t* places, uint32_t first, const EqRow* row, uint64_t to)
{
    const bool known = row->line != 0u && row->line <= t->line_count && row->column != 0u && t->lines[row->line - 1u] + row->column <= t->length;
    uint32_t i = first;
    while (i < count && insns[i].addr < to)
    {
        places[i] = known && insns[i].addr >= row->address ? (uint32_t)(t->lines[row->line - 1u] + row->column - 1u) : places[i];
        i += 1u;
    }
    return i;
}

// Where the relocated address at AT of the section SECTION leads, if that is .text, or UINT64_MAX.
static uint64_t eq_text_address(const WfObj* o, uint32_t section, uint64_t at)
{
    uint64_t address = UINT64_MAX;
    for (uint32_t i = 1u; i < o->section_count; i += 1u)
    {
        const Elf64_Shdr* const sh = &o->sections[i];
        const uint64_t count = sh->sh_type == SHT_RELA && sh->sh_info == section ? sh->sh_size / sizeof(Elf64_Rela) : 0u;
        for (uint64_t k = 0u; k < count; k += 1u)
        {
            Elf64_Rela r;
            memcpy(&r, o->file + sh->sh_offset + k * sizeof(r), sizeof(r));
            const uint64_t sym = ELF64_R_SYM(r.r_info);
            const bool text = r.r_offset == at && sym < o->sym_count && o->syms[sym].st_shndx == o->text_section;
            address = text ? o->syms[sym].st_value + (uint64_t)r.r_addend : address;
        }
    }
    return address;
}

// Finds the place in T of each of clang's COUNT instructions, from the program in .debug_line (DWARF 5, 6.2).
static uint32_t* eq_read_places(const WfObj* o, const EqInsn* insns, uint32_t count, const EqText* t)
{
    uint32_t* const places = (uint32_t*)malloc(((size_t)count + 1u) * sizeof(uint32_t));
    uint32_t section = 0u;
    for (uint32_t i = 0u; i <= count && places != NULL; i += 1u)
    {
        places[i] = BUSTER_EQ_NOWHERE;
    }
    for (uint32_t i = 1u; i < o->section_count; i += 1u)
    {
        section = strcmp(wf_obj_section_name(o, i), ".debug_line") == 0 ? i : section;
    }
    const uint64_t size = section != 0u && places != NULL ? o->sections[section].sh_size : 0u;
    const uint8_t* const start = o->file + (size != 0u ? o->sections[section].sh_offset : 0u);
    EqBytes b = { start, start + size };
    (void)eq_take(&b, 4u); // the length: there is one unit
    const uint64_t version = eq_take(&b, 2u);
    (void)eq_take(&b, 2u); // the sizes of an address and a segment
    const uint64_t header = eq_take(&b, 4u);
    const uint64_t program = (uint64_t)(b.at - start) + header;
    const uint64_t shortest = eq_take(&b, 1u);
    (void)eq_take(&b, 2u); // operations an instruction, and whether a row starts a statement
    const int64_t line_base = (int8_t)eq_take(&b, 1u);
    const uint64_t line_range = eq_take(&b, 1u);
    const uint64_t special = eq_take(&b, 1u); // the first of the opcodes that make a row by themselves
    const uint8_t* const operands = b.at;
    b.at = version == 5u && program < size && line_range != 0u && special > 9u ? start + program : b.end;
    EqRow now = { .line = 1u };
    EqRow row = { 0 };
    uint32_t insn = 0u;
    bool here = false; // the rows are about .text
    while (b.at != b.end)
    {
        const uint64_t op = eq_take(&b, 1u);
        bool is_row = op >= special || op == 1u;
        bool ends = false;
        if (op >= special)
        {
            now.address += (op - special) / line_range * shortest;
            now.line += (uint64_t)(line_base + (int64_t)((op - special) % line_range));
        }
        else if (op == 0u)
        {
            const uint64_t bytes = eq_take_leb(&b, false);
            const uint8_t* const next = bytes <= (uint64_t)(b.end - b.at) ? b.at + bytes : b.end;
            const uint64_t what = eq_take(&b, 1u);
            ends = what == 1u;
            is_row = ends;
            if (what == 2u)
            {
                now.address = eq_text_address(o, section, (uint64_t)(b.at - start));
                here = now.address != UINT64_MAX;
                insn = 0u;
            }
            b.at = next;
        }
        else if (op == 2u)
        {
            now.address += eq_take_leb(&b, false) * shortest;
        }
        else if (op == 3u)
        {
            now.line += eq_take_leb(&b, true);
        }
        else if (op == 5u)
        {
            now.column = eq_take_leb(&b, false);
        }
        else if (op == 8u)
        {
            now.address += (255u - special) / line_range * shortest;
        }
        else if (op == 9u)
        {
            now.address += eq_take(&b, 2u);
        }
        else if (op != 1u)
        {
            for (uint8_t i = 0u; i < operands[op - 1u]; i += 1u)
            {
                (void)eq_take_leb(&b, false);
            }
        }
        if (is_row && here)
        {
            insn = eq_place_insns(t, insns, count, places, insn, &row, now.address);
            row = now;
            row.line = ends ? 0u : row.line;
        }
        now = ends ? (EqRow){ .line = 1u } : now;
    }
    return places;
}
