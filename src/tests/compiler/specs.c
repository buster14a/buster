// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Every set of up to five specifier keywords in every place that takes specifiers, against clang's frozen answers (#6202, T3).
// Part of tests/compiler/driver.c, for -O0, and of tests/compiler/opt/opt.c, for -O2: both include the engine, and compile each
// unit in this process, because there are 1.7 million cells. A set can hold a keyword more than once.
//   buster-wf --specs FILE [--jobs N]             judges the engine, as wf_opt_test does with the same arguments
//   buster-wf --specs-driver BUSTER_OPT FILE [--jobs N]   judges a driver, whether it takes a unit, in function bodies
//   buster-wf --specs-refresh CLANG FILE [--jobs N]     clang's answers again
//   buster-wf --specs-unit PLACE LETTERS          prints a cell's unit, its keywords in the order given
//
// An answer is `refused`, or the type that the place makes of the specifiers, as a pointer to it. FILE has a line for each
// place and type, PLACE, TYPE and the sets with that answer, between tabs. A set is a letter for each keyword (sp_keywords).
// Every set that no line names is refused there.
//
// Four answers aren't clang's:
// - A type specifier or a storage class that stands twice, as in `unsigned unsigned` or `static static`, breaks a constraint
//   (C17 6.7.2p2, 6.7.1p2). clang warns, gcc refuses it, and so does the engine. FILE has no such set.
// - The engine has no `_Complex` integers and no `_Complex __float128`, which are GNU C's: it refuses them by name.
// - A compound literal can be `_Atomic` (6.5.2.5p1), as wf_sema has it too. clang refuses it, gcc doesn't.
// - A function returns the unqualified type (6.7.6.3p5, DR 423). clang keeps the qualifiers.
// Qualifiers and function specifiers can be repeated.
//
// wf_opt_test has no B1, which reads function bodies for the optimizer with a reader of its own for declarations and type names. So
// --specs-driver starts buster-opt -O2 for each set of up to three keywords in the places that B1 reads. That a type is right there is
// for the value fixtures.
//
// Qualifiers can be repeated without changing the answer. So each set that has a `const` is also judged as a list of 6 to 20 tokens,
// longer than the runs of eight that the engine reads, with more `const`s and an attribute in any place.
//
// The engine gets a set that is refused in one order of its keywords, which depends on the set and the place, and one that is
// valid in every order. clang gets each valid set in two orders.
#include <limits.h>
#include <spawn.h>
#include <sys/wait.h>

typedef struct WfSpKeyword WfSpKeyword;
struct WfSpKeyword
{
    char letter;
    const char* text;
};

#define BUSTER_WF_SP_KEYWORDS 25u
#define BUSTER_WF_SP_CONST 13u
#define BUSTER_WF_SP_ATTRIBUTE BUSTER_WF_SP_KEYWORDS // no keyword, and in no set of the frozen answers
static const WfSpKeyword sp_keywords[BUSTER_WF_SP_KEYWORDS + 1u] = {
    { 'v', "void" }, { 'c', "char" }, { 's', "short" }, { 'i', "int" }, { 'l', "long" }, { 'f', "float" }, { 'd', "double" },
    { 'g', "signed" }, { 'u', "unsigned" }, { 'b', "_Bool" }, { 'x', "_Complex" }, { 'w', "__int128" }, { 'q', "__float128" },
    { 'K', "const" }, { 'V', "volatile" }, { 'R', "restrict" }, { 'A', "_Atomic" },
    { 'T', "typedef" }, { 'E', "extern" }, { 'S', "static" }, { 'O', "auto" }, { 'G', "register" }, { 'L', "_Thread_local" },
    { 'I', "inline" }, { 'N', "_Noreturn" }, { '_', "__attribute__((unused))" },
};

// A place: a cell's text, and a pointer to the type that it makes. `%` is the specifiers and `@` the cell's number.
typedef struct WfSpPlace WfSpPlace;
struct WfSpPlace
{
    const char* name;
    const char* open;    // up to where the check can stand
    const char* pointer; // an expression, whose type is the answer
    const char* close;
};

#define BUSTER_WF_SP_PLACES 13u
static const WfSpPlace sp_places[BUSTER_WF_SP_PLACES] = {
    { "file", "% x@;", "(__typeof__(x@) *)0", "" },
    { "function", "% x@(void);", "(__typeof__(x@) *)0", "" },
    { "block", "void f@(void) { % x@;", "(__typeof__(x@) *)0", " }" },
    { "statement", "void f@(void) { ; { % x@; }", "(int *)0", " }" },
    { "member", "struct s@ { % x; };", "(__typeof__(((struct s@ *)0)->x) *)0", "" },
    { "parameter", "void f@(% x) {", "(__typeof__(x) *)0", " }" },
    { "prototype", "void x@(int, %);", "(__typeof__(x@) *)0", "" },
    { "old-parameter", "void f@(x) % x; {", "(__typeof__(x) *)0", " }" },
    { "cast", "void f@(int n) {", "(__typeof__((%)n) *)0", " }" },
    { "sizeof", "", "(char (*)[sizeof(%)])0", "" },
    { "typeof", "", "(__typeof__(%) *)0", "" },
    { "literal", "void f@(void) {", "&(%){ 0 }", " }" },
    { "association", "", "(char (*)[_Generic(0, %: 2, default: 3)])0", "" },
};
#define BUSTER_WF_SP_FUNCTION 1u
#define BUSTER_WF_SP_TYPEOF 10u
#define BUSTER_WF_SP_LITERAL 11u

#define BUSTER_WF_SP_LENGTH 5u
#define BUSTER_WF_SP_LONG 20u // with the repeated qualifiers and the attribute
#define BUSTER_WF_SP_SETS 142505u // of 1 to 5 of 25 keywords
#define BUSTER_WF_SP_CELLS (BUSTER_WF_SP_SETS * BUSTER_WF_SP_PLACES)
#define BUSTER_WF_SP_TYPES 1024u
#define BUSTER_WF_SP_TYPE_BYTES 96u
#define BUSTER_WF_SP_JOBS 64u
#define BUSTER_WF_SP_REPORTS 40u
#define BUSTER_WF_SP_UNIT_BYTES (64u << 10)
#define BUSTER_WF_SP_BATCH 64u // valid cells in a unit

typedef struct WfSpSet WfSpSet;
struct WfSpSet
{
    uint8_t word[BUSTER_WF_SP_LONG]; // in the order of sp_keywords; BUSTER_WF_SP_LENGTH in a set of the answers
    uint8_t length;
};

static WfSpSet sp_sets[BUSTER_WF_SP_SETS];
static uint32_t sp_codes[BUSTER_WF_SP_SETS];    // ascending: a set as a number to the base 26
static uint16_t sp_answers[BUSTER_WF_SP_CELLS]; // an index of sp_types, by the set and then the place. 0 is a refusal.
static char sp_types[BUSTER_WF_SP_TYPES][BUSTER_WF_SP_TYPE_BYTES];
static uint32_t sp_type_count = 1u;

static uint32_t wf_sp_code(const WfSpSet* set)
{
    uint32_t code = 0u;
    for (uint32_t i = 0u; i < BUSTER_WF_SP_LENGTH; i += 1u)
    {
        code = 26u * code + (i < set->length ? set->word[i] + 1u : 0u);
    }
    return code;
}

// Every set in ascending order of its code: like a counter whose digits never fall from left to right.
static void wf_sp_make_sets(void)
{
    WfSpSet set = { .length = 1u };
    for (uint32_t n = 0u; n < BUSTER_WF_SP_SETS; n += 1u)
    {
        sp_sets[n] = set;
        sp_codes[n] = wf_sp_code(&set);
        if (set.length < BUSTER_WF_SP_LENGTH)
        {
            set.word[set.length] = set.word[set.length - 1u];
            set.length += 1u;
        }
        else
        {
            while (set.length > 1u && set.word[set.length - 1u] == BUSTER_WF_SP_KEYWORDS - 1u)
            {
                set.length -= 1u;
            }
            set.word[set.length - 1u] += 1u;
        }
    }
}

static uint32_t wf_sp_find(const WfSpSet* set)
{
    const uint32_t code = wf_sp_code(set);
    uint32_t from = 0u;
    uint32_t to = BUSTER_WF_SP_SETS;
    while (from < to)
    {
        const uint32_t middle = (from + to) / 2u;
        const bool below = sp_codes[middle] < code;
        from = below ? middle + 1u : from;
        to = below ? to : middle;
    }
    return from < BUSTER_WF_SP_SETS && sp_codes[from] == code ? from : UINT32_MAX;
}

// Whether a type specifier other than the second `long`, or a storage class, stands twice.
static bool wf_sp_doubled(const WfSpSet* set)
{
    bool doubled = false;
    for (uint32_t i = 1u; i < set->length; i += 1u)
    {
        const char letter = sp_keywords[set->word[i]].letter;
        const bool may = strchr("KVRAIN", letter) != NULL || (letter == 'l' && (i < 2u || set->word[i - 2u] != set->word[i]));
        doubled = doubled || (set->word[i] == set->word[i - 1u] && !may);
    }
    return doubled;
}

// Whether the engine refuses the type of a valid set by name: `_Complex` with anything but `float`, `double` and `long double`.
static bool wf_sp_unsupported(const WfSpSet* set)
{
    bool complex = false;
    bool real = false;
    bool longs = false;
    bool other = false;
    for (uint32_t i = 0u; i < set->length; i += 1u)
    {
        const char letter = sp_keywords[set->word[i]].letter;
        complex = complex || letter == 'x';
        real = real || letter == 'd';
        other = other || strchr("csigubwq", letter) != NULL;
        longs = longs || letter == 'l';
    }
    return complex && (other || (longs && !real));
}

// Reads n letters; the length is 0 if one is no keyword's, or if there are too many.
static WfSpSet wf_sp_letters(const char* text, size_t n)
{
    WfSpSet set = { 0 };
    bool ok = n >= 1u && n <= BUSTER_WF_SP_LENGTH;
    for (size_t i = 0u; i < n && ok; i += 1u)
    {
        uint32_t k = 0u;
        while (k < BUSTER_WF_SP_KEYWORDS && sp_keywords[k].letter != text[i])
        {
            k += 1u;
        }
        ok = k < BUSTER_WF_SP_KEYWORDS;
        set.word[i] = (uint8_t)k;
    }
    set.length = ok ? (uint8_t)n : 0u;
    return set;
}

static uint32_t wf_sp_type(const char* text, size_t n)
{
    uint32_t t = 1u;
    while (t < sp_type_count && (strlen(sp_types[t]) != n || memcmp(sp_types[t], text, n) != 0))
    {
        t += 1u;
    }
    if (t == sp_type_count && t < BUSTER_WF_SP_TYPES && n < BUSTER_WF_SP_TYPE_BYTES)
    {
        memcpy(sp_types[t], text, n);
        sp_type_count += 1u;
    }
    return t < sp_type_count ? t : 0u;
}

// The next order of a set's keywords, all of them in turn from the ascending one on; false behind the last one.
static bool wf_sp_next_order(WfSpSet* set)
{
    uint32_t i = set->length - 1u;
    while (i > 0u && set->word[i - 1u] >= set->word[i])
    {
        i -= 1u;
    }
    const bool more = i > 0u;
    if (more)
    {
        uint32_t j = set->length - 1u;
        while (set->word[j] <= set->word[i - 1u])
        {
            j -= 1u;
        }
        const uint8_t w = set->word[j];
        set->word[j] = set->word[i - 1u];
        set->word[i - 1u] = w;
        for (uint32_t a = i, b = set->length - 1u; a < b; a += 1u, b -= 1u)
        {
            const uint8_t v = set->word[a];
            set->word[a] = set->word[b];
            set->word[b] = v;
        }
    }
    return more;
}

// One order of a cell's set, other than the ascending one for most.
static WfSpSet wf_sp_shuffle(WfSpSet set, uint32_t cell)
{
    uint32_t random = cell * UINT32_C(2654435761);
    for (uint32_t i = set.length; i > 1u; i -= 1u)
    {
        random ^= random >> 15u;
        random *= UINT32_C(2246822519);
        const uint32_t j = (random >> 16u) % i;
        const uint8_t w = set.word[j];
        set.word[j] = set.word[i - 1u];
        set.word[i - 1u] = w;
    }
    return set;
}

static WfSpSet wf_sp_shuffled(uint32_t cell)
{
    return wf_sp_shuffle(sp_sets[cell / BUSTER_WF_SP_PLACES], cell);
}

static bool wf_sp_has_const(const WfSpSet* set)
{
    bool has = false;
    for (uint32_t i = 0u; i < set->length; i += 1u)
    {
        has = has || set->word[i] == BUSTER_WF_SP_CONST;
    }
    return has;
}

// The long list of a cell whose set has a `const`.
static WfSpSet wf_sp_lengthened(uint32_t cell)
{
    WfSpSet set = sp_sets[cell / BUSTER_WF_SP_PLACES];
    const uint32_t length = 6u + (cell * UINT32_C(2246822519) >> 16u) % (BUSTER_WF_SP_LONG - 5u);
    set.word[set.length] = BUSTER_WF_SP_ATTRIBUTE;
    set.length += (cell / BUSTER_WF_SP_PLACES) % 2u != 0u ? 1u : 0u;
    while (set.length < length)
    {
        set.word[set.length] = BUSTER_WF_SP_CONST;
        set.length += 1u;
    }
    return wf_sp_shuffle(set, cell);
}

// Appends text with the specifiers and the number put in.
static char* wf_sp_put(char* out, const char* text, const WfSpSet* set, uint32_t number)
{
    for (const char* p = text; *p != '\0'; p += 1u)
    {
        if (*p == '%')
        {
            for (uint32_t i = 0u; i < set->length; i += 1u)
            {
                const char* const word = sp_keywords[set->word[i]].text;
                const size_t n = strlen(word);
                memcpy(out, word, n);
                out += n;
                *out = ' ';
                out += i + 1u < set->length ? 1u : 0u;
            }
        }
        else if (*p == '@')
        {
            out += sprintf(out, "%u", number);
        }
        else
        {
            *out = *p;
            out += 1u;
        }
    }
    *out = '\0';
    return out;
}

// A cell's text with a check that its answer is type. NULL makes clang say the type, in an error.
static char* wf_sp_unit(char* out, uint32_t place, const WfSpSet* set, uint32_t number, const char* type)
{
    const WfSpPlace* const p = &sp_places[place];
    out = wf_sp_put(out, p->open, set, number);
    if (type != NULL)
    {
        out = wf_sp_put(out, " _Static_assert(_Generic(", set, number);
        out = wf_sp_put(out, p->pointer, set, number);
        out += sprintf(out, ", %s: 1, default: 0), \"\");", type);
    }
    else
    {
        out = wf_sp_put(out, " _Static_assert(_Generic(", set, number);
        out = wf_sp_put(out, p->pointer, set, number);
        out += sprintf(out, ", struct no *: 1), \"\");");
    }
    out = wf_sp_put(out, p->close, set, number);
    *out = '\n';
    out[1] = '\0';
    return out + 1;
}

// ---------------------------------------------------------------------------
// The frozen answers
// ---------------------------------------------------------------------------

static bool wf_sp_load(const char* path)
{
    FILE* const file = fopen(path, "r");
    char* line = NULL;
    size_t cap = 0u;
    ssize_t n = 0;
    uint32_t number = 0u;
    bool ok = file != NULL;
    while (ok && (n = getline(&line, &cap, file)) > 0)
    {
        number += 1u;
        n -= line[n - 1] == '\n' ? 1 : 0;
        line[n] = '\0';
        if (line[0] != '#')
        {
            char* const type = strchr(line, '\t');
            char* const sets = type != NULL ? strchr(type + 1, '\t') : NULL;
            uint32_t place = 0u;
            while (sets != NULL && place < BUSTER_WF_SP_PLACES &&
                   (strlen(sp_places[place].name) != (size_t)(type - line) || memcmp(sp_places[place].name, line, (size_t)(type - line)) != 0))
            {
                place += 1u;
            }
            const uint32_t t = sets != NULL ? wf_sp_type(type + 1, (size_t)(sets - type - 1)) : 0u;
            ok = t != 0u && place < BUSTER_WF_SP_PLACES;
            for (const char* p = ok ? sets + 1 : ""; ok && *p != '\0'; p += *p == ' ' ? 1 : 0)
            {
                const size_t length = strcspn(p, " ");
                const WfSpSet set = wf_sp_letters(p, length);
                const uint32_t s = set.length != 0u ? wf_sp_find(&set) : UINT32_MAX;
                ok = s != UINT32_MAX && sp_answers[s * BUSTER_WF_SP_PLACES + place] == 0u;
                if (ok)
                {
                    sp_answers[s * BUSTER_WF_SP_PLACES + place] = (uint16_t)t;
                }
                p += length;
            }
        }
    }
    if (!ok)
    {
        fprintf(stderr, "FAIL [specs]: %s:%u: can't be read, or it has no such place or set, or a set twice\n", path, number);
    }
    free(line);
    if (file != NULL)
    {
        fclose(file);
    }
    return ok;
}

static bool wf_sp_save(const char* path)
{
    FILE* const file = fopen(path, "w");
    bool ok = file != NULL;
    if (ok)
    {
        fprintf(file, "# What clang makes of every set of up to five specifier keywords, by --specs-refresh of tests/compiler/specs.c, whose first comment\n"
                      "# describes the lines: PLACE, TYPE and sets. A set that a place doesn't name is refused there. The letters:\n#");
        for (uint32_t k = 0u; k < BUSTER_WF_SP_KEYWORDS; k += 1u)
        {
            fprintf(file, "%s %c %s", k == 13u ? "\n#" : "", sp_keywords[k].letter, sp_keywords[k].text);
        }
        fputc('\n', file);
        for (uint32_t place = 0u; place < BUSTER_WF_SP_PLACES; place += 1u)
        {
            for (uint32_t t = 1u; t < sp_type_count; t += 1u)
            {
                bool open = false;
                for (uint32_t s = 0u; s < BUSTER_WF_SP_SETS; s += 1u)
                {
                    if (sp_answers[s * BUSTER_WF_SP_PLACES + place] == t)
                    {
                        if (!open)
                        {
                            fprintf(file, "%s\t%s\t", sp_places[place].name, sp_types[t]);
                        }
                        fputs(open ? " " : "", file);
                        for (uint32_t i = 0u; i < sp_sets[s].length; i += 1u)
                        {
                            fputc(sp_keywords[sp_sets[s].word[i]].letter, file);
                        }
                        open = true;
                    }
                }
                fputs(open ? "\n" : "", file);
            }
        }
        ok = fclose(file) == 0;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// clang's answers
// ---------------------------------------------------------------------------

// Asks clang about cells from, from + step, ... below BUSTER_WF_SP_CELLS, whose answer is not 0, a line for each. The line in
// front of each is valid, so what an error leaves behind can't reach the next one. Gives a refused cell the answer 0. With types,
// the others get the type that clang names in an error of its own.
static bool wf_sp_ask(const char* clang, const char* path, uint32_t from, uint32_t step, bool shuffled, bool types, uint16_t* answers, char (*names)[BUSTER_WF_SP_TYPE_BYTES])
{
    static const char says[] = "controlling expression type '";
    FILE* const file = fopen(path, "w");
    static char text[4096];
    static uint32_t cells[BUSTER_WF_SP_CELLS];
    uint32_t count = 0u;
    bool ok = file != NULL;
    for (uint32_t c = from; ok && c < BUSTER_WF_SP_CELLS; c += step)
    {
        if (answers[c] != 0u)
        {
            const WfSpSet set = shuffled ? wf_sp_shuffled(c) : sp_sets[c / BUSTER_WF_SP_PLACES];
            wf_sp_unit(text, c % BUSTER_WF_SP_PLACES, &set, c, types ? NULL : "struct s *");
            fprintf(file, "int b%u(void) { return 0; }\n%s", c, text);
            cells[count] = c;
            count += 1u;
        }
    }
    ok = ok && fclose(file) == 0;
    char command[2u * PATH_MAX];
    snprintf(command, sizeof(command), "LC_ALL=C '%s' -std=gnu17 -w -ferror-limit=0 -fno-caret-diagnostics -fsyntax-only -x c '%s' 2>&1", clang, path);
    FILE* const pipe = ok ? popen(command, "r") : NULL;
    const size_t n = strlen(path);
    char* line = NULL;
    size_t cap = 0u;
    while (ok && pipe != NULL && getline(&line, &cap, pipe) > 0)
    {
        const uint32_t at = strncmp(line, path, n) == 0 && line[n] == ':' ? (uint32_t)strtoul(line + n + 1u, NULL, 10) : 0u;
        if (at != 0u && strstr(line, " error: ") != NULL)
        {
            // An error on a valid line is what the line in front of it left.
            ok = at % 2u == 0u && at / 2u <= count;
            const uint32_t c = ok ? cells[at / 2u - 1u] : 0u;
            const char* const type = strstr(line, says);
            if (ok && types && type != NULL)
            {
                // 'typeof (x1) *' (aka 'const int *') not compatible with ...
                const char* const aka = strstr(type, "(aka '");
                const char* const name = aka != NULL ? aka + 6 : type + sizeof(says) - 1u;
                const size_t length = strcspn(name, "'");
                ok = length < BUSTER_WF_SP_TYPE_BYTES;
                if (ok)
                {
                    memcpy(names[c], name, length);
                    names[c][length] = '\0';
                }
            }
            else if (ok && strstr(line, "static assertion failed") == NULL)
            {
                // Valid in the first order, it has to be in the second one.
                ok = !types;
                answers[c] = 0u;
            }
            if (!ok)
            {
                fprintf(stderr, "FAIL [specs]: clang: %s", line);
            }
        }
    }
    free(line);
    const int status = pipe != NULL ? pclose(pipe) : -1;
    return ok && status != -1 && WIFEXITED(status) && WEXITSTATUS(status) <= 1;
}

// Runs job in jobs processes; false if one failed.
static bool wf_sp_fork(uint32_t jobs, bool (*job)(uint32_t index, uint32_t jobs, void* state), void* state)
{
    pid_t pids[BUSTER_WF_SP_JOBS];
    bool ok = true;
    fflush(NULL);
    for (uint32_t i = 0u; i < jobs; i += 1u)
    {
        pids[i] = fork();
        if (pids[i] == 0)
        {
            const bool done = job(i, jobs, state);
            fflush(NULL);
            _exit(done ? 0 : 1);
        }
        ok = ok && pids[i] > 0;
    }
    for (uint32_t i = 0u; i < jobs; i += 1u)
    {
        int status = 0;
        ok = pids[i] > 0 && waitpid(pids[i], &status, 0) == pids[i] && WIFEXITED(status) && WEXITSTATUS(status) == 0 && ok;
    }
    return ok;
}

typedef struct WfSpRefresh WfSpRefresh;
struct WfSpRefresh
{
    const char* clang;
    const char* path;
    uint16_t* answers;                       // shared by the jobs
    char (*names)[BUSTER_WF_SP_TYPE_BYTES]; // the same
};

static bool wf_sp_refresh_job(uint32_t index, uint32_t jobs, void* state)
{
    const WfSpRefresh* const r = state;
    const uint32_t parts = 8u; // of a job's cells, so that clang needs less memory
    char path[PATH_MAX];
    bool ok = snprintf(path, sizeof(path), "%s.%u.c", r->path, index) < (int)sizeof(path);
    for (uint32_t part = 0u; part < parts && ok; part += 1u)
    {
        const uint32_t from = part * jobs + index;
        ok = wf_sp_ask(r->clang, path, from, jobs * parts, false, false, r->answers, r->names) &&
             wf_sp_ask(r->clang, path, from, jobs * parts, true, true, r->answers, r->names);
    }
    unlink(path);
    return ok;
}

static bool wf_sp_refresh(const char* clang, const char* path, uint32_t jobs)
{
    WfSpRefresh r = {
        .clang = clang,
        .path = path,
        .answers = mmap(NULL, sizeof(sp_answers), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0),
        .names = mmap(NULL, (size_t)BUSTER_WF_SP_CELLS * BUSTER_WF_SP_TYPE_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0),
    };
    bool ok = r.answers != MAP_FAILED && r.names != MAP_FAILED;
    if (ok)
    {
        for (uint32_t c = 0u; c < BUSTER_WF_SP_CELLS; c += 1u)
        {
            r.answers[c] = wf_sp_doubled(&sp_sets[c / BUSTER_WF_SP_PLACES]) ? 0u : 1u;
        }
        ok = wf_sp_fork(jobs, wf_sp_refresh_job, &r);
    }
    for (uint32_t c = 0u; c < BUSTER_WF_SP_CELLS && ok; c += 1u)
    {
        if (r.answers[c] != 0u)
        {
            const char* name = r.names[c];
            size_t n = strlen(name);
            if (c % BUSTER_WF_SP_PLACES == BUSTER_WF_SP_FUNCTION)
            {
                for (bool more = true; more;)
                {
                    const size_t skip = strncmp(name, "const ", 6u) == 0 ? 6u : (strncmp(name, "volatile ", 9u) == 0 ? 9u : 0u);
                    name += skip;
                    n -= skip;
                    more = skip != 0u;
                }
            }
            sp_answers[c] = (uint16_t)wf_sp_type(name, n);
            ok = n != 0u && sp_answers[c] != 0u;
            if (!ok)
            {
                char text[4096];
                const WfSpSet set = wf_sp_shuffled(c);
                wf_sp_unit(text, c % BUSTER_WF_SP_PLACES, &set, c, NULL);
                fprintf(stderr, "FAIL [specs]: clang names no type, or another one too many: '%s' for %s", name, text);
            }
        }
    }
    for (uint32_t s = 0u; s < BUSTER_WF_SP_SETS; s += 1u)
    {
        const uint16_t* const type = &sp_answers[s * BUSTER_WF_SP_PLACES + BUSTER_WF_SP_TYPEOF];
        if (*type != 0u && strstr(sp_types[*type], "_Atomic") != NULL)
        {
            sp_answers[s * BUSTER_WF_SP_PLACES + BUSTER_WF_SP_LITERAL] = *type;
        }
    }
    return ok && wf_sp_save(path);
}

// ---------------------------------------------------------------------------
// The engine's answers
// ---------------------------------------------------------------------------

static WfEngine* sp_engine;

static bool wf_sp_compile(const char* text, size_t n)
{
    static bool used;
    if (used)
    {
        wf_engine_reset_warm(sp_engine);
    }
    used = true;
    return wf_load_source_buf_into_slab(sp_engine, "/nonexistent-buster-wf-specs/unit.c", (const uint8_t*)text, n) && wf_compile_memory(sp_engine, false);
}

typedef struct WfSpCounts WfSpCounts;
struct WfSpCounts
{
    uint64_t compiled;
    uint32_t valid;   // cells
    uint32_t refused; // the same
    uint32_t lists;   // the long ones of both kinds
    uint32_t batches; // units of valid cells that are refused, though each cell alone isn't
    uint32_t wrong[3][BUSTER_WF_SP_PLACES]; // a valid one refused, another type, and one that should be refused
    uint32_t silent; // refusals without a message, or without the one that names what is unsupported
};

typedef struct WfSpJudge WfSpJudge;
struct WfSpJudge
{
    WfSpCounts* counts; // one for each job, shared
    uint32_t reports;   // for each job
};

static void wf_sp_report(WfSpCounts* counts, uint32_t reports, uint32_t kind, uint32_t place, const char* text)
{
    static const char* const kinds[] = { "refused, and it is valid", "another type", "accepted, and it has to be refused" };
    static uint32_t reported[3];
    counts->wrong[kind][place] += 1u;
    if (reported[kind] < reports)
    {
        reported[kind] += 1u;
        fprintf(stdout, "  %s%s%s: %s", kinds[kind], kind == 0u ? ", " : "", kind == 0u ? sp_engine->fail_reason : "", text);
    }
}

// Judges a valid cell alone, once its batch has failed.
static void wf_sp_judge_valid(const WfSpJudge* judge, WfSpCounts* counts, uint32_t place, const WfSpSet* set, uint32_t cell)
{
    static char text[4096];
    const size_t n = (size_t)(wf_sp_unit(text, place, set, cell, sp_types[sp_answers[cell]]) - text);
    counts->compiled += 1u;
    if (!wf_sp_compile(text, n))
    {
        const bool type = sp_engine->fail_reason != NULL && strstr(sp_engine->fail_reason, "static assertion") != NULL;
        wf_sp_report(counts, judge->reports, type ? 1u : 0u, place, text);
    }
}

// Judges a unit of valid cells. One that is refused though each cell alone passes is a failure of its own.
static void wf_sp_judge_batch(const WfSpJudge* judge, WfSpCounts* counts, uint32_t place, const char* text, size_t n, const WfSpSet* batch, const uint32_t* cells, uint32_t held)
{
    counts->compiled += 1u;
    if (!wf_sp_compile(text, n))
    {
        const char* const reason = sp_engine->fail_reason;
        const uint32_t before = counts->wrong[0][place] + counts->wrong[1][place];
        for (uint32_t i = 0u; i < held; i += 1u)
        {
            wf_sp_judge_valid(judge, counts, place, &batch[i], cells[i]);
        }
        if (counts->wrong[0][place] + counts->wrong[1][place] == before)
        {
            counts->batches += 1u;
            if (counts->batches <= judge->reports)
            {
                printf("  refused together, though each is valid alone, %s:\n%s", reason != NULL ? reason : "without a message", text);
            }
        }
    }
}

// Judges a cell that has to be refused.
static void wf_sp_judge_refused(const WfSpJudge* judge, WfSpCounts* counts, uint32_t place, const WfSpSet* set, uint32_t cell)
{
    static char alone[4096];
    const size_t n = (size_t)(wf_sp_unit(alone, place, set, cell, "struct s *") - alone);
    // Without the check, whose failure isn't the refusal that is asked for.
    const char* const check = strstr(alone, " _Static_assert(_Generic(");
    char* const no = strstr(alone, ", struct s *: 1, default: 0)");
    if (check != NULL && no != NULL)
    {
        memcpy(no, ", struct s *: 1, default: 1)", 28u);
    }
    counts->compiled += 1u;
    if (wf_sp_compile(alone, n))
    {
        wf_sp_report(counts, judge->reports, 2u, place, alone);
    }
    else if (sp_engine->fail_reason == NULL || (sp_answers[cell] != 0u && strstr(sp_engine->fail_reason, "_Complex is supported only") == NULL))
    {
        counts->silent += 1u;
    }
}

// Two valid cells in a unit that ends with a stray `)`: it has to count as a unit refused as a whole, and neither cell as wrong.
static bool wf_sp_judge_control(void)
{
    static WfSpCounts counts;
    const WfSpJudge judge = { .counts = &counts };
    const uint32_t place = 5u; // parameter
    char text[4096];
    char* end = text;
    WfSpSet batch[2];
    uint32_t cells[2];
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        batch[i] = (WfSpSet){ .word = { 3u + i }, .length = 1u }; // `int` and `long`
        cells[i] = wf_sp_find(&batch[i]) * BUSTER_WF_SP_PLACES + place;
        end = wf_sp_unit(end, place, &batch[i], i, sp_types[sp_answers[cells[i]]]);
    }
    memcpy(end, ")\n", 3u);
    end += 2;
    wf_sp_judge_batch(&judge, &counts, place, text, (size_t)(end - text), batch, cells, 2u);
    return counts.batches == 1u && counts.wrong[0][place] == 0u && counts.wrong[1][place] == 0u && counts.compiled == 3u;
}

static bool wf_sp_judge_job(uint32_t index, uint32_t jobs, void* state)
{
    static char text[BUSTER_WF_SP_UNIT_BYTES];
    const WfSpJudge* const judge = state;
    WfSpCounts* const counts = &judge->counts[index];
    // The refusals' messages, 1.8 million.
    const bool quiet = freopen("/dev/null", "w", stderr) != NULL;
    // A whole line at a time, so that the jobs' reports don't mix.
    setvbuf(stdout, NULL, _IOLBF, 1u << 14);
    for (uint32_t place = 0u; place < BUSTER_WF_SP_PLACES && quiet; place += 1u)
    {
        WfSpSet batch[BUSTER_WF_SP_BATCH];
        uint32_t cells[BUSTER_WF_SP_BATCH];
        uint32_t held = 0u;
        char* end = text;
        for (uint32_t s = index; s < BUSTER_WF_SP_SETS + jobs; s += jobs)
        {
            const uint32_t cell = s * BUSTER_WF_SP_PLACES + place;
            const bool last = s >= BUSTER_WF_SP_SETS;
            const bool unsupported = !last && wf_sp_unsupported(&sp_sets[s]);
            if (!last && (sp_answers[cell] == 0u || unsupported))
            {
                const WfSpSet set = wf_sp_shuffled(cell);
                counts->refused += 1u;
                wf_sp_judge_refused(judge, counts, place, &set, cell);
                if (wf_sp_has_const(&sp_sets[s]))
                {
                    const WfSpSet list = wf_sp_lengthened(cell);
                    counts->lists += 1u;
                    wf_sp_judge_refused(judge, counts, place, &list, cell);
                }
            }
            else
            {
                WfSpSet set = last ? (WfSpSet){ 0 } : sp_sets[s];
                const bool lengthen = !last && wf_sp_has_const(&set);
                counts->valid += last ? 0u : 1u;
                counts->lists += lengthen ? 1u : 0u;
                bool more = true;
                bool long_one = false;
                while (more)
                {
                    if (!last)
                    {
                        batch[held] = set;
                        cells[held] = cell;
                        end = wf_sp_unit(end, place, &set, held, sp_types[sp_answers[cell]]);
                        held += 1u;
                    }
                    // The orders of the set, and then its long list.
                    more = !last && !long_one && wf_sp_next_order(&set);
                    if (!more && lengthen && !long_one)
                    {
                        set = wf_sp_lengthened(cell);
                        long_one = true;
                        more = true;
                    }
                    if (held == BUSTER_WF_SP_BATCH || (last && held != 0u))
                    {
                        wf_sp_judge_batch(judge, counts, place, text, (size_t)(end - text), batch, cells, held);
                        held = 0u;
                        end = text;
                    }
                }
            }
        }
    }
    return quiet;
}

static bool wf_sp_judge(WfEngine* engine, uint32_t jobs, uint32_t reports)
{
    WfSpJudge judge = {
        .counts = mmap(NULL, BUSTER_WF_SP_JOBS * sizeof(WfSpCounts), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0),
        .reports = reports,
    };
    sp_engine = engine;
    engine->pp_nostdinc = true;
    engine->pre_pool_off = true;
    const bool control = wf_sp_judge_control();
    bool ok = control && judge.counts != MAP_FAILED && wf_sp_fork(jobs, wf_sp_judge_job, &judge);
    if (!control)
    {
        fprintf(stderr, "FAIL [specs]: a unit that is refused though its cells are valid alone isn't noticed\n");
    }
    else if (!ok)
    {
        fprintf(stderr, "FAIL [specs]: a job ended early\n");
    }
    else
    {
        WfSpCounts sum = { 0 };
        uint32_t wrong = 0u;
        for (uint32_t j = 0u; j < jobs; j += 1u)
        {
            const WfSpCounts* const c = &judge.counts[j];
            sum.compiled += c->compiled;
            sum.valid += c->valid;
            sum.refused += c->refused;
            sum.silent += c->silent;
            sum.lists += c->lists;
            sum.batches += c->batches;
            for (uint32_t k = 0u; k < 3u * BUSTER_WF_SP_PLACES; k += 1u)
            {
                sum.wrong[k / BUSTER_WF_SP_PLACES][k % BUSTER_WF_SP_PLACES] += c->wrong[k / BUSTER_WF_SP_PLACES][k % BUSTER_WF_SP_PLACES];
                wrong += c->wrong[k / BUSTER_WF_SP_PLACES][k % BUSTER_WF_SP_PLACES];
            }
        }
        for (uint32_t p = 0u; p < BUSTER_WF_SP_PLACES && wrong != 0u; p += 1u)
        {
            printf("  %-14s %6u valid refused, %6u of another type, %6u accepted that have to be refused\n", sp_places[p].name, sum.wrong[0][p], sum.wrong[1][p], sum.wrong[2][p]);
        }
        ok = wrong == 0u && sum.silent == 0u && sum.batches == 0u && sum.lists != 0u && sum.valid + sum.refused == BUSTER_WF_SP_CELLS && sum.valid != 0u;
        printf("  [specs] %s: %u valid sets in every order and %u to refuse, in %u places, and %u of them as lists of 6 to %u tokens, %llu units: %u wrong, %u units refused as a whole, %u refusals without their message\n",
               ok ? "PASS" : "FAIL", sum.valid, sum.refused, BUSTER_WF_SP_PLACES, sum.lists, BUSTER_WF_SP_LONG, (unsigned long long)sum.compiled, wrong, sum.batches, sum.silent);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// A driver's answers in function bodies
// ---------------------------------------------------------------------------

#define BUSTER_WF_SP_BODY_LENGTH 3u
#define BUSTER_WF_SP_BODIES 4u
static const struct
{
    uint32_t place; // whose answers these are
    const char* unit;
} sp_bodies[BUSTER_WF_SP_BODIES] = {
    { 2u, "int f(int n) { % x; return n; }\n" },
    { 8u, "int f(int n) { (void)(%)n; return n; }\n" },
    { 9u, "int f(int n) { return n + (int)sizeof(%); }\n" },
    { BUSTER_WF_SP_LITERAL, "int f(int n) { (void)&(%){ 0 }; return n; }\n" },
};

typedef struct WfSpDriver WfSpDriver;
struct WfSpDriver
{
    char* driver;
    char directory[64];
    uint32_t* wrong; // one count for each job, shared
    uint32_t* cells; // the same
};

// How many units a set makes.
static uint32_t wf_sp_body_units(const WfSpSet* set)
{
    return set->length > BUSTER_WF_SP_BODY_LENGTH ? 0u : wf_sp_has_const(set) ? 2u * BUSTER_WF_SP_BODIES : BUSTER_WF_SP_BODIES;
}

static bool wf_sp_driver_job(uint32_t index, uint32_t jobs, void* state)
{
    const WfSpDriver* const d = state;
    char source[128];
    char object[128];
    snprintf(source, sizeof(source), "%s/%u.c", d->directory, index);
    snprintf(object, sizeof(object), "%s/%u.o", d->directory, index);
    char* const argv[] = { d->driver, "-O2", "-w", "-c", source, "-o", object, NULL };
    posix_spawn_file_actions_t actions;
    bool ok = posix_spawn_file_actions_init(&actions) == 0 && posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0) == 0;
    setvbuf(stdout, NULL, _IOLBF, 1u << 14);
    for (uint32_t s = index; s < BUSTER_WF_SP_SETS && ok; s += jobs)
    {
        // Each set as it is, and one with a `const` as a long list too.
        const uint32_t units = wf_sp_body_units(&sp_sets[s]);
        for (uint32_t u = 0u; u < units && ok; u += 1u)
        {
            const uint32_t b = u % BUSTER_WF_SP_BODIES;
            const uint32_t cell = s * BUSTER_WF_SP_PLACES + sp_bodies[b].place;
            const WfSpSet set = u < BUSTER_WF_SP_BODIES ? wf_sp_shuffled(cell) : wf_sp_lengthened(cell);
            char text[1024];
            const size_t n = (size_t)(wf_sp_put(text, sp_bodies[b].unit, &set, 0u) - text);
            FILE* const file = fopen(source, "w");
            const bool written = file != NULL && fwrite(text, 1u, n, file) == n;
            pid_t pid = -1;
            int status = 0;
            ok = file != NULL && fclose(file) == 0 && written && posix_spawn(&pid, d->driver, &actions, NULL, argv, environ) == 0 && waitpid(pid, &status, 0) == pid;
            const bool wanted = sp_answers[cell] != 0u && !wf_sp_unsupported(&sp_sets[s]);
            d->cells[index] += 1u;
            if (ok && !(WIFEXITED(status) && WEXITSTATUS(status) == (wanted ? 0 : 1)))
            {
                d->wrong[index] += 1u;
                if (d->wrong[index] <= 5u)
                {
                    printf("  %s: %s", !WIFEXITED(status) || WEXITSTATUS(status) > 1 ? "ended abnormally" : wanted ? "refused, and it is valid" : "accepted, and it has to be refused", text);
                }
            }
        }
    }
    unlink(source);
    unlink(object);
    return ok;
}

static bool wf_sp_judge_driver(char* driver, uint32_t jobs)
{
    uint32_t* const counts = mmap(NULL, 2u * BUSTER_WF_SP_JOBS * sizeof(uint32_t), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    WfSpDriver d = {
        .driver = driver,
        .directory = "/dev/shm/wf_specs_XXXXXX",
        .wrong = counts,
        .cells = counts + BUSTER_WF_SP_JOBS,
    };
    bool ok = counts != MAP_FAILED && mkdtemp(d.directory) != NULL && wf_sp_fork(jobs, wf_sp_driver_job, &d);
    uint32_t wrong = 0u;
    uint32_t cells = 0u;
    for (uint32_t j = 0u; j < jobs && ok; j += 1u)
    {
        wrong += d.wrong[j];
        cells += d.cells[j];
    }
    rmdir(d.directory);
    uint32_t expected = 0u;
    for (uint32_t s = 0u; s < BUSTER_WF_SP_SETS; s += 1u)
    {
        expected += wf_sp_body_units(&sp_sets[s]);
    }
    ok = ok && wrong == 0u && cells == expected;
    printf("  [specs] %s: %u of %u units with sets of up to %u keywords in function bodies, from %s: %u wrong\n", ok ? "PASS" : "FAIL", cells, expected, BUSTER_WF_SP_BODY_LENGTH, driver, wrong);
    return ok;
}

// Runs what the arguments say with an engine that start has made ready; -1 if they are none of these.
static int wf_specs_main(int argc, char** argv, WfEngine* (*start)(void))
{
    int rc = -1;
    const bool judge = argc >= 3 && strcmp(argv[1], "--specs") == 0;
    const bool refresh = argc >= 4 && strcmp(argv[1], "--specs-refresh") == 0;
    const bool driver = argc >= 4 && strcmp(argv[1], "--specs-driver") == 0;
    const bool unit = argc == 4 && strcmp(argv[1], "--specs-unit") == 0;
    if (judge || driver || refresh || unit)
    {
        uint32_t jobs = (uint32_t)sysconf(_SC_NPROCESSORS_ONLN);
        uint32_t reports = 5u;
        bool ok = true;
        for (int i = refresh || driver ? 4 : 3; i < argc && !unit; i += 2)
        {
            const uint32_t value = i + 1 < argc ? (uint32_t)strtoul(argv[i + 1], NULL, 10) : 0u;
            const bool is_jobs = strcmp(argv[i], "--jobs") == 0;
            ok = ok && value != 0u && (is_jobs || strcmp(argv[i], "--reports") == 0);
            jobs = is_jobs ? value : jobs;
            reports = is_jobs ? reports : value;
        }
        jobs = jobs == 0u ? 1u : (jobs > BUSTER_WF_SP_JOBS ? BUSTER_WF_SP_JOBS : jobs);
        wf_sp_make_sets();
        if (unit)
        {
            uint32_t place = 0u;
            while (place < BUSTER_WF_SP_PLACES && strcmp(sp_places[place].name, argv[2]) != 0)
            {
                place += 1u;
            }
            const WfSpSet set = wf_sp_letters(argv[3], strlen(argv[3]));
            char text[4096];
            ok = place < BUSTER_WF_SP_PLACES && set.length != 0u;
            if (ok)
            {
                wf_sp_unit(text, place, &set, 1u, NULL);
                fputs(text, stdout);
            }
        }
        else if (refresh)
        {
            ok = ok && wf_sp_refresh(argv[2], argv[3], jobs);
        }
        else if (driver)
        {
            ok = ok && wf_sp_load(argv[3]) && wf_sp_judge_driver(argv[2], jobs);
        }
        else
        {
            WfEngine* const engine = ok && wf_sp_load(argv[2]) ? start() : NULL;
            ok = engine != NULL && wf_sp_judge(engine, jobs, reports);
        }
        rc = ok ? 0 : 1;
    }
    return rc;
}
