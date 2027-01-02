// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Generated calls between buster, clang and gcc: every compiler calls every other one's functions (#6284).
//
//   wf_calls run --config base|v3|v4|aarch64 --cases A..B [options]   the cases A to B; what fails is shrunk and printed with its token
//   wf_calls replay TOKEN [options]                                    one case, and what each pairing makes of it
//   wf_calls self-test [options]                                       a sound compiler passes, and planted mistakes are found
//
// Options: --cc BIN (buster-cc), --opt BIN (buster-opt), --clang BIN, --gcc BIN, --known FILE, --no-shrink, --jobs N, --dir DIR (kept),
//          --modes FILE --profile HOST/TARGET/RELOCATION, --seed N, --events FILE, --mode abi-v1|scope-v1|pp-v1|batch-v1|num-v1|limit-v1 (run only).
//
// A case is a signature, drawn at random: a result, up to 30 arguments, perhaps some of them variable, and how both sides handle
// them. The caller c<N> and the function f<N> that it calls are in two units. Each compiler compiles both units, and every caller is
// linked with every callee and run, so that a mistake that a compiler makes on both sides shows where another compiler is on
// one of them. In some cases f<N> first passes its arguments on, in another order, or its va_list, to g<N> in the caller's unit.
//
// The sides of a configuration, by the names that results and the list use:
//   base      clang, gcc, cc (buster-cc) and opt (buster-opt -O2) for x86-64
//   v3, v4    clang, gcc, opt0 (buster-opt -O0) and opt, all for x86-64-v3 or -v4: 32- and 64-byte vectors in registers
//   aarch64   clang and gcc for AArch64, run by qemu-aarch64 on another machine. cc and opt join them if --cc and --opt name them
//
// Values. The byte I of argument K is K where I is even and I/2 where it is odd, with sign bits that depend on K (calls_pattern in the
// program below), so a value in a wrong register or slot says whose it is. Only bytes and bits that a member covers are compared;
// padding holds something else. An integer up to 8 bytes is compared as the long long that the reader makes of it, which shows a
// narrow argument or result that nobody extended. The program also checks sizes, alignments of the types and of the addresses that the
// callee gives its parameters, the stack's alignment, and that the caller's variables are unchanged after the call. It makes each call
// four times, with the stack pointer at each multiple of 16 below 64 and every other time with inverted values, so that a mistake can't be
// right by luck in one run and wrong in the next.
//
// Results. A case's result is `right` or the list of what is wrong with it: `A>B` for A's caller with B's callee, `A>-` and
// `->A` where A refuses the caller's unit or the callee's, `A>~` and `~>A` where buster-opt leaves one of the case's functions
// there to -O0's code. The verdict on a case is that of its own unit line: every case of a pairing runs in a process of its own.
//
// --known FILE lists what isn't right. Anything else than the listed result, or than right where nothing is listed, fails the run.
//   refusal TAB CONFIG TAB COUNT TAB #ISSUE TAB REASON   how often buster refuses a unit, or leaves a function to -O0's code, with these
//                                                       words. A result leaves such a refusal out.
//   split TAB NAME TAB CLANG'S ANSWER TAB GCC'S ANSWER   a rule on which clang and gcc differ
//   CONFIG TAB CASE TAB RESULT TAB CAUSE                 CAUSE is an issue, #N, a split's name, or several of these with commas
// A case where clang and gcc don't call each other needs a split. One where they do, or where a buster side calls neither of them or
// not itself, needs an issue. With a split, RESULT has all that may be wrong, since that can depend on the versions of clang and gcc.
//
// Cases come from a tape of small choices, as wf_gen's do (src/tests/compiler/gen.c): 0 is always the simplest choice, a case's number
// seeds its tape, a token holds one, and a failure shrinks by editing the choices and generating again.
//
// Layout: processes and files; the tape; types (calls_draw_type); a case and its text (calls_draw); the program around the cases
// (calls_around); the judge; shrinking; runs; the faulty compiler and the self-test; main.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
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

#define BUSTER_CALLS_TAPE 256u
#define BUSTER_CALLS_TOKEN (BUSTER_CALLS_TAPE + sizeof("aarch64:scope-v1:"))
#define BUSTER_CALLS_DIGITS 62u // a choice is one letter or digit of a token
#define BUSTER_CALLS_TEXT (64u * 1024u)
#define BUSTER_CALLS_UNIT 50u // cases in a unit
#define BUSTER_CALLS_SPANS 128u
#define BUSTER_CALLS_NODES 256u
#define BUSTER_CALLS_PARAMS 30u // the program names 31 values, the result among them
#define BUSTER_CALLS_SIDES 4u
#define BUSTER_CALLS_ARGS 16u
#define BUSTER_CALLS_JOBS 64u
#define BUSTER_CALLS_KNOWN 4096u
#define BUSTER_CALLS_SPLITS 64u
#define BUSTER_CALLS_REFUSALS 64u
#define BUSTER_CALLS_SEEN 65536u
#define BUSTER_CALLS_REASON 1200u
#define BUSTER_CALLS_RESULT 256u
#define BUSTER_CALLS_SECONDS 60u
#define BUSTER_CALLS_COUNT(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

typedef enum CallsConfig CallsConfig;
enum CallsConfig
{
    CALLS_BASE,
    CALLS_V3,
    CALLS_V4,
    CALLS_AARCH64,
    CALLS_CONFIGS,
};

static const char* const calls_config_names[CALLS_CONFIGS] = { "base", "v3", "v4", "aarch64" };

typedef enum CallsMode CallsMode;
enum CallsMode
{
    CALLS_RANDOM,
    CALLS_ABI_V1,
    CALLS_SCOPE_V1,
    CALLS_PP_V1,
    CALLS_BATCH_V1,
    CALLS_NUM_V1,
    CALLS_LIMIT_V1,
};

typedef struct CallsCfg CallsCfg;
struct CallsCfg
{
    char self[PATH_MAX];
    const char* cc; // NULL: the side is left out
    const char* cc_args[BUSTER_CALLS_ARGS];
    uint32_t cc_arg_count;
    const char* opt;
    const char* clang;
    const char* gcc;
    const char* known;
    const char* token;
    char dir[PATH_MAX - 512];
    bool keep_dir;
    bool quiet;
    uint32_t shrink; // the failures to shrink at most, the first ones
    bool replay_shrink;
    CallsConfig config;
    bool has_config;
    CallsMode mode;
    bool has_cases;
    uint32_t first;
    uint32_t last;
    uint32_t jobs;
    bool has_cc;
    bool has_opt;
    bool has_jobs;
    WfSearch search;
    struct CallsRefusals* refusals; // shared by the jobs
};

// The list's refusals, by what the message says, and how many the run met.
typedef struct CallsRefusals CallsRefusals;
struct CallsRefusals
{
    uint32_t count;
    uint32_t met[BUSTER_CALLS_REFUSALS];
    uint32_t expected[BUSTER_CALLS_REFUSALS];
    char reason[BUSTER_CALLS_REFUSALS][160];
};

// ---------------------------------------------------------------------------
// 1. Processes and files
// ---------------------------------------------------------------------------

// ARGV's exit status, 128 and its signal, or -1. OUT gets what it prints and ERR its messages.
// When CWD is non-NULL, resolves a relative argv[0] before chdir(CWD) in the child.
static int calls_exec_in(const char* cwd, char* const argv[], const char* out, const char* err)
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
            (void)alarm(BUSTER_CALLS_SECONDS);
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

static int calls_exec(char* const argv[], const char* out, const char* err)
{
    return calls_exec_in(NULL, argv, out, err);
}

// PATH's text, or NULL.
static char* calls_read(const char* path)
{
    char* data = NULL;
    FILE* const file = fopen(path, "rb");
    struct stat st;
    if (file != NULL && fstat(fileno(file), &st) == 0)
    {
        data = malloc((size_t)st.st_size + 1u);
        if (data != NULL)
        {
            data[fread(data, 1u, (size_t)st.st_size, file)] = '\0';
        }
    }
    if (file != NULL)
    {
        (void)fclose(file);
    }
    return data;
}

// Removes DIR, which this program made, and what is in it: files, and directories that hold only files.
static void calls_remove_dir(const char* dir, uint32_t depth)
{
    DIR* const d = opendir(dir);
    const struct dirent* entry = NULL;
    while (d != NULL && (entry = readdir(d)) != NULL)
    {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0 && unlinkat(dirfd(d), entry->d_name, 0) != 0 && depth > 0u)
        {
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
            calls_remove_dir(path, depth - 1u);
        }
    }
    if (d != NULL)
    {
        (void)closedir(d);
    }
    (void)rmdir(dir);
}

// ---------------------------------------------------------------------------
// 2. The tape
// ---------------------------------------------------------------------------

typedef struct CallsTape CallsTape;
struct CallsTape
{
    uint8_t draws[BUSTER_CALLS_TAPE];
    CallsMode grammar; // CALLS_RANDOM, CALLS_SCOPE_V1, CALLS_PP_V1, CALLS_BATCH_V1, CALLS_NUM_V1 or CALLS_LIMIT_V1; retained when the shrinker removes every choice
    uint32_t count; // choices given; after them come random ones, or zeros
    uint32_t at;
    uint64_t random; // 0: no random choices
};

// The choices that a part of a case took. Shrinking removes the part, or puts one of its inner parts in its place.
typedef struct CallsSpan CallsSpan;
struct CallsSpan
{
    uint32_t begin;
    uint32_t end;
};

typedef enum CallsKind CallsKind;
enum CallsKind
{
    CALLS_LEAF,
    CALLS_BITS,
    CALLS_PAD_BITS, // an unnamed bit-field
    CALLS_ARRAY,
    CALLS_STRUCT,
    CALLS_UNION,
};

// A type, or a member with its type. Node 0 is void. A record's members are linked from `child` by `next`.
typedef struct CallsNode CallsNode;
struct CallsNode
{
    CallsKind kind;
    uint32_t leaf;  // an index of calls_leaves; a bit-field's type
    uint32_t count; // an array's elements, a bit-field's width
    uint32_t child;
    uint32_t next;
    uint32_t aligned; // of the attribute, or 0
    bool packed;
};

typedef struct CallsParam CallsParam;
struct CallsParam
{
    uint32_t node;
    uint32_t give; // how the caller makes the argument, and
    uint32_t take; // how the callee reads it (calls_put_give, calls_put_take)
};

typedef struct CallsText CallsText;
struct CallsText
{
    char* text;
    size_t length;
};

typedef struct Calls Calls;
struct Calls
{
    CallsTape* tape;
    GenScopeCase scope;
    GenPpCase pp;
    GenBatchCase batch;
    GenNumCase num;
    GenLimitCase* limit;
    CallsConfig config;
    uint32_t id;
    bool overflow; // a limit was reached: the case is left out
    bool narrow;   // draw no vector of more than 16 bytes, but for the configurations without -march
    CallsSpan spans[BUSTER_CALLS_SPANS];
    uint32_t span_count;
    CallsNode nodes[BUSTER_CALLS_NODES];
    uint32_t node_count;
    CallsParam params[BUSTER_CALLS_PARAMS + 1u]; // from 1; 0 is the result, given by the callee and taken by the caller
    uint32_t count;
    uint32_t named; // fewer than count: the others are variable arguments
    CallsText types;
    CallsText caller;
    CallsText callee;
    CallsText around;
};

static uint64_t calls_random(uint64_t* state)
{
    *state += UINT64_C(0x9e3779b97f4a7c15);
    uint64_t z = *state;
    z = (z ^ (z >> 30u)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27u)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31u);
}

static void calls_seed(CallsTape* tape, CallsConfig config, uint32_t number, uint32_t seed)
{
    memset(tape, 0, sizeof(*tape));
    tape->random = (((uint64_t)number << 8) | ((uint64_t)config << 1) | 1) ^ ((uint64_t)seed << 40);
}

// Constrain the beginning of a normal calls_draw tape. The reader, call style and forwarding still vary.
// The resulting token is also a G1 token: neither replay nor the shrinker has to know how we found it.
static void calls_abi_prefix(CallsTape* tape, uint32_t number)
{
    const GenAbiCase row = gen_abi_case(number);
    const uint8_t leaf = gen_abi_types[row.type].leaf;
    const uint8_t give = gen_abi_forms[row.form].give;
    if (gen_abi_places[row.place].slot == 0)
    {
        // Result, leaf, scalar, type, give, take, no named or variable arguments.
        const uint8_t prefix[] = { 1, 0, 0, leaf, give, calls_random(&tape->random) % 3, 0, 0 };
        memcpy(tape->draws, prefix, sizeof(prefix));
        tape->count = sizeof(prefix);
    }
    else
    {
        // Void, one named run, no variable runs, no filler, leaf, scalar, type, give.
        const uint8_t prefix[] = { 0, 1, 0, 0, 0, 0, leaf, give };
        memcpy(tape->draws, prefix, sizeof(prefix));
        tape->count = sizeof(prefix);
    }
}

static void calls_seed_mode(CallsTape* tape, CallsConfig config, CallsMode mode, uint32_t number, uint32_t seed)
{
    calls_seed(tape, config, number, seed);
    if (mode == CALLS_ABI_V1)
    {
        calls_abi_prefix(tape, number);
    }
    else if (mode == CALLS_SCOPE_V1)
    {
        tape->grammar = CALLS_SCOPE_V1;
        tape->count = gen_scope_prefix(tape->draws, number);
    }
    else if (mode == CALLS_PP_V1)
    {
        tape->grammar = CALLS_PP_V1;
        tape->count = gen_pp_prefix(tape->draws, number);
    }
    else if (mode == CALLS_BATCH_V1)
    {
        tape->grammar = CALLS_BATCH_V1;
        tape->count = gen_batch_prefix(tape->draws, number);
    }
    else if (mode == CALLS_NUM_V1)
    {
        tape->grammar = CALLS_NUM_V1;
        tape->count = gen_num_prefix(tape->draws, number);
    }
    else if (mode == CALLS_LIMIT_V1)
    {
        tape->grammar = CALLS_LIMIT_V1;
        tape->count = gen_limit_prefix(tape->draws, number);
    }
}

// A choice below N. A given choice that is too large for this place becomes 0.
static uint32_t calls_pick(Calls* c, uint32_t n)
{
    CallsTape* const t = c->tape;
    uint32_t value = 0u;
    if (t->at < BUSTER_CALLS_TAPE)
    {
        if (t->at < t->count)
        {
            value = t->draws[t->at] < n ? t->draws[t->at] : 0u;
        }
        else if (t->random != 0u)
        {
            value = (uint32_t)(calls_random(&t->random) % n);
        }
        t->draws[t->at] = (uint8_t)value;
        t->at += 1u;
    }
    else
    {
        c->overflow = true;
    }
    return value;
}

static void calls_span(Calls* c, uint32_t begin)
{
    if (c->span_count < BUSTER_CALLS_SPANS && c->tape->at > begin)
    {
        c->spans[c->span_count] = (CallsSpan){
            .begin = begin,
            .end = c->tape->at,
        };
        c->span_count += 1u;
    }
}

static const char calls_digits[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";

static void calls_token(CallsConfig config, const CallsTape* tape, char token[BUSTER_CALLS_TOKEN])
{
    const char* const prefix = tape->grammar == CALLS_SCOPE_V1 ? "scope-v1:" :
                               tape->grammar == CALLS_PP_V1 ? "pp-v1:" :
                               tape->grammar == CALLS_BATCH_V1 ? "batch-v1:" :
                               tape->grammar == CALLS_NUM_V1 ? "num-v1:" :
                               tape->grammar == CALLS_LIMIT_V1 ? "limit-v1:" : "";
    size_t n = (size_t)snprintf(token, BUSTER_CALLS_TOKEN, "%s:%s", calls_config_names[config], prefix);
    for (uint32_t i = 0u; i < tape->count; i += 1u)
    {
        token[n] = calls_digits[tape->draws[i]];
        n += 1u;
    }
    token[n] = '\0';
}

static bool calls_parse_config(const char* text, size_t length, CallsConfig* config)
{
    bool found = false;
    for (uint32_t i = 0u; i < CALLS_CONFIGS && !found; i += 1u)
    {
        found = strlen(calls_config_names[i]) == length && memcmp(calls_config_names[i], text, length) == 0;
        *config = found ? (CallsConfig)i : *config;
    }
    return found;
}

static bool calls_parse_token(const char* token, CallsConfig* config, CallsTape* tape)
{
    const char* const colon = strchr(token, ':');
    memset(tape, 0, sizeof(*tape));
    bool ok = colon != NULL && calls_parse_config(token, (size_t)(colon - token), config);
    const char* digits = ok ? colon + 1 : "";
    if (strncmp(digits, "scope-v1:", sizeof("scope-v1:") - 1) == 0)
    {
        tape->grammar = CALLS_SCOPE_V1;
        digits += sizeof("scope-v1:") - 1;
    }
    else if (strncmp(digits, "pp-v1:", sizeof("pp-v1:") - 1) == 0)
    {
        tape->grammar = CALLS_PP_V1;
        digits += sizeof("pp-v1:") - 1;
    }
    else if (strncmp(digits, "batch-v1:", sizeof("batch-v1:") - 1) == 0)
    {
        tape->grammar = CALLS_BATCH_V1;
        digits += sizeof("batch-v1:") - 1;
    }
    else if (strncmp(digits, "num-v1:", sizeof("num-v1:") - 1) == 0)
    {
        tape->grammar = CALLS_NUM_V1;
        digits += sizeof("num-v1:") - 1;
    }
    else if (strncmp(digits, "limit-v1:", sizeof("limit-v1:") - 1) == 0)
    {
        tape->grammar = CALLS_LIMIT_V1;
        digits += sizeof("limit-v1:") - 1;
    }
    for (const char* at = digits; ok && *at != '\0'; at += 1)
    {
        const char* const digit = strchr(calls_digits, *at);
        ok = digit != NULL && tape->count < BUSTER_CALLS_TAPE;
        if (ok)
        {
            tape->draws[tape->count] = (uint8_t)(digit - calls_digits);
            tape->count += 1u;
        }
    }
    if (ok && *config == CALLS_AARCH64 && tape->grammar == CALLS_NUM_V1)
    {
        ok = false;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 3. Types
// ---------------------------------------------------------------------------

typedef struct CallsLeaf CallsLeaf;
struct CallsLeaf
{
    const char* name;
    const char* promoted; // what va_arg asks for, where that is another type
    char use;             // i: compared as a long long; b: that, and _Bool; l, L: long double and its complex type, which have padding; else 0
    uint32_t bits;        // of a type that a bit-field can have
};

#define BUSTER_CALLS_SCALARS 23u
#define BUSTER_CALLS_X86_SCALARS 1u // the last of them, which AArch64's compilers don't have

#define BUSTER_CALLS_LEAF(id, expr, spelling, width, sign, promotion, use, leaf, ...) [leaf] = { spelling, promotion, use, use == 'i' || use == 'b' ? width : 0 },
static const CallsLeaf calls_leaves[] = {
    BUSTER_GEN_ABI_TYPES(BUSTER_CALLS_LEAF)
    [5] = { "char", "int", 'i', 8 },
    [12] = { "long long", NULL, 'i', 64 },
    { "unsigned long long", NULL, 'i', 64u },
    { "enum E", NULL, 'i', 0u },
    { "void *", NULL, 0, 0u },
    [19] = { "_Complex float", NULL, 0, 0 },
    { "_Complex double", NULL, 0, 0u },
    { "_Complex long double", NULL, 'L', 0u },
    { "__float128", NULL, 0, 0u },
    // Vectors, eight of each size, the prelude's names.
#define BUSTER_CALLS_VECTORS(bytes)                                                                                          \
    { "Char" #bytes, NULL, 0, 0u }, { "Short" #bytes, NULL, 0, 0u }, { "Int" #bytes, NULL, 0, 0u }, { "Long" #bytes, NULL, 0, 0u }, { "Float" #bytes, NULL, 0, 0u }, \
        { "Double" #bytes, NULL, 0, 0u }, { "UChar" #bytes, NULL, 0, 0u }, { "ULong" #bytes, NULL, 0, 0u }
    BUSTER_CALLS_VECTORS(16),
    BUSTER_CALLS_VECTORS(8),
    BUSTER_CALLS_VECTORS(32),
    BUSTER_CALLS_VECTORS(64),
};
#undef BUSTER_CALLS_LEAF

// The first lines of every unit. HOW is for the self-test, which gives the functions another convention.
#define BUSTER_CALLS_TYPEDEFS(bytes)                                                                                         \
    "typedef char Char" #bytes " __attribute__((vector_size(" #bytes "))); typedef short Short" #bytes " __attribute__((vector_size(" #bytes "))); "    \
    "typedef int Int" #bytes " __attribute__((vector_size(" #bytes "))); typedef long Long" #bytes " __attribute__((vector_size(" #bytes "))); "        \
    "typedef float Float" #bytes " __attribute__((vector_size(" #bytes "))); typedef double Double" #bytes " __attribute__((vector_size(" #bytes "))); " \
    "typedef unsigned char UChar" #bytes " __attribute__((vector_size(" #bytes "))); typedef unsigned long ULong" #bytes " __attribute__((vector_size(" #bytes "))); "
static const char calls_prelude[] =
    "#ifndef HOW\n#define HOW\n#endif\n"
    "typedef __builtin_va_list List; void *memcpy(void *, const void *, unsigned long); void *memset(void *, int, unsigned long); enum E { E0, E1 = 0x7fffffff }; "
    BUSTER_CALLS_TYPEDEFS(8) BUSTER_CALLS_TYPEDEFS(16) BUSTER_CALLS_TYPEDEFS(32) BUSTER_CALLS_TYPEDEFS(64)
    "extern unsigned char *in[]; extern long long wide[]; void see(int, const void *, unsigned long, unsigned long); void see_int(int, long long); void kept(int, const void *);";

static void __attribute__((format(printf, 3, 4))) calls_put(Calls* c, CallsText* t, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    const size_t room = BUSTER_CALLS_TEXT - t->length;
    const int n = vsnprintf(t->text + t->length, room, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= room)
    {
        c->overflow = true;
        t->text[t->length] = '\0';
    }
    else
    {
        t->length += (size_t)n;
    }
}

static uint32_t calls_node(Calls* c, CallsNode node)
{
    uint32_t index = 1u;
    if (c->node_count < BUSTER_CALLS_NODES)
    {
        index = c->node_count;
        c->nodes[index] = node;
        c->node_count += 1u;
    }
    else
    {
        c->overflow = true;
    }
    return index;
}

static uint32_t calls_draw_scalar(Calls* c)
{
    return calls_pick(c, c->config == CALLS_AARCH64 ? BUSTER_CALLS_SCALARS - BUSTER_CALLS_X86_SCALARS : BUSTER_CALLS_SCALARS);
}

// A vector: 16 or 8 bytes, and at times 32 or 64. Those are most of them where they go in registers.
static uint32_t calls_draw_vector(Calls* c)
{
    static const uint8_t narrow[] = { 0u, 1u, 0u, 1u, 0u, 1u, 0u, 1u, 0u, 1u, 0u, 1u, 0u, 1u, 2u, 3u };
    static const uint8_t v3[] = { 2u, 0u, 2u, 2u, 1u, 2u, 2u, 0u };
    static const uint8_t v4[] = { 3u, 2u, 0u, 3u, 2u, 1u, 3u, 2u };
    const bool wide = c->config == CALLS_V3 || c->config == CALLS_V4;
    const uint32_t size = calls_pick(c, wide ? 8u : 16u);
    const uint32_t group = wide && c->narrow ? size & 1u : c->config == CALLS_V3 ? v3[size] : c->config == CALLS_V4 ? v4[size] : narrow[size];
    return BUSTER_CALLS_SCALARS + group * 8u + calls_pick(c, 8u);
}

static uint32_t calls_draw_leaf(Calls* c)
{
    const bool wide = c->config == CALLS_V3 || c->config == CALLS_V4;
    return calls_pick(c, wide ? 2u : 6u) == 1u ? calls_draw_vector(c) : calls_draw_scalar(c);
}

static uint32_t calls_draw_alignment(Calls* c, uint32_t odds)
{
    static const uint8_t alignments[] = { 16u, 32u, 8u, 64u };
    return calls_pick(c, odds) == odds - 1u ? alignments[calls_pick(c, 4u)] : 0u;
}

// A struct or union. DEPTH bounds the recursion.
static uint32_t calls_draw_record(Calls* c, uint32_t depth)
{
    static const uint8_t lengths[] = { 2u, 3u, 1u, 4u, 5u, 7u, 8u, 9u, 16u, 17u, 24u, 33u };
    const uint32_t begin = c->tape->at;
    CallsNode record = {
        .kind = calls_pick(c, 6u) == 5u ? CALLS_UNION : CALLS_STRUCT,
    };
    const uint32_t shape = calls_pick(c, 8u); // equal members, an array, or members of any kind
    const uint32_t equal = shape < 3u ? calls_draw_leaf(c) : 0u;
    // One in 28 is empty.
    const uint32_t members = shape == 2u ? 1u : shape == 7u ? calls_pick(c, 4u) : 1u + calls_pick(c, shape < 2u ? 5u : 4u);
    uint32_t last = 0u;
    for (uint32_t i = 0u; i < members; i += 1u)
    {
        const uint32_t start = c->tape->at;
        CallsNode member = {
            .kind = CALLS_LEAF,
            .leaf = equal,
        };
        if (shape == 2u)
        {
            const uint32_t length = lengths[calls_pick(c, BUSTER_CALLS_COUNT(lengths))];
            member.kind = CALLS_ARRAY;
            member.count = length > 5u && equal != 5u ? length % 5u + 1u : length; // long ones have char only
        }
        else if (shape > 2u)
        {
            const uint32_t kind = calls_pick(c, 12u);
            if (kind < 7u || (kind > 9u && depth == 0u))
            {
                member.leaf = calls_draw_leaf(c);
            }
            else if (kind < 9u)
            {
                const uint32_t type = calls_draw_scalar(c);
                const uint32_t bits = calls_leaves[type].bits;
                member.leaf = bits > 0u ? type : 0u;
                member.kind = calls_pick(c, 6u) == 5u ? CALLS_PAD_BITS : CALLS_BITS;
                member.count = 1u + calls_pick(c, 62u) % (bits > 0u ? bits : 32u);
            }
            else if (kind == 9u)
            {
                member.kind = CALLS_ARRAY;
                member.leaf = calls_draw_leaf(c);
                member.count = 1u + calls_pick(c, 4u);
            }
            else
            {
                const uint32_t inner = calls_draw_record(c, depth - 1u);
                member.kind = kind == 10u ? CALLS_STRUCT : CALLS_ARRAY; // of the record `child`
                member.child = inner;
                member.count = 1u + (kind == 10u ? 0u : calls_pick(c, 3u));
            }
        }
        if (member.kind != CALLS_BITS && member.kind != CALLS_PAD_BITS)
        {
            member.aligned = calls_draw_alignment(c, 16u);
        }
        const uint32_t index = calls_node(c, member);
        if (last == 0u)
        {
            record.child = index;
        }
        else
        {
            c->nodes[last].next = index;
        }
        last = index;
        calls_span(c, start);
    }
    record.packed = calls_pick(c, 12u) == 11u;
    record.aligned = calls_draw_alignment(c, 12u);
    const uint32_t index = calls_node(c, record);
    calls_span(c, begin);
    return index;
}

static uint32_t calls_draw_type(Calls* c)
{
    const uint32_t begin = c->tape->at;
    uint32_t index = 0u;
    if (calls_pick(c, 2u) == 0u)
    {
        const uint32_t leaf = calls_draw_leaf(c);
        index = calls_node(c, (CallsNode){ .kind = CALLS_LEAF, .leaf = leaf });
    }
    else
    {
        index = calls_draw_record(c, 2u);
    }
    calls_span(c, begin);
    return index;
}

static bool calls_is_record(const CallsNode* n)
{
    return n->kind == CALLS_STRUCT || n->kind == CALLS_UNION;
}

// The name of a parameter's type.
static const char* calls_type(const Calls* c, uint32_t node, char name[48])
{
    const CallsNode* const n = &c->nodes[node];
    if (node == 0u)
    {
        snprintf(name, 48u, "void");
    }
    else if (n->kind == CALLS_LEAF)
    {
        snprintf(name, 48u, "%s", calls_leaves[n->leaf].name);
    }
    else
    {
        snprintf(name, 48u, "%s S%u_%u", n->kind == CALLS_UNION ? "union" : "struct", c->id, node);
    }
    return name;
}

// A member that is a record, or an array of one, has the record as its child.
static bool calls_holds_record(const CallsNode* member)
{
    return member->child != 0u;
}

// Declares the record NODE, the ones inside it first.
static void calls_put_record(Calls* c, uint32_t node)
{
    CallsText* const t = &c->types;
    const CallsNode* const record = &c->nodes[node];
    char name[48];
    for (uint32_t m = record->child; m != 0u; m = c->nodes[m].next)
    {
        if (calls_holds_record(&c->nodes[m]))
        {
            calls_put_record(c, c->nodes[m].child);
        }
    }
    calls_put(c, t, "%s { ", calls_type(c, node, name));
    for (uint32_t m = record->child; m != 0u; m = c->nodes[m].next)
    {
        const CallsNode* const member = &c->nodes[m];
        calls_put(c, t, "%s", calls_holds_record(member) ? calls_type(c, member->child, name) : calls_leaves[member->leaf].name);
        if (member->kind == CALLS_PAD_BITS)
        {
            calls_put(c, t, " : %u", member->count);
        }
        else if (member->kind == CALLS_BITS)
        {
            calls_put(c, t, " m%u : %u", m, member->count);
        }
        else if (member->kind == CALLS_ARRAY)
        {
            calls_put(c, t, " m%u[%u]", m, member->count);
        }
        else
        {
            calls_put(c, t, " m%u", m);
        }
        if (member->aligned != 0u)
        {
            calls_put(c, t, " __attribute__((aligned(%u)))", member->aligned);
        }
        calls_put(c, t, "; ");
    }
    calls_put(c, t, "}");
    if (record->packed)
    {
        calls_put(c, t, " __attribute__((packed))");
    }
    if (record->aligned != 0u)
    {
        calls_put(c, t, " __attribute__((aligned(%u)))", record->aligned);
    }
    calls_put(c, t, "; ");
}

static void calls_put_members(Calls* c, CallsText* t, uint32_t record, const char* path, const char* to, const char* from);

// What is done with the object PATH of the type NODE, a leaf or a record: TO's is assigned from FROM's, a union as a whole; or with no
// FROM the program's marks for its bytes.
static void calls_put_object(Calls* c, CallsText* t, uint32_t record, uint32_t leaf, const char* path, const char* to, const char* from)
{
    if (record != 0u && (from == NULL || c->nodes[record].kind == CALLS_STRUCT))
    {
        calls_put_members(c, t, record, path, to, from);
    }
    else if (from != NULL)
    {
        calls_put(c, t, "%s%s = %s%s; ", to, path, from, path);
    }
    else
    {
        const char use = calls_leaves[leaf].use;
        calls_put(c, t, "%s(%s); ", use == 'b' ? "BOOL" : use == 'l' ? "X87" : use == 'L' ? "X87S" : "ALL", path);
    }
}

static void calls_put_members(Calls* c, CallsText* t, uint32_t record, const char* path, const char* to, const char* from)
{
    for (uint32_t m = c->nodes[record].child; m != 0u; m = c->nodes[m].next)
    {
        const CallsNode* const member = &c->nodes[m];
        char inner[128];
        if (member->kind == CALLS_BITS && from == NULL)
        {
            calls_put(c, t, "BITS(%s.m%u); ", path, m);
        }
        else if (member->kind == CALLS_ARRAY)
        {
            for (uint32_t i = 0u; i < member->count; i += 1u)
            {
                snprintf(inner, sizeof(inner), "%s.m%u[%u]", path, m, i);
                calls_put_object(c, t, member->child, member->leaf, inner, to, from);
            }
        }
        else if (member->kind != CALLS_PAD_BITS)
        {
            snprintf(inner, sizeof(inner), "%s.m%u", path, m);
            calls_put_object(c, t, member->child, member->leaf, inner, to, from);
        }
    }
}

// ---------------------------------------------------------------------------
// 4. A case and its text
// ---------------------------------------------------------------------------

static bool calls_is_int(const Calls* c, uint32_t node)
{
    const CallsNode* const n = &c->nodes[node];
    return node != 0u && n->kind == CALLS_LEAF && (calls_leaves[n->leaf].use == 'i' || calls_leaves[n->leaf].use == 'b');
}

static bool calls_is_promoted(const Calls* c, uint32_t node)
{
    const CallsNode* const n = &c->nodes[node];
    return n->kind == CALLS_LEAF && calls_leaves[n->leaf].promoted != NULL;
}

// Statements that make the value K, and in VALUE the expression that it is then given as: a variable, the object where the program
// keeps the value, or a variable that was assigned member by member. An integer's third way is a long long with other bits above the
// type's, which the call or the return converts, or a cast where CAST.
static void calls_put_give(Calls* c, CallsText* t, uint32_t k, bool cast, char value[96])
{
    const CallsParam* const p = &c->params[k];
    char type[48], to[16], from[96];
    (void)calls_type(c, p->node, type);
    if (c->tape->grammar == CALLS_SCOPE_V1)
    {
        calls_put(c, t, "%s", c->scope.text);
        snprintf(value, 96, "trace");
    }
    else if (c->tape->grammar == CALLS_PP_V1)
    {
        calls_put(c, t, "%s", c->pp.text);
        snprintf(value, 96, "trace");
    }
    else if (c->tape->grammar == CALLS_BATCH_V1)
    {
        calls_put(c, t, "%s", c->batch.text);
        snprintf(value, 96, "trace");
    }
    else if (c->tape->grammar == CALLS_NUM_V1)
    {
        calls_put(c, t, "%s", c->num.text);
        snprintf(value, 96, "trace");
    }
    else if (c->tape->grammar == CALLS_LIMIT_V1)
    {
        calls_put(c, t, "%s", c->limit->body);
        snprintf(value, 96, "trace");
    }
    else if (p->give == 1u)
    {
        snprintf(value, 96u, "*(%s *)in[%u]", type, k);
    }
    else if (p->give == 2u && calls_is_int(c, p->node))
    {
        snprintf(value, 96u, cast ? "(%s)wide[%u]" : "%.0swide[%u]", type, k);
    }
    else if (p->give == 2u && c->nodes[p->node].kind == CALLS_STRUCT)
    {
        snprintf(to, sizeof(to), "v%u", k);
        snprintf(from, sizeof(from), "(*(%s *)in[%u])", type, k);
        calls_put(c, t, "%s v%u; ", type, k);
        calls_put_members(c, t, p->node, "", to, from);
        snprintf(value, 96u, "v%u", k);
    }
    else
    {
        calls_put(c, t, "%s v%u; memcpy(&v%u, in[%u], sizeof(v%u)); ", type, k, k, k, k);
        snprintf(value, 96u, "v%u", k);
    }
}

static bool calls_has_variable(const Calls* c, uint32_t k)
{
    const CallsParam* const p = &c->params[k];
    return p->give == 0u || (p->give == 2u && !calls_is_int(c, p->node));
}

// Statements that show the program the value K, which is in the variable NAME: by its address, and then the variable is overwritten; as
// a copy; or as a copy made member by member. An integer goes by value, or by its address.
static void calls_put_take(Calls* c, CallsText* t, uint32_t k, const char* name)
{
    const CallsParam* const p = &c->params[k];
    char type[48], copy[16];
    (void)calls_type(c, p->node, type);
    if (calls_is_int(c, p->node) && p->take != 1u)
    {
        calls_put(c, t, "see_int(%u, %s); ", k, name);
    }
    else if (p->take == 0u || calls_is_int(c, p->node))
    {
        calls_put(c, t, "see(%u, &%s, sizeof(%s), __alignof__(%s)); memset(&%s, 90, sizeof(%s)); ", k, name, name, type, name, name);
    }
    else
    {
        snprintf(copy, sizeof(copy), "w%u", k);
        if (p->take == 2u && c->nodes[p->node].kind == CALLS_STRUCT)
        {
            calls_put(c, t, "%s %s; ", type, copy);
            calls_put_members(c, t, p->node, "", copy, name);
        }
        else
        {
            calls_put(c, t, "%s %s = %s; ", type, copy, name);
        }
        calls_put(c, t, "see(%u, &%s, sizeof(%s), __alignof__(%s)); ", k, copy, copy, type);
    }
}

// Takes the variable arguments from the va_list `list`.
static void calls_put_variable(Calls* c, CallsText* t)
{
    for (uint32_t k = c->named + 1u; k <= c->count; k += 1u)
    {
        char type[48], name[16];
        (void)calls_type(c, c->params[k].node, type);
        snprintf(name, sizeof(name), "a%u", k);
        const char* const promoted = calls_is_promoted(c, c->params[k].node) ? calls_leaves[c->nodes[c->params[k].node].leaf].promoted : type;
        calls_put(c, t, "%s %s = __builtin_va_arg(list, %s); ", type, name, promoted);
        calls_put_take(c, t, k, name);
    }
}

typedef enum CallsBody CallsBody;
enum CallsBody
{
    CALLS_READS,
    CALLS_FORWARDS, // f first passes its arguments on to g in the caller's unit, in another order; or it passes its va_list
};

// The parameters' list, with names or without. ORDER holds their numbers.
static void calls_put_parameters(Calls* c, CallsText* t, const uint32_t* order, bool names)
{
    for (uint32_t i = 0u; i < c->named; i += 1u)
    {
        char type[48];
        calls_put(c, t, "%s%s", i > 0u ? ", " : "", calls_type(c, c->params[order[i]].node, type));
        if (names)
        {
            calls_put(c, t, " a%u", order[i]);
        }
    }
    calls_put(c, t, "%s", c->count > c->named ? ", ..." : c->count == 0u ? "void" : "");
}

// The scope trace crosses the call as one unsigned long. Use the ordinary call styles, forwarding
// and integer reader, with the predicted trace in place of the usual register pattern.
static void calls_scope_signature(Calls* c)
{
    for (uint32_t i = 0; i < GEN_SCOPE_DRAWS; i += 1)
    {
        (void)calls_pick(c, gen_scope_limits[i]);
    }
    c->overflow = !gen_scope_case(&c->scope, c->tape->draws);
    c->count = c->scope.slot;
    c->named = c->count;
    c->params[0] = (CallsParam){ 0 };
    c->params[c->scope.slot] = (CallsParam){
        .node = calls_node(c, (CallsNode){ .kind = CALLS_LEAF, .leaf = gen_abi_types[GEN_ABI_ULONG].leaf }),
    };
}

// The preprocessing trace crosses the call as one unsigned long.
static void calls_pp_signature(Calls* c)
{
    for (uint32_t i = 0; i < GEN_PP_DRAWS; i += 1)
    {
        (void)calls_pick(c, gen_pp_limits[i]);
    }
    c->overflow = !gen_pp_case(&c->pp, c->tape->draws);
    c->count = c->pp.slot;
    c->named = c->count;
    c->params[0] = (CallsParam){ 0 };
    c->params[c->pp.slot] = (CallsParam){
        .node = calls_node(c, (CallsNode){ .kind = CALLS_LEAF, .leaf = gen_abi_types[GEN_ABI_ULONG].leaf }),
    };
}

// The batch-state isolation trace crosses the call as one unsigned long.
static void calls_batch_signature(Calls* c)
{
    for (uint32_t i = 0; i < GEN_BATCH_DRAWS; i += 1)
    {
        (void)calls_pick(c, gen_batch_limits[i]);
    }
    c->overflow = !gen_batch_case(&c->batch, c->tape->draws);
    c->count = c->batch.slot;
    c->named = c->count;
    c->params[0] = (CallsParam){ 0 };
    c->params[c->batch.slot] = (CallsParam){
        .node = calls_node(c, (CallsNode){ .kind = CALLS_LEAF, .leaf = gen_abi_types[GEN_ABI_ULONG].leaf }),
    };
}

// The numeric boundary hash crosses the call as one unsigned long.
static void calls_num_signature(Calls* c)
{
    for (uint32_t i = 0; i < GEN_NUM_DRAWS; i += 1)
    {
        (void)calls_pick(c, gen_num_limits[i]);
    }
    c->overflow = !gen_num_case(&c->num, c->tape->draws);
    c->count = c->num.slot;
    c->named = c->count;
    c->params[0] = (CallsParam){ 0 };
    c->params[c->num.slot] = (CallsParam){
        .node = calls_node(c, (CallsNode){ .kind = CALLS_LEAF, .leaf = gen_abi_types[GEN_ABI_ULONG].leaf }),
    };
}

// The registered limit probe crosses the call as one unsigned long.
static void calls_limit_signature(Calls* c)
{
    for (uint32_t i = 0; i < GEN_LIMIT_DRAWS; i += 1)
    {
        (void)calls_pick(c, gen_limit_limits[i]);
    }
    if (c->limit == NULL)
    {
        c->limit = calloc(1, sizeof(GenLimitCase));
    }
    c->overflow = c->limit == NULL || !gen_limit_case(c->limit, c->tape->draws);
    if (!c->overflow)
    {
        c->count = c->limit->slot;
        c->named = c->count;
        c->params[0] = (CallsParam){ 0 };
        c->params[c->limit->slot] = (CallsParam){
            .node = calls_node(c, (CallsNode){ .kind = CALLS_LEAF, .leaf = gen_abi_types[GEN_ABI_ULONG].leaf }),
        };
    }
}

// Arguments come in runs of one type, so that registers run out, and some runs are only there for that.
static void calls_signature(Calls* c)
{
    c->params[0] = (CallsParam){ 0 };
    if (calls_pick(c, 3u) != 0u)
    {
        c->params[0].node = calls_draw_type(c);
        c->params[0].give = calls_pick(c, 3u);
        c->params[0].take = calls_pick(c, 3u);
    }
    c->count = 0u;
    c->named = 0u;
    const uint32_t runs = calls_pick(c, 7u);
    const uint32_t variable_runs = calls_pick(c, 4u) == 3u ? 1u + calls_pick(c, 4u) : 0u;
    // clang and gcc differ on the named wide vectors of a function with variable arguments, so few cases have any.
    const bool narrow = variable_runs > 0u && calls_pick(c, 16u) != 15u;
    for (uint32_t r = 0u; r < runs + variable_runs + (variable_runs > 0u && runs == 0u ? 1u : 0u); r += 1u)
    {
        const uint32_t begin = c->tape->at;
        const uint32_t filler = calls_pick(c, 6u);
        c->narrow = narrow && r < (runs > 0u ? runs : 1u);
        CallsParam p = { 0 };
        p.node = filler == 4u || filler == 5u ? calls_node(c, (CallsNode){ .kind = CALLS_LEAF, .leaf = filler == 4u ? 2u : 1u }) : calls_draw_type(c);
        const uint32_t repeat = 1u + (filler >= 4u ? calls_pick(c, 8u) : filler == 3u ? calls_pick(c, 4u) : 0u);
        p.give = calls_pick(c, 3u);
        p.take = calls_pick(c, 3u);
        for (uint32_t i = 0u; i < repeat && c->count < BUSTER_CALLS_PARAMS; i += 1u)
        {
            c->count += 1u;
            c->params[c->count] = p;
        }
        c->named = r < (runs > 0u ? runs : 1u) ? c->count : c->named;
        calls_span(c, begin);
    }
}

// Draws a case from TAPE and writes its lines. False when a limit was reached. TAPE's count becomes the choices that the case took.
static bool calls_draw(Calls* c, CallsConfig config, CallsTape* tape, uint32_t id)
{
    tape->at = 0u;
    c->tape = tape;
    c->config = config;
    c->id = id;
    c->overflow = false;
    c->narrow = false;
    c->span_count = 0u;
    c->node_count = 1u;
    memset(c->nodes, 0, sizeof(c->nodes[0]));
    c->types.length = 0u;
    c->caller.length = 0u;
    c->callee.length = 0u;
    c->around.length = 0u;
    c->types.text[0] = '\0';
    if (tape->grammar == CALLS_SCOPE_V1)
    {
        calls_scope_signature(c);
    }
    else if (tape->grammar == CALLS_PP_V1)
    {
        calls_pp_signature(c);
    }
    else if (tape->grammar == CALLS_BATCH_V1)
    {
        calls_batch_signature(c);
    }
    else if (tape->grammar == CALLS_NUM_V1)
    {
        calls_num_signature(c);
    }
    else if (tape->grammar == CALLS_LIMIT_V1)
    {
        calls_limit_signature(c);
    }
    else
    {
        calls_signature(c);
    }
    const uint32_t how = calls_pick(c, 4u); // a direct call, one through a pointer, one without a prototype
    const CallsBody body = calls_pick(c, 4u) == 3u && c->count > 0u ? CALLS_FORWARDS : CALLS_READS;
    const uint32_t turn = body == CALLS_FORWARDS ? calls_pick(c, BUSTER_CALLS_PARAMS) : 0u;
    const bool variable = c->count > c->named;
    bool promoted = false;
    uint32_t order[BUSTER_CALLS_PARAMS] = { 0u };
    uint32_t turned[BUSTER_CALLS_PARAMS] = { 0u };
    for (uint32_t i = 0u; i < c->named; i += 1u)
    {
        order[i] = i + 1u;
        turned[i] = turn == 0u ? c->named - i : (i + turn) % c->named + 1u; // reversed, or turned round
        promoted = promoted || calls_is_promoted(c, c->params[i + 1u].node);
    }
    const bool bare = how == 3u && !variable && !promoted; // these can be called without a prototype

    for (uint32_t i = 1u; i < c->node_count; i += 1u)
    {
        bool parameter = false;
        for (uint32_t k = 0u; k <= c->count; k += 1u)
        {
            parameter = parameter || c->params[k].node == i;
        }
        if (parameter && calls_is_record(&c->nodes[i]))
        {
            calls_put_record(c, i);
        }
    }

    // The caller's unit.
    char type[48], value[96];
    CallsText* t = &c->caller;
    (void)calls_type(c, c->params[0].node, type);
    calls_put(c, t, "%s%s HOW f%u(", c->types.text, type, id);
    if (!bare)
    {
        calls_put_parameters(c, t, order, false);
    }
    calls_put(c, t, "); ");
    if (body == CALLS_FORWARDS && variable)
    {
        calls_put(c, t, "void g%u(List list) { ", id);
        calls_put_variable(c, t);
        calls_put(c, t, "} ");
    }
    else if (body == CALLS_FORWARDS)
    {
        calls_put(c, t, "void HOW g%u(", id);
        calls_put_parameters(c, t, turned, true);
        calls_put(c, t, ") { ");
        for (uint32_t k = 1u; k <= c->count; k += 1u)
        {
            char name[16];
            snprintf(name, sizeof(name), "a%u", k);
            calls_put_take(c, t, k, name);
        }
        calls_put(c, t, "} ");
    }
    calls_put(c, t, "void c%u(void) { ", id);
    char (*const values)[96] = calloc(BUSTER_CALLS_PARAMS + 1u, 96u);
    for (uint32_t k = 1u; k <= c->count && values != NULL; k += 1u)
    {
        calls_put_give(c, t, k, k > c->named || bare, values[k]);
    }
    if (how == 1u)
    {
        calls_put(c, t, "%s (HOW *volatile pointer)(", type);
        calls_put_parameters(c, t, order, false);
        calls_put(c, t, ") = f%u; ", id);
    }
    if (c->params[0].node != 0u)
    {
        calls_put(c, t, "%s a0 = ", calls_is_int(c, c->params[0].node) && c->params[0].take != 1u ? "long long" : type);
    }
    if (how == 1u)
    {
        calls_put(c, t, "pointer(");
    }
    else
    {
        calls_put(c, t, "f%u(", id);
    }
    for (uint32_t k = 1u; k <= c->count && values != NULL; k += 1u)
    {
        calls_put(c, t, "%s%s", k > 1u ? ", " : "", values[k]);
    }
    calls_put(c, t, "); ");
    c->overflow = c->overflow || values == NULL;
    free(values);
    if (c->params[0].node != 0u)
    {
        calls_put_take(c, t, 0u, "a0");
    }
    for (uint32_t k = 1u; k <= c->count; k += 1u)
    {
        if (tape->grammar == CALLS_RANDOM && calls_has_variable(c, k))
        {
            calls_put(c, t, "kept(%u, &v%u); ", k, k);
        }
    }
    calls_put(c, t, "}");

    // The callee's.
    t = &c->callee;
    calls_put(c, t, "%s", c->types.text);
    if (body == CALLS_FORWARDS && variable)
    {
        calls_put(c, t, "void g%u(List); ", id);
    }
    else if (body == CALLS_FORWARDS)
    {
        calls_put(c, t, "void HOW g%u(", id);
        calls_put_parameters(c, t, turned, false);
        calls_put(c, t, "); ");
    }
    calls_put(c, t, "%s HOW f%u(", type, id);
    calls_put_parameters(c, t, order, true);
    calls_put(c, t, ") { ");
    if (body == CALLS_FORWARDS && !variable)
    {
        calls_put(c, t, "g%u(", id);
        for (uint32_t i = 0u; i < c->named; i += 1u)
        {
            calls_put(c, t, "%sa%u", i > 0u ? ", " : "", turned[i]);
        }
        calls_put(c, t, "); ");
    }
    for (uint32_t k = 1u; k <= c->named; k += 1u)
    {
        char name[16];
        snprintf(name, sizeof(name), "a%u", k);
        calls_put_take(c, t, k, name);
    }
    if (variable)
    {
        calls_put(c, t, "List list; __builtin_va_start(list, a%u); ", c->named);
        if (body == CALLS_FORWARDS)
        {
            calls_put(c, t, "g%u(list); ", id);
        }
        else
        {
            calls_put_variable(c, t);
        }
        calls_put(c, t, "__builtin_va_end(list); ");
    }
    if (c->params[0].node != 0u)
    {
        calls_put_give(c, t, 0u, false, value);
        calls_put(c, t, "return %s; ", value);
    }
    calls_put(c, t, "}");

    // The program's: for each value its type's size and alignment, which bytes are its value, and what an integer is as a long long.
    t = &c->around;
    calls_put(c, t, "%s", c->types.text);
    for (uint32_t k = 0u; k <= c->count; k += 1u)
    {
        const uint32_t node = c->params[k].node;
        if (node != 0u && (k == 0u || node != c->params[k - 1u].node))
        {
            (void)calls_type(c, node, type);
            calls_put(c, t, "static void mark%u_%u(void *pt, void *pb) { %s *t = pt, *b = pb; (void)t; (void)b; ", id, k, type);
            calls_put_object(c, t, calls_is_record(&c->nodes[node]) ? node : 0u, c->nodes[node].leaf, "", NULL, NULL);
            calls_put(c, t, "} ");
            if (tape->grammar == CALLS_SCOPE_V1 || tape->grammar == CALLS_PP_V1 || tape->grammar == CALLS_BATCH_V1 ||
                tape->grammar == CALLS_NUM_V1 || tape->grammar == CALLS_LIMIT_V1)
            {
                const uint32_t expected = tape->grammar == CALLS_SCOPE_V1 ? c->scope.expected :
                                          tape->grammar == CALLS_PP_V1 ? c->pp.expected :
                                          tape->grammar == CALLS_BATCH_V1 ? c->batch.expected :
                                          tape->grammar == CALLS_NUM_V1 ? c->num.expected : c->limit->expected;
                calls_put(c, t, "static long long value%u_%u(const void *p) { (void)p; return %u; } ", id, k, expected);
            }
            else if (calls_is_int(c, node))
            {
                calls_put(c, t, "static long long value%u_%u(const void *p) { return *(const %s *)p; } ", id, k, type);
            }
        }
    }
    calls_put(c, t, "static const Info info%u[] = { ", id);
    uint32_t shown = 0u;
    for (uint32_t k = 0u; k <= c->count; k += 1u)
    {
        const uint32_t node = c->params[k].node;
        shown = k > 0u && node == c->params[k - 1u].node ? shown : k;
        if (node == 0u)
        {
            calls_put(c, t, "{ 0 }, ");
        }
        else
        {
            (void)calls_type(c, node, type);
            calls_put(c, t, "{ \"%s\", sizeof(%s), __alignof__(%s), mark%u_%u, ", type, type, type, id, shown);
            if (calls_is_int(c, node))
            {
                calls_put(c, t, "value%u_%u }, ", id, shown);
            }
            else
            {
                calls_put(c, t, "0 }, ");
            }
        }
    }
    calls_put(c, t, "}; WEAK void f%u(void) { missing(\"callee\"); } WEAK void g%u(void) { missing(\"caller\"); } WEAK void c%u(void) { missing(\"caller\"); }", id, id, id);
    tape->count = tape->at;
    tape->random = 0;
    while (tape->count > 0u && tape->draws[tape->count - 1u] == 0u)
    {
        tape->count -= 1u;
    }
    return !c->overflow;
}

static void calls_delete(Calls* c)
{
    if (c != NULL)
    {
        free(c->types.text);
        free(c->caller.text);
        free(c->callee.text);
        free(c->around.text);
        free(c->limit);
        free(c);
    }
}

static Calls* calls_new(void)
{
    Calls* c = calloc(1u, sizeof(Calls));
    if (c != NULL)
    {
        c->types.text = malloc(BUSTER_CALLS_TEXT);
        c->caller.text = malloc(BUSTER_CALLS_TEXT);
        c->callee.text = malloc(BUSTER_CALLS_TEXT);
        c->around.text = malloc(BUSTER_CALLS_TEXT);
        if (c->types.text == NULL || c->caller.text == NULL || c->callee.text == NULL || c->around.text == NULL)
        {
            calls_delete(c);
            c = NULL;
        }
    }
    return c;
}

// ---------------------------------------------------------------------------
// 5. The program around the cases
// ---------------------------------------------------------------------------

// Prints `CASE TAB ok|wrong|missing TAB WHY` for each case. WHY is the first thing that was wrong.
static const char calls_around[] =
    "#include <alloca.h>\n#include <signal.h>\n#include <stdarg.h>\n#include <stdio.h>\n#include <sys/mman.h>\n#include <sys/wait.h>\n#include <unistd.h>\n"
    "#define WEAK __attribute__((weak))\n"
    "#define ALL(path) memset(&(*t)path, 255, sizeof((*t)path))\n"
    "#define BITS(path) (*t)path = -1\n"
    "#define BOOL(path) (ALL(path), memset(&(*b)path, 1, 1))\n"
    // x87's long double is 10 bytes, with a bit that is set in every ordinary value
    "#define X87(path) (memset(&(*t)path, 255, __LDBL_MANT_DIG__ == 64 ? 10 : 16), memset((char *)&(*b)path + 7, 2, 1))\n"
    "#define X87S(path) (memset(&(*t)path, 255, __LDBL_MANT_DIG__ == 64 ? 10 : 16), memset((char *)&(*t)path + 16, 255, __LDBL_MANT_DIG__ == 64 ? 10 : 16), "
    "memset((char *)&(*b)path + 7, 2, 1), memset((char *)&(*b)path + 23, 2, 1))\n"
    "enum { VALUES = 31, BYTES = 32768 };\n"
    "typedef struct Info { const char *type; unsigned long size, align; void (*mark)(void *, void *); long long (*value)(const void *); } Info;\n"
    "static unsigned char image[VALUES][BYTES] __attribute__((aligned(128))), mask[VALUES][BYTES] __attribute__((aligned(128)));\n"
    "unsigned char *in[VALUES]; long long wide[VALUES];\n"
    "static const Info *now; static int values; static char *said; static unsigned long seen;\n"
    "static void __attribute__((format(printf, 1, 2))) say(const char *format, ...) { va_list a; va_start(a, format); if (!said[0]) vsnprintf(said, 400, format, a); va_end(a); }\n"
    "static void missing(const char *unit) { say(\"missing %s\", unit); _exit(0); }\n"
    "static const char *name(int k) { static char text[2][160]; static int turn; turn ^= 1; if (k) snprintf(text[turn], 160, \"argument %d (%s)\", k, now[k].type); else snprintf(text[turn], 160, \"the result (%s)\", now[0].type); return text[turn]; }\n"
    "static unsigned char pattern(int k, unsigned long i, int inverted) { int n = k ? k : 31; return (i & 1 ? (i >> 1 & 63) | (n & 2 ? 128 : 0) : n | (n & 1 ? 128 : 0)) ^ (inverted ? 255 : 0); }\n"
    // Whose bytes these are
    "static void whose(const unsigned char *p, unsigned long n, char *out) { out[0] = 0; if (n < 2) return; if (n > 8) n = 8;\n"
    "  for (int k = 0; k < values; k++) for (unsigned long i = 0; i + n <= now[k].size; i++) if (!memcmp(image[k] + i, p, n)) { sprintf(out, \"; that is %s from byte %lu\", name(k), i); return; } }\n"
    "static void compare(int k, const unsigned char *p, const char *what) { for (unsigned long i = 0; i < now[k].size; i++) if ((p[i] ^ image[k][i]) & mask[k][i]) {\n"
    "    unsigned long from = i & ~7ul, n = now[k].size - from; char got[24] = \"\", right[24] = \"\", owner[240]; if (n > 8) n = 8;\n"
    "    for (unsigned long j = 0; j < n; j++) { sprintf(got + 2 * j, \"%02x\", p[from + j]); sprintf(right + 2 * j, \"%02x\", image[k][from + j]); }\n"
    "    whose(p + from, n, owner); say(\"%s%s: from byte %lu %s, not %s%s\", name(k), what, from, got, right, owner); return; } }\n"
    "static int valid(int k) { if (k < 0 || k >= values || !now[k].size && !now[k].type) { say(\"a value %d that there isn't\", k); return 0; }\n"
    "  seen |= 1ul << k;\n"
    "  if ((unsigned long)__builtin_frame_address(0) % 16) say(\"the stack isn't aligned to 16 where %s is shown\", name(k)); return 1; }\n"
    "void see(int k, const void *p, unsigned long size, unsigned long align) { if (!valid(k)) return;\n"
    "  if (size != now[k].size || align != now[k].align) { say(\"%s has the size %lu and alignment %lu, not %lu and %lu\", name(k), size, align, now[k].size, now[k].align); return; }\n"
    "  if (size && (unsigned long)p % align) say(\"%s is at an address that isn't a multiple of %lu\", name(k), align); compare(k, p, \"\"); }\n"
    "void see_int(int k, long long v) { if (!valid(k)) return; long long right = now[k].value(image[k]); if (v != right) { char owner[240]; whose((unsigned char *)&v, 8, owner);\n"
    "    say(\"%s is 0x%llx, not 0x%llx%s\", name(k), v, right, owner); } }\n"
    "void kept(int k, const void *p) { compare(k, p, \", after the call\"); }\n"
    "static void __attribute__((noinline)) fill(void) { volatile char a[16384]; for (unsigned i = 0; i < sizeof a; i++) a[i] = 0x5b; }\n"
    // Calls F with the stack pointer 16 * TURN bytes above a multiple of 64
    "static void __attribute__((noinline)) call(void (*f)(void), int turn) { volatile char *a = alloca(16); a = alloca(((unsigned long)a - 16 * turn & 63) + 64); a[0] = 0; f(); }\n"
    "static void prepare(int inverted) { for (int k = 0; k < values; k++) { static unsigned char marks[BYTES] __attribute__((aligned(128))); unsigned long size = now[k].size;\n"
    "    in[k] = image[k]; if (size > BYTES) { say(\"%s is too large for this program\", name(k)); _exit(0); } if (!now[k].type) continue; memset(marks, 0, size); now[k].mark(mask[k], marks);\n"
    "    for (unsigned long i = 0; i < size; i++) { unsigned char c = pattern(k, i, inverted); c = marks[i] & 1 ? c & 1 : marks[i] & 2 ? c | 128 : c; image[k][i] = (c & mask[k][i]) | (0xee & ~mask[k][i]); }\n"
    "    if (now[k].value) { long long v = now[k].value(image[k]); wide[k] = marks[0] ? v ? 0x7a5b3c1d00000000 : 0 : size < 8 ? (long long)((unsigned long long)v & ((1ull << 8 * size) - 1) | 0x7a5b3c1d2e4f6a7bull << 8 * size) : v; } } }\n";

static const char calls_around_main[] =
    "int main(void) { said = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); if (said == MAP_FAILED) return 1;\n"
    "  for (unsigned i = 0; i < sizeof all / sizeof all[0]; i++) { said[0] = 0; fflush(stdout); pid_t pid = fork(); if (pid < 0) return 1;\n"
    "    if (!pid) { alarm(10); now = all[i].info; values = all[i].values;\n"
    "      for (int turn = 0; turn < 4; turn++) { seen = 0; prepare(turn & 1); fill(); call(all[i].f, turn); for (int k = 0; k < values; k++) if (now[k].type && !(seen >> k & 1)) say(\"%s never comes\", name(k)); } _exit(0); }\n"
    "    int status = 0; if (waitpid(pid, &status, 0) != pid) return 1; if (WIFSIGNALED(status)) say(\"signal %d\", WTERMSIG(status)); else if (status) say(\"exit status %d\", WEXITSTATUS(status));\n"
    "    printf(\"%u\\t%s\\t%s\\n\", all[i].id, !said[0] ? \"ok\" : !strncmp(said, \"missing\", 7) ? \"missing\" : \"wrong\", said); }\n"
    "  puts(\"end\"); return 0; }\n";

// ---------------------------------------------------------------------------
// 6. The judge
// ---------------------------------------------------------------------------

typedef struct CallsVerdict CallsVerdict;
struct CallsVerdict
{
    bool fits;           // the case is within the limits
    uint32_t ran;        // pairings that ran, a bit for each: the caller's side times BUSTER_CALLS_SIDES, and the callee's
    uint32_t wrong;      // pairings that went wrong
    uint32_t refused[2]; // sides that refuse the caller's unit, and the callee's
    uint32_t listed[2];  // of these, the ones whose reason is in the list
    uint32_t left[2];    // sides that leave a function there to -O0's code for a reason that isn't
    uint32_t expected_refused[2]; // sides checked for expected refusal on an above-limit half (never counted in ran)
    uint8_t batch_fail_kind[BUSTER_CALLS_SIDES];
    uint32_t group_wrong;
    uint32_t group_refused[2];
    char reason[BUSTER_CALLS_REASON];
    char group_reason[512];
};

#define BUSTER_CALLS_PAIR(caller, callee) (1u << ((caller) * BUSTER_CALLS_SIDES + (callee)))
#define BUSTER_CALLS_REFERENCES (BUSTER_CALLS_PAIR(0u, 0u) | BUSTER_CALLS_PAIR(0u, 1u) | BUSTER_CALLS_PAIR(1u, 0u) | BUSTER_CALLS_PAIR(1u, 1u))
#define BUSTER_CALLS_EVERY 0xffffu
// SIDE's caller with clang's and gcc's callees, and their callers with SIDE's callee
#define BUSTER_CALLS_CALLS(side) (BUSTER_CALLS_PAIR(side, 0u) | BUSTER_CALLS_PAIR(side, 1u))
#define BUSTER_CALLS_CALLED(side) (BUSTER_CALLS_PAIR(0u, side) | BUSTER_CALLS_PAIR(1u, side))

static const char* calls_side_name(CallsConfig config, uint32_t side)
{
    static const char* const names[BUSTER_CALLS_SIDES] = { "clang", "gcc", "cc", "opt" };
    return side == 2u && (config == CALLS_V3 || config == CALLS_V4) ? "opt0" : names[side];
}

static bool calls_right(const CallsVerdict* v)
{
    const uint32_t refused = (v->refused[0] & ~v->listed[0]) | (v->refused[1] & ~v->listed[1]);
    return v->fits && v->wrong == 0u && refused == 0u && v->left[0] == 0u && v->left[1] == 0u;
}

// The result as the list has it.
static void calls_result(CallsConfig config, const CallsVerdict* v, char text[BUSTER_CALLS_RESULT])
{
    size_t n = 0u;
    text[0] = '\0';
    for (uint32_t pair = 0u; pair < BUSTER_CALLS_SIDES * BUSTER_CALLS_SIDES; pair += 1u)
    {
        if ((v->wrong >> pair & 1u) != 0u)
        {
            n += (size_t)snprintf(text + n, BUSTER_CALLS_RESULT - n, "%s%s>%s", n > 0u ? "," : "", calls_side_name(config, pair / BUSTER_CALLS_SIDES), calls_side_name(config, pair % BUSTER_CALLS_SIDES));
        }
    }
    for (uint32_t side = 0u; side < BUSTER_CALLS_SIDES; side += 1u)
    {
        const char* const name = calls_side_name(config, side);
        const char* const formats[4] = { "%s%s>-", "%s->%s", "%s%s>~", "%s~>%s" };
        const uint32_t bits[4] = { v->refused[0] & ~v->listed[0], v->refused[1] & ~v->listed[1], v->left[0], v->left[1] };
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            if ((bits[i] >> side & 1u) != 0u)
            {
                n += (size_t)snprintf(text + n, BUSTER_CALLS_RESULT - n, formats[i], n > 0u ? "," : "", name);
            }
        }
    }
    if (n == 0u)
    {
        snprintf(text, BUSTER_CALLS_RESULT, "%s", v->fits ? "right" : "too large");
    }
}

static void __attribute__((format(printf, 2, 3))) calls_say(CallsVerdict* v, const char* format, ...)
{
    const size_t length = strlen(v->reason);
    va_list args;
    va_start(args, format);
    (void)vsnprintf(v->reason + length, sizeof(v->reason) - length, format, args);
    va_end(args);
}

typedef struct CallsRefusalObs CallsRefusalObs;
struct CallsRefusalObs
{
    bool present;
    int status;
    char* message;
};

typedef struct CallsFallbackObs CallsFallbackObs;
struct CallsFallbackObs
{
    uint32_t half;
    char* reason;
};

typedef struct CallsObs CallsObs;
struct CallsObs
{
    CallsRefusalObs refused[2][BUSTER_CALLS_SIDES];
    CallsFallbackObs* fallbacks;
    uint32_t fallback_count;
    uint32_t fallback_cap;
    char* pair_diag[BUSTER_CALLS_SIDES * BUSTER_CALLS_SIDES];
};

static const char* calls_event_side(uint32_t side)
{
    static const char* const names[BUSTER_CALLS_SIDES] = {
        "clang",
        "gcc",
        "O0",
        "O2",
    };
    return names[side];
}

static void calls_obs_clear(CallsObs* obs)
{
    for (uint32_t half = 0; half < 2; half += 1)
    {
        for (uint32_t side = 0; side < BUSTER_CALLS_SIDES; side += 1)
        {
            free(obs->refused[half][side].message);
        }
    }
    for (uint32_t i = 0; i < obs->fallback_count; i += 1)
    {
        free(obs->fallbacks[i].reason);
    }
    free(obs->fallbacks);
    for (uint32_t pair = 0; pair < BUSTER_CALLS_SIDES * BUSTER_CALLS_SIDES; pair += 1)
    {
        free(obs->pair_diag[pair]);
    }
    memset(obs, 0, sizeof(*obs));
}

static const char* calls_error_line(const char* text, size_t* out_len)
{
    const char* line = text != NULL ? strstr(text, "error: ") : NULL;
    if (line != NULL)
    {
        const char* const nl = strchr(line, '\n');
        const char* const reason = strstr(line, "): ");
        const char* const open = strchr(line, '(');
        line = reason != NULL && (nl == NULL || reason < nl) && open != NULL && open < reason ? reason + 3 : line + 7;
    }
    else if (text != NULL)
    {
        line = text;
        while (*line == '\r' || *line == '\n')
        {
            line += 1;
        }
    }
    else
    {
        line = "";
    }
    *out_len = strcspn(line, "\r\n");
    return line;
}

// Normalizes unit-slot identifiers in a diagnostic line so observations match across batch and replay runs.
static char* calls_normalize_message(const char* text, size_t len, uint32_t id, bool strip_fn_num)
{
    char* const out = malloc(len + 1);
    if (out != NULL)
    {
        char id_text[16];
        const size_t id_len = (size_t)snprintf(id_text, sizeof(id_text), "%u", id);
        char struct_from[32];
        char union_from[32];
        const size_t struct_len = (size_t)snprintf(struct_from, sizeof(struct_from), "struct S%u_", id);
        const size_t union_len = (size_t)snprintf(union_from, sizeof(union_from), "union S%u_", id);
        size_t i = 0;
        size_t n = 0;
        while (i < len)
        {
            const bool is_fn = strip_fn_num && i + 2 + id_len < len && text[i] == '\''
                && (text[i + 1] == 'c' || text[i + 1] == 'f' || text[i + 1] == 'g')
                && memcmp(text + i + 2, id_text, id_len) == 0 && text[i + 2 + id_len] == '\'';
            const bool is_struct = id != 0 && i + struct_len <= len && memcmp(text + i, struct_from, struct_len) == 0;
            const bool is_union = id != 0 && i + union_len <= len && memcmp(text + i, union_from, union_len) == 0;
            if (is_fn)
            {
                out[n++] = '\'';
                out[n++] = text[i + 1];
                out[n++] = '\'';
                i += 3 + id_len;
            }
            else if (is_struct)
            {
                memcpy(out + n, "struct S0_", 10);
                n += 10;
                i += struct_len;
            }
            else if (is_union)
            {
                memcpy(out + n, "union S0_", 9);
                n += 9;
                i += union_len;
            }
            else
            {
                out[n++] = text[i++];
            }
        }
        out[n] = '\0';
    }
    return out;
}

static bool calls_obs_refusal(CallsObs* obs, uint32_t side, uint32_t half, uint32_t id, int status, const char* line, size_t len)
{
    char* const detail = calls_normalize_message(line, len, id, true);
    bool ok = detail != NULL;
    char* formatted = NULL;
    if (ok)
    {
        const bool has_detail = detail[0] != '\0';
        if (status > 128)
        {
            const size_t cap = strlen(detail) + 32;
            formatted = malloc(cap);
            ok = formatted != NULL;
            if (ok)
            {
                if (has_detail)
                {
                    snprintf(formatted, cap, "signal %d: %s", status - 128, detail);
                }
                else
                {
                    snprintf(formatted, cap, "signal %d", status - 128);
                }
            }
        }
        else if (status > 0 && has_detail)
        {
            formatted = detail;
        }
        else
        {
            const size_t cap = strlen(detail) + 32;
            formatted = malloc(cap);
            ok = formatted != NULL;
            if (ok)
            {
                if (has_detail)
                {
                    snprintf(formatted, cap, "status %d: %s", status, detail);
                }
                else
                {
                    snprintf(formatted, cap, "status %d", status);
                }
            }
        }
    }
    if (formatted != detail)
    {
        free(detail);
    }
    if (ok)
    {
        free(obs->refused[half][side].message);
        obs->refused[half][side] = (CallsRefusalObs){
            .present = true,
            .status = status,
            .message = formatted,
        };
    }
    return ok;
}

static bool calls_obs_fallback(CallsObs* obs, uint32_t half, uint32_t id, const char* why)
{
    const size_t len = strcspn(why, "\r\n");
    char* const reason = calls_normalize_message(why, len, id, true);
    bool ok = reason != NULL;
    bool duplicate = false;
    for (uint32_t i = 0; ok && i < obs->fallback_count && !duplicate; i += 1)
    {
        duplicate = obs->fallbacks[i].half == half && strcmp(obs->fallbacks[i].reason, reason) == 0;
    }
    if (ok && duplicate)
    {
        free(reason);
    }
    else if (ok)
    {
        if (obs->fallback_count == obs->fallback_cap)
        {
            const uint32_t next_cap = obs->fallback_cap == 0 ? 4 : obs->fallback_cap * 2;
            CallsFallbackObs* const grown = realloc(obs->fallbacks, (size_t)next_cap * sizeof(CallsFallbackObs));
            ok = grown != NULL;
            if (ok)
            {
                obs->fallbacks = grown;
                obs->fallback_cap = next_cap;
            }
        }
        if (ok)
        {
            obs->fallbacks[obs->fallback_count] = (CallsFallbackObs){
                .half = half,
                .reason = reason,
            };
            obs->fallback_count += 1;
        }
        else
        {
            free(reason);
        }
    }
    return ok;
}

static bool calls_obs_pair(CallsObs* obs, uint32_t caller, uint32_t callee, uint32_t id, const char* diag)
{
    const uint32_t pair = caller * BUSTER_CALLS_SIDES + callee;
    const size_t len = strcspn(diag, "\r\n");
    char* const copy = len > 0 ? calls_normalize_message(diag, len, id, false) : calls_normalize_message("wrong", 5, 0, false);
    const bool ok = copy != NULL;
    if (ok)
    {
        free(obs->pair_diag[pair]);
        obs->pair_diag[pair] = copy;
    }
    return ok;
}

typedef struct CallsUnit CallsUnit;
struct CallsUnit
{
    const CallsCfg* cfg;
    CallsConfig config;
    const char* dir;
    uint32_t pairs; // the pairings to run
    uint32_t count;
    CallsVerdict* verdicts;
    CallsObs* obs;
    uint32_t no_object[2];
    char* lines[2][BUSTER_CALLS_UNIT]; // of the caller's unit and the callee's
};

static bool calls_has_side(const CallsCfg* cfg, uint32_t side)
{
    return side < 2u || (cfg->search.modes != NULL ? true : side == 2u ? cfg->cc != NULL : cfg->opt != NULL);
}

// Base compiler arguments for SIDE (without -c, source or -o). Returns argument count.
static uint32_t calls_command_base(const CallsCfg* cfg, CallsConfig config, uint32_t side, char** argv)
{
    // Also for x86-64, since a gcc can have a newer default.
    static char* const march[CALLS_CONFIGS] = { "-march=x86-64", "-march=x86-64-v3", "-march=x86-64-v4", NULL };
    char* const references[] = { "-std=gnu17", "-O2", "-fno-strict-aliasing", "-fno-pie", "-w" };
    uint32_t n = 0;
    if (side >= 2 && cfg->search.modes != NULL)
    {
        const WfCommand* const cmd = &cfg->search.command[side == 2 ? 0 : 2];
        for (uint32_t i = 0; i < cmd->count; i += 1)
        {
            argv[n++] = cmd->words[i];
        }
        if (side == 3)
        {
            argv[n++] = "--opt-report";
        }
    }
    else
    {
        const bool level_0 = side == 2u && (config == CALLS_V3 || config == CALLS_V4); // buster-cc has no -march
        argv[n++] = (char*)(side == 0u ? cfg->clang : side == 1u ? cfg->gcc : side == 2u && !level_0 ? cfg->cc : cfg->opt);
        if (side == 0u && config == CALLS_AARCH64)
        {
            argv[n++] = "--target=aarch64-linux-gnu";
        }
        for (uint32_t i = 0u; side < 2u && i < BUSTER_CALLS_COUNT(references); i += 1u)
        {
            argv[n++] = references[i];
        }
        for (uint32_t i = 0u; side == 2u && i < cfg->cc_arg_count; i += 1u)
        {
            argv[n++] = (char*)cfg->cc_args[i];
        }
        if (side == 3u || level_0)
        {
            argv[n++] = side == 3u ? "-O2" : "-O0";
        }
        if (side == 3u)
        {
            argv[n++] = "--opt-report";
        }
        if (march[config] != NULL && (side != 2u || level_0))
        {
            argv[n++] = march[config];
        }
    }
    return n;
}

// The compile of SOURCE by SIDE. Returns how many arguments that is.
static uint32_t calls_command(const CallsCfg* cfg, CallsConfig config, uint32_t side, char* source, char* object, char* argv[2u * BUSTER_CALLS_ARGS])
{
    uint32_t n = calls_command_base(cfg, config, side, argv);
    argv[n++] = "-c";
    argv[n++] = source;
    argv[n++] = "-o";
    argv[n++] = object;
    argv[n] = NULL;
    return n;
}

static const char* const calls_halves[2] = { "caller", "callee" };

// Compiles the lines of COUNT cases from FIRST that SIDE hasn't refused, as HALF's unit. A case's line follows the prelude's.
static int calls_compile(const CallsUnit* u, uint32_t side, uint32_t half, uint32_t first, uint32_t count, const char* log)
{
    char source[PATH_MAX], object[PATH_MAX], out[PATH_MAX];
    char* argv[2u * BUSTER_CALLS_ARGS];
    snprintf(source, sizeof(source), "%s/%s.%u.c", u->dir, calls_halves[half], side);
    snprintf(object, sizeof(object), "%s/%s.%u.o", u->dir, calls_halves[half], side);
    snprintf(out, sizeof(out), "%s/compile.out", u->dir);
    (void)unlink(object);
    FILE* const file = fopen(source, "w");
    bool ok = file != NULL;
    if (ok)
    {
        fprintf(file, "%s\n", calls_prelude);
        for (uint32_t i = 0u; i < u->count; i += 1u)
        {
            const CallsVerdict* const v = &u->verdicts[i];
            const bool present = i >= first && i < first + count && v->fits && (v->refused[half] >> side & 1u) == 0u;
            fprintf(file, "%s\n", present ? u->lines[half][i] : "");
        }
        ok = fclose(file) == 0;
    }
    (void)calls_command(u->cfg, u->config, side, source, object, argv);
    return ok ? calls_exec(argv, out, log) : -1;
}

// Whether the list has a refusal for this reason, which ends at the line's end. Counts it.
static bool calls_refusal(const CallsCfg* cfg, const char* reason)
{
    const size_t length = strcspn(reason, "\n");
    bool found = false;
    for (uint32_t i = 0u; cfg->refusals != NULL && i < cfg->refusals->count && !found; i += 1u)
    {
        const char* const listed = cfg->refusals->reason[i];
        found = strlen(listed) == length && memcmp(listed, reason, length) == 0;
        if (found)
        {
            (void)__atomic_fetch_add(&cfg->refusals->met[i], 1u, __ATOMIC_RELAXED);
        }
    }
    return found;
}

// SIDE's object of HALF's unit without the cases that it refuses: a refused range is halved until one case is left. Then notes the
// functions that --opt-report names.
static bool calls_object(CallsUnit* u, uint32_t side, uint32_t half)
{
    char log[PATH_MAX];
    snprintf(log, sizeof(log), "%s/compile.%u.log", u->dir, side);
    uint32_t stack[2u * BUSTER_CALLS_UNIT][2] = { { 0u, u->count } };
    int status = calls_compile(u, side, half, 0u, u->count, log);
    uint32_t top = status != 0 ? 1u : 0u;
    const bool again = top > 0u;
    bool obs_ok = true;
    while (top > 0u)
    {
        top -= 1u;
        const uint32_t first = stack[top][0];
        const uint32_t count = stack[top][1];
        status = calls_compile(u, side, half, first, count, log);
        if (status != 0 && count > 1u)
        {
            const uint32_t middle = count / 2u;
            stack[top][0] = first;
            stack[top][1] = middle;
            stack[top + 1u][0] = first + middle;
            stack[top + 1u][1] = count - middle;
            top += 2u;
        }
        else if (status != 0 && u->verdicts[first].fits)
        {
            char* const text = calls_read(log);
            size_t len = 0;
            const char* const line = calls_error_line(text, &len);
            u->verdicts[first].refused[half] |= 1u << side;
            u->verdicts[first].listed[half] |= side >= 2u && status == 1 && calls_refusal(u->cfg, line) ? 1u << side : 0u;
            calls_say(&u->verdicts[first], "    %s's %s: status %d: %.*s\n", calls_side_name(u->config, side), calls_halves[half], status, (int)len, line);
            if (u->obs != NULL)
            {
                obs_ok = calls_obs_refusal(&u->obs[first], side, half, first, status, line, len) && obs_ok;
            }
            free(text);
        }
    }
    const int final_status = again ? calls_compile(u, side, half, 0u, u->count, log) : status;
    const bool compile_ok = final_status == 0;
    bool all_refused = false;
    if (!compile_ok && side >= 2 && final_status > 0 && final_status != 127)
    {
        uint32_t fitting = 0;
        uint32_t refused = 0;
        for (uint32_t i = 0; i < u->count; i += 1)
        {
            if (u->verdicts[i].fits)
            {
                fitting += 1;
                refused += ((u->verdicts[i].refused[half] >> side) & 1) != 0 ? 1 : 0;
            }
        }
        all_refused = fitting > 0 && refused == fitting;
        if (all_refused)
        {
            u->no_object[half] |= (uint32_t)1 << side;
        }
    }
    bool ok = obs_ok && (compile_ok || all_refused);
    char* const report = compile_ok && ok && side == 3u ? calls_read(log) : NULL;
    char* save = NULL;
    for (const char* line = report != NULL ? strtok_r(report, "\n", &save) : NULL; line != NULL; line = strtok_r(NULL, "\n", &save))
    {
        // buster-opt: 'f12' takes -O0's code: WHY
        const char* const name = strchr(line, '\'');
        const char* const takes = strstr(line, "' takes -O0's code: ");
        char* end = NULL;
        const bool fn_letter = name != NULL && (name[1] == 'c' || name[1] == 'f' || name[1] == 'g');
        const unsigned long id = fn_letter && takes != NULL && takes > name + 2 ? strtoul(name + 2, &end, 10) : ULONG_MAX;
        if (end == takes && id < u->count && u->verdicts[id].fits)
        {
            const char* const why = takes + 20;
            if (u->obs != NULL)
            {
                ok = calls_obs_fallback(&u->obs[id], half, (uint32_t)id, why) && ok;
            }
            if (!calls_refusal(u->cfg, why))
            {
                u->verdicts[id].left[half] |= 1u << side;
                calls_say(&u->verdicts[id], "    %s's %s: %.*s\n", calls_side_name(u->config, side), calls_halves[half], (int)strcspn(name, "\n"), name);
            }
        }
    }
    free(report);
    return ok;
}

// The program's object. It is x86-64's or AArch64's, never of a wider -march, since it has nothing of the cases' code but their types.
static bool calls_around_object(const CallsUnit* u, Calls* const* cases)
{
    char source[PATH_MAX], object[PATH_MAX], log[PATH_MAX];
    snprintf(source, sizeof(source), "%s/around.c", u->dir);
    snprintf(object, sizeof(object), "%s/around.o", u->dir);
    snprintf(log, sizeof(log), "%s/around.log", u->dir);
    FILE* const file = fopen(source, "w");
    bool ok = file != NULL;
    if (ok)
    {
        // The prelude's declarations of memcpy and memset are string.h's.
        fprintf(file, "#include <string.h>\n%s\n%s", calls_prelude, calls_around);
        for (uint32_t i = 0u; i < u->count; i += 1u)
        {
            fprintf(file, "%s\n", u->verdicts[i].fits ? cases[i]->around.text : "");
        }
        fprintf(file, "static const struct { unsigned id; int values; const Info *info; void (*f)(void); } all[] = { ");
        for (uint32_t i = 0u; i < u->count; i += 1u)
        {
            if (u->verdicts[i].fits)
            {
                fprintf(file, "{ %u, %u, info%u, c%u }, ", i, cases[i]->count + 1u, i, i);
            }
        }
        fprintf(file, "};\n%s", calls_around_main);
        ok = fclose(file) == 0;
        char* argv[] = { (char*)u->cfg->clang, "-std=gnu17", "-O0", "-fno-omit-frame-pointer", "-fno-pie", "-w", u->config == CALLS_AARCH64 ? "--target=aarch64-linux-gnu" : "-march=x86-64", "-c", source, "-o", object, NULL };
        ok = ok && calls_exec(argv, log, log) == 0;
    }
    return ok;
}

static bool calls_foreign(CallsConfig config)
{
#if defined(__aarch64__)
    return config != CALLS_AARCH64;
#else
    return config == CALLS_AARCH64;
#endif
}

// Reads the rows that CALLER's cases with CALLEE's functions printed, TEXT, and says in WHY what is wrong with them. Each case that fits has
// one row. It is `missing` just where one of the sides refuses the case's unit, and else `ok` or `wrong`: a case without a result must
// never pass for a right one.
static bool calls_read_rows(const CallsUnit* u, uint32_t caller, uint32_t callee, char* text, char why[160])
{
    const uint32_t bit = BUSTER_CALLS_PAIR(caller, callee);
    bool seen[BUSTER_CALLS_UNIT] = { false };
    bool end = false;
    char* save = NULL;
    why[0] = '\0';
    for (char* line = strtok_r(text, "\n", &save); line != NULL && why[0] == '\0'; line = strtok_r(NULL, "\n", &save))
    {
        uint32_t id = 0u;
        char word[8] = "";
        int at = 0;
        const bool row = sscanf(line, "%u\t%7[a-z]\t%n", &id, word, &at) == 2 && at > 0 && id < u->count && u->verdicts[id].fits;
        const bool missing = strcmp(word, "missing") == 0;
        const bool wrong = strcmp(word, "wrong") == 0;
        if (end || (!row && strcmp(line, "end") != 0) || (row && !missing && !wrong && strcmp(word, "ok") != 0))
        {
            snprintf(why, 160u, "the unexpected line '%.100s'", line);
        }
        else if (!row)
        {
            end = true;
        }
        else if (seen[id])
        {
            snprintf(why, 160u, "a second row for case %u of the unit", id);
        }
        else
        {
            CallsVerdict* const v = &u->verdicts[id];
            const bool refused = (v->refused[0] >> caller & 1u) != 0u || (v->refused[1] >> callee & 1u) != 0u;
            seen[id] = true;
            v->ran |= missing ? 0u : bit;
            if (missing != refused)
            {
                snprintf(why, 160u, "case %u of the unit %s", id, refused ? "ran, and one side refuses it" : "has no caller or no callee, and no side refuses it");
            }
            else if (wrong)
            {
                v->wrong |= bit;
                calls_say(v, "    %s>%s: %s\n", calls_side_name(u->config, caller), calls_side_name(u->config, callee), line + at);
                if (u->obs != NULL && !calls_obs_pair(&u->obs[id], caller, callee, id, line + at))
                {
                    snprintf(why, 160u, "out of memory");
                }
            }
        }
    }
    for (uint32_t i = 0u; i < u->count && why[0] == '\0'; i += 1u)
    {
        if (u->verdicts[i].fits && !seen[i])
        {
            snprintf(why, 160u, "no row for case %u of the unit", i);
        }
    }
    if (why[0] == '\0' && !end)
    {
        snprintf(why, 160u, "no last line");
    }
    return why[0] == '\0';
}

// Links one caller with one callee and runs the cases that both sides compiled.
static bool calls_run_pair(const CallsUnit* u, uint32_t caller, uint32_t callee)
{
    bool ok = true;
    if (((u->no_object[0] >> caller) & 1) == 0 && ((u->no_object[1] >> callee) & 1) == 0)
    {
        char around[PATH_MAX], first[PATH_MAX], second[PATH_MAX], exe[PATH_MAX], out[PATH_MAX], log[PATH_MAX];
        snprintf(around, sizeof(around), "%s/around.o", u->dir);
        snprintf(first, sizeof(first), "%s/caller.%u.o", u->dir, caller);
        snprintf(second, sizeof(second), "%s/callee.%u.o", u->dir, callee);
        snprintf(exe, sizeof(exe), "%s/pair.x", u->dir);
        snprintf(out, sizeof(out), "%s/pair.out", u->dir);
        snprintf(log, sizeof(log), "%s/pair.log", u->dir);
        char* const link[] = { (char*)u->cfg->gcc, "-no-pie", around, first, second, "-o", exe, NULL };
        const bool foreign = calls_foreign(u->config);
        char* const run[] = { "qemu-aarch64", "-L", "/usr/aarch64-linux-gnu", exe, NULL };
        (void)unlink(exe);
        ok = calls_exec(link, out, log) == 0 && calls_exec(foreign ? run : run + 3, out, log) == 0;
        char* const text = ok ? calls_read(out) : NULL;
        char why[160] = "it can't be linked, or doesn't end with 0";
        ok = text != NULL && calls_read_rows(u, caller, callee, text, why);
        if (!ok)
        {
            fprintf(stderr, "wf_calls: the program of %s>%s: %s\n", calls_side_name(u->config, caller), calls_side_name(u->config, callee), why);
        }
        free(text);
    }
    return ok;
}

// Adds what the type at NODE holds, at any depth: bit 0 for a `__float128`, bit 1 for an unnamed bit-field. The recursion is that of the type.
static uint32_t calls_holds(const Calls* c, uint32_t node)
{
    const CallsNode* const n = &c->nodes[node];
    uint32_t holds = n->kind == CALLS_PAD_BITS ? 2 : 0;
    if (n->child != 0)
    {
        for (uint32_t m = n->child; m != 0; m = n->kind == CALLS_ARRAY ? 0 : c->nodes[m].next)
        {
            holds |= calls_holds(c, m);
        }
    }
    else if (n->kind == CALLS_LEAF || n->kind == CALLS_ARRAY)
    {
        holds |= strcmp(calls_leaves[n->leaf].name, "__float128") == 0 ? 1 : 0;
    }
    return holds;
}

// Whether an argument or the result has a union with a `__float128` and an unnamed bit-field, on which clang and gcc can agree by two rules that the
// other one doesn't have (#7246): `union { _Complex double a; __float128 b; int : 1; }` is in rdi and xmm0 for both, and System V has it in xmm0 and xmm1.
// For gcc the bit-field is an int (known.tsv's `unnamed-bits`). clang passes the low half of each union of a `__float128` and another member
// that reaches into the second eightbyte in an integer register, with or without the bit-field, and gcc doesn't.
static bool calls_references_coincide(const Calls* c)
{
    bool result = false;
    for (uint32_t i = 0; i < c->node_count; i += 1)
    {
        result = result || (c->nodes[i].kind == CALLS_UNION && calls_holds(c, i) == 3);
    }
    return result;
}

// Emits one independent search observation per refusal, crash, fallback, reference failure or wrong pairing.
static bool calls_emit_case(const CallsCfg* cfg, const CallsTape* tape, const CallsVerdict* v, const CallsObs* obs)
{
    bool ok = true;
    bool any = v->fits && (v->wrong != 0 || obs->fallback_count != 0 || v->group_reason[0] != '\0');
    for (uint32_t half = 0; v->fits && half < 2 && !any; half += 1)
    {
        for (uint32_t side = 0; side < BUSTER_CALLS_SIDES && !any; side += 1)
        {
            any = obs->refused[half][side].present;
        }
    }
    if (any)
    {
        Calls* const c = calls_new();
        CallsTape copy = *tape;
        copy.random = 0;
        ok = c != NULL && calls_draw(c, cfg->config, &copy, 0);
        char* program = NULL;
        if (ok)
        {
            const size_t types = c->types.length;
            const size_t caller_len = c->caller.length >= types ? c->caller.length - types : 0;
            const size_t callee_len = c->callee.length >= types ? c->callee.length - types : 0;
            const size_t cap = types + caller_len + callee_len + 64;
            program = malloc(cap);
            ok = program != NULL;
            if (ok)
            {
                snprintf(program, cap, "types: %s\ncaller: %s\ncallee: %s", c->types.text, c->caller.text + types, c->callee.text + types);
            }
        }
        if (ok)
        {
            char token[BUSTER_CALLS_TOKEN];
            calls_token(cfg->config, tape, token);
            for (uint32_t side = 0; side < BUSTER_CALLS_SIDES; side += 1)
            {
                for (uint32_t half = 0; half < 2; half += 1)
                {
                    if (obs->refused[half][side].present)
                    {
                        char cause[32];
                        const int st = obs->refused[half][side].status;
                        const char* const kind = side < 2 ? "reference" : (st > 128 || st < 0) ? "crash" : "refused";
                        snprintf(cause, sizeof(cause), "%s-%s", calls_event_side(side), calls_halves[half]);
                        wf_search_event(&cfg->search, token, kind, cause, obs->refused[half][side].message, program);
                    }
                }
            }
            for (uint32_t i = 0; i < obs->fallback_count; i += 1)
            {
                const char* const cause = obs->fallbacks[i].half == 0 ? "O2-caller" : "O2-callee";
                wf_search_event(&cfg->search, token, "fallback", cause, obs->fallbacks[i].reason, program);
            }
            const bool refs_ok = (v->ran & BUSTER_CALLS_REFERENCES) == BUSTER_CALLS_REFERENCES
                && (v->wrong & BUSTER_CALLS_REFERENCES) == 0
                && ((v->refused[0] | v->refused[1]) & 3) == 0
                && !calls_references_coincide(c);
            for (uint32_t pair = 0; pair < BUSTER_CALLS_SIDES * BUSTER_CALLS_SIDES; pair += 1)
            {
                if (((v->wrong >> pair) & 1) != 0)
                {
                    const uint32_t caller = pair / BUSTER_CALLS_SIDES;
                    const uint32_t callee = pair % BUSTER_CALLS_SIDES;
                    const bool confirmed = refs_ok
                        && ((caller >= 2 && callee >= 2)
                            || (caller >= 2 && (v->wrong & BUSTER_CALLS_CALLS(caller)) == BUSTER_CALLS_CALLS(caller))
                            || (callee >= 2 && (v->wrong & BUSTER_CALLS_CALLED(callee)) == BUSTER_CALLS_CALLED(callee)));
                    const char* const kind = confirmed ? "wrong" : "split";
                    const char* const msg = obs->pair_diag[pair] != NULL ? obs->pair_diag[pair] : "wrong";
                    char cause[32];
                    snprintf(cause, sizeof(cause), "%s>%s", calls_event_side(caller), calls_event_side(callee));
                    wf_search_event(&cfg->search, token, kind, cause, msg, program);
                }
            }
            if (v->group_reason[0] != '\0')
            {
                const char* const kind = (v->group_refused[0] | v->group_refused[1]) != 0 ? "refused" : "beside";
                wf_search_event(&cfg->search, token, kind, "batch-group", v->group_reason, program);
            }
            ok = cfg->search.output == NULL || !ferror(cfg->search.output);
        }
        free(program);
        calls_delete(c);
    }
    return ok;
}

static void calls_batch_clean_out(const char* dir)
{
    static const char* const files[] = {
        "target.o",
        "pre.o",
        "target.d",
        "pre.d",
        ".wf_leaked_drop",
    };
    char path[PATH_MAX];
    for (uint32_t i = 0; i < BUSTER_CALLS_COUNT(files); i += 1)
    {
        if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, files[i]) < sizeof(path))
        {
            (void)unlink(path);
        }
    }
}

static bool calls_batch_copy_file(const char* src, const char* dst)
{
    size_t len = 0;
    unsigned char* const data = gen_batch_read_bytes(src, &len);
    bool ok = data != NULL && len > 0;
    if (ok)
    {
        FILE* const out = fopen(dst, "wb");
        ok = out != NULL && fwrite(data, 1, len, out) == len;
        if (out != NULL)
        {
            ok = fclose(out) == 0 && ok;
        }
    }
    free(data);
    return ok;
}

static int calls_batch_run_side(const CallsCfg* cfg, CallsConfig config, uint32_t side, const char* cwd, uint32_t flags, bool pre, const char* in0, const char* in1, const char* out_obj, const char* out_log, const char* err_log)
{
    char* argv[2 * BUSTER_CALLS_ARGS + 32];
    char flag_paths[8][128];
    char* flag_args[24];
    uint32_t n = calls_command_base(cfg, config, side, argv);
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
    return calls_exec_in(cwd, argv, out_log, err_log);
}

static bool calls_batch_parse_opt_report(CallsUnit* u, uint32_t half, const char* log)
{
    bool ok = true;
    char* const report = calls_read(log);
    char* save = NULL;
    for (const char* line = report != NULL ? strtok_r(report, "\n", &save) : NULL; line != NULL; line = strtok_r(NULL, "\n", &save))
    {
        const char* const name = strchr(line, '\'');
        const char* const takes = strstr(line, "' takes -O0's code: ");
        char* end = NULL;
        const bool fn_letter = name != NULL && (name[1] == 'c' || name[1] == 'f' || name[1] == 'g');
        const unsigned long id = fn_letter && takes != NULL && takes > name + 2 ? strtoul(name + 2, &end, 10) : ULONG_MAX;
        if (end == takes && id < u->count && u->verdicts[id].fits)
        {
            const char* const why = takes + 20;
            if (u->obs != NULL)
            {
                ok = calls_obs_fallback(&u->obs[id], half, (uint32_t)id, why) && ok;
            }
            if (!calls_refusal(u->cfg, why))
            {
                u->verdicts[id].left[half] |= 1u << 3u;
                calls_say(&u->verdicts[id], "    %s's %s: %.*s\n", calls_side_name(u->config, 3u), calls_halves[half], (int)strcspn(name, "\n"), name);
            }
        }
    }
    free(report);
    return ok;
}

static bool calls_judge_batch_group(const CallsCfg* cfg, CallsConfig config, const char* dir, uint32_t pairs, uint32_t unit_first, uint32_t unit_last, uint32_t scenario, uint32_t flags, uint32_t active_half, CallsTape* tapes, const uint32_t* idx, uint32_t m, CallsVerdict* verdicts, CallsObs* obs)
{
    CallsUnit* const u = calloc(1, sizeof(CallsUnit));
    CallsVerdict* const local_v = calloc(m, sizeof(CallsVerdict));
    CallsObs* const local_obs = obs != NULL ? calloc(m, sizeof(CallsObs)) : NULL;
    Calls* cases[BUSTER_CALLS_UNIT] = { NULL };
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
    snprintf(out_log, sizeof(out_log), "%s/compile.out", dir);
    snprintf(err_log, sizeof(err_log), "%s/compile.batch.log", dir);
    bool ok = u != NULL && local_v != NULL && (obs == NULL || local_obs != NULL) && m <= BUSTER_CALLS_UNIT &&
              gen_batch_write_tree(src_root, scenario) && gen_batch_mkdir(alone_dir) && gen_batch_mkdir(batch_dir) && gen_batch_mkdir(ref_dir);
    if (ok)
    {
        *u = (CallsUnit){
            .cfg = cfg,
            .config = config,
            .dir = dir,
            .pairs = pairs,
            .count = m,
            .verdicts = local_v,
            .obs = local_obs,
        };
    }
    for (uint32_t i = 0; ok && i < m; i += 1)
    {
        cases[i] = calls_new();
        ok = cases[i] != NULL;
        if (ok)
        {
            local_v[i].fits = calls_draw(cases[i], config, &tapes[idx[i]], i);
            u->lines[0][i] = cases[i]->caller.text;
            u->lines[1][i] = cases[i]->callee.text;
        }
    }
    ok = ok && calls_around_object(u, cases);
    bool need_isolate = false;
    GenBatchCheckKind group_fail_kind = GEN_BATCH_CHECK_NONE;
    uint32_t group_fail_side = BUSTER_CALLS_SIDES;
    int group_fail_status = 0;
    char group_reason[200] = "";
    GenBatchCheckKind side_fail_kind[BUSTER_CALLS_SIDES] = {
        GEN_BATCH_CHECK_NONE,
        GEN_BATCH_CHECK_NONE,
        GEN_BATCH_CHECK_NONE,
        GEN_BATCH_CHECK_NONE,
    };
    char obj_reason[BUSTER_CALLS_SIDES][200] = { { 0 } };
    for (uint32_t side = 0; ok && !need_isolate && side < BUSTER_CALLS_SIDES; side += 1)
    {
        const uint32_t callers = 0xfu << (side * BUSTER_CALLS_SIDES);
        const uint32_t callees = 0x1111u << side;
        for (uint32_t half = 0; ok && !need_isolate && half < 2; half += 1)
        {
            const bool active = calls_has_side(cfg, side) && ((pairs & (half == 0 ? callers : callees)) != 0);
            if (!active)
            {
                continue;
            }
            if (half != active_half)
            {
                ok = calls_object(u, side, half);
            }
            else
            {
                FILE* const tf = fopen(target_src, "w");
                ok = tf != NULL;
                if (tf != NULL)
                {
                    fprintf(tf, "%s\n%s", calls_prelude, gen_batch_scenarios[scenario].target_prologue);
                    for (uint32_t i = 0; i < m; i += 1)
                    {
                        fprintf(tf, "%s\n", local_v[i].fits ? u->lines[half][i] : "");
                    }
                    ok = fclose(tf) == 0;
                }
                char dst_obj[PATH_MAX];
                snprintf(dst_obj, sizeof(dst_obj), "%s/%s.%u.o", dir, calls_halves[half], side);
                (void)unlink(dst_obj);
                if (ok && side < 2)
                {
                    char rel_obj[64];
                    snprintf(rel_obj, sizeof(rel_obj), "../%s.%u.o", calls_halves[half], side);
                    const int st = calls_batch_run_side(cfg, config, side, ref_dir, flags, false, "../batch_src/cur/target.c", NULL, rel_obj, out_log, err_log);
                    if (st != 0)
                    {
                        if (st == 127 || st < 0)
                        {
                            ok = false;
                        }
                        else if (m > 1)
                        {
                            char* const text = calls_read(err_log);
                            size_t len = 0;
                            const char* const line = calls_error_line(text, &len);
                            group_fail_kind = GEN_BATCH_CHECK_ALONE_COMPILE;
                            group_fail_side = side;
                            group_fail_status = st;
                            snprintf(group_reason, sizeof(group_reason), "%.*s", (int)(len < sizeof(group_reason) - 1 ? len : sizeof(group_reason) - 1), line);
                            free(text);
                            need_isolate = true;
                        }
                        else
                        {
                            char* const text = calls_read(err_log);
                            size_t len = 0;
                            const char* const line = calls_error_line(text, &len);
                            local_v[0].refused[half] |= 1u << side;
                            local_v[0].batch_fail_kind[side] = (uint8_t)GEN_BATCH_CHECK_ALONE_COMPILE;
                            u->no_object[half] |= (uint32_t)1 << side;
                            calls_say(&local_v[0], "    %s's %s: status %d: %.*s\n", calls_side_name(config, side), calls_halves[half], st, (int)len, line);
                            if (local_obs != NULL)
                            {
                                ok = calls_obs_refusal(&local_obs[0], side, half, 0, st, line, len);
                            }
                            free(text);
                        }
                    }
                }
                else if (ok)
                {
                    calls_batch_clean_out(alone_dir);
                    calls_batch_clean_out(batch_dir);
                    const int st_alone = calls_batch_run_side(cfg, config, side, alone_dir, flags, false, "../batch_src/cur/target.c", NULL, NULL, out_log, err_log);
                    const char* stage = "alone";
                    int fail_status = st_alone;
                    GenBatchCheckKind fail_kind = GEN_BATCH_CHECK_NONE;
                    if (st_alone != 0)
                    {
                        fail_kind = GEN_BATCH_CHECK_ALONE_COMPILE;
                    }
                    else if (!gen_batch_check_object(alone_obj, "alone object", obj_reason[side], sizeof(obj_reason[side])) ||
                             (flags == 3 && !gen_batch_check_depfile(alone_dep, "alone depfile", obj_reason[side], sizeof(obj_reason[side]))))
                    {
                        fail_kind = GEN_BATCH_CHECK_ALONE_OUT;
                    }
                    else
                    {
                        const int st_pre = calls_batch_run_side(cfg, config, side, batch_dir, flags, true, "../batch_src/pre/pre.c", NULL, "target.o", out_log, err_log);
                        if (st_pre != 0)
                        {
                            stage = "pre-flags";
                            fail_status = st_pre;
                            fail_kind = GEN_BATCH_CHECK_PRE_COMPILE;
                        }
                        else if (!gen_batch_check_object(batch_obj, "stale predecessor object", obj_reason[side], sizeof(obj_reason[side])) ||
                                 (flags == 3 && !gen_batch_check_depfile(batch_dep, "stale predecessor depfile", obj_reason[side], sizeof(obj_reason[side]))))
                        {
                            fail_kind = GEN_BATCH_CHECK_STALE_OUT;
                        }
                        else
                        {
                            (void)unlink(pre_obj);
                            (void)unlink(pre_dep);
                            const int st_batch = calls_batch_run_side(cfg, config, side, batch_dir, flags, false, "../batch_src/pre/pre.c", "../batch_src/cur/target.c", NULL, out_log, err_log);
                            if (st_batch != 0)
                            {
                                stage = "batch";
                                fail_status = st_batch;
                                fail_kind = GEN_BATCH_CHECK_BATCH_COMPILE;
                            }
                            else if (!gen_batch_check_object(pre_obj, "predecessor object", obj_reason[side], sizeof(obj_reason[side])) ||
                                     (flags == 3 && !gen_batch_check_depfile(pre_dep, "predecessor depfile", obj_reason[side], sizeof(obj_reason[side]))))
                            {
                                fail_kind = GEN_BATCH_CHECK_PRE_OUT;
                            }
                            else if (!gen_batch_compare_files(alone_obj, batch_obj, "object", obj_reason[side], sizeof(obj_reason[side])))
                            {
                                fail_kind = GEN_BATCH_CHECK_TARGET_OBJ;
                            }
                            else if (flags == 3 && !gen_batch_compare_files(alone_dep, batch_dep, "depfile", obj_reason[side], sizeof(obj_reason[side])))
                            {
                                fail_kind = GEN_BATCH_CHECK_TARGET_DEP;
                            }
                        }
                    }
                    side_fail_kind[side] = fail_kind;
                    if (fail_status != 0)
                    {
                        if (fail_status == 127 || fail_status < 0)
                        {
                            ok = false;
                        }
                        else if (m > 1)
                        {
                            char* const text = calls_read(err_log);
                            size_t len = 0;
                            const char* const line = calls_error_line(text, &len);
                            group_fail_kind = fail_kind;
                            group_fail_side = side;
                            group_fail_status = fail_status;
                            snprintf(group_reason, sizeof(group_reason), "%s: %.*s", stage, (int)(len < 160 ? len : 160), line);
                            free(text);
                            need_isolate = true;
                        }
                        else
                        {
                            char* const text = calls_read(err_log);
                            size_t len = 0;
                            const char* const line = calls_error_line(text, &len);
                            local_v[0].refused[half] |= 1u << side;
                            local_v[0].listed[half] |= fail_status == 1 && calls_refusal(cfg, line) ? 1u << side : 0u;
                            local_v[0].batch_fail_kind[side] = (uint8_t)fail_kind;
                            u->no_object[half] |= (uint32_t)1 << side;
                            calls_say(&local_v[0], "    %s's %s (%s): status %d: %.*s\n", calls_side_name(config, side), calls_halves[half], stage, fail_status, (int)len, line);
                            if (local_obs != NULL)
                            {
                                ok = calls_obs_refusal(&local_obs[0], side, half, 0, fail_status, line, len);
                            }
                            free(text);
                        }
                    }
                    else
                    {
                        if (fail_kind != GEN_BATCH_CHECK_NONE && m > 1)
                        {
                            group_fail_kind = fail_kind;
                            group_fail_side = side;
                            group_fail_status = 0;
                            snprintf(group_reason, sizeof(group_reason), "%s", obj_reason[side]);
                            need_isolate = true;
                        }
                        else if (fail_kind != GEN_BATCH_CHECK_NONE && access(batch_obj, F_OK) != 0)
                        {
                            u->no_object[half] |= (uint32_t)1 << side;
                        }
                        else
                        {
                            ok = calls_batch_copy_file(batch_obj, dst_obj);
                            if (ok && side == 3)
                            {
                                ok = calls_batch_parse_opt_report(u, half, err_log);
                            }
                        }
                    }
                }
            }
        }
    }
    if (ok && !need_isolate)
    {
        for (uint32_t pair = 0; ok && pair < BUSTER_CALLS_SIDES * BUSTER_CALLS_SIDES; pair += 1)
        {
            const uint32_t caller = pair / BUSTER_CALLS_SIDES;
            const uint32_t callee = pair % BUSTER_CALLS_SIDES;
            if ((pairs >> pair & 1u) != 0 && calls_has_side(cfg, caller) && calls_has_side(cfg, callee))
            {
                ok = calls_run_pair(u, caller, callee);
            }
        }
        if (ok && m == 1)
        {
            for (uint32_t side = 2; side < BUSTER_CALLS_SIDES; side += 1)
            {
                if (side_fail_kind[side] != GEN_BATCH_CHECK_NONE && ((local_v[0].refused[active_half] >> side) & 1u) == 0)
                {
                    local_v[0].batch_fail_kind[side] = (uint8_t)side_fail_kind[side];
                    for (uint32_t pair = 0; ok && pair < BUSTER_CALLS_SIDES * BUSTER_CALLS_SIDES; pair += 1)
                    {
                        const uint32_t caller = pair / BUSTER_CALLS_SIDES;
                        const uint32_t callee = pair % BUSTER_CALLS_SIDES;
                        const bool uses_side = active_half == 0 ? caller == side : callee == side;
                        if (uses_side && (pairs >> pair & 1u) != 0 && calls_has_side(cfg, caller) && calls_has_side(cfg, callee) &&
                            ((local_v[0].refused[0] >> caller) & 1u) == 0 && ((local_v[0].refused[1] >> callee) & 1u) == 0)
                        {
                            local_v[0].wrong |= BUSTER_CALLS_PAIR(caller, callee);
                            calls_say(&local_v[0], "    %s>%s: %s\n", calls_side_name(config, caller), calls_side_name(config, callee), obj_reason[side]);
                            if (local_obs != NULL && local_obs[0].pair_diag[pair] == NULL)
                            {
                                ok = calls_obs_pair(&local_obs[0], caller, callee, 0, obj_reason[side]);
                            }
                        }
                    }
                }
            }
        }
        for (uint32_t i = 0; ok && i < m; i += 1)
        {
            verdicts[idx[i]] = local_v[i];
            if (obs != NULL)
            {
                calls_obs_clear(&obs[idx[i]]);
                obs[idx[i]] = local_obs[i];
                local_obs[i] = (CallsObs){ 0 };
            }
        }
    }
    for (uint32_t i = 0; i < m && i < BUSTER_CALLS_UNIT; i += 1)
    {
        calls_delete(cases[i]);
        if (local_obs != NULL)
        {
            calls_obs_clear(&local_obs[i]);
        }
    }
    free(local_obs);
    free(local_v);
    free(u);
    if (ok && need_isolate)
    {
        for (uint32_t i = 0; ok && i < m; i += 1)
        {
            const uint32_t one = idx[i];
            ok = calls_judge_batch_group(cfg, config, dir, pairs, unit_first, unit_last, scenario, flags, active_half, tapes, &one, 1, verdicts, obs);
        }
        bool reproduced = false;
        uint32_t pick = idx[0];
        bool picked_clean = false;
        for (uint32_t i = 0; ok && i < m; i += 1)
        {
            const CallsVerdict* const v = &verdicts[idx[i]];
            if (group_fail_side < BUSTER_CALLS_SIDES && group_fail_kind != GEN_BATCH_CHECK_NONE)
            {
                reproduced = reproduced || v->batch_fail_kind[group_fail_side] == (uint8_t)group_fail_kind;
            }
            if (!picked_clean && calls_right(v))
            {
                pick = idx[i];
                picked_clean = true;
            }
        }
        if (ok && !reproduced && group_fail_side < BUSTER_CALLS_SIDES && group_fail_kind != GEN_BATCH_CHECK_NONE)
        {
            CallsVerdict* const dst = &verdicts[pick];
            char seed_note[32] = "";
            char modes_note[256] = "";
            if (cfg->search.seed != 0)
            {
                snprintf(seed_note, sizeof(seed_note), " --seed %u", (unsigned)cfg->search.seed);
            }
            if (cfg->search.modes != NULL && cfg->search.profile != NULL)
            {
                snprintf(modes_note, sizeof(modes_note), " --modes %s --profile %s", cfg->search.modes, cfg->search.profile);
            }
            if (group_fail_status != 0)
            {
                dst->group_refused[active_half] |= 1u << group_fail_side;
                snprintf(dst->group_reason, sizeof(dst->group_reason),
                         "in `--config %s --mode batch-v1 --cases %u..%u%s%s`: %s's %s status %d: %s",
                         calls_config_names[config], unit_first, unit_last, seed_note, modes_note,
                         calls_side_name(config, group_fail_side), calls_halves[active_half], group_fail_status, group_reason);
            }
            else
            {
                for (uint32_t pair = 0; pair < BUSTER_CALLS_SIDES * BUSTER_CALLS_SIDES; pair += 1)
                {
                    const uint32_t caller = pair / BUSTER_CALLS_SIDES;
                    const uint32_t callee = pair % BUSTER_CALLS_SIDES;
                    const bool uses_side = active_half == 0 ? caller == group_fail_side : callee == group_fail_side;
                    if (uses_side && (pairs >> pair & 1u) != 0 && calls_has_side(cfg, caller) && calls_has_side(cfg, callee))
                    {
                        dst->group_wrong |= BUSTER_CALLS_PAIR(caller, callee);
                    }
                }
                snprintf(dst->group_reason, sizeof(dst->group_reason),
                         "in `--config %s --mode batch-v1 --cases %u..%u%s%s`: %s's %s: %s",
                         calls_config_names[config], unit_first, unit_last, seed_note, modes_note,
                         calls_side_name(config, group_fail_side), calls_halves[active_half], group_reason);
            }
        }
    }
    return ok;
}

static bool calls_judge_batch(const CallsCfg* cfg, CallsConfig config, const char* dir, uint32_t pairs, uint32_t unit_first, uint32_t unit_last, CallsTape* tapes, uint32_t count, CallsVerdict* verdicts, CallsObs* obs)
{
    Calls* const c = calls_new();
    uint32_t buckets[GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS * 2][BUSTER_CALLS_UNIT];
    uint32_t counts[GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS * 2] = { 0 };
    bool ok = c != NULL && count <= BUSTER_CALLS_UNIT;
    memset(verdicts, 0, count * sizeof(verdicts[0]));
    for (uint32_t i = 0; obs != NULL && i < count && i < BUSTER_CALLS_UNIT; i += 1)
    {
        calls_obs_clear(&obs[i]);
    }
    for (uint32_t i = 0; ok && i < count; i += 1)
    {
        verdicts[i].fits = calls_draw(c, config, &tapes[i], 0);
        if (verdicts[i].fits)
        {
            const uint32_t scenario = tapes[i].draws[GEN_BATCH_SCENARIO] % GEN_BATCH_SCENARIOS;
            const uint32_t flags = tapes[i].draws[GEN_BATCH_FLAGS] % GEN_BATCH_FLAG_SETS;
            const uint32_t place = tapes[i].draws[GEN_BATCH_PLACE] % 2;
            const uint32_t b = (scenario * GEN_BATCH_FLAG_SETS + flags) * 2 + place;
            buckets[b][counts[b]] = i;
            counts[b] += 1;
        }
    }
    calls_delete(c);
    for (uint32_t b = 0; ok && b < GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS * 2; b += 1)
    {
        if (counts[b] > 0)
        {
            const uint32_t sf = b / 2;
            ok = calls_judge_batch_group(cfg, config, dir, pairs, unit_first, unit_last, sf / GEN_BATCH_FLAG_SETS, sf % GEN_BATCH_FLAG_SETS, b % 2, tapes, buckets[b], counts[b], verdicts, obs);
        }
    }
    return ok;
}

static int calls_limit_run_side(const CallsCfg* cfg, CallsConfig config, uint32_t side, const char* cwd, uint32_t entry, uint32_t pos, const char* src_dir, const char* source, const char* object, const char* out_log, const char* err_log)
{
    char* argv[2 * BUSTER_CALLS_ARGS + 360];
    char flag_buf[260][64];
    char* flag_args[320];
    uint32_t n = calls_command_base(cfg, config, side, argv);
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
    return calls_exec_in(cwd, argv, out_log, err_log);
}

static bool calls_judge_limit_one(const CallsCfg* cfg, CallsConfig config, const char* dir, uint32_t pairs, CallsTape* tape, CallsVerdict* verdict, CallsObs* obs)
{
    CallsUnit* const u = calloc(1, sizeof(CallsUnit));
    Calls* const c = calls_new();
    char src_dir[PATH_MAX];
    char out_dir[PATH_MAX];
    char target_c[PATH_MAX];
    char out_log[PATH_MAX];
    char err_log[PATH_MAX];
    snprintf(src_dir, sizeof(src_dir), "%s/lim_src", dir);
    snprintf(out_dir, sizeof(out_dir), "%s/lim_out", dir);
    snprintf(target_c, sizeof(target_c), "%s/target.c", src_dir);
    snprintf(out_log, sizeof(out_log), "%s/compile.out", dir);
    snprintf(err_log, sizeof(err_log), "%s/compile.limit.log", dir);
    memset(verdict, 0, sizeof(*verdict));
    if (obs != NULL)
    {
        calls_obs_clear(obs);
    }
    bool ok = u != NULL && c != NULL;
    if (ok)
    {
        *u = (CallsUnit){
            .cfg = cfg,
            .config = config,
            .dir = dir,
            .pairs = pairs,
            .count = 1,
            .verdicts = verdict,
            .obs = obs,
        };
        verdict->fits = calls_draw(c, config, tape, 0);
        u->lines[0][0] = c->caller.text;
        u->lines[1][0] = c->callee.text;
    }
    if (ok && verdict->fits)
    {
        const uint32_t entry = c->limit->entry;
        const uint32_t pos = c->limit->pos;
        const uint32_t active_half = c->limit->slot == 1 ? 0 : 1;
        const GenLimitEntry* const e = &gen_limit_registry[entry];
        uint32_t above_bad_sides = 0;
        char above_reason[BUSTER_CALLS_SIDES][200] = { { 0 } };
        calls_remove_dir(src_dir, 2);
        ok = calls_around_object(u, &c) && gen_limit_write_files(src_dir, entry, pos) && gen_batch_mkdir(out_dir);
        if (ok)
        {
            FILE* const tf = fopen(target_c, "w");
            ok = tf != NULL;
            if (tf != NULL)
            {
                fprintf(tf, "%s\n%s%s\n", calls_prelude, c->limit->prologue, u->lines[active_half][0]);
                ok = fclose(tf) == 0;
            }
        }
        for (uint32_t side = 0; ok && side < BUSTER_CALLS_SIDES; side += 1)
        {
            const uint32_t callers = 0xfu << (side * BUSTER_CALLS_SIDES);
            const uint32_t callees = 0x1111u << side;
            for (uint32_t half = 0; ok && half < 2; half += 1)
            {
                const bool active = calls_has_side(cfg, side) && ((pairs & (half == 0 ? callers : callees)) != 0);
                if (!active)
                {
                    continue;
                }
                if (half != active_half)
                {
                    ok = calls_object(u, side, half);
                }
                else
                {
                    char dst_obj[PATH_MAX];
                    char dst_dep[PATH_MAX];
                    char rel_obj[64];
                    snprintf(dst_obj, sizeof(dst_obj), "%s/%s.%u.o", dir, calls_halves[half], side);
                    snprintf(dst_dep, sizeof(dst_dep), "%s/%s.%u.d", dir, calls_halves[half], side);
                    snprintf(rel_obj, sizeof(rel_obj), "../%s.%u.o", calls_halves[half], side);
                    (void)unlink(dst_obj);
                    (void)unlink(dst_dep);
                    const int st = calls_limit_run_side(cfg, config, side, out_dir, entry, pos, "../lim_src", "../lim_src/target.c", rel_obj, out_log, err_log);
                    if (st == 127 || st < 0)
                    {
                        ok = false;
                    }
                    else if (side < 2 || pos < 2)
                    {
                        if (st != 0)
                        {
                            char* const text = calls_read(err_log);
                            size_t len = 0;
                            const char* const line = calls_error_line(text, &len);
                            verdict->refused[half] |= (uint32_t)1 << side;
                            verdict->listed[half] |= side >= 2 && st == 1 && calls_refusal(cfg, line) ? (uint32_t)1 << side : 0;
                            u->no_object[half] |= (uint32_t)1 << side;
                            calls_say(verdict, "    %s's %s: status %d: %.*s\n", calls_side_name(config, side), calls_halves[half], st, (int)len, line);
                            if (obs != NULL)
                            {
                                ok = calls_obs_refusal(obs, side, half, 0, st, line, len);
                            }
                            free(text);
                        }
                        else if (side >= 2 && !gen_batch_check_object(dst_obj, "object", above_reason[side], sizeof(above_reason[side])))
                        {
                            u->no_object[half] |= (uint32_t)1 << side;
                            above_bad_sides |= (uint32_t)1 << side;
                        }
                        else if (side == 3)
                        {
                            // Checks only the numbered c0/f0/g0 call-boundary wrappers, not lim_run/lim_* probe helpers.
                            ok = calls_batch_parse_opt_report(u, half, err_log);
                        }
                    }
                    else
                    {
                        char* const text = calls_read(err_log);
                        const bool has_obj = access(dst_obj, F_OK) == 0;
                        u->no_object[half] |= (uint32_t)1 << side;
                        if (st > 128)
                        {
                            size_t len = 0;
                            const char* const line = calls_error_line(text, &len);
                            verdict->refused[half] |= (uint32_t)1 << side;
                            calls_say(verdict, "    %s's %s: above limit %s crashed (status %d)\n", calls_side_name(config, side), calls_halves[half], e->name, st);
                            if (obs != NULL)
                            {
                                ok = calls_obs_refusal(obs, side, half, 0, st, line, len);
                            }
                        }
                        else if (st == 1 && !has_obj && text != NULL && strstr(text, e->diag) != NULL)
                        {
                            verdict->expected_refused[half] |= (uint32_t)1 << side;
                        }
                        else
                        {
                            verdict->expected_refused[half] |= (uint32_t)1 << side;
                            above_bad_sides |= (uint32_t)1 << side;
                            if (st == 0)
                            {
                                snprintf(above_reason[side], sizeof(above_reason[side]), "accepted above limit %s (%u > %u)", e->name, c->limit->count, e->at);
                            }
                            else if (st != 1)
                            {
                                snprintf(above_reason[side], sizeof(above_reason[side]), "above limit %s (%u): exited %d instead of 1", e->name, c->limit->count, st);
                            }
                            else if (has_obj)
                            {
                                snprintf(above_reason[side], sizeof(above_reason[side]), "above limit %s (%u): emitted object despite refusal", e->name, c->limit->count);
                            }
                            else
                            {
                                size_t len = 0;
                                const char* const line = calls_error_line(text, &len);
                                snprintf(above_reason[side], sizeof(above_reason[side]), "above limit %s (%u): missing '%s', got '%.*s'", e->name, c->limit->count, e->diag, (int)(len < 70 ? len : 70), line);
                            }
                        }
                        free(text);
                    }
                }
            }
        }
        for (uint32_t pair = 0; ok && pair < BUSTER_CALLS_SIDES * BUSTER_CALLS_SIDES; pair += 1)
        {
            const uint32_t caller = pair / BUSTER_CALLS_SIDES;
            const uint32_t callee = pair % BUSTER_CALLS_SIDES;
            if ((pairs >> pair & 1u) != 0 && calls_has_side(cfg, caller) && calls_has_side(cfg, callee))
            {
                ok = calls_run_pair(u, caller, callee);
            }
        }
        for (uint32_t pair = 0; ok && pair < BUSTER_CALLS_SIDES * BUSTER_CALLS_SIDES; pair += 1)
        {
            const uint32_t caller = pair / BUSTER_CALLS_SIDES;
            const uint32_t callee = pair % BUSTER_CALLS_SIDES;
            const uint32_t side = active_half == 0 ? caller : callee;
            const uint32_t other = active_half == 0 ? callee : caller;
            const bool active_pair = ((pairs >> pair) & 1) != 0 && calls_has_side(cfg, caller) && calls_has_side(cfg, callee);
            const bool other_refused = ((verdict->refused[1 - active_half] >> other) & 1) != 0;
            if (active_pair && !other_refused && ((above_bad_sides >> side) & 1) != 0)
            {
                verdict->wrong |= BUSTER_CALLS_PAIR(caller, callee);
                calls_say(verdict, "    %s>%s: %s\n", calls_side_name(config, caller), calls_side_name(config, callee), above_reason[side]);
                if (obs != NULL && obs->pair_diag[pair] == NULL)
                {
                    ok = calls_obs_pair(obs, caller, callee, 0, above_reason[side]);
                }
            }
        }
    }
    calls_delete(c);
    free(u);
    return ok;
}

static bool calls_judge_limit(const CallsCfg* cfg, CallsConfig config, const char* dir, uint32_t pairs, CallsTape* tapes, uint32_t count, CallsVerdict* verdicts, CallsObs* obs)
{
    bool ok = count <= BUSTER_CALLS_UNIT;
    for (uint32_t i = 0; ok && i < count; i += 1)
    {
        ok = calls_judge_limit_one(cfg, config, dir, pairs, &tapes[i], &verdicts[i], obs != NULL ? &obs[i] : NULL);
    }
    return ok;
}

// Judges COUNT tapes in one unit, by the pairings PAIRS. False when a step that has to work failed.
static bool calls_judge_ex(const CallsCfg* cfg, CallsConfig config, const char* dir, uint32_t pairs, uint32_t unit_first, uint32_t unit_last, CallsTape* tapes, uint32_t count, CallsVerdict* verdicts, CallsObs* obs)
{
    bool ok = false;
    if (count > 0 && tapes[0].grammar == CALLS_BATCH_V1)
    {
        ok = calls_judge_batch(cfg, config, dir, pairs, unit_first, unit_last, tapes, count, verdicts, obs);
    }
    else if (count > 0 && tapes[0].grammar == CALLS_LIMIT_V1)
    {
        ok = calls_judge_limit(cfg, config, dir, pairs, tapes, count, verdicts, obs);
    }
    else
    {
        CallsUnit* const u = calloc(1u, sizeof(CallsUnit));
        Calls* cases[BUSTER_CALLS_UNIT] = { NULL };
        ok = u != NULL && count <= BUSTER_CALLS_UNIT;
        if (ok)
        {
            *u = (CallsUnit){
                .cfg = cfg,
                .config = config,
                .dir = dir,
                .pairs = pairs,
                .count = count,
                .verdicts = verdicts,
                .obs = obs,
            };
        }
        memset(verdicts, 0, count * sizeof(verdicts[0]));
        for (uint32_t i = 0; obs != NULL && i < count && i < BUSTER_CALLS_UNIT; i += 1)
        {
            calls_obs_clear(&obs[i]);
        }
        for (uint32_t i = 0u; ok && i < count; i += 1u)
        {
            cases[i] = calls_new();
            ok = cases[i] != NULL;
            if (ok)
            {
                verdicts[i].fits = calls_draw(cases[i], config, &tapes[i], i);
                u->lines[0][i] = cases[i]->caller.text;
                u->lines[1][i] = cases[i]->callee.text;
            }
        }
        ok = ok && calls_around_object(u, cases);
        for (uint32_t side = 0u; ok && side < BUSTER_CALLS_SIDES; side += 1u)
        {
            const uint32_t callers = 0xfu << (side * BUSTER_CALLS_SIDES);
            const uint32_t callees = 0x1111u << side;
            ok = !calls_has_side(cfg, side) || (pairs & callers) == 0u || calls_object(u, side, 0u);
            ok = ok && (!calls_has_side(cfg, side) || (pairs & callees) == 0u || calls_object(u, side, 1u));
        }
        for (uint32_t pair = 0u; ok && pair < BUSTER_CALLS_SIDES * BUSTER_CALLS_SIDES; pair += 1u)
        {
            const uint32_t caller = pair / BUSTER_CALLS_SIDES;
            const uint32_t callee = pair % BUSTER_CALLS_SIDES;
            if ((pairs >> pair & 1u) != 0u && calls_has_side(cfg, caller) && calls_has_side(cfg, callee))
            {
                ok = calls_run_pair(u, caller, callee);
            }
        }
        for (uint32_t i = 0u; i < count && i < BUSTER_CALLS_UNIT; i += 1u)
        {
            calls_delete(cases[i]);
        }
        free(u);
    }
    return ok;
}

static bool calls_judge(const CallsCfg* cfg, CallsConfig config, const char* dir, uint32_t pairs, CallsTape* tapes, uint32_t count, CallsVerdict* verdicts, CallsObs* obs)
{
    return calls_judge_ex(cfg, config, dir, pairs, cfg->first, cfg->last, tapes, count, verdicts, obs);
}

// ---------------------------------------------------------------------------
// 7. Shrinking
// ---------------------------------------------------------------------------

// Shorter first, then smaller choices first.
static int calls_order(const CallsTape* a, const CallsTape* b)
{
    return a->count != b->count ? (a->count < b->count ? -1 : 1) : memcmp(a->draws, b->draws, a->count);
}

static int calls_order_tapes(const void* a, const void* b)
{
    return calls_order(a, b);
}

// The one thing that a candidate has to have wrong too: that a buster side calls neither clang nor gcc, is called by neither, or doesn't
// call itself; else the first pairing that is wrong, refusal or function left to -O0's code. Where clang and gcc call each other, a
// candidate's must too.
typedef struct CallsTarget CallsTarget;
struct CallsTarget
{
    uint32_t wrong;
    uint32_t refused[2];
    uint32_t left[2];
    bool agreed;
    uint32_t pairs; // what has to run to see it
};

static uint32_t calls_lowest(uint32_t bits)
{
    return bits & (0u - bits);
}

static CallsTarget calls_target(const CallsVerdict* v)
{
    CallsTarget t = {
        .agreed = (v->wrong & BUSTER_CALLS_REFERENCES) == 0u,
    };
    bool found = false;
    uint32_t buster = 0u;
    for (uint32_t side = 2u; side < BUSTER_CALLS_SIDES && buster == 0u; side += 1u)
    {
        const uint32_t ways[3] = { BUSTER_CALLS_CALLS(side), BUSTER_CALLS_CALLED(side), BUSTER_CALLS_PAIR(side, side) };
        for (uint32_t i = 0u; i < 3u && buster == 0u; i += 1u)
        {
            buster = (v->wrong & ways[i]) == ways[i] ? ways[i] : 0u;
        }
    }
    if (buster != 0u || v->wrong != 0u)
    {
        t.wrong = buster != 0u ? buster : calls_lowest(v->wrong);
        t.pairs |= t.wrong;
        found = true;
    }
    for (uint32_t half = 0u; half < 2u && !found; half += 1u)
    {
        t.refused[half] = calls_lowest(v->refused[half] & ~v->listed[half]);
        t.left[half] = t.refused[half] == 0u ? calls_lowest(v->left[half]) : 0u;
        const uint32_t sides = t.refused[half] | t.left[half];
        found = sides != 0u;
        for (uint32_t side = 0u; side < BUSTER_CALLS_SIDES; side += 1u)
        {
            t.pairs |= (sides >> side & 1u) == 0u ? 0u : half == 0u ? BUSTER_CALLS_PAIR(side, 0u) : BUSTER_CALLS_PAIR(0u, side);
        }
    }
    return t;
}

static bool calls_meets(const CallsVerdict* v, const CallsTarget* t)
{
    const bool agreed = !t->agreed || (v->wrong & BUSTER_CALLS_REFERENCES) == 0u;
    const bool same = (v->wrong & t->wrong) == t->wrong && (v->refused[0] & t->refused[0]) == t->refused[0] && (v->refused[1] & t->refused[1]) == t->refused[1];
    return v->fits && agreed && same && (v->left[0] & t->left[0]) == t->left[0] && (v->left[1] & t->left[1]) == t->left[1];
}

typedef struct CallsShrink CallsShrink;
struct CallsShrink
{
    const CallsCfg* cfg;
    const char* dir;
    CallsTarget target;
    CallsTape best;
    CallsTape batch[BUSTER_CALLS_UNIT];
    uint32_t batch_count;
    uint64_t* seen; // hashes of the tapes that were judged
    Calls* c;
    bool moved;
};

// Judges the batch by the target's pairings, which takes a few compiles. Its least candidate that fails, and that fails so alone while
// clang and gcc do as before, is the new best.
static void calls_flush(CallsShrink* s)
{
    CallsVerdict* const verdicts = calloc(BUSTER_CALLS_UNIT + 1u, sizeof(CallsVerdict));
    if (verdicts != NULL && s->batch_count > 0u && !s->moved)
    {
        qsort(s->batch, s->batch_count, sizeof(s->batch[0]), calls_order_tapes);
        const bool ok = calls_judge(s->cfg, s->cfg->config, s->dir, s->target.pairs, s->batch, s->batch_count, verdicts, NULL);
        for (uint32_t i = 0u; ok && i < s->batch_count && !s->moved; i += 1u)
        {
            CallsVerdict* const alone = &verdicts[BUSTER_CALLS_UNIT];
            if (calls_meets(&verdicts[i], &s->target) && calls_judge(s->cfg, s->cfg->config, s->dir, s->target.pairs | BUSTER_CALLS_REFERENCES, &s->batch[i], 1u, alone, NULL) && calls_meets(alone, &s->target))
            {
                s->best = s->batch[i];
                s->moved = true;
            }
        }
    }
    s->batch_count = 0u;
    free(verdicts);
}

// BEST with the choices from BEGIN to END replaced by COUNT choices from WITH, if that is a case less than BEST and new.
static void calls_try(CallsShrink* s, uint32_t begin, uint32_t end, const uint8_t* with, uint32_t count)
{
    const CallsTape* const best = &s->best;
    const uint32_t stop = end < best->count ? end : best->count;
    if (!s->moved && begin < best->count && begin + count + (best->count - stop) <= BUSTER_CALLS_TAPE)
    {
        CallsTape t = { .grammar = best->grammar };
        memcpy(t.draws, best->draws, begin);
        memcpy(t.draws + begin, with, count);
        memcpy(t.draws + begin + count, best->draws + stop, best->count - stop);
        t.count = begin + count + best->count - stop;
        if (calls_draw(s->c, s->cfg->config, &t, 0u) && calls_order(&t, best) < 0)
        {
            uint64_t hash = UINT64_C(0xcbf29ce484222325);
            for (uint32_t i = 0u; i < t.count; i += 1u)
            {
                hash = (hash ^ (t.draws[i] + 1u)) * UINT64_C(0x100000001b3);
            }
            hash |= 1u;
            uint32_t at = (uint32_t)(hash >> 32u) % BUSTER_CALLS_SEEN;
            uint32_t probes = 0u;
            while (probes < 64u && s->seen[at] != 0u && s->seen[at] != hash)
            {
                at = (at + 1u) % BUSTER_CALLS_SEEN;
                probes += 1u;
            }
            if (s->seen[at] != hash)
            {
                s->seen[at] = hash;
                s->batch[s->batch_count] = t;
                s->batch_count += 1u;
                if (s->batch_count == BUSTER_CALLS_UNIT)
                {
                    calls_flush(s);
                }
            }
        }
    }
}

// Makes TAPE, whose verdict is V, as small as edits of it with the same thing wrong can: a part removed or replaced by one inside it, runs
// of choices removed, single choices lowered. It ends when no edit is a smaller failure.
static void calls_shrink(const CallsCfg* cfg, const char* dir, CallsTape* tape, const CallsVerdict* v)
{
    CallsShrink* const s = calloc(1u, sizeof(CallsShrink));
    uint64_t* const seen = calloc(BUSTER_CALLS_SEEN, sizeof(uint64_t));
    Calls* const c = calls_new();
    if (s != NULL && seen != NULL && c != NULL)
    {
        *s = (CallsShrink){
            .cfg = cfg,
            .dir = dir,
            .target = calls_target(v),
            .best = *tape,
            .seen = seen,
            .c = c,
            .moved = true,
        };
        while (s->moved)
        {
            static const uint8_t zeros[2];
            CallsSpan spans[BUSTER_CALLS_SPANS];
            s->moved = false;
            (void)calls_draw(c, cfg->config, &s->best, 0u);
            const uint32_t span_count = c->span_count;
            memcpy(spans, c->spans, sizeof(spans));
            for (uint32_t i = 0u; i < span_count; i += 1u)
            {
                const CallsSpan outer = spans[i];
                calls_try(s, outer.begin, outer.end, zeros, 0u);
                calls_try(s, outer.begin, outer.end, zeros, 1u);
                calls_try(s, outer.begin, outer.end, zeros, 2u);
                for (uint32_t j = 0u; j < i; j += 1u)
                {
                    if (spans[j].begin >= outer.begin && spans[j].end <= outer.end && spans[j].end - spans[j].begin < outer.end - outer.begin)
                    {
                        const CallsTape best = s->best;
                        calls_try(s, outer.begin, outer.end, best.draws + spans[j].begin, spans[j].end - spans[j].begin);
                    }
                }
            }
            calls_flush(s);
            for (uint32_t i = 0u; i < s->best.count; i += 1u)
            {
                // A count that is lowered as the choices after it, a run or a member, go.
                for (uint32_t run = 8u; run > 0u; run /= 2u)
                {
                    calls_try(s, i, i + run, zeros, 0u);
                }
                const uint8_t value = s->best.draws[i];
                for (uint8_t lower = 0u; lower < value; lower += 1u)
                {
                    calls_try(s, i, i + 1u, &lower, 1u);
                }
            }
            for (uint32_t i = 0u; i < span_count; i += 1u)
            {
                for (uint32_t at = 0u; at < spans[i].begin && !s->moved; at += 1u)
                {
                    if (s->best.draws[at] > 0u && spans[i].begin - at < 48u)
                    {
                        uint8_t with[48];
                        memcpy(with, s->best.draws + at, spans[i].begin - at);
                        with[0] -= 1u;
                        calls_try(s, at, spans[i].end, with, spans[i].begin - at);
                    }
                }
            }
            calls_flush(s);
        }
        *tape = s->best;
    }
    calls_delete(c);
    free(seen);
    free(s);
}

// ---------------------------------------------------------------------------
// 8. Runs
// ---------------------------------------------------------------------------

typedef struct CallsCase CallsCase;
struct CallsCase
{
    CallsVerdict verdict;
    CallsTape tape;
    CallsVerdict small; // of the shrunk tape
    bool judged;
};

typedef struct CallsKnown CallsKnown;
struct CallsKnown
{
    uint32_t number;
    char result[BUSTER_CALLS_RESULT];
    char cause[96];
    bool met;
};

typedef struct CallsList CallsList;
struct CallsList
{
    char splits[BUSTER_CALLS_SPLITS][48];
    uint32_t split_count;
    CallsKnown* known;
    uint32_t count;
};

// Reads the list: its splits, and the lines of the run's configuration.
static bool calls_read_list(const CallsCfg* cfg, CallsList* list)
{
    FILE* const file = cfg->known != NULL ? fopen(cfg->known, "r") : NULL;
    char line[1024] = "";
    bool ok = cfg->known == NULL || file != NULL;
    while (ok && file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        char first[48], answers[2][512];
        CallsKnown k = { 0 };
        CallsConfig config = CALLS_BASE;
        if (strncmp(line, "refusal\t", 8u) == 0)
        {
            CallsRefusals* const r = cfg->refusals;
            uint32_t met = 0u;
            ok = r->count < BUSTER_CALLS_REFUSALS && sscanf(line + 8, "%47[^\t]\t%u\t#%u\t%159[^\n]", first, &met, &k.number, r->reason[r->count]) == 4 && calls_parse_config(first, strlen(first), &config);
            if (ok && config == cfg->config)
            {
                r->expected[r->count] = met;
                r->count += 1u;
            }
        }
        else if (strncmp(line, "split\t", 6u) == 0)
        {
            ok = list->split_count < BUSTER_CALLS_SPLITS && sscanf(line + 6, "%47[^\t]\t%511[^\t]\t%511[^\t\n]", first, answers[0], answers[1]) == 3 && first[0] != '#';
            if (ok)
            {
                memcpy(list->splits[list->split_count], first, sizeof(first));
                list->split_count += 1u;
            }
        }
        else if (line[0] != '/' && line[0] != '\n')
        {
            ok = sscanf(line, "%47[^\t]\t%u\t%255[^\t]\t%95[^\t\n]", first, &k.number, k.result, k.cause) == 4 && calls_parse_config(first, strlen(first), &config) && list->count < BUSTER_CALLS_KNOWN;
            if (ok && config == cfg->config)
            {
                list->known[list->count] = k;
                list->count += 1u;
            }
        }
    }
    if (file != NULL)
    {
        (void)fclose(file);
    }
    if (!ok)
    {
        fprintf(stderr, "wf_calls: %s can't be read, or this line isn't one of those that src/tests/compiler/calls.c describes: %s\n", cfg->known, line);
    }
    return ok;
}

// Whether a line's causes explain the verdict: a split where clang and gcc don't call each other, and else, or where a buster side fits
// neither of them or something is refused or left to -O0's code, an issue.
static bool calls_explained(const CallsCfg* cfg, const CallsList* list, const CallsKnown* k, const CallsVerdict* v)
{
    bool issue = false;
    bool split = false;
    bool ok = true;
    char causes[sizeof(k->cause)];
    memcpy(causes, k->cause, sizeof(causes));
    char* save = NULL;
    for (const char* cause = strtok_r(causes, ",", &save); cause != NULL; cause = strtok_r(NULL, ",", &save))
    {
        bool named = false;
        for (uint32_t i = 0u; i < list->split_count; i += 1u)
        {
            named = named || strcmp(cause, list->splits[i]) == 0;
        }
        split = split || named;
        issue = issue || cause[0] == '#';
        ok = ok && (named || (cause[0] == '#' && strspn(cause + 1, "0123456789") == strlen(cause + 1) && cause[1] != '\0'));
    }
    const uint32_t refused = (v->refused[0] & ~v->listed[0]) | (v->refused[1] & ~v->listed[1]);
    const bool splits = (v->wrong & BUSTER_CALLS_REFERENCES) != 0u || (refused & 3u) != 0u;
    bool buster = (refused & ~3u) != 0u || v->left[0] != 0u || v->left[1] != 0u || !splits;
    for (uint32_t side = 2u; side < BUSTER_CALLS_SIDES; side += 1u)
    {
        const uint32_t calls = BUSTER_CALLS_CALLS(side);
        const uint32_t called = BUSTER_CALLS_CALLED(side);
        buster = buster || (calls_has_side(cfg, side) && ((v->wrong & calls) == calls || (v->wrong & called) == called || (v->wrong & BUSTER_CALLS_PAIR(side, side)) != 0u));
    }
    return ok && (split || !splits) && (issue || !buster) && (!split || splits);
}

static CallsKnown* calls_find_known(const CallsList* list, uint32_t number)
{
    CallsKnown* found = NULL;
    for (uint32_t i = 0u; i < list->count && found == NULL; i += 1u)
    {
        found = list->known[i].number == number ? &list->known[i] : NULL;
    }
    return found;
}

// Whether the line K says RESULT, the verdict V's. What goes wrong where clang and gcc differ can depend on their versions and on what they
// leave in registers, so there the line has all that may, and RESULT some of it.
static bool calls_as_listed(const CallsKnown* k, const char* result, const CallsVerdict* v)
{
    const bool splits = (v->wrong & BUSTER_CALLS_REFERENCES) != 0u || ((v->refused[0] | v->refused[1]) & 3u) != 0u;
    bool ok = splits || strcmp(k->result, result) == 0;
    char items[BUSTER_CALLS_RESULT];
    snprintf(items, sizeof(items), "%s", result);
    char* save = NULL;
    for (const char* item = splits ? strtok_r(items, ",", &save) : NULL; item != NULL; item = strtok_r(NULL, ",", &save))
    {
        const size_t length = strlen(item);
        bool found = false;
        for (const char* at = strstr(k->result, item); at != NULL && !found; at = strstr(at + 1, item))
        {
            found = (at == k->result || at[-1] == ',') && (at[length] == ',' || at[length] == '\0');
        }
        ok = ok && found;
    }
    return ok;
}

// One job: judges units of cases until none is left (FAILURES NULL), or shrinks the cases in FAILURES.
static bool calls_job(const CallsCfg* cfg, uint32_t job, CallsCase* cases, uint32_t* next, const uint32_t* failures, uint32_t failure_count, CallsObs* single_obs)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/job%u", cfg->dir, job);
    bool ok = mkdir(dir, 0755) == 0 || errno == EEXIST;
    const uint32_t unit = cfg->mode == CALLS_LIMIT_V1 ? 1 : BUSTER_CALLS_UNIT;
    const uint32_t total = failures != NULL ? failure_count : (cfg->last - cfg->first) / unit + 1;
    CallsTape* const tapes = malloc(BUSTER_CALLS_UNIT * sizeof(CallsTape));
    CallsVerdict* const verdicts = malloc(BUSTER_CALLS_UNIT * sizeof(CallsVerdict));
    const bool stream_events = failures == NULL && cfg->search.output != NULL && cfg->shrink == 0;
    CallsObs* const unit_obs = stream_events ? calloc(BUSTER_CALLS_UNIT, sizeof(CallsObs)) : NULL;
    ok = ok && tapes != NULL && verdicts != NULL && (!stream_events || unit_obs != NULL);
    uint32_t at = __atomic_fetch_add(next, 1u, __ATOMIC_RELAXED);
    while (ok && at < total)
    {
        if (failures != NULL)
        {
            CallsCase* const c = &cases[failures[at]];
            calls_shrink(cfg, dir, &c->tape, &c->verdict);
            ok = calls_judge(cfg, cfg->config, dir, BUSTER_CALLS_EVERY, &c->tape, 1u, &c->small, single_obs);
            c->small.group_wrong = c->verdict.group_wrong;
            c->small.group_refused[0] = c->verdict.group_refused[0];
            c->small.group_refused[1] = c->verdict.group_refused[1];
            memcpy(c->small.group_reason, c->verdict.group_reason, sizeof(c->small.group_reason));
        }
        else
        {
            const uint32_t begin = at * unit;
            const uint32_t left = cfg->last - cfg->first + 1 - begin;
            const uint32_t count = left < unit ? left : unit;
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                const uint32_t number = cfg->first + begin + i;
                calls_seed_mode(&tapes[i], cfg->config, cfg->mode, number, cfg->search.seed);
            }
            CallsObs* const obs = unit_obs != NULL ? unit_obs : single_obs;
            ok = calls_judge_ex(cfg, cfg->config, dir, BUSTER_CALLS_EVERY, cfg->first + begin, cfg->first + begin + count - 1u, tapes, count, verdicts, obs);
            for (uint32_t i = 0u; ok && i < count; i += 1u)
            {
                CallsCase* const c = &cases[begin + i];
                c->verdict = verdicts[i];
                c->small = verdicts[i];
                c->tape = tapes[i];
                c->judged = true;
                if (unit_obs != NULL)
                {
                    ok = calls_emit_case(cfg, &tapes[i], &verdicts[i], &unit_obs[i]);
                }
            }
            if (unit_obs != NULL)
            {
                for (uint32_t i = 0; i < count; i += 1)
                {
                    calls_obs_clear(&unit_obs[i]);
                }
            }
        }
        at = ok ? __atomic_fetch_add(next, 1u, __ATOMIC_RELAXED) : at;
    }
    if (unit_obs != NULL)
    {
        for (uint32_t i = 0; i < BUSTER_CALLS_UNIT; i += 1)
        {
            calls_obs_clear(&unit_obs[i]);
        }
        free(unit_obs);
    }
    if (!ok)
    {
        fprintf(stderr, "wf_calls: a compile, link, run or file that has to work failed; see %s with --dir\n", dir);
    }
    free(tapes);
    free(verdicts);
    return ok;
}

static bool calls_jobs(const CallsCfg* cfg, CallsCase* cases, uint32_t* next, const uint32_t* failures, uint32_t failure_count, CallsObs* single_obs)
{
    *next = 0u;
    bool ok = true;
    if (cfg->jobs == 1u)
    {
        ok = calls_job(cfg, 0u, cases, next, failures, failure_count, single_obs);
    }
    else
    {
        uint32_t started = 0u;
        (void)fflush(NULL);
        for (uint32_t job = 0u; job < cfg->jobs; job += 1u)
        {
            const pid_t pid = fork();
            if (pid == 0)
            {
                _exit(calls_job(cfg, job, cases, next, failures, failure_count, NULL) ? 0 : 1);
            }
            started += pid > 0 ? 1u : 0u;
            ok = ok && pid > 0;
        }
        for (uint32_t i = 0u; i < started; i += 1u)
        {
            int status = 0;
            ok = wait(&status) > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && ok;
        }
    }
    return ok;
}

static void calls_print_case(CallsConfig config, const CallsTape* tape)
{
    Calls* const c = calls_new();
    CallsTape copy = *tape;
    if (c != NULL && calls_draw(c, config, &copy, 0u))
    {
        const size_t types = c->types.length;
        if (tape->grammar == CALLS_LIMIT_V1 && c->limit != NULL)
        {
            static const char* const pos_names[GEN_LIMIT_POSITIONS] = { "below", "at", "above" };
            printf("    limit:  %s (%s=%u)\n", gen_limit_registry[c->limit->entry].name, pos_names[c->limit->pos], c->limit->count);
        }
        printf("    types:  %s\n    caller: %s\n    callee: %s\n", c->types.text, c->caller.text + types, c->callee.text + types);
    }
    calls_delete(c);
}

// Prints what isn't as listed, one of each shrunk case with the cases that came to it, and the totals. True when nothing is unexpected.
static bool calls_report(const CallsCfg* cfg, const CallsCase* cases, uint32_t count, const CallsList* list)
{
    // Every mode has a base case 19, for example. A token alone describes the case.
    const char* const mode = cfg->mode == CALLS_ABI_V1 ? "/abi-v1" :
                             cfg->mode == CALLS_SCOPE_V1 ? "/scope-v1" :
                             cfg->mode == CALLS_PP_V1 ? "/pp-v1" :
                             cfg->mode == CALLS_BATCH_V1 ? "/batch-v1" :
                             cfg->mode == CALLS_NUM_V1 ? "/num-v1" :
                             cfg->mode == CALLS_LIMIT_V1 ? "/limit-v1" : "";
    uint32_t right = 0u;
    uint32_t listed = 0u;
    uint32_t splits = 0u;
    uint32_t unexpected = 0u;
    uint32_t pairings = 0u;
    uint32_t wrong = 0u;
    uint32_t by_caller[BUSTER_CALLS_SIDES] = { 0u };
    uint32_t by_callee[BUSTER_CALLS_SIDES] = { 0u };
    uint32_t expected_refused_caller[BUSTER_CALLS_SIDES] = { 0 };
    uint32_t expected_refused_callee[BUSTER_CALLS_SIDES] = { 0 };
    bool enough = true;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const CallsVerdict* const v = &cases[i].verdict;
        const uint32_t number = cfg->first + i;
        char result[BUSTER_CALLS_RESULT];
        calls_result(cfg->config, v, result);
        CallsKnown* const k = calls_find_known(list, number);
        right += calls_right(v) ? 1u : 0u;
        splits += (v->wrong & BUSTER_CALLS_REFERENCES) != 0u ? 1u : 0u;
        pairings += (uint32_t)__builtin_popcount(v->ran);
        wrong += (uint32_t)__builtin_popcount(v->wrong);
        for (uint32_t side = 0u; side < BUSTER_CALLS_SIDES; side += 1u)
        {
            by_caller[side] += (v->ran >> (side * BUSTER_CALLS_SIDES) & 0xfu) != 0u ? 1u : 0u;
            by_callee[side] += (v->ran >> side & 0x1111u) != 0u ? 1u : 0u;
            expected_refused_caller[side] += ((v->expected_refused[0] >> side) & 1) != 0 ? 1 : 0;
            expected_refused_callee[side] += ((v->expected_refused[1] >> side) & 1) != 0 ? 1 : 0;
        }
        const bool as_listed = k != NULL && calls_as_listed(k, result, v);
        if (k != NULL)
        {
            k->met = true;
        }
        if (v->group_reason[0] != '\0')
        {
            unexpected += 1u;
            if (!cfg->quiet)
            {
                CallsVerdict gv = {
                    .wrong = v->group_wrong,
                    .refused = { v->group_refused[0], v->group_refused[1] },
                };
                char gres[BUSTER_CALLS_RESULT];
                calls_result(cfg->config, &gv, gres);
                printf("%s%s\t%u\t%s\tgroup-only\n    %s\n", calls_config_names[cfg->config], mode, number, gres, v->group_reason);
            }
        }
        if (as_listed && calls_explained(cfg, list, k, v))
        {
            listed += 1u;
        }
        else if (k != NULL)
        {
            unexpected += 1u;
            (void)fflush(stdout);
            fprintf(stderr, "%s case %u is listed as %s (%s) and is %s%s: update %s\n", calls_config_names[cfg->config], number, k->result, k->cause, result,
                    as_listed ? ", which its cause doesn't explain (a split where clang and gcc differ, an issue for the rest)" : "", cfg->known);
        }
        else if (!calls_right(v))
        {
            unexpected += 1u;
            uint32_t first = 0u;
            while (first < i && (calls_right(&cases[first].verdict) || calls_find_known(list, cfg->first + first) != NULL ||
                                 calls_order(&cases[first].tape, &cases[i].tape) != 0))
            {
                first += 1u;
            }
            if (!cfg->quiet)
            {
                char token[BUSTER_CALLS_TOKEN];
                calls_token(cfg->config, &cases[i].tape, token);
                printf("%s%s\t%u\t%s\t%s\n", calls_config_names[cfg->config], mode, number, result, token);
                if (first == i)
                {
                    calls_print_case(cfg->config, &cases[i].tape);
                    printf("%s", cases[i].small.reason);
                }
            }
        }
    }
    for (uint32_t i = 0u; i < list->count; i += 1u)
    {
        if (!list->known[i].met)
        {
            unexpected += 1u;
            fprintf(stderr, "%s case %u is listed (%s) and isn't in the run\n", calls_config_names[cfg->config], list->known[i].number, list->known[i].cause);
        }
    }
    uint32_t refusals = 0u;
    (void)fflush(stdout);
    for (uint32_t i = 0u; i < cfg->refusals->count; i += 1u)
    {
        const CallsRefusals* const r = cfg->refusals;
        refusals += r->met[i];
        if (r->met[i] != r->expected[i])
        {
            unexpected += 1u;
            fprintf(stderr, "%s has %u refusals for \"%s\", and %u are listed: update %s\n", calls_config_names[cfg->config], r->met[i], r->reason[i], r->expected[i], cfg->known);
        }
    }
    printf("wf_calls %s%s: %u signatures, %u pairings run, %u wrong; the cases that ran, as caller and callee:", calls_config_names[cfg->config], mode, count, pairings, wrong);
    for (uint32_t side = 0u; side < BUSTER_CALLS_SIDES; side += 1u)
    {
        if (calls_has_side(cfg, side))
        {
            const uint32_t runnable_caller = count - expected_refused_caller[side];
            const uint32_t runnable_callee = count - expected_refused_callee[side];
            printf(" %s %u %u", calls_side_name(cfg->config, side), by_caller[side], by_callee[side]);
            enough = enough && by_caller[side] >= (runnable_caller + 1) / 2 && by_callee[side] >= (runnable_callee + 1) / 2;
        }
    }
    printf("\nwf_calls %s%s: %u right, %u as listed, %u unexpected; clang and gcc differ on %u; %u refusals listed\n", calls_config_names[cfg->config], mode, right, listed, unexpected, splits, refusals);
    if (!enough)
    {
        fprintf(stderr, "wf_calls %s%s: FAIL: a compiler took part in fewer than half of the cases\n", calls_config_names[cfg->config], mode);
    }
    return unexpected == 0u && enough;
}

// Judges the configured cases. COPY, if given, gets the results.
static bool calls_run(CallsCfg* cfg, CallsCase* copy)
{
    const uint32_t count = cfg->last - cfg->first + 1u;
    const size_t bytes = (size_t)count * sizeof(CallsCase) + sizeof(uint32_t);
    CallsList* const list = calloc(1u, sizeof(CallsList));
    uint32_t* const failures = malloc(count * sizeof(uint32_t));
    CallsCase* const cases = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    cfg->refusals = mmap(NULL, sizeof(CallsRefusals), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    bool ok = list != NULL && failures != NULL && cases != MAP_FAILED && cfg->refusals != MAP_FAILED;
    if (ok)
    {
        list->known = calloc(BUSTER_CALLS_KNOWN, sizeof(CallsKnown));
        ok = list->known != NULL && calls_read_list(cfg, list);
    }
    if (ok)
    {
        CallsObs single_obs = { 0 };
        CallsObs* const target_obs = cfg->search.output != NULL && cfg->shrink != 0 ? &single_obs : NULL;
        uint32_t* const next = (uint32_t*)(void*)(cases + count);
        ok = calls_jobs(cfg, cases, next, NULL, 0u, target_obs);
        uint32_t met[BUSTER_CALLS_REFUSALS];
        memcpy(met, cfg->refusals->met, sizeof(met)); // shrinking counts on
        uint32_t failure_count = 0u;
        for (uint32_t i = 0u; ok && i < count; i += 1u)
        {
            if (!calls_right(&cases[i].verdict) && cases[i].verdict.fits && calls_find_known(list, cfg->first + i) == NULL)
            {
                failures[failure_count] = i;
                failure_count += 1u;
            }
            ok = cases[i].judged;
        }
        ok = ok && (cfg->shrink == 0u || failure_count == 0u || calls_jobs(cfg, cases, next, failures, failure_count < cfg->shrink ? failure_count : cfg->shrink, target_obs));
        if (ok && target_obs != NULL)
        {
            ok = calls_emit_case(cfg, &cases[0].tape, &cases[0].small, target_obs);
        }
        if (ok && cfg->search.output != NULL)
        {
            uint64_t compared = 0;
            for (uint32_t i = 0; i < count; i += 1)
            {
                const CallsVerdict* const v = cfg->shrink != 0 ? &cases[i].small : &cases[i].verdict;
                compared += (v->ran & BUSTER_CALLS_REFERENCES) == BUSTER_CALLS_REFERENCES ? 1 : 0;
            }
            ok = fflush(cfg->search.output) == 0 && !ferror(cfg->search.output);
            if (ok)
            {
                wf_search_total(&cfg->search, count, compared);
                ok = fflush(cfg->search.output) == 0 && !ferror(cfg->search.output);
            }
        }
        calls_obs_clear(&single_obs);
        memcpy(cfg->refusals->met, met, sizeof(met));
        ok = ok && calls_report(cfg, cases, count, list);
        if (copy != NULL)
        {
            memcpy(copy, cases, count * sizeof(CallsCase));
        }
    }
    if (cases != MAP_FAILED)
    {
        (void)munmap(cases, bytes);
    }
    if (cfg->refusals != MAP_FAILED)
    {
        (void)munmap(cfg->refusals, sizeof(CallsRefusals));
    }
    cfg->refusals = NULL;
    free(list != NULL ? list->known : NULL);
    free(list);
    free(failures);
    return ok;
}

static bool calls_replay(CallsCfg* cfg)
{
    CallsTape tape;
    CallsVerdict* const verdict = calloc(1u, sizeof(CallsVerdict));
    CallsObs obs = { 0 };
    bool ok = verdict != NULL && calls_parse_token(cfg->token, &cfg->config, &tape);
    if (!ok)
    {
        fprintf(stderr, "wf_calls: %s is no token\n", cfg->token);
    }
    else
    {
        char result[BUSTER_CALLS_RESULT] = "a compile, link, run or file that has to work failed";
        calls_print_case(cfg->config, &tape);
        ok = calls_judge(cfg, cfg->config, cfg->dir, BUSTER_CALLS_EVERY, &tape, 1u, verdict, cfg->search.output != NULL ? &obs : NULL);
        if (ok && cfg->replay_shrink && !calls_right(verdict))
        {
            calls_shrink(cfg, cfg->dir, &tape, verdict);
            ok = calls_judge(cfg, cfg->config, cfg->dir, BUSTER_CALLS_EVERY, &tape, 1u, verdict, cfg->search.output != NULL ? &obs : NULL);
            if (ok)
            {
                char shrunk_token[BUSTER_CALLS_TOKEN];
                calls_token(cfg->config, &tape, shrunk_token);
                printf("shrunk: %s\n", shrunk_token);
                calls_print_case(cfg->config, &tape);
            }
        }
        if (ok)
        {
            calls_result(cfg->config, verdict, result);
            if (cfg->search.output != NULL)
            {
                ok = calls_emit_case(cfg, &tape, verdict, &obs) && fflush(cfg->search.output) == 0 && !ferror(cfg->search.output);
                if (ok)
                {
                    const uint64_t compared = (verdict->ran & BUSTER_CALLS_REFERENCES) == BUSTER_CALLS_REFERENCES ? 1 : 0;
                    wf_search_total(&cfg->search, 1, compared);
                    ok = fflush(cfg->search.output) == 0 && !ferror(cfg->search.output);
                }
            }
        }
        printf("%s%s\n", verdict->reason, result);
        ok = ok && calls_right(verdict);
    }
    calls_obs_clear(&obs);
    free(verdict);
    return ok;
}

// ---------------------------------------------------------------------------
// 9. The faulty compiler and the self-test
// ---------------------------------------------------------------------------

// A compiler that stands in cc's place: clang at -O2, with FIND read as REPLACE in the source or, where IR, in LLVM's text of the unit at -O1.
// With no REPLACE it refuses a unit that has FIND.
typedef struct CallsFault CallsFault;
struct CallsFault
{
    const char* name;
    bool ir;
    const char* find;
    const char* replace;
    uint32_t cases;
    uint32_t longest; // the choices that a shrunk failure can have at most, or 0 where none is shrunk
    const char* some;  // a result that at least one case must have
    uint32_t never;    // pairings that must be right in every case
    bool lists;        // also run with lists of known failures
    CallsMode mode;
    uint32_t first;
};

#define BUSTER_CALLS_WITH_CC (BUSTER_CALLS_PAIR(2u, 0u) | BUSTER_CALLS_PAIR(2u, 1u) | BUSTER_CALLS_PAIR(0u, 2u) | BUSTER_CALLS_PAIR(1u, 2u))

static const CallsFault calls_faults[] = {
    { "sound", false, NULL, NULL, 100u, 0u, NULL, BUSTER_CALLS_WITH_CC | BUSTER_CALLS_PAIR(2u, 2u), true, CALLS_RANDOM, 1 },
    // The mistake that no test of one compiler finds: caller and callee share a convention of their own. It has no variable arguments.
    { "shared convention", false, " HOW ", " __attribute__((ms_abi)) ", 50u, 12u, "clang>cc,gcc>cc,cc>clang,cc>gcc", BUSTER_CALLS_PAIR(2u, 2u), true, CALLS_RANDOM, 1 },
    // clang relies on the caller to extend a narrow argument, and gcc doesn't.
    { "narrow arguments", true, " signext", "", 200u, 0u, "cc>clang", BUSTER_CALLS_PAIR(2u, 2u) | BUSTER_CALLS_PAIR(2u, 1u), false, CALLS_RANDOM, 1 },
    { "callee's result", false, "in[0]", "(in[0] + 1)", 50u, 0u, "clang>cc,gcc>cc,cc>cc", BUSTER_CALLS_PAIR(2u, 0u) | BUSTER_CALLS_PAIR(2u, 1u), false, CALLS_RANDOM, 1 },
    { "caller's crash", false, "in[1]", "(unsigned char *)8", 50u, 0u, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_PAIR(0u, 2u) | BUSTER_CALLS_PAIR(1u, 2u), false, CALLS_RANDOM, 1 },
    { "refusal", false, "__int128", NULL, 50u, 0u, "cc>-,->cc", BUSTER_CALLS_WITH_CC | BUSTER_CALLS_PAIR(2u, 2u), true, CALLS_RANDOM, 1 },
    { "everything", false, "void", NULL, 10u, 0u, "cc>-,->cc", 0u, true, CALLS_RANDOM, 1 }, // the run must fail for want of results, with a list too
    { "outer", false, "T x = 3 * step; trace = trace * 10 + x;", "T x = 3 * step; trace = trace * 10 + *outer;",
      4, 1, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_SCOPE_V1, 1 },
    { "restart", false, "n += 2 * step;", "n = 2 * step;", 4, 5, "clang>cc,gcc>cc,cc>cc", BUSTER_CALLS_CALLS(2), false, CALLS_SCOPE_V1, 173 },
    { "pp-rescan", false, "PP_H(PP_H(", "PP_H((", 9, 1, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_PP_V1, 1 },
    { "pp-paste", false, "PP_CAT(v_, PP_RAW)", "PP_CAT(v_, PP_EXP)", 9, 1, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_PP_V1, 1 },
    { "pp-space", false, "/**/", "", 9, 5, "clang>cc,gcc>cc,cc>cc", BUSTER_CALLS_CALLS(2), false, CALLS_PP_V1, 289 },
    { "sound", false, NULL, NULL, GEN_BATCH_CASES, 0, NULL, BUSTER_CALLS_WITH_CC | BUSTER_CALLS_PAIR(2u, 2u), false, CALLS_BATCH_V1, 1 },
    { "batch-noop", false, NULL, NULL, 24, 0, NULL, BUSTER_CALLS_WITH_CC | BUSTER_CALLS_PAIR(2u, 2u), false, CALLS_BATCH_V1, 1 },
    { "batch-last-only", false, NULL, NULL, 24, 1, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_BATCH_V1, 1 },
    { "batch-macro", false, NULL, NULL, 24, 1, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_BATCH_V1, 1 },
    { "batch-hdr", false, NULL, NULL, 24, 5, "clang>cc,gcc>cc,cc>cc", BUSTER_CALLS_CALLS(2), false, CALLS_BATCH_V1, 193 },
    { "batch-pack", false, NULL, NULL, 24, 5, "clang>cc,gcc>cc,cc>cc", BUSTER_CALLS_CALLS(2), false, CALLS_BATCH_V1, 193 },
    { "batch-flag", false, NULL, NULL, 24, 2, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_BATCH_V1, 1 },
    { "batch-obj", false, NULL, NULL, 24, 1, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_BATCH_V1, 1 },
    { "sound", false, NULL, NULL, GEN_NUM_CASES, 0, NULL, BUSTER_CALLS_WITH_CC | BUSTER_CALLS_PAIR(2u, 2u), false, CALLS_NUM_V1, 1 },
    { "num-int-obo", false, "-2147483647 - 1", "-2147483647", 112, 2, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_NUM_V1, 1 },
    { "num-fp-mid", false, "0x1.000001p0f", "0x1.000002p0f", 112, 5, "clang>cc,gcc>cc,cc>cc", BUSTER_CALLS_CALLS(2), false, CALLS_NUM_V1, 449 },
    { "num-dec-mid", false, "1.00000000000000011102230246251565404236316680908203125;", "1.0000000000000002220446049250313080847263336181640625;", 112, 2, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_NUM_V1, 1 },
    { "num-rt-obo", false, "volatile long nb = 2147483647L; T nv = nb + 1L;", "volatile long nb = 2147483647L; T nv = nb;", 112, 5, "clang>cc,gcc>cc,cc>cc", BUSTER_CALLS_CALLS(2), false, CALLS_NUM_V1, 561 },
    { "num-hash-col", false, "static const T nc = (unsigned short)1;", "static const T nc = (unsigned short)33536;", 112, 2, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_NUM_V1, 1 },
    { "limit-obo-tight", false, NULL, NULL, 3, 2, "cc>-", BUSTER_CALLS_CALLED(2), false, CALLS_LIMIT_V1, 35 },
    { "limit-obo-loose", false, NULL, NULL, 3, 2, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_LIMIT_V1, 65 },
    { "limit-obo-cli", false, NULL, NULL, 3, 4, "clang>cc,gcc>cc,cc>cc", BUSTER_CALLS_CALLS(2), false, CALLS_LIMIT_V1, 283 },
    { "limit-obo-diag", false, NULL, NULL, 3, 2, "cc>clang,cc>gcc,cc>cc", BUSTER_CALLS_CALLED(2), false, CALLS_LIMIT_V1, 75 },
    { "limit-obo-wrap", false, NULL, NULL, 3, 4, "clang>cc,gcc>cc,cc>cc", BUSTER_CALLS_CALLS(2), false, CALLS_LIMIT_V1, 233 },
};

// Writes TEXT to PATH with FIND replaced.
static bool calls_write_replaced(const char* path, const char* text, const CallsFault* fault)
{
    FILE* const file = fopen(path, "w");
    const char* hit = fault->find != NULL ? strstr(text, fault->find) : NULL;
    while (file != NULL && hit != NULL)
    {
        (void)fwrite(text, 1u, (size_t)(hit - text), file);
        fputs(fault->replace, file);
        text = hit + strlen(fault->find);
        hit = strstr(text, fault->find);
    }
    if (file != NULL)
    {
        fputs(text, file);
    }
    return file != NULL && fclose(file) == 0;
}

static bool calls_faulty_takes_operand(const char* a)
{
    return strcmp(a, "-I") == 0 || strcmp(a, "-iquote") == 0 || strcmp(a, "-isystem") == 0 ||
           strcmp(a, "-idirafter") == 0 || strcmp(a, "-include") == 0 || strcmp(a, "-o") == 0 ||
           strcmp(a, "-MT") == 0 || strcmp(a, "-D") == 0 || strcmp(a, "-U") == 0;
}

static int calls_faulty_limit_cc(int argc, char** argv)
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
        if (strcmp(a, "-c") != 0 && strcmp(a, "--opt-report") != 0)
        {
            if (strcmp(a, "-o") == 0 && i + 1 < argc)
            {
                out_path = argv[i + 1];
                i += 1;
            }
            else if (calls_faulty_takes_operand(a) && i + 1 < argc && flag_count + 2 < BUSTER_CALLS_COUNT(flags))
            {
                flags[flag_count++] = argv[i];
                flags[flag_count++] = argv[i + 1];
                i += 1;
            }
            else if (a[0] == '-' && flag_count + 1 < BUSTER_CALLS_COUNT(flags))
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
                char* const text = calls_read(in_path);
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
                cmd[n++] = "-O0";
                cmd[n++] = "-w";
                cmd[n++] = "-fno-strict-aliasing";
                cmd[n++] = "-DHOW=";
                for (uint32_t i = 0; i < flag_count; i += 1)
                {
                    cmd[n++] = flags[i];
                }
                cmd[n++] = "-c";
                cmd[n++] = (char*)compile_in;
                cmd[n++] = "-o";
                cmd[n++] = (char*)out_path;
                cmd[n] = NULL;
                status = calls_exec(cmd, "/dev/null", "/dev/null");
            }
            else
            {
                status = 1;
            }
        }
    }
    return status;
}

static int calls_faulty_batch_cc(int argc, char** argv)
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
    bool has_opt_report = false;
    bool has_cli_def = false;
    bool has_md = false;
    for (int i = 4; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "--opt-report") == 0)
        {
            has_opt_report = true;
        }
        else if (strcmp(a, "-c") != 0)
        {
            if (strcmp(a, "-o") == 0 && i + 1 < argc)
            {
                out_path = argv[i + 1];
                i += 1;
            }
            else if (calls_faulty_takes_operand(a) && i + 1 < argc && flag_count + 2 < 48)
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
        if (out_path == NULL && strcmp(name, "batch-group-both-refuse") == 0)
        {
            char* const text = calls_read(inputs[0]);
            refuse_single = text != NULL && !has_cli_def && strstr(text, "batch_sc0_probe()") != NULL &&
                            strstr(text, " c1(") == NULL && strstr(text, " f1(") == NULL;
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
            cmd[n++] = "-O2";
            cmd[n++] = "-w";
            cmd[n++] = "-fno-strict-aliasing";
            cmd[n++] = "-DHOW=";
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
            status = calls_exec(cmd, "/dev/null", "/dev/null");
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
            pre_cmd[pn++] = "-O2";
            pre_cmd[pn++] = "-w";
            pre_cmd[pn++] = "-fno-strict-aliasing";
            pre_cmd[pn++] = "-DHOW=";
            for (uint32_t i = 0; i < flag_count; i += 1)
            {
                pre_cmd[pn++] = flags[i];
            }
            pre_cmd[pn++] = "-c";
            pre_cmd[pn++] = (char*)inputs[0];
            pre_cmd[pn] = NULL;
            status = calls_exec(pre_cmd, "/dev/null", "/dev/null");
        }
        if (status == 0)
        {
            char* const pre_text = calls_read(inputs[0]);
            char* const tgt_text = calls_read(inputs[1]);
            const size_t tgt_len = tgt_text != NULL ? strlen(tgt_text) : 0;
            const size_t leak_cap = tgt_len + 1024;
            char* const leak_buf = malloc(leak_cap);
            const bool text_leaked = pre_text != NULL && tgt_text != NULL && leak_buf != NULL &&
                                     gen_batch_inject_leak(name, pre_text, tgt_text, leak_buf, leak_cap);
            const bool flag_leaked = strcmp(name, "batch-flag") == 0 && has_drop_undef && access(".wf_leaked_drop", F_OK) == 0;
            const bool single_fallback = strcmp(name, "batch-group-mix") == 0 && has_opt_report && tgt_text != NULL &&
                                         strstr(tgt_text, "typedef signed char T;") != NULL &&
                                         strstr(tgt_text, " c1(") == NULL && strstr(tgt_text, " f1(") == NULL;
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
                tgt_cmd[tn++] = "-O2";
                tgt_cmd[tn++] = "-w";
                tgt_cmd[tn++] = "-fno-strict-aliasing";
                tgt_cmd[tn++] = "-DHOW=";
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
                status = calls_exec(tgt_cmd, "/dev/null", "/dev/null");
                if (status == 0 && single_fallback)
                {
                    fprintf(stderr, "buster-opt: 'c0' takes -O0's code: planted fallback\n");
                }
                if (status == 0 && strcmp(name, "batch-group-dep") == 0 && has_md && tgt_text != NULL &&
                    strstr(tgt_text, " c1(") == NULL && strstr(tgt_text, " f1(") == NULL &&
                    strstr(tgt_text, "batch_sc0_probe()") != NULL && strstr(tgt_text, "typedef signed char T;") != NULL)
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

// `fault NAME CLANG -c SOURCE -o OBJECT`.
static int calls_faulty_cc(int argc, char** argv)
{
    int status = 2;
    if (argc >= 5 && strncmp(argv[2], "limit-", 6) == 0)
    {
        status = calls_faulty_limit_cc(argc, argv);
    }
    else if (argc >= 5 && (strncmp(argv[2], "batch-", 6) == 0 || (strcmp(argv[2], "sound") == 0 && argc != 8)))
    {
        status = calls_faulty_batch_cc(argc, argv);
    }
    else
    {
        const CallsFault* fault = NULL;
        for (uint32_t i = 0u; argc == 8 && i < BUSTER_CALLS_COUNT(calls_faults); i += 1u)
        {
            fault = strcmp(argv[2], calls_faults[i].name) == 0 ? &calls_faults[i] : fault;
        }
        char* const source = fault != NULL ? calls_read(argv[5]) : NULL;
        const size_t prelude = sizeof(calls_prelude) - 1u;
        const char* const cases = source != NULL && strncmp(source, calls_prelude, prelude) == 0 ? source + prelude : NULL;
        if (cases != NULL && fault->find != NULL && fault->replace == NULL && strstr(cases, fault->find) != NULL)
        {
            fprintf(stderr, "error: a planted refusal\n");
            status = 1;
        }
        else if (cases != NULL)
        {
            static const CallsFault none = { .name = "none" };
            char path[PATH_MAX], ir[PATH_MAX];
            snprintf(path, sizeof(path), "%s.fault.c", argv[7]);
            snprintf(ir, sizeof(ir), "%s.fault.ll", argv[7]);
            char* to_ir[] = { argv[3], "-std=gnu17", "-O1", "-w", "-DHOW=", "-S", "-emit-llvm", path, "-o", ir, NULL };
            char* to_object[] = { argv[3], "-O2", "-w", "-fno-strict-aliasing", "-std=gnu17", "-DHOW=", "-c", path, "-o", argv[7], NULL };
            status = calls_write_replaced(path, source, fault->ir || fault->replace == NULL ? &none : fault) ? 0 : 1;
            if (status == 0 && fault->ir)
            {
                status = calls_exec(to_ir, "/dev/null", "/dev/null");
                char* const text = status == 0 ? calls_read(ir) : NULL;
                status = text != NULL && calls_write_replaced(ir, text, fault) ? 0 : 1;
                free(text);
                to_object[3] = "-w";
                to_object[4] = "-w";
                to_object[7] = ir;
            }
            status = status == 0 ? calls_exec(to_object, "/dev/null", "/dev/null") : status;
        }
        free(source);
    }
    return status;
}

// Writes a list with every failure of CASES, and with SPARE a case that is right too, or CHANGED, one failure with another result.
static bool calls_write_list(const CallsCfg* cfg, const char* path, const CallsCase* cases, uint32_t count, bool spare, bool changed)
{
    FILE* const file = fopen(path, "w");
    if (file != NULL)
    {
        fprintf(file, "split\tany\tone\tanother\n");
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            char result[BUSTER_CALLS_RESULT];
            const bool fails = !calls_right(&cases[i].verdict);
            calls_result(cfg->config, &cases[i].verdict, result);
            if (fails || spare)
            {
                const bool split = (cases[i].verdict.wrong & BUSTER_CALLS_REFERENCES) != 0u;
                fprintf(file, "%s\t%u\t%s\t%s\n", calls_config_names[cfg->config], i + 1u, fails && !changed ? result : "clang>cc", split ? "any,#1" : "#1");
                spare = spare && fails;
                changed = false;
            }
        }
    }
    return file != NULL && fclose(file) == 0;
}

// Runs CFG quietly with the fault INDEX planted, and checks what the run finds.
static bool calls_check_fault(CallsCfg cfg, uint32_t index)
{
    const CallsFault* const fault = &calls_faults[index];
    const uint32_t count = fault->cases;
    CallsCase* const cases = calloc(count, sizeof(CallsCase));
    cfg.cc = cfg.self;
    cfg.cc_args[0] = "fault";
    cfg.cc_args[1] = fault->name;
    cfg.cc_args[2] = cfg.clang;
    cfg.cc_arg_count = 3u;
    cfg.opt = NULL;
    cfg.config = CALLS_BASE;
    cfg.mode = fault->mode;
    cfg.first = fault->first;
    cfg.last = cfg.first + count - 1;
    cfg.known = NULL;
    cfg.quiet = true;
    cfg.shrink = fault->longest > 0u ? 1u : 0u;
    const bool passed = calls_run(&cfg, cases);
    uint32_t judged = 0u;
    uint32_t some = 0u;
    uint32_t never = 0u;
    uint32_t shortest = UINT32_MAX;
    for (uint32_t i = 0u; cases != NULL && i < count; i += 1u)
    {
        // A case where clang and gcc differ says nothing about the fault.
        const CallsVerdict* const v = &cases[i].verdict;
        const bool split = (v->wrong & BUSTER_CALLS_REFERENCES) != 0u;
        char result[BUSTER_CALLS_RESULT];
        calls_result(cfg.config, v, result);
        judged += cases[i].judged ? 1u : 0u;
        some += fault->some != NULL && strcmp(result, fault->some) == 0 ? 1u : 0u;
        never += !split && (v->wrong & fault->never) != 0u ? 1u : 0u;
        shortest = !split && !calls_right(v) && cases[i].tape.count < shortest ? cases[i].tape.count : shortest;
    }
    bool ok = judged == count && (some > 0u) == (fault->some != NULL) && never == 0u && (fault->longest == 0u || shortest <= fault->longest);
    if (fault->mode == CALLS_SCOPE_V1 || fault->mode == CALLS_PP_V1)
    {
        ok = ok && !passed && some == 1;
        for (uint32_t i = 0; ok && i < count; i += 1)
        {
            const CallsCase* const c = &cases[i];
            ok = c->tape.grammar == fault->mode && (calls_right(&c->verdict) || (c->verdict.wrong != 0 && c->small.wrong == c->verdict.wrong));
        }
    }
    else if (fault->mode == CALLS_BATCH_V1)
    {
        if (fault->some == NULL)
        {
            ok = ok && passed;
        }
        else
        {
            const bool last_only = strcmp(fault->name, "batch-last-only") == 0;
            const uint32_t want_some = last_only ? 24 : (strcmp(fault->name, "batch-flag") == 0 ? 6 : 4);
            const char* const want_tok = last_only || strcmp(fault->name, "batch-macro") == 0 ? "base:batch-v1:" :
                                         strcmp(fault->name, "batch-hdr") == 0 ? "base:batch-v1:10001" :
                                         strcmp(fault->name, "batch-pack") == 0 ? "base:batch-v1:40001" :
                                         strcmp(fault->name, "batch-flag") == 0 ? "base:batch-v1:01" : "base:batch-v1:5";
            const char* const want_msg = last_only ? "missing or invalid predecessor object" : "batch object differs from alone";
            ok = ok && !passed && some == want_some;
            bool checked_shrink = false;
            for (uint32_t i = 0; ok && i < count; i += 1)
            {
                const CallsCase* const c = &cases[i];
                ok = c->tape.grammar == CALLS_BATCH_V1 && (calls_right(&c->verdict) || (c->verdict.wrong != 0 && c->small.wrong == c->verdict.wrong));
                if (ok && !checked_shrink && !calls_right(&c->verdict))
                {
                    char tok[BUSTER_CALLS_TOKEN];
                    calls_token(CALLS_BASE, &c->tape, tok);
                    ok = strcmp(tok, want_tok) == 0 && strstr(c->small.reason, want_msg) != NULL;
                    checked_shrink = true;
                }
            }
            ok = ok && checked_shrink;
            if (ok)
            {
                CallsCfg rep = cfg;
                rep.token = want_tok;
                rep.replay_shrink = false;
                ok = !calls_replay(&rep);
                rep.cc_args[1] = "sound";
                ok = ok && calls_replay(&rep);
            }
        }
    }
    else if (fault->mode == CALLS_NUM_V1 || fault->mode == CALLS_LIMIT_V1)
    {
        if (fault->some == NULL)
        {
            ok = ok && passed;
        }
        else
        {
            const bool is_num = fault->mode == CALLS_NUM_V1;
            const char* const want_tok = strcmp(fault->name, "num-int-obo") == 0 ? "base:num-v1:03" :
                                         strcmp(fault->name, "num-fp-mid") == 0 ? "base:num-v1:90001" :
                                         strcmp(fault->name, "num-dec-mid") == 0 ? "base:num-v1:a3" :
                                         strcmp(fault->name, "num-rt-obo") == 0 ? "base:num-v1:17101" :
                                         strcmp(fault->name, "num-hash-col") == 0 ? "base:num-v1:71" :
                                         strcmp(fault->name, "limit-obo-tight") == 0 ? "base:limit-v1:31" :
                                         strcmp(fault->name, "limit-obo-loose") == 0 ? "base:limit-v1:02" :
                                         strcmp(fault->name, "limit-obo-cli") == 0 ? "base:limit-v1:r201" :
                                         strcmp(fault->name, "limit-obo-diag") == 0 ? "base:limit-v1:b2" : "base:limit-v1:9101";
            const char* const nonmin_tok = strcmp(fault->name, "num-int-obo") == 0 ? "base:num-v1:030105" :
                                           strcmp(fault->name, "num-fp-mid") == 0 ? "base:num-v1:900115" :
                                           strcmp(fault->name, "num-dec-mid") == 0 ? "base:num-v1:a30105" :
                                           strcmp(fault->name, "num-rt-obo") == 0 ? "base:num-v1:171115" :
                                           strcmp(fault->name, "num-hash-col") == 0 ? "base:num-v1:710105" :
                                           strcmp(fault->name, "limit-obo-tight") == 0 ? "base:limit-v1:31105" :
                                           strcmp(fault->name, "limit-obo-loose") == 0 ? "base:limit-v1:02105" :
                                           strcmp(fault->name, "limit-obo-cli") == 0 ? "base:limit-v1:r2115" :
                                           strcmp(fault->name, "limit-obo-diag") == 0 ? "base:limit-v1:b2105" : "base:limit-v1:91115";
            ok = ok && !passed && some == 1;
            const CallsVerdict* hit_verdict = NULL;
            for (uint32_t i = 0; ok && i < count; i += 1)
            {
                const CallsCase* const c = &cases[i];
                ok = c->tape.grammar == fault->mode && (calls_right(&c->verdict) || (c->small.wrong == c->verdict.wrong && c->small.refused[0] == c->verdict.refused[0] && c->small.refused[1] == c->verdict.refused[1]));
                if (ok && !calls_right(&c->verdict))
                {
                    char tok[BUSTER_CALLS_TOKEN];
                    calls_token(CALLS_BASE, &c->tape, tok);
                    ok = strcmp(tok, want_tok) == 0;
                    hit_verdict = &c->verdict;
                }
            }
            if (ok && hit_verdict != NULL)
            {
                CallsTape nonmin;
                CallsConfig parsed_cfg = CALLS_BASE;
                char shrunk_tok[BUSTER_CALLS_TOKEN];
                ok = calls_parse_token(nonmin_tok, &parsed_cfg, &nonmin) && parsed_cfg == CALLS_BASE && nonmin.grammar == fault->mode;
                if (ok)
                {
                    calls_shrink(&cfg, cfg.dir, &nonmin, hit_verdict);
                    calls_token(CALLS_BASE, &nonmin, shrunk_tok);
                    ok = strcmp(shrunk_tok, want_tok) == 0;
                }
                CallsCfg rep = cfg;
                rep.token = want_tok;
                rep.replay_shrink = false;
                ok = ok && !calls_replay(&rep);
                if (ok && !is_num)
                {
                    const char* const neighbor_tok = strcmp(fault->name, "limit-obo-tight") == 0 ? "base:limit-v1:3" :
                                                     strcmp(fault->name, "limit-obo-loose") == 0 ? "base:limit-v1:01" :
                                                     strcmp(fault->name, "limit-obo-cli") == 0 ? "base:limit-v1:r101" :
                                                     strcmp(fault->name, "limit-obo-diag") == 0 ? "base:limit-v1:b1" : "base:limit-v1:9001";
                    rep.token = neighbor_tok;
                    ok = calls_replay(&rep);
                    rep.token = want_tok;
                }
                rep.cc_args[1] = is_num ? "sound" : "limit-sound";
                ok = ok && calls_replay(&rep);
            }
        }
    }
    printf("  %s: %u of %u cases show it, %u pairings that it can't touch are wrong: %s\n", fault->name, some, count, never, ok ? "PASS" : "FAIL");

    // With every failure listed a run passes. With a right case listed, or another result, it doesn't.
    if (ok && fault->lists)
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/known.tsv", cfg.dir);
        cfg.known = path;
        cfg.shrink = 0u;
        const bool compares = strcmp(fault->name, "everything") != 0;
        ok = calls_write_list(&cfg, path, cases, count, false, false) && calls_run(&cfg, NULL) == compares;
        ok = ok && (!compares || (calls_write_list(&cfg, path, cases, count, true, false) && !calls_run(&cfg, NULL)));
        ok = ok && (!compares || fault->some == NULL || (calls_write_list(&cfg, path, cases, count, false, true) && !calls_run(&cfg, NULL)));
        printf("  %s, with its failures listed: %s\n", fault->name, ok ? "PASS" : "FAIL");
    }
    free(cases);
    return ok;
}

// What a program prints for four cases, the third refused by the callee's side and the last too large, and whether that may count.
static bool calls_check_rows(void)
{
    static const struct
    {
        const char* name;
        const char* text;
        bool accepted;
    } rows[] = {
        { "complete", "0\tok\t\n1\twrong\twhy\n2\tmissing\tmissing callee\nend\n", true },
        { "a row left out", "0\tok\t\n2\tmissing\tmissing callee\nend\n", false },
        { "the refused case's row left out", "0\tok\t\n1\tok\t\nend\n", false },
        { "a row twice", "0\tok\t\n0\tok\t\n1\tok\t\n2\tmissing\tmissing callee\nend\n", false },
        { "missing, and nobody refuses it", "0\tmissing\tmissing callee\n1\tok\t\n2\tmissing\tmissing callee\nend\n", false },
        { "refused, and it ran", "0\tok\t\n1\tok\t\n2\tok\t\nend\n", false },
        { "a row for the case that is too large", "0\tok\t\n1\tok\t\n2\tmissing\tmissing callee\n3\tok\t\nend\n", false },
        { "an unknown word", "0\tfine\t\n1\tok\t\n2\tmissing\tmissing callee\nend\n", false },
        { "no last line", "0\tok\t\n1\tok\t\n2\tmissing\tmissing callee\n", false },
        { "nothing", "", false },
    };
    bool ok = true;
    for (uint32_t i = 0u; i < BUSTER_CALLS_COUNT(rows); i += 1u)
    {
        CallsVerdict verdicts[4] = { { .fits = true }, { .fits = true }, { .fits = true, .refused = { 0u, 1u << 2u } }, { 0 } };
        const CallsUnit unit = {
            .config = CALLS_BASE,
            .count = 4u,
            .verdicts = verdicts,
        };
        char text[256], why[160];
        snprintf(text, sizeof(text), "%s", rows[i].text);
        const bool accepted = calls_read_rows(&unit, 0u, 2u, text, why);
        const bool right = accepted == rows[i].accepted && (!accepted || (verdicts[0].wrong == 0u && verdicts[1].wrong == BUSTER_CALLS_PAIR(0u, 2u) && verdicts[2].ran == 0u));
        if (!right)
        {
            printf("  a program's rows, %s: FAIL\n", rows[i].name);
        }
        ok = ok && right;
    }
    printf("  rows left out, repeated or unexpected are no results: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

// G1 at 886c9a140, abi-v1 at 3725e507f, scope-v1 at dc328c55f, pp-v1 at 6db27d655 and batch-v1 at 7e222ee5a, including the observers and positions in units of 50.
static bool calls_check_frozen(Calls* c)
{
    static const struct
    {
        CallsConfig config;
        CallsMode mode;
        uint32_t count;
        uint64_t digest;
    } frozen[] = {
        { CALLS_BASE, CALLS_RANDOM, 1500, UINT64_C(0x24a031a26aba01a2) },
        { CALLS_V3, CALLS_RANDOM, 600, UINT64_C(0xd44a96c74885de01) },
        { CALLS_V4, CALLS_RANDOM, 600, UINT64_C(0x0765cfd997bdda0f) },
        { CALLS_BASE, CALLS_ABI_V1, 56, UINT64_C(0x10caefc8ae6be183) },
        { CALLS_V3, CALLS_ABI_V1, 56, UINT64_C(0xc3fd8d19b8885b00) },
        { CALLS_V4, CALLS_ABI_V1, 56, UINT64_C(0x5c3b6bc1326124fe) },
        { CALLS_AARCH64, CALLS_ABI_V1, 56, UINT64_C(0x3cc0ed94e7981677) },
        { CALLS_BASE, CALLS_SCOPE_V1, 320, UINT64_C(0x4ed181aabf1fc12f) },
        { CALLS_V3, CALLS_SCOPE_V1, 320, UINT64_C(0x090fceecf466257e) },
        { CALLS_V4, CALLS_SCOPE_V1, 320, UINT64_C(0x7fe93019b7313016) },
        { CALLS_AARCH64, CALLS_SCOPE_V1, 320, UINT64_C(0xe7ae69eca06bb205) },
        { CALLS_BASE, CALLS_PP_V1, 576, UINT64_C(0x5a1919707b9f034e) },
        { CALLS_V3, CALLS_PP_V1, 576, UINT64_C(0x4c177c4f98c9aa50) },
        { CALLS_V4, CALLS_PP_V1, 576, UINT64_C(0x29e195dbffbdd760) },
        { CALLS_AARCH64, CALLS_PP_V1, 576, UINT64_C(0x5db40573078a3ee2) },
        { CALLS_BASE, CALLS_BATCH_V1, 384, UINT64_C(0x6392eb7018da1d52) },
        { CALLS_V3, CALLS_BATCH_V1, 384, UINT64_C(0x89dff3ad0931084a) },
        { CALLS_V4, CALLS_BATCH_V1, 384, UINT64_C(0x38e75f6fe150dd3b) },
        { CALLS_AARCH64, CALLS_BATCH_V1, 384, UINT64_C(0xcebaf044e414ecbc) },
    };
    bool ok = true;
    for (uint32_t m = 0; m < BUSTER_CALLS_COUNT(frozen); m += 1)
    {
        uint64_t hash = UINT64_C(0xcbf29ce484222325);
        for (uint32_t i = 0; i < frozen[m].count; i += 1)
        {
            if (i % BUSTER_CALLS_UNIT == 0)
            {
                hash = gen_replay_digest(hash, calls_prelude);
            }
            CallsTape tape;
            char token[BUSTER_CALLS_TOKEN];
            calls_seed_mode(&tape, frozen[m].config, frozen[m].mode, i + 1, 0);
            const bool fits = calls_draw(c, frozen[m].config, &tape, i % BUSTER_CALLS_UNIT);
            calls_token(frozen[m].config, &tape, token);
            hash = gen_replay_digest(hash, token);
            hash = gen_replay_digest(hash, fits ? c->caller.text : "");
            hash = gen_replay_digest(hash, fits ? c->callee.text : "");
            hash = gen_replay_digest(hash, fits ? c->around.text : "");
        }
        if (hash != frozen[m].digest)
        {
            const char* const name = frozen[m].mode == CALLS_ABI_V1 ? "/abi-v1" :
                                     frozen[m].mode == CALLS_SCOPE_V1 ? "/scope-v1" :
                                     frozen[m].mode == CALLS_PP_V1 ? "/pp-v1" :
                                     frozen[m].mode == CALLS_BATCH_V1 ? "/batch-v1" : "";
            fprintf(stderr, "wf_calls: frozen %s%s tokens or signatures changed\n", calls_config_names[frozen[m].config], name);
            ok = false;
        }
    }
    return ok;
}

// Inspect the signature that calls_draw actually made, including the result/argument distinction.
static bool calls_check_abi(const Calls* c, uint32_t number)
{
    const GenAbiCase row = gen_abi_case(number);
    const uint32_t slot = row.place == 0 ? 1 : 0;
    const CallsParam* const p = &c->params[slot];
    const CallsNode* const n = &c->nodes[p->node];
    return c->count == slot && c->named == slot && (c->params[0].node == 0) == (slot == 1) &&
           p->node != 0 && n->kind == CALLS_LEAF && p->give == row.form && strcmp(calls_leaves[n->leaf].name, gen_abi_types[row.type].spelling) == 0;
}

// A token must give its tape back, and a tape its case, whatever its choices were.
static bool calls_check_mode(Calls* a, Calls* b, CallsMode mode, uint32_t count)
{
    bool ok = true;
    const uint32_t configs = mode == CALLS_NUM_V1 ? CALLS_AARCH64 : CALLS_CONFIGS;
    for (uint32_t i = 0; ok && i < count; i += 1)
    {
        CallsTape tape;
        CallsTape again;
        CallsConfig config = CALLS_BASE;
        char token[BUSTER_CALLS_TOKEN];
        const CallsConfig want = (CallsConfig)(i % configs);
        const uint32_t number = mode == CALLS_RANDOM ? i : 1 + i / configs;
        calls_seed_mode(&tape, want, mode, number, mode == CALLS_RANDOM ? 0 : 5715);
        const bool fits = calls_draw(a, want, &tape, 0);
        if (mode == CALLS_SCOPE_V1)
        {
            const bool argument = number <= GEN_SCOPE_CASES / 2;
            ok = fits && tape.grammar == CALLS_SCOPE_V1 && a->count == (argument ? 1 : 0) && strstr(argument ? a->caller.text : a->callee.text, a->scope.text) != NULL;
        }
        else if (mode == CALLS_PP_V1)
        {
            const bool argument = number <= GEN_PP_CASES / 2;
            ok = fits && tape.grammar == CALLS_PP_V1 && a->count == (argument ? 1 : 0) && strstr(argument ? a->caller.text : a->callee.text, a->pp.text) != NULL;
        }
        else if (mode == CALLS_BATCH_V1)
        {
            const bool argument = number <= GEN_BATCH_CASES / 2;
            ok = fits && tape.grammar == CALLS_BATCH_V1 && a->count == (argument ? 1 : 0) && strstr(argument ? a->caller.text : a->callee.text, a->batch.text) != NULL;
        }
        else if (mode == CALLS_NUM_V1)
        {
            const bool argument = number <= GEN_NUM_CASES / 2;
            ok = fits && tape.grammar == CALLS_NUM_V1 && a->count == (argument ? 1 : 0) && strstr(argument ? a->caller.text : a->callee.text, a->num.text) != NULL;
        }
        else if (mode == CALLS_LIMIT_V1)
        {
            const bool argument = number <= GEN_LIMIT_CASES / 2;
            ok = fits && tape.grammar == CALLS_LIMIT_V1 && a->limit != NULL && a->count == (argument ? 1 : 0) &&
                 strstr(argument ? a->caller.text : a->callee.text, a->limit->body) != NULL &&
                 strstr(a->limit->prologue, "lim_run(void)") != NULL;
        }
        else if (mode == CALLS_ABI_V1)
        {
            ok = fits && calls_check_abi(a, number);
        }
        if (ok && fits)
        {
            calls_token(want, &tape, token);
            ok = calls_parse_token(token, &config, &again) && config == want && again.grammar == tape.grammar && calls_draw(b, config, &again, 0) &&
                 strcmp(a->caller.text, b->caller.text) == 0 && strcmp(a->callee.text, b->callee.text) == 0 &&
                 strcmp(a->around.text, b->around.text) == 0 && calls_order(&tape, &again) == 0 &&
                 (mode != CALLS_LIMIT_V1 || (b->limit != NULL && strcmp(a->limit->prologue, b->limit->prologue) == 0));
        }
    }
    return ok;
}

static bool calls_check_tokens(void)
{
    Calls* const a = calls_new();
    Calls* const b = calls_new();
    bool ok = a != NULL && b != NULL && calls_check_frozen(a);
    ok = ok && calls_check_mode(a, b, CALLS_RANDOM, 4000);
    ok = ok && calls_check_mode(a, b, CALLS_ABI_V1, CALLS_CONFIGS * GEN_ABI_CASES);
    ok = ok && calls_check_mode(a, b, CALLS_SCOPE_V1, CALLS_CONFIGS * GEN_SCOPE_CASES);
    ok = ok && calls_check_mode(a, b, CALLS_PP_V1, CALLS_CONFIGS * GEN_PP_CASES);
    ok = ok && calls_check_mode(a, b, CALLS_BATCH_V1, CALLS_CONFIGS * GEN_BATCH_CASES);
    ok = ok && calls_check_mode(a, b, CALLS_NUM_V1, CALLS_AARCH64 * GEN_NUM_CASES);
    ok = ok && calls_check_mode(a, b, CALLS_LIMIT_V1, CALLS_CONFIGS * GEN_LIMIT_CASES);
    CallsConfig config = CALLS_BASE;
    CallsTape rejected;
    ok = ok && !calls_parse_token("base:scope-v1:!", &config, &rejected) && !calls_parse_token("base:scope-v1x:0", &config, &rejected) &&
         !calls_parse_token("base:pp-v1:!", &config, &rejected) && !calls_parse_token("base:pp-v1x:0", &config, &rejected) &&
         !calls_parse_token("base:batch-v1:!", &config, &rejected) && !calls_parse_token("base:batch-v1x:0", &config, &rejected) &&
         !calls_parse_token("base:num-v1:!", &config, &rejected) && !calls_parse_token("base:num-v1x:0", &config, &rejected) &&
         !calls_parse_token("aarch64:num-v1:0", &config, &rejected) && !calls_parse_token("aarch64:num-v1:d", &config, &rejected) &&
         !calls_parse_token("base:limit-v1:!", &config, &rejected) && !calls_parse_token("base:limit-v1x:0", &config, &rejected);
    printf("  tokens replay their cases: %s\n", ok ? "PASS" : "FAIL");
    calls_delete(a);
    calls_delete(b);
    return ok;
}

// The signature whose two references agree by accident, and the same without the bit-field, without the `__float128`, and as a structure.
static bool calls_check_coincidence(void)
{
    static const struct
    {
        const char* types;
        bool coincide;
    } rows[] = {
        { "v4:0100157300k000m0705", true },
        { "v4:0100157300k000m0005", false },
        { "v4:0100157300k000k0705", false },
        { "v4:0100107300k000m0705", false },
    };
    Calls* const c = calls_new();
    bool ok = c != NULL;
    for (uint32_t i = 0; c != NULL && i < BUSTER_CALLS_COUNT(rows); i += 1)
    {
        CallsConfig config = CALLS_BASE;
        CallsTape tape;
        const bool drawn = calls_parse_token(rows[i].types, &config, &tape) && calls_draw(c, config, &tape, 0);
        if (!drawn || calls_references_coincide(c) != rows[i].coincide)
        {
            fprintf(stderr, "wf_calls: %s: the references %s coincide: %s\n", rows[i].types, rows[i].coincide ? "don't" : "do", drawn ? c->types.text : "no case");
            ok = false;
        }
    }
    printf("  references that agree by accident: %s\n", ok ? "PASS" : "FAIL");
    calls_delete(c);
    return ok;
}

// Each fault's check is a process of its own, with a directory and one job, as most have only a unit or two.
// Executes the backtick-quoted command from GROUP_REASON against SELF and verifies it reproduces WANT.
static bool calls_replay_group_cmd(const CallsCfg* cfg, const char* group_reason, const char* modes_file, const char* out_log, const char* err_log, const char* want)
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
        for (char* tok = strtok_r(copy, " ", &save); tok != NULL && n + 8 < BUSTER_CALLS_COUNT(argv); tok = strtok_r(NULL, " ", &save))
        {
            argv[n++] = tok;
        }
        if (modes_file != NULL)
        {
            argv[n++] = "--modes";
            argv[n++] = (char*)modes_file;
            argv[n++] = "--profile";
            argv[n++] = "vector/base/plain";
        }
        argv[n++] = "--clang";
        argv[n++] = (char*)cfg->clang;
        argv[n++] = "--gcc";
        argv[n++] = (char*)cfg->gcc;
        argv[n++] = "--jobs";
        argv[n++] = "1";
        argv[n] = NULL;
        const int st = calls_exec(argv, out_log, err_log);
        char* const text = calls_read(out_log);
        ok = st == 1 && text != NULL && strstr(text, want) != NULL;
        free(text);
    }
    return ok;
}

// Group-only batch isolation: default vs seeded/profile reproducers, fallback, depfile-vs-object separation, and dual-refusal preservation.
static bool calls_check_batch_groups(CallsCfg cfg)
{
    bool ok = true;
    CallsCase* const cases = calloc(25, sizeof(CallsCase));
    char out_log[PATH_MAX];
    char err_log[PATH_MAX];
    char events[PATH_MAX];
    char modes_path[PATH_MAX];
    snprintf(out_log, sizeof(out_log), "%s/group.out", cfg.dir);
    snprintf(err_log, sizeof(err_log), "%s/group.err", cfg.dir);
    ok = cases != NULL;
    // 1. Default seed (no --seed printed) + real subprocess replay of reported invocation.
    if (ok)
    {
        char pure_modes[PATH_MAX];
        CallsCfg pure = cfg;
        pure.jobs = 1;
        pure.cc = pure.self;
        pure.cc_args[0] = "fault";
        pure.cc_args[1] = "batch-group-obj";
        pure.cc_args[2] = pure.clang;
        pure.cc_arg_count = 3;
        pure.opt = NULL;
        pure.config = CALLS_BASE;
        pure.mode = CALLS_BATCH_V1;
        pure.first = 1;
        pure.last = 25;
        pure.known = NULL;
        pure.quiet = true;
        pure.shrink = 1;
        ok = (size_t)snprintf(pure.dir, sizeof(pure.dir), "%s/group_pure", cfg.dir) < sizeof(pure.dir) && mkdir(pure.dir, 0755) == 0 &&
             (size_t)snprintf(pure_modes, sizeof(pure_modes), "%s/modes.tsv", pure.dir) < sizeof(pure_modes);
        if (ok)
        {
            FILE* const mf = fopen(pure_modes, "w");
            ok = mf != NULL;
            if (mf != NULL)
            {
                fprintf(mf, "vector/base/plain\tO0\t%s\tfault\tbatch-group-obj\t%s\n", cfg.self, cfg.clang);
                fprintf(mf, "vector/base/plain\tO1\t%s\tfault\tsound\t%s\n", cfg.self, cfg.clang);
                fprintf(mf, "vector/base/plain\tO2\t%s\tfault\tsound\t%s\n", cfg.self, cfg.clang);
                fprintf(mf, "vector/base/plain\tO3\t%s\tfault\tsound\t%s\n", cfg.self, cfg.clang);
                ok = fclose(mf) == 0;
            }
        }
        const bool passed = ok && calls_run(&pure, cases);
        ok = ok && !passed && calls_right(&cases[0].verdict) && cases[0].verdict.group_wrong != 0 &&
             cases[0].small.group_wrong == cases[0].verdict.group_wrong &&
             strstr(cases[0].verdict.group_reason, "`--config base --mode batch-v1 --cases 1..25`") != NULL &&
             strstr(cases[0].verdict.group_reason, "--seed") == NULL &&
             strstr(cases[0].verdict.group_reason, "batch object differs from alone") != NULL &&
             calls_replay_group_cmd(&cfg, cases[0].verdict.group_reason, pure_modes, out_log, err_log, "batch object differs from alone");
        for (uint32_t i = 1; ok && i < 25; i += 1)
        {
            ok = calls_right(&cases[i].verdict) && cases[i].verdict.group_reason[0] == '\0';
        }
        printf("  batch-group-obj (default seed + replay): %s\n", ok ? "PASS" : "FAIL");
    }
    // 2. Seeded + --modes/--profile alongside unrelated singleton optimizer fallback + real subprocess replay without extra flags.
    if (ok)
    {
        CallsCfg mix = cfg;
        mix.jobs = 1;
        mix.cc = NULL;
        mix.opt = NULL;
        mix.config = CALLS_BASE;
        mix.mode = CALLS_BATCH_V1;
        mix.first = 1;
        mix.last = 25;
        mix.known = NULL;
        mix.quiet = true;
        mix.shrink = 2;
        mix.search.seed = 5715;
        ok = (size_t)snprintf(mix.dir, sizeof(mix.dir), "%s/group_mix", cfg.dir) < sizeof(mix.dir) && mkdir(mix.dir, 0755) == 0 &&
             (size_t)snprintf(modes_path, sizeof(modes_path), "%s/modes.tsv", mix.dir) < sizeof(modes_path);
        if (ok)
        {
            FILE* const mf = fopen(modes_path, "w");
            ok = mf != NULL;
            if (mf != NULL)
            {
                fprintf(mf, "vector/base/plain\tO0\t%s\tfault\tsound\t%s\n", mix.self, mix.clang);
                fprintf(mf, "vector/base/plain\tO1\t%s\tfault\tbatch-group-mix\t%s\n", mix.self, mix.clang);
                fprintf(mf, "vector/base/plain\tO2\t%s\tfault\tbatch-group-mix\t%s\n", mix.self, mix.clang);
                fprintf(mf, "vector/base/plain\tO3\t%s\tfault\tbatch-group-mix\t%s\n", mix.self, mix.clang);
                ok = fclose(mf) == 0;
            }
        }
        mix.search.modes = modes_path;
        mix.search.profile = "vector/base/plain";
        memset(cases, 0, 25 * sizeof(CallsCase));
        const bool opened = ok && wf_search_open(&mix.search, 5);
        const bool passed = opened && calls_run(&mix, cases);
        if (opened)
        {
            (void)wf_search_close(&mix.search);
        }
        ok = opened && !passed && calls_right(&cases[0].verdict) && cases[0].verdict.group_wrong != 0 &&
             strstr(cases[0].verdict.group_reason, "--config base --mode batch-v1 --cases 1..25 --seed 5715 --modes ") != NULL &&
             strstr(cases[0].verdict.group_reason, "--profile vector/base/plain") != NULL &&
             strstr(cases[0].verdict.group_reason, "batch object differs from alone") != NULL &&
             cases[24].verdict.group_reason[0] == '\0' && cases[24].verdict.left[0] == (1u << 3u) &&
             cases[24].small.left[0] == (1u << 3u) &&
             calls_replay_group_cmd(&cfg, cases[0].verdict.group_reason, NULL, out_log, err_log, "batch object differs from alone");
        for (uint32_t i = 1; ok && i < 24; i += 1)
        {
            ok = calls_right(&cases[i].verdict) && cases[i].verdict.group_reason[0] == '\0';
        }
        printf("  batch-group-mix (seed + modes/profile replay + fallback): %s\n", ok ? "PASS" : "FAIL");
    }
    // 3. Cases 19 and 43 (-MD bucket): group object mismatch survives singleton depfile-only mismatch on case 43 + events.
    if (ok)
    {
        CallsCfg dep = cfg;
        snprintf(events, sizeof(events), "%s/group_dep.tsv", cfg.dir);
        dep.jobs = 1;
        dep.cc = dep.self;
        dep.cc_args[0] = "fault";
        dep.cc_args[1] = "batch-group-dep";
        dep.cc_args[2] = dep.clang;
        dep.cc_arg_count = 3;
        dep.opt = NULL;
        dep.config = CALLS_BASE;
        dep.mode = CALLS_BATCH_V1;
        dep.first = 19;
        dep.last = 43;
        dep.known = NULL;
        dep.quiet = true;
        dep.shrink = 0;
        dep.search.events = events;
        ok = (size_t)snprintf(dep.dir, sizeof(dep.dir), "%s/group_dep", cfg.dir) < sizeof(dep.dir) && mkdir(dep.dir, 0755) == 0;
        memset(cases, 0, 25 * sizeof(CallsCase));
        const bool opened = ok && wf_search_open(&dep.search, 0);
        const bool passed = opened && calls_run(&dep, cases);
        const bool closed = opened && wf_search_close(&dep.search);
        char* const etext = closed ? calls_read(events) : NULL;
        ok = closed && !passed && calls_right(&cases[0].verdict) && cases[0].verdict.group_wrong != 0 &&
             strstr(cases[0].verdict.group_reason, "batch object differs from alone") != NULL &&
             cases[24].verdict.wrong != 0 && cases[24].verdict.batch_fail_kind[2] == GEN_BATCH_CHECK_TARGET_DEP &&
             strstr(cases[24].verdict.reason, "batch depfile differs") != NULL &&
             etext != NULL && strstr(etext, "\tbeside\tbatch-group\t") != NULL &&
             strstr(etext, "batch object differs from alone") != NULL &&
             strstr(etext, "batch depfile differs") != NULL &&
             strstr(etext, "\ntotal\t25\t25\n") != NULL;
        for (uint32_t i = 1; ok && i < 24; i += 1)
        {
            ok = calls_right(&cases[i].verdict) && cases[i].verdict.group_reason[0] == '\0';
        }
        free(etext);
        printf("  batch-group-dep (object vs depfile isolation + events): %s\n", ok ? "PASS" : "FAIL");
    }
    // 4. Cases 1 and 25: both refuse alone, differ in object bytes together; keep both refusals + separate group event.
    if (ok)
    {
        CallsCfg both = cfg;
        snprintf(events, sizeof(events), "%s/group_both_refuse.tsv", cfg.dir);
        both.jobs = 1;
        both.cc = both.self;
        both.cc_args[0] = "fault";
        both.cc_args[1] = "batch-group-both-refuse";
        both.cc_args[2] = both.clang;
        both.cc_arg_count = 3;
        both.opt = NULL;
        both.config = CALLS_BASE;
        both.mode = CALLS_BATCH_V1;
        both.first = 1;
        both.last = 25;
        both.known = NULL;
        both.quiet = true;
        both.shrink = 0;
        both.search.events = events;
        ok = (size_t)snprintf(both.dir, sizeof(both.dir), "%s/group_both", cfg.dir) < sizeof(both.dir) && mkdir(both.dir, 0755) == 0;
        memset(cases, 0, 25 * sizeof(CallsCase));
        const bool opened = ok && wf_search_open(&both.search, 0);
        const bool passed = opened && calls_run(&both, cases);
        const bool closed = opened && wf_search_close(&both.search);
        char* const etext = closed ? calls_read(events) : NULL;
        const char* const ref1 = etext != NULL ? strstr(etext, "\trefused\tO0-caller\t") : NULL;
        const char* const ref2 = ref1 != NULL ? strstr(ref1 + 1, "\trefused\tO0-caller\t") : NULL;
        uint32_t cc_callers = 0;
        for (uint32_t i = 0; i < 25; i += 1)
        {
            cc_callers += ((cases[i].verdict.ran >> (2 * BUSTER_CALLS_SIDES)) & 0xfu) != 0 ? 1 : 0;
        }
        ok = closed && !passed && cc_callers == 23 &&
             cases[0].verdict.refused[0] == (1u << 2u) && cases[0].verdict.batch_fail_kind[2] == GEN_BATCH_CHECK_ALONE_COMPILE &&
             cases[0].verdict.wrong == 0 && cases[0].verdict.group_wrong != 0 &&
             strstr(cases[0].verdict.group_reason, "batch object differs from alone") != NULL &&
             cases[24].verdict.refused[0] == (1u << 2u) && cases[24].verdict.batch_fail_kind[2] == GEN_BATCH_CHECK_ALONE_COMPILE &&
             cases[24].verdict.wrong == 0 && cases[24].verdict.group_reason[0] == '\0' &&
             ref1 != NULL && ref2 != NULL &&
             strstr(etext, "\tbeside\tbatch-group\t") != NULL &&
             strstr(etext, "batch object differs from alone") != NULL &&
             strstr(etext, "\ntotal\t25\t25\n") != NULL;
        for (uint32_t i = 1; ok && i < 24; i += 1)
        {
            ok = calls_right(&cases[i].verdict) && cases[i].verdict.group_reason[0] == '\0';
        }
        free(etext);
        printf("  batch-group-both-refuse (dual refusals + group + cc_callers=23): %s\n", ok ? "PASS" : "FAIL");
    }
    free(cases);
    return ok;
}

// Verifies limit-v1 executed pairing counts (separate from expected refusals), bad-diagnostic attribution,
// full 4-compiler 384-case cycle totals (5,120 pairings), and up-front aarch64+num-v1 CLI rejection.
static bool calls_check_limit_counts(CallsCfg cfg)
{
    bool ok = true;
    CallsCase* const cases = calloc(GEN_LIMIT_CASES, sizeof(CallsCase));
    char modes_path[PATH_MAX];
    char events_path[PATH_MAX];
    char out_log[PATH_MAX];
    char err_log[PATH_MAX];
    snprintf(out_log, sizeof(out_log), "%s/cli_reject.out", cfg.dir);
    snprintf(err_log, sizeof(err_log), "%s/cli_reject.err", cfg.dir);
    ok = cases != NULL;
    // 1. Single above-limit cases (caller active=65, callee active=257) with 3 sides: exactly 6 pairings execute.
    if (ok)
    {
        static const struct
        {
            uint32_t number;
            uint32_t active_half;
        } single_checks[2] = {
            { 65, 0 },
            { 257, 1 },
        };
        for (uint32_t k = 0; ok && k < 2; k += 1)
        {
            CallsCfg c = cfg;
            c.jobs = 1;
            c.cc = c.self;
            c.cc_args[0] = "fault";
            c.cc_args[1] = "limit-sound";
            c.cc_args[2] = c.clang;
            c.cc_arg_count = 3;
            c.opt = NULL;
            c.config = CALLS_BASE;
            c.mode = CALLS_LIMIT_V1;
            c.first = single_checks[k].number;
            c.last = single_checks[k].number;
            c.known = NULL;
            c.quiet = true;
            c.shrink = 0;
            ok = (size_t)snprintf(c.dir, sizeof(c.dir), "%s/lim_one_%u", cfg.dir, k) < sizeof(c.dir) && mkdir(c.dir, 0755) == 0;
            memset(cases, 0, sizeof(CallsCase));
            const bool passed = ok && calls_run(&c, cases);
            const CallsVerdict* const v = &cases[0].verdict;
            const uint32_t cc_caller = ((v->ran >> (2 * BUSTER_CALLS_SIDES)) & 0xf) != 0 ? 1 : 0;
            const uint32_t cc_callee = ((v->ran >> 2) & 0x1111) != 0 ? 1 : 0;
            ok = ok && passed && (uint32_t)__builtin_popcount(v->ran) == 6 && v->wrong == 0 &&
                 v->expected_refused[single_checks[k].active_half] == ((uint32_t)1 << 2) &&
                 v->expected_refused[1 - single_checks[k].active_half] == 0 &&
                 cc_caller == (single_checks[k].active_half == 0 ? 0 : 1) &&
                 cc_callee == (single_checks[k].active_half == 1 ? 0 : 1);
        }
        printf("  limit-v1 single above-limit pairing counts (6/9 executed): %s\n", ok ? "PASS" : "FAIL");
    }
    // 2. Single above-limit bad diagnostic: still only 6 pairings run, while wrong and events preserve attribution.
    if (ok)
    {
        CallsCfg c = cfg;
        snprintf(events_path, sizeof(events_path), "%s/lim_diag_events.tsv", cfg.dir);
        c.jobs = 1;
        c.cc = c.self;
        c.cc_args[0] = "fault";
        c.cc_args[1] = "limit-obo-diag";
        c.cc_args[2] = c.clang;
        c.cc_arg_count = 3;
        c.opt = NULL;
        c.config = CALLS_BASE;
        c.mode = CALLS_LIMIT_V1;
        c.first = 76;
        c.last = 76;
        c.known = NULL;
        c.quiet = true;
        c.shrink = 0;
        c.search.events = events_path;
        ok = (size_t)snprintf(c.dir, sizeof(c.dir), "%s/lim_bad_diag", cfg.dir) < sizeof(c.dir) && mkdir(c.dir, 0755) == 0;
        memset(cases, 0, sizeof(CallsCase));
        const bool opened = ok && wf_search_open(&c.search, 0);
        const bool passed = opened && calls_run(&c, cases);
        const bool closed = opened && wf_search_close(&c.search);
        char* const etext = closed ? calls_read(events_path) : NULL;
        const CallsVerdict* const v = &cases[0].verdict;
        ok = closed && !passed && (uint32_t)__builtin_popcount(v->ran) == 6 &&
             v->wrong == (BUSTER_CALLS_CALLS(2) | BUSTER_CALLS_PAIR(2, 2)) &&
             v->expected_refused[0] == ((uint32_t)1 << 2) && v->expected_refused[1] == 0 &&
             ((v->ran >> (2 * BUSTER_CALLS_SIDES)) & 0xf) == 0 &&
             strstr(v->reason, "missing 'preprocessor #if nesting depth exceeded'") != NULL &&
             etext != NULL &&
             strstr(etext, "\twrong\tO0>clang\t") != NULL &&
             strstr(etext, "\twrong\tO0>gcc\t") != NULL &&
             strstr(etext, "\twrong\tO0>O0\t") != NULL &&
             strstr(etext, "missing 'preprocessor #if nesting depth exceeded'") != NULL &&
             strstr(etext, "\ntotal\t1\t1\n") != NULL;
        free(etext);
        printf("  limit-v1 bad-diagnostic attribution without inflating ran: %s\n", ok ? "PASS" : "FAIL");
    }
    // 3. Live 4-compiler limit-sound across all 32 limits x 3 positions (1..96) + callee halves +
    //    exact 384-case full-cycle calls_report assertion (5,120 pairings, 320/320 buster, threshold 160 vs 159).
    if (ok)
    {
        CallsCfg c = cfg;
        c.cc = NULL;
        c.opt = NULL;
        c.config = CALLS_BASE;
        c.mode = CALLS_LIMIT_V1;
        c.first = 1;
        c.last = GEN_LIMIT_COUNT * GEN_LIMIT_POSITIONS;
        c.known = NULL;
        c.quiet = true;
        c.shrink = 0;
        ok = (size_t)snprintf(c.dir, sizeof(c.dir), "%s/lim_full", cfg.dir) < sizeof(c.dir) && mkdir(c.dir, 0755) == 0 &&
             (size_t)snprintf(modes_path, sizeof(modes_path), "%s/modes.tsv", c.dir) < sizeof(modes_path);
        if (ok)
        {
            FILE* const mf = fopen(modes_path, "w");
            ok = mf != NULL;
            if (mf != NULL)
            {
                fprintf(mf, "vector/base/plain\tO0\t%s\tfault\tlimit-sound\t%s\n", c.self, c.clang);
                fprintf(mf, "vector/base/plain\tO1\t%s\tfault\tlimit-sound\t%s\n", c.self, c.clang);
                fprintf(mf, "vector/base/plain\tO2\t%s\tfault\tlimit-sound\t%s\n", c.self, c.clang);
                fprintf(mf, "vector/base/plain\tO3\t%s\tfault\tlimit-sound\t%s\n", c.self, c.clang);
                ok = fclose(mf) == 0;
            }
        }
        c.search.modes = modes_path;
        c.search.profile = "vector/base/plain";
        memset(cases, 0, GEN_LIMIT_CASES * sizeof(CallsCase));
        const bool opened = ok && wf_search_open(&c.search, 5);
        const bool passed = opened && calls_run(&c, cases);
        CallsCase sample_below = cases[0];
        CallsCase sample_at = cases[GEN_LIMIT_COUNT];
        CallsCase sample_above_caller = cases[2 * GEN_LIMIT_COUNT];
        CallsCase sample_above_callee = { 0 };
        uint32_t pairings = 0;
        uint32_t by_caller[BUSTER_CALLS_SIDES] = { 0 };
        uint32_t by_callee[BUSTER_CALLS_SIDES] = { 0 };
        uint32_t exp_caller[BUSTER_CALLS_SIDES] = { 0 };
        uint32_t exp_callee[BUSTER_CALLS_SIDES] = { 0 };
        ok = opened && passed;
        for (uint32_t i = 0; ok && i < GEN_LIMIT_COUNT * GEN_LIMIT_POSITIONS; i += 1)
        {
            const CallsVerdict* const v = &cases[i].verdict;
            const uint32_t pos = i / GEN_LIMIT_COUNT;
            const uint32_t want_ran = pos == 2 ? 8 : 16;
            const uint32_t want_exp = pos == 2 ? (((uint32_t)1 << 2) | ((uint32_t)1 << 3)) : 0;
            ok = calls_right(v) && (uint32_t)__builtin_popcount(v->ran) == want_ran &&
                 v->expected_refused[0] == want_exp && v->expected_refused[1] == 0;
            pairings += (uint32_t)__builtin_popcount(v->ran);
            for (uint32_t side = 0; side < BUSTER_CALLS_SIDES; side += 1)
            {
                by_caller[side] += ((v->ran >> (side * BUSTER_CALLS_SIDES)) & 0xf) != 0 ? 1 : 0;
                by_callee[side] += ((v->ran >> side) & 0x1111) != 0 ? 1 : 0;
                exp_caller[side] += ((v->expected_refused[0] >> side) & 1) != 0 ? 1 : 0;
                exp_callee[side] += ((v->expected_refused[1] >> side) & 1) != 0 ? 1 : 0;
            }
        }
        ok = ok && pairings == 1280 &&
             by_caller[0] == 96 && by_callee[0] == 96 && by_caller[1] == 96 && by_callee[1] == 96 &&
             by_caller[2] == 64 && by_callee[2] == 96 && by_caller[3] == 64 && by_callee[3] == 96 &&
             exp_caller[2] == 32 && exp_callee[2] == 0 && exp_caller[3] == 32 && exp_callee[3] == 0;
        static const struct
        {
            uint32_t number;
            uint32_t want_ran;
            uint32_t want_exp;
        } callee_checks[] = {
            { 224, 16, 0 },
            { 256, 16, 0 },
            { 257, 8, ((uint32_t)1 << 2) | ((uint32_t)1 << 3) },
            { 353, 8, ((uint32_t)1 << 2) | ((uint32_t)1 << 3) },
        };
        for (uint32_t k = 0; ok && k < BUSTER_CALLS_COUNT(callee_checks); k += 1)
        {
            CallsCfg cc_one = c;
            cc_one.jobs = 1;
            cc_one.first = callee_checks[k].number;
            cc_one.last = callee_checks[k].number;
            CallsCase one = { 0 };
            ok = (size_t)snprintf(cc_one.dir, sizeof(cc_one.dir), "%s/lim_cal_%u", cfg.dir, k) < sizeof(cc_one.dir) && mkdir(cc_one.dir, 0755) == 0 &&
                 calls_run(&cc_one, &one) && calls_right(&one.verdict) &&
                 (uint32_t)__builtin_popcount(one.verdict.ran) == callee_checks[k].want_ran &&
                 one.verdict.expected_refused[0] == 0 &&
                 one.verdict.expected_refused[1] == callee_checks[k].want_exp;
            if (ok && callee_checks[k].number == 257)
            {
                sample_above_callee = one;
            }
        }
        if (ok)
        {
            for (uint32_t i = 0; i < GEN_LIMIT_CASES; i += 1)
            {
                uint8_t draws[GEN_LIMIT_DRAWS] = { 0 };
                (void)gen_limit_prefix(draws, i + 1);
                const uint32_t pos = draws[GEN_LIMIT_POS];
                const uint32_t active_half = draws[GEN_LIMIT_PLACE] == 0 ? 0 : 1;
                cases[i] = pos == 0 ? sample_below : pos == 1 ? sample_at : active_half == 0 ? sample_above_caller : sample_above_callee;
            }
            CallsRefusals empty_ref = { 0 };
            CallsList empty_list = { 0 };
            CallsCfg rep_cfg = c;
            rep_cfg.first = 1;
            rep_cfg.last = GEN_LIMIT_CASES;
            rep_cfg.refusals = &empty_ref;
            char rep_log[PATH_MAX];
            snprintf(rep_log, sizeof(rep_log), "%s/lim_full_report.log", cfg.dir);
            (void)fflush(NULL);
            const pid_t pid = fork();
            if (pid == 0)
            {
                const int fd = open(rep_log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                bool rep_ok = fd >= 0 && dup2(fd, STDOUT_FILENO) >= 0 && dup2(fd, STDERR_FILENO) >= 0;
                if (fd >= 0)
                {
                    (void)close(fd);
                }
                rep_ok = rep_ok && calls_report(&rep_cfg, cases, GEN_LIMIT_CASES, &empty_list);
                // Threshold check on runnable cases (320): 160 passes, 159 fails.
                uint32_t dropped = 0;
                for (uint32_t i = 0; rep_ok && i < GEN_LIMIT_CASES && dropped < 160; i += 1)
                {
                    if (cases[i].verdict.expected_refused[0] == 0 && ((cases[i].verdict.ran >> (2 * BUSTER_CALLS_SIDES)) & 0xf) != 0)
                    {
                        cases[i].verdict.ran &= ~((uint32_t)0xf << (2 * BUSTER_CALLS_SIDES));
                        dropped += 1;
                    }
                }
                rep_ok = rep_ok && calls_report(&rep_cfg, cases, GEN_LIMIT_CASES, &empty_list);
                bool dropped_one = false;
                for (uint32_t i = 0; rep_ok && !dropped_one && i < GEN_LIMIT_CASES; i += 1)
                {
                    if (cases[i].verdict.expected_refused[0] == 0 && ((cases[i].verdict.ran >> (2 * BUSTER_CALLS_SIDES)) & 0xf) != 0)
                    {
                        cases[i].verdict.ran &= ~((uint32_t)0xf << (2 * BUSTER_CALLS_SIDES));
                        dropped_one = true;
                    }
                }
                rep_ok = rep_ok && dropped_one && !calls_report(&rep_cfg, cases, GEN_LIMIT_CASES, &empty_list);
                (void)fflush(NULL);
                _exit(rep_ok ? 0 : 1);
            }
            int st = 0;
            ok = pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0;
            char* const rtext = ok ? calls_read(rep_log) : NULL;
            ok = rtext != NULL &&
                 strstr(rtext, "wf_calls base/limit-v1: 384 signatures, 5120 pairings run, 0 wrong; the cases that ran, as caller and callee: clang 384 384 gcc 384 384 cc 320 320 opt 320 320") != NULL &&
                 strstr(rtext, "took part in fewer than half") != NULL;
            free(rtext);
        }
        if (opened)
        {
            (void)wf_search_close(&c.search);
        }
        printf("  limit-v1 4-compiler 32-limit run + full 384-case cycle report (5,120 pairings, 320/320 buster): %s\n", ok ? "PASS" : "FAIL");
    }
    // 4. Reject aarch64 + num-v1 up front for both run and replay.
    if (ok)
    {
        char* const run_argv[] = { cfg.self, "run", "--config", "aarch64", "--mode", "num-v1", "--cases", "14..14", NULL };
        char* const rep_argv[] = { cfg.self, "replay", "aarch64:num-v1:d", NULL };
        const int st_run = calls_exec(run_argv, out_log, err_log);
        char* const run_err = calls_read(err_log);
        const int st_rep = calls_exec(rep_argv, out_log, err_log);
        char* const rep_err = calls_read(err_log);
        ok = st_run == 2 && run_err != NULL && strstr(run_err, "not supported for --config aarch64") != NULL &&
             st_rep == 2 && rep_err != NULL && strstr(rep_err, "not supported for --config aarch64") != NULL;
        free(run_err);
        free(rep_err);
        printf("  num-v1 rejects aarch64 on run and replay: %s\n", ok ? "PASS" : "FAIL");
    }
    free(cases);
    return ok;
}

static bool calls_self_test(const CallsCfg* cfg)
{
    bool ok = calls_check_tokens();
    ok = calls_check_rows() && ok;
    ok = calls_check_coincidence() && ok;
    (void)fflush(NULL);
    for (uint32_t i = 0u; i < BUSTER_CALLS_COUNT(calls_faults); i += 1u)
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            CallsCfg own = *cfg;
            own.jobs = 1u;
            bool passed = (size_t)snprintf(own.dir, sizeof(own.dir), "%s/fault%u", cfg->dir, i) < sizeof(own.dir) && mkdir(own.dir, 0755) == 0;
            passed = passed && calls_check_fault(own, i);
            (void)fflush(NULL);
            _exit(passed ? 0 : 1);
        }
        ok = pid > 0 && ok;
    }
    int status = 0;
    while (wait(&status) > 0)
    {
        ok = WIFEXITED(status) && WEXITSTATUS(status) == 0 && ok;
    }
    ok = calls_check_batch_groups(*cfg) && ok;
    ok = calls_check_limit_counts(*cfg) && ok;
    printf("wf_calls self-test: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// 10. Main
// ---------------------------------------------------------------------------

static bool calls_profile_matches(const char* profile, CallsConfig expected)
{
    const char* const slash1 = strchr(profile, '/');
    const char* const slash2 = slash1 != NULL ? strchr(slash1 + 1, '/') : NULL;
    CallsConfig target = CALLS_BASE;
    return slash1 != NULL && slash1 > profile
        && slash2 != NULL && slash2 > slash1 + 1
        && slash2[1] != '\0' && strchr(slash2 + 1, '/') == NULL
        && calls_parse_config(slash1 + 1, (size_t)(slash2 - (slash1 + 1)), &target)
        && target == expected;
}

static bool calls_option(CallsCfg* cfg, const char* name, const char* value)
{
    bool ok = true;
    if (strcmp(name, "--config") == 0)
    {
        ok = calls_parse_config(value, strlen(value), &cfg->config);
        cfg->has_config = ok;
    }
    else if (strcmp(name, "--mode") == 0)
    {
        const CallsMode next = strcmp(value, "abi-v1") == 0 ? CALLS_ABI_V1 :
                               strcmp(value, "scope-v1") == 0 ? CALLS_SCOPE_V1 :
                               strcmp(value, "pp-v1") == 0 ? CALLS_PP_V1 :
                               strcmp(value, "batch-v1") == 0 ? CALLS_BATCH_V1 :
                               strcmp(value, "num-v1") == 0 ? CALLS_NUM_V1 :
                               strcmp(value, "limit-v1") == 0 ? CALLS_LIMIT_V1 : CALLS_RANDOM;
        ok = cfg->mode == CALLS_RANDOM && next != CALLS_RANDOM;
        if (ok)
        {
            cfg->mode = next;
        }
    }
    else if (strcmp(name, "--cases") == 0)
    {
        int end = 0;
        ok = sscanf(value, "%u..%u%n", &cfg->first, &cfg->last, &end) == 2 && value[end] == '\0' && cfg->first <= cfg->last && cfg->last - cfg->first < 1000000u;
        cfg->has_cases = ok;
    }
    else if (strcmp(name, "--jobs") == 0)
    {
        char* end = NULL;
        const unsigned long jobs = strtoul(value, &end, 10);
        ok = *value >= '0' && *value <= '9' && *end == '\0' && jobs >= 1 && jobs <= BUSTER_CALLS_JOBS;
        if (ok)
        {
            cfg->jobs = (uint32_t)jobs;
            cfg->has_jobs = true;
        }
    }
    else if (strcmp(name, "--dir") == 0)
    {
        ok = (size_t)snprintf(cfg->dir, sizeof(cfg->dir), "%s", value) < sizeof(cfg->dir);
        cfg->keep_dir = true;
    }
    else if (strcmp(name, "--seed") == 0)
    {
        ok = wf_search_seed(&cfg->search, value);
    }
    else if (strcmp(name, "--modes") == 0 || strcmp(name, "--profile") == 0 || strcmp(name, "--events") == 0)
    {
        ok = wf_search_option(&cfg->search, name, value);
    }
    else
    {
        const char** const slot = strcmp(name, "--cc") == 0 ? &cfg->cc : strcmp(name, "--opt") == 0 ? &cfg->opt : strcmp(name, "--clang") == 0 ? &cfg->clang : strcmp(name, "--gcc") == 0 ? &cfg->gcc : strcmp(name, "--known") == 0 ? &cfg->known : NULL;
        ok = slot != NULL;
        if (ok)
        {
            *slot = value;
            cfg->has_cc = cfg->has_cc || strcmp(name, "--cc") == 0;
            cfg->has_opt = cfg->has_opt || strcmp(name, "--opt") == 0;
        }
    }
    return ok;
}

int main(int argc, char** argv)
{
    static CallsCfg cfg = {
        .clang = "clang",
        .shrink = UINT32_MAX,
    };
    int status = 2;
    const char* const command = argc > 1 ? argv[1] : "";
    if (strcmp(command, "fault") == 0)
    {
        status = calls_faulty_cc(argc, argv);
    }
    else
    {
        const bool replay = strcmp(command, "replay") == 0;
        const bool run = strcmp(command, "run") == 0;
        const bool self_test = strcmp(command, "self-test") == 0;
        bool ok = replay || run || self_test;
        CallsConfig token_config = CALLS_BASE;
        int at = 2;
        cpu_set_t cpus;
        cfg.jobs = sched_getaffinity(0, sizeof(cpus), &cpus) == 0 ? (uint32_t)CPU_COUNT(&cpus) : 1u;
        cfg.jobs = cfg.jobs < BUSTER_CALLS_JOBS ? cfg.jobs : BUSTER_CALLS_JOBS;
        if (replay)
        {
            CallsTape tape;
            ok = argc > 2 && calls_parse_token(argv[2], &token_config, &tape);
            cfg.config = token_config;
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
                ok = at + 1 < argc && calls_option(&cfg, argv[at], argv[at + 1]);
                at += 2;
            }
        }
        const bool has_modes = cfg.search.modes != NULL || cfg.search.profile != NULL;
        const bool has_events = cfg.search.events != NULL;
        const bool has_seed = cfg.search.seed != 0;
        const CallsConfig active_config = replay ? token_config : cfg.config;
        const bool aarch64 = active_config == CALLS_AARCH64;
        const bool aarch64_num = (run && cfg.config == CALLS_AARCH64 && cfg.mode == CALLS_NUM_V1) ||
                                 (replay && argc > 2 && strncmp(argv[2], "aarch64:num-v1:", sizeof("aarch64:num-v1:") - 1) == 0);
        const ssize_t length = readlink("/proc/self/exe", cfg.self, sizeof(cfg.self) - 1u);
        ok = ok && !aarch64_num && length > 0 && (!run || (cfg.has_config && cfg.has_cases));
        ok = ok && (cfg.mode == CALLS_RANDOM || (run && cfg.known == NULL));
        ok = ok && (!cfg.replay_shrink || replay);
        ok = ok && (!replay || !cfg.has_config || cfg.config == token_config);
        ok = ok && (cfg.search.modes == NULL) == (cfg.search.profile == NULL);
        ok = ok && (!self_test || (!has_modes && !has_events && !has_seed));
        ok = ok && (!has_modes || (!cfg.has_cc && !cfg.has_opt && calls_profile_matches(cfg.search.profile, active_config)));
        ok = ok && (!has_seed || (!replay && cfg.known == NULL));
        ok = ok && (!has_events || (cfg.known == NULL && (!cfg.has_jobs || cfg.jobs == 1)));
        ok = ok && (!(run && has_events) || cfg.shrink == 0 || cfg.first == cfg.last);
        if (ok && has_events && !cfg.has_jobs)
        {
            cfg.jobs = 1;
        }
        cfg.gcc = cfg.gcc != NULL ? cfg.gcc : aarch64 ? "aarch64-linux-gnu-gcc" : "gcc";
        if (cfg.search.modes == NULL)
        {
            cfg.cc = cfg.cc != NULL || aarch64 ? cfg.cc : "build/buster-cc";
            cfg.opt = cfg.opt != NULL || aarch64 ? cfg.opt : "build/buster-opt";
        }
        if (!ok)
        {
            if (aarch64_num)
            {
                fprintf(stderr, "wf_calls: num-v1 expects x86-64 x87 long double layout and is not supported for --config aarch64\n");
            }
            fprintf(stderr, "usage: wf_calls run --config base|v3|v4|aarch64 [--mode abi-v1|scope-v1|pp-v1|batch-v1|num-v1|limit-v1] --cases A..B | replay TOKEN | self-test\n"
                            "       [--cc BIN] [--opt BIN] [--clang BIN] [--gcc BIN] [--known FILE] [--no-shrink] [--jobs N] [--dir DIR]\n"
                            "       [--modes FILE --profile HOST/TARGET/RELOCATION] [--seed N] [--events FILE]\n");
        }
        else
        {
            const char* const tmp = getenv("TMPDIR");
            if (!cfg.keep_dir)
            {
                snprintf(cfg.dir, sizeof(cfg.dir), "%s/wf_calls.XXXXXX", tmp != NULL ? tmp : "/tmp");
            }
            ok = cfg.keep_dir ? mkdir(cfg.dir, 0755) == 0 || errno == EEXIST : mkdtemp(cfg.dir) != NULL;
            if (!ok)
            {
                fprintf(stderr, "wf_calls: can't make %s\n", cfg.dir);
            }
            else
            {
                if (wf_search_open(&cfg.search, 5))
                {
                    const bool passed = replay ? calls_replay(&cfg) : run ? calls_run(&cfg, NULL) : calls_self_test(&cfg);
                    const bool closed = wf_search_close(&cfg.search);
                    if (!closed)
                    {
                        fprintf(stderr, "wf_calls: can't write %s\n", cfg.search.events);
                    }
                    status = passed && closed ? 0 : 1;
                }
                if (!cfg.keep_dir)
                {
                    calls_remove_dir(cfg.dir, 4u);
                }
            }
        }
    }
    return status;
}
