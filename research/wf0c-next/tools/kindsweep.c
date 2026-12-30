// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Puts every token of a list in the place of and in front of each token of small programs, and takes each one out: what one build says of the program
// (exit code, message, object) has to be what another one says. That finds the quick readers that take a token of a kind which they don't ask for.
//
//     kindsweep NEW BASE SEEDS OUT [JOBS] [pairs | rest | slots] [batch] [pad] [O2]
//
// SEEDS has the programs, each behind a line `=== NAME`. Lines that start with `| ` stay as they are. A program that differs is written to
// OUT/diff.N.K.c, with what the two builds said in OUT/diff.N.txt, and those that NEW takes go to OUT/taken.N, each behind a zero byte: kindsweep.py
// asks clang about them.
// `pairs` replaces two separators that are near each other at once, and asks BASE only about what NEW takes.
// `rest` has the words of the kinds that the usual list leaves out.
// `slots` puts every string of up to N words in the place of a seed's `$`. Such a seed's first line is `=== NAME|N|WORDS`.
// `batch` compiles two files at once that include what is changed as a header: one with nothing else, and one with the lines that stay behind it.
// `pad` puts 3,000 declarations in front of the program, as some readers wait for a larger unit. `O2` compiles with -O2, for two buster-opt.
//     clang -O2 -o kindsweep research/wf0c-next/tools/kindsweep.c
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define TOKENS 4096
#define TEXT 65536
#define NEAR 24u // how far apart the two separators of a pair may be

extern char** environ;

static const char* const words[] = {
    "(", ")", "{", "}", "[", "]", ";", ",", ":", "?", ".", "->", "~", "=", "+=", "&=", "||", "&&", "|", "^", "&", "==", "<", ">", "<<", "+", "-", "*", "/", "%", "!", "--", "++", "...", "#",
    "zz", "1", "1.5", "\"s\"", "'c'", "int", "void", "const", "struct", "enum", "static", "sizeof", "return", "if", "else", "for", "do", "case", "default", "typedef", "__attribute__", "inline", "float",
};
#define WORDS (sizeof(words) / sizeof(words[0]))
// Those of every other kind that a file can spell, for `rest`.
static const char* const rest_words[] = {
    "-=", "*=", "/=", "%=", "|=", "^=", "<<=", ">>=", "!=", "<=", ">=", ">>", "5000000000", "1abc", "@", "\n#pragma pack(1)\n", "_Pragma(\"pack(1)\")",
    "__float128", "char", "short", "long", "unsigned", "signed", "union", "extern", "volatile", "restrict", "while", "break", "continue", "switch", "goto",
    "_Bool", "double", "auto", "register", "_Alignof", "_Generic", "_Static_assert", "__extension__", "__asm__", "__int128", "_Complex", "_Noreturn",
    "_Thread_local", "_Alignas", "__typeof__", "__builtin_va_start", "__builtin_va_arg", "__builtin_va_end", "__builtin_va_copy", "__builtin_offsetof",
    "__builtin_clzll", "__builtin_clz", "__builtin_ctz", "__builtin_ctzll", "__builtin_inff", "__builtin_inf", "__builtin_nanf", "__builtin_expect",
    "__builtin_bswap16", "__builtin_bswap32", "__builtin_bswap64", "__atomic_load_n", "__atomic_store_n", "__sync_synchronize", "__builtin_floor",
    "__builtin_ceil", "__atomic_exchange_n", "__atomic_compare_exchange_n", "__atomic_add_fetch", "__atomic_sub_fetch", "__atomic_fetch_add",
    "__atomic_fetch_sub", "__atomic_fetch_or", "__atomic_fetch_and", "__atomic_fetch_xor", "__real__", "__imag__", "__builtin_signbit",
    "__builtin_signbitf", "__builtin_signbitl",
};
#define REST_WORDS (sizeof(rest_words) / sizeof(rest_words[0]))
static const char* const separators[] = { "(", ")", "{", "}", "[", "]", ";", ",", ":" };
#define SEPARATORS (sizeof(separators) / sizeof(separators[0]))

typedef struct Token
{
    uint32_t at;
    uint32_t len;
    bool fixed; // of a line that stays
    bool separator;
} Token;

static Token tokens[TOKENS];
static uint32_t token_count;
static char dir[64];
static bool batch;
static bool rest;
static bool slots;
static bool pad;
static bool optimize;

static bool is_word(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static void read_tokens(const char* text, uint32_t n)
{
    token_count = 0u;
    bool fixed = n >= 2u && text[0] == '|' && text[1] == ' ';
    for (uint32_t i = fixed ? 2u : 0u; i < n && token_count < TOKENS;)
    {
        const char c = text[i];
        uint32_t len = 1u;
        if (c == '\n')
        {
            fixed = i + 2u < n && text[i + 1u] == '|' && text[i + 2u] == ' ';
            i += fixed ? 3u : 1u;
            continue;
        }
        if (c == ' ')
        {
            i += 1u;
            continue;
        }
        if (is_word(c))
        {
            while (i + len < n && (is_word(text[i + len]) || (c >= '0' && c <= '9' && text[i + len] == '.')))
            {
                len += 1u;
            }
        }
        else if (c == '"' || c == '\'')
        {
            while (i + len < n && text[i + len] != c)
            {
                len += text[i + len] == '\\' ? 2u : 1u;
            }
            len += 1u;
        }
        else if (strncmp(text + i, "...", 3u) == 0 || strncmp(text + i, "<<=", 3u) == 0 || strncmp(text + i, ">>=", 3u) == 0)
        {
            len = 3u;
        }
        else if (i + 1u < n && ((text[i + 1u] == '=' && strchr("=!<>+-*/%&|^", c) != NULL) || (text[i + 1u] == c && strchr("+-&|<>#", c) != NULL) || (c == '-' && text[i + 1u] == '>')))
        {
            len = 2u;
        }
        tokens[token_count] = (Token){ .at = i, .len = len, .fixed = fixed, .separator = len == 1u && strchr("(){}[];,:", c) != NULL };
        token_count += 1u;
        i += len;
    }
}

// The words behind a slot's second `|`, NUL-terminated in place.
static uint32_t split_words(char* text, const char** out, uint32_t cap)
{
    uint32_t n = 0u;
    for (char* w = strtok(text, " "); w != NULL && n < cap; w = strtok(NULL, " "))
    {
        out[n] = w;
        n += 1u;
    }
    return n;
}

static uint32_t append(char* out, uint32_t n, const char* text, uint32_t len)
{
    memcpy(out + n, text, len);
    return n + len;
}

// Which tokens to write: the lines that stay in front of the first other one, those others, and the lines that stay behind it.
enum
{
    PART_FRONT = 1,
    PART_CHANGED = 2,
    PART_BEHIND = 4,
};

// The program with token i changed: op 0 replaces it, 1 puts the word in front of it, 2 takes it out; and token j replaced, if there is one.
static uint32_t write_program(char* out, const char* text, uint32_t i, uint32_t op, const char* word, uint32_t j, const char* other, uint32_t parts)
{
    uint32_t n = 0u;
    uint32_t line = 0u;
    bool behind = false;
    for (uint32_t t = 0u; t < token_count; t += 1u)
    {
        for (; line < tokens[t].at; line += 1u)
        {
            if (text[line] == '\n')
            {
                out[n] = '\n';
                n += 1u;
            }
        }
        behind = behind || !tokens[t].fixed;
        if ((parts & (!tokens[t].fixed ? PART_CHANGED : behind ? PART_BEHIND : PART_FRONT)) == 0u)
        {
            continue;
        }
        const bool here = t == i || t == j;
        const char* const w = t == j ? other : word;
        const uint32_t how = t == j ? 0u : op;
        if (here && how != 2u)
        {
            n = append(out, n, w, (uint32_t)strlen(w));
            n = append(out, n, " ", 1u);
        }
        if (!here || how == 1u)
        {
            n = append(out, n, text + tokens[t].at, tokens[t].len);
            n = append(out, n, " ", 1u);
        }
    }
    out[n] = '\n';
    return n + 1u;
}

static void write_file(const char* path, const char* text, uint32_t n)
{
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0 || write(fd, text, n) != (ssize_t)n)
    {
        perror(path);
        exit(1);
    }
    close(fd);
}

static uint32_t read_file(const char* path, char* out, uint32_t cap)
{
    const int fd = open(path, O_RDONLY);
    const ssize_t n = fd >= 0 ? read(fd, out, cap) : 0;
    if (fd >= 0)
    {
        close(fd);
    }
    return n > 0 ? (uint32_t)n : 0u;
}

typedef struct Said
{
    int status;
    uint32_t message_n;
    uint32_t object_n;
    char message[8192];
    char object[262144];
} Said;

static Said said[2];

static void compile(const char* compiler, Said* s)
{
    unlink("t.o");
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 2, "err", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    char* const level = (char*)(optimize ? "-O2" : "-w");
    char* const alone[] = { (char*)compiler, level, (char*)"-c", (char*)"t.c", (char*)"-o", (char*)"t.o", NULL };
    char* const both[] = { (char*)compiler, level, (char*)"-c", (char*)"e.c", (char*)"t.c", NULL };
    pid_t pid = 0;
    if (posix_spawn(&pid, compiler, &actions, NULL, batch ? both : alone, environ) != 0)
    {
        perror(compiler);
        exit(1);
    }
    posix_spawn_file_actions_destroy(&actions);
    while (waitpid(pid, &s->status, 0) < 0 && errno == EINTR)
    {
    }
    s->message_n = read_file("err", s->message, sizeof(s->message) - 1u);
    s->message[s->message_n] = '\0';
    s->object_n = read_file("t.o", s->object, sizeof(s->object));
}

static uint32_t first_line(const char* text)
{
    return (uint32_t)strcspn(text, "\n");
}

int main(int argc, char** argv)
{
    if (argc < 5)
    {
        fprintf(stderr, "usage: kindsweep NEW BASE SEEDS OUT [JOBS] [pairs]\n");
        return 2;
    }
    char new_path[4096];
    char base_path[4096];
    char out_path[4096];
    mkdir(argv[4], 0755);
    if (realpath(argv[1], new_path) == NULL || realpath(argv[2], base_path) == NULL || realpath(argv[4], out_path) == NULL)
    {
        perror("realpath");
        return 1;
    }
    const uint32_t jobs = argc > 5 ? (uint32_t)atoi(argv[5]) : 4u;
    bool pairs = false;
    for (int i = 6; i < argc; i += 1)
    {
        pairs = pairs || strcmp(argv[i], "pairs") == 0;
        batch = batch || strcmp(argv[i], "batch") == 0;
        rest = rest || strcmp(argv[i], "rest") == 0;
        slots = slots || strcmp(argv[i], "slots") == 0;
        pad = pad || strcmp(argv[i], "pad") == 0;
        optimize = optimize || strcmp(argv[i], "O2") == 0;
    }
    static char seeds[1u << 20];
    const uint32_t seeds_n = read_file(argv[3], seeds, sizeof(seeds) - 1u);
    seeds[seeds_n] = '\0';
    for (uint32_t job = 0u; job < jobs; job += 1u)
    {
        if (fork() != 0)
        {
            continue;
        }
        snprintf(dir, sizeof(dir), "/dev/shm/kindsweep.%d", (int)getpid());
        mkdir(dir, 0755);
        if (chdir(dir) != 0)
        {
            exit(1);
        }
        char path[4200];
        snprintf(path, sizeof(path), "%s/diff.%u.txt", out_path, job);
        FILE* const report = fopen(path, "w");
        snprintf(path, sizeof(path), "%s/taken.%u", out_path, job);
        FILE* const taken = fopen(path, "w");
        if (pad)
        {
            FILE* const padding = fopen("pad.h", "w");
            for (uint32_t i = 0u; i < 3000u; i += 1u)
            {
                fprintf(padding, "extern int pad%u;\n", i);
            }
            fclose(padding);
            write_file("t.c", "#include \"pad.h\"\n#include \"s.h\"\n", 32u);
        }
        uint64_t edit = 0u;
        uint32_t runs = 0u;
        uint32_t differ = 0u;
        static char program[TEXT];
        for (char* seed = strstr(seeds, "=== "); seed != NULL;)
        {
            char* const name = seed + 4u;
            const uint32_t name_n = first_line(name);
            char* const text = name + name_n + 1u;
            char* const next = strstr(text, "=== ");
            const uint32_t text_n = next != NULL ? (uint32_t)(next - text) : (uint32_t)strlen(text);
            read_tokens(text, text_n);
            const char* slot_words[64];
            char header[1024];
            char string[1024];
            uint32_t slot_count = 0u;
            uint32_t slot_most = 0u;
            uint64_t slot_strings = 0u;
            snprintf(header, sizeof(header), "%.*s", (int)name_n, name);
            char* const bar = strchr(header, '|');
            if (slots && bar != NULL)
            {
                slot_most = (uint32_t)atoi(bar + 1);
                slot_count = split_words(strchr(bar + 1, '|') + 1, slot_words, 64u);
                uint64_t power = 1u;
                for (uint32_t k = 0u; k <= slot_most; k += 1u)
                {
                    slot_strings += power;
                    power *= slot_count;
                }
            }
            for (uint32_t i = 0u; i <= token_count; i += 1u)
            {
                // i == token_count is the program itself.
                if (slots && (i == token_count || text[tokens[i].at] != '$'))
                {
                    continue;
                }
                const uint32_t ops = i == token_count || slots ? 1u : pairs ? 1u : 3u;
                for (uint32_t op = 0u; op < ops; op += 1u)
                {
                    const uint32_t count = slots ? (uint32_t)slot_strings : i == token_count || op == 2u ? 1u : pairs ? (uint32_t)SEPARATORS : rest ? (uint32_t)REST_WORDS : (uint32_t)WORDS;
                    for (uint32_t w = 0u; w < count; w += 1u)
                    {
                        const uint32_t last = pairs && i < token_count ? (i + 1u + NEAR < token_count ? i + 1u + NEAR : token_count) : i + 2u;
                        for (uint32_t j = i + 1u; j < last; j += 1u)
                        {
                            const uint32_t others = pairs && i < token_count ? (uint32_t)SEPARATORS : 1u;
                            for (uint32_t o = 0u; o < others; o += 1u)
                            {
                                if (i < token_count && (tokens[i].fixed || (pairs && (!tokens[i].separator || !tokens[j].separator || tokens[j].fixed))))
                                {
                                    continue;
                                }
                                edit += 1u;
                                if (edit % jobs != job)
                                {
                                    continue;
                                }
                                if (slots)
                                {
                                    // The number W counts the strings by length, and each by its words as digits.
                                    uint64_t left = w;
                                    uint64_t power = 1u;
                                    uint32_t length = 0u;
                                    for (; left >= power; length += 1u)
                                    {
                                        left -= power;
                                        power *= slot_count;
                                    }
                                    uint32_t at = 0u;
                                    for (uint32_t k = 0u; k < length; k += 1u, left /= slot_count)
                                    {
                                        const char* const one = slot_words[left % slot_count];
                                        at = append(string, at, one, (uint32_t)strlen(one));
                                        string[at] = ' ';
                                        at += 1u;
                                    }
                                    string[at] = '\0';
                                }
                                const char* const word = slots ? string : pairs ? separators[w % SEPARATORS] : rest ? rest_words[w % REST_WORDS] : words[w];
                                const uint32_t second = pairs ? j : UINT32_MAX;
                                if (batch)
                                {
                                    write_file("p.h", program, write_program(program, text, i, op, word, second, separators[o], PART_FRONT));
                                    write_file("t.h", program, write_program(program, text, i, op, word, second, separators[o], PART_CHANGED));
                                    const uint32_t head = append(program, 0u, "#include \"p.h\"\n#include \"t.h\"\n", 30u);
                                    write_file("e.c", program, head);
                                    write_file("t.c", program, head + write_program(program + head, text, i, op, word, second, separators[o], PART_BEHIND));
                                }
                                const uint32_t n = write_program(program, text, i, op, word, second, separators[o], PART_FRONT | PART_CHANGED | PART_BEHIND);
                                if (!batch)
                                {
                                    write_file(pad ? "s.h" : "t.c", program, n);
                                }
                                compile(new_path, &said[0]);
                                runs += 1u;
                                const bool asked = !pairs || said[0].status == 0;
                                if (asked)
                                {
                                    compile(base_path, &said[1]);
                                }
                                const bool same = !asked || (said[0].status == said[1].status && said[0].message_n == said[1].message_n && memcmp(said[0].message, said[1].message, said[0].message_n) == 0 &&
                                                             said[0].object_n == said[1].object_n && memcmp(said[0].object, said[1].object, said[0].object_n) == 0);
                                if (!same)
                                {
                                    snprintf(path, sizeof(path), "%s/diff.%u.%u.c", out_path, job, differ);
                                    write_file(path, program, n);
                                    fprintf(report, "%.*s\t%s\ttoken %u op %u %s\t%d/%d\t%.*s\t%.*s\n", (int)name_n, name, path, i, op, word, said[0].status, said[1].status,
                                            (int)first_line(said[0].message), said[0].message, (int)first_line(said[1].message), said[1].message);
                                    differ += 1u;
                                }
                                if (said[0].status == 0)
                                {
                                    fprintf(taken, "%.*s\n", (int)name_n, name);
                                    fwrite(program, 1u, n, taken);
                                    fputc('\0', taken);
                                }
                            }
                        }
                    }
                }
            }
            seed = next;
        }
        fclose(report);
        fclose(taken);
        printf("job %u: %u programs, %u differ\n", job, runs, differ);
        exit(0);
    }
    while (wait(NULL) > 0)
    {
    }
    return 0;
}
