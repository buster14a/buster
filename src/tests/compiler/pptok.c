// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Preprocessing tokens in every place a macro can put them (#5895, part of #5715's step 3). A token's validity as a
// constant matters only where it survives macro expansion or stands in a #if; everywhere else it is text that is
// spelled, dropped or skipped. A test for one spelling in one place misses the rest of its class, so this crosses a
// table of spellings (pptok_tokens) with a table of places (pptok_places) and judges each cell, one unit alone.
//
//   wf_pptok --check BUSTER_WF_CC EXPECTED KNOWN [--jobs N]   judges the driver; runs no other compiler
//   wf_pptok --refresh CLANG GCC EXPECTED [--jobs N]          writes EXPECTED from both compilers
//   wf_pptok --self-test                                      planted differences and broken files must fail
//
// A cell's answer is a text: `refused` (exit 1, a message, no object), the value of the unit's `s` (a number, or a
// string in quotes), or what went wrong (`broken: ...`). EXPECTED holds one line per spelling and answer:
// `spelling TAB places TAB answer`. It has every cell once; where clang and gcc differ, the answer is `CLANG || GCC`,
// and either is right. KNOWN holds `issue TAB spelling TAB places TAB answer` for the cells the driver is known to get
// wrong, with its wrong answer. A wrong cell that KNOWN doesn't list fails, and so does a listed one that is right, so a
// fix removes its lines, or that is wrong in another way. A broken cell always fails.
//
// Layout: the tables; text and files (PptokText, pptok_escape); one unit (pptok_symbol, pptok_compile); all cells
// (pptok_run); the files (pptok_load); the judge (pptok_judge); the modes (pptok_check, pptok_refresh,
// pptok_self_test); main.
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_PPTOK_ANSWER_BYTES 256u
#define BUSTER_PPTOK_PATH_BYTES 4096u
#define BUSTER_PPTOK_MAX_JOBS 64u
#define BUSTER_PPTOK_TIMEOUT_SECONDS 20u
#define BUSTER_PPTOK_MAX_REPORTS 40u
#define BUSTER_PPTOK_OR " || "
#define BUSTER_PPTOK_COUNT(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

// The spellings. Each is one preprocessing token, or a few where the lexer could join or split them.
static const char* const pptok_tokens[] = {
    // Character constants: valid, out of range, malformed, empty, prefixed, cut by a splice.
    "'a'",
    "'\\''",
    "'\\\"'",
    "'\\377'",
    "'\\200'",
    "'ab'",
    "'abcde'",
    "'\\q'",
    "'\\8'",
    "''",
    "'''a'",
    "'\\x'",
    "'\\xfff'",
    "'\\xffffffffffffffffff'",
    "'\\400'",
    "'\\u12'",
    "'\\ud800'",
    "'\\u0041'",
    "'\\U00110000'",
    "'\xc3\xa9'",
    "L'a'",
    "L'\\n'",
    "L''",
    "L'ab'",
    "L'\\ud800'",
    "L'\\xfffffffff'",
    "u'a'",
    "u''",
    "u'ab'",
    "u'\\x'",
    "u'\xf0\x9f\x98\x80'",
    "U''",
    "U'ab'",
    "u8''",
    "u8'a'",
    "u8'\\n'",
    "'\\\n'",
    "'a\\\nb'",
    "'\\x\\\n4'",
    // Numbers: valid, malformed, too large, and pp-numbers that are no constant.
    "1",
    "0b101",
    "0x1p+3f",
    "5e-3",
    "1.0L",
    "08",
    "0x",
    "0b",
    "0b2",
    "0xg",
    "1e",
    "1e+",
    "0x1.0",
    "0x1p",
    "1.2.3",
    "1..2",
    ".5.5",
    "1__2",
    "12abc",
    "1ull2",
    "1uu",
    "1lul",
    "1.f.f",
    "1.0qq",
    "0x1e+1",
    "99999999999999999999999",
    "0xffffffffffffffffff",
    "1\\\n2",
    // Numbers that a sign, a dot or a word goes on (#5913), and the tokens that only look like it.
    "0xE+1",
    "0X1E-1",
    "0x1e+",
    "0x1e+x",
    "0x1e+0x2",
    "0x1e+1.5",
    "0x1e+.5",
    "0x1e+x.5",
    "0x1e+e+1",
    "0x1e+1+1",
    "0x1e++1",
    "0x1e--1",
    "0x1e+=1",
    "0x1e->x",
    "0x1e +1",
    "0x1e/**/+1",
    "0x1e\\\n+1",
    "0x1f+1",
    "0x1ep+1",
    "0x1p+1p+1",
    "0b1e+1",
    "1e+x",
    "1e-5x",
    "1e+5e+5",
    "1e+5.5",
    "1p+1",
    "1ue+1",
    "1.5e+x",
    ".5e-x",
    "1.5e++2",
    "a1e+1",
    "e+1",
    // String literals.
    "\"\"",
    "\"a\\\"b\"",
    "\"\\\\\"",
    "\"\\q\"",
    "\"\\x\"",
    "\"\\xfff\"",
    "\"\\400\"",
    "\"\\u12\"",
    "\"\\ud800\"",
    "\"\\u0041\"",
    "\"\\U00110000\"",
    "\"\xc3\xa9\"",
    "u\"\\x\"",
    "L\"\\x\"",
    "U\"\\ud800\"",
    "u8\"\\xfff\"",
    "L\"a\" u\"b\"",
    "\"a\\\nb\"",
    // Punctuators, identifiers and bytes that begin no token.
    "#",
    "##",
    "%:",
    "...",
    "+ +",
    "a . b",
    "$",
    "@",
    "`",
    "a@b",
    "\xc3\xa9",
    "\x01",
    "\x08",
    "\x0e",
    "\x1a",
    "\x1f",
    "\x7f",
    "a\x7fz",
    "'\x7f'",
    "\\b",
    "\\n@",
    "\\\"a\"",
    "\\u12",
    "\\u00e9",
    "\\ud800x",
    // Numbers and dots that touch what stands before them (#6198).
    "a.5fx",
    "a .5fx",
    "a.5",
    "a.5.5",
    "(.5fx)",
    "+0x1g",
    "+ 0x1g",
    "a+1.0qq",
    "...5",
    "a...5",
    "1...5",
    "1 ...5",
    "....5",
    ".....5",
    "......5",
    "...5.5",
    "..5",
    "a..5",
    "... 5",
    "...a",
    // Digraphs and the blanks beside them (#6198).
    "<:",
    "<:<:",
    "<: <:",
    "<%x",
    "<% x",
    "x%>",
    "x %>",
    "<::>",
    "<: :>",
    "a<:1:>",
    "a <: 1 :>",
    "<%%>",
    "<% %>",
    ":>:>",
    "%>%>",
    "%:%:",
    "%:x",
    "x%:",
    // Operators longer than any token (#6198).
    "<<=",
    ">>=",
    "<<==",
    ">>==",
    "<<<=",
    ">>>=",
    "<<<",
    "<<<<=",
    "<<<<==",
    ">>>>=",
    "<<<==",
    "<<=<<=",
    "<==",
    "===",
    "!==",
    "+++",
    "++=",
    "+==",
    "--->",
    "->>",
    "->>=",
    "->=",
    "&&=",
    "&&&",
    "||=",
    "^==",
    "*==",
    "/==",
    "%==",
    "<<",
    "<= =",
    "<< =",
    "+ +=",
    "/=",
    "- -",
    // Names with a `$` (#6198).
    "a$b",
    "a$",
    "$a",
    "$$",
    "$1",
    "a$1",
    "a $b",
    "L$a",
    "u8$",
    "1$",
    "x$_y$z",
};

typedef struct PptokPlace PptokPlace;
struct PptokPlace
{
    const char* name;
    const char* text; // `%` stands for the spelling
};

#define BUSTER_PPTOK_STR "#define T(x) #x\n#define X(x) T(x)\n"
#define BUSTER_PPTOK_DROP "#define D(x) 1\n#define I(x) x\n"

// The places. In the first group the token is never converted, so only its spelling can matter.
static const PptokPlace pptok_places[] = {
    { "str", BUSTER_PPTOK_STR "const char s[] = T(%);\n" },
    { "str-nested", BUSTER_PPTOK_STR "const char s[] = X(%);\n" },
    { "str-variadic", "#define T(...) #__VA_ARGS__\nconst char s[] = T(%, z);\n" },
    { "str-body", BUSTER_PPTOK_STR "#define B %\nconst char s[] = X(B);\n" },
    { "str-neighbours", BUSTER_PPTOK_STR "const char s[] = T(( % ) );\n" },
    { "drop", BUSTER_PPTOK_DROP "int s = D(%);\n" },
    { "drop-nested", BUSTER_PPTOK_DROP "int s = D(I(%));\n" },
    { "drop-body", BUSTER_PPTOK_DROP "#define B %\nint s = D(B);\n" },
    { "drop-neighbours", BUSTER_PPTOK_DROP "int s = D(a % b);\n" },
    { "drop-rescan", BUSTER_PPTOK_DROP "int s = I(D)(%);\n" },
    { "drop-function", BUSTER_PPTOK_DROP "int f(void) { return D(%); }\nint s = 1;\n" },
    { "drop-if", BUSTER_PPTOK_DROP "#if D(%)\nint s = 1;\n#endif\n" },
    { "drop-if-body", BUSTER_PPTOK_DROP "#define B %\n#if D(B)\nint s = 1;\n#endif\n" },
    { "unused-object", "#define U %\nint s = 1;\n" },
    { "unused-function", "#define U(x) x %\nint s = 1;\n" },
    { "skipped", "#if 0\n%\n#endif\nint s = 1;\n" },
    { "skipped-define", "#if 0\n#define Q %\n#endif\nint s = 1;\n" },
    { "skipped-elif", "#if 1\nint s = 1;\n#elif %\n#endif\n" },
    { "pragma", "#pragma foo %\nint s = 1;\n" },
    // From here on the token is converted: a bad one has to be refused, and a good one keeps its value.
    { "live", "long s = %;\n" },
    { "live-argument", BUSTER_PPTOK_DROP "long s = I(%);\n" },
    { "live-body", "#define B %\nlong s = B;\n" },
    { "live-twice", "#define I(x) x + x\nlong s = I(%);\n" },
    { "live-list", "long s[] = { %, 1, % };\n" },
    { "live-function", "int f(void) { return %; }\nint s = 1;\n" },
    { "live-static", "static int f(void) { return %; }\nint s = 1;\n" },
    { "live-case", "int f(int a) { switch (a) { case %: return 1; } return 0; }\nint s = 1;\n" },
    // Between other tokens, as an operator, a range or an index (#6198).
    { "live-operator", "int f(int a) { a % 2; return a; }\nint s = 1;\n" },
    { "live-operator-body", "#define B %\nint f(int a) { a B 2; return a; }\nint s = 1;\n" },
    { "live-range", "enum { A = 1 };\nint f(int a) { switch (a) { case A%: return 1; } return 0; }\nint s = 1;\n" },
    { "live-range-body", "enum { A = 1 };\n#define B case A%:\nint f(int a) { switch (a) { B return 1; } return 0; }\nint s = 1;\n" },
    // As a name (#6198).
    { "name", "int % = 3;\nint s = 1;\n" },
    { "name-body", "#define B %\nint B = 3;\nint s = 1;\n" },
    { "if", "#if %\n#endif\nint s = 1;\n" },
    { "if-argument", BUSTER_PPTOK_DROP "#if I(%)\n#endif\nint s = 1;\n" },
    { "if-body", "#define B %\n#if B\n#endif\nint s = 1;\n" },
    // The parts of a condition that don't choose the group have to have the form of one too (#5916).
    { "if-elif", "#if 0\n#elif %\n#endif\nint s = 1;\n" },
    { "if-parentheses", "#if (%)\n#endif\nint s = 1;\n" },
    { "if-operator", "#if 1 % 2\n#endif\nint s = 1;\n" },
    { "if-and", "#if 0 && %\n#endif\nint s = 1;\n" },
    { "if-or", "#if 1 || %\n#endif\nint s = 1;\n" },
    { "if-or-body", "#define B %\n#if 1 || B\n#endif\nint s = 1;\n" },
    { "if-choice", "#if 1 ? 1 : %\n#endif\nint s = 1;\n" },
    { "if-defined", "#if defined(%) || 1\n#endif\nint s = 1;\n" },
    { "if-defined-bare", "#if 1 || defined %\n#endif\nint s = 1;\n" },
};

#define BUSTER_PPTOK_TOKENS BUSTER_PPTOK_COUNT(pptok_tokens)
#define BUSTER_PPTOK_PLACES BUSTER_PPTOK_COUNT(pptok_places)
#define BUSTER_PPTOK_CELLS (BUSTER_PPTOK_TOKENS * BUSTER_PPTOK_PLACES)

typedef struct PptokText PptokText;
struct PptokText
{
    char bytes[BUSTER_PPTOK_ANSWER_BYTES];
};

// The cells of one spelling have their places in pptok_places' order.
typedef struct PptokFile PptokFile;
struct PptokFile
{
    PptokText cell[BUSTER_PPTOK_CELLS]; // the answers; empty where the file has no line for the cell
    PptokText issue[BUSTER_PPTOK_CELLS]; // KNOWN's issues
};

typedef enum PptokVerdict
{
    BUSTER_PPTOK_RIGHT,
    BUSTER_PPTOK_KNOWN,
    BUSTER_PPTOK_SPLIT,
    BUSTER_PPTOK_WRONG,
    BUSTER_PPTOK_FIXED,
    BUSTER_PPTOK_CHANGED,
    BUSTER_PPTOK_VERDICTS,
} PptokVerdict;

// ---------------------------------------------------------------------------------------------------------------
// Text and files.

// n bytes as printable text without tabs or newlines: a `\` is doubled, and any other byte outside 0x20 to 0x7e is
// \xNN. Returns the length written to dst, which is cut at cap - 1 and terminated.
static uint32_t pptok_escape(char* dst, uint32_t cap, const uint8_t* bytes, uint32_t n)
{
    uint32_t w = 0u;
    for (uint32_t i = 0u; i < n && w + 5u < cap; i += 1u)
    {
        const uint8_t c = bytes[i];
        if (c == '\\')
        {
            dst[w++] = '\\';
            dst[w++] = '\\';
        }
        else if (c >= 0x20u && c < 0x7fu)
        {
            dst[w++] = (char)c;
        }
        else
        {
            w += (uint32_t)snprintf(dst + w, cap - w, "\\x%02x", c);
        }
    }
    dst[w] = '\0';
    return w;
}

// The file's bytes, zero-terminated, in memory the caller frees; NULL if it can't be read.
static uint8_t* pptok_read(const char* path, size_t* out_size)
{
    uint8_t* result = NULL;
    size_t size = 0u;
    FILE* const file = fopen(path, "rb");
    struct stat st;
    if (file != NULL && fstat(fileno(file), &st) == 0)
    {
        size = (size_t)st.st_size;
        result = calloc(size + 1u, 1u);
        if (result != NULL && fread(result, 1u, size, file) != size)
        {
            free(result);
            result = NULL;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    *out_size = result != NULL ? size : 0u;
    return result;
}

// ---------------------------------------------------------------------------------------------------------------
// One unit.

// The value of the ELF64 object's symbol `s`: when `text`, its bytes in quotes, the last of which has to be the
// terminating zero; else a number, the int of a 4-byte object and the first long of any other (live-list's array).
static void pptok_symbol(const uint8_t* o, size_t size, bool text, PptokText* out)
{
    snprintf(out->bytes, sizeof(out->bytes), "broken: no symbol s");
    Elf64_Ehdr eh;
    memset(&eh, 0, sizeof(eh));
    if (size >= sizeof(eh))
    {
        memcpy(&eh, o, sizeof(eh));
    }
    const bool elf = size >= sizeof(eh) && memcmp(eh.e_ident, ELFMAG, SELFMAG) == 0 && eh.e_shoff <= size && (size - eh.e_shoff) / sizeof(Elf64_Shdr) >= eh.e_shnum;
    const uint32_t sections = elf ? eh.e_shnum : 0u;
    for (uint32_t i = 0u; i < sections; i += 1u)
    {
        Elf64_Shdr tab;
        memcpy(&tab, o + eh.e_shoff + i * sizeof(tab), sizeof(tab));
        Elf64_Shdr str = { 0 };
        if (tab.sh_type == SHT_SYMTAB && tab.sh_link < sections)
        {
            memcpy(&str, o + eh.e_shoff + tab.sh_link * sizeof(str), sizeof(str));
        }
        const uint64_t count = str.sh_offset < size && tab.sh_offset <= size && tab.sh_size <= size - tab.sh_offset ? tab.sh_size / sizeof(Elf64_Sym) : 0u;
        for (uint64_t k = 0u; k < count; k += 1u)
        {
            Elf64_Sym sym;
            memcpy(&sym, o + tab.sh_offset + k * sizeof(sym), sizeof(sym));
            const uint64_t name = str.sh_offset + sym.st_name;
            if (name + 2u <= size && o[name] == 's' && o[name + 1u] == 0u && sym.st_shndx != SHN_UNDEF && sym.st_shndx < sections)
            {
                Elf64_Shdr home;
                memcpy(&home, o + eh.e_shoff + sym.st_shndx * sizeof(home), sizeof(home));
                uint8_t value[BUSTER_PPTOK_ANSWER_BYTES] = { 0 };
                const uint64_t at = home.sh_offset + sym.st_value;
                const bool zero = home.sh_type == SHT_NOBITS;
                if (sym.st_size > sizeof(value) || (!zero && (at > size || sym.st_size > size - at)))
                {
                    snprintf(out->bytes, sizeof(out->bytes), "broken: s has %llu bytes", (unsigned long long)sym.st_size);
                }
                else
                {
                    memcpy(value, zero ? value : o + at, zero ? 0u : (size_t)sym.st_size);
                    if (text)
                    {
                        const uint32_t n = sym.st_size != 0u ? (uint32_t)sym.st_size - 1u : 0u;
                        char quoted[BUSTER_PPTOK_ANSWER_BYTES];
                        (void)pptok_escape(quoted, sizeof(quoted) - 4u, value, n);
                        snprintf(out->bytes, sizeof(out->bytes), sym.st_size != 0u && value[n] == 0u ? "\"%s\"" : "broken: unterminated %.200s", quoted);
                    }
                    else
                    {
                        int64_t wide = 0;
                        int32_t narrow = 0;
                        memcpy(&wide, value, sizeof(wide));
                        memcpy(&narrow, value, sizeof(narrow));
                        snprintf(out->bytes, sizeof(out->bytes), "%lld", sym.st_size == 4u ? (long long)narrow : (long long)wide);
                    }
                }
            }
        }
    }
}

// The unit of a cell, in dst.
static void pptok_unit(uint32_t token, uint32_t place, char* dst, uint32_t cap)
{
    uint32_t w = 0u;
    for (const char* p = pptok_places[place].text; *p != '\0' && w + 1u < cap; p += 1)
    {
        if (*p == '%')
        {
            w += (uint32_t)snprintf(dst + w, cap - w, "%s", pptok_tokens[token]);
        }
        else
        {
            dst[w++] = *p;
        }
    }
    dst[w < cap ? w : cap - 1u] = '\0';
}

// Compiles the cell's unit with cc in dir, whose files are named after job, and stores its answer.
static void pptok_compile(const char* cc, const char* dir, uint32_t job, uint32_t token, uint32_t place, PptokText* out)
{
    char unit[BUSTER_PPTOK_PATH_BYTES];
    char object[BUSTER_PPTOK_PATH_BYTES];
    char log[BUSTER_PPTOK_PATH_BYTES];
    char text[1024];
    snprintf(unit, sizeof(unit), "%s/%u.c", dir, job);
    snprintf(object, sizeof(object), "%s/%u.o", dir, job);
    snprintf(log, sizeof(log), "%s/%u.txt", dir, job);
    pptok_unit(token, place, text, sizeof(text));
    (void)unlink(object);
    FILE* const file = fopen(unit, "wb");
    const size_t n = strlen(text);
    const bool written = file != NULL && fwrite(text, 1u, n, file) == n;
    const bool closed = file != NULL && fclose(file) == 0;
    int status = -1;
    const pid_t pid = written && closed ? fork() : -1;
    if (pid == 0)
    {
        const int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0 && dup2(fd, 1) == 1 && dup2(fd, 2) == 2)
        {
            // The alarm outlives the exec, so a compiler that hangs is killed and the cell is broken.
            (void)alarm(BUSTER_PPTOK_TIMEOUT_SECONDS);
            execlp(cc, cc, "-w", "-std=c17", "-c", unit, "-o", object, (char*)NULL);
        }
        _exit(127);
    }
    while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR)
    {
    }
    struct stat log_st;
    const bool message = stat(log, &log_st) == 0 && log_st.st_size > 0;
    size_t size = 0u;
    uint8_t* const bytes = pptok_read(object, &size);
    if (pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && bytes != NULL)
    {
        pptok_symbol(bytes, size, strstr(pptok_places[place].text, "char s[]") != NULL, out);
    }
    else if (pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 1 && bytes == NULL && message)
    {
        snprintf(out->bytes, sizeof(out->bytes), "refused");
    }
    else
    {
        snprintf(out->bytes, sizeof(out->bytes), "broken: wait status 0x%x, %s object, %s message", (unsigned)status, bytes != NULL ? "an" : "no", message ? "a" : "no");
    }
    free(bytes);
}

// ---------------------------------------------------------------------------------------------------------------
// All cells.

// Every cell's answer from cc, computed by `jobs` processes, in memory shared with them; NULL if that fails.
static PptokFile* pptok_run(const char* cc, uint32_t jobs)
{
    char dir[] = "/tmp/wf_pptok.XXXXXX";
    void* const map = mmap(NULL, sizeof(PptokFile), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    PptokFile* result = map != MAP_FAILED && mkdtemp(dir) != NULL ? map : NULL;
    pid_t pids[BUSTER_PPTOK_MAX_JOBS];
    for (uint32_t j = 0u; result != NULL && j < jobs; j += 1u)
    {
        pids[j] = fork();
        if (pids[j] == 0)
        {
            for (uint32_t i = j; i < BUSTER_PPTOK_CELLS; i += jobs)
            {
                pptok_compile(cc, dir, j, i / BUSTER_PPTOK_PLACES, i % BUSTER_PPTOK_PLACES, &result->cell[i]);
            }
            _exit(0);
        }
    }
    bool ok = result != NULL;
    for (uint32_t j = 0u; result != NULL && j < jobs; j += 1u)
    {
        int status = -1;
        ok = pids[j] > 0 && waitpid(pids[j], &status, 0) == pids[j] && status == 0 && ok;
        static const char* const suffixes[] = {
            "c",
            "o",
            "txt",
        };
        for (uint32_t k = 0u; k < BUSTER_PPTOK_COUNT(suffixes); k += 1u)
        {
            char path[BUSTER_PPTOK_PATH_BYTES];
            snprintf(path, sizeof(path), "%s/%u.%s", dir, j, suffixes[k]);
            (void)unlink(path);
        }
    }
    if (result != NULL)
    {
        (void)rmdir(dir);
    }
    if (!ok)
    {
        fprintf(stderr, "pptok: could not run every cell\n");
    }
    return ok ? result : NULL;
}

// ---------------------------------------------------------------------------------------------------------------
// The files.

static uint32_t pptok_find_token(const char* escaped)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t t = 0u; t < BUSTER_PPTOK_TOKENS && result == UINT32_MAX; t += 1u)
    {
        char name[BUSTER_PPTOK_ANSWER_BYTES];
        (void)pptok_escape(name, sizeof(name), (const uint8_t*)pptok_tokens[t], (uint32_t)strlen(pptok_tokens[t]));
        result = strcmp(name, escaped) == 0 ? t : result;
    }
    return result;
}

static uint32_t pptok_find_place(const char* name)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t p = 0u; p < BUSTER_PPTOK_PLACES && result == UINT32_MAX; p += 1u)
    {
        result = strcmp(pptok_places[p].name, name) == 0 ? p : result;
    }
    return result;
}

// Reads EXPECTED's lines (spelling, places, answer) or KNOWN's (issue first) into out. A line that starts with `//` or is
// empty is skipped. False for a line that names no cell of the tables, a cell with two lines, or, in EXPECTED, a cell
// with none.
static bool pptok_load(char* text, const char* name, bool known, PptokFile* out)
{
    bool ok = true;
    uint32_t line_number = 0u;
    const uint32_t want = known ? 4u : 3u;
    memset(out, 0, sizeof(*out));
    char* line_save = NULL;
    for (char* line = strtok_r(text, "\n", &line_save); line != NULL; line = strtok_r(NULL, "\n", &line_save))
    {
        line_number += 1u;
        if (strncmp(line, "//", 2u) != 0)
        {
            char* field[4] = {
                line,
                NULL,
                NULL,
                NULL,
            };
            uint32_t fields = 1u;
            for (char* tab = strchr(line, '\t'); tab != NULL && fields < want; tab = strchr(tab, '\t'))
            {
                *tab = '\0';
                tab += 1;
                field[fields] = tab;
                fields += 1u;
            }
            const char* const answer = fields == want ? field[want - 1u] : "";
            const uint32_t token = fields == want ? pptok_find_token(field[want - 3u]) : UINT32_MAX;
            if (token == UINT32_MAX || answer[0] == '\0' || field[0][0] == '\0' || strlen(answer) >= BUSTER_PPTOK_ANSWER_BYTES || strlen(field[0]) >= BUSTER_PPTOK_ANSWER_BYTES)
            {
                fprintf(stderr, "%s: entry %u: not a line of %u fields with a spelling of the table\n", name, line_number, want);
                ok = false;
            }
            char* place_save = NULL;
            for (char* p = token != UINT32_MAX ? strtok_r(field[want - 2u], ",", &place_save) : NULL; ok && p != NULL; p = strtok_r(NULL, ",", &place_save))
            {
                const uint32_t place = pptok_find_place(p);
                const uint32_t cell = place != UINT32_MAX ? token * BUSTER_PPTOK_PLACES + place : UINT32_MAX;
                if (cell == UINT32_MAX || out->cell[cell].bytes[0] != '\0')
                {
                    fprintf(stderr, "%s: entry %u: %s: %s\n", name, line_number, p, cell == UINT32_MAX ? "not a place of the table" : "the cell has two lines");
                    ok = false;
                }
                else
                {
                    snprintf(out->cell[cell].bytes, BUSTER_PPTOK_ANSWER_BYTES, "%s", answer);
                    snprintf(out->issue[cell].bytes, BUSTER_PPTOK_ANSWER_BYTES, "%s", known ? field[0] : "");
                }
            }
        }
    }
    uint32_t missing = 0u;
    for (uint32_t i = 0u; i < BUSTER_PPTOK_CELLS; i += 1u)
    {
        missing += !known && out->cell[i].bytes[0] == '\0' ? 1u : 0u;
    }
    if (ok && missing != 0u)
    {
        fprintf(stderr, "%s: %u cells of the tables have no line: run wf_pptok --refresh\n", name, missing);
        ok = false;
    }
    return ok;
}

static bool pptok_load_path(const char* path, bool known, PptokFile* out)
{
    size_t size = 0u;
    char* const text = (char*)pptok_read(path, &size);
    bool ok = text != NULL;
    if (!ok)
    {
        fprintf(stderr, "%s: cannot be read\n", path);
    }
    ok = ok && pptok_load(text, path, known, out);
    free(text);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// The judge and the modes.

// Whether `got` is the expected answer, or one of the two where clang and gcc differ.
static bool pptok_is_right(const char* expected, const char* got)
{
    const char* const other = strstr(expected, BUSTER_PPTOK_OR);
    bool result = strcmp(expected, got) == 0;
    if (other != NULL)
    {
        const size_t n = (size_t)(other - expected);
        result = (strlen(got) == n && memcmp(expected, got, n) == 0) || strcmp(other + strlen(BUSTER_PPTOK_OR), got) == 0;
    }
    return result;
}

// The verdict on an answer: `known` is the wrong answer that KNOWN lists for the cell, or empty.
static PptokVerdict pptok_judge(const char* expected, const char* got, const char* known)
{
    PptokVerdict result;
    if (strncmp(got, "broken", 6u) == 0)
    {
        result = BUSTER_PPTOK_WRONG;
    }
    else if (pptok_is_right(expected, got))
    {
        const PptokVerdict right = strstr(expected, BUSTER_PPTOK_OR) != NULL ? BUSTER_PPTOK_SPLIT : BUSTER_PPTOK_RIGHT;
        result = known[0] != '\0' ? BUSTER_PPTOK_FIXED : right;
    }
    else
    {
        const PptokVerdict listed = strcmp(known, got) == 0 ? BUSTER_PPTOK_KNOWN : BUSTER_PPTOK_CHANGED;
        result = known[0] != '\0' ? listed : BUSTER_PPTOK_WRONG;
    }
    return result;
}

static int pptok_check(const char* cc, const char* expected_path, const char* known_path, uint32_t jobs)
{
    PptokFile* const expected = calloc(1u, sizeof(*expected));
    PptokFile* const known = calloc(1u, sizeof(*known));
    const bool loaded = expected != NULL && known != NULL && pptok_load_path(expected_path, false, expected) && pptok_load_path(known_path, true, known);
    const PptokFile* const got = loaded ? pptok_run(cc, jobs) : NULL;
    uint32_t count[BUSTER_PPTOK_VERDICTS] = { 0 };
    uint32_t reports = 0u;
    for (uint32_t i = 0u; got != NULL && i < BUSTER_PPTOK_CELLS; i += 1u)
    {
        const PptokVerdict verdict = pptok_judge(expected->cell[i].bytes, got->cell[i].bytes, known->cell[i].bytes);
        count[verdict] += 1u;
        const bool fails = verdict == BUSTER_PPTOK_WRONG || verdict == BUSTER_PPTOK_FIXED || verdict == BUSTER_PPTOK_CHANGED;
        reports += fails ? 1u : 0u;
        if (fails && reports <= BUSTER_PPTOK_MAX_REPORTS)
        {
            char unit[1024];
            char name[BUSTER_PPTOK_ANSWER_BYTES];
            const uint32_t token = i / BUSTER_PPTOK_PLACES;
            pptok_unit(token, i % BUSTER_PPTOK_PLACES, unit, sizeof(unit));
            (void)pptok_escape(name, sizeof(name), (const uint8_t*)pptok_tokens[token], (uint32_t)strlen(pptok_tokens[token]));
            printf("pptok: %s: %s: got %s, clang and gcc %s\n", name, pptok_places[i % BUSTER_PPTOK_PLACES].name, got->cell[i].bytes, expected->cell[i].bytes);
            if (verdict == BUSTER_PPTOK_FIXED)
            {
                printf("pptok: that is no failure any more: remove the cell from %s in %s\n", known->issue[i].bytes, known_path);
            }
            else if (verdict == BUSTER_PPTOK_CHANGED)
            {
                printf("pptok: %s lists it for %s, wrong in another way: %s\n%s", known_path, known->issue[i].bytes, known->cell[i].bytes, unit);
            }
            else
            {
                printf("%s", unit);
            }
        }
    }
    const bool ok = got != NULL && reports == 0u;
    printf("pptok: %u spellings in %u places: %u right, %u like clang or gcc where they differ, %u known failures, %u wrong, %u known failures now right, %u wrong in another way\n", BUSTER_PPTOK_TOKENS, BUSTER_PPTOK_PLACES, count[BUSTER_PPTOK_RIGHT], count[BUSTER_PPTOK_SPLIT], count[BUSTER_PPTOK_KNOWN], count[BUSTER_PPTOK_WRONG], count[BUSTER_PPTOK_FIXED], count[BUSTER_PPTOK_CHANGED]);
    free(expected);
    free(known);
    return ok ? 0 : 1;
}

// The first line of `cc --version`, in dst.
static void pptok_version(const char* cc, char* dst, uint32_t cap)
{
    char command[BUSTER_PPTOK_PATH_BYTES];
    snprintf(command, sizeof(command), "'%s' --version", cc);
    dst[0] = '\0';
    FILE* const pipe = popen(command, "r");
    if (pipe != NULL)
    {
        if (fgets(dst, (int)cap, pipe) == NULL)
        {
            dst[0] = '\0';
        }
        (void)pclose(pipe);
    }
    dst[strcspn(dst, "\n")] = '\0';
}

static int pptok_refresh(const char* clang, const char* gcc, const char* path, uint32_t jobs)
{
    PptokFile* const a = pptok_run(clang, jobs);
    const PptokFile* const b = a != NULL ? pptok_run(gcc, jobs) : NULL;
    uint32_t broken = 0u;
    for (uint32_t i = 0u; b != NULL && i < BUSTER_PPTOK_CELLS; i += 1u)
    {
        broken += strncmp(a->cell[i].bytes, "broken", 6u) == 0 || strncmp(b->cell[i].bytes, "broken", 6u) == 0 ? 1u : 0u;
        if (strcmp(a->cell[i].bytes, b->cell[i].bytes) != 0)
        {
            char both[2u * BUSTER_PPTOK_ANSWER_BYTES + 8u] = { 0 };
            const int n = snprintf(both, sizeof(both), "%s" BUSTER_PPTOK_OR "%s", a->cell[i].bytes, b->cell[i].bytes);
            broken += n < 0 || (size_t)n >= sizeof(a->cell[i].bytes) ? 1u : 0u;
            memcpy(a->cell[i].bytes, both, sizeof(a->cell[i].bytes));
        }
    }
    FILE* const file = b != NULL && broken == 0u ? fopen(path, "wb") : NULL;
    if (file != NULL)
    {
        char version[2][256];
        pptok_version(clang, version[0], sizeof(version[0]));
        pptok_version(gcc, version[1], sizeof(version[1]));
        fprintf(file, "// What clang and gcc make of each spelling in each place (src/tests/compiler/pptok.c), written by wf_pptok --refresh from:\n// %s\n// %s\n", version[0], version[1]);
        fprintf(file, "// spelling TAB places TAB answer. `CLANG || GCC`: they differ, and either answer is right.\n");
        for (uint32_t t = 0u; t < BUSTER_PPTOK_TOKENS; t += 1u)
        {
            char name[BUSTER_PPTOK_ANSWER_BYTES];
            (void)pptok_escape(name, sizeof(name), (const uint8_t*)pptok_tokens[t], (uint32_t)strlen(pptok_tokens[t]));
            PptokText* const row = &a->cell[t * BUSTER_PPTOK_PLACES];
            for (uint32_t p = 0u; p < BUSTER_PPTOK_PLACES; p += 1u)
            {
                PptokText answer = row[p];
                const char* separator = "\t";
                if (answer.bytes[0] != '\0')
                {
                    fprintf(file, "%s", name);
                }
                for (uint32_t q = p; answer.bytes[0] != '\0' && q < BUSTER_PPTOK_PLACES; q += 1u)
                {
                    if (strcmp(row[q].bytes, answer.bytes) == 0)
                    {
                        fprintf(file, "%s%s", separator, pptok_places[q].name);
                        separator = ",";
                        row[q].bytes[0] = '\0';
                    }
                }
                if (answer.bytes[0] != '\0')
                {
                    fprintf(file, "\t%s\n", answer.bytes);
                }
            }
        }
    }
    const bool ok = file != NULL && fclose(file) == 0;
    printf("pptok: %u cells, %u broken: %s %s\n", BUSTER_PPTOK_CELLS, broken, path, ok ? "written" : "not written");
    return ok ? 0 : 1;
}

static bool pptok_expect(bool condition, const char* what)
{
    if (!condition)
    {
        fprintf(stderr, "pptok: self-test: %s\n", what);
    }
    return condition;
}

// Each planted fault has to be found, and a compiler that does nothing must not read as one that refuses.
static int pptok_self_test(void)
{
    PptokFile* const file = calloc(1u, sizeof(*file));
    bool ok = file != NULL;
    ok = pptok_expect(pptok_judge("refused", "refused", "") == BUSTER_PPTOK_RIGHT, "equal answers must be right") && ok;
    ok = pptok_expect(pptok_judge("1", "refused", "") == BUSTER_PPTOK_WRONG, "a refused valid unit must be wrong") && ok;
    ok = pptok_expect(pptok_judge("refused", "1", "") == BUSTER_PPTOK_WRONG, "an accepted invalid unit must be wrong") && ok;
    ok = pptok_expect(pptok_judge("\"a\"", "\"b\"", "") == BUSTER_PPTOK_WRONG, "another string must be wrong") && ok;
    ok = pptok_expect(pptok_judge("1", "refused", "refused") == BUSTER_PPTOK_KNOWN, "a listed difference must be known") && ok;
    ok = pptok_expect(pptok_judge("1", "2", "refused") == BUSTER_PPTOK_CHANGED, "a listed cell that is wrong in another way must fail") && ok;
    ok = pptok_expect(pptok_judge("1", "1", "refused") == BUSTER_PPTOK_FIXED, "a listed cell that is right must fail") && ok;
    ok = pptok_expect(pptok_judge("refused || 1", "refused", "") == BUSTER_PPTOK_SPLIT && pptok_judge("refused || 1", "1", "") == BUSTER_PPTOK_SPLIT, "either of two answers must be right") && ok;
    ok = pptok_expect(pptok_judge("refused || 1", "2", "") == BUSTER_PPTOK_WRONG && pptok_judge("11 || 1", "1 || 1", "") == BUSTER_PPTOK_WRONG, "a third answer must be wrong") && ok;
    ok = pptok_expect(pptok_judge("refused || 1", "1", "2") == BUSTER_PPTOK_FIXED, "a listed cell with one of two right answers must fail") && ok;
    ok = pptok_expect(pptok_judge("1", "broken: x", "broken: x") == BUSTER_PPTOK_WRONG && pptok_judge("refused || 1", "broken: x", "") == BUSTER_PPTOK_WRONG, "a crash must fail everywhere") && ok;
    char good[] = "// c\n#5\t'a'\tstr,live\trefused\n#6\t#\tdrop\t2\n";
    char twice[] = "#5\t'a'\tstr,live\t1\n#5\t'a'\tlive\t1\n";
    char no_place[] = "#5\t'a'\tnowhere\t1\n";
    char no_token[] = "#5\tnothing\tstr\t1\n";
    char no_field[] = "#5\t'a'\tstr\n";
    char partial[] = "'a'\tstr\t\"'a'\"\n";
    if (ok)
    {
        fprintf(stderr, "pptok: self-test: five messages about planted files follow\n");
        ok = pptok_expect(pptok_load(good, "good", true, file), "a good list must load") && ok;
        ok = pptok_expect(strcmp(file->cell[pptok_find_place("live")].bytes, "refused") == 0 && strcmp(file->issue[pptok_find_token("#") * BUSTER_PPTOK_PLACES + pptok_find_place("drop")].bytes, "#6") == 0, "a list's lines must reach their cells") && ok;
        ok = pptok_expect(!pptok_load(twice, "planted", true, file), "a cell with two lines must fail") && ok;
        ok = pptok_expect(!pptok_load(no_place, "planted", true, file), "an unknown place must fail") && ok;
        ok = pptok_expect(!pptok_load(no_token, "planted", true, file), "an unknown spelling must fail") && ok;
        ok = pptok_expect(!pptok_load(no_field, "planted", true, file), "a short line must fail") && ok;
        ok = pptok_expect(!pptok_load(partial, "planted", false, file), "a cell without a line must fail") && ok;
    }
    char dir[] = "/tmp/wf_pptok.XXXXXX";
    PptokText answer = { { 0 } };
    ok = pptok_expect(mkdtemp(dir) != NULL, "a scratch directory") && ok;
    pptok_compile("true", dir, 0u, 0u, 0u, &answer);
    ok = pptok_expect(strncmp(answer.bytes, "broken", 6u) == 0, "a compiler that writes no object must be broken") && ok;
    pptok_compile("false", dir, 0u, 0u, 0u, &answer);
    ok = pptok_expect(strncmp(answer.bytes, "broken", 6u) == 0, "a refusal without a message must be broken") && ok;
    char path[BUSTER_PPTOK_PATH_BYTES];
    snprintf(path, sizeof(path), "%s/0.c", dir);
    (void)unlink(path);
    snprintf(path, sizeof(path), "%s/0.txt", dir);
    (void)unlink(path);
    (void)rmdir(dir);
    free(file);
    printf("pptok: self-test %s\n", ok ? "passed" : "FAILED");
    return ok ? 0 : 1;
}

int main(int argc, char** argv)
{
    int result = 2;
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    long jobs = sched_getaffinity(0, sizeof(cpus), &cpus) == 0 ? CPU_COUNT(&cpus) : 1;
    int count = argc;
    if (argc >= 4 && strcmp(argv[argc - 2], "--jobs") == 0)
    {
        jobs = strtol(argv[argc - 1], NULL, 10);
        count = argc - 2;
    }
    jobs = jobs < 1 ? 1 : (jobs > (long)BUSTER_PPTOK_MAX_JOBS ? (long)BUSTER_PPTOK_MAX_JOBS : jobs);
    // The children inherit unwritten output.
    (void)setvbuf(stdout, NULL, _IOLBF, 0u);
    if (count == 5 && strcmp(argv[1], "--check") == 0)
    {
        result = pptok_check(argv[2], argv[3], argv[4], (uint32_t)jobs);
    }
    else if (count == 5 && strcmp(argv[1], "--refresh") == 0)
    {
        result = pptok_refresh(argv[2], argv[3], argv[4], (uint32_t)jobs);
    }
    else if (count == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        result = pptok_self_test();
    }
    else
    {
        fprintf(stderr, "usage: wf_pptok --check BUSTER_WF_CC EXPECTED KNOWN | --refresh CLANG GCC EXPECTED | --self-test  [--jobs N]\n");
    }
    return result;
}
