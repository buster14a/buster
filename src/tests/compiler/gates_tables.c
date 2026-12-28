// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Units that fill the optimizer's tables (#6396) and lists of both drivers (#6105, #6580, #6587), which tests/compiler/gates_fixtures.c
// includes:
//   wf_gates --fixture tables BUSTER_WF_CC CLANG BUSTER_WF_OPT
// The module's tables for symbols, names, data and relocations start with an estimate for the unit. One that is full has to grow, where a
// function took -O0's code before, and only --opt-report said so. So each unit has --opt-strict, and its program prints what clang's does.
// The numbers of elements just around each table's size are in wf_opt_test --ir (test_table_growth), and wf_gates' san gate has a driver
// whose tables start with one element each.

// The most functions with external linkage that a unit may have: the object's symbols are 65,536, and the first is none.
#define BUSTER_WF_TB_FUNCTIONS 65535u
// How many functions the program with a table of each kind has. That is less than 800,000 tokens, from which on the module's memory is larger.
#define BUSTER_WF_TB_GROW 12000u
#define BUSTER_WF_TB_LITERAL 1000000u
// What a unit may take in seconds. 65,535 functions took minutes, when each asked for the unit's tables anew.
#define BUSTER_WF_TB_SECONDS 30u

typedef enum WfTbUnit WfTbUnit;
enum WfTbUnit
{
    WF_TB_GROW,       // functions with long names, each with a static object, strings and a table of their addresses
    WF_TB_LITERALS,   // six literals of a megabyte
    WF_TB_ADDRESSES,  // one function with a table of N addresses
    WF_TB_STRINGS,    // one that makes this table itself, with a symbol for each of the N strings and two tokens
    WF_TB_SMALL,      // N functions
    WF_TB_UNUSED,     // N static functions that nothing calls
    WF_TB_LINES,      // N places in one function, and N functions, for each way to ask for the line (#6105)
    WF_TB_USED,       // N `used` functions that are held back, and others that would need a function from elsewhere (#6580)
    WF_TB_MOVED,      // objects that get a value only in a later declaration, the first one of N elements (#6587)
    WF_TB_PLACES,     // 60 objects, each declared once or twice in an order that N decides (#6587)
    WF_TB_HEADER,     // a header of 6,000 functions with long names
    WF_TB_INCLUDES,   // and the unit that includes it
};

#define BUSTER_WF_TB_OBJECTS 60u

static uint32_t wf_tb_random(uint64_t* state, uint32_t below)
{
    *state = *state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return (uint32_t)(*state >> 33) % below;
}

// Objects of any size, none included, and alignment, in .data, .bss, .tdata and .tbss. Many move in a second declaration, and some have an
// alias. The program adds up what they hold and whether each is aligned, then writes all of each and adds it up again, which shows an overlap,
// and through the pointers, most of which come before the last declaration.
static void wf_tb_write_places(FILE* file, uint32_t seed)
{
    static const uint32_t sizes[10] = { 0u, 1u, 2u, 3u, 5u, 16u, 17u, 40u, 100u, 1000u };
    static const uint32_t aligns[8] = { 0u, 0u, 0u, 0u, 32u, 64u, 256u, 4096u };
    struct
    {
        uint32_t size;
        uint32_t align;
        uint32_t left; // declarations
        uint32_t pointers; // a bit for each that a pointer to the object follows
        bool valued;   // the last one gives a value
        bool alias;
        bool own; // thread-local
        const char* storage;
    } o[BUSTER_WF_TB_OBJECTS];
    uint64_t state = seed;
    uint32_t left = 0u;
    for (uint32_t i = 0u; i < BUSTER_WF_TB_OBJECTS; i += 1u)
    {
        const bool local = wf_tb_random(&state, 3u) == 0u;
        o[i].size = sizes[wf_tb_random(&state, 10u)];
        o[i].align = aligns[wf_tb_random(&state, 8u)];
        o[i].own = wf_tb_random(&state, 3u) == 0u;
        o[i].valued = o[i].size != 0u && wf_tb_random(&state, 2u) == 0u;
        o[i].left = 1u + (wf_tb_random(&state, 4u) != 0u ? 1u : 0u);
        o[i].alias = !local && !o[i].own && wf_tb_random(&state, 4u) == 0u;
        o[i].pointers = 0u;
        o[i].storage = local ? (o[i].own ? "static _Thread_local " : "static ") : o[i].own ? "_Thread_local " : "";
        left += o[i].left;
    }
    fprintf(file, "int printf(const char* format, ...);\nvoid* memset(void* to, int value, unsigned long size);\n");
    while (left != 0u)
    {
        const uint32_t i = wf_tb_random(&state, BUSTER_WF_TB_OBJECTS);
        if (o[i].left != 0u)
        {
            o[i].left -= 1u;
            left -= 1u;
            fprintf(file, "%s", o[i].storage);
            if (o[i].align != 0u)
            {
                fprintf(file, "__attribute__((aligned(%u))) ", o[i].align);
            }
            fprintf(file, "char v%u[%u]", i, o[i].size);
            if (o[i].left == 0u && o[i].valued)
            {
                fprintf(file, " = { %u }", wf_tb_random(&state, 3u));
            }
            fprintf(file, ";\n");
            if (!o[i].own && wf_tb_random(&state, 4u) == 0u)
            {
                fprintf(file, "char* const at%u_%u = v%u;\n", i, o[i].left, i);
                o[i].pointers |= 1u << o[i].left;
            }
            if (o[i].left == 0u && o[i].alias)
            {
                fprintf(file, "extern char a%u[%u] __attribute__((alias(\"v%u\")));\n", i, o[i].size, i);
            }
        }
    }
    fprintf(file, "int main(void)\n{\n    unsigned long h = 0;\n");
    for (uint32_t i = 0u; i < BUSTER_WF_TB_OBJECTS; i += 1u)
    {
        fprintf(file, "    for (int i = 0; i < %u; i += 1) h = h * 31 + v%u[i];\n    h = h * 31 + ((unsigned long)v%u & %u);\n", o[i].size, i, i, o[i].align != 0u ? o[i].align - 1u : 0u);
    }
    for (uint32_t i = 0u; i < BUSTER_WF_TB_OBJECTS; i += 1u)
    {
        fprintf(file, "    memset(v%u, %u, sizeof(v%u));\n", i, i + 1u, i);
    }
    for (uint32_t i = 0u; i < BUSTER_WF_TB_OBJECTS; i += 1u)
    {
        fprintf(file, "    for (int i = 0; i < %u; i += 1) h = h * 31 + %c%u[i];\n", o[i].size, o[i].alias ? 'a' : 'v', i);
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            if ((o[i].pointers >> k & 1u) != 0u)
            {
                fprintf(file, "    h = h * 31 + (at%u_%u == v%u);\n    for (int i = 0; i < %u; i += 1) h = h * 31 + at%u_%u[i];\n", i, k, i, o[i].size, i, k);
            }
        }
    }
    fprintf(file, "    printf(\"%%lu\\n\", h);\n    return 0;\n}\n");
}

static bool wf_tb_write(const char* path, WfTbUnit unit, uint32_t n)
{
    FILE* const file = fopen(path, "wb");
    bool ok = file != NULL;
    if (ok && unit == WF_TB_GROW)
    {
        fprintf(file, "int printf(const char* format, ...);\n");
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            fprintf(file, "static int function_that_has_a_name_of_its_own_%u(void)\n{\n    static int calls = %u;\n    static const char* const names[2] = { \"first %u\", \"second %u\" };\n"
                          "    calls += 3;\n    return calls * names[calls & 1][%u];\n}\n",
                    i, i, i, i * 7u, 6u + (i & 1u));
        }
        // A function with all of the calls would have more tokens than one may.
        for (uint32_t i = 0u; i < n; i += 100u)
        {
            fprintf(file, "static unsigned sum_%u(unsigned s)\n{\n", i);
            for (uint32_t k = i; k < i + 100u && k < n; k += 1u)
            {
                fprintf(file, "    s = s * 31u + (unsigned)function_that_has_a_name_of_its_own_%u();\n", k);
            }
            fprintf(file, "    return s;\n}\n");
        }
        fprintf(file, "int main(void)\n{\n    unsigned s = 1u;\n");
        for (uint32_t i = 0u; i < 2u * n; i += 100u)
        {
            fprintf(file, "    s = sum_%u(s);\n", i % n);
        }
        fprintf(file, "    printf(\"%%u\\n\", s);\n    return 0;\n}\n");
    }
    else if (ok && unit == WF_TB_LITERALS)
    {
        fprintf(file, "int printf(const char* format, ...);\nstatic unsigned sum(const char* s, unsigned long size)\n{\n    unsigned r = 0u;\n    for (unsigned long i = 0u; i < size; i += 1u)\n"
                      "    {\n        r = r * 31u + (unsigned char)s[i];\n    }\n    return r;\n}\n");
        for (uint32_t i = 0u; i < 6u && ok; i += 1u)
        {
            fprintf(file, "unsigned literal_%u(void)\n{\n    return sum(\"", i);
            for (uint32_t k = 0u; k < BUSTER_WF_TB_LITERAL; k += 1u)
            {
                fputc((int)('a' + (k * 7u + k / 26u + i) % 26u), file);
            }
            fprintf(file, "\", %uu);\n}\n", BUSTER_WF_TB_LITERAL + 1u);
        }
        fprintf(file, "int main(void)\n{\n    printf(\"%%u %%u %%u %%u %%u %%u\\n\", literal_0(), literal_1(), literal_2(), literal_3(), literal_4(), literal_5());\n    return 0;\n}\n");
    }
    else if (ok && (unit == WF_TB_ADDRESSES || unit == WF_TB_STRINGS))
    {
        // The first function's object has its place before the tables grow, and main reads it behind that.
        fprintf(file, "int printf(const char* format, ...);\nstatic int calls;\nstatic __attribute__((noinline)) void count(int i)\n{\n    calls += i;\n}\n"
                      "static __attribute__((noinline)) const char* pick(int i)\n{\n    %sconst char* const all[] = {", unit == WF_TB_ADDRESSES ? "static " : "");
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            fprintf(file, "\"s%u\",", i);
        }
        fprintf(file, "};\n    return all[i];\n}\nint main(void)\n{\n    unsigned s = 0u;\n    for (int i = 0; i < %u; i += 1)\n    {\n        count(i);\n        for (const char* p = pick(i); *p != 0; p += 1)\n"
                      "        {\n            s = s * 31u + (unsigned char)*p;\n        }\n    }\n    printf(\"%%u %%d\\n\", s, calls);\n    return 0;\n}\n", n);
    }
    else if (ok && (unit == WF_TB_SMALL || unit == WF_TB_UNUSED))
    {
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            fprintf(file, "%sint f%u(void) { return %u; }\n", unit == WF_TB_UNUSED ? "static inline " : "", i, i);
        }
        fprintf(file, "%s", unit == WF_TB_UNUSED ? "int main(void) { return f7(); }\n" : "");
    }
    else if (ok && unit == WF_TB_LINES)
    {
        static const char* const asks[4] = { "h = h * 31u + __LINE__;", "h = h * 31u + LINE;", "text(STRING(__LINE__));", "CHECK(h == 1u);" };
        fprintf(file, "int printf(const char* format, ...);\n#define LINE __LINE__\n#define SPELL(x) #x\n#define STRING(x) SPELL(x)\n"
                      "#define CHECK(c) ((c) ? (void)0 : failed(#c, __LINE__))\nstatic unsigned h;\n"
                      "static void failed(const char* s, int line)\n{\n    h = h * 31u + (unsigned)line + (unsigned char)s[0];\n}\n"
                      "static void text(const char* s)\n{\n    for (; *s != 0; s += 1)\n    {\n        h = h * 33u + (unsigned char)*s;\n    }\n}\n");
        for (uint32_t a = 0u; a < 4u; a += 1u)
        {
            fprintf(file, "static void ask_%u(void)\n{\n", a);
            for (uint32_t i = 0u; i < n; i += 1u)
            {
                fprintf(file, "%s\n", asks[a]);
            }
            fprintf(file, "    printf(\"%%u\\n\", h);\n}\n");
        }
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            fprintf(file, "int line_%u(void) { return __LINE__; }\n", i);
        }
        fprintf(file, "int main(void)\n{\n    ask_0();\n    ask_1();\n    ask_2();\n    ask_3();\n");
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            fprintf(file, "h = h * 31u + (unsigned)line_%u();\n", i);
        }
        fprintf(file, "    printf(\"%%u\\n\", h);\n    return 0;\n}\n");
    }
    else if (ok && unit == WF_TB_USED)
    {
        // The mark is on the definition, on a declaration before it, or on two of them.
        fprintf(file, "int printf(const char* format, ...);\nint elsewhere(void);\nstatic inline int called(void) { return 1; }\n");
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            for (uint32_t k = 0u; k < i % 3u; k += 1u)
            {
                fprintf(file, "static inline int kept_%u(void) __attribute__((used));\n", i);
            }
            fprintf(file, "static inline %sint kept_%u(void) { return called() + %u; }\n", i % 3u == 0u ? "__attribute__((used)) " : "", i, i);
        }
        for (uint32_t i = 0u; i < 1024u; i += 1u)
        {
            fprintf(file, "static inline int cold_%u(void) { return elsewhere() + %u; }\n", i, i);
        }
        fprintf(file, "int main(void)\n{\n    printf(\"%u\\n\");\n    return 0;\n}\n", n);
    }
    else if (ok && unit == WF_TB_MOVED)
    {
        // Objects stand before, between and behind the ones that move, and pointers to all of them come first.
        fprintf(file, "int printf(const char* format, ...);\nstatic char first;\nint moved[%u];\nstatic int between;\n_Alignas(64) int aligned;\nstatic int grows[1];\nint later[];\nstatic int behind;\n"
                      "_Thread_local int own[1000];\n_Thread_local int own_between;\nstatic _Thread_local int own_zero[10];\n_Thread_local _Alignas(32) int own_aligned;\n"
                      "int* const at[6] = { &moved[%u], &between, &aligned, grows, &later[99], &behind };\n"
                      "static int count(void)\n{\n    static int calls;\n    calls += 1 + own[0];\n    return calls;\n}\n",
                n, n - 1u);
        fprintf(file, "_Thread_local int own[1000] = { 5 };\nstatic _Thread_local int own_zero[10] = { 0 };\nint later[100];\nint moved[%u] = {\n", n);
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            fprintf(file, "%u,\n", i & 7u);
        }
        fprintf(file, "};\nint last;\nint main(void)\n{\n    first = 1;\n    between = 2;\n    aligned = 3;\n    grows[0] = 4;\n    later[99] = 5;\n    behind = 6;\n    last = 7;\n    own_between = 8;\n    own_zero[9] = 9;\n"
                      "    own_aligned = 10;\n    count();\n    unsigned s = 0u;\n    for (int i = 0; i < 6; i += 1)\n    {\n        s = s * 31u + (unsigned)*at[i];\n    }\n"
                      "    for (int i = 0; i < %u; i += 1)\n    {\n        s = s * 31u + (unsigned)moved[i];\n    }\n    for (int i = 0; i < 99; i += 1)\n    {\n        s = s * 31u + (unsigned)later[i];\n    }\n"
                      "    printf(\"%%u %%d %%d %%d %%d %%d %%d %%d\\n\", s, first, last, count(), own[0], own_between, own_zero[9], own_aligned);\n"
                      "    return (int)(((unsigned long)&aligned & 63u) | ((unsigned long)&own_aligned & 31u));\n}\n", n);
    }
    else if (ok && unit == WF_TB_PLACES)
    {
        wf_tb_write_places(file, n);
    }
    else if (ok && unit == WF_TB_HEADER)
    {
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            fprintf(file, "static inline int a_header_has_functions_with_names_such_as_this_%u(int x)\n{\n    return x * %u + %u;\n}\n", i, (i & 7u) + 3u, i);
        }
    }
    else if (ok)
    {
        fprintf(file, "#include \"tables.h\"\nint printf(const char* format, ...);\nint main(void)\n{\n    int s = 1;\n");
        for (uint32_t i = 0u; i < n; i += 50u)
        {
            fprintf(file, "    s = a_header_has_functions_with_names_such_as_this_%u(s) & 0xFFFF;\n    printf(\"%u: %%d\\n\", s);\n", i, i);
        }
        fprintf(file, "    return 0;\n}\n");
    }
    ok = ok && !ferror(file);
    return file != NULL && fclose(file) == 0 && ok;
}

// SRC from the driver CC, with LEVEL and OPTION. Its exit status.
static int wf_tb_compile(const WfFx* fx, const char* cc, const char* level, const char* option, const char* src, const char* obj)
{
    const char* const argv[] = { cc, "-w", level, "-c", src, "-o", obj, option, NULL };
    return wf_run_proc((char* const*)argv, fx->out, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_TB_SECONDS);
}

// SRC, whose functions are all optimized, prints what clang's program of it does, and from buster-cc too where BOTH.
static void wf_tb_program(WfFx* fx, const char* name, const char* src, bool both)
{
    char obj[BUSTER_WF_FX_PATH], exe[2][BUSTER_WF_FX_PATH], out[2][BUSTER_WF_FX_PATH];
    wf_fx_out(fx, obj, "%s.o", name);
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        wf_fx_out(fx, exe[i], "%s.%u", name, i);
        wf_fx_out(fx, out[i], "%s.%u.out", name, i);
    }
    const bool clang = wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->clang, "-w", "-O0", src, "-o", exe[1]), "clang") &&
                       wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, out[1], exe[1]), "running clang's");
    for (uint32_t i = 0u; i < (both ? 2u : 1u) && clang; i += 1u)
    {
        const bool opt = i == 0u;
        if (wf_fx_need(fx, wf_tb_compile(fx, opt ? fx->extra : fx->cc, opt ? "-O2" : "-O0", opt ? "--opt-strict" : NULL, src, obj), name) &&
            wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->clang, "-no-pie", obj, "-o", exe[0]), "linking it") &&
            wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, out[0], exe[0]), "running it") && !wf_files_equal(out[0], out[1]))
        {
            wf_fx_fail(fx, "%s from %s prints something else than clang's program", name, opt ? "buster-opt" : "buster-cc");
        }
    }
}

// SRC's object from either driver has KEPT functions with `used`, what they call, and none that nothing asks for.
static void wf_tb_used(WfFx* fx, const char* src, uint32_t kept)
{
    char obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, obj, "used.%u.o", kept);
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        uint32_t found = 0u;
        uint32_t others = 0u;
        if (wf_fx_need(fx, wf_tb_compile(fx, i == 0u ? fx->cc : fx->extra, i == 0u ? "-O0" : "-O2", NULL, src, obj), "used functions"))
        {
            WfFxLines names = wf_fx_view(obj, WF_FX_NAMES);
            for (uint32_t k = 0u; k < names.count; k += 1u)
            {
                found += strstr(names.line[k], " kept_") != NULL ? 1u : 0u;
                others += strstr(names.line[k], " cold_") != NULL || strstr(names.line[k], " elsewhere") != NULL ? 1u : 0u;
            }
            wf_fx_free(&names);
            if (found != kept || others != 0u)
            {
                wf_fx_fail(fx, "%s emits %u of %u used functions, and %u names that nothing asks for", i == 0u ? "buster-cc" : "buster-opt", found, kept, others);
            }
        }
    }
}

// Objects that move leave no room behind in .bss or .tbss, and the others keep their alignment (#6587).
static void wf_tb_moved(WfFx* fx, const char* src, uint32_t n)
{
    char obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, obj, "moved.%u.o", n);
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        if (wf_fx_need(fx, wf_tb_compile(fx, i == 0u ? fx->cc : fx->extra, i == 0u ? "-O0" : "-O2", NULL, src, obj), "objects that move"))
        {
            // The objects that stay take 432 and 48 bytes, and what their alignment adds.
            WfFxLines sizes = wf_fx_view(obj, WF_FX_ZERO_SIZES);
            unsigned bss = 0u;
            unsigned tbss = 0u;
            const bool read = sizes.count == 2u && sscanf(sizes.line[0], ".bss %u", &bss) == 1 && sscanf(sizes.line[1], ".tbss %u", &tbss) == 1;
            if (!read || bss < 432u || bss > 600u || tbss < 48u || tbss > 100u)
            {
                wf_fx_fail(fx, "%s: objects that moved leave %u bytes in .bss and %u in .tbss", i == 0u ? "buster-cc" : "buster-opt", bss, tbss);
            }
            wf_fx_free(&sizes);
        }
    }
}

// SRC compiles with neither driver, for the same reason.
static void wf_tb_refused(WfFx* fx, const char* name, const char* src, const char* message)
{
    char obj[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, obj, "%s.o", name);
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        const int rc = wf_tb_compile(fx, i == 0u ? fx->cc : fx->extra, i == 0u ? "-O0" : "-O2", NULL, src, obj);
        if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, message))
        {
            wf_fx_fail(fx, "%s from %s: exit %d without \"%s\":", name, i == 0u ? "buster-cc" : "buster-opt", rc, message);
            wf_fx_print_file(fx->log);
        }
    }
}

// A unit and what clang's preprocessor makes of it have the same code.
static void wf_tb_preprocessed(WfFx* fx, const char* src)
{
    char header[BUSTER_WF_FX_PATH], text[BUSTER_WF_FX_PATH], obj[2][BUSTER_WF_FX_PATH];
    wf_fx_out(fx, header, "tables.h");
    wf_fx_out(fx, text, "preprocessed.i.c");
    wf_fx_out(fx, obj[0], "preprocessed.0.o");
    wf_fx_out(fx, obj[1], "preprocessed.1.o");
    if (!wf_tb_write(header, WF_TB_HEADER, 6000u))
    {
        wf_fx_fail(fx, "writing a header");
    }
    else if (wf_fx_need(fx, BUSTER_WF_FX_RUN(fx->out, fx->log, fx->clang, "-E", "-P", src, "-o", text), "preprocessing") &&
             wf_fx_need(fx, wf_tb_compile(fx, fx->extra, "-O2", "--opt-strict", src, obj[0]), "a unit with a header") &&
             wf_fx_need(fx, wf_tb_compile(fx, fx->extra, "-O2", "--opt-strict", text, obj[1]), "the same, preprocessed") && !wf_files_equal(obj[0], obj[1]))
    {
        wf_fx_fail(fx, "a preprocessed unit has other code than the file that it comes from");
    }
}

// How many lines of the log have TEXT.
static uint32_t wf_tb_lines(const WfFx* fx, const char* text)
{
    uint32_t count = 0u;
    char line[1024];
    FILE* const file = fopen(fx->log, "r");
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        count += strstr(line, text) != NULL ? 1u : 0u;
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return count;
}

// Where the kernel gives the optimizer no memory, the unit finds that out once and has -O0's code, all of it, and one warning says so.
static void wf_tb_no_memory(WfFx* fx, const char* src, uint32_t functions)
{
    char obj[2][BUSTER_WF_FX_PATH], command[5u * BUSTER_WF_FX_PATH];
    wf_fx_out(fx, obj[0], "no_memory.0.o");
    wf_fx_out(fx, obj[1], "no_memory.1.o");
    // K-RA alone reserves 2 GiB of addresses. The engine needs less than one.
    snprintf(command, sizeof(command), "ulimit -v 2000000 && exec '%s' -w -O2 -c '%s' -o '%s'", fx->extra, src, obj[0]);
    char* const limited[] = { "/bin/sh", "-c", command, NULL };
    const int rc = wf_run_proc(limited, fx->out, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_TB_SECONDS);
    char warning[128];
    snprintf(warning, sizeof(warning), "warning: the optimizer had no memory for %u functions, which have -O0's code (", functions);
    if (wf_fx_need(fx, rc, "a unit without memory for the optimizer") && (wf_tb_lines(fx, "") != 1u || wf_tb_lines(fx, warning) != 1u))
    {
        wf_fx_fail(fx, "a unit without memory for the optimizer must print one line, \"%s...\":", warning);
        wf_fx_print_file(fx->log);
    }
    else if (rc == 0 && wf_fx_need(fx, wf_tb_compile(fx, fx->extra, "-O0", NULL, src, obj[1]), "the same at -O0") && !wf_files_equal(obj[0], obj[1]))
    {
        wf_fx_fail(fx, "a unit without memory for the optimizer has other code than at -O0");
    }
}

// How many units have about as many addresses or strings as there is room for, and the least of the strings.
#define BUSTER_WF_TB_AROUND 32u
#define BUSTER_WF_TB_STRINGS_FROM 616u
// And how many have objects at random places.
#define BUSTER_WF_TB_PLACES 40u

// The items, the slowest first.
static void wf_tb_item(WfFx* fx, uint32_t item)
{
    static const struct
    {
        const char* name;
        WfTbUnit unit;
        uint32_t n;
    } units[] = {
        { "grow", WF_TB_GROW, BUSTER_WF_TB_GROW },
        { "literals", WF_TB_LITERALS, 0u },
        { "small", WF_TB_SMALL, BUSTER_WF_TB_FUNCTIONS },
        { "too_many", WF_TB_SMALL, BUSTER_WF_TB_FUNCTIONS + 1u },
        { "unused", WF_TB_UNUSED, BUSTER_WF_TB_FUNCTIONS + 5000u },
        { "preprocessed", WF_TB_INCLUDES, 6000u },
        { "no_memory", WF_TB_SMALL, BUSTER_WF_TB_FUNCTIONS },
        { "lines", WF_TB_LINES, 1100u },
        { "many_lines", WF_TB_LINES, 12000u },
        { "used", WF_TB_USED, 16u },
        { "used", WF_TB_USED, 17u },
        { "used", WF_TB_USED, 32u },
        { "used", WF_TB_USED, 33u },
        { "used", WF_TB_USED, 5000u },
        { "moved", WF_TB_MOVED, 1000u },
        { "moved", WF_TB_MOVED, 300000u }, // more than a tile's tokens
        { "strings", WF_TB_STRINGS, 8000u },
        { "addresses", WF_TB_ADDRESSES, 5000u },
    };
    char src[BUSTER_WF_FX_PATH], obj[BUSTER_WF_FX_PATH];
    const uint32_t kinds = BUSTER_WF_FX_COUNT(units);
    // Behind those, tables of about as many addresses as there is room for: 1,024, and one more for 256 tokens of the unit. And behind them about as many
    // strings as there is room for symbols in a small unit: 256, one more for four tokens and one for 128, and what the functions take (#6460).
    const bool strings = item >= kinds + BUSTER_WF_TB_AROUND;
    const uint32_t i = item < kinds ? item : strings ? kinds - 2u : kinds - 1u;
    const uint32_t n = item < kinds ? units[i].n : strings ? BUSTER_WF_TB_STRINGS_FROM + item - kinds - BUSTER_WF_TB_AROUND : 1012u + item - kinds;
    wf_fx_out(fx, src, "%s_%u.c", units[i].name, item);
    wf_fx_out(fx, obj, "%s_%u.o", units[i].name, item);
    if (item >= kinds + 2u * BUSTER_WF_TB_AROUND)
    {
        const uint32_t seed = item - kinds - 2u * BUSTER_WF_TB_AROUND + 1u;
        char name[64];
        snprintf(name, sizeof(name), "places_%u", seed);
        wf_fx_out(fx, src, "%s.c", name);
        if (wf_fx_need(fx, wf_tb_write(src, WF_TB_PLACES, seed) ? 0 : 1, "writing objects"))
        {
            wf_tb_program(fx, name, src, true);
        }
    }
    else if (!wf_tb_write(src, units[i].unit, n))
    {
        wf_fx_fail(fx, "writing %s", src);
    }
    else if (item >= kinds)
    {
        char what[64];
        snprintf(what, sizeof(what), "a table of %u %s", n, strings ? "strings" : "addresses");
        (void)wf_fx_need(fx, wf_tb_compile(fx, fx->extra, "-O2", "--opt-strict", src, obj), what);
    }
    else if (units[i].unit == WF_TB_GROW || units[i].unit == WF_TB_LITERALS || units[i].unit == WF_TB_ADDRESSES || units[i].unit == WF_TB_STRINGS)
    {
        wf_tb_program(fx, units[i].name, src, false);
    }
    else if (units[i].unit == WF_TB_LINES || units[i].unit == WF_TB_USED || units[i].unit == WF_TB_MOVED)
    {
        char name[64];
        snprintf(name, sizeof(name), "%s_%u", units[i].name, n);
        wf_tb_program(fx, name, src, true);
        if (units[i].unit == WF_TB_USED)
        {
            wf_tb_used(fx, src, n);
        }
        else if (units[i].unit == WF_TB_MOVED)
        {
            wf_tb_moved(fx, src, n);
        }
    }
    else if (strcmp(units[i].name, "too_many") == 0)
    {
        wf_tb_refused(fx, units[i].name, src, "symbol table capacity exceeded");
    }
    else if (units[i].unit == WF_TB_INCLUDES)
    {
        wf_tb_preprocessed(fx, src);
    }
    else if (strcmp(units[i].name, "no_memory") == 0)
    {
        wf_tb_no_memory(fx, src, n);
    }
    else if (wf_fx_need(fx, wf_tb_compile(fx, fx->cc, "-O0", NULL, src, obj), units[i].name))
    {
        (void)wf_fx_need(fx, wf_tb_compile(fx, fx->extra, "-O2", "--opt-strict", src, obj), units[i].name);
    }
}

#define BUSTER_WF_TB_ITEMS (18u + 2u * BUSTER_WF_TB_AROUND + BUSTER_WF_TB_PLACES)

static void wf_tb_work(WfFx* fx, const void* data, uint32_t worker, uint32_t workers)
{
    (void)data;
    for (uint32_t item = worker; item < BUSTER_WF_TB_ITEMS; item += workers)
    {
        wf_tb_item(fx, item);
    }
}

static void wf_tb_tables(WfFx* fx)
{
    if (fx->extra[0] == '\0')
    {
        wf_fx_fail(fx, "tables: name a buster-opt behind clang");
    }
    else
    {
        wf_fx_split(fx, "tables", wf_tb_work, NULL);
    }
    printf("tables: %u items, %u failures\n", BUSTER_WF_TB_ITEMS, fx->bad);
}
