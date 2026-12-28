// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Three libraries as other projects use them (#5641, #5643, #5644): static archives and the programs that link them, which
// tests/compiler/gates.c includes. The sources are pinned checkouts that src/buster/tools/ci/fetch-pinned.c fetches.
//   zlib    ten inputs, compressed by one compiler's build and decompressed by another's, and zlib's own example program
//   libpng  four images of PngSuite, with every pixel compared, and libpng's own pngtest. Its zlib is the same compiler's
//   PCRE2   8-bit, without its JIT: four of its own test files, whose output has to be what upstream says
// buster-cc's, buster-opt's and clang's builds all have to give the frozen results, buster-cc's through both linkers.

#define BUSTER_WF_LIB_UNITS 32u
#define BUSTER_WF_LIB_JOBS 8u
#define BUSTER_WF_LIB_SECONDS 60u

typedef enum WfLibCompiler WfLibCompiler;
enum WfLibCompiler
{
    WF_LIB_CLANG,
    WF_LIB_CC,
    WF_LIB_OPT,
    WF_LIB_COMPILERS,
};
static const char* const wf_lib_compilers[WF_LIB_COMPILERS] = { "clang", "buster-cc", "buster-opt" };

// A program of each: clang's, linked by clang, and the engine's.
typedef struct WfLibBuild WfLibBuild;
struct WfLibBuild
{
    const char* name;
    WfLibCompiler compiler;
    bool external;
};
#define BUSTER_WF_LIB_BUILDS 4u
static const WfLibBuild wf_lib_builds[BUSTER_WF_LIB_BUILDS] = {
    { "clang", WF_LIB_CLANG, true },
    { "buster-cc_external", WF_LIB_CC, true },
    { "buster-cc_buster-ld", WF_LIB_CC, false },
    { "buster-opt_buster-ld", WF_LIB_OPT, false },
};

typedef enum WfLibrary WfLibrary;
enum WfLibrary
{
    WF_LIB_ZLIB,
    WF_LIB_PNG,
    WF_LIB_PCRE2,
    WF_LIB_COUNT,
};

// UNITS are the archive's, PROGRAM_UNITS the programs'. A name is one of the checkout, DIR, unless it starts with '@', for a file of this
// repository's samples, or '+', for one that the gate makes in the library's directory.
typedef struct WfLibSource WfLibSource;
struct WfLibSource
{
    const char* name;
    const char* flags[8];
    const char* units[BUSTER_WF_LIB_UNITS + 1u];
    const char* program_units[4];
};
static const WfLibSource wf_lib_sources[WF_LIB_COUNT] = {
    {
        .name = "zlib",
        .flags = { "-DHAVE_UNISTD_H", "-DHAVE_STDARG_H" },
        .units = { "adler32.c", "compress.c", "crc32.c", "deflate.c", "gzclose.c", "gzlib.c", "gzread.c", "gzwrite.c", "infback.c", "inffast.c", "inflate.c",
                   "inftrees.c", "trees.c", "uncompr.c", "zutil.c" },
        .program_units = { "test/example.c", "@zlib_round_trip.c" },
    },
    {
        .name = "libpng",
        .flags = { "-DPNG_INTEL_SSE_OPT=0" },
        .units = { "png.c", "pngerror.c", "pngget.c", "pngmem.c", "pngpread.c", "pngread.c", "pngrio.c", "pngrtran.c", "pngrutil.c", "pngset.c", "pngtrans.c",
                   "pngwio.c", "pngwrite.c", "pngwtran.c", "pngwutil.c" },
        .program_units = { "pngtest.c", "@png_pixels.c" },
    },
    {
        .name = "pcre2",
        .flags = { "-DHAVE_CONFIG_H", "-DHAVE_UNISTD_H", "-DSUPPORT_PCRE2_8", "-DSUPPORT_UNICODE", "-DPCRE2_CODE_UNIT_WIDTH=8" },
        .units = { "+pcre2_chartables.c", "src/pcre2_auto_possess.c", "src/pcre2_chkdint.c", "src/pcre2_compile.c", "src/pcre2_compile_cgroup.c",
                   "src/pcre2_compile_class.c", "src/pcre2_config.c", "src/pcre2_context.c", "src/pcre2_convert.c", "src/pcre2_dfa_match.c", "src/pcre2_error.c",
                   "src/pcre2_extuni.c", "src/pcre2_find_bracket.c", "src/pcre2_jit_compile.c", "src/pcre2_maketables.c", "src/pcre2_match.c",
                   "src/pcre2_match_data.c", "src/pcre2_match_next.c", "src/pcre2_newline.c", "src/pcre2_ord2utf.c", "src/pcre2_pattern_info.c",
                   "src/pcre2_script_run.c", "src/pcre2_serialize.c", "src/pcre2_string_utils.c", "src/pcre2_study.c", "src/pcre2_substitute.c",
                   "src/pcre2_substring.c", "src/pcre2_tables.c", "src/pcre2_ucd.c", "src/pcre2_valid_utf.c", "src/pcre2_xclass.c", "src/pcre2posix.c" },
        .program_units = { "src/pcre2test.c" },
    },
};

// The run's own directory. It is new each time, so that no object, archive or output of an earlier run in the same --tmp can pass for one
// that a compiler or a program should have written now.
static char wf_lib_root[PATH_MAX];

// The directory of LIBRARY's files, or of what COMPILER made of them.
static void wf_lib_directory(char* text, size_t size, WfLibrary library, const char* compiler)
{
    snprintf(text, size, "%s/%s%s%s", wf_lib_root, wf_lib_sources[library].name, compiler != NULL ? "/" : "", compiler != NULL ? compiler : "");
}

// Compiles UNIT, the program's or the archive's, to the object at OBJECT.
static pid_t wf_lib_compile(const WfGateCfg* cfg, WfLibrary library, WfLibCompiler compiler, const char* unit, bool program, const char* object, const char* log)
{
    const WfLibSource* const lib = &wf_lib_sources[library];
    char dir[PATH_MAX], source[PATH_MAX + 128], include[4][PATH_MAX + 32];
    wf_lib_directory(dir, sizeof(dir), library, NULL);
    if (unit[0] == '@')
    {
        snprintf(source, sizeof(source), "%s/src/samples/compiler/libraries/%s", cfg->repo, unit + 1);
    }
    else if (unit[0] == '+')
    {
        snprintf(source, sizeof(source), "%s/%s", dir, unit + 1);
    }
    else
    {
        snprintf(source, sizeof(source), "%s/%s/%s", cfg->libraries, lib->name, unit);
    }
    snprintf(include[0], sizeof(include[0]), "-I%s", dir);
    snprintf(include[1], sizeof(include[1]), "-I%s/%s", cfg->libraries, lib->name);
    snprintf(include[2], sizeof(include[2]), "-I%s/%s/src", cfg->libraries, lib->name);
    snprintf(include[3], sizeof(include[3]), "-I%s/zlib", cfg->libraries);
    const char* const compilers[WF_LIB_COMPILERS] = { cfg->clang_bin, cfg->wf_cc_bin, cfg->wf_opt_cc_bin };
    char* av[24] = { (char*)compilers[compiler], compiler == WF_LIB_OPT ? "-O2" : "-O0", "-w", "-c", source, "-o", (char*)object, include[0], include[1] };
    uint32_t k = 9u;
    if (library == WF_LIB_PCRE2)
    {
        av[k++] = include[2];
    }
    if (library == WF_LIB_PNG)
    {
        av[k++] = include[3];
    }
    for (uint32_t i = 0u; i < 8u && lib->flags[i] != NULL; i += 1u)
    {
        // pcre2test.c asks for no width: it is for all three.
        if (!program || library != WF_LIB_PCRE2 || strncmp(lib->flags[i], "-DPCRE2_CODE", 12u) != 0)
        {
            av[k++] = (char*)lib->flags[i];
        }
    }
    return wf_spawn_proc(av, dir, NULL, log, log, NULL, 0u, BUSTER_WF_LIB_SECONDS);
}

// What upstream's build scripts would make: the files that it has for a build without them, under the names that the sources include.
static bool wf_lib_prepare(const WfGateCfg* cfg, WfLibrary library, const char* dir)
{
    static const struct
    {
        WfLibrary library;
        const char* from;
        const char* to;
    } files[] = {
        { WF_LIB_PNG, "scripts/pnglibconf.h.prebuilt", "pnglibconf.h" },
        { WF_LIB_PCRE2, "src/config.h.generic", "config.h" },
        { WF_LIB_PCRE2, "src/pcre2.h.generic", "pcre2.h" },
        { WF_LIB_PCRE2, "src/pcre2_chartables.c.dist", "pcre2_chartables.c" },
    };
    bool ok = true;
    for (uint32_t i = 0u; i < sizeof(files) / sizeof(files[0]) && ok; i += 1u)
    {
        if (files[i].library == library)
        {
            char from[PATH_MAX + 64], to[PATH_MAX + 64];
            snprintf(from, sizeof(from), "%s/%s/%s", cfg->libraries, wf_lib_sources[library].name, files[i].from);
            snprintf(to, sizeof(to), "%s/%s", dir, files[i].to);
            ok = wf_copy_file(from, to);
            if (!ok)
            {
                fprintf(stderr, "[libraries] FAIL: can't copy %s to %s\n", from, to);
            }
        }
    }
    return ok;
}

// COMPILER's archive of LIBRARY, lib.a, and the objects of its programs, program_N.o. The members are in the order of the list.
static bool wf_lib_make(const WfGateCfg* cfg, WfLibrary library, WfLibCompiler compiler)
{
    const WfLibSource* const lib = &wf_lib_sources[library];
    char dir[PATH_MAX], archive[PATH_MAX + 32], log[PATH_MAX + 32];
    static char objects[BUSTER_WF_LIB_UNITS + 4u][PATH_MAX + 32];
    static char logs[BUSTER_WF_LIB_UNITS + 4u][PATH_MAX + 32];
    const char* names[BUSTER_WF_LIB_UNITS + 4u];
    char* av[BUSTER_WF_LIB_UNITS + 8u] = { "ar", "rcsD", archive };
    wf_lib_directory(dir, sizeof(dir), library, wf_lib_compilers[compiler]);
    snprintf(archive, sizeof(archive), "%s/lib.a", dir);
    snprintf(log, sizeof(log), "%s/ar.log", dir);
    bool ok = wf_mkdir_p(dir);
    uint32_t members = 0u;
    uint32_t count = 0u;
    while (members < BUSTER_WF_LIB_UNITS && lib->units[members] != NULL)
    {
        snprintf(objects[members], sizeof(objects[members]), "%s/unit_%02u.o", dir, members);
        names[members] = lib->units[members];
        av[3u + members] = objects[members];
        members += 1u;
    }
    count = members;
    for (uint32_t i = 0u; i < 4u && lib->program_units[i] != NULL; i += 1u)
    {
        snprintf(objects[count], sizeof(objects[count]), "%s/program_%u.o", dir, i);
        names[count] = lib->program_units[i];
        count += 1u;
    }
    pid_t pids[BUSTER_WF_LIB_JOBS];
    for (uint32_t first = 0u; first < count && ok; first += BUSTER_WF_LIB_JOBS)
    {
        const uint32_t end = count - first < BUSTER_WF_LIB_JOBS ? count : first + BUSTER_WF_LIB_JOBS;
        for (uint32_t i = first; i < end; i += 1u)
        {
            snprintf(logs[i], sizeof(logs[i]), "%s/unit_%02u.log", dir, i);
            pids[i - first] = wf_lib_compile(cfg, library, compiler, names[i], i >= members, objects[i], logs[i]);
        }
        for (uint32_t i = first; i < end; i += 1u)
        {
            if (wf_wait_proc(pids[i - first]) != 0)
            {
                fprintf(stderr, "[libraries] FAIL: %s doesn't compile %s's %s:\n", wf_lib_compilers[compiler], lib->name, names[i]);
                wf_print_file_tail(logs[i], 2048u);
                ok = false;
            }
        }
    }
    if (ok && wf_run_proc(av, dir, NULL, log, log, NULL, 0u, BUSTER_WF_LIB_SECONDS) != 0)
    {
        fprintf(stderr, "[libraries] FAIL: ar on %s's objects of %s:\n", wf_lib_compilers[compiler], lib->name);
        wf_print_file_tail(log, 2048u);
        ok = false;
    }
    return ok;
}

// The path of BUILD's program I of LIBRARY.
static void wf_lib_program(char* text, size_t size, WfLibrary library, const WfLibBuild* build, uint32_t i)
{
    char dir[PATH_MAX];
    wf_lib_directory(dir, sizeof(dir), library, NULL);
    snprintf(text, size, "%s/%s_%u", dir, build->name, i);
}

// Links them all. The archives are named by their paths, so that no library of the host's can take their place.
static bool wf_lib_link(const WfGateCfg* cfg, WfLibrary library)
{
    bool ok = true;
    for (uint32_t b = 0u; b < BUSTER_WF_LIB_BUILDS && ok; b += 1u)
    {
        const WfLibBuild* const build = &wf_lib_builds[b];
        char dir[PATH_MAX], zlib[PATH_MAX], archive[PATH_MAX + 32], zlib_archive[PATH_MAX + 32], log[PATH_MAX + 64];
        wf_lib_directory(dir, sizeof(dir), library, wf_lib_compilers[build->compiler]);
        wf_lib_directory(zlib, sizeof(zlib), WF_LIB_ZLIB, wf_lib_compilers[build->compiler]);
        snprintf(archive, sizeof(archive), "%s/lib.a", dir);
        snprintf(zlib_archive, sizeof(zlib_archive), "%s/lib.a", zlib);
        snprintf(log, sizeof(log), "%s/%s.log", dir, build->name);
        for (uint32_t i = 0u; i < 4u && wf_lib_sources[library].program_units[i] != NULL && ok; i += 1u)
        {
            char object[PATH_MAX + 32], program[PATH_MAX + 64];
            snprintf(object, sizeof(object), "%s/program_%u.o", dir, i);
            wf_lib_program(program, sizeof(program), library, build, i);
            char* png[] = { object, archive, zlib_archive, "-lm", "-o", program, NULL };
            char* other[] = { object, archive, "-o", program, NULL };
            ok = wf_link(cfg, library == WF_LIB_PNG ? png : other, build->external, dir, log, BUSTER_WF_LIB_SECONDS);
            if (!ok)
            {
                fprintf(stderr, "[libraries] FAIL: the link of %s:\n", program);
                wf_print_file_tail(log, 2048u);
            }
        }
    }
    return ok;
}

// Runs AV in DIR and compares what it prints with the file WANT.
static bool wf_lib_prints(char* const* av, const char* dir, const char* want)
{
    char out[PATH_MAX + 32], log[PATH_MAX + 32];
    snprintf(out, sizeof(out), "%s/run.out", dir);
    snprintf(log, sizeof(log), "%s/run.log", dir);
    const bool ok = wf_run_proc(av, dir, "/dev/null", out, log, NULL, 0u, BUSTER_WF_LIB_SECONDS) == 0 && wf_files_equal(out, want);
    if (!ok)
    {
        fprintf(stderr, "[libraries] FAIL: %s %s %s doesn't print %s, but:\n", av[0], av[1] != NULL ? av[1] : "", av[1] != NULL && av[2] != NULL ? av[2] : "", want);
        wf_print_file_tail(out, 2048u);
        wf_print_file_tail(log, 2048u);
    }
    return ok;
}

static bool wf_lib_zlib(const WfGateCfg* cfg)
{
    char dir[PATH_MAX], want[PATH_MAX + 64], example[PATH_MAX + 64], log[PATH_MAX + 32];
    char programs[BUSTER_WF_LIB_BUILDS][PATH_MAX + 64], packed[BUSTER_WF_LIB_BUILDS][PATH_MAX + 64];
    wf_lib_directory(dir, sizeof(dir), WF_LIB_ZLIB, NULL);
    snprintf(want, sizeof(want), "%s/src/samples/compiler/libraries/zlib_round_trip.txt", cfg->repo);
    snprintf(example, sizeof(example), "%s/src/samples/compiler/libraries/zlib_example.txt", cfg->repo);
    snprintf(log, sizeof(log), "%s/pack.log", dir);
    bool ok = true;
    for (uint32_t b = 0u; b < BUSTER_WF_LIB_BUILDS && ok; b += 1u)
    {
        char program[PATH_MAX + 64];
        wf_lib_program(program, sizeof(program), WF_LIB_ZLIB, &wf_lib_builds[b], 0u);
        wf_lib_program(programs[b], sizeof(programs[b]), WF_LIB_ZLIB, &wf_lib_builds[b], 1u);
        snprintf(packed[b], sizeof(packed[b]), "%s/%s.packed", dir, wf_lib_builds[b].name);
        char* run[] = { program, NULL };
        char* pack[] = { programs[b], "pack", packed[b], NULL };
        ok = wf_lib_prints(run, dir, example);
        if (ok && wf_run_proc(pack, dir, "/dev/null", log, log, NULL, 0u, BUSTER_WF_LIB_SECONDS) != 0)
        {
            fprintf(stderr, "[libraries] FAIL: %s can't compress the ten inputs\n", programs[b]);
            ok = false;
        }
    }
    // The first build is clang's: each of the engine's reads what that one packed, and that one what each of them packed.
    for (uint32_t b = 1u; b < BUSTER_WF_LIB_BUILDS && ok; b += 1u)
    {
        char* from_clang[] = { programs[b], "unpack", packed[0], NULL };
        char* from_engine[] = { programs[0], "unpack", packed[b], NULL };
        ok = wf_lib_prints(from_clang, dir, want) && wf_lib_prints(from_engine, dir, want);
    }
    return ok;
}

// Says at which pixel the images of the file GOT differ from clang's, WANT: four of 32 by 32 pixels.
static void wf_lib_show_pixel(const char* got, const char* want, const char* const* images)
{
    FILE* const a = fopen(got, "rb");
    FILE* const b = fopen(want, "rb");
    int left = 0;
    int right = 0;
    uint32_t at = 0u;
    while (a != NULL && b != NULL && left == right && left != EOF)
    {
        left = fgetc(a);
        right = fgetc(b);
        at += 1u;
    }
    if (left != right)
    {
        at -= 1u;
        const uint32_t pixel = at / 4u % 1024u;
        fprintf(stderr, "[libraries] FAIL: %s: %s, column %u, row %u, %s: %d, and clang's build has %d\n", got, at / 4096u < 4u ? images[at / 4096u] : "after the images",
                pixel % 32u, pixel / 32u, (const char* const[4]){ "red", "green", "blue", "alpha" }[at % 4u], left, right);
    }
    if (a != NULL)
    {
        fclose(a);
    }
    if (b != NULL)
    {
        fclose(b);
    }
}

static bool wf_lib_png(const WfGateCfg* cfg)
{
    // Gray, palette with transparency, RGB and RGBA.
    static const char* const images[4] = { "basn0g08.png", "ftbbn3p08.png", "basn2c08.png", "basn6a08.png" };
    char dir[PATH_MAX], want[PATH_MAX + 64], log[PATH_MAX + 32], reference[PATH_MAX + 64], test_image[PATH_MAX + 32], paths[4][PATH_MAX + 64];
    wf_lib_directory(dir, sizeof(dir), WF_LIB_PNG, NULL);
    snprintf(want, sizeof(want), "%s/src/samples/compiler/libraries/png_pixels.txt", cfg->repo);
    snprintf(log, sizeof(log), "%s/pngtest.log", dir);
    snprintf(test_image, sizeof(test_image), "%s/libpng/pngtest.png", cfg->libraries);
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        snprintf(paths[i], sizeof(paths[i]), "%s/libpng/contrib/pngsuite/%s", cfg->libraries, images[i]);
    }
    bool ok = true;
    for (uint32_t b = 0u; b < BUSTER_WF_LIB_BUILDS && ok; b += 1u)
    {
        char test[PATH_MAX + 64], program[PATH_MAX + 64], pixels[PATH_MAX + 64];
        wf_lib_program(test, sizeof(test), WF_LIB_PNG, &wf_lib_builds[b], 0u);
        wf_lib_program(program, sizeof(program), WF_LIB_PNG, &wf_lib_builds[b], 1u);
        snprintf(b == 0u ? reference : pixels, sizeof(pixels), "%s/%s.rgba", dir, wf_lib_builds[b].name);
        char* run[] = { program, b == 0u ? reference : pixels, paths[0], paths[1], paths[2], paths[3], NULL };
        char* self[] = { test, test_image, NULL };
        ok = wf_lib_prints(run, dir, want);
        if (b != 0u && !wf_files_equal(pixels, reference))
        {
            wf_lib_show_pixel(pixels, reference, images);
            ok = false;
        }
        if (ok && (wf_run_proc(self, dir, "/dev/null", log, log, NULL, 0u, BUSTER_WF_LIB_SECONDS) != 0 || !wf_file_has(log, "libpng passes test")))
        {
            fprintf(stderr, "[libraries] FAIL: %s %s:\n", test, test_image);
            wf_print_file_tail(log, 2048u);
            ok = false;
        }
    }
    return ok;
}

static bool wf_lib_pcre2(const WfGateCfg* cfg)
{
    // Matches with captures and patterns without one, the same with Unicode, Unicode's options and errors, and the other matcher.
    static const uint32_t tests[4] = { 1u, 4u, 5u, 6u };
    char dir[PATH_MAX];
    wf_lib_directory(dir, sizeof(dir), WF_LIB_PCRE2, NULL);
    bool ok = true;
    for (uint32_t b = 0u; b < BUSTER_WF_LIB_BUILDS && ok; b += 1u)
    {
        char program[PATH_MAX + 64];
        wf_lib_program(program, sizeof(program), WF_LIB_PCRE2, &wf_lib_builds[b], 0u);
        for (uint32_t t = 0u; t < 4u && ok; t += 1u)
        {
            char input[PATH_MAX + 64], want[PATH_MAX + 64], out[PATH_MAX + 128], log[PATH_MAX + 32];
            snprintf(input, sizeof(input), "%s/pcre2/testdata/testinput%u", cfg->libraries, tests[t]);
            snprintf(want, sizeof(want), "%s/pcre2/testdata/testoutput%u", cfg->libraries, tests[t]);
            snprintf(out, sizeof(out), "%s/%s.testoutput%u", dir, wf_lib_builds[b].name, tests[t]);
            snprintf(log, sizeof(log), "%s/run.log", dir);
            char* run[] = { program, "-q", "-8", input, out, NULL };
            ok = wf_run_proc(run, dir, "/dev/null", log, log, NULL, 0u, BUSTER_WF_LIB_SECONDS) == 0 && wf_files_equal(out, want);
            if (!ok)
            {
                fprintf(stderr, "[libraries] FAIL: %s isn't %s. Its end:\n", out, want);
                wf_print_file_tail(out, 1024u);
                wf_print_file_tail(log, 2048u);
            }
        }
    }
    return ok;
}

// Runs the three libraries' checks. A run's files stay in the gate's directory, so that a failure can be looked at.
static bool wf_gate_libraries(const WfGateCfg* cfg)
{
    static const struct
    {
        const char* what;
        bool (*run)(const WfGateCfg* cfg);
    } checks[WF_LIB_COUNT] = {
        { "zlib's ten inputs, packed and unpacked across compilers, and its example", wf_lib_zlib },
        { "every pixel of four images with libpng, and its pngtest", wf_lib_png },
        { "four of PCRE2's own test files, 8-bit and without its JIT", wf_lib_pcre2 },
    };
    snprintf(wf_lib_root, sizeof(wf_lib_root), "%s/libraries_XXXXXX", cfg->tmp_dir);
    bool ok = mkdtemp(wf_lib_root) != NULL;
    if (!ok)
    {
        fprintf(stderr, "[libraries] FAIL: can't make a directory in %s\n", cfg->tmp_dir);
    }
    for (uint32_t l = 0u; l < WF_LIB_COUNT && ok; l += 1u)
    {
        const double start = wf_now_sec();
        char dir[PATH_MAX];
        wf_lib_directory(dir, sizeof(dir), (WfLibrary)l, NULL);
        ok = wf_mkdir_p(dir) && wf_lib_prepare(cfg, (WfLibrary)l, dir);
        for (uint32_t c = 0u; c < WF_LIB_COMPILERS && ok; c += 1u)
        {
            ok = wf_lib_make(cfg, (WfLibrary)l, (WfLibCompiler)c);
        }
        ok = ok && wf_lib_link(cfg, (WfLibrary)l) && checks[l].run(cfg);
        if (ok)
        {
            printf("  [libraries] %s PASS in %.2f s\n", checks[l].what, wf_now_sec() - start);
        }
    }
    return ok;
}
