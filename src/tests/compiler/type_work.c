// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// How often the engine answers a question about a type (compiler/lower_type_answers.c), counted: operands of `sizeof`, `__typeof__` and `_Generic`
// inside one another (#6967). tests/compiler/driver.c includes this for -O0 and tests/compiler/opt/opt.c for the optimizer.

// Compiles TEXT, LENGTH bytes and a 0, and sets *QUESTIONS to the number of questions that were answered by reading tokens.
typedef bool (*WfTypeWorkCompile)(const char* text, size_t length, uint32_t* questions);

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

#define BUSTER_WF_TYPE_WORK_TEXT (UINT32_C(1) << 20)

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

// Each level has to cost as many questions as every other one, around the operand CORE, which FAILS or not. Where the size of what `sizeof` asks for
// varies, evaluated code reads each operand once more for its value, with all that lies inside: twice the levels cost about four times as many then,
// where doubling at each level would make it 256 times.
static bool wf_type_work_levels(char* text, WfTypeWorkCompile compile, const char* core, bool fails)
{
#define BUSTER_WF_BESIDE "(int)sizeof(char[sizeof(char[2])])"
    static const WfTypeWorkForm forms[] = {
        { "extents", "(int)sizeof(char[3 + ", " + 0])", BUSTER_WF_BESIDE, false, false },
        { "extents, the next one first", "(int)sizeof(char[3 + ", " + 0])", BUSTER_WF_BESIDE, true, false },
        { "extents beside blocks", "(int)sizeof(char[3 + ", " + 0])", "(int)sizeof(({ struct { char m[sizeof(char[2])]; } s; s; }))", false, false },
        { "extents beside structs", "(int)sizeof(char[3 + ", " + 0])", "(int)sizeof(struct { char m[sizeof(char[2])]; })", true, false },
        { "extents that vary", "(int)sizeof(char[(int)(1.5 * 2) + ", " + 0])", BUSTER_WF_BESIDE, false, true },
        { "__is_constexpr", "(sizeof(int) == sizeof(*(8 ? ((void*)((long)(", ") * 0l)) : (int*)8)))", BUSTER_WF_BESIDE, false, false },
        { "types", "__builtin_types_compatible_p(char[", " + 1], char[2])", BUSTER_WF_BESIDE, false, false },
        { "__typeof__", "(int)(__typeof__(", "))1", BUSTER_WF_BESIDE, true, false },
        { "_Generic", "(int)sizeof(_Generic((", "), int: 1, default: 2l))", BUSTER_WF_BESIDE, false, false },
        { "_Alignof", "(int)_Alignof(char[(int)_Alignof(", ")])", BUSTER_WF_BESIDE, true, false },
        { "overloaded calls", "(int)sizeof(ov(", "))", BUSTER_WF_BESIDE, true, false },
        { "overloaded calls in parentheses", "(int)sizeof((ov)(", "))", BUSTER_WF_BESIDE, false, false },
        { "overloaded calls that run", "ov(", ")", BUSTER_WF_BESIDE, true, false },
    };
    static const uint32_t besides[] = { 0u, 1u, 7u, 70u };
    bool ok = true;
    for (uint32_t i = 0u; i < sizeof(forms) / sizeof(forms[0]); i += 1u)
    {
        for (uint32_t k = 0u; k < sizeof(besides) / sizeof(besides[0]); k += 1u)
        {
            uint32_t counts[3] = { 0u, 0u, 0u };
            bool right = true;
            for (uint32_t n = 0u; n < 3u && right; n += 1u)
            {
                const size_t length = wf_type_work_text(text, &forms[i], core, 8u << n, besides[k]);
                right = length != 0u && compile(text, length, &counts[n]) != fails;
            }
            // An undeclared name in an extent makes it one that varies.
            const bool twice = forms[i].varies || (fails && strncmp(forms[i].name, "extents", 7u) == 0);
            const bool even = twice ? counts[1] <= 6u * counts[0] && counts[2] <= 6u * counts[1] : counts[2] - counts[1] == 2u * (counts[1] - counts[0]);
            if (!right || !even || counts[1] <= counts[0])
            {
                fprintf(stderr, "FAIL: %s around %s with %u operands beside each: %s, %u, %u and %u questions for 8, 16 and 32 levels\n", forms[i].name, core,
                        besides[k], right ? "as it should be" : "compiled or refused", counts[0], counts[1], counts[2]);
                ok = false;
            }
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
        uint32_t questions = 0u;
        ok = wf_type_work_put(text, &at, "struct B { char m[sizeof(char[sizeof(char[3])]) + sizeof(char[sizeof(char[4])])]; };\nstruct A { struct B b; };\n");
        for (uint32_t i = 0u; i < distance && ok; i += 1u)
        {
            ok = wf_type_work_put(text, &at, ";");
        }
        ok = ok && wf_type_work_put(text, &at, "\n_Static_assert(sizeof(char[sizeof(struct A) + sizeof(char[sizeof(char[7])]) + sizeof(char[sizeof(char[8])]) + "
                                               "sizeof(char[sizeof(char[9])])]) == 31, \"\");\n");
        ok = ok && compile(text, at, &questions);
        if (!ok)
        {
            fprintf(stderr, "FAIL: a struct's body and an expression %u tokens behind it\n", distance);
        }
    }
    return ok;
}

static bool wf_test_type_work(WfTypeWorkCompile compile)
{
    char* const text = (char*)malloc(BUSTER_WF_TYPE_WORK_TEXT);
    const bool ok = text != NULL && wf_type_work_levels(text, compile, "3", false) && wf_type_work_levels(text, compile, "nowhere", true) &&
                    wf_type_work_places(text, compile);
    free(text);
    if (ok)
    {
        printf("wf_test_type_work: PASS (each level of nested operands costs the same, and bodies that wait have answers of their own)\n");
    }
    return ok;
}
