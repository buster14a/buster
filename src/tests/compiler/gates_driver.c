// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The fixture suites of the drivers' command line (#5301, #5324, #5992), against clang where it decides, which
// tests/compiler/gates_fixtures.c includes: `options` (sections 2 to 5) and `driver` (6 to 14). Both take EXTRA, a
// buster-wf, and find buster-opt beside BUSTER_WF_CC. They write their units in the temporary directory, where every
// command runs:
// a path here is relative to it.

// ---------------------------------------------------------------------------
// 1. Commands and files in the temporary directory
// ---------------------------------------------------------------------------

#define BUSTER_WF_DR_ARGS 128u

// The absolute path of a file of the temporary directory, in one of 16 buffers used in turn.
__attribute__((format(printf, 2, 3))) static const char* wf_dr_at(const WfFx* fx, const char* format, ...)
{
    static char paths[16][BUSTER_WF_FX_PATH];
    static uint32_t next;
    char* const path = paths[next % 16u];
    next += 1u;
    va_list args;
    const int n = snprintf(path, BUSTER_WF_FX_PATH, "%s/", fx->out);
    va_start(args, format);
    vsnprintf(path + n, BUSTER_WF_FX_PATH - (size_t)n, format, args);
    va_end(args);
    return path;
}

static const char* wf_dr_name(const char* program)
{
    const char* const slash = strrchr(program, '/');
    return slash != NULL ? slash + 1 : program;
}

// Runs PROGRAM in the directory DIR with the arguments that the text splits into at its spaces; 'a b' is one argument, and
// nothing else is special. Its input is IN, its output OUT (where they aren't NULL), and ENV_KV overrides environment variables.
static int wf_dr_exec_env(const WfFx* fx, const char* program, const char* dir, const char* in, const char* out, char* text,
                          const char* const* env_kv, uint32_t env_cnt)
{
    const char* argv[BUSTER_WF_DR_ARGS + 2u];
    uint32_t n = 0u;
    char* c = text;
    argv[n++] = program;
    while (*c != '\0' && n <= BUSTER_WF_DR_ARGS)
    {
        if (*c == ' ')
        {
            c += 1;
        }
        else
        {
            const char end = *c == '\'' ? '\'' : ' ';
            c += end == '\'' ? 1 : 0;
            argv[n++] = c;
            while (*c != '\0' && *c != end)
            {
                c += 1;
            }
            if (*c != '\0')
            {
                *c = '\0';
                c += 1;
            }
        }
    }
    argv[n] = NULL;
    return wf_run_proc((char* const*)argv, wf_dr_at(fx, "%s", dir), in, out != NULL ? out : fx->log, fx->log, env_kv, env_cnt, BUSTER_WF_FX_TIMEOUT);
}

static int wf_dr_exec(const WfFx* fx, const char* program, const char* dir, const char* in, const char* out, char* text)
{
    return wf_dr_exec_env(fx, program, dir, in, out, text, NULL, 0u);
}

__attribute__((format(printf, 7, 8))) static bool wf_dr_need_env(WfFx* fx, const char* what, const char* program, const char* dir,
                                                                 const char* const* env_kv, uint32_t env_cnt, const char* format, ...)
{
    char text[16384], label[512];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    snprintf(label, sizeof(label), "%s, %s", wf_dr_name(program), what);
    return wf_fx_need(fx, wf_dr_exec_env(fx, program, dir, NULL, NULL, text, env_kv, env_cnt), label);
}

__attribute__((format(printf, 7, 8))) static void wf_dr_refuse_env(WfFx* fx, const char* message, const char* program, const char* dir,
                                                                   const char* const* env_kv, uint32_t env_cnt, const char* format, ...)
{
    char text[16384], shown[256];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    snprintf(shown, sizeof(shown), "%s", text);
    const int rc = wf_dr_exec_env(fx, program, dir, NULL, NULL, text, env_kv, env_cnt);
    if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, message))
    {
        wf_fx_fail(fx, "%s %s: not refused with \"%s\" (exit %d):", wf_dr_name(program), shown, message, rc);
        wf_fx_print_file(fx->log);
    }
}

static void wf_dr_set_mtime(WfFx* fx, const char* path, int64_t sec)
{
    const struct timespec ts[2] = { { .tv_sec = (time_t)sec }, { .tv_sec = (time_t)sec } };
    wf_fx_need(fx, utimensat(AT_FDCWD, wf_dr_at(fx, "%s", path), ts, 0) == 0 ? 0 : 1, path);
}

__attribute__((format(printf, 4, 5))) static int wf_dr_run(const WfFx* fx, const char* program, const char* dir, const char* format, ...)
{
    char text[16384];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    return wf_dr_exec(fx, program, dir, NULL, NULL, text);
}

// Runs PROGRAM as wf_dr_run does; it must succeed, or WHAT and the log are reported.
__attribute__((format(printf, 5, 6))) static bool wf_dr_need(WfFx* fx, const char* what, const char* program, const char* dir, const char* format, ...)
{
    char text[16384], label[512];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    snprintf(label, sizeof(label), "%s, %s", wf_dr_name(program), what);
    return wf_fx_need(fx, wf_dr_exec(fx, program, dir, NULL, NULL, text), label);
}

// Runs PROGRAM as wf_dr_run does; it must refuse, with MESSAGE in the log.
__attribute__((format(printf, 5, 6))) static void wf_dr_refuse(WfFx* fx, const char* message, const char* program, const char* dir, const char* format, ...)
{
    char text[16384], shown[256];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    snprintf(shown, sizeof(shown), "%s", text);
    const int rc = wf_dr_exec(fx, program, dir, NULL, NULL, text);
    if (!wf_fx_exited_refusing(rc) || !wf_file_has(fx->log, message))
    {
        wf_fx_fail(fx, "%s %s: not refused with \"%s\" (exit %d):", wf_dr_name(program), shown, message, rc);
        wf_fx_print_file(fx->log);
    }
}

static bool wf_dr_exists(const WfFx* fx, const char* path)
{
    struct stat st;
    return lstat(wf_dr_at(fx, "%s", path), &st) == 0;
}

static bool wf_dr_filled(const WfFx* fx, const char* path)
{
    struct stat st;
    return stat(wf_dr_at(fx, "%s", path), &st) == 0 && st.st_size > 0;
}

static void wf_dr_need_filled(WfFx* fx, const char* program, const char* path)
{
    if (!wf_dr_filled(fx, path))
    {
        wf_fx_fail(fx, "%s did not write %s", wf_dr_name(program), path);
    }
}

static void wf_dr_need_absent(WfFx* fx, const char* what, const char* path)
{
    if (wf_dr_exists(fx, path))
    {
        wf_fx_fail(fx, "%s: %s is there", what, path);
    }
}

static void wf_dr_remove(const WfFx* fx, const char* path)
{
    (void)nftw(wf_dr_at(fx, "%s", path), wf_fx_remove_entry, 16, FTW_DEPTH | FTW_PHYS);
}

static void wf_dr_mkdir(WfFx* fx, const char* path)
{
    wf_fx_need(fx, wf_mkdir_p(wf_dr_at(fx, "%s", path)) ? 0 : 1, path);
}

static void wf_dr_fresh(WfFx* fx, const char* path)
{
    wf_dr_remove(fx, path);
    wf_dr_mkdir(fx, path);
}

static void wf_dr_write(WfFx* fx, const char* path, const char* text)
{
    wf_fx_need(fx, wf_write_text(wf_dr_at(fx, "%s", path), text) ? 0 : 1, path);
}

// A file whose text differs by unit.
__attribute__((format(printf, 3, 4))) static void wf_dr_writef(WfFx* fx, const char* path, const char* format, ...)
{
    char text[4096];
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    wf_fx_need(fx, n >= 0 && n < (int)sizeof(text) ? 0 : 1, path);
    wf_dr_write(fx, path, text);
}

// A file of BEFORE, COUNT times the byte FILL, and AFTER.
static void wf_dr_write_filled(WfFx* fx, const char* path, const char* before, char fill, uint32_t count, const char* after)
{
    FILE* const fp = fopen(wf_dr_at(fx, "%s", path), "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        fputs(before, fp);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            fputc(fill, fp);
        }
        fputs(after, fp);
        ok = fclose(fp) == 0;
    }
    wf_fx_need(fx, ok ? 0 : 1, path);
}

typedef struct WfDrFile WfDrFile;
struct WfDrFile
{
    const char* path;
    const char* text;
};

// Writes the files, and the directories that hold them.
static void wf_dr_write_files(WfFx* fx, const WfDrFile* files, uint32_t count)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const char* const slash = strrchr(files[i].path, '/');
        if (slash != NULL)
        {
            char dir[256];
            snprintf(dir, sizeof(dir), "%.*s", (int)(slash - files[i].path), files[i].path);
            wf_dr_mkdir(fx, dir);
        }
        wf_dr_write(fx, files[i].path, files[i].text);
    }
}

static bool wf_dr_same(WfFx* fx, const char* program, const char* what, const char* want, const char* got)
{
    const bool same = wf_files_equal(wf_dr_at(fx, "%s", want), wf_dr_at(fx, "%s", got));
    if (!same)
    {
        wf_fx_fail(fx, "%s, %s: %s and %s differ", wf_dr_name(program), what, want, got);
    }
    return same;
}

static bool wf_dr_text_is(const WfFx* fx, const char* path, const char* text)
{
    char got[4096];
    FILE* const fp = fopen(wf_dr_at(fx, "%s", path), "rb");
    const size_t n = fp != NULL ? fread(got, 1u, sizeof(got), fp) : 0u;
    if (fp != NULL)
    {
        fclose(fp);
    }
    return fp != NULL && n == strlen(text) && memcmp(got, text, n) == 0;
}

static void wf_dr_need_text(WfFx* fx, const char* program, const char* path, const char* text)
{
    if (!wf_dr_text_is(fx, path, text))
    {
        wf_fx_fail(fx, "%s: %s is not\n%s---\nbut", wf_dr_name(program), path, text);
        wf_fx_print_file(wf_dr_at(fx, "%s", path));
    }
}

// In the batch whose --demand-stats line is in the log, a header's declaration must have waited for a unit that names it.
static void wf_dr_need_waited(WfFx* fx, const char* program, const char* what)
{
    if (!wf_fx_waited(fx))
    {
        wf_fx_fail(fx, "%s, %s: no declaration waited:", wf_dr_name(program), what);
        wf_fx_print_file(fx->log);
    }
}

// Links OBJECT with main.o, whose main prints get(), and returns what it prints: "no link", or "exit N" where it fails.
static const char* wf_dr_linked(const WfFx* fx, const char* object)
{
    static char values[4][64];
    static uint32_t next;
    char* const value = values[next % 4u];
    next += 1u;
    snprintf(value, sizeof(values[0]), "no link");
    if (wf_dr_run(fx, fx->clang, "", "main.o '%s' -o run/v", object) == 0)
    {
        char none[1] = "";
        const char* const out = wf_dr_at(fx, "run/v.txt");
        const int rc = wf_dr_exec(fx, wf_dr_at(fx, "run/v"), "", NULL, out, none);
        FILE* const fp = rc == 0 ? fopen(out, "r") : NULL;
        if (fp == NULL || fscanf(fp, "%63s", value) != 1)
        {
            snprintf(value, sizeof(values[0]), "exit %d", rc);
        }
        if (fp != NULL)
        {
            fclose(fp);
        }
    }
    return value;
}

// get()'s value from the unit that PROGRAM compiles with the arguments, "-" where it refuses them.
static const char* wf_dr_value(const WfFx* fx, const char* program, const char* arguments)
{
    static char crashed[32];
    const char* value = "-";
    (void)unlink(wf_dr_at(fx, "run/v.o"));
    const int rc = wf_dr_run(fx, program, "", "-c %s -o run/v.o", arguments);
    if (rc == 0)
    {
        value = wf_dr_linked(fx, "run/v.o");
    }
    else if (!wf_fx_exited_refusing(rc))
    {
        snprintf(crashed, sizeof(crashed), "exit %d", rc);
        value = crashed;
    }
    return value;
}

// Whether a value is a number that a program printed, not a refusal, a failed link or an exit.
static bool wf_dr_is_number(const char* value)
{
    const char* const digits = value[0] == '-' ? value + 1 : value;
    return digits[0] != '\0' && strspn(digits, "0123456789") == strlen(digits);
}

// Both drivers' values must be clang's, which must be a number, and EXPECTED where that isn't NULL: two builds that fail alike
// show nothing.
static void wf_dr_same_value(WfFx* fx, const char* arguments, const char* expected)
{
    const char* const drivers[2] = { fx->cc, fx->extra };
    char want[64];
    snprintf(want, sizeof(want), "%s", wf_dr_value(fx, fx->clang, arguments));
    const bool reference = wf_dr_is_number(want) && (expected == NULL || strcmp(want, expected) == 0);
    if (!reference)
    {
        wf_fx_fail(fx, "clang %s: value %s, not %s", arguments, want, expected != NULL ? expected : "a number");
    }
    for (uint32_t d = 0u; d < 2u && reference; d += 1u)
    {
        const char* const got = wf_dr_value(fx, drivers[d], arguments);
        if (strcmp(got, want) != 0)
        {
            wf_fx_fail(fx, "%s %s: value %s, clang's %s", wf_dr_name(drivers[d]), arguments, got, want);
        }
    }
}

// The comparison's control: a unit without get(), which no build links, must fail.
static void wf_dr_value_control(WfFx* fx)
{
    WfFx control = *fx;
    control.bad = 0u;
    control.quiet = true;
    wf_dr_write(fx, "nolink.c", "int other(void) { return 5; }\n");
    const bool compiles = wf_dr_need(fx, "the control", fx->clang, "", "-c nolink.c -o nolink.o") && wf_dr_need(fx, "the control", fx->cc, "", "-c nolink.c -o nolink.o");
    const bool unlinked = strcmp(wf_dr_value(fx, fx->cc, "nolink.c"), "no link") == 0;
    wf_dr_same_value(&control, "nolink.c", NULL);
    if (!compiles || !unlinked || control.bad != 1u)
    {
        wf_fx_fail(fx, "the value comparison's control: a unit that no build links must fail once, not %u times", control.bad);
    }
}

static void wf_dr_need_linked(WfFx* fx, const char* program, const char* object, const char* want)
{
    const char* const got = wf_dr_linked(fx, object);
    if (strcmp(got, want) != 0)
    {
        wf_fx_fail(fx, "%s: %s gives %s, not %s", wf_dr_name(program), object, got, want);
    }
}

// The files that a depfile written by a command in DIR lists, through realpath: clang names its resource directory through a
// symbolic link. Clang's builtin headers (stddef.h, stdarg.h, ...) are compared by name: the engine takes them from the
// system's /usr/lib/clang/N/include, and the oracle clang from its own resource directory, which differs where the
// oracle is a staged toolchain (the 9700X's).
static WfFxLines wf_dr_files(const WfFx* fx, const char* dir, const char* depfile)
{
    WfFxLines lines = { 0 };
    FILE* const fp = fopen(wf_dr_at(fx, "%s/%s", dir, depfile), "r");
    lines.ok = fp != NULL;
    if (fp != NULL)
    {
        char word[PATH_MAX];
        while (fscanf(fp, "%4095s", word) == 1)
        {
            const size_t n = strlen(word);
            if (strcmp(word, "\\") != 0 && word[n - 1u] != ':')
            {
                char real[PATH_MAX];
                const char* path = word[0] == '/' ? word : wf_dr_at(fx, "%s/%s", dir, word);
                path = realpath(path, real) != NULL ? real : word;
                const char* const builtin = strstr(path, "/lib/clang/");
                const char* const name = builtin != NULL ? strstr(builtin, "/include/") : NULL;
                wf_fx_add(&lines, "%s%s", name != NULL ? "<clang builtin>" : "", name != NULL ? name + strlen("/include") : path);
            }
        }
        fclose(fp);
    }
    wf_fx_sort(&lines);
    uint32_t kept = 0u;
    for (uint32_t i = 0u; i < lines.count; i += 1u)
    {
        if (kept > 0u && strcmp(lines.line[kept - 1u], lines.line[i]) == 0)
        {
            free(lines.line[i]);
        }
        else
        {
            lines.line[kept] = lines.line[i];
            kept += 1u;
        }
    }
    lines.count = kept;
    return lines;
}

// Clang ran in the temporary directory itself, PROGRAM in DIR.
static void wf_dr_same_files(WfFx* fx, const char* program, const char* what, const char* clang_depfile, const char* dir, const char* depfile)
{
    WfFxLines want = wf_dr_files(fx, ".", clang_depfile);
    WfFxLines got = wf_dr_files(fx, dir, depfile);
    if (want.count == 0u || !wf_fx_same_lines(&want, &got, false))
    {
        wf_fx_fail(fx, "%s, %s: %s/%s lists other files than clang's %s (clang <, wavefront >):", wf_dr_name(program), what, dir, depfile, clang_depfile);
        (void)wf_fx_same_lines(&want, &got, true);
    }
    wf_fx_free(&want);
    wf_fx_free(&got);
}

// What both suites use: t.c, and main.o, whose main prints get().
static bool wf_dr_start(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "t.c", "int get(void) { return 5; }\n" },
        { "m.h", "#define M 1\n" },
        { "main.c", "#include <stdio.h>\nint get(void);\nint main(void) { printf(\"%d\\n\", get()); return 0; }\n" },
    };
    char wf[PATH_MAX];
    bool ok = wf_fx_program(fx->extra, wf) && wf[0] != '\0';
    if (ok)
    {
        snprintf(fx->extra, sizeof(fx->extra), "%s", wf);
        wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
        wf_dr_mkdir(fx, "run");
        ok = wf_dr_need(fx, "main.c", fx->clang, "", "-c main.c -o main.o");
        wf_dr_value_control(fx);
    }
    else
    {
        wf_fx_fail(fx, "this suite needs EXTRA, a buster-wf");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 2. options: rejected options, and outputs that are inputs
// ---------------------------------------------------------------------------

// Removes the directory's object files, and returns how many there were.
static uint32_t wf_dr_take_objects(const WfFx* fx, const char* dir)
{
    uint32_t count = 0u;
    DIR* const d = opendir(wf_dr_at(fx, "%s", dir));
    if (d != NULL)
    {
        for (const struct dirent* entry = readdir(d); entry != NULL; entry = readdir(d))
        {
            const size_t n = strlen(entry->d_name);
            if (n > 2u && strcmp(entry->d_name + n - 2u, ".o") == 0)
            {
                (void)unlink(wf_dr_at(fx, "%s/%s", dir, entry->d_name));
                count += 1u;
            }
        }
        closedir(d);
    }
    return count;
}

// Each, separate and joined, with and without -o, exits non-zero, names the option and writes no object. Operands are files
// that exist, so taking one for an input would compile it.
static void wf_dr_rejected(WfFx* fx)
{
    // An option, and its operand after a space.
    static const char* const options[] = {
        "-E", "-S", "-M", "-MM", "-MG", "-m32", "-mx32", "-mno-red-zone", "-funsigned-char", "-fno-signed-char", "-fshort-enums", "-fshort-wchar",
        "-fpack-struct", "-fpack-struct=4", "-fPIC", "-fpic", "-fcommon", "-ffast-math", "-Ofast", "-std=", "-std=c95", "-std=gnu95",
        "-std=iso9899:2023", "-std=c2y", "-std=gnu2y", "-std=c++17", "-std=bogus", "-Wp,-MD,x.d", "-Wa,--noexecstack", "-I-", "-x c++", "-xc++",
        "-imacros m.h", "-imacrosm.h", "-isysroot A", "-isysrootA", "--sysroot A", "--sysroot=A", "-iprefix A", "-iprefixA", "-iwithprefix A",
        "-iwithprefixA", "-iwithprefixbefore A", "-isystem-after A", "-include-pch m.h", "-Xclang m.h", "-Xpreprocessor m.h", "-Xassembler m.h",
        "-Xlinker m.h", "-MJ m.h", "-MJm.h", "-target m.h", "--target=x86_64", "--param m.h", "--param=max=1", "-L A", "-lm", "-",
    };
    static const char* const bad_stds[] = {
        "-std=", "-std=c95", "-std=gnu95", "-std=iso9899:2023", "-std=c2y", "-std=gnu2y", "-std=c++17", "-std=bogus",
    };
    static const char* const mixed_bad_stds[3][2] = {
        { "-std=c23 -std=bogus", "'-std=bogus'" },
        { "-std=bogus -std=c17", "'-std=bogus'" },
        { "-ansi -std=c2y", "'-std=c2y'" },
    };
    static const char* const operands[] = { "-I", "-D", "-U", "-include", "-iquote", "-isystem", "-idirafter", "-MF", "-MT", "-MQ", "-x" };
    const char* const drivers[2] = { fx->cc, fx->extra };
    char opt_driver[BUSTER_WF_FX_PATH], named[128];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    wf_dr_mkdir(fx, "rej/A");
    wf_dr_write(fx, "rej/t.c", "int get(void) { return 5; }\n");
    wf_dr_write(fx, "rej/m.h", "#define M 1\n");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(options); i += 1u)
    {
        snprintf(named, sizeof(named), "'%.*s'", (int)strcspn(options[i], " "), options[i]);
        for (uint32_t d = 0u; d < 4u; d += 1u)
        {
            wf_dr_refuse(fx, named, drivers[d / 2u], "rej", "-c %s%s t.c", options[i], d % 2u == 0u ? " -o o.o" : "");
            if (wf_dr_take_objects(fx, "rej") != 0u)
            {
                wf_fx_fail(fx, "%s wrote an object for the rejected %s", wf_dr_name(drivers[d / 2u]), options[i]);
            }
        }
    }
    // Unknown and experimental C2Y standards stay rejected in buster-opt -O2 as well, including when mixed with valid modes (#6740).
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(bad_stds); i += 1u)
    {
        snprintf(named, sizeof(named), "'%s'", bad_stds[i]);
        wf_dr_refuse(fx, named, opt_driver, "rej", "-O2 -c %s -o o.o t.c", bad_stds[i]);
        if (wf_dr_take_objects(fx, "rej") != 0u)
        {
            wf_fx_fail(fx, "buster-opt -O2 wrote an object for the rejected %s", bad_stds[i]);
        }
    }
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(mixed_bad_stds); i += 1u)
    {
        const char* const all_drivers[3] = { fx->cc, fx->extra, opt_driver };
        for (uint32_t d = 0u; d < 3u; d += 1u)
        {
            wf_dr_refuse(fx, mixed_bad_stds[i][1], all_drivers[d], "rej", "%s -c %s -o o.o t.c", d == 2u ? "-O2" : "", mixed_bad_stds[i][0]);
            if (wf_dr_take_objects(fx, "rej") != 0u)
            {
                wf_fx_fail(fx, "%s wrote an object for the rejected %s", wf_dr_name(all_drivers[d]), mixed_bad_stds[i][0]);
            }
        }
    }
    // The removed header cache on disk (#5825) is an unknown option to all three drivers.
    for (uint32_t d = 0u; d < 6u; d += 1u)
    {
        const char* const driver = d / 2u == 2u ? opt_driver : drivers[d / 2u];
        const char* const option = d % 2u == 0u ? "--hdr-cache" : "--no-hdr-cache";
        snprintf(named, sizeof(named), "unsupported option '%s'", option);
        wf_dr_refuse(fx, named, driver, "rej", "%s%s -c t.c -o o.o", option, d % 2u == 0u ? " hc" : "");
        if (wf_dr_take_objects(fx, "rej") != 0u || wf_dr_exists(fx, "rej/hc"))
        {
            wf_fx_fail(fx, "%s wrote a file for the rejected %s", wf_dr_name(driver), option);
        }
    }
    // Options without their operand.
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        wf_dr_refuse(fx, "", drivers[d], "", "-c t.c -o");
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(operands); i += 1u)
        {
            snprintf(named, sizeof(named), "'%s'", operands[i]);
            wf_dr_refuse(fx, named, drivers[d], "", "-c t.c %s", operands[i]);
        }
    }
}

// A command line that has an output, named or by default, where one of its inputs is.
typedef struct WfDrOwn WfDrOwn;
struct WfDrOwn
{
    const char* arguments;
    const char* input; // that input, in own/
    const char* alias; // another name of it, or the same
    bool symbolic;     // the alias is a symbolic link, not a hard one
    bool dep;          // the depfile is what would replace it, not the object
};

// No output takes an input's place, by whatever name. The unit fails, and the input stays as it is: its object or depfile would
// be written over the source, and a failed compile would delete it. The sources include three .c files, by which the drivers
// take them for unity builds: they write the objects of those through a mapping if the file system is tmpfs.
static void wf_dr_own_source(WfFx* fx)
{
    static const char* const sources[2] = {
        "#include \"part.c\"\n#include \"part.c\"\n#include \"part.c\"\nint get(void) { return 5; }\n",
        "#include \"part.c\"\n#include \"part.c\"\n#include \"part.c\"\nint get(void) { return missing; }\n",
    };
    static const WfDrOwn forms[] = {
        { "-c own.c -o own.c", "own/own.c", "own/own.c", false, false },
        { "-c own.c -o ./own.c", "own/own.c", "own/own.c", false, false },
        { "-c own.o -o own.o", "own/own.o", "own/own.o", false, false },
        { "-c own.c -o alias", "own/own.c", "own/alias", true, false },
        { "-c own.c -o alias.o", "own/own.c", "own/alias.o", true, false },
        { "-c own.c -o alias.o", "own/own.c", "own/alias.o", false, false },
        { "-c own.c", "own/own.c", "own/own.o", true, false },
        { "-c own.c", "own/own.c", "own/own.o", false, false },
        { "-c alias.c -o own.o", "own/own.o", "own/alias.c", true, false },
        { "-c own.c -o new.o -MD -MF own.c", "own/own.c", "own/own.c", false, true },
        { "-c own.c -o new.o -MMD -MF alias.d", "own/own.c", "own/alias.d", true, true },
        { "-c own.c -o new.o -MMD -MF alias.d", "own/own.c", "own/alias.d", false, true },
        { "-x c -c own.d -o own.o -MD", "own/own.d", "own/own.d", false, true },
        { "-c own.c -MD", "own/own.c", "own/own.d", false, true },
        // Several inputs, where the output of one unit is the input of another.
        { "-x c -c other.c other.o", "own/other.o", "own/other.o", false, false },
        { "-x c -c other.c other.d -MD", "own/other.d", "own/other.d", false, true },
        { "-c other.c own.c", "own/own.c", "own/other.o", true, false },
        { "-c other.c own.c", "own/own.c", "own/other.o", false, false },
        { "-c other.c own.c -MD", "own/own.c", "own/other.d", true, true },
        { "-c own.c other.c -MD", "own/own.c", "own/other.d", false, true },
        { "-c other.c own.c", "own/own.c", "own/own.o", false, false },
        { "-c own.c other.c", "own/other.o", "own/own.c", true, false },
        { "-c own.c other.c -MD", "own/other.d", "own/own.c", true, true },
    };
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    for (uint32_t i = 0u; i < 2u * 3u * BUSTER_WF_FX_COUNT(forms); i += 1u)
    {
        const WfDrOwn* const f = &forms[i / 6u];
        const char* const driver = drivers[i / 2u % 3u];
        const char* const source = sources[i % 2u];
        // For the invalid source either the compile or an earlier unit's output check can fail first.
        const char* const refusal = i % 2u != 0u ? "error: " : f->dep ? "the depfile is an input file" : "the output file is an input file";
        wf_dr_fresh(fx, "own");
        wf_dr_write(fx, "own/part.c", "// nothing\n");
        wf_dr_write(fx, "own/other.c", "int other(void) { return 6; }\n");
        wf_dr_write(fx, f->input, source);
        if (strcmp(f->alias, f->input) != 0)
        {
            const char* const alias = wf_dr_at(fx, "%s", f->alias);
            wf_fx_need(fx, f->symbolic ? symlink(wf_dr_name(f->input), alias) : link(wf_dr_at(fx, "%s", f->input), alias), "another name of the input");
        }
        wf_dr_refuse(fx, refusal, driver, "own", "%s", f->arguments);
        wf_dr_need_text(fx, driver, f->input, source);
        wf_dr_need_text(fx, driver, f->alias, source);
        wf_dr_need_absent(fx, f->arguments, "own/new.o");
    }
    // Outputs that have another reason to be there already are written over, in place: one with the source's size and one with
    // the source's text, one with a second name, and one that a symbolic link leads to. /dev/null may be input and output.
    for (uint32_t d = 0u; d < 3u; d += 1u)
    {
        const char* const driver = drivers[d];
        wf_dr_fresh(fx, "own");
        wf_dr_write(fx, "own/own.c", "int get(void) { return 5; }\n");
        wf_dr_write(fx, "own/other.c", "int other(void) { return 6; }\n");
        wf_dr_write(fx, "own/copy.o", "int get(void) { return 5; }\n");
        wf_dr_write(fx, "own/second", "an older object\n");
        wf_dr_write(fx, "own/target", "an older object\n");
        wf_fx_need(fx, link(wf_dr_at(fx, "own/second"), wf_dr_at(fx, "own/own.o")), "a second name");
        wf_fx_need(fx, symlink("target", wf_dr_at(fx, "own/other.o")), "a symbolic link");
        wf_dr_need(fx, "a copy of the source as the output", driver, "own", "-c own.c -o copy.o");
        wf_dr_need(fx, "outputs with two names", driver, "own", "-c other.c own.c -MD");
        wf_dr_need(fx, "/dev/null as input and output", driver, "own", "-c /dev/null -o /dev/null");
        wf_dr_same(fx, driver, "an output written over", "own/copy.o", "own/own.o");
        wf_dr_same(fx, driver, "the output's second name", "own/own.o", "own/second");
        wf_dr_same(fx, driver, "the output that a link leads to", "own/other.o", "own/target");
        struct stat st;
        wf_fx_need(fx, lstat(wf_dr_at(fx, "own/other.o"), &st) == 0 && S_ISLNK(st.st_mode) ? 0 : 1, "the symbolic link stays one");
    }
}

// The same in larger batches whose outputs are all there: the last input is a link to one of them. The drivers know of it if
// they have read all inputs, as they do with 256 or more, or if an input before it is a link.
static void wf_dr_own_source_batches(WfFx* fx)
{
    static const uint32_t batches[] = { 20u, 300u };
    static const char source[] = "int get(void) { return 5; }\n";
    char opt_driver[BUSTER_WF_FX_PATH], path[64];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    for (uint32_t i = 0u; i < 2u * 3u * BUSTER_WF_FX_COUNT(batches); i += 1u)
    {
        const uint32_t files = batches[i / 6u];
        const char* const driver = drivers[i / 2u % 3u];
        const char* const output = i % 2u == 0u ? "own/f5.o" : "own/f5.d";
        // buster-opt reads its inputs one after the other however many they are.
        const bool link_first = files < 256u || driver == opt_driver;
        wf_dr_fresh(fx, "own");
        for (uint32_t f = 0u; f < files; f += 1u)
        {
            snprintf(path, sizeof(path), "own/%s%u.c", link_first && f == 0u ? "real" : "f", f);
            wf_dr_writef(fx, path, "int f%u(void) { return %u; }\n", f, f);
        }
        wf_fx_need(fx, link_first ? symlink("real0.c", wf_dr_at(fx, "own/f0.c")) : 0, "a first input that is a link");
        wf_dr_need(fx, "a batch without outputs", "sh", "own", "-c '%s -c f*.c -MD'", driver);
        wf_dr_need(fx, "one unit of it alone", driver, "own", "-c f5.c -o alone.o -MD -MT f5.o");
        wf_dr_write(fx, output, source);
        wf_fx_need(fx, symlink(wf_dr_name(output), wf_dr_at(fx, "own/link.c")), "a link to an output");
        wf_dr_refuse(fx, i % 2u == 0u ? "the output file is an input file" : "the depfile is an input file", "sh", "own", "-c '%s -c f*.c link.c -MD'", driver);
        wf_dr_need_text(fx, driver, output, source);
        // Without the link that file is an output like the others, which are written over.
        wf_dr_need(fx, "a batch over its outputs", "sh", "own", "-c '%s -c f*.c -MD'", driver);
        wf_dr_same(fx, driver, "an object written over in a batch", "own/alone.o", "own/f5.o");
        wf_dr_same(fx, driver, "a depfile written over in a batch", "own/alone.d", "own/f5.d");
    }
}

// The macros of a header that an earlier file of the batch has read wait for their first use, and the tables keep room for them. A file's own
// macros used it up once: from some number of them on, others of the header landed behind the tables, and their values were wrong or gone.
static void wf_dr_waiting_macros(WfFx* fx)
{
    const uint32_t waits = 1000u;
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    wf_dr_fresh(fx, "own");
    wf_dr_write(fx, "own/first.c", "#include \"many.h\"\nint first = W1;\n");
    FILE* const header = fopen(wf_dr_at(fx, "own/many.h"), "w");
    wf_fx_need(fx, header != NULL ? 0 : 1, "a header with many macros");
    if (header != NULL)
    {
        fputs("#ifndef MANY\n#define MANY\n", header);
        for (uint32_t i = 0u; i < waits; i += 1u)
        {
            fprintf(header, "#define W%u %u\n#define E%u (W%u + 1)\n", i, i * 3u + 1u, i, i);
        }
        fputs("#endif\n", header);
        fclose(header);
    }
    // The room that is left depends on how the tables grew, so the number of own macros goes through a whole range.
    for (uint32_t k = 0u; k < 3u * 27u; k += 1u)
    {
        const char* const driver = drivers[k % 3u];
        const uint32_t own = 1422u + k / 3u * 14u;
        FILE* const file = fopen(wf_dr_at(fx, "own/own.c"), "w");
        wf_fx_need(fx, file != NULL ? 0 : 1, "a file with many macros");
        if (file != NULL)
        {
            fputs("#include \"many.h\"\n", file);
            for (uint32_t i = 0u; i < own; i += 1u)
            {
                fprintf(file, "#define D%u %u\n", i, i * 5u + 2u);
            }
            fputs("int w[] = { 0", file);
            for (uint32_t i = 0u; i < waits; i += 1u)
            {
                fprintf(file, ", W%u, E%u", i, i);
            }
            fputs(" };\nint d[] = { 0", file);
            for (uint32_t i = 0u; i < own; i += 1u)
            {
                fprintf(file, ", D%u", i);
            }
            fputs(" };\n", file);
            fclose(file);
            wf_dr_need(fx, "a file with many macros alone", driver, "own", "-c own.c -o alone.o");
            wf_dr_need(fx, "the same behind another file", driver, "own", "-c first.c own.c");
            wf_dr_same(fx, driver, "the object of a file with many macros", "own/alone.o", "own/own.o");
        }
    }
}

// What a prototype returns can be a structure that nobody has read yet, whose pointers to functions make signatures of their own. In a small file they
// can take the last row of the signatures' table, which the prototype's own had been promised: it landed behind the table.
static void wf_dr_signature_rows(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "sig/first.c", "struct E { char e; }; struct Q { int q; };\n"
                          "typedef struct { char (*m0)(double); } T1;\n"
                          "long f2(short, T1, T1*, double, T1, struct Q*, short);\n"
                          "struct S3 { int (*m1)(char, double); float m2; double m3; };\n"
                          "struct S3 f8(T1, T1, unsigned, char, int, int*, struct Q*);\n"
                          "int use0(struct E e, struct Q* q, T1* v, struct S3* s) { f2(1, *v, 0, 1, *v, q, 6); f8(*v, *v, 7, 0, 5, 0, q); return 0; }\n"
                          "int use1(struct E e, struct Q q, struct S3 s) { return 1; }\n"
                          "int use2(struct E e, struct S3 s) { return 2; }\n"
                          "int use3(struct E e, struct Q q, struct S3 s) { return 3; }\n" },
        { "sig/second.c", "struct E { char e; }; struct Q { int q; };\n"
                          "typedef struct { void (*m0)(short); } T1;\n"
                          "int (*p3)(T1, T1);\n"
                          "typedef struct { char t; } T4;\n"
                          "T1 f6(T1, double, _Bool, float, T1, T1, T4, unsigned);\n"
                          "struct S7 { struct Q (*m0)(T1); };\n"
                          "int d8(struct S7 a, T4 b) { return 8; }\n"
                          "struct S9 { char s; };\n"
                          "int d14(struct S9* a) { return 14; }\n"
                          "void (*p15)(int);\n"
                          "int use0(struct E e, struct Q* q, T1* v, T4* w, struct S7 s, struct S9 t) { f6(*v, 7, 1, 4, *v, *v, *w, 4); return 0; }\n"
                          "int use1(struct E e, struct Q* q) { return 1; }\n" },
    };
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    for (uint32_t i = 0u; i < 3u * BUSTER_WF_FX_COUNT(files); i += 1u)
    {
        wf_dr_need(fx, "a structure's signatures behind a prototype's", drivers[i % 3u], "", "-c -w %s -o sig.o", files[i / 3u].path);
    }
}

// A long table is read tile by tile, and the numbers of its tokens start again in each. A row without braces that is as long as a tile starts at the
// same number as the one before it. That isn't the same value, for which a second row would be refused.
static void wf_dr_long_rows(WfFx* fx)
{
    static const uint32_t ranges[2][2] = { { 7650u, 7780u }, { 24040u, 24110u } }; // with the smallest tiles, and with the usual ones
    for (uint32_t r = 0u; r < 2u; r += 1u)
    {
        const char* const driver = r == 0u ? fx->extra : fx->cc;
        for (uint32_t width = ranges[r][0]; width < ranges[r][1]; width += 1u)
        {
            FILE* const file = fopen(wf_dr_at(fx, "rows.c"), "w");
            wf_fx_need(fx, file != NULL ? 0 : 1, "a table with long rows");
            if (file != NULL)
            {
                fprintf(file, "enum { A = 1 };\nint table[][%u] = { A", width);
                for (uint32_t i = 1u; i < 5u * width; i += 1u)
                {
                    fputs(", A", file);
                }
                fprintf(file, " };\n_Static_assert(sizeof(table) == 5 * %u * sizeof(int), \"5 rows\");\n", width);
                fclose(file);
                wf_dr_need(fx, "a table with long rows", driver, "", "%s-c rows.c -o rows.o", r == 0u ? "--tile-target 64 " : "");
            }
        }
    }
}

// A later input that is a link to the output of a unit before it (#6541). Without a link before it and without reading ahead, the
// drivers ask who their inputs are once a file is there that isn't as long as what they are about to write over it.
static void wf_dr_own_source_later(WfFx* fx)
{
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    // The second text begins like the depfile that replaces it, which is no reason to give it up.
    static const char* const sources[2] = { "int get(void) { return 5; }\n", "other.o: other.c \\\n a.h b.h\n" };
    for (uint32_t i = 0u; i < 24u; i += 1u)
    {
        const char* const source = sources[i / 12u];
        const char* const driver = drivers[i / 4u % 3u];
        const bool dep = i % 2u != 0u;
        // The first unit's outputs are there from an earlier run and are as long as the new ones, so that the second unit's ask.
        const bool second = i / 2u % 2u != 0u;
        char output[32], arguments[64];
        snprintf(output, sizeof(output), "own/%s.%c", second ? "other" : "first", dep ? 'd' : 'o');
        snprintf(arguments, sizeof(arguments), "-c first.c other.c own.c%s", dep ? " -MD" : "");
        wf_dr_fresh(fx, "own");
        wf_dr_write(fx, "own/first.c", "int first(void) { return 4; }\n");
        wf_dr_write(fx, "own/other.c", "int other(void) { return 6; }\n");
        if (second)
        {
            wf_dr_need(fx, "an earlier run", driver, "own", "-c first.c -MD");
        }
        wf_dr_write(fx, output, source);
        wf_fx_need(fx, symlink(wf_dr_name(output), wf_dr_at(fx, "own/own.c")), "an input that is a link to an output");
        wf_dr_refuse(fx, dep ? "the depfile is an input file" : "the output file is an input file", driver, "own", "%s", arguments);
        wf_dr_need_text(fx, driver, output, source);
        // An input that isn't there doesn't keep the units before it from being written.
        wf_dr_remove(fx, "own/own.c");
        wf_dr_refuse(fx, "cannot open or read source file", driver, "own", "%s", arguments);
        if (wf_dr_text_is(fx, output, source) || !wf_dr_filled(fx, "own/other.o"))
        {
            wf_fx_fail(fx, "%s %s: a missing last input keeps %s from being written", wf_dr_name(driver), arguments, output);
        }
    }
}

// The same where many objects of an earlier run have another length. The drivers look into the first of them and find objects.
// After 32 they ask their inputs. The source is behind the output of the first unit, or of one behind those 32.
static void wf_dr_own_source_looks(WfFx* fx)
{
    static const char source[] = "int get(void) { return 5; }\n";
    char opt_driver[BUSTER_WF_FX_PATH], path[64];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    for (uint32_t i = 0u; i < 9u; i += 1u)
    {
        const char* const driver = drivers[i / 3u];
        const char* const output = i % 3u == 0u ? "own/f10.o" : i % 3u == 1u ? "own/f59.o" : NULL;
        wf_dr_fresh(fx, "own");
        wf_dr_write(fx, "own/longer.c", "int a(void) { return 1; }\nint b(void) { return a(); }\nint c[9] = { 1 };\n");
        wf_dr_need(fx, "a longer object", driver, "own", "-c longer.c -o longer");
        for (uint32_t f = 10u; f < 60u; f += 1u)
        {
            snprintf(path, sizeof(path), "own/f%u.c", f);
            wf_dr_writef(fx, path, "int f%u(void) { return %u; }\n", f, f);
            snprintf(path, sizeof(path), "own/f%u.o", f);
            wf_fx_need(fx, wf_copy_file(wf_dr_at(fx, "own/longer"), wf_dr_at(fx, "%s", path)) ? 0 : 1, "an older object");
        }
        if (output != NULL)
        {
            wf_dr_write(fx, output, source);
            wf_fx_need(fx, symlink(wf_dr_name(output), wf_dr_at(fx, "own/link.c")), "a link to an output");
            wf_dr_refuse(fx, "the output file is an input file", "sh", "own", "-c '%s -c f*.c link.c'", driver);
            wf_dr_need_text(fx, driver, output, source);
        }
        else
        {
            wf_dr_need(fx, "a run over longer objects", "sh", "own", "-c '%s -c f*.c'", driver);
            wf_dr_need(fx, "one unit of it alone", driver, "own", "-c f59.c -o alone.o");
            wf_dr_same(fx, driver, "an object over a longer one", "own/alone.o", "own/f59.o");
        }
    }
}

// Known to be missed (#6541): the same, if the file is exactly as long as the output that replaces it. The source is lost here. Once
// it isn't, wf_dr_own_source_later gets this length too.
static void wf_dr_own_source_missed(WfFx* fx)
{
    static const char source[] = "int own;\n";
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        const char* const driver = drivers[i / 2u];
        const char* const output = i % 2u == 0u ? "own/other.o" : "own/other.d";
        const char* const arguments = i % 2u == 0u ? "-c other.c own.c" : "-c other.c own.c -MD";
        struct stat st = { 0 };
        wf_dr_fresh(fx, "own");
        wf_dr_write(fx, "own/other.c", "int other(void) { return 6; }\n");
        wf_dr_need(fx, "an earlier run", driver, "own", "-c other.c -MD");
        wf_fx_need(fx, stat(wf_dr_at(fx, "%s", output), &st), output);
        const uint32_t length = (uint32_t)strlen(source);
        const uint32_t spaces = st.st_size > (off_t)length ? (uint32_t)st.st_size - length : 0u;
        wf_dr_write_filled(fx, output, source, ' ', spaces, "");
        wf_dr_write_filled(fx, "own/kept", source, ' ', spaces, "");
        wf_fx_need(fx, symlink(wf_dr_name(output), wf_dr_at(fx, "own/own.c")), "an input that is a link to an output");
        (void)wf_dr_run(fx, driver, "own", "%s", arguments);
        if (wf_files_equal(wf_dr_at(fx, "%s", output), wf_dr_at(fx, "own/kept")))
        {
            wf_fx_fail(fx, "%s %s, with own.c a link to an output of its length, keeps the source now: move it to wf_dr_own_source_later", wf_dr_name(driver), arguments);
        }
    }
    printf("known: a later input that is a link to an earlier unit's output of the same length still loses its source (#6541)\n");
}

// The second input is a pipe, whose writer waits until the first unit's object is there. So it may not be opened before its
// turn, or both would wait. The object of an earlier run is there already, which is when a driver asks who the inputs are.
static void wf_dr_own_source_pipe(WfFx* fx)
{
    static const char older[] = "older\n";
    static const char source[] = "int later(void) { return 7; }\n";
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        const char* const driver = drivers[i / 2u];
        wf_dr_fresh(fx, "own");
        wf_dr_write(fx, "own/real.c", "int first(void) { return 6; }\n");
        wf_dr_write(fx, "own/first.o", older);
        // As a link it makes the driver ask who all inputs are.
        wf_fx_need(fx, (i % 2u != 0u ? symlink : link)(i % 2u != 0u ? "real.c" : wf_dr_at(fx, "own/real.c"), wf_dr_at(fx, "own/first.c")), "the first input");
        wf_fx_need(fx, mkfifo(wf_dr_at(fx, "own/later.c"), 0600), "a pipe");
        const pid_t writer = fork();
        if (writer == 0)
        {
            for (uint32_t t = 0u; t < 1000u && wf_dr_text_is(fx, "own/first.o", older); t += 1u)
            {
                usleep(10000u);
            }
            const int fd = wf_dr_text_is(fx, "own/first.o", older) ? -1 : open(wf_dr_at(fx, "own/later.c"), O_WRONLY);
            _exit(fd >= 0 && write(fd, source, sizeof(source) - 1u) == (ssize_t)(sizeof(source) - 1u) ? 0 : 1);
        }
        const char* const argv[] = { driver, "-c", "first.c", "later.c", NULL };
        const int rc = wf_run_proc((char* const*)argv, wf_dr_at(fx, "own"), NULL, fx->log, fx->log, NULL, 0u, 20u);
        if (writer > 0)
        {
            kill(writer, SIGKILL);
            waitpid(writer, NULL, 0);
        }
        if (writer < 0 || rc != 0 || !wf_dr_filled(fx, "own/later.o"))
        {
            wf_fx_fail(fx, "%s -c first.c later.c, whose second input is a pipe that waits for first.o: exit %d", wf_dr_name(driver), rc);
        }
    }
}

// Inputs that nobody can ask who they are, since a directory may not be searched, which root always may. No existing file is
// written over then, and no name is removed after a failed unit. That goes for an input that is a link to nothing too.
static void wf_dr_own_source_unknown(WfFx* fx)
{
    static const char* const forms[] = { "-c own.c -o own.c", "-c own.c -o new.o -MD -MF own.c", "-x c -c own.d -o own.o -MD" };
    const bool root = geteuid() == 0u;
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    for (uint32_t d = 0u; d < 3u; d += 1u)
    {
        const char* const driver = drivers[d];
        wf_dr_fresh(fx, "own");
        wf_dr_mkdir(fx, "own/closed");
        wf_dr_write(fx, "own/closed/a.c", "int a(void) { return 5; }\n");
        wf_dr_write(fx, "own/other.c", "int other(void) { return 6; }\n");
        wf_dr_write(fx, "own/real.c", "int first(void) { return 7; }\n");
        wf_fx_need(fx, symlink("real.c", wf_dr_at(fx, "own/first.c")), "a first input that is a link");
        wf_fx_need(fx, chmod(wf_dr_at(fx, "own/closed"), 0), "a directory that may not be searched");
        for (uint32_t k = 0u; k < 2u && !root; k += 1u)
        {
            // The first input makes the driver ask who all are.
            const char* const output = k == 0u ? "own/other.o" : "own/other.d";
            wf_dr_remove(fx, "own/other.o");
            wf_dr_write(fx, output, "older\n");
            wf_dr_refuse(fx, k == 0u ? "cannot tell whether the output file is an input file" : "cannot tell whether the depfile is an input file", driver, "own", "-c first.c other.c closed/a.c -MD");
            wf_dr_need_text(fx, driver, output, "older\n");
        }
        for (uint32_t f = 0u; f < (root ? 1u : 2u) * BUSTER_WF_FX_COUNT(forms); f += 1u)
        {
            const char* const arguments = forms[f % BUSTER_WF_FX_COUNT(forms)];
            const char* const input = strstr(arguments, "own.d") != NULL ? "own/own.d" : "own/own.c";
            wf_dr_remove(fx, input);
            wf_fx_need(fx, symlink(f < BUSTER_WF_FX_COUNT(forms) ? "nothing" : "closed/a.c", wf_dr_at(fx, "%s", input)), "a link that leads nowhere");
            wf_dr_refuse(fx, "fatal error: ", driver, "own", "%s", arguments);
            if (!wf_dr_exists(fx, input))
            {
                wf_fx_fail(fx, "%s %s: the input's name is gone", wf_dr_name(driver), arguments);
            }
        }
        wf_fx_need(fx, chmod(wf_dr_at(fx, "own/closed"), 0700), "the directory can be searched again");
    }
}

// Section 2 on tmpfs too, where objects are written through a mapping.
static void wf_dr_own_source_mapped(WfFx* fx)
{
    char out[PATH_MAX];
    char dir[] = "/dev/shm/wf_driver_own_XXXXXX";
    struct statfs fs;
    if (statfs("/dev/shm", &fs) != 0 || fs.f_type != TMPFS_MAGIC)
    {
        printf("/dev/shm is not tmpfs: outputs that are inputs are not tried with a mapping\n");
    }
    else if (wf_fx_need(fx, mkdtemp(dir) != NULL ? 0 : 1, "a directory in /dev/shm"))
    {
        snprintf(out, sizeof(out), "%s", fx->out);
        snprintf(fx->out, sizeof(fx->out), "%s", dir);
        wf_dr_own_source(fx);
        wf_dr_remove(fx, "");
        snprintf(fx->out, sizeof(fx->out), "%s", out);
    }
}

// ---------------------------------------------------------------------------
// 3. options: ignored options, macros and the include search
// ---------------------------------------------------------------------------

// Interim C23/GNU23 `auto` type-inference safety guard (#6740 review, removable when #6763 lands real inference).
static void wf_dr_c23_auto_guard(WfFx* fx, const char* opt_driver)
{
    static const WfDrFile files[] = {
        { "auto_guard/file_plain.c", "auto value = 3L;\nint get(void) { return (int)sizeof(value); }\n" },
        { "auto_guard/file_static.c", "static auto value = 3L;\nint get(void) { return (int)sizeof(value); }\n" },
        { "auto_guard/file_const.c", "const auto value = 3L;\nint get(void) { return (int)sizeof(value); }\n" },
        { "auto_guard/block_plain.c", "int get(void) { auto value = 3L; return (int)sizeof(value); }\n" },
        { "auto_guard/block_const.c", "int get(void) { const auto value = 3L; return (int)sizeof(value); }\n" },
        { "auto_guard/for_plain.c", "int get(void) { for (auto i = 0L; i < 1; i += 1L) return (int)sizeof(i); return 0; }\n" },
        { "auto_guard/for_const.c", "int get(void) { for (const auto i = 0L; i < 1;) return (int)sizeof(i); return 0; }\n" },
        { "auto_guard/stmt_expr.c", "int get(void) { return ({ auto v = 3L; (int)sizeof(v); }); }\n" },
        { "auto_guard/implicit_fn.c", "auto f(void) { return 0; }\n" },
        { "auto_guard/explicit_c23.c",
          "typedef long my_long;\n"
          "typedef const long my_clong;\n"
          "int get(void) {\n"
          "    auto int a = 1;\n"
          "    int auto b = 2;\n"
          "    const auto int c = 3;\n"
          "    auto const int d = 4;\n"
          "    my_long auto e = 5L;\n"
          "    const my_long auto f = 6L;\n"
          "    my_long const auto g = 7L;\n"
          "    my_clong auto h = 8L;\n"
          "    auto unsigned u = 9u;\n"
          "    _Atomic(long) k = 10L;\n"
          "    int sum = a + b + c + d + (int)(e + f + g + h + (long)u + (long)k);\n"
          "    for (auto int i = 0; i < 2; i += 1) { sum += i; }\n"
          "    for (my_long auto j = 0L; j < 2L; j += 1L) { sum += (int)sizeof(j); }\n"
          "    return sum * 100 + (int)sizeof(e) * 10 + (int)sizeof(k);\n"
          "}\n" },
        { "auto_guard/explicit_td_after.c",
          "typedef long my_long;\n"
          "typedef const long my_clong;\n"
          "int get(void) {\n"
          "    auto my_long a = 3L;\n"
          "    const auto my_long b = 4L;\n"
          "    auto const my_long c = 5L;\n"
          "    auto my_clong d = 6L;\n"
          "    int sum = (int)(a + b + c + d);\n"
          "    for (auto my_long j = 0L; j < 2L; j += 1L) { sum += (int)sizeof(j); }\n"
          "    return sum * 10 + (int)sizeof(a);\n"
          "}\n" },
        { "auto_guard/pre_c23_auto.c",
          "typedef long my_long;\n"
          "int get(void) {\n"
          "    auto int a = 3;\n"
          "    auto my_long b = 4L;\n"
          "    auto c = 5;\n"
          "    return a + (int)b + c + (int)sizeof(b) * 10 + (int)sizeof(c);\n"
          "}\n" },
    };
    static const char* const c23_modes[] = { "-std=c23", "-std=gnu23" };
    static const char* const refused_cases[] = {
        "auto_guard/file_plain.c", "auto_guard/file_static.c", "auto_guard/file_const.c",
        "auto_guard/block_plain.c", "auto_guard/block_const.c",
        "auto_guard/for_plain.c", "auto_guard/for_const.c",
    };
    static const char* const explicit_modes[] = { "-std=c23", "-std=gnu23", "-std=c17", "-std=gnu17" };
    static const char* const pre_c23_modes[] = { "-std=c90", "-std=gnu90" };
    const char* const drivers[4] = { fx->cc, fx->extra, opt_driver, opt_driver };
    static const char* const driver_flags[4] = { "", "", "-O2", "-O2 --opt-strict --opt-verify" };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));

    // Compile-only refusal in C23 and GNU23 (never execute invalid programs); verify zero partial .o/.d outputs.
    for (uint32_t m = 0u; m < BUSTER_WF_FX_COUNT(c23_modes); m += 1u)
    {
        for (uint32_t c = 0u; c < BUSTER_WF_FX_COUNT(refused_cases); c += 1u)
        {
            const bool check_dep = c == 0u || c == 3u || c == 5u;
            for (uint32_t d = 0u; d < 4u; d += 1u)
            {
                (void)unlink(wf_dr_at(fx, "run/auto_guard.o"));
                (void)unlink(wf_dr_at(fx, "run/auto_guard.d"));
                wf_dr_refuse(fx, "C23 'auto' type inference is not yet supported (#6763)", drivers[d], "",
                             "%s %s %s -c %s -o run/auto_guard.o",
                             driver_flags[d], c23_modes[m], check_dep ? "-MD -MF run/auto_guard.d" : "", refused_cases[c]);
                wf_dr_need_absent(fx, "refused C23 auto type inference", "run/auto_guard.o");
                if (check_dep)
                {
                    wf_dr_need_absent(fx, "refused C23 auto depfile", "run/auto_guard.d");
                }
            }
        }
        // Existing implicit-int function diagnostic stays intact (not replaced by the auto guard).
        for (uint32_t d = 0u; d < 3u; d += 1u)
        {
            (void)unlink(wf_dr_at(fx, "run/auto_guard.o"));
            wf_dr_refuse(fx, "type specifier missing in function definition", drivers[d], "",
                         "%s %s -c auto_guard/implicit_fn.c -o run/auto_guard.o", driver_flags[d], c23_modes[m]);
            wf_dr_need_absent(fx, "refused implicit-int function", "run/auto_guard.o");
        }
    }
    // GNU23 statement-expression block-scope auto type inference is refused too.
    for (uint32_t d = 0u; d < 4u; d += 1u)
    {
        (void)unlink(wf_dr_at(fx, "run/auto_guard.o"));
        wf_dr_refuse(fx, "C23 'auto' type inference is not yet supported (#6763)", drivers[d], "",
                     "%s -std=gnu23 -c auto_guard/stmt_expr.c -o run/auto_guard.o", driver_flags[d]);
        wf_dr_need_absent(fx, "refused GNU23 stmt-expr auto", "run/auto_guard.o");
    }

    // Explicit `auto int`, typedef-qualified explicit types and `_Atomic(long)` remain valid in C23, GNU23, C17 and GNU17.
    char arguments[256];
    char opt_arguments[320];
    for (uint32_t m = 0u; m < BUSTER_WF_FX_COUNT(explicit_modes); m += 1u)
    {
        snprintf(arguments, sizeof(arguments), "%s auto_guard/explicit_c23.c", explicit_modes[m]);
        wf_dr_same_value(fx, arguments, "7288");
        snprintf(opt_arguments, sizeof(opt_arguments), "-O2 --opt-strict --opt-verify %s", arguments);
        const char* const got = wf_dr_value(fx, opt_driver, opt_arguments);
        if (strcmp(got, "7288") != 0)
        {
            wf_fx_fail(fx, "buster-opt %s: value %s, want 7288", opt_arguments, got);
        }
        // `auto my_long` (typedef after `auto`): cross-check against clang in C17/GNU17 and verify buster drivers in C23/GNU23 too
        // (clang 23 treats `auto <typedef>` in C23 as a deduced variable name shadowing the typedef).
        snprintf(arguments, sizeof(arguments), "%s auto_guard/explicit_td_after.c", explicit_modes[m]);
        if (m >= 2u)
        {
            wf_dr_same_value(fx, arguments, "348");
        }
        else
        {
            const char* const c_got = wf_dr_value(fx, fx->cc, arguments);
            const char* const w_got = wf_dr_value(fx, fx->extra, arguments);
            if (strcmp(c_got, "348") != 0 || strcmp(w_got, "348") != 0)
            {
                wf_fx_fail(fx, "%s: buster-cc=%s buster-wf=%s, want 348", arguments, c_got, w_got);
            }
        }
        snprintf(opt_arguments, sizeof(opt_arguments), "-O2 --opt-strict --opt-verify %s", arguments);
        const char* const o_got = wf_dr_value(fx, opt_driver, opt_arguments);
        if (strcmp(o_got, "348") != 0)
        {
            wf_fx_fail(fx, "buster-opt %s: value %s, want 348", opt_arguments, o_got);
        }
    }
    // Valid pre-C23 behavior (C90/GNU90 implicit-int `auto c = 5;`) stays intact across all drivers.
    for (uint32_t m = 0u; m < BUSTER_WF_FX_COUNT(pre_c23_modes); m += 1u)
    {
        snprintf(arguments, sizeof(arguments), "-w %s auto_guard/pre_c23_auto.c", pre_c23_modes[m]);
        wf_dr_same_value(fx, arguments, "96");
        snprintf(opt_arguments, sizeof(opt_arguments), "-O2 %s", arguments);
        const char* const got = wf_dr_value(fx, opt_driver, opt_arguments);
        if (strcmp(got, "96") != 0)
        {
            wf_fx_fail(fx, "buster-opt %s: value %s, want 96", opt_arguments, got);
        }
    }
}

static void wf_dr_accepted(WfFx* fx)
{
    // The object is byte-identical.
    static const char* const ignored[] = {
        "-O", "-O0", "-O1", "-O2", "-O3", "-Os", "-Oz", "-Og", "-g", "-g0", "-g3", "-ggdb", "-gdwarf-5", "-Wall", "-Wextra", "-Werror", "-Wno-unused",
        "-Wl,--as-needed", "-w", "-pedantic", "-pedantic-errors", "-pipe", "-march=znver5", "-mtune=generic", "-m64", "-mcx16", "-std=c17", "-std=gnu17", "-std=gnu18",
        "-fno-strict-aliasing", "-fwrapv", "-fno-omit-frame-pointer", "-fno-common", "-fsigned-char", "-fno-stack-protector", "-fPIE", "-fpie",
        "-fno-pic", "-fno-PIE", "-fno-builtin", "-fno-builtin-memcpy", "-fno-asynchronous-unwind-tables", "-fdiagnostics-color=always",
        "-fvisibility=default", "-x c", "-xc",
    };
    // The predefined macros' values are clang's (default GNU17, all documented C90..C23 ISO/GNU aliases, -ansi, last-option-wins, hosted/freestanding, -D/-U).
    static const char* const macros[] = {
        "", "-pthread", "-pthread -U_REENTRANT",
        "-ansi", "-std=c89", "-std=c90", "-std=iso9899:1990", "-std=gnu89", "-std=gnu90",
        "-std=iso9899:199409",
        "-std=c99", "-std=c9x", "-std=iso9899:1999", "-std=iso9899:199x", "-std=gnu99", "-std=gnu9x",
        "-std=c11", "-std=c1x", "-std=iso9899:2011", "-std=gnu11", "-std=gnu1x",
        "-std=c17", "-std=c18", "-std=iso9899:2017", "-std=iso9899:2018", "-std=gnu17", "-std=gnu18",
        "-std=c23", "-std=c2x", "-std=iso9899:2024", "-std=gnu23", "-std=gnu2x",
        "-std=c99 -std=gnu17", "-ansi -std=gnu17", "-std=gnu17 -ansi", "-ansi -std=c23", "-std=c23 -ansi",
        "-std=c17 -std=c23", "-std=c23 -std=c17", "-std=c90 -std=gnu90", "-std=gnu90 -std=c90",
        "-std=c90 -std=iso9899:199409", "-std=iso9899:199409 -std=c90", "-std=c23 -std=gnu23", "-std=gnu23 -std=c23",
        "-ffreestanding", "-ffreestanding -fhosted", "-fhosted -ffreestanding",
        "-std=c90 -ffreestanding", "-std=c90 -fhosted", "-ansi -ffreestanding",
        "-std=iso9899:199409 -ffreestanding", "-std=c23 -ffreestanding", "-std=gnu23 -ffreestanding",
        "-std=c23 -ffreestanding -fhosted",
        "-U_REENTRANT -D_REENTRANT=7", "-D_REENTRANT=7 -U_REENTRANT",
        "-D_REENTRANT=7 -U_REENTRANT -D_REENTRANT=8", "-U_REENTRANT -pthread",
        "-std=c90 -D__STDC_VERSION__=123", "-D__STDC_VERSION__=123 -std=c90",
        "-std=c23 -U__STDC_VERSION__", "-U__STDC_VERSION__ -std=c23",
        "-std=c23 -D__STDC_VERSION__=123", "-D__STDC_VERSION__=123 -std=c23",
        "-std=c23 -D__STDC_VERSION__=5 -U__STDC_VERSION__", "-std=c23 -U__STDC_VERSION__ -D__STDC_VERSION__=5",
        "-std=c23 -U__STRICT_ANSI__", "-std=c17 -U__STRICT_ANSI__",
        "-std=c90 -Dlinux=1", "-Dlinux=1 -std=c90",
        "-std=c23 -ffreestanding -U__STDC_HOSTED__", "-std=c23 -ffreestanding -D__STDC_HOSTED__=1",
    };
    // The header found is clang's: -iquote, -I, -isystem, the system directories, -idirafter, joined and separate.
    static const char* const searches[] = {
        "-isystem A -I B order.c", "-isystemA -IB order.c", "-I A -isystem B order.c", "-iquote A -I B order.c", "-iquote Q -I Q quote.c",
        "-iquote Q quote.c", "-iquoteQ quote.c", "-idirafter d1 after.c", "-idirafterd1 after.c", "-idirafter A -I B order.c",
        "-isystem A -idirafter B order.c", "-include Q/q.h t.c",
        // A directory that is given twice, in any spelling, is searched once (#6574).
        "-I A -I B -isystem A order.c", "-I A -I B -isystem A/../A order.c", "-I A/. -I B -idirafter A order.c", "-I B -isystem A -isystem B order.c",
        "-isystem A -isystem B -isystem A order.c", "-I A -I B -I A order.c", "-I A -I A/. -I B next.c", "-isystem A -isystem ./A -isystem B next.c",
        "-iquote A -I A -I B next.c", "-iquote A -iquote A/. -I B -isystem B next.c", "-I none -I A -I none -I B next.c",
        "-I A -I B -I /usr/include -I d1 after.c",
    };
    // Each header defines `which`, so the header chosen shows in the linked program's output.
    static const WfDrFile files[] = {
        { "A/x.h", "int which = 1;\n" },
        { "B/x.h", "int which = 2;\n" },
        { "A/next.h", "#ifdef AGAIN\nint which = 6;\n#else\n#define AGAIN\n#include_next <next.h>\n#endif\n" },
        { "B/next.h", "int which = 5;\n" },
        { "Q/time.h", "#define QUOTE_SERVED_ANGLED 1\n" },
        { "Q/q.h", "int which = 3;\n" },
        { "d1/after.h", "int which = 4;\n" },
        { "order.c", "#include <x.h>\nint get(void) { return which; }\n" },
        { "quote.c", "#include <time.h>\n#include \"q.h\"\n#ifdef QUOTE_SERVED_ANGLED\nint get(void) { return -1; }\n#else\n"
                     "int get(void) { return which + (int)sizeof(time_t); }\n#endif\n" },
        { "next.c", "#include <next.h>\nint get(void) { return which; }\n" },
        { "after.c", "#include <after.h>\nint get(void) { return which; }\n" },
        { "macros.c", "#ifdef __STDC_VERSION__\n#define WF_HAS_VER 1\n#define WF_VER_VAL ((int)(__STDC_VERSION__ / 100L) * 100 + (int)(__STDC_VERSION__ % 100L))\n"
                      "#else\n#define WF_HAS_VER 0\n#define WF_VER_VAL 0\n#endif\n"
                      "#ifdef __STDC_HOSTED__\n#define WF_HOSTED __STDC_HOSTED__\n#else\n#define WF_HOSTED 9\n#endif\n"
                      "#ifndef _REENTRANT\n#define _REENTRANT 0\n#endif\n"
                      "#ifndef __STRICT_ANSI__\n#define __STRICT_ANSI__ 0\n#endif\n"
                      "#ifdef linux\n#define WF_LINUX linux\n#else\n#define WF_LINUX 0\n#endif\n"
                      "#ifdef unix\n#define WF_UNIX unix\n#else\n#define WF_UNIX 0\n#endif\n"
                      "int get(void) {\n"
                      "    int v = WF_HAS_VER ? (WF_VER_VAL == 199409 ? 1 : WF_VER_VAL == 199901 ? 2 : WF_VER_VAL == 201112 ? 3 : WF_VER_VAL == 201710 ? 4 : WF_VER_VAL == 202311 ? 5 : 6 + (WF_VER_VAL & 15)) : 0;\n"
                      "#ifdef __STDC_VERSION__\n    int sz = (int)sizeof(__STDC_VERSION__);\n#else\n    int sz = 0;\n#endif\n"
                      "    return v * 1000000 + sz * 100000 + WF_HOSTED * 10000 + _REENTRANT * 1000 + __STRICT_ANSI__ * 100 + WF_LINUX * 10 + WF_UNIX;\n"
                      "}\n" },
        { "ver_spell.c", "#define WF_STR1(x) #x\n#define WF_STR(x) WF_STR1(x)\nstatic const char s[] = WF_STR(__STDC_VERSION__);\n"
                         "int get(void) { int v = (int)sizeof(s); unsigned i; for (i = 0u; i < sizeof(s); i += 1u) v = v * 31 % 65521 + (unsigned char)s[i]; return v; }\n" },
        { "strict_asm.c", "int asm = 11;\nint get(void) { return asm; }\n" },
        { "gnu_desig.c", "struct S { int a; };\nint get(void) { struct S s = { a: 1 }; return s.a; }\n" },
    };
    char arguments[256];
    char opt_arguments[320];
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_need(fx, "t.c", fx->cc, "", "-c t.c -o base.o");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(ignored); i += 1u)
    {
        (void)unlink(wf_dr_at(fx, "ign.o"));
        if (wf_dr_need(fx, ignored[i], fx->cc, "", "-c %s t.c -o ign.o", ignored[i]))
        {
            wf_dr_same(fx, fx->cc, ignored[i], "base.o", "ign.o");
        }
    }
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(macros); i += 1u)
    {
        snprintf(arguments, sizeof(arguments), "%s macros.c", macros[i]);
        wf_dr_same_value(fx, arguments, NULL);
        const char* const want = wf_dr_value(fx, fx->cc, arguments);
        snprintf(opt_arguments, sizeof(opt_arguments), "-O2 --opt-strict --opt-verify %s", arguments);
        const char* const got = wf_dr_value(fx, opt_driver, opt_arguments);
        if (strcmp(want, got) != 0)
        {
            wf_fx_fail(fx, "buster-opt %s: value %s, buster-cc's %s", opt_arguments, got, want);
        }
    }
    // Check stringized __STDC_VERSION__ spelling across absent, 199409L, 201710L and 202311L.
    static const char* const spell_modes[] = { "-ansi", "-std=c90", "-std=iso9899:199409", "-std=c17", "-std=c23", "-std=gnu23" };
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(spell_modes); i += 1u)
    {
        snprintf(arguments, sizeof(arguments), "%s ver_spell.c", spell_modes[i]);
        wf_dr_same_value(fx, arguments, NULL);
        const char* const want = wf_dr_value(fx, fx->cc, arguments);
        snprintf(opt_arguments, sizeof(opt_arguments), "-O2 --opt-strict --opt-verify %s", arguments);
        const char* const got = wf_dr_value(fx, opt_driver, opt_arguments);
        if (strcmp(want, got) != 0)
        {
            wf_fx_fail(fx, "buster-opt %s: value %s, buster-cc's %s", opt_arguments, got, want);
        }
    }
    // Ordinary strictness stays intact in C23, C95 and C90 (asm is an identifier; GNU old-style designator is refused),
    // while GNU modes accept old-style designators. Never execute invalid programs.
    static const char* const strict_modes[] = { "-ansi", "-std=c90", "-std=iso9899:199409", "-std=c17", "-std=c23" };
    static const char* const gnu_modes[] = { "", "-std=gnu90", "-std=gnu17", "-std=gnu23" };
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(strict_modes); i += 1u)
    {
        snprintf(arguments, sizeof(arguments), "%s strict_asm.c", strict_modes[i]);
        wf_dr_same_value(fx, arguments, "11");
        snprintf(opt_arguments, sizeof(opt_arguments), "-O2 --opt-strict --opt-verify %s", arguments);
        const char* const got = wf_dr_value(fx, opt_driver, opt_arguments);
        if (strcmp(got, "11") != 0)
        {
            wf_fx_fail(fx, "buster-opt %s: value %s, want 11", opt_arguments, got);
        }
        const char* const all_drivers[3] = { fx->cc, fx->extra, opt_driver };
        for (uint32_t d = 0u; d < 3u; d += 1u)
        {
            (void)unlink(wf_dr_at(fx, "run/desig.o"));
            wf_dr_refuse(fx, "old-style field designator", all_drivers[d], "", "%s %s -c gnu_desig.c -o run/desig.o",
                         d == 2u ? "-O2" : "", strict_modes[i]);
            wf_dr_need_absent(fx, "refused strict old-style designator", "run/desig.o");
        }
    }
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(gnu_modes); i += 1u)
    {
        snprintf(arguments, sizeof(arguments), "-w %s gnu_desig.c", gnu_modes[i]);
        wf_dr_same_value(fx, arguments, "1");
        snprintf(opt_arguments, sizeof(opt_arguments), "-O2 --opt-strict --opt-verify %s", arguments);
        const char* const got = wf_dr_value(fx, opt_driver, opt_arguments);
        if (strcmp(got, "1") != 0)
        {
            wf_fx_fail(fx, "buster-opt %s: value %s, want 1", opt_arguments, got);
        }
    }
    wf_dr_c23_auto_guard(fx, opt_driver);
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(searches); i += 1u)
    {
        wf_dr_same_value(fx, searches[i], NULL);
    }
    wf_dr_need(fx, "-oFILE", fx->cc, "", "-c order.c -IB -oorder_joined.o");
    wf_dr_need_filled(fx, fx->cc, "order_joined.o");
}

// Which conversions without a cast compile (#6497): those that C doesn't have are errors, as clang's are, unless an option or a pragma
// says that the program means them. Clang decides each. A pragma counts from its place on, up to a `pop` or `error`, in a body that is read
// later as well. It says nothing about the next unit of a batch, which can come to a header with another state than the one before.
#define BUSTER_WF_DR_ALLOWED "#pragma GCC diagnostic push\n#pragma GCC diagnostic ignored \"-Wint-conversion\"\n"
#define BUSTER_WF_DR_RESTORED "#pragma GCC diagnostic pop\n"
static void wf_dr_conversions(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "pointers.c", "int* f(float* p) { return p; }\n" },
        { "integers.c", "int* f(long i) { return i; }\nlong g(int* p) { return p; }\n" },
        { "both.c", "int* f(float* p) { return p; }\nint* g(long i) { return i; }\n" },
        { "complex.c", "int* f(_Complex double z) { return z; }\n_Complex double g(int* p) { return p; }\n" },
        { "neither.c", "struct S { int a; } s;\nint f(void) { return s; }\n" },
        { "pragma_pointers.c", "float v;\nstruct S { int* p; } s = {\n#pragma GCC diagnostic ignored \"-Wincompatible-pointer-types\"\n    .p = &v,\n};\nint* f(float* p) { return p; }\n" },
        { "pragma_integers.c", "#pragma clang diagnostic push\n#pragma clang diagnostic  warning  \"-Wint-conversion\"\nint* f(long i) { return i; }\n#pragma clang diagnostic pop\n" },
        { "pragma_operator.c", "int* f(float* p)\n{\n    _Pragma(\"GCC diagnostic ignored \\\"-Wincompatible-pointer-types\\\"\") int* q = p;\n    return q;\n}\n" },
        { "pragma_other.c", "#pragma GCC diagnostic ignored \"-Wincompatible-pointer-types-discards-qualifiers\"\nint* f(float* p) { return p; }\n" },
        { "allow.h", "#pragma GCC diagnostic ignored \"-Wincompatible-pointer-types\"\n" },
        { "pragma_header.c", "#include \"allow.h\"\nint* f(float* p) { return p; }\n" },
        { "functions.c", "int g(int);\nint (*f(void))(long) { return g; }\n" },
        { "to_function.c", "int v;\nint (*f(void))(int) { return &v; }\n" },
        { "allow_functions.c", "#pragma GCC diagnostic ignored \"-Wincompatible-function-pointer-types\"\nint g(int);\nint (*f(void))(long) { return g; }\n" },
        { "allow_group.c", "#pragma GCC diagnostic ignored \"-Wconversion\"\nint* f(long i) { return i; }\n" },
        { "allow_all.c", "#pragma GCC diagnostic warning \"-Weverything\"\nint* f(long i) { return i; }\nint* g(float* p) { return p; }\n" },
        { "allow_more.c", "#pragma GCC diagnostic ignored \"-Wint-conversion\" more\nint* f(long i) { return i; }\n" },
        { "error.c", "#pragma GCC diagnostic error \"-Wint-conversion\"\nint* f(long i) { return i; }\n" },
        { "error_popped.c", "#pragma GCC diagnostic push\n#pragma GCC diagnostic error \"-Wint-conversion\"\n#pragma GCC diagnostic pop\nint* f(long i) { return i; }\n" },
        { "pop_alone.c", "#pragma GCC diagnostic ignored \"-Wint-conversion\"\n#pragma GCC diagnostic pop\nint* f(long i) { return i; }\n" },
        { "popped.c", BUSTER_WF_DR_ALLOWED "int* f(long i) { return i; }\n" BUSTER_WF_DR_RESTORED "int* g(long i) { return i; }\n" },
        { "popped_body.c", "int* f(long i)\n{\n" BUSTER_WF_DR_ALLOWED "    int* p = i;\n" BUSTER_WF_DR_RESTORED "    return p ? p : i;\n}\n" },
        { "popped_branch.c", "int* f(long i)\n{\n    int* p = 0;\n" BUSTER_WF_DR_ALLOWED "    if (i) { p = i; }\n" BUSTER_WF_DR_RESTORED "    else { p = 0; }\n    return p;\n}\n" },
        { "popped_branch_late.c", "int* f(long i)\n{\n    int* p = 0;\n" BUSTER_WF_DR_ALLOWED "    if (i) { p = i; }\n" BUSTER_WF_DR_RESTORED "    else { p = 0; }\n    return i;\n}\n" },
        { "within.c", "void g(int, int*);\nint* f(long i)\n{\n    g(1,\n" BUSTER_WF_DR_ALLOWED "    i);\n" BUSTER_WF_DR_RESTORED "    return 0;\n}\n" },
        { "within_late.c", "void g(int, int*);\nint* f(long i)\n{\n    g(1,\n" BUSTER_WF_DR_ALLOWED "    i);\n" BUSTER_WF_DR_RESTORED "    return i;\n}\n" },
        { "late_body.c", BUSTER_WF_DR_ALLOWED "static inline int* f(long i) { return i; }\n" BUSTER_WF_DR_RESTORED "int* g(long i) { return f(i); }\n" },
        { "late_body_before.c", "static inline int* f(long i) { return i; }\n" BUSTER_WF_DR_ALLOWED "int* g(long i) { return f(i); }\n" },
        { "expanded.c", BUSTER_WF_DR_ALLOWED "static inline __attribute__((always_inline)) int* f(long i) { return i; }\n" BUSTER_WF_DR_RESTORED "int* g(long i) { return f(i); }\n" },
        { "expanded_before.c", "static inline __attribute__((always_inline)) int* f(long i) { return i; }\n" BUSTER_WF_DR_ALLOWED "int* g(long i) { return f(i); }\n" },
        { "operators.c", "#define QUIET(x) ({ _Pragma(\"GCC diagnostic push\") _Pragma(\"GCC diagnostic ignored \\\"-Wint-conversion\\\"\") int* q = x; _Pragma(\"GCC diagnostic pop\") q; })\nint* f(long i) { return QUIET(i); }\n" },
        { "operators_late.c", "#define QUIET(x) ({ _Pragma(\"GCC diagnostic push\") _Pragma(\"GCC diagnostic ignored \\\"-Wint-conversion\\\"\") int* q = x; _Pragma(\"GCC diagnostic pop\") q; })\nint* f(long i) { int* p = QUIET(i); return p ? p : i; }\n" },
        { "begin.h", BUSTER_WF_DR_ALLOWED "int begun(void);\n" },
        { "end.h", BUSTER_WF_DR_RESTORED "int ended(void);\n" },
        { "quiet.h", "#pragma GCC diagnostic ignored \"-Wint-conversion\"\nint quiet(void);\n" },
        { "quiet_twice.c", "#include \"begin.h\"\n#include \"quiet.h\"\nint* f(long i) { return i; }\n" },
        { "quiet_once.c", "#include \"quiet.h\"\nint* f(long i) { return i; }\n" },
        { "end_alone.c", "#include \"end.h\"\nint* f(long i) { return 0; }\n" },
        { "begin_end.c", "#include \"begin.h\"\nint* f(long i) { return i; }\n#include \"end.h\"\nint* g(long i) { return 0; }\n" },
        { "begin_end_late.c", "#include \"begin.h\"\nint* f(long i) { return i; }\n#include \"end.h\"\nint* g(long i) { return i; }\n" },
    };
    static const char* const options[] = {
        "", "-w", "-Wno-error", "-Wno-incompatible-pointer-types", "-Wno-error=incompatible-pointer-types", "-Wno-int-conversion", "-Wno-error=int-conversion",
        "-Wno-int-conversion -Wno-incompatible-pointer-types", "-Wno-everything", "-Wno-int-conversion -Werror=int-conversion", "-Werror=int-conversion -Wno-int-conversion",
        "-Wno-incompatible-pointer-types-discards-qualifiers", "-Wno-incompatible-function-pointer-types", "-Wno-conversion", "-Wno-error=conversion",
    };
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[2] = { fx->cc, opt_driver };
    uint32_t compiled = 0u;
    uint32_t refused = 0u;
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    for (uint32_t f = 0u; f < BUSTER_WF_FX_COUNT(files); f += 1u)
    {
        for (uint32_t o = 0u; o < BUSTER_WF_FX_COUNT(options) && strstr(files[f].path, ".c") != NULL; o += 1u)
        {
            const bool compiles = wf_dr_run(fx, fx->clang, "", "-c %s %s -o want.o", options[o], files[f].path) == 0;
            compiled += compiles ? 1u : 0u;
            refused += compiles ? 0u : 1u;
            for (uint32_t d = 0u; d < 2u; d += 1u)
            {
                const int rc = wf_dr_run(fx, drivers[d], "", "-c %s %s -o got.o", options[o], files[f].path);
                if (compiles ? rc != 0 : !wf_fx_exited_refusing(rc))
                {
                    wf_fx_fail(fx, "%s -c %s %s: exit %d, but clang %s it", wf_dr_name(drivers[d]), options[o], files[f].path, rc, compiles ? "compiles" : "refuses");
                }
            }
        }
    }
    wf_fx_need(fx, compiled >= 40u && refused >= 40u ? 0 : 1, "conversions that clang compiles and others that it refuses");
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        wf_dr_remove(fx, "pragma_header.o");
        wf_dr_remove(fx, "pointers.o");
        wf_dr_refuse(fx, "pointers.c:1: error: a pointer converts to one of an incompatible type only with a cast", drivers[d], "", "-c pragma_header.c pointers.c pragma_pointers.c");
        wf_dr_need_filled(fx, drivers[d], "pragma_header.o");
        wf_dr_need_absent(fx, "the unit behind one with a pragma", "pointers.o");
        // A lane keeps a header's tokens for the next unit. Here each is first read where its pragma changes nothing.
        wf_dr_need(fx, "a header that allows again what is allowed", drivers[d], "", "--lanes 1 -c quiet_twice.c quiet_once.c end_alone.c begin_end.c");
        wf_dr_refuse(fx, "begin_end_late.c:4: error: a value that is neither a pointer", drivers[d], "", "--lanes 1 -c end_alone.c begin_end_late.c");
    }
}
#undef BUSTER_WF_DR_ALLOWED
#undef BUSTER_WF_DR_RESTORED

// ---------------------------------------------------------------------------
// 4. options: operands spelled --wf-opt (#5522)
// ---------------------------------------------------------------------------

// They must stay on ordinary buster-cc, even without a buster-opt beside it.
static void wf_dr_literal_operands(WfFx* fx)
{
    wf_dr_mkdir(fx, "iso_opt");
    char driver[BUSTER_WF_FX_PATH];
    snprintf(driver, sizeof(driver), "%s", wf_dr_at(fx, "iso_opt/buster-cc"));
    const bool copied = wf_copy_file(fx->cc, driver) && chmod(driver, 0755) == 0;
    if (wf_fx_need(fx, copied ? 0 : 1, "copying buster-cc"))
    {
        wf_dr_need(fx, "-o --wf-opt", driver, "iso_opt", "-c ../t.c -o --wf-opt");
        wf_dr_need_linked(fx, driver, "iso_opt/--wf-opt", "5");
        wf_dr_need(fx, "-MT --wf-opt", driver, "iso_opt", "-c ../t.c -MD -MF dep.d -MT --wf-opt -o mt.o");
        if (!wf_file_has(wf_dr_at(fx, "iso_opt/dep.d"), "--wf-opt:"))
        {
            wf_fx_fail(fx, "buster-cc -MT --wf-opt: the depfile has no such target");
        }
        wf_dr_refuse(fx, "unsupported option '-Xclang'", driver, "iso_opt", "-c ../t.c -Xclang --wf-opt");
        wf_dr_write(fx, "iso_opt/--wf-opt", "#buster-wf-manifest-v1\njob lit\nsrc ../t.c\nobj lit.o\ndep \ntarget \n");
        wf_dr_need(fx, "--manifest --wf-opt", driver, "iso_opt", "--manifest --wf-opt");
        wf_dr_need_filled(fx, driver, "iso_opt/lit.o");
    }
}

// ---------------------------------------------------------------------------
// 5. options: the host's version of the engine (#5672, cpu.h)
// ---------------------------------------------------------------------------

// buster-cc picks it before anything else runs. A first argument --host-tier=<own> changes nothing; the other tier,
// which this build has no version for (or this CPU lacks), and a name that is neither exit 1 (no signal) with one line
// that says why and write no object; anywhere but first the option is an unsupported one; and a diagnostic after it
// still starts glibc, in the frame the option was dropped from.
static void wf_dr_host_tier(WfFx* fx)
{
    const char* const env_tier = getenv("BUSTER_WF_HOST_TIER");
    const bool v3 = env_tier != NULL && strcmp(env_tier, "v3") == 0;
    const char* const own = v3 ? "v3" : "zen5";
    const char* const other = v3 ? "zen5" : "v3";
    const bool cpu_zen5 = __builtin_cpu_supports("x86-64-v4") != 0 && __builtin_cpu_supports("aes") != 0 && __builtin_cpu_supports("gfni") != 0 &&
                          __builtin_cpu_supports("vaes") != 0 && __builtin_cpu_supports("avx512vbmi") != 0 && __builtin_cpu_supports("avx512vbmi2") != 0 &&
                          __builtin_cpu_supports("avx512vpopcntdq") != 0 && __builtin_cpu_supports("avx512bitalg") != 0 && __builtin_cpu_supports("avx512vnni") != 0;
    const char* const names[3] = { other, "bogus", "" };
    const char* const other_want = !v3 ? "no x86-64-v3 version" : cpu_zen5 ? "no Zen 5 version" : "--host-tier=zen5 needs AVX-512";
    char own_flag[32];
    snprintf(own_flag, sizeof(own_flag), "--host-tier=%s", own);
    wf_dr_mkdir(fx, "tier");
    wf_dr_need(fx, "without --host-tier", fx->cc, "", "-c t.c -o tier/plain.o");
    wf_dr_need(fx, own_flag, fx->cc, "", "%s -c t.c -o tier/own.o", own_flag);
    wf_dr_same(fx, fx->cc, own_flag, "tier/plain.o", "tier/own.o");
    for (uint32_t i = 0u; i < 3u; i += 1u)
    {
        const char* const want = i == 0u ? other_want : "--host-tier takes zen5 or v3";
        const int rc = wf_dr_run(fx, fx->cc, "", "--host-tier=%s -c t.c -o tier/no.o", names[i]);
        char text[1024] = "";
        FILE* const fp = fopen(fx->log, "rb");
        if (fp != NULL)
        {
            text[fread(text, 1u, sizeof(text) - 1u, fp)] = '\0';
            fclose(fp);
        }
        const char* const newline = strchr(text, '\n');
        const bool one_line = newline != NULL && newline[1] == '\0';
        if (rc != 1 || !one_line || strncmp(text, "buster-cc: error: ", sizeof("buster-cc: error: ") - 1u) != 0 || strstr(text, want) == NULL)
        {
            wf_fx_fail(fx, "buster-cc --host-tier=%s: exit %d, not 1 with one line that says why: %s", names[i], rc, text);
        }
        wf_dr_need_absent(fx, "a refused --host-tier", "tier/no.o");
    }
    wf_dr_refuse(fx, own_flag, fx->cc, "", "-c t.c %s -o tier/late.o", own_flag);
    wf_dr_write(fx, "tier/bad.c", "#error stop here\n");
    char none[2][64];
    snprintf(none[0], sizeof(none[0]), "-c tier/bad.c -o tier/bad.o");
    snprintf(none[1], sizeof(none[1]), "%s -c tier/bad.c -o tier/bad.o", own_flag);
    int rc[2];
    for (uint32_t i = 0u; i < 2u; i += 1u)
    {
        rc[i] = wf_dr_exec(fx, fx->cc, "", NULL, NULL, none[i]);
        wf_fx_need(fx, wf_copy_file(fx->log, wf_dr_at(fx, "tier/err%u.txt", i)) ? 0 : 1, "keeping a diagnostic");
    }
    if (!wf_fx_exited_refusing(rc[0]) || rc[1] != rc[0] || !wf_dr_filled(fx, "tier/err0.txt"))
    {
        wf_fx_fail(fx, "buster-cc %s changed a diagnostic's exit: %d against %d", own_flag, rc[1], rc[0]);
    }
    wf_dr_same(fx, fx->cc, own_flag, "tier/err0.txt", "tier/err1.txt");
}

// The levels of -march whose macros don't depend on the machine that asks. The first one is what a driver has without the option.
static const char* const wf_dr_march_levels[] = { "x86-64", "x86-64-v2", "x86-64-v3", "x86-64-v4", "znver5" };
#define BUSTER_WF_DR_MARCHES BUSTER_WF_FX_COUNT(wf_dr_march_levels)

static bool wf_dr_has_text(const WfFxLines* lines, const char* text, size_t length)
{
    bool found = false;
    for (uint32_t i = 0u; !found && i < lines->count; i += 1u)
    {
        found = strncmp(lines->line[i], text, length) == 0 && (lines->line[i][length] == '\0' || lines->line[i][length] == ' ');
    }
    return found;
}

// Which macros -march defines (#7174). clang says it for each level, and of all its lines the ones that some level lacks count: what a level adds, takes
// away and changes. A unit for each level then refuses to compile where one of them is missing, has another value, or is there and shouldn't be.
// buster-opt has clang's at each level, also at -O0. buster-cc and buster-wf compile for baseline x86-64 whatever -march says and keep the
// baseline's macros, but for the 16-byte __sync operations, which -march lets them do. One macro of clang's baseline is in none of the drivers,
// __tune_k8__: once it is, this says so.
static void wf_dr_march_macros(WfFx* fx)
{
    static const char sync16[] = "#define __GCC_HAVE_SYNC_COMPARE_AND_SWAP_16";
    WfFxLines level[BUSTER_WF_DR_MARCHES] = { 0 };
    bool ok = true;
    wf_dr_mkdir(fx, "march");
    wf_dr_write(fx, "march/empty.c", "");
    for (uint32_t m = 0u; m < BUSTER_WF_DR_MARCHES; m += 1u)
    {
        char arguments[128], line[1024];
        snprintf(arguments, sizeof(arguments), "-O0 -march=%s -dM -E march/empty.c", wf_dr_march_levels[m]);
        const char* const out = wf_dr_at(fx, "march/%s.txt", wf_dr_march_levels[m]);
        ok = wf_fx_need(fx, wf_dr_exec(fx, fx->clang, "", NULL, out, arguments), "clang's macros") && ok;
        FILE* const fp = fopen(wf_dr_at(fx, "march/%s.txt", wf_dr_march_levels[m]), "r");
        level[m].ok = fp != NULL;
        while (fp != NULL && fgets(line, sizeof(line), fp) != NULL)
        {
            line[strcspn(line, "\n")] = '\0';
            wf_fx_add(&level[m], "%s", line);
        }
        if (fp != NULL)
        {
            fclose(fp);
        }
        ok = ok && level[m].ok && level[m].count > 100u;
    }
    // Each macro once: the first level that has it lists it.
    WfFxLines moving = { .ok = true };
    for (uint32_t m = 0u; ok && m < BUSTER_WF_DR_MARCHES; m += 1u)
    {
        for (uint32_t i = 0u; i < level[m].count; i += 1u)
        {
            const char* const line = level[m].line[i];
            const size_t name = strlen("#define ") + strcspn(line + strlen("#define "), " (");
            uint32_t same = 0u;
            for (uint32_t other = 0u; other < BUSTER_WF_DR_MARCHES; other += 1u)
            {
                same += wf_dr_has_text(&level[other], line, strlen(line)) ? 1u : 0u;
            }
            if (same != BUSTER_WF_DR_MARCHES && !wf_dr_has_text(&moving, line, name))
            {
                wf_fx_add(&moving, "%.*s", (int)name, line);
            }
        }
    }
    ok = ok && moving.ok && moving.count >= 40u && wf_dr_has_text(&moving, "#define __AVX2__", 16u) && wf_dr_has_text(&moving, sync16, sizeof(sync16) - 1u);
    if (!ok)
    {
        wf_fx_fail(fx, "-march: clang's lists give %u macros that depend on it, and __AVX2__ has to be among them", moving.count);
    }
    // A unit for each level, and the last one for the drivers that stay at the baseline.
    for (uint32_t m = 0u; ok && m <= BUSTER_WF_DR_MARCHES; m += 1u)
    {
        const uint32_t at = m % BUSTER_WF_DR_MARCHES;
        FILE* const fp = fopen(m < BUSTER_WF_DR_MARCHES ? wf_dr_at(fx, "march/%s.c", wf_dr_march_levels[m]) : wf_dr_at(fx, "march/baseline.c"), "w");
        ok = fp != NULL;
        for (uint32_t i = 0u; ok && i < moving.count; i += 1u)
        {
            const char* const name = moving.line[i] + strlen("#define ");
            const char* value = m == BUSTER_WF_DR_MARCHES && strcmp(moving.line[i], sync16) == 0 ? "1" : NULL;
            for (uint32_t k = 0u; value == NULL && strcmp(name, "__tune_k8__") != 0 && k < level[at].count; k += 1u)
            {
                const size_t length = strlen(moving.line[i]);
                value = strncmp(level[at].line[k], moving.line[i], length) == 0 && level[at].line[k][length] == ' ' ? level[at].line[k] + length + 1u : NULL;
            }
            ok = (value == NULL ? fprintf(fp, "#ifdef %s\n_Static_assert(0, \"%s is there\");\n#endif\n", name, name)
                                : fprintf(fp, "#if !defined(%s) || (%s) != (%s)\n_Static_assert(0, \"%s is not %s\");\n#endif\n", name, name, value, name, value)) > 0;
        }
        ok = ok && fputs("int march;\n", fp) >= 0;
        ok = fp != NULL && fclose(fp) == 0 && ok;
        wf_fx_need(fx, ok ? 0 : 1, "a unit of -march's macros");
    }
    char opt_driver[BUSTER_WF_FX_PATH], what[64];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    for (uint32_t m = 0u; ok && m < BUSTER_WF_DR_MARCHES; m += 1u)
    {
        const char* const name = wf_dr_march_levels[m];
        snprintf(what, sizeof(what), "the macros of -march=%s", name);
        wf_dr_need(fx, what, fx->clang, "", "-O0 -march=%s%s -c march/%s.c -o march/clang.o", name, m == 0u ? " -U__tune_k8__" : "", name);
        wf_dr_need(fx, what, opt_driver, "", "-O0 -march=%s -c march/%s.c -o march/o0.o", name, name);
        wf_dr_need(fx, what, opt_driver, "", "-O2 -march=%s -c march/%s.c -o march/o2.o", name, name);
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            wf_dr_need(fx, what, d == 0u ? fx->cc : fx->extra, "", "-march=%s -c march/%s.c -o march/cc.o", name, m == 0u ? name : "baseline");
        }
        // The units tell each level from the next one, in both directions.
        if (m != 0u)
        {
            wf_dr_refuse(fx, "is not 1", opt_driver, "", "-O0 -march=%s -c march/%s.c -o march/no.o", wf_dr_march_levels[m - 1u], name);
            wf_dr_refuse(fx, "is there", opt_driver, "", "-O0 -march=%s -c march/%s.c -o march/no.o", name, wf_dr_march_levels[m - 1u]);
        }
    }
    if (ok)
    {
        wf_dr_need(fx, "the macros without -march", opt_driver, "", "-O0 -c march/x86-64.c -o march/o0.o");
        wf_dr_need(fx, "the macros without -march", fx->cc, "", "-c march/x86-64.c -o march/cc.o");
    }
    wf_fx_free(&moving);
    for (uint32_t m = 0u; m < BUSTER_WF_DR_MARCHES; m += 1u)
    {
        wf_fx_free(&level[m]);
    }
}

// buster-wf --bench-front (#6135): a unit that every pass reads prints its report. One that stops at an #error or a missing
// header is refused with the engine's reason and prints no report, whose time would be that of the part it had read.
static void wf_dr_bench_front(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "bench/good.c", "#define A(x) x\nint f(void) { return A(1); }\n" },
        { "bench/error.c", "#define A(x) x\n#error stop here\nint f(void) { return A(1); }\n" },
        { "bench/missing.c", "#include \"missing.h\"\nint x;\n" },
    };
    static const char report[] = "bench-front (Stages 1-3 warm)";
    static const char* const refused[2][2] = { { "error.c", "#error directive" }, { "missing.c", "'missing.h' file not found" } };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    if (wf_dr_need(fx, "--bench-front of a good unit", fx->extra, "bench", "--bench-front 3 good.c") && !wf_file_has(fx->log, report))
    {
        wf_fx_fail(fx, "--bench-front 3 good.c: no report");
    }
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(refused); i += 1u)
    {
        wf_dr_refuse(fx, refused[i][1], fx->extra, "bench", "--bench-front 3 %s", refused[i][0]);
        if (wf_file_has(fx->log, report))
        {
            wf_fx_fail(fx, "--bench-front 3 %s: a report of a failed pass", refused[i][0]);
        }
    }
}

// A -D definition of any length (#6575), around the 1,024 bytes that the drivers cut it at once and up to the longest argument
// that Linux takes. Its last operation has to arrive, as a macro and as one with a parameter, and -U removes a long name.
static void wf_dr_long_definitions(WfFx* fx)
{
    static const uint32_t lengths[] = { 1021u, 1022u, 1023u, 1024u, 1025u, 1026u, 4097u, 65535u, 65537u, 131069u };
    const uint32_t most = 131072u;
    char* const text = (char*)malloc(2u * most);
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    wf_dr_write(fx, "long.c", "int get(void) { return VALUE; }\n");
    wf_dr_write(fx, "long_call.c", "int get(void) { return VALUE(5); }\n");
    wf_fx_need(fx, text != NULL ? 0 : 1, "memory");
    for (uint32_t i = 0u; i < 6u * BUSTER_WF_FX_COUNT(lengths) && text != NULL; i += 1u)
    {
        const char* const driver = drivers[i / 2u % 3u];
        const bool call = i % 2u != 0u;
        const uint32_t length = lengths[i / 6u]; // of "NAME replacement", without the -D
        uint32_t n = (uint32_t)sprintf(text, "%s", call ? "-DVALUE(x)=x" : "-DVALUE=1");
        while (n + 4u <= length + 2u)
        {
            memcpy(text + n, "+0", 2u);
            n += 2u;
        }
        memset(text + n, ' ', length + 2u - n);
        memcpy(text + length, "+6", 3u);
        const char* const argv[] = { driver, "-std=c17", text, "-c", call ? "long_call.c" : "long.c", "-o", "run/long.o", NULL };
        (void)unlink(wf_dr_at(fx, "run/long.o"));
        const int rc = wf_run_proc((char* const*)argv, fx->out, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT);
        const char* const value = rc == 0 ? wf_dr_linked(fx, "run/long.o") : "-";
        if (strcmp(value, call ? "11" : "7") != 0)
        {
            wf_fx_fail(fx, "%s: a -D definition of %u bytes%s gives %s (exit %d)", wf_dr_name(driver), length, call ? " with a parameter" : "", value, rc);
        }
    }
    for (uint32_t i = 0u; i < 3u && text != NULL; i += 1u)
    {
        char* const removal = text + most;
        uint32_t n = (uint32_t)sprintf(text, "-D");
        memset(text + n, 'a', 3000u);
        memcpy(text + n + 3000u, "=7", 3u);
        sprintf(removal, "-U%.*s", 3000, text + n);
        FILE* const fp = fopen(wf_dr_at(fx, "long_name.c"), "w");
        const int written = fp != NULL ? fprintf(fp, "#ifdef %s\nint get(void) { return %s; }\n#else\nint get(void) { return 3; }\n#endif\n", removal + 2, removal + 2) : -1;
        wf_fx_need(fx, written > 0 && fclose(fp) == 0 ? 0 : 1, "long_name.c");
        for (uint32_t k = 0u; k < 2u; k += 1u)
        {
            const char* const argv[] = { drivers[i], text, k != 0u ? removal : "-w", "-c", "long_name.c", "-o", "run/long.o", NULL };
            const int rc = wf_run_proc((char* const*)argv, fx->out, NULL, fx->log, fx->log, NULL, 0u, BUSTER_WF_FX_TIMEOUT);
            const char* const value = rc == 0 ? wf_dr_linked(fx, "run/long.o") : "-";
            if (strcmp(value, k != 0u ? "3" : "7") != 0)
            {
                wf_fx_fail(fx, "%s: a name of 3,000 bytes with -D%s gives %s (exit %d)", wf_dr_name(drivers[i]), k != 0u ? " and -U" : "", value, rc);
            }
        }
    }
    // -include finds a file whose whole path is longer than 1,024 bytes.
    char deep[1400];
    uint32_t used = (uint32_t)sprintf(deep, "deep");
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        memset(deep + used, 'd', 200u);
        deep[used] = '/';
        used += 200u;
    }
    deep[used] = '\0';
    wf_dr_mkdir(fx, deep);
    char header[1500];
    snprintf(header, sizeof(header), "%s/far.h", deep);
    wf_dr_write(fx, header, "#define FAR 8\n");
    wf_dr_write(fx, "far.c", "int get(void) { return FAR; }\n");
    char arguments[1600];
    snprintf(arguments, sizeof(arguments), "-I%s -include far.h far.c", deep);
    wf_dr_same_value(fx, arguments, "8");
    free(text);
}

static uint32_t wf_dr_count_in_file(const char* path, const char* needle)
{
    uint32_t count = 0u;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        char buf[65536];
        const size_t got = fread(buf, 1u, sizeof(buf) - 1u, fp);
        buf[got] = '\0';
        (void)fclose(fp);
        const size_t nlen = strlen(needle);
        const char* p = buf;
        while (nlen != 0u && (p = strstr(p, needle)) != NULL)
        {
            count += 1u;
            p += nlen;
        }
    }
    return count;
}

static bool wf_dr_is_elf_object(const WfFx* fx, const char* rel)
{
    bool ok = false;
    FILE* const fp = fopen(wf_dr_at(fx, "%s", rel), "rb");
    if (fp != NULL)
    {
        uint8_t magic[4] = { 0u };
        ok = fread(magic, 1u, 4u, fp) == 4u && magic[0] == 0x7fu && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
        (void)fclose(fp);
    }
    return ok;
}

// -pedantic and -pedantic-errors shared warning/error machinery with sizeof(void) and void expressions (#6493).
static void wf_dr_pedantic(WfFx* fx)
{
    static const char rule_msg[] = "invalid application of 'sizeof' to a void type";
    static const WfDrFile files[] = {
        { "ped/t.c", "int f(void) { return sizeof(void); }\n" },
        { "ped/ok.c", "int f(void) { void *p = 0; return (int)(sizeof(void *) + sizeof(p)); }\n" },
        { "ped/exprs.c",
          "typedef const void cvoid_t;\n"
          "extern void ext_v;\n"
          "void vf(void);\n"
          "enum { E1 = sizeof(void) };\n"
          "_Static_assert(sizeof(cvoid_t) == 1, \"ok\");\n"
          "int arr[sizeof(const volatile void)];\n"
          "int f(void *vp, int x) {\n"
          "    int a = (int)sizeof(*vp);\n"
          "    int b = (int)sizeof(vf());\n"
          "    int c = (int)sizeof((void)0);\n"
          "    int d = (int)sizeof(1 ? (void)0 : (void)1);\n"
          "    int e = (int)sizeof(sizeof(void));\n"
          "    int g = (int)sizeof(ext_v);\n"
          "    int h = 0 ? (int)sizeof(void) : 1;\n"
          "    int k = (int)sizeof(x, (void)0);\n"
          "    if (0) { (void)sizeof(void); }\n"
          "    return a + b + c + d + e + g + h + k + E1 + (int)sizeof(arr);\n"
          "}\n" },
        { "ped/order.c",
          "static inline int h1(void) { return (int)sizeof(void); }\n"
          "static inline __attribute__((always_inline)) int h2(void) { return (int)sizeof(void); }\n"
          "int top(void) {\n"
          "    int a = (int)sizeof(void);\n"
          "    int b = h2() + h2();\n"
          "    int c = h1();\n"
          "    return a + b + c + (int)sizeof(void);\n"
          "}\n" },
        { "ped/sys/sysh.h",
          "#define SYS_M sizeof(void)\n"
          "#define SYS_WRAP(x) (1 + (x))\n"
          "static inline int sys_fn(void) { return (int)sizeof(void); }\n" },
        { "ped/usr/usrh.h",
          "#define USR_M sizeof(void)\n"
          "#define USR_MP (sizeof(void))\n"
          "static inline int usr_fn(void) { return (int)sizeof(void); }\n" },
        { "ped/mac.c",
          "#include <sysh.h>\n"
          "#include \"usrh.h\"\n"
          "#define LOC_M sizeof(void)\n"
          "#define LOC_MP (sizeof(void))\n"
          "#define LOC_PAIR (sizeof(void) + sizeof(void))\n"
          "__extension__ int g1 = (int)sizeof(void);\n"
          "int f(void *vp) {\n"
          "    int a = (int)SYS_M + sys_fn();\n"
          "    int b = (int)SYS_WRAP(sizeof(void));\n"
          "    int c = usr_fn() + usr_fn();\n"
          "    int d = (int)USR_M + (int)USR_MP;\n"
          "    int e = (int)LOC_M + (int)LOC_M + (int)LOC_MP + (int)LOC_MP;\n"
          "    int h = (int)LOC_PAIR;\n"
          "    int x1 = __extension__ (int)sizeof(void);\n"
          "    int x2 = (int)(__extension__ (sizeof(void) + sizeof(void)));\n"
          "    int x3 = __extension__ ({ int z = 1; (int)sizeof(void); });\n"
          "    int bad1 = (int)(__extension__ 1 + sizeof(void));\n"
          "    int bad2 = (int)(__extension__ (1) + sizeof(void));\n"
          "    int bad3 = (int)sizeof(__extension__ *vp);\n"
          "    int bad4 = (int)(__extension__ sizeof(int) + sizeof(void));\n"
          "    int bad5 = (int)_Generic(0, int: 1, double: __extension__ sizeof(int) + sizeof(void));\n"
          "    return a + b + c + d + e + h + x1 + x2 + x3 + bad1 + bad2 + bad3 + bad4 + bad5 + g1;\n"
          "}\n" },
        { "ped/sys_ok.c",
          "#include <sysh.h>\n"
          "int f(void) { return (int)SYS_M + sys_fn(); }\n" },
        { "ped/ext_ok.c",
          "int g(int);\n"
          "extern int a[2];\n"
          "__extension__ int g1 = (int)sizeof(void);\n"
          "int f(void) {\n"
          "    int x1 = __extension__ (int)sizeof(void);\n"
          "    int x2 = (int)(__extension__ (sizeof(void) + sizeof(void)));\n"
          "    int x3 = __extension__ ({ int z = 1; (int)sizeof(void); });\n"
          "    int x4 = (int)(__extension__ (sizeof(int) + sizeof(void)));\n"
          "    int x5 = __extension__ g((int)sizeof(void));\n"
          "    int x6 = __extension__ a[sizeof(void)];\n"
          "    int x7 = __extension__ (g)((int)sizeof(void));\n"
          "    __extension__ int arr[] = {1}, x8 = (int)sizeof(void);\n"
          "    __extension__ struct __attribute__((packed)) { int i; } s = {(int)sizeof(void)};\n"
          "    int x9 = 0;\n"
          "    __extension__ (x9 = (int)sizeof(void));\n"
          "    int x10 = __extension__ (int[1][1]){{(int)sizeof(void)}}[0][0];\n"
          "    return g1 + x1 + x2 + x3 + x4 + x5 + x6 + x7 + arr[0] + x8 + s.i + x9 + x10;\n"
          "}\n" },
        { "ped/ext_bin.c",
          "int f(void) { return (int)(__extension__ sizeof(int) + sizeof(void)); }\n" },
        { "ped/ext_bin_gen.c",
          "int f(void) { return (int)_Generic(0, int: 1, double: __extension__ sizeof(int) + sizeof(void)); }\n" },
        { "ped/ext_call_bin.c",
          "int g(int);\n"
          "int f(void) { return (int)(__extension__ g(0) + sizeof(void)); }\n" },
        { "ped/ext_decl_semi.c",
          "int f(void) { __extension__ int arr[] = {1}; int x = (int)sizeof(void); return arr[0] + x; }\n" },
        { "ped/ext_nested_paren.c",
          "int f(void) { return (int)(__extension__ (__extension__ 1) + sizeof(void)); }\n" },
        { "ped/ext_repeat_assign.c",
          "int f(void) { int x; __extension__ __extension__ x = (int)sizeof(void); return x; }\n" },
        { "ped/ext_member_nested.c",
          "struct A { __extension__ struct { int a[sizeof(void)]; } inner; int b[sizeof(void)]; };\n"
          "int f(void) { return (int)sizeof(struct A); }\n" },
        { "ped/ext_alignas_arg.c",
          "struct B { _Alignas(__extension__ 4) int a[sizeof(void)]; };\n"
          "int f(void) { return (int)sizeof(struct B); }\n" },
        { "ped/ext_nested_init_plus.c",
          "int f(void) { return __extension__ (int[1][1]){{1}}[0][0] + (int)sizeof(void); }\n" },
        { "ped/spec.c",
          "struct S { int a[4]; };\n"
          "int spec(int x) {\n"
          "    const int k = (int)sizeof(void);\n"
          "    int arr[k];\n"
          "    int o = (int)__builtin_offsetof(struct S, a[sizeof(void)]);\n"
          "    int r = (sizeof(void) == 1) ? (arr[0] = x) : 2;\n"
          "    return o + r;\n"
          "}\n" },
        { "ped/wberr.c",
          "int f(void) {\n"
          "    int a = (int)sizeof(void);\n"
          "    return a + missing_ident;\n"
          "}\n" },
        { "ped/fb.c",
          "int f(void) {\n"
          "    int a = (int)sizeof(void);\n"
          "    _Complex double z = 1.0;\n"
          "    int b = (int)sizeof(void);\n"
          "    return a + b + (int)__real__ z;\n"
          "}\n" },
        { "ped/fb_after.c",
          "int f(void) {\n"
          "    _Complex double z = 1.0;\n"
          "    int b = (int)sizeof(void);\n"
          "    return b + (int)__real__ z;\n"
          "}\n" },
        { "ped/fb_valid.c",
          "int f(void) {\n"
          "    _Complex double z = 1.0;\n"
          "    return (int)__real__ z;\n"
          "}\n" },
        { "ped/batch/shared.h", "enum { SHARED_SZ = sizeof(void) };\n" },
        { "ped/batch/u1.c", "#include \"shared.h\"\nint u1(void) { return SHARED_SZ; }\n" },
        { "ped/batch/u2.c", "#include \"shared.h\"\nint u2(void) { return SHARED_SZ; }\n" },
        { "ped/pre/ph.h",
          "typedef int my_i;\n"
          "static inline my_i ph_warn(void) { return (int)sizeof(void); }\n"
          "static inline my_i ph_clean(void) { return (int)sizeof(void *); }\n"
          "__extension__ static inline my_i ph_ext(void) { return (int)sizeof(void); }\n" },
        { "ped/pre/p1.c", "#include \"ph.h\"\nint p1(void) { return ph_warn(); }\n" },
        { "ped/pre/p2.c", "#include \"ph.h\"\nint p2(void) { return ph_warn(); }\n" },
        { "ped/pre/p3.c", "#include \"ph.h\"\nint p3(void) { return ph_clean() + ph_ext(); }\n" },
        { "ped/presys/sys/sh.h",
          "enum { SYS_E = sizeof(void) };\n"
          "static inline int sh_fn(void) { return (int)sizeof(void); }\n" },
        { "ped/presys/s1.c", "#include <sh.h>\nint s1(void) { return sh_fn() + SYS_E; }\n" },
        { "ped/presys/s2.c", "#include <sh.h>\nint s2(void) { return sh_fn() + SYS_E; }\n" },
        { "ped/presys/s3.c", "#include <sh.h>\nint s3(void) { return sh_fn() + SYS_E; }\n" },
        { "ped/unity/part.c", "static inline int unity_helper(void) {\n    return (int)sizeof(void);\n}\n" },
        { "ped/unity/unity.c", "#include \"part.c\"\nint main_u(void) { return unity_helper() + unity_helper(); }\n" },
        { "ped/man/m1.c", "int f(void) { return (int)sizeof(void); }\n" },
        { "ped/man/man.txt", "#buster-wf-manifest-v1\njob j1\nsrc m1.c\nobj m1.o\ndep m1.d\ntarget m1.o\n" },
    };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));

    char opt_driver[BUSTER_WF_FX_PATH];
    const char* const cc_base = wf_dr_name(fx->cc);
    snprintf(opt_driver, sizeof(opt_driver), "%.*s%s", (int)(cc_base - fx->cc), fx->cc,
             strcmp(cc_base, "wf-edit-cc") == 0 ? "wf-edit-opt" : "buster-opt");
    const bool have_opt = access(opt_driver, X_OK) == 0;
    const char* const drivers[2] = { fx->cc, opt_driver };
    const char* const extra_flags[2] = { "", "-O2" };
    const char* const verify_flags[2] = { "", "-O2 --opt-strict --opt-verify" };
    const uint32_t ndrv = have_opt ? 2u : 1u;

    // 1. Core GNU/ISO/-pedantic/-pedantic-errors matrix + output & depfile freshness/removal hygiene.
    static const struct
    {
        const char* flags;
        bool want_fail;
        uint32_t want_warns;
        uint32_t want_errs;
    } modes[] = {
        { "-std=gnu17", false, 0u, 0u },
        { "-std=c17", false, 0u, 0u },
        { "-std=gnu17 -pedantic", false, 1u, 0u },
        { "-std=c17 -pedantic", false, 1u, 0u },
        { "-std=gnu17 -pedantic-errors", true, 0u, 1u },
        { "-std=c17 -pedantic-errors", true, 0u, 1u },
        { "-std=c17 -pedantic-errors -pedantic", true, 0u, 1u },
    };
    for (uint32_t di = 0u; di < ndrv; di += 1u)
    {
        for (uint32_t mi = 0u; mi < BUSTER_WF_FX_COUNT(modes); mi += 1u)
        {
            wf_dr_write(fx, "ped/out.o", "STALE_OBJ");
            wf_dr_write(fx, "ped/out.d", "STALE_DEP");
            const int rc = wf_dr_run(fx, drivers[di], "ped", "%s %s -MD -MF out.d -c t.c -o out.o",
                                     verify_flags[di], modes[mi].flags);
            const uint32_t nw = wf_dr_count_in_file(fx->log, "t.c:1: warning: invalid application of 'sizeof' to a void type");
            const uint32_t ne = wf_dr_count_in_file(fx->log, "t.c:1: error: invalid application of 'sizeof' to a void type");
            if ((modes[mi].want_fail ? !wf_fx_exited_refusing(rc) : rc != 0) || nw != modes[mi].want_warns || ne != modes[mi].want_errs)
            {
                wf_fx_fail(fx, "%s %s on ped/t.c: rc=%d warns=%u errs=%u (want fail=%d w=%u e=%u)",
                           wf_dr_name(drivers[di]), modes[mi].flags, rc, nw, ne, (int)modes[mi].want_fail,
                           modes[mi].want_warns, modes[mi].want_errs);
                wf_fx_print_file(fx->log);
            }
            if (modes[mi].want_fail)
            {
                wf_dr_need_absent(fx, "pedantic-errors stale object", "ped/out.o");
                wf_dr_need_absent(fx, "pedantic-errors stale depfile", "ped/out.d");
            }
            else
            {
                if (!wf_dr_is_elf_object(fx, "ped/out.o") || !wf_file_has(wf_dr_at(fx, "ped/out.d"), "out.o:") ||
                    wf_file_has(wf_dr_at(fx, "ped/out.d"), "STALE_DEP"))
                {
                    wf_fx_fail(fx, "%s %s: expected fresh ELF out.o and fresh out.d", wf_dr_name(drivers[di]), modes[mi].flags);
                }
            }
        }
    }

    // 2. Valid control sizeof(void *) is silent and byte-identical in every mode.
    for (uint32_t di = 0u; di < ndrv; di += 1u)
    {
        wf_dr_need(fx, "ped/ok base", drivers[di], "ped", "%s -std=c17 -c ok.c -o ok0.o", verify_flags[di]);
        wf_dr_need(fx, "ped/ok -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c ok.c -o ok1.o", verify_flags[di]);
        if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
        {
            wf_fx_fail(fx, "%s -pedantic warned on valid sizeof(void *)", wf_dr_name(drivers[di]));
        }
        wf_dr_need(fx, "ped/ok -pedantic-errors", drivers[di], "ped", "%s -std=c17 -pedantic-errors -c ok.c -o ok2.o", verify_flags[di]);
        if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
        {
            wf_fx_fail(fx, "%s -pedantic-errors warned on valid sizeof(void *)", wf_dr_name(drivers[di]));
        }
        wf_dr_same(fx, drivers[di], "sizeof(void *) -pedantic", "ped/ok0.o", "ped/ok1.o");
        wf_dr_same(fx, drivers[di], "sizeof(void *) -pedantic-errors", "ped/ok0.o", "ped/ok2.o");
    }

    // 3. All void expression forms, deterministic order, macros, -isystem, __extension__, speculative rollback, unity.
    for (uint32_t di = 0u; di < ndrv; di += 1u)
    {
        if (wf_dr_need(fx, "ped/exprs -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c exprs.c -o exprs.o", verify_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, rule_msg);
            if (n != 12u || !wf_file_has(fx->log, "exprs.c:4: warning:") || !wf_file_has(fx->log, "exprs.c:16: warning:"))
            {
                wf_fx_fail(fx, "%s ped/exprs.c: expected 12 warnings (lines 4..16), got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        if (wf_dr_need(fx, "ped/order -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c order.c -o order.o", verify_flags[di]))
        {
            wf_fx_need(fx, wf_copy_file(fx->log, wf_dr_at(fx, "ped/order_%u.log", di)) ? 0 : 1, "copy order log");
            const uint32_t n = wf_dr_count_in_file(fx->log, rule_msg);
            if (n != 4u)
            {
                wf_fx_fail(fx, "%s ped/order.c: expected 4 warnings (deduped always_inline), got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        if (wf_dr_need(fx, "ped/mac -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -isystem sys -I usr -c mac.c -o mac.o", extra_flags[di]))
        {
            wf_fx_need(fx, wf_copy_file(fx->log, wf_dr_at(fx, "ped/mac_%u.log", di)) ? 0 : 1, "copy mac log");
            const uint32_t n = wf_dr_count_in_file(fx->log, rule_msg);
            if (n != 15u || !wf_file_has(fx->log, "mac.c:9: warning:") || !wf_file_has(fx->log, "mac.c:17: warning:") ||
                !wf_file_has(fx->log, "mac.c:18: warning:") || !wf_file_has(fx->log, "mac.c:19: warning:") ||
                !wf_file_has(fx->log, "mac.c:20: warning:") || !wf_file_has(fx->log, "mac.c:21: warning:") ||
                !wf_file_has(fx->log, "usrh.h:3: warning:") || wf_file_has(fx->log, "sysh.h"))
            {
                wf_fx_fail(fx, "%s ped/mac.c: unexpected warning set (count=%u)", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_need(fx, "ped/sys_ok -pedantic-errors", drivers[di], "ped", "%s -std=c17 -pedantic-errors -isystem sys -c sys_ok.c -o sys_ok.o", verify_flags[di]);
        wf_dr_need(fx, "ped/ext_ok -pedantic-errors", drivers[di], "ped", "%s -std=c17 -pedantic-errors -c ext_ok.c -o ext_ok.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/ext_bin -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c ext_bin.c -o ext_bin.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "ext_bin.c:1: warning: invalid application of 'sizeof' to a void type");
            if (n != 1u)
            {
                wf_fx_fail(fx, "%s ped/ext_bin.c: expected 1 warning, got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "ext_bin.c:1: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                     "%s -std=c17 -pedantic-errors -c ext_bin.c -o ext_bin_e.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/ext_bin_gen -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c ext_bin_gen.c -o ext_bin_gen.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "ext_bin_gen.c:1: warning: invalid application of 'sizeof' to a void type");
            if (n != 1u)
            {
                wf_fx_fail(fx, "%s ped/ext_bin_gen.c: expected 1 warning, got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "ext_bin_gen.c:1: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                     "%s -std=c17 -pedantic-errors -c ext_bin_gen.c -o ext_bin_gen_e.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/ext_call_bin -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c ext_call_bin.c -o ext_call_bin.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "ext_call_bin.c:2: warning: invalid application of 'sizeof' to a void type");
            if (n != 1u)
            {
                wf_fx_fail(fx, "%s ped/ext_call_bin.c: expected 1 warning, got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "ext_call_bin.c:2: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                     "%s -std=c17 -pedantic-errors -c ext_call_bin.c -o ext_call_bin_e.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/ext_decl_semi -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c ext_decl_semi.c -o ext_decl_semi.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "ext_decl_semi.c:1: warning: invalid application of 'sizeof' to a void type");
            if (n != 1u)
            {
                wf_fx_fail(fx, "%s ped/ext_decl_semi.c: expected 1 warning, got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "ext_decl_semi.c:1: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                     "%s -std=c17 -pedantic-errors -c ext_decl_semi.c -o ext_decl_semi_e.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/ext_nested_paren -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c ext_nested_paren.c -o ext_nested_paren.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "ext_nested_paren.c:1: warning: invalid application of 'sizeof' to a void type");
            if (n != 1u)
            {
                wf_fx_fail(fx, "%s ped/ext_nested_paren.c: expected 1 warning, got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "ext_nested_paren.c:1: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                     "%s -std=c17 -pedantic-errors -c ext_nested_paren.c -o ext_nested_paren_e.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/ext_repeat_assign -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c ext_repeat_assign.c -o ext_repeat_assign.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "ext_repeat_assign.c:1: warning: invalid application of 'sizeof' to a void type");
            if (n != 1u)
            {
                wf_fx_fail(fx, "%s ped/ext_repeat_assign.c: expected 1 warning, got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "ext_repeat_assign.c:1: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                     "%s -std=c17 -pedantic-errors -c ext_repeat_assign.c -o ext_repeat_assign_e.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/ext_member_nested -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c ext_member_nested.c -o ext_member_nested.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "ext_member_nested.c:1: warning: invalid application of 'sizeof' to a void type");
            if (n != 1u)
            {
                wf_fx_fail(fx, "%s ped/ext_member_nested.c: expected 1 warning, got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "ext_member_nested.c:1: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                     "%s -std=c17 -pedantic-errors -c ext_member_nested.c -o ext_member_nested_e.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/ext_alignas_arg -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c ext_alignas_arg.c -o ext_alignas_arg.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "ext_alignas_arg.c:1: warning: invalid application of 'sizeof' to a void type");
            if (n != 1u)
            {
                wf_fx_fail(fx, "%s ped/ext_alignas_arg.c: expected 1 warning, got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "ext_alignas_arg.c:1: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                     "%s -std=c17 -pedantic-errors -c ext_alignas_arg.c -o ext_alignas_arg_e.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/ext_nested_init_plus -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c ext_nested_init_plus.c -o ext_nested_init_plus.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "ext_nested_init_plus.c:1: warning: invalid application of 'sizeof' to a void type");
            if (n != 1u)
            {
                wf_fx_fail(fx, "%s ped/ext_nested_init_plus.c: expected 1 warning, got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "ext_nested_init_plus.c:1: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                     "%s -std=c17 -pedantic-errors -c ext_nested_init_plus.c -o ext_nested_init_plus_e.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/spec -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c spec.c -o spec.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, rule_msg);
            if (n != 3u)
            {
                wf_fx_fail(fx, "%s ped/spec.c: expected 3 warnings (no speculative duplicate), got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, rule_msg, drivers[di], "ped", "%s -std=c17 -pedantic-errors -c spec.c -o spec_e.o", extra_flags[di]);
        if (wf_dr_need(fx, "ped/unity -pedantic", drivers[di], "ped/unity", "%s -std=c17 -pedantic -c unity.c -o unity.o", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "part.c:2: warning: invalid application of 'sizeof' to a void type");
            if (n != 1u)
            {
                wf_fx_fail(fx, "%s ped/unity.c: expected 1 warning at part.c:2, got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        // Warning before fatal error: warning appears first, stale outputs removed, exit 1.
        wf_dr_write(fx, "ped/wberr.o", "STALE_OBJ");
        wf_dr_write(fx, "ped/wberr.d", "STALE_DEP");
        wf_dr_refuse(fx, "use of undeclared identifier 'missing_ident'", drivers[di], "ped",
                     "%s -std=c17 -pedantic -MD -MF wberr.d -c wberr.c -o wberr.o", extra_flags[di]);
        wf_dr_need_absent(fx, "warning-before-error stale object", "ped/wberr.o");
        wf_dr_need_absent(fx, "warning-before-error stale depfile", "ped/wberr.d");
        {
            FILE* const fp = fopen(fx->log, "rb");
            char buf[4096] = "";
            if (fp != NULL)
            {
                buf[fread(buf, 1u, sizeof(buf) - 1u, fp)] = '\0';
                (void)fclose(fp);
            }
            const char* const pw = strstr(buf, "wberr.c:2: warning:");
            const char* const pe = strstr(buf, "wberr.c:3: error:");
            if (pw == NULL || pe == NULL || pw > pe)
            {
                wf_fx_fail(fx, "%s ped/wberr.c: warning must precede error: %s", wf_dr_name(drivers[di]), buf);
            }
        }
        // Repeated inputs sharing a user header in one batch: every affected TU is diagnosed.
        if (wf_dr_need(fx, "ped/batch -pedantic", drivers[di], "ped/batch", "%s -std=c17 -pedantic -c u1.c u2.c", extra_flags[di]))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, "shared.h:1: warning: invalid application of 'sizeof' to a void type");
            if (n != 2u)
            {
                wf_fx_fail(fx, "%s ped/batch: expected 2 warnings (one per TU), got %u", wf_dr_name(drivers[di]), n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "shared.h:1: error: invalid application of 'sizeof' to a void type", drivers[di], "ped/batch",
                     "%s -std=c17 -pedantic-errors -c u1.c -o u1e.o", extra_flags[di]);
    }
    if (have_opt)
    {
        wf_dr_same(fx, opt_driver, "deterministic warning order cc vs opt", "ped/order_0.log", "ped/order_1.log");
        wf_dr_same(fx, opt_driver, "macro/header warning parity cc vs opt", "ped/mac_0.log", "ped/mac_1.log");

        // 4. Optimizer fallback + --opt-strict contracts.
        if (wf_dr_need(fx, "ped/fb -O2 -pedantic", opt_driver, "ped", "-O2 -std=c17 -pedantic -c fb.c -o fb.o"))
        {
            const uint32_t n = wf_dr_count_in_file(fx->log, rule_msg);
            if (n != 2u || !wf_file_has(fx->log, "fb.c:2: warning:") || !wf_file_has(fx->log, "fb.c:4: warning:"))
            {
                wf_fx_fail(fx, "buster-opt -O2 -pedantic ped/fb.c: expected 2 deduped warnings across fallback, got %u", n);
                wf_fx_print_file(fx->log);
            }
        }
        wf_dr_refuse(fx, "fb.c:2: error: invalid application of 'sizeof' to a void type", opt_driver, "ped",
                     "-O2 --opt-strict -std=c17 -pedantic-errors -c fb.c -o fb_s.o");
        wf_dr_refuse(fx, "fb_after.c:3: error: invalid application of 'sizeof' to a void type", opt_driver, "ped",
                     "-O2 --opt-strict -std=c17 -pedantic-errors -c fb_after.c -o fb_as.o");
        wf_dr_need(fx, "ped/fb_valid fallback under -pedantic-errors", opt_driver, "ped",
                   "-O2 -std=c17 -pedantic-errors -c fb_valid.c -o fb_v.o");
        wf_dr_refuse(fx, "--opt-strict", opt_driver, "ped",
                     "-O2 --opt-strict -std=c17 -pedantic-errors -c fb_valid.c -o fb_vs.o");
    }

    // 5. Preamble reuse with deferred inline warnings and clean system headers.
    if (wf_dr_need(fx, "ped/pre deferred inline", fx->cc, "ped/pre", "-std=c17 -pedantic -c p1.c p2.c p3.c"))
    {
        const uint32_t n = wf_dr_count_in_file(fx->log, "ph.h:2: warning: invalid application of 'sizeof' to a void type");
        if (n != 2u)
        {
            wf_fx_fail(fx, "ped/pre: expected 2 warnings, got %u", n);
            wf_fx_print_file(fx->log);
        }
    }
    if (wf_dr_need(fx, "ped/presys -isystem batch", fx->cc, "ped/presys", "-std=c17 -pedantic -isystem sys -c s1.c s2.c s3.c"))
    {
        if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
        {
            wf_fx_fail(fx, "ped/presys: expected 0 warnings");
            wf_fx_print_file(fx->log);
        }
    }

    // 6. Many-warning scaling (256 warnings in one TU -> WfDiagBuf growth + heapsort).
    {
        FILE* const fp = fopen(wf_dr_at(fx, "ped/many.c"), "wb");
        if (wf_fx_need(fx, fp != NULL ? 0 : 1, "ped/many.c"))
        {
            fputs("int many(void) {\n    int s = 0;\n", fp);
            for (uint32_t i = 0u; i < 256u; i += 1u)
            {
                fputs("    s += (int)sizeof(void);\n", fp);
            }
            fputs("    return s;\n}\n", fp);
            (void)fclose(fp);
            for (uint32_t di = 0u; di < ndrv; di += 1u)
            {
                if (wf_dr_need(fx, "ped/many -pedantic", drivers[di], "ped", "%s -std=c17 -pedantic -c many.c -o many.o", extra_flags[di]))
                {
                    const uint32_t n = wf_dr_count_in_file(fx->log, rule_msg);
                    if (n != 256u || !wf_file_has(fx->log, "many.c:3: warning:") || !wf_file_has(fx->log, "many.c:258: warning:"))
                    {
                        wf_fx_fail(fx, "%s ped/many.c: expected 256 warnings (lines 3..258), got %u", wf_dr_name(drivers[di]), n);
                    }
                }
            }
        }
    }

    // 7. Manifest mode hygiene with -pedantic and -pedantic-errors.
    wf_dr_write(fx, "ped/man/m1.o", "STALE_OBJ");
    wf_dr_write(fx, "ped/man/m1.d", "STALE_DEP");
    if (wf_dr_need(fx, "ped/man -pedantic", fx->cc, "ped/man", "-std=c17 -pedantic --manifest man.txt"))
    {
        if (wf_dr_count_in_file(fx->log, "m1.c:1: warning: [request j1] invalid application of 'sizeof' to a void type") != 1u ||
            !wf_dr_is_elf_object(fx, "ped/man/m1.o") || !wf_file_has(wf_dr_at(fx, "ped/man/m1.d"), "m1.o:"))
        {
            wf_fx_fail(fx, "ped/man -pedantic: expected 1 [request j1] warning and fresh outputs");
            wf_fx_print_file(fx->log);
        }
    }
    wf_dr_write(fx, "ped/man/m1.o", "STALE_OBJ");
    wf_dr_write(fx, "ped/man/m1.d", "STALE_DEP");
    wf_dr_refuse(fx, "m1.c:1: error: [request j1] invalid application of 'sizeof' to a void type",
                 fx->cc, "ped/man", "-std=c17 -pedantic-errors --manifest man.txt");
    wf_dr_need_absent(fx, "manifest pedantic-errors stale object", "ped/man/m1.o");
    wf_dr_need_absent(fx, "manifest pedantic-errors stale depfile", "ped/man/m1.d");

    // 8. Unchosen _Generic associations and __extension__ scope across deferred/captured/inlined bodies (#6493).
    {
        static const WfDrFile rev_files[] = {
            { "ped/gen_unchosen.c",
              "int f(void) { return _Generic(0, int: 1, default: (int)sizeof(void)); }\n" },
            { "ped/gen_cases.c",
              "int h(int x);\n"
              "enum { GE = _Generic(0, int: 1, default: (int)sizeof(void)) };\n"
              "int f(void *p) {\n"
              "    int a = _Generic(0, int: 1, double: (int)sizeof(*p));\n"
              "    int b = _Generic(0, int: 1, double: _Generic(1.0, double: 2, default: (int)sizeof(void)));\n"
              "    int c = _Generic(h((int)sizeof(void)), int: 1, default: 2);\n"
              "    int d = _Generic(0, int: 1, default: ({ void *q = 0; (int)sizeof(*q); }));\n"
              "    int e = (int)sizeof(h((int)sizeof(void)));\n"
              "    return a + b + c + d + e + GE;\n"
              "}\n" },
            { "ped/gen_ok.c",
              "int f(int *ip) {\n"
              "    int a = _Generic(0, int: 1, char *: (int)sizeof(*ip));\n"
              "    int b = _Generic(0, int: 1, double: (int)sizeof(void *));\n"
              "    int c = __extension__ _Generic(0, int: 1, default: (int)sizeof(void));\n"
              "    int d = _Generic(0, int: 1, default: __extension__ (int)sizeof(void));\n"
              "    return a + b + c + d;\n"
              "}\n" },
            { "ped/ext_fn.c",
              "__extension__ static inline int inner(void) { return (int)sizeof(void); }\n"
              "int f(void) { return inner(); }\n" },
            { "ped/ext_fn_ok.c",
              "static inline int fwd_then_ext(void);\n"
              "__extension__ static inline int fwd_then_ext(void) { return (int)sizeof(void); }\n"
              "__extension__ static inline __attribute__((always_inline)) int ai_ext(int x) { return x + (int)sizeof(void); }\n"
              "__extension__ int plain_ext(void) { return (int)sizeof(void); }\n"
              "int caller(void) { return fwd_then_ext() + fwd_then_ext() + ai_ext(1) + ai_ext(2) + plain_ext(); }\n" },
            { "ped/ext_fn_nobleed.c",
              "__extension__ static inline int inner_ext(void) { return (int)sizeof(void); }\n"
              "int after_inline(void) { return inner_ext() + (int)sizeof(void); }\n"
              "__extension__ int f_ext(void) { return (int)sizeof(void); }\n"
              "int after_plain(void) { return f_ext() + (int)sizeof(void); }\n"
              "__extension__ static inline int fwd_ext_only(void);\n"
              "static inline int fwd_ext_only(void) { return (int)sizeof(void); }\n"
              "static inline __attribute__((always_inline)) int ai_bad(void) { return (int)sizeof(void); }\n"
              "__extension__ int caller_ext(void) { return ai_bad() + ai_bad() + fwd_ext_only() + fwd_ext_only(); }\n" },
        };
        static const char* const stds[2] = { "-std=c17", "-std=gnu17" };
        wf_dr_write_files(fx, rev_files, BUSTER_WF_FX_COUNT(rev_files));

        // Multi-tile (non-in_tile_lazy) __extension__ static inline test (>64K tokens -> out-of-tile deferred store).
        FILE* const bfp = fopen(wf_dr_at(fx, "ped/ext_big.c"), "wb");
        if (wf_fx_need(fx, bfp != NULL ? 0 : 1, "ped/ext_big.c"))
        {
            fputs("__extension__ static inline int big_ext(void) { return (int)sizeof(void); }\n", bfp);
            for (uint32_t i = 0u; i < 18000u; i += 1u)
            {
                fprintf(bfp, "extern int pad_%u;\n", i);
            }
            fputs("int big_ok(void) { return big_ext(); }\n", bfp);
            (void)fclose(bfp);
        }

        for (uint32_t di = 0u; di < ndrv; di += 1u)
        {
            for (uint32_t si = 0u; si < 2u; si += 1u)
            {
                // Unchosen _Generic arm: warn under -pedantic keeping fresh outputs; error under -pedantic-errors removing stale outputs.
                wf_dr_write(fx, "ped/gen_u.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/gen_u.d", "STALE_DEP");
                if (wf_dr_need(fx, "ped/gen_unchosen -pedantic", drivers[di], "ped",
                               "%s %s -pedantic -MD -MF gen_u.d -c gen_unchosen.c -o gen_u.o", verify_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, "gen_unchosen.c:1: warning: invalid application of 'sizeof' to a void type");
                    if (nw != 1u || !wf_dr_is_elf_object(fx, "ped/gen_u.o") || !wf_file_has(wf_dr_at(fx, "ped/gen_u.d"), "gen_u.o:"))
                    {
                        wf_fx_fail(fx, "%s %s -pedantic ped/gen_unchosen.c: expected 1 warning and fresh outputs, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                wf_dr_write(fx, "ped/gen_u.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/gen_u.d", "STALE_DEP");
                wf_dr_refuse(fx, "gen_unchosen.c:1: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                             "%s %s -pedantic-errors -MD -MF gen_u.d -c gen_unchosen.c -o gen_u.o", verify_flags[di], stds[si]);
                wf_dr_need_absent(fx, "gen_unchosen stale object", "ped/gen_u.o");
                wf_dr_need_absent(fx, "gen_unchosen stale depfile", "ped/gen_u.d");

                // Valid and __extension__-suppressed _Generic controls stay silent.
                if (wf_dr_need(fx, "ped/gen_ok -pedantic-errors", drivers[di], "ped",
                               "%s %s -pedantic-errors -c gen_ok.c -o gen_ok.o", verify_flags[di], stds[si]))
                {
                    if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
                    {
                        wf_fx_fail(fx, "%s %s -pedantic-errors ped/gen_ok.c: unexpected diagnostic", wf_dr_name(drivers[di]), stds[si]);
                        wf_fx_print_file(fx->log);
                    }
                }

                // __extension__ static inline callee: silent under both -pedantic and -pedantic-errors with fresh outputs.
                wf_dr_write(fx, "ped/ext_fn.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/ext_fn.d", "STALE_DEP");
                if (wf_dr_need(fx, "ped/ext_fn -pedantic", drivers[di], "ped",
                               "%s %s -pedantic -MD -MF ext_fn.d -c ext_fn.c -o ext_fn.o", verify_flags[di], stds[si]))
                {
                    if (wf_dr_count_in_file(fx->log, rule_msg) != 0u || !wf_dr_is_elf_object(fx, "ped/ext_fn.o") ||
                        !wf_file_has(wf_dr_at(fx, "ped/ext_fn.d"), "ext_fn.o:"))
                    {
                        wf_fx_fail(fx, "%s %s -pedantic ped/ext_fn.c: expected 0 warnings and fresh outputs",
                                   wf_dr_name(drivers[di]), stds[si]);
                        wf_fx_print_file(fx->log);
                    }
                }
                wf_dr_write(fx, "ped/ext_fn.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/ext_fn.d", "STALE_DEP");
                if (wf_dr_need(fx, "ped/ext_fn -pedantic-errors", drivers[di], "ped",
                               "%s %s -pedantic-errors -MD -MF ext_fn.d -c ext_fn.c -o ext_fn.o", verify_flags[di], stds[si]))
                {
                    if (wf_dr_count_in_file(fx->log, rule_msg) != 0u || !wf_dr_is_elf_object(fx, "ped/ext_fn.o") ||
                        !wf_file_has(wf_dr_at(fx, "ped/ext_fn.d"), "ext_fn.o:"))
                    {
                        wf_fx_fail(fx, "%s %s -pedantic-errors ped/ext_fn.c: expected 0 diagnostics and fresh outputs",
                                   wf_dr_name(drivers[di]), stds[si]);
                        wf_fx_print_file(fx->log);
                    }
                }
            }

            // Nested, constant-expression, controlling-expr, and statement-expr _Generic cases.
            if (wf_dr_need(fx, "ped/gen_cases -pedantic", drivers[di], "ped",
                           "%s -std=c17 -pedantic -c gen_cases.c -o gen_cases.o", extra_flags[di]))
            {
                wf_fx_need(fx, wf_copy_file(fx->log, wf_dr_at(fx, "ped/gen_cases_%u.log", di)) ? 0 : 1, "copy gen_cases log");
                const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                if (nw != 6u || !wf_file_has(fx->log, "gen_cases.c:2: warning:") || !wf_file_has(fx->log, "gen_cases.c:4: warning:") ||
                    !wf_file_has(fx->log, "gen_cases.c:5: warning:") || !wf_file_has(fx->log, "gen_cases.c:6: warning:") ||
                    !wf_file_has(fx->log, "gen_cases.c:7: warning:") || !wf_file_has(fx->log, "gen_cases.c:8: warning:"))
                {
                    wf_fx_fail(fx, "%s ped/gen_cases.c: expected 6 warnings (lines 2,4,5,6,7,8), got %u", wf_dr_name(drivers[di]), nw);
                    wf_fx_print_file(fx->log);
                }
            }
            wf_dr_refuse(fx, "gen_cases.c:2: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                         "%s -std=c17 -pedantic-errors -c gen_cases.c -o gen_cases_e.o", extra_flags[di]);

            // Extended valid __extension__ function forms (forward decl, always_inline, plain, multi-tile).
            if (wf_dr_need(fx, "ped/ext_fn_ok -pedantic-errors", drivers[di], "ped",
                           "%s -std=c17 -pedantic-errors -c ext_fn_ok.c -o ext_fn_ok.o", verify_flags[di]))
            {
                if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
                {
                    wf_fx_fail(fx, "%s ped/ext_fn_ok.c: expected 0 diagnostics", wf_dr_name(drivers[di]));
                    wf_fx_print_file(fx->log);
                }
            }
            if (wf_dr_need(fx, "ped/ext_big -pedantic-errors", drivers[di], "ped",
                           "%s -std=c17 -pedantic-errors -c ext_big.c -o ext_big.o", verify_flags[di]))
            {
                if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
                {
                    wf_fx_fail(fx, "%s ped/ext_big.c: expected 0 diagnostics", wf_dr_name(drivers[di]));
                    wf_fx_print_file(fx->log);
                }
            }

            // Non-bleed and TU-wide uniqueness: next function, forward-decl only, caller->always_inline callee isolation.
            if (wf_dr_need(fx, "ped/ext_fn_nobleed -pedantic", drivers[di], "ped",
                           "%s -std=c17 -pedantic -c ext_fn_nobleed.c -o ext_fn_nobleed.o", verify_flags[di]))
            {
                wf_fx_need(fx, wf_copy_file(fx->log, wf_dr_at(fx, "ped/nobleed_%u.log", di)) ? 0 : 1, "copy nobleed log");
                const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                if (nw != 4u || !wf_file_has(fx->log, "ext_fn_nobleed.c:2: warning:") ||
                    !wf_file_has(fx->log, "ext_fn_nobleed.c:4: warning:") ||
                    !wf_file_has(fx->log, "ext_fn_nobleed.c:6: warning:") ||
                    !wf_file_has(fx->log, "ext_fn_nobleed.c:7: warning:"))
                {
                    wf_fx_fail(fx, "%s ped/ext_fn_nobleed.c: expected 4 warnings (lines 2,4,6,7), got %u", wf_dr_name(drivers[di]), nw);
                    wf_fx_print_file(fx->log);
                }
            }
            wf_dr_refuse(fx, "ext_fn_nobleed.c:2: error: invalid application of 'sizeof' to a void type", drivers[di], "ped",
                         "%s -std=c17 -pedantic-errors -c ext_fn_nobleed.c -o ext_fn_nobleed_e.o", verify_flags[di]);
        }
        if (have_opt)
        {
            wf_dr_same(fx, opt_driver, "_Generic warning parity cc vs opt", "ped/gen_cases_0.log", "ped/gen_cases_1.log");
            wf_dr_same(fx, opt_driver, "__extension__ non-bleed parity cc vs opt", "ped/nobleed_0.log", "ped/nobleed_1.log");
        }
    }

    // 9. Mixed user/system header occurrence identity, cold/batch replay parity, system forwarding, and #include_next (#6493).
    {
        static const WfDrFile mix_files[] = {
            { "ped/mix/shared/un.h",
              "#ifdef MIX_A\n"
              "#define MIX_MAC_A sizeof(void)\n"
              "static inline int mix_fn_a(void) { return (int)sizeof(void); }\n"
              "#endif\n"
              "#ifdef MIX_B\n"
              "#define MIX_MAC_B sizeof(void)\n"
              "static inline int mix_fn_b(void) { return (int)sizeof(void); }\n"
              "#endif\n"
              "#ifdef MIX_C\n"
              "static inline int mix_fn_c(void) { return (int)sizeof(void); }\n"
              "#endif\n" },
            { "ped/mix/sys_then_usr.c",
              "#define MIX_A\n"
              "#include <un.h>\n"
              "#undef MIX_A\n"
              "#define MIX_B\n"
              "#include \"un.h\"\n"
              "#undef MIX_B\n"
              "int f(void) { return (int)MIX_MAC_A + mix_fn_a() + (int)MIX_MAC_B + mix_fn_b(); }\n" },
            { "ped/mix/usr_then_sys.c",
              "#define MIX_A\n"
              "#include \"un.h\"\n"
              "#undef MIX_A\n"
              "#define MIX_B\n"
              "#include <un.h>\n"
              "#undef MIX_B\n"
              "#define MIX_C\n"
              "#include <un.h>\n"
              "#undef MIX_C\n"
              "int f(void) { return (int)MIX_MAC_A + mix_fn_a() + (int)MIX_MAC_B + mix_fn_b() + mix_fn_c(); }\n" },
            { "ped/mix/shared/gh.h",
              "#ifndef MIX_GH_H\n"
              "#define MIX_GH_H\n"
              "enum { GH_E = sizeof(void) };\n"
              "static inline int gh_fn(void) { return (int)sizeof(void); }\n"
              "#endif\n" },
            { "ped/mix/b_sys.c", "#include <gh.h>\nint b_sys(void) { return GH_E + gh_fn(); }\n" },
            { "ped/mix/b_usr.c", "#include \"gh.h\"\nint b_usr(void) { return GH_E + gh_fn(); }\n" },
            { "ped/mix/b_sys2.c", "#include <gh.h>\nint b_sys2(void) { return GH_E + gh_fn(); }\n" },
            { "ped/mix/b_usr2.c", "#include \"gh.h\"\nint b_usr2(void) { return GH_E + gh_fn(); }\n" },
            { "ped/mix/usr/uonly.h", "static inline int uonly_fn(void) { return (int)sizeof(void); }\n" },
            { "ped/mix/sys/sys_fwd.h", "#include \"uonly.h\"\nstatic inline int sys_fwd_fn(void) { return uonly_fn(); }\n" },
            { "ped/mix/fwd_sys.c", "#include <sys_fwd.h>\nint fwd_s(void) { return sys_fwd_fn(); }\n" },
            { "ped/mix/fwd_usr.c", "#include \"uonly.h\"\nint fwd_u(void) { return uonly_fn(); }\n" },
            { "ped/mix/fwd_sys2.c", "#include <sys_fwd.h>\nint fwd_s2(void) { return sys_fwd_fn(); }\n" },
            { "ped/mix/usr/uwrap.h",
              "#ifndef UWRAP_H\n"
              "#define UWRAP_H\n"
              "#include_next <uwrap.h>\n"
              "static inline int uwrap_fn(void) { return (int)sizeof(void); }\n"
              "#endif\n" },
            { "ped/mix/sys/uwrap.h", "static inline int swrap_fn(void) { return (int)sizeof(void); }\n" },
            { "ped/mix/sys/snext.h", "#include_next <snext.h>\nstatic inline int snext1(void) { return (int)sizeof(void); }\n" },
            { "ped/mix/sys2/snext.h", "static inline int snext2(void) { return (int)sizeof(void); }\n" },
            { "ped/mix/next_u1.c", "#include \"uwrap.h\"\nint nu1(void) { return uwrap_fn() + swrap_fn(); }\n" },
            { "ped/mix/next_u2.c", "#include \"uwrap.h\"\nint nu2(void) { return uwrap_fn() + swrap_fn(); }\n" },
            { "ped/mix/next_s1.c", "#include <snext.h>\nint ns1(void) { return snext1() + snext2(); }\n" },
            { "ped/mix/next_s2.c", "#include <snext.h>\nint ns2(void) { return snext1() + snext2(); }\n" },
        };
        static const char* const stds[2] = { "-std=c17", "-std=gnu17" };
        wf_dr_write_files(fx, mix_files, BUSTER_WF_FX_COUNT(mix_files));

        for (uint32_t di = 0u; di < ndrv; di += 1u)
        {
            for (uint32_t si = 0u; si < 2u; si += 1u)
            {
                // 9a. Same physical header included as both <un.h> (system) and "un.h" (user) in one TU, both orders.
                wf_dr_write(fx, "ped/mix/stu.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/mix/stu.d", "STALE_DEP");
                if (wf_dr_need(fx, "ped/mix sys_then_usr -pedantic", drivers[di], "ped/mix",
                               "%s %s -pedantic -iquote shared -isystem shared -MD -MF stu.d -c sys_then_usr.c -o stu.o",
                               verify_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 2u || !wf_file_has(fx->log, "sys_then_usr.c:7: warning:") ||
                        !wf_file_has(fx->log, "shared/un.h:7: warning:") || wf_file_has(fx->log, "shared/un.h:3:") ||
                        !wf_dr_is_elf_object(fx, "ped/mix/stu.o") || !wf_file_has(wf_dr_at(fx, "ped/mix/stu.d"), "stu.o:"))
                    {
                        wf_fx_fail(fx, "%s %s sys_then_usr: expected 2 warnings (line 7 + un.h:7) and fresh outputs, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                wf_dr_write(fx, "ped/mix/stu.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/mix/stu.d", "STALE_DEP");
                wf_dr_refuse(fx, rule_msg, drivers[di], "ped/mix",
                             "%s %s -pedantic-errors -iquote shared -isystem shared -MD -MF stu.d -c sys_then_usr.c -o stu.o",
                             verify_flags[di], stds[si]);
                wf_dr_need_absent(fx, "sys_then_usr stale object", "ped/mix/stu.o");
                wf_dr_need_absent(fx, "sys_then_usr stale depfile", "ped/mix/stu.d");

                wf_dr_write(fx, "ped/mix/uts.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/mix/uts.d", "STALE_DEP");
                if (wf_dr_need(fx, "ped/mix usr_then_sys -pedantic", drivers[di], "ped/mix",
                               "%s %s -pedantic -iquote shared -isystem shared -MD -MF uts.d -c usr_then_sys.c -o uts.o",
                               verify_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 2u || !wf_file_has(fx->log, "usr_then_sys.c:10: warning:") ||
                        !wf_file_has(fx->log, "shared/un.h:3: warning:") || wf_file_has(fx->log, "shared/un.h:7:") ||
                        wf_file_has(fx->log, "shared/un.h:10:") ||
                        !wf_dr_is_elf_object(fx, "ped/mix/uts.o") || !wf_file_has(wf_dr_at(fx, "ped/mix/uts.d"), "uts.o:"))
                    {
                        wf_fx_fail(fx, "%s %s usr_then_sys: expected 2 warnings (line 10 + un.h:3) and fresh outputs, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                wf_dr_write(fx, "ped/mix/uts.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/mix/uts.d", "STALE_DEP");
                wf_dr_refuse(fx, rule_msg, drivers[di], "ped/mix",
                             "%s %s -pedantic-errors -iquote shared -isystem shared -MD -MF uts.d -c usr_then_sys.c -o uts.o",
                             verify_flags[di], stds[si]);
                wf_dr_need_absent(fx, "usr_then_sys stale object", "ped/mix/uts.o");
                wf_dr_need_absent(fx, "usr_then_sys stale depfile", "ped/mix/uts.d");

                // 9b. Cold single-unit vs batch parity (both batch orders, GNU & ISO, -pedantic & -pedantic-errors).
                if (wf_dr_need(fx, "ped/mix cold b_sys -pedantic-errors", drivers[di], "ped/mix",
                               "%s %s -pedantic-errors -iquote shared -isystem shared -c b_sys.c -o b_sys.o",
                               verify_flags[di], stds[si]))
                {
                    if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
                    {
                        wf_fx_fail(fx, "%s %s cold b_sys: expected 0 diagnostics", wf_dr_name(drivers[di]), stds[si]);
                    }
                }
                if (wf_dr_need(fx, "ped/mix cold b_usr -pedantic", drivers[di], "ped/mix",
                               "%s %s -pedantic -iquote shared -isystem shared -c b_usr.c -o b_usr.o",
                               verify_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 2u || !wf_file_has(fx->log, "shared/gh.h:3: warning:") || !wf_file_has(fx->log, "shared/gh.h:4: warning:"))
                    {
                        wf_fx_fail(fx, "%s %s cold b_usr: expected 2 warnings (gh.h:3,4), got %u", wf_dr_name(drivers[di]), stds[si], nw);
                    }
                }
                wf_dr_write(fx, "ped/mix/b_usr_e.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/mix/b_usr_e.d", "STALE_DEP");
                wf_dr_refuse(fx, "shared/gh.h:3: error: invalid application of 'sizeof' to a void type", drivers[di], "ped/mix",
                             "%s %s -pedantic-errors -iquote shared -isystem shared -MD -MF b_usr_e.d -c b_usr.c -o b_usr_e.o",
                             verify_flags[di], stds[si]);
                wf_dr_need_absent(fx, "cold b_usr stale object", "ped/mix/b_usr_e.o");
                wf_dr_need_absent(fx, "cold b_usr stale depfile", "ped/mix/b_usr_e.d");

                if (wf_dr_need(fx, "ped/mix batch sys-first -pedantic", drivers[di], "ped/mix",
                               "%s %s -pedantic -iquote shared -isystem shared -c b_sys.c b_usr.c b_usr2.c b_sys2.c",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 4u)
                    {
                        wf_fx_fail(fx, "%s %s batch sys-first: expected 4 warnings, got %u", wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/mix batch usr-first -pedantic", drivers[di], "ped/mix",
                               "%s %s -pedantic -iquote shared -isystem shared -c b_usr.c b_sys.c b_sys2.c b_usr2.c",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 4u)
                    {
                        wf_fx_fail(fx, "%s %s batch usr-first: expected 4 warnings, got %u", wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/mix batch sys-only -pedantic-errors", drivers[di], "ped/mix",
                               "%s %s -pedantic-errors -iquote shared -isystem shared -c b_sys.c b_sys2.c",
                               extra_flags[di], stds[si]))
                {
                    if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
                    {
                        wf_fx_fail(fx, "%s %s batch sys-only: expected 0 diagnostics", wf_dr_name(drivers[di]), stds[si]);
                    }
                }
                wf_dr_write(fx, "ped/mix/b_usr.o", "STALE_OBJ");
                wf_dr_refuse(fx, "shared/gh.h:3: error: invalid application of 'sizeof' to a void type", drivers[di], "ped/mix",
                             "%s %s -pedantic-errors -iquote shared -isystem shared -c b_sys.c b_usr.c",
                             extra_flags[di], stds[si]);
                wf_dr_need_absent(fx, "batch b_usr stale object", "ped/mix/b_usr.o");

                // 9c. System-to-user forwarding (<sys_fwd.h> includes "uonly.h"): cold vs batch in both orders.
                if (wf_dr_need(fx, "ped/mix fwd_sys -pedantic-errors", drivers[di], "ped/mix",
                               "%s %s -pedantic-errors -I usr -isystem sys -c fwd_sys.c -o fwd_sys.o",
                               verify_flags[di], stds[si]))
                {
                    if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
                    {
                        wf_fx_fail(fx, "%s %s cold fwd_sys: expected 0 diagnostics", wf_dr_name(drivers[di]), stds[si]);
                    }
                }
                if (wf_dr_need(fx, "ped/mix fwd batch sys-first -pedantic", drivers[di], "ped/mix",
                               "%s %s -pedantic -I usr -isystem sys -c fwd_sys.c fwd_usr.c fwd_sys2.c",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, "usr/uonly.h:1: warning: invalid application of 'sizeof' to a void type");
                    if (nw != 1u)
                    {
                        wf_fx_fail(fx, "%s %s fwd batch sys-first: expected 1 warning (fwd_usr only), got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/mix fwd batch usr-first -pedantic", drivers[di], "ped/mix",
                               "%s %s -pedantic -I usr -isystem sys -c fwd_usr.c fwd_sys.c fwd_sys2.c",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, "usr/uonly.h:1: warning: invalid application of 'sizeof' to a void type");
                    if (nw != 1u)
                    {
                        wf_fx_fail(fx, "%s %s fwd batch usr-first: expected 1 warning (fwd_usr only), got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }

                // 9d. #include_next forwarding (usr -> sys and sys -> sys2) across cold and batch compositional replay.
                if (wf_dr_need(fx, "ped/mix next_u cold -pedantic", drivers[di], "ped/mix",
                               "%s %s -pedantic -I usr -isystem sys -c next_u1.c -o next_u1.o",
                               verify_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 1u || !wf_file_has(fx->log, "usr/uwrap.h:4: warning:") || wf_file_has(fx->log, "sys/uwrap.h"))
                    {
                        wf_fx_fail(fx, "%s %s cold next_u1: expected 1 warning at usr/uwrap.h:4 only, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/mix next_u batch -pedantic", drivers[di], "ped/mix",
                               "%s %s -pedantic -I usr -isystem sys -c next_u1.c next_u2.c",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 2u || wf_file_has(fx->log, "sys/uwrap.h"))
                    {
                        wf_fx_fail(fx, "%s %s batch next_u: expected 2 warnings at usr/uwrap.h:4 only, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/mix next_s batch -pedantic-errors", drivers[di], "ped/mix",
                               "%s %s -pedantic-errors -isystem sys -isystem sys2 -c next_s1.c next_s2.c",
                               extra_flags[di], stds[si]))
                {
                    if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
                    {
                        wf_fx_fail(fx, "%s %s batch next_s: expected 0 diagnostics", wf_dr_name(drivers[di]), stds[si]);
                        wf_fx_print_file(fx->log);
                    }
                }
            }
        }

        // 9e. Mixed path strings to the same physical (dev, ino) via symlink: user symlink reports its own path, system target suppressed.
        wf_dr_write(fx, "ped/mix/sys/real_h.h",
                    "#ifdef ALIAS_S\nstatic inline int real_s(void) { return (int)sizeof(void); }\n#endif\n"
                    "#ifdef ALIAS_U\nstatic inline int real_u(void) { return (int)sizeof(void); }\n#endif\n");
        wf_dr_write(fx, "ped/mix/sym_mix.c",
                    "#define ALIAS_S\n#include <real_h.h>\n#undef ALIAS_S\n"
                    "#define ALIAS_U\n#include \"alias_h.h\"\n#undef ALIAS_U\n"
                    "int sm(void) { return real_s() + real_u(); }\n");
        (void)unlink(wf_dr_at(fx, "ped/mix/usr/alias_h.h"));
        if (symlink("../sys/real_h.h", wf_dr_at(fx, "ped/mix/usr/alias_h.h")) == 0)
        {
            for (uint32_t di = 0u; di < ndrv; di += 1u)
            {
                if (wf_dr_need(fx, "ped/mix sym_mix -pedantic", drivers[di], "ped/mix",
                               "%s -std=c17 -pedantic -I usr -isystem sys -c sym_mix.c -o sym_mix.o", verify_flags[di]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 1u || !wf_file_has(fx->log, "usr/alias_h.h:5: warning:") || wf_file_has(fx->log, "real_h.h"))
                    {
                        wf_fx_fail(fx, "%s sym_mix: expected 1 warning at usr/alias_h.h:5 only, got %u",
                                   wf_dr_name(drivers[di]), nw);
                        wf_fx_print_file(fx->log);
                    }
                }
            }
        }

        // 9f. Repeated active user inclusions of an unguarded header emit one warning per occurrence while keeping
        // same-occurrence dedup (always_inline, fallback), skipped include guards, and system suppression (#6493).
        static const WfDrFile rep_files[] = {
            { "ped/rep/common/repeat.h",
              "static inline unsigned FUNC(void)\n"
              "{\n"
              "    return (unsigned)sizeof(void);\n"
              "}\n" },
            { "ped/rep/common/repeat_ai.h",
              "static inline __attribute__((always_inline)) unsigned FUNC(void)\n"
              "{\n"
              "    return (unsigned)sizeof(void);\n"
              "}\n" },
            { "ped/rep/common/repeat_fb.h",
              "static inline unsigned FUNC(void)\n"
              "{\n"
              "    _Complex double z = 1.0;\n"
              "    return (unsigned)sizeof(void) + (unsigned)__real__ z;\n"
              "}\n" },
            { "ped/rep/common/guarded.h",
              "#ifndef PED_REP_GUARDED_H\n"
              "#define PED_REP_GUARDED_H\n"
              "static inline unsigned guarded_fn(void) { return (unsigned)sizeof(void); }\n"
              "#endif\n" },
            { "ped/rep/common/wrap.h",
              "#define FUNC first\n"
              "#include \"repeat.h\"\n"
              "#undef FUNC\n"
              "#define FUNC second\n"
              "#include \"repeat.h\"\n"
              "#undef FUNC\n" },
            { "ped/rep/both.c",
              "#define FUNC first\n"
              "#include \"common/repeat.h\"\n"
              "#undef FUNC\n"
              "#define FUNC second\n"
              "#include \"common/repeat.h\"\n"
              "unsigned called(void) { return first() + second(); }\n" },
            { "ped/rep/both2.c",
              "#define FUNC first\n"
              "#include \"common/repeat.h\"\n"
              "#undef FUNC\n"
              "#define FUNC second\n"
              "#include \"common/repeat.h\"\n"
              "unsigned called2(void) { return first() + second(); }\n" },
            { "ped/rep/only_first.c",
              "#define FUNC first\n"
              "#include \"common/repeat.h\"\n"
              "unsigned only_f(void) { return first(); }\n" },
            { "ped/rep/only_second.c",
              "#define FUNC second\n"
              "#include \"common/repeat.h\"\n"
              "unsigned only_s(void) { return second(); }\n" },
            { "ped/rep/sys_usr.c",
              "#define FUNC first\n"
              "#include <repeat.h>\n"
              "#undef FUNC\n"
              "#define FUNC second\n"
              "#include \"common/repeat.h\"\n"
              "unsigned called(void) { return first() + second(); }\n" },
            { "ped/rep/usr_sys.c",
              "#define FUNC first\n"
              "#include \"common/repeat.h\"\n"
              "#undef FUNC\n"
              "#define FUNC second\n"
              "#include <repeat.h>\n"
              "unsigned called(void) { return first() + second(); }\n" },
            { "ped/rep/sys_sys.c",
              "#define FUNC first\n"
              "#include <repeat.h>\n"
              "#undef FUNC\n"
              "#define FUNC second\n"
              "#include <repeat.h>\n"
              "unsigned called(void) { return first() + second(); }\n" },
            { "ped/rep/both_ai.c",
              "#define FUNC first\n"
              "#include \"common/repeat_ai.h\"\n"
              "#undef FUNC\n"
              "#define FUNC second\n"
              "#include \"common/repeat_ai.h\"\n"
              "unsigned called(void) { return first() + first() + second() + second(); }\n" },
            { "ped/rep/both_fb.c",
              "#define FUNC first\n"
              "#include \"common/repeat_fb.h\"\n"
              "#undef FUNC\n"
              "#define FUNC second\n"
              "#include \"common/repeat_fb.h\"\n"
              "unsigned called(void) { return first() + second(); }\n" },
            { "ped/rep/guard_rep.c",
              "#include \"common/guarded.h\"\n"
              "#include \"common/guarded.h\"\n"
              "#include \"common/guarded.h\"\n"
              "unsigned called(void) { return guarded_fn() + guarded_fn(); }\n" },
            { "ped/rep/wrap1.c",
              "#include \"common/wrap.h\"\n"
              "unsigned w1(void) { return first() + second(); }\n" },
            { "ped/rep/wrap2.c",
              "#include \"common/wrap.h\"\n"
              "unsigned w2(void) { return first() + second(); }\n" },
        };
        wf_dr_write_files(fx, rep_files, BUSTER_WF_FX_COUNT(rep_files));

        for (uint32_t di = 0u; di < ndrv; di += 1u)
        {
            for (uint32_t si = 0u; si < 2u; si += 1u)
            {
                // Two user occurrences emit 2 warnings; -pedantic-errors refuses and removes stale outputs.
                wf_dr_write(fx, "ped/rep/both.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/rep/both.d", "STALE_DEP");
                if (wf_dr_need(fx, "ped/rep both -pedantic", drivers[di], "ped/rep",
                               "%s %s -isystem common -MD -MF both.d -pedantic -c both.c -o both.o",
                               verify_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, "common/repeat.h:3: warning: invalid application of 'sizeof' to a void type");
                    if (nw != 2u || !wf_dr_is_elf_object(fx, "ped/rep/both.o") || !wf_file_has(wf_dr_at(fx, "ped/rep/both.d"), "both.o:"))
                    {
                        wf_fx_fail(fx, "%s %s ped/rep/both.c: expected 2 warnings at common/repeat.h:3 and fresh outputs, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                wf_dr_write(fx, "ped/rep/both.o", "STALE_OBJ");
                wf_dr_write(fx, "ped/rep/both.d", "STALE_DEP");
                wf_dr_refuse(fx, "common/repeat.h:3: error: invalid application of 'sizeof' to a void type", drivers[di], "ped/rep",
                             "%s %s -isystem common -MD -MF both.d -pedantic-errors -c both.c -o both.o",
                             verify_flags[di], stds[si]);
                wf_dr_need_absent(fx, "ped/rep both stale object", "ped/rep/both.o");
                wf_dr_need_absent(fx, "ped/rep both stale depfile", "ped/rep/both.d");

                // Replacing either or both user includes with <repeat.h> drops the corresponding warning to 1 / 1 / 0.
                static const struct
                {
                    const char* file;
                    uint32_t want;
                } combos[] = {
                    { "sys_usr.c", 1u },
                    { "usr_sys.c", 1u },
                    { "sys_sys.c", 0u },
                };
                for (uint32_t ci = 0u; ci < BUSTER_WF_FX_COUNT(combos); ci += 1u)
                {
                    if (wf_dr_need(fx, "ped/rep combo -pedantic", drivers[di], "ped/rep",
                                   "%s %s -isystem common -MD -pedantic -c %s -o combo.o",
                                   verify_flags[di], stds[si], combos[ci].file))
                    {
                        const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                        if (nw != combos[ci].want)
                        {
                            wf_fx_fail(fx, "%s %s ped/rep/%s: expected %u warnings, got %u",
                                       wf_dr_name(drivers[di]), stds[si], combos[ci].file, combos[ci].want, nw);
                            wf_fx_print_file(fx->log);
                        }
                    }
                }
                if (wf_dr_need(fx, "ped/rep sys_sys -pedantic-errors", drivers[di], "ped/rep",
                               "%s %s -isystem common -MD -pedantic-errors -c sys_sys.c -o sys_sys.o",
                               verify_flags[di], stds[si]))
                {
                    if (wf_dr_count_in_file(fx->log, rule_msg) != 0u)
                    {
                        wf_fx_fail(fx, "%s %s ped/rep/sys_sys.c -pedantic-errors: expected 0 diagnostics",
                                   wf_dr_name(drivers[di]), stds[si]);
                    }
                }

                // Same-occurrence dedup stays intact across repeated always_inline calls, optimizer fallback, and guarded includes.
                if (wf_dr_need(fx, "ped/rep both_ai -pedantic", drivers[di], "ped/rep",
                               "%s %s -isystem common -MD -pedantic -c both_ai.c -o both_ai.o",
                               verify_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, "common/repeat_ai.h:3: warning: invalid application of 'sizeof' to a void type");
                    if (nw != 2u)
                    {
                        wf_fx_fail(fx, "%s %s ped/rep/both_ai.c: expected 2 warnings (1 per occurrence), got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/rep both_fb -pedantic", drivers[di], "ped/rep",
                               "%s %s -isystem common -MD -pedantic -c both_fb.c -o both_fb.o",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, "common/repeat_fb.h:4: warning: invalid application of 'sizeof' to a void type");
                    if (nw != 2u)
                    {
                        wf_fx_fail(fx, "%s %s ped/rep/both_fb.c: expected 2 warnings across fallback, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/rep guard_rep -pedantic", drivers[di], "ped/rep",
                               "%s %s -isystem common -MD -pedantic -c guard_rep.c -o guard_rep.o",
                               verify_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, "common/guarded.h:3: warning: invalid application of 'sizeof' to a void type");
                    if (nw != 1u)
                    {
                        wf_fx_fail(fx, "%s %s ped/rep/guard_rep.c: expected 1 warning (skipped guards), got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }

                // Batch order parity (including pre-recorded variants and compositional wrapper replays).
                if (wf_dr_need(fx, "ped/rep batch order1", drivers[di], "ped/rep",
                               "%s %s -isystem common -MD -pedantic -c sys_sys.c both.c sys_usr.c usr_sys.c both2.c",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 6u)
                    {
                        wf_fx_fail(fx, "%s %s ped/rep batch order1: expected 6 warnings, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/rep batch order2", drivers[di], "ped/rep",
                               "%s %s -isystem common -MD -pedantic -c both.c usr_sys.c sys_sys.c both2.c sys_usr.c",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 6u)
                    {
                        wf_fx_fail(fx, "%s %s ped/rep batch order2: expected 6 warnings, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/rep batch pre-recorded", drivers[di], "ped/rep",
                               "%s %s -isystem common -MD -pedantic -c only_first.c only_second.c both.c both2.c",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 6u)
                    {
                        wf_fx_fail(fx, "%s %s ped/rep batch pre-recorded: expected 6 warnings, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/rep batch wrapper", drivers[di], "ped/rep",
                               "%s %s -isystem common -MD -pedantic -c wrap1.c wrap2.c",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 4u)
                    {
                        wf_fx_fail(fx, "%s %s ped/rep batch wrapper: expected 4 warnings, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
                if (wf_dr_need(fx, "ped/rep batch no-MD preamble path", drivers[di], "ped/rep",
                               "%s %s -isystem common -pedantic -c sys_sys.c both.c both2.c usr_sys.c sys_usr.c",
                               extra_flags[di], stds[si]))
                {
                    const uint32_t nw = wf_dr_count_in_file(fx->log, rule_msg);
                    if (nw != 6u)
                    {
                        wf_fx_fail(fx, "%s %s ped/rep batch no-MD: expected 6 warnings, got %u",
                                   wf_dr_name(drivers[di]), stds[si], nw);
                        wf_fx_print_file(fx->log);
                    }
                }
            }
        }
    }
}

static void wf_dr_options(WfFx* fx)
{
    if (wf_dr_start(fx))
    {
        wf_dr_rejected(fx);
        wf_dr_own_source(fx);
        wf_dr_own_source_mapped(fx);
        wf_dr_own_source_batches(fx);
        wf_dr_waiting_macros(fx);
        wf_dr_long_rows(fx);
        wf_dr_signature_rows(fx);
        wf_dr_own_source_later(fx);
        wf_dr_own_source_looks(fx);
        wf_dr_own_source_missed(fx);
        wf_dr_own_source_pipe(fx);
        wf_dr_own_source_unknown(fx);
        wf_dr_accepted(fx);
        wf_dr_long_definitions(fx);
        wf_dr_conversions(fx);
        wf_dr_literal_operands(fx);
        wf_dr_host_tier(fx);
        wf_dr_march_macros(fx);
        wf_dr_bench_front(fx);
        wf_dr_pedantic(fx);
    }
    printf("option fixtures: %u failures\n", fx->bad);
}

// ---------------------------------------------------------------------------
// 6. driver: depfiles
// ---------------------------------------------------------------------------

#define BUSTER_WF_DR_UNITS "../u1.c ../u2.c ../u3.c ../u4.c ../u5.c ../u6.c"

// -MD and -MMD list clang's files for single units and for a batch whose later units take their headers on demand, with
// guard-skipped headers and system-included headers.
static void wf_dr_depfiles(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "inc/common.h", "#ifndef COMMON_H\n#define COMMON_H\n#include \"trans.h\"\nint common(void);\n#endif\n" },
        { "inc/trans.h", "#ifndef TRANS_H\n#define TRANS_H\n#define TRANS 3\n#endif\n" },
        { "sys/sys.h", "#ifndef SYS_H\n#define SYS_H\n#include \"sys_rel.h\"\n#endif\n" },
        { "sys/sys_rel.h", "#define SYS_REL 1\n" },
        { "pre.h", "#define PRE 1\n" },
        { "u5.c", "#include <stdio.h>\n#include <stdlib.h>\n#include \"common.h\"\n#include <sys.h>\nint u5(void) { return SYS_REL; }\n" },
        { "u6.c", "#include <stdio.h>\nint u6(void) { return 6; }\n" },
    };
    const char* const drivers[2] = { fx->cc, fx->extra };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    for (uint32_t i = 1u; i <= 4u; i += 1u)
    {
        char name[16];
        snprintf(name, sizeof(name), "u%u.c", i);
        wf_dr_writef(fx, name, "#include <stdio.h>\n#include <stdlib.h>\n#include \"common.h\"\n#include \"common.h\"\nint u%u(void) { return TRANS; }\n", i);
    }
    for (uint32_t m = 0u; m < 2u; m += 1u)
    {
        const char* const mode = m == 0u ? "-MD" : "-MMD";
        char clang_d[64], depfile[16];
        wf_dr_mkdir(fx, m == 0u ? "clang-MD" : "clang-MMD");
        for (uint32_t u = 1u; u <= 6u; u += 1u)
        {
            wf_dr_need(fx, "a depfile", fx->clang, "", "-c %s -Iinc -isystem sys -include pre.h u%u.c -o clang%s/u%u.o", mode, u, mode, u);
            wf_dr_need(fx, "a depfile", fx->clang, "", "-c %s -Iinc -isystem sys u%u.c -o clang%s/b%u.o", mode, u, mode, u);
        }
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            wf_dr_fresh(fx, "single");
            wf_dr_fresh(fx, "batch");
            for (uint32_t u = 1u; u <= 6u; u += 1u)
            {
                wf_dr_need(fx, mode, drivers[d], "", "-c %s -Iinc -isystem sys -include pre.h u%u.c -o single/u%u.o", mode, u, u);
            }
            wf_dr_need(fx, "a batch's depfiles", drivers[d], "batch", "-c %s -I../inc -isystem ../sys --demand-stats " BUSTER_WF_DR_UNITS, mode);
            wf_dr_need_waited(fx, drivers[d], mode);
            for (uint32_t u = 1u; u <= 6u; u += 1u)
            {
                snprintf(clang_d, sizeof(clang_d), "clang%s/u%u.d", mode, u);
                snprintf(depfile, sizeof(depfile), "single/u%u.d", u);
                wf_dr_same_files(fx, drivers[d], mode, clang_d, ".", depfile);
                snprintf(clang_d, sizeof(clang_d), "clang%s/b%u.d", mode, u);
                snprintf(depfile, sizeof(depfile), "u%u.d", u);
                wf_dr_same_files(fx, drivers[d], mode, clang_d, "batch", depfile);
            }
        }
    }
    // Objects are the same with and without a depfile, alone and in a batch.
    for (uint32_t batch = 0u; batch < 2u; batch += 1u)
    {
        wf_dr_fresh(fx, "plain");
        wf_dr_fresh(fx, "dep");
        if (batch != 0u)
        {
            wf_dr_need(fx, "a batch", fx->cc, "plain", "-c -I../inc -isystem ../sys " BUSTER_WF_DR_UNITS);
            wf_dr_need(fx, "a batch with -MD", fx->cc, "dep", "-c -MD -I../inc -isystem ../sys " BUSTER_WF_DR_UNITS);
        }
        for (uint32_t u = 1u; u <= 6u; u += 1u)
        {
            char plain[32], dep[32];
            if (batch == 0u)
            {
                wf_dr_need(fx, "a unit", fx->cc, "", "-c -Iinc -isystem sys u%u.c -o plain/u%u.o", u, u);
                wf_dr_need(fx, "a unit with -MD", fx->cc, "", "-c -MD -Iinc -isystem sys u%u.c -o dep/u%u.o", u, u);
            }
            snprintf(plain, sizeof(plain), "plain/u%u.o", u);
            snprintf(dep, sizeof(dep), "dep/u%u.o", u);
            wf_dr_same(fx, fx->cc, batch == 0u ? "with -MD" : "with -MD, in a batch", plain, dep);
        }
    }
}

// A header names a tag for the first time in a bound or an attribute, which declares it, and a later unit has another kind of tag with that name.
// It is refused in a batch as it is alone, though it doesn't mention what the header declares.
static void wf_dr_named_tags(WfFx* fx)
{
    static const char* const headers[] = {
        "extern int x[sizeof(struct S*)];",
        "extern int x __attribute__((aligned(sizeof(struct S*))));",
        "__attribute__((aligned(sizeof(struct S*)))) extern int x;",
        "extern int (*x)[sizeof(struct S*)], y;",
    };
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[2] = { fx->cc, opt_driver };
    for (uint32_t r = 0u; r < BUSTER_WF_FX_COUNT(headers); r += 1u)
    {
        wf_dr_fresh(fx, "tags");
        wf_dr_writef(fx, "tags/h.h", "#ifndef H_H\n#define H_H\n%s\n#endif\n", headers[r]);
        wf_dr_write(fx, "tags/a.c", "#include \"h.h\"\nint a;\n");
        wf_dr_write(fx, "tags/b.c", "#include \"h.h\"\nunion S { int m; } b;\n");
        wf_dr_write(fx, "tags/c.c", "#include \"h.h\"\nstruct S { int m; } c;\n");
        wf_dr_refuse(fx, "", fx->clang, "", "-w -c tags/b.c -o tags/clang-b.o");
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            wf_dr_refuse(fx, "is the tag of another kind of type", drivers[d], "tags", "-w -c b.c -o alone.o");
            wf_dr_refuse(fx, "is the tag of another kind of type", drivers[d], "tags", "-w -c a.c b.c");
            wf_dr_need(fx, headers[r], drivers[d], "tags", "-w -c a.c c.c");
        }
    }
}

// A file that is refused is compiled a second time in a batch, and a third time for its messages. A macro that is first asked for behind the mistake is
// one that nobody has read, and as such it was kept for the next compile, which then left its calls as they are: a second message.
static void wf_dr_looks_after_a_mistake(WfFx* fx)
{
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[2] = { fx->cc, opt_driver };
    wf_dr_fresh(fx, "looks");
    wf_dr_write(fx, "looks/m.h",
                "#define ID(x) x\n#define P2(a, b) a ## b\n#define P(a, b) P2(a, b)\n#define NAME(n) P(n, _t)\n#define OPEN 'a\n#define NEED V\n#define TWO(a, b) (a * 10 + b)\n");
    wf_dr_write(fx, "looks/h.h", "#if defined NEED && NEED > 1\nextern int NAME(q);\n#endif\n");
    wf_dr_write(fx, "looks/a.c", "int a;\n");
    wf_dr_write(fx, "looks/b.c",
                "#include \"m.h\"\n#define V 5\n#include \"h.h\"\nint b(int x) { return x + OPEN; }\n#if ID(NEED)\n#endif\nint c[] = { TWO(1, 2), P(NE, ED) };\n");
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        for (uint32_t batch = 0u; batch < 2u; batch += 1u)
        {
            wf_dr_refuse(fx, "b.c:4: error: missing terminating ' character", drivers[d], "looks", "-w -c %s", batch != 0u ? "a.c b.c" : "b.c");
            if (wf_file_has(fx->log, "b.c:7"))
            {
                wf_fx_fail(fx, "%s: a second message for a file with one mistake%s:", wf_dr_name(drivers[d]), batch != 0u ? ", in a batch" : "");
                wf_fx_print_file(fx->log);
            }
        }
    }
}

// An array that isn't of plain numbers, though it starts like one, leaves nothing behind the end of .data: the next unit of a batch has a gap there.
static void wf_dr_gaps(WfFx* fx)
{
    wf_dr_fresh(fx, "gaps");
    wf_dr_write(fx, "gaps/a.c", "int a[] = { 5, 12, 4 };\nint b[] = { 9 * 0 };\n");
    wf_dr_write(fx, "gaps/b.c", "int z[] = { 5 };\nint y[] = { 1 + 1, 2, 3, 4 };\n");
    if (wf_dr_need(fx, "a gap in .data, alone", fx->cc, "gaps", "-c b.c -o alone.o") && wf_dr_need(fx, "a gap in .data, in a batch", fx->cc, "gaps", "-c a.c b.c"))
    {
        (void)wf_dr_same(fx, fx->cc, "a gap in .data", "gaps/alone.o", "gaps/b.o");
    }
}

// A header with a condition whose macro call or name doesn't count (#5916), read by two units that define the macro otherwise. The
// second unit has to take the header by its own definitions, whatever the batch keeps of the first's: refused where clang refuses
// it, or with the object of a compile alone and clang's files in the depfile, q.h among them if a macro asks for it.
static void wf_dr_dead_conditions(WfFx* fx)
{
    static const struct
    {
        const char* header;
        const char* first;
        const char* second;
        const char* error; // the second unit's, or NULL
    } rows[] = {
        { "#if 0 && F(1)", "#define F(x) 1", "#define F(x) (x", "expected ')' in preprocessor expression" },
        { "#if 0 && F(1)", "#define F(x) 1", "#define F 1", "function-like macro is not defined" },
        { "#if 0 && F(1)", "#define F(x) 1", "", "function-like macro is not defined" },
        { "#if 0 && F(1)", "#define F(x) 1", "#define F(x) __has_include(\"q.h\")", NULL },
        { "#if 1 || F(1)\n#else", "#define F(x) 1", "#define F(x) x x", "token is not a valid binary operator" },
        { "#if 0 && F", "#define T 1\n#define F T", "#define T \"s\"\n#define F T", "expected value in expression" },
        { "#if 0 && F", "#define T 1\n#define F T", "#define T __has_include(\"q.h\")\n#define F T", NULL },
        { "#if 0 && F", "", "#define F 1 1", "token is not a valid binary operator" },
        { "#define G(x) (x + F)\n#if 0 && G(1)", "#define F 1", "#define F \"s\"", "expected value in expression" },
        { "#define G(x) (x + F)\n#if 0 && G(1)", "#define F 1", "#define F __has_include(\"q.h\")", NULL },
        { "#define G(x) (x)\n#if 0 && G(F)", "", "#define F )", "expected value in expression" },
        { "#define G(x) (x)\n#if 0 && G(F)", "#define F 1", "#define F __has_include(\"q.h\")", NULL },
        { "#define U(x) V_ ## x\n#if 0 && U(F)", "#define V_F 1", "#define V_F \"s\"", "expected value in expression" },
        { "#define U(x) V_ ## x\n#if 0 && U(F)", "", "#define V_F __has_include(\"q.h\")", NULL },
        // The header that a macro names (#6208), which each unit's own definition gives.
        { "#if __has_include(F)", "#define F \"none.h\"", "#define F \"q.h\"", NULL },
        { "#if __has_include(F)", "#define T \"none.h\"\n#define F T", "#define T \"q.h\"\n#define F T", NULL },
        // Macro-produced `defined` beside __has_include (#6197): header replay tracks the queried name.
        { "#if HAVE && __has_include(\"q.h\")\nint pick(void) { return 1; }\n#else\nint pick(void) { return 2; }",
          "#define X 1\n#define HAVE defined(X)", "#define HAVE defined(X)", NULL },
        { "#if HAVE && __has_include(\"q.h\")\nint pick(void) { return 1; }\n#else\nint pick(void) { return 2; }",
          "#define X Y\n#define HAVE defined(X)", "#define HAVE defined(X)", NULL },
    };
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[2] = { fx->cc, opt_driver };
    for (uint32_t r = 0u; r < BUSTER_WF_FX_COUNT(rows); r += 1u)
    {
        wf_dr_fresh(fx, "dead");
        wf_dr_write(fx, "dead/q.h", "\n");
        wf_dr_writef(fx, "dead/h.h", "#ifndef H_H\n#define H_H\nextern int h;\n%s\n#endif\n#endif\n", rows[r].header);
        wf_dr_writef(fx, "dead/a.c", "%s\n#include \"h.h\"\nint a;\n", rows[r].first);
        wf_dr_writef(fx, "dead/b.c", "%s\n#include \"h.h\"\nint b;\n", rows[r].second);
        wf_dr_need(fx, rows[r].header, fx->clang, "", "-w -c -MD dead/a.c -o dead/clang-a.o");
        if (rows[r].error != NULL)
        {
            wf_dr_refuse(fx, "", fx->clang, "", "-w -c -MD dead/b.c -o dead/clang-b.o");
        }
        else
        {
            wf_dr_need(fx, rows[r].header, fx->clang, "", "-w -c -MD dead/b.c -o dead/clang-b.o");
        }
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            for (uint32_t full = 0u; full < 2u; full += 1u)
            {
                const char* const option = full == 0u ? "" : "--no-demand";
                if (rows[r].error != NULL)
                {
                    wf_dr_refuse(fx, rows[r].error, drivers[d], "dead", "-w -c b.c -o alone.o");
                    wf_dr_refuse(fx, rows[r].error, drivers[d], "dead", "-w -c %s a.c b.c", option);
                    wf_dr_refuse(fx, rows[r].error, drivers[d], "dead", "-w -c -MD %s a.c b.c", option);
                }
                else
                {
                    // In both orders: the first unit's depfile lists no q.h.
                    for (uint32_t order = 0u; order < 2u; order += 1u)
                    {
                        wf_dr_need(fx, rows[r].header, drivers[d], "dead", "-w -c b.c -o alone.o");
                        wf_dr_need(fx, rows[r].header, drivers[d], "dead", "-w -c -MD %s %s", option, order == 0u ? "a.c b.c" : "b.c a.c");
                        wf_dr_same(fx, drivers[d], rows[r].header, "dead/alone.o", "dead/b.o");
                        wf_dr_same_files(fx, drivers[d], rows[r].header, "dead/clang-a.d", "dead", "a.d");
                        wf_dr_same_files(fx, drivers[d], rows[r].header, "dead/clang-b.d", "dead", "b.d");
                    }
                }
            }
        }
    }
}

// -MT and -MQ with ' ', '$' and '#' give clang's bytes, with -MP and without; -MFFILE and the default name; where the compile
// or the depfile fails, neither a depfile nor an object is left, new or old.
static void wf_dr_depfile_names(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "sp ace$#d/common.h", "#ifndef COMMON_H\n#define COMMON_H\n#include \"trans.h\"\nint common(void);\n#endif\n" },
        { "sp ace$#d/trans.h", "#ifndef TRANS_H\n#define TRANS_H\n#define TRANS 3\n#endif\n" },
        { "sp ace$#d/z c.c", "#include \"common.h\"\nint z(void) { return TRANS; }\n" },
        { "failing.c", "#include \"common.h\"\n#error stop\n" },
    };
    static const char* const targets[] = {
        "-MT 'ob j$x#y.o' -MT second", "-MQ 'ob j$x#y.o' -MQ second", "-MQ 'ob j$x#y.o' -MT t$2", "-MTjoined", "",
    };
    const char* const drivers[2] = { fx->cc, fx->extra };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(targets) * 2u; i += 1u)
    {
        char what[128];
        const char* const programs[3] = { fx->clang, fx->cc, fx->extra };
        snprintf(what, sizeof(what), "%s%s", i % 2u == 0u ? "" : "-MP ", targets[i / 2u]);
        for (uint32_t p = 0u; p < 3u; p += 1u)
        {
            char quoted[32];
            snprintf(quoted, sizeof(quoted), "quoted%u.d", p);
            (void)unlink(wf_dr_at(fx, "%s", quoted));
            wf_dr_need(fx, what, programs[p], "", "-c -MD -MF %s %s 'sp ace$#d/z c.c' -o 'o $#.o'", quoted, what);
            if (p > 0u)
            {
                wf_dr_same(fx, programs[p], what, "quoted0.d", quoted);
            }
        }
    }
    wf_dr_need(fx, "-MFFILE", fx->cc, "", "-c -MD -MFjoined.d -Iinc u1.c -o joined.o");
    wf_dr_need_filled(fx, fx->cc, "joined.d");
    wf_dr_need(fx, "-MD", fx->cc, "", "-c -MD -Iinc u1.c -o dir.o");
    wf_dr_need_filled(fx, fx->cc, "dir.d");
    wf_dr_refuse(fx, "", fx->cc, "", "-c -MD -MF x.d u1.c u2.c");
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        static const struct
        {
            const char* what;
            const char* arguments;
            const char* object;
            const char* depfile;
        } cases[4] = {
            { "a failed compile", "-c -MD -Iinc failing.c -o failing.o", "failing.o", "failing.d" },
            { "a failed compile with -MF", "-c -MD -MF keep.d failing.c -o failed.o", "failed.o", "keep.d" },
            { "a missing source", "-c -MD missing.c -o missing.o", "missing.o", "missing.d" },
            { "a directory as -MF", "-c -MD -MF . t.c -o unwritable.o", "unwritable.o", NULL },
        };
        for (uint32_t i = 0u; i < 4u; i += 1u)
        {
            wf_dr_write(fx, cases[i].object, "old\n");
            if (cases[i].depfile != NULL)
            {
                wf_dr_write(fx, cases[i].depfile, "stale\n");
            }
            wf_dr_refuse(fx, "", drivers[d], "", "%s", cases[i].arguments);
            wf_dr_need_absent(fx, cases[i].what, cases[i].object);
            if (cases[i].depfile != NULL)
            {
                wf_dr_need_absent(fx, cases[i].what, cases[i].depfile);
            }
        }
        wf_dr_fresh(fx, "dot");
        wf_dr_need(fx, "-o dot/.hidden", drivers[d], "", "-c -MD t.c -o dot/.hidden");
        wf_dr_need_filled(fx, drivers[d], "dot/.d");
    }
    DIR* const dir = opendir(fx->out);
    wf_fx_need(fx, dir != NULL ? 0 : 1, "reading the temporary directory");
    if (dir != NULL)
    {
        for (const struct dirent* entry = readdir(dir); entry != NULL; entry = readdir(dir))
        {
            if (strstr(entry->d_name, ".wftmp") != NULL)
            {
                wf_fx_fail(fx, "a driver left a temporary file: %s", entry->d_name);
            }
        }
        closedir(dir);
    }
}

// Spawns PROGRAM in fx->out with ARGV (containing "-MF", FIFO_PATH and a "-MT" placeholder at MT_SLOT) while holding
// the FIFO's read end open non-blocking. Fills MT_SLOT with a target larger than the FIFO's pipe capacity beginning
// with "wf_fifo_probe_", waits until those exact depfile bytes arrive on the read end, verifies the writer stays open
// (no POLLHUP) and alive while blocked mid-write in wf_cli_dep_flush, then sends SIGKILL and reaps it. Returns true
// only when mid-depfile blocking was positively observed and SIGKILL completed.
static bool wf_dr_kill_blocked_fifo(WfFx* fx, const char* what, const char* fifo_path, const char* program, char* const* argv, uint32_t mt_slot)
{
    static const char prefix[] = "wf_fifo_probe_";
    const size_t prefix_len = sizeof(prefix) - 1u;
    bool ok = false;
    const int rd_fd = open(fifo_path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (rd_fd < 0)
    {
        wf_fx_fail(fx, "%s (%s): opening FIFO reader failed", what, wf_dr_name(program));
    }
    else
    {
        (void)fcntl(rd_fd, F_SETPIPE_SZ, 4096);
        int pipe_cap = fcntl(rd_fd, F_GETPIPE_SZ);
        if (pipe_cap < 4096)
        {
            pipe_cap = 65536;
        }
        if (pipe_cap > 98304)
        {
            wf_fx_fail(fx, "%s (%s): FIFO pipe capacity %d exceeds probe target limit", what, wf_dr_name(program), pipe_cap);
        }
        else
        {
            const size_t target_len = (size_t)pipe_cap + 16384u;
            char* const target = (char*)malloc(target_len + 1u);
            if (target == NULL)
            {
                wf_fx_fail(fx, "%s (%s): out of memory allocating FIFO probe target", what, wf_dr_name(program));
            }
            else
            {
                memcpy(target, prefix, prefix_len);
                memset(target + prefix_len, 'a', target_len - prefix_len);
                target[target_len] = '\0';
                char* child_argv[24];
                uint32_t argc = 0u;
                while (argv[argc] != NULL && argc + 1u < BUSTER_WF_FX_COUNT(child_argv))
                {
                    child_argv[argc] = argv[argc];
                    argc += 1u;
                }
                child_argv[argc] = NULL;
                if (mt_slot < argc)
                {
                    child_argv[mt_slot] = target;
                }
                const pid_t pid = fork();
                if (pid < 0)
                {
                    wf_fx_fail(fx, "%s (%s): fork failed", what, wf_dr_name(program));
                }
                else if (pid == 0)
                {
                    if (chdir(fx->out) != 0)
                    {
                        _exit(126);
                    }
                    const int dn = open("/dev/null", O_RDWR);
                    if (dn >= 0)
                    {
                        (void)dup2(dn, STDIN_FILENO);
                        (void)dup2(dn, STDOUT_FILENO);
                        (void)dup2(dn, STDERR_FILENO);
                        if (dn > 2)
                        {
                            (void)close(dn);
                        }
                    }
                    execv(program, child_argv);
                    _exit(127);
                }
                else
                {
                    int status = 0;
                    bool exited_early = false;
                    bool observed_prefix = false;
                    bool saw_hup = false;
                    char got[16];
                    size_t got_len = 0u;
                    for (uint32_t step = 0u; step < 100u; step += 1u)
                    {
                        const pid_t w = waitpid(pid, &status, WNOHANG);
                        if (w == pid)
                        {
                            exited_early = true;
                            break;
                        }
                        struct pollfd pfd = { .fd = rd_fd, .events = POLLIN, .revents = 0 };
                        const int pr = poll(&pfd, 1, 50);
                        if (pr > 0 && (pfd.revents & POLLIN) != 0)
                        {
                            const ssize_t rn = read(rd_fd, got + got_len, prefix_len - got_len);
                            if (rn > 0)
                            {
                                got_len += (size_t)rn;
                                if (got_len == prefix_len)
                                {
                                    observed_prefix = memcmp(got, prefix, prefix_len) == 0;
                                    break;
                                }
                            }
                        }
                        else if (pr > 0 && (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) != 0)
                        {
                            saw_hup = true;
                            break;
                        }
                    }
                    if (observed_prefix)
                    {
                        const struct timespec settle = { .tv_sec = 0, .tv_nsec = 20000000L };
                        (void)nanosleep(&settle, NULL);
                        struct pollfd hp = { .fd = rd_fd, .events = 0, .revents = 0 };
                        (void)poll(&hp, 1, 0);
                        const bool writer_open = (hp.revents & (POLLHUP | POLLERR | POLLNVAL)) == 0;
                        const bool still_alive = waitpid(pid, &status, WNOHANG) == 0;
                        if (writer_open && still_alive)
                        {
                            (void)kill(pid, SIGKILL);
                            const pid_t w = waitpid(pid, &status, 0);
                            if (w == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL)
                            {
                                ok = true;
                            }
                            else
                            {
                                wf_fx_fail(fx, "%s (%s): expected SIGKILL termination, got status %d", what, wf_dr_name(program), status);
                            }
                        }
                        else
                        {
                            if (still_alive)
                            {
                                (void)kill(pid, SIGKILL);
                                (void)waitpid(pid, &status, 0);
                            }
                            wf_fx_fail(fx, "%s (%s): depfile writer did not stay blocked mid-write (writer_open=%d alive=%d)", what, wf_dr_name(program), (int)writer_open, (int)still_alive);
                        }
                    }
                    else
                    {
                        if (!exited_early)
                        {
                            (void)kill(pid, SIGKILL);
                            (void)waitpid(pid, &status, 0);
                        }
                        wf_fx_fail(fx, "%s (%s): did not observe depfile probe bytes on FIFO (exited_early=%d hup=%d got=%zu)", what, wf_dr_name(program), (int)exited_early, (int)saw_hup, got_len);
                    }
                }
                free(target);
            }
        }
        (void)close(rd_fd);
    }
    return ok;
}

// In-place depfile contract (#5826): link semantics vs clang (symlink target updated and symlink kept; hard-linked
// inode updated with nlink preserved), size/truncation/directory-ctime/permissions, and interrupted/failing non-mapped
// and direct-mapped compiles across buster-cc, buster-wf, and sibling buster-opt -O2.
static void wf_dr_depfile_inplace(WfFx* fx)
{
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* drivers[3] = { fx->cc, fx->extra, NULL };
    const char* opt_flags[3] = { "", "", "-O2 " };
    uint32_t ndrivers = 2u;
    const bool need_opt = strcmp(wf_dr_name(fx->cc), "buster-cc") == 0;
    if (access(opt_driver, X_OK) == 0)
    {
        drivers[ndrivers++] = opt_driver;
    }
    else if (need_opt)
    {
        wf_fx_fail(fx, "missing sibling buster-opt (%s) for in-place depfile gate", opt_driver);
    }
    char pad[512];
    memset(pad, 'X', sizeof(pad) - 1u);
    pad[sizeof(pad) - 1u] = '\0';

    // Reference symlink and hard-link behavior from clang, confined to temporary build artifacts in fx->out/inplace.
    wf_dr_fresh(fx, "inplace");
    wf_dr_write(fx, "inplace/link.c", "#include \"common.h\"\nint link_fn(void) { return TRANS; }\n");
    wf_dr_write(fx, "inplace/cl_sym_target.d", pad);
    wf_fx_need(fx, symlink("cl_sym_target.d", wf_dr_at(fx, "inplace/cl_sym.d")) == 0 ? 0 : 1, "creating clang depfile symlink");
    wf_dr_need(fx, "clang symlink depfile", fx->clang, "", "-c -MD -Iinc -MF inplace/cl_sym.d inplace/link.c -o inplace/sym.o");
    struct stat lst;
    if (lstat(wf_dr_at(fx, "inplace/cl_sym.d"), &lst) != 0 || !S_ISLNK(lst.st_mode))
    {
        wf_fx_fail(fx, "clang did not preserve the symlinked depfile");
    }
    wf_dr_write(fx, "inplace/cl_hard_alias.d", pad);
    wf_fx_need(fx, link(wf_dr_at(fx, "inplace/cl_hard_alias.d"), wf_dr_at(fx, "inplace/cl_hard.d")) == 0 ? 0 : 1, "creating clang depfile hard link");
    struct stat cl_h0, cl_h1;
    const bool have_cl_h0 = stat(wf_dr_at(fx, "inplace/cl_hard_alias.d"), &cl_h0) == 0;
    wf_dr_need(fx, "clang hard-linked depfile", fx->clang, "", "-c -MD -Iinc -MF inplace/cl_hard.d inplace/link.c -o inplace/hard.o");
    const bool have_cl_h1 = stat(wf_dr_at(fx, "inplace/cl_hard_alias.d"), &cl_h1) == 0;
    if (!have_cl_h0 || !have_cl_h1 || cl_h0.st_ino != cl_h1.st_ino || cl_h1.st_nlink != 2u)
    {
        wf_fx_fail(fx, "clang did not preserve the hard-linked depfile inode");
    }

    // Large units (>= 64 KiB) trigger direct-mapped ELF output (wf_elf_map_begin_cold) on all three drivers.
    for (uint32_t bad = 0u; bad < 2u; bad += 1u)
    {
        FILE* const fp = fopen(wf_dr_at(fx, "%s", bad == 0u ? "inplace/big_ok.c" : "inplace/big_bad.c"), "wb");
        bool ok = fp != NULL;
        if (ok)
        {
            fprintf(fp, "#include \"common.h\"\n");
            for (uint32_t i = 0u; i < 2500u; i += 1u)
            {
                fprintf(fp, "int bf%u(int x) { return x + %u; }\n", i, i + 1u);
            }
            if (bad != 0u)
            {
                fprintf(fp, "#error stop\n");
            }
            ok = fclose(fp) == 0;
        }
        wf_fx_need(fx, ok ? 0 : 1, bad == 0u ? "writing inplace/big_ok.c" : "writing inplace/big_bad.c");
    }

    struct stat full_st;
    const bool have_dev_full = stat("/dev/full", &full_st) == 0 && S_ISCHR(full_st.st_mode);

    for (uint32_t d = 0u; d < ndrivers; d += 1u)
    {
        const char* const drv = drivers[d];
        const char* const of = opt_flags[d];
        const bool is_opt = d == 2u;
        const char* const name = wf_dr_name(drv);
        wf_dr_fresh(fx, "inplace/d");
        wf_dr_need(fx, "in-place baseline", drv, "", "%s-c -MD -Iinc u1.c -o inplace/d/a.o", of);
        wf_dr_need(fx, "in-place reference", drv, "", "%s-c -MD -Iinc -MF inplace/d/ref.d u1.c -o inplace/d/a.o", of);

        // Longer-to-shorter overwrite (ftruncate), shorter-to-longer overwrite, same-size directory ctime.
        wf_dr_write(fx, "inplace/d/a.d", pad);
        wf_dr_need(fx, "in-place shorter overwrite", drv, "", "%s-c -MD -Iinc u1.c -o inplace/d/a.o", of);
        wf_dr_same(fx, drv, "in-place shorter overwrite", "inplace/d/ref.d", "inplace/d/a.d");
        wf_dr_write(fx, "inplace/d/a.d", "x\n");
        wf_dr_need(fx, "in-place longer overwrite", drv, "", "%s-c -MD -Iinc u1.c -o inplace/d/a.o", of);
        wf_dr_same(fx, drv, "in-place longer overwrite", "inplace/d/ref.d", "inplace/d/a.d");
        struct stat dir_before, dir_after;
        const bool have_before = stat(wf_dr_at(fx, "inplace/d"), &dir_before) == 0;
        wf_dr_need(fx, "in-place same-size overwrite", drv, "", "%s-c -MD -Iinc u1.c -o inplace/d/a.o", of);
        const bool have_after = stat(wf_dr_at(fx, "inplace/d"), &dir_after) == 0;
        wf_dr_same(fx, drv, "in-place same-size overwrite", "inplace/d/ref.d", "inplace/d/a.d");
        if (!have_before || !have_after || dir_before.st_ctim.tv_sec != dir_after.st_ctim.tv_sec ||
            dir_before.st_ctim.tv_nsec != dir_after.st_ctim.tv_nsec)
        {
            wf_fx_fail(fx, "%s: in-place depfile overwrite changed the directory's ctime", name);
        }

        // Symlinked depfile: follows and preserves the symlink, matching clang's target bytes.
        wf_dr_write(fx, "inplace/d/sym_target.d", pad);
        wf_fx_need(fx, symlink("sym_target.d", wf_dr_at(fx, "inplace/d/sym.d")) == 0 ? 0 : 1, "creating depfile symlink");
        wf_dr_need(fx, "symlinked depfile", drv, "", "%s-c -MD -Iinc -MF inplace/d/sym.d inplace/link.c -o inplace/sym.o", of);
        if (lstat(wf_dr_at(fx, "inplace/d/sym.d"), &lst) != 0 || !S_ISLNK(lst.st_mode))
        {
            wf_fx_fail(fx, "%s: symlinked depfile was replaced instead of updated in place", name);
        }
        wf_dr_same(fx, drv, "symlinked depfile vs clang", "inplace/cl_sym_target.d", "inplace/d/sym_target.d");

        // Hard-linked depfile: updates the shared inode in place (nlink == 2), matching clang's bytes.
        wf_dr_write(fx, "inplace/d/hard_alias.d", pad);
        wf_fx_need(fx, link(wf_dr_at(fx, "inplace/d/hard_alias.d"), wf_dr_at(fx, "inplace/d/hard.d")) == 0 ? 0 : 1, "creating depfile hard link");
        struct stat h0, h1;
        const bool have_h0 = stat(wf_dr_at(fx, "inplace/d/hard_alias.d"), &h0) == 0;
        wf_dr_need(fx, "hard-linked depfile", drv, "", "%s-c -MD -Iinc -MF inplace/d/hard.d inplace/link.c -o inplace/hard.o", of);
        const bool have_h1 = stat(wf_dr_at(fx, "inplace/d/hard_alias.d"), &h1) == 0;
        if (!have_h0 || !have_h1 || h0.st_ino != h1.st_ino || h1.st_nlink != 2u)
        {
            wf_fx_fail(fx, "%s: hard-linked depfile broke its shared inode", name);
        }
        wf_dr_same(fx, drv, "hard-linked depfile vs clang", "inplace/cl_hard_alias.d", "inplace/d/hard_alias.d");

        // Special files and permissions.
        wf_dr_need(fx, "-MF /dev/null", drv, "", "%s-c -MD -MF /dev/null t.c -o inplace/d/null.o", of);
        if (geteuid() != 0)
        {
            wf_dr_write(fx, "inplace/d/ro.o", "old\n");
            wf_dr_write(fx, "inplace/d/ro.d", "stale\n");
            if (chmod(wf_dr_at(fx, "inplace/d/ro.d"), 0444) == 0)
            {
                wf_dr_refuse(fx, "", drv, "", "%s-c -MD t.c -o inplace/d/ro.o", of);
                wf_dr_need_absent(fx, "a read-only depfile", "inplace/d/ro.o");
                (void)chmod(wf_dr_at(fx, "inplace/d/ro.d"), 0644);
            }
        }

        // Non-mapped rollback: depfile written before object fails -> depfile is cleaned up; mid-write /dev/full fails -> object absent.
        wf_dr_write(fx, "inplace/d/objfail.d", "stale\n");
        wf_dr_refuse(fx, "", drv, "", "%s-c -MD -Iinc -MF inplace/d/objfail.d u1.c -o inplace/d/missingdir/out.o", of);
        wf_dr_need_absent(fx, "an unwritable object after depfile write", "inplace/d/objfail.d");
        if (have_dev_full)
        {
            wf_dr_write(fx, "inplace/d/full.o", "old\n");
            wf_dr_refuse(fx, "", drv, "", "%s-c -MD -Iinc -MF /dev/full u1.c -o inplace/d/full.o", of);
            wf_dr_need_absent(fx, "a depfile write to /dev/full", "inplace/d/full.o");
        }

        // Interrupted non-mapped compile (SIGKILL after positively observing depfile bytes blocked mid-write on a FIFO):
        // On buster-cc and buster-opt, small single units are non-mapped and write the depfile before
        // wf_write_elf_file, so SIGKILL mid-depfile leaves an existing object untouched (bytes and mtime preserved).
        const char* const fifo = wf_dr_at(fx, "inplace/d/block.fifo");
        const bool have_fifo = wf_fx_need(fx, mkfifo(fifo, 0600) == 0 ? 0 : 1, "creating blocking depfile FIFO");
        if (have_fifo && (strstr(name, "buster-cc") != NULL || strstr(name, "buster-opt") != NULL))
        {
            const struct timespec old_ts[2] = { { .tv_sec = 946684800 }, { .tv_sec = 946684800 } };
            wf_dr_write(fx, "inplace/d/killed_nm.o", "old-object\n");
            wf_fx_need(fx, utimensat(AT_FDCWD, wf_dr_at(fx, "inplace/d/killed_nm.o"), old_ts, 0) == 0 ? 0 : 1, "setting stale object mtime");
            char* const nm_argv[] = { (char*)drv, is_opt ? "-O2" : "-O0", "-c", "-MD", "-Iinc", "-MT", "", "-MF", "inplace/d/block.fifo", "u1.c", "-o", "inplace/d/killed_nm.o", NULL };
            if (wf_dr_kill_blocked_fifo(fx, "SIGKILL non-mapped depfile write", fifo, drv, nm_argv, 6u))
            {
                struct stat kst;
                if (stat(wf_dr_at(fx, "inplace/d/killed_nm.o"), &kst) != 0 || kst.st_mtime != 946684800 || kst.st_size != 11)
                {
                    wf_fx_fail(fx, "%s: SIGKILL during non-mapped depfile write modified the object", name);
                }
            }
        }

        // Direct-mapped build (>= 64 KiB existing object on tmpfs triggers wf_elf_map_begin_cold on all three drivers):
        //  - compile or depfile failure aborts the mapping and removes both files;
        //  - SIGKILL mid-depfile leaves the direct-mapped object already updated on disk as documented.
        struct statfs shm_fs;
        char shm_dir[] = "/dev/shm/wf_driver_dep_XXXXXX";
        if (statfs("/dev/shm", &shm_fs) == 0 && shm_fs.f_type == TMPFS_MAGIC &&
            wf_fx_need(fx, mkdtemp(shm_dir) != NULL ? 0 : 1, "a temporary /dev/shm directory for mapped depfile tests"))
        {
            char shm_obj[96];
            char shm_dep[96];
            snprintf(shm_obj, sizeof(shm_obj), "%s/big.o", shm_dir);
            snprintf(shm_dep, sizeof(shm_dep), "%s/big.d", shm_dir);

            // Seed >= 64 KiB object on tmpfs so subsequent overwrites take the direct-mapped path on all three drivers.
            wf_dr_need(fx, "a mapped compile with -MD", drv, "", "%s-c -MD -Iinc inplace/big_ok.c -o %s", of, shm_obj);
            struct stat mst;
            if (stat(shm_obj, &mst) != 0 || mst.st_size < 65536 || stat(shm_dep, &mst) != 0 || mst.st_size <= 0)
            {
                wf_fx_fail(fx, "%s: mapped seed compile did not produce >= 64 KiB object and depfile", name);
            }

            // Mapped + depfile directory error: aborts mapping and removes object.
            wf_dr_refuse(fx, "", drv, "", "%s-c -MD -Iinc -MF . inplace/big_ok.c -o %s", of, shm_obj);
            if (stat(shm_obj, &mst) == 0)
            {
                wf_fx_fail(fx, "%s: mapped compile with directory -MF left object on disk", name);
            }

            // Mapped + /dev/full depfile write error: aborts mapping and removes object.
            if (have_dev_full)
            {
                wf_dr_need(fx, "re-seeding mapped object", drv, "", "%s-c -Iinc inplace/big_ok.c -o %s", of, shm_obj);
                wf_dr_refuse(fx, "", drv, "", "%s-c -MD -Iinc -MF /dev/full inplace/big_ok.c -o %s", of, shm_obj);
                if (stat(shm_obj, &mst) == 0)
                {
                    wf_fx_fail(fx, "%s: mapped compile with -MF /dev/full left object on disk", name);
                }
            }

            // Mapped + compile failure: aborts mapping and removes both stale object and stale depfile.
            wf_dr_need(fx, "re-seeding mapped object and depfile", drv, "", "%s-c -MD -Iinc inplace/big_ok.c -o %s", of, shm_obj);
            wf_dr_refuse(fx, "", drv, "", "%s-c -MD -Iinc inplace/big_bad.c -o %s", of, shm_obj);
            if (stat(shm_obj, &mst) == 0 || stat(shm_dep, &mst) == 0)
            {
                wf_fx_fail(fx, "%s: failed mapped compile left stale object or depfile on disk", name);
            }

            // Mapped + SIGKILL mid-depfile write: object was already written through its mapping before depfile open.
            if (have_fifo)
            {
                const struct timespec old_ts[2] = { { .tv_sec = 946684800 }, { .tv_sec = 946684800 } };
                wf_dr_need(fx, "re-seeding mapped object for SIGKILL", drv, "", "%s-c -Iinc inplace/big_ok.c -o %s", of, shm_obj);
                wf_fx_need(fx, utimensat(AT_FDCWD, shm_obj, old_ts, 0) == 0 ? 0 : 1, "setting stale mapped object mtime");
                char* const map_argv[] = { (char*)drv, is_opt ? "-O2" : "-O0", "-c", "-MD", "-Iinc", "-MT", "", "-MF", "inplace/d/block.fifo", "inplace/big_ok.c", "-o", shm_obj, NULL };
                if (wf_dr_kill_blocked_fifo(fx, "SIGKILL direct-mapped depfile write", fifo, drv, map_argv, 6u))
                {
                    if (stat(shm_obj, &mst) != 0 || mst.st_size < 65536 || mst.st_mtime < 1000000000)
                    {
                        wf_fx_fail(fx, "%s: direct-mapped object was not updated before depfile write on tmpfs", name);
                    }
                }
            }
            (void)unlink(shm_obj);
            (void)unlink(shm_dep);
            (void)rmdir(shm_dir);
        }
        if (have_fifo)
        {
            (void)unlink(fifo);
        }
    }
}

// Files a depfile lists that the unit never enters, and -MMD's system headers, against clang (#5301):
//  - a header __has_include finds, even in an #if operand that is already false, and through a macro;
//  - a user-directory header entered from a system header, which -MMD leaves out as clang does;
//  - a guarded header skipped through the batch's VFS because a header before it defined its guard (d1.c includes
//    g.h twice, which records its guard in the VFS);
//  - a header replayed in a batch whose segment after an include point does not hold (#5368): d3.c records n.h with
//    s.h guard-skipped under WANT_S, and d4.c, without WANT_S, lists neither s.h nor what n.h skipped there;
//  - probes in a dead operand reached through a macro that names another (HI2), through an object-like name for
//    __has_include (HI3), and through a header's macro call that d5.c defines as 0 and d6.c as __has_include, so a
//    recording of r.h in d5.c must not stand for d6.c's (#5368);
//  - a user header (u.h, with u2.h) recorded while a system header includes it (d7.c) and replayed from a user file
//    (d8.c), both in one unit (d9.c), and recorded from a user file and replayed from a system header (d10.c): -MMD
//    lists it exactly when clang does (#5368).
static void wf_dr_depfile_probes(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "dx/inc/probe.h", "#define PROBE 1\n" },
        { "dx/inc/probe2.h", "#define PROBE2 1\n" },
        { "dx/inc/probe3.h", "#define PROBE3 1\n" },
        { "dx/inc/probe4.h", "#define PROBE4 1\n" },
        { "dx/inc/probe5.h", "#define PROBE5 1\n" },
        { "dx/inc/probe6.h", "#define PROBE6 1\n" },
        { "dx/inc/r.h", "#ifndef R_H\n#define R_H\n#if defined(NOT_DEFINED) && MAYBE(<probe6.h>)\n#endif\nint r;\n#endif\n" },
        { "dx/inc/u2.h", "#ifndef U2_H\n#define U2_H\nint u2;\n#endif\n" },
        { "dx/inc/u.h", "#ifndef U_H\n#define U_H\n#include \"u2.h\"\nint u;\n#endif\n" },
        { "dx/inc/user_from_sys.h", "#define FROM_SYS 1\n" },
        { "dx/inc/g.h", "#ifndef G_H\n#define G_H\nint g;\n#endif\n" },
        { "dx/inc/def.h", "#define G_H 1\n" },
        { "dx/inc/f.h", "#ifndef F_H\n#define F_H\n#endif\n" },
        { "dx/inc/s.h", "#ifndef S_H\n#define S_H\n#include \"f.h\"\nint s;\n#endif\n" },
        { "dx/inc/n.h", "#ifndef N_H\n#define N_H\n#include \"f.h\"\nint n;\n#if defined(WANT_S)\n#include \"s.h\"\n#endif\n#endif\n" },
        { "dx/sys/sysa.h", "#ifndef SYSA_H\n#define SYSA_H\n#include <u.h>\n#endif\n" },
        { "dx/sys/sysx.h", "#ifndef SYSX_H\n#define SYSX_H\n#include <user_from_sys.h>\n#endif\n" },
        { "dx/d1.c", "#define HAS_INC(x) __has_include(x)\n#if defined(NOT_DEFINED) && __has_include(\"probe.h\")\n#endif\n"
                     "#if defined(NOT_DEFINED) && HAS_INC(<probe3.h>)\n#endif\n#define HI2(x) HAS_INC(x)\n#define HI3 __has_include\n"
                     "#if 1 || HI2(<probe4.h>)\n#endif\n#if 0 && HI3(<probe5.h>)\n#endif\n"
                     "#if __has_include(<probe2.h>) && !__has_include(\"missing.h\")\n#endif\n"
                     "#include <sysx.h>\n#include \"g.h\"\n#include \"g.h\"\nint d1(void) { return FROM_SYS; }\n" },
        { "dx/d2.c", "#include \"def.h\"\n#include \"g.h\"\nint d2(void) { return 2; }\n" },
        { "dx/d3.c", "#define WANT_S 1\n#include \"s.h\"\n#include \"n.h\"\nint d3(void) { return 3; }\n" },
        { "dx/d4.c", "#include \"n.h\"\nint d4(void) { return 4; }\n" },
        { "dx/d5.c", "#define MAYBE(x) 0\n#include \"r.h\"\nint d5(void) { return 5; }\n" },
        { "dx/d6.c", "#define MAYBE(x) __has_include(x)\n#include \"r.h\"\nint d6(void) { return 6; }\n" },
        { "dx/d7.c", "#include <sysa.h>\nint d7(void) { return 7; }\n" },
        { "dx/d8.c", "#include \"u.h\"\nint d8(void) { return 8; }\n" },
        { "dx/d9.c", "#include <sysa.h>\n#include \"u.h\"\nint d9(void) { return 9; }\n" },
        { "dx/d10.c", "#include <sysa.h>\nint d10(void) { return 10; }\n" },
    };
    const char* const drivers[2] = { fx->cc, fx->extra };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    for (uint32_t m = 0u; m < 2u; m += 1u)
    {
        const char* const mode = m == 0u ? "-MD" : "-MMD";
        wf_dr_fresh(fx, "dx/clang");
        for (uint32_t u = 1u; u <= 10u; u += 1u)
        {
            wf_dr_need(fx, "dx/", fx->clang, "", "-c %s -Idx/inc -isystem dx/sys dx/d%u.c -o dx/clang/d%u.o", mode, u, u);
        }
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            wf_dr_fresh(fx, "dx/one");
            wf_dr_fresh(fx, "dx/batch");
            wf_dr_need(fx, "dx/ in a batch", drivers[d], "dx/batch",
                       "-c %s -I../inc -isystem ../sys ../d1.c ../d2.c ../d3.c ../d4.c ../d5.c ../d6.c ../d7.c ../d8.c ../d9.c ../d10.c", mode);
            for (uint32_t u = 1u; u <= 10u; u += 1u)
            {
                char clang_d[32], depfile[32];
                snprintf(clang_d, sizeof(clang_d), "dx/clang/d%u.d", u);
                snprintf(depfile, sizeof(depfile), "dx/one/d%u.d", u);
                wf_dr_need(fx, "dx/", drivers[d], "", "-c %s -Idx/inc -isystem dx/sys dx/d%u.c -o dx/one/d%u.o", mode, u, u);
                wf_dr_same_files(fx, drivers[d], mode, clang_d, ".", depfile);
                snprintf(depfile, sizeof(depfile), "d%u.d", u);
                wf_dr_same_files(fx, drivers[d], mode, clang_d, "dx/batch", depfile);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 7. driver: ninja, and a rewritten object's time
// ---------------------------------------------------------------------------

// Gives the file this moment's time, at least a second after any file before it.
static void wf_dr_touch_later(WfFx* fx, const char* path)
{
    (void)sleep(1u);
    wf_fx_need(fx, utimensat(AT_FDCWD, wf_dr_at(fx, "%s", path), NULL, 0) == 0 ? 0 : 1, "touching a header");
}

// Where ninja is installed, editing a transitive header rebuilds exactly the objects that include it.
static void wf_dr_ninja(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "nj/inc/c.h", "#ifndef C_H\n#define C_H\n#include \"t.h\"\n#endif\n" },
        { "nj/inc/t.h", "#define T 1\n" },
        { "nj/inc/o.h", "#define O 1\n" },
        { "nj/a.c", "#include \"c.h\"\nint a(void) { return T; }\n" },
        { "nj/b.c", "#include \"c.h\"\nint b(void) { return 2; }\n" },
        { "nj/c.c", "#include \"o.h\"\nint c(void) { return O; }\n" },
    };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    if (wf_dr_run(fx, "ninja", "nj", "--version") == 127)
    {
        printf("ninja is not installed: the incremental test is skipped\n");
    }
    else
    {
        char text[PATH_MAX + 512];
        snprintf(text, sizeof(text), "rule cc\n  command = %s -MD -MF $out.d -Iinc -c $in -o $out\n  depfile = $out.d\n  deps = gcc\n"
                                     "build a.o: cc a.c\nbuild b.o: cc b.c\nbuild c.o: cc c.c\n", fx->cc);
        wf_dr_write(fx, "nj/build.ninja", text);
        wf_dr_need(fx, "a clean build", "ninja", "nj", "%s", "");
        wf_dr_touch_later(fx, "nj/inc/t.h");
        wf_dr_need(fx, "a build after an edit", "ninja", "nj", "-v");
        if (!wf_file_has(fx->log, " -o a.o") || !wf_file_has(fx->log, " -o b.o") || wf_file_has(fx->log, " -o c.o"))
        {
            wf_fx_fail(fx, "ninja did not rebuild exactly a.o and b.o after an edit of t.h:");
            wf_fx_print_file(fx->log);
        }
    }
}

// A unit of 64 KiB or more rewrites an existing object on tmpfs through a shared mapping; with the size unchanged, only the
// mtime tells make, ninja and buster-ld --daemon that the object is new (#5399).
static void wf_dr_rewrite_time(WfFx* fx)
{
    char dir[] = "/dev/shm/wf_driver_mtime_XXXXXX";
    struct statfs fs;
    if (statfs("/dev/shm", &fs) != 0 || fs.f_type != TMPFS_MAGIC)
    {
        printf("/dev/shm is not tmpfs: the mtime test is skipped\n");
    }
    else if (wf_fx_need(fx, mkdtemp(dir) != NULL ? 0 : 1, "a directory in /dev/shm"))
    {
        const char* const drivers[2] = { fx->cc, fx->extra };
        char object[64];
        snprintf(object, sizeof(object), "%s/big.o", dir);
        wf_dr_write(fx, "seed.c", "extern int seed;\nint main(void) { return seed; }\n");
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            struct stat st[2] = { 0 };
            for (uint32_t k = 0u; k < 2u; k += 1u)
            {
                const struct timespec old[2] = { { .tv_sec = 946684800 }, { .tv_sec = 946684800 } };
                FILE* const fp = fopen(wf_dr_at(fx, "big.c"), "wb");
                bool ok = fp != NULL;
                if (ok)
                {
                    fprintf(fp, "int seed = %u;\n", 7u + k);
                    for (uint32_t i = 0u; i < 6000u; i += 1u)
                    {
                        fprintf(fp, "int f%u(int x) { return x * %u + seed; }\n", i, i + 1u);
                    }
                    ok = fclose(fp) == 0;
                }
                ok = ok && (k == 0u || utimensat(AT_FDCWD, object, old, 0) == 0);
                wf_fx_need(fx, ok ? 0 : 1, "writing the large unit");
                wf_dr_need(fx, "the large unit", drivers[d], "", "-c big.c -o %s", object);
                wf_fx_need(fx, stat(object, &st[k]) == 0 ? 0 : 1, "the large object");
            }
            if (st[0].st_size != st[1].st_size || st[0].st_size < 65536)
            {
                wf_fx_fail(fx, "%s: the large objects are %lld and %lld bytes, not one size of 64 KiB or more", wf_dr_name(drivers[d]), (long long)st[0].st_size, (long long)st[1].st_size);
            }
            if (st[1].st_mtime < 1000000000)
            {
                wf_fx_fail(fx, "%s rewrote a same-size object on tmpfs without advancing its mtime", wf_dr_name(drivers[d]));
            }
            if (wf_dr_need(fx, "linking the large object", fx->clang, "", "seed.c %s -o seed", object))
            {
                const int seed = wf_dr_run(fx, wf_dr_at(fx, "seed"), "", "%s", "");
                if (seed != 8)
                {
                    wf_fx_fail(fx, "%s: the rewritten object holds seed %d, not 8", wf_dr_name(drivers[d]), seed);
                }
            }
            (void)unlink(object);
        }
        (void)rmdir(dir);
    }
}

// ---------------------------------------------------------------------------
// 8. driver: files and memory (#5247)
// ---------------------------------------------------------------------------

// A symlinked directory and `..` in an include resolve against the physical target directory (never textual collapse),
// matching clang alone and in batches with -MD.
static void wf_dr_symlinks(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "sym/real/x.h", "int which = 11;\n" },
        { "sym/fake/x.h", "int which = 22;\n" },
        { "sym/real/sub/a.c", "#include \"../x.h\"\nint get(void) { return which; }\n" },
        { "sym/real/sub/b.c", "#include \"../x.h\"\nint get(void) { return which + 100; }\n" },
    };
    const char* const drivers[2] = { fx->cc, fx->extra };
    char want[64];
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_fx_need(fx, symlink("../real/sub", wf_dr_at(fx, "sym/fake/sub")) == 0 ? 0 : 1, "a symbolic link");
    wf_dr_same_value(fx, "sym/real/sub/a.c", NULL);
    wf_dr_same_value(fx, "sym/fake/sub/b.c", NULL);
    snprintf(want, sizeof(want), "%s", wf_dr_value(fx, fx->clang, "sym/fake/sub/b.c"));
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        wf_dr_fresh(fx, "sym/out");
        wf_dr_need(fx, "a symlinked directory", fx->clang, "", "-c -MD sym/real/sub/a.c -o sym/out/cl_a.o");
        wf_dr_need(fx, "a symlinked directory", fx->clang, "", "-c -MD sym/fake/sub/b.c -o sym/out/cl_b.o");
        wf_dr_need(fx, "a symlinked directory in a batch", drivers[d], "sym/out", "-c -MD ../real/sub/a.c ../fake/sub/b.c");
        wf_dr_same_files(fx, drivers[d], "a symlinked directory", "sym/out/cl_a.d", "sym/out", "a.d");
        wf_dr_same_files(fx, drivers[d], "a symlinked directory", "sym/out/cl_b.d", "sym/out", "b.d");
        wf_dr_need_linked(fx, drivers[d], "sym/out/b.o", want);
    }
}

// Fresh and overwritten objects, including one that shrinks a larger file, are the same alone and in a batch in a
// subdirectory; units of 0, 8,192 and 65,536 bytes compile the same alone and in a batch.
static void wf_dr_sizes(WfFx* fx)
{
    static const char units[] = "../../u1.c ../../u2.c ../../u3.c ../../u4.c ../../u5.c ../../u6.c";
    static const char get_81[] = "int get(void) { return 81; }\n";
    static const char get_65[] = "int get(void) { return 65; }\n";
    const char* const drivers[2] = { fx->cc, fx->extra };
    wf_dr_mkdir(fx, "io");
    wf_dr_write(fx, "io/sz0.c", "");
    wf_dr_write_filled(fx, "io/sz8k.c", get_81, ' ', 8192u - (uint32_t)strlen(get_81), "");
    wf_dr_write_filled(fx, "io/sz64k.c", get_65, ' ', 65536u - (uint32_t)strlen(get_65), "");
    wf_dr_same_value(fx, "io/sz8k.c", "81");
    wf_dr_same_value(fx, "io/sz64k.c", "65");
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        wf_dr_fresh(fx, "io/fresh");
        wf_dr_fresh(fx, "io/over");
        wf_dr_need(fx, "a fresh object", drivers[d], "", "-c t.c -o io/fresh/t.o");
        wf_dr_write_filled(fx, "io/over/t.o", "", '0', 131072u, "");
        wf_dr_need(fx, "an object over a larger file", drivers[d], "", "-c t.c -o io/over/t.o");
        wf_dr_same(fx, drivers[d], "an object over a larger file", "io/fresh/t.o", "io/over/t.o");
        wf_dr_need(fx, "a fresh batch", drivers[d], "io/fresh", "-c -I../../inc -isystem ../../sys %s", units);
        wf_dr_need(fx, "a batch to overwrite", drivers[d], "io/over", "-c -I../../inc -isystem ../../sys %s", units);
        wf_dr_need(fx, "a batch over itself", drivers[d], "io/over", "-c -I../../inc -isystem ../../sys %s", units);
        for (uint32_t u = 1u; u <= 6u; u += 1u)
        {
            char fresh[32], over[32];
            snprintf(fresh, sizeof(fresh), "io/fresh/u%u.o", u);
            snprintf(over, sizeof(over), "io/over/u%u.o", u);
            wf_dr_same(fx, drivers[d], "a batch over itself", fresh, over);
        }
        wf_dr_fresh(fx, "io/bsz");
        wf_dr_need(fx, "an empty unit", drivers[d], "", "-c io/sz0.c -o io/sz0.o");
        wf_dr_need(fx, "units of boundary sizes", drivers[d], "io/bsz", "-c ../sz0.c ../sz8k.c ../sz64k.c");
        wf_dr_need(fx, "a unit of 8192 bytes", drivers[d], "", "-c io/sz8k.c -o io/sz8k_s.o");
        wf_dr_need(fx, "a unit of 65536 bytes", drivers[d], "", "-c io/sz64k.c -o io/sz64k_s.o");
        wf_dr_same(fx, drivers[d], "alone and in a batch", "io/sz8k_s.o", "io/bsz/sz8k.o");
        wf_dr_same(fx, drivers[d], "alone and in a batch", "io/sz64k_s.o", "io/bsz/sz64k.o");
    }
}

// Large .rodata, .data and .tdata sections travel as writev spans on the file path (#5238); the object matches buster-wf's
// (which never sets elf_direct_data), a batch unit, stdout, and forced short-write recovery.
static void wf_dr_spans(WfFx* fx)
{
    char to_stdout[] = "-c spans/big.c -o -";
    wf_dr_mkdir(fx, "spans/batch");
    wf_dr_write_filled(fx, "spans/big.c", "const char* big_ro = \"", 'a', 6000u,
                       "\";\nunsigned char big_data[5000] = {1};\n__thread unsigned char big_tls[5000] = {2};\n"
                       "int get(void) { return big_ro[0] + big_data[0] + big_tls[0]; }\n");
    wf_dr_need(fx, "large sections", fx->cc, "", "-c spans/big.c -o spans/big_cc.o");
    wf_dr_need(fx, "large sections", fx->extra, "", "-c spans/big.c -o spans/big_wf.o");
    wf_dr_need(fx, "large sections in a batch", fx->cc, "spans/batch", "-c ../big.c");
    wf_fx_need(fx, wf_dr_exec(fx, fx->cc, "", NULL, wf_dr_at(fx, "spans/big_stdout.o"), to_stdout), "large sections to stdout");
    wf_dr_same(fx, fx->cc, "large sections", "spans/big_cc.o", "spans/big_wf.o");
    wf_dr_same(fx, fx->cc, "large sections in a batch", "spans/big_cc.o", "spans/batch/big.o");
    wf_dr_same(fx, fx->cc, "large sections to stdout", "spans/big_cc.o", "spans/big_stdout.o");
    wf_dr_need(fx, "--short-write 128", fx->extra, "", "--short-write 128 -c spans/big.c -o spans/short128.o");
    wf_dr_need(fx, "--short-write 8192", fx->extra, "", "--short-write 8192 -c spans/big.c -o spans/short8192.o");
    wf_dr_same(fx, fx->extra, "--short-write 128", "spans/big_cc.o", "spans/short128.o");
    wf_dr_same(fx, fx->extra, "--short-write 8192", "spans/big_cc.o", "spans/short8192.o");
}

// ---------------------------------------------------------------------------
// 9. driver: byte order marks, line markers, #include_next and directories with a header's name
// ---------------------------------------------------------------------------

// UTF-8 byte order marks (#5608) are skipped in the main file and in included files, including mapped files over 64 KiB and
// a batch.
static void wf_dr_byte_order_marks(WfFx* fx)
{
    static const char header[] = "\357\273\277#ifndef BOM_H\n#define BOM_H\n#define BOM_VAL 40\nextern int bom_waits;\n#endif\n";
    static const char source[] = "\357\273\277#include \"bom_h.h\"\nint get(void) { return BOM_VAL + __LINE__; }\n";
    static const WfDrFile files[] = {
        { "bom/bom_h.h", header },
        { "bom/bom.c", source },
        { "bom/batch/bom_h.h", header },
        { "bom/batch/u1.c", source },
        { "bom/batch/u2.c", source },
        { "bom/batch/u3.c", source },
        { "bom/batch/u4.c", source },
    };
    const char* const drivers[2] = { fx->cc, fx->extra };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_write_filled(fx, "bom/bom_big.c", "\357\273\277", ' ', 70000u, "\n#include \"bom_big_h.h\"\nint get(void) { return bom_big_hdr() * 10 + __LINE__; }\n");
    wf_dr_write_filled(fx, "bom/bom_big_h.h", "\357\273\277", ' ', 70000u, "\nstatic inline int bom_big_hdr(void) { return __LINE__; }\n");
    wf_dr_same_value(fx, "bom/bom.c", "42");
    wf_dr_same_value(fx, "bom/bom_big.c", "23");
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        (void)wf_dr_take_objects(fx, "bom/batch");
        wf_dr_need(fx, "byte order marks in a batch", drivers[d], "bom/batch", "-c --demand-stats u1.c u2.c u3.c u4.c");
        wf_dr_need_waited(fx, drivers[d], "byte order marks");
        for (uint32_t u = 1u; u <= 4u; u += 1u)
        {
            char object[32];
            snprintf(object, sizeof(object), "bom/batch/u%u.o", u);
            wf_dr_need_linked(fx, drivers[d], object, "42");
        }
    }
}

// GNU line markers (#5613): direct markers with flags and a real clang -E preprocessed source, against clang.
static void wf_dr_line_markers(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "lm/lmh.h", "#define LMH 5\n" },
        { "lm/lm.c", "#include \"lmh.h\"\n# 100 \"gen/parser.y\"\nint get(void) {\n# 7 \"other.c\" 1 3 4\n"
                     "    return __LINE__ + (__FILE__[0] == 'o' ? 1000 : 0) + LMH;\n}\n" },
    };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_same_value(fx, "lm/lm.c", "1012");
    wf_dr_need(fx, "-E", fx->clang, "", "-E lm/lm.c -o lm/lm.i");
    wf_dr_same_value(fx, "lm/lm.i", "1012");
}

// #include_next across a batch matches clang's values and -MD depfiles.
static void wf_dr_include_next(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "nx1/chain.h", "#ifndef CHAIN_H\n#define CHAIN_H\n#include_next <chain.h>\n#endif\n" },
        { "nx2/chain.h", "#define NX_VAL 42\n" },
    };
    const char* const drivers[2] = { fx->cc, fx->extra };
    char name[32], depfile[32], value[16];
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_mkdir(fx, "nx_out/c");
    for (uint32_t u = 1u; u <= 4u; u += 1u)
    {
        snprintf(name, sizeof(name), "nx_out/n%u.c", u);
        wf_dr_writef(fx, name, "#include <chain.h>\nint get(void) { return NX_VAL + %u; }\n", u);
        wf_dr_need(fx, "#include_next", fx->clang, "", "-c -MD -Inx1 -Inx2 nx_out/n%u.c -o nx_out/c/n%u.o", u, u);
    }
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        wf_dr_fresh(fx, "nx_out/b");
        wf_dr_need(fx, "#include_next in a batch", drivers[d], "nx_out/b", "-c -MD -I../../nx1 -I../../nx2 ../n1.c ../n2.c ../n3.c ../n4.c");
        for (uint32_t u = 1u; u <= 4u; u += 1u)
        {
            snprintf(name, sizeof(name), "nx_out/c/n%u.d", u);
            snprintf(depfile, sizeof(depfile), "n%u.d", u);
            wf_dr_same_files(fx, drivers[d], "#include_next", name, "nx_out/b", depfile);
            snprintf(name, sizeof(name), "nx_out/b/n%u.o", u);
            snprintf(value, sizeof(value), "%u", 42u + u);
            wf_dr_need_linked(fx, drivers[d], name, value);
        }
    }
}

// A directory with a header's name is no match, and the search goes on (#6217): beside the including file, in the first -I
// directory, by its absolute name and for the probes, alone and in a batch, whose later units take the header from the cache.
static void wf_dr_directory_headers(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "dh2/dir.h", "#define DH_VAL 40\n" },
        { "dh2/Core", "#define DH_CORE 2\n" },
        { "dh/angled.c", "#include <dir.h>\n#include <Core>\nint get(void) { return DH_VAL + DH_CORE; }\n" },
        { "dh/quoted.c", "#include \"dir.h\"\n#include \"Core\"\nint get(void) { return DH_VAL + DH_CORE + 1; }\n" },
        { "dh/next.c", "#include <through.h>\nint get(void) { return DH_VAL + 4; }\n" },
        { "dh0/through.h", "#include_next <dir.h>\n" },
        { "dh/probe.c", "#if __has_include(<dir.h>)\n#define A 1\n#else\n#define A 0\n#endif\n"
                        "#if __has_include(\"dir.h\")\n#define B 2\n#else\n#define B 0\n#endif\n"
                        "#if __has_include(<Core>)\n#define C 4\n#else\n#define C 0\n#endif\n"
                        "#if __has_include(DH_ABSOLUTE)\n#define D 8\n#else\n#define D 0\n#endif\n"
                        "int get(void) { return A + B + C + D; }\n" },
        { "dh/missing.c", "#include <dir.h>\nint get(void) { return 1; }\n" },
        { "dh/missing_quoted.c", "#include \"Core\"\nint get(void) { return 1; }\n" },
        { "dh/missing_absolute.c", "#include DH_ABSOLUTE\nint get(void) { return 1; }\n" },
    };
    static const char* const directories[] = { "dh/dir.h", "dh/Core", "dh1/dir.h", "dh1/Core" };
    const char* const programs[3] = { fx->clang, fx->cc, fx->extra };
    char absolute[PATH_MAX + 64];
    char arguments[PATH_MAX + 128];
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(directories); i += 1u)
    {
        wf_dr_mkdir(fx, directories[i]);
    }
    snprintf(absolute, sizeof(absolute), "'-DDH_ABSOLUTE=\"%s\"'", wf_dr_at(fx, "dh1/dir.h"));
    wf_dr_same_value(fx, "-Idh1 -Idh2 dh/angled.c", "42");
    wf_dr_same_value(fx, "-Idh1 -Idh2 dh/quoted.c", "43");
    wf_dr_same_value(fx, "-Idh0 -Idh1 -Idh2 dh/next.c", "44");
    snprintf(arguments, sizeof(arguments), "%s -Idh1 dh/probe.c", absolute);
    wf_dr_same_value(fx, arguments, "0");
    snprintf(arguments, sizeof(arguments), "%s -Idh1 -Idh2 dh/probe.c", absolute);
    wf_dr_same_value(fx, arguments, "7");
    for (uint32_t p = 0u; p < 3u; p += 1u)
    {
        wf_dr_refuse(fx, "'dir.h' file not found", programs[p], "", "-c -Idh1 dh/missing.c -o run/v.o");
        wf_dr_refuse(fx, "'Core' file not found", programs[p], "", "-c -Idh1 dh/missing_quoted.c -o run/v.o");
        wf_dr_refuse(fx, "file not found", programs[p], "", "-c %s -Idh1 dh/missing_absolute.c -o run/v.o", absolute);
    }
    wf_dr_fresh(fx, "dh_out/c");
    wf_dr_need(fx, "directories with a header's name", fx->clang, "", "-c -MD -Idh1 -Idh2 dh/angled.c -o dh_out/c/angled.o");
    wf_dr_need(fx, "directories with a header's name", fx->clang, "", "-c -MD -Idh1 -Idh2 dh/quoted.c -o dh_out/c/quoted.o");
    for (uint32_t d = 1u; d < 3u; d += 1u)
    {
        wf_dr_fresh(fx, "dh_out/b");
        wf_dr_need(fx, "directories with a header's name in a batch", programs[d], "dh_out/b", "-c -MD -I../../dh1 -I../../dh2 ../../dh/angled.c ../../dh/quoted.c");
        wf_dr_same_files(fx, programs[d], "directories with a header's name", "dh_out/c/angled.d", "dh_out/b", "angled.d");
        wf_dr_same_files(fx, programs[d], "directories with a header's name", "dh_out/c/quoted.d", "dh_out/b", "quoted.d");
        wf_dr_need_linked(fx, programs[d], "dh_out/b/angled.o", "42");
        wf_dr_need_linked(fx, programs[d], "dh_out/b/quoted.o", "43");
    }
}

// "../x.h" starts from an include directory even if nothing is in it (#6707). The engine lists a directory after a few headers
// that aren't there, and then skips an empty one: that must not hold for a name that leaves it. Alone and in a batch.
static void wf_dr_empty_directory(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "ed/a/x.h", "#define ED_VAL 1\n" },
        { "ed/a/only.h", "#define ED_ONLY 1\n" },
        { "ed/b/x.h", "#define ED_VAL 2\n" },
        { "ed/b/inc/h1.h", "" },
        { "ed/b/inc/h2.h", "" },
        { "ed/b/inc/h3.h", "" },
        { "ed/b/inc/h4.h", "" },
        { "ed/b/inc/h5.h", "" },
        { "ed/b/inc/h6.h", "" },
        { "ed/b/inc/h7.h", "" },
        { "ed/b/inc/h8.h", "" },
        { "ed/many.h", "#include <h1.h>\n#include <h2.h>\n#include <h3.h>\n#include <h4.h>\n#include <h5.h>\n#include <h6.h>\n#include <h7.h>\n"
                       "#include <h8.h>\n" },
        { "ed/up.c", "#include \"many.h\"\n#include <../x.h>\nint get(void) { return ED_VAL; }\n" },
        { "ed/probe.c", "#include \"many.h\"\n#if __has_include(<../only.h>)\nint get(void) { return 5; }\n#else\nint get(void) { return 6; }\n#endif\n" },
    };
    const char* const programs[3] = { fx->clang, fx->cc, fx->extra };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_mkdir(fx, "ed/a/inc");
    wf_dr_same_value(fx, "-Ied/a/inc -Ied/b/inc ed/up.c", "1");
    wf_dr_same_value(fx, "-Ied/a/inc -Ied/b/inc ed/probe.c", "5");
    wf_dr_fresh(fx, "ed_out/c");
    wf_dr_need(fx, "an empty include directory", fx->clang, "", "-c -MD -Ied/a/inc -Ied/b/inc ed/up.c -o ed_out/c/up.o");
    for (uint32_t d = 1u; d < 3u; d += 1u)
    {
        wf_dr_fresh(fx, "ed_out/b");
        wf_dr_need(fx, "an empty include directory in a batch", programs[d], "ed_out/b", "-c -MD -I../../ed/a/inc -I../../ed/b/inc ../../ed/probe.c ../../ed/up.c");
        wf_dr_same_files(fx, programs[d], "an empty include directory", "ed_out/c/up.d", "ed_out/b", "up.d");
        wf_dr_need_linked(fx, programs[d], "ed_out/b/up.o", "1");
        wf_dr_need_linked(fx, programs[d], "ed_out/b/probe.o", "5");
    }
}

// A `-include` file that is not found or cannot be opened fails the unit, alone, after a good one and in a batch, and one
// that is in the working directory or an include directory is read, not one beside the unit (#6303).
static void wf_dr_forced_includes(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "fi.h", "#define FI_VAL 40\n" },
        { "fi2.h", "#define FI_MORE 2\n" },
        { "fi_inc/fi3.h", "#define FI_DIR 1\n" },
        { "fi/fi.h", "#define FI_VAL 9\n" },
        { "fi/beside.h", "#define FI_VAL 9\n" },
        { "fi/a.c", "int get(void) { return FI_VAL; }\n" },
        { "fi/b.c", "int other(void) { return FI_VAL; }\n" },
        { "fi/two.c", "int get(void) { return FI_VAL + FI_MORE + FI_DIR; }\n" },
    };
    const char* const programs[3] = { fx->clang, fx->cc, fx->extra };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_same_value(fx, "-include fi.h fi/a.c", "40");
    wf_dr_same_value(fx, "-Ifi_inc -include fi.h -include fi2.h -include fi3.h fi/two.c", "43");
    // A socket passes access() and fails open().
    const bool made = mknod(wf_dr_at(fx, "fi_socket"), S_IFSOCK | 0600, 0) == 0;
    if (!made)
    {
        wf_fx_fail(fx, "cannot make the socket fi_socket");
    }
    for (uint32_t p = 0u; p < 3u; p += 1u)
    {
        wf_dr_refuse(fx, "'nope.h' file not found", programs[p], "", "-c -include nope.h fi/a.c -o run/v.o");
        wf_dr_refuse(fx, "'beside.h' file not found", programs[p], "", "-c -include beside.h fi/a.c -o run/v.o");
        wf_dr_refuse(fx, "'nope.h' file not found", programs[p], "", "-c -include fi.h -include nope.h fi/a.c -o run/v.o");
        wf_dr_need_absent(fx, "a missing -include file", "run/v.o");
    }
    for (uint32_t d = 1u; d < 3u; d += 1u)
    {
        wf_dr_refuse(fx, "fi_socket' could not be opened", programs[d], "", "-c -include %s fi/a.c -o run/v.o", wf_dr_at(fx, "fi_socket"));
        wf_dr_fresh(fx, "fi_out");
        wf_dr_refuse(fx, "'nope.h' file not found", programs[d], "fi_out", "-c -include nope.h ../fi/a.c ../fi/b.c");
        wf_dr_need_absent(fx, "a missing -include file in a batch", "fi_out/a.o");
        wf_dr_need_absent(fx, "a missing -include file in a batch", "fi_out/b.o");
    }
}

// A macro, a header or a directive can keep the token check from finding a line (#6190). The prefix
// search can still confirm it (#6533). If completing the prefix repairs the error, keep the old message.
static void wf_dr_token_line(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "tl.h", "int h;\n\n\n" },
        { "tl/macro.c", "#define N 3\nint a;\nint N;\n" },
        { "tl/directive.c", "int a;\n#define Q\nint 3;\n" },
        { "tl/header.c", "#include \"../tl.h\"\nint 3;\n" },
        { "tl/open.c", "int f(void) {\n  return 1;\n" },
        { "tl/forced.h", "int f(void) { return missing; }\n" },
        { "tl/pk1/a.c", "/* pk1 a */\n" },
        { "tl/pk1/b.c", "/* pk1 b */\n" },
        { "tl/pk1/c.c", "/* pk1 c */\n" },
        { "tl/pk1/main.c", "#include \"a.c\"\n#include \"b.c\"\n#include \"c.c\"\n\nstatic void dummy(void)\n{\n#pragma pack()\n}\n\n"
                           "static inline int multi(int x)\n{\n    int y = x + 1;\n    y += 2;\n    (void)y;\n"
                           "    return return __auto_type * 7 + 11;\n}\nint caller(int x) { return multi(x); }\n" },
        { "tl/pk2/a.c", "/* pk2 a */\n" },
        { "tl/pk2/b.c", "/* pk2 b */\n" },
        { "tl/pk2/c.c", "/* pk2 c */\n" },
        { "tl/pk2/main.c", "#include \"a.c\"\n#include \"b.c\"\n#include \"c.c\"\n\nstatic void dummy(void)\n{\n#pragma pack()\n}\n\n"
                           "static inline int longbody(int x)\n{\n    int a0 = x + 1;\n    int a1 = a0 + 2;\n    int a2 = a1 + 3;\n"
                           "    int a3 = a2 + 4;\n    int a4 = a3 + 5;\n    int a5 = a4 + 6;\n    int a6 = a5 + 7;\n"
                           "    int a7 = a6 + 8;\n    int a8 = a7 + 9;\n    int a9 = a8 + 10;\n"
                           "    return return __auto_type * 7 + 11;\n}\n\nint caller(int x) { return longbody(x); }\n" },
        { "tl/pk3/a.c", "/* pk3 a */\n" },
        { "tl/pk3/b.c", "/* pk3 b */\n" },
        { "tl/pk3/c.c", "/* pk3 c */\n" },
        { "tl/pk3/h.h", "static inline int hf(int x)\n{\n    return return __auto_type * 7 + 11;\n}\n" },
        { "tl/pk3/main.c", "#include \"a.c\"\n#include \"b.c\"\n#include \"c.c\"\n#include \"h.h\"\n\nstatic void dummy(void)\n{\n#pragma pack()\n}\n\n"
                           "int caller(int x)\n{\n    return hf(x);\n}\n" },
        { "tl/pk4/a.c", "/* pk4 a */\n" },
        { "tl/pk4/b.c", "/* pk4 b */\n" },
        { "tl/pk4/c.c", "/* pk4 c */\n" },
        { "tl/pk4/main.c", "#include \"a.c\"\n#include \"b.c\"\n#include \"c.c\"\n\nstatic void dummy(void)\n{\n#pragma pack()\n}\n\n"
                           "static inline int multi(int x)\n{\n    int y = x + 1;\n    y += 2;\n    return y * 7 + 11;\n}\n\n"
                           "int caller(int x) { return multi(x); }\n" },
        { "tl/pk5/a.c", "/* pk5 a */\n" },
        { "tl/pk5/b.c", "/* pk5 b */\n" },
        { "tl/pk5/c.c", "/* pk5 c */\n" },
        { "tl/pk5/main.c", ";\n#include \"a.c\"\n#include \"b.c\"\n#include \"c.c\"\n\nstatic void dummy(void)\n{\n#pragma pack()\n}\n\n"
                           "static inline int multi(int x)\n{\n    int y = x + 1;\n    y += 2;\n    (void)y;\n"
                           "    return return __auto_type * 7 + 11;\n}\nint caller(int x) { return multi(x); }\n" },
        { "tl/pk6/a.c", "/* pk6 a */\n" },
        { "tl/pk6/b.c", "/* pk6 b */\n" },
        { "tl/pk6/c.c", "/* pk6 c */\n" },
        { "tl/pk6/main.c", "#include \"a.c\"\n#include \"b.c\"\n#include \"c.c\"\n\nstatic void dummy(void)\n{\n#pragma pack()\n}\n\n"
                           "static inline __attribute__((always_inline)) int ai(int x)\n{\n    int y = x + 1;\n    y += 2;\n    (void)y;\n"
                           "    return return __auto_type * 7 + 11;\n}\nint caller(int x) { return ai(x); }\n" },
        { "tl/semi0.c", ";int f(void) { return return 1; }\n" },
        { "tl/semi0b.c", ";\nint x = missing;\n" },
        { "tl/pk7/a.c", "/* pk7 a */\n" },
        { "tl/pk7/b.c", "/* pk7 b */\n" },
        { "tl/pk7/c.c", "/* pk7 c */\n" },
    };
    static const char* const units[] = { "tl/macro.c", "tl/directive.c", "tl/header.c" };
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[2] = { fx->cc, opt_driver };
    static const char* const mode_flags[2] = { "", "-O2 " };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    // Build tl/pk7/main.c with 256 leading semicolons and 256 empty statements in the packed deferred body so any
    // quadratic retry over stripped zero-offset semicolons would stand out while linear scanning stays immediate.
    {
        char pk7[2048];
        size_t pos = 0u;
        for (uint32_t i = 0u; i < 256u; i += 1u)
        {
            pk7[pos++] = ';';
        }
        pos += (size_t)snprintf(pk7 + pos, sizeof(pk7) - pos,
                                "\n#include \"a.c\"\n#include \"b.c\"\n#include \"c.c\"\n\nstatic void dummy(void)\n{\n#pragma pack()\n}\n\n"
                                "static inline int multi(int x)\n{\n    int y = x + 1;\n    ");
        for (uint32_t i = 0u; i < 256u; i += 1u)
        {
            pk7[pos++] = ';';
        }
        pos += (size_t)snprintf(pk7 + pos, sizeof(pk7) - pos,
                                "\n    return return __auto_type * 7 + y;\n}\nint caller(int x) { return multi(x); }\n");
        const WfDrFile pk7_file = { "tl/pk7/main.c", pk7 };
        wf_dr_write_files(fx, &pk7_file, 1u);
    }
    for (uint32_t u = 0u; u < BUSTER_WF_FX_COUNT(units); u += 1u)
    {
        const char* const want = u == 2u ? ".c:2: error: unexpected '3' after 'int'" : ".c:3: error: unexpected '3' after 'int'";
        wf_dr_refuse(fx, want, fx->cc, "", "-c %s -o run/v.o", units[u]);
    }
    wf_dr_refuse(fx, "compile failed (tl/open.c): a '{' is never closed", fx->cc, "", "-c tl/open.c -o run/v.o");
    wf_dr_refuse(fx, "compile failed (tl.h): use of undeclared identifier 'missing'", fx->cc, "", "-x c -include tl/forced.h -c tl.h -o run/v.o");
    // A packed unity deferred-inline body keeps the source offset of its opening `{`, so an error inside it is reported at
    // the failing line and not at its call site; a body from a header stays without a line in the unit's own text.
    for (uint32_t d = 0u; d < BUSTER_WF_FX_COUNT(drivers); d += 1u)
    {
        wf_dr_refuse(fx, "tl/pk1/main.c:15: error: expected an expression after 'return'", drivers[d], "",
                     "%s-c tl/pk1/main.c -o run/v.o", mode_flags[d]);
        wf_dr_refuse(fx, "tl/pk2/main.c:22: error: expected an expression after 'return'", drivers[d], "",
                     "%s-c tl/pk2/main.c -o run/v.o", mode_flags[d]);
        wf_dr_refuse(fx, "tl/pk3/main.c:13: error: expected an expression after 'return'", drivers[d], "",
                     "%s-c tl/pk3/main.c -o run/v.o", mode_flags[d]);
        wf_dr_refuse(fx, "tl/pk5/main.c:16: error: expected an expression after 'return'", drivers[d], "",
                     "%s-c tl/pk5/main.c -o run/v.o", mode_flags[d]);
        wf_dr_refuse(fx, "tl/pk6/main.c:15: error: expected an expression after 'return'", drivers[d], "",
                     "%s-c tl/pk6/main.c -o run/v.o", mode_flags[d]);
        wf_dr_refuse(fx, "tl/pk7/main.c:15: error: expected an expression after 'return'", drivers[d], "",
                     "%s-c tl/pk7/main.c -o run/v.o", mode_flags[d]);
        wf_dr_refuse(fx, "tl/semi0.c:1: error: expected an expression after 'return'", drivers[d], "",
                     "%s-c tl/semi0.c -o run/v.o", mode_flags[d]);
        wf_dr_refuse(fx, "tl/semi0b.c:2: error: use of undeclared identifier 'missing'", drivers[d], "",
                     "%s-c tl/semi0b.c -o run/v.o", mode_flags[d]);
    }
    wf_dr_need(fx, "packed unity deferred-inline control", fx->cc, "", "-c tl/pk4/main.c -o run/v.o");
    wf_dr_need(fx, "packed unity deferred-inline control", opt_driver, "", "-O2 --opt-strict -c tl/pk4/main.c -o run/v.o");
    wf_dr_need(fx, "packed unity deferred-inline control", fx->clang, "", "-std=c17 -c tl/pk4/main.c -o run/v.o");
}

// The search compiles the beginning of the unit with its open brackets closed. Both arms of a conditional can open the same block, one arm can open
// it alone, and a cut inside a parameter list has an error of its own: none of them may move a line, or hide the error behind the first one.
static void wf_dr_error_places(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "pl/arms.c", "int f(int a)\n{\n#ifdef SOME\n    if (a > 2) {\n#endif\n        a += 1;\n#ifdef SOME\n    }\n#endif\n    return a;\n}\n"
                       "int h(int a)\n{\n    return missing;\n}\n"
                       "int k(int a)\n{\n#ifndef SOME\n    if (a) {\n#else\n    {\n#endif\n        a = other;\n    }\n    return a;\n}\n" },
        { "pl/stray.c", "int f(int a)\n{\n#if defined SOME\n    if (a > 2) {\n#else\n    if (a > 1) {\n#endif\n        a += 1;\n    }\n    return a;\n}\n"
                        "int h(int a)\n{\n    a = 1;\n    return a;\n}\n}\nint k(int a)\n{\n    return a;\n}\n" },
        { "pl/list.c", "int f(void) { return missing; }\nvoid g(\n    int a,\n    int b,\n    int c,\n    int d);\nint k;\n" },
        { "pl/type.c", "typedef int T;\nstruct s\n{\n    const int m __attribute__((aligned(T)));\n};\nint f(int a)\n{\n    int r = T;\n    return r + a;\n}\n" },
    };
    // All that the compiler may say of each.
    static const char* const wants[] = {
        "pl/arms.c:14: error: use of undeclared identifier 'missing'\npl/arms.c:23: error: use of undeclared identifier 'other'\n",
        "pl/stray.c:17: error: unmatched closing '}'\n",
        "pl/list.c:1: error: use of undeclared identifier 'missing'\n",
        "pl/type.c:4: error: not a constant in an integer constant expression: 'T'\npl/type.c:8: error: expected an expression after '='\n",
    };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    for (uint32_t u = 0u; u < BUSTER_WF_FX_COUNT(wants); u += 1u)
    {
        char arguments[64];
        snprintf(arguments, sizeof(arguments), "-c %s -o run/v.o", files[u].path);
        const int rc = wf_dr_exec(fx, fx->cc, "", NULL, NULL, arguments);
        const size_t n = strlen(wants[u]);
        struct stat st;
        if (!wf_fx_exited_refusing(rc) || stat(fx->log, &st) != 0 || (size_t)st.st_size != n || !wf_file_has(fx->log, wants[u]))
        {
            wf_fx_fail(fx, "%s: other messages than\n%s(exit %d):", files[u].path, wants[u], rc);
            wf_fx_print_file(fx->log);
        }
    }
}

// ---------------------------------------------------------------------------
// 10. driver: batch manifests (#5307)
// ---------------------------------------------------------------------------

// Writes a binary manifest to PATH from lines of five tab-separated fields: source, object, depfile, target and request.
static void wf_dr_manifest(WfFx* fx, const char* path, const char* jobs)
{
    char arguments[256];
    wf_dr_write(fx, "jobs.tsv", jobs);
    snprintf(arguments, sizeof(arguments), "write %s", path);
    wf_fx_need(fx, wf_dr_exec(fx, wf_dr_at(fx, "manifest_tool"), "", wf_dr_at(fx, "jobs.tsv"), NULL, arguments), path);
}

// The report must hold the lines: request, status and diagnostic, separated by tabs.
static void wf_dr_need_report(WfFx* fx, const char* program, const char* report, const char* want)
{
    char arguments[256];
    snprintf(arguments, sizeof(arguments), "report %s", report);
    if (wf_fx_need(fx, wf_dr_exec(fx, wf_dr_at(fx, "manifest_tool"), "", NULL, wf_dr_at(fx, "report.txt"), arguments), report))
    {
        wf_dr_need_text(fx, program, "report.txt", want);
    }
}

// Whether a line of the file is TEXT.
static bool wf_dr_has_line(const WfFx* fx, const char* path, const char* text)
{
    bool found = false;
    FILE* const fp = fopen(wf_dr_at(fx, "%s", path), "r");
    if (fp != NULL)
    {
        char line[4096];
        while (!found && fgets(line, sizeof(line), fp) != NULL)
        {
            line[strcspn(line, "\n")] = '\0';
            found = strcmp(line, text) == 0;
        }
        fclose(fp);
    }
    return found;
}

// Length-delimited binary and GNU Make text forms, explicit destinations and depfile targets, by both drivers alike.
static void wf_dr_manifest_forms(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "mf/d1/a.c", "int a1(void) { return 11; }\n" },
        { "mf/d2/a.c", "int a2(void) { return 22; }\n" },
        { "mf/inc/h.h", "#ifndef H_H\n#define H_H\n#define HVAL 7\n#endif\n" },
        { "mf/h src.c", "#include \"h.h\"\nint hf(void) { return HVAL; }\n" },
        { "mf/sp ace$#dir/z c.c", "int zf(void) { return 29; }\n" },
        { "mf/main.c", "int a1(void); int a2(void); int hf(void); int zf(void);\nint main(void) { return a1() + a2() + hf() + zf() == 69 ? 0 : 1; }\n" },
        { "mf/bad.c", "#error boom\n" },
        // A text manifest is line-oriented and ignores blank lines; spaces and shell metacharacters are literal.
        { "mf/text.manifest", "\n#buster-wf-manifest-v1\njob t1\nsrc h src.c\nobj out/t1.o\ndep out/t1.d\ntarget out/t1.o\n\n"
                              "job t2\nsrc d1/a.c\nobj out/t2.o\ndep out/t2.d\ntarget out/t2.o\n" },
    };
    static const char* const outputs[8] = { "a1.o", "a1.d", "a2.o", "a2.d", "h $#.o", "h $#.d", "z $#.o", "z $#.d" };
    static const char text_report[] = "t1\tok\t\nt2\tok\t\n";
    const char* const drivers[2] = { fx->cc, fx->extra };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_mkdir(fx, "mf/out");
    wf_dr_mkdir(fx, "mf/kept");
    wf_dr_manifest(fx, "mf/batch.bin", "d1/a.c\tout/a1.o\tout/a1.d\tout/a1-alt.o\tr1\nd2/a.c\tout/a2.o\tout/a2.d\t\tr2\n"
                                       "h src.c\tout/h $#.o\tout/h $#.d\tout/h $#.o\tr3\nsp ace$#dir/z c.c\tout/z $#.o\tout/z $#.d\tout/z $#.o\tr4\n");
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        wf_dr_fresh(fx, "mf/out");
        wf_dr_need(fx, "a manifest", drivers[d], "mf", "-Iinc -MD @batch.bin --manifest-report report%u.bin", d);
        wf_dr_need_report(fx, drivers[d], d == 0u ? "mf/report0.bin" : "mf/report1.bin", "r1\tok\t\nr2\tok\t\nr3\tok\t\nr4\tok\t\n");
        if (!wf_dr_has_line(fx, "mf/out/a1.d", "out/a1-alt.o: d1/a.c") || !wf_dr_has_line(fx, "mf/out/a2.d", "out/a2.o: d2/a.c"))
        {
            wf_fx_fail(fx, "%s: a manifest's depfile lacks its target, given or default", wf_dr_name(drivers[d]));
        }
        wf_dr_need(fx, "linking a manifest's objects", fx->clang, "mf", "main.c out/a1.o out/a2.o 'out/h $#.o' 'out/z $#.o' -o prog");
        wf_dr_need(fx, "a manifest's objects", wf_dr_at(fx, "mf/prog"), "mf", "%s", "");
        for (uint32_t i = 0u; i < 8u; i += 1u)
        {
            char out[64], kept[64];
            snprintf(out, sizeof(out), "mf/out/%s", outputs[i]);
            snprintf(kept, sizeof(kept), "mf/kept/%s", outputs[i]);
            wf_dr_need_filled(fx, drivers[d], out);
            if (d == 0u)
            {
                wf_fx_need(fx, wf_copy_file(wf_dr_at(fx, "%s", out), wf_dr_at(fx, "%s", kept)) ? 0 : 1, "keeping an output");
            }
            else
            {
                wf_dr_same(fx, drivers[d], "a manifest's output from both drivers", kept, out);
            }
        }
    }
    wf_dr_same(fx, fx->extra, "the reports of both drivers", "mf/report0.bin", "mf/report1.bin");
    wf_dr_need(fx, "a text manifest", fx->cc, "mf", "-Iinc -MD @text.manifest --manifest-report text.report");
    wf_dr_need_report(fx, fx->cc, "mf/text.report", text_report);
    wf_dr_need_filled(fx, fx->cc, "mf/out/t1.o");
    wf_dr_need_filled(fx, fx->cc, "mf/out/t1.d");
    wf_dr_need_filled(fx, fx->cc, "mf/out/t2.o");
    wf_dr_fresh(fx, "mf/out");
    char from_stdin[] = "-Iinc -MD @- --manifest-report=-";
    wf_fx_need(fx, wf_dr_exec(fx, fx->cc, "mf", wf_dr_at(fx, "mf/text.manifest"), wf_dr_at(fx, "mf/stdin.report"), from_stdin), "a manifest from stdin, its report to stdout");
    wf_dr_need_report(fx, fx->cc, "mf/stdin.report", text_report);
    wf_dr_need(fx, "--manifest", fx->cc, "mf", "-Iinc -MD --manifest text.manifest --manifest-report=text2.report");
    wf_dr_need_report(fx, fx->cc, "mf/text2.report", text_report);
    // A manifest batch takes headers on demand and lists clang's files, including system headers under -MD and not under -MMD
    // (wf_dr_depfiles made clang's).
    for (uint32_t m = 0u; m < 2u; m += 1u)
    {
        char jobs[1024] = "";
        size_t n = 0u;
        wf_dr_mkdir(fx, m == 0u ? "man0" : "man1");
        for (uint32_t u = 1u; u <= 6u; u += 1u)
        {
            n += (size_t)snprintf(jobs + n, sizeof(jobs) - n, "u%u.c\tman%u/u%u.o\tman%u/u%u.d\t\tm%u\n", u, m, u, m, u, u);
        }
        wf_dr_manifest(fx, "man.bin", jobs);
        if (m == 0u)
        {
            wf_dr_need(fx, "a manifest with -MD", fx->cc, "", "-MD -Iinc -isystem sys @man.bin --demand-stats --manifest-report man.report");
            wf_dr_need_waited(fx, fx->cc, "a manifest");
        }
        else
        {
            wf_dr_need(fx, "a manifest with -MMD", fx->extra, "", "-MMD -Iinc -isystem sys @man.bin");
        }
        for (uint32_t u = 1u; u <= 6u; u += 1u)
        {
            char clang_d[32], depfile[32];
            snprintf(clang_d, sizeof(clang_d), "clang%s/b%u.d", m == 0u ? "-MD" : "-MMD", u);
            snprintf(depfile, sizeof(depfile), "man%u/u%u.d", m, u);
            wf_dr_same_files(fx, drivers[m], "a manifest", clang_d, ".", depfile);
        }
    }
}

// Duplicate destinations, including lexical, directory-symlink and inode aliases, are rejected before compiling, as is a report
// path that aliases an output, a depfile, an input or the manifest itself; and malformed manifests, bounded fields and
// incompatible options are.
static void wf_dr_manifest_refusals(WfFx* fx)
{
    static const char duplicate[] = "duplicate output destination";
    static const struct
    {
        const char* jobs;
        const char* option;
    } duplicates[] = {
        { "d1/a.c\tout/dup.o\tout/dup.d\t\td1\nd2/a.c\tout/../out/dup.o\tout/dup2.d\t\td2\n", "" },
        { "d1/a.c\tout/sym.o\tout/sym1.d\t\ts1\nd2/a.c\tlinkout/sym.o\tout/sym2.d\t\ts2\n", "" },
        { "d1/a.c\tout/col.o\tout/col.d\t\tc1\nd2/a.c\tout/col.d\tout/col2.d\t\tc2\n", "" },
        { "d1/a.c\tout/d1.o\tout/shared.d\t\tx1\nd2/a.c\tout/d2.o\tout/shared.d\t\tx2\n", "" },
        // The report's path is the depfile's.
        { "d1/a.c\tout/rc1.o\tout/rc1.d\t\trc1\n", " --manifest-report out/rc1.d" },
    };
    wf_dr_fresh(fx, "mf/out");
    wf_fx_need(fx, symlink("out", wf_dr_at(fx, "mf/linkout")) == 0 ? 0 : 1, "a symbolic link");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(duplicates); i += 1u)
    {
        char name[16];
        snprintf(name, sizeof(name), "dup%u.bin", i + 1u);
        wf_dr_manifest(fx, name, duplicates[i].jobs);
        wf_dr_refuse(fx, duplicate, fx->cc, "mf", "-Iinc -MD @../%s%s", name, duplicates[i].option);
        // Nothing was compiled: the directory is still empty.
        if (rmdir(wf_dr_at(fx, "mf/out")) != 0)
        {
            wf_fx_fail(fx, "a manifest with a duplicate destination wrote an output: %s", duplicates[i].jobs);
        }
        wf_dr_fresh(fx, "mf/out");
    }
    static const char old[] = "int old(void) { return 1; }\n";
    wf_dr_write(fx, "mf/out/exist1.o", old);
    wf_fx_need(fx, symlink("exist1.o", wf_dr_at(fx, "mf/out/exist2.o")) == 0 ? 0 : 1, "a symbolic link");
    wf_dr_manifest(fx, "dup.bin", "d1/a.c\tout/exist1.o\t\t\te1\nd2/a.c\tout/exist2.o\t\t\te2\n");
    wf_dr_refuse(fx, duplicate, fx->cc, "mf", "-Iinc @../dup.bin");
    wf_dr_need_text(fx, fx->cc, "mf/out/exist1.o", old);
    wf_dr_fresh(fx, "mf/out");
    // The report's path is the object's, which holds an older file.
    wf_dr_write(fx, "mf/out/rcol.o", "sentinel\n");
    wf_dr_manifest(fx, "dup.bin", "d1/a.c\tout/rcol.o\tout/rcol.d\t\trc1\n");
    wf_dr_refuse(fx, duplicate, fx->cc, "mf", "-Iinc -MD @../dup.bin --manifest-report out/rcol.o");
    wf_dr_refuse(fx, duplicate, fx->cc, "mf", "-Iinc -MD @../dup.bin --manifest-report out/rcol.d");
    wf_dr_need_text(fx, fx->cc, "mf/out/rcol.o", "sentinel\n");
    wf_dr_need_absent(fx, "a report path that collides", "mf/out/rcol.d");
    // The report's path is the source's, and then the manifest's.
    wf_dr_manifest(fx, "mf/repcol.manifest", "d1/a.c\tout/rc2.o\tout/rc2.d\t\tsrc1\n");
    wf_fx_need(fx, wf_copy_file(wf_dr_at(fx, "mf/repcol.manifest"), wf_dr_at(fx, "repcol.kept")) ? 0 : 1, "keeping the manifest");
    wf_dr_refuse(fx, "collides with an input path", fx->cc, "mf", "-Iinc -MD @repcol.manifest --manifest-report ./d1/a.c");
    wf_dr_refuse(fx, "collides with an input path", fx->cc, "mf", "-Iinc -MD @repcol.manifest --manifest-report ./repcol.manifest");
    wf_dr_need_text(fx, fx->cc, "mf/d1/a.c", "int a1(void) { return 11; }\n");
    wf_dr_same(fx, fx->cc, "a report over the manifest", "repcol.kept", "mf/repcol.manifest");
    wf_dr_need_absent(fx, "a report path that collides", "mf/out/rc2.o");
    wf_dr_need_absent(fx, "a report path that collides", "mf/out/rc2.d");

    // A source that nobody can look up may be any existing destination. Root can look up all.
    if (geteuid() != 0u)
    {
        wf_dr_fresh(fx, "mf/closed");
        wf_dr_write(fx, "mf/closed/a.c", old);
        wf_dr_write(fx, "mf/out/first.o", "sentinel\n");
        wf_dr_manifest(fx, "dup.bin", "d1/a.c\tout/first.o\t\t\tf1\nclosed/a.c\tout/second.o\t\t\tf2\n");
        wf_fx_need(fx, chmod(wf_dr_at(fx, "mf/closed"), 0), "a directory that may not be searched");
        wf_dr_refuse(fx, "cannot tell which file an input path leads to", fx->cc, "mf", "-Iinc @../dup.bin");
        wf_fx_need(fx, chmod(wf_dr_at(fx, "mf/closed"), 0700), "the directory can be searched again");
        wf_dr_need_text(fx, fx->cc, "mf/out/first.o", "sentinel\n");
    }

    static const WfDrFile malformed[] = {
        { "bad/empty.bin", "" },
        { "bad/short.bin", "WFMAN001" },
        { "bad/bad.txt", "not a manifest\n" },
        { "bad/truncated.txt", "#buster-wf-manifest-v1\njob t\nsrc t.c\nobj o.o\n" },
    };
    wf_dr_write_files(fx, malformed, BUSTER_WF_FX_COUNT(malformed));
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(malformed); i += 1u)
    {
        wf_dr_refuse(fx, "", fx->cc, "", "@%s", malformed[i].path);
    }
    wf_dr_write_filled(fx, "bad/long.txt", "#buster-wf-manifest-v1\njob l\nsrc t.c\nobj ", 'a', 4100u, ".o\ndep o.d\ntarget o.o\n");
    wf_dr_refuse(fx, "", fx->cc, "", "@bad/long.txt");
    wf_dr_write(fx, "bad/ok.txt", "#buster-wf-manifest-v1\njob l\nsrc t.c\nobj o.o\ndep o.d\ntarget o.o\n");
    wf_dr_refuse(fx, "", fx->cc, "", "@bad/ok.txt t.c");
    wf_dr_refuse(fx, "", fx->cc, "", "-o o.o @bad/ok.txt");
    wf_dr_refuse(fx, "", fx->cc, "", "-MF x.d @bad/ok.txt");
    wf_dr_refuse(fx, "", fx->cc, "", "@bad/ok.txt @bad/ok.txt");
    wf_dr_refuse(fx, "", fx->cc, "", "-c t.c --manifest-report r.bin");
}

// Failure outcomes: the unit before is OK, the failed unit loses its stale outputs, later units stay unstarted, and the report
// and stderr frame it. A depfile that can't be written removes the object and reports a failure, never success.
static void wf_dr_manifest_failures(WfFx* fx)
{
    wf_dr_fresh(fx, "mf/out");
    wf_dr_write(fx, "mf/out/f2.o", "stale\n");
    wf_dr_write(fx, "mf/out/f2.d", "stale\n");
    wf_dr_manifest(fx, "mf/fail.bin", "d1/a.c\tout/f1.o\tout/f1.d\t\tf1\nbad.c\tout/f2.o\tout/f2.d\t\tf2\nd2/a.c\tout/f3.o\tout/f3.d\t\tf3\n");
    wf_dr_refuse(fx, "", fx->cc, "mf", "-Iinc -MD @fail.bin --manifest-report fail.report");
    if (!wf_fx_log_line(fx, "bad.c:1: error: [request f2]", "#error"))
    {
        wf_fx_fail(fx, "a manifest's failure isn't framed by its request on stderr:");
        wf_fx_print_file(fx->log);
    }
    wf_dr_need_filled(fx, fx->cc, "mf/out/f1.o");
    wf_dr_need_filled(fx, fx->cc, "mf/out/f1.d");
    wf_dr_need_absent(fx, "a manifest's failed unit", "mf/out/f2.o");
    wf_dr_need_absent(fx, "a manifest's failed unit", "mf/out/f2.d");
    wf_dr_need_absent(fx, "a manifest's unstarted unit", "mf/out/f3.o");
    wf_dr_need_absent(fx, "a manifest's unstarted unit", "mf/out/f3.d");

    // Both names use the engine's scratch buffer. Only the original goes into the binary report.
    wf_dr_write(fx, "mf/two.c", "int f(void) { return first; }\nint g(void) { return second; }\n");
    wf_dr_manifest(fx, "mf/two.bin", "d1/a.c\tout/f1.o\t\t\tf1\ntwo.c\tout/f2.o\tout/f2.d\t\tf2\nd2/a.c\tout/f3.o\t\t\tf3\n");
    wf_dr_refuse(fx, "first", fx->cc, "mf", "-Iinc @two.bin --manifest-report two.report");
    wf_dr_need_text(fx, fx->cc, "log.txt", "two.c:1: error: [request f2] use of undeclared identifier 'first'\n"
                                            "two.c:2: error: [request f2] use of undeclared identifier 'second'\n");
    const char* const first_report = "f1\tok\t\nf2\tfailed\tuse of undeclared identifier 'first'\nf3\tunstarted\t\n";
    wf_dr_need_report(fx, fx->cc, "mf/two.report", first_report);
    wf_dr_need_absent(fx, "manifest recovery", "mf/out/f2.o");
    wf_dr_need_absent(fx, "manifest recovery", "mf/out/f2.d");
    wf_dr_need_absent(fx, "manifest recovery", "mf/out/f3.o");
    wf_dr_need_absent(fx, "manifest recovery", "mf/out/f3.d");

    // A failed manifest stops at f2. A new invocation may run the previously
    // unstarted request, with its own status and outputs and no message from f2.
    wf_dr_manifest(fx, "mf/next.bin", "d2/a.c\tout/f3.o\tout/f3.d\t\tf3\n");
    wf_dr_need(fx, "next manifest", fx->cc, "mf", "-Iinc @next.bin --manifest-report next.report");
    wf_dr_need_text(fx, fx->cc, "log.txt", "");
    wf_dr_need_report(fx, fx->cc, "mf/next.report", "f3\tok\t\n");
    wf_dr_need_filled(fx, fx->cc, "mf/out/f3.o");
    wf_dr_need_filled(fx, fx->cc, "mf/out/f3.d");
    wf_dr_need_report(fx, fx->cc, "mf/two.report", first_report);

    wf_dr_manifest(fx, "mf/depfail.bin", "d1/a.c\tout/df.o\tmissingdir/df.d\t\tdf\n");
    wf_dr_refuse(fx, "", fx->cc, "mf", "-Iinc -MD @depfail.bin --manifest-report depfail.report");
    wf_dr_need_absent(fx, "a depfile that can't be written", "mf/out/df.o");
    static const struct
    {
        const char* report;
        // Each line's start; the word that the failed one's diagnostic must hold.
        const char* lines[3];
        const char* word;
    } reports[2] = {
        { "report mf/fail.report", { "f1\tok\t", "f2\tfailed\t", "f3\tunstarted\t" }, "#error" },
        { "report mf/depfail.report", { "df\tfailed\t", NULL, NULL }, "depfile" },
    };
    for (uint32_t r = 0u; r < 2u; r += 1u)
    {
        char arguments[64], line[4096];
        const char* const out = wf_dr_at(fx, "report.txt");
        snprintf(arguments, sizeof(arguments), "%s", reports[r].report);
        wf_fx_need(fx, wf_dr_exec(fx, wf_dr_at(fx, "manifest_tool"), "", NULL, out, arguments), reports[r].report);
        FILE* const fp = fopen(out, "r");
        bool ok = fp != NULL;
        uint32_t n = 0u;
        while (ok && fgets(line, sizeof(line), fp) != NULL)
        {
            const char* const want = n < 3u ? reports[r].lines[n] : NULL;
            line[strcspn(line, "\n")] = '\0';
            ok = want != NULL && strncmp(line, want, strlen(want)) == 0;
            if (ok && strstr(want, "failed") != NULL)
            {
                ok = strstr(line + strlen(want), reports[r].word) != NULL;
            }
            else if (ok)
            {
                ok = strcmp(line, want) == 0;
            }
            n += 1u;
        }
        if (fp != NULL)
        {
            fclose(fp);
        }
        if (!ok || (n < 3u && reports[r].lines[n] != NULL))
        {
            wf_fx_fail(fx, "a manifest's failure report is wrong (%s):", reports[r].report);
            wf_fx_print_file(wf_dr_at(fx, "report.txt"));
        }
    }
}

// ---------------------------------------------------------------------------
// 11. driver: GNU Make
// ---------------------------------------------------------------------------

// GNU Make $(file >>manifest) replay: a clean build, a header edit that rebuilds only its dependents, and a no-op that writes no
// report. $(file) needs GNU Make 4.
static void wf_dr_make(WfFx* fx)
{
    static const char makefile[] = "MANIFEST := batch.manifest\n"
                                   "SRCS := src/a.c src/b.c src/c.c\n"
                                   "OBJS := out/a.o out/b.o out/c.o\n"
                                   "JOBS := job/a.stamp job/b.stamp job/c.stamp\n"
                                   "$(file >$(MANIFEST),#buster-wf-manifest-v1)\n"
                                   "all: .batch\n"
                                   "job/%.stamp: src/%.c\n"
                                   "\t@mkdir -p job\n"
                                   "\t$(file >>$(MANIFEST),job job/$*.stamp)\n"
                                   "\t$(file >>$(MANIFEST),src $<)\n"
                                   "\t$(file >>$(MANIFEST),obj out/$*.o)\n"
                                   "\t$(file >>$(MANIFEST),dep out/$*.o.d)\n"
                                   "\t$(file >>$(MANIFEST),target job/$*.stamp)\n"
                                   "\t@touch $@\n"
                                   ".batch: $(JOBS)\n"
                                   "\t@$(CC) -Isrc -MD @$(MANIFEST) --manifest-report report.bin || { rm -f $(JOBS); exit 1; }\n"
                                   "\t@touch $@\n"
                                   "-include $(addsuffix .d,$(OBJS))\n";
    static const WfDrFile files[] = {
        { "mk/src/a.c", "#include \"h.h\"\nint m1(void) { return HV; }\n" },
        { "mk/src/b.c", "#include \"h.h\"\nint m2(void) { return HV + 1; }\n" },
        { "mk/src/c.c", "int m3(void) { return 3; }\n" },
        { "mk/src/h.h", "#ifndef H_H\n#define H_H\n#define HV 5\n#endif\n" },
    };
    int major = 0;
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_mkdir(fx, "mk/out");
    if (wf_dr_run(fx, "make", "", "--version") == 0)
    {
        FILE* const fp = fopen(fx->log, "r");
        if (fp == NULL || fscanf(fp, "GNU Make %d", &major) != 1)
        {
            major = 0;
        }
        if (fp != NULL)
        {
            fclose(fp);
        }
    }
    if (major < 4)
    {
        printf("GNU Make 4 is not installed: the manifest Makefile replay is skipped\n");
    }
    else
    {
        char text[PATH_MAX + sizeof(makefile) + 16u];
        struct stat before = { 0 };
        struct stat after = { 0 };
        snprintf(text, sizeof(text), "CC := %s\n%s", fx->cc, makefile);
        wf_dr_write(fx, "mk/Makefile", text);
        wf_dr_need(fx, "a clean build", "make", "mk", "-s all");
        wf_dr_need_filled(fx, "make", "mk/out/a.o");
        wf_dr_need_filled(fx, "make", "mk/out/b.o");
        wf_dr_need_filled(fx, "make", "mk/out/c.o");
        wf_dr_need_report(fx, "make", "mk/report.bin", "job/a.stamp\tok\t\njob/b.stamp\tok\t\njob/c.stamp\tok\t\n");
        const bool timed = stat(wf_dr_at(fx, "mk/out/c.o"), &before) == 0;
        wf_dr_touch_later(fx, "mk/src/h.h");
        wf_dr_need(fx, "a build after an edit", "make", "mk", "-s all");
        wf_dr_need_report(fx, "make", "mk/report.bin", "job/a.stamp\tok\t\njob/b.stamp\tok\t\n");
        if (!timed || stat(wf_dr_at(fx, "mk/out/c.o"), &after) != 0 || before.st_mtim.tv_sec != after.st_mtim.tv_sec || before.st_mtim.tv_nsec != after.st_mtim.tv_nsec)
        {
            wf_fx_fail(fx, "make: an edit of h.h rebuilt c.o, which doesn't include it");
        }
        (void)unlink(wf_dr_at(fx, "mk/report.bin"));
        wf_dr_need(fx, "a build of nothing", "make", "mk", "-s all");
        wf_dr_need_absent(fx, "make with nothing to do", "mk/report.bin");
    }
}

// ---------------------------------------------------------------------------
// 12. driver: inputs that arrive in pieces, and trigraphs
// ---------------------------------------------------------------------------

// Writes TEXT to the pipe at PATH, CUT bytes first and the rest once a reader has taken those, so that no read() gets both.
static pid_t wf_dr_feed(const char* path, const char* text, size_t length, size_t cut)
{
    const pid_t writer = fork();
    if (writer == 0)
    {
        signal(SIGPIPE, SIG_IGN);
        const int fd = open(path, O_WRONLY);
        bool ok = fd >= 0;
        size_t at = 0u;
        while (ok && at < length)
        {
            const size_t end = at < cut ? cut : length;
            const ssize_t n = write(fd, text + at, end - at);
            ok = n > 0;
            at += ok ? (size_t)n : 0u;
            int waiting = at == cut ? 1 : 0;
            while (ok && waiting != 0)
            {
                struct pollfd reader = { .fd = fd, .events = POLLOUT };
                ok = ioctl(fd, FIONREAD, &waiting) == 0 && poll(&reader, 1u, 0) >= 0 && (reader.revents & POLLERR) == 0;
                usleep(50u);
            }
        }
        _exit(ok ? 0 : 1);
    }
    return writer;
}

// Runs DRIVER in the directory io/pipe with the arguments while the pipe FIFO gets TEXT in two pieces. The writer must get rid of
// all of it, unless REFUSED.
static int wf_dr_run_fed(WfFx* fx, const char* driver, const char* fifo, const char* text, size_t length, size_t cut, bool refused, const char* arguments)
{
    const char* const path = wf_dr_at(fx, "io/pipe/%s", fifo);
    (void)unlink(path);
    wf_fx_need(fx, mkfifo(path, 0600), "a pipe");
    const pid_t writer = wf_dr_feed(path, text, length, cut);
    char split[512];
    snprintf(split, sizeof(split), "%s", arguments);
    const int rc = wf_dr_exec(fx, driver, "io/pipe", NULL, NULL, split);
    int status = 0;
    while (writer > 0 && waitpid(writer, &status, WNOHANG) == 0)
    {
        // The driver has ended. A writer that still waits for a reader gets one that goes at once.
        close(open(path, O_RDONLY | O_NONBLOCK));
        usleep(1000u);
    }
    if (writer < 0 || (!refused && status != 0))
    {
        wf_fx_fail(fx, "%s %s: the writer of %s couldn't write all of it", wf_dr_name(driver), arguments, fifo);
    }
    return rc;
}

// A pipe's text is all that comes until it is closed, not what the first read gives (#6517): as the only input, one of a few or
// of a batch that is read ahead, and as a header. The object is the same text's from an ordinary file.
static void wf_dr_pieces(WfFx* fx)
{
    static const uint32_t lengths[] = { 60u, 8191u, 8192u, 8193u, 65536u, 65537u, 300000u, 3000000u };
    static const char first[] = "int first(void) { return 3; }\n";
    static const char last[] = "\nint get(void) { return 73; }\n";
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    char* const text = (char*)malloc(3000001u);
    wf_fx_need(fx, text != NULL ? 0 : 1, "memory");
    for (uint32_t i = 0u; i < 3u * BUSTER_WF_FX_COUNT(lengths) && text != NULL; i += 1u)
    {
        const char* const driver = drivers[i % 3u];
        const uint32_t length = lengths[i / 3u];
        memset(text, ' ', length);
        text[length] = '\0';
        memcpy(text, first, sizeof(first) - 1u);
        memcpy(text + length - (sizeof(last) - 1u), last, sizeof(last) - 1u);
        wf_dr_fresh(fx, "io/plain");
        wf_dr_fresh(fx, "io/pipe");
        wf_dr_write(fx, "io/plain/piece.c", text);
        wf_dr_write(fx, "io/pipe/before.c", "int before(void) { return 1; }\n");
        wf_dr_need(fx, "a file", driver, "io/plain", "-c piece.c");
        const char* const value = wf_dr_linked(fx, "io/plain/piece.o");
        if (strcmp(value, "73") != 0)
        {
            wf_fx_fail(fx, "%s: a file of %u bytes gives %s, not 73", wf_dr_name(driver), length, value);
        }
        static const char* const forms[] = { "-c piece.c", "-c before.c piece.c" };
        // A file system may answer in pieces, too. buster-wf has the hook for that.
        wf_dr_need(fx, "a file that comes in pieces", fx->extra, "io/plain", "--short-read 1000 -c piece.c -o short.o");
        wf_dr_same(fx, fx->extra, "a file that comes in pieces", "io/plain/piece.o", "io/plain/short.o");
        for (uint32_t f = 0u; f < 2u; f += 1u)
        {
            (void)unlink(wf_dr_at(fx, "io/pipe/piece.o"));
            wf_fx_need(fx, wf_dr_run_fed(fx, driver, "piece.c", text, length, sizeof(first) - 1u, false, forms[f]), forms[f]);
            wf_dr_same(fx, driver, forms[f], "io/plain/piece.o", "io/pipe/piece.o");
        }
        // What comes later can make the unit wrong. Its older outputs go then.
        text[length - 1u] = '}';
        wf_dr_write(fx, "io/pipe/piece.o", "older\n");
        wf_dr_write(fx, "io/pipe/piece.d", "older\n");
        const int rc = wf_dr_run_fed(fx, driver, "piece.c", text, length, sizeof(first) - 1u, true, "-c piece.c -MD");
        if (!wf_fx_exited_refusing(rc))
        {
            wf_fx_fail(fx, "%s: an invalid second piece at %u bytes: exit %d", wf_dr_name(driver), length, rc);
        }
        wf_dr_need_absent(fx, "a pipe with an invalid second piece", "io/pipe/piece.o");
        wf_dr_need_absent(fx, "a pipe with an invalid second piece", "io/pipe/piece.d");
        // As a header it is read once for the unit, however often it is included.
        text[length - 1u] = '\n';
        text[0] = ' ';
        wf_dr_write(fx, "io/pipe/quoted.c", "#include \"piece.h\"\nint more(void) { return get(); }\n");
        wf_dr_write(fx, "io/pipe/forced.c", "int more(void) { return get(); }\n");
        static const char* const headers[] = { "-c quoted.c -o header.o", "-include piece.h -c forced.c -o header.o" };
        memcpy(text, "int first;       ", 17u);
        memset(text + 17, ' ', sizeof(first) - 18u);
        for (uint32_t f = 0u; f < 2u; f += 1u)
        {
            (void)unlink(wf_dr_at(fx, "io/pipe/header.o"));
            wf_fx_need(fx, wf_dr_run_fed(fx, driver, "piece.h", text, length, sizeof(first) - 1u, false, headers[f]), headers[f]);
            const char* const got = wf_dr_linked(fx, "io/pipe/header.o");
            if (strcmp(got, "73") != 0)
            {
                wf_fx_fail(fx, "%s %s: a header of %u bytes from a pipe gives %s, not 73", wf_dr_name(driver), headers[f], length, got);
            }
        }
    }
    // A batch that is read ahead leaves the pipe to its turn. The files behind it follow then.
    for (uint32_t d = 0u; d < 3u && text != NULL; d += 1u)
    {
        wf_dr_fresh(fx, "io/pipe");
        for (uint32_t f = 0u; f < 300u; f += 1u)
        {
            char path[64];
            snprintf(path, sizeof(path), "io/pipe/f%03u.c", f);
            wf_dr_writef(fx, path, "#include <stddef.h>\nint f%u(void) { return %u; }\n", f, f);
        }
        static const char body[] = "#include <stddef.h>\nint first(void) { return 3; }\n\nint get(void) { return 73; }\n";
        char command[BUSTER_WF_FX_PATH + 64u];
        snprintf(command, sizeof(command), "-c '%s -c f*.c'", drivers[d]);
        wf_fx_need(fx, wf_dr_run_fed(fx, "/bin/sh", "f150.c", body, sizeof(body) - 1u, 50u, false, command), "a batch with a pipe");
        const char* const got = wf_dr_linked(fx, "io/pipe/f150.o");
        if (strcmp(got, "73") != 0 || !wf_dr_filled(fx, "io/pipe/f299.o"))
        {
            wf_fx_fail(fx, "%s: a pipe in a batch of 300 gives %s, not 73", wf_dr_name(drivers[d]), got);
        }
    }
    free(text);
}

// Runs PROGRAM in DIR under a limit of 512 descriptors, of which only the numbers FIRST, FIRST + STEP and so on are free, FREE of
// them. The log takes its output.
static int wf_dr_run_crowded(WfFx* fx, const char* program, const char* dir, uint32_t first, uint32_t step, uint32_t free_count, char* const* argv)
{
    const pid_t child = fork();
    if (child == 0)
    {
        const int log = open(fx->log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        const struct rlimit limit = { .rlim_cur = 512u, .rlim_max = 512u };
        bool ok = log >= 0 && dup2(log, 1) == 1 && dup2(log, 2) == 2 && chdir(wf_dr_at(fx, "%s", dir)) == 0 && setrlimit(RLIMIT_NOFILE, &limit) == 0;
        for (uint32_t fd = 3u; fd < 512u && ok; fd += 1u)
        {
            const bool stays_free = fd >= first && (fd - first) % step == 0u && (fd - first) / step < free_count;
            ok = stays_free ? close((int)fd) == 0 || errno == EBADF : dup2(1, (int)fd) == (int)fd;
        }
        if (ok)
        {
            execv(program, argv);
        }
        _exit(126);
    }
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// A run over several files closes each source: as many free descriptors as one unit needs are enough for all, wherever they lie, and
// 700 files compile under a limit of 512.
static void wf_dr_descriptors(WfFx* fx)
{
    enum
    {
        FILES = 700
    };
    static char names[FILES][16];
    static char* argv[FILES + 12];
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    wf_dr_fresh(fx, "many");
    wf_dr_write(fx, "many/h.h", "#include <stddef.h>\n#define H 7\n");
    for (uint32_t f = 0u; f < FILES; f += 1u)
    {
        char path[32];
        snprintf(names[f], sizeof(names[f]), "f%03u.c", f);
        snprintf(path, sizeof(path), "many/%s", names[f]);
        wf_dr_writef(fx, path, "#include \"h.h\"\nint f%u(void) { return H + %u; }\n", f, f);
    }
    // Where the free descriptors begin, how far apart they are, how many there are, and the files.
    static const uint32_t cases[][4] = { { 3u, 1u, 509u, FILES }, { 3u, 1u, 24u, 200u }, { 5u, 21u, 24u, 200u }, { 300u, 1u, 24u, 200u }, { 3u, 1u, 70u, 200u }, { 200u, 1u, 100u, 200u } };
    for (uint32_t i = 0u; i < 3u * BUSTER_WF_FX_COUNT(cases); i += 1u)
    {
        const uint32_t* const c = cases[i / 3u];
        const char* const driver = drivers[i % 3u];
        uint32_t n = 0u;
        argv[n++] = (char*)driver;
        argv[n++] = "-MD";
        argv[n++] = "-c";
        const uint32_t options = n;
        // One unit alone shows that the free ones are enough for it.
        argv[n++] = names[0];
        argv[n] = NULL;
        (void)wf_dr_take_objects(fx, "many");
        const int alone = wf_dr_run_crowded(fx, driver, "many", c[0], c[1], c[2], argv);
        for (uint32_t f = 0u; f < c[3]; f += 1u)
        {
            argv[options + f] = names[f];
        }
        argv[options + c[3]] = NULL;
        // Only what this run writes counts.
        const uint32_t first = wf_dr_take_objects(fx, "many");
        wf_dr_remove(fx, "many/f000.d");
        const int all = alone == 0 ? wf_dr_run_crowded(fx, driver, "many", c[0], c[1], c[2], argv) : -1;
        const uint32_t objects = wf_dr_take_objects(fx, "many");
        uint32_t depfiles = 0u;
        for (uint32_t f = 0u; f < c[3]; f += 1u)
        {
            char path[32];
            snprintf(path, sizeof(path), "many/f%03u.d", f);
            depfiles += wf_dr_filled(fx, path) ? 1u : 0u;
            wf_dr_remove(fx, path);
        }
        if (alone != 0 || first != 1u || all != 0 || objects != c[3] || depfiles != c[3])
        {
            wf_fx_fail(fx, "%s with %u free descriptors from %u in steps of %u: exit %d alone, %d and %u objects and %u depfiles for %u files:", wf_dr_name(driver),
                       c[2], c[0], c[1], alone, all, objects, depfiles, c[3]);
            wf_fx_print_file(fx->log);
        }
    }
}

// A short read ends no source, whatever it is (#6517). buster-wf's --short-read cuts every one, as a file system that answers in
// pieces does: of a file, a link, and a file that is mounted over a name on its own.
static void wf_dr_short_reads(WfFx* fx)
{
    static const char start[] = "int first(void) { return 3; }\n";
    static const char* const argv[] = { "sh", "-c", "exec \"$0\" --short-read 1000 -c \"$1\"/a.c \"$1\"/b.c", NULL, NULL, NULL };
    const char* const directory = "/var/tmp";
    char made[64], source[96], target[96];
    snprintf(made, sizeof(made), "%s/wf_short_XXXXXX", directory);
    const bool ready = mkdtemp(made) != NULL;
    wf_dr_fresh(fx, "short");
    wf_dr_write_filled(fx, "short/whole.c", start, ' ', 2000u, "\nint get(void) { return 73; }\n");
    snprintf(source, sizeof(source), "%s/b.c", made);
    snprintf(target, sizeof(target), "%s/a.c", made);
    if (!ready)
    {
        wf_fx_fail(fx, "no directory in %s", directory);
    }
    else
    {
        wf_fx_need(fx, wf_write_text(target, "int a(void) { return 1; }\n") ? 0 : 1, target);
        for (uint32_t kind = 0u; kind < 3u; kind += 1u)
        {
            static const char* const names[3] = { "a file of the directory", "a link", "a mounted file" };
            (void)unlink(source);
            (void)unlink(wf_dr_at(fx, "short/b.o"));
            const char* const whole = wf_dr_at(fx, "short/whole.c");
            bool set = kind == 1u ? symlink(whole, source) == 0 : kind == 0u ? wf_copy_file(whole, source) : wf_write_text(source, "int empty;\n");
            wf_fx_need(fx, set ? 0 : 1, names[kind]);
            const pid_t child = fork();
            if (child == 0)
            {
                char* run[6];
                memcpy(run, argv, sizeof(run));
                run[3] = fx->extra;
                run[4] = made;
                const int log = open(fx->log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                bool ok = log >= 0 && dup2(log, 1) == 1 && dup2(log, 2) == 2 && chdir(wf_dr_at(fx, "short")) == 0;
                if (ok && kind == 2u)
                {
                    ok = (unshare(CLONE_NEWNS) == 0 || unshare(CLONE_NEWUSER | CLONE_NEWNS) == 0) && mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) == 0 &&
                         mount(whole, source, NULL, MS_BIND, NULL) == 0;
                }
                if (ok)
                {
                    execv("/bin/sh", run);
                }
                _exit(125);
            }
            int status = 0;
            const int rc = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            const char* const value = rc == 0 ? wf_dr_linked(fx, "short/b.o") : "-";
            const bool right = rc == 0 && strcmp(value, "73") == 0;
            if (kind == 2u && rc == 125)
            {
                printf("note: this host allows no mount, so a mounted source isn't tried\n");
            }
            else if (!right)
            {
                wf_fx_fail(fx, "buster-wf --short-read 1000, %s of 2,059 bytes: exit %d, value %s", names[kind], rc, value);
                wf_fx_print_file(fx->log);
            }
        }
        (void)unlink(source);
        (void)unlink(target);
        (void)rmdir(made);
    }
}

// The nine trigraphs (#6535, #6740), replaced under strict ISO -std= options prior to C23 (-ansi, C90, C95, C99, C11, C17)
// and disabled in GNU modes and C23: clang's values, as main files, as headers from every place that keeps a header's text,
// and in command-line -D definitions.
static void wf_dr_trigraphs(WfFx* fx)
{
    // Written with \?, or clang takes them for trigraphs of this file. Each unit adds up what a mode makes of it, so a unit that compiles under both gives two values.
    static const WfDrFile files[] = {
        { "tri/string.c", "static const char s[] = \"\?\?=\?\?/?/\?\?'\?\?(\?\?)\?\?!\?\?<\?\?>\?\?-\";\n"
                          "int get(void) { int v = (int)sizeof(s); unsigned i; for (i = 0; i < sizeof(s); i++) v = v * 31 % 65521 + s[i]; return v; }\n" },
        { "tri/stay.c", "static const char s[] = \"\?\?\?=\?\?\?\?=\?\?\" \"=\?\?a\?\?;\?\?\?\?\?-\?\?\";\n"
                        "int get(void) { int v = (int)sizeof(s); unsigned i; for (i = 0; i < sizeof(s); i++) v = v * 31 % 65521 + s[i]; return v; }\n" },
        { "tri/char.c", "int get(void) { return '\?\?=' + '\?\?-' * 3 + '\?\?'' * 5 + '\?\?!' * 7 + '\?\?(' % 11 + '\?\?)' % 13; }\n" },
        { "tri/quote.c", "static const char s[] = \"a\?\?/\"b\?\?/n\?\?/x41\?\?/101\";\nint get(void) { return (int)sizeof(s) * 256 + s[1] + s[3] + s[4] + s[5]; }\n" },
        { "tri/escape.c", "#define S(...) #__VA_ARGS__\n"
                          "#define X(x) S(x)\n"
                          "#define M a\?\?/n \"b\?\?/t\"\n"
                          "static const char s[] = \"\?\?/x41\?\?/u00e9\" S(\"\?\?/n\") S(\"\?\?/x\") S(\"\?\?/u12\") S(\?\?/n) S(a \?\?/ b \"\?\?/\"\") X(M) S('\?\?/'') S('\?\?/x');\n"
                          "int get(void) { const char (*p)[4] = &\"a\?\?/x41z\"; int v = (int)sizeof(s) + (int)sizeof(*p) + (*p)[1];\n"
                          "    for (unsigned i = 0; i < sizeof(s); i++) v = v * 31 % 65521 + (s[i] & 255); return v; }\n" },
        { "tri/digits.c", "const char *get(void) { return \"a\?\?/x\"; }\n" },
        { "tri/name.c", "const char *get(void) { return \"a\?\?/u12\"; }\n" },
        { "tri/hash.c", "\?\?=define JOIN(a, b) a \?\?=\?\?= b\n\?\?=define TEXT(a) \?\?=a\n%:define ONE 1\n\?\?=if ONE\n"
                        "int JOIN(ge, t)(void) \?\?< int a\?\?(3\?\?) = \?\?< 4, 5, 6 \?\?>; return a\?\?(1\?\?) \?\?' 1 \?\?! 64 \?\?!\?\?! 0 ? (int)sizeof(TEXT(xy)) + \?\?-a\?\?(0\?\?) : 0; \?\?>\n\?\?=endif\n" },
        { "tri/hash_c90.c", "\?\?=define JOIN(a, b) a \?\?=\?\?= b\n\?\?=define TEXT(a) \?\?=a\n\?\?=if 1\n"
                            "int JOIN(ge, t)(void) \?\?< int a\?\?(3\?\?) = \?\?< 4, 5, 6 \?\?>; return a\?\?(1\?\?) \?\?' 1 \?\?! 64 \?\?!\?\?! 0 ? (int)sizeof(TEXT(xy)) + \?\?-a\?\?(0\?\?) : 0; \?\?>\n\?\?=endif\n" },
        { "tri/splice.c", "int get(void)\n{\n    int v = 1;\n    // joined \?\?/\n    v = 100;\n    v +\?\?/\n= 2; /* \?\?/\n \?\?= */\n    ret\?\?/\nurn v * 100 + __LINE__;\n}\n" },
        { "tri/splice_c90.c", "int get(void)\n{\n    int v = 1;\n    v +\?\?/\n= 2; /* \?\?/\n \?\?= */\n    ret\?\?/\nurn v * 100 + __LINE__;\n}\n" },
        { "tri/header.c", "#include \"h.h\"\nint get(void) { return (int)sizeof(H_TEXT) * 100 + H_LINE; }\n" },
        { "tri/h.h", "\?\?=define H_TEXT \"\?\?=\?\?-\"\n// \?\?/\n\?\?=error not here\n\?\?=define H_LINE __LINE__ \?\?/\n  + 1\n" },
        { "tri/h_c90.h", "\?\?=define H_TEXT \"\?\?=\?\?-\"\n/* \?\?/\n */\n\?\?=define H_LINE __LINE__ \?\?/\n  + 1\n" },
        { "tri/header_c90.c", "#include \"h_c90.h\"\nint get(void) { return (int)sizeof(H_TEXT) * 100 + H_LINE; }\n" },
        { "tri/h_str.h", "static const char wf_h_tri[] = \"x\?\?=\?\?-\";\n" },
        { "tri/header_str.c", "#include \"h_str.h\"\nint get(void) { return (int)sizeof(wf_h_tri) * 100 + (unsigned char)wf_h_tri[1]; }\n" },
        { "tri/plain_str.c", "int get(void) { return (int)sizeof(wf_h_tri) * 100 + (unsigned char)wf_h_tri[1]; }\n" },
        { "tri/plain.c", "int get(void) { return (int)sizeof(H_TEXT) * 100 + H_LINE; }\n" },
        { "tri/defined.c", "int get(void) { return (int)sizeof(TEXT); }\n" },
    };
    static const char* const strict[] = { "-std=c99", "-std=c11", "-std=c17" };
    static const char* const units[] = {
        "tri/string.c", "tri/stay.c", "tri/char.c", "tri/quote.c", "tri/escape.c", "tri/hash.c", "tri/splice.c", "tri/header.c", "-include tri/h.h tri/plain.c",
        "'-DTEXT=\"a\?\?=\?\?/n\"' tri/defined.c",
    };
    // Those that compile whether trigraphs are replaced or not (main input, #include, -include, -D).
    static const char* const both[] = {
        "tri/string.c", "tri/stay.c", "tri/header_str.c", "-include tri/h_str.h tri/plain_str.c",
        "'-DTEXT=\"a\?\?=\?\?/n\"' tri/defined.c",
    };
    static const char* const c90_modes[] = {
        "-ansi", "-std=c89", "-std=c90", "-std=iso9899:1990", "-std=iso9899:199409",
        "-std=c23 -std=c17", "-std=c23 -ansi", "-std=gnu90 -std=c90",
    };
    static const char* const c90_units[] = {
        "tri/string.c", "tri/stay.c", "tri/char.c", "tri/quote.c", "tri/hash_c90.c", "tri/splice_c90.c",
        "tri/header_c90.c", "-include tri/h_c90.h tri/plain.c", "'-DTEXT=\"a\?\?=\?\?/n\"' tri/defined.c",
    };
    static const char* const no_tri_modes[] = {
        "-std=gnu89", "-std=gnu90", "-std=gnu17", "-std=c23", "-std=c2x", "-std=iso9899:2024", "-std=gnu23", "-std=gnu2x",
        "-std=c17 -std=c23", "-ansi -std=c23", "-std=c90 -std=gnu90", "-ansi -std=gnu17",
    };
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    // Trigraphs at each place of a block of 64 bytes and over its end, in files that are read and mapped.
    for (uint32_t big = 0u; big < 2u; big += 1u)
    {
        FILE* const fp = fopen(wf_dr_at(fx, "tri/%s.h", big != 0u ? "mapped" : "read"), "w");
        wf_fx_need(fx, fp != NULL ? 0 : 1, "a header");
        for (uint32_t i = 0u; i < (big != 0u ? 2000u : 200u) && fp != NULL; i += 1u)
        {
            fprintf(fp, "static const char s%u[] = \"%*s\?\?=%s\";\n", i, (int)(i % 67u), "", i % 3u == 0u ? "\?\?/n\?\?)" : "");
        }
        if (fp != NULL)
        {
            fprintf(fp, "static int all(void) { return __LINE__ + (int)(sizeof(s7) + sizeof(s66) + sizeof(s150)) + s63[63]; }\n");
            fclose(fp);
        }
        wf_dr_writef(fx, big != 0u ? "tri/mapped.c" : "tri/read.c", "#include \"%s.h\"\nint get(void) { return all(); }\n", big != 0u ? "mapped" : "read");
        char arguments[64];
        for (uint32_t m = 0u; m < 2u; m += 1u)
        {
            snprintf(arguments, sizeof(arguments), "-w -std=%s17 tri/%s.c", m != 0u ? "gnu" : "c", big != 0u ? "mapped" : "read");
            wf_dr_same_value(fx, arguments, NULL);
        }
        // Without memory for it the unit is refused, and nothing is written to the text, which is read-only where it is mapped.
        wf_dr_refuse(fx, "no memory to replace the trigraphs in", fx->extra, "", "--no-text-memory -std=c17 -c tri/%s.c -o run/v.o", big != 0u ? "mapped" : "read");
        // The same text as the main file.
        wf_fx_need(fx, wf_copy_file(wf_dr_at(fx, "tri/%s.h", big != 0u ? "mapped" : "read"), wf_dr_at(fx, "tri/main_text.c")) ? 0 : 1, "a copy");
        FILE* const more = fopen(wf_dr_at(fx, "tri/main_text.c"), "a");
        wf_fx_need(fx, more != NULL && fputs("int get(void) { return all(); }\n", more) >= 0 && fclose(more) == 0 ? 0 : 1, "a main file");
        wf_dr_same_value(fx, "-w -std=c17 tri/main_text.c", NULL);
        wf_dr_same_value(fx, "-w -std=gnu17 tri/main_text.c", NULL);
        wf_dr_refuse(fx, "no memory to replace the trigraphs in", fx->extra, "", "--no-text-memory -std=c17 -c tri/main_text.c -o run/v.o");
    }
    char arguments[256];
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(strict) * BUSTER_WF_FX_COUNT(units); i += 1u)
    {
        snprintf(arguments, sizeof(arguments), "-w %s %s", strict[i % 3u], units[i / 3u]);
        wf_dr_same_value(fx, arguments, NULL);
        const char* const want = wf_dr_value(fx, fx->cc, arguments);
        const char* const got = wf_dr_value(fx, opt_driver, arguments);
        if (strcmp(want, got) != 0)
        {
            wf_fx_fail(fx, "buster-opt %s: value %s, buster-cc's %s", arguments, got, want);
        }
    }
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(c90_modes) * BUSTER_WF_FX_COUNT(c90_units); i += 1u)
    {
        snprintf(arguments, sizeof(arguments), "-w %s %s", c90_modes[i % BUSTER_WF_FX_COUNT(c90_modes)], c90_units[i / BUSTER_WF_FX_COUNT(c90_modes)]);
        wf_dr_same_value(fx, arguments, NULL);
        const char* const want = wf_dr_value(fx, fx->cc, arguments);
        char opt_arguments[320];
        snprintf(opt_arguments, sizeof(opt_arguments), "-O2 --opt-strict --opt-verify %s", arguments);
        const char* const got = wf_dr_value(fx, opt_driver, opt_arguments);
        if (strcmp(want, got) != 0)
        {
            wf_fx_fail(fx, "buster-opt %s: value %s, buster-cc's %s", opt_arguments, got, want);
        }
    }
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(no_tri_modes) * BUSTER_WF_FX_COUNT(both); i += 1u)
    {
        snprintf(arguments, sizeof(arguments), "-w %s %s", no_tri_modes[i % BUSTER_WF_FX_COUNT(no_tri_modes)], both[i / BUSTER_WF_FX_COUNT(no_tri_modes)]);
        wf_dr_same_value(fx, arguments, NULL);
        const char* const want = wf_dr_value(fx, fx->cc, arguments);
        char opt_arguments[320];
        snprintf(opt_arguments, sizeof(opt_arguments), "-O2 --opt-strict --opt-verify %s", arguments);
        const char* const got = wf_dr_value(fx, opt_driver, opt_arguments);
        if (strcmp(want, got) != 0)
        {
            wf_fx_fail(fx, "buster-opt %s: value %s, buster-cc's %s", opt_arguments, got, want);
        }
    }
    // An escape that a trigraph begins is checked like any other one (#5917). GNU modes and C23 see question marks and no escape.
    static const char* const esc_on[] = { "-ansi", "-std=c90", "-std=iso9899:199409", "-std=c17", "-std=c23 -std=c17" };
    static const char* const esc_off[] = { "-std=gnu90", "-std=gnu17", "-std=c23", "-std=gnu23", "-std=c17 -std=c23" };
    for (uint32_t d = 0u; d < 3u; d += 1u)
    {
        const char* const opt_flag = d == 2u ? "-O2" : "";
        const char* const opt_verify = d == 2u ? "-O2 --opt-strict --opt-verify" : "";
        for (uint32_t m = 0u; m < BUSTER_WF_FX_COUNT(esc_on); m += 1u)
        {
            wf_dr_refuse(fx, "\\x used with no following hex digits", drivers[d], "", "%s %s -c tri/digits.c -o run/v.o", opt_flag, esc_on[m]);
            wf_dr_refuse(fx, "incomplete universal character name", drivers[d], "", "%s %s -c tri/name.c -o run/v.o", opt_flag, esc_on[m]);
        }
        for (uint32_t m = 0u; m < BUSTER_WF_FX_COUNT(esc_off); m += 1u)
        {
            wf_dr_need(fx, "no trigraph escape in GNU/C23 mode", drivers[d], "", "%s %s -c tri/digits.c -o run/v.o", opt_verify, esc_off[m]);
            wf_dr_need(fx, "no trigraph UCN in GNU/C23 mode", drivers[d], "", "%s %s -c tri/name.c -o run/v.o", opt_verify, esc_off[m]);
        }
    }
    // The first two question marks on both sides of each 64 bytes that are looked at together, behind a byte order mark or none, in a
    // file that ends with one or two more. Alone, and in a batch that reads its files ahead: object, depfile and value.
    static const uint32_t places[] = { 62u, 63u, 64u, 126u, 127u, 128u, 190u, 191u, 192u, 254u, 255u, 256u, 257u };
    wf_dr_fresh(fx, "tri/edge");
    wf_dr_mkdir(fx, "tri/edge/alone");
    for (uint32_t i = 0u; i < 300u; i += 1u)
    {
        static const char start[] = "int get(void) { return (int)sizeof(\"";
        const bool marked = i % 2u != 0u;
        const uint32_t place = i / 2u < BUSTER_WF_FX_COUNT(places) ? places[i / 2u] : 70u;
        const int spaces = (int)(place - (uint32_t)strlen(start) - (marked ? 3u : 0u));
        char path[64];
        snprintf(path, sizeof(path), "tri/edge/e%03u.c", i);
        wf_dr_writef(fx, path, "%s%s%*s\?\?=\"); }\n// %s", marked ? "\xef\xbb\xbf" : "", start, spaces, "", i % 4u < 2u ? "\?" : "\?\?");
    }
    for (uint32_t d = 0u; d < 3u; d += 1u)
    {
        wf_dr_need(fx, "a batch with trigraphs at the edges of blocks", "sh", "tri/edge", "-c '%s -std=c17 -MD -c e*.c'", drivers[d]);
        for (uint32_t i = 0u; i < 2u * BUSTER_WF_FX_COUNT(places); i += 1u)
        {
            char name[2][64];
            for (uint32_t dep = 0u; dep < 2u; dep += 1u)
            {
                snprintf(name[0], sizeof(name[0]), "tri/edge/e%03u.%c", i, dep != 0u ? 'd' : 'o');
                snprintf(name[1], sizeof(name[1]), "tri/edge/alone/e%03u.%c", i, dep != 0u ? 'd' : 'o');
                if (dep == 0u)
                {
                    wf_dr_need(fx, "one unit of it alone", drivers[d], "tri/edge", "-std=c17 -MD -MT e%03u.o -c e%03u.c -o alone/e%03u.o", i, i, i);
                }
                wf_dr_same(fx, drivers[d], "alone and in a batch", name[1], name[0]);
            }
            if (d == 0u)
            {
                char unit[64];
                snprintf(unit, sizeof(unit), "-w -std=c17 tri/edge/e%03u.c", i);
                wf_dr_same_value(fx, unit, NULL);
            }
        }
    }
    // Batches keep headers, whose place in the text they note: few units, and so many that the tables start larger.
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        const char* const driver = drivers[i % 3u];
        const uint32_t count = i / 3u != 0u ? 300u : 8u;
        wf_dr_fresh(fx, "tri/batch");
        for (uint32_t u = 0u; u < count; u += 1u)
        {
            char path[64];
            snprintf(path, sizeof(path), "tri/batch/b%03u.c", u);
            wf_dr_writef(fx, path, "\?\?=include <stddef.h>\n#include \"../h.h\" // \?\?-\n%s\nint b%u(void) { return (int)sizeof(H_TEXT) + H_LINE + '\?\?=' + %u; }\n",
                         u % 5u == 0u ? "\?\?=define X 1" : "", u, u);
        }
        wf_dr_need(fx, "a batch with trigraphs", "sh", "tri/batch", "-c '%s -std=c17 -c b*.c'", driver);
        for (uint32_t u = 0u; u < count; u += count / 8u)
        {
            char batch[64];
            snprintf(batch, sizeof(batch), "tri/batch/b%03u.o", u);
            wf_dr_need(fx, "one unit of it alone", driver, "tri/batch", "-std=c17 -c b%03u.c -o alone.o", u);
            wf_dr_same(fx, driver, "alone and in a batch", "tri/batch/alone.o", batch);
        }
        // The text is shorter than the file now, and the file is still known as the input.
        static const char source[] = "int get(void) { return '\?\?='; }\n";
        wf_dr_write(fx, "tri/batch/own.c", source);
        wf_dr_refuse(fx, "the output file is an input file", driver, "tri/batch", "-std=c17 -c own.c -o own.c");
        wf_dr_need_text(fx, driver, "tri/batch/own.c", source);
    }
    // Batches under -std=c23 (small and 300-unit preread) must leave trigraphs intact in both units and shared headers (#6740).
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        const char* const driver = drivers[i % 3u];
        const char* const opt_flag = (i % 3u) == 2u ? "-O2 --opt-strict --opt-verify" : "";
        const uint32_t count = i / 3u != 0u ? 300u : 8u;
        wf_dr_fresh(fx, "tri/batch23");
        for (uint32_t u = 0u; u < count; u += 1u)
        {
            char path[64];
            snprintf(path, sizeof(path), "tri/batch23/b%03u.c", u);
            wf_dr_writef(fx, path, "#include \"../h_str.h\"\nint get(void) { return (int)sizeof(wf_h_tri) * 100 + (int)sizeof(\"\?\?=\") * 10 + %u; }\n", u % 7u);
        }
        wf_dr_need(fx, "a -std=c23 batch with trigraphs", "sh", "tri/batch23", "-c '%s %s -std=c23 -c b*.c'", driver, opt_flag);
        for (uint32_t u = 0u; u < count; u += count / 8u)
        {
            char batch[64];
            snprintf(batch, sizeof(batch), "tri/batch23/b%03u.o", u);
            wf_dr_need(fx, "one -std=c23 unit alone", driver, "tri/batch23", "%s -std=c23 -c b%03u.c -o alone.o", opt_flag, u);
            wf_dr_same(fx, driver, "alone and in a -std=c23 batch", "tri/batch23/alone.o", batch);
        }
        if (i == 0u)
        {
            wf_dr_same_value(fx, "-w -std=c23 tri/batch23/b000.c", NULL);
        }
    }
}

// A header of 64 KiB or more is mapped read-only. What is rewritten in a text has to be there, too: a splice with blanks in front of its newline (#5980), one
// inside a token, and `%:` at a line's start (#5303).
static void wf_dr_mapped_rewrites(WfFx* fx)
{
    static const char* const lines[] = {
        "#define SUM(a) ((a) + 1 \\  \n + 2)",
        "int lo\\\nng_name = 3;\n#define SUM(a) ((a) * 2 + long_name)",
        "%:define SUM(a) ((a) - 1)",
        "%:define SUM(a) ((a) \\ \t\n * 5) // \\  \n - 7",
    };
    char filler[4096];
    memset(filler, 'x', sizeof(filler) - 1u);
    filler[sizeof(filler) - 1u] = 0;
    for (uint32_t t = 0u; t < BUSTER_WF_FX_COUNT(lines); t += 1u)
    {
        wf_dr_fresh(fx, "mapped");
        FILE* const fp = fopen(wf_dr_at(fx, "mapped/big.h"), "wb");
        wf_fx_need(fx, fp != NULL ? 0 : 1, "a large header");
        if (fp != NULL)
        {
            for (uint32_t i = 0u; i < 20u; i += 1u)
            {
                fprintf(fp, "// %s\n", filler);
            }
            fprintf(fp, "%s\n", lines[t]);
            wf_fx_need(fx, fclose(fp), "a large header");
        }
        wf_dr_write(fx, "mapped/u.c", "#include \"big.h\"\nint get(void) { return SUM(20); }\n");
        wf_dr_same_value(fx, "-w -std=gnu17 mapped/u.c", NULL);
        // Without memory for it the unit is refused, and nothing is written to the text.
        wf_dr_refuse(fx, "no memory to rewrite the splices in", fx->extra, "", "--no-text-memory -std=gnu17 -c mapped/u.c -o run/v.o");
    }
}

// Lone carriage returns (0x0d not followed by 0x0a) end physical lines in comments, directives, splices, __LINE__,
// headers, batches, -D, and mapped files, while '\r\n' stays a single line break (#6654).
static void wf_dr_lone_cr(WfFx* fx)
{
    static const WfDrFile files[] = {
        { "cr/comment.c", "int a = 1; // c\rint b = 2;\nint c = (int)sizeof b;\nint get(void) { return a + b * 10 + c * 100; }\n" },
        { "cr/define.c", "#define F(x, y) ((x) + (y))\rint b = F(3, 4);\r#define END 9\rstatic int s = END;\rint get(void) { return b + s * 10; }\r" },
        { "cr/splice.c", "#define S (10 + \\\r20 + \\\r\n30)\rstatic const char str[] = \"ab\\\rcd\";\r"
                         "static inline int late(int k) { // c\r return k + S + (int)sizeof(str) + __LINE__; }\r"
                         "int get(void) { struct P { int x; int y; } p = (struct P){ 1, 2 }; __typeof__(p.x) t = late(p.x + p.y); return t + __LINE__; }\r" },
        { "cr/lines.c", "int l1 = __LINE__;\rint l2 = __LINE__;\r\nint l3 = __LINE__;\r\rint l4 = __LINE__;\n\rint l5 = __LINE__;\n"
                        "int get(void) { return l1 + l2 * 10 + l3 * 100 + l4 * 1000 + l5 * 10000; }\n" },
        { "cr/lfcr.c", "#define LFCR_A 1\\\n\r2\n#define LFCR_B (10 + \\\n\r20)\n"
                       "int get(void) { return LFCR_A + LFCR_B; }\n" },
        { "cr/blocks.c", "                                                          /* c1\r\rc2 *\\\r/ "
                         "int c = '\\\rn';\n/* long comment ................................................................\r"
                         "second line */\n#if 0\nignored\r#endif\n"
                         "#define D1 1\n#define D2 2\n#define D3 3\n#define D4 4\r#define D5 5\n"
                         "int get(void) { return c + D1 + D2 + D3 + D4 + D5 + __LINE__; }\n" },
        { "cr/tri_splice.c", "#define T (5 + \?\?/\r6)\rint get(void) { return T + __LINE__; }\r" },
        { "cr/h.h", "#define H_CR 17 // hdr\r#define H_LN __LINE__\rstatic inline int h_use(int v) { return v + H_CR + H_LN; }\r" },
        { "cr/header.c", "#include \"h.h\"\rint get(void) { return h_use(4) + __LINE__; }\r" },
        { "cr/plain.c", "int get(void) { return h_use(5); }\n" },
        { "cr/defined.c", "int get(void) { return FOO; }\n" },
        { "cr/bad_str.c", "const char* s = \"a\rb\";\nint get(void) { return s[0]; }\n" },
        { "cr/bad_chr.c", "int c = '\r';\nint get(void) { return c; }\n" },
    };
    static const char* const units[] = {
        "-w -std=gnu17 cr/comment.c",
        "-w -std=c17 cr/comment.c",
        "-w -std=gnu17 cr/define.c",
        "-w -std=c17 cr/define.c",
        "-w -std=gnu17 cr/splice.c",
        "-w -std=c17 cr/splice.c",
        "-w -std=gnu17 cr/lines.c",
        "-w -std=gnu17 cr/lfcr.c",
        "-w -std=gnu17 cr/blocks.c",
        "-w -std=c17 cr/tri_splice.c",
        "-w -std=gnu17 cr/header.c",
        "-w -std=gnu17 -include cr/h.h cr/plain.c",
    };
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const drivers[3] = { fx->cc, fx->extra, opt_driver };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(units); i += 1u)
    {
        wf_dr_same_value(fx, units[i], NULL);
        const char* const want = wf_dr_value(fx, fx->cc, units[i]);
        const char* const got = wf_dr_value(fx, opt_driver, units[i]);
        if (strcmp(want, got) != 0)
        {
            wf_fx_fail(fx, "lone_cr buster-opt %s: value %s, buster-cc's %s", units[i], got, want);
        }
    }
    // Lone CR inside string or character literals must be refused, as in clang.
    for (uint32_t d = 0u; d < 3u; d += 1u)
    {
        wf_dr_refuse(fx, "", drivers[d], "", "-std=gnu17 -c cr/bad_str.c -o run/v.o");
        wf_dr_refuse(fx, "", drivers[d], "", "-std=gnu17 -c cr/bad_chr.c -o run/v.o");
    }
    // Both read (<64 KiB) and mmap'd (>64 KiB) headers and main files with lone CR and CRLF across 64B/256B/512B boundaries.
    for (uint32_t big = 0u; big < 2u; big += 1u)
    {
        const char* const name = big != 0u ? "mapped" : "read";
        FILE* const fp = fopen(wf_dr_at(fx, "cr/%s.h", name), "wb");
        wf_fx_need(fx, fp != NULL ? 0 : 1, "a lone_cr header");
        for (uint32_t i = 0u; i < (big != 0u ? 1800u : 80u) && fp != NULL; i += 1u)
        {
            fprintf(fp, "static const int c%u = %u; // %*s%s", i, i, (int)(i % 69u), "", (i % 3u == 0u) ? "\r\n" : "\r");
        }
        if (fp != NULL)
        {
            fprintf(fp, "static int all_cr(void) { return __LINE__ + c7 + c63 + c79; }\r");
            fclose(fp);
        }
        wf_dr_writef(fx, big != 0u ? "cr/mapped.c" : "cr/read.c", "#include \"%s.h\"\rint get(void) { return all_cr(); }\r", name);
        char args[64];
        snprintf(args, sizeof(args), "-w -std=gnu17 cr/%s.c", name);
        wf_dr_same_value(fx, args, NULL);
        wf_fx_need(fx, wf_copy_file(wf_dr_at(fx, "cr/%s.h", name), wf_dr_at(fx, "cr/main_%s.c", name)) ? 0 : 1, "a lone_cr copy");
        FILE* const more = fopen(wf_dr_at(fx, "cr/main_%s.c", name), "ab");
        wf_fx_need(fx, more != NULL && fputs("int get(void) { return all_cr(); }\r", more) >= 0 && fclose(more) == 0 ? 0 : 1, "a lone_cr main");
        snprintf(args, sizeof(args), "-w -std=gnu17 cr/main_%s.c", name);
        wf_dr_same_value(fx, args, NULL);
    }
    // Small (8-unit) and large pre-read (300-unit) batches with lone CR in preambles and chunk-boundary positions.
    static const uint32_t places[] = { 62u, 63u, 64u, 126u, 127u, 128u, 190u, 191u, 192u, 254u, 255u, 256u, 510u, 511u, 512u };
    for (uint32_t i = 0u; i < 6u; i += 1u)
    {
        const char* const driver = drivers[i % 3u];
        const uint32_t count = i / 3u != 0u ? 300u : 8u;
        wf_dr_fresh(fx, "cr/batch");
        for (uint32_t u = 0u; u < count; u += 1u)
        {
            char path[64];
            snprintf(path, sizeof(path), "cr/batch/b%03u.c", u);
            const uint32_t pad = u < BUSTER_WF_FX_COUNT(places) ? places[u] : 16u;
            wf_dr_writef(fx, path, "%s#include \"../h.h\"\r// %*s\rint b%u(void) { return h_use(%u) + __LINE__; }\r",
                         (u % 2u != 0u) ? "\xef\xbb\xbf" : "", (int)pad, "", u, u);
        }
        wf_dr_need(fx, "a batch with lone CR", "sh", "cr/batch", "-c '%s -std=gnu17 -c b*.c'", driver);
        for (uint32_t u = 0u; u < count; u += count > 16u ? count / 8u : 1u)
        {
            char batch[64];
            snprintf(batch, sizeof(batch), "cr/batch/b%03u.o", u);
            wf_dr_need(fx, "one lone CR unit alone", driver, "cr/batch", "-std=gnu17 -c b%03u.c -o alone.o", u);
            wf_dr_same(fx, driver, "lone CR alone and in a batch", "cr/batch/alone.o", batch);
        }
    }
}

// Texts of some length are checked for lone returns a few KiB in front of their readers (#6654). A macro and a string go on over many
// such parts here, with each kind of splice where a part may end, at several places. A big header is mapped read-only: its splices with
// blanks (#5980) and its `%:` (#5303) are rewritten in place, too.
static void wf_dr_long_returns(WfFx* fx)
{
    // The first four have no lone return. The last is one newline here and two for clang's __LINE__.
    static const char* const splices[] = { "\\\r\n", "\\\n", "\\ \t\r\n", "\\   \n", "\\\r", "\\ \r", "\\\n\r" };
    static const struct
    {
        const char* end;
        uint32_t kinds;
        uint32_t terms;
    } texts[] = {
        { "\r", 1u, 900u }, { "\r\n", 1u, 900u }, { "\n", 7u, 900u }, { "\r", 6u, 900u }, { "\r\n", 7u, 900u }, { "\n", 6u, 900u }, { "\r", 7u, 900u },
        // The two that are headers, and mapped.
        { "\r\n", 6u, 3000u }, { "\r\n", 4u, 3000u },
    };
    wf_dr_fresh(fx, "crlong");
    for (uint32_t t = 0u; t < BUSTER_WF_FX_COUNT(texts); t += 1u)
    {
        const bool header = texts[t].terms > 900u;
        const char* const end = texts[t].end;
        const uint32_t kinds = texts[t].kinds;
        const uint32_t terms = texts[t].terms;
        char path[64];
        snprintf(path, sizeof(path), "crlong/u%u.%c", t, header ? 'h' : 'c');
        FILE* const fp = fopen(wf_dr_at(fx, "%s", path), "wb");
        wf_fx_need(fx, fp != NULL ? 0 : 1, "a text with long lines");
        if (fp != NULL)
        {
            fprintf(fp, "// %*s%s#define LONG (0 %s", (int)(t * 23u), "", end, splices[t % kinds]);
            for (uint32_t i = 0u; i < terms; i += 1u)
            {
                fprintf(fp, "%*s+ %u /* %u */ %s", (int)(i * 7u % 37u), "", i % 5u, i, splices[(i + t) % kinds]);
            }
            fprintf(fp, ")%sstatic const char text[] = \"", end);
            for (uint32_t i = 0u; i < terms; i += 1u)
            {
                fprintf(fp, "%c%.*s%s", (int)('a' + i % 26u), (int)(i * 11u % 41u), "........................................", splices[(i + t) % kinds]);
            }
            fprintf(fp, "\";%s#define ALL(X) X(3) \\\r\n X(4) \\\r\n%s#define ADD(n) + n%s%%:define LAST 5%s", end, kinds == 4u ? "\n" : "\r", end, end);
            fprintf(fp, "static int all(void) { return LONG + (int)sizeof(text) * 3 + text[%u] ALL(ADD) + LAST; }%s", terms, end);
            fprintf(fp, "static int line(void) { return %s; }%s", kinds < BUSTER_WF_FX_COUNT(splices) ? "__LINE__" : "0", end);
            fprintf(fp, "%s%s", header ? "" : "int get(void) { return all() * 7 + line(); }", end);
            wf_fx_need(fx, fclose(fp), "a text with long lines");
        }
        if (header)
        {
            snprintf(path, sizeof(path), "crlong/u%u.c", t);
            wf_dr_writef(fx, path, "#include \"u%u.h\"\nint get(void) { return all() * 7 + line(); }\n", t);
        }
        char args[64];
        snprintf(args, sizeof(args), "-w -std=gnu17 crlong/u%u.c", t);
        wf_dr_same_value(fx, args, NULL);
    }
}

// ---------------------------------------------------------------------------
// 13. driver: dense memory front compatibility (#5349)
// ---------------------------------------------------------------------------

// Runs WANT and GOT; both must exit 0 with the same standard output, which is reported otherwise.
static void wf_dr_dense_run_pair(WfFx* fx, const char* what, const char* want, const char* got)
{
    char want_exe[BUSTER_WF_FX_PATH], got_exe[BUSTER_WF_FX_PATH];
    char want_out[BUSTER_WF_FX_PATH], got_out[BUSTER_WF_FX_PATH];
    wf_fx_out(fx, want_exe, "%s", want);
    wf_fx_out(fx, got_exe, "%s", got);
    wf_fx_out(fx, want_out, "%s.out", want);
    wf_fx_out(fx, got_out, "%s.out", got);
    int want_rc = 0, got_rc = 0;
    const bool same = wf_fx_programs_agree(want_exe, want_out, &want_rc, got_exe, got_out, &got_rc);
    if (!same)
    {
        wf_fx_fail(fx, "%s: exits %d and %d, or prints other than clang's:", what, got_rc, want_rc);
        wf_fx_print_file(want_out);
        printf("---\n");
        wf_fx_print_file(got_out);
    }
}

// Compiles SOURCE with clang and buster-cc, links each object with clang, and compares the programs' output.
static void wf_dr_dense_compare(WfFx* fx, const char* what, const char* name, const char* source, const char* clang_options, const char* cc_options)
{
    bool ok = wf_dr_need(fx, what, fx->clang, "", "-O0 -w %s -c %s -o df5349/%s_clang.o", clang_options, source, name);
    if (ok)
    {
        ok = wf_dr_need(fx, what, fx->clang, "", "-no-pie df5349/%s_clang.o -o df5349/%s_clang", name, name);
    }
    if (ok)
    {
        ok = wf_dr_need(fx, what, fx->cc, "", "-O0 -w %s -c %s -o df5349/%s_cc.o", cc_options, source, name);
    }
    if (ok)
    {
        ok = wf_dr_need(fx, what, fx->clang, "", "-no-pie df5349/%s_cc.o -o df5349/%s_cc", name, name);
    }
    if (ok)
    {
        char want[256], got[256];
        snprintf(want, sizeof(want), "df5349/%s_clang", name);
        snprintf(got, sizeof(got), "df5349/%s_cc", name);
        wf_dr_dense_run_pair(fx, what, want, got);
    }
}

// 42 structs of 100 distinct fields: their 4,200 fields pass the compact members grow limit (3,072).
static bool wf_dr_dense_write_members(const WfFx* fx)
{
    FILE* const fp = fopen(wf_dr_at(fx, "%s", "df5349/df_members.c"), "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        ok = fputs("#include \"df_m.h\"\n"
                   "int printf(const char *, ...);\n"
                   "#define DF_FIELDS(X, S) ", fp) >= 0;
        for (uint32_t k = 0u; ok && k < 100u; k += 1u)
        {
            ok = fprintf(fp, "X(S, %u)%s", k, k == 99u ? "\n" : " ") > 0;
        }
        ok = ok && fputs("#define DF_DECL(S, k) int f##S##_##k;\n"
                         "#define DF_SET(S, k) s##S.f##S##_##k = (S) * 100 + (k) + DF_M_BASE;\n"
                         "#define DF_SUM(S, k) t += s##S.f##S##_##k;\n", fp) >= 0;
        for (uint32_t s = 0u; ok && s < 42u; s += 1u)
        {
            ok = fprintf(fp, "struct S%u { DF_FIELDS(DF_DECL, %u) };\n", s, s) > 0;
        }
        for (uint32_t s = 0u; ok && s < 42u; s += 1u)
        {
            ok = fprintf(fp, "static struct S%u s%u;\n", s, s) > 0;
        }
        ok = ok && fputs("int main(void)\n{\n    int t = 0;\n", fp) >= 0;
        for (uint32_t s = 0u; ok && s < 42u; s += 1u)
        {
            ok = fprintf(fp, "    DF_FIELDS(DF_SET, %u)\n", s) > 0;
        }
        for (uint32_t s = 0u; ok && s < 42u; s += 1u)
        {
            ok = fprintf(fp, "    DF_FIELDS(DF_SUM, %u)\n", s) > 0;
        }
        ok = ok && fputs("    t += df_m_add(DF_M_BASE);\n    printf(\"%d\\n\", t);\n    return 0;\n}\n", fp) >= 0;
        ok = fclose(fp) == 0 && ok;
    }
    return ok;
}

// 3,400 long-named functions whose parameters, locals and labels add 13,600 distinct >24-byte identifiers.
static bool wf_dr_dense_write_l2(const WfFx* fx)
{
    FILE* const h = fopen(wf_dr_at(fx, "%s", "df5349/df_l2.h"), "wb");
    FILE* const c = h != NULL ? fopen(wf_dr_at(fx, "%s", "df5349/df_l2.c"), "wb") : NULL;
    bool ok = h != NULL && c != NULL;
    if (ok)
    {
        ok = fputs("#ifndef DF_L2_H\n#define DF_L2_H\n", h) >= 0;
        for (uint32_t i = 0u; ok && i < 3400u; i += 1u)
        {
            ok = fprintf(h,
                         "static int long_identifier_name_over_24_bytes_stress_%04u(int long_parameter_identifier_stress_%04u)\n"
                         "{\n"
                         "    int long_local_variable_identifier_stress_%04u;\n"
                         "long_label_identifier_stress_%04u: long_local_variable_identifier_stress_%04u = long_parameter_identifier_stress_%04u + %u;\n"
                         "    return long_local_variable_identifier_stress_%04u;\n"
                         "}\n",
                         i, i, i, i, i, i, i, i) > 0;
        }
        ok = ok && fputs("#define DF_L2_APPLY_ALL(X) ", h) >= 0;
        for (uint32_t i = 0u; ok && i < 3400u; i += 1u)
        {
            ok = fprintf(h, "X(long_identifier_name_over_24_bytes_stress_%04u)", i) > 0;
        }
        ok = ok && fputs("\n#endif\n", h) >= 0;
        ok = ok && fputs("#include \"df_l2.h\"\n"
                         "#define DF_L2_CALL(name) total += name(0);\n"
                         "int printf(const char *, ...);\n"
                         "int main(void)\n"
                         "{\n"
                         "    int total = 0;\n"
                         "    total += long_identifier_name_over_24_bytes_stress_0000(0);\n"
                         "    total += long_identifier_name_over_24_bytes_stress_1700(0);\n"
                         "    total += long_identifier_name_over_24_bytes_stress_3399(0);\n"
                         "    DF_L2_APPLY_ALL(DF_L2_CALL)\n"
                         "    printf(\"%d\\n\", total);\n"
                         "    return 0;\n"
                         "}\n", c) >= 0;
    }
    if (h != NULL)
    {
        ok = fclose(h) == 0 && ok;
    }
    if (c != NULL)
    {
        ok = fclose(c) == 0 && ok;
    }
    return ok;
}

// A headerless unit whose 4,096 if/else branches make more than 8,192 codegen labels.
static bool wf_dr_dense_write_labels(const WfFx* fx)
{
    FILE* const fp = fopen(wf_dr_at(fx, "%s", "df5349/df_lab.c"), "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        ok = fputs("int printf(const char *, ...);\n"
                   "#define DF_B1(k) if (((v + (k)) & 1) != 0) { s += 1; } else { s -= 2; }\n"
                   "#define DF_B4(k) DF_B1(k) DF_B1((k) + 1) DF_B1((k) + 2) DF_B1((k) + 3)\n"
                   "#define DF_B16(k) DF_B4(k) DF_B4((k) + 4) DF_B4((k) + 8) DF_B4((k) + 12)\n"
                   "#define DF_B64(k) DF_B16(k) DF_B16((k) + 16) DF_B16((k) + 32) DF_B16((k) + 48)\n"
                   "int df_lab(int v)\n{\n    int s = 0;\n", fp) >= 0;
        for (uint32_t i = 0u; ok && i < 64u; i += 1u)
        {
            ok = fprintf(fp, "    DF_B64(%u)\n", i * 64u) > 0;
        }
        ok = ok && fputs("    return s;\n}\n"
                         "int main(void)\n{\n    printf(\"%d\\n\", df_lab(1234567));\n    return 0;\n}\n", fp) >= 0;
        ok = fclose(fp) == 0 && ok;
    }
    return ok;
}

// 5,120 stringified 992-byte identifiers: more than 5 MiB of string literals, past src_head and vfs_tail.
static bool wf_dr_dense_write_strings(const WfFx* fx)
{
    FILE* const fp = fopen(wf_dr_at(fx, "%s", "df5349/df_str.c"), "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        ok = fputs("int printf(const char *, ...);\n"
                   "#define DF_S0(x) #x\n"
                   "#define DF_S(x) DF_S0(x)\n"
                   "#define DF_S2(x) DF_S(x), DF_S(x)\n"
                   "#define DF_S4(x) DF_S2(x), DF_S2(x)\n"
                   "#define DF_S8(x) DF_S4(x), DF_S4(x)\n"
                   "#define DF_S16(x) DF_S8(x), DF_S8(x)\n"
                   "#define DF_S32(x) DF_S16(x), DF_S16(x)\n"
                   "#define DF_S64(x) DF_S32(x), DF_S32(x)\n"
                   "#define DF_S128(x) DF_S64(x), DF_S64(x)\n"
                   "#define DF_S256(x) DF_S128(x), DF_S128(x)\n"
                   "#define DF_S512(x) DF_S256(x), DF_S256(x)\n"
                   "#define DF_S1024(x) DF_S512(x), DF_S512(x)\n"
                   "#define DF_LONG_A ", fp) >= 0;
        for (uint32_t i = 0u; ok && i < 31u; i += 1u)
        {
            ok = fputs("abcdefghijklmnopqrstuvwxyz_01234", fp) >= 0;
        }
        ok = ok && fputs("\n#define DF_LONG_B ", fp) >= 0;
        for (uint32_t i = 0u; ok && i < 31u; i += 1u)
        {
            ok = fputs("ABCDEFGHIJKLMNOPQRSTUVWXYZ_98765", fp) >= 0;
        }
        ok = ok && fputs("\nstatic const char* const df_strs[] = {\n"
                         "    DF_S1024(DF_LONG_A),\n"
                         "    DF_S1024(DF_LONG_A),\n"
                         "    DF_S1024(DF_LONG_A),\n"
                         "    DF_S1024(DF_LONG_A),\n"
                         "    DF_S1024(DF_LONG_B),\n"
                         "};\n"
                         "static unsigned df_len(const char* p)\n{\n    const char* q = p;\n    while (*q != '\\0')\n    {\n        q += 1;\n    }\n    return (unsigned)(q - p);\n}\n"
                         "static unsigned df_sum(const char* p)\n{\n    unsigned s = 0;\n    while (*p != '\\0')\n    {\n        s = s * 131u + (unsigned char)*p;\n        p += 1;\n    }\n    return s;\n}\n"
                         "int main(void)\n{\n"
                         "    const unsigned n = sizeof(df_strs) / sizeof(df_strs[0]);\n"
                         "    const unsigned l0 = df_len(df_strs[0]);\n"
                         "    const unsigned ln = df_len(df_strs[n - 1u]);\n"
                         "    printf(\"%u %u %u %u\\n\", l0, df_sum(df_strs[0]), ln, df_sum(df_strs[n - 1u]));\n"
                         "    return (l0 == 992u && ln == 992u) ? 0 : 1;\n"
                         "}\n", fp) >= 0;
        ok = fclose(fp) == 0 && ok;
    }
    return ok;
}

// More than 3 MiB of comment makes the header outgrow vfs_tail and land in the spill mapping.
static bool wf_dr_dense_write_big_header(const WfFx* fx)
{
    FILE* const fp = fopen(wf_dr_at(fx, "%s", "df5349/df_big.h"), "wb");
    bool ok = fp != NULL;
    if (ok)
    {
        ok = fputs("#ifndef DF_BIG_H\n#define DF_BIG_H\n"
                   "#define DF_BIG_START(x) ((x) + 101)\n"
                   "static inline int df_big_start_fn(int x) { return x * 3 + 7; }\n"
                   "/*\n", fp) >= 0;
        for (uint32_t i = 0u; ok && i < 40000u; i += 1u)
        {
            ok = fputs("df5349 big header filler 0123456789 abcdefghijklmnopqrstuvwxyz ABCDEFGHIJKLMNOPQRSTUVWXYZ\n", fp) >= 0;
        }
        ok = ok && fputs("*/\n"
                         "#define DF_BIG_END(x) ((x) * 2 + 3)\n"
                         "static inline int df_big_end_fn(int x) { return x - 11; }\n"
                         "#endif\n", fp) >= 0;
        ok = fclose(fp) == 0 && ok;
    }
    return ok;
}

// A large header spills into the static front's spill tail; --wf-pipe uses the non-static layout and must match it.
static void wf_dr_dense_spill(WfFx* fx)
{
    bool ok = wf_dr_need(fx, "large header", fx->clang, "", "-O0 -w -c df5349/df_spill.c -o df5349/df_spill_clang.o");
    if (ok)
    {
        ok = wf_dr_need(fx, "large header", fx->clang, "", "-no-pie df5349/df_spill_clang.o -o df5349/df_spill_clang");
    }
    if (ok)
    {
        ok = wf_dr_need(fx, "large header", fx->cc, "", "-O0 -w -c df5349/df_spill.c -o df5349/df_spill.o");
    }
    if (ok)
    {
        ok = wf_dr_need(fx, "large header", fx->clang, "", "-no-pie df5349/df_spill.o -o df5349/df_spill");
    }
    if (ok)
    {
        ok = wf_dr_need(fx, "large header --wf-pipe", fx->cc, "", "--wf-pipe -O0 -w -c df5349/df_spill.c -o df5349/df_spill_pipe.o");
    }
    if (ok)
    {
        ok = wf_dr_same(fx, fx->cc, "large header --wf-pipe", "df5349/df_spill.o", "df5349/df_spill_pipe.o");
    }
    if (ok)
    {
        ok = wf_dr_need(fx, "large header --wf-pipe", fx->clang, "", "-no-pie df5349/df_spill_pipe.o -o df5349/df_spill_pipe");
    }
    if (ok)
    {
        wf_dr_dense_run_pair(fx, "large header spill", "df5349/df_spill_clang", "df5349/df_spill");
        wf_dr_dense_run_pair(fx, "large header --wf-pipe spill", "df5349/df_spill_clang", "df5349/df_spill_pipe");
    }
}

// In the pipe the lowering's thread needs names while the front end's thread makes some: library functions' (`__divti3`) and those in attributes'
// strings. Behind each such use come as many functions as there were before it, so that a number or a place that is given out twice shows. And the
// binary128 literals have a table of their own.
static void wf_dr_pipe_names(WfFx* fx)
{
    static const char* const uses[] = {
        "__int128 quotient(__int128 a, __int128 b) { return a / b; }",
        "__attribute__((visibility(\"internal\"))) int hidden(int a) { return a; }",
        "int target(int a) { return a + 1; }\nextern int other(int a) __attribute__((alias(\"target\")));",
        "unsigned __int128 whole(double a) { return (unsigned __int128)a; }",
        "_Complex double product(_Complex double a, _Complex double b) { return a * b; }",
        "__attribute__((section(\"a_section\"))) int placed = 3;",
        "__int128 rest(__int128 a, __int128 b) { return a % b + a / b; }",
        "extern int weaker(int a) __attribute__((weak));\nint asks(int a) { return weaker != 0 ? weaker(a) : a; }",
        "__float128 quads[] = { 0.1q, 1.0q, 3.0q };\n__float128 quad(void) { return 0.7q; }",
    };
    bool ok = wf_mkdir_p(wf_dr_at(fx, "pipe"));
    FILE* const fp = fopen(wf_dr_at(fx, "pipe/names.c"), "wb");
    ok = ok && fp != NULL;
    for (uint32_t u = 0u; ok && u <= BUSTER_WF_FX_COUNT(uses); u += 1u)
    {
        for (uint32_t i = 0u; ok && i < 2500u; i += 1u)
        {
            ok = fprintf(fp, "int f%u_%u%s(int a) { return a + %u; }\n", u, i, i % 3u == 0u ? "" : i % 3u == 1u ? "_medium_name" : "_name_that_is_longer_than_others", i) > 0;
        }
        ok = ok && (u == BUSTER_WF_FX_COUNT(uses) || fprintf(fp, "%s\n", uses[u]) > 0);
    }
    ok = (fp == NULL || fclose(fp) == 0) && ok;
    if (wf_fx_need(fx, ok ? 0 : 1, "writing pipe/names.c") && wf_dr_need(fx, "names in two threads", fx->cc, "pipe", "-c names.c -o one.o"))
    {
        static const char* const targets[] = { "", "--tile-target 256 ", "--tile-target 4096 " };
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(targets); i += 1u)
        {
            // The tile size is buster-wf's option.
            if (wf_dr_need(fx, "names in two threads", i == 0u ? fx->cc : fx->extra, "pipe", "--wf-pipe %s-c names.c -o two.o", targets[i]))
            {
                (void)wf_dr_same(fx, fx->cc, "names in two threads", "pipe/one.o", "pipe/two.o");
            }
        }
    }
}

static void wf_dr_dense_front_compat(WfFx* fx)
{
    bool ok = true;
    wf_dr_mkdir(fx, "df5349");
    wf_dr_write(fx, "df5349/df_m.h",
                "#ifndef DF_M_H\n#define DF_M_H\n#define DF_M_BASE 7\n"
                "static inline int df_m_add(int x) { return x + DF_M_BASE; }\n#endif\n");
    ok = wf_fx_need(fx, wf_dr_dense_write_members(fx) ? 0 : 1, "writing the members unit") && ok;
    ok = wf_fx_need(fx, wf_dr_dense_write_l2(fx) ? 0 : 1, "writing the l2 unit") && ok;
    ok = wf_fx_need(fx, wf_dr_dense_write_labels(fx) ? 0 : 1, "writing the label unit") && ok;
    wf_dr_write(fx, "df5349/df_lab_med.c", "#include \"df_lab.c\"\n");
    ok = wf_fx_need(fx, wf_dr_dense_write_strings(fx) ? 0 : 1, "writing the stringification unit") && ok;
    wf_dr_write(fx, "df5349/df_d.c",
                "int printf(const char *, ...);\n"
                "#line 123 \"virtual_small.c\"\n"
                "int main(void) { printf(\"%d %d %s\\n\", __LINE__, FRONT_DEF, __FILE__); return 0; }\n");
    ok = wf_fx_need(fx, wf_dr_dense_write_big_header(fx) ? 0 : 1, "writing the large header") && ok;
    wf_dr_write(fx, "df5349/df_spill.c",
                "#include \"df_big.h\"\n"
                "int printf(const char *, ...);\n"
                "int main(void)\n{\n"
                "    int t = DF_BIG_START(5) + df_big_start_fn(3) + DF_BIG_END(7) + df_big_end_fn(20);\n"
                "    printf(\"%d\\n\", t);\n"
                "    return 0;\n"
                "}\n");
    if (ok)
    {
        wf_dr_dense_compare(fx, "members", "df_members", "df5349/df_members.c", "", "");
        wf_dr_dense_compare(fx, "l2 idents", "df_l2", "df5349/df_l2.c", "", "");
        wf_dr_dense_compare(fx, "labels small", "df_lab_s", "df5349/df_lab.c", "", "");
        wf_dr_dense_compare(fx, "labels medium", "df_lab_m", "df5349/df_lab_med.c", "", "");
        wf_dr_dense_compare(fx, "dense -D -MD #line", "df_d", "df5349/df_d.c", "-DFRONT_DEF=41", "-DFRONT_DEF=41 -MD -MF df5349/df_d.d");
        const bool dep_ok = wf_dr_filled(fx, "df5349/df_d.d") && wf_file_has(wf_dr_at(fx, "%s", "df5349/df_d.d"), "df_d.c");
        if (!dep_ok)
        {
            wf_fx_fail(fx, "df_d: -MD -MF did not write a depfile naming df_d.c");
        }
        wf_dr_dense_compare(fx, "macro stringification spill", "df_str", "df5349/df_str.c", "", "");
        wf_dr_dense_spill(fx);
    }
}

// Returns the sh_size of ELF64 section SEC_NAME in object PATH, or UINT64_MAX if unreadable/absent.
static uint64_t wf_dr_elf_sec_size(const char* path, const char* sec_name)
{
    uint64_t result = UINT64_MAX;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        Elf64_Ehdr eh;
        if (fread(&eh, sizeof(eh), 1u, fp) == 1u &&
            memcmp(eh.e_ident, ELFMAG, SELFMAG) == 0 &&
            eh.e_ident[EI_CLASS] == ELFCLASS64 &&
            eh.e_shentsize == sizeof(Elf64_Shdr) &&
            eh.e_shnum != 0u &&
            eh.e_shstrndx < eh.e_shnum)
        {
            Elf64_Shdr* const sh = (Elf64_Shdr*)malloc((size_t)eh.e_shnum * sizeof(Elf64_Shdr));
            if (sh != NULL && fseek(fp, (long)eh.e_shoff, SEEK_SET) == 0 &&
                fread(sh, sizeof(Elf64_Shdr), eh.e_shnum, fp) == eh.e_shnum)
            {
                const Elf64_Shdr str_sh = sh[eh.e_shstrndx];
                char* const strs = str_sh.sh_size <= (16u << 20) ? (char*)malloc((size_t)str_sh.sh_size + 1u) : NULL;
                if (strs != NULL && fseek(fp, (long)str_sh.sh_offset, SEEK_SET) == 0 &&
                    fread(strs, 1u, (size_t)str_sh.sh_size, fp) == (size_t)str_sh.sh_size)
                {
                    strs[str_sh.sh_size] = '\0';
                    result = 0u;
                    for (uint32_t i = 0u; i < eh.e_shnum; i += 1u)
                    {
                        if (sh[i].sh_name < str_sh.sh_size && strcmp(strs + sh[i].sh_name, sec_name) == 0)
                        {
                            result = sh[i].sh_size;
                            break;
                        }
                    }
                }
                free(strs);
            }
            free(sh);
        }
        (void)fclose(fp);
    }
    return result;
}

// #6591: end-to-end static-initializer string-literal storage reuse on both buster-cc and buster-opt (--wf-opt -O2):
// proves the 8 MiB macro capacity reproducer (8,193 x 1,024 B), named-array control, static locals, wide literals,
// near-full 5 MiB different-spelling reuse, and batch compiles emit bounded .rodata and pass at runtime.
static void wf_dr_static_str_reuse(WfFx* fx)
{
    wf_dr_mkdir(fx, "sr6591");
    wf_dr_mkdir(fx, "sr6591/batch");
    const size_t cap = 6u << 20;
    char* const big = (char*)malloc(cap);
    if (big == NULL)
    {
        wf_fx_fail(fx, "sr6591: out of memory building sources");
    }
    else
    {
        // 1. Exact #6591 reproducer (t.c: 8,193 x 1,024 B) + named-array control (shared.c).
        char payload[1024];
        memset(payload, 'x', 1023u);
        payload[1023] = '\0';
        size_t n = 0u;
        n += (size_t)snprintf(big + n, cap - n, "#define T0 \"%s\"\n", payload);
        for (uint32_t i = 1u; i <= 13u; i += 1u)
        {
            n += (size_t)snprintf(big + n, cap - n, "#define T%u T%u,T%u\n", i, i - 1u, i - 1u);
        }
        n += (size_t)snprintf(big + n, cap - n,
                              "const char* table[] = { T13, T0 };\n"
                              "int main(void)\n{\n"
                              "    for (unsigned i = 0; i < 8193u; i += 1u)\n"
                              "    {\n"
                              "        if (table[i][1022] != 'x' || table[i][1023] != 0) return 1;\n"
                              "    }\n"
                              "    return 0;\n"
                              "}\n");
        wf_dr_write(fx, "sr6591/t.c", big);

        n = 0u;
        n += (size_t)snprintf(big + n, cap - n, "static const char text[] = \"%s\";\n#define T0 text\n", payload);
        for (uint32_t i = 1u; i <= 13u; i += 1u)
        {
            n += (size_t)snprintf(big + n, cap - n, "#define T%u T%u,T%u\n", i, i - 1u, i - 1u);
        }
        n += (size_t)snprintf(big + n, cap - n,
                              "const char* table[] = { T13, T0 };\n"
                              "int main(void)\n{\n"
                              "    for (unsigned i = 0; i < 8193u; i += 1u)\n"
                              "    {\n"
                              "        if (table[i] != text || table[i][1022] != 'x' || table[i][1023] != 0) return 1;\n"
                              "    }\n"
                              "    return 0;\n"
                              "}\n");
        wf_dr_write(fx, "sr6591/shared.c", big);

        // 2. Function-scope static local 8,193-entry table with a prior file-scope literal of the same text.
        n = 0u;
        n += (size_t)snprintf(big + n, cap - n, "#define T0 \"%s\"\n", payload);
        for (uint32_t i = 1u; i <= 13u; i += 1u)
        {
            n += (size_t)snprintf(big + n, cap - n, "#define T%u T%u,T%u\n", i, i - 1u, i - 1u);
        }
        n += (size_t)snprintf(big + n, cap - n,
                              "const char* g0 = T0;\n"
                              "int main(void)\n{\n"
                              "    static const char* local_tbl[] = { T13, T0 };\n"
                              "    if (g0[1022] != 'x' || g0[1023] != 0) return 2;\n"
                              "    for (unsigned i = 0; i < 8193u; i += 1u)\n"
                              "    {\n"
                              "        if (local_tbl[i][1022] != 'x' || local_tbl[i][1023] != 0) return 1;\n"
                              "    }\n"
                              "    return 0;\n"
                              "}\n");
        wf_dr_write(fx, "sr6591/local.c", big);

        // 3. Wide-literal 8,193-entry tables (L"" 255 wchar_t = 1,024 B, u"" 511 char16_t = 1,024 B).
        char w255[256];
        char w511[512];
        memset(w255, 'w', 255u);
        w255[255] = '\0';
        memset(w511, 'u', 511u);
        w511[511] = '\0';
        n = 0u;
        n += (size_t)snprintf(big + n, cap - n,
                              "#include <stdint.h>\n"
                              "#define WL0 L\"%s\"\n"
                              "#define WU0 u\"%s\"\n", w255, w511);
        for (uint32_t i = 1u; i <= 13u; i += 1u)
        {
            n += (size_t)snprintf(big + n, cap - n, "#define WL%u WL%u,WL%u\n#define WU%u WU%u,WU%u\n",
                                  i, i - 1u, i - 1u, i, i - 1u, i - 1u);
        }
        n += (size_t)snprintf(big + n, cap - n,
                              "const int* wt[] = { WL13, WL0 };\n"
                              "const uint16_t* ut[] = { WU13, WU0 };\n"
                              "int main(void)\n{\n"
                              "    for (unsigned i = 0; i < 8193u; i += 1u)\n"
                              "    {\n"
                              "        if (((uintptr_t)wt[i] & 3u) != 0u || wt[i][254] != 'w' || wt[i][255] != 0) return 1;\n"
                              "        if (((uintptr_t)ut[i] & 1u) != 0u || ut[i][510] != 'u' || ut[i][511] != 0) return 2;\n"
                              "    }\n"
                              "    return 0;\n"
                              "}\n");
        wf_dr_write(fx, "sr6591/wide.c", big);

        static const char* const names[4] = { "t", "shared", "local", "wide" };
        static const uint64_t ro_max[4] = { 1024u, 0u, 2048u, 2048u };
        static const char* const mode_tag[2] = { "cc", "opt" };
        static const char* const mode_flags[2] = { "-std=c17", "--wf-opt -O2 -std=c17" };
        for (uint32_t m = 0u; m < 2u; m += 1u)
        {
            for (uint32_t c = 0u; c < 4u; c += 1u)
            {
                char obj[128];
                char bin[128];
                snprintf(obj, sizeof(obj), "sr6591/%s_%s.o", names[c], mode_tag[m]);
                snprintf(bin, sizeof(bin), "sr6591/%s_%s", names[c], mode_tag[m]);
                if (wf_dr_need(fx, "sr6591 compile", fx->cc, "", "%s -c sr6591/%s.c -o %s", mode_flags[m], names[c], obj))
                {
                    const uint64_t ro_sz = wf_dr_elf_sec_size(wf_dr_at(fx, "%s", obj), ".rodata");
                    if (ro_sz > ro_max[c])
                    {
                        wf_fx_fail(fx, "sr6591/%s (%s): .rodata size %llu exceeds bound %llu",
                                   names[c], mode_tag[m], (unsigned long long)ro_sz, (unsigned long long)ro_max[c]);
                    }
                    if (wf_dr_need(fx, "sr6591 link", fx->clang, "", "-no-pie %s -o %s", obj, bin))
                    {
                        const int rc = wf_dr_exec(fx, wf_dr_at(fx, "%s", bin), "", NULL, NULL, "");
                        if (rc != 0)
                        {
                            wf_fx_fail(fx, "sr6591/%s (%s): binary exited %d", names[c], mode_tag[m], rc);
                        }
                    }
                }
            }
        }

        // 4. Multi-unit batch reset with a recorded header: shared header + differing per-unit main-file
        // literals at overlapping source offsets and per-unit #x stringizations must never alias across units.
        wf_dr_write(fx, "sr6591/batch/hdr.h",
                    "#ifndef SR6591_HDR_H\n#define SR6591_HDR_H\n"
                    "#define SR_HDR_LIT \"header_shared_literal\"\n"
                    "#define SR_STR(x) #x\n"
                    "static inline int sr_hdr_ok(const char* p) { return p[0] == 'h' && p[20] == 'l' && p[21] == 0; }\n"
                    "#endif\n");
        wf_dr_write(fx, "sr6591/batch/u1.c",
                    "#include \"hdr.h\"\n"
                    "#include <string.h>\n"
                    "const char* u1_s[] = { SR_HDR_LIT, \"alpha_unit_one\", SR_STR(tok_one), \"alpha_unit_one\" };\n"
                    "int main(void) { return !sr_hdr_ok(u1_s[0]) || strcmp(u1_s[1], \"alpha_unit_one\") != 0 || strcmp(u1_s[2], \"tok_one\") != 0 || strcmp(u1_s[3], \"alpha_unit_one\") != 0; }\n");
        wf_dr_write(fx, "sr6591/batch/u2.c",
                    "#include \"hdr.h\"\n"
                    "#include <string.h>\n"
                    "const char* u2_s[] = { SR_HDR_LIT, \"gamma_unit_two\", SR_STR(tok_two), \"gamma_unit_two\" };\n"
                    "int main(void) { return !sr_hdr_ok(u2_s[0]) || strcmp(u2_s[1], \"gamma_unit_two\") != 0 || strcmp(u2_s[2], \"tok_two\") != 0 || strcmp(u2_s[3], \"gamma_unit_two\") != 0; }\n");
        wf_dr_write(fx, "sr6591/batch/u3.c",
                    "#include \"hdr.h\"\n"
                    "#include <string.h>\n"
                    "const char* u3_s[] = { SR_HDR_LIT, \"omega_unit_thr\", SR_STR(tok_thr), \"omega_unit_thr\" };\n"
                    "int main(void) { return !sr_hdr_ok(u3_s[0]) || strcmp(u3_s[1], \"omega_unit_thr\") != 0 || strcmp(u3_s[2], \"tok_thr\") != 0 || strcmp(u3_s[3], \"omega_unit_thr\") != 0; }\n");
        if (wf_dr_need(fx, "sr6591 batch", fx->cc, "sr6591/batch", "-std=c17 -c --demand-stats u1.c u2.c u3.c"))
        {
            wf_dr_need_waited(fx, fx->cc, "sr6591 batch");
            for (uint32_t u = 1u; u <= 3u; u += 1u)
            {
                char obj[64];
                char bin[64];
                snprintf(obj, sizeof(obj), "sr6591/batch/u%u.o", u);
                snprintf(bin, sizeof(bin), "sr6591/batch/u%u", u);
                if (wf_dr_need(fx, "sr6591 batch link", fx->clang, "", "-no-pie %s -o %s", obj, bin))
                {
                    const int rc = wf_dr_exec(fx, wf_dr_at(fx, "%s", bin), "", NULL, NULL, "");
                    if (rc != 0)
                    {
                        wf_fx_fail(fx, "sr6591 batch u%u exited %d", u, rc);
                    }
                }
            }
        }

        // 5. Multi-tile (> 64 KiB) + macro stringification + line-spliced literal across tile fills on both drivers.
        n = 0u;
        n += (size_t)snprintf(big + n, cap - n,
                              "#include <string.h>\n"
                              "#define SR_T \"%s\"\n"
                              "#define SR_MK(x) #x\n"
                              "const char* mt_before[] = { SR_T, SR_T, SR_MK(str_a), \"spliced_\\\n"
                              "lit\", SR_T };\n", payload);
        for (uint32_t i = 0u; i < 2500u; i += 1u)
        {
            n += (size_t)snprintf(big + n, cap - n, "static const int mt_pad_%u = %u;\n", i, i);
        }
        n += (size_t)snprintf(big + n, cap - n,
                              "const char* mt_after[] = { SR_T, SR_MK(str_a), SR_MK(str_b), \"spliced_lit\", SR_T };\n"
                              "static char exp_t[] = \"%s\";\n"
                              "static char exp_a[] = \"str_a\";\n"
                              "static char exp_b[] = \"str_b\";\n"
                              "static char exp_s[] = \"spliced_lit\";\n"
                              "int main(void)\n{\n"
                              "    if (strcmp(mt_before[0], exp_t) != 0 || strcmp(mt_before[1], exp_t) != 0 || strcmp(mt_before[4], exp_t) != 0) return 1;\n"
                              "    if (strcmp(mt_before[2], exp_a) != 0 || strcmp(mt_before[3], exp_s) != 0) return 2;\n"
                              "    if (strcmp(mt_after[0], exp_t) != 0 || strcmp(mt_after[1], exp_a) != 0) return 3;\n"
                              "    if (strcmp(mt_after[2], exp_b) != 0 || strcmp(mt_after[3], exp_s) != 0) return 4;\n"
                              "    if (strcmp(mt_after[4], exp_t) != 0 || mt_before[0] == exp_t) return 5;\n"
                              "    return mt_pad_0 + mt_pad_2499 == 2499 ? 0 : 6;\n"
                              "}\n", payload);
        wf_dr_write(fx, "sr6591/multitile.c", big);
        for (uint32_t m = 0u; m < 2u; m += 1u)
        {
            char obj[64];
            char bin[64];
            snprintf(obj, sizeof(obj), "sr6591/multitile_%s.o", mode_tag[m]);
            snprintf(bin, sizeof(bin), "sr6591/multitile_%s", mode_tag[m]);
            if (wf_dr_need(fx, "sr6591 multitile", fx->cc, "", "%s -c sr6591/multitile.c -o %s", mode_flags[m], obj))
            {
                const uint64_t ro_sz = wf_dr_elf_sec_size(wf_dr_at(fx, "%s", obj), ".rodata");
                if (ro_sz > 1100u)
                {
                    wf_fx_fail(fx, "sr6591/multitile (%s): .rodata size %llu exceeds 1100 B",
                               mode_tag[m], (unsigned long long)ro_sz);
                }
                if (wf_dr_need(fx, "sr6591 multitile link", fx->clang, "", "-no-pie %s -o %s", obj, bin))
                {
                    const int rc = wf_dr_exec(fx, wf_dr_at(fx, "%s", bin), "", NULL, NULL, "");
                    if (rc != 0)
                    {
                        wf_fx_fail(fx, "sr6591/multitile (%s): exited %d", mode_tag[m], rc);
                    }
                }
            }
        }
        free(big);
    }
}

static void wf_dr_fi_check_run(WfFx* fx, const char* what, const char* obj, const char* bin)
{
    if (wf_dr_need(fx, what, fx->clang, "", "-no-pie %s -o %s", obj, bin))
    {
        char none[1] = "";
        const int rc = wf_dr_exec(fx, wf_dr_at(fx, "%s", bin), "", NULL, NULL, none);
        if (rc != 0)
        {
            wf_fx_fail(fx, "%s: binary %s exited %d", what, bin, rc);
        }
    }
}

// Primary #6798 reproducer across ISO and GNU modes, plus include hierarchy, -include, symlinks and mtime.
static void wf_dr_fi_includes(WfFx* fx, const char* opt_driver)
{
    static const char* const env_utc[2] = { "SOURCE_DATE_EPOCH", "TZ=UTC" };
    static const char* const stds[4] = { "-std=c99", "-std=c11", "-std=c17", "-std=gnu17" };
    static const char* const modes[4] = { "clang", "cc", "opt_list", "opt_strict" };
    const char* const progs[4] = { fx->clang, fx->cc, opt_driver, opt_driver };
    static const char* const pflags[4] = { "", "", "-O2 --opt-list --opt-verify", "-O2 --opt-strict --opt-verify" };
    wf_dr_write(fx, "fi6798/pp_small.c",
                "_Static_assert(sizeof(__FILE_NAME__) == sizeof(\"pp_small.c\"), \"basename\");\n"
                "_Static_assert(__INCLUDE_LEVEL__ == 0, \"primary file\");\n"
                "_Static_assert(sizeof(__TIMESTAMP__) == 25, \"24 byte timestamp plus terminator\");\n"
                "int main(void) { return 0; }\n");
    for (uint32_t s = 0u; s < 4u; s += 1u)
    {
        for (uint32_t m = 0u; m < 4u; m += 1u)
        {
            char obj[96], bin[96], lbl[128];
            snprintf(obj, sizeof(obj), "fi6798/pp_%u_%s.o", s, modes[m]);
            snprintf(bin, sizeof(bin), "fi6798/pp_%u_%s", s, modes[m]);
            snprintf(lbl, sizeof(lbl), "fi6798 pp_small %s %s", stds[s], modes[m]);
            if (wf_dr_need_env(fx, lbl, progs[m], "", env_utc, 2u, "%s %s -c fi6798/pp_small.c -o %s", pflags[m], stds[s], obj))
            {
                wf_dr_fi_check_run(fx, lbl, obj, bin);
            }
        }
    }
    wf_dr_need_env(fx, "fi6798 pp_small buster-wf", fx->extra, "", env_utc, 2u, "-std=gnu17 -c fi6798/pp_small.c -o fi6798/pp_wf.o");
    // Exact reproducer compiled as bare basename "pp_small.c" (no directory prefix) in cc and opt.
    for (uint32_t m = 1u; m < 4u; m += 1u)
    {
        char obj[64], lbl[128];
        snprintf(obj, sizeof(obj), "pp_bare_%s.o", modes[m]);
        snprintf(lbl, sizeof(lbl), "fi6798 bare pp_small.c %s", modes[m]);
        wf_dr_need_env(fx, lbl, progs[m], "fi6798", env_utc, 2u, "%s -std=gnu17 -c pp_small.c -o %s", pflags[m], obj);
    }

    static const WfDrFile files[] = {
        { "fi6798/pre_sub.h",
          "static const int fi_pre_sub_lvl = __INCLUDE_LEVEL__;\n"
          "static const char fi_pre_sub_fn[] = __FILE_NAME__;\n"
          "static const char fi_pre_sub_ts[] = __TIMESTAMP__;\n" },
        { "fi6798/pre1.h",
          "static const int fi_pre1_lvl = __INCLUDE_LEVEL__;\n"
          "static const char fi_pre1_fn[] = __FILE_NAME__;\n"
          "static const char fi_pre1_ts[] = __TIMESTAMP__;\n"
          "#include \"pre_sub.h\"\n" },
        { "fi6798/pre2.h",
          "static const int fi_pre2_lvl = __INCLUDE_LEVEL__;\n"
          "static const char fi_pre2_fn[] = __FILE_NAME__;\n"
          "static const char fi_pre2_ts[] = __TIMESTAMP__;\n" },
        { "fi6798/sys2/b.h",
          "static const int fi_b2_lvl = __INCLUDE_LEVEL__;\n"
          "static const char fi_b2_fn[] = __FILE_NAME__;\n"
          "static const char fi_b2_ts[] = __TIMESTAMP__;\n" },
        { "fi6798/sys/b.h",
          "static const int fi_b1_lvl = __INCLUDE_LEVEL__;\n"
          "static const char fi_b1_fn[] = __FILE_NAME__;\n"
          "static const char fi_b1_ts[] = __TIMESTAMP__;\n"
          "#include_next <b.h>\n"
          "static const int fi_b1_after = __INCLUDE_LEVEL__;\n" },
        { "fi6798/inc/a.h",
          "static const int fi_a_lvl = __INCLUDE_LEVEL__;\n"
          "static const char fi_a_fn[] = __FILE_NAME__;\n"
          "static const char fi_a_ts[] = __TIMESTAMP__;\n"
          "#include <b.h>\n"
          "static const int fi_a_after = __INCLUDE_LEVEL__;\n" },
        { "fi6798/inc/real_target.h",
          "static const int fi_sym_lvl = __INCLUDE_LEVEL__;\n"
          "static const char fi_sym_fn[] = __FILE_NAME__;\n"
          "static const char fi_sym_ts[] = __TIMESTAMP__;\n" },
        { "fi6798/sub/unit.c",
          "#include \"../inc/a.h\"\n"
          "#include \"../alias.h\"\n"
          "static int eq(const char* a, const char* b)\n"
          "{\n"
          "    unsigned i = 0;\n"
          "    while (a[i] != 0 && a[i] == b[i]) { i += 1; }\n"
          "    return a[i] == b[i];\n"
          "}\n"
          "int main(void)\n"
          "{\n"
          "    if (fi_pre1_lvl != 1 || fi_pre_sub_lvl != 2 || fi_pre2_lvl != 1) return 1;\n"
          "    if (fi_a_lvl != 1 || fi_b1_lvl != 2 || fi_b2_lvl != 3 || fi_b1_after != 2 || fi_a_after != 1) return 2;\n"
          "    if (fi_sym_lvl != 1 || __INCLUDE_LEVEL__ != 0) return 3;\n"
          "    if (!eq(fi_pre1_fn, \"pre1.h\") || !eq(fi_pre_sub_fn, \"pre_sub.h\") || !eq(fi_pre2_fn, \"pre2.h\")) return 4;\n"
          "    if (!eq(fi_a_fn, \"a.h\") || !eq(fi_b1_fn, \"b.h\") || !eq(fi_b2_fn, \"b.h\") || !eq(fi_sym_fn, \"alias.h\")) return 5;\n"
          "    if (!eq(__FILE_NAME__, \"unit.c\") || !eq(__FILE__, \"fi6798/sub/unit.c\") || !eq(__BASE_FILE__, \"fi6798/sub/unit.c\")) return 6;\n"
          "    if (!eq(fi_pre_sub_ts, \"Tue Nov 14 22:20:00 2023\") || !eq(fi_pre1_ts, \"Tue Nov 14 22:21:40 2023\")) return 7;\n"
          "    if (!eq(fi_pre2_ts, \"Tue Nov 14 22:23:20 2023\") || !eq(fi_a_ts, \"Tue Nov 14 22:15:00 2023\")) return 8;\n"
          "    if (!eq(fi_b1_ts, \"Tue Nov 14 22:16:40 2023\") || !eq(fi_b2_ts, \"Tue Nov 14 22:18:20 2023\")) return 9;\n"
          "    if (!eq(fi_sym_ts, \"Tue Nov 14 22:25:00 2023\") || !eq(__TIMESTAMP__, \"Tue Nov 14 22:26:40 2023\")) return 10;\n"
          "    return 0;\n"
          "}\n" },
    };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_fx_need(fx, symlink("inc/real_target.h", wf_dr_at(fx, "fi6798/alias.h")) == 0 ? 0 : 1, "fi6798 alias.h symlink");
    wf_dr_set_mtime(fx, "fi6798/inc/a.h", 1700000100);
    wf_dr_set_mtime(fx, "fi6798/sys/b.h", 1700000200);
    wf_dr_set_mtime(fx, "fi6798/sys2/b.h", 1700000300);
    wf_dr_set_mtime(fx, "fi6798/pre_sub.h", 1700000400);
    wf_dr_set_mtime(fx, "fi6798/pre1.h", 1700000500);
    wf_dr_set_mtime(fx, "fi6798/pre2.h", 1700000600);
    wf_dr_set_mtime(fx, "fi6798/inc/real_target.h", 1700000700);
    wf_dr_set_mtime(fx, "fi6798/sub/unit.c", 1700000800);
    for (uint32_t m = 0u; m < 4u; m += 1u)
    {
        char obj[96], bin[96], lbl[128];
        snprintf(obj, sizeof(obj), "fi6798/inc_%s.o", modes[m]);
        snprintf(bin, sizeof(bin), "fi6798/inc_%s", modes[m]);
        snprintf(lbl, sizeof(lbl), "fi6798 includes %s", modes[m]);
        if (wf_dr_need_env(fx, lbl, progs[m], "", env_utc, 2u,
                           "%s -std=gnu17 -Ifi6798/sys -Ifi6798/sys2 -include fi6798/pre1.h -include fi6798/pre2.h -c fi6798/sub/unit.c -o %s",
                           pflags[m], obj))
        {
            wf_dr_fi_check_run(fx, lbl, obj, bin);
        }
    }
}

// #line vs GNU line markers (# N "file" [flags]), nested includes inside markers, and basename edge cases.
static void wf_dr_fi_lines(WfFx* fx, const char* opt_driver)
{
    static const char* const env_utc[2] = { "SOURCE_DATE_EPOCH", "TZ=UTC" };
    static const char* const modes[4] = { "clang", "cc", "opt_list", "opt_strict" };
    const char* const progs[4] = { fx->clang, fx->cc, opt_driver, opt_driver };
    static const char* const pflags[4] = { "", "", "-O2 --opt-list --opt-verify", "-O2 --opt-strict --opt-verify" };
    static const WfDrFile files[] = {
        { "fi6798/lm_sub.h",
          "static const int lm_sub_enter = __INCLUDE_LEVEL__;\n"
          "static const char lm_sub_ts[] = __TIMESTAMP__;\n"
          "# 5 \"unclosed_inner.h\" 1\n"
          "static const int lm_sub_inner = __INCLUDE_LEVEL__;\n"
          "static const char lm_sub_inner_fn[] = __FILE_NAME__;\n" },
        { "fi6798/lm_test.c",
          "static int eq(const char* a, const char* b)\n"
          "{\n"
          "    unsigned i = 0;\n"
          "    while (a[i] != 0 && a[i] == b[i]) { i += 1; }\n"
          "    return a[i] == b[i];\n"
          "}\n"
          "#line 42 \"virtual/dir/remapped.c\"\n"
          "static const char f_remap[] = __FILE__;\n"
          "static const char fn_remap[] = __FILE_NAME__;\n"
          "static const int lvl_remap = __INCLUDE_LEVEL__;\n"
          "static const char ts_remap[] = __TIMESTAMP__;\n"
          "#line 50 \"no_slash.c\"\n"
          "static const char fn_noslash[] = __FILE_NAME__;\n"
          "#line 51 \"a/b/\\\"q\\\".c\"\n"
          "static const char fn_quote[] = __FILE_NAME__;\n"
          "#line 52 \"a\\\\b/c\\\\d.c\"\n"
          "static const char fn_bs1[] = __FILE_NAME__;\n"
          "#line 53 \"a\\\\b\\\\c.c\"\n"
          "static const char fn_bs2[] = __FILE_NAME__;\n"
          "#line 54 \"\"\n"
          "static const char fn_empty[] = __FILE_NAME__;\n"
          "#line 55 \"///triple\"\n"
          "static const char fn_triple[] = __FILE_NAME__;\n"
          "# 10 \"dir/enter1.h\" 1\n"
          "static const int lvl_m1 = __INCLUDE_LEVEL__;\n"
          "static const char fn_m1[] = __FILE_NAME__;\n"
          "static const char ts_m1[] = __TIMESTAMP__;\n"
          "# 20 \"dir/enter2.h\" 1 3 4\n"
          "static const int lvl_m2 = __INCLUDE_LEVEL__;\n"
          "static const char fn_m2[] = __FILE_NAME__;\n"
          "#include \"lm_sub.h\"\n"
          "static const int lvl_after_sub = __INCLUDE_LEVEL__;\n"
          "# 30 \"dir/enter1.h\" 2 3\n"
          "static const int lvl_pop1 = __INCLUDE_LEVEL__;\n"
          "# 40 \"lm_test.c\" 2\n"
          "static const int lvl_pop0 = __INCLUDE_LEVEL__;\n"
          "#line 50 \"iso_extra.c\" 1\n"
          "static const int lvl_iso = __INCLUDE_LEVEL__;\n"
          "int main(void)\n"
          "{\n"
          "    if (!eq(f_remap, \"virtual/dir/remapped.c\") || !eq(fn_remap, \"remapped.c\") || lvl_remap != 0) return 1;\n"
          "    if (!eq(ts_remap, \"Tue Nov 14 22:30:00 2023\") || !eq(ts_m1, \"Tue Nov 14 22:30:00 2023\")) return 2;\n"
          "    if (!eq(fn_noslash, \"no_slash.c\") || !eq(fn_quote, \"\\\"q\\\".c\")) return 3;\n"
          "    if (!eq(fn_bs1, \"c\\\\d.c\") || !eq(fn_bs2, \"a\\\\b\\\\c.c\")) return 4;\n"
          "    if (!eq(fn_empty, \"\") || !eq(fn_triple, \"triple\")) return 5;\n"
          "    if (lvl_m1 != 1 || !eq(fn_m1, \"enter1.h\") || lvl_m2 != 2 || !eq(fn_m2, \"enter2.h\")) return 6;\n"
          "    if (lm_sub_enter != 3 || lm_sub_inner != 4 || !eq(lm_sub_inner_fn, \"unclosed_inner.h\")) return 7;\n"
          "    if (!eq(lm_sub_ts, \"Tue Nov 14 22:28:20 2023\") || lvl_after_sub != 2) return 8;\n"
          "    if (lvl_pop1 != 1 || lvl_pop0 != 0 || lvl_iso != 0) return 9;\n"
          "    return 0;\n"
          "}\n" },
        // Trailing-slash synthetic #line path matches GCC and C++ ("", not clang's ".").
        { "fi6798/lm_slash.c",
          "#line 10 \"a/b/\"\n"
          "_Static_assert(sizeof(__FILE_NAME__) == 1, \"trailing slash yields empty basename\");\n"
          "int main(void) { return __FILE_NAME__[0] != 0; }\n" },
    };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_set_mtime(fx, "fi6798/lm_sub.h", 1700000900);
    wf_dr_set_mtime(fx, "fi6798/lm_test.c", 1700001000);
    for (uint32_t m = 0u; m < 4u; m += 1u)
    {
        char obj[96], bin[96], lbl[128];
        snprintf(obj, sizeof(obj), "fi6798/lm_%s.o", modes[m]);
        snprintf(bin, sizeof(bin), "fi6798/lm_%s", modes[m]);
        snprintf(lbl, sizeof(lbl), "fi6798 line markers %s", modes[m]);
        if (wf_dr_need_env(fx, lbl, progs[m], "", env_utc, 2u, "%s -std=gnu17 -w -c fi6798/lm_test.c -o %s", pflags[m], obj))
        {
            wf_dr_fi_check_run(fx, lbl, obj, bin);
        }
    }
    for (uint32_t m = 1u; m < 4u; m += 1u)
    {
        char obj[96], bin[96], lbl[128];
        snprintf(obj, sizeof(obj), "fi6798/lms_%s.o", modes[m]);
        snprintf(bin, sizeof(bin), "fi6798/lms_%s", modes[m]);
        snprintf(lbl, sizeof(lbl), "fi6798 trailing slash %s", modes[m]);
        if (wf_dr_need_env(fx, lbl, progs[m], "", env_utc, 2u, "%s -std=gnu17 -c fi6798/lm_slash.c -o %s", pflags[m], obj))
        {
            wf_dr_fi_check_run(fx, lbl, obj, bin);
        }
    }
}

// Macro rescans, stringizing, pasting, defined/#ifdef, #undef/#define, push/pop_macro, and -U/-D overrides.
static void wf_dr_fi_rescan(WfFx* fx, const char* opt_driver)
{
    static const char* const env_utc[2] = { "SOURCE_DATE_EPOCH", "TZ=UTC" };
    static const char* const modes[4] = { "clang", "cc", "opt_list", "opt_strict" };
    const char* const progs[4] = { fx->clang, fx->cc, opt_driver, opt_driver };
    static const char* const pflags[4] = { "", "", "-O2 --opt-list --opt-verify", "-O2 --opt-strict --opt-verify" };
    static const WfDrFile files[] = {
        { "fi6798/rescan_h.h",
          "#define CALL_FN __FILE_NAME__\n"
          "#define CALL_LVL __INCLUDE_LEVEL__\n"
          "#define CALL_TS __TIMESTAMP__\n"
          "#define STR(x) #x\n"
          "#define XSTR(x) STR(x)\n"
          "#define CAT(a, b) a##b\n"
          "#define XCAT(a, b) CAT(a, b)\n"
          "static const char h_main_fn[] = MAIN_FN;\n"
          "static const int h_main_lvl = MAIN_LVL;\n"
          "static const char h_xstr_lvl[] = XSTR(__INCLUDE_LEVEL__);\n"
          "static int XCAT(hdr_lvl_, __INCLUDE_LEVEL__) = 11;\n" },
        { "fi6798/rescan.c",
          "#define MAIN_FN __FILE_NAME__\n"
          "#define MAIN_LVL __INCLUDE_LEVEL__\n"
          "#include \"rescan_h.h\"\n"
          "#if !defined(__FILE_NAME__) || !defined(__INCLUDE_LEVEL__) || !defined(__TIMESTAMP__)\n"
          "#error missing dynamic predefines\n"
          "#endif\n"
          "#if __INCLUDE_LEVEL__ != 0 || (0 && __INCLUDE_LEVEL__)\n"
          "#error wrong include level in #if\n"
          "#endif\n"
          "static int XCAT(main_lvl_, __INCLUDE_LEVEL__) = 22;\n"
          "static const char cat_lit[] = \"P:\" __FILE_NAME__ \":\" __TIMESTAMP__;\n"
          "#pragma push_macro(\"__INCLUDE_LEVEL__\")\n"
          "#undef __INCLUDE_LEVEL__\n"
          "#ifdef __INCLUDE_LEVEL__\n"
          "#error __INCLUDE_LEVEL__ still defined after #undef\n"
          "#endif\n"
          "#define __INCLUDE_LEVEL__ 99\n"
          "static const int ov_lvl = __INCLUDE_LEVEL__;\n"
          "#pragma pop_macro(\"__INCLUDE_LEVEL__\")\n"
          "static const int restored_lvl = __INCLUDE_LEVEL__;\n"
          "static int eq(const char* a, const char* b)\n"
          "{\n"
          "    unsigned i = 0;\n"
          "    while (a[i] != 0 && a[i] == b[i]) { i += 1; }\n"
          "    return a[i] == b[i];\n"
          "}\n"
          "int main(void)\n"
          "{\n"
          "    if (!eq(CALL_FN, \"rescan.c\") || CALL_LVL != 0 || !eq(CALL_TS, \"Tue Nov 14 22:13:20 2023\")) return 1;\n"
          "    if (!eq(h_main_fn, \"rescan_h.h\") || h_main_lvl != 1 || !eq(h_xstr_lvl, \"1\")) return 2;\n"
          "    if (!eq(STR(__INCLUDE_LEVEL__), \"__INCLUDE_LEVEL__\") || !eq(XSTR(__INCLUDE_LEVEL__), \"0\")) return 3;\n"
          "    if (!eq(XSTR(__FILE_NAME__), \"\\\"rescan.c\\\"\")) return 4;\n"
          "    if (hdr_lvl_1 != 11 || main_lvl_0 != 22 || ov_lvl != 99 || restored_lvl != 0) return 5;\n"
          "    if (!eq(cat_lit, \"P:rescan.c:Tue Nov 14 22:13:20 2023\")) return 6;\n"
          "    return 0;\n"
          "}\n" },
        { "fi6798/cli_undef.c",
          "#if defined(__FILE_NAME__) || defined(__INCLUDE_LEVEL__) || defined(__TIMESTAMP__)\n"
          "#error expected -U to undefine macros\n"
          "#endif\n"
          "int main(void) { return 0; }\n" },
        { "fi6798/cli_def.c",
          "static int eq(const char* a, const char* b)\n"
          "{\n"
          "    unsigned i = 0;\n"
          "    while (a[i] != 0 && a[i] == b[i]) { i += 1; }\n"
          "    return a[i] == b[i];\n"
          "}\n"
          "int main(void)\n"
          "{\n"
          "    return !(eq(__FILE_NAME__, \"ov.c\") && __INCLUDE_LEVEL__ == 77 && eq(__TIMESTAMP__, \"custom_ts\"));\n"
          "}\n" },
    };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_set_mtime(fx, "fi6798/rescan.c", 1700000000);
    wf_dr_set_mtime(fx, "fi6798/rescan_h.h", 1700000100);
    for (uint32_t m = 0u; m < 4u; m += 1u)
    {
        char obj[96], bin[96], lbl[128];
        snprintf(obj, sizeof(obj), "fi6798/res_%s.o", modes[m]);
        snprintf(bin, sizeof(bin), "fi6798/res_%s", modes[m]);
        snprintf(lbl, sizeof(lbl), "fi6798 rescan %s", modes[m]);
        if (wf_dr_need_env(fx, lbl, progs[m], "", env_utc, 2u, "%s -std=gnu17 -w -c fi6798/rescan.c -o %s", pflags[m], obj))
        {
            wf_dr_fi_check_run(fx, lbl, obj, bin);
        }
        snprintf(obj, sizeof(obj), "fi6798/u_%s.o", modes[m]);
        wf_dr_need_env(fx, "fi6798 -U", progs[m], "", env_utc, 2u,
                       "%s -std=gnu17 -w -U__FILE_NAME__ -U__INCLUDE_LEVEL__ -U__TIMESTAMP__ -c fi6798/cli_undef.c -o %s",
                       pflags[m], obj);
        snprintf(obj, sizeof(obj), "fi6798/d_%s.o", modes[m]);
        snprintf(bin, sizeof(bin), "fi6798/d_%s", modes[m]);
        if (wf_dr_need_env(fx, "fi6798 -D", progs[m], "", env_utc, 2u,
                           "%s -std=gnu17 -w '-D__FILE_NAME__=\"ov.c\"' -D__INCLUDE_LEVEL__=77 '-D__TIMESTAMP__=\"custom_ts\"' -c fi6798/cli_def.c -o %s",
                           pflags[m], obj))
        {
            wf_dr_fi_check_run(fx, "fi6798 -D run", obj, bin);
        }
    }
}

// Deterministic SOURCE_DATE_EPOCH (UTC across TZ values, bounds, leading zeros) and local TZ mtime formatting.
static void wf_dr_fi_time(WfFx* fx, const char* opt_driver)
{
    static const char* const modes[4] = { "clang", "cc", "opt_list", "opt_strict" };
    const char* const progs[4] = { fx->clang, fx->cc, opt_driver, opt_driver };
    static const char* const pflags[4] = { "", "", "-O2 --opt-list --opt-verify", "-O2 --opt-strict --opt-verify" };
    typedef struct WfFiTimeCase WfFiTimeCase;
    struct WfFiTimeCase
    {
        const char* tag;
        const char* env_sde;
        const char* env_tz;
        const char* want_ts;
        const char* want_date;
        const char* want_time;
    };
    static const WfFiTimeCase cases[] = {
        { "sde0_utc", "SOURCE_DATE_EPOCH=0", "TZ=UTC", "Thu Jan  1 00:00:00 1970", "Jan  1 1970", "00:00:00" },
        { "sde0_p9", "SOURCE_DATE_EPOCH=0", "TZ=UTC-9", "Thu Jan  1 00:00:00 1970", "Jan  1 1970", "00:00:00" },
        { "sde0_m5", "SOURCE_DATE_EPOCH=0", "TZ=UTC+5", "Thu Jan  1 00:00:00 1970", "Jan  1 1970", "00:00:00" },
        { "sde_mid", "SOURCE_DATE_EPOCH=1700000000", "TZ=UTC-9", "Tue Nov 14 22:13:20 2023", "Nov 14 2023", "22:13:20" },
        { "sde_lz", "SOURCE_DATE_EPOCH=001700000000", "TZ=UTC+5", "Tue Nov 14 22:13:20 2023", "Nov 14 2023", "22:13:20" },
        { "sde_max", "SOURCE_DATE_EPOCH=253402300799", "TZ=UTC+5", "Fri Dec 31 23:59:59 9999", "Dec 31 9999", "23:59:59" },
        { "tz_utc", "SOURCE_DATE_EPOCH", "TZ=UTC", "Tue Nov 14 22:13:20 2023", NULL, NULL },
        { "tz_p9", "SOURCE_DATE_EPOCH", "TZ=UTC-9", "Wed Nov 15 07:13:20 2023", NULL, NULL },
        { "tz_m5", "SOURCE_DATE_EPOCH", "TZ=UTC+5", "Tue Nov 14 17:13:20 2023", NULL, NULL },
    };
    wf_dr_write(fx, "fi6798/time_unit.c",
                "static int eq(const char* a, const char* b)\n"
                "{\n"
                "    unsigned i = 0;\n"
                "    while (a[i] != 0 && a[i] == b[i]) { i += 1; }\n"
                "    return a[i] == b[i];\n"
                "}\n"
                "int main(void)\n"
                "{\n"
                "    if (!eq(__TIMESTAMP__, WANT_TS)) return 1;\n"
                "#ifdef WANT_DATE\n"
                "    if (!eq(__DATE__, WANT_DATE) || !eq(__TIME__, WANT_TIME)) return 2;\n"
                "#endif\n"
                "    return 0;\n"
                "}\n");
    wf_dr_set_mtime(fx, "fi6798/time_unit.c", 1700000000);
    for (uint32_t c = 0u; c < BUSTER_WF_FX_COUNT(cases); c += 1u)
    {
        const WfFiTimeCase* const tc = &cases[c];
        const char* const env[2] = { tc->env_sde, tc->env_tz };
        for (uint32_t m = 0u; m < 4u; m += 1u)
        {
            char obj[96], bin[96], lbl[128];
            snprintf(obj, sizeof(obj), "fi6798/tm_%s_%s.o", tc->tag, modes[m]);
            snprintf(bin, sizeof(bin), "fi6798/tm_%s_%s", tc->tag, modes[m]);
            snprintf(lbl, sizeof(lbl), "fi6798 time %s %s", tc->tag, modes[m]);
            bool ok;
            if (tc->want_date != NULL)
            {
                ok = wf_dr_need_env(fx, lbl, progs[m], "", env, 2u,
                                    "%s -std=gnu17 '-DWANT_TS=\"%s\"' '-DWANT_DATE=\"%s\"' '-DWANT_TIME=\"%s\"' -c fi6798/time_unit.c -o %s",
                                    pflags[m], tc->want_ts, tc->want_date, tc->want_time, obj);
            }
            else
            {
                ok = wf_dr_need_env(fx, lbl, progs[m], "", env, 2u,
                                    "%s -std=gnu17 '-DWANT_TS=\"%s\"' -c fi6798/time_unit.c -o %s",
                                    pflags[m], tc->want_ts, obj);
            }
            if (ok)
            {
                wf_dr_fi_check_run(fx, lbl, obj, bin);
            }
        }
    }
}

// Cache isolation: shared and dynamic headers, conditional headers, same-basename & mtime mutation.
static void wf_dr_fi_caches(WfFx* fx, const char* opt_driver)
{
    static const char* const env_utc[2] = { "SOURCE_DATE_EPOCH", "TZ=UTC" };
    const char* const progs[3] = { fx->cc, opt_driver, fx->extra };
    static const char* const pflags[3] = { "-std=gnu17", "-O2 --opt-verify -std=gnu17", "-std=gnu17" };
    static const char* const tags[3] = { "cc", "opt", "wf" };
    static const WfDrFile files[] = {
        { "fi6798/pre_batch/common.h",
          "#ifndef FI_COMMON_H\n#define FI_COMMON_H\n"
          "#define PRE_FN __FILE_NAME__\n"
          "#define PRE_LVL __INCLUDE_LEVEL__\n"
          "#define PRE_TS __TIMESTAMP__\n"
          "static inline int eq(const char* a, const char* b)\n"
          "{\n"
          "    unsigned i = 0;\n"
          "    while (a[i] != 0 && a[i] == b[i]) { i += 1; }\n"
          "    return a[i] == b[i];\n"
          "}\n"
          "#endif\n" },
        { "fi6798/pre_batch/depth_probe.h",
          "__INCLUDE_LEVEL__\n" },
        { "fi6798/pre_batch/depth_wrap.h",
          "#include \"depth_probe.h\"\n" },
        { "fi6798/pre_batch/u1.c",
          "#include \"common.h\"\n"
          "static const int d1 = \n#include \"depth_probe.h\"\n;\n"
          "static const int d2 = \n#include \"depth_wrap.h\"\n;\n"
          "int main(void) { return !(d1 == 1 && d2 == 2 && eq(PRE_FN, \"u1.c\") && eq(__BASE_FILE__, \"u1.c\") && PRE_LVL == 0 && eq(PRE_TS, \"Tue Nov 14 22:13:20 2023\")); }\n"
          "# 10 \"leaked.h\" 1\n"
          "#line 99 \"leaked_name.c\"\n" },
        { "fi6798/pre_batch/u2.c",
          "#include \"common.h\"\n"
          "static const int d1 = \n#include \"depth_probe.h\"\n;\n"
          "static const int d2 = \n#include \"depth_wrap.h\"\n;\n"
          "int main(void) { return !(d1 == 1 && d2 == 2 && eq(PRE_FN, \"u2.c\") && eq(__BASE_FILE__, \"u2.c\") && PRE_LVL == 0 && eq(PRE_TS, \"Tue Nov 14 22:15:00 2023\")); }\n"
          "# 20 \"leaked2.h\" 1\n" },
        { "fi6798/pre_batch/u3.c",
          "#include \"common.h\"\n"
          "static const int d1 = \n#include \"depth_probe.h\"\n;\n"
          "static const int d2 = \n#include \"depth_wrap.h\"\n;\n"
          "int main(void) { return !(d1 == 1 && d2 == 2 && eq(PRE_FN, \"u3.c\") && eq(__BASE_FILE__, \"u3.c\") && PRE_LVL == 0 && eq(PRE_TS, \"Tue Nov 14 22:16:40 2023\")); }\n" },
        { "fi6798/pre_batch/sde1.c",
          "#include \"common.h\"\n"
          "int main(void) { return !(eq(PRE_FN, \"sde1.c\") && PRE_LVL == 0 && eq(PRE_TS, \"Tue Nov 14 22:21:40 2023\") && eq(__DATE__, \"Nov 14 2023\") && eq(__TIME__, \"22:21:40\")); }\n" },
        { "fi6798/pre_batch/sde2.c",
          "#include \"common.h\"\n"
          "int main(void) { return !(eq(PRE_FN, \"sde2.c\") && PRE_LVL == 0 && eq(PRE_TS, \"Tue Nov 14 22:21:40 2023\") && eq(__DATE__, \"Nov 14 2023\") && eq(__TIME__, \"22:21:40\")); }\n" },
        { "fi6798/pre_batch/sde3.c",
          "#include \"common.h\"\n"
          "int main(void) { return !(eq(PRE_FN, \"sde3.c\") && PRE_LVL == 0 && eq(PRE_TS, \"Tue Nov 14 22:21:40 2023\") && eq(__DATE__, \"Nov 14 2023\") && eq(__TIME__, \"22:21:40\")); }\n" },
        { "fi6798/dyn_batch/dyn.h",
          "static const int dyn_lvl = __INCLUDE_LEVEL__;\n"
          "static const char dyn_fn[] = __FILE_NAME__;\n"
          "static const char dyn_ts[] = __TIMESTAMP__;\n"
          "static inline int dyn_eq(const char* a, const char* b)\n"
          "{\n"
          "    unsigned i = 0;\n"
          "    while (a[i] != 0 && a[i] == b[i]) { i += 1; }\n"
          "    return a[i] == b[i];\n"
          "}\n" },
        { "fi6798/dyn_batch/wrap.h", "#include \"dyn.h\"\n" },
        { "fi6798/dyn_batch/a.c",
          "#include \"dyn.h\"\n"
          "int main(void) { return !(dyn_lvl == 1 && dyn_eq(dyn_fn, \"dyn.h\") && dyn_eq(dyn_ts, \"Tue Nov 14 22:15:00 2023\")); }\n" },
        { "fi6798/dyn_batch/b.c",
          "#include \"wrap.h\"\n"
          "int main(void) { return !(dyn_lvl == 2 && dyn_eq(dyn_fn, \"dyn.h\") && dyn_eq(dyn_ts, \"Tue Nov 14 22:15:00 2023\")); }\n" },
        { "fi6798/dyn_batch/a2.c",
          "#include \"dyn.h\"\n"
          "int main(void) { return !(dyn_lvl == 1 && dyn_eq(dyn_fn, \"dyn.h\") && dyn_eq(dyn_ts, \"Tue Nov 14 22:15:00 2023\")); }\n" },
        { "fi6798/cond_batch/cond.h",
          "#ifndef FI_COND_ONCE\n#define FI_COND_ONCE\n"
          "#ifdef __FILE_NAME__\n"
          "#if __INCLUDE_LEVEL__ == 1\n"
          "#define FI_COND_RES 1\n"
          "#else\n"
          "#define FI_COND_RES 2\n"
          "#endif\n"
          "#else\n"
          "#define FI_COND_RES 3\n"
          "#endif\n"
          "#endif\n" },
        { "fi6798/cond_batch/wrap.h", "#include \"cond.h\"\n" },
        { "fi6798/cond_batch/c1.c", "#include \"cond.h\"\nint main(void) { return FI_COND_RES != 1; }\n" },
        { "fi6798/cond_batch/c2.c", "#include \"wrap.h\"\nint main(void) { return FI_COND_RES != 2; }\n" },
        { "fi6798/cond_batch/c3.c", "#undef __FILE_NAME__\n#include \"cond.h\"\nint main(void) { return FI_COND_RES != 3; }\n" },
        { "fi6798/same1/dup.c",
          "#include <common.h>\n"
          "int main(void) { return !(eq(PRE_FN, \"dup.c\") && eq(__FILE__, \"fi6798/same1/dup.c\") && eq(PRE_TS, \"Tue Nov 14 22:13:20 2023\")); }\n" },
        { "fi6798/same2/dup.c",
          "#include <common.h>\n"
          "int main(void) { return !(eq(PRE_FN, \"dup.c\") && eq(__FILE__, \"fi6798/same2/dup.c\") && eq(PRE_TS, \"Tue Nov 14 22:15:00 2023\")); }\n" },
        { "fi6798/same3/dup.c",
          "#include <common.h>\n"
          "int main(void) { return !(eq(PRE_FN, \"dup.c\") && eq(__FILE__, \"fi6798/same3/dup.c\") && eq(PRE_TS, \"Tue Nov 14 22:16:40 2023\")); }\n" },
        { "fi6798/same_mut.c",
          "static int eq(const char* a, const char* b)\n"
          "{\n"
          "    unsigned i = 0;\n"
          "    while (a[i] != 0 && a[i] == b[i]) { i += 1; }\n"
          "    return a[i] == b[i];\n"
          "}\n"
          "int main(void) { return !(eq(__FILE_NAME__, \"same_mut.c\") && eq(__TIMESTAMP__, WANT_TS)); }\n" },
        { "fi6798/same.manifest",
          "#buster-wf-manifest-v1\n"
          "job s1\nsrc fi6798/same1/dup.c\nobj fi6798/mf_s1.o\ndep fi6798/mf_s1.d\ntarget fi6798/mf_s1.o\n\n"
          "job s2\nsrc fi6798/same2/dup.c\nobj fi6798/mf_s2.o\ndep fi6798/mf_s2.d\ntarget fi6798/mf_s2.o\n\n"
          "job s3\nsrc fi6798/same3/dup.c\nobj fi6798/mf_s3.o\ndep fi6798/mf_s3.d\ntarget fi6798/mf_s3.o\n" },
    };
    wf_dr_write_files(fx, files, BUSTER_WF_FX_COUNT(files));
    wf_dr_set_mtime(fx, "fi6798/pre_batch/u1.c", 1700000000);
    wf_dr_set_mtime(fx, "fi6798/pre_batch/u2.c", 1700000100);
    wf_dr_set_mtime(fx, "fi6798/pre_batch/u3.c", 1700000200);
    wf_dr_set_mtime(fx, "fi6798/pre_batch/sde1.c", 1700000000);
    wf_dr_set_mtime(fx, "fi6798/pre_batch/sde2.c", 1700000100);
    wf_dr_set_mtime(fx, "fi6798/pre_batch/sde3.c", 1700000200);
    wf_dr_set_mtime(fx, "fi6798/dyn_batch/dyn.h", 1700000100);
    wf_dr_set_mtime(fx, "fi6798/same2/dup.c", 1700000100);
    static const char* const env_sde[2] = { "SOURCE_DATE_EPOCH=1700000500", "TZ=UTC-9" };
    for (uint32_t d = 0u; d < 3u; d += 1u)
    {
        if (wf_dr_need_env(fx, "fi6798 shared header batch", progs[d], "fi6798/pre_batch", env_utc, 2u,
                           "%s -c u1.c u2.c u3.c", pflags[d]))
        {
            for (uint32_t u = 1u; u <= 3u; u += 1u)
            {
                char obj[64], bin[64];
                snprintf(obj, sizeof(obj), "fi6798/pre_batch/u%u.o", u);
                snprintf(bin, sizeof(bin), "fi6798/pre_batch/u%u_%s", u, tags[d]);
                wf_dr_fi_check_run(fx, "fi6798 shared header unit", obj, bin);
            }
        }
        if (wf_dr_need_env(fx, "fi6798 shared header sde batch", progs[d], "fi6798/pre_batch", env_sde, 2u,
                           "%s -c sde1.c sde2.c sde3.c", pflags[d]))
        {
            for (uint32_t u = 1u; u <= 3u; u += 1u)
            {
                char obj[64], bin[64];
                snprintf(obj, sizeof(obj), "fi6798/pre_batch/sde%u.o", u);
                snprintf(bin, sizeof(bin), "fi6798/pre_batch/sde%u_%s", u, tags[d]);
                wf_dr_fi_check_run(fx, "fi6798 shared header sde unit", obj, bin);
            }
        }
        if (wf_dr_need_env(fx, "fi6798 dyn header batch", progs[d], "fi6798/dyn_batch", env_utc, 2u,
                           "%s -c a.c a2.c b.c", pflags[d]))
        {
            wf_dr_fi_check_run(fx, "fi6798 dyn batch a", "fi6798/dyn_batch/a.o", "fi6798/dyn_batch/a_bin");
            wf_dr_fi_check_run(fx, "fi6798 dyn batch a2", "fi6798/dyn_batch/a2.o", "fi6798/dyn_batch/a2_bin");
            wf_dr_fi_check_run(fx, "fi6798 dyn batch b", "fi6798/dyn_batch/b.o", "fi6798/dyn_batch/b_bin");
        }
        if (wf_dr_need_env(fx, "fi6798 cond header batch", progs[d], "fi6798/cond_batch", env_utc, 2u, "%s -w -c c1.c c2.c c3.c", pflags[d]))
        {
            wf_dr_fi_check_run(fx, "fi6798 cond batch c1", "fi6798/cond_batch/c1.o", "fi6798/cond_batch/c1_bin");
            wf_dr_fi_check_run(fx, "fi6798 cond batch c2", "fi6798/cond_batch/c2.o", "fi6798/cond_batch/c2_bin");
            wf_dr_fi_check_run(fx, "fi6798 cond batch c3", "fi6798/cond_batch/c3.o", "fi6798/cond_batch/c3_bin");
        }
        wf_dr_set_mtime(fx, "fi6798/same1/dup.c", 1700000000);
        wf_dr_set_mtime(fx, "fi6798/same2/dup.c", 1700000100);
        wf_dr_set_mtime(fx, "fi6798/same3/dup.c", 1700000200);
        if (d != 1u)
        {
            if (wf_dr_need_env(fx, "fi6798 same-basename manifest", progs[d], "", env_utc, 2u,
                               "%s -Ifi6798/pre_batch -MD @fi6798/same.manifest --manifest-report fi6798/same_%s.rep",
                               pflags[d], tags[d]))
            {
                wf_dr_fi_check_run(fx, "fi6798 same-basename s1", "fi6798/mf_s1.o", "fi6798/mf_s1_bin");
                wf_dr_fi_check_run(fx, "fi6798 same-basename s2", "fi6798/mf_s2.o", "fi6798/mf_s2_bin");
                wf_dr_fi_check_run(fx, "fi6798 same-basename s3", "fi6798/mf_s3.o", "fi6798/mf_s3_bin");
            }
        }
        else
        {
            if (wf_dr_need_env(fx, "fi6798 same1 opt", progs[d], "", env_utc, 2u,
                               "%s -Ifi6798/pre_batch -c fi6798/same1/dup.c -o fi6798/opt_s1.o", pflags[d]))
            {
                wf_dr_fi_check_run(fx, "fi6798 same1 opt", "fi6798/opt_s1.o", "fi6798/opt_s1_bin");
            }
            if (wf_dr_need_env(fx, "fi6798 same2 opt", progs[d], "", env_utc, 2u,
                               "%s -Ifi6798/pre_batch -c fi6798/same2/dup.c -o fi6798/opt_s2.o", pflags[d]))
            {
                wf_dr_fi_check_run(fx, "fi6798 same2 opt", "fi6798/opt_s2.o", "fi6798/opt_s2_bin");
            }
        }
        wf_dr_set_mtime(fx, "fi6798/same_mut.c", 1700000000);
        if (wf_dr_need_env(fx, "fi6798 mtime t1", progs[d], "", env_utc, 2u,
                           "%s '-DWANT_TS=\"Tue Nov 14 22:13:20 2023\"' -c fi6798/same_mut.c -o fi6798/same_mut1.o", pflags[d]))
        {
            wf_dr_fi_check_run(fx, "fi6798 mtime t1", "fi6798/same_mut1.o", "fi6798/same_mut1_bin");
        }
        wf_dr_set_mtime(fx, "fi6798/same_mut.c", 1700000200);
        if (wf_dr_need_env(fx, "fi6798 mtime t2", progs[d], "", env_utc, 2u,
                           "%s '-DWANT_TS=\"Tue Nov 14 22:16:40 2023\"' -c fi6798/same_mut.c -o fi6798/same_mut2.o", pflags[d]))
        {
            wf_dr_fi_check_run(fx, "fi6798 mtime t2", "fi6798/same_mut2.o", "fi6798/same_mut2_bin");
        }
    }
}

// Invalid controls (compile-only, never executed): #if string errors, bad SOURCE_DATE_EPOCH, bad line markers, #undef uses.
static void wf_dr_fi_invalid(WfFx* fx, const char* opt_driver)
{
    static const char* const env_utc[2] = { "SOURCE_DATE_EPOCH", "TZ=UTC" };
    const char* const progs[2] = { fx->cc, opt_driver };
    static const char* const pflags[2] = { "-std=gnu17", "-O2 --opt-strict --opt-verify -std=gnu17" };
    typedef struct WfFiBad WfFiBad;
    struct WfFiBad
    {
        const char* file;
        const char* text;
        const char* msg;
    };
    static const WfFiBad bad_units[] = {
        { "fi6798/bad_if_fn.c", "#if __FILE_NAME__\nint x;\n#endif\n", "error" },
        { "fi6798/bad_if_ts.c", "#if __TIMESTAMP__\nint x;\n#endif\n", "error" },
        { "fi6798/bad_if_sc1.c", "#if 0 && __FILE_NAME__\nint x;\n#endif\n", "error" },
        { "fi6798/bad_if_sc2.c", "#if 1 || __TIMESTAMP__\nint x;\n#endif\n", "error" },
        { "fi6798/bad_lm_12.c", "# 10 \"a.h\" 1 2\nint x;\n", "invalid flag line marker" },
        { "fi6798/bad_lm_31.c", "# 10 \"a.h\" 3 1\nint x;\n", "invalid flag line marker" },
        { "fi6798/bad_lm_4.c", "# 10 \"a.h\" 4\nint x;\n", "invalid flag line marker" },
        { "fi6798/bad_lm_5.c", "# 10 \"a.h\" 5\nint x;\n", "invalid flag line marker" },
        { "fi6798/bad_lm_nostr.c", "# 10 1\nint x;\n", "invalid filename for line marker" },
        { "fi6798/bad_lm_pop0.c", "# 10 \"a.h\" 2\nint x;\n", "cannot pop empty include stack" },
        { "fi6798/bad_lm_poph.c", "#include \"bad_pop_inc.h\"\nint x;\n", "cannot pop empty include stack" },
        { "fi6798/bad_undef_fn.c", "#undef __FILE_NAME__\nconst char* p = __FILE_NAME__;\n", "error" },
        { "fi6798/bad_undef_lvl.c", "#undef __INCLUDE_LEVEL__\nint x = __INCLUDE_LEVEL__;\n", "error" },
        { "fi6798/bad_undef_ts.c", "#undef __TIMESTAMP__\nconst char* p = __TIMESTAMP__;\n", "error" },
    };
    static const char* const bad_sde[] = {
        "SOURCE_DATE_EPOCH=",
        "SOURCE_DATE_EPOCH=-1",
        "SOURCE_DATE_EPOCH=abc",
        "SOURCE_DATE_EPOCH= 1700000000",
        "SOURCE_DATE_EPOCH=1700000000 ",
        "SOURCE_DATE_EPOCH=+1700000000",
        "SOURCE_DATE_EPOCH=253402300800",
    };
    wf_dr_write(fx, "fi6798/bad_pop_inc.h", "# 1 \"pop.c\" 2\nint h;\n");
    wf_dr_write(fx, "fi6798/sde_ts.c", "const char* s = __TIMESTAMP__;\n");
    wf_dr_write(fx, "fi6798/sde_date.c", "const char* s = __DATE__;\n");
    wf_dr_write(fx, "fi6798/sde_time.c", "const char* s = __TIME__;\n");
    wf_dr_write(fx, "fi6798/sde_unused.c", "int main(void) { return 0; }\n");
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(bad_units); i += 1u)
    {
        wf_dr_write(fx, bad_units[i].file, bad_units[i].text);
        for (uint32_t d = 0u; d < 2u; d += 1u)
        {
            (void)unlink(wf_dr_at(fx, "fi6798/bad.o"));
            wf_dr_refuse_env(fx, bad_units[i].msg, progs[d], "", env_utc, 2u, "%s -w -c %s -o fi6798/bad.o", pflags[d], bad_units[i].file);
            wf_dr_need_absent(fx, bad_units[i].file, "fi6798/bad.o");
        }
    }
    wf_dr_write(fx, "fi6798/lm_sys.c",
                "# 1 \"sys.h\" 1 3 4\n#ifdef KEY extra\n#endif\n#line 7 \"alias.h\"\n#ifndef KEY extra\n#endif\n"
                "# 2 \"parent.c\" 2\n_Static_assert(__INCLUDE_LEVEL__ == 0, \"restored\");\nint x;\n");
    wf_dr_write(fx, "fi6798/lm_user.c",
                "# 1 \"sys.h\" 1 3\n# 2 \"parent.c\" 2\n#ifdef KEY extra\n#endif\nint y;\n");
    // A user marker in a physical system header also changes the class inherited by its next include (#6493).
    wf_dr_mkdir(fx, "fi6798/sys");
    wf_dr_write(fx, "fi6798/lm_parent.c", "#include <parent.h>\n");
    wf_dr_write(fx, "fi6798/sys/parent.h",
                "# 1 \"sys.h\" 1 3\n#ifdef RETURN_TO_USER\n# 2 \"parent.c\" 2\n#endif\n#include \"child.h\"\n");
    wf_dr_write(fx, "fi6798/child.h", "enum { CHILD_SIZE = sizeof(void) };\n");
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        wf_dr_need(fx, "system line marker", progs[d], "", "-std=c17 -c fi6798/lm_sys.c -o fi6798/lm_sys.o");
        (void)unlink(wf_dr_at(fx, "fi6798/lm_user.o"));
        wf_dr_refuse_env(fx, "extra tokens at end of #ifdef directive", progs[d], "", env_utc, 2u,
                         "-std=c17 -c fi6798/lm_user.c -o fi6798/lm_user.o");
        wf_dr_need_absent(fx, "returned to a user file", "fi6798/lm_user.o");
        const char* const flags = "-std=c17 -pedantic-errors -I fi6798 -isystem fi6798/sys";
        wf_dr_need(fx, "child of a system marker", progs[d], "", "%s -c fi6798/lm_parent.c -o fi6798/lm_parent.o", flags);
        (void)unlink(wf_dr_at(fx, "fi6798/lm_parent.o"));
        wf_dr_refuse_env(fx, "invalid application of 'sizeof' to a void type", progs[d], "", env_utc, 2u,
                         "%s -DRETURN_TO_USER -c fi6798/lm_parent.c -o fi6798/lm_parent.o", flags);
        wf_dr_need_absent(fx, "child after returning to a user file", "fi6798/lm_parent.o");
    }
    static const char* const sde_files[3] = { "fi6798/sde_ts.c", "fi6798/sde_date.c", "fi6798/sde_time.c" };
    for (uint32_t s = 0u; s < BUSTER_WF_FX_COUNT(bad_sde); s += 1u)
    {
        const char* const env[2] = { bad_sde[s], "TZ=UTC" };
        for (uint32_t f = 0u; f < 3u; f += 1u)
        {
            for (uint32_t d = 0u; d < 2u; d += 1u)
            {
                (void)unlink(wf_dr_at(fx, "fi6798/bad_sde.o"));
                wf_dr_refuse_env(fx, "SOURCE_DATE_EPOCH", progs[d], "", env, 2u, "%s -c %s -o fi6798/bad_sde.o", pflags[d], sde_files[f]);
                wf_dr_need_absent(fx, bad_sde[s], "fi6798/bad_sde.o");
            }
        }
    }
    // Lazy SOURCE_DATE_EPOCH validation (matching GCC): unused invalid SOURCE_DATE_EPOCH does not fail non-time units.
    const char* const env_bad[2] = { "SOURCE_DATE_EPOCH=abc", "TZ=UTC" };
    for (uint32_t d = 0u; d < 2u; d += 1u)
    {
        wf_dr_need_env(fx, "fi6798 lazy unused SOURCE_DATE_EPOCH", progs[d], "", env_bad, 2u, "%s -c fi6798/sde_unused.c -o fi6798/sde_unused.o", pflags[d]);
    }
}

// File-context dynamic predefines __FILE_NAME__, __INCLUDE_LEVEL__ and __TIMESTAMP__ (#6798).
static void wf_dr_file_info_macros(WfFx* fx)
{
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    wf_dr_mkdir(fx, "fi6798");
    wf_dr_fi_includes(fx, opt_driver);
    wf_dr_fi_lines(fx, opt_driver);
    wf_dr_fi_rescan(fx, opt_driver);
    wf_dr_fi_time(fx, opt_driver);
    wf_dr_fi_caches(fx, opt_driver);
    wf_dr_fi_invalid(fx, opt_driver);
}

// __TIME__ and __DATE__ stay constant within one translation unit across a delayed #include (#6637), and reset between
// units in a batch compile.
static void wf_dr_unit_time_consistent(WfFx* fx)
{
    static const char unit_src[] =
        "extern int strcmp(const char*, const char*);\n"
        "const char* t_before = __TIME__;\n"
        "const char* d_before = __DATE__;\n"
        "#include \"wait.h\"\n"
        "const char* t_after = __TIME__;\n"
        "const char* d_after = __DATE__;\n"
        "int main(void)\n"
        "{\n"
        "    return (strcmp(t_before, t_after) != 0 || strcmp(d_before, d_after) != 0) ? 1 : 0;\n"
        "}\n";
    static const char u1_src[] =
        "const char* u1_time(void) { return __TIME__; }\n";
    static const char u2_src[] =
        "extern int strcmp(const char*, const char*);\n"
        "extern const char* u1_time(void);\n"
        "#include \"wait.h\"\n"
        "const char* u2_t1 = __TIME__;\n"
        "const char* u2_t2 = __TIME__;\n"
        "int main(void)\n"
        "{\n"
        "    return (strcmp(u2_t1, u2_t2) != 0 || strcmp(u1_time(), u2_t1) == 0) ? 1 : 0;\n"
        "}\n";
    char opt_driver[BUSTER_WF_FX_PATH];
    snprintf(opt_driver, sizeof(opt_driver), "%.*sbuster-opt", (int)(wf_dr_name(fx->cc) - fx->cc), fx->cc);
    const char* const mode_tag[3] = { "buster-cc", "buster-opt -O0", "buster-opt -O2 --opt-strict" };
    for (uint32_t m = 0u; m < 3u; m += 1u)
    {
        wf_dr_fresh(fx, "clock");
        wf_dr_write(fx, "clock/clock.c", unit_src);
        const char* const fifo = wf_dr_at(fx, "clock/wait.h");
        if (wf_fx_need(fx, mkfifo(fifo, 0600), "clock wait.h fifo"))
        {
            const pid_t writer = fork();
            if (writer == 0)
            {
                const int fd = open(fifo, O_WRONLY);
                if (fd >= 0)
                {
                    sleep(2u);
                    const ssize_t w = write(fd, "\n", 1u);
                    (void)close(fd);
                    _exit(w == 1 ? 0 : 1);
                }
                _exit(1);
            }
            const char* argv[8];
            uint32_t k = 0u;
            argv[k++] = m == 0u ? fx->cc : opt_driver;
            if (m == 1u)
            {
                argv[k++] = "-O0";
            }
            else if (m == 2u)
            {
                argv[k++] = "-O2";
                argv[k++] = "--opt-strict";
            }
            argv[k++] = "-std=c17";
            argv[k++] = "-c";
            argv[k++] = "clock.c";
            argv[k++] = "-o";
            argv[k++] = "clock.o";
            argv[k] = NULL;
            const int rc = wf_run_proc((char* const*)argv, wf_dr_at(fx, "clock"), NULL, fx->log, fx->log, NULL, 0u, 20u);
            if (writer > 0)
            {
                kill(writer, SIGKILL);
                waitpid(writer, NULL, 0);
            }
            if (writer < 0 || rc != 0)
            {
                wf_fx_fail(fx, "clock (%s): compile failed (exit %d)", mode_tag[m], rc);
            }
            else if (wf_dr_need(fx, "clock link", fx->clang, "clock", "-no-pie clock.o -o clock"))
            {
                char empty[1] = "";
                const int run_rc = wf_dr_exec(fx, wf_dr_at(fx, "clock/clock"), "", NULL, NULL, empty);
                if (run_rc != 0)
                {
                    wf_fx_fail(fx, "clock (%s): __TIME__ or __DATE__ changed within one translation unit (exit %d)", mode_tag[m], run_rc);
                }
            }
        }
    }
    wf_dr_fresh(fx, "clock_batch");
    wf_dr_write(fx, "clock_batch/u1.c", u1_src);
    wf_dr_write(fx, "clock_batch/u2.c", u2_src);
    const char* const bfifo = wf_dr_at(fx, "clock_batch/wait.h");
    if (wf_fx_need(fx, mkfifo(bfifo, 0600), "clock_batch wait.h fifo"))
    {
        const pid_t writer = fork();
        if (writer == 0)
        {
            const int fd = open(bfifo, O_WRONLY);
            if (fd >= 0)
            {
                sleep(2u);
                const ssize_t w = write(fd, "\n", 1u);
                (void)close(fd);
                _exit(w == 1 ? 0 : 1);
            }
            _exit(1);
        }
        const char* const argv[] = { fx->cc, "-std=c17", "-c", "u1.c", "u2.c", NULL };
        const int rc = wf_run_proc((char* const*)argv, wf_dr_at(fx, "clock_batch"), NULL, fx->log, fx->log, NULL, 0u, 20u);
        if (writer > 0)
        {
            kill(writer, SIGKILL);
            waitpid(writer, NULL, 0);
        }
        if (writer < 0 || rc != 0)
        {
            wf_fx_fail(fx, "clock_batch (buster-cc): compile failed (exit %d)", rc);
        }
        else if (wf_dr_need(fx, "clock_batch link", fx->clang, "clock_batch", "-no-pie u1.o u2.o -o clock_batch"))
        {
            char empty[1] = "";
            const int run_rc = wf_dr_exec(fx, wf_dr_at(fx, "clock_batch/clock_batch"), "", NULL, NULL, empty);
            if (run_rc != 0)
            {
                wf_fx_fail(fx, "clock_batch (buster-cc): batch units did not reset per-unit __TIME__ (exit %d)", run_rc);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 14. driver: the suite
// ---------------------------------------------------------------------------

// How deep C may be nested doesn't depend on the stack that the shell gives buster-cc, which has its own: each form is accepted at its
// limit and refused one level deeper, with little stack as with much. With 1 MiB the calls and the statement expressions crashed.
static void wf_dr_nesting(WfFx* fx)
{
    // A header that includes itself is found again in three ways, and each has to look at the depth.
    static const WfDrFile headers[] = {
        { "nest/in/quoted.h", "extern int q;\n#include \"quoted.h\"\n" },
        { "nest/in/angled.h", "extern int a;\n#include <angled.h>\n" },
        { "nest/in/dotted.h", "extern int d;\n#include <./dotted.h>\n" },
        { "nest/in0.c", "#include <quoted.h>\n" },
        { "nest/in1.c", "#include <angled.h>\n" },
        { "nest/in2.c", "#include <dotted.h>\n" },
    };
    static const struct
    {
        const char* name;
        const char* open;
        const char* middle;
        const char* close;
        uint32_t levels;
        const char* message;
    } forms[] = {
        { "parentheses", "(", "a", ")", 255u, "parentheses nested 256 or more levels deep" },
        { "calls", "f(", "a", ")", 255u, "parentheses nested 256 or more levels deep" },
        { "statement expressions", "({ ", "a", " + 1; })", 253u, "braces nested 255 or more levels deep" },
        { "conditions", "a ? 1 : (", "a", ")", 63u, "expression stack capacity exceeded" },
    };
    static const uint32_t stacks[] = { 1024u, 8192u }; // KiB
    bool ok = wf_mkdir_p(wf_dr_at(fx, "nest"));
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(forms); i += 1u)
    {
        for (uint32_t deeper = 0u; deeper < 2u; deeper += 1u)
        {
            FILE* const fp = fopen(wf_dr_at(fx, "nest/%u_%u.c", i, deeper), "wb");
            const uint32_t levels = forms[i].levels + deeper;
            ok = ok && fp != NULL && fputs("int f(int a)\n{\n    return ", fp) >= 0;
            for (uint32_t level = 0u; ok && level < levels; level += 1u)
            {
                ok = fputs(forms[i].open, fp) >= 0;
            }
            ok = ok && fputs(forms[i].middle, fp) >= 0;
            for (uint32_t level = 0u; ok && level < levels; level += 1u)
            {
                ok = fputs(forms[i].close, fp) >= 0;
            }
            ok = ok && fputs(";\n}\n", fp) >= 0;
            ok = (fp == NULL || fclose(fp) == 0) && ok;
        }
    }
    wf_dr_write_files(fx, headers, BUSTER_WF_FX_COUNT(headers));
    if (wf_fx_need(fx, ok ? 0 : 1, "writing nest/"))
    {
        for (uint32_t i = 0u; i < 3u; i += 1u)
        {
            wf_dr_refuse(fx, "include nesting depth exceeded", fx->cc, "nest", "-Iin -c in%u.c -o out.o", i);
        }
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(forms); i += 1u)
        {
            for (uint32_t k = 0u; k < BUSTER_WF_FX_COUNT(stacks); k += 1u)
            {
                char what[128];
                snprintf(what, sizeof(what), "%u nested %s with %u KiB of stack", forms[i].levels, forms[i].name, stacks[k]);
                (void)wf_dr_need(fx, what, "sh", "nest", "-c 'ulimit -s %u && exec \"$0\" -c %u_0.c -o out.o' %s", stacks[k], i, fx->cc);
                wf_dr_refuse(fx, forms[i].message, "sh", "nest", "-c 'ulimit -s %u && exec \"$0\" -c %u_1.c -o out.o' %s", stacks[k], i, fx->cc);
            }
        }
    }
}

// Writes a header of BYTES with declarations of every kind, as many of each.
static bool wf_dr_write_large_header(const WfFx* fx, const char* path, uint32_t bytes)
{
    FILE* const fp = fopen(wf_dr_at(fx, "%s", path), "wb");
    bool ok = fp != NULL;
    long written = 0;
    for (uint32_t i = 0u; ok && written >= 0 && written < (long)bytes; i += 1u)
    {
        ok = fprintf(fp,
                     "extern int lh_object_%u;\n#define LH_CALL_%u(a, b) ((a) + (b) * %u + lh_object_%u)\n"
                     "struct lh_s%u { int a%u; long b%u[%u]; struct lh_s%u* next; };\ntypedef struct lh_s%u lh_t%u;\n"
                     "int lh_f%u(int a, const char* b%u, struct lh_s%u* c, double d);\n"
                     "static inline int lh_h%u(int v) { if (v > %u) { v += %u; } return v * %u; }\n"
                     "/* %0*d */\n",
                     i, i, i, i, i, i, i, i % 7u + 1u, i, i, i, i, i, i, i, i, i * 7919u, i % 13u + 1u, (int)(bytes / 1024u), 0) > 0;
        written = ok ? ftell(fp) : -1;
    }
    return (fp == NULL || fclose(fp) == 0) && ok && written >= 0;
}

// A small file with large headers: nearly every table grows, several times, while the headers' text takes the room that they grow into.
// Alone it starts with small tables and in a batch with large ones, and the object is the same. The header that begins with a string
// literal comes at each place where the text can go on in another mapping: its prefix is looked for in the bytes before the quote.
static void wf_dr_large_headers(WfFx* fx)
{
    static const uint32_t sizes[] = { 1u << 20, 4u << 20, 16u << 20 };
    static const WfDrFile intrinsics = { "lh/imm.c", "#include <immintrin.h>\nint imm(void) { return (int)sizeof(__m512i); }\n" };
    wf_dr_write_files(fx, &intrinsics, 1u);
    bool ok = wf_mkdir_p(wf_dr_at(fx, "lh/one"));
    // A function with more tokens than a tile starts with room for.
    FILE* const longer = fopen(wf_dr_at(fx, "lh/longer.c"), "wb");
    ok = ok && longer != NULL && fputs("#include <stdio.h>\nint longer(int* p)\n{\n    int v = 0;\n", longer) >= 0;
    for (uint32_t i = 0u; ok && i < 9000u; i += 1u)
    {
        ok = fprintf(longer, "    v += p[%u] * %u;\n", i % 7u, i) > 0;
    }
    ok = ok && fputs("    return v;\n}\n", longer) >= 0;
    ok = (longer == NULL || fclose(longer) == 0) && ok;
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(sizes); i += 1u)
    {
        char header[64], text[512];
        snprintf(header, sizeof(header), "lh/large%u.h", i);
        snprintf(text, sizeof(text),
                 "#include \"large%u.h\"\nint use%u(int v) { lh_t2 s = { .a2 = v }; return LH_CALL_1(v, 2) + lh_h0(v) + s.a2 + lh_f1(1, \"a\", 0, 2.5); }\n", i, i);
        ok = ok && wf_dr_write_large_header(fx, header, sizes[i]) && wf_write_text(wf_dr_at(fx, "lh/use%u.c", i), text);
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing lh/") && wf_dr_need(fx, "large headers in a batch", fx->cc, "lh", "-c imm.c use0.c use1.c use2.c longer.c"))
    {
        static const char* const names[] = { "imm", "use0", "use1", "use2", "longer" };
        for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(names); i += 1u)
        {
            char want[64], got[64];
            snprintf(want, sizeof(want), "lh/%s.o", names[i]);
            snprintf(got, sizeof(got), "lh/one/%s.o", names[i]);
            if (wf_dr_need(fx, names[i], fx->cc, "lh", "-c %s.c -o one/%s.o", names[i], names[i]))
            {
                (void)wf_dr_same(fx, fx->cc, "a small file with a large header, alone and in a batch", want, got);
            }
            // With --wf-pipe one thread reads headers while another grows what it lowers into.
            snprintf(got, sizeof(got), "lh/one/%s_pipe.o", names[i]);
            if (wf_dr_need(fx, names[i], fx->extra, "lh", "--wf-pipe -c %s.c -o one/%s_pipe.o", names[i], names[i]))
            {
                (void)wf_dr_same(fx, fx->extra, "a small file with a large header, in two threads", want, got);
            }
        }
    }
    char* const filler = malloc(60001u);
    ok = filler != NULL;
    if (ok)
    {
        memset(filler, 'x', 60000u);
        filler[60000] = '\0';
        FILE* const fp = fopen(wf_dr_at(fx, "lh/literal.h"), "wb");
        ok = fp != NULL && fprintf(fp, "\"abc\" \"def\"\n/*%s*/\n", filler) > 0;
        ok = (fp == NULL || fclose(fp) == 0) && ok;
    }
    for (uint32_t i = 0u; ok && i < 160u; i += 1u)
    {
        FILE* const fp = fopen(wf_dr_at(fx, "lh/fill%u.h", i), "wb");
        ok = fp != NULL && fprintf(fp, "/*%s*/\nextern int fill%u;\n", filler, i) > 0;
        ok = (fp == NULL || fclose(fp) == 0) && ok;
    }
    free(filler);
    for (uint32_t fills = 0u; ok && fills <= 160u; fills += 1u)
    {
        FILE* const fp = fopen(wf_dr_at(fx, "lh/literal.c"), "wb");
        ok = fp != NULL;
        for (uint32_t i = 0u; ok && i < fills; i += 1u)
        {
            ok = fprintf(fp, "#include \"fill%u.h\"\n", i) > 0;
        }
        ok = ok && fputs("const char text[] =\n#include \"literal.h\"\n;\n", fp) >= 0;
        ok = (fp == NULL || fclose(fp) == 0) && ok;
        char what[96];
        snprintf(what, sizeof(what), "a header that begins with a literal, behind %u others", fills);
        ok = ok && wf_dr_need(fx, what, fx->cc, "lh", "-c literal.c -o literal.o");
    }
    (void)wf_fx_need(fx, ok ? 0 : 1, "the header that begins with a literal");
}

// Units with thousands of inline functions, some of which are called: what finds them needs more memory than a batch, or a small file,
// starts with, and behind that stand the names of the first of them. In a batch they get the objects that they get alone.
static void wf_dr_many_inlines(WfFx* fx)
{
    static const uint32_t counts[] = { 33000u, 5050u, 9000u };
    bool ok = wf_mkdir_p(wf_dr_at(fx, "mi/one"));
    for (uint32_t u = 0u; u < BUSTER_WF_FX_COUNT(counts); u += 1u)
    {
        FILE* const fp = fopen(wf_dr_at(fx, "mi/m%u.h", u), "wb");
        ok = ok && fp != NULL;
        for (uint32_t i = 0u; ok && i < counts[u]; i += 1u)
        {
            const uint32_t x = i % 50u;
            const uint32_t y = i % 37u;
            ok = fprintf(fp, "static inline int f%u(int a) { int x%u = a; { int x%u = %u; int y%u = 2; a += x%u * y%u; } return x%u + a", i, x, x, i, y, x, y, x) > 0;
            ok = ok && (i < 8u || i % 2u == 0u ? fputs("; }\n", fp) >= 0 : fprintf(fp, " + f%u(a - 1); }\n", i - 1u - i % 3u) > 0);
        }
        ok = ok && fprintf(fp, "int use%u(int a) { return 0", u) > 0;
        for (uint32_t i = 0u; ok && i < 300u; i += 1u)
        {
            ok = fprintf(fp, " + f%u(a)", i) > 0;
        }
        ok = ok && fputs("; }\n", fp) >= 0;
        ok = (fp == NULL || fclose(fp) == 0) && ok;
        char text[64];
        snprintf(text, sizeof(text), "#include \"m%u.h\"\n", u);
        ok = ok && wf_write_text(wf_dr_at(fx, "mi/m%u.c", u), text);
    }
    if (wf_fx_need(fx, ok ? 0 : 1, "writing mi/") && wf_dr_need(fx, "thousands of inline functions in a batch", fx->cc, "mi", "-c m0.c m1.c m2.c"))
    {
        for (uint32_t u = 0u; u < BUSTER_WF_FX_COUNT(counts); u += 1u)
        {
            char want[64], got[64];
            snprintf(want, sizeof(want), "mi/one/m%u.o", u);
            snprintf(got, sizeof(got), "mi/m%u.o", u);
            if (wf_dr_need(fx, got, fx->cc, "mi", "-c m%u.c -o one/m%u.o", u, u))
            {
                (void)wf_dr_same(fx, fx->cc, "thousands of inline functions, alone and in a batch", want, got);
            }
        }
    }
}

// What says that two headers are one file: not their names, and not that they have the same text. A header of `#pragma once` comes under a
// symbolic and a hard link, and as three copies, each of which is entered once; __COUNTER__ says how often. The others have lengths around
// the sizes at which a header is read in another way, and one name is a directory in the first place that is searched.
static void wf_dr_same_headers(WfFx* fx)
{
    static const char once[] = "#pragma once\n_Static_assert(__COUNTER__ >= 0, \"\");\n";
    static const uint32_t lengths[] = { 0u, 63u, 16383u, 16384u, 16385u, 65535u, 65536u, 65537u, 300000u };
    bool ok = wf_mkdir_p(wf_dr_at(fx, "sh/first/dir.h")) && wf_mkdir_p(wf_dr_at(fx, "sh/second"));
    ok = ok && wf_write_text(wf_dr_at(fx, "sh/once.h"), once) && wf_write_text(wf_dr_at(fx, "sh/copy.h"), once) && wf_write_text(wf_dr_at(fx, "sh/third.h"), once);
    ok = ok && symlink("once.h", wf_dr_at(fx, "sh/symbolic.h")) == 0 && link(wf_dr_at(fx, "sh/once.h"), wf_dr_at(fx, "sh/hard.h")) == 0;
    ok = ok && symlink("third.h", wf_dr_at(fx, "sh/third_symbolic.h")) == 0;
    ok = ok && wf_write_text(wf_dr_at(fx, "sh/second/dir.h"), "extern int behind_directory;\n");
    FILE* const unit = fopen(wf_dr_at(fx, "sh/unit.c"), "wb");
    ok = ok && unit != NULL &&
         fputs("#include \"once.h\"\n#include \"symbolic.h\"\n#include \"hard.h\"\n_Static_assert(__COUNTER__ == 1, \"one file\");\n"
               "#include \"copy.h\"\n#include \"copy.h\"\n_Static_assert(__COUNTER__ == 3, \"another file\");\n"
               "#include \"third.h\"\n#include \"third_symbolic.h\"\n#include \"copy.h\"\n_Static_assert(__COUNTER__ == 5, \"a third file\");\n"
               "#include <dir.h>\nint* directory(void) { return &behind_directory; }\n", unit) >= 0;
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(lengths); i += 1u)
    {
        char text[64];
        const uint32_t end = (uint32_t)snprintf(text, sizeof(text), "\nextern int length%u;\n", lengths[i]);
        FILE* const fp = fopen(wf_dr_at(fx, "sh/l%u.h", i), "wb");
        ok = ok && fp != NULL;
        for (uint32_t at = 0u; ok && at + end < lengths[i]; at += 1u)
        {
            ok = fputc(at < 2u || at + end + 1u == lengths[i] ? '/' : 'x', fp) != EOF;
        }
        ok = ok && (lengths[i] == 0u || fputs(text, fp) >= 0) && fprintf(unit, "#include \"l%u.h\"\n", i) > 0;
        ok = ok && (lengths[i] == 0u || fprintf(unit, "int* at%u(void) { return &length%u; }\n", i, lengths[i]) > 0);
        ok = (fp == NULL || fclose(fp) == 0) && ok;
    }
    ok = (unit == NULL || fclose(unit) == 0) && ok;
    if (wf_fx_need(fx, ok ? 0 : 1, "writing sh/") &&
        wf_dr_need(fx, "headers that are one file, or have one text", fx->cc, "sh", "-Ifirst -Isecond -c unit.c -o alone.o") &&
        wf_dr_need(fx, "headers that are one file, in a batch", fx->cc, "sh", "-Ifirst -Isecond -c unit.c ../nest/0_0.c"))
    {
        (void)wf_dr_same(fx, fx->cc, "headers that are one file, alone and in a batch", "sh/alone.o", "sh/unit.o");
    }
}

// A unity unit of 60 files with nearly as many names as there can be, the last of them macros, and long double constants. Such a unit's
// tables of names and macros start again larger in their place before it is read, and what lies behind them must not be of another table.
static void wf_dr_unity_names(WfFx* fx)
{
    bool ok = wf_mkdir_p(wf_dr_at(fx, "un"));
    FILE* const unit = fopen(wf_dr_at(fx, "un/unit.c"), "wb");
    ok = ok && unit != NULL && fputs("#include <float.h>\nint printf(const char*, ...);\nlong double first = LDBL_MAX;\n", unit) >= 0;
    for (uint32_t file = 0u; ok && file < 60u; file += 1u)
    {
        FILE* const fp = fopen(wf_dr_at(fx, "un/part%u.c", file), "wb");
        const bool macros = file >= 57u;
        ok = fp != NULL && fprintf(unit, "#include \"part%u.c\"\n", file) > 0;
        for (uint32_t i = 0u; ok && i < (macros ? 700u : 1080u); i += 1u)
        {
            ok = fprintf(fp, macros ? "#define un_macro%u_%u 7\n" : "extern int un_name%u_%u;\n", file, i) > 0;
        }
        ok = ok && fprintf(fp, "long double part%u = %u.25L + LDBL_MAX;\n", file, file) > 0;
        ok = (fp == NULL || fclose(fp) == 0) && ok;
    }
    ok = ok && fputs("int main(void)\n{\n    long double half = 0.5L;\n    printf(\"%La %La %La %La %La\\n\", first, part3, part59, LDBL_MAX * half, LDBL_MIN + 1.5L);\n    return 0;\n}\n", unit) >= 0;
    ok = (unit == NULL || fclose(unit) == 0) && ok;
    if (wf_fx_need(fx, ok ? 0 : 1, "writing un/"))
    {
        wf_dr_dense_compare(fx, "a unity unit with 64,000 names", "un_unit", "un/unit.c", "", "");
    }
}

static void wf_dr_driver(WfFx* fx)
{
    if (wf_dr_start(fx) && wf_fx_build_checker(fx, "src/tests/compiler/manifest_tool.c", wf_dr_at(fx, "manifest_tool")))
    {
        wf_dr_depfiles(fx);
        wf_dr_dead_conditions(fx);
        wf_dr_named_tags(fx);
        wf_dr_looks_after_a_mistake(fx);
        wf_dr_gaps(fx);
        wf_dr_depfile_names(fx);
        wf_dr_depfile_inplace(fx);
        wf_dr_depfile_probes(fx);
        wf_dr_ninja(fx);
        wf_dr_rewrite_time(fx);
        wf_dr_symlinks(fx);
        wf_dr_sizes(fx);
        wf_dr_spans(fx);
        wf_dr_pieces(fx);
        wf_dr_descriptors(fx);
        wf_dr_short_reads(fx);
        wf_dr_trigraphs(fx);
        wf_dr_lone_cr(fx);
        wf_dr_long_returns(fx);
        wf_dr_mapped_rewrites(fx);
        wf_dr_byte_order_marks(fx);
        wf_dr_line_markers(fx);
        wf_dr_include_next(fx);
        wf_dr_directory_headers(fx);
        wf_dr_empty_directory(fx);
        wf_dr_forced_includes(fx);
        wf_dr_token_line(fx);
        wf_dr_error_places(fx);
        wf_dr_manifest_forms(fx);
        wf_dr_manifest_refusals(fx);
        wf_dr_manifest_failures(fx);
        wf_dr_make(fx);
        wf_dr_dense_front_compat(fx);
        wf_dr_static_str_reuse(fx);
        wf_dr_unit_time_consistent(fx);
        wf_dr_nesting(fx);
        wf_dr_large_headers(fx);
        wf_dr_pipe_names(fx);
        wf_dr_unity_names(fx);
        wf_dr_many_inlines(fx);
        wf_dr_same_headers(fx);
        wf_dr_file_info_macros(fx);
    }
    printf("driver fixtures: %u failures\n", fx->bad);
}
