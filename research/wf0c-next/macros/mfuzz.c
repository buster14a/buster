// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Compares two builds' macro expansion on random programs: what they print and their exit codes. The builds are buster-cc's with
// hook.py's patch, which prints each token behind expansion instead of compiling.
//
//     mfuzz BASE NEW FIRST COUNT [JOBS] [batch]
//
// A program defines a few macros and uses them, with redefinitions and #undef between the uses. With `batch`, each process gets six
// programs that share two headers, so that kept macros and plans are used again. A difference keeps its files and prints their names.
#define _GNU_SOURCE
#include <fcntl.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MACROS 12
#define FILES 6

typedef struct Macro
{
    char name[40];
    int params; // -1: object-like
    int kind;   // 0 none, 1 ..., 2 args...
    char param[8][32];
    uint32_t pasted; // bit p: `##` takes parameter p, here or in a macro that it is given to
} Macro;

static uint64_t state;
static char text[1 << 20];
static size_t used;
static Macro macros[MACROS];
static bool wild; // mistakes are allowed
static bool whole; // no splices: in a batch, B forgets how a number of a spliced macro is spelled

static uint32_t rnd(uint32_t n)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)((state * UINT64_C(0x9e3779b97f4a7c15)) >> 33) % n;
}

static bool one_in(uint32_t n)
{
    return rnd(n) == 0;
}

static void put(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(text + used, sizeof(text) - used, format, args);
    va_end(args);
    used += n > 0 && used + (size_t)n < sizeof(text) ? (size_t)n : 0;
}

#define PICK(list) (list)[rnd(sizeof(list) / sizeof((list)[0]))]

static const char* const words[] = { "a", "b", "c", "x", "y", "zz", "i1", "ab", "name", "longer_name", "a_name_of_24_bytes_or_so", "L", "u", "u8", "U",
                                     "int", "const", "if", "sizeof", "x86", "e", "E1", "p", "__VA_ARGS", "$d", "typeof", "struct", "_Bool", "__line", "an_identifier_that_is_longer_than_the_sixty_bytes_which_one_step_takes_in" };
static const char* const numbers[] = { "0", "1", "7", "9", "10", "42", "99", "123", "1000", "65536", "2147483647", "2147483648", "4294967296", "0x0", "0x1F", "0xffffffff", "0x7fffffff",
                                       "0xABCDEF0123", "017", "00", "08", "1u", "5UL", "7ull", "3LLU", "0b101", "1.5", "1.5e-3", ".5f", "1e+5", "0x1p-3", "1.", "1.2.3", "0xe+1", "1e", "12abc", "3L", "0x" };
static const char* const puncts[] = { "+", "-", "*", "/", "%", "&", "|", "^", "~", "!", "=", "<", ">", "?", ":", ".", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "+=", "-=",
                                      "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=", "...", "..", "[", "]", "{", "}", "<:", ":>", "<%", "%>", "<<<=", "+++", "---", "&&&", "===", ">>>", "->=", "=-" };
static const char* const literals[] = { "\"s\"", "\"a b\"", "\"\"", "\"q\\\"t\"", "\"n\\n\"", "\"/* no */\"", "\"//\"", "'a'", "'\\n'", "'\\''", "'\\377'", "L\"w\"", "u8\"e\"", "u\"v\"", "U\"z\"", "L'c'", "u'd'", "U'e'", "'ab'",
                                        "\"a string of more than sixty-four bytes, so that it does not fit one vector at all\"" };
static const char* const names[] = { "M%d", "f%d", "G_%d", "macro_%d", "_M%d", "__under_%d", "A_LONGER_MACRO_NAME_%d", "THE_NAME_OF_A_MACRO_THAT_HAS_MANY_BYTES_%d" };
static const char* const params[] = { "x", "y", "z", "a", "b", "long_param_1", "long_param_2", "long_param_3", "arg", "T", "name", "a_parameter_of_30_bytes_in_all" };

static void blank(void)
{
    static const char* const blanks[] = { "", "", "", " ", " ", " ", "  ", "\t", " /* c */ ", "/**/", " \\\n", "\\\n", " \\\n  ", "\\\n\t", "                                                                 " };
    const char* b = PICK(blanks);
    if (!one_in(3))
    {
        b = one_in(3) ? "" : " ";
    }
    put("%s", whole && strchr(b, '\\') != NULL ? " " : b);
}

static void tokens(Macro* in, int depth, int count, int level);

static int calls; // that one macro's text may still hold: with many in each, a program's expansions grow without end

// `##`, now and then as digraphs or with a splice in it, or `#`.
static void hashes(int count)
{
    static const char* const pastes[] = { "%:%:", "%:\\\n%:", "%\\\n:%:", "%:%\\\n:", "#\\\n#" };
    static const char* const strings[] = { "%:", "%\\\n:" };
    put("%s", !one_in(9) ? (count == 2 ? "##" : "#") : count == 2 ? PICK(pastes) : PICK(strings));
}

// What `##` can take: a word, a number, a parameter that gets one of them, or, if it may be empty, nothing.
static void operand(Macro* in, bool empty)
{
    if (in != NULL && in->params > 0 && one_in(2))
    {
        const uint32_t p = rnd((uint32_t)in->params);
        put("%s", in->param[p]);
        in->pasted |= 1u << p;
    }
    else if (!empty || !one_in(6))
    {
        put("%s", empty && one_in(3) ? PICK(numbers) : PICK(words));
    }
}

static void call(Macro* in, int depth, int level)
{
    if (calls == 0)
    {
        put("%s", PICK(words));
        return;
    }
    calls -= 1;
    // Mostly a macro with a smaller number, so that programs end; now and then any, itself too.
    const int m = level > 0 && !one_in(12) ? (int)rnd((uint32_t)level) : (int)rnd(MACROS);
    put("%s", macros[m].name);
    const int n = macros[m].params;
    if (n >= 0 ? !one_in(14) : one_in(25))
    {
        const int fixed = n < 0 ? 0 : n;
        int args = macros[m].kind != 0 ? fixed + (int)rnd(4) : fixed;
        args = wild && one_in(20) ? (int)rnd(5) : args;
        put(one_in(8) ? " (" : "(");
        for (int i = 0; i < args; i += 1)
        {
            put(i != 0 ? (one_in(3) ? "," : ", ") : "");
            if (!wild && i < 8 && ((macros[m].pasted >> i) & 1u) != 0u)
            {
                operand(in, true);
                if (one_in(6))
                {
                    // The first and the last token of an argument are pasted, and the others stay.
                    put(" ");
                    operand(in, false);
                }
            }
            else if (one_in(5))
            {
                put("%s", macros[level > 0 && !one_in(9) ? rnd((uint32_t)level) : rnd(MACROS)].name);
            }
            else if (!one_in(6))
            {
                tokens(in, depth + 1, 1 + (int)rnd(depth > 2 ? 2 : 5), level);
            }
        }
        put(")");
    }
}

// count tokens or so; in: the macro whose body this is, or NULL
static void tokens(Macro* in, int depth, int count, int level)
{
    for (int i = 0; i < count; i += 1)
    {
        const uint32_t kind = rnd(100);
        if (in != NULL && in->params > 0 && kind < 5 && depth < 3)
        {
            // A call, if the argument names a function-like macro.
            const int args = one_in(5) ? (int)rnd(4) : 2;
            put("%s%s(", in->param[rnd((uint32_t)in->params)], one_in(6) ? " " : "");
            for (int k = 0; k < args; k += 1)
            {
                put(k != 0 ? ", " : "");
                tokens(in, depth + 1, 1 + (int)rnd(2), level);
            }
            put(")");
        }
        else if (in != NULL && in->params > 0 && kind < 30)
        {
            const char* p = in->param[rnd((uint32_t)in->params)];
            put("%s", in->kind == 1 && one_in(3) ? "__VA_ARGS__" : p);
        }
        else if (in != NULL && in->kind == 1 && kind < 36)
        {
            put("__VA_ARGS__");
        }
        else if (in != NULL && in->params > 0 && kind < 42)
        {
            hashes(1);
            put("%s%s%s", one_in(3) ? " " : "", in->param[rnd((uint32_t)in->params)], one_in(60) ? "" : " ");
        }
        else if (in != NULL && depth == 0 && kind < 50 && i + 1 < count && i != 0 && !wild)
        {
            // Two operands that make a token, or so: what is left of an invalid paste depends on the way it was expanded.
            put(" ");
            operand(in, false);
            put(one_in(3) ? " " : "");
            hashes(2);
            blank();
            operand(in, false);
            put(" ");
        }
        else if (wild && in != NULL && depth == 0 && kind < 50 && i + 1 < count && i != 0)
        {
            hashes(2);
            blank();
            if (in->params > 0 && !one_in(4))
            {
                put("%s", in->param[rnd((uint32_t)in->params)]);
            }
            else
            {
                put("%s", one_in(3) ? PICK(numbers) : PICK(words));
            }
        }
        else if (in != NULL && in->kind != 0 && depth == 0 && kind < 54)
        {
            put("__VA_OPT__(");
            tokens(in, depth + 1, 1 + (int)rnd(3), level);
            put(")");
        }
        else if (in != NULL && in->params > 0 && kind < 56)
        {
            // What the parameter becomes may be the parentheses of a call.
            put("%s %s ", macros[level > 0 ? rnd((uint32_t)level) : rnd(MACROS)].name, in->param[rnd((uint32_t)in->params)]);
        }
        else if (kind < 70 && depth < 4)
        {
            call(in, depth, level);
        }
        else if (kind < 80)
        {
            put("%s", PICK(words));
        }
        else if (kind < 86)
        {
            put("%s", PICK(numbers));
        }
        else if (kind < 93)
        {
            put("%s", depth != 0 || !one_in(40) ? PICK(puncts) : ",");
        }
        else if (kind < 95)
        {
            put("%s", PICK(literals));
        }
        else if (kind < 96)
        {
            put("%s", one_in(2) ? "__LINE__" : "__COUNTER__");
        }
        else if (kind < 97 && wild)
        {
            static const char* const odd[] = { "@", "`", "\\", "\xc3\xa9", "\"open", "'", "#", "##", "\x01", "__VA_OPT__", "\\ \n", "\r" };
            const char* const o = PICK(odd);
            put("%s", whole && *o == '\'' ? "@" : o); // in a batch, B loses the message about an open constant in a header's macro
        }
        else if (depth < 4)
        {
            put("(");
            tokens(in, depth + 1, (int)rnd(4), level);
            put(")");
        }
        blank();
    }
}

// Again: keeps how the macro is called, which the other macros' texts rely on.
// What MFUZZ_FLAGS has, for both compilers. A macro is mostly defined again with its own text then, since `-std=c17` refuses another one.
static char* flags[8];
static int flag_count;

static char last[MACROS][4096]; // the line that defined each macro last

// The same definition again, or nearly: with another blank, one less, or another digit.
static void define_again(int m)
{
    char line[4200];
    size_t n = strlen(last[m]);
    memcpy(line, last[m], n + 1);
    if (n > 12 && one_in(3))
    {
        const size_t from = 8 + rnd((uint32_t)n - 9);
        const char* const at = memchr(line + from, one_in(3) ? '1' : ' ', n - from);
        const size_t i = at != NULL ? (size_t)(at - line) : 0;
        if (at != NULL && line[i] == '1')
        {
            line[i] = one_in(4) ? '2' : '1';
        }
        else if (at != NULL && one_in(2))
        {
            memmove(line + i + 1, line + i, n - i + 1);
            line[i] = one_in(2) ? ' ' : '\t';
        }
        else if (at != NULL)
        {
            memmove(line + i, line + i + 1, n - i);
        }
    }
    put("%s", line);
}

static void define(int m, bool again)
{
    const size_t begin = (size_t)used;
    Macro* const d = &macros[m];
    const int kept_params = d->params;
    const int kept_kind = d->kind;
    char name[40];
    snprintf(name, sizeof(name), names[(unsigned)(m * 5 + 1) % (sizeof(names) / sizeof(names[0]))], m);
    snprintf(d->name, sizeof(d->name), "%s", name);
    d->params = one_in(3) ? -1 : (int)rnd(5);
    d->kind = d->params >= 0 && one_in(4) ? 1 + (int)rnd(4) / 3 : 0;
    if (again && !one_in(20))
    {
        d->params = kept_params + (kept_kind == 2 ? 1 : 0);
        d->kind = kept_kind;
    }
    put(one_in(12) ? "# define %s" : "#define %s", name);
    if (d->params >= 0)
    {
        put("(");
        const uint32_t from = rnd(sizeof(params) / sizeof(params[0]));
        for (int i = 0; i < d->params; i += 1)
        {
            snprintf(d->param[i], sizeof(d->param[i]), "%s", params[(from + (uint32_t)i) % (sizeof(params) / sizeof(params[0]))]);
            put("%s%s", i != 0 ? (one_in(2) ? ", " : one_in(9) ? " , /* c */ " : ",") : "", d->param[i]);
        }
        if (d->kind == 2 && d->params == 0)
        {
            d->kind = 1;
        }
        put(d->kind == 1 ? (d->params != 0 ? ", ..." : "...") : (d->kind == 2 ? "..." : ""));
        put(")");
        d->params -= d->kind == 2 ? 1 : 0;
    }
    d->pasted = 0;
    calls = m < 4 ? 1 : (one_in(6) ? 5 : 2);
    const int size = one_in(6) ? 0 : (one_in(4) ? 1 : (one_in(12) ? 20 + (int)rnd(60) : 1 + (int)rnd(9)));
    put(d->params < 0 || one_in(2) ? " " : "");
    if (d->kind == 2)
    {
        d->params += 1; // its last name may be used
        tokens(d, 0, size, m);
        d->params -= 1;
    }
    else
    {
        tokens(d, 0, size, m);
    }
    put("\n");
    const size_t n = (size_t)used - begin;
    last[m][0] = 0;
    if ((size_t)used > begin && n < sizeof(last[m]))
    {
        memcpy(last[m], text + begin, n);
        last[m][n] = 0;
    }
}

// How the macros of a file are called is settled before their texts, which may name later ones.
static void shapes(int from, int to)
{
    for (int m = from; m < to; m += 1)
    {
        Macro* const d = &macros[m];
        snprintf(d->name, sizeof(d->name), names[(unsigned)(m * 5 + 1) % (sizeof(names) / sizeof(names[0]))], m);
        d->params = one_in(3) ? -1 : (one_in(2) ? 2 : (int)rnd(5));
        d->kind = d->params >= 0 && one_in(5) ? 1 + (int)rnd(4) / 3 : 0;
        d->kind = d->kind == 2 && d->params == 0 ? 1 : d->kind;
        d->params -= d->kind == 2 ? 1 : 0;
    }
}

static void definitions(int from, int to)
{
    for (int m = from; m < to; m += 1)
    {
        define(m, true);
    }
}

static void uses(int from, int count)
{
    for (int i = 0; i < count; i += 1)
    {
        const int m = from + (int)rnd((uint32_t)(MACROS - from));
        switch (rnd(12))
        {
            case 0: put("#undef %s\n", macros[m].name); break;
            case 1: put("#undef %s\n", macros[m].name); define(m, true); break;
            case 2:
            case 4:
                if ((flag_count != 0 ? !one_in(12) : one_in(2)) && last[m][0] != 0)
                {
                    define_again(m);
                }
                else
                {
                    define(m, true);
                }
                break;
            case 3: put("#ifdef %s\nin_%d;\n#endif\n", macros[m].name, i); break;
            default: break;
        }
        const int n = 1 + (int)rnd(3);
        calls = 5;
        for (int k = 0; k < n; k += 1)
        {
            call(NULL, 0, MACROS);
            put(one_in(6) ? "\n" : " ");
        }
        if (one_in(4))
        {
            tokens(NULL, 0, 1 + (int)rnd(4), MACROS);
        }
        put(";\n");
    }
}

// A family of macros that hand each other names that a `##` makes, calls and commas, as tests/compiler/cxx/check.c has them: the macros V and T are
// only ever named by a paste. All of them take any number of arguments, so nothing here is an error.
#define FAMILY 4
static void item(int callees, bool body, int depth)
{
    static const char* const plain[] = { "", "5", "a", "( 3 , 4 )", "- 1", "x1 y1" };
    static const char* const ends[] = { "a", "b", "c", "d" };
    static const char* const chains[] = { "J(V_ ## s, _1)", "J(W, V_ ## s)", "J(W, J(V, _ ## s))", "E(, s)", "J(# x, )", "S(V_ ## s)", "J(V_ ## s, V_ ## s)" };
    const uint32_t kind = rnd(depth < 3 ? 16 : 8);
    const char* const end = body ? "s" : PICK(ends);
    if (kind < 3)
    {
        put("%s", body ? "x" : PICK(plain));
    }
    else if (kind < 5)
    {
        put("T_%s%s", body ? " ## " : "", end);
    }
    else if (kind < 6)
    {
        put("%s", PICK(plain));
    }
    else if (kind < 7)
    {
        put("%s", body ? "# x" : "\"s\"");
    }
    else if (kind < 8)
    {
        put("%s", one_in(2) ? "P" : "A");
    }
    else if (kind < 10 && body)
    {
        put("%s", PICK(chains));
    }
    else
    {
        const int callee = (int)rnd(4 + (uint32_t)callees);
        put(callee < 4 ? "%.1s(" : "G%.0s%d(%s, ", &"PQAS"[callee < 4 ? callee : 0], callee - 4, end);
        for (uint32_t n = rnd(2); n < 2; n += 1)
        {
            item(callees, body, depth + 1);
            put("%s%s", one_in(4) ? " C(1) T_a" : "", n == 0 ? ", " : "");
        }
        put(")");
    }
}

static void family_macros(void)
{
    put("#define P(p, ...) p\n#define Q(p, ...) < __VA_ARGS__ >\n#define A Q\n#define R(p, q) [ q p ]\n#define C(p) R\n");
    put("#define JJ(a, b, ...) a ## b\n#define J(a, b, ...) JJ(a, b)\n#define E(e, s) J(W, e V_ ## s)\n");
    put("#define SS(x, ...) #x x\n#define S(x, ...) SS(x)\n");
    for (int i = 0; i < FAMILY; i += 1)
    {
        put("#define G%d(s, x, ...)", i);
        for (uint32_t n = 1 + rnd(3); n != 0; n -= 1)
        {
            put(" ");
            item(i, true, 0);
        }
        put("\n");
    }
}

static void family_uses(int count)
{
    static const char* const targets[] = { ",", "( 1 , 2 )", "", "7", "1 , 2", "P", "Q", "A", "x1 y1", "P ( 8 , 9 )", "G0", "__LINE__" };
    static const char* const names[] = { "a", "b", "V_c", "" };
    for (int i = 0; i < count; i += 1)
    {
        const char suffix = "abcd"[rnd(4)];
        if (one_in(2))
        {
            const bool name = one_in(3);
            put("#undef %c_%c\n", name ? 'V' : 'T', suffix);
            if (!one_in(4))
            {
                put("#define %c_%c %s\n", name ? 'V' : 'T', suffix, name ? names[suffix == 'c' ? 0 : rnd(4)] : PICK(targets));
            }
        }
        else
        {
            put("G%u(%c, ", rnd(FAMILY), suffix);
            item(FAMILY, false, 1);
            put(") ;\n");
        }
    }
}

static void save(const char* path)
{
    const int f = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0 || write(f, text, used) != (ssize_t)used)
    {
        perror(path);
        exit(2);
    }
    close(f);
}

extern char** environ;

static int run(const char* program, char** files, int count, const char* out)
{
    char* args[FILES + 3 + 8];
    args[0] = (char*)(uintptr_t)program;
    args[1] = (char*)(uintptr_t)"-c";
    for (int i = 0; i < flag_count; i += 1)
    {
        args[2 + i] = flags[i];
    }
    for (int i = 0; i < count; i += 1)
    {
        args[2 + flag_count + i] = files[i];
    }
    args[2 + flag_count + count] = NULL;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 1, out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&actions, 1, 2);
    pid_t child;
    int status = -1;
    if (posix_spawn(&child, program, &actions, NULL, args, environ) == 0)
    {
        waitpid(child, &status, 0);
    }
    posix_spawn_file_actions_destroy(&actions);
    return status;
}

// Keeps the lines with messages. A batch reads a unit that fails again, and where the names of the first reading's macros stand is then
// known better, in one build or the other.
static size_t messages(char* from, size_t n)
{
    size_t w = 0;
    for (size_t i = 0; i < n;)
    {
        const char* const end = memchr(from + i, '\n', n - i);
        const size_t size = (end != NULL ? (size_t)(end - from) + 1 : n) - i;
        const char* const at = memmem(from + i, size, "p", 1) != NULL ? memmem(from + i, size, "error: ", 7) : NULL;
        if (at != NULL)
        {
            memmove(from + w, at, size - (size_t)(at - from - (ptrdiff_t)i));
            w += size - (size_t)(at - from - (ptrdiff_t)i);
        }
        i += size;
    }
    return w;
}

// Leaves out the tokens' places. What is left of an invalid `##` has the call's place or none.
static size_t no_places(char* from, size_t n)
{
    size_t w = 0;
    bool place = false;
    for (size_t i = 0; i < n; i += 1)
    {
        place = (place && from[i] >= '0' && from[i] <= '9') || from[i] == '@';
        from[w] = from[i];
        w += place ? 0 : 1;
    }
    return w;
}

static size_t load(const char* path, char* to, size_t cap)
{
    const int f = open(path, O_RDONLY);
    const ssize_t n = f >= 0 ? read(f, to, cap) : -1;
    close(f);
    return n > 0 ? (size_t)n : 0;
}

int main(int argc, char** argv)
{
    if (argc < 5)
    {
        fprintf(stderr, "usage: mfuzz BASE NEW FIRST COUNT [JOBS] [batch]; the JOBS share the COUNT programs\n");
        return 2;
    }
    const char* const base = realpath(argv[1], NULL);
    const char* const head = realpath(argv[2], NULL);
    if (base == NULL || head == NULL)
    {
        perror("mfuzz");
        return 2;
    }
    const uint64_t first = strtoull(argv[3], NULL, 10);
    const uint64_t count = strtoull(argv[4], NULL, 10);
    const int jobs = argc > 5 ? atoi(argv[5]) : 4;
    const bool batch = argc > 6;
    char* const given = getenv("MFUZZ_FLAGS");
    for (char* f = given != NULL ? strtok(given, " ") : NULL; f != NULL && flag_count < 8; f = strtok(NULL, " "))
    {
        flags[flag_count] = f;
        flag_count += 1;
    }
    char root[64];
    snprintf(root, sizeof(root), "/dev/shm/mfuzz.%d", (int)getpid());
    mkdir(root, 0755);
    int bad = 0;
    for (int j = 0; j < jobs; j += 1)
    {
        if (fork() != 0)
        {
            continue;
        }
        char work[96];
        snprintf(work, sizeof(work), "%s/%d", root, j);
        mkdir(work, 0755);
        if (chdir(work) != 0)
        {
            _exit(2);
        }
        static char a[1 << 22];
        static char b[1 << 22];
        uint64_t differ = 0, refused = 0, too_big = 0, bytes = 0;
        for (uint64_t seed = first + (uint64_t)j; seed < first + count; seed += (uint64_t)jobs)
        {
            state = seed * UINT64_C(0x9e3779b97f4a7c15) + 0x1234567;
            state = state != 0 ? state : 1;
            for (int i = 0; i < 8; i += 1)
            {
                (void)rnd(2);
            }
            wild = one_in(6);
            whole = batch;
            const bool strict = one_in(4); // take the files as they come
            const bool headers = batch || one_in(2); // a #define waits for its name's first use only in a file that includes something
            char paths[FILES][16];
            char* files[FILES];
            const int n = batch ? FILES : 1;
            shapes(0, MACROS);
            memset(last, 0, sizeof(last));
            if (headers)
            {
                used = 0;
                put("#pragma once\n");
                definitions(0, 5);
                save("h1.h");
                used = 0;
                put("#ifndef H2\n#define H2\n");
                definitions(5, 9);
                put("extern int declared;\n");
                family_macros();
                put("#endif\n");
                save("h2.h");
            }
            Macro shared[MACROS];
            static char shared_last[MACROS][4096];
            memcpy(shared, macros, sizeof(shared));
            memcpy(shared_last, last, sizeof(shared_last));
            for (int i = 0; i < n; i += 1)
            {
                // One bad file makes the whole batch fail, and then only the messages are compared. So most batches have files that BASE takes.
                int tries = headers && !strict ? 16 : 1;
                bool again;
                do
                {
                    used = 0;
                    memcpy(macros, shared, sizeof(shared));
                    memcpy(last, shared_last, sizeof(shared_last));
                    if (headers)
                    {
                        if (one_in(4))
                        {
                            put("%s %s ;\n", macros[rnd(MACROS)].name, macros[rnd(MACROS)].name); // names that are known before their macros
                        }
                        put("%s", one_in(3) ? "#include \"h2.h\"\n#include \"h1.h\"\n" : "#include \"h1.h\"\n#include \"h2.h\"\n");
                    }
                    if (one_in(3))
                    {
                        // The table of names moves when it is full: here somewhere in what the macros do.
                        for (uint32_t left = rnd(1100); left != 0u; left -= 1u)
                        {
                            put("n%u%s", left, left % 16u != 0u ? " " : "\n");
                        }
                        put(";\n");
                    }
                    definitions(headers ? 9 : 0, MACROS);
                    if (one_in(2))
                    {
                        // Each once by itself: later plans are then made of kept ones.
                        for (int m = 0; m < MACROS; m += 1)
                        {
                            put("%s%s ;\n", macros[m].name, macros[m].params < 0 ? "" : macros[m].params < 2 ? "(k)" : macros[m].params == 2 ? "(k, 1)" : macros[m].params == 3 ? "(k,1,l)" : "(k,,1,l)");
                        }
                    }
                    if (one_in(2))
                    {
                        // Only the family: then nothing in the file is an error.
                        used = headers ? used : 0;
                        if (!headers)
                        {
                            family_macros();
                        }
                        family_uses(8 + (int)rnd(20));
                    }
                    else
                    {
                        uses(0, 6 + (int)rnd(14));
                    }
                    snprintf(paths[i], sizeof(paths[i]), "p%d.c", i);
                    files[i] = paths[i];
                    save(paths[i]);
                    tries -= 1;
                    again = tries > 0 && run(base, files + i, 1, "alone.txt") != 0;
                } while (again);
            }
            const int sa = run(base, files, n, "a.txt");
            const int sb = run(head, files, n, "b.txt");
            size_t la = load("a.txt", a, sizeof(a));
            size_t lb = load("b.txt", b, sizeof(b));
            if (batch && sa != 0 && sa == sb)
            {
                la = messages(a, la);
                lb = messages(b, lb);
            }
            la = wild ? no_places(a, la) : la;
            lb = wild ? no_places(b, lb) : lb;
            refused += sa != 0;
            bytes += la;
            // A program that grows until a pool is full may just fit in one run and not in the next.
            const bool full = memmem(a, la, "exhausted", 9) != NULL || memmem(b, lb, "exhausted", 9) != NULL || memmem(a, la, "capacity", 8) != NULL || memmem(b, lb, "capacity", 8) != NULL;
            too_big += full;
            if (full)
            {
            }
            else if (sa != sb || la != lb || memcmp(a, b, la) != 0)
            {
                differ += 1;
                char keep[160];
                snprintf(keep, sizeof(keep), "cp -r . %s/bad%llu", root, (unsigned long long)seed);
                if (differ <= 5000 && system(keep) == 0) // all of them, so that each can be looked at
                {
                    printf("DIFFER seed %llu: %s/bad%llu (exit %d and %d)\n", (unsigned long long)seed, root, (unsigned long long)seed, sa, sb);
                }
            }
        }
        printf("job %d: %llu differ, %llu refused, %llu too big, %llu KB\n", j, (unsigned long long)differ, (unsigned long long)refused, (unsigned long long)too_big, (unsigned long long)(bytes >> 10));
        fflush(stdout);
        _exit(differ != 0);
    }
    for (int j = 0; j < jobs; j += 1)
    {
        int status = 0;
        wait(&status);
        bad |= status;
    }
    return bad != 0;
}
