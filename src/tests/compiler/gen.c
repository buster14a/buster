// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Generated C expressions and initializers, from a compiler under test against clang and gcc (#5638).
//
//   wf_gen run --mode init|expr|wide|abi-v1|scope-v1|pp-v1|batch-v1|num-v1|limit-v1 --cases A..B [options]    cases A to B, shrinking each failure
//   wf_gen replay TOKEN [options]                         one program, and what each compiler makes of it
//   wf_gen self-test [options]                            a sound compiler passes, and planted faults are found and shrunk
//
// Options: --wf-cc BIN, --wf-arg ARG (repeated: the arguments that BIN gets first, such as --wf-opt and -O2), --clang BIN, --gcc BIN,
// --known FILE, --no-shrink, --jobs N, --dir DIR (kept).
//
// The tape. Every random choice is a small integer that gen_pick takes from a tape, and 0 is always the simplest choice. A case's
// number seeds its tape. A program is a function of its tape alone, so the tape, written as a token, replays it, and a failure
// shrinks by editing the integers and generating again: every candidate is a valid program too (gen_shrink). A tape that ends
// goes on with zeros. The idea is that of std/tape.blood in github.com/anomalyco/blood; nothing is copied from it.
//
// A case is one line of a unit with a function f<N>(out), which writes what it observed and returns how many bytes that is:
//   init   an object's bytes, from a random type and an initializer for it: file-scope, static local or automatic.
//   expr   an expression's value and that of each variable that it assigns, eight bytes each. The generator evaluates each node as
//          it draws it and takes another operator where the result would be undefined, so a program is defined by construction,
//          and clang and gcc must both give the generator's value.
//   wide   an expression too, with 128-bit integers and `long double` among its types, more kinds of objects (_Atomic, thread-local,
//          compound literals, members that aren't aligned), more forms (gen_expr_wide) and constant expressions, which the compiler
//          must evaluate itself. A mode of its own, so that the numbers of the `expr` cases keep their programs.
//   abi-v1 the shared scalar types, forms and places of gen_model.h, with a value from the wide mode's tape.
//   scope-v1 the sequence of values read across block entries and exits, as an argument or result.
//   pp-v1 C17 macro rescanning, token pasting and stringification, as an argument or result.
//   batch-v1 object-byte and value isolation after another unit with different macros, headers or flags.
//   num-v1 integer endpoints and neighbors and floating-point midpoints, compile-time and runtime, as an argument or result.
//   limit-v1 each registered compiler limit just below, at and above its bound, as an argument or result.
//
// The judge (gen_judge) puts many cases in a unit. clang and gcc drop the lines that they refuse. The compiler under test must
// accept the rest: a unit that it refuses is halved until the cases at fault are alone. One program prints every case's bytes,
// behind a signal handler. Before each case the stack is filled with a byte that differs from compiler to compiler, so a byte
// that C leaves unspecified (padding of an automatic object) differs between clang and gcc, and isn't compared. Pointers are
// replaced by what they point to. What fails is judged again in a unit of its own, since one wrong case can damage another; what
// is right there still fails, as `beside`. A program under test that answers every case and then doesn't end with 0 fails its
// last, and where that one fails already, the run fails for the status itself, whatever the list says.
//
// --known has `MODE TAB CASE TAB RESULT TAB #ISSUE` for each failure that is known, RESULT being wrong, crash, refused or beside, and
// `-` for the issue of each case that clang and gcc leave out, which is invalid or disagree. Any other result than the listed one,
// or than right for a case that isn't listed, fails the run, so no case stops being compared unseen. Without a list a run fails when
// its compilers completed fewer than half of its cases.
//
// Layout: processes and files; the tape and text; initializers (gen_init); expressions (gen_expr); programs (gen_program); the
// judge; shrinking; runs (gen_run); the faulty compiler and the self-test; main.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "gen_model.h"
#include "search.h"

#define BUSTER_GEN_TAPE 1024u
#define BUSTER_GEN_DIGITS 62 // smaller choices are one letter or digit of a token
#define BUSTER_GEN_ESCAPE '~' // larger choices are this and two digits
#define BUSTER_GEN_TOKEN (3 * BUSTER_GEN_TAPE + sizeof("scope-v1:"))
#define BUSTER_GEN_TEXT (96u * 1024u)
#define BUSTER_GEN_UNIT 200u // cases in a unit
#define BUSTER_GEN_SPANS 512u
#define BUSTER_GEN_NODES 256u
#define BUSTER_GEN_VARS 128u
#define BUSTER_GEN_SLOTS (2u * (BUSTER_GEN_VARS + 1u)) // an expression's value and its variables', of up to 16 bytes
#define BUSTER_GEN_OUT 65536u
#define BUSTER_GEN_ARGS 16u
#define BUSTER_GEN_JOBS 64u
#define BUSTER_GEN_KNOWN 4096u
#define BUSTER_GEN_SEEN 65536u
#define BUSTER_GEN_REASON 200u
#define BUSTER_GEN_PATH 128u
#define BUSTER_GEN_SECONDS 60u
#define BUSTER_GEN_IMAGE "-Wl,-Ttext-segment=0x5a000000" // no constant that a program can hold has these bytes, so none looks like an address; lld has no such option
#define BUSTER_GEN_IMAGE_MOVED "-Wl,-Ttext-segment=0x5a111000" // the same image, where the second and third byte of every address differ
#define BUSTER_GEN_COUNT(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

typedef enum GenMode GenMode;
enum GenMode
{
    GEN_INIT,
    GEN_EXPR,
    GEN_WIDE,
    GEN_ABI_V1,
    GEN_SCOPE_V1,
    GEN_PP_V1,
    GEN_BATCH_V1,
    GEN_NUM_V1,
    GEN_LIMIT_V1,
};

static const char* const gen_mode_names[] = { "init", "expr", "wide", "abi-v1", "scope-v1", "pp-v1", "batch-v1", "num-v1", "limit-v1" };

static bool gen_shared_mode(GenMode mode)
{
    return mode == GEN_ABI_V1 || mode == GEN_SCOPE_V1 || mode == GEN_PP_V1 || mode == GEN_BATCH_V1 || mode == GEN_NUM_V1 || mode == GEN_LIMIT_V1;
}

typedef struct GenCfg GenCfg;
struct GenCfg
{
    char self[PATH_MAX];
    const char* wf_cc;
    const char* wf_args[BUSTER_GEN_ARGS];
    uint32_t wf_arg_count;
    bool has_wf_cc;
    bool has_level;
    uint32_t level;
    WfSearch search;
    const char* clang;
    const char* gcc;
    const char* known;
    const char* token;
    char dir[PATH_MAX - 512];
    bool keep_dir;
    uint32_t shrink; // the failures to shrink at most, the first ones
    bool replay_shrink;
    bool quiet;
    GenMode mode;
    bool has_mode;
    bool has_cases;
    uint32_t first;
    uint32_t last;
    uint32_t jobs;
};

// ---------------------------------------------------------------------------
// 1. Processes and files
// ---------------------------------------------------------------------------

// ARGV's exit status, 128 and its signal, or -1. OUT gets what it prints and ERR its messages.
// When CWD is non-NULL, resolves a relative argv[0] before chdir(CWD) in the child.
static int gen_exec_in(const char* cwd, char* const argv[], const char* out, const char* err, uint32_t seconds)
{
    char resolved[PATH_MAX];
    const char* exe = argv[0];
    if (cwd != NULL && strchr(exe, '/') != NULL && exe[0] != '/')
    {
        char here[PATH_MAX];
        if (getcwd(here, sizeof(here)) != NULL && (size_t)snprintf(resolved, sizeof(resolved), "%s/%s", here, exe) < sizeof(resolved))
        {
            exe = resolved;
        }
    }
    const pid_t pid = fork();
    if (pid == 0)
    {
        const int in = open("/dev/null", O_RDONLY);
        const int fd_out = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        const int fd_err = open(err, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (in >= 0 && fd_out >= 0 && fd_err >= 0 && dup2(in, STDIN_FILENO) >= 0 && dup2(fd_out, STDOUT_FILENO) >= 0 && dup2(fd_err, STDERR_FILENO) >= 0 &&
            (cwd == NULL || chdir(cwd) == 0))
        {
            (void)alarm(seconds);
            (void)execvp(exe, argv);
        }
        _exit(127);
    }
    int status = -1;
    pid_t got = -1;
    do
    {
        got = pid > 0 ? waitpid(pid, &status, 0) : -1;
    }
    while (got < 0 && pid > 0 && errno == EINTR);
    return got != pid || pid <= 0 ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
}

static int gen_exec(char* const argv[], const char* out, const char* err, uint32_t seconds)
{
    return gen_exec_in(NULL, argv, out, err, seconds);
}

// PATH's bytes with a NUL after them, or NULL.
static char* gen_read(const char* path, size_t* bytes)
{
    char* data = NULL;
    *bytes = 0u;
    FILE* const file = fopen(path, "rb");
    struct stat st;
    if (file != NULL && fstat(fileno(file), &st) == 0)
    {
        data = malloc((size_t)st.st_size + 1u);
        if (data != NULL)
        {
            *bytes = fread(data, 1u, (size_t)st.st_size, file);
            data[*bytes] = '\0';
        }
    }
    if (file != NULL)
    {
        (void)fclose(file);
    }
    return data;
}

// Removes DIR, which this program made, and what is in it: files, and directories that hold only files.
static void gen_remove_dir(const char* dir, uint32_t depth)
{
    DIR* const d = opendir(dir);
    const struct dirent* entry = NULL;
    while (d != NULL && (entry = readdir(d)) != NULL)
    {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0 && unlinkat(dirfd(d), entry->d_name, 0) != 0 && depth > 0u)
        {
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
            gen_remove_dir(path, depth - 1u);
        }
    }
    if (d != NULL)
    {
        (void)closedir(d);
    }
    (void)rmdir(dir);
}

// ---------------------------------------------------------------------------
// 2. The tape and text
// ---------------------------------------------------------------------------

typedef struct GenTape GenTape;
struct GenTape
{
    uint8_t draws[BUSTER_GEN_TAPE];
    uint32_t count; // choices given; after them come random ones, or zeros
    uint32_t at;
    uint64_t random; // 0: no random choices
};

// The choices that a node of a program took. Shrinking removes a node, or puts one of its inner nodes in its place.
typedef struct GenSpan GenSpan;
struct GenSpan
{
    uint32_t begin;
    uint32_t end;
};

// A type of the init mode: a scalar, an array of `child`, or a record whose members are linked from `child` by `next`.
typedef enum GenKind GenKind;
enum GenKind
{
    GEN_SCALAR,
    GEN_BITS,
    GEN_PAD_BITS, // an unnamed bit-field, which no initializer reaches
    GEN_ARRAY,
    GEN_STRUCT,
    GEN_UNION,
};

typedef struct GenNode GenNode;
struct GenNode
{
    GenKind kind;
    GenType scalar;
    uint32_t count;  // elements, or a bit-field's width
    uint32_t child;
    uint32_t next;
    bool named;
    bool packed;
};

typedef struct GenVar GenVar;
struct GenVar
{
    char name[40];
    uint8_t type;
    bool assigned;
    bool local;
    bool plain; // its address is an aligned pointer to its type, perhaps a volatile one
    __int128 i;
    long double f;
};

typedef struct Gen Gen;
struct Gen
{
    GenTape* tape;
    uint32_t id;
    bool overflow; // a limit was reached: the program is left out
    GenSpan spans[BUSTER_GEN_SPANS];
    uint32_t span_count;

    char* text; // the case's line
    size_t length;

    GenNode nodes[BUSTER_GEN_NODES]; // init; node 0 is none
    uint32_t node_count;
    bool automatic;

    GenVar vars[BUSTER_GEN_VARS]; // expr
    uint32_t var_count;
    bool live;     // the node being drawn is evaluated: not in an arm that isn't taken
    bool wide;     // the mode
    bool constant; // draw a constant expression: no object, call or comma
    bool integral; // and no floating type
    uint32_t temporaries;
    char* globals; // declarations before and in the function
    size_t globals_length;
    char* locals;
    size_t locals_length;
    char* strings; // the nodes' text
    size_t strings_length;
    uint64_t expect[BUSTER_GEN_SLOTS];
    uint32_t expect_count;
};

static uint64_t gen_random(uint64_t* state)
{
    *state += UINT64_C(0x9e3779b97f4a7c15);
    uint64_t z = *state;
    z = (z ^ (z >> 30u)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27u)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31u);
}

static void gen_seed(GenTape* tape, GenMode mode, uint32_t number)
{
    memset(tape, 0, sizeof(*tape));
    tape->random = ((uint64_t)number << 8u) | ((uint64_t)mode << 1u) | 1u;
    if (mode == GEN_ABI_V1)
    {
        const GenAbiCase row = gen_abi_case(number);
        tape->draws[0] = row.type;
        tape->draws[1] = row.form;
        tape->draws[2] = row.place;
        tape->count = 3;
    }
    else if (mode == GEN_SCOPE_V1)
    {
        tape->count = gen_scope_prefix(tape->draws, number);
    }
    else if (mode == GEN_PP_V1)
    {
        tape->count = gen_pp_prefix(tape->draws, number);
    }
    else if (mode == GEN_BATCH_V1)
    {
        tape->count = gen_batch_prefix(tape->draws, number);
    }
    else if (mode == GEN_NUM_V1)
    {
        tape->count = gen_num_prefix(tape->draws, number);
    }
    else if (mode == GEN_LIMIT_V1)
    {
        tape->count = gen_limit_prefix(tape->draws, number);
    }
}

// A choice below N. A given choice that is too large for this place becomes 0.
static uint32_t gen_pick(Gen* g, uint32_t n)
{
    GenTape* const t = g->tape;
    uint32_t value = 0u;
    if (t->at < BUSTER_GEN_TAPE)
    {
        if (t->at < t->count)
        {
            value = t->draws[t->at] < n ? t->draws[t->at] : 0u;
        }
        else if (t->random != 0u)
        {
            value = (uint32_t)(gen_random(&t->random) % n);
        }
        t->draws[t->at] = (uint8_t)value;
        t->at += 1u;
    }
    else
    {
        g->overflow = true;
    }
    return value;
}

static void gen_span(Gen* g, uint32_t begin)
{
    if (g->span_count < BUSTER_GEN_SPANS && g->tape->at > begin)
    {
        g->spans[g->span_count] = (GenSpan){
            .begin = begin,
            .end = g->tape->at,
        };
        g->span_count += 1u;
    }
}

// Appends to one of the program's buffers of BUSTER_GEN_TEXT bytes.
static void __attribute__((format(printf, 4, 5))) gen_put(Gen* g, char* text, size_t* length, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    const size_t room = BUSTER_GEN_TEXT - *length;
    const int n = vsnprintf(text + *length, room, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= room)
    {
        g->overflow = true;
        text[*length] = '\0';
    }
    else
    {
        *length += (size_t)n;
    }
}

#define BUSTER_GEN_PUT(g, ...) gen_put((g), (g)->text, &(g)->length, __VA_ARGS__)

static char gen_digit(uint32_t value)
{
    return "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"[value % BUSTER_GEN_DIGITS];
}

static uint32_t gen_digit_value(char c)
{
    uint32_t value = 0;
    while (value < BUSTER_GEN_DIGITS && gen_digit(value) != c)
    {
        value += 1;
    }
    return value;
}

// The mode and a colon, then a digit for each choice; larger choices are escaped. The zeros at the end are left out.
static void gen_token(GenMode mode, const GenTape* tape, char out[BUSTER_GEN_TOKEN])
{
    uint32_t n = (uint32_t)sprintf(out, "%s:", gen_mode_names[mode]);
    for (uint32_t i = 0u; i < tape->count; i += 1u)
    {
        const uint32_t value = tape->draws[i];
        if (value < BUSTER_GEN_DIGITS)
        {
            out[n] = gen_digit(value);
            n += 1;
        }
        else
        {
            out[n] = BUSTER_GEN_ESCAPE;
            out[n + 1] = gen_digit(value / BUSTER_GEN_DIGITS);
            out[n + 2] = gen_digit(value % BUSTER_GEN_DIGITS);
            n += 3;
        }
    }
    out[n] = '\0';
}

static bool gen_parse_token(const char* token, GenMode* mode, GenTape* tape)
{
    memset(tape, 0, sizeof(*tape));
    bool ok = false;
    const char* digits = token;
    for (uint32_t m = 0; !ok && m < BUSTER_GEN_COUNT(gen_mode_names); m += 1)
    {
        const size_t length = strlen(gen_mode_names[m]);
        if (strncmp(token, gen_mode_names[m], length) == 0 && token[length] == ':')
        {
            *mode = (GenMode)m;
            digits = token + length + 1;
            ok = true;
        }
    }
    while (ok && *digits != '\0')
    {
        uint32_t value = 0u;
        if (*digits == BUSTER_GEN_ESCAPE)
        {
            if (digits[1] == '\0' || digits[2] == '\0')
            {
                ok = false;
            }
            else
            {
                const uint32_t high = gen_digit_value(digits[1]);
                const uint32_t low = gen_digit_value(digits[2]);
                value = high * BUSTER_GEN_DIGITS + low;
                ok = high < BUSTER_GEN_DIGITS && low < BUSTER_GEN_DIGITS && value >= BUSTER_GEN_DIGITS && value <= UINT8_MAX;
                digits += 3;
            }
        }
        else
        {
            value = gen_digit_value(*digits);
            ok = value < BUSTER_GEN_DIGITS;
            digits += 1;
        }
        if (ok && tape->count < BUSTER_GEN_TAPE)
        {
            tape->draws[tape->count] = (uint8_t)value;
            tape->count += 1u;
        }
        else
        {
            ok = false;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 3. Initializers
// ---------------------------------------------------------------------------

typedef struct GenTypeInfo GenTypeInfo;
struct GenTypeInfo
{
    const char* name;
    uint32_t bits;
    bool is_signed;
};

#define BUSTER_GEN_TYPE(id, expr, spelling, width, sign, ...) [GEN_T_##id] = { spelling, width, sign },
static const GenTypeInfo gen_types[] = {
    BUSTER_GEN_ABI_TYPES(BUSTER_GEN_TYPE)
    [GEN_T_PLAIN_CHAR] = { "char", 8, CHAR_MIN < 0 },
    [GEN_T_INT_POINTER] = { .name = "int *" },
    [GEN_T_STRING] = { .name = "const char *" },
    [GEN_T_BITS] = { "int", 20u, true },
    [GEN_T_UBITS] = { "unsigned", 20u, false },
};
#undef BUSTER_GEN_TYPE

// init's two tape orders. The nodes themselves carry the same type IDs as expressions.
static const GenType gen_scalars[] = {
    GEN_T_INT,
    GEN_T_PLAIN_CHAR,
    GEN_T_UCHAR,
    GEN_T_SHORT,
    GEN_T_USHORT,
    GEN_T_UNSIGNED,
    GEN_T_LONG,
    GEN_T_ULONG,
    GEN_T_BOOL,
    GEN_T_FLOAT,
    GEN_T_DOUBLE,
    GEN_T_LDOUBLE,
    GEN_T_INT_POINTER,
    GEN_T_STRING,
};

static const GenType gen_bit_types[] = { GEN_T_INT, GEN_T_UNSIGNED, GEN_T_UCHAR, GEN_T_LONG, GEN_T_BOOL };

static uint32_t gen_node(Gen* g, GenKind kind)
{
    uint32_t index = 0u;
    if (g->node_count < BUSTER_GEN_NODES)
    {
        index = g->node_count;
        g->node_count += 1u;
        g->nodes[index] = (GenNode){
            .kind = kind,
            .named = true,
        };
    }
    else
    {
        g->overflow = true;
    }
    return index;
}

// A random type. The recursion here and in the initializer's functions is bounded by DEPTH, which is at most 3.
static uint32_t gen_type(Gen* g, uint32_t depth)
{
    const uint32_t begin = g->tape->at;
    const uint32_t choice = depth > 0u ? gen_pick(g, 7u) : 0u;
    uint32_t index = 0u;
    if (choice <= 1u)
    {
        index = gen_node(g, GEN_SCALAR);
        g->nodes[index].scalar = gen_scalars[gen_pick(g, BUSTER_GEN_COUNT(gen_scalars))];
    }
    else if (choice == 2u)
    {
        index = gen_node(g, GEN_ARRAY);
        g->nodes[index].count = 1u + gen_pick(g, 3u);
        const uint32_t child = gen_type(g, depth - 1u);
        g->nodes[index].child = child;
    }
    else if (choice == 3u)
    {
        index = gen_node(g, GEN_ARRAY);
        g->nodes[index].count = 2u + gen_pick(g, 4u);
        const uint32_t child = gen_node(g, GEN_SCALAR);
        g->nodes[child].scalar = GEN_T_PLAIN_CHAR;
        g->nodes[index].child = child;
    }
    else
    {
        index = gen_node(g, choice == 6u ? GEN_UNION : GEN_STRUCT);
        g->nodes[index].packed = gen_pick(g, 12u) == 11u;
        const uint32_t count = 1u + gen_pick(g, 4u);
        uint32_t previous = 0u;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const uint32_t member_begin = g->tape->at;
            const uint32_t form = gen_pick(g, 8u);
            uint32_t member = 0u;
            if (form == 6u || (form == 7u && i > 0u && gen_pick(g, 3u) == 2u))
            {
                member = gen_node(g, form == 6u ? GEN_BITS : GEN_PAD_BITS);
                const GenType type = gen_bit_types[gen_pick(g, BUSTER_GEN_COUNT(gen_bit_types))];
                g->nodes[member].scalar = type;
                g->nodes[member].count = type == GEN_T_BOOL ? 1 : 1 + gen_pick(g, 8);
            }
            else
            {
                member = gen_type(g, depth - 1u);
                const GenKind kind = g->nodes[member].kind;
                g->nodes[member].named = !((kind == GEN_STRUCT || kind == GEN_UNION) && gen_pick(g, 4u) == 3u);
            }
            if (previous == 0u)
            {
                g->nodes[index].child = member;
            }
            else
            {
                g->nodes[previous].next = member;
            }
            previous = member;
            gen_span(g, member_begin);
        }
    }
    gen_span(g, begin);
    return index;
}

// NODE's declaration of NAME, without a semicolon. OPEN leaves out the outer array's length.
static void gen_declare(Gen* g, uint32_t node, const char* name, bool open)
{
    char suffix[96] = "";
    size_t length = 0u;
    uint32_t at = node;
    while (g->nodes[at].kind == GEN_ARRAY)
    {
        const int n = at == node && open ? snprintf(suffix + length, sizeof(suffix) - length, "[]") : snprintf(suffix + length, sizeof(suffix) - length, "[%u]", g->nodes[at].count);
        length += (size_t)n;
        at = g->nodes[at].child;
    }
    const GenNode* const base = &g->nodes[at];
    if (base->kind == GEN_STRUCT || base->kind == GEN_UNION)
    {
        BUSTER_GEN_PUT(g, "%s%s { ", base->kind == GEN_STRUCT ? "struct" : "union", base->packed ? " __attribute__((packed))" : "");
        for (uint32_t m = base->child; m != 0u; m = g->nodes[m].next)
        {
            char member[24];
            snprintf(member, sizeof(member), "m%u", m);
            gen_declare(g, m, g->nodes[m].named && g->nodes[m].kind != GEN_PAD_BITS ? member : "", false);
            BUSTER_GEN_PUT(g, "; ");
        }
        BUSTER_GEN_PUT(g, "}");
    }
    else
    {
        BUSTER_GEN_PUT(g, "%s", gen_types[base->scalar].name);
    }
    BUSTER_GEN_PUT(g, "%s%s%s", name[0] != '\0' ? " " : "", name, suffix);
    if (base->kind == GEN_BITS || base->kind == GEN_PAD_BITS)
    {
        BUSTER_GEN_PUT(g, " : %u", base->count);
    }
}

static void gen_init_scalar(Gen* g, GenType scalar)
{
    static const char* const whole[] = { "1", "0", "2", "'a'", "3 + 4", "sizeof(int)", "2.9", "\"ab\"[1]", "1 ? 5 : 6", "(unsigned char)300", "0x7f", "-1", "~5", "(short)70000", "gi", "gi + 2", "gc" };
    static const char* const boolean[] = { "1", "0", "2", "0.5", "gi", "gc" };
    static const char* const real[] = { "1", "0", "0.5", "-2.25f", "1.5L", "(1 + 2) / 2.0", "'a'", "-3", "gd", "gi" };
    static const char* const pointer[] = { "&gi", "0", "&ga[1]", "ga", "(int *)0", "ga + 2", "&(int){7}" };
    static const char* const string[] = { "\"abc\"", "0", "\"x\" \"yz\"", "\"q\" + 1", "&\"hello\"[2]" };
    const char* const* list = whole;
    uint32_t count = 0u; // the choices for a static object; `more` follow for an automatic one
    uint32_t more = 0u;
    switch (scalar)
    {
        case GEN_T_BOOL:
            list = boolean;
            count = 4u;
            more = 2u;
            break;
        case GEN_T_FLOAT:
        case GEN_T_DOUBLE:
        case GEN_T_LDOUBLE:
            list = real;
            count = 8u;
            more = 2u;
            break;
        case GEN_T_INT_POINTER:
            list = pointer;
            count = g->automatic ? 6u : 7u; // an automatic object's compound literal is gone when its bytes are read
            break;
        case GEN_T_STRING:
            list = string;
            count = 5u;
            break;
        default:
            count = 14;
            more = 3;
            break;
    }
    BUSTER_GEN_PUT(g, "%s", list[gen_pick(g, count + (g->automatic ? more : 0u))]);
}

static bool gen_is_char_array(const Gen* g, uint32_t node)
{
    return g->nodes[node].kind == GEN_ARRAY && g->nodes[g->nodes[node].child].kind == GEN_SCALAR && g->nodes[g->nodes[node].child].scalar == GEN_T_PLAIN_CHAR;
}

// A record's first member from MEMBER on that an initializer reaches, or 0.
static uint32_t gen_reached(const Gen* g, uint32_t member)
{
    uint32_t at = member;
    while (at != 0u && g->nodes[at].kind == GEN_PAD_BITS)
    {
        at = g->nodes[at].next;
    }
    return at;
}

static void gen_braced(Gen* g, uint32_t node);

// One object's initializer: a scalar, a string, a braced list or, unless WHOLE, the items of a list without its braces. Those
// items reach every element, so what follows them is the next object's. Where the first of them starts with a brace, C gives the
// brace to the whole list: then the program means something else, or clang refuses it and it is left out (about 3% of the cases).
static void gen_item(Gen* g, uint32_t node, bool whole)
{
    const uint32_t begin = g->tape->at;
    const GenNode n = g->nodes[node];
    if (n.kind == GEN_SCALAR || n.kind == GEN_BITS)
    {
        const bool braces = gen_pick(g, 12u) == 11u;
        BUSTER_GEN_PUT(g, "%s", braces ? "{ " : "");
        gen_init_scalar(g, n.scalar);
        BUSTER_GEN_PUT(g, "%s", braces ? " }" : "");
    }
    else if (gen_is_char_array(g, node) && gen_pick(g, 2u) == 0u)
    {
        const bool braces = gen_pick(g, 6u) == 5u;
        const uint32_t length = gen_pick(g, n.count + 1u);
        BUSTER_GEN_PUT(g, "%s\"%.*s\"%s", braces ? "{ " : "", (int)length, "abcdefgh", braces ? " }" : "");
    }
    else if (whole || gen_pick(g, 2u) == 0u)
    {
        gen_braced(g, node);
    }
    else if (n.kind == GEN_ARRAY)
    {
        for (uint32_t i = 0u; i < n.count; i += 1u)
        {
            BUSTER_GEN_PUT(g, "%s", i > 0u ? ", " : "");
            gen_item(g, n.child, false);
        }
    }
    else
    {
        bool first = true;
        for (uint32_t m = gen_reached(g, n.child); m != 0u; m = n.kind == GEN_UNION ? 0u : gen_reached(g, g->nodes[m].next))
        {
            BUSTER_GEN_PUT(g, "%s", first ? "" : ", ");
            gen_item(g, m, false);
            first = false;
        }
    }
    gen_span(g, begin);
}

// The rest of a designator that starts at NODE, whose own part is written: `.m3[1]`. Returns the object that it names.
static uint32_t gen_path(Gen* g, uint32_t node)
{
    uint32_t at = node;
    bool more = true;
    while (more)
    {
        const GenNode n = g->nodes[at];
        more = !n.named || ((n.kind == GEN_ARRAY || n.kind == GEN_STRUCT || n.kind == GEN_UNION) && gen_pick(g, 3u) == 2u);
        if (more && n.kind == GEN_ARRAY)
        {
            BUSTER_GEN_PUT(g, "[%u]", gen_pick(g, n.count));
            at = n.child;
        }
        else if (more)
        {
            uint32_t member = gen_reached(g, n.child);
            for (uint32_t skip = gen_pick(g, 4u); skip > 0u && gen_reached(g, g->nodes[member].next) != 0u; skip -= 1u)
            {
                member = gen_reached(g, g->nodes[member].next);
            }
            if (g->nodes[member].named)
            {
                BUSTER_GEN_PUT(g, ".m%u", member);
            }
            at = member;
        }
    }
    return at;
}

// A list in braces for an array or a record. A designator can go into the element that it names; then the list goes on only
// with another one, because without it the next item belongs inside that element.
static void gen_braced(Gen* g, uint32_t node)
{
    const GenNode n = g->nodes[node];
    const bool array = n.kind == GEN_ARRAY;
    uint32_t index = 0u;
    uint32_t member = array ? n.child : gen_reached(g, n.child);
    bool inside = false;
    bool more = true;
    bool first = true;
    BUSTER_GEN_PUT(g, "{ ");
    while (more)
    {
        const uint32_t begin = g->tape->at;
        const uint32_t form = gen_pick(g, 9u);
        const bool ended = array ? index >= n.count : member == 0u;
        if ((form == 8u && !first) || ((inside || ended) && form < 5u))
        {
            more = false;
        }
        else
        {
            uint32_t target = member;
            bool whole = false;
            BUSTER_GEN_PUT(g, "%s", first ? "" : ", ");
            if (form >= 5u && form < 8u)
            {
                if (array)
                {
                    index = gen_pick(g, n.count);
                    const uint32_t last = form == 7u ? index + gen_pick(g, n.count - index) : index;
                    if (form == 7u)
                    {
                        BUSTER_GEN_PUT(g, "[%u ... %u]", index, last);
                    }
                    else
                    {
                        BUSTER_GEN_PUT(g, "[%u]", index);
                    }
                    index = last;
                    whole = form == 7u;
                    target = whole ? n.child : gen_path(g, n.child);
                    inside = target != n.child;
                }
                else
                {
                    // The path of a record starts in it, so its first step is a member.
                    member = gen_reached(g, n.child);
                    for (uint32_t skip = gen_pick(g, 4u); skip > 0u && gen_reached(g, g->nodes[member].next) != 0u; skip -= 1u)
                    {
                        member = gen_reached(g, g->nodes[member].next);
                    }
                    if (g->nodes[member].named)
                    {
                        BUSTER_GEN_PUT(g, ".m%u", member);
                    }
                    target = gen_path(g, member);
                    inside = target != member;
                }
                BUSTER_GEN_PUT(g, " = ");
            }
            gen_item(g, target, whole);
            first = false;
            index += 1u;
            member = array ? n.child : n.kind == GEN_UNION ? 0u : gen_reached(g, g->nodes[member].next);
            more = more && (n.kind != GEN_UNION);
            gen_span(g, begin);
        }
    }
    BUSTER_GEN_PUT(g, " }");
}

// Clears what F wrote of the six bytes after each `long double` of NODE, the object at PATH in OBJECT: C says nothing about them in an
// automatic object, and an optimizer leaves them as they were. With ELEMENTS, PATH has the index k of OBJECT's elements. The recursion is
// that of the type.
static void gen_clear_padding(Gen* g, uint32_t node, const char* object, const char* path, bool elements)
{
    const GenNode* const n = &g->nodes[node];
    char inner[BUSTER_GEN_PATH];
    if (n->kind == GEN_SCALAR && n->scalar == GEN_T_LDOUBLE)
    {
        if (elements)
        {
            BUSTER_GEN_PUT(g, "for (unsigned long k = 0; k < sizeof %s / sizeof *%s; k++) ", object, object);
        }
        BUSTER_GEN_PUT(g, "memset(out + ((char *)&%s - (char *)&%s) + 10, 0, 6); ", path, object);
    }
    else if (n->kind == GEN_ARRAY)
    {
        for (uint32_t i = 0u; i < n->count; i += 1u)
        {
            snprintf(inner, sizeof(inner), "%s[%u]", path, i);
            gen_clear_padding(g, n->child, object, inner, elements);
        }
    }
    else if (n->kind == GEN_STRUCT || n->kind == GEN_UNION)
    {
        for (uint32_t m = n->child; m != 0u; m = g->nodes[m].next)
        {
            snprintf(inner, sizeof(inner), g->nodes[m].named ? "%s.m%u" : "%s", path, m);
            gen_clear_padding(g, m, object, inner, elements);
        }
    }
}

static void gen_init(Gen* g)
{
    g->node_count = 1u;
    const uint32_t storage = gen_pick(g, 4u); // file scope, automatic, static local, external
    g->automatic = storage == 1u;
    const uint32_t type = gen_type(g, 1u + gen_pick(g, 3u));
    uint32_t object = type;
    if (g->nodes[type].kind == GEN_SCALAR)
    {
        object = gen_node(g, GEN_ARRAY);
        g->nodes[object].count = 3u;
        g->nodes[object].child = type;
    }
    const bool open = g->nodes[object].kind == GEN_ARRAY && gen_pick(g, 4u) == 3u;
    char name[24];
    snprintf(name, sizeof(name), "o%u", g->id);
    if (storage == 1u || storage == 2u)
    {
        BUSTER_GEN_PUT(g, "unsigned long f%u(unsigned char *out) { %s", g->id, storage == 2u ? "static " : "");
    }
    else
    {
        BUSTER_GEN_PUT(g, "%s", storage == 0u ? "static " : "");
    }
    gen_declare(g, object, name, open);
    BUSTER_GEN_PUT(g, " = ");
    gen_braced(g, object);
    BUSTER_GEN_PUT(g, "; ");
    if (storage == 0u || storage == 3u)
    {
        BUSTER_GEN_PUT(g, "unsigned long f%u(unsigned char *out) { ", g->id);
    }
    BUSTER_GEN_PUT(g, "memcpy(out, &%s, sizeof %s); ", name, name);
    if (g->automatic)
    {
        char path[BUSTER_GEN_PATH];
        snprintf(path, sizeof(path), "%s%s", name, open ? "[k]" : "");
        gen_clear_padding(g, open ? g->nodes[object].child : object, name, path, open);
    }
    BUSTER_GEN_PUT(g, "return sizeof %s; }", name);
}

// ---------------------------------------------------------------------------
// 4. Expressions
// ---------------------------------------------------------------------------

// A drawn expression: its text, and its type and value. Integers are in `i` (an unsigned __int128 as the __int128 of the same bits) and
// floating values in `f`.
typedef struct GenValue GenValue;
struct GenValue
{
    const char* text;
    uint32_t type;
    __int128 i;
    long double f;
};

static bool gen_is_float(uint32_t type)
{
    return type == GEN_T_FLOAT || type == GEN_T_DOUBLE || type == GEN_T_LDOUBLE;
}

// -1, 0 or 1 as the integer X of TYPE is below, equal to or above Y.
static int gen_order_values(uint32_t type, __int128 x, __int128 y)
{
    const bool flip = type == GEN_T_UINT128;
    const unsigned __int128 a = (unsigned __int128)x;
    const unsigned __int128 b = (unsigned __int128)y;
    return flip ? (a > b) - (a < b) : (x > y) - (x < y);
}

static __int128 gen_min(uint32_t type)
{
    return gen_types[type].is_signed ? (__int128)(~(unsigned __int128)0 << (gen_types[type].bits - 1u)) : 0;
}

static __int128 gen_max(uint32_t type)
{
    return (__int128)(~(unsigned __int128)0 >> (128u - gen_types[type].bits + (gen_types[type].is_signed ? 1u : 0u)));
}

static __int128 gen_wrap(__int128 value, uint32_t type)
{
    const uint32_t drop = 128u - gen_types[type].bits;
    const unsigned __int128 up = (unsigned __int128)value << drop;
    return gen_types[type].is_signed ? (__int128)up >> drop : (__int128)(up >> drop);
}

// VALUE as TYPE holds it.
static long double gen_round(long double value, uint32_t type)
{
    return type == GEN_T_FLOAT ? (long double)(float)value : type == GEN_T_DOUBLE ? (long double)(double)value : value;
}

// Converts VALUE's type and value, not its text. False where C leaves the result undefined.
static bool gen_convert(GenValue* value, uint32_t to)
{
    bool ok = true;
    const bool from_float = gen_is_float(value->type);
    if (gen_is_float(to))
    {
        // Straight from the integer to the type: by way of another it would be rounded twice.
        const bool is_unsigned = value->type == GEN_T_UINT128;
        const unsigned __int128 bits = (unsigned __int128)value->i;
        if (from_float)
        {
            value->f = gen_round(value->f, to);
        }
        else if (to == GEN_T_FLOAT)
        {
            value->f = (long double)(is_unsigned ? (float)bits : (float)value->i);
        }
        else if (to == GEN_T_DOUBLE)
        {
            value->f = (long double)(is_unsigned ? (double)bits : (double)value->i);
        }
        else
        {
            value->f = is_unsigned ? (long double)bits : (long double)value->i;
        }
        ok = isfinite(value->f);
    }
    else if (to == GEN_T_BOOL)
    {
        value->i = from_float ? value->f != 0.0L : value->i != 0;
    }
    else if (from_float)
    {
        const long double whole = truncl(value->f);
        const long double above = ldexpl(1.0L, (int)gen_types[to].bits - (gen_types[to].is_signed ? 1 : 0));
        ok = whole < above && whole >= (gen_types[to].is_signed ? -above : 0.0L);
        value->i = !ok ? 0 : gen_types[to].is_signed ? (__int128)whole : (__int128)(unsigned __int128)whole;
    }
    else
    {
        value->i = gen_wrap(value->i, to);
    }
    value->type = to;
    return ok;
}

static uint32_t gen_promote(uint32_t type)
{
    return !gen_is_float(type) && gen_types[type].bits < 32u ? (uint32_t)GEN_T_INT : type;
}

static uint32_t gen_common(uint32_t a, uint32_t b)
{
    const uint32_t x = gen_promote(a);
    const uint32_t y = gen_promote(b);
    uint32_t result = x;
    if (x == GEN_T_LDOUBLE || y == GEN_T_LDOUBLE)
    {
        result = GEN_T_LDOUBLE;
    }
    else if (x == GEN_T_DOUBLE || y == GEN_T_DOUBLE)
    {
        result = GEN_T_DOUBLE;
    }
    else if (x == GEN_T_FLOAT || y == GEN_T_FLOAT)
    {
        result = GEN_T_FLOAT;
    }
    else if (gen_types[x].bits == gen_types[y].bits)
    {
        result = gen_types[x].is_signed ? y : x;
    }
    else
    {
        result = gen_types[x].bits > gen_types[y].bits ? x : y;
    }
    return result;
}

typedef enum GenOp GenOp;
enum GenOp
{
    GEN_ADD,
    GEN_SUB,
    GEN_MUL,
    GEN_DIV,
    GEN_REM,
    GEN_AND,
    GEN_OR,
    GEN_XOR,
    GEN_SHL,
    GEN_SHR,
    GEN_LT,
    GEN_GT,
    GEN_LE,
    GEN_GE,
    GEN_EQ,
    GEN_NE,
    GEN_OP_COUNT,
};

static const char* const gen_op_text[] = { "+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>", "<", ">", "<=", ">=", "==", "!=" };

// A floating result that both a `float` and a `double` hold without a subnormal, so no rounding of a rounding matters.
static bool gen_real(GenValue* out, uint32_t type, long double value)
{
    out->type = type;
    out->f = gen_round(value, type);
    return isfinite(out->f) && (value == 0.0L || fabsl(out->f) > 1e-30L);
}

// X OP Y, one of the four, computed in `double` for the narrower types: of two numbers of a `float` that is their exact result, or one that
// rounds to the same `float`.
static long double gen_arithmetic(GenOp op, uint32_t type, long double x, long double y)
{
    const double a = (double)x;
    const double b = (double)y;
    const double narrow = op == GEN_ADD ? a + b : op == GEN_SUB ? a - b : op == GEN_MUL ? a * b : a / b;
    const long double wide = op == GEN_ADD ? x + y : op == GEN_SUB ? x - y : op == GEN_MUL ? x * y : x / y;
    return type == GEN_T_LDOUBLE ? wide : (long double)narrow;
}

// X OP Y by C's rules. False where the result is undefined or OP doesn't take these types.
static bool gen_apply(GenOp op, GenValue x, GenValue y, GenValue* out)
{
    const bool is_shift = op == GEN_SHL || op == GEN_SHR;
    const uint32_t type = is_shift ? gen_promote(x.type) : gen_common(x.type, y.type);
    const bool real = gen_is_float(x.type) || gen_is_float(y.type);
    bool ok = !(real && (is_shift || op == GEN_REM || op == GEN_AND || op == GEN_OR || op == GEN_XOR));
    ok = ok && gen_convert(&x, type) && gen_convert(&y, is_shift ? gen_promote(y.type) : type);
    __int128 i = 0;
    out->type = type;
    out->i = 0;
    out->f = 0.0;
    if (ok && op >= GEN_LT)
    {
        const int order = real ? (x.f > y.f) - (x.f < y.f) : gen_order_values(type, x.i, y.i);
        const bool holds[] = { order < 0, order > 0, order <= 0, order >= 0, order == 0, order != 0 };
        out->type = GEN_T_INT;
        out->i = holds[op - GEN_LT];
    }
    else if (ok && real)
    {
        ok = op != GEN_DIV || y.f != 0.0L;
        ok = ok && gen_real(out, type, gen_arithmetic(op, type, x.f, y.f));
    }
    else if (ok)
    {
        // Where 128 bits don't hold the result, only an unsigned type has one, by the low bits.
        const unsigned __int128 a = (unsigned __int128)x.i;
        const unsigned __int128 b = (unsigned __int128)y.i;
        const bool is_wide = type == GEN_T_UINT128;
        switch (op)
        {
            case GEN_ADD:
                ok = !__builtin_add_overflow(x.i, y.i, &i) || is_wide;
                i = (__int128)(a + b);
                break;
            case GEN_SUB:
                ok = !__builtin_sub_overflow(x.i, y.i, &i) || is_wide;
                i = (__int128)(a - b);
                break;
            case GEN_MUL:
                ok = !__builtin_mul_overflow(x.i, y.i, &i);
                i = ok ? i : (__int128)((unsigned __int128)x.i * (unsigned __int128)y.i);
                ok = ok || !gen_types[type].is_signed;
                break;
            case GEN_DIV:
            case GEN_REM:
                ok = y.i != 0 && !(gen_types[type].is_signed && x.i == gen_min(type) && y.i == -1);
                i = !ok ? 0 : is_wide ? (__int128)(op == GEN_DIV ? a / b : a % b) : op == GEN_DIV ? x.i / y.i : x.i % y.i;
                break;
            case GEN_AND:
                i = x.i & y.i;
                break;
            case GEN_OR:
                i = x.i | y.i;
                break;
            case GEN_XOR:
                i = x.i ^ y.i;
                break;
            case GEN_SHL:
                ok = y.i >= 0 && y.i < (__int128)gen_types[type].bits && (x.i >= 0 || is_wide);
                i = ok ? (__int128)(a << (uint32_t)y.i) : 0;
                ok = ok && (i >> (uint32_t)y.i == x.i || !gen_types[type].is_signed);
                break;
            case GEN_SHR:
                ok = y.i >= 0 && y.i < (__int128)gen_types[type].bits;
                i = !ok ? 0 : is_wide ? (__int128)(a >> (uint32_t)y.i) : x.i >> (uint32_t)y.i;
                break;
            default:
                ok = false;
                break;
        }
        ok = ok && (!gen_types[type].is_signed || (i >= gen_min(type) && i <= gen_max(type)));
        out->i = gen_wrap(i, type);
    }
    return ok;
}

// The text of a node, which stays until the program is written.
static const char* __attribute__((format(printf, 2, 3))) gen_string(Gen* g, const char* format, ...)
{
    char* const text = g->strings + g->strings_length;
    const size_t room = 4u * BUSTER_GEN_TEXT - g->strings_length;
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(text, room, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= room)
    {
        g->overflow = true;
        text[0] = '\0';
    }
    else
    {
        g->strings_length += (size_t)n + 1u;
    }
    return text;
}

// The next type: in the wide mode the wide ones are among the first, which are drawn no more often but shrink best.
static uint32_t gen_draw_type(Gen* g)
{
    static const uint8_t wide[] = { GEN_T_INT, GEN_T_INT128, GEN_T_UINT128, GEN_T_LONG, GEN_T_UNSIGNED, GEN_T_ULONG, GEN_T_CHAR, GEN_T_UCHAR, GEN_T_SHORT, GEN_T_USHORT, GEN_T_BOOL, GEN_T_LDOUBLE, GEN_T_FLOAT, GEN_T_DOUBLE };
    return g->wide ? wide[gen_pick(g, g->integral ? 11u : 14u)] : gen_pick(g, GEN_T_COUNT);
}

// The integer I of 128 bits, by its halves where a `long` constant can't have it.
static const char* gen_wide_text(Gen* g, uint32_t type, __int128 i)
{
    const uint64_t low = (uint64_t)i;
    const uint64_t high = (uint64_t)((unsigned __int128)i >> 64u);
    const char* const name = gen_types[type].name;
    const bool is_small = i >= 0 && i <= INT64_MAX;
    return is_small ? gen_string(g, "(%s)%lu", name, low) : gen_string(g, "(%s)((unsigned __int128)0x%lxul << 64 | 0x%lxul)", name, high, low);
}

static GenValue gen_constant_wide(Gen* g, uint32_t type)
{
    static const long double reals[] = { 1.0L, 0.0L, -1.0L, 0.5L, 2.25L, 100.0L, 0x1.0000000000000002p63L, 0x1.8p100L, 16777217.0L };
    static const char* const texts[] = { "1.0", "0.0", "(-1.0)", "0.5", "2.25", "100.0", "0x1.0000000000000002p63", "0x1.8p100", "16777217.0" };
    GenValue v = {
        .type = type,
    };
    if (gen_is_float(type))
    {
        const uint32_t choice = gen_pick(g, BUSTER_GEN_COUNT(reals));
        const char* const suffix = type == GEN_T_FLOAT ? "f" : type == GEN_T_LDOUBLE ? "L" : "";
        const char* const text = texts[choice];
        const size_t length = strlen(text) - (text[0] == '(' ? 1u : 0u);
        v.f = gen_round(reals[choice], type);
        v.text = gen_string(g, "%.*s%s%s", (int)length, text, suffix, text[0] == '(' ? ")" : "");
    }
    else
    {
        const uint32_t choice = gen_pick(g, 8u);
        const __int128 low = gen_min(type);
        const __int128 high = gen_max(type);
        __int128 value = choice == 0u ? 1 : choice == 1u ? 0 : choice == 2u ? -1 : choice == 3u ? high : low;
        if (choice == 5u)
        {
            value = 2 + (__int128)gen_pick(g, 60u);
        }
        else if (choice == 6u) // a power of two, one less or its negative
        {
            const unsigned __int128 power = (unsigned __int128)1 << gen_pick(g, gen_types[type].bits);
            const uint32_t form = gen_pick(g, 3u);
            value = (__int128)(form == 0u ? power : form == 1u ? power - 1u : 0u - power);
        }
        else if (choice == 7u)
        {
            for (uint32_t k = 0u; k < 4u; k += 1u)
            {
                value = (__int128)((unsigned __int128)value * UINT64_C(0x9e3779b97f4a7c15) + gen_pick(g, 200u) + 1u);
            }
        }
        v.i = type == GEN_T_BOOL ? value != 0 : gen_wrap(value, type);
        const bool is_wide = gen_types[type].bits > 64u;
        const char* const suffix = type == GEN_T_LONG ? "L" : type == GEN_T_ULONG ? "ul" : type == GEN_T_UNSIGNED || type == GEN_T_UBITS ? "u" : "";
        if (is_wide)
        {
            v.text = gen_wide_text(g, type, v.i);
        }
        else if (v.i < 0 && v.i == low && gen_types[type].bits >= 32u)
        {
            v.text = gen_string(g, "(-%ld%s - 1)", (long)high, suffix);
        }
        else
        {
            v.text = v.i < 0 ? gen_string(g, "(%ld%s)", (long)v.i, suffix) : gen_string(g, "%lu%s", (unsigned long)v.i, suffix);
        }
    }
    return v;
}

static GenValue gen_constant_narrow(Gen* g, uint32_t type)
{
    static const double reals[] = { 1.0, 0.0, -1.0, 0.5, 2.25, 100.0 };
    static const char* const texts[] = { "1.0", "0.0", "(-1.0)", "0.5", "2.25", "100.0" };
    static const char* const narrow[] = { "1.0f", "0.0f", "(-1.0f)", "0.5f", "2.25f", "100.0f" };
    GenValue v = {
        .type = type,
    };
    const uint32_t choice = gen_pick(g, 6u);
    if (gen_is_float(type))
    {
        v.f = reals[choice];
        v.text = type == GEN_T_FLOAT ? narrow[choice] : texts[choice];
    }
    else
    {
        const __int128 low = gen_min(type);
        const __int128 high = gen_max(type);
        const __int128 small = choice == 5u ? 2 + (__int128)gen_pick(g, 60u) : 0;
        const __int128 values[] = { 1, 0, low < 0 ? -1 : high, high, low, small < high ? small : high };
        v.i = values[choice];
        const char* const suffix = type == GEN_T_LONG ? "L" : type == GEN_T_ULONG ? "ul" : type == GEN_T_UNSIGNED || type == GEN_T_UBITS ? "u" : "";
        if (v.i < 0 && v.i == low && gen_types[type].bits >= 32u)
        {
            v.text = gen_string(g, "(-%ld%s - 1)", (long)high, suffix);
        }
        else if (v.i < 0)
        {
            v.text = gen_string(g, "(%ld%s)", (long)v.i, suffix);
        }
        else
        {
            v.text = gen_string(g, "%lu%s", (unsigned long)v.i, suffix);
        }
    }
    return v;
}

static GenValue gen_constant(Gen* g, uint32_t type)
{
    return g->wide ? gen_constant_wide(g, type) : gen_constant_narrow(g, type);
}

// A new variable of a drawn type, storage and value. Each is used once, so no two unsequenced accesses meet.
static GenValue gen_make_variable(Gen* g, uint32_t type, uint32_t storage, GenVar** out)
{
    static GenVar spare;
    if (storage == 5u)
    {
        type = type == GEN_T_INT ? GEN_T_BITS : type == GEN_T_UNSIGNED ? GEN_T_UBITS : type;
        storage = type == GEN_T_BITS || type == GEN_T_UBITS ? storage : 3u;
    }
    storage = storage == 7u && gen_types[type].bits > 64u ? 1u : storage; // an _Atomic object of 16 bytes needs libatomic
    GenValue v = gen_constant(g, type);
    GenVar* var = &spare;
    const uint32_t n = g->var_count;
    if (n < BUSTER_GEN_VARS)
    {
        var = &g->vars[n];
        g->var_count += 1u;
    }
    else
    {
        g->overflow = true;
    }
    const char* const c = gen_types[type].name;
    char name[24];
    snprintf(name, sizeof(name), "v%u_%u", g->id, n);
    snprintf(var->name, sizeof(var->name), "%s", name);
    var->local = storage == 0u || storage == 6u || storage == 10u;
    var->plain = storage != 5u && storage != 7u && storage != 10u && storage != 11u;
#define BUSTER_GEN_GLOBAL(...) gen_put(g, g->globals, &g->globals_length, __VA_ARGS__)
#define BUSTER_GEN_LOCAL(...) gen_put(g, g->locals, &g->locals_length, __VA_ARGS__)
    switch (storage)
    {
        case 0u:
            BUSTER_GEN_LOCAL("%s %s = %s; ", c, name, v.text);
            break;
        case 1u:
            BUSTER_GEN_GLOBAL("static %s %s = %s; ", c, name, v.text);
            break;
        case 2u:
            BUSTER_GEN_GLOBAL("static %s %s_ = %s; static %s *%s = &%s_; ", c, name, v.text, c, name, name);
            snprintf(var->name, sizeof(var->name), "(*%s)", name);
            break;
        case 3u:
            BUSTER_GEN_GLOBAL("static struct { char c; %s m; } %s = { 1, %s }; ", c, name, v.text);
            snprintf(var->name, sizeof(var->name), "%s.m", name);
            break;
        case 4u:
            BUSTER_GEN_GLOBAL("static %s %s[4] = { 0, 0, %s, 0 }; static int i%s = 2; ", c, name, v.text, name);
            snprintf(var->name, sizeof(var->name), "%s[i%s]", name, name);
            break;
        case 5u:
            BUSTER_GEN_GLOBAL("static struct { %s a : 5; %s m : 20; } %s = { 1, %s }; ", c, c, name, v.text);
            snprintf(var->name, sizeof(var->name), "%s.m", name);
            break;
        case 6u:
            BUSTER_GEN_LOCAL("volatile %s %s = %s; ", c, name, v.text);
            break;
        case 7u:
            BUSTER_GEN_GLOBAL("static _Atomic %s %s = %s; ", c, name, v.text);
            break;
        case 8u:
            BUSTER_GEN_GLOBAL("static _Thread_local %s %s = %s; ", c, name, v.text);
            break;
        case 9u:
            BUSTER_GEN_GLOBAL("static %s *%s = &(%s){ %s }; ", c, name, c, v.text);
            snprintf(var->name, sizeof(var->name), "(*%s)", name);
            break;
        case 10u:
            BUSTER_GEN_LOCAL("register %s %s = %s; ", c, name, v.text);
            break;
        default:
            BUSTER_GEN_GLOBAL("static struct __attribute__((packed)) { char c; %s m; } %s = { 1, %s }; ", c, name, v.text);
            snprintf(var->name, sizeof(var->name), "%s.m", name);
            break;
    }
#undef BUSTER_GEN_GLOBAL
#undef BUSTER_GEN_LOCAL
    var->type = (uint8_t)type;
    var->assigned = false;
    var->i = v.i;
    var->f = v.f;
    v.text = var->name;
    *out = var;
    return v;
}

static GenValue gen_variable(Gen* g, GenVar** out)
{
    const uint32_t type = gen_draw_type(g);
    const uint32_t storage = gen_pick(g, g->wide ? 12u : 7u);
    return gen_make_variable(g, type, storage, out);
}

static void gen_store(const Gen* g, GenVar* var, const GenValue* value)
{
    var->assigned = true;
    if (g->live)
    {
        var->i = value->i;
        var->f = value->f;
    }
}

static GenValue gen_leaf(Gen* g)
{
    GenVar* var = NULL;
    GenValue v;
    if (gen_pick(g, 3u) == 1u || g->constant)
    {
        const uint32_t type = gen_draw_type(g);
        v = gen_constant(g, type);
        v.text = gen_types[type].bits < 32u ? gen_string(g, "(%s)%s", gen_types[type].name, v.text) : v.text;
    }
    else
    {
        v = gen_variable(g, &var);
    }
    return v;
}

// A OP B, or the first operator after OP that is defined for them; a comma when none is.
static GenValue gen_combine(Gen* g, GenOp op, const GenValue* a, const GenValue* b)
{
    const GenOp tries[] = { op, GEN_SUB, GEN_AND, GEN_LT };
    GenValue v = *b;
    v.text = NULL;
    for (uint32_t i = 0u; i < BUSTER_GEN_COUNT(tries) && v.text == NULL; i += 1u)
    {
        GenValue result;
        if (gen_apply(tries[i], *a, *b, &result))
        {
            v = result;
            v.text = gen_string(g, "(%s %s %s)", a->text, gen_op_text[tries[i]], b->text);
        }
    }
    v.text = v.text != NULL ? v.text : g->constant ? b->text : gen_string(g, "(%s, %s)", a->text, b->text);
    return v;
}

static GenValue gen_expr(Gen* g, uint32_t depth);

static GenValue gen_assign(Gen* g, uint32_t depth)
{
    static const uint8_t ops[] = { GEN_OP_COUNT, GEN_ADD, GEN_SUB, GEN_MUL, GEN_DIV, GEN_REM, GEN_AND, GEN_OR, GEN_XOR, GEN_SHL, GEN_SHR };
    const uint32_t op = ops[gen_pick(g, BUSTER_GEN_COUNT(ops))];
    GenVar* var = NULL;
    const GenValue left = gen_variable(g, &var);
    const GenValue right = gen_expr(g, depth);
    GenValue v = right;
    const char* text = "=";
    bool ok = true;
    if (op != GEN_OP_COUNT)
    {
        ok = gen_apply((GenOp)op, left, right, &v);
        text = gen_op_text[op];
    }
    ok = ok && gen_convert(&v, left.type);
    if (ok)
    {
        v.text = gen_string(g, "(%s %s%s %s)", left.text, op != GEN_OP_COUNT ? text : "", "=", right.text);
        gen_store(g, var, &v);
    }
    else
    {
        v = right;
        v.text = gen_string(g, "(%s, %s)", left.text, right.text);
    }
    return v;
}

static GenValue gen_step(Gen* g)
{
    const uint32_t form = gen_pick(g, 4u);
    GenVar* var = NULL;
    const GenValue old = gen_variable(g, &var);
    const GenValue one = {
        .type = GEN_T_INT,
        .i = 1,
    };
    GenValue v = old;
    if (gen_apply((form & 1u) != 0u ? GEN_SUB : GEN_ADD, old, one, &v) && gen_convert(&v, old.type))
    {
        const char* const op = (form & 1u) != 0u ? "--" : "++";
        gen_store(g, var, &v);
        v = (form & 2u) != 0u ? old : v;
        v.text = (form & 2u) != 0u ? gen_string(g, "(%s%s)", old.text, op) : gen_string(g, "(%s%s)", op, old.text);
    }
    else
    {
        v = old;
    }
    return v;
}

static GenValue gen_unary(Gen* g, uint32_t depth)
{
    const uint32_t op = gen_pick(g, 3u);
    const GenValue a = gen_expr(g, depth);
    GenValue v = a;
    bool ok = gen_convert(&v, gen_promote(a.type));
    if (op == 0u)
    {
        v.f = -v.f;
        v.i = (__int128)(0u - (unsigned __int128)v.i);
        ok = ok && (gen_is_float(v.type) || !gen_types[v.type].is_signed || (v.i <= gen_max(v.type) && a.i != gen_min(v.type)));
        v.i = gen_is_float(v.type) ? 0 : gen_wrap(v.i, v.type);
    }
    else if (op == 1u)
    {
        ok = ok && !gen_is_float(v.type);
        v.i = ok ? gen_wrap(~v.i, v.type) : 0;
    }
    else
    {
        v.i = gen_is_float(v.type) ? v.f == 0.0L : v.i == 0;
        v.type = GEN_T_INT;
    }
    if (ok)
    {
        v.text = gen_string(g, "(%c%s)", "-~!"[op], a.text);
    }
    return ok ? v : a;
}

// && and ||, whose right side is evaluated only where the left one doesn't decide.
static GenValue gen_logical(Gen* g, uint32_t depth)
{
    const bool is_or = gen_pick(g, 2u) == 1u;
    const bool live = g->live;
    const GenValue a = gen_expr(g, depth);
    const bool x = gen_is_float(a.type) ? a.f != 0.0L : a.i != 0;
    g->live = live && x != is_or;
    const GenValue b = gen_expr(g, depth);
    const bool y = gen_is_float(b.type) ? b.f != 0.0L : b.i != 0;
    g->live = live;
    return (GenValue){
        .text = gen_string(g, "(%s %s %s)", a.text, is_or ? "||" : "&&", b.text),
        .type = GEN_T_INT,
        .i = is_or ? x || y : x && y,
    };
}

static GenValue gen_conditional(Gen* g, uint32_t depth)
{
    const bool live = g->live;
    const GenValue c = gen_expr(g, depth);
    const bool taken = gen_is_float(c.type) ? c.f != 0.0L : c.i != 0;
    g->live = live && taken;
    const GenValue a = gen_expr(g, depth);
    g->live = live && !taken;
    const GenValue b = gen_expr(g, depth);
    g->live = live;
    GenValue v = taken ? a : b;
    (void)gen_convert(&v, gen_common(a.type, b.type)); // to a wider or equal type: always defined
    v.text = gen_string(g, "(%s ? %s : %s)", c.text, a.text, b.text);
    return v;
}

// Up to twelve operands that wait for the one drawn first: (a + (b + (c + e))).
static GenValue gen_pending(Gen* g, uint32_t depth)
{
    GenValue v = gen_expr(g, depth);
    for (uint32_t count = 1u + gen_pick(g, 12u); count > 0u; count -= 1u)
    {
        const uint32_t begin = g->tape->at;
        const GenOp op = (GenOp)gen_pick(g, GEN_SHL);
        const GenValue left = gen_leaf(g);
        v = gen_combine(g, op, &left, &v);
        gen_span(g, begin);
    }
    return v;
}

static GenValue gen_cast(Gen* g, uint32_t depth, bool call)
{
    const uint32_t type = gen_draw_type(g);
    const GenValue a = gen_expr(g, depth);
    GenValue v = a;
    if (gen_convert(&v, type))
    {
        v.text = call ? gen_string(g, "id%u(%s)", type, a.text) : gen_string(g, "(%s)%s", gen_types[type].name, a.text);
    }
    else
    {
        v = a;
    }
    return v;
}

// A builtin function on the bits of A as an unsigned type of 32 or 64 bits, or as a signed one for ffs.
static GenValue gen_builtin_bits(Gen* g, uint32_t depth)
{
    static const char* const names[] = { "bswap", "popcount", "clz", "ctz", "parity", "ffs" };
    const uint32_t which = gen_pick(g, BUSTER_GEN_COUNT(names));
    const bool is_long = gen_pick(g, 2u) == 1u;
    const uint32_t type = is_long ? GEN_T_ULONG : GEN_T_UNSIGNED;
    const GenValue a = gen_expr(g, depth);
    GenValue v = a;
    const bool ok = gen_convert(&v, which == 5u ? is_long ? (uint32_t)GEN_T_LONG : (uint32_t)GEN_T_INT : type) && (v.i != 0 || (which != 2u && which != 3u));
    if (ok)
    {
        const uint64_t bits = is_long ? (uint64_t)v.i : (uint32_t)v.i;
        const int results[] = { 0, __builtin_popcountl(bits), bits == 0u ? 0 : __builtin_clzl(bits) - (is_long ? 0 : 32), bits == 0u ? 0 : __builtin_ctzl(bits), __builtin_parityl(bits), __builtin_ffsl((long)bits) };
        const char* const size = which == 0u ? is_long ? "64" : "32" : is_long ? "l" : "";
        v.i = which != 0u ? results[which] : is_long ? (__int128)__builtin_bswap64(bits) : (__int128)__builtin_bswap32((uint32_t)bits);
        v.type = which != 0u ? (uint32_t)GEN_T_INT : type;
        v.text = gen_string(g, "__builtin_%s%s(%s)", names[which], size, a.text);
    }
    return ok ? v : a;
}

// __builtin_add_overflow and its like into a new object of an integer type.
static GenValue gen_overflow(Gen* g, uint32_t depth)
{
    static const char* const names[] = { "add", "sub", "mul" };
    const uint32_t which = gen_pick(g, 3u);
    GenVar* var = NULL;
    const GenValue to = gen_variable(g, &var);
    const GenValue a = gen_expr(g, depth);
    const GenValue b = gen_expr(g, depth);
    GenValue v = a;
    __int128 exact = 0;
    // The operands' result must be one that the generator can hold.
    bool ok = !gen_is_float(a.type) && !gen_is_float(b.type) && a.type != GEN_T_UINT128 && b.type != GEN_T_UINT128 && a.type != GEN_T_BOOL && b.type != GEN_T_BOOL;
    ok = ok && var->plain && !gen_is_float(to.type) && to.type != GEN_T_BOOL;
    ok = ok && !(which == 0u ? __builtin_add_overflow(a.i, b.i, &exact) : which == 1u ? __builtin_sub_overflow(a.i, b.i, &exact) : __builtin_mul_overflow(a.i, b.i, &exact));
    if (ok)
    {
        GenValue stored = {
            .type = to.type,
            .i = gen_wrap(exact, to.type),
        };
        gen_store(g, var, &stored);
        v.type = GEN_T_BOOL;
        v.i = to.type == GEN_T_UINT128 ? exact < 0 : stored.i != exact;
        v.text = gen_string(g, "__builtin_%s_overflow(%s, %s, &%s)", names[which], a.text, b.text, to.text);
    }
    else
    {
        v.text = gen_string(g, "(%s, %s)", b.text, a.text);
    }
    return v;
}

// A by way of an object: a statement expression's, a compound literal's member or element.
static GenValue gen_through(Gen* g, uint32_t depth)
{
    const uint32_t form = gen_pick(g, 3u);
    const uint32_t type = gen_draw_type(g);
    const GenValue a = gen_expr(g, depth);
    const char* const c = gen_types[type].name;
    GenValue v = a;
    const bool ok = gen_convert(&v, type);
    if (ok && form == 0u)
    {
        v.text = gen_string(g, "({ %s t%u = %s; t%u; })", c, g->temporaries, a.text, g->temporaries);
        g->temporaries += 1u;
    }
    else if (ok && form == 1u)
    {
        v.text = gen_string(g, "((struct { char c; %s m; }){ 1, %s }).m", c, a.text);
    }
    else if (ok)
    {
        v.text = gen_string(g, "((%s[3]){ [1] = %s })[1]", c, a.text);
    }
    return ok ? v : a;
}

// What the type of an expression that isn't evaluated says: its number by _Generic, or its size.
static GenValue gen_type_of(Gen* g, uint32_t depth)
{
    const bool is_size = gen_pick(g, 2u) == 1u;
    const bool live = g->live;
    g->live = false;
    const GenValue a = gen_expr(g, depth);
    g->live = live;
    const bool bits = a.type == GEN_T_BITS || a.type == GEN_T_UBITS; // compilers differ on a bit-field's own type
    GenValue v = {
        .type = is_size ? GEN_T_ULONG : GEN_T_INT,
        .i = is_size ? (__int128)((gen_types[a.type].bits + 7u) / 8u) : (__int128)a.type,
    };
    if (bits)
    {
        v = gen_constant(g, GEN_T_INT);
    }
    else if (is_size)
    {
        v.text = gen_string(g, "sizeof(%s)", a.text);
    }
    else
    {
        v.text = gen_string(g, "_Generic(%s, int: %d, long: %d, unsigned: %d, unsigned long: %d, signed char: %d, unsigned char: %d, short: %d, unsigned short: %d, _Bool: %d, float: %d, double: %d, __int128: %d, unsigned __int128: %d, long double: %d)",
                            a.text, GEN_T_INT, GEN_T_LONG, GEN_T_UNSIGNED, GEN_T_ULONG, GEN_T_CHAR, GEN_T_UCHAR, GEN_T_SHORT, GEN_T_USHORT, GEN_T_BOOL, GEN_T_FLOAT, GEN_T_DOUBLE, GEN_T_INT128, GEN_T_UINT128, GEN_T_LDOUBLE);
    }
    return v;
}

// A rotation as C programs write it, by a constant: (x << n | x >> (bits - n)).
static GenValue gen_rotate(Gen* g)
{
    GenVar* var = NULL;
    const GenValue x = gen_variable(g, &var);
    GenValue v = x;
    const uint32_t bits = gen_types[x.type].bits;
    if (x.type == GEN_T_UNSIGNED || x.type == GEN_T_ULONG || x.type == GEN_T_UINT128)
    {
        const uint32_t n = 1u + gen_pick(g, bits - 1u);
        const unsigned __int128 a = (unsigned __int128)x.i;
        v.i = gen_wrap((__int128)(a << n | a >> (bits - n)), x.type);
        v.text = gen_string(g, "(%s << %u | %s >> %u)", x.text, n, x.text, bits - n);
    }
    return v;
}

// A switch on an integer: which of its labels, near the value, is taken.
static GenValue gen_switch(Gen* g, uint32_t depth)
{
    const uint32_t labels = 1u + gen_pick(g, 6u);
    const uint32_t place = gen_pick(g, 8u); // of the value among the labels
    const uint32_t step = 1u + gen_pick(g, 3u);
    const GenValue a = gen_expr(g, depth);
    GenValue v = a;
    const bool ok = !gen_is_float(a.type) && gen_convert(&v, gen_promote(a.type));
    if (ok)
    {
        const uint32_t type = v.type;
        const uint32_t name = g->temporaries;
        const __int128 value = v.i;
        g->temporaries += 1u;
        const char* text = gen_string(g, "({ int t%u = 90; switch (%s) {", name, a.text);
        v.type = GEN_T_INT;
        v.i = 90;
        for (uint32_t k = 0u; k < labels; k += 1u)
        {
            // Labels that wrap around in the type are still different: they are fewer than its values.
            const __int128 label = gen_wrap((__int128)((unsigned __int128)value + (unsigned __int128)(((__int128)k - (__int128)place) * (__int128)step)), type);
            const char* const constant = gen_types[type].bits > 64u ? gen_wide_text(g, type, label) : gen_string(g, "(%s)0x%lxul", gen_types[type].name, (unsigned long)label);
            text = gen_string(g, "%s case %s: t%u = %u; break;", text, constant, name, k);
            v.i = k == place ? (__int128)k : v.i;
        }
        v.text = gen_string(g, "%s } t%u; })", text, name);
    }
    return ok ? v : a;
}

// The real or the imaginary part of a sum, difference or product of two complex numbers.
static GenValue gen_complex(Gen* g, uint32_t depth)
{
    static const uint8_t types[] = { GEN_T_DOUBLE, GEN_T_FLOAT, GEN_T_LDOUBLE };
    const uint32_t type = types[gen_pick(g, 3u)];
    const GenOp op = (GenOp)gen_pick(g, 3u); // GEN_ADD, GEN_SUB, GEN_MUL
    const bool imaginary = gen_pick(g, 2u) == 1u;
    GenValue parts[4];
    bool ok = true;
    const char* const c = gen_types[type].name;
    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        const GenValue a = k == 0u ? gen_expr(g, depth) : gen_leaf(g);
        parts[k] = a;
        ok = gen_convert(&parts[k], type) && ok;
        parts[k].text = a.text;
    }
    GenValue v = parts[0];
    if (ok && op != GEN_MUL)
    {
        ok = gen_real(&v, type, gen_arithmetic(op, type, parts[imaginary ? 1u : 0u].f, parts[imaginary ? 3u : 2u].f));
    }
    else if (ok)
    {
        // (a + bi)(c + di) is (ac - bd) + (ad + bc)i, each product rounded.
        GenValue x = v;
        GenValue y = v;
        GenValue others[2];
        ok = gen_real(&x, type, gen_arithmetic(GEN_MUL, type, parts[0].f, parts[imaginary ? 3u : 2u].f));
        ok = gen_real(&y, type, gen_arithmetic(GEN_MUL, type, parts[1].f, parts[imaginary ? 2u : 3u].f)) && ok;
        ok = gen_real(&others[0], type, gen_arithmetic(GEN_MUL, type, parts[0].f, parts[imaginary ? 2u : 3u].f)) && ok;
        ok = gen_real(&others[1], type, gen_arithmetic(GEN_MUL, type, parts[1].f, parts[imaginary ? 3u : 2u].f)) && ok;
        ok = ok && gen_real(&v, type, gen_arithmetic(imaginary ? GEN_ADD : GEN_SUB, type, x.f, y.f));
    }
    if (ok)
    {
        v.text = gen_string(g, "%s (__builtin_complex((%s)%s, (%s)%s) %s __builtin_complex((%s)%s, (%s)%s))", imaginary ? "__imag__" : "__real__", c, parts[0].text, c, parts[1].text, gen_op_text[op], c, parts[2].text, c, parts[3].text);
        v.text = gen_string(g, "(%s)", v.text);
    }
    else
    {
        v = gen_constant(g, type);
        v.text = gen_string(g, "(%s, %s, %s, %s, %s)", parts[0].text, parts[1].text, parts[2].text, parts[3].text, v.text);
    }
    return v;
}

// The forms that only the wide mode has.
static GenValue gen_expr_wide(Gen* g, uint32_t form, uint32_t depth)
{
    GenValue v;
    switch (form)
    {
        case 0u:
            v = gen_builtin_bits(g, depth);
            break;
        case 1u:
            v = gen_overflow(g, depth);
            break;
        case 2u:
        case 3u:
            v = gen_through(g, depth);
            break;
        case 4u:
            v = gen_type_of(g, depth);
            break;
        case 5u:
            v = gen_rotate(g);
            break;
        case 6u:
            v = gen_switch(g, depth);
            break;
        default:
            v = gen_complex(g, depth);
            break;
    }
    return v;
}

// An expression of at most DEPTH levels (5), which bounds the recursion. A constant expression has the forms before the calls, `&&` and `||`,
// `?:` and pending operands.
static GenValue gen_expr(Gen* g, uint32_t depth)
{
    static const uint8_t constants[] = { 0u, 1u, 1u, 1u, 1u, 1u, 1u, 8u, 8u, 10u, 10u, 13u, 14u, 19u };
    const uint32_t begin = g->tape->at;
    const uint32_t form = depth == 0u ? 0u : g->constant ? constants[gen_pick(g, BUSTER_GEN_COUNT(constants))] : gen_pick(g, g->wide ? 28u : 20u);
    GenValue v;
    if (form == 0u)
    {
        v = gen_leaf(g);
    }
    else if (form <= 7u)
    {
        const GenOp op = (GenOp)gen_pick(g, GEN_OP_COUNT);
        const GenValue a = gen_expr(g, depth - 1u);
        const GenValue b = gen_expr(g, depth - 1u);
        v = gen_combine(g, op, &a, &b);
    }
    else if (form <= 9u)
    {
        v = gen_unary(g, depth - 1u);
    }
    else if (form <= 11u)
    {
        v = gen_cast(g, depth - 1u, false);
    }
    else if (form == 12u)
    {
        v = gen_cast(g, depth - 1u, true);
    }
    else if (form == 13u)
    {
        v = gen_logical(g, depth - 1u);
    }
    else if (form == 14u)
    {
        v = gen_conditional(g, depth - 1u);
    }
    else if (form <= 16u)
    {
        v = gen_assign(g, depth - 1u);
    }
    else if (form == 17u)
    {
        v = gen_step(g);
    }
    else if (form == 18u)
    {
        const GenValue a = gen_expr(g, depth - 1u);
        v = gen_expr(g, depth - 1u);
        v.text = gen_string(g, "(%s, %s)", a.text, v.text);
    }
    else if (form == 19u)
    {
        v = gen_pending(g, depth - 1u);
    }
    else
    {
        v = gen_expr_wide(g, form - 20u, depth - 1u);
    }
    gen_span(g, begin);
    return v;
}

// Writes one value as eight bytes, a `long` or a `double`, or as sixteen, an `__int128` or a `long double` and zeros, and expects them.
static void gen_observe(Gen* g, const char* text, uint32_t type, __int128 i, long double f)
{
    const bool is_wide = gen_types[type].bits > 64u;
    const bool is_float = gen_is_float(type);
    const uint32_t count = is_wide ? 2u : 1u;
    const uint32_t size = !is_wide ? 8u : is_float ? 10u : 16u;
    const char* const wide = is_wide ? is_float ? "long double" : "__int128" : is_float ? "double" : "long";
    uint64_t bits[2] = { 0u, 0u };
    const double narrow = (double)f;
    BUSTER_GEN_PUT(g, "{ %s t = %s; ", wide, text);
    if (is_wide && is_float)
    {
        BUSTER_GEN_PUT(g, "memset(out + %u, 0, 16); ", g->expect_count * 8u);
    }
    BUSTER_GEN_PUT(g, "memcpy(out + %u, &t, %u); } ", g->expect_count * 8u, size);
    memcpy(bits, is_wide ? is_float ? (const void*)&f : (const void*)&i : is_float ? (const void*)&narrow : (const void*)&i, size);
    if (g->expect_count + count <= BUSTER_GEN_SLOTS)
    {
        memcpy(g->expect + g->expect_count, bits, count * sizeof(bits[0]));
        g->expect_count += count;
    }
}

// An expression that the compiler must evaluate: a static object's initializer or an enumeration constant.
static void gen_constant_expression(Gen* g)
{
    const bool is_enum = gen_pick(g, 2u) == 1u;
    g->constant = true;
    g->integral = is_enum;
    const uint32_t drawn = gen_draw_type(g);
    const uint32_t type = is_enum ? (uint32_t)GEN_T_INT : drawn;
    const GenValue e = gen_expr(g, 1u + gen_pick(g, 5u));
    GenValue r = e;
    const bool ok = gen_convert(&r, type);
    const char* const c = gen_types[ok ? type : e.type].name;
    if (!ok)
    {
        r = e;
    }
    if (is_enum)
    {
        BUSTER_GEN_PUT(g, "enum { r%u = (int)%s }; unsigned long f%u(unsigned char *out) { int r = r%u; ", g->id, e.text, g->id, g->id);
    }
    else
    {
        BUSTER_GEN_PUT(g, "static %s r%u = %s; unsigned long f%u(unsigned char *out) { %s r = r%u; ", c, g->id, e.text, g->id, c, g->id);
    }
    gen_observe(g, "r", r.type, r.i, r.f);
    BUSTER_GEN_PUT(g, "return %u; }", g->expect_count * 8u);
}

static void gen_in_place(Gen* g, uint32_t context, uint32_t type, GenValue e)
{
    GenValue r = e;
    if (context == 4u)
    {
        type = GEN_T_INT;
        r.i = gen_is_float(e.type) ? e.f != 0.0L : e.i != 0;
        r.type = GEN_T_INT;
    }
    else if (!gen_convert(&r, type))
    {
        type = gen_promote(e.type);
        r = e;
        (void)gen_convert(&r, type);
    }
    const char* const c = gen_types[type].name;
    BUSTER_GEN_PUT(g, "%s", g->globals);
    if (context == 2u)
    {
        BUSTER_GEN_PUT(g, "static %s g%u(void) { %sreturn %s; } unsigned long f%u(unsigned char *out) { %s r = g%u(); ", c, g->id, g->locals, e.text, g->id, c, g->id);
    }
    else
    {
        BUSTER_GEN_PUT(g, "unsigned long f%u(unsigned char *out) { %s", g->id, g->locals);
        switch (context)
        {
            case 0u:
                BUSTER_GEN_PUT(g, "%s r = %s; ", c, e.text);
                break;
            case 1u:
                BUSTER_GEN_PUT(g, "%s r; r = %s; ", c, e.text);
                break;
            case 3u:
                BUSTER_GEN_PUT(g, "%s r = id%u(%s); ", c, type, e.text);
                break;
            case 4u:
                BUSTER_GEN_PUT(g, "int r = 0; if (%s) r = 1; ", e.text);
                break;
            default:
                BUSTER_GEN_PUT(g, "%s a[2]; a[1] = %s; %s r = a[1]; ", c, e.text, c);
                break;
        }
    }
    gen_observe(g, "r", type, r.i, r.f);
    for (uint32_t i = 0u; i < g->var_count; i += 1u)
    {
        const GenVar* const var = &g->vars[i];
        if (var->assigned && !(var->local && context == 2u))
        {
            gen_observe(g, var->name, var->type, var->i, var->f);
        }
    }
    BUSTER_GEN_PUT(g, "return %u; }", g->expect_count * 8u);
}

static void gen_expression(Gen* g)
{
    static const uint8_t results[] = { GEN_T_LONG, GEN_T_INT, GEN_T_ULONG, GEN_T_DOUBLE, GEN_T_FLOAT, GEN_T_UNSIGNED, GEN_T_SHORT, GEN_T_BOOL, GEN_T_UCHAR, GEN_T_INT128, GEN_T_UINT128, GEN_T_LDOUBLE };
    const uint32_t context = gen_pick(g, 6u); // initializer, assignment, return, argument, condition, element
    const uint32_t type = results[gen_pick(g, g->wide ? BUSTER_GEN_COUNT(results) : BUSTER_GEN_COUNT(results) - 3u)];
    g->live = true;
    const GenValue e = gen_expr(g, 1u + gen_pick(g, 5u));
    gen_in_place(g, context, type, e);
}

static void gen_abi_expression(Gen* g)
{
    const GenType type = gen_abi_types[gen_pick(g, GEN_ABI_TYPES)].type;
    const uint32_t storage = gen_abi_forms[gen_pick(g, GEN_ABI_FORMS)].storage;
    const uint32_t context = gen_abi_places[gen_pick(g, GEN_ABI_PLACES)].context;
    GenVar* var;
    const GenValue e = gen_make_variable(g, type, storage, &var);
    gen_in_place(g, context, type, e);
}

static void gen_scope_expression(Gen* g)
{
    for (uint32_t i = 0; i < GEN_SCOPE_DRAWS; i += 1)
    {
        (void)gen_pick(g, gen_scope_limits[i]);
    }
    GenScopeCase row;
    if (gen_scope_case(&row, g->tape->draws))
    {
        gen_put(g, g->locals, &g->locals_length, "%s", row.text);
        const GenValue e = {
            .text = "trace",
            .type = GEN_T_ULONG,
            .i = row.expected,
        };
        gen_in_place(g, gen_abi_places[g->tape->draws[GEN_SCOPE_PLACE]].context, e.type, e);
    }
    else
    {
        g->overflow = true;
    }
}

static void gen_pp_expression(Gen* g)
{
    for (uint32_t i = 0; i < GEN_PP_DRAWS; i += 1)
    {
        (void)gen_pick(g, gen_pp_limits[i]);
    }
    GenPpCase row;
    if (gen_pp_case(&row, g->tape->draws))
    {
        gen_put(g, g->locals, &g->locals_length, "%s", row.text);
        const GenValue e = {
            .text = "trace",
            .type = GEN_T_ULONG,
            .i = row.expected,
        };
        gen_in_place(g, gen_abi_places[g->tape->draws[GEN_PP_PLACE]].context, e.type, e);
    }
    else
    {
        g->overflow = true;
    }
}

static void gen_batch_expression(Gen* g)
{
    for (uint32_t i = 0; i < GEN_BATCH_DRAWS; i += 1)
    {
        (void)gen_pick(g, gen_batch_limits[i]);
    }
    GenBatchCase row;
    if (gen_batch_case(&row, g->tape->draws))
    {
        gen_put(g, g->locals, &g->locals_length, "%s", row.text);
        const GenValue e = {
            .text = "trace",
            .type = GEN_T_ULONG,
            .i = row.expected,
        };
        gen_in_place(g, gen_abi_places[g->tape->draws[GEN_BATCH_PLACE]].context, e.type, e);
    }
    else
    {
        g->overflow = true;
    }
}

static void gen_num_expression(Gen* g)
{
    for (uint32_t i = 0; i < GEN_NUM_DRAWS; i += 1)
    {
        (void)gen_pick(g, gen_num_limits[i]);
    }
    GenNumCase row;
    if (gen_num_case(&row, g->tape->draws))
    {
        gen_put(g, g->locals, &g->locals_length, "%s", row.text);
        const GenValue e = {
            .text = "trace",
            .type = GEN_T_ULONG,
            .i = row.expected,
        };
        gen_in_place(g, gen_abi_places[g->tape->draws[GEN_NUM_PLACE]].context, e.type, e);
    }
    else
    {
        g->overflow = true;
    }
}

static void gen_limit_expression(Gen* g)
{
    for (uint32_t i = 0; i < GEN_LIMIT_DRAWS; i += 1)
    {
        (void)gen_pick(g, gen_limit_limits[i]);
    }
    GenLimitCase* const row = malloc(sizeof(GenLimitCase));
    if (row != NULL && gen_limit_case(row, g->tape->draws))
    {
        gen_put(g, g->locals, &g->locals_length, "%s", row->body);
        const GenValue e = {
            .text = "trace",
            .type = GEN_T_ULONG,
            .i = row->expected,
        };
        gen_in_place(g, gen_abi_places[g->tape->draws[GEN_LIMIT_PLACE]].context, e.type, e);
    }
    else
    {
        g->overflow = true;
    }
    free(row);
}

// ---------------------------------------------------------------------------
// 5. Programs
// ---------------------------------------------------------------------------

#define BUSTER_GEN_IDENTITY(id, expr, spelling, ...) " static " spelling " id" #expr "(" spelling " x) { return x; }"
static const char gen_prelude[] =
    "typedef __SIZE_TYPE__ size_t; void *memcpy(void *, const void *, size_t); void *memset(void *, int, size_t); extern int gi, ga[4]; extern char gc; extern double gd;"
    BUSTER_GEN_ABI_TYPES(BUSTER_GEN_IDENTITY) "\n";
#undef BUSTER_GEN_IDENTITY

static Gen* gen_new(void)
{
    Gen* const g = calloc(1u, sizeof(Gen));
    if (g != NULL)
    {
        g->text = malloc(BUSTER_GEN_TEXT);
        g->globals = malloc(BUSTER_GEN_TEXT);
        g->locals = malloc(BUSTER_GEN_TEXT);
        g->strings = malloc(4u * BUSTER_GEN_TEXT);
    }
    if (g == NULL || g->text == NULL || g->globals == NULL || g->locals == NULL || g->strings == NULL)
    {
        fprintf(stderr, "wf_gen: out of memory\n");
        exit(2);
    }
    return g;
}

static void gen_delete(Gen* g)
{
    free(g->text);
    free(g->globals);
    free(g->locals);
    free(g->strings);
    free(g);
}

// TAPE's program as the case ID, in g->text. TAPE becomes the choices that the program took, without the zeros at the end.
static bool gen_program(Gen* g, GenMode mode, GenTape* tape, uint32_t id)
{
    g->tape = tape;
    g->id = id;
    g->overflow = false;
    g->wide = mode == GEN_WIDE || mode == GEN_ABI_V1;
    g->constant = false;
    g->integral = false;
    g->temporaries = 0u;
    g->live = true;
    g->span_count = 0u;
    g->length = 0u;
    g->globals_length = 0u;
    g->locals_length = 0u;
    g->strings_length = 0u;
    g->var_count = 0u;
    g->expect_count = 0u;
    g->text[0] = '\0';
    g->globals[0] = '\0';
    g->locals[0] = '\0';
    tape->at = 0u;
    if (mode == GEN_INIT)
    {
        gen_init(g);
    }
    else if (mode == GEN_ABI_V1)
    {
        gen_abi_expression(g);
    }
    else if (mode == GEN_SCOPE_V1)
    {
        gen_scope_expression(g);
    }
    else if (mode == GEN_PP_V1)
    {
        gen_pp_expression(g);
    }
    else if (mode == GEN_BATCH_V1)
    {
        gen_batch_expression(g);
    }
    else if (mode == GEN_NUM_V1)
    {
        gen_num_expression(g);
    }
    else if (mode == GEN_LIMIT_V1)
    {
        gen_limit_expression(g);
    }
    else if (mode == GEN_WIDE && gen_pick(g, 5u) == 4u)
    {
        gen_constant_expression(g);
    }
    else
    {
        gen_expression(g);
    }
    tape->random = 0u;
    tape->count = tape->at;
    while (tape->count > 0u && tape->draws[tape->count - 1u] == 0u)
    {
        tape->count -= 1u;
    }
    return !g->overflow;
}

// ---------------------------------------------------------------------------
// 6. The judge
// ---------------------------------------------------------------------------

typedef enum GenResult GenResult;
enum GenResult
{
    GEN_RIGHT,
    GEN_WRONG,
    GEN_CRASH,
    GEN_REFUSED,
    GEN_BESIDE,   // it fails in its unit, and is right alone
    GEN_INVALID,  // left out: clang or gcc refuses it, or it is too large
    GEN_DISAGREE, // left out: clang and gcc differ
    GEN_MODEL,    // clang and gcc agree against the generator: a fault of this program
    GEN_RESULTS,
};

static const char* const gen_result_names[] = { "right", "wrong", "crash", "refused", "beside", "invalid", "disagree", "model" };

typedef struct GenVerdict GenVerdict;
struct GenVerdict
{
    GenResult result;
    int unit_status; // of its unit's last case, or of the case alone: the program ended with this, and no case's result tells it
    bool ref_crash;  // clang or gcc crashed or failed without a located error on this case
    uint8_t batch_fail_kind;
    char reason[BUSTER_GEN_REASON];
    char group_reason[512];
};

static bool gen_failed(GenResult result)
{
    return result == GEN_WRONG || result == GEN_CRASH || result == GEN_REFUSED;
}

// Every shared case is defined. An oracle split or a refused input leaves a hole.
static bool gen_needs_answer(GenMode mode, GenResult result)
{
    return gen_shared_mode(mode) && (result == GEN_INVALID || result == GEN_DISAGREE);
}

// What one executable printed: for each case the offset of its bytes, and their count, or -1 for a crash, -2 for no answer.
typedef struct GenAnswers GenAnswers;
struct GenAnswers
{
    char* data;
    size_t offset[BUSTER_GEN_UNIT];
    int32_t size[BUSTER_GEN_UNIT];
    int status; // how the program ended
};

typedef struct GenUnit GenUnit;
struct GenUnit
{
    const GenCfg* cfg;
    GenMode mode;
    const char* dir;
    uint32_t count;
    char* lines[BUSTER_GEN_UNIT];
    uint32_t line_begin[BUSTER_GEN_UNIT];
    uint32_t line_end[BUSTER_GEN_UNIT];
    bool in_reference[BUSTER_GEN_UNIT];
    bool in_test[BUSTER_GEN_UNIT];
    uint64_t* expect[BUSTER_GEN_UNIT];
    uint32_t expect_count[BUSTER_GEN_UNIT];
    GenVerdict* verdicts;
    bool all_refused;
};

// The program around the cases. It prints each one's number, size and bytes. A pointer becomes what it points to: 0x1000 and the
// offset in gi or ga, or a hash of the bytes up to a NUL. The images are linked at BUSTER_GEN_IMAGE's address, so a value in their range is a pointer, at
// any offset, since a packed struct can hold one anywhere.
static const char gen_main[] =
    "#include <setjmp.h>\n#include <signal.h>\n#include <string.h>\n#include <stdlib.h>\n#include <unistd.h>\n"
    "int gi = 5, ga[4]; char gc = -3; double gd = 6.5; extern char __executable_start[], end[];\n"
    "static sigjmp_buf jump; static unsigned char out[65536 + 16];\n"
    "static void caught(int s) { siglongjmp(jump, s); }\n"
    "void __atomic_feraiseexcept(int e) { (void)e; }\n" // gcc calls libatomic's after an update of an _Atomic floating object
    "static __attribute__((noinline)) void fill(int v) { volatile unsigned char b[16384]; for (unsigned i = 0; i < sizeof b; i++) b[i] = (unsigned char)v; }\n"
    "static void print(const void *p, size_t n) { const char *c = p; while (n) { ssize_t w = write(1, c, n); if (w <= 0) _exit(3); c += w; n -= (size_t)w; } }\n"
    "static void pointers(size_t n) { for (size_t i = 0; i + 8 <= n; i++) { unsigned long v; memcpy(&v, out + i, 8);\n"
    "  if (v >= (unsigned long)__executable_start && v < (unsigned long)end) { unsigned long h = 0;\n"
    "    if (v >= (unsigned long)ga && v <= (unsigned long)(ga + 4)) h = 0x2000 + v - (unsigned long)ga; else if (v == (unsigned long)&gi) h = 0x1000;\n"
    "    else { const char *s = (const char *)v; h = 0x5000000000000000; for (int k = 0; k < 8 && s[k]; k++) h = h * 131 + (unsigned char)s[k]; }\n"
    "    memcpy(out + i, &h, 8); i += 7; } } }\n"
    "typedef unsigned long F(unsigned char *);\n";

static void gen_write_main(const GenUnit* u, const char* path)
{
    FILE* const file = fopen(path, "w");
    if (file != NULL)
    {
        fputs(gen_main, file);
        for (uint32_t i = 0u; i < BUSTER_GEN_UNIT; i += 1u)
        {
            fprintf(file, "extern F f%u __attribute__((weak));\n", i);
        }
        fputs("static F *const all[] = { ", file);
        for (uint32_t i = 0u; i < BUSTER_GEN_UNIT; i += 1u)
        {
            fprintf(file, "f%u, ", i);
        }
        fprintf(file,
                "};\nint main(int argc, char **argv) { int v = argc > 1 ? atoi(argv[1]) : 0; struct sigaction a; memset(&a, 0, sizeof a); a.sa_handler = caught; a.sa_flags = SA_NODEFER;\n"
                "  int s[] = { SIGSEGV, SIGFPE, SIGILL, SIGBUS, SIGABRT, SIGTRAP }; for (int i = 0; i < 6; i++) sigaction(s[i], &a, 0);\n"
                "  for (volatile int i = 0; i < %u; i++) { if (!all[i]) continue; int h[2] = { i, -1 };\n"
                "    if (!sigsetjmp(jump, 1)) { memset(out, v, 4096); fill(v); unsigned long n = all[i](out); if (n <= 65536) { %sh[1] = (int)n; } }\n"
                "    print(h, 8); if (h[1] > 0) print(out, (size_t)h[1]); }\n  return 0; }\n",
                BUSTER_GEN_UNIT, u->mode == GEN_INIT ? "pointers(n); " : "");
        (void)fclose(file);
    }
}

// The cases of the unit that MASK has, with an optional file-scope prologue, tracking each case's
// physical line range so multi-line cases map diagnostics back to the right case.
static bool gen_write_unit_ex(const GenUnit* u, const char* prologue, const bool* mask, uint32_t first, uint32_t count, const char* path, uint32_t* line_begin, uint32_t* line_end)
{
    FILE* const file = fopen(path, "w");
    if (file != NULL)
    {
        uint32_t line = 2;
        fputs(gen_prelude, file);
        if (prologue != NULL && prologue[0] != '\0')
        {
            fputs(prologue, file);
            for (const char* p = prologue; *p != '\0'; p += 1)
            {
                line += *p == '\n' ? 1 : 0;
            }
        }
        for (uint32_t i = 0; i < u->count; i += 1)
        {
            const char* const text = mask[i] && i >= first && i < first + count ? u->lines[i] : "";
            uint32_t lines = 1;
            for (const char* p = text; *p != '\0'; p += 1)
            {
                lines += *p == '\n' ? 1 : 0;
            }
            if (line_begin != NULL)
            {
                line_begin[i] = line;
                line_end[i] = line + lines - 1;
            }
            line += lines;
            fprintf(file, "%s\n", text);
        }
    }
    return file != NULL && fclose(file) == 0;
}

static bool gen_write_unit(const GenUnit* u, const bool* mask, uint32_t first, uint32_t count, const char* path, uint32_t* line_begin, uint32_t* line_end)
{
    return gen_write_unit_ex(u, NULL, mask, first, count, path, line_begin, line_end);
}

// Takes the cases whose lines have an error in LOG out of the unit. Returns how many.
static uint32_t gen_drop_refused(GenUnit* u, const char* log, const char* by)
{
    size_t bytes = 0u;
    uint32_t dropped = 0u;
    char* const text = gen_read(log, &bytes);
    char* save = NULL;
    for (char* line = text != NULL ? strtok_r(text, "\n", &save) : NULL; line != NULL; line = strtok_r(NULL, "\n", &save))
    {
        const char* const error = strstr(line, "error: ");
        const char* const place = strstr(line, ".c:");
        const unsigned long number = error != NULL && place != NULL && place < error ? strtoul(place + 3, NULL, 10) : 0u;
        if (number >= 2)
        {
            for (uint32_t i = 0; i < u->count; i += 1)
            {
                if (u->in_reference[i] && number >= u->line_begin[i] && number <= u->line_end[i])
                {
                    u->in_reference[i] = false;
                    u->verdicts[i].result = GEN_INVALID;
                    snprintf(u->verdicts[i].reason, BUSTER_GEN_REASON, "%s: %.150s", by, error + 7);
                    dropped += 1;
                    break;
                }
            }
        }
    }
    free(text);
    return dropped;
}

// Isolates cases that crash or fail a reference compiler without printing a located error line.
// An empty unit must still compile so a missing or broken reference binary never silently drops every case.
static uint32_t gen_drop_ref_crash(GenUnit* u, char* const argv[], const char* source, const char* out, const char* log, const char* by)
{
    uint32_t dropped = 0;
    uint32_t active = 0;
    for (uint32_t i = 0; i < u->count; i += 1)
    {
        active += u->in_reference[i] ? 1 : 0;
    }
    const bool reference_works = active > 0 && gen_write_unit(u, u->in_reference, 0, 0, source, u->line_begin, u->line_end) && gen_exec(argv, out, log, BUSTER_GEN_SECONDS) == 0;
    uint32_t stack[2 * BUSTER_GEN_UNIT][2];
    uint32_t top = 0;
    if (reference_works)
    {
        stack[0][0] = 0;
        stack[0][1] = u->count;
        top = 1;
    }
    while (top > 0)
    {
        top -= 1;
        const uint32_t first = stack[top][0];
        const uint32_t count = stack[top][1];
        if (count > 1)
        {
            const uint32_t half = count / 2;
            const uint32_t parts[2][2] = {
                { first, half },
                { first + half, count - half },
            };
            for (uint32_t p = 0; p < 2; p += 1)
            {
                bool has = false;
                for (uint32_t i = parts[p][0]; i < parts[p][0] + parts[p][1]; i += 1)
                {
                    has = has || u->in_reference[i];
                }
                if (has && gen_write_unit(u, u->in_reference, parts[p][0], parts[p][1], source, u->line_begin, u->line_end) && gen_exec(argv, out, log, BUSTER_GEN_SECONDS) != 0)
                {
                    const uint32_t found = gen_drop_refused(u, log, by);
                    dropped += found;
                    if (found == 0)
                    {
                        stack[top][0] = parts[p][0];
                        stack[top][1] = parts[p][1];
                        top += 1;
                    }
                }
            }
        }
        else if (u->in_reference[first] && gen_write_unit(u, u->in_reference, first, 1, source, u->line_begin, u->line_end))
        {
            const int status = gen_exec(argv, out, log, BUSTER_GEN_SECONDS);
            if (status != 0)
            {
                const uint32_t found = gen_drop_refused(u, log, by);
                if (found > 0)
                {
                    dropped += found;
                }
                else
                {
                    u->in_reference[first] = false;
                    u->verdicts[first].result = GEN_INVALID;
                    u->verdicts[first].ref_crash = true;
                    snprintf(u->verdicts[first].reason, BUSTER_GEN_REASON, "%s crashed (status %d)", by, status);
                    dropped += 1;
                }
            }
        }
    }
    return dropped;
}

// clang's object, and with BOTH gcc's, of the cases that they accept.
static bool gen_reference(GenUnit* u, bool both)
{
    char source[PATH_MAX], clang_object[PATH_MAX], gcc_object[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(source, sizeof(source), "%s/ref.c", u->dir);
    snprintf(clang_object, sizeof(clang_object), "%s/clang.o", u->dir);
    snprintf(gcc_object, sizeof(gcc_object), "%s/gcc.o", u->dir);
    snprintf(out, sizeof(out), "%s/ref.out", u->dir);
    snprintf(log, sizeof(log), "%s/ref.log", u->dir);
    char* const clang[] = {
        (char*)u->cfg->clang, "-std=gnu17", "-O0", "-fno-pie", "-ferror-limit=0", "-fno-caret-diagnostics", "-Wno-everything", "-Werror=excess-initializers", "-c", source, "-o", clang_object, NULL,
    };
    char* const gcc[] = {
        (char*)u->cfg->gcc, "-std=gnu17", "-O0", "-fno-pie", "-fno-diagnostics-show-caret", "-w", "-c", source, "-o", gcc_object, NULL,
    };
    bool ok = false;
    bool again = true;
    while (again)
    {
        again = false;
        ok = gen_write_unit(u, u->in_reference, 0u, u->count, source, u->line_begin, u->line_end) && gen_exec(clang, out, log, BUSTER_GEN_SECONDS) == 0;
        if (!ok)
        {
            uint32_t dropped = gen_drop_refused(u, log, "clang");
            if (dropped == 0)
            {
                dropped = gen_drop_ref_crash(u, clang, source, out, log, "clang");
            }
            again = dropped > 0;
        }
        else if (both)
        {
            ok = gen_exec(gcc, out, log, BUSTER_GEN_SECONDS) == 0;
            if (!ok)
            {
                uint32_t dropped = gen_drop_refused(u, log, "gcc");
                if (dropped == 0)
                {
                    dropped = gen_drop_ref_crash(u, gcc, source, out, log, "gcc");
                }
                again = dropped > 0;
            }
        }
    }
    return ok;
}

// Compiles COUNT cases from FIRST with the compiler under test.
static int gen_compile(const GenUnit* u, uint32_t first, uint32_t count, const char* object, const char* log)
{
    char source[PATH_MAX], out[PATH_MAX];
    snprintf(source, sizeof(source), "%s/test.c", u->dir);
    snprintf(out, sizeof(out), "%s/test.out", u->dir);
    char* argv[BUSTER_GEN_ARGS + BUSTER_SEARCH_ARGS + 8];
    uint32_t n = 0;
    if (u->cfg->search.modes != NULL)
    {
        const WfCommand* const cmd = &u->cfg->search.command[u->cfg->level];
        for (uint32_t i = 0; i < cmd->count; i += 1)
        {
            argv[n] = cmd->words[i];
            n += 1;
        }
    }
    else
    {
        argv[n] = (char*)u->cfg->wf_cc;
        n += 1;
        for (uint32_t i = 0; i < u->cfg->wf_arg_count; i += 1)
        {
            argv[n] = (char*)u->cfg->wf_args[i];
            n += 1;
        }
    }
    argv[n] = "-c";
    argv[n + 1] = source;
    argv[n + 2] = "-o";
    argv[n + 3] = (char*)object;
    argv[n + 4] = NULL;
    (void)unlink(object);
    return gen_write_unit(u, u->in_test, first, count, source, NULL, NULL) ? gen_exec(argv, out, log, BUSTER_GEN_SECONDS) : -1;
}

// The object under test, without the cases that its compiler refuses: a refused range is halved until one case is left.
static bool gen_test_object(GenUnit* u)
{
    char object[PATH_MAX], log[PATH_MAX];
    snprintf(object, sizeof(object), "%s/test.o", u->dir);
    snprintf(log, sizeof(log), "%s/test.log", u->dir);
    uint32_t initial_kept = 0;
    for (uint32_t i = 0; i < u->count; i += 1)
    {
        initial_kept += u->in_test[i] ? 1 : 0;
    }
    uint32_t stack[2u * BUSTER_GEN_UNIT][2];
    uint32_t top = 0u;
    int status = initial_kept > 0 ? gen_compile(u, 0u, u->count, object, log) : 0;
    if (initial_kept > 0 && status != 0)
    {
        stack[0][0] = 0u;
        stack[0][1] = u->count;
        top = 1u;
    }
    while (top > 0u)
    {
        top -= 1u;
        const uint32_t first = stack[top][0];
        const uint32_t count = stack[top][1];
        if (count > 1u)
        {
            // The halves; a half that compiles is done.
            const uint32_t half = count / 2u;
            const uint32_t parts[2][2] = {
                { first, half },
                { first + half, count - half },
            };
            for (uint32_t p = 0u; p < 2u; p += 1u)
            {
                if (gen_compile(u, parts[p][0], parts[p][1], object, log) != 0)
                {
                    stack[top][0] = parts[p][0];
                    stack[top][1] = parts[p][1];
                    top += 1u;
                }
            }
        }
        else if (u->in_test[first])
        {
            size_t bytes = 0u;
            status = gen_compile(u, first, 1u, object, log);
            char* const text = gen_read(log, &bytes);
            if (text != NULL)
            {
                text[strcspn(text, "\n")] = '\0';
            }
            const char* const place = text != NULL ? strstr(text, "): ") : NULL;
            u->in_test[first] = false;
            u->verdicts[first].result = status > 128 ? GEN_CRASH : GEN_REFUSED;
            snprintf(u->verdicts[first].reason, BUSTER_GEN_REASON, "compiler's status %d: %.150s", status, place != NULL ? place + 3 : text != NULL ? text : "");
            free(text);
        }
    }
    uint32_t kept = 0;
    bool exec_failed = false;
    for (uint32_t i = 0; i < u->count; i += 1)
    {
        if (u->in_test[i])
        {
            kept += 1;
        }
        else if (u->verdicts[i].result == GEN_REFUSED || u->verdicts[i].result == GEN_CRASH)
        {
            if (strstr(u->verdicts[i].reason, "status 127:") != NULL || strstr(u->verdicts[i].reason, "status -1:") != NULL)
            {
                exec_failed = true;
            }
        }
    }
    bool ok = false;
    if (kept == 0 && !exec_failed)
    {
        u->all_refused = true;
        ok = true;
    }
    else
    {
        ok = gen_compile(u, 0u, u->count, object, log) == 0;
    }
    return ok;
}

// Links NAME.o with the program around it at IMAGE's address and runs it, the stack filled with FILL.
static bool gen_answers_at(const GenUnit* u, const char* name, const char* image, const char* fill, GenAnswers* a)
{
    char object[PATH_MAX], around[PATH_MAX], exe[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(object, sizeof(object), "%s/%s.o", u->dir, name);
    snprintf(around, sizeof(around), "%s/%s_main.o", u->dir, gen_mode_names[u->mode]);
    snprintf(exe, sizeof(exe), "%s/%s.x", u->dir, name);
    snprintf(out, sizeof(out), "%s/%s.bytes", u->dir, name);
    snprintf(log, sizeof(log), "%s/%s.link.log", u->dir, name);
    char* const link[] = { (char*)u->cfg->clang, "-no-pie", "-fuse-ld=bfd", (char*)image, around, object, "-o", exe, NULL };
    char* const run[] = { exe, (char*)fill, NULL };
    a->data = NULL;
    for (uint32_t i = 0u; i < u->count; i += 1u)
    {
        a->size[i] = -2;
    }
    const bool ok = gen_exec(link, out, log, BUSTER_GEN_SECONDS) == 0;
    if (ok)
    {
        size_t bytes = 0u;
        a->status = gen_exec(run, out, log, BUSTER_GEN_SECONDS); // what it printed helps to find the case, however it ends
        a->data = gen_read(out, &bytes);
        size_t at = 0u;
        while (a->data != NULL && at + 8u <= bytes)
        {
            int32_t head[2];
            memcpy(head, a->data + at, sizeof(head));
            at += 8u;
            const size_t size = head[1] > 0 ? (size_t)head[1] : 0u;
            if (head[0] >= 0 && (uint32_t)head[0] < u->count && at + size <= bytes)
            {
                a->offset[head[0]] = at;
                a->size[head[0]] = head[1];
            }
            at += size;
        }
    }
    return ok;
}

static bool gen_answers(const GenUnit* u, const char* name, const char* fill, GenAnswers* a)
{
    return gen_answers_at(u, name, BUSTER_GEN_IMAGE, fill, a);
}

static void gen_hex(char* out, size_t cap, const char* data, uint32_t size, uint32_t from)
{
    size_t n = 0u;
    for (uint32_t i = from; i < size && i < from + 16u && n + 3u < cap; i += 1u)
    {
        n += (size_t)snprintf(out + n, cap - n, "%02x", (unsigned char)data[i]);
    }
    out[n] = '\0';
}

// The verdict of the case I, which all three compilers accepted.
static void gen_compare(const GenUnit* u, uint32_t i, const GenAnswers* clang, const GenAnswers* gcc, const GenAnswers* test)
{
    GenVerdict* const v = &u->verdicts[i];
    const int32_t size = clang->size[i];
    const char* const c = size > 0 ? clang->data + clang->offset[i] : "";
    const char* const g = size > 0 && gcc->size[i] == size ? gcc->data + gcc->offset[i] : "";
    uint32_t agreed = 0u;
    v->result = GEN_RIGHT;
    if (size < 0 || gcc->size[i] != size)
    {
        v->result = GEN_DISAGREE;
        snprintf(v->reason, sizeof(v->reason), "clang's size is %d and gcc's %d", size, gcc->size[i]);
    }
    for (int32_t b = 0; v->result == GEN_RIGHT && b < size; b += 1)
    {
        agreed += c[b] == g[b] ? 1u : 0u;
    }
    if (v->result == GEN_RIGHT && u->mode != GEN_INIT && agreed != (uint32_t)size)
    {
        v->result = GEN_DISAGREE;
        snprintf(v->reason, sizeof(v->reason), "clang and gcc give different values");
    }
    else if (v->result == GEN_RIGHT && u->mode != GEN_INIT && ((uint32_t)size != u->expect_count[i] * 8u || memcmp(c, u->expect[i], (size_t)size) != 0))
    {
        v->result = GEN_MODEL;
        snprintf(v->reason, sizeof(v->reason), "clang and gcc agree on another value than the generator's");
    }
    else if (v->result == GEN_RIGHT && test->size[i] < 0)
    {
        v->result = GEN_CRASH;
        snprintf(v->reason, sizeof(v->reason), "%s", test->size[i] == -1 ? "the code stops with a signal" : "the program ended before this case");
    }
    else if (v->result == GEN_RIGHT && test->size[i] != size)
    {
        v->result = GEN_WRONG;
        snprintf(v->reason, sizeof(v->reason), "the size is %d, clang's %d", test->size[i], size);
    }
    const char* const t = v->result == GEN_RIGHT && size > 0 ? test->data + test->offset[i] : NULL;
    for (int32_t b = 0; t != NULL && v->result == GEN_RIGHT && b < size; b += 1)
    {
        if (c[b] == g[b] && t[b] != c[b])
        {
            const uint32_t from = (uint32_t)b & ~7u;
            char right[40], wrong[40];
            gen_hex(right, sizeof(right), c, (uint32_t)size, from);
            gen_hex(wrong, sizeof(wrong), t, (uint32_t)size, from);
            v->result = GEN_WRONG;
            snprintf(v->reason, sizeof(v->reason), "bytes from %u: %s, clang's %s", from, wrong, right);
        }
    }
}

// Judges the initializers that are wrong again, without the bytes that are part of an address. A program clears the six bytes behind each `long double` of an
// automatic object, in the members of a union that don't hold its value, too (gen_clear_padding). Of a pointer there only the low bytes are left, which
// gen_main doesn't know for one. They follow the image's layout, and clang's and gcc's can agree. In clang's own program at another address they
// differ. The lowest byte doesn't, so the byte in front of one that differs isn't compared either.
static bool gen_compare_moved(const GenUnit* u, const GenAnswers* clang, GenAnswers* gcc, const GenAnswers* test)
{
    bool any = false;
    for (uint32_t i = 0; u->mode == GEN_INIT && i < u->count; i += 1)
    {
        any = any || (u->in_test[i] && u->verdicts[i].result == GEN_WRONG);
    }
    GenAnswers* const moved = any ? calloc(1, sizeof(GenAnswers)) : NULL;
    const bool ok = !any || (moved != NULL && gen_answers_at(u, "clang", BUSTER_GEN_IMAGE_MOVED, "165", moved) && moved->status == 0);
    for (uint32_t i = 0; ok && any && i < u->count; i += 1)
    {
        const int32_t size = clang->size[i];
        if (u->in_test[i] && u->verdicts[i].result == GEN_WRONG && size > 0 && moved->size[i] == size && gcc->size[i] == size)
        {
            const char* const c = clang->data + clang->offset[i];
            const char* const m = moved->data + moved->offset[i];
            char* const g = gcc->data + gcc->offset[i];
            for (int32_t b = 0; b < size; b += 1)
            {
                const bool address = c[b] != m[b] || (b + 1 < size && c[b + 1] != m[b + 1]);
                g[b] = address ? (char)~c[b] : g[b];
            }
            gen_compare(u, i, clang, gcc, test);
        }
    }
    if (moved != NULL)
    {
        free(moved->data);
    }
    free(moved);
    return ok;
}

// The generator's own values in the place of a reference compiler's answers.
static bool gen_expected(const GenUnit* u, GenAnswers* a)
{
    const size_t each = BUSTER_GEN_SLOTS * sizeof(uint64_t);
    a->data = malloc(BUSTER_GEN_UNIT * each);
    for (uint32_t i = 0u; a->data != NULL && i < u->count; i += 1u)
    {
        a->offset[i] = i * each;
        a->size[i] = (int32_t)(u->expect_count[i] * sizeof(uint64_t));
        memcpy(a->data + a->offset[i], u->expect[i], u->expect_count[i] * sizeof(uint64_t));
    }
    return a->data != NULL;
}

// The object of the program around the cases. It serves every unit of its mode, so a directory needs it once.
static bool gen_main_object(const GenUnit* u)
{
    char source[PATH_MAX], object[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
    snprintf(source, sizeof(source), "%s/%s_main.c", u->dir, gen_mode_names[u->mode]);
    snprintf(object, sizeof(object), "%s/%s_main.o", u->dir, gen_mode_names[u->mode]);
    snprintf(out, sizeof(out), "%s/main.out", u->dir);
    snprintf(log, sizeof(log), "%s/main.log", u->dir);
    bool ok = access(object, R_OK) == 0;
    if (!ok)
    {
        gen_write_main(u, source);
        char* const argv[] = { (char*)u->cfg->clang, "-O1", "-fno-pie", "-w", "-c", source, "-o", object, NULL };
        ok = gen_exec(argv, out, log, BUSTER_GEN_SECONDS) == 0;
    }
    return ok;
}

static void gen_batch_clean_out(const char* dir)
{
    static const char* const files[] = {
        "target.o",
        "pre.o",
        "target.d",
        "pre.d",
        ".wf_leaked_drop",
    };
    char path[PATH_MAX];
    for (uint32_t i = 0; i < BUSTER_GEN_COUNT(files); i += 1)
    {
        if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, files[i]) < sizeof(path))
        {
            (void)unlink(path);
        }
    }
}

static uint32_t gen_test_base_argv(const GenCfg* cfg, char** argv)
{
    uint32_t n = 0;
    if (cfg->search.modes != NULL)
    {
        const WfCommand* const cmd = &cfg->search.command[cfg->level];
        for (uint32_t i = 0; i < cmd->count; i += 1)
        {
            argv[n++] = cmd->words[i];
        }
    }
    else
    {
        argv[n++] = (char*)cfg->wf_cc;
        for (uint32_t i = 0; i < cfg->wf_arg_count; i += 1)
        {
            argv[n++] = (char*)cfg->wf_args[i];
        }
    }
    return n;
}

static int gen_batch_run_driver(const GenCfg* cfg, const char* cwd, uint32_t flags, bool pre, const char* in0, const char* in1, const char* out_obj, const char* out_log, const char* err_log)
{
    char* argv[BUSTER_GEN_ARGS + BUSTER_SEARCH_ARGS + 40];
    char flag_paths[8][128];
    char* flag_args[24];
    uint32_t n = gen_test_base_argv(cfg, argv);
    const uint32_t fn = gen_batch_flags_argv(flags, pre, "../batch_src", flag_paths, flag_args);
    for (uint32_t i = 0; i < fn; i += 1)
    {
        argv[n++] = flag_args[i];
    }
    argv[n++] = "-c";
    argv[n++] = (char*)in0;
    if (in1 != NULL)
    {
        argv[n++] = (char*)in1;
    }
    if (out_obj != NULL)
    {
        argv[n++] = "-o";
        argv[n++] = (char*)out_obj;
    }
    argv[n] = NULL;
    return gen_exec_in(cwd, argv, out_log, err_log, BUSTER_GEN_SECONDS);
}

static int gen_batch_run_ref(const char* compiler, bool is_clang, const char* cwd, uint32_t flags, const char* source, const char* object, const char* out_log, const char* err_log)
{
    char* argv[48];
    char flag_paths[8][128];
    char* flag_args[24];
    uint32_t n = 0;
    argv[n++] = (char*)compiler;
    argv[n++] = "-std=gnu17";
    argv[n++] = "-O0";
    argv[n++] = "-fno-pie";
    if (is_clang)
    {
        argv[n++] = "-ferror-limit=0";
        argv[n++] = "-fno-caret-diagnostics";
        argv[n++] = "-Wno-everything";
        argv[n++] = "-Werror=excess-initializers";
    }
    else
    {
        argv[n++] = "-fno-diagnostics-show-caret";
        argv[n++] = "-w";
    }
    const uint32_t fn = gen_batch_flags_argv(flags, false, "../batch_src", flag_paths, flag_args);
    for (uint32_t i = 0; i < fn; i += 1)
    {
        argv[n++] = flag_args[i];
    }
    argv[n++] = "-c";
    argv[n++] = (char*)source;
    argv[n++] = "-o";
    argv[n++] = (char*)object;
    argv[n] = NULL;
    return gen_exec_in(cwd, argv, out_log, err_log, BUSTER_GEN_SECONDS);
}

static bool gen_batch_reference(GenUnit* u, uint32_t scenario, uint32_t flags, const char* ref_dir, const char* source, bool both)
{
    char out[PATH_MAX], log[PATH_MAX];
    snprintf(out, sizeof(out), "%s/ref.out", u->dir);
    snprintf(log, sizeof(log), "%s/ref.log", u->dir);
    bool ok = false;
    bool again = true;
    while (again)
    {
        again = false;
        ok = gen_write_unit_ex(u, gen_batch_scenarios[scenario].target_prologue, u->in_reference, 0, u->count, source, u->line_begin, u->line_end) &&
             gen_batch_run_ref(u->cfg->clang, true, ref_dir, flags, "../batch_src/cur/target.c", "../clang.o", out, log) == 0;
        if (!ok)
        {
            const uint32_t dropped = gen_drop_refused(u, log, "clang");
            again = dropped > 0;
        }
        else if (both)
        {
            ok = gen_batch_run_ref(u->cfg->gcc, false, ref_dir, flags, "../batch_src/cur/target.c", "../gcc.o", out, log) == 0;
            if (!ok)
            {
                const uint32_t dropped = gen_drop_refused(u, log, "gcc");
                again = dropped > 0;
            }
        }
    }
    return ok;
}

static void gen_batch_record_fail(GenVerdict* v, const char* stage, int status, const char* log)
{
    size_t bytes = 0;
    char* const text = gen_read(log, &bytes);
    if (text != NULL)
    {
        text[strcspn(text, "\n")] = '\0';
    }
    const char* const place = text != NULL ? strstr(text, "): ") : NULL;
    v->result = status > 128 ? GEN_CRASH : GEN_REFUSED;
    snprintf(v->reason, BUSTER_GEN_REASON, "%s compiler's status %d: %.140s", stage, status, place != NULL ? place + 3 : text != NULL ? text : "");
    free(text);
}

static bool gen_judge_batch_group(const GenCfg* cfg, const char* dir, bool quick, uint32_t unit_first, uint32_t unit_last, uint32_t scenario, uint32_t flags, GenTape* tapes, const uint32_t* idx, uint32_t m, GenVerdict* verdicts)
{
    Gen* const g = gen_new();
    GenUnit* const u = calloc(1, sizeof(GenUnit));
    GenAnswers* const answers = calloc(3, sizeof(GenAnswers));
    GenVerdict* const local = calloc(m, sizeof(GenVerdict));
    char src_root[PATH_MAX];
    char alone_dir[PATH_MAX];
    char batch_dir[PATH_MAX];
    char ref_dir[PATH_MAX];
    char target_src[PATH_MAX];
    char alone_obj[PATH_MAX];
    char batch_obj[PATH_MAX];
    char alone_dep[PATH_MAX];
    char batch_dep[PATH_MAX];
    char pre_obj[PATH_MAX];
    char pre_dep[PATH_MAX];
    char out_log[PATH_MAX];
    char err_log[PATH_MAX];
    snprintf(src_root, sizeof(src_root), "%s/batch_src", dir);
    snprintf(alone_dir, sizeof(alone_dir), "%s/alone", dir);
    snprintf(batch_dir, sizeof(batch_dir), "%s/batch", dir);
    snprintf(ref_dir, sizeof(ref_dir), "%s/ref", dir);
    snprintf(target_src, sizeof(target_src), "%s/cur/target.c", src_root);
    snprintf(alone_obj, sizeof(alone_obj), "%s/target.o", alone_dir);
    snprintf(batch_obj, sizeof(batch_obj), "%s/target.o", batch_dir);
    snprintf(alone_dep, sizeof(alone_dep), "%s/target.d", alone_dir);
    snprintf(batch_dep, sizeof(batch_dep), "%s/target.d", batch_dir);
    snprintf(pre_obj, sizeof(pre_obj), "%s/pre.o", batch_dir);
    snprintf(pre_dep, sizeof(pre_dep), "%s/pre.d", batch_dir);
    snprintf(out_log, sizeof(out_log), "%s/test.out", dir);
    snprintf(err_log, sizeof(err_log), "%s/test.log", dir);
    bool ok = u != NULL && answers != NULL && local != NULL && gen_batch_write_tree(src_root, scenario) &&
              gen_batch_mkdir(alone_dir) && gen_batch_mkdir(batch_dir) && gen_batch_mkdir(ref_dir);
    if (ok)
    {
        u->cfg = cfg;
        u->mode = GEN_BATCH_V1;
        u->dir = dir;
        u->count = m;
        u->verdicts = local;
    }
    for (uint32_t i = 0; ok && i < m; i += 1)
    {
        local[i] = (GenVerdict){
            .result = GEN_RIGHT,
        };
        const bool fits = gen_program(g, GEN_BATCH_V1, &tapes[idx[i]], i);
        u->lines[i] = strdup(g->text);
        u->expect[i] = malloc(sizeof(g->expect));
        ok = u->lines[i] != NULL && u->expect[i] != NULL;
        if (ok)
        {
            memcpy(u->expect[i], g->expect, sizeof(g->expect));
        }
        u->expect_count[i] = g->expect_count;
        u->in_reference[i] = fits;
        if (!fits)
        {
            local[i].result = GEN_INVALID;
            snprintf(local[i].reason, BUSTER_GEN_REASON, "too large");
        }
    }
    ok = ok && gen_main_object(u) && (quick || gen_batch_reference(u, scenario, flags, ref_dir, target_src, true));
    bool need_isolate = false;
    GenBatchCheckKind group_fail_kind = GEN_BATCH_CHECK_NONE;
    char group_reason[BUSTER_GEN_REASON] = "";
    if (ok)
    {
        memcpy(u->in_test, u->in_reference, sizeof(u->in_test));
        uint32_t kept = 0;
        for (uint32_t i = 0; i < m; i += 1)
        {
            kept += u->in_test[i] ? 1 : 0;
        }
        if (kept > 0)
        {
            gen_batch_clean_out(alone_dir);
            gen_batch_clean_out(batch_dir);
            ok = gen_write_unit_ex(u, gen_batch_scenarios[scenario].target_prologue, u->in_test, 0, m, target_src, NULL, NULL);
            char obj_reason[BUSTER_GEN_REASON] = "";
            GenBatchCheckKind fail_kind = GEN_BATCH_CHECK_NONE;
            int st_alone = ok ? gen_batch_run_driver(cfg, alone_dir, flags, false, "../batch_src/cur/target.c", NULL, NULL, out_log, err_log) : -1;
            const char* fail_stage = "alone";
            int fail_status = st_alone;
            if (ok && st_alone != 0)
            {
                fail_kind = GEN_BATCH_CHECK_ALONE_COMPILE;
            }
            else if (ok)
            {
                if (!gen_batch_check_object(alone_obj, "alone object", obj_reason, sizeof(obj_reason)) ||
                    (flags == 3 && !gen_batch_check_depfile(alone_dep, "alone depfile", obj_reason, sizeof(obj_reason))))
                {
                    fail_kind = GEN_BATCH_CHECK_ALONE_OUT;
                }
                else
                {
                    const int st_pre = gen_batch_run_driver(cfg, batch_dir, flags, true, "../batch_src/pre/pre.c", NULL, "target.o", out_log, err_log);
                    if (st_pre != 0)
                    {
                        fail_stage = "pre-flags";
                        fail_status = st_pre;
                        fail_kind = GEN_BATCH_CHECK_PRE_COMPILE;
                    }
                    else if (!gen_batch_check_object(batch_obj, "stale predecessor object", obj_reason, sizeof(obj_reason)) ||
                             (flags == 3 && !gen_batch_check_depfile(batch_dep, "stale predecessor depfile", obj_reason, sizeof(obj_reason))))
                    {
                        fail_kind = GEN_BATCH_CHECK_STALE_OUT;
                    }
                    else
                    {
                        (void)unlink(pre_obj);
                        (void)unlink(pre_dep);
                        const int st_batch = gen_batch_run_driver(cfg, batch_dir, flags, false, "../batch_src/pre/pre.c", "../batch_src/cur/target.c", NULL, out_log, err_log);
                        if (st_batch != 0)
                        {
                            fail_stage = "batch";
                            fail_status = st_batch;
                            fail_kind = GEN_BATCH_CHECK_BATCH_COMPILE;
                        }
                        else if (!gen_batch_check_object(pre_obj, "predecessor object", obj_reason, sizeof(obj_reason)) ||
                                 (flags == 3 && !gen_batch_check_depfile(pre_dep, "predecessor depfile", obj_reason, sizeof(obj_reason))))
                        {
                            fail_kind = GEN_BATCH_CHECK_PRE_OUT;
                        }
                        else if (!gen_batch_compare_files(alone_obj, batch_obj, "object", obj_reason, sizeof(obj_reason)))
                        {
                            fail_kind = GEN_BATCH_CHECK_TARGET_OBJ;
                        }
                        else if (flags == 3 && !gen_batch_compare_files(alone_dep, batch_dep, "depfile", obj_reason, sizeof(obj_reason)))
                        {
                            fail_kind = GEN_BATCH_CHECK_TARGET_DEP;
                        }
                    }
                }
            }
            const bool parity_ok = fail_kind == GEN_BATCH_CHECK_NONE;
            if (ok && fail_status != 0)
            {
                if (fail_status == 127 || fail_status < 0)
                {
                    ok = false;
                }
                else if (m > 1)
                {
                    GenVerdict tmp = { 0 };
                    gen_batch_record_fail(&tmp, fail_stage, fail_status, err_log);
                    group_fail_kind = fail_kind;
                    snprintf(group_reason, sizeof(group_reason), "%s", tmp.reason);
                    need_isolate = true;
                }
                else
                {
                    u->in_test[0] = false;
                    local[0].batch_fail_kind = (uint8_t)fail_kind;
                    gen_batch_record_fail(&local[0], fail_stage, fail_status, err_log);
                }
            }
            else if (ok)
            {
                if (!parity_ok && m > 1)
                {
                    group_fail_kind = fail_kind;
                    snprintf(group_reason, sizeof(group_reason), "%s", obj_reason);
                    need_isolate = true;
                }
                else if (!parity_ok && access(batch_obj, F_OK) != 0)
                {
                    local[0].result = GEN_WRONG;
                    local[0].batch_fail_kind = (uint8_t)fail_kind;
                    snprintf(local[0].reason, BUSTER_GEN_REASON, "%s", obj_reason);
                }
                else
                {
                    ok = gen_answers(u, "batch/target", "195", &answers[2]);
                    ok = ok && (quick ? gen_expected(u, &answers[0]) : gen_answers(u, "clang", "165", &answers[0]));
                    ok = ok && (quick ? gen_expected(u, &answers[1]) : gen_answers(u, "gcc", "90", &answers[1]));
                    if (ok && (answers[0].status != 0 || answers[1].status != 0))
                    {
                        fprintf(stderr, "wf_gen: a reference program ended with status %d or %d\n", answers[0].status, answers[1].status);
                        ok = false;
                    }
                    uint32_t last = m;
                    for (uint32_t i = 0; ok && i < m; i += 1)
                    {
                        if (u->in_test[i])
                        {
                            gen_compare(u, i, &answers[0], &answers[1], &answers[2]);
                            last = i;
                        }
                    }
                    bool answered = last < m;
                    for (uint32_t i = 0; ok && i < m; i += 1)
                    {
                        answered = answered && !(u->in_test[i] && answers[2].size[i] == -2);
                    }
                    if (ok && answered && answers[2].status != 0)
                    {
                        if (local[last].result == GEN_RIGHT)
                        {
                            local[last].result = GEN_CRASH;
                            snprintf(local[last].reason, BUSTER_GEN_REASON, "every case is answered, and the program ends with status %d", answers[2].status);
                        }
                        else
                        {
                            local[last].unit_status = answers[2].status;
                        }
                    }
                    if (ok && !parity_ok && m == 1 && local[0].result != GEN_CRASH && local[0].result != GEN_MODEL && local[0].result != GEN_DISAGREE)
                    {
                        local[0].batch_fail_kind = (uint8_t)fail_kind;
                        if (local[0].result == GEN_WRONG && local[0].reason[0] != '\0')
                        {
                            char val_reason[BUSTER_GEN_REASON];
                            memcpy(val_reason, local[0].reason, sizeof(val_reason));
                            snprintf(local[0].reason, BUSTER_GEN_REASON, "%.110s; %.80s", obj_reason, val_reason);
                        }
                        else
                        {
                            local[0].result = GEN_WRONG;
                            snprintf(local[0].reason, BUSTER_GEN_REASON, "%s", obj_reason);
                        }
                    }
                }
            }
        }
    }
    if (ok && !need_isolate)
    {
        for (uint32_t i = 0; i < m; i += 1)
        {
            verdicts[idx[i]] = local[i];
        }
    }
    for (uint32_t i = 0; u != NULL && i < m; i += 1)
    {
        free(u->lines[i]);
        free(u->expect[i]);
    }
    for (uint32_t i = 0; answers != NULL && i < 3; i += 1)
    {
        free(answers[i].data);
    }
    free(local);
    free(answers);
    free(u);
    gen_delete(g);
    if (ok && need_isolate)
    {
        for (uint32_t i = 0; ok && i < m; i += 1)
        {
            const uint32_t one = idx[i];
            ok = gen_judge_batch_group(cfg, dir, quick, unit_first, unit_last, scenario, flags, tapes, &one, 1, verdicts);
        }
        bool reproduced = false;
        uint32_t pick = idx[0];
        bool picked_clean = false;
        for (uint32_t i = 0; ok && i < m; i += 1)
        {
            const GenVerdict* const v = &verdicts[idx[i]];
            reproduced = reproduced || v->batch_fail_kind == (uint8_t)group_fail_kind;
            if (!picked_clean && v->result == GEN_RIGHT)
            {
                pick = idx[i];
                picked_clean = true;
            }
        }
        if (ok && !reproduced && group_fail_kind != GEN_BATCH_CHECK_NONE)
        {
            char seed_note[32] = "";
            char modes_note[256] = "";
            if (cfg->search.seed != 0)
            {
                snprintf(seed_note, sizeof(seed_note), " --seed %u", (unsigned)cfg->search.seed);
            }
            if (cfg->search.modes != NULL && cfg->search.profile != NULL)
            {
                snprintf(modes_note, sizeof(modes_note), " --modes %s --profile %s --level O%u",
                         cfg->search.modes, cfg->search.profile, (unsigned)cfg->level);
            }
            snprintf(verdicts[pick].group_reason, sizeof(verdicts[pick].group_reason),
                     "in `--mode batch-v1 --cases %u..%u%s%s`: %s",
                     unit_first, unit_last, seed_note, modes_note, group_reason);
        }
    }
    return ok;
}

static bool gen_judge_batch(const GenCfg* cfg, const char* dir, bool quick, uint32_t unit_first, uint32_t unit_last, GenTape* tapes, uint32_t count, GenVerdict* verdicts)
{
    Gen* const g = gen_new();
    uint32_t buckets[GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS][BUSTER_GEN_UNIT];
    uint32_t counts[GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS] = { 0 };
    bool ok = count <= BUSTER_GEN_UNIT;
    for (uint32_t i = 0; ok && i < count; i += 1)
    {
        verdicts[i] = (GenVerdict){
            .result = GEN_RIGHT,
        };
        const bool fits = gen_program(g, GEN_BATCH_V1, &tapes[i], 0);
        if (fits)
        {
            const uint32_t scenario = tapes[i].draws[GEN_BATCH_SCENARIO] % GEN_BATCH_SCENARIOS;
            const uint32_t flags = tapes[i].draws[GEN_BATCH_FLAGS] % GEN_BATCH_FLAG_SETS;
            const uint32_t b = scenario * GEN_BATCH_FLAG_SETS + flags;
            buckets[b][counts[b]] = i;
            counts[b] += 1;
        }
        else
        {
            verdicts[i].result = GEN_INVALID;
            snprintf(verdicts[i].reason, BUSTER_GEN_REASON, "too large");
        }
    }
    gen_delete(g);
    for (uint32_t b = 0; ok && b < GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS; b += 1)
    {
        if (counts[b] > 0)
        {
            ok = gen_judge_batch_group(cfg, dir, quick, unit_first, unit_last, b / GEN_BATCH_FLAG_SETS, b % GEN_BATCH_FLAG_SETS, tapes, buckets[b], counts[b], verdicts);
        }
    }
    return ok;
}

static int gen_limit_run_driver(const GenCfg* cfg, const char* cwd, uint32_t entry, uint32_t pos, const char* src_dir, const char* source, const char* object, const char* out_log, const char* err_log)
{
    char* argv[BUSTER_GEN_ARGS + BUSTER_SEARCH_ARGS + 360];
    char flag_buf[260][64];
    char* flag_args[320];
    uint32_t n = gen_test_base_argv(cfg, argv);
    const uint32_t fn = gen_limit_flags_argv(entry, pos, src_dir, flag_buf, flag_args);
    for (uint32_t i = 0; i < fn; i += 1)
    {
        argv[n++] = flag_args[i];
    }
    argv[n++] = "-c";
    argv[n++] = (char*)source;
    argv[n++] = "-o";
    argv[n++] = (char*)object;
    argv[n] = NULL;
    return gen_exec_in(cwd, argv, out_log, err_log, BUSTER_GEN_SECONDS);
}

static int gen_limit_run_ref(const char* compiler, bool is_clang, const char* cwd, uint32_t entry, uint32_t pos, const char* src_dir, const char* source, const char* object, const char* out_log, const char* err_log)
{
    char* argv[384];
    char flag_buf[260][64];
    char* flag_args[320];
    uint32_t n = 0;
    argv[n++] = (char*)compiler;
    argv[n++] = "-std=gnu17";
    argv[n++] = "-O0";
    argv[n++] = "-fno-pie";
    if (is_clang)
    {
        argv[n++] = "-ferror-limit=0";
        argv[n++] = "-fno-caret-diagnostics";
        argv[n++] = "-Wno-everything";
        argv[n++] = "-Werror=excess-initializers";
    }
    else
    {
        argv[n++] = "-fno-diagnostics-show-caret";
        argv[n++] = "-w";
    }
    const uint32_t fn = gen_limit_flags_argv(entry, pos, src_dir, flag_buf, flag_args);
    for (uint32_t i = 0; i < fn; i += 1)
    {
        argv[n++] = flag_args[i];
    }
    argv[n++] = "-c";
    argv[n++] = (char*)source;
    argv[n++] = "-o";
    argv[n++] = (char*)object;
    argv[n] = NULL;
    return gen_exec_in(cwd, argv, out_log, err_log, BUSTER_GEN_SECONDS);
}

static bool gen_judge_limit_one(const GenCfg* cfg, const char* dir, bool quick, GenTape* tape, GenVerdict* verdict)
{
    Gen* const g = gen_new();
    GenUnit* const u = calloc(1, sizeof(GenUnit));
    GenAnswers* const answers = calloc(3, sizeof(GenAnswers));
    GenLimitCase* const row = calloc(1, sizeof(GenLimitCase));
    char src_dir[PATH_MAX];
    char out_dir[PATH_MAX];
    char target_c[PATH_MAX];
    char clang_o[PATH_MAX];
    char gcc_o[PATH_MAX];
    char test_o[PATH_MAX];
    char clang_d[PATH_MAX];
    char gcc_d[PATH_MAX];
    char test_d[PATH_MAX];
    char out_log[PATH_MAX];
    char err_log[PATH_MAX];
    snprintf(src_dir, sizeof(src_dir), "%s/lim_src", dir);
    snprintf(out_dir, sizeof(out_dir), "%s/lim_out", dir);
    snprintf(target_c, sizeof(target_c), "%s/target.c", src_dir);
    snprintf(clang_o, sizeof(clang_o), "%s/clang.o", dir);
    snprintf(gcc_o, sizeof(gcc_o), "%s/gcc.o", dir);
    snprintf(test_o, sizeof(test_o), "%s/test.o", dir);
    snprintf(clang_d, sizeof(clang_d), "%s/clang.d", dir);
    snprintf(gcc_d, sizeof(gcc_d), "%s/gcc.d", dir);
    snprintf(test_d, sizeof(test_d), "%s/test.d", dir);
    snprintf(out_log, sizeof(out_log), "%s/lim.out", dir);
    snprintf(err_log, sizeof(err_log), "%s/lim.log", dir);
    *verdict = (GenVerdict){
        .result = GEN_RIGHT,
    };
    bool ok = u != NULL && answers != NULL && row != NULL;
    if (ok)
    {
        u->cfg = cfg;
        u->mode = GEN_LIMIT_V1;
        u->dir = dir;
        u->count = 1;
        u->verdicts = verdict;
        const bool fits = gen_program(g, GEN_LIMIT_V1, tape, 0) && gen_limit_case(row, tape->draws);
        u->lines[0] = strdup(g->text);
        u->expect[0] = malloc(sizeof(g->expect));
        ok = u->lines[0] != NULL && u->expect[0] != NULL;
        if (ok)
        {
            memcpy(u->expect[0], g->expect, sizeof(g->expect));
            u->expect_count[0] = g->expect_count;
            u->in_reference[0] = fits;
            u->in_test[0] = fits;
        }
        if (ok && !fits)
        {
            verdict->result = GEN_INVALID;
            snprintf(verdict->reason, BUSTER_GEN_REASON, "too large");
        }
    }
    if (ok && u->in_reference[0])
    {
        gen_remove_dir(src_dir, 2);
        (void)unlink(clang_o);
        (void)unlink(gcc_o);
        (void)unlink(test_o);
        (void)unlink(clang_d);
        (void)unlink(gcc_d);
        (void)unlink(test_d);
        ok = gen_main_object(u) && gen_limit_write_files(src_dir, row->entry, row->pos) && gen_batch_mkdir(out_dir) &&
             gen_write_unit_ex(u, row->prologue, u->in_reference, 0, 1, target_c, u->line_begin, u->line_end);
        if (ok && !quick)
        {
            const int st_c = gen_limit_run_ref(cfg->clang, true, out_dir, row->entry, row->pos, "../lim_src", "../lim_src/target.c", "../clang.o", out_log, err_log);
            if (st_c == 127 || st_c < 0)
            {
                ok = false;
            }
            else if (st_c != 0)
            {
                verdict->result = GEN_INVALID;
                verdict->ref_crash = st_c > 128;
                snprintf(verdict->reason, BUSTER_GEN_REASON, "clang failed on limit %s (status %d)", gen_limit_registry[row->entry].name, st_c);
            }
            else
            {
                const int st_g = gen_limit_run_ref(cfg->gcc, false, out_dir, row->entry, row->pos, "../lim_src", "../lim_src/target.c", "../gcc.o", out_log, err_log);
                if (st_g == 127 || st_g < 0)
                {
                    ok = false;
                }
                else if (st_g != 0)
                {
                    verdict->result = GEN_INVALID;
                    verdict->ref_crash = st_g > 128;
                    snprintf(verdict->reason, BUSTER_GEN_REASON, "gcc failed on limit %s (status %d)", gen_limit_registry[row->entry].name, st_g);
                }
                else
                {
                    ok = gen_answers(u, "clang", "165", &answers[0]) && gen_answers(u, "gcc", "90", &answers[1]);
                    if (ok && (answers[0].status != 0 || answers[1].status != 0))
                    {
                        fprintf(stderr, "wf_gen: a reference program ended with status %d or %d\n", answers[0].status, answers[1].status);
                        ok = false;
                    }
                    else if (ok && row->pos == 2)
                    {
                        const int32_t sz = answers[0].size[0];
                        if (sz < 0 || answers[1].size[0] != sz || memcmp(answers[0].data + answers[0].offset[0], answers[1].data + answers[1].offset[0], (size_t)sz) != 0)
                        {
                            verdict->result = GEN_DISAGREE;
                            snprintf(verdict->reason, BUSTER_GEN_REASON, "clang and gcc differ on above limit %s", gen_limit_registry[row->entry].name);
                        }
                        else if ((uint32_t)sz != u->expect_count[0] * 8 || memcmp(answers[0].data + answers[0].offset[0], u->expect[0], (size_t)sz) != 0)
                        {
                            verdict->result = GEN_MODEL;
                            snprintf(verdict->reason, BUSTER_GEN_REASON, "clang and gcc agree on another value than the generator's");
                        }
                    }
                }
            }
        }
        if (ok && verdict->result == GEN_RIGHT)
        {
            const GenLimitEntry* const e = &gen_limit_registry[row->entry];
            const int st = gen_limit_run_driver(cfg, out_dir, row->entry, row->pos, "../lim_src", "../lim_src/target.c", "../test.o", out_log, err_log);
            if (st == 127 || st < 0)
            {
                ok = false;
            }
            else if (row->pos < 2)
            {
                if (st != 0)
                {
                    size_t bytes = 0;
                    char* const text = gen_read(err_log, &bytes);
                    if (text != NULL)
                    {
                        text[strcspn(text, "\n")] = '\0';
                    }
                    const char* const place = text != NULL ? strstr(text, "): ") : NULL;
                    verdict->result = st > 128 ? GEN_CRASH : GEN_REFUSED;
                    snprintf(verdict->reason, BUSTER_GEN_REASON, "compiler's status %d: %.150s", st, place != NULL ? place + 3 : text != NULL ? text : "");
                    free(text);
                }
                else if (!gen_batch_check_object(test_o, "object", verdict->reason, sizeof(verdict->reason)))
                {
                    verdict->result = GEN_WRONG;
                }
                else
                {
                    ok = gen_answers(u, "test", "195", &answers[2]);
                    if (ok && quick)
                    {
                        ok = gen_expected(u, &answers[0]) && gen_expected(u, &answers[1]);
                    }
                    if (ok)
                    {
                        gen_compare(u, 0, &answers[0], &answers[1], &answers[2]);
                        if (answers[2].size[0] != -2 && answers[2].status != 0)
                        {
                            if (verdict->result == GEN_RIGHT)
                            {
                                verdict->result = GEN_CRASH;
                                snprintf(verdict->reason, BUSTER_GEN_REASON, "every case is answered, and the program ends with status %d", answers[2].status);
                            }
                            else
                            {
                                verdict->unit_status = answers[2].status;
                            }
                        }
                    }
                }
            }
            else
            {
                size_t bytes = 0;
                char* const text = gen_read(err_log, &bytes);
                const bool has_obj = access(test_o, F_OK) == 0;
                if (st > 128)
                {
                    verdict->result = GEN_CRASH;
                    snprintf(verdict->reason, BUSTER_GEN_REASON, "above limit %s (%u): compiler crashed (status %d)", e->name, row->count, st);
                }
                else if (st == 0)
                {
                    verdict->result = GEN_WRONG;
                    snprintf(verdict->reason, BUSTER_GEN_REASON, "above limit %s (%u > %u): compiler accepted instead of refusing", e->name, row->count, e->at);
                }
                else if (st != 1)
                {
                    verdict->result = GEN_WRONG;
                    snprintf(verdict->reason, BUSTER_GEN_REASON, "above limit %s (%u): compiler exited %d instead of 1", e->name, row->count, st);
                }
                else if (has_obj)
                {
                    verdict->result = GEN_WRONG;
                    snprintf(verdict->reason, BUSTER_GEN_REASON, "above limit %s (%u): compiler emitted object despite refusal", e->name, row->count);
                }
                else if (text == NULL || strstr(text, e->diag) == NULL)
                {
                    if (text != NULL)
                    {
                        text[strcspn(text, "\n")] = '\0';
                    }
                    verdict->result = GEN_WRONG;
                    snprintf(verdict->reason, BUSTER_GEN_REASON, "above limit %s (%u): missing '%s', got '%.70s'", e->name, row->count, e->diag, text != NULL ? text : "");
                }
                free(text);
            }
        }
    }
    if (u != NULL)
    {
        free(u->lines[0]);
        free(u->expect[0]);
    }
    for (uint32_t i = 0; answers != NULL && i < 3; i += 1)
    {
        free(answers[i].data);
    }
    free(row);
    free(answers);
    free(u);
    gen_delete(g);
    return ok;
}

static bool gen_judge_limit(const GenCfg* cfg, const char* dir, bool quick, GenTape* tapes, uint32_t count, GenVerdict* verdicts)
{
    bool ok = count <= BUSTER_GEN_UNIT;
    for (uint32_t i = 0; ok && i < count; i += 1)
    {
        ok = gen_judge_limit_one(cfg, dir, quick, &tapes[i], &verdicts[i]);
    }
    return ok;
}

// Judges COUNT tapes in one unit. False when a step that has to work failed. QUICK is for candidates that are judged again: without
// gcc, and an expression without clang too, since the generator has its value.
static bool gen_judge_ex(const GenCfg* cfg, GenMode mode, const char* dir, bool quick, uint32_t unit_first, uint32_t unit_last, GenTape* tapes, uint32_t count, GenVerdict* verdicts)
{
    bool ok = false;
    if (mode == GEN_BATCH_V1)
    {
        ok = gen_judge_batch(cfg, dir, quick, unit_first, unit_last, tapes, count, verdicts);
    }
    else if (mode == GEN_LIMIT_V1)
    {
        ok = gen_judge_limit(cfg, dir, quick, tapes, count, verdicts);
    }
    else
    {
        Gen* const g = gen_new();
        GenUnit* const u = calloc(1u, sizeof(GenUnit));
        GenAnswers* const answers = calloc(3u, sizeof(GenAnswers));
        ok = u != NULL && answers != NULL;
        if (ok)
        {
            u->cfg = cfg;
            u->mode = mode;
            u->dir = dir;
            u->count = count;
            u->verdicts = verdicts;
        }
        for (uint32_t i = 0u; ok && i < count; i += 1u)
        {
            verdicts[i] = (GenVerdict){
                .result = GEN_RIGHT,
            };
            const bool fits = gen_program(g, mode, &tapes[i], i);
            u->lines[i] = strdup(g->text);
            u->expect[i] = malloc(sizeof(g->expect));
            ok = u->lines[i] != NULL && u->expect[i] != NULL;
            if (ok)
            {
                memcpy(u->expect[i], g->expect, sizeof(g->expect));
            }
            u->expect_count[i] = g->expect_count;
            u->in_reference[i] = fits;
            if (!fits)
            {
                verdicts[i].result = GEN_INVALID;
                snprintf(verdicts[i].reason, BUSTER_GEN_REASON, "too large");
            }
        }
        const bool expected = quick && mode != GEN_INIT;
        ok = ok && gen_main_object(u) && (expected || gen_reference(u, !quick));
        if (ok)
        {
            memcpy(u->in_test, u->in_reference, sizeof(u->in_test));
            ok = gen_test_object(u);
            if (ok && !u->all_refused)
            {
                ok = gen_answers(u, "test", "195", &answers[2]);
                ok = ok && (expected ? gen_expected(u, &answers[0]) : gen_answers(u, "clang", "165", &answers[0]));
                ok = ok && (expected ? gen_expected(u, &answers[1]) : gen_answers(u, quick ? "clang" : "gcc", "90", &answers[1]));
            }
        }
        if (ok && (answers[0].status != 0 || answers[1].status != 0))
        {
            fprintf(stderr, "wf_gen: a reference program ended with status %d or %d\n", answers[0].status, answers[1].status);
            ok = false;
        }
        uint32_t last = count;
        for (uint32_t i = 0u; ok && i < count; i += 1u)
        {
            if (u->in_test[i])
            {
                gen_compare(u, i, &answers[0], &answers[1], &answers[2]);
                last = i;
            }
        }
        ok = ok && gen_compare_moved(u, &answers[0], &answers[1], &answers[2]);
        bool answered = last < count;
        for (uint32_t i = 0u; ok && i < count; i += 1u)
        {
            answered = answered && !(u->in_test[i] && answers[2].size[i] == -2);
        }
        if (ok && answered && answers[2].status != 0)
        {
            if (verdicts[last].result == GEN_RIGHT)
            {
                verdicts[last].result = GEN_CRASH;
                snprintf(verdicts[last].reason, BUSTER_GEN_REASON, "every case is answered, and the program ends with status %d", answers[2].status);
            }
            else
            {
                verdicts[last].unit_status = answers[2].status;
            }
        }
        for (uint32_t i = 0u; u != NULL && i < count; i += 1u)
        {
            free(u->lines[i]);
            free(u->expect[i]);
        }
        for (uint32_t i = 0u; answers != NULL && i < 3u; i += 1u)
        {
            free(answers[i].data);
        }
        free(answers);
        free(u);
        gen_delete(g);
    }
    return ok;
}

static bool gen_judge(const GenCfg* cfg, GenMode mode, const char* dir, bool quick, GenTape* tapes, uint32_t count, GenVerdict* verdicts)
{
    return gen_judge_ex(cfg, mode, dir, quick, cfg->first, cfg->last, tapes, count, verdicts);
}

// ---------------------------------------------------------------------------
// 7. Shrinking
// ---------------------------------------------------------------------------

// Shorter first, then smaller choices first.
static int gen_order(const GenTape* a, const GenTape* b)
{
    return a->count != b->count ? (a->count < b->count ? -1 : 1) : memcmp(a->draws, b->draws, a->count);
}

typedef struct GenShrink GenShrink;
struct GenShrink
{
    const GenCfg* cfg;
    GenMode mode;
    const char* dir;
    GenResult result; // a candidate must fail in the same way
    GenTape best;
    GenTape batch[BUSTER_GEN_UNIT];
    uint32_t batch_count;
    uint64_t* seen; // hashes of the tapes that were judged
    Gen* g;
    uint32_t judged;
    bool moved;
    char reason[BUSTER_GEN_REASON];
};

static int gen_order_tapes(const void* a, const void* b)
{
    return gen_order(a, b);
}

// Judges the batch. Its least candidate that fails, alone too, is the new best.
static void gen_flush(GenShrink* s)
{
    GenVerdict* const verdicts = calloc(BUSTER_GEN_UNIT, sizeof(GenVerdict));
    if (verdicts != NULL && s->batch_count > 0u && !s->moved)
    {
        qsort(s->batch, s->batch_count, sizeof(s->batch[0]), gen_order_tapes);
        const bool ok = gen_judge(s->cfg, s->mode, s->dir, true, s->batch, s->batch_count, verdicts);
        s->judged += s->batch_count;
        for (uint32_t i = 0u; ok && i < s->batch_count && !s->moved; i += 1u)
        {
            GenVerdict alone;
            if (verdicts[i].result == s->result && gen_judge(s->cfg, s->mode, s->dir, false, &s->batch[i], 1u, &alone) && alone.result == s->result)
            {
                s->best = s->batch[i];
                s->moved = true;
                memcpy(s->reason, alone.reason, sizeof(s->reason));
            }
        }
    }
    s->batch_count = 0u;
    free(verdicts);
}

// BEST with the choices from BEGIN to END replaced by COUNT choices from WITH, if that is a program less than BEST and new.
static void gen_try(GenShrink* s, uint32_t begin, uint32_t end, const uint8_t* with, uint32_t count)
{
    const GenTape* const best = &s->best;
    const uint32_t stop = end < best->count ? end : best->count;
    if (!s->moved && begin < best->count && begin + count + (best->count - stop) <= BUSTER_GEN_TAPE)
    {
        GenTape t;
        memset(&t, 0, sizeof(t));
        memcpy(t.draws, best->draws, begin);
        memcpy(t.draws + begin, with, count);
        memcpy(t.draws + begin + count, best->draws + stop, best->count - stop);
        t.count = begin + count + best->count - stop;
        if (gen_program(s->g, s->mode, &t, 0u) && gen_order(&t, best) < 0)
        {
            uint64_t hash = UINT64_C(0xcbf29ce484222325);
            for (uint32_t i = 0u; i < t.count; i += 1u)
            {
                hash = (hash ^ (t.draws[i] + 1u)) * UINT64_C(0x100000001b3);
            }
            hash |= 1u;
            uint32_t at = (uint32_t)(hash >> 32u) % BUSTER_GEN_SEEN;
            uint32_t probes = 0u;
            while (probes < 64u && s->seen[at] != 0u && s->seen[at] != hash)
            {
                at = (at + 1u) % BUSTER_GEN_SEEN;
                probes += 1u;
            }
            if (s->seen[at] != hash)
            {
                s->seen[at] = hash;
                s->batch[s->batch_count] = t;
                s->batch_count += 1u;
                if (s->batch_count == BUSTER_GEN_UNIT)
                {
                    gen_flush(s);
                }
            }
        }
    }
}

// Makes TAPE, which fails with RESULT alone, as small as edits of it that still fail can: a node removed or replaced by one inside
// it, runs of choices removed, single choices lowered. Every round's candidates go in units of BUSTER_GEN_UNIT cases, so a round takes
// a few compiles. It ends when no edit is a smaller failure.
static uint32_t gen_shrink(const GenCfg* cfg, GenMode mode, const char* dir, GenTape* tape, GenResult result, char reason[BUSTER_GEN_REASON])
{
    GenShrink* const s = calloc(1u, sizeof(GenShrink));
    uint64_t* const seen = calloc(BUSTER_GEN_SEEN, sizeof(uint64_t));
    GenSpan* const spans = malloc(BUSTER_GEN_SPANS * sizeof(GenSpan));
    uint32_t judged = 0u;
    if (s != NULL && seen != NULL && spans != NULL)
    {
        *s = (GenShrink){
            .cfg = cfg,
            .mode = mode,
            .dir = dir,
            .result = result,
            .best = *tape,
            .seen = seen,
            .g = gen_new(),
            .moved = true,
        };
        memcpy(s->reason, reason, BUSTER_GEN_REASON);
        while (s->moved)
        {
            static const uint8_t zeros[2];
            s->moved = false;
            (void)gen_program(s->g, mode, &s->best, 0u);
            const uint32_t span_count = s->g->span_count;
            memcpy(spans, s->g->spans, span_count * sizeof(GenSpan));
            for (uint32_t i = 0u; i < span_count; i += 1u)
            {
                const GenSpan outer = spans[i];
                gen_try(s, outer.begin, outer.end, zeros, 0u);
                gen_try(s, outer.begin, outer.end, zeros, 1u);
                gen_try(s, outer.begin, outer.end, zeros, 2u);
                for (uint32_t j = 0u; j < i; j += 1u)
                {
                    if (spans[j].begin >= outer.begin && spans[j].end <= outer.end && spans[j].end - spans[j].begin < outer.end - outer.begin)
                    {
                        const GenTape best = s->best;
                        gen_try(s, outer.begin, outer.end, best.draws + spans[j].begin, spans[j].end - spans[j].begin);
                    }
                }
            }
            gen_flush(s);
            for (uint32_t run = 16u; run > 0u; run /= 2u)
            {
                for (uint32_t i = 0u; i < s->best.count; i += 1u)
                {
                    gen_try(s, i, i + run, zeros, 0u);
                }
            }
            for (uint32_t i = 0u; i < s->best.count; i += 1u)
            {
                const uint8_t value = s->best.draws[i];
                for (uint8_t lower = 0u; lower < value; lower += 1u)
                {
                    gen_try(s, i, i + 1u, &lower, 1u);
                }
            }
            gen_flush(s);
        }
        *tape = s->best;
        memcpy(reason, s->reason, BUSTER_GEN_REASON);
        judged = s->judged;
        gen_delete(s->g);
    }
    free(spans);
    free(seen);
    free(s);
    return judged;
}

// ---------------------------------------------------------------------------
// 8. Runs
// ---------------------------------------------------------------------------

typedef struct GenCase GenCase;
struct GenCase
{
    GenVerdict verdict;
    GenTape tape; // of a failure, shrunk
    bool judged;
};

typedef struct GenKnown GenKnown;
struct GenKnown
{
    uint32_t number;
    char result[12];
    char issue[16];
    bool met;
};

// A failure has an issue. A case that clang and gcc leave out has none.
static bool gen_known_line(const GenKnown* k)
{
    const bool unqualified = strcmp(k->result, gen_result_names[GEN_INVALID]) == 0 || strcmp(k->result, gen_result_names[GEN_DISAGREE]) == 0;
    return unqualified ? strcmp(k->issue, "-") == 0 : k->issue[0] == '#';
}

// Reads the lines of KNOWN that are for the run's mode, or returns UINT32_MAX.
static uint32_t gen_read_known(const GenCfg* cfg, GenKnown* known)
{
    uint32_t count = 0u;
    FILE* const file = fopen(cfg->known, "r");
    char line[512];
    bool ok = file != NULL;
    while (ok && fgets(line, sizeof(line), file) != NULL)
    {
        char mode[8];
        GenKnown k = { 0 };
        if (line[0] != '/' && line[0] != '\n')
        {
            ok = sscanf(line, "%7[^\t]\t%u\t%11[^\t]\t%15s", mode, &k.number, k.result, k.issue) == 4 && gen_known_line(&k) && count < BUSTER_GEN_KNOWN;
            if (ok && strcmp(mode, gen_mode_names[cfg->mode]) == 0)
            {
                known[count] = k;
                count += 1u;
            }
        }
    }
    if (file != NULL)
    {
        (void)fclose(file);
    }
    if (!ok)
    {
        fprintf(stderr, "wf_gen: %s can't be read, or this line isn't MODE TAB CASE TAB RESULT TAB #ISSUE (- for invalid and disagree): %s\n", cfg->known, file != NULL ? line : "");
    }
    return ok ? count : UINT32_MAX;
}

static GenKnown* gen_find_known(GenKnown* known, uint32_t count, uint32_t number)
{
    GenKnown* found = NULL;
    for (uint32_t i = 0u; i < count && found == NULL; i += 1u)
    {
        found = known[i].number == number ? &known[i] : NULL;
    }
    return found;
}

// One job: judges units of cases until none is left (FAILURES NULL), or shrinks the cases in FAILURES.
static bool gen_job(const GenCfg* cfg, uint32_t job, GenCase* cases, uint32_t* next, const uint32_t* failures, uint32_t failure_count)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/job%u", cfg->dir, job);
    bool ok = mkdir(dir, 0755) == 0 || errno == EEXIST;
    const uint32_t unit = cfg->mode == GEN_LIMIT_V1 ? 1 : BUSTER_GEN_UNIT;
    const uint32_t total = failures != NULL ? failure_count : (cfg->last - cfg->first) / unit + 1;
    GenTape* const tapes = malloc(BUSTER_GEN_UNIT * sizeof(GenTape));
    GenVerdict* const verdicts = malloc(BUSTER_GEN_UNIT * sizeof(GenVerdict));
    ok = ok && tapes != NULL && verdicts != NULL;
    uint32_t at = __atomic_fetch_add(next, 1u, __ATOMIC_RELAXED);
    while (ok && at < total)
    {
        if (failures != NULL)
        {
            GenCase* const c = &cases[failures[at]];
            (void)gen_shrink(cfg, cfg->mode, dir, &c->tape, c->verdict.result, c->verdict.reason);
        }
        else
        {
            const uint32_t begin = at * unit;
            const uint32_t left = cfg->last - cfg->first + 1 - begin;
            const uint32_t count = left < unit ? left : unit;
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                gen_seed(&tapes[i], cfg->mode, cfg->first + begin + i);
                tapes[i].random ^= (uint64_t)cfg->search.seed << 40;
            }
            ok = gen_judge_ex(cfg, cfg->mode, dir, false, cfg->first + begin, cfg->first + begin + count - 1u, tapes, count, verdicts);
            for (uint32_t i = 0u; ok && i < count; i += 1u)
            {
                GenCase* const c = &cases[begin + i];
                c->verdict = verdicts[i];
                c->tape = tapes[i];
                if (gen_failed(verdicts[i].result) && verdicts[i].result != GEN_REFUSED && cfg->mode != GEN_LIMIT_V1)
                {
                    const int unit_status = verdicts[i].unit_status;
                    char saved_group[sizeof(verdicts[i].group_reason)];
                    memcpy(saved_group, verdicts[i].group_reason, sizeof(saved_group));
                    ok = gen_judge(cfg, cfg->mode, dir, false, &c->tape, 1u, &c->verdict);
                    if (ok && !gen_failed(c->verdict.result))
                    {
                        // Being right alone tells whose fault it is, not that the unit is right.
                        c->verdict.result = GEN_BESIDE;
                        snprintf(c->verdict.reason, BUSTER_GEN_REASON, "right alone; in the unit --cases %u..%u %s: %.120s", cfg->first + begin, cfg->first + begin + count - 1u,
                                 gen_result_names[verdicts[i].result], verdicts[i].reason);
                    }
                    c->verdict.unit_status = unit_status != 0 ? unit_status : c->verdict.unit_status; // either one fails the run
                    memcpy(c->verdict.group_reason, saved_group, sizeof(saved_group));
                }
                c->judged = ok;
            }
        }
        at = ok ? __atomic_fetch_add(next, 1u, __ATOMIC_RELAXED) : at;
    }
    if (!ok)
    {
        fprintf(stderr, "wf_gen: a unit's reference compile, link or files failed; see %s\n", dir);
    }
    free(tapes);
    free(verdicts);
    return ok;
}

static bool gen_jobs(const GenCfg* cfg, GenCase* cases, uint32_t* next, const uint32_t* failures, uint32_t failure_count)
{
    *next = 0u;
    uint32_t started = 0u;
    bool ok = true;
    (void)fflush(NULL);
    for (uint32_t job = 0u; job < cfg->jobs; job += 1u)
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            _exit(gen_job(cfg, job, cases, next, failures, failure_count) ? 0 : 1);
        }
        started += pid > 0 ? 1u : 0u;
        ok = ok && pid > 0;
    }
    for (uint32_t i = 0u; i < started; i += 1u)
    {
        int status = 0;
        ok = wait(&status) > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && ok;
    }
    return ok;
}

static void gen_print_program(GenMode mode, const GenTape* tape)
{
    Gen* const g = gen_new();
    GenTape copy = *tape;
    (void)gen_program(g, mode, &copy, 0u);
    if (mode == GEN_LIMIT_V1)
    {
        static const char* const pos_names[GEN_LIMIT_POSITIONS] = { "below", "at", "above" };
        const uint32_t entry = copy.draws[GEN_LIMIT_ENTRY] % GEN_LIMIT_COUNT;
        const uint32_t pos = copy.draws[GEN_LIMIT_POS] % GEN_LIMIT_POSITIONS;
        printf("    limit: %s (%s=%u)\n", gen_limit_registry[entry].name, pos_names[pos], gen_limit_count_for(entry, pos));
    }
    printf("    %s\n", g->text);
    gen_delete(g);
}

// Normalizes a compiler reason for cause-based matching by removing temporary source paths and line numbers.
static const char* gen_clean_reason(const char* reason)
{
    const char* out = reason;
    const char* const error = strstr(reason, ": error: ");
    const char* path = strstr(reason, "test.c:");
    if (path == NULL)
    {
        path = strstr(reason, "target.c:");
    }
    if (error != NULL && path != NULL && path < error)
    {
        out = error + 9;
    }
    return out;
}

static void gen_emit_events(const GenCfg* cfg, GenMode mode, const GenTape* tape, const GenVerdict* v)
{
    if (cfg->search.output != NULL)
    {
        const bool failed = gen_failed(v->result) || v->result == GEN_BESIDE || v->result == GEN_MODEL || (gen_needs_answer(mode, v->result) && !v->ref_crash);
        if (failed || v->ref_crash || v->unit_status != 0 || v->group_reason[0] != '\0')
        {
            Gen* const g = gen_new();
            GenTape copy = *tape;
            char token[BUSTER_GEN_TOKEN];
            char cause[32];
            (void)gen_program(g, mode, &copy, 0);
            gen_token(mode, tape, token);
            if (v->ref_crash)
            {
                const char* const ref_name = strncmp(v->reason, "gcc", 3) == 0 ? "gcc" : "clang";
                wf_search_event(&cfg->search, token, "reference", ref_name, v->reason, g->text);
            }
            if (failed)
            {
                snprintf(cause, sizeof(cause), "%s-O%u", gen_mode_names[mode], cfg->has_level ? cfg->level : 0);
                wf_search_event(&cfg->search, token, gen_result_names[v->result], cause, gen_clean_reason(v->reason), g->text);
            }
            if (v->unit_status != 0)
            {
                char msg[96];
                snprintf(cause, sizeof(cause), "%s-O%u-exit", gen_mode_names[mode], cfg->has_level ? cfg->level : 0);
                snprintf(msg, sizeof(msg), "program ended with status %d", v->unit_status);
                wf_search_event(&cfg->search, token, "crash", cause, msg, g->text);
            }
            if (v->group_reason[0] != '\0')
            {
                snprintf(cause, sizeof(cause), "%s-O%u-group", gen_mode_names[mode], cfg->has_level ? cfg->level : 0);
                wf_search_event(&cfg->search, token, "beside", cause, v->group_reason, g->text);
            }
            gen_delete(g);
        }
    }
}

// Prints the failures, one of each shrunk program with the cases that came to it, and the totals. True when nothing is unexpected.
static bool gen_report(const GenCfg* cfg, const GenCase* cases, uint32_t count, GenKnown* known, uint32_t known_count)
{
    uint32_t totals[GEN_RESULTS] = { 0u };
    uint32_t group_beside = 0u;
    uint32_t left_out = 0u;
    uint32_t listed = 0u;
    uint32_t unexpected = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const GenVerdict* const v = &cases[i].verdict;
        const uint32_t number = cfg->first + i;
        GenKnown* const k = gen_find_known(known, known_count, number);
        const bool failed = gen_failed(v->result) || v->result == GEN_BESIDE || v->result == GEN_MODEL;
        const bool unqualified = v->result == GEN_INVALID || v->result == GEN_DISAGREE;
        totals[v->result] += 1u;
        gen_emit_events(cfg, cfg->mode, &cases[i].tape, v);
        if (v->unit_status != 0)
        {
            unexpected += 1u;
            (void)fflush(stdout);
            fprintf(stderr, "the program of the unit that ends with case %u, or of that case alone, answered every case and ended with status %d\n", number, v->unit_status);
        }
        if (v->group_reason[0] != '\0')
        {
            group_beside += 1u;
            unexpected += 1u;
            if (!cfg->quiet)
            {
                printf("%s\t%u\tbeside\tgroup\n    %s\n", gen_mode_names[cfg->mode], number, v->group_reason);
            }
        }
        if (k != NULL)
        {
            k->met = true;
        }
        if (k != NULL && strcmp(k->result, gen_result_names[v->result]) == 0)
        {
            listed += failed ? 1u : 0u;
            left_out += failed ? 0u : 1u;
        }
        else if (k != NULL)
        {
            unexpected += 1u;
            (void)fflush(stdout);
            fprintf(stderr, "case %u is listed as %s (%s) and is %s: update %s\n", number, k->result, k->issue, gen_result_names[v->result], cfg->known);
        }
        else if (failed || gen_needs_answer(cfg->mode, v->result) || (unqualified && cfg->known != NULL))
        {
            unexpected += 1u;
            uint32_t first = 0u;
            while (first < i && !(cases[first].verdict.result == v->result && gen_find_known(known, known_count, cfg->first + first) == NULL && gen_order(&cases[first].tape, &cases[i].tape) == 0))
            {
                first += 1u;
            }
            char token[BUSTER_GEN_TOKEN];
            gen_token(cfg->mode, &cases[i].tape, token);
            if (!cfg->quiet)
            {
                printf("%s\t%u\t%s\t%s\n", gen_mode_names[cfg->mode], number, gen_result_names[v->result], token);
            }
            if (!cfg->quiet && first == i)
            {
                printf("    %s\n", v->reason);
                gen_print_program(cfg->mode, &cases[i].tape);
            }
        }
    }
    for (uint32_t i = 0u; i < known_count; i += 1u)
    {
        if (!known[i].met)
        {
            unexpected += 1u;
            fprintf(stderr, "case %u is listed (%s) and isn't in the run\n", known[i].number, known[i].issue);
        }
    }
    const uint32_t completed = totals[GEN_RIGHT] + totals[GEN_WRONG] + totals[GEN_BESIDE];
    const uint32_t references = count - totals[GEN_INVALID];
    wf_search_total(&cfg->search, count, completed);
    printf("wf_gen %s: %u cases; clang and gcc completed %u and agree on %u; the compiler under test completed %u: %u right, %u wrong; %u crashed, %u refused\n", gen_mode_names[cfg->mode], count, references,
           references - totals[GEN_DISAGREE], completed, totals[GEN_RIGHT], totals[GEN_WRONG], totals[GEN_CRASH], totals[GEN_REFUSED]);
    printf("wf_gen %s: %u failures and %u left-out cases are listed; %u failed only beside others; %u unexpected\n", gen_mode_names[cfg->mode], listed, left_out, totals[GEN_BESIDE] + group_beside, unexpected);
    const bool enough = completed >= (count + 1u) / 2u;
    if (!enough)
    {
        fprintf(stderr, "wf_gen %s: FAIL: fewer than half of the cases were compared\n", gen_mode_names[cfg->mode]);
    }
    return unexpected == 0u && enough;
}

// Judges the configured cases. CASES, if given, gets a copy of the results.
static bool gen_run(const GenCfg* cfg, GenCase* copy)
{
    const uint32_t count = cfg->last - cfg->first + 1u;
    const size_t bytes = (size_t)count * sizeof(GenCase) + sizeof(uint32_t);
    GenKnown* const known = calloc(BUSTER_GEN_KNOWN, sizeof(GenKnown));
    uint32_t* const failures = malloc(count * sizeof(uint32_t));
    GenCase* const cases = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    const uint32_t known_count = cfg->known != NULL && known != NULL ? gen_read_known(cfg, known) : 0u;
    bool ok = known != NULL && failures != NULL && cases != MAP_FAILED && known_count != UINT32_MAX;
    if (ok)
    {
        uint32_t* const next = (uint32_t*)(void*)(cases + count);
        ok = gen_jobs(cfg, cases, next, NULL, 0u);
        uint32_t failure_count = 0u;
        for (uint32_t i = 0u; ok && i < count; i += 1u)
        {
            const GenKnown* const k = gen_find_known(known, known_count, cfg->first + i);
            if (gen_failed(cases[i].verdict.result) && (k == NULL || strcmp(k->result, gen_result_names[cases[i].verdict.result]) != 0))
            {
                failures[failure_count] = i;
                failure_count += 1u;
            }
            ok = cases[i].judged;
        }
        ok = ok && (cfg->shrink == 0u || failure_count == 0u || gen_jobs(cfg, cases, next, failures, failure_count < cfg->shrink ? failure_count : cfg->shrink));
        ok = ok && gen_report(cfg, cases, count, known, known_count);
        if (copy != NULL)
        {
            memcpy(copy, cases, count * sizeof(GenCase));
        }
    }
    if (cases != MAP_FAILED)
    {
        (void)munmap(cases, bytes);
    }
    free(failures);
    free(known);
    return ok;
}

static bool gen_replay(const GenCfg* cfg)
{
    GenTape tape;
    GenMode mode = GEN_INIT;
    GenVerdict verdict = { 0 };
    bool ok = gen_parse_token(cfg->token, &mode, &tape);
    if (!ok)
    {
        fprintf(stderr, "wf_gen: %s is no token\n", cfg->token);
    }
    else
    {
        gen_print_program(mode, &tape);
        ok = gen_judge(cfg, mode, cfg->dir, false, &tape, 1u, &verdict);
        if (ok && cfg->replay_shrink && gen_failed(verdict.result))
        {
            (void)gen_shrink(cfg, mode, cfg->dir, &tape, verdict.result, verdict.reason);
            ok = gen_judge(cfg, mode, cfg->dir, false, &tape, 1u, &verdict);
            if (ok)
            {
                char shrunk_token[BUSTER_GEN_TOKEN];
                gen_token(mode, &tape, shrunk_token);
                printf("shrunk: %s\n", shrunk_token);
                gen_print_program(mode, &tape);
            }
        }
        if (ok)
        {
            gen_emit_events(cfg, mode, &tape, &verdict);
            wf_search_total(&cfg->search, 1, verdict.result == GEN_RIGHT || verdict.result == GEN_WRONG ? 1 : 0);
        }
        printf("%s%s%s\n", ok ? gen_result_names[verdict.result] : "a reference compile, link or file failed", verdict.reason[0] != '\0' ? ": " : "", verdict.reason);
        ok = ok && verdict.result == GEN_RIGHT;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 9. The faulty compiler and the self-test
// ---------------------------------------------------------------------------

typedef struct GenFault GenFault;
struct GenFault
{
    const char* name;
    GenMode mode;
    const char* find; // the text that the faulty compiler reads as `replace`; with no `replace` it refuses the unit
    const char* replace;
    GenResult result;
    uint32_t longest; // the choices that a shrunk failure can have at most
    uint32_t cases;
    bool lists; // also run with a list of known failures
    bool batch; // planted only in a unit of several cases
    bool unlistable; // the run fails with each failure listed too
    uint32_t first; // 0 means 1
};

static const GenFault gen_faults[] = {
    { "sound", GEN_INIT, NULL, NULL, GEN_RIGHT, 0u, 200u, false, false, false, 1 },
    { "sound", GEN_EXPR, NULL, NULL, GEN_RIGHT, 0u, 200u, false, false, false, 1 },
    { "character", GEN_INIT, "'a'", "'b'", GEN_WRONG, 20u, 30u, true, false, false, 1 },
    { "string", GEN_INIT, "\"x\" \"yz\"", NULL, GEN_REFUSED, 20u, 40u, false, false, false, 1 },
    { "or", GEN_EXPR, " | ", " & ", GEN_WRONG, 20u, 100u, false, false, false, 1 },
    { "sound", GEN_WIDE, NULL, NULL, GEN_RIGHT, 0u, 400u, false, false, false, 1 },
    { "sound", GEN_SCOPE_V1, NULL, NULL, GEN_RIGHT, 0, GEN_SCOPE_CASES, false, false, false, 1 },
    { "outer", GEN_SCOPE_V1, "T x = 3 * step; trace = trace * 10 + x;", "T x = 3 * step; trace = trace * 10 + *outer;", GEN_WRONG, 1, 4, false, false, false, 1 },
    { "restart", GEN_SCOPE_V1, "n += 2 * step;", "n = 2 * step;", GEN_WRONG, 2, 16, false, false, false, 1 },
    { "sound", GEN_PP_V1, NULL, NULL, GEN_RIGHT, 0, GEN_PP_CASES, false, false, false, 1 },
    { "pp-rescan", GEN_PP_V1, "PP_H(PP_H(", "PP_H((", GEN_WRONG, 1, 9, false, false, false, 1 },
    { "pp-paste", GEN_PP_V1, "PP_CAT(v_, PP_RAW)", "PP_CAT(v_, PP_EXP)", GEN_WRONG, 1, 9, false, false, false, 1 },
    { "pp-space", GEN_PP_V1, "/**/", "", GEN_WRONG, 1, 9, false, false, false, 1 },
    { "sound", GEN_BATCH_V1, NULL, NULL, GEN_RIGHT, 0, GEN_BATCH_CASES, false, false, false, 1 },
    { "batch-noop", GEN_BATCH_V1, NULL, NULL, GEN_RIGHT, 0, 24, false, false, false, 1 },
    { "batch-last-only", GEN_BATCH_V1, NULL, NULL, GEN_WRONG, 1, 24, false, false, false, 1 },
    { "batch-macro", GEN_BATCH_V1, NULL, NULL, GEN_WRONG, 1, 24, false, false, false, 1 },
    { "batch-hdr", GEN_BATCH_V1, NULL, NULL, GEN_WRONG, 1, 24, false, false, false, 1 },
    { "batch-pack", GEN_BATCH_V1, NULL, NULL, GEN_WRONG, 1, 24, false, false, false, 1 },
    { "batch-flag", GEN_BATCH_V1, NULL, NULL, GEN_WRONG, 2, 24, false, false, false, 1 },
    { "batch-obj", GEN_BATCH_V1, NULL, NULL, GEN_WRONG, 1, 24, false, false, false, 1 },
    { "sound", GEN_NUM_V1, NULL, NULL, GEN_RIGHT, 0, GEN_NUM_CASES, false, false, false, 1 },
    { "num-int-obo", GEN_NUM_V1, "-2147483647 - 1", "-2147483647", GEN_WRONG, 2, 112, false, false, false, 1 },
    { "num-fp-mid", GEN_NUM_V1, "0x1.000001p0f", "0x1.000002p0f", GEN_WRONG, 1, 112, false, false, false, 1 },
    { "num-dec-mid", GEN_NUM_V1, "1.00000000000000011102230246251565404236316680908203125;", "1.0000000000000002220446049250313080847263336181640625;", GEN_WRONG, 2, 112, false, false, false, 1 },
    { "num-rt-obo", GEN_NUM_V1, "volatile long nb = 2147483647L; T nv = nb + 1L;", "volatile long nb = 2147483647L; T nv = nb;", GEN_WRONG, 3, 224, false, false, false, 1 },
    { "num-hash-col", GEN_NUM_V1, "static const T nc = (unsigned short)1;", "static const T nc = (unsigned short)33536;", GEN_WRONG, 2, 112, false, false, false, 1 },
    { "limit-sound", GEN_LIMIT_V1, NULL, NULL, GEN_RIGHT, 0, GEN_LIMIT_COUNT * GEN_LIMIT_POSITIONS, false, false, false, 1 },
    { "limit-obo-tight", GEN_LIMIT_V1, NULL, NULL, GEN_REFUSED, 2, 3, false, false, false, 35 },
    { "limit-obo-loose", GEN_LIMIT_V1, NULL, NULL, GEN_WRONG, 2, 3, false, false, false, 65 },
    { "limit-obo-cli", GEN_LIMIT_V1, NULL, NULL, GEN_WRONG, 2, 3, false, false, false, 91 },
    { "limit-obo-diag", GEN_LIMIT_V1, NULL, NULL, GEN_WRONG, 2, 3, false, false, false, 75 },
    { "limit-obo-wrap", GEN_LIMIT_V1, NULL, NULL, GEN_WRONG, 2, 3, false, false, false, 41 },
    { "wide and", GEN_WIDE, " & ", " | ", GEN_WRONG, 24u, 200u, false, false, false, 1 },
    { "trap", GEN_EXPR, " ^ ", " ^ *(volatile int *)0 ^ ", GEN_CRASH, 20u, 40u, false, false, false, 1 },
    // Right, with everything at other addresses than in clang's program. gen_check_moved has more of it.
    { "moved", GEN_INIT, "unsigned long f0(", "__attribute__((used)) static const char moved[20000] = { 1 }; unsigned long f0(", GEN_RIGHT, 0u, 30u, false, false, false, 1 },
    { "array", GEN_INIT, " = ga, ", " = ga + 1, ", GEN_WRONG, 0u, 2000u, false, false, false, 1 },
    { "batch", GEN_INIT, "'a'", "'b'", GEN_BESIDE, 0u, 30u, true, true, false, 1 },
    { "exit", GEN_EXPR, "unsigned long f0(", "void _exit(int); __attribute__((destructor)) static void ends(void) { _exit(3); } unsigned long f0(", GEN_CRASH, 0u, 4u, false, false, false, 1 },
    // Its only case is wrong, and the program ends with 3.
    { "wrong and exit", GEN_EXPR, "unsigned long f0(unsigned char *out) {",
      "void _exit(int); __attribute__((destructor)) static void ends(void) { _exit(3); } static void *wrong(void *o, const void *p, size_t n) { memcpy(o, p, n); *(char *)o ^= 1; return o; } "
      "unsigned long f0(unsigned char *out) { void *(*memcpy)(void *, const void *, size_t) = wrong;",
      GEN_WRONG, 0u, 1u, true, false, true, 1 },
    // The first of two cases is wrong, and the program ends with 3 only where that case is alone.
    { "wrong, and exit alone", GEN_EXPR, "unsigned long f0(unsigned char *out) {",
      "void _exit(int); extern __attribute__((weak)) unsigned long f1(unsigned char *); __attribute__((destructor)) static void ends(void) { if (!f1) _exit(3); } static void *wrong(void *o, const void *p, size_t n) { memcpy(o, p, n); *(char *)o ^= 1; return o; } "
      "unsigned long f0(unsigned char *out) { void *(*memcpy)(void *, const void *, size_t) = wrong;",
      GEN_WRONG, 0u, 2u, true, false, true, 1 },
    { "everything", GEN_EXPR, "f", NULL, GEN_REFUSED, 0u, 8u, false, false, false, 1 }, // the run must fail for want of results
};

static bool gen_faulty_takes_operand(const char* a)
{
    return strcmp(a, "-I") == 0 || strcmp(a, "-iquote") == 0 || strcmp(a, "-isystem") == 0 ||
           strcmp(a, "-idirafter") == 0 || strcmp(a, "-include") == 0 || strcmp(a, "-o") == 0 ||
           strcmp(a, "-MT") == 0 || strcmp(a, "-D") == 0 || strcmp(a, "-U") == 0;
}

// Stand-in compiler for limit-v1: enforces the 32 registered limits structurally via gen_limit_standin_check.
static int gen_faulty_limit_cc(int argc, char** argv)
{
    const char* const name = argv[2];
    const char* const clang = argv[3];
    char* flags[384];
    uint32_t flag_count = 0;
    const char* in_path = NULL;
    const char* out_path = NULL;
    for (int i = 4; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "-c") != 0)
        {
            if (strcmp(a, "-o") == 0 && i + 1 < argc)
            {
                out_path = argv[i + 1];
                i += 1;
            }
            else if (gen_faulty_takes_operand(a) && i + 1 < argc && flag_count + 2 < BUSTER_GEN_COUNT(flags))
            {
                flags[flag_count++] = argv[i];
                flags[flag_count++] = argv[i + 1];
                i += 1;
            }
            else if (a[0] == '-' && flag_count + 1 < BUSTER_GEN_COUNT(flags))
            {
                flags[flag_count++] = argv[i];
            }
            else if (a[0] != '-' && in_path == NULL)
            {
                in_path = a;
            }
        }
    }
    int status = 2;
    char diag[256] = "";
    bool wrap_brace = false;
    if (in_path != NULL && out_path != NULL)
    {
        if (gen_limit_standin_check(name, argc - 4, argv + 4, in_path, diag, sizeof(diag), &wrap_brace))
        {
            fprintf(stderr, "%s:1:1: %s\n", in_path, diag);
            status = 1;
        }
        else
        {
            char tmp_path[PATH_MAX];
            const char* compile_in = in_path;
            bool ok = true;
            if (wrap_brace)
            {
                size_t bytes = 0;
                char* const text = gen_read(in_path, &bytes);
                const char* const hit = text != NULL ? strstr(text, "a += 1;") : NULL;
                snprintf(tmp_path, sizeof(tmp_path), "%s.fault.c", out_path);
                FILE* const f = hit != NULL ? fopen(tmp_path, "w") : NULL;
                ok = f != NULL;
                if (ok)
                {
                    (void)fwrite(text, 1, (size_t)(hit - text), f);
                    fputs("a += 0;", f);
                    fputs(hit + 7, f);
                    ok = fclose(f) == 0;
                    compile_in = tmp_path;
                }
                free(text);
            }
            if (ok)
            {
                char* cmd[400];
                uint32_t n = 0;
                cmd[n++] = (char*)clang;
                cmd[n++] = "-std=gnu17";
                cmd[n++] = "-w";
                for (uint32_t i = 0; i < flag_count; i += 1)
                {
                    cmd[n++] = flags[i];
                }
                cmd[n++] = "-c";
                cmd[n++] = (char*)compile_in;
                cmd[n++] = "-o";
                cmd[n++] = (char*)out_path;
                cmd[n] = NULL;
                status = gen_exec(cmd, "/dev/null", "/dev/null", BUSTER_GEN_SECONDS);
            }
            else
            {
                status = 1;
            }
        }
    }
    return status;
}

// Stand-in compiler for batch-v1: compiles alone unmodified, and leaks state only after a predecessor unit.
static int gen_faulty_batch_cc(int argc, char** argv)
{
    const char* const name = argv[2];
    const char* const clang = argv[3];
    char* flags[48];
    uint32_t flag_count = 0;
    const char* inputs[4] = { NULL };
    uint32_t in_count = 0;
    const char* out_path = NULL;
    bool has_drop_def = false;
    bool has_drop_undef = false;
    bool has_cli_def = false;
    bool has_md = false;
    for (int i = 4; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "-c") != 0)
        {
            if (strcmp(a, "-o") == 0 && i + 1 < argc)
            {
                out_path = argv[i + 1];
                i += 1;
            }
            else if (gen_faulty_takes_operand(a) && i + 1 < argc && flag_count + 2 < 48)
            {
                flags[flag_count++] = argv[i];
                flags[flag_count++] = argv[i + 1];
                i += 1;
            }
            else if (a[0] == '-' && flag_count + 1 < 48)
            {
                has_drop_def = has_drop_def || strncmp(a, "-DBATCH_DROP=", 13) == 0;
                has_drop_undef = has_drop_undef || strcmp(a, "-UBATCH_DROP") == 0;
                has_cli_def = has_cli_def || strncmp(a, "-DBATCH_CLI=", 12) == 0;
                has_md = has_md || strcmp(a, "-MD") == 0;
                flags[flag_count++] = argv[i];
            }
            else if (a[0] != '-' && in_count < 4)
            {
                inputs[in_count++] = a;
            }
        }
    }
    int status = 2;
    if (in_count == 1)
    {
        if (strcmp(name, "batch-flag") == 0 && out_path != NULL)
        {
            if (has_drop_def)
            {
                (void)gen_batch_write_file(".wf_leaked_drop", "1\n");
            }
            else
            {
                (void)unlink(".wf_leaked_drop");
            }
        }
        bool refuse_single = false;
        if (out_path == NULL && (strcmp(name, "batch-group-mix") == 0 || strcmp(name, "batch-group-both-refuse") == 0))
        {
            size_t len = 0;
            char* const text = gen_read(inputs[0], &len);
            if (text != NULL && strstr(text, " f1(") == NULL)
            {
                refuse_single = strcmp(name, "batch-group-mix") == 0
                    ? strstr(text, "typedef signed char T;") != NULL
                    : (!has_cli_def && strstr(text, "batch_sc0_probe()") != NULL);
            }
            free(text);
        }
        if (refuse_single)
        {
            fprintf(stderr, "%s:1:1: error: planted singleton refusal\n", inputs[0]);
            status = 1;
        }
        else
        {
            char* cmd[64];
            uint32_t n = 0;
            cmd[n++] = (char*)clang;
            cmd[n++] = "-w";
            for (uint32_t i = 0; i < flag_count; i += 1)
            {
                cmd[n++] = flags[i];
            }
            cmd[n++] = "-c";
            cmd[n++] = (char*)inputs[0];
            if (out_path != NULL)
            {
                cmd[n++] = "-o";
                cmd[n++] = (char*)out_path;
            }
            cmd[n] = NULL;
            status = gen_exec(cmd, "/dev/null", "/dev/null", BUSTER_GEN_SECONDS);
        }
    }
    else if (in_count == 2)
    {
        if (strcmp(name, "batch-last-only") == 0)
        {
            status = 0;
        }
        else
        {
            char* pre_cmd[64];
            uint32_t pn = 0;
            pre_cmd[pn++] = (char*)clang;
            pre_cmd[pn++] = "-w";
            for (uint32_t i = 0; i < flag_count; i += 1)
            {
                pre_cmd[pn++] = flags[i];
            }
            pre_cmd[pn++] = "-c";
            pre_cmd[pn++] = (char*)inputs[0];
            pre_cmd[pn] = NULL;
            status = gen_exec(pre_cmd, "/dev/null", "/dev/null", BUSTER_GEN_SECONDS);
        }
        if (status == 0)
        {
            size_t pre_len = 0;
            size_t tgt_len = 0;
            char* const pre_text = gen_read(inputs[0], &pre_len);
            char* const tgt_text = gen_read(inputs[1], &tgt_len);
            const size_t leak_cap = tgt_len + 1024;
            char* const leak_buf = malloc(leak_cap);
            const bool text_leaked = pre_text != NULL && tgt_text != NULL && leak_buf != NULL &&
                                     gen_batch_inject_leak(name, pre_text, tgt_text, leak_buf, leak_cap);
            const bool flag_leaked = strcmp(name, "batch-flag") == 0 && has_drop_undef && access(".wf_leaked_drop", F_OK) == 0;
            (void)unlink(".wf_leaked_drop");
            bool replaced = false;
            if (text_leaked)
            {
                replaced = gen_batch_write_file(inputs[1], leak_buf);
                status = replaced ? 0 : 1;
            }
            if (status == 0)
            {
                char* tgt_cmd[64];
                uint32_t tn = 0;
                tgt_cmd[tn++] = (char*)clang;
                tgt_cmd[tn++] = "-w";
                for (uint32_t i = 0; i < flag_count; i += 1)
                {
                    tgt_cmd[tn++] = flags[i];
                }
                if (flag_leaked)
                {
                    tgt_cmd[tn++] = "-DBATCH_DROP=77";
                }
                tgt_cmd[tn++] = "-c";
                tgt_cmd[tn++] = (char*)inputs[1];
                tgt_cmd[tn] = NULL;
                status = gen_exec(tgt_cmd, "/dev/null", "/dev/null", BUSTER_GEN_SECONDS);
                if (status == 0 && strcmp(name, "batch-group-dep") == 0 && has_md && tgt_text != NULL &&
                    strstr(tgt_text, " f1(") == NULL && strstr(tgt_text, "batch_sc0_probe()") != NULL &&
                    strstr(tgt_text, "typedef signed char T;") != NULL)
                {
                    FILE* const df = fopen("target.d", "a");
                    if (df != NULL)
                    {
                        fputs("\n# planted-dep-leak\n", df);
                        status = fclose(df) == 0 ? 0 : 1;
                    }
                    else
                    {
                        status = 1;
                    }
                }
            }
            if (replaced && tgt_text != NULL)
            {
                status = gen_batch_write_file(inputs[1], tgt_text) ? status : 1;
            }
            free(leak_buf);
            free(tgt_text);
            free(pre_text);
        }
    }
    return status;
}

// `fault NAME CLANG -c SOURCE -o OBJECT`: clang on SOURCE with the fault's text replaced.
static int gen_faulty_cc(int argc, char** argv)
{
    int status = 2;
    if (argc >= 5 && strncmp(argv[2], "limit-", 6) == 0)
    {
        status = gen_faulty_limit_cc(argc, argv);
    }
    else if (argc >= 5 && (strncmp(argv[2], "batch-", 6) == 0 || (strcmp(argv[2], "sound") == 0 && argc != 8)))
    {
        status = gen_faulty_batch_cc(argc, argv);
    }
    else
    {
        const GenFault* fault = NULL;
        for (uint32_t i = 0u; argc == 8 && i < BUSTER_GEN_COUNT(gen_faults); i += 1u)
        {
            fault = strcmp(argv[2], gen_faults[i].name) == 0 ? &gen_faults[i] : fault;
        }
        size_t bytes = 0u;
        char* const source = fault != NULL ? gen_read(argv[5], &bytes) : NULL;
        const char* const cases = source != NULL ? strchr(source, '\n') : NULL; // the line before them is the prelude
        uint32_t units = 0u; // lines with a case
        for (const char* line = cases; line != NULL && line[0] != '\0'; line = strchr(line + 1, '\n'))
        {
            units += line[1] != '\n' && line[1] != '\0' ? 1u : 0u;
        }
        const bool planted = fault != NULL && fault->find != NULL && (!fault->batch || units > 1u);
        if (cases != NULL && planted && fault->replace == NULL && strstr(cases, fault->find) != NULL)
        {
            fprintf(stderr, "a planted refusal\n");
            status = 1;
        }
        else if (cases != NULL)
        {
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "%s.fault.c", argv[7]);
            FILE* const file = fopen(path, "w");
            const char* at = cases;
            if (file != NULL)
            {
                (void)fwrite(source, 1u, (size_t)(cases - source), file);
                const char* hit = planted && fault->replace != NULL ? strstr(at, fault->find) : NULL;
                while (hit != NULL)
                {
                    (void)fwrite(at, 1u, (size_t)(hit - at), file);
                    fputs(fault->replace, file);
                    at = hit + strlen(fault->find);
                    hit = strstr(at, fault->find);
                }
                fputs(at, file);
                (void)fclose(file);
                char* const clang[] = { argv[3], "-std=gnu17", "-w", "-c", path, "-o", argv[7], NULL };
                status = gen_exec(clang, "/dev/null", "/dev/null", BUSTER_GEN_SECONDS);
            }
        }
        free(source);
    }
    return status;
}

// Runs CFG quietly with the fault INDEX planted, and checks what the run finds.
static bool gen_check_fault(GenCfg cfg, uint32_t index)
{
    const GenFault* const fault = &gen_faults[index];
    const uint32_t count = fault->cases;
    GenCase* const cases = calloc(count, sizeof(GenCase));
    cfg.wf_cc = cfg.self;
    cfg.wf_args[0] = "fault";
    cfg.wf_args[1] = fault->name;
    cfg.wf_args[2] = cfg.clang;
    cfg.wf_arg_count = 3u;
    cfg.mode = fault->mode;
    cfg.first = fault->first != 0 ? fault->first : 1;
    cfg.last = cfg.first + count - 1;
    cfg.known = NULL;
    cfg.quiet = true;
    cfg.shrink = fault->longest > 0u ? 3u : 0u;
    const bool passed = cases != NULL && gen_run(&cfg, cases);
    uint32_t found = 0u;
    uint32_t hits = 0u;
    uint32_t model = 0u;
    uint32_t longest = 0u;
    for (uint32_t i = 0u; cases != NULL && i < count; i += 1u)
    {
        const GenResult result = cases[i].verdict.result;
        const bool hit = gen_failed(result) || result == GEN_BESIDE;
        hits += hit ? 1u : 0u;
        found += hit && result == fault->result ? 1u : 0u;
        model += result == GEN_MODEL ? 1u : 0u;
        longest = hit && hits <= cfg.shrink && cases[i].tape.count > longest ? cases[i].tape.count : longest;
    }
    bool ok = passed == (fault->result == GEN_RIGHT) && model == 0u && (found > 0u) == (fault->result != GEN_RIGHT);
    ok = ok && (fault->longest == 0u || longest <= fault->longest);
    if ((fault->mode == GEN_SCOPE_V1 || fault->mode == GEN_PP_V1) && fault->result == GEN_WRONG)
    {
        ok = ok && found == 1;
        for (uint32_t i = 0; ok && i < count; i += 1)
        {
            const GenResult result = cases[i].verdict.result;
            ok = result == GEN_RIGHT || result == GEN_WRONG;
        }
    }
    else if (fault->mode == GEN_BATCH_V1 && fault->result == GEN_WRONG)
    {
        const bool last_only = strcmp(fault->name, "batch-last-only") == 0;
        const uint32_t want_found = last_only ? 24 : (strcmp(fault->name, "batch-flag") == 0 ? 6 : 4);
        const char* const want_tok = last_only || strcmp(fault->name, "batch-macro") == 0 ? "batch-v1:" :
                                     strcmp(fault->name, "batch-hdr") == 0 ? "batch-v1:1" :
                                     strcmp(fault->name, "batch-pack") == 0 ? "batch-v1:4" :
                                     strcmp(fault->name, "batch-flag") == 0 ? "batch-v1:01" : "batch-v1:5";
        const char* const want_msg = last_only ? "missing or invalid predecessor object" : "batch object differs from alone";
        ok = ok && found == want_found;
        for (uint32_t i = 0; ok && i < count; i += 1)
        {
            const GenResult result = cases[i].verdict.result;
            ok = result == GEN_RIGHT || result == GEN_WRONG;
        }
        if (ok)
        {
            uint32_t checked = 0;
            for (uint32_t i = 0; ok && i < count && checked < cfg.shrink; i += 1)
            {
                if (cases[i].verdict.result == GEN_WRONG)
                {
                    char tok[BUSTER_GEN_TOKEN];
                    gen_token(GEN_BATCH_V1, &cases[i].tape, tok);
                    ok = strcmp(tok, want_tok) == 0 && strstr(cases[i].verdict.reason, want_msg) != NULL;
                    checked += 1;
                }
            }
            // Replay the shrunk token: must reproduce under the leaking compiler and pass under the sound compiler.
            GenCfg rep = cfg;
            rep.token = want_tok;
            rep.replay_shrink = false;
            ok = ok && !gen_replay(&rep);
            rep.wf_args[1] = "sound";
            ok = ok && gen_replay(&rep);
        }
    }
    else if ((fault->mode == GEN_NUM_V1 || fault->mode == GEN_LIMIT_V1) && fault->result != GEN_RIGHT)
    {
        const bool is_num = fault->mode == GEN_NUM_V1;
        const char* const want_tok = strcmp(fault->name, "num-int-obo") == 0 ? "num-v1:03" :
                                     strcmp(fault->name, "num-fp-mid") == 0 ? "num-v1:9" :
                                     strcmp(fault->name, "num-dec-mid") == 0 ? "num-v1:a3" :
                                     strcmp(fault->name, "num-rt-obo") == 0 ? "num-v1:171" :
                                     strcmp(fault->name, "num-hash-col") == 0 ? "num-v1:71" :
                                     strcmp(fault->name, "limit-obo-tight") == 0 ? "limit-v1:31" :
                                     strcmp(fault->name, "limit-obo-loose") == 0 ? "limit-v1:02" :
                                     strcmp(fault->name, "limit-obo-cli") == 0 ? "limit-v1:r2" :
                                     strcmp(fault->name, "limit-obo-diag") == 0 ? "limit-v1:b2" : "limit-v1:91";
        const char* const nonmin_tok = strcmp(fault->name, "num-int-obo") == 0 ? "num-v1:030115" :
                                       strcmp(fault->name, "num-fp-mid") == 0 ? "num-v1:900115" :
                                       strcmp(fault->name, "num-dec-mid") == 0 ? "num-v1:a30115" :
                                       strcmp(fault->name, "num-rt-obo") == 0 ? "num-v1:171115" :
                                       strcmp(fault->name, "num-hash-col") == 0 ? "num-v1:710115" :
                                       strcmp(fault->name, "limit-obo-tight") == 0 ? "limit-v1:31115" :
                                       strcmp(fault->name, "limit-obo-loose") == 0 ? "limit-v1:02115" :
                                       strcmp(fault->name, "limit-obo-cli") == 0 ? "limit-v1:r2115" :
                                       strcmp(fault->name, "limit-obo-diag") == 0 ? "limit-v1:b2115" : "limit-v1:91115";
        ok = ok && found == 1;
        for (uint32_t i = 0; ok && i < count; i += 1)
        {
            const GenResult result = cases[i].verdict.result;
            ok = result == GEN_RIGHT || result == fault->result;
            if (ok && result == fault->result)
            {
                char tok[BUSTER_GEN_TOKEN];
                gen_token(fault->mode, &cases[i].tape, tok);
                ok = strcmp(tok, want_tok) == 0;
            }
        }
        if (ok)
        {
            // Prove a non-minimal token shrinks to WANT_TOK, fails under the planted fault, and passes under sound.
            GenTape nonmin;
            GenMode parsed_mode = GEN_INIT;
            char shrunk_tok[BUSTER_GEN_TOKEN];
            char reason[BUSTER_GEN_REASON] = "";
            ok = gen_parse_token(nonmin_tok, &parsed_mode, &nonmin) && parsed_mode == fault->mode;
            if (ok)
            {
                (void)gen_shrink(&cfg, fault->mode, cfg.dir, &nonmin, fault->result, reason);
                gen_token(fault->mode, &nonmin, shrunk_tok);
                ok = strcmp(shrunk_tok, want_tok) == 0;
            }
            GenCfg rep = cfg;
            rep.token = want_tok;
            rep.replay_shrink = false;
            ok = ok && !gen_replay(&rep);
            if (ok && !is_num)
            {
                const char* const neighbor_tok = strcmp(fault->name, "limit-obo-tight") == 0 ? "limit-v1:3" :
                                                 strcmp(fault->name, "limit-obo-loose") == 0 ? "limit-v1:01" :
                                                 strcmp(fault->name, "limit-obo-cli") == 0 ? "limit-v1:r1" :
                                                 strcmp(fault->name, "limit-obo-diag") == 0 ? "limit-v1:b1" : "limit-v1:9";
                rep.token = neighbor_tok;
                ok = gen_replay(&rep);
                rep.token = want_tok;
            }
            rep.wf_args[1] = is_num ? "sound" : "limit-sound";
            ok = ok && gen_replay(&rep);
        }
    }
    printf("  %s %s: %u found, the longest of %u choices: %s\n", gen_mode_names[fault->mode], fault->name, found, longest, ok ? "PASS" : "FAIL");

    // The list of known failures: a run with each failure listed passes, and with a right case listed it doesn't.
    if (ok && fault->lists)
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/known.tsv", cfg.dir);
        for (uint32_t extra = 0u; ok && extra < 2u; extra += 1u)
        {
            FILE* const file = fopen(path, "w");
            bool spare = extra == 1u;
            for (uint32_t i = 0u; file != NULL && i < count; i += 1u)
            {
                const GenResult result = cases[i].verdict.result;
                const bool unqualified = result == GEN_INVALID || result == GEN_DISAGREE;
                const bool fails = gen_failed(result) || result == GEN_BESIDE;
                if (fails || unqualified || (spare && result == GEN_RIGHT))
                {
                    fprintf(file, "%s\t%u\t%s\t%s\n", gen_mode_names[cfg.mode], i + 1u, gen_result_names[fails || unqualified ? result : GEN_WRONG], unqualified ? "-" : "#1");
                    spare = spare && (fails || unqualified);
                }
            }
            ok = file != NULL && fclose(file) == 0;
            cfg.known = path;
            cfg.shrink = 0u;
            ok = ok && gen_run(&cfg, NULL) == (extra == 0u && !fault->unlistable);
        }
        printf("  %s %s, with its failures listed: %s\n", gen_mode_names[fault->mode], fault->name, ok ? "PASS" : "FAIL");
    }
    free(cases);
    return ok;
}

// With a list, a case that a reference compiler starts to refuse must fail the run: a gcc that refuses the case 11 is put in gcc's place.
static bool gen_check_dropped(GenCfg cfg)
{
    const char* const real_gcc = cfg.gcc;
    char gcc[PATH_MAX], known[PATH_MAX];
    snprintf(gcc, sizeof(gcc), "%s/refusing-gcc", cfg.dir);
    snprintf(known, sizeof(known), "%s/none.tsv", cfg.dir);
    FILE* const script = fopen(gcc, "w");
    FILE* const list = fopen(known, "w");
    bool ok = script != NULL && list != NULL;
    if (script != NULL)
    {
        fprintf(script,
                "#!/bin/sh\nfor a; do case $a in *ref.c) if [ -n \"$(sed -n 12p \"$a\")\" ]; then echo \"$a:12:1: error: planted\" >&2; exit 1; fi;; esac; done\n"
                "exec '%s' \"$@\"\n",
                cfg.gcc);
        ok = fclose(script) == 0 && chmod(gcc, 0755) == 0 && ok;
    }
    if (list != NULL)
    {
        ok = fclose(list) == 0 && ok;
    }
    cfg.wf_cc = cfg.self;
    cfg.wf_args[0] = "fault";
    cfg.wf_args[1] = "sound";
    cfg.wf_args[2] = cfg.clang;
    cfg.wf_arg_count = 3u;
    cfg.mode = GEN_EXPR;
    cfg.first = 1u;
    cfg.last = 40u;
    cfg.known = known;
    cfg.quiet = true;
    cfg.shrink = 0u;
    ok = ok && gen_run(&cfg, NULL);
    cfg.gcc = gcc;
    ok = ok && !gen_run(&cfg, NULL);
    printf("  expr, a compared case that gcc starts to refuse: %s\n", ok ? "PASS" : "FAIL");
    if (ok)
    {
        char pp_gcc[PATH_MAX];
        snprintf(pp_gcc, sizeof(pp_gcc), "%s/refusing-pp-gcc", cfg.dir);
        FILE* const pp_script = fopen(pp_gcc, "w");
        ok = pp_script != NULL;
        if (pp_script != NULL)
        {
            fprintf(pp_script,
                    "#!/bin/sh\nfor a; do case $a in *ref.c) line=$(grep -n 'PP_CAT(v_, PP_RAW)' \"$a\" | head -n 1 | cut -d: -f1); "
                    "if [ -n \"$line\" ]; then echo \"$a:$line:1: error: planted\" >&2; exit 1; fi;; esac; done\n"
                    "exec '%s' \"$@\"\n",
                    real_gcc);
            ok = fclose(pp_script) == 0 && chmod(pp_gcc, 0755) == 0 && ok;
        }
        GenCase pp_cases[9];
        memset(pp_cases, 0, sizeof(pp_cases));
        GenCfg pp_cfg = cfg;
        pp_cfg.gcc = pp_gcc;
        pp_cfg.mode = GEN_PP_V1;
        pp_cfg.first = 1;
        pp_cfg.last = 9;
        pp_cfg.known = NULL;
        ok = ok && !gen_run(&pp_cfg, pp_cases);
        for (uint32_t i = 0; ok && i < 9; i += 1)
        {
            ok = pp_cases[i].verdict.result == (i == 3 ? GEN_INVALID : GEN_RIGHT);
        }
        printf("  pp-v1, a multi-line case that gcc refuses drops only that case: %s\n", ok ? "PASS" : "FAIL");
    }
    return ok;
}

// G1 at 886c9a140, abi-v1 at 3725e507f, scope-v1 at dc328c55f, pp-v1 at 6db27d655 and batch-v1 at 7e222ee5a, including positions in units of 200.
// No compiler or known verdict participates in these digests: a compiler fix may change the verdict while
// the input stays frozen.
static bool gen_check_frozen(Gen* g)
{
    static const struct
    {
        uint32_t count;
        uint64_t digest;
    } frozen[] = {
        [GEN_INIT] = { 2000, UINT64_C(0xc1b8d9be638eef55) },
        [GEN_EXPR] = { 6000, UINT64_C(0x3c19ebc8575eba9c) },
        [GEN_WIDE] = { 4000, UINT64_C(0x1dfd6a5a961f170c) },
        [GEN_ABI_V1] = { 56, UINT64_C(0xe0d3d29461f4bee6) },
        [GEN_SCOPE_V1] = { 320, UINT64_C(0x93283a954cf60567) },
        [GEN_PP_V1] = { 576, UINT64_C(0xb14d08cb2fd14584) },
        [GEN_BATCH_V1] = { 384, UINT64_C(0x422a4e2383d05833) },
    };
    bool ok = true;
    for (uint32_t m = 0; m < BUSTER_GEN_COUNT(frozen); m += 1)
    {
        uint64_t hash = UINT64_C(0xcbf29ce484222325);
        for (uint32_t i = 0; i < frozen[m].count; i += 1)
        {
            if (i % BUSTER_GEN_UNIT == 0)
            {
                hash = gen_replay_digest(hash, gen_prelude);
            }
            GenTape tape;
            char token[BUSTER_GEN_TOKEN];
            gen_seed(&tape, (GenMode)m, i + 1);
            const bool fits = gen_program(g, (GenMode)m, &tape, i % BUSTER_GEN_UNIT);
            gen_token((GenMode)m, &tape, token);
            hash = gen_replay_digest(gen_replay_digest(hash, token), fits ? g->text : "");
        }
        if (hash != frozen[m].digest)
        {
            fprintf(stderr, "wf_gen: frozen %s tokens or programs changed\n", gen_mode_names[m]);
            ok = false;
        }
    }
    return ok;
}

// Inspect the code, independently of the storage and context numbers in the table. Passing the right
// value through the wrong place would pass both the judge and a round trip.
static bool gen_check_abi(const Gen* g, uint32_t number)
{
    const GenAbiCase row = gen_abi_case(number);
    const GenAbiType* const type = &gen_abi_types[row.type];
    const char* const operand = row.form == 0 ? "v0_0" : "(*v0_0)";
    char use[128];
    if (row.place == 0)
    {
        snprintf(use, sizeof(use), "%s r = id%u(%s);", type->spelling, type->type, operand);
    }
    else
    {
        snprintf(use, sizeof(use), "static %s g0(void) { return %s; }", type->spelling, operand);
    }
    return g->var_count == 1 && g->vars[0].type == type->type && strstr(g->text, use) != NULL;
}

// A plain block, if and switch can all give the same answer. Check which statements and
// bindings were drawn, independently of both the predictor and the tape's round trip.
static bool gen_check_scope(const Gen* g, uint32_t number)
{
    static const char* const bodies[] = { "T x = 3 * step;", "*outer = 5 * step;", "static T n;", "T x = 9 * step;" };
    static const char* const statements[] = { "trace = 0; { ", "if (x == step)", "switch (x)", "for (int x =", "do { " };
    static const char* const types[] = { "typedef int T;", "typedef signed char T;", "typedef unsigned short T;", "typedef long T;" };
    const uint32_t i = number == 0 ? 319 : (number - 1) % 320;
    const char* const read = i / 80 % 2 == 0 ? "trace = trace * 10 + x; if (reset)" : "trace = trace * 10 + *outer; if (reset)";
    const char* const use = i < 160 ? "id3(trace)" : "return trace;";
    return g->expect_count == 1 && strstr(g->text, bodies[i % 4]) != NULL && strstr(g->text, statements[i / 4 % 5]) != NULL &&
           strstr(g->text, types[i / 20 % 4]) != NULL && strstr(g->text, read) != NULL && strstr(g->text, use) != NULL;
}

// Check which preprocessing rule, wrapper, type, form and place were drawn, independently of the
// predictor and tape round trip.
static bool gen_check_pp(const Gen* g, uint32_t number)
{
    static const char* const rules[] = {
        "PP_H(PP_H(",
        "PP_DEFER(PP_COMB)",
        "#define pp_b",
        "PP_XCAT(",
        "PP_CAT3(PP_N, 2, K)",
        "PP_XCAT(PP_SIGN, =)",
        "PP_XSTR(PP_TOK)",
        "/**/",
        "'\"' '\\\\' +",
    };
    static const char* const types[] = { "typedef int T;", "typedef signed char T;", "typedef unsigned short T;", "typedef long T;" };
    const uint32_t i = number == 0 ? GEN_PP_CASES - 1 : (number - 1) % GEN_PP_CASES;
    const uint32_t rule = i % 9;
    const uint32_t wrap = i / 9 % 4;
    const uint32_t type = i / 36 % 4;
    const uint32_t form = i / 144 % 2;
    const bool has_splice = strstr(g->text, "\\\n") != NULL;
    const bool has_redef = strstr(g->text, "pp_warm") != NULL;
    const bool has_cond = strstr(g->text, "#elif PP_ON") != NULL;
    const bool wrap_ok = wrap == 0 ? (!has_splice && !has_redef && !has_cond) :
                         wrap == 1 ? (has_splice && !has_redef && !has_cond) :
                         wrap == 2 ? (!has_splice && has_redef && !has_cond) :
                                     (!has_splice && !has_redef && has_cond);
    const bool form_ok = form == 0 ? (strstr(g->text, "*pb") == NULL && strstr(g->text, "*pe") == NULL && strstr(g->text, "*p_PP_RAW") == NULL && strstr(g->text, "*pl") == NULL) :
                                     (strstr(g->text, "*pb") != NULL || strstr(g->text, "*pe") != NULL || strstr(g->text, "*p_PP_RAW") != NULL || strstr(g->text, "*pl") != NULL);
    const char* const use = i < GEN_PP_CASES / 2 ? "id3(trace)" : "return trace;";
    return g->expect_count == 1 && strstr(g->text, rules[rule]) != NULL && wrap_ok && strstr(g->text, types[type]) != NULL && form_ok && strstr(g->text, use) != NULL;
}

// Check which batch scenario, flag profile, type, form and place were drawn, independently of the
// tape round trip.
static bool gen_check_batch(const Gen* g, uint32_t number)
{
    static const char* const markers[GEN_BATCH_SCENARIOS] = {
        "batch_sc0_probe()",
        "batch_cond_val(",
        "BATCH_GUARDED_VAL",
        "batch_step.h",
        "struct BatchPackCheck",
        "batch_fma_probe(",
    };
    static const char* const types[] = { "typedef int T;", "typedef signed char T;", "typedef unsigned short T;", "typedef long T;" };
    const uint32_t i = number == 0 ? GEN_BATCH_CASES - 1 : (number - 1) % GEN_BATCH_CASES;
    const uint32_t scenario = i % GEN_BATCH_SCENARIOS;
    const uint32_t flags = i / GEN_BATCH_SCENARIOS % GEN_BATCH_FLAG_SETS;
    const uint32_t type = i / (GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS) % 4;
    const uint32_t form = i / (GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS * 4) % 2;
    const uint32_t step = 1 + g->tape->draws[GEN_BATCH_SCALE];
    const bool form_ok = form == 0 ? (strstr(g->text, "*pt") == NULL && strstr(g->text, "*pv") == NULL) :
                                     (strstr(g->text, "*pt") != NULL || strstr(g->text, "*pv") != NULL);
    const char* const use = i < GEN_BATCH_CASES / 2 ? "id3(trace)" : "return trace;";
    return g->expect_count == 1 && g->expect[0] == gen_batch_expected(scenario, flags, step) &&
           strstr(g->text, markers[scenario]) != NULL && strstr(g->text, types[type]) != NULL && form_ok && strstr(g->text, use) != NULL;
}

// Check which type, boundary point, eval mode, form and place were drawn, independently of the
// tape round trip.
static bool gen_check_num(const Gen* g, uint32_t number)
{
    const uint32_t i = number == 0 ? GEN_NUM_CASES - 1 : (number - 1) % GEN_NUM_CASES;
    const uint32_t type = i % GEN_ABI_TYPES;
    const uint32_t point = i / GEN_ABI_TYPES % GEN_NUM_POINTS;
    const uint32_t eval = i / (GEN_ABI_TYPES * GEN_NUM_POINTS) % GEN_NUM_EVALS;
    const uint32_t form = i / (GEN_ABI_TYPES * GEN_NUM_POINTS * GEN_NUM_EVALS) % GEN_ABI_FORMS;
    const uint32_t step = 1 + g->tape->draws[GEN_NUM_SCALE];
    const GenNumPoint* const pt = &gen_num_points[type][point];
    char tdef[64];
    snprintf(tdef, sizeof(tdef), "typedef %s T;", gen_abi_types[type].spelling);
    const bool eval_ok = eval == 0 ? (strstr(g->text, "static const T nc = ") != NULL && strstr(g->text, pt->const_expr) != NULL)
                                   : (strstr(g->text, pt->rt_setup) != NULL && strstr(g->text, pt->rt_expr) != NULL);
    const bool form_ok = form == 0 ? strstr(g->text, "*npv") == NULL : strstr(g->text, "*npv") != NULL;
    const char* const use = i < GEN_NUM_CASES / 2 ? "id3(trace)" : "return trace;";
    return g->expect_count == 1 && g->expect[0] == gen_num_expected(type, point, step) &&
           strstr(g->text, tdef) != NULL && strstr(g->text, "nb_exp[") != NULL && eval_ok && form_ok && strstr(g->text, use) != NULL;
}

// Check which registered limit, position, form and place were drawn, independently of the tape round trip.
static bool gen_check_limit(const Gen* g, uint32_t number)
{
    const uint32_t i = number == 0 ? GEN_LIMIT_CASES - 1 : (number - 1) % GEN_LIMIT_CASES;
    const uint32_t entry = i % GEN_LIMIT_COUNT;
    const uint32_t pos = i / GEN_LIMIT_COUNT % GEN_LIMIT_POSITIONS;
    const uint32_t form = i / (GEN_LIMIT_COUNT * GEN_LIMIT_POSITIONS) % GEN_ABI_FORMS;
    const uint32_t step = 1 + g->tape->draws[GEN_LIMIT_SCALE];
    const bool form_ok = form == 0 ? strstr(g->text, "*lim_p") == NULL : strstr(g->text, "*lim_p") != NULL;
    const char* const use = i < GEN_LIMIT_CASES / 2 ? "id3(trace)" : "return trace;";
    GenLimitCase* const row = malloc(sizeof(GenLimitCase));
    const bool row_ok = row != NULL && gen_limit_case(row, g->tape->draws) && row->entry == entry && row->pos == pos &&
                        row->count == gen_limit_count_for(entry, pos) && strstr(row->prologue, "lim_run(void)") != NULL;
    free(row);
    return row_ok && g->expect_count == 1 && g->expect[0] == gen_limit_expected(entry, pos, step) &&
           strstr(g->text, "lim_run()") != NULL && form_ok && strstr(g->text, use) != NULL;
}

// A token must give its tape back, and a tape its program, whatever its choices were.
static bool gen_check_tokens(void)
{
    Gen* const a = gen_new();
    Gen* const b = gen_new();
    bool ok = gen_check_frozen(a);
    for (uint32_t m = 0; ok && m < BUSTER_GEN_COUNT(gen_mode_names); m += 1)
    {
        const GenMode want = (GenMode)m;
        for (uint32_t i = 0; ok && i < 4000; i += 1)
        {
            GenTape tape;
            GenTape again;
            GenMode mode = GEN_INIT;
            char token[BUSTER_GEN_TOKEN];
            gen_seed(&tape, want, i);
            const bool fits = gen_program(a, want, &tape, 0);
            ok = want != GEN_ABI_V1 || (fits && gen_check_abi(a, i));
            ok = ok && (want != GEN_SCOPE_V1 || (fits && gen_check_scope(a, i)));
            ok = ok && (want != GEN_PP_V1 || (fits && gen_check_pp(a, i)));
            ok = ok && (want != GEN_BATCH_V1 || (fits && gen_check_batch(a, i)));
            ok = ok && (want != GEN_NUM_V1 || (fits && gen_check_num(a, i)));
            ok = ok && (want != GEN_LIMIT_V1 || (fits && gen_check_limit(a, i)));
            if (ok && fits)
            {
                gen_token(want, &tape, token);
                ok = gen_parse_token(token, &mode, &again) && mode == want && gen_program(b, mode, &again, 0) && strcmp(a->text, b->text) == 0 && gen_order(&tape, &again) == 0 &&
                     a->expect_count == b->expect_count && memcmp(a->expect, b->expect, a->expect_count * sizeof(a->expect[0])) == 0;
            }
        }
    }
    if (ok)
    {
        GenTape rejected;
        GenMode mode = GEN_INIT;
        char overlong[BUSTER_GEN_TOKEN];
        memcpy(overlong, "wide:", 5);
        memset(overlong + 5, '0', BUSTER_GEN_TAPE + 1);
        overlong[5 + BUSTER_GEN_TAPE + 1] = '\0';
        ok = !gen_parse_token("bogus:0", &mode, &rejected) && !gen_parse_token("widex:0", &mode, &rejected) && !gen_parse_token("init:!", &mode, &rejected) &&
             !gen_parse_token("wide:!", &mode, &rejected) && !gen_parse_token(overlong, &mode, &rejected) && !gen_parse_token("wide:~", &mode, &rejected) &&
             !gen_parse_token("wide:~1", &mode, &rejected) && !gen_parse_token("wide:~00", &mode, &rejected) && !gen_parse_token("wide:~48", &mode, &rejected) &&
             !gen_parse_token("scope-v1:!", &mode, &rejected) && !gen_parse_token("scope-v1x:0", &mode, &rejected) &&
             !gen_parse_token("pp-v1:!", &mode, &rejected) && !gen_parse_token("pp-v1x:0", &mode, &rejected) &&
             !gen_parse_token("batch-v1:!", &mode, &rejected) && !gen_parse_token("batch-v1x:0", &mode, &rejected) &&
             !gen_parse_token("num-v1:!", &mode, &rejected) && !gen_parse_token("num-v1x:0", &mode, &rejected) &&
             !gen_parse_token("limit-v1:!", &mode, &rejected) && !gen_parse_token("limit-v1x:0", &mode, &rejected);
    }
    printf("  tokens replay their programs: %s\n", ok ? "PASS" : "FAIL");
    gen_delete(a);
    gen_delete(b);
    return ok;
}

// Checks G1 search options: mode-table multi-word commands, fresh seeds, per-observation event records, and reference crash isolation.
static bool gen_check_search(GenCfg cfg)
{
    char modes[PATH_MAX];
    char events[PATH_MAX];
    char crash_gcc[PATH_MAX];
    snprintf(modes, sizeof(modes), "%s/modes.tsv", cfg.dir);
    snprintf(events, sizeof(events), "%s/events.tsv", cfg.dir);
    snprintf(crash_gcc, sizeof(crash_gcc), "%s/crash-gcc", cfg.dir);
    FILE* const mfile = fopen(modes, "w");
    FILE* const sfile = fopen(crash_gcc, "w");
    bool ok = mfile != NULL && sfile != NULL;
    if (mfile != NULL)
    {
        fprintf(mfile, "test/base/plain\tO0\t%s\tfault\tsound\t%s\n", cfg.self, cfg.clang);
        fprintf(mfile, "test/base/plain\tO2\t%s\tfault\tor\t%s\n", cfg.self, cfg.clang);
        ok = fclose(mfile) == 0 && ok;
    }
    if (sfile != NULL)
    {
        fprintf(sfile,
                "#!/bin/sh\nfor a; do case $a in *ref.c) if [ -n \"$(sed -n 7p \"$a\")\" ]; then kill -SEGV $$; fi;; esac; done\n"
                "exec '%s' \"$@\"\n",
                cfg.gcc);
        ok = fclose(sfile) == 0 && chmod(crash_gcc, 0755) == 0 && ok;
    }
    GenCase seed0[4];
    GenCase seed7[4];
    memset(seed0, 0, sizeof(seed0));
    memset(seed7, 0, sizeof(seed7));
    if (ok)
    {
        GenCfg a = cfg;
        a.mode = GEN_EXPR;
        a.first = 1;
        a.last = 4;
        a.known = NULL;
        a.quiet = true;
        a.shrink = 0;
        a.has_level = true;
        a.level = 0;
        a.search = (WfSearch){ .modes = modes, .profile = "test/base/plain" };
        ok = wf_search_open(&a.search, (uint32_t)1 << 0) && gen_run(&a, seed0) && wf_search_close(&a.search);
    }
    if (ok)
    {
        GenCfg b = cfg;
        b.mode = GEN_EXPR;
        b.first = 1;
        b.last = 4;
        b.known = NULL;
        b.quiet = true;
        b.shrink = 0;
        b.has_level = true;
        b.level = 0;
        b.search = (WfSearch){ .modes = modes, .profile = "test/base/plain", .seed = 7 };
        ok = wf_search_open(&b.search, (uint32_t)1 << 0) && gen_run(&b, seed7) && wf_search_close(&b.search);
        bool diff = false;
        for (uint32_t i = 0; ok && i < 4; i += 1)
        {
            diff = diff || gen_order(&seed0[i].tape, &seed7[i].tape) != 0;
        }
        ok = ok && diff;
    }
    if (ok)
    {
        GenCfg c = cfg;
        c.gcc = crash_gcc;
        c.mode = GEN_EXPR;
        c.first = 1;
        c.last = 20;
        c.known = NULL;
        c.quiet = true;
        c.shrink = 0;
        c.has_level = true;
        c.level = 2;
        c.search = (WfSearch){ .modes = modes, .profile = "test/base/plain", .events = events, .seed = 9 };
        ok = wf_search_open(&c.search, (uint32_t)1 << 2);
        if (ok)
        {
            const bool clean = gen_run(&c, NULL);
            ok = !clean && wf_search_close(&c.search);
        }
        size_t bytes = 0;
        char* const text = ok ? gen_read(events, &bytes) : NULL;
        ok = ok && text != NULL && strstr(text, "\treference\tgcc\tgcc crashed") != NULL && strstr(text, "\twrong\texpr-O2\t") != NULL && strstr(text, "\ntotal\t20\t") != NULL;
        free(text);
    }
    printf("  search modes, seeds, events and reference crashes: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

// Executes the backtick-quoted command from GROUP_REASON against SELF and verifies it reproduces WANT.
static bool gen_replay_group_cmd(const GenCfg* cfg, const char* group_reason, const char* fault_name, const char* out_log, const char* err_log, const char* want)
{
    const char* const open = strchr(group_reason, '`');
    const char* const close = open != NULL ? strchr(open + 1, '`') : NULL;
    char copy[512];
    char* argv[48];
    uint32_t n = 0;
    bool ok = open != NULL && close != NULL && (size_t)(close - open - 1) < sizeof(copy);
    if (ok)
    {
        memcpy(copy, open + 1, (size_t)(close - open - 1));
        copy[close - open - 1] = '\0';
        argv[n++] = (char*)cfg->self;
        argv[n++] = "run";
        char* save = NULL;
        for (char* tok = strtok_r(copy, " ", &save); tok != NULL && n + 10 < BUSTER_GEN_COUNT(argv); tok = strtok_r(NULL, " ", &save))
        {
            argv[n++] = tok;
        }
        if (fault_name != NULL)
        {
            argv[n++] = "--wf-cc";
            argv[n++] = (char*)cfg->self;
            argv[n++] = "--wf-arg";
            argv[n++] = "fault";
            argv[n++] = "--wf-arg";
            argv[n++] = (char*)fault_name;
            argv[n++] = "--wf-arg";
            argv[n++] = (char*)cfg->clang;
        }
        argv[n++] = "--clang";
        argv[n++] = (char*)cfg->clang;
        argv[n++] = "--gcc";
        argv[n++] = (char*)cfg->gcc;
        argv[n++] = "--jobs";
        argv[n++] = "1";
        argv[n] = NULL;
        const int st = gen_exec(argv, out_log, err_log, BUSTER_GEN_SECONDS);
        size_t bytes = 0;
        char* const text = gen_read(out_log, &bytes);
        ok = st == 1 && text != NULL && strstr(text, want) != NULL;
        free(text);
    }
    return ok;
}

// Group-only batch isolation: default vs seeded/profile reproducers, depfile-vs-object separation, and dual-refusal preservation.
static bool gen_check_batch_groups(GenCfg cfg)
{
    bool ok = true;
    GenCase* const cases = calloc(25, sizeof(GenCase));
    char out_log[PATH_MAX];
    char err_log[PATH_MAX];
    char events[PATH_MAX];
    char modes[PATH_MAX];
    snprintf(out_log, sizeof(out_log), "%s/group.out", cfg.dir);
    snprintf(err_log, sizeof(err_log), "%s/group.err", cfg.dir);
    ok = cases != NULL;
    // 1. Default seed (no --seed printed) + real subprocess replay of the reported invocation.
    if (ok)
    {
        GenCfg c = cfg;
        snprintf(events, sizeof(events), "%s/group_default.tsv", cfg.dir);
        c.wf_cc = cfg.self;
        c.wf_args[0] = "fault";
        c.wf_args[1] = "batch-group-obj";
        c.wf_args[2] = cfg.clang;
        c.wf_arg_count = 3;
        c.mode = GEN_BATCH_V1;
        c.first = 1;
        c.last = 25;
        c.known = NULL;
        c.quiet = true;
        c.shrink = 0;
        c.jobs = 1;
        c.search.events = events;
        const bool opened = wf_search_open(&c.search, 0);
        const bool passed = opened && gen_run(&c, cases);
        const bool closed = opened && wf_search_close(&c.search);
        size_t ebytes = 0;
        char* const etext = closed ? gen_read(events, &ebytes) : NULL;
        ok = closed && !passed && cases[0].verdict.result == GEN_RIGHT &&
             strstr(cases[0].verdict.group_reason, "`--mode batch-v1 --cases 1..25`") != NULL &&
             strstr(cases[0].verdict.group_reason, "--seed") == NULL &&
             strstr(cases[0].verdict.group_reason, "batch object differs from alone") != NULL &&
             etext != NULL && strstr(etext, "\tbeside\tbatch-v1-O0-group\t") != NULL &&
             strstr(etext, "\ntotal\t25\t25\n") != NULL &&
             gen_replay_group_cmd(&cfg, cases[0].verdict.group_reason, "batch-group-obj", out_log, err_log, "batch object differs from alone");
        for (uint32_t i = 1; ok && i < 25; i += 1)
        {
            ok = cases[i].verdict.result == GEN_RIGHT && cases[i].verdict.group_reason[0] == '\0';
        }
        free(etext);
        printf("  batch-v1 batch-group-obj (default seed + replay): %s\n", ok ? "PASS" : "FAIL");
    }
    // 2. Seeded + --modes/--profile/--level reproducer + real subprocess replay without extra driver flags.
    if (ok)
    {
        snprintf(modes, sizeof(modes), "%s/group_modes.tsv", cfg.dir);
        FILE* const mf = fopen(modes, "w");
        ok = mf != NULL;
        if (mf != NULL)
        {
            fprintf(mf, "vector/base/plain\tO0\t%s\tfault\tsound\t%s\n", cfg.self, cfg.clang);
            fprintf(mf, "vector/base/plain\tO1\t%s\tfault\tbatch-group-obj\t%s\n", cfg.self, cfg.clang);
            fprintf(mf, "vector/base/plain\tO2\t%s\tfault\tbatch-group-obj\t%s\n", cfg.self, cfg.clang);
            fprintf(mf, "vector/base/plain\tO3\t%s\tfault\tbatch-group-obj\t%s\n", cfg.self, cfg.clang);
            ok = fclose(mf) == 0;
        }
        GenCfg c = cfg;
        c.mode = GEN_BATCH_V1;
        c.first = 1;
        c.last = 25;
        c.known = NULL;
        c.quiet = true;
        c.shrink = 0;
        c.jobs = 1;
        c.level = 2;
        c.has_level = true;
        c.search.seed = 5715;
        c.search.modes = modes;
        c.search.profile = "vector/base/plain";
        memset(cases, 0, 25 * sizeof(GenCase));
        const bool opened = ok && wf_search_open(&c.search, 2);
        const bool passed = opened && gen_run(&c, cases);
        const bool closed = opened && wf_search_close(&c.search);
        ok = closed && !passed && cases[0].verdict.result == GEN_RIGHT &&
             strstr(cases[0].verdict.group_reason, "--mode batch-v1 --cases 1..25 --seed 5715 --modes ") != NULL &&
             strstr(cases[0].verdict.group_reason, "--profile vector/base/plain --level O2") != NULL &&
             strstr(cases[0].verdict.group_reason, "batch object differs from alone") != NULL &&
             gen_replay_group_cmd(&cfg, cases[0].verdict.group_reason, NULL, out_log, err_log, "batch object differs from alone");
        printf("  batch-v1 batch-group-obj (seed + modes/profile replay): %s\n", ok ? "PASS" : "FAIL");
    }
    // 3. Cases 19 and 43 (-MD bucket): group object mismatch survives singleton depfile-only mismatch on case 43.
    if (ok)
    {
        GenCfg c = cfg;
        snprintf(events, sizeof(events), "%s/group_dep.tsv", cfg.dir);
        c.wf_cc = cfg.self;
        c.wf_args[0] = "fault";
        c.wf_args[1] = "batch-group-dep";
        c.wf_args[2] = cfg.clang;
        c.wf_arg_count = 3;
        c.mode = GEN_BATCH_V1;
        c.first = 19;
        c.last = 43;
        c.known = NULL;
        c.quiet = true;
        c.shrink = 0;
        c.jobs = 1;
        c.search.events = events;
        memset(cases, 0, 25 * sizeof(GenCase));
        const bool opened = wf_search_open(&c.search, 0);
        const bool passed = opened && gen_run(&c, cases);
        const bool closed = opened && wf_search_close(&c.search);
        size_t ebytes = 0;
        char* const etext = closed ? gen_read(events, &ebytes) : NULL;
        ok = closed && !passed && cases[0].verdict.result == GEN_RIGHT &&
             strstr(cases[0].verdict.group_reason, "batch object differs from alone") != NULL &&
             cases[24].verdict.result == GEN_WRONG && cases[24].verdict.batch_fail_kind == GEN_BATCH_CHECK_TARGET_DEP &&
             strstr(cases[24].verdict.reason, "batch depfile differs") != NULL &&
             etext != NULL && strstr(etext, "\tbeside\tbatch-v1-O0-group\t") != NULL &&
             strstr(etext, "batch object differs from alone") != NULL &&
             strstr(etext, "\twrong\tbatch-v1-O0\t") != NULL &&
             strstr(etext, "batch depfile differs") != NULL &&
             strstr(etext, "\ntotal\t25\t25\n") != NULL;
        for (uint32_t i = 1; ok && i < 24; i += 1)
        {
            ok = cases[i].verdict.result == GEN_RIGHT && cases[i].verdict.group_reason[0] == '\0';
        }
        free(etext);
        printf("  batch-v1 batch-group-dep (object vs depfile isolation + events): %s\n", ok ? "PASS" : "FAIL");
    }
    // 4. Cases 1 and 25: both refuse alone, differ in object bytes together; keep both refusals, group event and completed=23.
    if (ok)
    {
        GenCfg c = cfg;
        snprintf(events, sizeof(events), "%s/group_both_refuse.tsv", cfg.dir);
        c.wf_cc = cfg.self;
        c.wf_args[0] = "fault";
        c.wf_args[1] = "batch-group-both-refuse";
        c.wf_args[2] = cfg.clang;
        c.wf_arg_count = 3;
        c.mode = GEN_BATCH_V1;
        c.first = 1;
        c.last = 25;
        c.known = NULL;
        c.quiet = true;
        c.shrink = 0;
        c.jobs = 1;
        c.search.events = events;
        memset(cases, 0, 25 * sizeof(GenCase));
        const bool opened = wf_search_open(&c.search, 0);
        const bool passed = opened && gen_run(&c, cases);
        const bool closed = opened && wf_search_close(&c.search);
        size_t ebytes = 0;
        char* const etext = closed ? gen_read(events, &ebytes) : NULL;
        const char* const ref1 = etext != NULL ? strstr(etext, "\trefused\tbatch-v1-O0\t") : NULL;
        const char* const ref2 = ref1 != NULL ? strstr(ref1 + 1, "\trefused\tbatch-v1-O0\t") : NULL;
        ok = closed && !passed &&
             cases[0].verdict.result == GEN_REFUSED && cases[0].verdict.batch_fail_kind == GEN_BATCH_CHECK_ALONE_COMPILE &&
             strstr(cases[0].verdict.group_reason, "batch object differs from alone") != NULL &&
             cases[24].verdict.result == GEN_REFUSED && cases[24].verdict.batch_fail_kind == GEN_BATCH_CHECK_ALONE_COMPILE &&
             cases[24].verdict.group_reason[0] == '\0' &&
             ref1 != NULL && ref2 != NULL &&
             strstr(etext, "\tbeside\tbatch-v1-O0-group\t") != NULL &&
             strstr(etext, "batch object differs from alone") != NULL &&
             strstr(etext, "\ntotal\t25\t23\n") != NULL;
        for (uint32_t i = 1; ok && i < 24; i += 1)
        {
            ok = cases[i].verdict.result == GEN_RIGHT && cases[i].verdict.group_reason[0] == '\0';
        }
        free(etext);
        printf("  batch-v1 batch-group-both-refuse (dual refusals + group + completed=23): %s\n", ok ? "PASS" : "FAIL");
    }
    free(cases);
    return ok;
}

// An automatic union { short; long double; int *[2] } with { ga, &gi }, of whose second pointer the program clears six bytes (#7288). With clang for both references,
// its two bytes agree in them, and differ in the faulty compiler's program. That is no failure, and a wrong first pointer is one.
static bool gen_check_moved(GenCfg cfg)
{
    static const struct
    {
        const char* fault;
        const char* token;
        GenResult result;
    } rows[] = {
        { "moved", "init:11692513710b321c531143a", GEN_RIGHT },
        { "array", "init:11692513710b321c531143a", GEN_WRONG },
    };
    bool ok = true;
    for (uint32_t i = 0; i < BUSTER_GEN_COUNT(rows); i += 1)
    {
        GenMode mode;
        GenTape tape;
        GenVerdict verdict;
        cfg.wf_cc = cfg.self;
        cfg.wf_args[0] = "fault";
        cfg.wf_args[1] = rows[i].fault;
        cfg.wf_args[2] = cfg.clang;
        cfg.wf_arg_count = 3;
        const bool judged = gen_parse_token(rows[i].token, &mode, &tape) && gen_judge(&cfg, mode, cfg.dir, true, &tape, 1, &verdict);
        const bool right = judged && verdict.result == rows[i].result;
        printf("  half a pointer, %s: %s\n", rows[i].fault, right ? "PASS" : "FAIL");
        ok = ok && right;
    }
    return ok;
}

static bool gen_self_test(const GenCfg* cfg)
{
    bool ok = gen_check_tokens();
    for (uint32_t i = 0u; i < BUSTER_GEN_COUNT(gen_faults); i += 1u)
    {
        ok = gen_check_fault(*cfg, i) && ok;
    }
    ok = gen_check_batch_groups(*cfg) && ok;
    ok = gen_check_dropped(*cfg) && ok;
    ok = gen_check_moved(*cfg) && ok;
    ok = gen_check_search(*cfg) && ok;
    printf("wf_gen self-test: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// 10. Main
// ---------------------------------------------------------------------------

static bool gen_option(GenCfg* cfg, const char* name, const char* value)
{
    bool ok = true;
    if (strcmp(name, "--mode") == 0)
    {
        cfg->has_mode = false;
        for (uint32_t i = 0u; i < BUSTER_GEN_COUNT(gen_mode_names); i += 1u)
        {
            cfg->mode = strcmp(value, gen_mode_names[i]) == 0 ? (GenMode)i : cfg->mode;
            cfg->has_mode = cfg->has_mode || strcmp(value, gen_mode_names[i]) == 0;
        }
        ok = cfg->has_mode;
    }
    else if (strcmp(name, "--cases") == 0)
    {
        int end = 0;
        ok = sscanf(value, "%u..%u%n", &cfg->first, &cfg->last, &end) == 2 && value[end] == '\0' && cfg->first <= cfg->last && cfg->last - cfg->first < 10000000u;
        cfg->has_cases = ok;
    }
    else if (strcmp(name, "--wf-arg") == 0)
    {
        ok = cfg->wf_arg_count < BUSTER_GEN_ARGS;
        if (ok)
        {
            cfg->wf_args[cfg->wf_arg_count] = value;
            cfg->wf_arg_count += 1u;
        }
    }
    else if (strcmp(name, "--level") == 0)
    {
        ok = !cfg->has_level && value[0] == 'O' && value[1] >= '0' && value[1] <= '3' && value[2] == '\0';
        if (ok)
        {
            cfg->has_level = true;
            cfg->level = (uint32_t)(value[1] - '0');
        }
    }
    else if (strcmp(name, "--seed") == 0)
    {
        ok = wf_search_seed(&cfg->search, value);
    }
    else if (strcmp(name, "--modes") == 0 || strcmp(name, "--profile") == 0 || strcmp(name, "--events") == 0)
    {
        ok = wf_search_option(&cfg->search, name, value);
    }
    else if (strcmp(name, "--jobs") == 0)
    {
        cfg->jobs = (uint32_t)strtoul(value, NULL, 10);
        ok = cfg->jobs >= 1u && cfg->jobs <= BUSTER_GEN_JOBS;
    }
    else if (strcmp(name, "--dir") == 0)
    {
        ok = (size_t)snprintf(cfg->dir, sizeof(cfg->dir), "%s", value) < sizeof(cfg->dir);
        cfg->keep_dir = true;
    }
    else
    {
        const char** const slot = strcmp(name, "--wf-cc") == 0 ? &cfg->wf_cc : strcmp(name, "--clang") == 0 ? &cfg->clang : strcmp(name, "--gcc") == 0 ? &cfg->gcc : strcmp(name, "--known") == 0 ? &cfg->known : NULL;
        ok = slot != NULL;
        if (ok)
        {
            *slot = value;
            cfg->has_wf_cc = cfg->has_wf_cc || strcmp(name, "--wf-cc") == 0;
        }
    }
    return ok;
}

int main(int argc, char** argv)
{
    static GenCfg cfg = {
        .wf_cc = "build/buster-cc",
        .clang = "clang",
        .gcc = "gcc",
        .shrink = UINT32_MAX,
    };
    int status = 2;
    const char* const command = argc > 1 ? argv[1] : "";
    if (strcmp(command, "fault") == 0)
    {
        status = gen_faulty_cc(argc, argv);
    }
    else
    {
        const bool replay = strcmp(command, "replay") == 0;
        const bool run = strcmp(command, "run") == 0;
        const bool self_test = strcmp(command, "self-test") == 0;
        bool ok = replay || run || self_test;
        int at = 2;
        cpu_set_t cpus;
        cfg.jobs = sched_getaffinity(0, sizeof(cpus), &cpus) == 0 ? (uint32_t)CPU_COUNT(&cpus) : 1u;
        cfg.jobs = cfg.jobs < BUSTER_GEN_JOBS ? cfg.jobs : BUSTER_GEN_JOBS;
        if (replay)
        {
            ok = argc > 2;
            cfg.token = ok ? argv[2] : "";
            at = 3;
        }
        while (ok && at < argc)
        {
            if (strcmp(argv[at], "--no-shrink") == 0)
            {
                cfg.shrink = 0u;
                at += 1;
            }
            else if (strcmp(argv[at], "--shrink") == 0)
            {
                cfg.replay_shrink = true;
                at += 1;
            }
            else
            {
                ok = at + 1 < argc && gen_option(&cfg, argv[at], argv[at + 1]);
                at += 2;
            }
        }
        const bool has_modes = cfg.search.modes != NULL || cfg.search.profile != NULL;
        const bool modes_ok = !has_modes || (!self_test && !cfg.has_wf_cc && cfg.wf_arg_count == 0 && cfg.has_level);
        const bool level_ok = !cfg.has_level || has_modes;
        const bool seed_ok = cfg.search.seed == 0 || (run && cfg.known == NULL);
        const bool events_ok = cfg.search.events == NULL || (!self_test && cfg.known == NULL);
        const bool shrink_ok = !cfg.replay_shrink || replay;
        ok = ok && (!gen_shared_mode(cfg.mode) || (run && cfg.known == NULL));
        const ssize_t length = readlink("/proc/self/exe", cfg.self, sizeof(cfg.self) - 1u);
        ok = ok && length > 0 && modes_ok && level_ok && seed_ok && events_ok && shrink_ok && (!run || (cfg.has_mode && cfg.has_cases));
        if (!ok)
        {
            fprintf(stderr, "usage: wf_gen run --mode init|expr|wide|abi-v1|scope-v1|pp-v1|batch-v1|num-v1|limit-v1 --cases A..B | replay TOKEN | self-test\n"
                            "       [--wf-cc BIN] [--wf-arg ARG]... [--modes FILE --profile NAME --level O0..O3]\n"
                            "       [--seed N] [--events FILE] [--clang BIN] [--gcc BIN] [--known FILE] [--no-shrink] [--jobs N] [--dir DIR]\n");
        }
        else if (wf_search_open(&cfg.search, has_modes ? (uint32_t)1 << cfg.level : 0))
        {
            const char* const tmp = getenv("TMPDIR");
            if (!cfg.keep_dir)
            {
                snprintf(cfg.dir, sizeof(cfg.dir), "%s/wf_gen.XXXXXX", tmp != NULL ? tmp : "/tmp");
            }
            ok = cfg.keep_dir ? mkdir(cfg.dir, 0755) == 0 || errno == EEXIST : mkdtemp(cfg.dir) != NULL;
            if (!ok)
            {
                fprintf(stderr, "wf_gen: can't make %s\n", cfg.dir);
            }
            else
            {
                status = (replay ? gen_replay(&cfg) : run ? gen_run(&cfg, NULL) : gen_self_test(&cfg)) ? 0 : 1;
                if (!cfg.keep_dir)
                {
                    gen_remove_dir(cfg.dir, 4u);
                }
            }
            if (!wf_search_close(&cfg.search))
            {
                status = 2;
            }
        }
    }
    return status;
}
