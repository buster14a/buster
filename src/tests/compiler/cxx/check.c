// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Holds buster-cxx's text stage against clang (#6135): the tokens of C++ units after preprocessing.
//
//   wf_cxx_check --unit CXX CLANG [FLAG...] FILE    one unit under one set of flags
//   wf_cxx_check --fixtures CXX CLANG DIR           every .cpp file in DIR, in each dialect its first line names
//   wf_cxx_check --places CXX CLANG                 every spelling of cxx_spellings in every place of cxx_places
//   wf_cxx_check --generate CXX CLANG SEED COUNT     random units of literals, comments, macros and skipped groups
//   wf_cxx_check --facts CXX CLANG                  the tables of keywords, predefined macros and feature answers
//   wf_cxx_check --self-test                        planted differences must be found, and the C++ library in every layout
//
// CLANG is a clang that takes --driver-mode=g++. Its side of a small unit is the list of tokens that -dump-tokens writes;
// that takes 9 s for one of LLVM's sources, so --unit reads the text of `clang -E -P` instead. (That text isn't exact: it has
// `bR"(z)"` for the tokens `b` and `R"(z)"`.) A lexer in this file, a byte at a time, prints either in the form of
// buster-cxx --tokens (compiler/cxx/print.c), and the two sides have to be equal. Numbers are read with strtod and its
// like. A string keeps its spelling, a raw one included. #pragma lines are left out on both sides. The tool's lexer sorts
// words by compiler/cxx/words.h, whose rows --facts checks with clang's own tokens. No mode accepts any other
// difference.
//
// Layout: text; processes; the lexer of clang's text; comparing a unit; the modes; main.
#define _GNU_SOURCE
#include <buster/compiler/cxx/text_facts.h>
#include <buster/compiler/cxx/text_library.h>
#include <buster/compiler/cxx/words.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <float.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// What compiler/cxx/text_facts.h was written for. LLVM's own builds have `unknown` for the vendor unless they are told.
#define BUSTER_CHECK_TARGET "--target=x86_64-pc-linux-gnu"
#define BUSTER_CHECK_MAX_ARGS 1024u
#define BUSTER_CHECK_MAX_JOBS 64u
#define BUSTER_CHECK_CONTEXT 6u
#define BUSTER_CHECK_COUNT(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

static const char* const check_dialects[CXX_DIALECT_COUNT] = {
    "c++11", "gnu++11", "c++14", "gnu++14", "c++17", "gnu++17", "c++20", "gnu++20", "c++23", "gnu++23", "c++26", "gnu++26",
};

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------

typedef struct CheckText CheckText;
struct CheckText
{
    char* bytes; // followed by 64 zeros
    size_t count;
    size_t capacity;
};

static void check_die(const char* what)
{
    fprintf(stderr, "wf_cxx_check: %s\n", what);
    exit(2);
}

static void check_reserve(CheckText* t, size_t more)
{
    if (t->count + more + 64u > t->capacity)
    {
        t->capacity = (t->count + more + 64u) * 2u;
        t->bytes = realloc(t->bytes, t->capacity);
        if (t->bytes == NULL)
        {
            check_die("out of memory");
        }
    }
    memset(t->bytes + t->count + more, 0, 64u);
}

static void check_put(CheckText* t, const char* bytes, size_t n)
{
    check_reserve(t, n);
    memcpy(t->bytes + t->count, bytes, n);
    t->count += n;
}

__attribute__((format(printf, 2, 3))) static void check_printf(CheckText* t, const char* format, ...)
{
    char line[4096];
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= sizeof(line))
    {
        check_die("a line is too long");
    }
    check_put(t, line, (size_t)n);
}

// As cxx_print_text writes a spelling.
static void check_put_escaped(CheckText* t, const char* bytes, size_t n)
{
    for (size_t i = 0u; i < n; i += 1u)
    {
        const uint8_t c = (uint8_t)bytes[i];
        if (c == '\\')
        {
            check_put(t, "\\\\", 2u);
        }
        else if (c >= 0x20u && c < 0x7fu)
        {
            check_put(t, bytes + i, 1u);
        }
        else
        {
            check_printf(t, "\\x%02x", c);
        }
    }
}

// ---------------------------------------------------------------------------
// Processes
// ---------------------------------------------------------------------------

// Runs args and gives its standard output, or its standard error with `errors`; the other goes to /dev/null. Returns its
// exit status, or 1000 and its signal's number.
static int check_run(const char* const* args, CheckText* out, bool errors)
{
    int fds[2];
    if (pipe(fds) != 0)
    {
        check_die("no pipe");
    }
    const pid_t pid = fork();
    if (pid == 0)
    {
        const int null = open("/dev/null", O_WRONLY);
        (void)dup2(errors ? null : fds[1], 1);
        (void)dup2(errors ? fds[1] : null, 2);
        (void)close(fds[0]);
        (void)alarm(100u);
        execvp(args[0], (char* const*)(uintptr_t)args);
        _exit(127);
    }
    (void)close(fds[1]);
    bool open = true;
    while (open)
    {
        check_reserve(out, 1u << 16);
        const ssize_t n = read(fds[0], out->bytes + out->count, 1u << 16);
        open = n > 0 || (n < 0 && errno == EINTR);
        out->count += n > 0 ? (size_t)n : 0u;
    }
    (void)close(fds[0]);
    check_reserve(out, 0u);
    int status = 0;
    while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR)
    {
    }
    return pid <= 0 ? 999 : (WIFEXITED(status) ? WEXITSTATUS(status) : 1000 + WTERMSIG(status));
}

typedef struct CheckArgs CheckArgs;
struct CheckArgs
{
    const char* list[BUSTER_CHECK_MAX_ARGS + 1u];
    uint32_t count;
};

static void check_arg(CheckArgs* args, const char* arg)
{
    if (args->count >= BUSTER_CHECK_MAX_ARGS)
    {
        check_die("too many arguments");
    }
    args->list[args->count] = arg;
    args->count += 1u;
    args->list[args->count] = NULL;
}

// ---------------------------------------------------------------------------
// The lexer of clang's text
// ---------------------------------------------------------------------------

static bool check_word_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$' || (uint8_t)c >= 0x80u;
}

static bool check_digit(char c)
{
    return c >= '0' && c <= '9';
}

static size_t check_word_length(const char* s)
{
    size_t n = 0u;
    while (check_word_char(s[n]))
    {
        n += 1u;
    }
    return n;
}

// The length of the suffix at s behind a literal: [lex.ext]'s with a `_`, or for a string one of the library's.
static size_t check_suffix(const char* s, bool string, uint32_t dialect)
{
    static const char* const standard[] = { "h", "min", "s", "ms", "us", "ns", "il", "i", "if", "sv", "d", "y" };
    const size_t n = check_word_length(s);
    const uint32_t count = !string || dialect < CXX_DIALECT_14 ? 0u : (dialect >= CXX_DIALECT_20 ? 12u : 10u);
    bool ours = n != 0u && s[0] == '_';
    for (uint32_t i = 0u; i < count && n != 0u; i += 1u)
    {
        ours = ours || (strlen(standard[i]) == n && memcmp(standard[i], s, n) == 0);
    }
    return ours ? n : 0u;
}

// The type of an integer constant ([lex.icon], table 8) of a 64-bit `long`.
static const char* check_integer_type(uint64_t value, bool decimal, bool is_unsigned, uint32_t longs)
{
    const char* type = "unsigned long long";
    if (longs == 0u && !is_unsigned && value <= INT32_MAX)
    {
        type = "int";
    }
    else if (longs == 0u && (is_unsigned || !decimal) && value <= UINT32_MAX)
    {
        type = "unsigned int";
    }
    else if (!is_unsigned && value <= INT64_MAX)
    {
        type = longs == 2u ? "long long" : "long";
    }
    else if (longs != 2u && (is_unsigned || !decimal))
    {
        type = "unsigned long";
    }
    return type;
}

// Prints the pp-number s[0, n).
static void check_number(CheckText* out, const char* s, size_t n)
{
    char plain[1100];
    size_t m = 0u;
    bool floating = false;
    const bool hex = n > 1u && s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    for (size_t i = 0u; i < n && m + 1u < sizeof(plain); i += 1u)
    {
        const char c = s[i];
        if (c != '\'')
        {
            plain[m] = c;
            m += 1u;
        }
        floating = floating || c == '.' || (hex ? (c == 'p' || c == 'P') : (c == 'e' || c == 'E'));
    }
    plain[m] = '\0';
    bool known = false;
    if (floating && hex && strpbrk(plain, "pP") == NULL)
    {
        // Not a number, though strtold takes it for one: a hexadecimal one needs its exponent ([lex.fcon]).
    }
    else if (floating)
    {
        char* end = NULL;
        const long double extended = strtold(plain, &end);
        const char suffix = *end;
        const bool one = suffix != '\0' && end[1] == '\0';
        if (suffix == '\0')
        {
            const double value = strtod(plain, NULL);
            uint64_t bits = 0u;
            memcpy(&bits, &value, sizeof(value));
            check_printf(out, "float %llx double", (unsigned long long)bits);
            known = true;
        }
        else if (one && (suffix == 'f' || suffix == 'F'))
        {
            const float value = strtof(plain, NULL);
            uint32_t bits = 0u;
            memcpy(&bits, &value, sizeof(value));
            check_printf(out, "float %x float", bits);
            known = true;
        }
        else if (one && (suffix == 'l' || suffix == 'L'))
        {
            uint64_t low = 0u;
            uint16_t high = 0u;
            memcpy(&low, &extended, 8u);
            memcpy(&high, (const char*)&extended + 8, 2u);
            check_printf(out, "float %04x%016llx long double", high, (unsigned long long)low);
            known = true;
        }
        else if (one && (suffix == 'q' || suffix == 'Q'))
        {
            check_printf(out, "float ? __float128");
            known = true;
        }
    }
    else
    {
        size_t digits = m;
        uint32_t longs = 0u;
        bool is_unsigned = false;
        while (digits > 1u && (plain[digits - 1u] == 'u' || plain[digits - 1u] == 'U' || plain[digits - 1u] == 'l' || plain[digits - 1u] == 'L'))
        {
            digits -= 1u;
            longs += plain[digits] == 'l' || plain[digits] == 'L' ? 1u : 0u;
            is_unsigned = is_unsigned || plain[digits] == 'u' || plain[digits] == 'U';
        }
        plain[digits] = '\0';
        const bool binary = plain[0] == '0' && (plain[1] == 'b' || plain[1] == 'B');
        const int radix = hex ? 16 : (binary ? 2 : (plain[0] == '0' ? 8 : 10));
        const char* const first = plain + (hex || binary ? 2 : 0);
        char* end = NULL;
        errno = 0;
        const unsigned long long value = strtoull(first, &end, radix);
        if (*end == '\0' && end != first && errno == 0)
        {
            check_printf(out, "int %llu %s", value, check_integer_type(value, radix == 10, is_unsigned, longs));
            known = true;
        }
    }
    if (!known)
    {
        check_printf(out, "number ");
        check_put_escaped(out, s, n);
    }
}

// Prints the character constant s[0, n), which starts at its quote unless `prefix`.
static void check_character(CheckText* out, const char* s, size_t n, bool prefix)
{
    static const char escapes[] = "n\nt\tr\ra\ab\bf\fv\ve\033E\033\\\\''\"\"??0\0";
    int value = -1;
    if (!prefix && n == 3u && s[1] != '\\' && (uint8_t)s[1] < 0x80u)
    {
        value = s[1];
    }
    else if (!prefix && n == 4u && s[1] == '\\')
    {
        for (size_t i = 0u; i + 1u < sizeof(escapes) - 1u; i += 2u)
        {
            value = escapes[i] == s[2] ? (uint8_t)escapes[i + 1u] : value;
        }
    }
    if (value >= 0)
    {
        check_printf(out, "char %d", value);
    }
    else
    {
        check_printf(out, "chars ");
        check_put_escaped(out, s, n);
    }
}

// Cuts clang's text into tokens and prints them, the brackets with their partners' places. False when one has none.
static bool check_lex(const CheckText* in, uint32_t dialect, CheckText* out)
{
    static const char* const punctuators[] = {
        "<=>", "->*", "...", "<<=", ">>=", "::", ".*", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
        "(", ")", "{", "}", "[", "]", ";", ",", ":", "?", ".", "~", "=", "+", "-", "*", "/", "%", "&", "|", "^", "!", "<", ">",
    };
    static const char* const digraphs[] = { "<%", "{", "%>", "}", "<:", "[", ":>", "]" };
    const char* s = in->bytes;
    const char* const end = s + in->count;
    typedef struct
    {
        size_t line; // where the opener's number goes in `out`
        uint32_t place;
        char kind;
    } Open;
    Open* stack = calloc(1u << 16, sizeof(Open));
    uint32_t depth = 0u;
    uint32_t place = 0u;
    bool ok = stack != NULL;
    bool line_start = true;
    // A bracket's partner is printed as ten digits, so that an opener's can be filled in later; check_same skips the zeros.
    while (ok && s < end)
    {
        const char c = *s;
        if (c == '\n' || c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
        {
            line_start = c == '\n' || (line_start && c != '\n');
            s += 1;
            continue;
        }
        if (line_start && c == '#')
        {
            while (s < end && *s != '\n')
            {
                s += 1;
            }
            continue;
        }
        line_start = false;
        size_t n = 0u;
        const size_t word = check_digit(c) ? 0u : check_word_length(s);
        const char quote = s[word];
        const bool encoding = word == 0u || (word == 1u && (c == 'L' || c == 'u' || c == 'U')) || (word == 2u && c == 'u' && s[1] == '8');
        const bool raw = quote == '"' && word != 0u && s[word - 1u] == 'R' && (word == 1u || (word == 2u && (c == 'L' || c == 'u' || c == 'U')) || (word == 3u && c == 'u' && s[1] == '8'));
        if (raw)
        {
            const char* const mark = s + word + 1u;
            const char* const open = memchr(mark, '(', (size_t)(end - mark));
            const size_t mark_length = open != NULL ? (size_t)(open - mark) : 0u;
            const char* close = open;
            bool found = false;
            while (close != NULL && !found)
            {
                close = memchr(close + 1, ')', (size_t)(end - close - 1));
                found = close != NULL && memcmp(close + 1, mark, mark_length) == 0 && close[1u + mark_length] == '"';
            }
            ok = found;
            n = found ? (size_t)(close - s) + mark_length + 2u : 1u;
            n += check_suffix(s + n, true, dialect);
            check_printf(out, "string ");
            check_put_escaped(out, s, n);
        }
        else if ((quote == '"' || quote == '\'') && encoding)
        {
            n = word + 1u;
            while (s + n < end && s[n] != quote)
            {
                n += s[n] == '\\' ? 2u : 1u;
            }
            n += 1u;
            n += check_suffix(s + n, quote == '"', dialect);
            if (quote == '"')
            {
                check_printf(out, "string ");
                check_put_escaped(out, s, n);
            }
            else
            {
                check_character(out, s, n, word != 0u);
            }
        }
        else if (word != 0u)
        {
            n = word;
            bool keyword = false;
            uint8_t kind = 0u;
            for (uint32_t i = 0u; i < BUSTER_CXX_WORD_COUNT && !keyword; i += 1u)
            {
                keyword = strlen(cxx_words[i].text) == n && memcmp(cxx_words[i].text, s, n) == 0 && ((cxx_words[i].dialects >> dialect) & 1u) != 0u;
                kind = cxx_words[i].kind;
            }
            // A type trait without a `(` is a name (compiler/cxx/tape.c).
            keyword = keyword && !((kind == CXX_TOK_TRAIT || kind == CXX_TOK_TRANSFORM) && s[n + strspn(s + n, " \t\r\n")] != '(');
            static const char* const operators[] = { "&&", "||", "!", "^", "&", "|", "~", "&=", "|=", "^=", "!=" };
            if (keyword && kind >= CXX_TOK_ALT_FIRST && kind <= CXX_TOK_ALT_LAST)
            {
                check_printf(out, "punct %s", operators[kind - CXX_TOK_ALT_FIRST]);
            }
            else
            {
                check_printf(out, keyword ? "word " : "name ");
                check_put_escaped(out, s, n);
            }
        }
        else if (check_digit(c) || (c == '.' && check_digit(s[1])))
        {
            n = 1u;
            while (check_word_char(s[n]) || s[n] == '.' || ((s[n] == '+' || s[n] == '-') && strchr("eEpP", s[n - 1u]) != NULL) || (s[n] == '\'' && check_word_char(s[n + 1u])))
            {
                n += 1u;
            }
            check_number(out, s, n);
        }
        else
        {
            const char* text = NULL;
            const bool alone = c == '<' && s[1] == ':' && s[2] == ':' && s[3] != ':' && s[3] != '>';
            for (uint32_t i = 0u; i < BUSTER_CHECK_COUNT(digraphs) && text == NULL && !alone; i += 2u)
            {
                if (strncmp(s, digraphs[i], 2u) == 0)
                {
                    text = digraphs[i + 1u];
                    n = 2u;
                }
            }
            for (uint32_t i = dialect >= CXX_DIALECT_20 ? 0u : 1u; i < BUSTER_CHECK_COUNT(punctuators) && text == NULL; i += 1u)
            {
                const size_t length = strlen(punctuators[i]);
                if (strncmp(s, punctuators[i], length) == 0)
                {
                    text = punctuators[i];
                    n = length;
                }
            }
            ok = text != NULL;
            check_printf(out, "punct %s", ok ? text : "?");
            n = ok ? n : 1u;
            const char* const brackets = "(){}[]";
            const char* const bracket = ok && text[1] == '\0' ? strchr(brackets, text[0]) : NULL;
            if (bracket != NULL && ((bracket - brackets) & 1) == 0)
            {
                ok = depth < (1u << 16);
                if (ok)
                {
                    check_printf(out, " ");
                    stack[depth] = (Open){ .line = out->count, .place = place, .kind = bracket[1] };
                    depth += 1u;
                    check_printf(out, "%010u", place);
                }
            }
            else if (bracket != NULL)
            {
                ok = depth != 0u && stack[depth - 1u].kind == text[0];
                if (ok)
                {
                    depth -= 1u;
                    check_printf(out, " %010u", stack[depth].place);
                    char digits[11];
                    (void)snprintf(digits, sizeof(digits), "%010u", place);
                    memcpy(out->bytes + stack[depth].line, digits, 10u);
                }
            }
        }
        check_put(out, "\n", 1u);
        s += n;
        place += 1u;
    }
    free(stack);
    return ok && depth == 0u;
}

// Writes the tokens of clang's dump, each on lines of its own as it is spelled. One is a line
//   KIND 'SPELLING' Loc=<PLACE> FLAGS
// whose spelling is escaped and whose flags may end with [UnClean='...'], which has the source's own line ends. clang leaves
// the splice in a `.*` that has one. False when a line has another form.
static bool check_undump(const CheckText* dump, CheckText* out)
{
    const char* p = dump->bytes;
    const char* const end = p + dump->count;
    bool ok = true;
    while (ok && p < end)
    {
        const char* const open = strchr(p, '\'');
        const char* close = open;
        const char* place = NULL;
        while (close != NULL && place == NULL)
        {
            close = strchr(close + 1, '\'');
            const char* const next = close != NULL ? close + 1 + strspn(close + 1, " ") : NULL;
            place = next != NULL && next > close + 1 && strncmp(next, "Loc=<", 5u) == 0 ? next : NULL;
        }
        ok = place != NULL;
        const bool member = ok && strncmp(p, "periodstar ", 11u) == 0;
        if (member)
        {
            check_put(out, ".*", 2u);
        }
        for (const char* s = ok ? open + 1 : close; ok && !member && s < close; s += 1)
        {
            char c = *s;
            if (c == '\\')
            {
                s += 1;
                const bool octal = check_digit(s[0]);
                c = octal ? (char)((s[0] - '0') * 64 + (s[1] - '0') * 8 + (s[2] - '0')) : (*s == 'n' ? '\n' : (*s == 't' ? '\t' : *s));
                s += octal ? 2 : 0;
            }
            check_put(out, &c, 1u);
        }
        check_put(out, "\n", 1u);
        const char* line = ok ? strchr(place, '\n') : NULL;
        const char* const unclean = ok ? strstr(place, " [UnClean='") : NULL;
        if (unclean != NULL && line != NULL && unclean < line)
        {
            const char* const last = strstr(unclean, "']\n");
            line = last != NULL ? last + 2 : NULL;
        }
        p = line != NULL ? line + 1 : end;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Comparing a unit
// ---------------------------------------------------------------------------

// The next line of *io, which it steps over; pragma lines are skipped. Returns its length.
static size_t check_line(const char** io, const char* end, const char** out_line)
{
    size_t n = 0u;
    bool pragma = true;
    while (pragma)
    {
        *out_line = *io;
        const char* const stop = *io < end ? memchr(*io, '\n', (size_t)(end - *io)) : NULL;
        n = stop != NULL ? (size_t)(stop - *io) : (size_t)(end - *io);
        *io = stop != NULL ? stop + 1 : end;
        pragma = n >= 7u && memcmp(*out_line, "pragma ", 7u) == 0;
    }
    return n;
}

// Whether two lines are the same token. A bracket's partner is compared without its leading zeros and, when our side has
// pragmas in it, not at all.
static bool check_same(const char* a, size_t an, const char* b, size_t bn, bool places)
{
    bool same = an == bn && memcmp(a, b, an) == 0;
    if (!same && an > 8u && bn > 8u && memcmp(a, "punct ", 6u) == 0 && a[7] == ' ' && memcmp(a, b, 8u) == 0)
    {
        same = !places || strtoul(a + 8, NULL, 10) == strtoul(b + 8, NULL, 10);
    }
    return same;
}

// Compares our tokens with clang's; on a difference it says where, with the tokens before and after it.
static bool check_compare(const char* name, const CheckText* ours, const CheckText* theirs, FILE* report, uint32_t* out_count)
{
    const char* a = ours->bytes;
    const char* b = theirs->bytes;
    const char* const a_end = a + ours->count;
    const char* const b_end = b + theirs->count;
    const bool places = memmem(ours->bytes, ours->count, "\npragma ", 8u) == NULL && strncmp(ours->bytes, "pragma ", 7u) != 0;
    const char* recent[BUSTER_CHECK_CONTEXT] = { 0 };
    uint32_t count = 0u;
    bool same = true;
    while (same && (a < a_end || b < b_end))
    {
        const char* la = NULL;
        const char* lb = NULL;
        const size_t an = check_line(&a, a_end, &la);
        const size_t bn = check_line(&b, b_end, &lb);
        same = check_same(la, an, lb, bn, places);
        if (same)
        {
            recent[count % BUSTER_CHECK_CONTEXT] = la;
            count += an != 0u ? 1u : 0u;
        }
        else
        {
            fprintf(report, "%s: token %u differs\n", name, count);
            for (uint32_t i = 0u; i < BUSTER_CHECK_CONTEXT; i += 1u)
            {
                const char* const line = recent[(count + i) % BUSTER_CHECK_CONTEXT];
                if (line != NULL)
                {
                    fprintf(report, "      %.*s\n", (int)strcspn(line, "\n"), line);
                }
            }
            fprintf(report, "  ours  %.*s\n  clang %.*s\n", (int)an, la, (int)bn, lb);
            const char* next = a;
            for (uint32_t i = 0u; i < 3u && next < a_end; i += 1u)
            {
                const char* line = NULL;
                const size_t n = check_line(&next, a_end, &line);
                fprintf(report, "      %.*s\n", (int)n, line);
            }
        }
    }
    *out_count = count;
    return same;
}

typedef enum CheckResult
{
    CHECK_DIFFERENT,
    CHECK_EQUAL,
    CHECK_REFUSED, // by both compilers
} CheckResult;

// Runs both compilers on `file` with `flags` and compares: clang's printed text, or its dump.
static CheckResult check_unit(const char* cxx, const char* clang, const char* file, const CheckArgs* flags, uint32_t dialect, bool printed, FILE* report, uint32_t* out_count)
{
    // The engine has the pinned clang's version, and CLANG may be another build.
    static const char* const version[] = { "-D__clang_version__=\"\"", "-D__VERSION__=\"\"", "-D__clang_patchlevel__=0" };
    char standard[32];
    (void)snprintf(standard, sizeof(standard), "-std=%s", check_dialects[dialect]);
    CheckArgs ours = { 0 };
    check_arg(&ours, cxx);
    check_arg(&ours, standard);
    check_arg(&ours, "--tokens");
    CheckArgs theirs = { 0 };
    check_arg(&theirs, clang);
    check_arg(&theirs, "--driver-mode=g++");
    check_arg(&theirs, BUSTER_CHECK_TARGET);
    check_arg(&theirs, standard);
    check_arg(&theirs, "-x");
    check_arg(&theirs, "c++");
    check_arg(&theirs, printed ? "-E" : "-fsyntax-only");
    check_arg(&theirs, printed ? "-P" : "-Xclang");
    check_arg(&theirs, printed ? "-w" : "-dump-tokens");
    check_arg(&theirs, "-Wno-everything");          // with it, "a"b is two tokens, as here; X2's checks have to refuse it
    check_arg(&theirs, "-Werror=invalid-pp-token"); // a quote left open, which its lexer only warns about
    for (uint32_t i = 0u; i < BUSTER_CHECK_COUNT(version); i += 1u)
    {
        check_arg(&ours, version[i]);
        check_arg(&theirs, version[i]);
    }
    for (uint32_t i = 0u; i < flags->count; i += 1u)
    {
        check_arg(&ours, flags->list[i]);
        check_arg(&theirs, flags->list[i]);
    }
    check_arg(&ours, file);
    check_arg(&theirs, file);
    CheckText a = { 0 };
    CheckText b = { 0 };
    CheckText plain = { 0 };
    CheckText lexed = { 0 };
    char name[512];
    (void)snprintf(name, sizeof(name), "%s (%s)", file, check_dialects[dialect]);
    const int our_status = check_run(ours.list, &a, false);
    const int their_status = check_run(theirs.list, &b, !printed);
    *out_count = 0u;
    CheckResult result = CHECK_DIFFERENT;
    if (their_status == 1 && our_status == 1)
    {
        result = CHECK_REFUSED;
    }
    else if (their_status != 0 || our_status != 0)
    {
        fprintf(report, "%s: ours exits with %d, clang with %d\n", name, our_status, their_status);
    }
    else if (!(printed || check_undump(&b, &plain)) || !check_lex(printed ? &b : &plain, dialect, &lexed))
    {
        fprintf(report, "%s: this tool can't read clang's text\n", name);
    }
    else if (check_compare(name, &a, &lexed, report, out_count))
    {
        result = CHECK_EQUAL;
    }
    free(a.bytes);
    free(b.bytes);
    free(plain.bytes);
    free(lexed.bytes);
    return result;
}

// ---------------------------------------------------------------------------
// Work in parallel
// ---------------------------------------------------------------------------

typedef struct CheckContext CheckContext;
struct CheckContext
{
    const char* cxx;
    const char* clang;
    const char* directory; // of the fixtures, or a temporary one for generated units
    uint64_t seed;
};

// One item. It writes about a difference to `report`.
typedef CheckResult (*CheckItem)(const CheckContext* context, uint32_t item, FILE* report);

typedef struct CheckTotals CheckTotals;
struct CheckTotals
{
    uint32_t failed;
    uint32_t refused;
};

// Runs `count` items on as many processes as this one may use CPUs.
static CheckTotals check_all(const CheckContext* context, uint32_t count, CheckItem run)
{
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    (void)sched_getaffinity(0, sizeof(cpus), &cpus);
    const uint32_t available = (uint32_t)CPU_COUNT(&cpus);
    const uint32_t jobs = available < 1u ? 1u : (available > BUSTER_CHECK_MAX_JOBS ? BUSTER_CHECK_MAX_JOBS : available);
    pid_t pids[BUSTER_CHECK_MAX_JOBS] = { 0 };
    int results[2];
    if (pipe(results) != 0)
    {
        check_die("no pipe");
    }
    for (uint32_t j = 0u; j < jobs; j += 1u)
    {
        pids[j] = fork();
        if (pids[j] == 0)
        {
            char* text = NULL;
            size_t size = 0u;
            FILE* const report = open_memstream(&text, &size);
            CheckTotals mine = { 0 };
            for (uint32_t i = j; i < count && report != NULL; i += jobs)
            {
                const CheckResult result = run(context, i, report);
                mine.failed += result == CHECK_DIFFERENT ? 1u : 0u;
                mine.refused += result == CHECK_REFUSED ? 1u : 0u;
            }
            (void)fclose(report);
            size_t done = 0u;
            while (done < size && size < (1u << 22))
            {
                const ssize_t n = write(1, text + done, size - done);
                done = n > 0 ? done + (size_t)n : size;
            }
            (void)!write(results[1], &mine, sizeof(mine));
            _exit(0);
        }
    }
    CheckTotals total = { 0 };
    for (uint32_t j = 0u; j < jobs; j += 1u)
    {
        int status = 0;
        CheckTotals part = { 0 };
        const bool ended = pids[j] > 0 && waitpid(pids[j], &status, 0) == pids[j] && status == 0 && read(results[0], &part, sizeof(part)) == (ssize_t)sizeof(part);
        total.failed += ended ? part.failed : 1u;
        total.refused += ended ? part.refused : 0u;
    }
    (void)close(results[0]);
    (void)close(results[1]);
    return total;
}

// For a unit that is right: a refusal is a failure too.
static CheckResult check_accepted(CheckResult result, const char* name, FILE* report)
{
    if (result == CHECK_REFUSED)
    {
        fprintf(report, "%s: both compilers refuse it\n", name);
    }
    return result == CHECK_EQUAL ? CHECK_EQUAL : CHECK_DIFFERENT;
}

static void check_write_file(const char* path, const CheckText* text)
{
    FILE* const file = fopen(path, "wb");
    if (file == NULL || fwrite(text->bytes, 1u, text->count, file) != text->count || fclose(file) != 0)
    {
        check_die("a unit can't be written");
    }
}

// Compares a generated unit, whose text it prints too when the compilers differ, and removes its file.
static CheckResult check_generated(const CheckContext* context, const char* name, const CheckText* text, uint32_t dialect, FILE* report)
{
    char path[1024];
    (void)snprintf(path, sizeof(path), "%s/%s-%s.cpp", context->directory, name, check_dialects[dialect]);
    check_write_file(path, text);
    const CheckArgs none = { 0 };
    uint32_t count = 0u;
    const CheckResult result = check_unit(context->cxx, context->clang, path, &none, dialect, false, report, &count);
    if (result != CHECK_DIFFERENT)
    {
        (void)unlink(path);
    }
    return result;
}

// ---------------------------------------------------------------------------
// --fixtures
// ---------------------------------------------------------------------------

typedef struct CheckFixture CheckFixture;
struct CheckFixture
{
    char path[1024];
    uint32_t dialect;
};

static CheckFixture check_fixture_list[4096];

static int check_by_place(const void* a, const void* b)
{
    const char* const la = *(const char* const*)a;
    const char* const lb = *(const char* const*)b;
    const unsigned long pa = strtoul(la, NULL, 10);
    const unsigned long pb = strtoul(lb, NULL, 10);
    return pa != pb ? (pa < pb ? -1 : 1) : strcmp(la, lb);
}

// Cuts the text into its lines, in the order of their places.
static uint32_t check_sorted_lines(CheckText* text, const char** lines, uint32_t capacity)
{
    uint32_t count = 0u;
    for (char* line = text->bytes != NULL ? strtok(text->bytes, "\n") : NULL; line != NULL; line = strtok(NULL, "\n"))
    {
        if (count == capacity)
        {
            check_die("too many declarations");
        }
        lines[count] = line;
        count += 1u;
    }
    qsort(lines, count, sizeof(lines[0]), check_by_place);
    return count;
}

// Reads the lines that a fixture's declarations have to be. False when the file is missing or empty, or when a part of it is
// gone: then it ends inside a line, or reading it fails.
static bool check_read_reference(const char* path, CheckText* out)
{
    FILE* const file = fopen(path, "rb");
    size_t n = file != NULL ? 1u : 0u;
    while (n != 0u)
    {
        check_reserve(out, 1u << 16);
        n = fread(out->bytes + out->count, 1u, 1u << 16, file);
        out->count += n;
    }
    check_reserve(out, 0u);
    bool whole = false;
    if (file != NULL)
    {
        whole = ferror(file) == 0 && out->count != 0u && out->bytes[out->count - 1u] == '\n';
        (void)fclose(file);
    }
    return whole;
}

// Compares --declarations of a fixture whose name starts with `decls-` with its .decls file, the lines that clang's syntax
// tree gave for it. It has to have one.
static bool check_declarations(const CheckContext* context, const CheckFixture* fixture, FILE* report)
{
    static const char* ours[4096];
    static const char* theirs[4096];
    char path[1100];
    (void)snprintf(path, sizeof(path), "%.*s.decls", (int)(strlen(fixture->path) - 4u), fixture->path);
    const bool named = strstr(fixture->path, "/decls-") != NULL;
    CheckText want = { 0 };
    bool same = !named || check_read_reference(path, &want);
    if (!same)
    {
        fprintf(report, "%s: missing, empty or cut short\n", path);
    }
    else if (named)
    {
        CheckText got = { 0 };
        char standard[32];
        (void)snprintf(standard, sizeof(standard), "-std=%s", check_dialects[fixture->dialect]);
        const char* const args[] = { context->cxx, standard, "--declarations", fixture->path, NULL };
        const int status = check_run(args, &got, false);
        const uint32_t n = check_sorted_lines(&got, ours, BUSTER_CHECK_COUNT(ours));
        const uint32_t m = check_sorted_lines(&want, theirs, BUSTER_CHECK_COUNT(theirs));
        uint32_t i = 0u;
        while (i < n && i < m && strcmp(ours[i], theirs[i]) == 0)
        {
            i += 1u;
        }
        same = status == 0 && m != 0u && i == n && i == m;
        if (!same)
        {
            fprintf(report, "%s: exit %d, %u declarations of %u; the first that differs:\n  ours  %s\n  clang %s\n", path, status, n, m, i < n ? ours[i] : "", i < m ? theirs[i] : "");
        }
        free(got.bytes);
    }
    free(want.bytes);
    return same;
}

static CheckResult check_fixture(const CheckContext* context, uint32_t item, FILE* report)
{
    const CheckFixture* const fixture = &check_fixture_list[item];
    char first[1100];
    char second[1100];
    (void)snprintf(first, sizeof(first), "-I%s/include-first", context->directory);
    (void)snprintf(second, sizeof(second), "-I%s/include-second", context->directory);
    CheckArgs includes = { 0 };
    check_arg(&includes, first);
    check_arg(&includes, second);
    uint32_t count = 0u;
    CheckResult result = check_unit(context->cxx, context->clang, fixture->path, &includes, fixture->dialect, false, report, &count);
    result = check_declarations(context, fixture, report) ? result : CHECK_DIFFERENT;
    const bool refused = strstr(fixture->path, "/refused-") != NULL;
    if (refused && result == CHECK_EQUAL)
    {
        fprintf(report, "%s: neither compiler refuses it\n", fixture->path);
    }
    return refused ? (result == CHECK_REFUSED ? CHECK_REFUSED : CHECK_DIFFERENT) : check_accepted(result, fixture->path, report);
}

static int check_by_path(const void* a, const void* b)
{
    return strcmp(((const CheckFixture*)a)->path, ((const CheckFixture*)b)->path);
}

// Every .cpp file of the directory, in the dialects that its first line names behind `// std:`: its tokens, and when its name
// starts with `decls-` its declarations. Both compilers have to refuse the ones whose names start with `refused-`.
// Both search the directory's include-first and include-second, in this order.
static uint32_t check_read_fixtures(const CheckContext* context)
{
    uint32_t count = 0u;
    DIR* const directory = opendir(context->directory);
    for (struct dirent* entry = directory != NULL ? readdir(directory) : NULL; entry != NULL; entry = readdir(directory))
    {
        const size_t n = strlen(entry->d_name);
        if (n > 4u && strcmp(entry->d_name + n - 4u, ".cpp") == 0)
        {
            char path[1024];
            char line[1024] = { 0 };
            (void)snprintf(path, sizeof(path), "%s/%s", context->directory, entry->d_name);
            FILE* const file = fopen(path, "rb");
            const bool read = file != NULL && fgets(line, sizeof(line), file) != NULL && strncmp(line, "// std:", 7u) == 0;
            if (file != NULL)
            {
                (void)fclose(file);
            }
            uint32_t named = 0u;
            for (char* word = read ? strtok(line + 7, " \n") : NULL; word != NULL; word = strtok(NULL, " \n"))
            {
                for (uint32_t d = 0u; d < CXX_DIALECT_COUNT; d += 1u)
                {
                    if ((strcmp(word, check_dialects[d]) == 0 || strcmp(word, "all") == 0) && count < BUSTER_CHECK_COUNT(check_fixture_list))
                    {
                        (void)snprintf(check_fixture_list[count].path, sizeof(check_fixture_list[count].path), "%s", path);
                        check_fixture_list[count].dialect = d;
                        count += 1u;
                        named += 1u;
                    }
                }
            }
            if (named == 0u)
            {
                fprintf(stderr, "%s: its first line names no dialect behind `// std:`\n", path);
                exit(2);
            }
        }
    }
    if (directory != NULL)
    {
        (void)closedir(directory);
    }
    qsort(check_fixture_list, count, sizeof(check_fixture_list[0]), check_by_path);
    return count;
}

static int check_fixtures(const CheckContext* context)
{
    const uint32_t count = check_read_fixtures(context);
    const CheckTotals totals = check_all(context, count, check_fixture);
    printf("cxx fixtures: %u units, %u of them refused by both, %u failed\n", count, totals.refused, totals.failed);
    return totals.failed == 0u && count != 0u ? 0 : 1;
}

// ---------------------------------------------------------------------------
// --places
// ---------------------------------------------------------------------------

// Spellings of one token, or of a few that a lexer could join or split.
static const char* const cxx_spellings[] = {
    // Raw strings.
    "R\"(a)\"", "R\"()\"", "R\"(a\"b)\"", "R\"(a\\b\\n)\"", "R\"(a//b)\"", "R\"(a/*b)\"", "R\"(a*/b)\"", "R\"(a,b)\"", "R\"(a)b)\"", "R\"((a)\"", "R\"('a)\"",
    "R\"x(a)\"b)x\"", "R\"--(a)-)--\"", "R\"(a\nb)\"", "R\"(a\\\nb)\"", "R\"(\n#if 0\n)\"", "R\"(\n#define T 1\n\n)\"", "u8R\"(a\"b)\"", "uR\"(a\\b)\"", "UR\"(a\\b)\"", "LR\"(a\\b)\"",
    "R\"(a)\"_s", "R\"(a)\"s", "R\"(a\"b)\"_long_suffix", "R\"abcdefghijklmnop(x)abcdefghijklmnop\"", "R\"(\t)\"", "R\"(\xc3\xa9)\"", "R\"(#)\" R\"(\")\"", "xR\"(a)\"", "R \"(a)\"",
    "\"R\"", "\"a R\"", "\"\\\"R\"", "R\"(R\"x(a)x\")\"",
    // Strings and characters, with and without suffixes.
    "\"a\"", "\"a\"_s", "\"a\"s", "\"a\"sv", "\"a\"q", "\"a\" _s", "\"a\"\"b\"", "\"a\"_s\"b\"_s", "\"\\\"\"_s", "u8\"a\"", "u8\"a\"_s", "L\"a\"sv", "U\"a\"_x1", "\"\\\\\"_s",
    "'a'", "'a'_c", "'a'c", "'\\n'", "'\\0'", "'\\''", "'\"'", "'\\\\'_c", "'ab'", "'\\377'", "'\\x41'", "u'a'", "U'a'", "L'a'", "L'a'_w", "u'\\u00e9'", "'\\101'", "'\\?'",
    // Numbers.
    "0", "1", "0x1.8p3", "12_km", "12_e", "0x1F_h", "100ms", "1h", "1.5_km", "1.5h", "1e5_x", ".5_x", "1.5s", "12.5min", "3il", "0b11_b", "0x1p3_x", "1.e3", "1.", ".5", "1.5f", "1.5L", "0.1q",
    "2147483647", "2147483648", "4294967296", "0xffffffff", "0x80000000", "0x7fffffff", "0xffffffffffffffff", "18446744073709551615u", "9223372036854775807", "1l", "1ll", "1ul", "1llu", "0777", "0b101",
    // Numbers that a sign goes on, none of them a constant, and an addition.
    "0x1e+1", "0xE-1", "0x1e+", "0x1e+x.5", "1e+5e+5", "12_e+1", "0x1F_he-1", "0x1p+1e+1", "1.5e+x", ".5e-x", "0x1e++1", "0x1e->x", "0x1e +1", "0x1f+1", "x1e+1",
    // Letters in front of a quote that belong to a number.
    "1.L\"a\"", "1e+u\"a\"", "0x1e+R\"a\"", "1...u8\"a\"", "x.L\"a\"", "x1e+R\"(a)\"",
    // Operators.
    "::", ": :", ":::", "::::", ".*", ". *", "->*", "-> *", "->* *", "<=>", "<= >", "<=>=", "<=>>", "<=>>=", "...", "....", ". . .", "<::", "<::a", ">>", ">>=", ">>>",
    "&&&", "a<::b>::c", "x.*y", "p->*q", "a?b:::c", "a? ::b: ::c", "(...*a)", "(a&&...)", "f(a...)", "...*", ".*...", "a.*.b", "+++", "---", "-->", "<<=", "<<==", ">>==", "<<<=", ">>>=", "<<<", "!==", "===", "||=", "^=", "~=", "/=", "%=", "|||",
    // Words.
    "and", "or", "not", "xor", "bitand", "bitor", "compl", "and_eq", "or_eq", "xor_eq", "not_eq", "a and b", "not a", "true", "false", "nullptr", "this", "class", "constexpr", "concept",
    "requires", "consteval", "co_await", "char8_t", "typeof", "asm", "restrict", "_Bool", "__restrict", "__is_same", "__remove_cv", "alignof", "decltype", "x", "$a", "_", "u8", "R", "LR",
    // Names with a `$`.
    "a$b", "a$", "$", "$$", "$1", "x$_y$z", "L$a", "a $b",
    // Dots and numbers behind other tokens.
    "a.5", "a.5fx", "a .5fx", "a.5_x", "a.5.5", "...5", "a...5", "1 ...5", "....5", "...5.5", "..5",
};

// Digit separators: from C++14 on.
static const char* const cxx_separated[] = {
    "1'000", "1'000'000", "0x1'0000", "0xdead'beef", "0b1010'1010", "01'7", "1'0u", "1'000ull", "1'0.5", "1.5'5", "1'0e1'0", "1e1'0", "0x1'0p1'0", "1'000.0f", "1'2_km", "0'0", "0x1'a",
};

// Digraphs whose brackets match, wherever they stand.
static const char* const cxx_digraphs[] = { "<::>", "<:a:>", "<:::a:>", "<:<:0:>:>", "<%%>", "<%a;%>", "a<:1:>", "<: a :>", "<% x %>", "<:<::>:>" };

// Places where the token is only text: it may be anything that a lexer can pass over.
static const char cxx_text_places[] =
    "#define T(x) #x\n#define X(x) T(x)\n#define TV(...) #__VA_ARGS__\n#define D(x) dropped\n#define I(x) x\n"
    "T(@) T( @ ) T(a @) T(@ b) T(a@) T(@b) T((@)) T([ @ ]) T(@ @) T(@@) T(+@-)\nX(@) X(I(@)) TV(@, z) TV(z, @) TV(@,@)\n"
    "#define B1 @\nX(B1) T(B1) X(B1 B1) X(I(B1))\n#define B2(x) x @ x\nX(B2(q)) X(B2())\n#define B3(x) #x @ #x\nX(B3(@))\n"
    "D(@) D(I(@)) D(a @ b) I(D)(@) D(D(@))\n"
    "#define U1 @\n#define U2(x) x @\n#define U3 a @ // @\n#define U4 /* @ */ a\n"
    "#if 0\n@\n#define Q @\n@ @\n#else\nafter\n#endif\n#if 1\nin\n#elif @\n#else\n@\n#endif\n"
    "#pragma whatever @\nT(\n@\n)\n__LINE__\n// @\n__LINE__\nend\n";

// Places where it stays a token.
static const char cxx_live_places[] =
    "#define I(x) x\n#define LN(x) x __LINE__\n#define TW(x) x x\n#define F1(x) [x @ x]\n#define V(...) { __VA_ARGS__ }\n#define VO(x, ...) x __VA_OPT__(@ ,) __VA_ARGS__\n#define E\n#define O @\n#define N(x) O x O\n"
    "@\n__LINE__\n@ @\n@@\nI(@) I(I(@)) I( @ )\nO I(O) O O\nTW(@) TW(O)\nF1(+) F1(@) F1()\nV(@, @) V() V(@)\nVO(@) VO(@, @)\nN(@) N() N(+)\n"
    "a @ b\n(@)(@)\nE @ E\nE@E\nI(E)@I(E)\n__LINE__ @ __LINE__\nLN(@) LN(\n@ __LINE__\n@\n) LN(I(@\n__LINE__)\nLN(@\n))\nend\n";

static const uint32_t cxx_place_dialects[] = { CXX_DIALECT_GNU11, CXX_DIALECT_17, CXX_DIALECT_GNU20, CXX_DIALECT_GNU23 };

// Appends a token, behind a blank where the one in front of it would make other tokens of it:
//   - R"(a"b)" or 1'000 behind a word opens other literals.
//   - A number's dot joins a literal's prefix to it. Then R"(a"b)" is no raw string, and its text holds signs and brackets that
//     match nothing. An apostrophe there is a digit separator to clang, and starts a character constant to the engine
//     (docs/commands/cxx.md). cxx_spellings has the joints that both read alike.
//   - `<:`, `:>`, `<%`, `%>` and `%:` are digraphs, whose brackets and signs would match nothing.
static void check_put_token(CheckText* out, const char* token)
{
    const char last = out->count != 0u ? out->bytes[out->count - 1u] : ' ';
    const char first = token[0];
    const bool literal = strpbrk(token, "\"'") != NULL && (check_word_char(first) || first == '"' || first == '\'');
    const bool digraph = strchr("<:%", last) != NULL && strchr(":%>", first) != NULL && last != first;
    if ((check_word_char(last) && literal) || (last == '.' && literal) || digraph)
    {
        check_put(out, " ", 1u);
    }
    check_put(out, token, strlen(token));
}

// Writes the places with the spelling at each `@`, but at none in a comment that the spelling would end, nor one of several
// lines in a #pragma, whose lines check_lex skips one by one.
static void check_fill(CheckText* out, const char* places, const char* spelling)
{
    const bool lines = strchr(spelling, '\n') != NULL;
    const bool closes = strstr(spelling, "*/") != NULL;
    bool comment = false;
    bool block = false;
    for (const char* p = places; *p != '\0'; p += 1)
    {
        block = (block || (p[0] == '/' && p[1] == '*')) && !(p[0] == '*' && p[1] == '/');
        comment = *p != '\n' && (comment || (p[0] == '/' && p[1] == '/') || strncmp(p, "#pragma", 7u) == 0);
        if (*p != '@')
        {
            check_put(out, p, 1u);
        }
        else if (!(lines && comment) && !(closes && block))
        {
            check_put_token(out, spelling);
        }
    }
}

typedef struct CheckPlace CheckPlace;
struct CheckPlace
{
    const char* spelling;
    uint32_t dialect;
    bool live;
};

static CheckPlace check_place_list[4096];

static CheckResult check_place(const CheckContext* context, uint32_t item, FILE* report)
{
    const CheckPlace* const place = &check_place_list[item];
    char name[64];
    (void)snprintf(name, sizeof(name), "place-%u-%s", item, place->live ? "live" : "text");
    CheckText text = { 0 };
    check_fill(&text, place->live ? cxx_live_places : cxx_text_places, place->spelling);
    const CheckResult result = check_accepted(check_generated(context, name, &text, place->dialect, report), name, report);
    if (result != CHECK_EQUAL)
    {
        fprintf(report, "  its spelling is %s\n\n", place->spelling);
    }
    free(text.bytes);
    return result;
}

static uint32_t check_add_places(uint32_t count, const char* const* spellings, uint32_t spelling_count, uint32_t first_dialect, bool text)
{
    for (uint32_t i = 0u; i < spelling_count; i += 1u)
    {
        for (uint32_t d = 0u; d < BUSTER_CHECK_COUNT(cxx_place_dialects); d += 1u)
        {
            const uint32_t dialect = cxx_place_dialects[d];
            const uint32_t kinds = dialect < first_dialect ? 0u : (text ? 2u : 1u);
            for (uint32_t k = 0u; k < kinds && count < BUSTER_CHECK_COUNT(check_place_list); k += 1u)
            {
                check_place_list[count] = (CheckPlace){ .spelling = spellings[i], .dialect = dialect, .live = k == 0u };
                count += 1u;
            }
        }
    }
    return count;
}

// Conditions whose value is read from the group that they pick.
static const char* const cxx_conditions[] = {
    "true", "false", "not true", "not false", "true and false", "true or false", "1 xor 1", "6 bitand 3", "4 bitor 1", "compl 0 == -1", "1 not_eq 2", "defined(__cplusplus) and defined(X)", "not defined X",
    "defined(__cplusplus) and not defined(X)", "1'000 == 1000", "0x1'0 == 16", "0b1'1 == 3", "1'0u == 10", "1'0ull - 11 > 0", "'a' == 97", "'\\377' < 0", "L'a' == 97", "u'a' == 97", "U'a' == 97", "u8'a' == 97",
    "'\\n' == 10", "'ab' == 24930", "__cplusplus > 201103L", "__cplusplus >= 2017'03L", "__has_cpp_attribute(nodiscard)", "__has_cpp_attribute(nodiscard) >= 201603L", "__has_cpp_attribute(gnu::unused)",
    "__has_cpp_attribute(__gnu__::__unused__)", "__has_cpp_attribute(clang::fallthrough)", "__has_cpp_attribute(no_such)", "__has_builtin(__builtin_addressof) >= 0", "__has_builtin(__is_same)", "__has_builtin(__builtin_no_such)",
    "__has_feature(cxx_exceptions)", "__has_feature(cxx_rtti)", "__has_extension(cxx_exceptions)", "__has_feature(__cxx_exceptions__)", "__has_attribute(__always_inline__)", "__has_attribute(no_such)",
    "__has_include(<vector>)", "__has_include(<no/such>)", "__has_include_next(<no/such>)", "defined(__has_cpp_attribute)", "defined __has_warning", "__has_warning(\"-Wall\") >= 0", "__has_warning(\"-Wno-such-thing-at-all\")",
    "HAS(__is_same)", "HAS(no_such)", "ATTR(nodiscard)", "YES", "BOTH", "SEP == 1000", "EITHER", "NOT 0", "(true)", "(YES and BOTH)", "true ? 0 : 1", "class", "class + 1", "nullptr", "SAME(true, 1)", "-1 < 0u",
    // Malformed ones (#5916), alone and in an operand that isn't evaluated, and valid ones like them.
    "", "\"a\"", "1.0", "1 +", "1 2", "a . b", "1 = 1", "#", "()", "(1", "1)", "1 ? 2", "1 : 2", "1 ? 2 : 3 : 4", "(1, 2)", "1 ? 2, 3 : 4", "0 && \"a\"", "0 && 1.0", "0 &&", "0 && 1 2", "0 && (1", "1 || ()",
    "1 or 1 2", "true true", "not", "true and", "false and class 1", "1 || x(1)", "0 && 1 / 0", "defined", "defined()", "defined(X", "defined(X Y)", "0 && defined(1)", "1 or defined", "__has_include", "__has_include()",
    "0 && __has_attribute", "0 && __has_cpp_attribute()", "1 <<== 2", "0x1e+1", "1_x", "YES YES", "YES + BOTH", "0 and YES 1", "SAME(1)", "0 && SAME(1, 2, 3)", "HAS", "x()", "true ? true", "(true ? 1 : 2) == 1",
};

// Built-in #if queries redefined or undefined (#6418): each unit is checked against clang++ in every place dialect.
static const char* const cxx_query_redefs[] = {
    "#define __has_feature(x) 1\n#if __has_feature(zzz)\nyes\n#else\nno\n#endif\n",
    "#define __has_cpp_attribute(x) 1\n#if __has_cpp_attribute(zzz)\nyes\n#else\nno\n#endif\n",
    "#define __has_cpp_attribute(x) 0\n#if __has_cpp_attribute(nodiscard)\nyes\n#else\nno\n#endif\n",
    "#define __has_include(x) 1\n#if __has_include(<no/such/6418>)\nyes\n#else\nno\n#endif\n",
    "#define __is_identifier(x) 1\n#if __is_identifier(int)\nyes\n#else\nno\n#endif\n",
    "#undef __has_cpp_attribute\n#ifdef __has_cpp_attribute\nyes\n#else\nno\n#endif\n#if __has_cpp_attribute\nbare\n#else\nzero\n#endif\n",
    "#undef __has_cpp_attribute\n#if __has_cpp_attribute(nodiscard)\nyes\n#endif\n",
    "#undef __has_cpp_attribute\n#if 0 && __has_cpp_attribute(nodiscard)\nyes\n#endif\n",
    "#undef __has_feature\n#if __has_feature(cxx_exceptions)\nyes\n#endif\n",
    "#define D defined\n#if 0 && D\nyes\n#endif\n",
    "#define F(x) 1\n#if F(defined) && F(__has_cpp_attribute)\nyes\n#endif\n",
    "#define ID(x) x\n#if ID(__has_include)(\"zz.h\")\nyes\n#endif\n",
    "#define ID(x) x\n#if ID(__has_cpp_attribute)(nodiscard)\nyes\n#endif\n",
};

static CheckResult check_query_redef(const CheckContext* context, uint32_t item, FILE* report)
{
    const uint32_t dialect = cxx_place_dialects[item % BUSTER_CHECK_COUNT(cxx_place_dialects)];
    const char* const body = cxx_query_redefs[item / BUSTER_CHECK_COUNT(cxx_place_dialects)];
    CheckText text = { 0 };
    check_put(&text, body, strlen(body));
    char name[64];
    (void)snprintf(name, sizeof(name), "query-redef-%u", item / BUSTER_CHECK_COUNT(cxx_place_dialects));
    const CheckResult result = check_generated(context, name, &text, dialect, report);
    free(text.bytes);
    return result;
}

static CheckResult check_condition(const CheckContext* context, uint32_t item, FILE* report)
{
    const uint32_t dialect = cxx_place_dialects[item % BUSTER_CHECK_COUNT(cxx_place_dialects)];
    const char* const condition = cxx_conditions[item / BUSTER_CHECK_COUNT(cxx_place_dialects)];
    CheckText text = { 0 };
    check_printf(&text, "#define HAS(x) __has_builtin(x)\n#define ATTR(x) __has_cpp_attribute(x)\n#define YES true\n#define BOTH (defined(__cplusplus) and true)\n#define EITHER (false or true)\n#define NOT not\n#define SAME(a, b) a == b\n");
    check_printf(&text, "%s", dialect >= CXX_DIALECT_14 ? "#define SEP 1'000\n" : "");
    check_printf(&text, "#if %s\nyes\n#else\nno\n#endif\n#if 0\n#elif %s\nyes\n#else\nno\n#endif\n#if (%s) && 1\nyes\n#else\nno\n#endif\n", condition, condition, condition);
    char name[64];
    (void)snprintf(name, sizeof(name), "condition-%u", item / BUSTER_CHECK_COUNT(cxx_place_dialects));
    const CheckResult result = check_generated(context, name, &text, dialect, report);
    if (result == CHECK_DIFFERENT)
    {
        fprintf(report, "  its condition is %s\n\n", condition);
    }
    free(text.bytes);
    return result;
}

static int check_places(const CheckContext* context)
{
    static const char* const utf8[] = { "u8'a'", "u8'a'_x", "u8'\\n'" };
    uint32_t cells = check_add_places(0u, cxx_spellings, BUSTER_CHECK_COUNT(cxx_spellings), CXX_DIALECT_11, true);
    cells = check_add_places(cells, cxx_separated, BUSTER_CHECK_COUNT(cxx_separated), CXX_DIALECT_14, true);
    cells = check_add_places(cells, utf8, BUSTER_CHECK_COUNT(utf8), CXX_DIALECT_17, true);
    cells = check_add_places(cells, cxx_digraphs, BUSTER_CHECK_COUNT(cxx_digraphs), CXX_DIALECT_11, true);
    const uint32_t spellings = BUSTER_CHECK_COUNT(cxx_spellings) + BUSTER_CHECK_COUNT(cxx_separated) + BUSTER_CHECK_COUNT(utf8) + BUSTER_CHECK_COUNT(cxx_digraphs);
    const uint32_t failed = check_all(context, cells, check_place).failed;
    const uint32_t conditions = BUSTER_CHECK_COUNT(cxx_conditions) * BUSTER_CHECK_COUNT(cxx_place_dialects);
    const CheckTotals totals = check_all(context, conditions, check_condition);
    const uint32_t qredefs = BUSTER_CHECK_COUNT(cxx_query_redefs) * BUSTER_CHECK_COUNT(cxx_place_dialects);
    const CheckTotals qtotals = check_all(context, qredefs, check_query_redef);
    printf("cxx places: %u spellings in %u units, %u failed; %u conditions in %u units, %u of them refused by both, %u failed; %u query redefs in %u units, %u failed\n", spellings, cells, failed, BUSTER_CHECK_COUNT(cxx_conditions), conditions, totals.refused, totals.failed, BUSTER_CHECK_COUNT(cxx_query_redefs), qredefs, qtotals.failed);
    return failed + totals.failed + qtotals.failed == 0u ? 0 : 1;
}

// ---------------------------------------------------------------------------
// --generate
// ---------------------------------------------------------------------------

typedef struct CheckRandom CheckRandom;
struct CheckRandom
{
    uint64_t state;
};

static uint32_t check_random(CheckRandom* r, uint32_t below)
{
    r->state = r->state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    const uint64_t x = (r->state >> 33) ^ (r->state >> 14);
    return (uint32_t)((x & UINT32_MAX) % below);
}

// Where a random token goes. A directive stays on one line.
typedef enum CheckSpot
{
    CHECK_SPOT_LINE,
    CHECK_SPOT_ARGUMENT,
    CHECK_SPOT_DIRECTIVE,
} CheckSpot;

static void check_random_call(CheckRandom* r, CheckText* t, CheckSpot spot, bool raw);

// Writes a random token, or a few, to t. Quotes, comment marks and directive signs are common inside literals and comments,
// where a scanner that loses its place would take them for real ones.
static void check_random_token(CheckRandom* r, CheckText* t, CheckSpot spot, bool raw)
{
    static const char* const inside[] = { "a", " ", "\"", "'", "\\\\", "//", "/*", "*/", "#", ")", "(", ",", "R\"(", ")\"", "1'0", "\t", "::", "x)\"", "#endif", "%" };
    static const char* const words[] = { "a", "b", "M0", "M1", "M2", "F0", "F1", "F2", "R", "LR", "u8", "and", "not", "class", "this", "x1", "_s", "ERR", "template", "operator", "L1", "__LINE__", "L0" };
    static const char* const operators[] = { "::", "<", ">", "<<", "->", "*", ".", "...", ":", "?", "=", "==", "&&", "<=", "&", "+", "-", ";", "!", "~" };
    const uint32_t drawn = check_random(r, 20u);
    const uint32_t pick = !raw && (drawn == 15u || drawn == 16u) ? 12u : drawn;
    if (pick < 6u)
    {
        check_printf(t, "%s", words[check_random(r, BUSTER_CHECK_COUNT(words) - (raw ? 0u : 2u))]);
    }
    else if (pick < 10u)
    {
        check_printf(t, "%s", operators[check_random(r, BUSTER_CHECK_COUNT(operators))]);
    }
    else if (pick < 12u)
    {
        static const char* const numbers[] = { "0", "17", "1'000", "0xa'bUL", "1.5", "1'0.2'5e1'0", "12_km", "0b1'0", "1e5", ".5f", "100ms", "07'7" };
        check_printf(t, "%s", numbers[check_random(r, BUSTER_CHECK_COUNT(numbers))]);
    }
    else if (pick < 14u)
    {
        static const char* const prefixes[] = { "", "", "", "L", "u8", "u", "U" };
        check_printf(t, "%s\"", prefixes[check_random(r, BUSTER_CHECK_COUNT(prefixes))]);
        for (uint32_t n = check_random(r, 5u); n != 0u; n -= 1u)
        {
            const char* const piece = inside[check_random(r, BUSTER_CHECK_COUNT(inside))];
            for (const char* p = piece; *p != '\0'; p += 1)
            {
                check_printf(t, *p == '"' ? "\\%c" : "%c", *p);
            }
        }
        check_printf(t, "\"%s", check_random(r, 4u) == 0u ? "_s" : "");
    }
    else if (pick < 15u)
    {
        static const char* const characters[] = { "'a'", "'\\''", "'\"'", "'\\\\'", "L'x'", "'/'", "'#'", "'a'_c", "u8'b'", "'\\n'" };
        check_printf(t, "%s", characters[check_random(r, BUSTER_CHECK_COUNT(characters))]);
    }
    else if (pick < 17u)
    {
        static const char* const prefixes[] = { "R", "R", "LR", "u8R", "uR", "UR" };
        static const char* const marks[] = { "", "", "x", "=-", "abc" };
        const char* const mark = marks[check_random(r, BUSTER_CHECK_COUNT(marks))];
        check_printf(t, "%s\"%s(", prefixes[check_random(r, BUSTER_CHECK_COUNT(prefixes))], mark);
        for (uint32_t n = check_random(r, 6u); n != 0u; n -= 1u)
        {
            const char* const piece = inside[check_random(r, BUSTER_CHECK_COUNT(inside))];
            check_printf(t, "%s", mark[0] == '\0' && strstr(piece, "\"") != NULL ? "\\" : piece); // no early end
            if (check_random(r, 5u) == 0u)
            {
                check_printf(t, "%s", spot != CHECK_SPOT_LINE ? " " : "\n");
            }
        }
        check_printf(t, "z)%s\"", mark);
    }
    else if (pick < 18u && spot == CHECK_SPOT_LINE)
    {
        check_printf(t, "/* %s %s */", check_random(r, 2u) == 0u ? "don't \"" : "R\"(", check_random(r, 2u) == 0u ? "2's" : "//");
    }
    else
    {
        check_random_call(r, t, spot, raw);
    }
}

// Writes a macro call, broken into lines here and there in a unit without splices (`raw`), where it is in no directive. F0
// and L1 have one parameter, F1 any number, F2 and L2 one or more. The bodies of L1 and L2 have line numbers in them.
static void check_random_call(CheckRandom* r, CheckText* t, CheckSpot spot, bool raw)
{
    static const char* const names[] = { "F0", "F1", "F2", "L1", "L2" };
    const uint32_t name = check_random(r, raw ? 5u : 3u);
    const CheckSpot inside = spot == CHECK_SPOT_DIRECTIVE ? spot : CHECK_SPOT_ARGUMENT;
    const bool breaks = raw && spot != CHECK_SPOT_DIRECTIVE && check_random(r, 3u) != 0u;
    check_printf(t, "%s(", names[name]);
    for (uint32_t n = 1u + (name == 0u || name == 3u ? 0u : check_random(r, 2u)); n != 0u; n -= 1u)
    {
        check_printf(t, "%s", breaks && check_random(r, 3u) == 0u ? "\n" : "");
        CheckText argument = { 0 };
        const uint32_t kind = check_random(r, 8u);
        if (kind == 0u)
        {
            check_random_call(r, &argument, inside, raw);
        }
        else if (kind < 5u)
        {
            static const char* const words[] = { "a", "M0", "x1", "F0", "L0", "__LINE__", "L0 +", "__LINE__ M1" };
            check_printf(&argument, "%s", words[check_random(r, raw ? 8u : 4u)]);
        }
        else
        {
            check_random_token(r, &argument, inside, raw);
        }
        const bool plain = kind == 0u || (memchr(argument.bytes, ',', argument.count) == NULL && memchr(argument.bytes, '(', argument.count) == NULL);
        check_printf(t, "%s", plain ? argument.bytes : "b");
        check_printf(t, "%s", breaks && check_random(r, 3u) == 0u ? "\n" : "");
        check_printf(t, "%s", n > 1u ? ", " : "");
        free(argument.bytes);
    }
    check_printf(t, ")");
}

// Writes what a macro of a family (check_random_family) has in its body or gets as an argument, or both: a pasted name, a call of
// one of the family's `calls` first macros G, or a call or a name that a later one may call. s and x are parameters.
static void check_random_item(CheckRandom* r, CheckText* t, uint32_t family, uint32_t calls, bool body, uint32_t depth)
{
    static const char* const plain[] = { "", "5", "a", "( 3 , 4 )", "- 1", "x1 y1" };
    const char* const end = body ? "s" : &"a\0b\0c\0d"[2u * check_random(r, 4u)];
    const char* const paste = body ? " ## " : "";
    const uint32_t kind = check_random(r, depth < 3u ? 16u : 8u);
    if (kind < 3u)
    {
        check_printf(t, "%s", body ? "x" : plain[check_random(r, BUSTER_CHECK_COUNT(plain))]);
    }
    else if (kind < 5u)
    {
        check_printf(t, "T%u_%s%s", family, paste, end);
    }
    else if (kind < 6u)
    {
        check_printf(t, "%s", plain[check_random(r, BUSTER_CHECK_COUNT(plain))]);
    }
    else if (kind < 7u)
    {
        check_printf(t, "%s", body ? "# x" : "\"s\"");
    }
    else if (kind < 8u)
    {
        check_printf(t, "%s%u", check_random(r, 2u) == 0u ? "P" : "A", family);
    }
    else if (kind < 10u && body)
    {
        // Pastes in pastes, whose results are always valid: a V is a name or nothing.
        static const char* const chains[] = { "J%u(V%u_ ## s, _1)", "J%u(W, V%u_ ## s)", "J%u(W, J%u(V0, _ ## s))", "E%u(, s)" };
        const uint32_t chain = check_random(r, BUSTER_CHECK_COUNT(chains));
        check_printf(t, chains[chain], family, family);
    }
    else
    {
        // P(p, ...) is `p`, Q(p, ...) its other arguments, and A stands for Q. C(p) leaves R, which takes two. G takes a suffix first.
        const uint32_t callee = check_random(r, 3u + calls);
        if (callee < 3u)
        {
            check_printf(t, "%c%u(", "PQA"[callee], family);
        }
        else
        {
            check_printf(t, "G%u_%u(%s, ", family, callee - 3u, end);
        }
        for (uint32_t n = check_random(r, 2u); n < 2u; n += 1u)
        {
            check_random_item(r, t, family, calls, body, depth + 1u);
            if (check_random(r, 4u) == 0u)
            {
                // A call leaves a macro's name, and the parenthesis for it may come from the next macro.
                check_printf(t, " C%u(1) T%u_%c", family, family, "abcd"[check_random(r, 4u)]);
            }
            check_printf(t, "%s", n == 0u ? ", " : "");
        }
        check_printf(t, ")");
    }
}

// Writes a family of macros that hand each other pasted names and calls, some uses, and definitions between them. What a plan
// of the engine writes out has to be what clang gets by replacing step by step (#6207). Every macro here takes any number of
// arguments, so that a comma in a replacement is no error. No parenthesis lacks its partner (#6634) and no macro reaches itself
// (#6635): there the engine is known to differ.
static void check_random_family(CheckRandom* r, CheckText* t, uint32_t family)
{
    static const char* const targets[] = { ",", "( 1 , 2 )", "", "7", "1 , 2", "P%u", "Q%u", "A%u", "x1 y1", "P%u ( 8 , 9 )" };
    static const char* const names[] = { "a", "b", "V%u_c", "" };
    check_printf(t, "#define P%u(p, ...) p\n#define Q%u(p, ...) < __VA_ARGS__ >\n#define A%u Q%u\n", family, family, family, family);
    check_printf(t, "#define R%u(p, q) [ q p ]\n#define C%u(p) R%u\n", family, family, family);
    check_printf(t, "#define JJ%u(a, b, ...) a ## b\n#define J%u(a, b, ...) JJ%u(a, b)\n", family, family, family);
    check_printf(t, "#define E%u(e, s) J%u(W, e V%u_ ## s)\n", family, family, family);
    const uint32_t macros = 1u + check_random(r, 3u);
    for (uint32_t i = 0u; i < macros; i += 1u)
    {
        check_printf(t, "#define G%u_%u(s, x, ...)", family, i);
        for (uint32_t n = 1u + check_random(r, 3u); n != 0u; n -= 1u)
        {
            check_printf(t, " ");
            check_random_item(r, t, family, i, true, 0u);
        }
        check_printf(t, "\n");
    }
    // Often the inner macros are used first, so that the outer ones' plans take over the plans that are there.
    const uint32_t first = check_random(r, 2u) == 0u ? macros : 0u;
    for (uint32_t i = 0u; i < first; i += 1u)
    {
        check_printf(t, "G%u_%u(%c, ", family, i, "abcd"[check_random(r, 4u)]);
        check_random_item(r, t, family, macros, false, 1u);
        check_printf(t, ") ;\n");
    }
    for (uint32_t line = 4u + check_random(r, 12u); line != 0u; line -= 1u)
    {
        const char suffix = "abcd"[check_random(r, 4u)];
        if (check_random(r, 2u) == 0u)
        {
            const bool name = check_random(r, 3u) == 0u;
            check_printf(t, "#undef %c%u_%c\n", name ? 'V' : 'T', family, suffix);
            if (check_random(r, 4u) != 0u)
            {
                check_printf(t, "#define %c%u_%c ", name ? 'V' : 'T', family, suffix);
                check_printf(t, name ? names[suffix == 'c' ? 0u : check_random(r, BUSTER_CHECK_COUNT(names))] : targets[check_random(r, BUSTER_CHECK_COUNT(targets))], family);
                check_printf(t, "\n");
            }
        }
        else
        {
            check_printf(t, "G%u_%u(%c, ", family, check_random(r, macros), suffix);
            check_random_item(r, t, family, macros, false, 1u);
            check_printf(t, ") ;\n");
        }
    }
}

static CheckResult check_random_unit(const CheckContext* context, uint32_t item, FILE* report)
{
    CheckRandom r = { .state = context->seed + (uint64_t)item * UINT64_C(0x9e3779b97f4a7c15) };
    (void)check_random(&r, 2u);
    CheckText plain = { 0 };
    // In a raw string splices would be its text. And clang starts a token at the splices that touch it, so that a __LINE__
    // behind one is on the line before, which the engine can't tell once it has moved the splices out of tokens.
    const bool splices = check_random(&r, 2u) == 0u;
    check_printf(&plain, "#define F0(x) x\n#define F1(...) #__VA_ARGS__\n#define F2(x, ...) x __VA_ARGS__\n");
    check_printf(&plain, "#define L0 __LINE__\n#define L1(x) x __LINE__\n#define L2(x, ...) L0 x __VA_ARGS__ L1(x)\n");
    for (uint32_t line = 5u + check_random(&r, 40u); line != 0u; line -= 1u)
    {
        const uint32_t kind = check_random(&r, 16u);
        const uint32_t tokens = 1u + check_random(&r, 8u);
        const bool directive = kind < 3u;
        const bool skipped = kind == 3u;
        if (directive)
        {
            check_printf(&plain, "#undef M%u\n#define M%u ", kind, kind);
        }
        else if (skipped)
        {
            check_printf(&plain, "#if 0\n");
        }
        for (uint32_t i = 0u; i < tokens; i += 1u)
        {
            CheckText token = { 0 };
            check_random_token(&r, &token, directive ? CHECK_SPOT_DIRECTIVE : CHECK_SPOT_LINE, !splices);
            check_put_token(&plain, token.bytes);
            check_printf(&plain, "%s", check_random(&r, 3u) == 0u ? "" : " ");
            free(token.bytes);
        }
        if (check_random(&r, 6u) == 0u)
        {
            check_printf(&plain, "// 2's R\"( don't \"%s", check_random(&r, 2u) == 0u ? "/*" : "");
        }
        check_printf(&plain, "\n");
        if (skipped)
        {
            check_printf(&plain, "#endif\n");
        }
        if (check_random(&r, 4u) == 0u)
        {
            check_printf(&plain, "__LINE__\n");
        }
    }
    for (uint32_t family = 0u; family < 6u; family += 1u)
    {
        check_random_family(&r, &plain, family);
    }
    // Splices, but none beside a digit separator (compiler/cxx/text.c), and none that a #define's body has inside an
    // operator, where the tape can't tell that its parts touch. C has two more places wrong: in front of a #define's
    // name (#5968), and between a comment's `*` and `/` (#5969). __LINE__ has none, since both compilers may take
    // either of its lines.
    CheckText text = { 0 };
    uint32_t head = 0u; // of a directive: until the blank behind its first argument
    bool directive = false;
    for (size_t i = 0u; i < plain.count; i += 1u)
    {
        const char c = plain.bytes[i];
        const char before = i != 0u ? plain.bytes[i - 1u] : '\n';
        directive = before == '\n' ? c == '#' : directive;
        const bool operator = directive && strchr(".:<>=-*", before) != NULL && strchr(".:<>=-*", c) != NULL;
        const bool separator = before == '\'' || c == '\'';
        head = before == '\n' ? (c == '#' ? 2u : 0u) : (before == ' ' && head != 0u ? head - 1u : head);
        if (splices && !operator && !separator && head == 0u && !(before == '*' && c == '/') && !(before == '_' || c == '_') && check_random(&r, 24u) == 0u)
        {
            check_put(&text, "\\\n", 2u);
        }
        check_put(&text, &c, 1u);
    }
    static const uint32_t dialects[] = { CXX_DIALECT_GNU17, CXX_DIALECT_GNU20, CXX_DIALECT_GNU23 };
    char name[64];
    (void)snprintf(name, sizeof(name), "random-%u", item);
    const CheckResult result = check_generated(context, name, &text, dialects[item % BUSTER_CHECK_COUNT(dialects)], report);
    free(plain.bytes);
    free(text.bytes);
    return result;
}

// ---------------------------------------------------------------------------
// --facts
// ---------------------------------------------------------------------------

// The words of compiler/cxx/words.h that clang takes for keywords in the dialect must be the ones that the table says.
static uint32_t check_words(const CheckContext* context, uint32_t dialect, FILE* report)
{
    CheckText text = { 0 };
    for (uint32_t i = 0u; i < BUSTER_CXX_WORD_COUNT; i += 1u)
    {
        check_printf(&text, "%s\n", cxx_words[i].text);
    }
    char path[1024];
    (void)snprintf(path, sizeof(path), "%s/words-%s.cpp", context->directory, check_dialects[dialect]);
    check_write_file(path, &text);
    char standard[32];
    (void)snprintf(standard, sizeof(standard), "-std=%s", check_dialects[dialect]);
    const char* const args[] = { context->clang, "--driver-mode=g++", BUSTER_CHECK_TARGET, standard, "-x", "c++", "-fsyntax-only", "-w", "-Xclang", "-dump-tokens", path, NULL };
    CheckText tokens = { 0 };
    (void)check_run(args, &tokens, true);
    uint32_t wrong = 0u;
    const char* line = tokens.bytes;
    for (uint32_t i = 0u; i < BUSTER_CXX_WORD_COUNT; i += 1u)
    {
        char quoted[128];
        (void)snprintf(quoted, sizeof(quoted), "'%s'", cxx_words[i].text);
        const char* const end = strchr(line, '\n');
        const bool there = end != NULL && memmem(line, (size_t)(end - line), quoted, strlen(quoted)) != NULL;
        const bool keyword = there && strncmp(line, "identifier ", 11u) != 0;
        const bool expected = ((cxx_words[i].dialects >> dialect) & 1u) != 0u;
        if (!there || keyword != expected)
        {
            fprintf(report, "%s: %s is %s for clang\n", check_dialects[dialect], cxx_words[i].text, !there ? "missing" : (keyword ? "a keyword" : "no keyword"));
            wrong += 1u;
        }
        line = end != NULL ? end + 1 : line;
    }
    (void)unlink(path);
    free(text.bytes);
    free(tokens.bytes);
    return wrong;
}

// The name in a line "#define NAME..." and its length.
static const char* check_define_name(const char* line, size_t* out_length)
{
    const char* const name = line + 8;
    *out_length = check_word_length(name);
    return name;
}

// A unit that uses every macro that clang predefines in the dialect and every one of the table, and asks every query of
// the table for its answer.
static CheckResult check_fact(const CheckContext* context, uint32_t dialect, FILE* report)
{
    CheckText text = { 0 };
    char standard[32];
    (void)snprintf(standard, sizeof(standard), "-std=%s", check_dialects[dialect]);
    const char* const args[] = { context->clang, "--driver-mode=g++", BUSTER_CHECK_TARGET, standard, "-x", "c++", "-dM", "-E", "/dev/null", NULL };
    CheckText macros = { 0 };
    bool ok = check_run(args, &macros, false) == 0;
    check_put(&macros, cxx_predefines, sizeof(cxx_predefines) - 1u);
    for (uint32_t i = 0u; i < BUSTER_CHECK_COUNT(cxx_dialect_predefines); i += 1u)
    {
        check_put(&macros, cxx_dialect_predefines[i].line, strlen(cxx_dialect_predefines[i].line));
    }
    uint32_t names = 0u;
    for (const char* line = macros.bytes; line != NULL && *line != '\0';)
    {
        size_t n = 0u;
        const char* const name = check_define_name(line, &n);
        {
            check_printf(&text, "#ifdef %.*s\n\"%.*s\" %.*s %.*s(x)\n#else\n\"%.*s\" is not defined\n#endif\n", (int)n, name, (int)n, name, (int)n, name, (int)n, name, (int)n, name);
            names += 1u;
        }
        const char* const end = strchr(line, '\n');
        line = end != NULL ? end + 1 : NULL;
    }
    // Which macros that clang makes up on use are defined, and what those give that are the same on every day.
    static const char* const made_up[] = {
        "__LINE__", "__FILE__", "__DATE__", "__TIME__", "__TIMESTAMP__", "__COUNTER__", "__BASE_FILE__", "__FILE_NAME__", "__INCLUDE_LEVEL__", "__FLT_EVAL_METHOD__", "__has_feature", "__has_extension", "__has_builtin",
        "__has_constexpr_builtin", "__has_attribute", "__has_c_attribute", "__has_cpp_attribute", "__has_declspec_attribute", "__has_warning", "__has_include", "__has_include_next", "__has_embed", "__is_identifier",
        "__is_target_arch", "__is_target_vendor", "__is_target_os", "__is_target_environment", "__is_target_variant_os", "__is_target_variant_environment", "__building_module", "__pragma", "__identifier", "defined",
    };
    for (uint32_t i = 0u; i < BUSTER_CHECK_COUNT(made_up); i += 1u)
    {
        check_printf(&text, "#ifdef %s\n\"%s\"\n#endif\n", made_up[i], made_up[i]);
    }
    check_printf(&text, "__INCLUDE_LEVEL__ __FILE_NAME__ __FLT_EVAL_METHOD__ __TIMESTAMP__ __BASE_FILE__\n");
    for (uint32_t i = 0u; i < BUSTER_CXX_WORD_COUNT; i += 1u)
    {
        check_printf(&text, "#if __is_identifier(%s)\n%u\n#endif\n", cxx_words[i].text, i);
    }
    for (uint32_t i = 0u; i < BUSTER_CHECK_COUNT(cxx_answers); i += 1u)
    {
        static const char letters[] = "abcefwxtvon";
        static const char* const queries[] = { "__has_attribute", "__has_builtin", "__has_cpp_attribute", "__has_extension", "__has_feature", "__has_warning", "__has_constexpr_builtin", "__is_target_arch", "__is_target_vendor", "__is_target_os", "__is_target_environment" };
        const char letter = cxx_answers[i].query[0];
        const char* const query = queries[strchr(letters, letter) - letters];
        const char* const mark = letter == 'w' ? "\"" : "";
        check_printf(&text, "#if %s(%s%s%s) == %u\n%u yes\n#elif %s(%s%s%s)\n%u other\n#else\n%u no\n#endif\n", query, mark, cxx_answers[i].query + 1, mark, cxx_answers[i].value, i, query, mark, cxx_answers[i].query + 1, mark, i, i);
    }
    ok = ok && names > 400u;
    const CheckResult result = check_accepted(check_generated(context, "facts", &text, dialect, report), "facts", report);
    const uint32_t wrong = check_words(context, dialect, report);
    free(text.bytes);
    free(macros.bytes);
    return ok && wrong == 0u ? result : CHECK_DIFFERENT;
}

// ---------------------------------------------------------------------------
// --self-test and main
// ---------------------------------------------------------------------------

static bool check_expect(bool condition, const char* what)
{
    if (!condition)
    {
        fprintf(stderr, "wf_cxx_check: self-test: %s\n", what);
    }
    return condition;
}

static bool check_compares(const char* ours, const char* theirs)
{
    CheckText a = { 0 };
    CheckText b = { 0 };
    check_put(&a, ours, strlen(ours));
    check_put(&b, theirs, strlen(theirs));
    char* text = NULL;
    size_t size = 0u;
    FILE* const report = open_memstream(&text, &size);
    uint32_t count = 0u;
    const bool same = check_compare("self-test", &a, &b, report, &count);
    (void)fclose(report);
    const bool reported = size != 0u;
    free(text);
    free(a.bytes);
    free(b.bytes);
    return same && !reported;
}

static bool check_lexes(const char* text, uint32_t dialect, const char* expected)
{
    CheckText in = { 0 };
    CheckText out = { 0 };
    check_put(&in, text, strlen(text));
    const bool ok = check_lex(&in, dialect, &out);
    CheckText want = { 0 };
    check_put(&want, expected, strlen(expected));
    char* sink = NULL;
    size_t size = 0u;
    FILE* const report = open_memstream(&sink, &size);
    uint32_t count = 0u;
    const bool same = ok && check_compare("self-test", &want, &out, report, &count);
    (void)fclose(report);
    if (!same)
    {
        fprintf(stderr, "%s", sink);
    }
    free(sink);
    free(in.bytes);
    free(out.bytes);
    free(want.bytes);
    return same;
}

static bool check_references(void)
{
    static const struct
    {
        const char* text; // NULL: there is no file
        bool whole;
    } cases[] = { { NULL, false }, { "", false }, { "0 class d A\n9 class d", false }, { "0 class d A\n", true } };
    char directory[] = "/tmp/wf_cxx_check.XXXXXX";
    bool ok = mkdtemp(directory) != NULL;
    char path[64];
    (void)snprintf(path, sizeof(path), "%s/decls-a.decls", directory);
    for (uint32_t i = 0u; i < BUSTER_CHECK_COUNT(cases) && ok; i += 1u)
    {
        if (cases[i].text != NULL)
        {
            CheckText text = { 0 };
            check_put(&text, cases[i].text, strlen(cases[i].text));
            check_write_file(path, &text);
            free(text.bytes);
        }
        CheckText read = { 0 };
        ok = check_read_reference(path, &read) == cases[i].whole;
        free(read.bytes);
    }
    (void)unlink(path);
    (void)rmdir(directory);
    return ok;
}

// The C++ library's directories in trees made for the test (cxx_library_find, #6428), each by its files under /usr/include and with the
// directories that must be found under it, or NULL for none.
#define BUSTER_CHECK_LAYOUT_FILES 4u

typedef struct CheckLayout CheckLayout;
struct CheckLayout
{
    const char* what;
    const char* files[BUSTER_CHECK_LAYOUT_FILES];
    const char* library;
    const char* target;
};

static const CheckLayout check_layouts[] = {
    { "Debian's layout", { "c++/13/vector", "x86_64-linux-gnu/c++/13/bits/c++config.h" }, "c++/13", "x86_64-linux-gnu/c++/13" },
    { "Arch's layout", { "c++/16/vector", "c++/16/x86_64-pc-linux-gnu/bits/c++config.h" }, "c++/16", "c++/16/x86_64-pc-linux-gnu" },
    { "a version of one digit", { "c++/9/vector", "x86_64-linux-gnu/c++/9/bits/c++config.h" }, "c++/9", "x86_64-linux-gnu/c++/9" },
    { "a newer version in Arch's layout", { "c++/14/vector", "x86_64-linux-gnu/c++/14/bits/c++config.h", "c++/15/vector", "c++/15/x86_64-pc-linux-gnu/bits/c++config.h" }, "c++/15", "c++/15/x86_64-pc-linux-gnu" },
    { "a newer version in Debian's layout", { "c++/9/vector", "c++/9/x86_64-pc-linux-gnu/bits/c++config.h", "c++/14/vector", "x86_64-linux-gnu/c++/14/bits/c++config.h" }, "c++/14", "x86_64-linux-gnu/c++/14" },
    { "one version in both layouts", { "c++/15/vector", "x86_64-linux-gnu/c++/15/bits/c++config.h", "c++/15/x86_64-pc-linux-gnu/bits/c++config.h" }, "c++/15", "x86_64-linux-gnu/c++/15" },
    { "a newer version without its target's directory", { "c++/13/vector", "x86_64-linux-gnu/c++/13/bits/c++config.h", "c++/16/vector" }, "c++/13", "x86_64-linux-gnu/c++/13" },
    { "a newer version whose target's directory has no c++config.h", { "c++/13/vector", "x86_64-linux-gnu/c++/13/bits/c++config.h", "c++/16/vector", "x86_64-linux-gnu/c++/16/bits/other.h" }, "c++/13", "x86_64-linux-gnu/c++/13" },
    { "a newer version without the library's headers", { "c++/13/vector", "x86_64-linux-gnu/c++/13/bits/c++config.h", "x86_64-linux-gnu/c++/16/bits/c++config.h", "c++/16/backward/hash_map" }, "c++/13", "x86_64-linux-gnu/c++/13" },
    { "no C++ library", { "stdio.h" }, NULL, NULL },
};

// Makes the file NAME under ROOT with its directories, or removes it and those that it leaves empty.
static bool check_layout_file(const char* root, const char* name, bool make)
{
    char path[512];
    const size_t top = strlen(root);
    bool ok = snprintf(path, sizeof(path), "%s/usr/include/%s", root, name) < (int)sizeof(path);
    if (ok && make)
    {
        for (char* slash = strchr(path + top + 1u, '/'); slash != NULL && ok; slash = strchr(slash + 1, '/'))
        {
            *slash = '\0';
            ok = mkdir(path, 0755) == 0 || errno == EEXIST;
            *slash = '/';
        }
        const int fd = ok ? open(path, O_WRONLY | O_CREAT, 0644) : -1;
        ok = fd >= 0 && close(fd) == 0;
    }
    else if (ok)
    {
        (void)unlink(path);
        for (char* slash = strrchr(path, '/'); slash > path + top; slash = strrchr(path, '/'))
        {
            *slash = '\0';
            (void)rmdir(path); // it stays while another file is in it
        }
    }
    return ok;
}

static bool check_library_layouts(void)
{
    char root[] = "/tmp/wf_cxx_layout.XXXXXX";
    bool ok = check_expect(mkdtemp(root) != NULL, "a directory for the library's layouts");
    const bool made = ok;
    for (size_t i = 0u; made && i < sizeof(check_layouts) / sizeof(check_layouts[0]); i += 1u)
    {
        const CheckLayout* const layout = &check_layouts[i];
        CxxLibraryDirs found = { 0 };
        bool written = true;
        for (uint32_t f = 0u; f < BUSTER_CHECK_LAYOUT_FILES && layout->files[f] != NULL; f += 1u)
        {
            written = check_layout_file(root, layout->files[f], true) && written;
        }
        bool same = cxx_library_find(root, &found) == (layout->library != NULL);
        if (same && layout->library != NULL)
        {
            char want[3][512];
            (void)snprintf(want[0], sizeof(want[0]), "%s/usr/include/%s", root, layout->library);
            (void)snprintf(want[1], sizeof(want[1]), "%s/usr/include/%s", root, layout->target);
            (void)snprintf(want[2], sizeof(want[2]), "%s/usr/include/%s/backward", root, layout->library);
            same = strcmp(found.text[0], want[0]) == 0 && strcmp(found.text[1], want[1]) == 0 && strcmp(found.text[2], want[2]) == 0;
        }
        for (uint32_t f = 0u; f < BUSTER_CHECK_LAYOUT_FILES && layout->files[f] != NULL; f += 1u)
        {
            (void)check_layout_file(root, layout->files[f], false);
        }
        ok = check_expect(written && same, layout->what) && ok;
    }
    if (made)
    {
        ok = check_expect(rmdir(root) == 0, "the layouts' files must be gone") && ok;
    }
    return ok;
}

// What one driver makes of a fixture: its output, its messages without the name that it calls itself, and its exit status. False if it
// didn't run to its end or said nothing: two of those would be equal, and show nothing.
static bool check_said(const char* directory, const CheckFixture* fixture, const char* cxx, const char* mode, CheckText* said)
{
    char standard[32];
    char first[1100];
    char second[1100];
    (void)snprintf(standard, sizeof(standard), "-std=%s", check_dialects[fixture->dialect]);
    (void)snprintf(first, sizeof(first), "-I%s/include-first", directory);
    (void)snprintf(second, sizeof(second), "-I%s/include-second", directory);
    const char* const args[] = { cxx, standard, first, second, mode, fixture->path, NULL };
    CheckText messages = { 0 };
    const int status = check_run(args, said, false);
    const int again = check_run(args, &messages, true);
    const char* rest = messages.count != 0u ? messages.bytes : "";
    for (const char* at = strstr(rest, "buster-wf-"); at != NULL; at = strstr(rest, "buster-wf-"))
    {
        check_put(said, rest, (size_t)(at - rest));
        check_put(said, "buster-", 7u);
        rest = at + 10;
    }
    check_put(said, rest, strlen(rest));
    const bool ran = (status == 0 || status == 1) && again == status && said->count != 0u;
    check_printf(said, "exit %d\n", status);
    free(messages.bytes);
    return ran;
}

// A driver that doesn't start, that is ended by a signal or that says nothing has shown nothing, whatever another one does.
static bool check_said_counts(void)
{
    static const struct
    {
        const char* script;
        bool counts;
        const char* what;
    } drivers[] = {
        { "#!/bin/sh\necho token\n", true, "a driver's output must count" },
        { "#!/bin/sh\necho error >&2\nexit 1\n", true, "a driver's refusal must count" },
        { "#!/bin/sh\nexit 0\n", false, "a driver that says nothing mustn't count" },
        { "#!/bin/sh\necho token\nkill -SEGV $$\n", false, "a driver that crashes mustn't count" },
        { "#!/nowhere/sh\n", false, "a driver that doesn't start mustn't count" },
    };
    char root[] = "/tmp/wf_cxx_check.XXXXXX";
    bool ok = check_expect(mkdtemp(root) != NULL, "a directory for the drivers");
    char path[64];
    (void)snprintf(path, sizeof(path), "%s/driver", root);
    CheckFixture fixture = { .dialect = CXX_DIALECT_17 };
    (void)snprintf(fixture.path, sizeof(fixture.path), "%s", path);
    for (uint32_t i = 0u; i < BUSTER_CHECK_COUNT(drivers) && ok; i += 1u)
    {
        FILE* const file = fopen(path, "w");
        const bool written = file != NULL && fputs(drivers[i].script, file) >= 0;
        ok = check_expect(file != NULL && fclose(file) == 0 && written && chmod(path, 0700) == 0, "a driver must be written");
        CheckText said = { 0 };
        ok = ok && check_expect(check_said(root, &fixture, path, "--tokens", &said) == drivers[i].counts, drivers[i].what);
        free(said.bytes);
        (void)unlink(path);
    }
    (void)rmdir(root);
    return ok;
}

static int check_self_test(void)
{
    bool ok = true;
    ok = check_expect(check_compares("name a\nint 1 int\n", "name a\nint 1 int\n"), "equal tokens must be equal") && ok;
    ok = check_expect(!check_compares("name a\n", "name a\nname b\n"), "a missing token must be found") && ok;
    ok = check_expect(!check_compares("name a\nname b\n", "name a\n"), "a token too many must be found") && ok;
    ok = check_expect(!check_compares("name a\n", "word a\n"), "a keyword that is a name must be found") && ok;
    ok = check_expect(!check_compares("int 1 int\n", "int 1 long\n"), "another type must be found") && ok;
    ok = check_expect(!check_compares("char 97\n", "int 97 int\n"), "a character that is an integer must be found") && ok;
    ok = check_expect(check_compares("punct ( 1\npunct ) 0\n", "punct ( 0000000001\npunct ) 0000000000\n"), "equal partners must be equal") && ok;
    ok = check_expect(!check_compares("punct ( 2\npunct ) 0\n", "punct ( 0000000001\npunct ) 0000000000\n"), "a wrong partner must be found") && ok;
    ok = check_expect(check_compares("pragma 7\nname a\n", "name a\n"), "a pragma must be passed over") && ok;
    ok = check_expect(check_lexes("a<::b>x<:1:>", CXX_DIALECT_17, "name a\npunct <\npunct ::\nname b\npunct >\nname x\npunct [ 8\nint 1 int\npunct ] 6\n"), "the lexer must know <::") && ok;
    ok = check_expect(check_lexes("1'000 0xffffffff 2147483648 1.5f 12_km 'a' '\\n' 'ab' u8'x'", CXX_DIALECT_17, "int 1000 int\nint 4294967295 unsigned int\nint 2147483648 long\nfloat 3fc00000 float\nnumber 12_km\nchar 97\nchar 10\nchars 'ab'\nchars u8'x'\n"), "the lexer must read constants") && ok;
    ok = check_expect(check_lexes("0x1.p0 0x1.", CXX_DIALECT_17, "float 3ff0000000000000 double\nnumber 0x1.\n"), "a hexadecimal number must have its exponent") && ok;
    ok = check_expect(check_lexes("R\"x(a)\"\n)x\"_s \"b\"sv \"c\"z", CXX_DIALECT_17, "string R\"x(a)\"\\x0a)x\"_s\nstring \"b\"sv\nstring \"c\"\nname z\n"), "the lexer must read strings") && ok;
    ok = check_expect(check_lexes("a<=>b->*c.*d", CXX_DIALECT_17, "name a\npunct <=\npunct >\nname b\npunct ->*\nname c\npunct .*\nname d\n"), "C++17 has no <=>") && ok;
    ok = check_expect(check_lexes("a<=>b concept not", CXX_DIALECT_20, "name a\npunct <=>\nname b\nword concept\npunct !\n"), "C++20 has <=>") && ok;
    ok = check_expect(!check_compares("int 7 int\n", "int 9 int\n"), "another number must be found, a line's or not") && ok;
    ok = check_expect(!check_compares("name a_545\n", "name a_548\n"), "another name must be found, with a line's number in it or not") && ok;
    ok = check_expect(check_references(), "a reference that is missing, empty or cut short must be found") && ok;
    CheckText dump = { 0 };
    CheckText plain = { 0 };
    const char* const dumped = "identifier       'a'      Loc=<a:1:1> [UnClean='\\\na']\nstring_literal   'R\\\"(' [\\n)\\\"'     Loc=<a:2:5>\neof              ''                              Loc=<a:5:11>   \n";
    check_put(&dump, dumped, strlen(dumped));
    ok = check_expect(check_undump(&dump, &plain) && strcmp(plain.bytes, "a\nR\"(' [\n)\"\n\n") == 0, "a dump must be read") && ok;
    free(dump.bytes);
    free(plain.bytes);
    CheckText open = { 0 };
    CheckText out = { 0 };
    check_put(&open, "({)}", 4u);
    ok = check_expect(!check_lex(&open, CXX_DIALECT_17, &out), "crossed brackets must be found") && ok;
    free(open.bytes);
    free(out.bytes);
    ok = check_library_layouts() && ok;
    ok = check_said_counts() && ok;
    printf("cxx check: self-test %s\n", ok ? "passed" : "FAILED");
    return ok ? 0 : 1;
}

// Two revisions' drivers, in the directory where same-code has built them, on every fixture: whether they print the same tokens and
// the same declarations, refuse the same ones and say the same about it. Its lines of evidence are for
// src/buster/tools/ci/receipt.c.
static int check_revisions(CheckContext* context, const char* built)
{
    char paths[2][1100];
    char command[4096];
    const char* const sides[2] = { "base", "head" };
    for (uint32_t side = 0u; side < 2u; side += 1u)
    {
        (void)snprintf(paths[side], sizeof(paths[side]), "%s/%s.out/buster-cxx", built, sides[side]);
        if (access(paths[side], X_OK) != 0)
        {
            (void)snprintf(paths[side], sizeof(paths[side]), "%s/%s.out/buster-cxx", built, sides[side]);
        }
    }
    const uint32_t count = check_read_fixtures(context);
    uint32_t files = 0u;
    uint32_t different = 0u;
    for (uint32_t from = 0u, end = 0u; from < count; from = end)
    {
        while (end < count && strcmp(check_fixture_list[end].path, check_fixture_list[from].path) == 0)
        {
            end += 1u;
        }
        const char* const name = strrchr(check_fixture_list[from].path, '/') + 1;
        files += 1u;
        for (uint32_t mode = 0u; mode < 2u; mode += 1u)
        {
            bool same = true;
            for (uint32_t i = from; i < end; i += 1u)
            {
                CheckText said[2] = { { 0 }, { 0 } };
                const bool base = check_said(context->directory, &check_fixture_list[i], paths[0], mode == 0u ? "--tokens" : "--declarations", &said[0]);
                const bool head = check_said(context->directory, &check_fixture_list[i], paths[1], mode == 0u ? "--tokens" : "--declarations", &said[1]);
                const bool equal = base && head && said[0].count == said[1].count && memcmp(said[0].bytes, said[1].bytes, said[0].count) == 0;
                if (!equal)
                {
                    printf("%s in %s: the two drivers' %s differ\n", name, check_dialects[check_fixture_list[i].dialect], mode == 0u ? "tokens" : "declarations");
                }
                same = same && equal;
                free(said[0].bytes);
                free(said[1].bytes);
            }
            printf("evidence result cxx %.*s %s %s\n", (int)(strlen(name) - 4u), name, mode == 0u ? "tokens" : "declarations", same ? "same" : "different");
            different += same ? 0u : 1u;
        }
    }
    printf("cxx same: %u fixtures in %u dialects of theirs, %u outputs differ\n", files, count, different);
    fflush(stdout);
    (void)snprintf(command, sizeof(command), "cd '%s' && for a in base head; do echo \"evidence $a $(cat $a.out/revision)\"; for p in buster-cxx buster-cxx; do [ ! -e $a.out/$p ] || "
                                             "echo \"evidence program $a $p $(sha256sum < $a.out/$p | cut -c1-16)\"; done; done && echo evidence end", built);
    return system(command) == 0 && files != 0u && different == 0u ? 0 : 1;
}

int main(int argc, char** argv)
{
    int result = 2;
    const char* const mode = argc > 1 ? argv[1] : "";
    CheckContext context = { .cxx = argc > 2 ? argv[2] : NULL, .clang = argc > 3 ? argv[3] : NULL };
    char directory[] = "/tmp/wf_cxx_check.XXXXXX";
    if (strcmp(mode, "--self-test") == 0 && argc == 2)
    {
        result = check_self_test();
    }
    else if (strcmp(mode, "--unit") == 0 && argc > 4)
    {
        CheckArgs flags = { 0 };
        uint32_t dialect = CXX_DIALECT_GNU17;
        for (int i = 4; i + 1 < argc; i += 1)
        {
            bool named = false;
            for (uint32_t d = 0u; d < CXX_DIALECT_COUNT && strncmp(argv[i], "-std=", 5u) == 0; d += 1u)
            {
                dialect = strcmp(argv[i] + 5, check_dialects[d]) == 0 ? d : dialect;
                named = true;
            }
            if (!named)
            {
                check_arg(&flags, argv[i]);
            }
        }
        uint32_t count = 0u;
        const CheckResult compared = check_unit(context.cxx, context.clang, argv[argc - 1], &flags, dialect, true, stdout, &count);
        printf("%s: %u tokens, %s\n", argv[argc - 1], count, compared == CHECK_EQUAL ? "equal" : (compared == CHECK_REFUSED ? "REFUSED by both" : "DIFFERENT"));
        result = compared == CHECK_EQUAL ? 0 : 1;
    }
    else if (strcmp(mode, "--fixtures") == 0 && argc == 5)
    {
        context.directory = argv[4];
        result = check_fixtures(&context);
    }
    else if (strcmp(mode, "--same") == 0 && argc == 4 && strchr(argv[2], '\'') == NULL)
    {
        context.directory = argv[3];
        result = check_revisions(&context, argv[2]);
    }
    else if ((strcmp(mode, "--places") == 0 || strcmp(mode, "--facts") == 0) && argc == 4 && mkdtemp(directory) != NULL)
    {
        context.directory = directory;
        if (strcmp(mode, "--places") == 0)
        {
            result = check_places(&context);
        }
        else
        {
            const uint32_t failed = check_all(&context, CXX_DIALECT_COUNT, check_fact).failed;
            printf("cxx facts: %u words, %u answers and the predefined macros in %u dialects, %u failed\n", BUSTER_CXX_WORD_COUNT, BUSTER_CHECK_COUNT(cxx_answers), CXX_DIALECT_COUNT, failed);
            result = failed == 0u ? 0 : 1;
        }
        (void)rmdir(directory); // stays with the units that differ
    }
    else if (strcmp(mode, "--generate") == 0 && argc == 6 && mkdtemp(directory) != NULL)
    {
        context.directory = directory;
        context.seed = strtoull(argv[4], NULL, 10);
        const uint32_t count = (uint32_t)strtoul(argv[5], NULL, 10);
        const CheckTotals totals = check_all(&context, count, check_random_unit);
        printf("cxx generated: %u units from seed %llu, %u of them refused by both, %u failed\n", count, (unsigned long long)context.seed, totals.refused, totals.failed);
        (void)rmdir(directory);
        result = totals.failed == 0u ? 0 : 1;
    }
    else
    {
        fprintf(stderr, "usage: wf_cxx_check --unit CXX CLANG [FLAG...] FILE | --fixtures CXX CLANG DIR | --places CXX CLANG | --generate CXX CLANG SEED COUNT | --facts CXX CLANG | --same BUILT DIR | --self-test\n");
    }
    return result;
}
