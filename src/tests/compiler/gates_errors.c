// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What buster-cc and buster-opt say of the same unit (#6089), which tests/compiler/gates_fixtures.c includes: `wf_gates
// --fixture errors|names|references BUSTER_WF_CC CLANG BUSTER_WF_OPT`. Each reads a function's body with a reader of its own,
// which share their walks and some of their checks (docs/wavefront-one-front-end.md). These suites hold them to the
// same errors.
//
//   errors      every unit that another suite has buster-cc refuse, those of diag/errors.txt, and each body of
//               diag/error-bodies.txt in eight functions (wf_er_functions); the valid units beside them must compile
//   names       names/names.txt: a function sees the names as they are where it stands
//   references  references/references.txt: what makes a driver read a function that it holds back, references/dead_code.txt: what
//               code that can't run leaves in the object, and references/named.txt: what a function that is only named does
//
// To add a unit: a line of its file, which says what the columns are. What a driver gets wrong today is in the line's KNOWN
// column (wf_er_verdict). The suite fails when that changes, so a fix deletes it there.
#include <sys/resource.h>

// ---------------------------------------------------------------------------
// 1. The units
// ---------------------------------------------------------------------------

typedef struct WfErUnit WfErUnit;
struct WfErUnit
{
    const char* set;
    const char* name;
    // The message of both drivers or a part of it, "*" for any, "ok" for a unit that compiles, or the exit status of its program.
    const char* expected;
    // What a driver does instead today, or "".
    const char* known;
    // What buster-opt says with --opt-strict: "=" for buster-cc's message, "ok" if it compiles the unit, a part of its
    // message, or NULL if it isn't asked.
    const char* strict;
    const char* text;
    bool ask_clang;
    const char* standard; // an option, or NULL for -std=gnu17
    const char* reported; // the functions that take -O0's code at -O2, each with a space behind it, or NULL if they aren't asked for
    const char* clang_level; // what clang compiles a program with, or NULL for -O0
};

#define BUSTER_WF_ER_UNITS 8192u
static WfErUnit wf_er_units[BUSTER_WF_ER_UNITS];
static uint32_t wf_er_count;

// The functions that a body of diag/error-bodies.txt goes into, each called w. REASON is why the optimizer can't compile it,
// from its front end (before the body, in it, and after the error), from the emitter, which has no register to spare for a
// case's value, and from the last step, which has no room left for the thread-local object (as in opt/exec/late_refusal.c).
// B2 refuses only when memory runs out.
typedef struct WfErFunction WfErFunction;
struct WfErFunction
{
    const char* name;
    const char* specifier;
    const char* result;
    const char* parameter;
    const char* first;
    const char* last;
    const char* after;
    const char* reason;
};

static const WfErFunction wf_er_functions[] = {
    { "alone", "", NULL, "", "", "", "", NULL },
    { "held back", "static inline ", NULL, "", "", "", "int u(int a, int* p) { w(a, 1, p); return a; }", NULL },
    { "returning a complex value", "", "double _Complex", "", "", "", "", "a complex value" },
    { "with a complex parameter", "", NULL, ", double _Complex z", "", "", "", "a complex value" },
    { "after a complex value", "", NULL, "", "double _Complex z = a; a = z == 1.0;", "", "", "a _Complex type" },
    { "before a complex value", "", NULL, "", "", "double _Complex z = a; a = z == 1.0;", "", "a _Complex type" },
    { "with a switch that needs a register", "", NULL, "",
      "int v1 = p[1], v2 = p[2], v3 = p[3], v4 = p[4], v5 = p[5], v6 = p[6], v7 = p[7], v8 = p[8], v9 = p[9], v10 = p[10], v11 = p[11], v12 = p[12]; "
      "switch (*(long*)p) { case 1L << 32: a += 1; break; case 1L << 33: a += 2; break; case 1L << 34: a += 3; break; case 1L << 35: a += 4; }",
      "a += b + v1 + v2 + v3 + v4 + v5 + v6 + v7 + v8 + v9 + v10 + v11 + v12;", "", "a switch case outside 32 bits with every register in use" },
    { "with a large thread-local object", "", NULL, "", "static _Thread_local signed char c[(256 << 10) - 48] = { 1 }; a += c[b];", "", "", "no room for a constant" },
};

// buster-cc refuses these for want of support, and the optimizer gets them right. It writes the functions at the end of the file,
// when it knows the alignment and the binding, it has these builtins, and it doesn't push values or find a local from rsp.
static const char* const wf_er_optimizer_takes[] = {
    "int ar_late(void) __attribute__((aligned(256)))",
    "int ar_self(void) __attribute__((aligned(256)))",
    "char *p = __builtin_alloca(x);",
    "int r = id(1) + ({ goto *t[i]; in: 3; });",
    "int k = id(2) + ({ goto *(i ? &&a : &&b); a: 3; });",
};

// Errors in a function F and in the functions that go into it, and units where only some functions can be optimized (#6089). An error in a
// caller comes first, wherever B1 stops (wf_opt_codegen_word_error). Each error is an undeclared name.
typedef struct WfErOrder WfErOrder;
struct WfErOrder
{
    const char* name;
    const char* error; // what buster-opt says, or NULL if the unit compiles
    const char* cc;    // what buster-cc says where it isn't the same, since it expands a call where it stands
    const char* reported;
    const char* text;
};

static const char wf_er_order_macros[] = "#define AI static inline __attribute__((always_inline))\n"
                                         "#define ONLY inline __attribute__((always_inline))\n" // and nothing defines it but inline
                                         "#define REFUSED _Complex double z = 1; (void)z;\n"     // B1 goes no further
                                         "#define UNREAD(x) __builtin_constant_p(x)\n";          // B1 steps over it

static const WfErOrder wf_er_orders[] = {
    { "a caller and its callee", "'in_f'", "'in_g'", NULL, "AI int g(int k) { return in_g + k; }\nint f(int x) { return g(x) + in_f; }" },
    { "a caller and its later callee", "'in_f'", NULL, NULL, "AI int g(int k);\nint f(int x) { return g(x) + in_f; }\nAI int g(int k) { return in_g + k; }" },
    { "a later callee", "'in_g'", NULL, NULL, "AI int g(int k);\nint f(int x) { return g(x); }\nAI int g(int k) { return in_g + k; }" },
    { "a callee and its own callee", "'in_g'", "'in_h'", NULL, "AI int h(int k) { return in_h + k; }\nAI int g(int k) { return h(k) + in_g; }\nint f(int x) { return g(x); }" },
    { "the ends of a chain", "'in_f'", "'in_h'", NULL, "AI int h(int k) { return in_h + k; }\nAI int g(int k) { return h(k) + 1; }\nint f(int x) { return g(x) + in_f; }" },
    { "a chain of later ones", "'in_g'", "'in_h'", NULL, "AI int g(int k);\nAI int h(int k);\nint f(int x) { return g(x); }\nAI int g(int k) { return h(k) + in_g; }\nAI int h(int k) { return in_h + k; }" },
    { "two callees", "'in_g'", NULL, NULL, "AI int h(int k) { return in_h + k; }\nAI int g(int k) { return in_g + k; }\nint f(int x) { return g(x) + h(x); }" },
    { "a refused callee", "'in_g'", NULL, NULL, "AI int g(int k) { REFUSED return in_g + k; }\nint f(int x) { return g(x); }" },
    { "a caller and its refused callee", "'in_f'", NULL, NULL, "AI int g(int k) { REFUSED return in_g + k; }\nint f(int x) { return g(x) + in_f; }" },
    { "a caller and its later refused callee", "'in_f'", NULL, NULL, "AI int g(int k);\nint f(int x) { return g(x) + in_f; }\nAI int g(int k) { REFUSED return in_g + k; }" },
    { "a caller, its refused callee is valid", "'in_f'", NULL, NULL, "AI int g(int k) { REFUSED return k; }\nint f(int x) { return g(x) + in_f; }" },
    { "a callee and its own refused callee", "'in_g'", NULL, NULL, "AI int h(int k) { REFUSED return in_h + k; }\nAI int g(int k) { return h(k) + in_g; }\nint f(int x) { return g(x); }" },
    { "the ends of a chain, the last refused", "'in_f'", NULL, NULL, "AI int h(int k) { REFUSED return in_h + k; }\nAI int g(int k) { return h(k); }\nint f(int x) { return g(x) + in_f; }" },
    { "a refused callee without code of its own", "'in_g'", NULL, NULL, "ONLY int g(int k) { REFUSED return in_g + k; }\nint f(int x) { return g(x); }" },
    { "a caller and its refused callee without code of its own", "'in_f'", "'in_g'", NULL, "ONLY int g(int k) { REFUSED return in_g + k; }\nint f(int x) { return g(x) + in_f; }" },
    { "a refused caller's callee", "'in_g'", NULL, NULL, "AI int g(int k) { return in_g + k; }\nint f(int x) { REFUSED return g(x); }" },
    { "a refused caller and its callee", "'in_f'", "'in_g'", NULL, "AI int g(int k) { return in_g + k; }\nint f(int x) { REFUSED return g(x) + in_f; }" },
    { "a callee with an unread error", "'in_g'", NULL, NULL, "AI int g(int k) { return UNREAD(in_g) + k; }\nint f(int x) { return g(x); }" },
    { "a caller and its callee with an unread error", "'in_f'", "'in_g'", NULL, "AI int g(int k) { return UNREAD(in_g) + k; }\nint f(int x) { return g(x) + in_f; }" },
    { "a caller and a bare builtin in its callee", "'in_f'", "a builtin without its arguments", NULL, "AI int g(int k) { return k * __atomic_fetch_add; }\nint f(int x) { return g(x) + in_f; }" },
    { "a caller and an error that only B1 finds", "'in_f'", NULL, NULL, "AI int g(int k) { __atomic_store_n; return k; }\nint f(int x) { return g(x) + in_f; }" },
    { "a callee and a later function", "'in_g'", NULL, NULL, "AI int g(int k) { return in_g + k; }\nint f(int x) { return g(x); }\nint e(int x) { return in_e + x; }" },
    { "a callee behind a later function", "'in_g'", "'in_e'", NULL, "AI int g(int k);\nint f(int x) { return g(x); }\nint e(int x) { return in_e + x; }\nAI int g(int k) { return in_g + k; }" },
    { "a callee and an earlier function", "'in_e'", NULL, NULL, "AI int g(int k) { return in_g + k; }\nint e(int x) { return in_e + x; }\nint f(int x) { return g(x); }" },
    { "a valid refused callee", NULL, NULL, "g ", "AI int h(int k) { return k * 3; }\nAI int g(int k) { REFUSED return h(k) + 1; }\nint f(int x) { return g(x) + h(x); }\nint e(int x) { return h(x) + 1; }" },
    { "a valid later refused callee", NULL, NULL, "g ", "AI int g(int k);\nint f(int x) { return g(x); }\nint e(int x) { return x + 1; }\nAI int g(int k) { REFUSED return k; }" },
    { "a valid refused callee without code of its own", NULL, NULL, "f ", "ONLY int g(int k) { REFUSED return k; }\nint f(int x) { return g(x); }\nint e(int x) { return x + 1; }" },
    { "a valid refused caller", NULL, NULL, "f ", "AI int g(int k) { return k * 3; }\nint f(int x) { REFUSED return g(x); }\nint e(int x) { return g(x) + 1; }" },
    { "a valid callee with an unread arm", NULL, NULL, "", "AI int g(int k) { return _Generic(k, long: k + 1, int: k); }\nint f(int x) { return g(x); }" },
    { "a valid callee before a struct's body", NULL, NULL, "", "struct S;\nAI int g(struct S* p) { return p != 0; }\nstruct S { int a, b; };\nint f(struct S* p) { int x = p->a; x += g(p); return x + p->b; }" },
    { "a valid callee before a struct's body, for a refused caller", NULL, NULL, "f ", "struct S;\nAI int g(struct S* p) { return p != 0; }\nstruct S { int a, b; };\nint f(struct S* p) { REFUSED int x = p->a; x += g(p); return x + p->b; }" },
    { "a valid callee behind a struct's body", NULL, NULL, "", "struct S;\nAI int g(struct S* p);\nint f(struct S* p) { return g(p) + g(p); }\nstruct S { int a, b; };\nAI int g(struct S* p) { return p->a * p->b; }\nint e(struct S* p) { return p->b + g(p); }" },
    { "a valid callee behind a struct's body, for a refused caller", NULL, NULL, "f ", "struct S;\nAI int g(struct S* p);\nint f(struct S* p) { REFUSED return g(p) + g(p); }\nstruct S { int a, b; };\nAI int g(struct S* p) { return p->a * p->b; }\nint e(struct S* p) { return p->b + g(p); }" },
};

static void wf_er_add(WfFx* fx, WfErUnit unit)
{
    if (wf_er_count < BUSTER_WF_ER_UNITS)
    {
        wf_er_units[wf_er_count++] = unit;
    }
    else
    {
        wf_fx_fail(fx, "%s: %s: no room for another unit", unit.set, unit.name);
    }
}

// The formatted text, which lives as long as the process, as the files' do: the units point into them.
__attribute__((format(printf, 1, 2))) static const char* wf_er_format(const char* format, ...)
{
    char* text = NULL;
    va_list args;
    va_start(args, format);
    const int n = vasprintf(&text, format, args);
    va_end(args);
    return n < 0 ? "" : text;
}

// Splits LINE at its first COUNT - 1 bars, and turns \n in the last column into a newline. False if there are fewer.
static bool wf_er_columns(char* line, char** columns, uint32_t count)
{
    uint32_t n = 1u;
    columns[0] = line;
    for (char* bar = strchr(line, '|'); bar != NULL && n < count; bar = strchr(columns[n - 1u], '|'))
    {
        *bar = '\0';
        columns[n++] = bar + 1;
    }
    if (n == count)
    {
        char* to = columns[count - 1u];
        for (const char* from = to; *from != '\0'; from += 1)
        {
            const bool newline = from[0] == '\\' && from[1] == 'n';
            *to++ = newline ? '\n' : *from;
            from += newline ? 1 : 0;
        }
        *to = '\0';
    }
    return n == count;
}

// The text of src/samples/compiler's file NAME, or NULL.
static char* wf_er_read(WfFx* fx, const char* name)
{
    char path[BUSTER_WF_FX_PATH];
    wf_fx_in(fx, path, name);
    char* text = NULL;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL && fseek(fp, 0, SEEK_END) == 0)
    {
        const long size = ftell(fp);
        rewind(fp);
        text = size > 0 ? calloc(1u, (size_t)size + 1u) : NULL;
        if (text != NULL && fread(text, 1u, (size_t)size, fp) != (size_t)size)
        {
            free(text);
            text = NULL;
        }
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
    if (text == NULL)
    {
        wf_fx_fail(fx, "%s: can't be read, or is empty", path);
    }
    return text;
}

// The units of FILE: NAME|EXPECTED|KNOWN|UNIT, or NAME|UNIT if they are all EXPECTED.
static void wf_er_add_file(WfFx* fx, const char* set, const char* file, const char* expected)
{
    char* const text = wf_er_read(fx, file);
    char* rest = NULL;
    for (char* line = text != NULL ? strtok_r(text, "\n", &rest) : NULL; line != NULL; line = strtok_r(NULL, "\n", &rest))
    {
        char* columns[4] = { line };
        const uint32_t count = expected != NULL ? 2u : 4u;
        if (line[0] == '#')
        {
            // A comment.
        }
        else if (!wf_er_columns(line, columns, count))
        {
            wf_fx_fail(fx, "%s: a line without %u columns: %s", file, count, line);
        }
        else
        {
            const bool own = expected == NULL;
            wf_er_add(fx, (WfErUnit){ set, columns[0], own ? columns[1] : expected, own ? columns[2] : "", NULL, columns[count - 1u], own, NULL, NULL, NULL });
        }
    }
}

// The function F with the STATEMENTS, which returns RESULT.
static const char* wf_er_function(const WfErFunction* f, const char* declarations, const char* result, const char* statements)
{
    const bool returns = strcmp(result, "void") != 0;
    return wf_er_format("%s\n%s%s w(int a, int b, int* p%s)\n{\n    %s\n    %s\n    %s\n    %s\n}\n%s\n", declarations, f->specifier,
                        f->result != NULL ? f->result : result, f->parameter, f->first, statements, f->last, returns ? "return a;" : "", f->after);
}

// Each body of diag/error-bodies.txt in each function: both drivers must find the error, and --opt-strict must not report its
// refusal instead. And a valid body in each: without an error, --opt-strict still refuses the function, for the reason that
// its row gives. A stage that learns to compile one needs another function here, or nothing tests its refusals any more.
static void wf_er_add_bodies(WfFx* fx)
{
    char* const text = wf_er_read(fx, "diag/error-bodies.txt");
    char* rest = NULL;
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_er_functions); i += 1u)
    {
        const WfErFunction* const f = &wf_er_functions[i];
        const char* const strict = f->reason != NULL ? wf_er_format("--opt-strict: 'w' can't be optimized: %s", f->reason) : "ok";
        wf_er_add(fx, (WfErUnit){ "a valid body", f->name, "ok", "", strict, wf_er_function(f, "", "int", "b += *p;"), true, NULL, NULL, NULL });
    }
    for (char* line = text != NULL ? strtok_r(text, "\n", &rest) : NULL; line != NULL; line = strtok_r(NULL, "\n", &rest))
    {
        char* columns[5] = { line };
        if (line[0] == '#')
        {
            // A comment.
        }
        else if (!wf_er_columns(line, columns, 5u))
        {
            wf_fx_fail(fx, "diag/error-bodies.txt: a line without 5 columns: %s", line);
        }
        else
        {
            for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_er_functions); i += 1u)
            {
                const WfErFunction* const f = &wf_er_functions[i];
                // A function that returns a complex value can't be one that returns nothing.
                if (f->result == NULL || strcmp(columns[2], "void") != 0)
                {
                    wf_er_add(fx, (WfErUnit){ columns[0], f->name, columns[1], "", "=", wf_er_function(f, columns[3], columns[2], columns[4]), i == 0u, NULL, NULL, NULL });
                }
            }
        }
    }
}

static void wf_er_add_orders(WfFx* fx)
{
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_er_orders); i += 1u)
    {
        const WfErOrder* const o = &wf_er_orders[i];
        const char* const refused = o->reported != NULL && o->reported[0] != '\0'
                                        ? wf_er_format("--opt-strict: '%.*s' can't be optimized", (int)strcspn(o->reported, " "), o->reported)
                                        : "ok";
        wf_er_add(fx, (WfErUnit){ "order of errors", o->name, o->error != NULL ? o->error : "ok", o->cc != NULL ? wf_er_format("cc refuses: %s", o->cc) : "",
                                  o->error != NULL ? o->error : refused, wf_er_format("%s%s\n", wf_er_order_macros, o->text), true, NULL, o->reported, NULL });
    }
}

// Whether the optimizer compiles a unit with TEXT, which buster-cc refuses. Counts it in TAKEN.
static bool wf_er_optimizer_does(const char* text, uint32_t* taken)
{
    bool takes = false;
    for (uint32_t t = 0u; t < BUSTER_WF_FX_COUNT(wf_er_optimizer_takes); t += 1u)
    {
        takes = takes || strstr(text, wf_er_optimizer_takes[t]) != NULL;
    }
    *taken += takes ? 1u : 0u;
    return takes;
}

// Units of another suite's table that buster-cc refuses, which that suite checks. clang takes some of them.
static void wf_er_add_refused(WfFx* fx, const char* set, const char* const* texts, uint32_t count, uint32_t* taken)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        wf_er_add(fx, (WfErUnit){ set, wf_er_format("%u", i + 1u), "*", wf_er_optimizer_does(texts[i], taken) ? "opt accepts" : "", NULL, texts[i], false, NULL, NULL, NULL });
    }
}

// The rows of the values suite's tables: what buster-cc must refuse, and what must compile beside it. That suite asks clang.
static void wf_er_add_values(WfFx* fx, uint32_t* taken)
{
    for (uint32_t g = 0u; g < BUSTER_WF_FX_COUNT(wf_vl_groups); g += 1u)
    {
        const WfVlGroup* const group = &wf_vl_groups[g];
        for (uint32_t i = 0u; i < group->count; i += 1u)
        {
            const WfVlRow* const row = &group->rows[i];
            const bool takes = !row->compiles && wf_er_optimizer_does(row->text, taken);
            const char* const expected = row->compiles ? "ok" : row->message != NULL ? row->message : "*";
            const char* const known = takes ? "opt accepts" : "";
            wf_er_add(fx, (WfErUnit){ group->name, wf_er_format("%u", i + 1u), expected, known, row->compiles || known[0] != '\0' || group->unoptimized ? NULL : "=",
                                      wf_er_format("%s%s%s", group->prefix != NULL ? group->prefix : "", row->text, group->suffix != NULL ? group->suffix : "\n"), false, group->standard, NULL, NULL });
        }
    }
}

// ---------------------------------------------------------------------------
// 2. The judge
// ---------------------------------------------------------------------------

enum WfErOutcome
{
    WF_ER_REFUSES,
    WF_ER_ACCEPTS,
    WF_ER_CRASHES,
    WF_ER_FAILS,
};

typedef struct WfErSaid WfErSaid;
struct WfErSaid
{
    enum WfErOutcome outcome;
    int rc;
    char message[2048];
};

enum WfErVerdict
{
    WF_ER_WRONG,
    WF_ER_RIGHT,
    WF_ER_KNOWN,       // wrong, exactly as its KNOWN column says
    WF_ER_UNQUALIFIED, // its KNOWN column says that the result varies from run to run
};

// A refusal is exit 1, a message and no object. A crash is neither that nor an accepted unit, and a time limit isn't a crash.
static enum WfErOutcome wf_er_outcome(int rc, bool object, const char* message)
{
    enum WfErOutcome outcome = WF_ER_FAILS;
    if (rc == 0 && object)
    {
        outcome = WF_ER_ACCEPTS;
    }
    else if (rc == 1 && !object && message[0] != '\0')
    {
        outcome = WF_ER_REFUSES;
    }
    else if (rc > 128 && rc != 128 + SIGALRM)
    {
        outcome = WF_ER_CRASHES;
    }
    return outcome;
}

// What DRIVER says of SRC. LEVEL and STRICT are options or NULL.
static WfErSaid wf_er_ask(WfFx* fx, const char* driver, const char* standard, const char* level, const char* strict, const char* src, const char* obj)
{
    WfErSaid said = { .outcome = WF_ER_FAILS };
    char text[4096] = { 0 };
    (void)unlink(obj);
    said.rc = BUSTER_WF_FX_RUN(NULL, fx->log, driver, standard != NULL ? standard : "-std=gnu17", "-c", src, "-o", obj, level, strict);
    FILE* const fp = fopen(fx->log, "r");
    if (fp != NULL)
    {
        (void)!fread(text, 1u, sizeof(text) - 1u, fp);
        fclose(fp);
    }
    // Keep the line for comparison between drivers. A failure without a confirmed line keeps the
    // original "wavefront [opt] compile failed (FILE): MESSAGE".
    const char* const failed = strstr(text, " failed (");
    const char* const message = failed != NULL ? strstr(failed, "): ") : NULL;
    const size_t n = strlen(src);
    uint32_t line = 0u;
    int end = 0;
    const bool located = strncmp(text, src, n) == 0 && sscanf(text + n, ":%u: error: %n", &line, &end) == 1 && line > 0u && end > 0 && text[n + end] != '\0';
    snprintf(said.message, sizeof(said.message), "%s", located ? text + n : message != NULL ? message + 3 : "");
    said.message[strcspn(said.message, "\n")] = '\0';
    said.outcome = wf_er_outcome(said.rc, wf_path_exists(obj), said.message);
    return said;
}

// What KNOWN says of DRIVER, "cc", "opt" or "clang": copies it to WHAT, without its name. The items end at a comma.
static bool wf_er_known(const char* known, const char* driver, char what[static 256])
{
    const size_t n = strlen(driver);
    bool found = false;
    for (const char* item = known; item != NULL && !found; item = strchr(item, ','))
    {
        item += strspn(item, ", ");
        found = strncmp(item, driver, n) == 0 && item[n] == ' ';
        snprintf(what, 256u, "%.*s", found ? (int)strcspn(item + n + 1u, ",") : 0, found ? item + n + 1u : "");
    }
    return found;
}

// Whether a unit that expects EXPECTED compiles.
static bool wf_er_compiles(const char* expected)
{
    return strcmp(expected, "ok") == 0 || (expected[0] >= '0' && expected[0] <= '9');
}

// What DRIVER says of a unit, against its line. KNOWN has one word for each driver: `accepts`, `crashes` or `refuses: MESSAGE`
// for a result that is always the same, and `varies` if it crashes in one run and accepts the unit in the next. A program that is
// `unlinked` compiles, but needs a name that nobody has (wf_er_link).
static enum WfErVerdict wf_er_verdict(const char* expected, const char* known, const char* driver, const WfErSaid* said)
{
    static const char refuses[] = "refuses: ";
    char word[256];
    enum WfErVerdict verdict = WF_ER_WRONG;
    if (!wf_er_known(known, driver, word))
    {
        const bool refused = said->outcome == WF_ER_REFUSES && (strcmp(expected, "*") == 0 || strstr(said->message, expected) != NULL);
        verdict = (wf_er_compiles(expected) ? said->outcome == WF_ER_ACCEPTS : refused) ? WF_ER_RIGHT : WF_ER_WRONG;
    }
    else if (strcmp(word, "unlinked") == 0)
    {
        verdict = said->outcome == WF_ER_ACCEPTS ? WF_ER_RIGHT : WF_ER_WRONG;
    }
    else if (strcmp(word, "varies") == 0)
    {
        verdict = said->outcome == WF_ER_ACCEPTS || said->outcome == WF_ER_CRASHES ? WF_ER_UNQUALIFIED : WF_ER_WRONG;
    }
    else if (strncmp(word, refuses, sizeof(refuses) - 1u) == 0)
    {
        verdict = said->outcome == WF_ER_REFUSES && strstr(said->message, word + sizeof(refuses) - 1u) != NULL ? WF_ER_KNOWN : WF_ER_WRONG;
    }
    else if ((strcmp(word, "accepts") == 0 && said->outcome == WF_ER_ACCEPTS) || (strcmp(word, "crashes") == 0 && said->outcome == WF_ER_CRASHES))
    {
        verdict = WF_ER_KNOWN;
    }
    return verdict;
}

// The judge's own test: results that no driver has to give, and the verdict on what buster-opt says of them.
typedef struct WfErVerdictCase WfErVerdictCase;
struct WfErVerdictCase
{
    const char* expected;
    const char* known;
    int rc;
    bool object;
    const char* message;
    enum WfErVerdict verdict;
};

static const WfErVerdictCase wf_er_verdict_cases[] = {
    // A unit to refuse: with its message, and with nothing left behind.
    { "no name", "", 1, false, "line 1: no name x", WF_ER_RIGHT },
    { "*", "", 1, false, "line 1: no name x", WF_ER_RIGHT },
    { "no name", "", 1, false, "line 1: no type x", WF_ER_WRONG },
    { "*", "", 1, false, "", WF_ER_WRONG },
    { "*", "", 1, true, "line 1: no name x", WF_ER_WRONG },
    { "*", "", 2, false, "line 1: no name x", WF_ER_WRONG },
    { "*", "", 0, true, "", WF_ER_WRONG },
    { "*", "", 128 + SIGSEGV, false, "", WF_ER_WRONG },
    { "*", "", 128 + SIGSEGV, false, "line 1: no name x", WF_ER_WRONG },
    { "*", "", 128 + SIGALRM, false, "", WF_ER_WRONG },
    // A unit to compile.
    { "ok", "", 0, true, "", WF_ER_RIGHT },
    { "7", "", 0, true, "", WF_ER_RIGHT },
    { "ok", "", 0, false, "", WF_ER_WRONG },
    { "ok", "", 1, false, "line 1: no name x", WF_ER_WRONG },
    { "ok", "", 128 + SIGSEGV, false, "", WF_ER_WRONG },
    // Known: that very result and no other. The last of each is a fix.
    { "*", "cc accepts, opt accepts, #1", 0, true, "", WF_ER_KNOWN },
    { "*", "cc accepts, opt accepts, #1", 0, false, "", WF_ER_WRONG },
    { "*", "cc accepts, opt accepts, #1", 128 + SIGSEGV, false, "", WF_ER_WRONG },
    { "*", "cc accepts, opt accepts, #1", 1, false, "line 1: no name x", WF_ER_WRONG },
    { "*", "cc accepts, opt crashes, #1", 128 + SIGSEGV, false, "", WF_ER_KNOWN },
    { "*", "cc accepts, opt crashes, #1", 128 + SIGALRM, false, "", WF_ER_WRONG },
    { "*", "cc accepts, opt crashes, #1", 0, true, "", WF_ER_WRONG },
    { "*", "cc accepts, opt crashes, #1", 1, false, "line 1: no name x", WF_ER_WRONG },
    { "7", "opt refuses: too few, #1", 1, false, "line 1: too few arguments", WF_ER_KNOWN },
    { "7", "opt refuses: too few, #1", 1, false, "line 1: too many arguments", WF_ER_WRONG },
    { "7", "opt refuses: too few, #1", 128 + SIGSEGV, false, "", WF_ER_WRONG },
    { "7", "opt refuses: too few, #1", 0, true, "", WF_ER_WRONG },
    // Known not to link, which says nothing against the driver's own run.
    { "7", "opt unlinked, #1", 0, true, "", WF_ER_RIGHT },
    { "7", "opt unlinked, #1", 1, false, "line 1: no name x", WF_ER_WRONG },
    { "7", "opt unlinked, #1", 128 + SIGSEGV, false, "", WF_ER_WRONG },
    // Known to vary: neither result counts as right, and anything else fails.
    { "*", "cc accepts, opt varies, #1", 0, true, "", WF_ER_UNQUALIFIED },
    { "*", "cc accepts, opt varies, #1", 128 + SIGSEGV, false, "", WF_ER_UNQUALIFIED },
    { "*", "cc accepts, opt varies, #1", 128 + SIGALRM, false, "", WF_ER_WRONG },
    { "*", "cc accepts, opt varies, #1", 1, false, "line 1: no name x", WF_ER_WRONG },
    // The other driver's word doesn't count, nor does a word that KNOWN doesn't have.
    { "*", "cc accepts, #1", 0, true, "", WF_ER_WRONG },
    { "*", "cc accepts, #1", 1, false, "line 1: no name x", WF_ER_RIGHT },
    { "*", "opt accepts or crashes, #1", 0, true, "", WF_ER_WRONG },
    { "*", "opt accepts or crashes, #1", 128 + SIGSEGV, false, "", WF_ER_WRONG },
};

// The functions that the report LOG gives -O0's code, each with a space behind it. False if the report can't be read to its end or there
// is no room for them all: that is no empty report.
static bool wf_er_fallbacks(const char* log, char* names, size_t size)
{
    static const char ending[] = "' takes -O0's code: ";
    char text[8192];
    FILE* const fp = fopen(log, "r");
    const size_t n = fp != NULL ? fread(text, 1u, sizeof(text), fp) : sizeof(text);
    bool whole = n < sizeof(text) && ferror(fp) == 0;
    size_t used = 0u;
    if (fp != NULL)
    {
        fclose(fp);
    }
    text[whole ? n : 0u] = '\0';
    names[0] = '\0';
    for (const char* end = strstr(text, ending); end != NULL && whole; end = strstr(end + 1, ending))
    {
        const char* start = end;
        while (start > text && start[-1] != '\'')
        {
            start -= 1;
        }
        const int m = snprintf(names + used, size - used, "%.*s ", (int)(end - start), start);
        whole = m > 0 && (size_t)m < size - used;
        used += whole ? (size_t)m : 0u;
    }
    return whole;
}

// The reader of reports, on ones that it must take, and on ones that it must not: a missing one, one longer than its buffer, and more names
// than there is room for.
static void wf_er_test_reports(WfFx* fx)
{
    static const char line[] = "buster-opt: 'g' takes -O0's code: a _Complex type\n";
    char path[BUSTER_WF_FX_PATH];
    char names[16];
    char text[sizeof(line) * 160u] = { 0 };
    wf_fx_out(fx, path, "report-control");
    (void)unlink(path);
    if (wf_er_fallbacks(path, names, sizeof(names)))
    {
        wf_fx_fail(fx, "the reader of reports takes a missing one for an empty one");
    }
    for (uint32_t lines = 0u; lines <= 160u; lines += lines < 9u ? 1u : 151u)
    {
        const bool fits = lines < 8u; // two bytes each, in 16 with the last one's zero
        text[0] = '\0';
        for (uint32_t i = 0u; i < lines; i += 1u)
        {
            memcpy(text + i * (sizeof(line) - 1u), line, sizeof(line));
        }
        wf_fx_need(fx, wf_write_text(path, text) ? 0 : 1, "writing a report");
        const bool whole = wf_er_fallbacks(path, names, sizeof(names));
        if (whole != fits || (whole && strlen(names) != lines * 2u))
        {
            wf_fx_fail(fx, "the reader of reports finds `%s` in one with %u functions, and says it is %s", names, lines, whole ? "whole" : "cut");
        }
    }
}

static void wf_er_test_verdicts(WfFx* fx)
{
    static const char* const verdicts[] = { "wrong", "right", "known", "unqualified" };
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_er_verdict_cases); i += 1u)
    {
        const WfErVerdictCase* const c = &wf_er_verdict_cases[i];
        WfErSaid said = { .outcome = wf_er_outcome(c->rc, c->object, c->message), .rc = c->rc };
        snprintf(said.message, sizeof(said.message), "%s", c->message);
        const enum WfErVerdict verdict = wf_er_verdict(c->expected, c->known, "opt", &said);
        if (verdict != c->verdict)
        {
            wf_fx_fail(fx, "the judge: expected `%s`, KNOWN `%s`, exit %d, %s object, message `%s`: %s, not %s", c->expected, c->known, c->rc, c->object ? "an" : "no", c->message,
                       verdicts[verdict], verdicts[c->verdict]);
        }
    }
}

// Reports what DRIVER says of UNIT. Returns whether it is right.
static bool wf_er_judge(WfFx* fx, const WfErUnit* unit, const char* driver, const WfErSaid* said)
{
    static const char* const words[] = { "refuses", "accepts", "crashes on", "fails on" };
    const enum WfErVerdict verdict = wf_er_verdict(unit->expected, unit->known, driver, said);
    if (verdict == WF_ER_WRONG)
    {
        char known[256];
        const bool listed = wf_er_known(unit->known, driver, known);
        const char* const expected = wf_er_compiles(unit->expected) ? "It must compile:" : "It must refuse it with";
        wf_fx_fail(fx, "%s: %s: %s %s it (exit %d%s%s). %s `%s`:\n%s", unit->set, unit->name, driver, words[said->outcome], said->rc, said->message[0] != '\0' ? ": " : "",
                   said->message, listed ? "If that is a fix, delete what its KNOWN column says:" : expected, listed ? known : unit->expected, unit->text);
    }
    else if (verdict == WF_ER_UNQUALIFIED)
    {
        // The self gate prints these lines (wf_gate_self), so each run's result is on record.
        printf("not qualified: %s: %s: %s %s it (exit %d)\n", unit->set, unit->name, driver, words[said->outcome], said->rc);
    }
    return verdict == WF_ER_RIGHT;
}

// Runs the unit's program and compares its exit status.
static void wf_er_program(WfFx* fx, const WfErUnit* unit, const char* driver, const char* exe)
{
    const int want = atoi(unit->expected);
    const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, exe);
    if (rc != want)
    {
        wf_fx_fail(fx, "%s: %s: the program from %s exits with %d, not %d:\n%s", unit->set, unit->name, driver, rc, want, unit->text);
    }
}

// Compares the functions that --opt-report gives -O0's code with the unit's. The object has to be a new one.
static void wf_er_reported(WfFx* fx, const WfErUnit* unit, const char* src, const char* obj)
{
    char names[256];
    (void)unlink(obj);
    const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->extra, "-O2", "--opt-report", "-c", src, "-o", obj);
    const bool read = wf_er_fallbacks(fx->log, names, sizeof(names));
    if (rc != 0 || !read || !wf_path_exists(obj) || strcmp(names, unit->reported) != 0)
    {
        wf_fx_fail(fx, "%s: %s: opt --opt-report exits with %d, leaves %s object, and has -O0's code for `%s`%s, not `%s`:\n%s", unit->set, unit->name, rc, wf_path_exists(obj) ? "an" : "no",
                   names, read ? "" : " in a report that can't be read whole", unit->reported, unit->text);
    }
}

// Links UNIT's object OBJ, which DRIVER has made, to the program EXE. Returns whether it is there to be run. One that its line says is
// `unlinked` must not link.
static bool wf_er_link(WfFx* fx, const WfErUnit* unit, const char* driver, const char* obj, const char* exe)
{
    char word[256];
    const bool unlinked = wf_er_known(unit->known, driver, word) && strcmp(word, "unlinked") == 0;
    const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-no-pie", obj, "-o", exe);
    if (unlinked && rc == 0)
    {
        wf_fx_fail(fx, "%s: %s: %s's object links, and its line says that it doesn't:\n%s", unit->set, unit->name, driver, unit->text);
    }
    return !unlinked && wf_fx_need(fx, rc, "linking a unit");
}

// Asks clang and both drivers of every WORKERS-th unit.
static void wf_er_worker(WfFx* fx, const void* data, uint32_t worker, uint32_t workers)
{
    static const char* const names[2] = { "cc", "opt" };
    const char* const drivers[2] = { fx->cc, fx->extra };
    char src[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH], exe[BUSTER_WF_FX_PATH];
    (void)data; // the units are in wf_er_units
    wf_fx_out(fx, src, "unit-%u.c", worker);
    wf_fx_out(fx, obj, "unit-%u.o", worker);
    wf_fx_out(fx, exe, "unit-%u", worker);
    for (uint32_t i = worker; i < wf_er_count; i += workers)
    {
        const WfErUnit* const unit = &wf_er_units[i];
        const bool program = unit->expected[0] >= '0' && unit->expected[0] <= '9';
        const bool compiles = wf_er_compiles(unit->expected);
        WfErSaid said[2];
        bool plain[2];
        char other[256];
        wf_fx_need(fx, wf_write_text(src, unit->text) ? 0 : 1, "writing a unit");
        if (unit->ask_clang && !wf_er_known(unit->known, "clang", other))
        {
            const int rc = program ? BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=gnu17", "-w", src, "-o", exe, unit->clang_level)
                                   : BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-std=gnu17", "-w", "-fsyntax-only", src);
            if (compiles ? rc != 0 : !wf_fx_exited_refusing(rc))
            {
                wf_fx_fail(fx, "%s: %s: clang %s it (exit %d):\n%s", unit->set, unit->name, compiles ? "refuses" : "doesn't refuse", rc, unit->text);
            }
            else if (program)
            {
                wf_er_program(fx, unit, "clang", exe);
            }
        }
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            said[d] = wf_er_ask(fx, drivers[d], unit->standard, d != 0u ? "-O2" : NULL, NULL, src, obj);
            plain[d] = wf_er_judge(fx, unit, names[d], &said[d]);
            if (plain[d] && program && wf_er_link(fx, unit, names[d], obj, exe))
            {
                wf_er_program(fx, unit, names[d], exe);
            }
        }
        if (plain[0] && plain[1] && !compiles && strcmp(said[0].message, said[1].message) != 0)
        {
            wf_fx_fail(fx, "%s: %s: cc says `%s`, opt `%s`:\n%s", unit->set, unit->name, said[0].message, said[1].message, unit->text);
        }
        if (unit->strict != NULL)
        {
            const WfErSaid strict = wf_er_ask(fx, fx->extra, unit->standard, "-O2", "--opt-strict", src, obj);
            const bool same = strcmp(unit->strict, "=") == 0;
            const bool right = strcmp(unit->strict, "ok") == 0 ? strict.outcome == WF_ER_ACCEPTS
                               : strict.outcome != WF_ER_REFUSES ? false
                               : same                            ? strcmp(strict.message, said[0].message) == 0
                                                                 : strstr(strict.message, unit->strict) != NULL;
            if (!right)
            {
                wf_fx_fail(fx, "%s: %s: opt --opt-strict exits with %d and says `%s`, not `%s`:\n%s", unit->set, unit->name, strict.rc, strict.message,
                           same ? said[0].message : unit->strict, unit->text);
            }
        }
        if (unit->reported != NULL)
        {
            wf_er_reported(fx, unit, src, obj);
        }
    }
}

// ---------------------------------------------------------------------------
// 3. The suites
// ---------------------------------------------------------------------------

static void wf_er_run(WfFx* fx, const char* suite)
{
    uint32_t known = 0u;
    uint32_t varies = 0u;
    uint32_t valid = 0u;
    wf_er_test_verdicts(fx);
    wf_er_test_reports(fx);
    if (fx->extra[0] == '\0')
    {
        wf_fx_fail(fx, "--fixture %s compares BUSTER_WF_CC with a buster-opt, the argument after clang", suite);
    }
    else
    {
        // A crash is a result here and leaves no core file.
        const struct rlimit none = { 0u, 0u };
        (void)setrlimit(RLIMIT_CORE, &none);
        wf_fx_split(fx, suite, wf_er_worker, NULL);
    }
    for (uint32_t i = 0u; i < wf_er_count; i += 1u)
    {
        const WfErUnit* const unit = &wf_er_units[i];
        known += unit->known[0] != '\0' ? 1u : 0u;
        varies += strstr(unit->known, " varies") != NULL ? 1u : 0u;
        valid += wf_er_compiles(unit->expected) ? 1u : 0u;
    }
    printf("%s: %u failures over %u units that both drivers must refuse alike and %u that both must compile. KNOWN has %u of them, and %u of those aren't qualified\n", suite, fx->bad,
           wf_er_count - valid, valid, known, varies);
}

// Writes a unit with N functions, each of which takes an always_inline one from the other side of the N * 2 declarations that change something: from
// behind them, or from in front. Its program ends with 0.
static bool wf_er_put_distant(const char* path, uint32_t n, bool behind, bool refused)
{
    FILE* const out = fopen(path, "w");
    bool ok = out != NULL;
    if (ok)
    {
        const char* const first = refused ? "REFUSED " : "";
        fputs(wf_er_order_macros, out);
        for (uint32_t k = 0u; k < n && !behind; k += 1u)
        {
            fprintf(out, "struct S%u; extern int a%u[]; int g%u(); AI int h%u(struct S%u* p) { return (p != 0) + a%u[0] + g%u(%u); }\n", k, k, k, k, k, k, k, k);
        }
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            if (behind)
            {
                fprintf(out, "struct S%u; extern int a%u[]; int g%u(); AI int h%u(struct S%u* p); int f%u(struct S%u* p) { %sreturn h%u(p) + g%u(%u) + (a%u != 0); }\n", k, k, k, k, k, k, k, first, k, k, k, k);
            }
            fprintf(out, "struct S%u { int x, y; }; int a%u[2] = { 1, 2 }; int g%u(int v) { return v + 2; }\n", k, k, k);
            if (!behind)
            {
                fprintf(out, "int f%u(struct S%u* p) { %sreturn p->x + h%u(p) + p->y + (int)sizeof a%u; }\n", k, k, first, k, k);
            }
        }
        for (uint32_t k = 0u; k < n && behind; k += 1u)
        {
            fprintf(out, "AI int h%u(struct S%u* p) { return p->x * (int)(sizeof a%u / sizeof(int)) + p->y + a%u[1]; }\n", k, k, k, k);
        }
        fputs("int main(void)\n{\n    int bad = 0;\n", out);
        for (uint32_t k = 0u; k < n; k += 1u)
        {
            fprintf(out, "    bad |= f%u(&(struct S%u){ 3, 4 }) != %u;\n", k, k, k + (behind ? 15u : 19u));
        }
        fputs("    return bad;\n}\n", out);
        ok = fclose(out) == 0;
    }
    return ok;
}

// Units with other histories of the same names: TEXT, or the one of wf_er_put_distant for so many FUNCTIONS.
typedef struct WfErHistory WfErHistory;
struct WfErHistory
{
    const char* text;
    uint32_t functions;
    bool behind;
};

static const WfErHistory wf_er_histories[] = {
    { NULL, 300u, true },                         // a large log of changes
    { "int f0(int x) { return x; }", 0u, false }, // and none
    { "struct S0 { int x, y; };\nint a0[2] = { 1, 2 };\nint g0(int v) { return v + 2; }\nint f0(struct S0* p) { return p->x + a0[1] + g0(p->y); }", 0u, false },
    { NULL, 300u, false },
    { "int f0(int S0, int a0, int g0) { return S0 + a0 + g0; }\nstruct S0 { int x; };\nlong a0(struct S0* p) { return p->x; }", 0u, false },
    // The same members, and the other half of them is volatile: a load that isn't goes into an addition.
    { "struct S0 { volatile int a0; int g0; struct { int q; volatile int u; }; };\n"
      "int f0(struct S0* p) { return p->a0 + p->a0 + p->g0 + p->g0 + p->q + p->q + p->u + p->u; }",
      0u, false },
    { "struct S0 { int a0; volatile int g0; struct { volatile int q; int u; }; };\n"
      "int f0(struct S0* p) { return p->a0 + p->a0 + p->g0 + p->g0 + p->q + p->q + p->u + p->u; }",
      0u, false },
    // What a constant relied on, and the objects with a value: `w0` isn't null in one unit and weak in the next, and `c0` has a value in one.
    { "extern int w0, k0;\nconst int c0 = 4;\nint* const e0 = &w0;\nint s0 = &w0 != 0, r0 = c0 + (&k0 != 0) + (e0 != 0);\n"
      "int f0(void) { const int n = c0 + 1; static int t = n; return t; }",
      0u, false },
    { "extern int w0 __attribute__((weak));\nextern const int c0;\nconst int* r0 = &c0;\nint* s0 = &w0;", 0u, false },
    { "_Pragma(\"weak k0\") extern int k0;\nint* q0 = &k0;\nint t0 = __builtin_popcount(7) + sizeof(struct S0 { int a; });", 0u, false },
};

// What B1 and the log of names have of one unit may not reach the next that the same process compiles: the valid orders and the histories, one
// after the other and then backwards, give the objects that they give alone.
static void wf_er_together(WfFx* fx)
{
    enum
    {
        ORDERS = BUSTER_WF_FX_COUNT(wf_er_orders),
        UNITS = ORDERS + BUSTER_WF_FX_COUNT(wf_er_histories),
    };
    char names[UNITS][32];
    const char* command[UNITS + 4u] = { fx->extra, "-O2", "-c" };
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < UNITS; i += 1u)
    {
        const WfErHistory* const history = i >= ORDERS ? &wf_er_histories[i - ORDERS] : NULL;
        if (history != NULL || wf_er_orders[i].error == NULL)
        {
            char src[BUSTER_WF_FX_PATH], alone[BUSTER_WF_FX_PATH];
            const char* const body = history != NULL ? history->text : wf_er_orders[i].text;
            snprintf(names[count], sizeof(names[count]), "together-%u.c", count);
            wf_fx_out(fx, src, "%s", names[count]);
            wf_fx_out(fx, alone, "together-%u.alone", count);
            (void)unlink(alone);
            const bool written = body != NULL ? wf_write_text(src, wf_er_format("%s%s\n", wf_er_order_macros, body)) : wf_er_put_distant(src, history->functions, history->behind, false);
            wf_fx_need(fx, written ? 0 : 1, "writing a unit");
            wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->extra, "-O2", "-c", names[count], "-o", alone), "compiling a unit alone");
            count += 1u;
        }
    }
    for (uint32_t backwards = 0u; backwards < 2u; backwards += 1u)
    {
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            char obj[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, obj, "together-%u.o", i);
            (void)unlink(obj);
            command[3u + i] = names[backwards != 0u ? count - 1u - i : i];
        }
        command[3u + count] = NULL;
        const int rc = wf_run_proc((char* const*)command, fx->out, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT);
        wf_fx_need(fx, rc, "compiling units together");
        for (uint32_t i = 0u; i < count && rc == 0; i += 1u)
        {
            char obj[BUSTER_WF_FX_PATH], alone[BUSTER_WF_FX_PATH];
            wf_fx_out(fx, obj, "together-%u.o", i);
            wf_fx_out(fx, alone, "together-%u.alone", i);
            if (!wf_files_equal(obj, alone))
            {
                wf_fx_fail(fx, "%s has another object alone than among %u units in one process%s", names[i], count, backwards != 0u ? ", backwards" : "");
            }
        }
    }
}

// The first diagnostic alone cannot tell an omitted error from a cascade. Compare the
// complete output, and start with stale files so a successful replay cannot hide a leak.
static void wf_er_multiple(WfFx* fx, const char* what, const char* text, const char* expected)
{
    wf_dr_write(fx, "multi.c", text);
    wf_dr_write(fx, "multi.expected", expected);
    const char* const drivers[] = { fx->cc, fx->extra };
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(drivers); i += 1u)
    {
        wf_dr_write(fx, "multi.d", "stale\n");
        wf_dr_write(fx, "multi.o", "stale\n");
        const int rc = wf_dr_run(fx, drivers[i], "", "%s -c multi.c -MMD -o multi.o", i == 0u ? "-O0" : "-O2");
        if (rc != 1 || !wf_files_equal(fx->log, wf_dr_at(fx, "multi.expected")))
        {
            wf_fx_fail(fx, "%s, %s: expected exit 1 and\n%sbut got exit %d and", wf_dr_name(drivers[i]), what, expected, rc);
            wf_fx_print_file(fx->log);
        }
        wf_dr_need_absent(fx, what, "multi.o");
        wf_dr_need_absent(fx, what, "multi.d");
    }
}

static void wf_er_recovery(WfFx* fx)
{
    wf_er_multiple(fx, "issue example", "struct point { int x,y; };\n\nint sum(struct point p)\n{\n    return p.x + p.z;\n}\n\nint twice(int n)\n{\n    return 2 * m;\n}\n",
                   "multi.c:5: error: no member named 'z'\n"
                   "multi.c:10: error: use of undeclared identifier 'm'\n");
    wf_er_multiple(fx, "repeated name", "void f(void) {\n  u = 1;\n}\nvoid g(void) {\n  u = 2;\n}\n",
                   "multi.c:2: error: use of undeclared identifier 'u'\n"
                   "multi.c:5: error: use of undeclared identifier 'u'\n");
    wf_er_multiple(fx, "same line", "void f(void) { int i = 1; x = i; y = i; }\n",
                   "multi.c:1: error: use of undeclared identifier 'x'\n"
                   "multi.c:1: error: use of undeclared identifier 'y'\n");
    wf_er_multiple(fx, "initializers", "int f(void) {\n  int x = nope;\n  int y = x + missing;\n  return x + y;\n}\nint g(void) { return f(); }\n",
                   "multi.c:2: error: use of undeclared identifier 'nope'\n"
                   "multi.c:3: error: use of undeclared identifier 'missing'\n");
    wf_er_multiple(fx, "lost declaration", "struct S;\nvoid f(void) {\n  struct S x;\n  x;\n  y = 2;\n}\n",
                   "multi.c:3: error: a variable has an incomplete struct or union type\n"
                   "multi.c:5: error: use of undeclared identifier 'y'\n");
    wf_er_multiple(fx, "token pair first", "foo_t x;\nint 3;\nint g(void) { return later; }\n",
                   "multi.c:2: error: unexpected '3' after 'int'\n"
                   "multi.c:1: error: unknown type name 'foo_t'\n"
                   "multi.c:3: error: use of undeclared identifier 'later'\n");
    wf_er_multiple(fx, "macro and skipped branch", "#define M missing\r\n#if 0\r\nint hidden(void) { return ghost; }\r\n#else\r\nint f(void) { return M; }\r\n#endif\r\nint g(void) { return other; }",
                   "multi.c:5: error: use of undeclared identifier 'missing'\n"
                   "multi.c:7: error: use of undeclared identifier 'other'\n");
    wf_er_multiple(fx, "comments and literals", "void f(void) {\n  char *s = \"};(\";\n  /* x;\n  } */ x = 1; // y; {\n  y = ';';\n}\n",
                   "multi.c:4: error: use of undeclared identifier 'x'\n"
                   "multi.c:5: error: use of undeclared identifier 'y'\n");
    wf_er_multiple(fx, "label and branches", "int f(int x) {\n  goto end;\n  if (x) return abc;\n  else return def;\nend:\n  return ghi;\n}\n",
                   "multi.c:3: error: use of undeclared identifier 'abc'\n"
                   "multi.c:4: error: use of undeclared identifier 'def'\n"
                   "multi.c:6: error: use of undeclared identifier 'ghi'\n");
    wf_er_multiple(fx, "directive", "#bogus\n#error test\nint f(void) { return a; }\n",
                   "multi.c:1: error: invalid preprocessing directive '#bogus'\n"
                   "multi.c:2: error: #error directive\n"
                   "multi.c:3: error: use of undeclared identifier 'a'\n");
    wf_er_multiple(fx, "missing separators", "int f(void) {\n  int a = 0 // text\n  int b = 2\n  return a + b + missing;\n}\n",
                   "multi.c:2: error: unexpected 'int' after '0'\n"
                   "multi.c:3: error: unexpected 'return' after '2'\n"
                   "multi.c:4: error: use of undeclared identifier 'missing'\n");
    wf_er_multiple(fx, "compound literal", "struct S { int a; };\nint f(void) { return ((struct S){ .b = 1 }).a; }\nint g(void) { return later; }\n",
                   "multi.c:2: error: no member named 'b'\n"
                   "multi.c:3: error: use of undeclared identifier 'later'\n");
    wf_er_multiple(fx, "statement boundaries", "void f(void) {\n  break;\n}\nvoid g(void) {\n  continue;\n}\n",
                   "multi.c:2: error: 'break' statement not in loop or switch statement\n"
                   "multi.c:5: error: 'continue' statement not in loop statement\n");
    wf_er_multiple(fx, "control expression", "int f(int x) {\n  if (bad) {\n    return a;\n  }\n  return b;\n}\n",
                   "multi.c:2: error: use of undeclared identifier 'bad'\n"
                   "multi.c:3: error: use of undeclared identifier 'a'\n"
                   "multi.c:5: error: use of undeclared identifier 'b'\n");

    wf_er_multiple(fx, "pointer initializer", "int f(void) {\n  int *p = first;\n  int n = *p + second;\n  return n + third;\n}\n",
                   "multi.c:2: error: use of undeclared identifier 'first'\n"
                   "multi.c:3: error: use of undeclared identifier 'second'\n"
                   "multi.c:4: error: use of undeclared identifier 'third'\n");
    wf_er_multiple(fx, "required initializer", "void f(void) {\n  __auto_type v = never;\n  (void)v;\n  z = 2;\n}\n",
                   "multi.c:2: error: use of undeclared identifier 'never'\n"
                   "multi.c:4: error: use of undeclared identifier 'z'\n");
    wf_er_multiple(fx, "for loop", "void f(void) {\n  for (int i = 0; i < bad; ++i) {\n    y = i;\n  }\n  z = 2;\n}\n",
                   "multi.c:2: error: use of undeclared identifier 'bad'\n"
                   "multi.c:3: error: use of undeclared identifier 'y'\n"
                   "multi.c:5: error: use of undeclared identifier 'z'\n");
    wf_er_multiple(fx, "lost second declarator", "int f(void) { int a = 1 int b = 2; return a + b; }\n",
                   "multi.c:1: error: unexpected 'int' after '1'\n");

    wf_er_multiple(fx, "inactive punctuation", "#if 0\n(\n#endif\nint f(void) {\n    missing;\n    also_missing;\n}\n",
                   "multi.c:5: error: use of undeclared identifier 'missing'\n"
                   "multi.c:6: error: use of undeclared identifier 'also_missing'\n");
    wf_er_multiple(fx, "case with else", "int f(int c, int y, int good) {\n    switch (c) {\n    case 1: if (y) bad; else good = 2;\n    }\n    return later;\n}\n",
                   "multi.c:3: error: use of undeclared identifier 'bad'\n"
                   "multi.c:5: error: use of undeclared identifier 'later'\n");
    wf_er_multiple(fx, "unterminated string", "int f(void) {\n    \"oops\n    missing;\n    return also_missing;\n}\n",
                   "multi.c:2: error: missing terminating '\"' character\n"
                   "multi.c:3: error: use of undeclared identifier 'missing'\n"
                   "multi.c:4: error: use of undeclared identifier 'also_missing'\n");
    wf_er_multiple(fx, "unterminated character", "int f(void) {\n    'o\n    missing;\n    return also_missing;\n}\n",
                   "multi.c:2: error: missing terminating ' character\n"
                   "multi.c:3: error: use of undeclared identifier 'missing'\n"
                   "multi.c:4: error: use of undeclared identifier 'also_missing'\n");
    wf_er_multiple(fx, "argument spelling", "int f(void) {\n    missing(\"hidden\");\n    return hidden;\n}\n",
                   "multi.c:2: error: call of undeclared function 'missing'\n"
                   "multi.c:3: error: use of undeclared identifier 'hidden'\n");
    wf_er_multiple(fx, "assignment operands", "void f(void) {\n  x = y;\n  y = 0;\n  z = 2;\n}\n",
                   "multi.c:2: error: use of undeclared identifier 'x'\n"
                   "multi.c:3: error: use of undeclared identifier 'y'\n"
                   "multi.c:4: error: use of undeclared identifier 'z'\n");
    wf_er_multiple(fx, "lost declaration after first use", "struct S;\nint f(void) {\n    p = 1;\n    struct S p;\n    return p;\n}\n",
                   "multi.c:3: error: use of undeclared identifier 'p'\n"
                   "multi.c:4: error: a variable has an incomplete struct or union type\n");
    wf_er_multiple(fx, "parameter separator", "int f(int a\nint b) { return 0; }\n",
                   "multi.c:2: error: unexpected 'int' after 'a'\n");
    wf_er_multiple(fx, "missing initializer comma", "int a[] = {\n    1\n    2\n};\nint f(void) { return b; }\n",
                   "multi.c:2: error: unexpected '2' after '1'\n"
                   "multi.c:5: error: use of undeclared identifier 'b'\n");
    wf_er_multiple(fx, "digraph braces", "int f(void) <%\n    missing;\n    return also;\n%>\n",
                   "multi.c:2: error: use of undeclared identifier 'missing'\n"
                   "multi.c:3: error: use of undeclared identifier 'also'\n");
    wf_er_multiple(fx, "comment in directive", "#if 1 /*\n  ( */\nint f(void) {\n   missing;\n   return also;\n}\n#endif\n",
                   "multi.c:4: error: use of undeclared identifier 'missing'\n"
                   "multi.c:5: error: use of undeclared identifier 'also'\n");
    wf_er_multiple(fx, "lost typeof declarator", "int f(void) { __typeof__(nowhere) a = 1; return a; }\n",
                   "multi.c:1: error: use of undeclared identifier 'nowhere'\n");
    wf_er_multiple(fx, "qualified declaration", "void f(void) {\n const int a = missing;\n int b = a + other;\n int c = b + third;\n}\n",
                   "multi.c:2: error: use of undeclared identifier 'missing'\n"
                   "multi.c:3: error: use of undeclared identifier 'other'\n"
                   "multi.c:4: error: use of undeclared identifier 'third'\n");
    wf_dr_write(fx, "wrong.h", "int precise;\nint 3;\n");
    wf_er_multiple(fx, "header token pair", "#include \"wrong.h\"\nint f(void) { return other; }\n",
                   "multi.c:1: error: unexpected '3' after 'int'\n");

    wf_er_multiple(fx, "shadowed member type", "struct A { int old; };\nstruct B { int member; };\nstruct A v;\nint f(void) {\n  __auto_type v = (struct B){ bad };\n  int x = v.member;\n  _Static_assert(0, \"real\");\n  return later;\n}\n",
                   "multi.c:5: error: use of undeclared identifier 'bad'\n"
                   "multi.c:7: error: static assertion failed: real\n"
                   "multi.c:8: error: use of undeclared identifier 'later'\n");
    wf_er_multiple(fx, "shadowed constant expression", "int *v;\nvoid f(void) {\n  __auto_type v = (int)bad;\n  _Static_assert(sizeof(v) == sizeof(int), \"type changed\");\n  _Static_assert(0, \"real\");\n  later = 1;\n}\n",
                   "multi.c:3: error: use of undeclared identifier 'bad'\n"
                   "multi.c:5: error: static assertion failed: real\n"
                   "multi.c:6: error: use of undeclared identifier 'later'\n");
    wf_er_multiple(fx, "for condition preserves shadow", "int *i;\nvoid f(void){\n for (int i = 0; bad; ++i) {\n   _Static_assert(sizeof(i) == sizeof(int), \"type changed\");\n   y = i;\n }\n later = 1;\n}\n",
                   "multi.c:3: error: use of undeclared identifier 'bad'\n"
                   "multi.c:5: error: use of undeclared identifier 'y'\n"
                   "multi.c:7: error: use of undeclared identifier 'later'\n");
    wf_er_multiple(fx, "for condition preserves a real type error", "void f(void){\n for (int i = 0; bad; ++i) {\n   int x = *i;\n   y = i;\n }\n later = 1;\n}\n",
                   "multi.c:2: error: use of undeclared identifier 'bad'\n"
                   "multi.c:3: error: indirection requires a pointer operand\n"
                   "multi.c:4: error: use of undeclared identifier 'y'\n"
                   "multi.c:6: error: use of undeclared identifier 'later'\n");

    char source[1024] = "void f(void) {\n";
    char expected[2048] = { 0 };
    for (uint32_t i = 0u; i < 25u; i += 1u)
    {
        const size_t n = strlen(source);
        snprintf(source + n, sizeof(source) - n, "a%u = 1;\n", i);
        if (i < 20u)
        {
            const size_t at = strlen(expected);
            snprintf(expected + at, sizeof(expected) - at, "multi.c:%u: error: use of undeclared identifier 'a%u'\n", i + 2u, i);
        }
    }
    strcat(source, "}\n");
    wf_er_multiple(fx, "limit", source, expected);
}

// Valid block-scope redeclarations of earlier prototypes must leave the caller's optimization and emitted object unchanged (#6732).
typedef struct WfErRedeclObj WfErRedeclObj;
struct WfErRedeclObj
{
    const char* name;
    const char* with_redecl;
    const char* plain_proto;
    const char* without_redecl;
};

static const WfErRedeclObj wf_er_redecl_objs[] = {
    {
        "vla param in lazy prototype",
        "int f(int n, int p[n]);\nint u(void) { extern int f(int, int *); return 1; }\n",
        "int f(int n, int *p);\nint u(void) { extern int f(int, int *); return 1; }\n",
        "int f(int n, int p[n]);\nint u(void) { return 1; }\n",
    },
    {
        "star vla param in lazy prototype",
        "int f(int n, int p[*]);\nint u(void) { extern int f(int, int *); return 2; }\n",
        "int f(int n, int *p);\nint u(void) { extern int f(int, int *); return 2; }\n",
        "int f(int n, int p[*]);\nint u(void) { return 2; }\n",
    },
    {
        "multidim vla param in lazy prototype",
        "int f(int m, int n, int a[m][n]);\nint u(int x) { extern int f(int, int, int (*)[4]); return x * 3 + 1; }\n",
        "int f(int m, int n, int (*a)[4]);\nint u(int x) { extern int f(int, int, int (*)[4]); return x * 3 + 1; }\n",
        "int f(int m, int n, int a[m][n]);\nint u(int x) { return x * 3 + 1; }\n",
    },
    {
        "late tag kind behind lazy prototype",
        "int f(struct T *p);\nunion T { int x; long y; };\nint u(int a) { extern int f(); return a + (int)sizeof(union T); }\n",
        "int f(void *p);\nunion T { int x; long y; };\nint u(int a) { extern int f(); return a + (int)sizeof(union T); }\n",
        "int f(struct T *p);\nunion T { int x; long y; };\nint u(int a) { return a + (int)sizeof(union T); }\n",
    },
    {
        "shadowed typedef in caller",
        "typedef int T;\nint f(T x);\nint u(int a) { int T = a + 5; extern int f(int); return T * 2; }\n",
        "typedef int T;\nint f(int x);\nint u(int a) { int T = a + 5; extern int f(int); return T * 2; }\n",
        "typedef int T;\nint f(T x);\nint u(int a) { int T = a + 5; return T * 2; }\n",
    },
    {
        "aligned typedef and vla param in lazy prototype",
        "typedef int A __attribute__((aligned(32)));\nint f(A x, int n, int p[n]);\nint u(int a) { int y = a + 1; extern int f(int, int, int *); return y + (int)_Alignof(y); }\n",
        "typedef int A __attribute__((aligned(32)));\nint f(int x, int n, int *p);\nint u(int a) { int y = a + 1; extern int f(int, int, int *); return y + (int)_Alignof(y); }\n",
        "typedef int A __attribute__((aligned(32)));\nint f(A x, int n, int p[n]);\nint u(int a) { int y = a + 1; return y + (int)_Alignof(y); }\n",
    },
};

static bool wf_er_read_bytes(const char* path, uint8_t** out_buf, size_t* out_len)
{
    bool ok = false;
    *out_buf = NULL;
    *out_len = 0u;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL && fseek(fp, 0, SEEK_END) == 0)
    {
        const long sz = ftell(fp);
        rewind(fp);
        if (sz > 0)
        {
            uint8_t* const buf = (uint8_t*)malloc((size_t)sz);
            if (buf != NULL && fread(buf, 1u, (size_t)sz, fp) == (size_t)sz)
            {
                *out_buf = buf;
                *out_len = (size_t)sz;
                ok = true;
            }
            else
            {
                free(buf);
            }
        }
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
    return ok;
}

static void wf_er_redecl_objects(WfFx* fx)
{
    const char* const drivers[2] = { fx->cc, fx->extra };
    char src[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "redecl_obj.c");
    wf_fx_out(fx, obj, "redecl_obj.o");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_er_redecl_objs); i += 1u)
    {
        const WfErRedeclObj* const tc = &wf_er_redecl_objs[i];
        const char* const texts[3] = { tc->with_redecl, tc->plain_proto, tc->without_redecl };
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            if (drivers[d][0] == '\0')
            {
                continue;
            }
            const uint32_t variants = d != 0u ? 3u : 2u;
            uint8_t* bufs[3] = { NULL, NULL, NULL };
            size_t lens[3] = { 0u, 0u, 0u };
            bool compiled = true;
            for (uint32_t k = 0u; k < variants; k += 1u)
            {
                (void)unlink(obj);
                const bool wrote = wf_fx_need(fx, wf_write_text(src, texts[k]) ? 0 : 1, tc->name);
                const int rc = wrote ? (d != 0u ? BUSTER_WF_FX_RUN(NULL, fx->log, drivers[d], "-O2", "--opt-strict", "-c", "-w", src, "-o", obj)
                                                : BUSTER_WF_FX_RUN(NULL, fx->log, drivers[d], "-c", "-w", src, "-o", obj))
                                     : 1;
                compiled = compiled && wf_fx_need(fx, rc, tc->name) && wf_er_read_bytes(obj, &bufs[k], &lens[k]);
            }
            for (uint32_t k = 1u; compiled && k < variants; k += 1u)
            {
                if (lens[0] != lens[k] || memcmp(bufs[0], bufs[k], lens[0]) != 0)
                {
                    wf_fx_fail(fx, "redecl object (%s, ref %u): %s object differs (%zu vs %zu bytes)", tc->name, k, d != 0u ? "opt" : "cc", lens[0], lens[k]);
                }
            }
            free(bufs[0]);
            free(bufs[1]);
            free(bufs[2]);
        }
    }
}

static void wf_er_errors(WfFx* fx)
{
    wf_er_recovery(fx);
    wf_er_redecl_objects(fx);
    uint32_t taken = 0u;
    wf_er_add_file(fx, "diag/tokens-bad.txt", "diag/tokens-bad.txt", "*");
    wf_er_add_file(fx, "diag/tokens-ok.txt", "diag/tokens-ok.txt", "ok");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_fx_diagnostics); i += 1u)
    {
        const WfFxUnit* const unit = &wf_fx_diagnostics[i];
        wf_er_add(fx, (WfErUnit){ "required", unit->name, unit->message != NULL ? unit->message : "ok", "", NULL, unit->text, false, NULL, NULL, NULL });
    }
    const uint32_t clauses = wf_fx_read_clauses(fx);
    for (uint32_t i = 0u; i < clauses; i += 1u)
    {
        const WfFxClause* const pair = &wf_fx_clauses[i];
        wf_er_add(fx, (WfErUnit){ "diag/clauses.txt", pair->name, pair->message, "", NULL, wf_er_format("%s\n", pair->unit[0]), false, "-std=c17", NULL, NULL });
        wf_er_add(fx, (WfErUnit){ "diag/clauses.txt, valid", pair->name, "ok", "", NULL, wf_er_format("%s\n", pair->unit[1]), false, "-std=c17", NULL, NULL });
    }
    wf_er_add_values(fx, &taken);
    wf_er_add_refused(fx, "attributes", wf_fx_attribute_refused, BUSTER_WF_FX_COUNT(wf_fx_attribute_refused), &taken);
    wf_er_add_refused(fx, "pragma", wf_fx_pragma_refused, BUSTER_WF_FX_COUNT(wf_fx_pragma_refused), &taken);
    if (taken != BUSTER_WF_FX_COUNT(wf_er_optimizer_takes))
    {
        wf_fx_fail(fx, "wf_er_optimizer_takes: %u units hold one of its %u texts", taken, BUSTER_WF_FX_COUNT(wf_er_optimizer_takes));
    }
    wf_er_add_file(fx, "diag/errors.txt", "diag/errors.txt", NULL);
    wf_er_add_bodies(fx);
    wf_er_add_orders(fx);
    wf_er_together(fx);
    wf_er_run(fx, "errors");
}

// How often buster-opt exchanges an entry of its log of names for the unit of wf_er_put_distant. The program has to end with 0.
static uint64_t wf_er_distant(WfFx* fx, uint32_t n, bool behind, bool refused)
{
    char src[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH], exe[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "distant.c");
    wf_fx_out(fx, obj, "distant.o");
    wf_fx_out(fx, exe, "distant");
    (void)unlink(obj);
    unsigned long long swaps = 0u;
    unsigned entries = 0u;
    if (wf_fx_need(fx, wf_er_put_distant(src, n, behind, refused) ? 0 : 1, "writing a unit") &&
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->extra, "-O2", "--opt-capture-stats", "-c", src, "-o", obj), "compiling distant calls"))
    {
        char text[4096] = { 0 };
        FILE* const log = fopen(fx->log, "r");
        if (log != NULL)
        {
            (void)!fread(text, 1u, sizeof(text) - 1u, log);
            fclose(log);
        }
        const char* const found = strstr(text, " name_log=");
        if (found == NULL || sscanf(found, " name_log=%u name_swaps=%llu", &entries, &swaps) != 2 || entries < 2u * n || swaps == 0u)
        {
            wf_fx_fail(fx, "distant calls: %u functions have %u entries in the log, and %llu exchanges of one", n, entries, swaps);
        }
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, fx->clang, "-no-pie", obj, "-o", exe), "linking distant calls");
        wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, exe), "running distant calls");
    }
    return swaps;
}

// A function declared through a typedef has the parameters of the typedef's scope (#7189).
// Exercise the two cfuncproto90 cases, then make the block the only source of the prototype at the call.
static void wf_er_block_function_types(WfFx* fx)
{
    static const WfFxUnit units[] = {
        { "hidden object", NULL,
          "typedef int Fn(double);\n"
          "int f(double x) { return (int)(2.0 * x); }\n"
          "int main(void) { int f = 3; int r; { Fn f; r = f(3); } return r != 6 || f != 3; }\n" },
        { "hidden parameter typedef", NULL,
          "typedef unsigned char byte; typedef int Fn(byte);\n"
          "int f(byte x) { return x; }\n"
          "int main(void) { { typedef double byte; Fn f; byte x = 44.75; if (f(x) != 44) return 1; } return f(44) != 44; }\n" },
        { "first declaration and address", NULL,
          "typedef int Fn(double);\n"
          "int main(void) { int f = 7; int r; { extern Fn f; Fn *p = &f; r = f(4) + p(3); } return r != 14 || f != 7; }\n"
          "int f(double x) { return (int)(2.0 * x); }\n" },
        { "object in the same scope", "'f' is declared twice in one scope",
          "typedef int Fn(double); int main(void) { int f = 3; Fn f; return 0; }\n" },
        { "incompatible prototypes", "'f' is declared again with another type",
          "typedef int Fn(double); typedef int Other(int); int main(void) { Fn f; Other f; return 0; }\n" },
        { "initialized function", "unexpected '='",
          "typedef int Fn(double); int main(void) { Fn f = 0; return 0; }\n" },
    };
    static const char* const modes[] = { "-std=c90", "-std=gnu90" };
    char src[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH], exe[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "block_fn.c");
    wf_fx_out(fx, obj, "block_fn.o");
    wf_fx_out(fx, exe, "block_fn");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(units); i += 1u)
    {
        const WfFxUnit* const unit = &units[i];
        const WfErUnit check = { "block function", unit->name, unit->message != NULL ? unit->message : "0", "", NULL, unit->text, true, NULL, NULL, NULL };
        wf_er_add(fx, check);
        if (fx->extra[0] == '\0' || !wf_fx_need(fx, wf_write_text(src, unit->text) ? 0 : 1, unit->name))
        {
            continue;
        }
        for (uint32_t m = 0u; m < BUSTER_WF_FX_COUNT(modes); m += 1u)
        {
            (void)unlink(obj);
            const int rc = BUSTER_WF_FX_RUN(NULL, fx->log, fx->extra, modes[m], "-O2", "--opt-strict", "--opt-verify", "--opt-list",
                                            "-c", src, "-o", obj, m == 0u ? "-pedantic-errors" : NULL);
            const bool right = unit->message != NULL
                                   ? rc == 1 && !wf_path_exists(obj) && wf_file_has(fx->log, unit->message)
                                   : rc == 0 && wf_file_has(fx->log, " f optimized verified\n") && wf_file_has(fx->log, " main optimized verified\n");
            if (!right)
            {
                wf_fx_fail(fx, "%s %s: exit %d, expected %s", modes[m], unit->name, rc, unit->message != NULL ? unit->message : "verified code for f and main");
                wf_fx_print_file(fx->log);
            }
            else if (unit->message == NULL && wf_er_link(fx, &check, modes[m], obj, exe))
            {
                wf_er_program(fx, &check, modes[m], exe);
            }
        }
    }
}

static void wf_er_names(WfFx* fx)
{
    // That grows with the unit and not with its square, whoever reads the callee: B1 for a caller of its own, -O0's copy for a refused one.
    for (uint32_t way = 0u; way < 4u && fx->extra[0] != '\0'; way += 1u)
    {
        const bool behind = (way & 1u) != 0u;
        const bool refused = (way & 2u) != 0u;
        const uint64_t small = wf_er_distant(fx, 128u, behind, refused);
        const uint64_t large = wf_er_distant(fx, 512u, behind, refused);
        if (large > small * 9u / 2u || large > 512u * 32u)
        {
            wf_fx_fail(fx, "distant calls%s%s: %llu exchanges for 128 functions and %llu for 512", behind ? ", callees behind" : "", refused ? ", refused callers" : "",
                       (unsigned long long)small, (unsigned long long)large);
        }
    }
    wf_er_block_function_types(fx);
    wf_er_add_file(fx, "names", "names/names.txt", NULL);
    wf_er_run(fx, "names");
}

// Code that can't run leaves no data, symbol or name either (#6319): its unit's object is as long as that of the same unit without it.
typedef struct WfErPair WfErPair;
struct WfErPair
{
    const char* name;
    const char* before; // the function's statements around the code
    const char* after;
    const char* alone;  // and those of the other unit
};

static const WfErPair wf_er_pairs[] = {
    { "if", "if (0) ", "return g(x);", "return g(x);" },
    { "while", "while (0) ", "return g(x);", "return g(x);" },
    { "for", "for (; 0; missing(x)) ", "return g(x);", "return g(x);" },
    { "conditional", "x = 0 ? ({ ", " 1; }) : g(x); return x;", "x = g(x); return x;" },
    { "and", "return 0 && ({ ", " 1; });", "return 0;" },
    { "or", "return 1 || ({ ", " 1; });", "return 1;" },
    { "behind an endless loop", "for (;;) { x = g(x); if (x > 9) return x; } ", "", "for (;;) { x = g(x); if (x > 9) return x; }" },
};

static const char wf_er_pair_prefix[] = "struct Big { int a[6]; char text[8]; double d; }; struct Big make_big(int); int missing(int); int g(int); int note(const char*, ...);\n"
                                        "extern int object; extern _Thread_local int thread;\n"
                                        "static inline int held(int x) { static int count = 3; return missing(x + count++); }\n";
// It makes one of each kind of thing that has a place in the object.
static const char wf_er_pair_body[] = "{ static const char* const names[] = { \"a name\", \"another\" }; static int count = 5; static int none; static _Thread_local int own;"
                                      " const struct Big b = { { 9, 8 }, \"text\", 2.75 }; struct Big c = make_big(x);"
                                      " note(\"format\", names[x & 1], 2.5L * x, 1e300 * x, b.d, c.d, (__int128)x * x, own += count++, none++, object, thread, held(x));"
                                      " switch (x) { case 1: note(\"one\"); break; case 2: note(\"two\"); case 3: note(\"three\"); case 4: note(\"4\"); break; case 5: note(\"5\"); } }";

static void wf_er_sizes(WfFx* fx)
{
    const char* const drivers[2] = { fx->cc, fx->extra };
    char src[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, src, "pair.c");
    wf_fx_out(fx, obj, "pair.o");
    for (uint32_t i = 0u; i < 2u * BUSTER_WF_FX_COUNT(wf_er_pairs) && fx->extra[0] != '\0'; i += 1u)
    {
        const WfErPair* const pair = &wf_er_pairs[i / 2u];
        const uint32_t d = i % 2u;
        off_t size[2] = { 0 };
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            struct stat st = { 0 };
            const char* const text = k == 0u ? wf_er_format("%sint f(int x) { %s%s%s }\n", wf_er_pair_prefix, pair->before, wf_er_pair_body, pair->after)
                                             : wf_er_format("%sint f(int x) { %s }\n", wf_er_pair_prefix, pair->alone);
            (void)unlink(obj);
            wf_fx_need(fx, wf_write_text(src, text) ? 0 : 1, "writing a unit");
            wf_fx_need(fx, BUSTER_WF_FX_RUN(NULL, fx->log, drivers[d], "-c", "-w", src, "-o", obj, d != 0u ? "-O2" : NULL), "compiling a unit");
            size[k] = stat(obj, &st) == 0 ? st.st_size : 0;
        }
        if (size[0] != size[1] || size[0] == 0)
        {
            wf_fx_fail(fx, "code that can't run, %s: %s's object has %lld bytes, and %lld without it", pair->name, d != 0u ? "opt" : "cc", (long long)size[0], (long long)size[1]);
        }
    }
}

static void wf_er_references(WfFx* fx)
{
    wf_er_sizes(fx);
    wf_er_add_file(fx, "references", "references/references.txt", NULL);
    const uint32_t programs = wf_er_count;
    wf_er_add_file(fx, "dead code", "references/dead_code.txt", NULL);
    for (uint32_t i = programs; i < wf_er_count; i += 1u)
    {
        wf_er_units[i].clang_level = "-O1";
    }
    wf_er_add_file(fx, "named", "references/named.txt", NULL);
    wf_er_run(fx, "references");
}
