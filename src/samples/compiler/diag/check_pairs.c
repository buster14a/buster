// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C17 diagnostic pairs (#5636), compiled and run by wf_gates --fixture diag.
//
//   check_pairs SHARD_DIR WORK_DIR CLANG CANDIDATE [REPORT]
//
// SHARD_DIR holds manifest.tsv and its units, one -bad unit with one constraint violation and one minimally changed
// -ok control per id. Each unit is compiled alone, compile-only, by the reference (CLANG -std=c17 -pedantic-errors)
// and by the candidate (buster-cc -std=c17), both with -MD -MF, over an object and a depfile pre-seeded with a stale
// marker, so that a refusal that leaves them, or a success that doesn't rewrite them, shows. Nothing is linked or run.
//
// Each run is judged on separate questions (C17 5.1.1.3 asks for a diagnostic, not for a refusal):
//   diagnostic  a -bad unit's diagnostic names the manifest's token in its message (after `error:` or `warning:`,
//               paths and the file name blanked): pass, missing (no diagnostic at all), wrong (diagnostics, none
//               naming it: a wrong-stage failure) or crash;
//   promise     what the driver promises for the unit: refuse-object (nonzero exit, no object), refuse-all (also no
//               depfile) or compile (exit 0, a fresh object and depfile, no diagnostic naming the token);
//   location    the line of the naming diagnostic against the manifest's (recorded, not judged);
//   wording     the candidate's message against the reference's, and its severity (recorded, not judged).
// A pair passes when its -bad half passes diagnostic and promise and its -ok half passes promise; rejecting both halves
// fails it. The report counts the ids' diagnostics and the controls separately, never as twelve diagnostics.
//
// The units' SHA-256 must match the manifest, and the reference must pass every pair with the manifest's lines: they
// check the shard. The self-test, run first, feeds the judge a missing diagnostic, a rejected control, a pair rejected
// on both halves, a wrong diagnostic, a token only in a file or directory name or before the label, a warning that
// does not refuse and stale outputs, and runs `true` as a candidate; each must fail. The candidate must pass every pair at
// the manifest's lines too. The exit status covers all of it.
//
// Layout: SHA-256 (sha256_*); the manifest (PairUnit, pairs_read_manifest); a run (PairRun, pairs_spawn,
// pairs_observe); the judge (PairVerdict, pairs_judge); the self-test (pairs_self_test); main.
#define _XOPEN_SOURCE 700
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define PAIRS_IDS 6u // the pairs of c17-diag-01, which gates_fixtures.c counts
#define PAIRS_MAX_UNITS 64u
#define PAIRS_FIELD_BYTES 256u
#define PAIRS_TEXT_BYTES 65536u
#define PAIRS_PATH_BYTES 4096u
#define PAIRS_TIMEOUT_SECONDS 60u
#define PAIRS_STALE_MARKER "stale output, not written by this run\n"

// ---------------------------------------------------------------------------------------------------------------
// SHA-256 (FIPS 180-4), for the manifest's digests.

typedef struct Sha256 Sha256;
struct Sha256
{
    uint32_t state[8];
    uint64_t length;
    uint8_t block[64];
    uint32_t used;
};

static const uint32_t sha256_k[64] = {
    0x428a2f98u,
    0x71374491u,
    0xb5c0fbcfu,
    0xe9b5dba5u,
    0x3956c25bu,
    0x59f111f1u,
    0x923f82a4u,
    0xab1c5ed5u,
    0xd807aa98u,
    0x12835b01u,
    0x243185beu,
    0x550c7dc3u,
    0x72be5d74u,
    0x80deb1feu,
    0x9bdc06a7u,
    0xc19bf174u,
    0xe49b69c1u,
    0xefbe4786u,
    0x0fc19dc6u,
    0x240ca1ccu,
    0x2de92c6fu,
    0x4a7484aau,
    0x5cb0a9dcu,
    0x76f988dau,
    0x983e5152u,
    0xa831c66du,
    0xb00327c8u,
    0xbf597fc7u,
    0xc6e00bf3u,
    0xd5a79147u,
    0x06ca6351u,
    0x14292967u,
    0x27b70a85u,
    0x2e1b2138u,
    0x4d2c6dfcu,
    0x53380d13u,
    0x650a7354u,
    0x766a0abbu,
    0x81c2c92eu,
    0x92722c85u,
    0xa2bfe8a1u,
    0xa81a664bu,
    0xc24b8b70u,
    0xc76c51a3u,
    0xd192e819u,
    0xd6990624u,
    0xf40e3585u,
    0x106aa070u,
    0x19a4c116u,
    0x1e376c08u,
    0x2748774cu,
    0x34b0bcb5u,
    0x391c0cb3u,
    0x4ed8aa4au,
    0x5b9cca4fu,
    0x682e6ff3u,
    0x748f82eeu,
    0x78a5636fu,
    0x84c87814u,
    0x8cc70208u,
    0x90befffau,
    0xa4506cebu,
    0xbef9a3f7u,
    0xc67178f2u,
};

static uint32_t sha256_rotr(uint32_t value, uint32_t count)
{
    return (value >> count) | (value << (32u - count));
}

static void sha256_compress(Sha256* sha, const uint8_t* block)
{
    uint32_t w[64];
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        w[i] = ((uint32_t)block[4u * i] << 24) | ((uint32_t)block[4u * i + 1u] << 16) | ((uint32_t)block[4u * i + 2u] << 8) | (uint32_t)block[4u * i + 3u];
    }
    for (uint32_t i = 16u; i < 64u; i += 1u)
    {
        uint32_t s0 = sha256_rotr(w[i - 15u], 7u) ^ sha256_rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
        uint32_t s1 = sha256_rotr(w[i - 2u], 17u) ^ sha256_rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    uint32_t v[8];
    memcpy(v, sha->state, sizeof(v));
    for (uint32_t i = 0u; i < 64u; i += 1u)
    {
        uint32_t s1 = sha256_rotr(v[4], 6u) ^ sha256_rotr(v[4], 11u) ^ sha256_rotr(v[4], 25u);
        uint32_t choose = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint32_t t1 = v[7] + s1 + choose + sha256_k[i] + w[i];
        uint32_t s0 = sha256_rotr(v[0], 2u) ^ sha256_rotr(v[0], 13u) ^ sha256_rotr(v[0], 22u);
        uint32_t majority = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        uint32_t t2 = s0 + majority;
        v[7] = v[6];
        v[6] = v[5];
        v[5] = v[4];
        v[4] = v[3] + t1;
        v[3] = v[2];
        v[2] = v[1];
        v[1] = v[0];
        v[0] = t1 + t2;
    }
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        sha->state[i] += v[i];
    }
}

static void sha256_hex(const uint8_t* bytes, size_t length, char hex[65])
{
    Sha256 sha = {
        .state = {
            0x6a09e667u,
            0xbb67ae85u,
            0x3c6ef372u,
            0xa54ff53au,
            0x510e527fu,
            0x9b05688cu,
            0x1f83d9abu,
            0x5be0cd19u,
        },
    };
    for (size_t i = 0u; i < length; i += 1u)
    {
        sha.block[sha.used] = bytes[i];
        sha.used += 1u;
        if (sha.used == 64u)
        {
            sha256_compress(&sha, sha.block);
            sha.used = 0u;
        }
    }
    sha.length = (uint64_t)length * 8u;
    sha.block[sha.used] = 0x80u;
    sha.used += 1u;
    if (sha.used > 56u)
    {
        memset(sha.block + sha.used, 0, 64u - sha.used);
        sha256_compress(&sha, sha.block);
        sha.used = 0u;
    }
    memset(sha.block + sha.used, 0, 56u - sha.used);
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        sha.block[56u + i] = (uint8_t)(sha.length >> (56u - 8u * i));
    }
    sha256_compress(&sha, sha.block);
    for (uint32_t i = 0u; i < 32u; i += 1u)
    {
        snprintf(hex + 2u * i, 3u, "%02x", (unsigned)((sha.state[i / 4u] >> (24u - 8u * (i % 4u))) & 255u));
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Files.

// Reads up to `capacity - 1` bytes of the file into `text`, NUL-terminated; the byte count, or -1 when it can't open.
static long pairs_read_file(const char* path, char* text, size_t capacity)
{
    long result = -1;
    FILE* file = fopen(path, "rb");
    if (file != NULL)
    {
        size_t length = fread(text, 1u, capacity - 1u, file);
        text[length] = '\0';
        result = (long)length;
        fclose(file);
    }
    return result;
}

static bool pairs_write_file(const char* path, const char* text)
{
    bool ok = false;
    FILE* file = fopen(path, "wb");
    if (file != NULL)
    {
        ok = fputs(text, file) >= 0;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

typedef enum PairOutput
{
    PAIR_OUTPUT_ABSENT,
    PAIR_OUTPUT_STALE,
    PAIR_OUTPUT_FRESH,
    PAIR_OUTPUT_OTHER,
} PairOutput;

static const char* const pair_output_names[] = {
    [PAIR_OUTPUT_ABSENT] = "absent",
    [PAIR_OUTPUT_STALE] = "stale",
    [PAIR_OUTPUT_FRESH] = "fresh",
    [PAIR_OUTPUT_OTHER] = "other",
};

// An object is fresh when it is an ELF file; a depfile, when it names a target (has a ':'); either is stale while it
// still holds the marker written before the run.
static PairOutput pairs_output_state(const char* path, bool object)
{
    PairOutput result = PAIR_OUTPUT_ABSENT;
    static char text[PAIRS_TEXT_BYTES];
    long length = pairs_read_file(path, text, sizeof(text));
    if (length >= 0)
    {
        bool fresh = object ? length >= 4 && memcmp(text, "\x7f" "ELF", 4u) == 0 : strchr(text, ':') != NULL;
        result = strcmp(text, PAIRS_STALE_MARKER) == 0 ? PAIR_OUTPUT_STALE : fresh ? PAIR_OUTPUT_FRESH : PAIR_OUTPUT_OTHER;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------
// The manifest: one unit a line, tab-separated: id, half, clause, class, line, token, clang's promise, the
// candidate's promise, SHA-256. `#` starts a comment line.

typedef enum PairPromise
{
    PAIR_PROMISE_COMPILE,
    PAIR_PROMISE_REFUSE_OBJECT,
    PAIR_PROMISE_REFUSE_ALL,
    PAIR_PROMISE_INVALID,
} PairPromise;

typedef struct PairUnit PairUnit;
struct PairUnit
{
    char id[PAIRS_FIELD_BYTES];
    char half[PAIRS_FIELD_BYTES];
    char clause[PAIRS_FIELD_BYTES];
    char kind[PAIRS_FIELD_BYTES];
    char token[PAIRS_FIELD_BYTES];
    char sha256[PAIRS_FIELD_BYTES];
    char file[PAIRS_FIELD_BYTES];
    uint32_t line;
    bool bad;
    PairPromise promise[2];
};

static PairPromise pairs_parse_promise(const char* text)
{
    PairPromise result = PAIR_PROMISE_INVALID;
    if (strcmp(text, "compile") == 0)
    {
        result = PAIR_PROMISE_COMPILE;
    }
    else if (strcmp(text, "refuse-object") == 0)
    {
        result = PAIR_PROMISE_REFUSE_OBJECT;
    }
    else if (strcmp(text, "refuse-all") == 0)
    {
        result = PAIR_PROMISE_REFUSE_ALL;
    }
    return result;
}

// Splits `line` at tabs into at most `capacity` fields; the field count.
static uint32_t pairs_split(char* line, char** fields, uint32_t capacity)
{
    uint32_t count = 0u;
    char* cursor = line;
    while (cursor != NULL && count < capacity)
    {
        fields[count] = cursor;
        count += 1u;
        char* tab = strchr(cursor, '\t');
        if (tab != NULL)
        {
            *tab = '\0';
            cursor = tab + 1;
        }
        else
        {
            cursor = NULL;
        }
    }
    return count;
}

static bool pairs_copy_field(char* destination, const char* source)
{
    bool fits = strlen(source) < PAIRS_FIELD_BYTES;
    if (fits)
    {
        strcpy(destination, source);
    }
    return fits;
}

// Reads the manifest and checks that every id has one -bad and one -ok half with one shared token, that a -bad half
// names a line and every SHA-256 matches its unit; the unit count, or 0 after printing why not.
static uint32_t pairs_read_manifest(const char* shard, PairUnit* units)
{
    uint32_t count = 0u;
    bool ok = true;
    char path[PAIRS_PATH_BYTES];
    snprintf(path, sizeof(path), "%s/manifest.tsv", shard);
    FILE* file = fopen(path, "r");
    if (file == NULL)
    {
        fprintf(stderr, "FAIL: cannot open %s: %s\n", path, strerror(errno));
        ok = false;
    }
    char line[4096];
    while (ok && file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        line[strcspn(line, "\r\n")] = '\0';
        char* fields[10];
        uint32_t n = line[0] == '#' || line[0] == '\0' ? 0u : pairs_split(line, fields, 10u);
        if (n != 0u && (n != 9u || count == PAIRS_MAX_UNITS))
        {
            fprintf(stderr, "FAIL: %s: a unit line needs 9 tab-separated fields (or there are more than %u units)\n", path, PAIRS_MAX_UNITS);
            ok = false;
        }
        else if (n == 9u)
        {
            PairUnit* unit = &units[count];
            memset(unit, 0, sizeof(*unit));
            ok = pairs_copy_field(unit->id, fields[0]) && pairs_copy_field(unit->half, fields[1]) && pairs_copy_field(unit->clause, fields[2]);
            ok = ok && pairs_copy_field(unit->kind, fields[3]) && pairs_copy_field(unit->token, fields[5]) && pairs_copy_field(unit->sha256, fields[8]);
            unit->bad = strcmp(unit->half, "bad") == 0;
            unit->line = (uint32_t)strtoul(fields[4], NULL, 10);
            unit->promise[0] = pairs_parse_promise(fields[6]);
            unit->promise[1] = pairs_parse_promise(fields[7]);
            ok = ok && (unit->bad || strcmp(unit->half, "ok") == 0) && (unit->bad ? unit->line != 0u : strcmp(fields[4], "-") == 0);
            ok = ok && unit->token[0] != '\0' && unit->promise[0] != PAIR_PROMISE_INVALID && unit->promise[1] != PAIR_PROMISE_INVALID;
            ok = ok && (unit->bad ? unit->promise[0] != PAIR_PROMISE_COMPILE : unit->promise[0] == PAIR_PROMISE_COMPILE && unit->promise[1] == PAIR_PROMISE_COMPILE);
            snprintf(unit->file, sizeof(unit->file), "%s-%s.c", unit->id, unit->half);
            if (!ok)
            {
                fprintf(stderr, "FAIL: %s: malformed unit line for %s-%s\n", path, fields[0], fields[1]);
            }
            count += 1u;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    for (uint32_t i = 0u; ok && i < count; i += 1u)
    {
        uint32_t halves = 0u;
        for (uint32_t j = 0u; j < count; j += 1u)
        {
            bool same = strcmp(units[i].id, units[j].id) == 0;
            halves += same ? 1u : 0u;
            bool clash = same && i != j && (units[i].bad == units[j].bad || strcmp(units[i].token, units[j].token) != 0);
            if (clash)
            {
                fprintf(stderr, "FAIL: %s: %s needs one -bad and one -ok half with the same token\n", path, units[i].id);
                ok = false;
            }
        }
        if (halves != 2u)
        {
            fprintf(stderr, "FAIL: %s: %s has %u halves, not 2\n", path, units[i].id, halves);
            ok = false;
        }
        static char text[PAIRS_TEXT_BYTES];
        char unit_path[PAIRS_PATH_BYTES];
        snprintf(unit_path, sizeof(unit_path), "%s/%s", shard, units[i].file);
        long length = pairs_read_file(unit_path, text, sizeof(text));
        char hex[65];
        sha256_hex((const uint8_t*)text, length > 0 ? (size_t)length : 0u, hex);
        if (length < 0 || strcmp(hex, units[i].sha256) != 0)
        {
            fprintf(stderr, "FAIL: %s: SHA-256 %s, the manifest freezes %s\n", unit_path, length < 0 ? "unreadable" : hex, units[i].sha256);
            ok = false;
        }
    }
    return ok ? count : 0u;
}

// ---------------------------------------------------------------------------------------------------------------
// A run: what one compiler did with one unit.

typedef struct PairRun PairRun;
struct PairRun
{
    char argv[PAIRS_PATH_BYTES];
    char stderr_text[PAIRS_TEXT_BYTES];
    int exit_code;
    int signal_number;
    PairOutput object;
    PairOutput depfile;
};

// Runs `argv` in `directory` with standard output and error to `log`, killed after PAIRS_TIMEOUT_SECONDS; the
// wait status, or -1 when it could not start.
static int pairs_spawn(char* const* argv, const char* directory, const char* log)
{
    int status = -1;
    pid_t pid = fork();
    if (pid == 0)
    {
        int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        bool ready = fd >= 0 && chdir(directory) == 0 && dup2(fd, 1) >= 0 && dup2(fd, 2) >= 0;
        if (ready)
        {
            alarm(PAIRS_TIMEOUT_SECONDS);
            execvp(argv[0], argv);
            dprintf(2, "check_pairs: cannot run %s: %s\n", argv[0], strerror(errno));
        }
        _exit(127);
    }
    else if (pid > 0)
    {
        int raw = 0;
        pid_t waited = waitpid(pid, &raw, 0);
        status = waited == pid ? raw : -1;
    }
    return status;
}

// Compiles one unit of `shard` with `compiler` (`reference` adds -pedantic-errors), its outputs in `work` under
// `tag`, over stale outputs, and records the run.
static bool pairs_observe(const char* compiler, bool reference, const char* tag, const char* shard, const char* work, const PairUnit* unit, PairRun* run)
{
    char object[PAIRS_PATH_BYTES];
    char depfile[PAIRS_PATH_BYTES];
    char log[PAIRS_PATH_BYTES];
    snprintf(object, sizeof(object), "%s/%s-%s.o", work, tag, unit->file);
    snprintf(depfile, sizeof(depfile), "%s/%s-%s.d", work, tag, unit->file);
    snprintf(log, sizeof(log), "%s/%s-%s.log", work, tag, unit->file);
    bool ok = pairs_write_file(object, PAIRS_STALE_MARKER) && pairs_write_file(depfile, PAIRS_STALE_MARKER);
    char* argv[12];
    uint32_t n = 0u;
    argv[n++] = (char*)compiler;
    argv[n++] = "-std=c17";
    if (reference)
    {
        argv[n++] = "-pedantic-errors";
    }
    argv[n++] = "-c";
    argv[n++] = (char*)unit->file;
    argv[n++] = "-o";
    argv[n++] = object;
    argv[n++] = "-MD";
    argv[n++] = "-MF";
    argv[n++] = depfile;
    argv[n] = NULL;
    run->argv[0] = '\0';
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        size_t used = strlen(run->argv);
        snprintf(run->argv + used, sizeof(run->argv) - used, "%s%s", i == 0u ? "" : " ", argv[i]);
    }
    int status = ok ? pairs_spawn(argv, shard, log) : -1;
    ok = ok && status != -1;
    run->exit_code = ok && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    run->signal_number = ok && WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    run->stderr_text[0] = '\0';
    ok = ok && pairs_read_file(log, run->stderr_text, sizeof(run->stderr_text)) >= 0;
    run->object = pairs_output_state(object, true);
    run->depfile = pairs_output_state(depfile, false);
    if (!ok)
    {
        fprintf(stderr, "FAIL: could not run %s\n", run->argv);
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// The judge.

typedef enum PairDiagnostic
{
    PAIR_DIAGNOSTIC_PASS,
    PAIR_DIAGNOSTIC_MISSING,
    PAIR_DIAGNOSTIC_WRONG,
    PAIR_DIAGNOSTIC_CRASH,
    PAIR_DIAGNOSTIC_NONE,
} PairDiagnostic;

static const char* const pair_diagnostic_names[] = {
    [PAIR_DIAGNOSTIC_PASS] = "pass",
    [PAIR_DIAGNOSTIC_MISSING] = "missing",
    [PAIR_DIAGNOSTIC_WRONG] = "wrong",
    [PAIR_DIAGNOSTIC_CRASH] = "crash",
    [PAIR_DIAGNOSTIC_NONE] = "-",
};

typedef struct PairVerdict PairVerdict;
struct PairVerdict
{
    PairDiagnostic diagnostic;
    bool promise_kept;
    bool targeted;
    bool passed;
    uint32_t diagnostic_count;
    uint32_t reported_line;
    char reason[PAIRS_FIELD_BYTES];
    char message[PAIRS_FIELD_BYTES];
    char severity[PAIRS_FIELD_BYTES];
};

// A case-insensitive search.
static bool pairs_contains(const char* text, const char* token)
{
    bool found = false;
    size_t length = strlen(token);
    for (const char* cursor = text; !found && *cursor != '\0'; cursor += 1)
    {
        size_t i = 0u;
        while (i < length && cursor[i] != '\0' && tolower((unsigned char)cursor[i]) == tolower((unsigned char)token[i]))
        {
            i += 1u;
        }
        found = i == length;
    }
    return found;
}

// Blanks every word of `message` that is a path or holds the unit's file name, so that a token in a file or
// directory name does not count. A word is a run of characters that are not spaces, parentheses, quotes, commas or
// colons; a path word holds a '/'.
static void pairs_blank_paths(char* message, const char* name)
{
    char* cursor = message;
    while (*cursor != '\0')
    {
        size_t length = strcspn(cursor, " \t()'\"`,:");
        char saved = cursor[length];
        cursor[length] = '\0';
        bool path = strchr(cursor, '/') != NULL || (name[0] != '\0' && strstr(cursor, name) != NULL);
        cursor[length] = saved;
        if (path)
        {
            memset(cursor, ' ', length);
        }
        cursor += length;
        cursor += *cursor != '\0' ? 1 : 0;
    }
}

// Judges a run of `unit` against `promise`. A diagnostic is a line with "error:" or "warning:"; its message is what
// follows the first of those labels, and it names the token when the token is in the message once its paths and
// the unit's file name are blanked. Nothing before the label (a location, a program name) counts.
static PairVerdict pairs_judge(const PairUnit* unit, PairPromise promise, const PairRun* run)
{
    PairVerdict verdict;
    memset(&verdict, 0, sizeof(verdict));
    strcpy(verdict.severity, "-");
    strcpy(verdict.message, "-");
    const char* cursor = run->stderr_text;
    while (*cursor != '\0')
    {
        size_t length = strcspn(cursor, "\n");
        char line[PAIRS_TEXT_BYTES];
        size_t kept = length < sizeof(line) - 1u ? length : sizeof(line) - 1u;
        memcpy(line, cursor, kept);
        line[kept] = '\0';
        const char* error = strstr(line, "error:");
        const char* warning = strstr(line, "warning:");
        bool diagnostic = error != NULL || warning != NULL;
        bool is_error = error != NULL && (warning == NULL || error < warning);
        const char* label = is_error ? error : warning;
        verdict.diagnostic_count += diagnostic ? 1u : 0u;
        const char* text = diagnostic ? strchr(label, ':') + 1 : line + kept;
        while (*text == ' ')
        {
            text += 1;
        }
        char message[PAIRS_TEXT_BYTES];
        snprintf(message, sizeof(message), "%s", text);
        pairs_blank_paths(message, unit->file);
        bool names = diagnostic && pairs_contains(message, unit->token);
        if (names && !verdict.targeted)
        {
            verdict.targeted = true;
            bool fatal = is_error && error >= line + 6 && memcmp(error - 6, "fatal ", 6u) == 0;
            snprintf(verdict.severity, sizeof(verdict.severity), "%s", fatal ? "fatal error" : is_error ? "error" : "warning");
            snprintf(verdict.message, sizeof(verdict.message), "%s", text);
            // A location is `FILE:LINE:` before the severity.
            const char* at = strstr(line, unit->file);
            bool located = at != NULL && at < label && at[strlen(unit->file)] == ':';
            verdict.reported_line = located ? (uint32_t)strtoul(at + strlen(unit->file) + 1, NULL, 10) : 0u;
        }
        cursor += length;
        cursor += *cursor == '\n' ? 1 : 0;
    }
    bool exited = run->signal_number == 0 && run->exit_code >= 0;
    bool refused = exited && run->exit_code != 0;
    bool compiled = exited && run->exit_code == 0;
    if (unit->bad)
    {
        verdict.diagnostic = !exited ? PAIR_DIAGNOSTIC_CRASH : verdict.targeted ? PAIR_DIAGNOSTIC_PASS : verdict.diagnostic_count != 0u ? PAIR_DIAGNOSTIC_WRONG : PAIR_DIAGNOSTIC_MISSING;
    }
    else
    {
        verdict.diagnostic = PAIR_DIAGNOSTIC_NONE;
    }
    if (promise == PAIR_PROMISE_COMPILE)
    {
        verdict.promise_kept = compiled && run->object == PAIR_OUTPUT_FRESH && run->depfile == PAIR_OUTPUT_FRESH && !verdict.targeted;
        snprintf(verdict.reason, sizeof(verdict.reason), "%s", verdict.promise_kept ? "compiled" : !exited ? "crashed" : !compiled ? "rejected" : verdict.targeted ? "targeted diagnostic" : run->object != PAIR_OUTPUT_FRESH ? "no fresh object" : "no fresh depfile");
    }
    else
    {
        bool object_gone = run->object == PAIR_OUTPUT_ABSENT;
        bool depfile_gone = promise == PAIR_PROMISE_REFUSE_OBJECT || run->depfile == PAIR_OUTPUT_ABSENT;
        verdict.promise_kept = refused && object_gone && depfile_gone;
        snprintf(verdict.reason, sizeof(verdict.reason), "%s", verdict.promise_kept ? "refused" : !exited ? "crashed" : !refused ? "exit 0" : !object_gone ? "object left" : "depfile left");
    }
    verdict.passed = verdict.promise_kept && (!unit->bad || verdict.diagnostic == PAIR_DIAGNOSTIC_PASS);
    return verdict;
}

// A pair passes when both halves do: a diagnosed -bad half beside a rejected control fails it.
static bool pairs_pair_passes(const PairVerdict* bad, const PairVerdict* ok)
{
    return bad->passed && ok->passed;
}

// ---------------------------------------------------------------------------------------------------------------
// The self-test: each fault the checker exists to catch must fail the pair.

typedef struct PairSelfCase PairSelfCase;
struct PairSelfCase
{
    const char* name;
    bool bad;
    PairPromise promise;
    int exit_code;
    int signal_number;
    const char* stderr_text;
    PairOutput object;
    PairOutput depfile;
    PairDiagnostic diagnostic;
    bool passed;
};

static bool pairs_self_test(void)
{
    static const PairSelfCase cases[] = {
        { "missing diagnostic", true, PAIR_PROMISE_REFUSE_ALL, 0, 0, "", PAIR_OUTPUT_FRESH, PAIR_OUTPUT_FRESH, PAIR_DIAGNOSTIC_MISSING, false },
        { "rejected control", false, PAIR_PROMISE_COMPILE, 1, 0, "fatal error: wavefront compile failed (break-context-ok.c): syntax error\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_NONE, false },
        { "control naming the token", false, PAIR_PROMISE_COMPILE, 0, 0, "break-context-ok.c:6:9: warning: 'break' looks odd\n", PAIR_OUTPUT_FRESH, PAIR_OUTPUT_FRESH, PAIR_DIAGNOSTIC_NONE, false },
        { "wrong diagnostic", true, PAIR_PROMISE_REFUSE_ALL, 1, 0, "fatal error: wavefront compile failed (break-context-bad.c): undeclared identifier\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_WRONG, false },
        { "token only in the file name", true, PAIR_PROMISE_REFUSE_ALL, 1, 0, "break-context-bad.c:6:9: error: expected expression\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_WRONG, false },
        { "token only in a parent directory", true, PAIR_PROMISE_REFUSE_ALL, 1, 0, "fatal error: wavefront compile failed (/tmp/break/break-context-bad.c): expected expression\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_WRONG, false },
        { "token only in a located parent directory", true, PAIR_PROMISE_REFUSE_ALL, 1, 0, "/src/break/break-context-bad.c:6:9: error: expected expression\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_WRONG, false },
        { "token only in a relative directory", true, PAIR_PROMISE_REFUSE_ALL, 1, 0, "fatal error: cannot open break/x.h included from break-context-bad.c\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_WRONG, false },
        { "token only before the label", true, PAIR_PROMISE_REFUSE_ALL, 1, 0, "break: error: expected expression\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_WRONG, false },
        { "diagnostic beside a path with the token", true, PAIR_PROMISE_REFUSE_ALL, 1, 0, "fatal error: wavefront compile failed (/tmp/break/break-context-bad.c): 'break' outside a loop\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_PASS, true },
        { "stale object after refusal", true, PAIR_PROMISE_REFUSE_ALL, 1, 0, "error: 'break' outside a loop\n", PAIR_OUTPUT_STALE, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_PASS, false },
        { "depfile left after refusal", true, PAIR_PROMISE_REFUSE_ALL, 1, 0, "error: 'break' outside a loop\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_FRESH, PAIR_DIAGNOSTIC_PASS, false },
        { "warning that does not refuse", true, PAIR_PROMISE_REFUSE_ALL, 0, 0, "break-context-bad.c:6:9: warning: 'break' outside a loop\n", PAIR_OUTPUT_FRESH, PAIR_OUTPUT_FRESH, PAIR_DIAGNOSTIC_PASS, false },
        { "crash", true, PAIR_PROMISE_REFUSE_ALL, -1, 11, "error: 'break' outside a loop\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_CRASH, false },
        { "control over a stale object", false, PAIR_PROMISE_COMPILE, 0, 0, "", PAIR_OUTPUT_STALE, PAIR_OUTPUT_FRESH, PAIR_DIAGNOSTIC_NONE, false },
        { "refusal leaving clang's depfile", true, PAIR_PROMISE_REFUSE_OBJECT, 1, 0, "break-context-bad.c:6:9: error: 'break' statement not in loop or switch statement\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_FRESH, PAIR_DIAGNOSTIC_PASS, true },
        { "refused with the diagnostic", true, PAIR_PROMISE_REFUSE_ALL, 1, 0, "fatal error: wavefront compile failed (break-context-bad.c): 'break' outside a loop or switch\n", PAIR_OUTPUT_ABSENT, PAIR_OUTPUT_ABSENT, PAIR_DIAGNOSTIC_PASS, true },
        { "compiled control", false, PAIR_PROMISE_COMPILE, 0, 0, "", PAIR_OUTPUT_FRESH, PAIR_OUTPUT_FRESH, PAIR_DIAGNOSTIC_NONE, true },
    };
    bool ok = true;
    PairVerdict verdicts[sizeof(cases) / sizeof(cases[0])];
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        const PairSelfCase* test = &cases[i];
        PairUnit unit;
        memset(&unit, 0, sizeof(unit));
        strcpy(unit.token, "break");
        strcpy(unit.file, test->bad ? "break-context-bad.c" : "break-context-ok.c");
        unit.bad = test->bad;
        unit.line = test->bad ? 6u : 0u;
        static PairRun run;
        memset(&run, 0, sizeof(run));
        run.exit_code = test->exit_code;
        run.signal_number = test->signal_number;
        snprintf(run.stderr_text, sizeof(run.stderr_text), "%s", test->stderr_text);
        run.object = test->object;
        run.depfile = test->depfile;
        verdicts[i] = pairs_judge(&unit, test->promise, &run);
        PairVerdict verdict = verdicts[i];
        if (verdict.diagnostic != test->diagnostic || verdict.passed != test->passed)
        {
            fprintf(stderr, "FAIL: self-test '%s': diagnostic %s, %s; expected %s, %s\n", test->name, pair_diagnostic_names[verdict.diagnostic], verdict.passed ? "pass" : "fail", pair_diagnostic_names[test->diagnostic], test->passed ? "pass" : "fail");
            ok = false;
        }
    }
    // Pairs: "refused with the diagnostic" (16) beside "rejected control" (1) rejects both halves and fails; beside
    // "compiled control" (17) it passes; "missing diagnostic" (0) beside "compiled control" fails.
    bool both_rejected = pairs_pair_passes(&verdicts[16], &verdicts[1]);
    bool good = pairs_pair_passes(&verdicts[16], &verdicts[17]);
    bool silent = pairs_pair_passes(&verdicts[0], &verdicts[17]);
    if (both_rejected || !good || silent)
    {
        fprintf(stderr, "FAIL: self-test pairs: both halves rejected %s, both correct %s, silent acceptance %s\n", both_rejected ? "passes" : "fails", good ? "passes" : "fails", silent ? "passes" : "fails");
        ok = false;
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// The shard.

typedef struct PairScore PairScore;
struct PairScore
{
    uint32_t ids;
    uint32_t diagnostics;
    uint32_t promises_bad;
    uint32_t controls;
    uint32_t pairs;
    uint32_t located;
    uint32_t refused_controls;
};

static void pairs_tsv_field(FILE* report, const char* text, bool last)
{
    for (const char* cursor = text; *cursor != '\0'; cursor += 1)
    {
        bool escape = *cursor == '\t' || *cursor == '\n' || *cursor == '\\';
        if (escape)
        {
            fputs(*cursor == '\t' ? "\\t" : *cursor == '\n' ? "\\n" : "\\\\", report);
        }
        else
        {
            fputc(*cursor, report);
        }
    }
    fputc(last ? '\n' : '\t', report);
}

// Runs every unit through one compiler; its score; the runs go to `runs` by unit index.
static bool pairs_run_shard(const char* label, const char* compiler, bool reference, bool verbose, const char* shard, const char* work, const PairUnit* units, uint32_t count, FILE* report, PairScore* score, PairRun* runs)
{
    bool ok = true;
    memset(score, 0, sizeof(*score));
    PairVerdict verdicts[PAIRS_MAX_UNITS];
    for (uint32_t i = 0u; ok && i < count; i += 1u)
    {
        ok = pairs_observe(compiler, reference, label, shard, work, &units[i], &runs[i]);
        verdicts[i] = pairs_judge(&units[i], units[i].promise[reference ? 0 : 1], &runs[i]);
    }
    for (uint32_t i = 0u; ok && i < count; i += 1u)
    {
        const PairUnit* unit = &units[i];
        const PairVerdict* verdict = &verdicts[i];
        const PairRun* run = &runs[i];
        uint32_t other = i;
        for (uint32_t j = 0u; j < count; j += 1u)
        {
            other = j != i && strcmp(units[j].id, unit->id) == 0 ? j : other;
        }
        bool pair = unit->bad ? pairs_pair_passes(verdict, &verdicts[other]) : pairs_pair_passes(&verdicts[other], verdict);
        if (unit->bad)
        {
            score->ids += 1u;
            score->diagnostics += verdict->diagnostic == PAIR_DIAGNOSTIC_PASS ? 1u : 0u;
            score->promises_bad += verdict->promise_kept ? 1u : 0u;
            score->pairs += pair ? 1u : 0u;
            score->located += verdict->targeted && verdict->reported_line == unit->line ? 1u : 0u;
        }
        else
        {
            score->controls += verdict->passed ? 1u : 0u;
        }
        char location[64];
        if (!unit->bad)
        {
            snprintf(location, sizeof(location), "-");
        }
        else if (!verdict->targeted)
        {
            snprintf(location, sizeof(location), "none");
        }
        else if (verdict->reported_line == 0u)
        {
            snprintf(location, sizeof(location), "no location (expected %u)", unit->line);
        }
        else
        {
            snprintf(location, sizeof(location), "%s %u (expected %u)", verdict->reported_line == unit->line ? "same" : "other", verdict->reported_line, unit->line);
        }
        char exit_text[64];
        snprintf(exit_text, sizeof(exit_text), run->signal_number != 0 ? "signal %d" : "%d", run->signal_number != 0 ? run->signal_number : run->exit_code);
        if (verbose)
        {
            printf("  %-12s %-24s exit %-9s diagnostic %-7s %-7s (%s), object %s, depfile %s, location %s\n", label, unit->file, exit_text, pair_diagnostic_names[verdict->diagnostic], verdict->passed ? "PASS" : "FAIL", verdict->reason, pair_output_names[run->object], pair_output_names[run->depfile], location);
        }
        if (report != NULL)
        {
            char count_text[32];
            snprintf(count_text, sizeof(count_text), "%u", verdict->diagnostic_count);
            pairs_tsv_field(report, label, false);
            pairs_tsv_field(report, unit->id, false);
            pairs_tsv_field(report, unit->half, false);
            pairs_tsv_field(report, unit->clause, false);
            pairs_tsv_field(report, run->argv, false);
            pairs_tsv_field(report, exit_text, false);
            pairs_tsv_field(report, pair_diagnostic_names[verdict->diagnostic], false);
            pairs_tsv_field(report, verdict->reason, false);
            pairs_tsv_field(report, verdict->passed ? "pass" : "fail", false);
            pairs_tsv_field(report, pair ? "pass" : "fail", false);
            pairs_tsv_field(report, pair_output_names[run->object], false);
            pairs_tsv_field(report, pair_output_names[run->depfile], false);
            pairs_tsv_field(report, location, false);
            pairs_tsv_field(report, verdict->severity, false);
            pairs_tsv_field(report, verdict->message, false);
            pairs_tsv_field(report, count_text, false);
            pairs_tsv_field(report, run->stderr_text, true);
        }
    }
    return ok;
}

static bool pairs_copy_path(char* destination, const char* source)
{
    bool fits = strlen(source) < PAIRS_PATH_BYTES;
    if (fits)
    {
        strcpy(destination, source);
    }
    return fits;
}

static void pairs_print_score(const char* label, const PairScore* score)
{
    printf("c17-diag-01 %s: diagnostics %u/%u, refusals %u/%u, controls %u/%u, pairs %u/%u, location parity %u/%u\n", label, score->diagnostics, score->ids, score->promises_bad, score->ids, score->controls, score->ids, score->pairs, score->ids, score->located, score->ids);
}

int main(int argc, char** argv)
{
    int status = 1;
    static PairUnit units[PAIRS_MAX_UNITS];
    static PairRun reference_runs[PAIRS_MAX_UNITS];
    static PairRun candidate_runs[PAIRS_MAX_UNITS];
    static PairRun true_runs[PAIRS_MAX_UNITS];
    if (argc != 5 && argc != 6)
    {
        fprintf(stderr, "usage: check_pairs SHARD_DIR WORK_DIR CLANG CANDIDATE [REPORT]\n");
    }
    else
    {
        // The compilers run in the shard's directory, so the work directory and a compiler named by a relative path
        // are made absolute; a bare name is looked up on PATH.
        static char shard[PAIRS_PATH_BYTES];
        static char work[PAIRS_PATH_BYTES];
        static char reference_compiler[PAIRS_PATH_BYTES];
        static char candidate_compiler[PAIRS_PATH_BYTES];
        bool ok = realpath(argv[1], shard) != NULL && realpath(argv[2], work) != NULL;
        ok = ok && (strchr(argv[3], '/') == NULL ? pairs_copy_path(reference_compiler, argv[3]) : realpath(argv[3], reference_compiler) != NULL);
        ok = ok && (strchr(argv[4], '/') == NULL ? pairs_copy_path(candidate_compiler, argv[4]) : realpath(argv[4], candidate_compiler) != NULL);
        if (!ok)
        {
            fprintf(stderr, "FAIL: no directory %s or %s, or no compiler %s or %s\n", argv[1], argv[2], argv[3], argv[4]);
        }
        bool self_ok = pairs_self_test();
        printf("self-test (missing diagnostic, rejected control, wrong diagnostic, token in a file or directory name, stale outputs, a warning that does not refuse, crash): %s\n", self_ok ? "PASS" : "FAIL");
        ok = self_ok && ok;
        uint32_t count = ok ? pairs_read_manifest(shard, units) : 0u;
        ok = count != 0u;
        FILE* report = NULL;
        if (ok && argc == 6)
        {
            report = fopen(argv[5], "w");
            ok = report != NULL;
            if (report != NULL)
            {
                fputs("compiler\tid\thalf\tclause\targv\texit\tdiagnostic\treason\tunit\tpair\tobject\tdepfile\tlocation\tseverity\tmessage\tdiagnostics\tstderr\n", report);
            }
        }
        // The reference must pass every pair at the manifest's lines, or the shard is wrong.
        PairScore reference;
        ok = ok && pairs_run_shard("clang", reference_compiler, true, true, shard, work, units, count, report, &reference, reference_runs);
        if (ok)
        {
            pairs_print_score("clang", &reference);
            bool shard_ok = reference.pairs == reference.ids && reference.located == reference.ids;
            if (!shard_ok)
            {
                fprintf(stderr, "FAIL: the reference does not pass every pair at the manifest's lines; the shard is wrong\n");
            }
            ok = shard_ok;
        }
        // `true` exits 0 with no output: every diagnostic must read missing and every control must fail.
        PairScore always_true;
        ok = ok && pairs_run_shard("true", "true", false, false, shard, work, units, count, NULL, &always_true, true_runs);
        if (ok)
        {
            bool caught = always_true.diagnostics == 0u && always_true.controls == 0u && always_true.pairs == 0u;
            printf("c17-diag-01 true (control candidate): %s\n", caught ? "every diagnostic missing and every control failed, as it must" : "FAIL");
            ok = caught;
        }
        PairScore candidate;
        ok = ok && pairs_run_shard("buster-cc", candidate_compiler, false, true, shard, work, units, count, report, &candidate, candidate_runs);
        if (ok)
        {
            pairs_print_score("buster-cc", &candidate);
            ok = candidate.ids == PAIRS_IDS && candidate.pairs == candidate.ids && candidate.located == candidate.ids;
            if (!ok)
            {
                fprintf(stderr, "FAIL: buster-cc does not pass every pair at the manifest's lines, or there are not %u pairs\n", PAIRS_IDS);
            }
        }
        if (report != NULL)
        {
            ok = fclose(report) == 0 && ok;
        }
        status = ok ? 0 : 1;
    }
    return status;
}
