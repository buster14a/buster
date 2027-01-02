// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// How often the engine answers a question about a type (compiler/lower_type_answers.c), counted: operands of `sizeof`, `__typeof__` and `_Generic`
// inside one another (#6967). tests/compiler/driver.c includes this for -O0 and tests/compiler/opt/opt.c for the optimizer.

// Compiles TEXT, LENGTH bytes and a 0, with a new engine, which *ENG is then until the next call. Its type_questions is the number of questions
// that were answered by reading tokens.
typedef bool (*WfTypeWorkCompile)(const char* text, size_t length, const WfEngine** eng);

typedef struct WfTypeWorkForm WfTypeWorkForm;
struct WfTypeWorkForm
{
    const char* name;
    const char* open;    // a level: this, the operands beside the next level if they stand in front of it, the next level,
    const char* close;   // those operands if they stand behind it, and this
    const char* beside;  // one of those, an operand with a question of its own
    bool behind;
    bool varies; // the size that is asked for is no constant
};

#define BUSTER_WF_TYPE_WORK_TEXT (UINT32_C(1) << 22)
#define BUSTER_WF_BESIDE "(int)sizeof(char[sizeof(char[2])])"
#define BUSTER_WF_IS_CONSTEXPR "(sizeof(int) == sizeof(*(8 ? ((void*)((long)(", ") * 0l)) : (int*)8)))" // as Linux has it

static bool wf_type_work_put(char* text, size_t* at, const char* part)
{
    const size_t n = strlen(part);
    const bool ok = *at + n < BUSTER_WF_TYPE_WORK_TEXT;
    if (ok)
    {
        memcpy(text + *at, part, n + 1u);
        *at += n;
    }
    return ok;
}

// A function that returns LEVELS levels of FORM around CORE, with BESIDE operands beside each.
static size_t wf_type_work_text(char* text, const WfTypeWorkForm* form, const char* core, uint32_t levels, uint32_t beside)
{
    size_t at = 0u;
    bool ok = wf_type_work_put(text, &at, "int ov(int) __attribute__((overloadable));\nlong ov(long) __attribute__((overloadable));\nint f(void) { return ");
    for (uint32_t i = 0u; i < levels; i += 1u)
    {
        ok = ok && wf_type_work_put(text, &at, form->open);
        for (uint32_t k = 0u; k < beside && !form->behind; k += 1u)
        {
            ok = ok && wf_type_work_put(text, &at, form->beside) && wf_type_work_put(text, &at, " + ");
        }
    }
    ok = ok && wf_type_work_put(text, &at, core);
    for (uint32_t i = 0u; i < levels; i += 1u)
    {
        for (uint32_t k = 0u; k < beside && form->behind; k += 1u)
        {
            ok = ok && wf_type_work_put(text, &at, " + ") && wf_type_work_put(text, &at, form->beside);
        }
        ok = ok && wf_type_work_put(text, &at, form->close);
    }
    ok = ok && wf_type_work_put(text, &at, "; }\n");
    return ok ? at : 0u;
}

// Whether the numbers for 8, 16 and 32 levels say that each level costs the same, or, with TWICE, as much as those around it at most.
static bool wf_type_work_even(const uint32_t* counts, bool twice)
{
    return twice ? counts[1] <= 6u * counts[0] && counts[2] <= 6u * counts[1] : counts[2] - counts[1] == 2u * (counts[1] - counts[0]);
}

// Each level has to cost as many questions and walks as every other one, around the operand CORE, which FAILS or not. Where the size of what `sizeof` asks for
// varies, evaluated code reads each operand once more for its value, with all that lies inside: twice the levels cost about four times as many then,
// where doubling at each level would make it 256 times.
static bool wf_type_work_levels(char* text, WfTypeWorkCompile compile, const char* core, bool fails)
{
    static const WfTypeWorkForm forms[] = {
        { "extents", "(int)sizeof(char[3 + ", " + 0])", BUSTER_WF_BESIDE, false, false },
        { "extents, the next one first", "(int)sizeof(char[3 + ", " + 0])", BUSTER_WF_BESIDE, true, false },
        { "extents beside blocks", "(int)sizeof(char[3 + ", " + 0])", "(int)sizeof(({ struct { char m[sizeof(char[2])]; } s; s; }))", false, false },
        { "extents beside structs", "(int)sizeof(char[3 + ", " + 0])", "(int)sizeof(struct { char m[sizeof(char[2])]; })", true, false },
        { "extents that vary", "(int)sizeof(char[(int)(1.5 * 2) + ", " + 0])", BUSTER_WF_BESIDE, false, true },
        { "__is_constexpr", BUSTER_WF_IS_CONSTEXPR, BUSTER_WF_BESIDE, false, false },
        { "types", "__builtin_types_compatible_p(char[", " + 1], char[2])", BUSTER_WF_BESIDE, false, false },
        { "__typeof__", "(int)(__typeof__(", "))1", BUSTER_WF_BESIDE, true, false },
        { "_Generic", "(int)sizeof(_Generic((", "), int: 1, default: 2l))", BUSTER_WF_BESIDE, false, false },
        { "_Alignof", "(int)_Alignof(char[(int)_Alignof(", ")])", BUSTER_WF_BESIDE, true, false },
        { "overloaded calls", "(int)sizeof(ov(", "))", BUSTER_WF_BESIDE, true, false },
        { "overloaded calls in parentheses", "(int)sizeof((ov)(", "))", BUSTER_WF_BESIDE, false, false },
        { "overloaded calls that run", "ov(", ")", BUSTER_WF_BESIDE, true, false },
        { "lists that nobody reads", "(int)sizeof((int[]){ 1, (int)(", ") })", BUSTER_WF_BESIDE, false, false },
        { "statements that nobody reads", "(int)sizeof(({ if (1) { int k = (int)(", "); (void)k; } 1; }))", BUSTER_WF_BESIDE, true, false },
        { "values without a place", "(int)sizeof((int[1]){ 1, (int)(", ") })", BUSTER_WF_BESIDE, true, false },
        { "what __builtin_choose_expr leaves out", "(int)sizeof(__builtin_choose_expr(1, 2, (int)(", ")))", BUSTER_WF_BESIDE, false, false },
    };
    static const uint32_t besides[] = { 0u, 1u, 7u, 70u };
    bool ok = true;
    for (uint32_t i = 0u; i < sizeof(forms) / sizeof(forms[0]); i += 1u)
    {
        for (uint32_t k = 0u; k < sizeof(besides) / sizeof(besides[0]); k += 1u)
        {
            uint32_t counts[3] = { 0u, 0u, 0u };
            uint32_t walks[3] = { 0u, 0u, 0u };
            bool right = true;
            for (uint32_t n = 0u; n < 3u && right; n += 1u)
            {
                const size_t length = wf_type_work_text(text, &forms[i], core, 8u << n, besides[k]);
                const WfEngine* eng = NULL;
                right = length != 0u && compile(text, length, &eng) != fails;
                counts[n] = eng != NULL ? eng->type_questions : 0u;
                walks[n] = eng != NULL ? eng->type_walks : 0u;
            }
            // An undeclared name in an extent makes it one that varies.
            const bool twice = forms[i].varies || (fails && strncmp(forms[i].name, "extents", 7u) == 0);
            const bool even = wf_type_work_even(counts, twice) && wf_type_work_even(walks, twice);
            if (!right || !even || counts[1] <= counts[0])
            {
                fprintf(stderr, "FAIL: %s around %s with %u operands beside each: %s, %u, %u and %u questions and %u, %u and %u walks for 8, 16 and 32 levels\n",
                        forms[i].name, core, besides[k], right ? "as it should be" : "compiled or refused", counts[0], counts[1], counts[2], walks[0], walks[1], walks[2]);
                ok = false;
            }
        }
    }
    return ok;
}

// Calls inside one another, with no question of their own between them: each argument list is walked once, also where an overloaded name in
// parentheses has to wait for its arguments. The function is read where it stands, or as one that waited until somebody called it.
static bool wf_type_work_calls(char* text, WfTypeWorkCompile compile)
{
    static const struct
    {
        const char* open;
        const char* close;
        uint32_t walks; // for a level
    } forms[] = {
        { "one(", ")", 1u },       { "(one)(", ")", 1u },    { "(&one)(", ")", 1u },     { "ov(", ")", 1u },           { "(ov)(", ")", 1u },
        { "(&ov)(", ")", 1u },     { "((ov))(", ")", 1u },   { "(ov)(0, ", ")", 2u },    { "one((ov)(", "))", 2u },    { "ov((&ov)(", "))", 2u },
        { "any(1, (ov)(", "))", 3u }, { "(ov)(one(", "))", 2u },
    };
    bool ok = true;
    for (uint32_t i = 0u; i < 2u * (sizeof(forms) / sizeof(forms[0])); i += 1u)
    {
        const uint32_t form = i / 2u;
        const bool waits = (i & 1u) != 0u;
        uint32_t walks[3] = { 0u, 0u, 0u };
        bool right = true;
        for (uint32_t n = 0u; n < 3u && right; n += 1u)
        {
            const WfEngine* eng = NULL;
            size_t at = 0u;
            right = wf_type_work_put(text, &at, "int ov(int) __attribute__((overloadable));\ndouble ov(double) __attribute__((overloadable));\n"
                                                "int ov(int, int) __attribute__((overloadable));\nint one(int);\nint any(int, ...);\n") &&
                    wf_type_work_put(text, &at, waits ? "static inline int f(int x) { return (int)sizeof(" : "int f(int x) { return (int)sizeof(");
            for (uint32_t k = 0u; k < 8u << n; k += 1u)
            {
                right = right && wf_type_work_put(text, &at, forms[form].open);
            }
            right = right && wf_type_work_put(text, &at, "x");
            for (uint32_t k = 0u; k < 8u << n; k += 1u)
            {
                right = right && wf_type_work_put(text, &at, forms[form].close);
            }
            right = right && wf_type_work_put(text, &at, "); }\nint g(void) { return f(1); }\n") && compile(text, at, &eng);
            walks[n] = eng != NULL ? eng->type_walks : 0u;
        }
        if (!right || walks[1] - walks[0] != 8u * forms[form].walks || !wf_type_work_even(walks, false))
        {
            fprintf(stderr, "FAIL: 8, 16 and 32 calls %sx%s in one another%s: %s, %u, %u and %u walks\n", forms[form].open, forms[form].close,
                    waits ? " in a function that waits" : "", right ? "compiled" : "refused", walks[0], walks[1], walks[2]);
            ok = false;
        }
    }
    return ok;
}

// A struct's body that waits is read from a buffer of its own, whose places can be those of the expression that asks for its size. So the
// expression stands at each distance from the file's start.
static bool wf_type_work_places(char* text, WfTypeWorkCompile compile)
{
    bool ok = true;
    for (uint32_t distance = 0u; distance < 256u && ok; distance += 1u)
    {
        size_t at = 0u;
        const WfEngine* eng = NULL;
        ok = wf_type_work_put(text, &at, "struct B { char m[sizeof(char[sizeof(char[3])]) + sizeof(char[sizeof(char[4])])]; };\nstruct A { struct B b; };\n");
        for (uint32_t i = 0u; i < distance && ok; i += 1u)
        {
            ok = wf_type_work_put(text, &at, ";");
        }
        ok = ok && wf_type_work_put(text, &at, "\n_Static_assert(sizeof(char[sizeof(struct A) + sizeof(char[sizeof(char[7])]) + sizeof(char[sizeof(char[8])]) + "
                                               "sizeof(char[sizeof(char[9])])]) == 31, \"\");\n");
        ok = ok && compile(text, at, &eng);
        if (!ok)
        {
            fprintf(stderr, "FAIL: a struct's body and an expression %u tokens behind it\n", distance);
        }
    }
    return ok;
}

// More answers than the log's first room has, and operands at equal distances from one another: every level still costs the same, and a lookup sees
// few other answers. Two readers ask for these operands. A log that forgot 8,192 answers when it was full had 810,611 questions for the first case.
static bool wf_type_work_wide(char* text, WfTypeWorkCompile compile)
{
    // Each has 17 tokens with its `+`. 246 times `+ 0` and `+ -0` make that 512, so that all positions agree in their low bits.
    static const struct
    {
        const char* name;
        uint32_t beside;
        uint32_t padding;
    } cases[] = {
        { "1,000 operands", 1000u, 0u },
        { "30 operands 512 tokens apart", 30u, 246u },
    };
    bool ok = true;
    for (uint32_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        char beside[2048];
        size_t at = 0u;
        bool right = wf_type_work_put(beside, &at, BUSTER_WF_BESIDE);
        for (uint32_t k = 0u; k < cases[i].padding; k += 1u)
        {
            right = right && wf_type_work_put(beside, &at, " + 0");
        }
        right = right && (cases[i].padding == 0u || wf_type_work_put(beside, &at, " + -0"));
        const WfTypeWorkForm form = { cases[i].name, BUSTER_WF_IS_CONSTEXPR, beside, false, false };
        uint32_t questions[3] = { 0u, 0u, 0u };
        uint32_t lookups = 0u;
        uint32_t probes = 0u;
        uint32_t kept = 0u;
        bool grown = false;
        for (uint32_t n = 0u; n < 3u && right; n += 1u)
        {
            const WfEngine* eng = NULL;
            const size_t length = wf_type_work_text(text, &form, "3", 3u << n, cases[i].beside);
            right = length != 0u && compile(text, length, &eng);
            questions[n] = eng != NULL ? eng->type_questions : 0u;
            lookups = eng != NULL ? eng->type_lookups : 0u;
            probes = eng != NULL ? eng->type_probes : 0u;
            kept = eng != NULL ? eng->type_kept : 0u;
            grown = eng != NULL && eng->type_log_pages != NULL;
            right = right && eng->type_answer_count <= eng->type_kept;
        }
        const bool even = questions[2] - questions[1] == 2u * (questions[1] - questions[0]) && questions[1] > questions[0];
        const bool crosses = grown == (kept > BUSTER_WF_TYPE_ANSWERS) && (cases[i].padding != 0u || kept > 4u * BUSTER_WF_TYPE_ANSWERS);
        const bool near = probes <= 3u * lookups;
        printf("  %s beside each of 12 levels: %u questions, %u answers kept%s, %u lookups with %u probes\n", cases[i].name, questions[2], kept,
               grown ? " in the large log" : "", lookups, probes);
        if (!right || !even || !crosses || !near)
        {
            fprintf(stderr, "FAIL: %s: %s, %u, %u and %u questions\n", cases[i].name, right ? "compiled" : "refused", questions[0], questions[1], questions[2]);
            ok = false;
        }
    }
    return ok;
}

// The messages of failed answers: more than the first room has, each once however often it comes again, and all still there after the move. The
// large room is the last one: whoever needs more is refused, for good.
static bool wf_type_work_reasons(char* text, WfTypeWorkCompile compile)
{
    const WfEngine* made = NULL;
    size_t at = 0u;
    bool ok = wf_type_work_put(text, &at, "int x;\n") && compile(text, at, &made);
    WfEngine* const eng = (WfEngine*)(uintptr_t)made;
    const char* first = NULL;
    uint32_t bytes = 0u;
    for (uint32_t i = 0u; i < 2000u && ok; i += 1u)
    {
        char message[64];
        bytes += (uint32_t)snprintf(message, sizeof(message), "use of undeclared identifier 'name%u'", i) + 1u;
        for (uint32_t again = 0u; again < 2u && ok; again += 1u)
        {
            memcpy(eng->fail_text, message, sizeof(message));
            const char* const kept = wf_type_keep_reason_cold(eng, eng->fail_text);
            first = i == 0u ? kept : first;
            ok = kept != NULL && kept != eng->fail_text && strcmp(kept, message) == 0 && eng->type_reason_bytes == bytes;
        }
    }
    ok = ok && bytes > BUSTER_WF_TYPE_REASON_BYTES && eng->type_log_pages != NULL && strcmp(eng->type_log.reasons, "use of undeclared identifier 'name0'") == 0 &&
         strcmp(first, eng->type_log.reasons) == 0 && !eng->failed && !wf_type_log_grow_cold(eng) && eng->failed && eng->fail_stays &&
         strcmp(eng->fail_reason, "too many operands that are not evaluated inside one another") == 0;
    if (!ok)
    {
        fprintf(stderr, "FAIL: the messages of failed answers, %u bytes\n", bytes);
    }
    return ok;
}

// The places of definitions (wf_note_place_cold) take no row from the prototypes, whose table has BUSTER_WF_MAX_FN_SIGS of them, and the index by
// name reads each place once, however many blocks ask, and also when the names have none. Arrays have no places: the names of a body that is read
// late have the meanings from where it stands.
static bool wf_type_work_definitions(char* text, WfTypeWorkCompile compile)
{
    static const struct
    {
        const char* name;
        const char* form;
        uint32_t count;
        uint32_t prototypes; // in front
        uint32_t places;
        uint32_t rows;
        bool asks;
    } cases[] = {
        { "names without a place", "int x%1$u; static inline int f%1$u(void) { extern int x%1$u; return x%1$u; } int g%1$u(void) { return f%1$u(); }\n", 2000u, 0u, 0u, 0u, true },
        { "counted arrays", "static inline int f%1$u(void) { extern int x%1$u[2]; return x%1$u[1]; } int x%1$u[] = { 1, 2 }; int g%1$u(void) { return f%1$u(); }\n", 1000u, 0u, 0u, 0u, true },
        { "functions", "static inline int f%1$u(void) { int x%1$u(int); return x%1$u(1); } int x%1$u(int a) { return a; } int y%1$u() { return 1; } int g%1$u(void) { return f%1$u() + y%1$u(); }\n", 1000u, 0u, 1000u, 0u, true },
        { "twice as many functions", "static inline int f%1$u(void) { int x%1$u(int); return x%1$u(1); } int x%1$u(int a) { return a; } int y%1$u() { return 1; } int g%1$u(void) { return f%1$u() + y%1$u(); }\n", 2000u, 0u, 2000u, 0u, true },
        { "16 functions", "static inline int f%1$u(void) { int x%1$u(int); return x%1$u(1); } int x%1$u(int a) { return a; } int y%1$u() { return 1; } int g%1$u(void) { return f%1$u() + y%1$u(); }\n", 16u, 0u, 16u, 0u, false },
        { "17 functions", "static inline int f%1$u(void) { int x%1$u(int); return x%1$u(1); } int x%1$u(int a) { return a; } int y%1$u() { return 1; } int g%1$u(void) { return f%1$u() + y%1$u(); }\n", 17u, 0u, 17u, 0u, true },
        { "16,383 empty lists", "int f%u() { return 1; }\n", 16383u, 0u, 16383u, 0u, false },
        { "16,384 empty lists", "int f%u() { return 1; }\n", 16384u, 0u, 16384u, 0u, false },
        { "16,385 empty lists", "int f%u() { return 1; }\n", 16385u, 0u, 16385u, 0u, false },
        { "empty lists behind 16,000 prototypes", "int f%u() { return 1; }\n", 16385u, 16000u, 16385u, 16000u, false },
    };
    bool ok = true;
    for (uint32_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        const WfEngine* eng = NULL;
        char part[256];
        size_t at = 0u;
        bool right = true;
        for (uint32_t n = 0u; n < cases[i].prototypes; n += 1u)
        {
            (void)snprintf(part, sizeof(part), "int p%u(int);\n", n);
            right = right && wf_type_work_put(text, &at, part);
        }
        for (uint32_t n = 0u; n < cases[i].count; n += 1u)
        {
            (void)snprintf(part, sizeof(part), cases[i].form, n);
            right = right && wf_type_work_put(text, &at, part);
        }
        right = right && compile(text, at, &eng);
        const uint32_t indexed = eng != NULL ? eng->places_indexed : 0u;
        const uint32_t places = eng != NULL ? eng->place_count : 0u;
        const uint32_t rows = eng != NULL ? eng->lazy_proto_count : 0u;
        if (!right || places != cases[i].places || rows != cases[i].rows || indexed != (cases[i].asks ? places : 0u))
        {
            fprintf(stderr, "FAIL: %s: %s, %u places, %u of them indexed, %u rows for prototypes\n", cases[i].name, right ? "compiled" : "refused", places, indexed, rows);
            ok = false;
        }
    }
    return ok;
}

// Declarations that name N things again: whether the scope has them already takes a walk back to the scope's start, which the next declarator of the same
// declaration doesn't repeat. So twice as many names take twice as many steps. The merge queue's fuzzer ran out of time in such a list.
static bool wf_type_work_scopes(char* text, WfTypeWorkCompile compile)
{
    static const struct
    {
        const char* name;
        const char* first; // of each half, with the names' numbers
        const char* next;
        const char* half; // between the halves, or NULL for one alone
    } cases[] = {
        { "a typedef", "typedef int T", ", T", NULL },
        { "an object", "extern int a", ", a", NULL },
        { "a parenthesized object", "extern int (a)", ", (a)", NULL },
        { "a parenthesized function pointer", "extern int (*a)(void)", ", (*a)(void)", NULL },
        { "a function", "int a(int (*)(void))", ", a(int (*)(void))", NULL },
        { "names of an outer block", "int x%u", ", x%u", "; { " },
        { "arrays of an outer block", "int x%u[(2)]", ", x%u[(2)]", "; { " },
        { "enumerators of an outer block", "enum { x%u", ", x%u", " }; { " },
    };
    bool ok = true;
    for (uint32_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        uint32_t steps[2] = { 0u, 0u };
        bool right = true;
        for (uint32_t k = 0u; k < 2u && right; k += 1u)
        {
            const WfEngine* eng = NULL;
            char part[64];
            size_t at = 0u;
            right = wf_type_work_put(text, &at, "void f(void) { ");
            for (uint32_t half = 0u; half < (cases[i].half != NULL ? 2u : 1u); half += 1u)
            {
                right = right && (half == 0u || wf_type_work_put(text, &at, cases[i].half));
                for (uint32_t n = 0u; n < 500u << k; n += 1u)
                {
                    (void)snprintf(part, sizeof(part), n == 0u ? cases[i].first : cases[i].next, n);
                    right = right && wf_type_work_put(text, &at, part);
                }
            }
            right = right && wf_type_work_put(text, &at, cases[i].half == NULL ? "; }\n" : cases[i].half[1] == '}' ? " }; } }\n" : "; } }\n") && compile(text, at, &eng);
            steps[k] = eng != NULL ? eng->jumps.scope_steps : 0u;
        }
        if (!right || steps[0] < 500u || steps[1] > 2u * steps[0] + 16u)
        {
            fprintf(stderr, "FAIL: %s declared again: %s, %u steps for 500 names and %u for 1,000\n", cases[i].name, right ? "compiled" : "refused", steps[0], steps[1]);
            ok = false;
        }
    }
    return ok;
}

// Statements inside one another, with and without braces, in an operand that isn't evaluated: none is looked at twice for the end of the one around it, so
// twice the levels take twice as many steps.
static bool wf_type_work_statements(char* text, WfTypeWorkCompile compile)
{
    static const struct
    {
        const char* name;
        const char* open;
        const char* close;
    } cases[] = {
        { "while", "while (a) ", "" },
        { "for", "for (int i = 0; i < a; i++) ", "" },
        { "switch", "switch (a) case 1: ", "" },
        { "if", "if (a) ", "" },
        { "if with an else each", "if (a) ", " else a = 2;" },
        { "else if", "if (a) a = 1; else ", "" },
        { "do", "do ", " while (a);" },
        { "blocks", "{ int b = a; ", " }" },
        { "if and blocks", "if (a) { ", " }" },
        { "while and if", "while (a) if (a) ; else ", "" },
        { "do and while", "do while (a) ", " while (a);" },
    };
    bool ok = true;
    for (uint32_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        uint32_t steps[2] = { 0u, 0u };
        bool right = true;
        for (uint32_t k = 0u; k < 2u && right; k += 1u)
        {
            const WfEngine* eng = NULL;
            const uint32_t levels = 100u << k; // half of what brace_depth holds
            size_t at = 0u;
            right = wf_type_work_put(text, &at, "int f(int a) { return sizeof(({ ");
            for (uint32_t n = 0u; n < levels; n += 1u)
            {
                right = right && wf_type_work_put(text, &at, cases[i].open);
            }
            right = right && wf_type_work_put(text, &at, "a = 1;");
            for (uint32_t n = 0u; n < levels; n += 1u)
            {
                right = right && wf_type_work_put(text, &at, cases[i].close);
            }
            right = right && wf_type_work_put(text, &at, " 1; })); }\n") && compile(text, at, &eng);
            steps[k] = eng != NULL ? eng->jumps.stmt_steps : 0u;
        }
        if (!right || steps[0] < 100u || steps[1] > 2u * steps[0] + 16u)
        {
            fprintf(stderr, "FAIL: %s inside itself where nobody evaluates it: %s, %u steps for 100 levels and %u for 200\n", cases[i].name, right ? "compiled" : "refused", steps[0], steps[1]);
            ok = false;
        }
    }
    return ok;
}

static bool wf_test_type_work(WfTypeWorkCompile compile)
{
    char* const text = (char*)malloc(BUSTER_WF_TYPE_WORK_TEXT);
    const bool ok = text != NULL && wf_type_work_levels(text, compile, "3", false) && wf_type_work_levels(text, compile, "nowhere", true) &&
                    wf_type_work_calls(text, compile) && wf_type_work_wide(text, compile) && wf_type_work_reasons(text, compile) && wf_type_work_places(text, compile) &&
                    wf_type_work_definitions(text, compile) && wf_type_work_scopes(text, compile) &&
                    wf_type_work_statements(text, compile);
    free(text);
    if (ok)
    {
        printf("wf_test_type_work: PASS (each level of nested operands and calls costs the same, also past the first room of the log, bodies that wait have "
               "answers of their own, and the places of definitions are read once)\n");
    }
    return ok;
}
