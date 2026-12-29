// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Foreign DWARF through link-foreign (#395, linker/debug.c), in test-foreign. Original C and C++ fixtures are
// compiled with -g by gcc, including explicit zlib compression, and by clang, which
// doesn't, at -O0 and -O2, in DWARF 5 and 4, and with -gz=zlib and -gz=none, and each is linked as a PIE by
// link-foreign on 1 lane, on 8 and by the exact path (--scalar): the same bytes, which run and print what the program
// computes. The C++ fixture's inline functions are COMDAT groups in both units, whose losing copies' DWARF stays with
// tombstones; a link with --gc-sections keeps the DWARF of what it collects the same way; -S leaves the debug sections
// out. A zstd-compressed section (objcopy's, where binutils has it) decompresses and links, and one whose zlib
// stream is damaged is refused, naming their object and section, and so is one that declares no bytes but whose
// stream gives some or isn't one (foreign_debug_test_zero_streams). Excluded debug sections (SHF_EXCLUDE) are left
// out, as GNU ld and lld
// leave them out, and empty ones and empty relocation sections link, also where no other section of their kind has bytes
// and the link has no debug relocation (foreign_debug_test_sections). .debug_names' references to what a link leaves out
// get lld's tombstone there, all ones, from the excluded sections and from code section GC dropped
// (foreign_debug_test_names). A thread-local offset (R_X86_64_DTPOFF32) is a
// signed 32-bit field and an R_X86_64_32 an unsigned one, by the writer's and the immediate paths, each refused past its
// range (foreign_debug_test_offsets). Overlapping debug relocation fields and a second relocation section of one section
// are refused alike on every path, fields out of order link, and a debug section keeps its alignment, compressed or not
// (foreign_debug_test_fields).
// The relocations' check and the writer's batches are checked against one relocation at a time on each debug relocation
// section, ending at a PROT_NONE page, with each rare relocation at each of a batch's lanes, and the writer's with the
// part cut where a chunk boundary would cut it (foreign_debug_test_kernels); and a fixture of fields over nine chunks,
// some cut by the chunks' boundaries, links on every lane count, by the exact path and into a FIFO into the same bytes
// (foreign_debug_test_chunks).
// With --cross-check, ld.lld links the same objects: llvm-dwarfdump --verify finds no error in either output, their
// --statistics agree, .debug_str's and .debug_line_str's sizes too, whose strings are lld's, each once, in another
// order, and gdb, stopped in a function of each, gives the same backtrace, arguments and locals but for addresses.
// The strings' merge is checked against its rule a string at a time, on every lane count (foreign_debug_test_merge),
// and through link-foreign on sections of strings assembled for it (foreign_debug_test_strings).

#define BUSTER_FOREIGN_DEBUG_TEST_STATISTICS 192
// The most relocations a section of the kernels' fixture has (foreign_debug_test_kernels).
#define BUSTER_FOREIGN_DEBUG_TEST_RELOCATIONS 16384

typedef struct ForeignDebugTestSource ForeignDebugTestSource;
struct ForeignDebugTestSource
{
    const char* name;
    const char* text;
};

static const ForeignDebugTestSource foreign_debug_test_sources[] = {
    {
        .name = "dbg_shape.h",
        .text = "struct dbg_shape { int width; int height; };\nstatic inline int dbg_square(int x) { return x * x; }\n",
    },
    {
        .name = "dbg_main.c",
        .text = "#include <stdio.h>\n#include \"dbg_shape.h\"\n"
                "int dbg_sum(const struct dbg_shape* shapes, int count);\n"
                "__thread int dbg_tls = 7;\n"
                "static int dbg_twice(int x) { return 2 * x; }\n"
                "int main(int argc, char** argv)\n{\n"
                "    struct dbg_shape shapes[3] = { { 1, 2 }, { 3, 4 }, { 5, argc } };\n"
                "    int total = dbg_sum(shapes, 3) + dbg_twice(argc) + dbg_tls + dbg_square(argc);\n"
                "    printf(\"total %d %s\\n\", total, argc > 1 ? argv[1] : \"-\");\n"
                "    return 0;\n}\n",
    },
    {
        .name = "dbg_sum.c",
        .text = "#include \"dbg_shape.h\"\n"
                "int dbg_sum(const struct dbg_shape* shapes, int count)\n{\n"
                "    int total = 0;\n"
                "    for (int i = 0; i < count; i += 1)\n    {\n"
                "        int area = shapes[i].width * shapes[i].height;\n"
                "        total += area + dbg_square(i);\n"
                "    }\n"
                "    return total;\n}\n"
                "int dbg_unused(int x) { return dbg_square(x) + 1; }\n",
    },
    {
        .name = "dbg_a.cpp",
        .text = "#include <cstdio>\n"
                "template <typename T> T dbg_max(T a, T b) { return a > b ? a : b; }\n"
                "inline int dbg_clamp(int x) { return dbg_max(x, 0); }\n"
                "int dbg_other(int x);\n"
                "int main(int argc, char**) { std::printf(\"max %d %d\\n\", dbg_clamp(argc - 3), dbg_other(argc)); return 0; }\n",
    },
    {
        .name = "dbg_b.cpp",
        .text = "template <typename T> T dbg_max(T a, T b) { return a > b ? a : b; }\n"
                "inline int dbg_clamp(int x) { return dbg_max(x, 0); }\n"
                "int dbg_other(int x) { return dbg_clamp(x + 4) + dbg_max(x, 2); }\n",
    },
};

typedef struct ForeignDebugTestVariant ForeignDebugTestVariant;
struct ForeignDebugTestVariant
{
    const char* name;
    const char* compiler;
    const char* flags[4];
    bool cxx;
    // Linked with --gc-sections, which collects dbg_unused.
    bool gc;
};

static const ForeignDebugTestVariant foreign_debug_test_variants[] = {
    { .name = "gcc-O0", .compiler = "gcc", .flags = { "-g", "-O0" } },
    { .name = "gcc-O2", .compiler = "gcc", .flags = { "-g", "-O2", "-gz=zlib" } },
    { .name = "gcc-dwarf4", .compiler = "gcc", .flags = { "-g", "-O2", "-gdwarf-4" } },
    { .name = "gcc-uncompressed", .compiler = "gcc", .flags = { "-g", "-O2", "-gz=none" } },
    { .name = "gcc-gc", .compiler = "gcc", .flags = { "-g", "-O2", "-ffunction-sections" }, .gc = true },
    { .name = "clang-O2", .compiler = "clang", .flags = { "-g", "-O2" } },
    { .name = "clang-zlib", .compiler = "clang", .flags = { "-g", "-O2", "-gz=zlib" } },
    { .name = "clang-dwarf4", .compiler = "clang", .flags = { "-g", "-O0", "-gdwarf-4" } },
    { .name = "gxx-O0", .compiler = "g++", .flags = { "-g", "-O0" }, .cxx = true },
    { .name = "clangxx-O0", .compiler = "clang++", .flags = { "-g", "-O0" }, .cxx = true },
};

// A program's output.
static const char* const foreign_debug_test_expected[2] = { "total 34 -\n", "max 0 7\n" };

// Where gdb stops in a variant's program, so that every local it prints holds what the program put there: at
// dbg_other in the C++ program, which has none; at dbg_sum in an optimized C one, whose locations give the values; and
// in an -O0 one at dbg_sum's first add to its total (at the function's first line, its `total` was the stack's leftover
// bytes, which differ between two executables whose startups leave different ones). An optimized build's line 8 shares
// its address with line 7, and gdb moves a breakpoint there to a line the run doesn't reach.
static const char* foreign_debug_test_stop(const ForeignDebugTestVariant* variant)
{
    bool unoptimized = false;
    for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(variant->flags) && variant->flags[f] != 0; f += 1)
    {
        unoptimized = unoptimized || strcmp(variant->flags[f], "-O0") == 0;
    }
    return variant->cxx ? "dbg_other" : unoptimized ? "dbg_sum.c:8" : "dbg_sum";
}

// The pairs "key": value of llvm-dwarfdump --statistics' JSON, as "key=value" rows, sorted, but the file's name.
typedef struct ForeignDebugTestStatistics ForeignDebugTestStatistics;
struct ForeignDebugTestStatistics
{
    char rows[BUSTER_FOREIGN_DEBUG_TEST_STATISTICS][192];
    uint32_t count;
};

static int foreign_debug_test_compare_rows(const void* a, const void* b)
{
    return strcmp((const char*)a, (const char*)b);
}

static void foreign_debug_test_statistics(String8 json, ForeignDebugTestStatistics* statistics)
{
    statistics->count = 0;
    const char* at = json.pointer;
    const char* end = json.pointer != 0 ? json.pointer + json.length : 0;
    while (at != 0 && at < end && statistics->count < BUSTER_FOREIGN_DEBUG_TEST_STATISTICS)
    {
        const char* key = memchr(at, '"', (uint64_t)(end - at));
        const char* key_end = key != 0 ? memchr(key + 1, '"', (uint64_t)(end - key - 1)) : 0;
        const char* value = key_end != 0 ? key_end + 1 : 0;
        while (value != 0 && value < end && (*value == ':' || *value == ' '))
        {
            value += 1;
        }
        const char* value_end = value;
        while (value_end != 0 && value_end < end && *value_end != ',' && *value_end != '}' && *value_end != '\n')
        {
            value_end += 1;
        }
        if (key_end != 0)
        {
            const int key_length = (int)(key_end - key - 1);
            const bool skipped = key_length == 4 && memcmp(key + 1, "file", 4) == 0;
            if (!skipped)
            {
                snprintf(statistics->rows[statistics->count], sizeof(statistics->rows[0]), "%.*s=%.*s", key_length, key + 1, (int)(value_end - value), value);
                statistics->count += 1;
            }
        }
        at = value_end != 0 && value_end < end ? value_end + 1 : end;
    }
    qsort(statistics->rows, statistics->count, sizeof(statistics->rows[0]), foreign_debug_test_compare_rows);
}

// gdb's transcript without its addresses (each 0x and the hex digits after it) and process numbers.
static void foreign_debug_test_normalize(String8 text, char* normalized, uint64_t capacity)
{
    uint64_t used = 0;
    for (uint64_t i = 0; text.pointer != 0 && i < text.length && used + 1 < capacity; i += 1)
    {
        const bool hex = text.pointer[i] == '0' && i + 1 < text.length && text.pointer[i + 1] == 'x';
        const bool process = i + 8 <= text.length && memcmp(text.pointer + i, "process ", 8) == 0;
        if (hex || process)
        {
            i += hex ? 2 : 8;
            while (i < text.length && ((text.pointer[i] >= '0' && text.pointer[i] <= '9') || (text.pointer[i] >= 'a' && text.pointer[i] <= 'f')))
            {
                i += 1;
            }
            i -= 1;
            normalized[used] = '#';
            used += 1;
        }
        else
        {
            normalized[used] = text.pointer[i];
            used += 1;
        }
    }
    normalized[used] = 0;
}

static int foreign_debug_test_compare_strings(const void* a, const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

// Whether section `name` of two outputs holds the same strings, each once in each: both without the section, or their
// strings, sorted, the same and without a repeat.
static bool foreign_debug_test_same_strings(String8 ours, String8 theirs, const char* name, Arena* arena)
{
    const uint64_t mark = arena->length;
    const String8 files[2] = { ours, theirs };
    const char** strings[2] = { 0 };
    uint64_t counts[2] = { 0 };
    bool present[2] = { false, false };
    bool result = true;
    for (uint32_t side = 0; result && side < 2; side += 1)
    {
        const DynamicTestImage image = dynamic_test_image(files[side]);
        const Elf64_Shdr* section = dynamic_test_section(&image, name);
        const char* bytes = (const char*)dynamic_test_bytes(&image, section);
        const uint64_t size = section != 0 ? section->sh_size : 0;
        present[side] = section != 0;
        strings[side] = BUSTER_ARENA_PUSH_ARRAY(arena, const char*, size + 1);
        result = image.valid && strings[side] != 0 && (size == 0 || bytes[size - 1] == 0);
        for (uint64_t at = 0; result && at < size; at += strlen(bytes + at) + 1)
        {
            strings[side][counts[side]] = bytes + at;
            counts[side] += 1;
        }
        if (result)
        {
            qsort(strings[side], counts[side], sizeof(const char*), foreign_debug_test_compare_strings);
        }
    }
    result = result && present[0] == present[1] && counts[0] == counts[1];
    for (uint64_t i = 0; result && i < counts[0]; i += 1)
    {
        result = strcmp(strings[0][i], strings[1][i]) == 0 && (i == 0 || strcmp(strings[0][i], strings[0][i - 1]) != 0);
    }
    arena_pop_to(arena, mark);
    return result;
}

// The sizes of an output's debug sections, as "name size" lines in the names' order (linkers order them their own
// ways).
static void foreign_debug_test_sizes(String8 file, char* sizes, uint64_t capacity, bool* any)
{
    const DynamicTestImage image = dynamic_test_image(file);
    char lines[32][96];
    uint32_t count = 0;
    *any = false;
    for (uint32_t i = 1; image.valid && i < image.header->e_shnum; i += 1)
    {
        const Elf64_Shdr* section = &image.section_headers[i];
        const char* name = image.names + section->sh_name;
        const bool debug = strncmp(name, ".debug_", 7) == 0;
        *any = *any || debug;
        if (debug && count < BUSTER_ARRAY_LENGTH(lines))
        {
            snprintf(lines[count], sizeof(lines[0]), "%s %llu\n", name, (unsigned long long)section->sh_size);
            count += 1;
        }
    }
    qsort(lines, count, sizeof(lines[0]), foreign_debug_test_compare_rows);
    uint64_t used = 0;
    sizes[0] = 0;
    for (uint32_t i = 0; i < count && used < capacity; i += 1)
    {
        used += (uint64_t)snprintf(sizes + used, capacity - used, "%s", lines[i]);
    }
}

// The lines of llvm-dwarfdump --verify's report that count its errors, or "none" when it found none; 0 for a report that
// isn't one.
static const char* foreign_debug_test_verdict(String8 report, char* verdict, uint64_t capacity)
{
    const char* result = 0;
    if (report.pointer != 0 && strstr(report.pointer, "No errors.") != 0)
    {
        result = "none";
    }
    else if (report.pointer != 0 && strstr(report.pointer, "Errors detected.") != 0)
    {
        uint64_t used = 0;
        verdict[0] = 0;
        for (const char* line = strstr(report.pointer, "error: "); line != 0 && used < capacity; line = strstr(line + 1, "error: "))
        {
            const char* end = strchr(line, '\n');
            const uint64_t length = end != 0 ? (uint64_t)(end - line) : strlen(line);
            const bool counted = memmem(line, length, "occurred", 8) != 0;
            used += counted ? (uint64_t)snprintf(verdict + used, capacity - used, "%.*s\n", (int)length, line) : 0;
        }
        result = verdict;
    }
    return result;
}

static void foreign_debug_test_variant(ForeignTestTally* tally, const char* directory, const ForeignDebugTestVariant* variant, ForeignTestSystem* system, bool cross_check,
                                       Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
    bool ready = line != 0;
    foreign_test_expect(tally, ready, "room for a variant's line", variant->name);
    if (ready)
    {
        *line = (ForeignTestLine){ 0 };
        foreign_test_pie_begin(line, system);
    }
    // The C program's units, or the C++ one's.
    const uint32_t first = variant->cxx ? 3 : 1;
    for (uint32_t s = first; ready && s < first + 2; s += 1)
    {
        ForeignTestPath source;
        ForeignTestPath object;
        ForeignTestPath errors;
        snprintf(source, sizeof(source), "%s/%s", directory, foreign_debug_test_sources[s].name);
        snprintf(object, sizeof(object), "%s/%s-%s.o", directory, variant->name, foreign_debug_test_sources[s].name);
        snprintf(errors, sizeof(errors), "%s.err", object);
        char include[BUSTER_FOREIGN_TEST_PATH_BYTES + 2];
        snprintf(include, sizeof(include), "-I%s", directory);
        char* arguments[16] = { (char*)variant->compiler, (char*)"-c" };
        uint32_t count = 2;
        for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(variant->flags) && variant->flags[f] != 0; f += 1)
        {
            arguments[count] = (char*)variant->flags[f];
            count += 1;
        }
        arguments[count] = include;
        arguments[count + 1] = source;
        arguments[count + 2] = (char*)"-o";
        arguments[count + 3] = object;
        ready = test_run(arguments, "/dev/null", errors) == 0;
        foreign_test_expect(tally, ready, "compile a -g fixture", object);
        char name[256];
        snprintf(name, sizeof(name), "%s-%s.o", variant->name, foreign_debug_test_sources[s].name);
        foreign_test_add(line, foreign_test_path(directory, name, arena), true, true);
    }
    if (ready && variant->cxx)
    {
        foreign_test_add(line, (char*)"-lstdc++", true, true);
        foreign_test_add(line, (char*)"-lm", true, true);
    }
    if (ready)
    {
        foreign_test_pie_end(line, system);
    }
    // link-foreign on 1 lane, on 8, and with -S.
    static const char* const ways[3] = { "--lanes=1", "--lanes=8", "-S" };
    String8 files[4] = { 0 };
    for (uint32_t way = 0; ready && way < 3; way += 1)
    {
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(output, sizeof(output), "%s/%s.out%u", directory, variant->name, way);
        snprintf(errors, sizeof(errors), "%s.err", output);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        uint32_t count = 0;
        static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" };
        for (uint32_t i = 0; arguments != 0 && i < BUSTER_ARRAY_LENGTH(head); i += 1)
        {
            arguments[count] = (char*)head[i];
            count += 1;
        }
        if (arguments != 0)
        {
            arguments[count] = (char*)ways[way];
            arguments[count + 1] = variant->gc ? (char*)"--gc-sections" : (char*)"--no-gc-sections";
            arguments[count + 2] = (char*)"-o";
            arguments[count + 3] = output;
            count += 4;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count] = line->ours[i];
                count += 1;
            }
            arguments[count] = 0;
        }
        const bool linked = arguments != 0 && test_run(arguments, "/dev/null", errors) == 0;
        foreign_test_expect(tally, linked, "link-foreign links the -g objects", errors);
        files[way] = linked ? foreign_test_read(arena, output) : (String8){ 0 };
        if (linked)
        {
            ForeignTestPath run_output;
            snprintf(run_output, sizeof(run_output), "%s.run", output);
            char* run[] = { output, 0 };
            const bool ran = test_run(run, run_output, "/dev/null") == 0;
            const String8 printed = foreign_test_read(arena, run_output);
            const char* expected = foreign_debug_test_expected[variant->cxx ? 1 : 0];
            foreign_test_expect(tally, ran && printed.pointer != 0 && strcmp(printed.pointer, expected) == 0, "the program runs and prints what it computes", output);
        }
        bool any = false;
        char sizes[4096];
        foreign_debug_test_sizes(files[way], sizes, sizeof(sizes), &any);
        foreign_test_expect(tally, files[way].pointer == 0 || any == (way != 2), "the debug sections are written, and left out with -S", output);
    }
    for (uint32_t way = 1; ready && way < 2; way += 1)
    {
        foreign_test_expect(tally, files[0].pointer != 0 && files[way].pointer != 0 && files[0].length == files[way].length && memcmp(files[0].pointer, files[way].pointer, files[0].length) == 0,
                            "the same bytes on 8 lanes as on 1", variant->name);
    }
    if (ready && cross_check && files[0].pointer != 0)
    {
        ForeignTestPath ours;
        ForeignTestPath theirs;
        ForeignTestPath errors;
        snprintf(ours, sizeof(ours), "%s/%s.out0", directory, variant->name);
        snprintf(theirs, sizeof(theirs), "%s/%s.lld", directory, variant->name);
        snprintf(errors, sizeof(errors), "%s.err", theirs);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        uint32_t count = 0;
        static const char* const head[] = { "ld.lld", "--hash-style=gnu", "--build-id", "--eh-frame-hdr", "-z", "now", "-z", "relro" };
        for (uint32_t i = 0; arguments != 0 && i < BUSTER_ARRAY_LENGTH(head); i += 1)
        {
            arguments[count] = (char*)head[i];
            count += 1;
        }
        if (arguments != 0)
        {
            arguments[count] = variant->gc ? (char*)"--gc-sections" : (char*)"--no-gc-sections";
            arguments[count + 1] = (char*)"-o";
            arguments[count + 2] = theirs;
            count += 3;
            for (uint32_t i = 0; i < line->their_count; i += 1)
            {
                arguments[count] = line->theirs[i];
                count += 1;
            }
            arguments[count] = 0;
        }
        const bool linked = arguments != 0 && test_run(arguments, "/dev/null", errors) == 0;
        foreign_test_expect(tally, linked, "ld.lld links the same objects", errors);
        const char* outputs[2] = { ours, theirs };
        ForeignDebugTestStatistics* statistics = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDebugTestStatistics, 2);
        char* transcripts[2] = { arena_push(arena, 1u << 16, 1), arena_push(arena, 1u << 16, 1) };
        char* sizes[2] = { arena_push(arena, 4096, 1), arena_push(arena, 4096, 1) };
        // llvm-dwarfdump --verify's errors, which must be lld's output's: none, or (clang++'s tombstoned COMDAT copies'
        // ranges at address 0) the same.
        const char* verdicts[2] = { 0 };
        char verdict_lines[2][1024];
        for (uint32_t side = 0; linked && statistics != 0 && transcripts[1] != 0 && sizes[1] != 0 && side < 2; side += 1)
        {
            ForeignTestPath report;
            snprintf(report, sizeof(report), "%s.verify", outputs[side]);
            char* verify[] = { (char*)"llvm-dwarfdump", (char*)"--verify", (char*)outputs[side], 0 };
            test_run(verify, report, "/dev/null");
            verdicts[side] = foreign_debug_test_verdict(foreign_test_read(arena, report), verdict_lines[side], sizeof(verdict_lines[side]));
            snprintf(report, sizeof(report), "%s.statistics", outputs[side]);
            char* summarize[] = { (char*)"llvm-dwarfdump", (char*)"--statistics", (char*)outputs[side], 0 };
            const bool summarized = test_run(summarize, report, "/dev/null") == 0;
            foreign_test_expect(tally, summarized, "llvm-dwarfdump --statistics", report);
            foreign_debug_test_statistics(foreign_test_read(arena, report), &statistics[side]);
            snprintf(report, sizeof(report), "%s.gdb", outputs[side]);
            char stop[64];
            snprintf(stop, sizeof(stop), "break %s", foreign_debug_test_stop(variant));
            char* gdb[] = { (char*)"gdb", (char*)"-nx", (char*)"-batch", (char*)"-ex", (char*)"set debuginfod enabled off", (char*)"-ex", stop, (char*)"-ex", (char*)"run",
                            (char*)"-ex", (char*)"bt", (char*)"-ex", (char*)"info args", (char*)"-ex", (char*)"info locals", (char*)outputs[side], 0 };
            const bool debugged = test_run(gdb, report, "/dev/null") == 0;
            foreign_test_expect(tally, debugged, "gdb runs the program to a breakpoint", report);
            foreign_debug_test_normalize(foreign_test_read(arena, report), transcripts[side], 1u << 16);
            bool any = false;
            foreign_debug_test_sizes(foreign_test_read(arena, outputs[side]), sizes[side], 4096, &any);
        }
        if (linked && statistics != 0 && transcripts[1] != 0 && sizes[1] != 0)
        {
            bool same = statistics[0].count == statistics[1].count && statistics[0].count != 0;
            for (uint32_t i = 0; same && i < statistics[0].count; i += 1)
            {
                same = strcmp(statistics[0].rows[i], statistics[1].rows[i]) == 0;
            }
            foreign_test_expect(tally, same, "llvm-dwarfdump --statistics agrees with lld's output's", variant->name);
            foreign_test_expect(tally, verdicts[0] != 0 && verdicts[1] != 0 && strcmp(verdicts[0], verdicts[1]) == 0, "llvm-dwarfdump --verify finds lld's output's errors, or none", variant->name);
            // Everything gdb says but the executable's own name.
            const char* ours_name = strrchr(ours, '/');
            const char* theirs_name = strrchr(theirs, '/');
            char* breakpoint = strstr(transcripts[0], "Breakpoint 1, ");
            char* lld_breakpoint = strstr(transcripts[1], "Breakpoint 1, ");
            foreign_test_expect(tally, breakpoint != 0 && lld_breakpoint != 0 && strcmp(breakpoint, lld_breakpoint) == 0 && ours_name != 0 && theirs_name != 0,
                                "gdb's backtrace, arguments and locals as in lld's output", variant->name);
            foreign_test_expect(tally, strcmp(sizes[0], sizes[1]) == 0, "the debug sections of lld's output's sizes, its merged strings' too", variant->name);
            static const char* const merged[] = { ".debug_str", ".debug_line_str" };
            for (uint32_t m = 0; m < BUSTER_ARRAY_LENGTH(merged); m += 1)
            {
                foreign_test_expect(tally, foreign_debug_test_same_strings(foreign_test_read(arena, ours), foreign_test_read(arena, theirs), merged[m], arena),
                                    "the merged strings are lld's, each once, in an order of their own", merged[m]);
            }
        }
    }
    arena_pop_to(arena, mark);
}

// --emit-relocs across lanes (#5932): a link with enough atoms and relocations for the layout lanes to overlap
// must write identical bytes on 1, 2, 3 and 8 lanes, run, and keep sorted in-range .rela.* entries for every
// relocated section. Also covers multi-lane --emit-relocs with DWARF sections.
static void foreign_debug_test_emit_relocs_lanes(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, Arena* arena)
{
    const uint64_t mark = arena->length;
    const uint32_t units = 8;
    const uint32_t per_unit = 2048;
    const uint32_t total = units * per_unit;
    ForeignTestPath errors;
    snprintf(errors, sizeof(errors), "%s/emit_lanes.err", directory);
    ForeignTestPath start_src;
    ForeignTestPath start_obj;
    snprintf(start_src, sizeof(start_src), "%s/emit_lanes_start.s", directory);
    snprintf(start_obj, sizeof(start_obj), "%s/emit_lanes_start.o", directory);
    char start_text[512];
    const int start_len = snprintf(start_text, sizeof(start_text),
                                   ".text\n"
                                   ".globl _start\n"
                                   "_start:\n"
                                   "    call f0\n"
                                   "    call f%u\n"
                                   "    call f%u\n"
                                   "    mov $60, %%eax\n"
                                   "    xor %%edi, %%edi\n"
                                   "    syscall\n",
                                   total / 2, total - 1);
    bool ready = start_len > 0 && (size_t)start_len < sizeof(start_text) && foreign_test_write(start_src, start_text, (uint64_t)start_len);
    if (ready)
    {
        char* assemble[] = {
            (char*)"clang",
            (char*)"-c",
            start_src,
            (char*)"-o",
            start_obj,
            0,
        };
        ready = test_run(assemble, "/dev/null", errors) == 0;
    }
    ForeignTestPath* objects = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestPath, units);
    const uint64_t buf_cap = 1024 * 1024;
    char* buf = BUSTER_ARENA_PUSH_ARRAY(arena, char, buf_cap);
    ready = ready && objects != 0 && buf != 0;
    for (uint32_t u = 0; ready && u < units; u += 1)
    {
        ForeignTestPath src;
        snprintf(src, sizeof(src), "%s/emit_lanes_%u.s", directory, u);
        snprintf(objects[u], sizeof(objects[u]), "%s/emit_lanes_%u.o", directory, u);
        uint64_t pos = 0;
        for (uint32_t j = 0; ready && j < per_unit; j += 1)
        {
            const uint32_t id = u * per_unit + j;
            const int wrote = (id % 8 != 0)
                                  ? snprintf(buf + pos, buf_cap - pos,
                                             ".section .text.f%u,\"ax\",@progbits\n"
                                             ".globl f%u\n"
                                             "f%u:\n"
                                             "    .cfi_startproc\n"
                                             "    lea d%u(%%rip), %%rax\n"
                                             "    call f%u\n"
                                             "    ret\n"
                                             "    .cfi_endproc\n"
                                             ".section .rodata.r%u,\"a\",@progbits\n"
                                             "r%u: .quad f%u\n"
                                             ".section .data.d%u,\"aw\",@progbits\n"
                                             "d%u: .quad r%u\n",
                                             id, id, id, id, id - 1, id, id, id, id, id, id)
                                  : snprintf(buf + pos, buf_cap - pos,
                                             ".section .text.f%u,\"ax\",@progbits\n"
                                             ".globl f%u\n"
                                             "f%u:\n"
                                             "    .cfi_startproc\n"
                                             "    lea d%u(%%rip), %%rax\n"
                                             "    ret\n"
                                             "    .cfi_endproc\n"
                                             ".section .rodata.r%u,\"a\",@progbits\n"
                                             "r%u: .quad f%u\n"
                                             ".section .data.d%u,\"aw\",@progbits\n"
                                             "d%u: .quad r%u\n",
                                             id, id, id, id, id, id, id, id, id, id);
            ready = wrote > 0 && pos + (uint64_t)wrote < buf_cap;
            pos += ready ? (uint64_t)wrote : 0;
        }
        ready = ready && foreign_test_write(src, buf, pos);
        if (ready)
        {
            char* assemble[] = {
                (char*)"clang",
                (char*)"-c",
                src,
                (char*)"-o",
                objects[u],
                0,
            };
            ready = test_run(assemble, "/dev/null", errors) == 0;
        }
    }
    foreign_test_expect(tally, ready, "assemble large --emit-relocs multi-lane fixtures", errors);
    if (ready)
    {
        ForeignTestPath base_out;
        snprintf(base_out, sizeof(base_out), "%s/emit_lanes_1", directory);
        char* args[24];
        uint32_t argc = 0;
        args[argc++] = (char*)"/proc/self/exe";
        args[argc++] = (char*)"link-foreign";
        args[argc++] = (char*)"-static";
        args[argc++] = (char*)"--emit-relocs";
        args[argc++] = (char*)"--lanes=1";
        args[argc++] = (char*)"-o";
        args[argc++] = base_out;
        args[argc++] = start_obj;
        for (uint32_t u = 0; u < units; u += 1)
        {
            args[argc++] = objects[u];
        }
        args[argc] = 0;
        const int base_status = test_run(args, "/dev/null", errors);
        const String8 base_bytes = foreign_test_read(arena, base_out);
        ImportElf elf;
        bool base_ok = base_status == 0 && base_bytes.pointer != 0 && import_elf(&elf, base_bytes, ET_EXEC, NULL).error == IMPORT_ERROR_NONE;
        uint64_t symtab_count = 0;
        for (uint32_t s = 1; base_ok && s < elf.section_count; s += 1)
        {
            const Elf64_Shdr header = import_section_header(&elf, s);
            if (header.sh_type == SHT_SYMTAB)
            {
                symtab_count = header.sh_size / sizeof(Elf64_Sym);
            }
        }
        bool have_text = false;
        bool have_rodata = false;
        bool have_data = false;
        bool have_eh = false;
        bool relas_ok = symtab_count != 0;
        for (uint32_t s = 1; base_ok && s < elf.section_count; s += 1)
        {
            const Elf64_Shdr header = import_section_header(&elf, s);
            if (header.sh_type != SHT_RELA)
            {
                continue;
            }
            const char* name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
            have_text = have_text || strcmp(name, ".rela.text") == 0;
            have_rodata = have_rodata || strcmp(name, ".rela.rodata") == 0;
            have_data = have_data || strcmp(name, ".rela.data") == 0;
            have_eh = have_eh || strcmp(name, ".rela.eh_frame") == 0;
            const bool info_valid = header.sh_info != 0 && header.sh_info < elf.section_count;
            const Elf64_Shdr target = info_valid ? import_section_header(&elf, header.sh_info) : (Elf64_Shdr){ 0 };
            const String8 entries = import_section_bytes(&elf, &header);
            const uint64_t count = header.sh_size / sizeof(Elf64_Rela);
            relas_ok = relas_ok && info_valid && count != 0;
            uint64_t previous = 0;
            for (uint64_t at = 0; relas_ok && at < count; at += 1)
            {
                Elf64_Rela relocation;
                memcpy(&relocation, entries.pointer + at * sizeof(Elf64_Rela), sizeof(relocation));
                relas_ok = relas_ok && (at == 0 || relocation.r_offset > previous);
                previous = relocation.r_offset;
                relas_ok = relas_ok && ELF64_R_SYM(relocation.r_info) < symtab_count && ELF64_R_TYPE(relocation.r_info) != R_X86_64_NONE;
                relas_ok = relas_ok && relocation.r_offset >= target.sh_addr && relocation.r_offset - target.sh_addr < target.sh_size;
            }
        }
        char* run_cmd[] = {
            base_out,
            0,
        };
        const bool ran = base_ok && test_run(run_cmd, "/dev/null", errors) == 0;
        foreign_test_expect(tally, base_ok && have_text && have_rodata && have_data && have_eh && relas_ok && ran,
                            "--emit-relocs 1-lane large static link runs with sorted in-range .rela.{text,rodata,data,eh_frame}", errors);

        static const char* const lane_flags[] = {
            "--lanes=2",
            "--lanes=3",
            "--lanes=8",
        };
        bool all_match = base_ok;
        for (uint32_t round = 0; all_match && round < 4; round += 1)
        {
            for (uint32_t l = 0; all_match && l < BUSTER_ARRAY_LENGTH(lane_flags); l += 1)
            {
                const uint64_t inner = arena->length;
                ForeignTestPath out_l;
                snprintf(out_l, sizeof(out_l), "%s/emit_lanes_r%u_%u", directory, round, l);
                args[4] = (char*)lane_flags[l];
                args[6] = out_l;
                const int status = test_run(args, "/dev/null", errors);
                const String8 bytes = foreign_test_read(arena, out_l);
                all_match = status == 0 && bytes.pointer != 0 && bytes.length == base_bytes.length &&
                            memcmp(bytes.pointer, base_bytes.pointer, base_bytes.length) == 0;
                arena_pop_to(arena, inner);
            }
        }
        foreign_test_expect(tally, all_match, "--emit-relocs writes identical bytes on 1, 2, 3 and 8 lanes for large links", errors);
    }

    // Multi-lane --emit-relocs with DWARF sections (.rela.debug_info) must also match 1 lane byte for byte.
    {
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        ForeignTestPath out1;
        ForeignTestPath out3;
        snprintf(out1, sizeof(out1), "%s/emit_dbg_1", directory);
        snprintf(out3, sizeof(out3), "%s/emit_dbg_3", directory);
        uint32_t count = 0;
        if (line != 0 && arguments != 0)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, foreign_test_path(directory, "gcc-O2-dbg_main.c.o", arena), true, true);
            foreign_test_add(line, foreign_test_path(directory, "gcc-O2-dbg_sum.c.o", arena), true, true);
            foreign_test_pie_end(line, system);
            arguments[count++] = (char*)"/proc/self/exe";
            arguments[count++] = (char*)"link-foreign";
            arguments[count++] = (char*)"-pie";
            arguments[count++] = (char*)"--dynamic-linker";
            arguments[count++] = (char*)"/lib64/ld-linux-x86-64.so.2";
            arguments[count++] = (char*)"--emit-relocs";
            arguments[count++] = (char*)"--lanes=1";
            arguments[count++] = (char*)"-o";
            arguments[count++] = out1;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count++] = line->ours[i];
            }
            arguments[count] = 0;
        }
        const int s1 = arguments != 0 ? test_run(arguments, "/dev/null", errors) : -1;
        if (arguments != 0)
        {
            arguments[6] = (char*)"--lanes=3";
            arguments[8] = out3;
        }
        const int s3 = arguments != 0 ? test_run(arguments, "/dev/null", errors) : -1;
        const String8 b1 = foreign_test_read(arena, out1);
        const String8 b3 = foreign_test_read(arena, out3);
        foreign_test_expect(tally, s1 == 0 && s3 == 0 && b1.pointer != 0 && b3.pointer != 0 && b1.length == b3.length &&
                                   memcmp(b1.pointer, b3.pointer, b1.length) == 0,
                            "--emit-relocs with DWARF writes identical bytes on 1 and 3 lanes", errors);
    }
    arena_pop_to(arena, mark);
}

// Verifies --emit-relocs section symbols and kept relocations (#6104): every STT_SECTION symbol must hold its
// section header's sh_addr (including the image base for SHF_ALLOC sections and 0 for non-alloc sections), and
// recomputing S + A (less P for PC-relative types) for kept relocations against defined/section symbols must
// reproduce the bytes in the output file.
static bool foreign_debug_test_verify_emit_relocs_bytes(String8 bytes, uint16_t elf_type, uint64_t min_alloc_addr, bool require_nonalloc,
                                                        uint64_t* section_symbols_out, uint64_t* section_relocs_out)
{
    ImportElf elf;
    bool ok = bytes.pointer != 0 && import_elf(&elf, bytes, elf_type, NULL).error == IMPORT_ERROR_NONE;
    uint32_t symtab_section = 0;
    String8 symtab_bytes = { 0 };
    uint64_t symtab_count = 0;
    for (uint32_t s = 1; ok && s < elf.section_count; s += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, s);
        if (header.sh_type == SHT_SYMTAB)
        {
            symtab_section = s;
            symtab_bytes = import_section_bytes(&elf, &header);
            symtab_count = header.sh_size / sizeof(Elf64_Sym);
            break;
        }
    }
    ok = ok && symtab_section != 0 && symtab_count != 0 && symtab_bytes.length >= symtab_count * sizeof(Elf64_Sym);
    uint64_t section_symbols = 0;
    uint64_t alloc_section_symbols = 0;
    uint64_t nonalloc_section_symbols = 0;
    for (uint64_t at = 1; ok && at < symtab_count; at += 1)
    {
        Elf64_Sym symbol;
        memcpy(&symbol, symtab_bytes.pointer + at * sizeof(Elf64_Sym), sizeof(symbol));
        if (ELF64_ST_TYPE(symbol.st_info) != STT_SECTION)
        {
            continue;
        }
        const bool valid_shndx = symbol.st_shndx != 0 && symbol.st_shndx < elf.section_count;
        const Elf64_Shdr target = valid_shndx ? import_section_header(&elf, symbol.st_shndx) : (Elf64_Shdr){ 0 };
        const bool alloc = (target.sh_flags & SHF_ALLOC) != 0;
        ok = valid_shndx && symbol.st_value == target.sh_addr;
        ok = ok && (!alloc || symbol.st_value >= min_alloc_addr);
        ok = ok && (alloc || symbol.st_value == 0);
        section_symbols += 1;
        alloc_section_symbols += alloc ? 1 : 0;
        nonalloc_section_symbols += alloc ? 0 : 1;
    }
    ok = ok && alloc_section_symbols != 0 && (!require_nonalloc || nonalloc_section_symbols != 0);
    uint64_t section_relocs = 0;
    for (uint32_t s = 1; ok && s < elf.section_count; s += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, s);
        if (header.sh_type != SHT_RELA || (header.sh_flags & SHF_ALLOC) != 0 || header.sh_link != symtab_section)
        {
            continue;
        }
        const bool valid_target = header.sh_info != 0 && header.sh_info < elf.section_count;
        const Elf64_Shdr target = valid_target ? import_section_header(&elf, header.sh_info) : (Elf64_Shdr){ 0 };
        ok = valid_target && target.sh_type != SHT_NOBITS;
        const String8 entries = ok ? import_section_bytes(&elf, &header) : (String8){ 0 };
        const uint64_t count = header.sh_size / sizeof(Elf64_Rela);
        for (uint64_t at = 0; ok && at < count; at += 1)
        {
            Elf64_Rela relocation;
            memcpy(&relocation, entries.pointer + at * sizeof(Elf64_Rela), sizeof(relocation));
            const uint32_t sym_idx = (uint32_t)ELF64_R_SYM(relocation.r_info);
            const uint32_t type = (uint32_t)ELF64_R_TYPE(relocation.r_info);
            ok = sym_idx < symtab_count && relocation.r_offset >= target.sh_addr && relocation.r_offset - target.sh_addr < target.sh_size;
            if (!ok)
            {
                break;
            }
            Elf64_Sym symbol;
            memcpy(&symbol, symtab_bytes.pointer + (uint64_t)sym_idx * sizeof(Elf64_Sym), sizeof(symbol));
            if (symbol.st_shndx == SHN_UNDEF)
            {
                continue;
            }
            const bool is_section = ELF64_ST_TYPE(symbol.st_info) == STT_SECTION;
            const uint64_t field_off = target.sh_offset + (relocation.r_offset - target.sh_addr);
            const uint64_t s_val = symbol.st_value;
            const int64_t a_val = relocation.r_addend;
            const uint64_t p_val = relocation.r_offset;
            const bool check_abs64 = elf_type == ET_EXEC || (target.sh_flags & SHF_ALLOC) == 0;
            if (type == R_X86_64_64 && check_abs64)
            {
                uint64_t stored = 0;
                ok = field_off + sizeof(stored) <= bytes.length;
                if (ok)
                {
                    memcpy(&stored, bytes.pointer + field_off, sizeof(stored));
                    ok = stored == s_val + (uint64_t)a_val;
                    section_relocs += is_section ? 1 : 0;
                }
            }
            else if (type == R_X86_64_32)
            {
                uint32_t stored = 0;
                ok = field_off + sizeof(stored) <= bytes.length;
                if (ok)
                {
                    memcpy(&stored, bytes.pointer + field_off, sizeof(stored));
                    ok = stored == (uint32_t)(s_val + (uint64_t)a_val);
                    section_relocs += is_section ? 1 : 0;
                }
            }
            else if (type == R_X86_64_32S)
            {
                uint32_t stored = 0;
                ok = field_off + sizeof(stored) <= bytes.length;
                if (ok)
                {
                    memcpy(&stored, bytes.pointer + field_off, sizeof(stored));
                    ok = stored == (uint32_t)(int32_t)((int64_t)s_val + a_val);
                    section_relocs += is_section ? 1 : 0;
                }
            }
            else if (type == R_X86_64_PC32 || type == R_X86_64_PLT32)
            {
                uint32_t stored = 0;
                ok = field_off + sizeof(stored) <= bytes.length;
                if (ok)
                {
                    memcpy(&stored, bytes.pointer + field_off, sizeof(stored));
                    ok = stored == (uint32_t)(int32_t)((int64_t)s_val + a_val - (int64_t)p_val);
                    section_relocs += is_section ? 1 : 0;
                }
            }
            else if (type == R_X86_64_PC64)
            {
                uint64_t stored = 0;
                ok = field_off + sizeof(stored) <= bytes.length;
                if (ok)
                {
                    memcpy(&stored, bytes.pointer + field_off, sizeof(stored));
                    ok = stored == s_val + (uint64_t)a_val - p_val;
                    section_relocs += is_section ? 1 : 0;
                }
            }
        }
    }
    if (section_symbols_out != 0)
    {
        *section_symbols_out = section_symbols;
    }
    if (section_relocs_out != 0)
    {
        *section_relocs_out = section_relocs;
    }
    return ok;
}

// --emit-relocs section symbol values across fixed-address (-static, --image-base, -no-pie) and base-0 (-pie,
// -shared) outputs, recomputing S + A (and S + A - P) against the output bytes alongside ld.lld (#6104).
static void foreign_debug_test_emit_relocs_section_values(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath errors;
    snprintf(errors, sizeof(errors), "%s/emit_sec_val.err", directory);

    // 1. Freestanding static assembly fixture covering R_X86_64_64, 32, 32S, PC32, PC64 against section symbols.
    static const char asm_source[] =
        ".section .rodata,\"a\",@progbits\n"
        ".Lro:\n"
        "    .long 0x11223344\n"
        "    .long 0x55667788\n"
        ".section .data,\"aw\",@progbits\n"
        ".Ldat:\n"
        "    .quad .Lro + 4\n"
        "    .quad .Lbss + 8\n"
        ".Ldat2:\n"
        "    .long .Lro + 4\n"
        "    .quad .Lro - .\n"
        ".section .bss,\"aw\",@nobits\n"
        ".Lbss:\n"
        "    .zero 32\n"
        ".section .text,\"ax\",@progbits\n"
        ".globl _start\n"
        "_start:\n"
        "    .cfi_startproc\n"
        "    movl $.Ldat2, %eax\n"
        "    movq $.Lro, %rcx\n"
        "    lea .Ldat(%rip), %rdx\n"
        "    lea .Lbss(%rip), %rsi\n"
        "    call .Lhelper\n"
        "    mov $60, %eax\n"
        "    xor %edi, %edi\n"
        "    syscall\n"
        "    .cfi_endproc\n"
        ".Lhelper:\n"
        "    .cfi_startproc\n"
        "    mov .Lro(%rip), %eax\n"
        "    ret\n"
        "    .cfi_endproc\n";
    ForeignTestPath asm_src;
    ForeignTestPath asm_obj;
    snprintf(asm_src, sizeof(asm_src), "%s/emit_sec_val.s", directory);
    snprintf(asm_obj, sizeof(asm_obj), "%s/emit_sec_val.o", directory);
    bool asm_ready = foreign_test_write(asm_src, asm_source, sizeof(asm_source) - 1);
    if (asm_ready)
    {
        char* assemble[] = {
            (char*)"clang",
            (char*)"-c",
            asm_src,
            (char*)"-o",
            asm_obj,
            0,
        };
        asm_ready = test_run(assemble, "/dev/null", errors) == 0;
    }
    foreign_test_expect(tally, asm_ready, "assemble --emit-relocs section-value fixture", errors);

    if (asm_ready)
    {
        static const char* const base_flags[2] = {
            0,
            "--image-base=0x800000",
        };
        static const uint64_t expected_bases[2] = {
            BUSTER_EXECUTABLE_BASE,
            0x800000,
        };
        static const char* const labels[2] = {
            "--emit-relocs -static section symbols hold sh_addr and recompute output bytes",
            "--emit-relocs -static --image-base=0x800000 section symbols hold sh_addr and recompute output bytes",
        };
        for (uint32_t b = 0; b < 2; b += 1)
        {
            ForeignTestPath out;
            snprintf(out, sizeof(out), "%s/emit_sec_static_%u", directory, b);
            char* args[10];
            uint32_t argc = 0;
            args[argc++] = (char*)"/proc/self/exe";
            args[argc++] = (char*)"link-foreign";
            args[argc++] = (char*)"-static";
            args[argc++] = (char*)"--emit-relocs";
            args[argc++] = (char*)"--lanes=1";
            if (base_flags[b] != 0)
            {
                args[argc++] = (char*)base_flags[b];
            }
            args[argc++] = (char*)"-o";
            args[argc++] = out;
            args[argc++] = asm_obj;
            args[argc] = 0;
            const int status = test_run(args, "/dev/null", errors);
            const String8 bytes = foreign_test_read(arena, out);
            uint64_t sec_syms = 0;
            uint64_t sec_relocs = 0;
            const bool verified = status == 0 && foreign_debug_test_verify_emit_relocs_bytes(bytes, ET_EXEC, expected_bases[b], false, &sec_syms, &sec_relocs);
            char* run_cmd[] = {
                out,
                0,
            };
            const bool ran = verified && test_run(run_cmd, "/dev/null", errors) == 0;
            foreign_test_expect(tally, verified && sec_syms >= 5 && sec_relocs >= 8 && ran, labels[b], errors);

            if (cross_check)
            {
                ForeignTestPath lld_out;
                snprintf(lld_out, sizeof(lld_out), "%s/emit_sec_static_lld_%u", directory, b);
                char* lld_args[10];
                uint32_t lld_argc = 0;
                lld_args[lld_argc++] = (char*)"ld.lld";
                lld_args[lld_argc++] = (char*)"-static";
                lld_args[lld_argc++] = (char*)"--emit-relocs";
                if (base_flags[b] != 0)
                {
                    lld_args[lld_argc++] = (char*)base_flags[b];
                }
                lld_args[lld_argc++] = (char*)"-o";
                lld_args[lld_argc++] = lld_out;
                lld_args[lld_argc++] = asm_obj;
                lld_args[lld_argc] = 0;
                const int lld_status = test_run(lld_args, "/dev/null", errors);
                const String8 lld_bytes = foreign_test_read(arena, lld_out);
                uint64_t lld_syms = 0;
                uint64_t lld_relocs = 0;
                const uint64_t lld_min = b == 0 ? 0x200000 : expected_bases[b];
                const bool lld_ok = lld_status == 0 && foreign_debug_test_verify_emit_relocs_bytes(lld_bytes, ET_EXEC, lld_min, false, &lld_syms, &lld_relocs);
                foreign_test_expect(tally, lld_ok && lld_syms >= 4 && lld_relocs >= 8,
                                    "ld.lld -static --emit-relocs passes the same relocation recomputation check", errors);
            }
        }
    }

    // 2. Compiled C fixture with -g: -no-pie (fixed address + non-alloc DWARF), -pie, and -shared.
    static const char c_source[] =
        "static const int k_ro = 17;\n"
        "static int k_data = 25;\n"
        "static int k_bss;\n"
        "const int* volatile p_ro = &k_ro;\n"
        "int* volatile p_data = &k_data;\n"
        "int* volatile p_bss = &k_bss;\n"
        "static int add_all(int x) { return x + *p_ro + *p_data + *p_bss; }\n"
        "int main(void) { k_bss = 3; return add_all(5) == 50 ? 0 : 1; }\n";
    ForeignTestPath c_src;
    ForeignTestPath nopie_obj;
    ForeignTestPath pic_obj;
    snprintf(c_src, sizeof(c_src), "%s/emit_sec_c.c", directory);
    snprintf(nopie_obj, sizeof(nopie_obj), "%s/emit_sec_nopie.o", directory);
    snprintf(pic_obj, sizeof(pic_obj), "%s/emit_sec_pic.o", directory);
    bool c_ready = foreign_test_write(c_src, c_source, sizeof(c_source) - 1);
    if (c_ready)
    {
        char* compile_nopie[] = {
            (char*)"clang",
            (char*)"-O1",
            (char*)"-fno-pie",
            (char*)"-g",
            (char*)"-c",
            c_src,
            (char*)"-o",
            nopie_obj,
            0,
        };
        char* compile_pic[] = {
            (char*)"clang",
            (char*)"-O1",
            (char*)"-fPIC",
            (char*)"-g",
            (char*)"-c",
            c_src,
            (char*)"-o",
            pic_obj,
            0,
        };
        c_ready = test_run(compile_nopie, "/dev/null", errors) == 0 && test_run(compile_pic, "/dev/null", errors) == 0;
    }
    foreign_test_expect(tally, c_ready, "compile -fno-pie/-fPIC -g fixtures for --emit-relocs section symbols", errors);

    if (c_ready)
    {
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        const bool alloc_ok = line != 0 && arguments != 0;
        foreign_test_expect(tally, alloc_ok, "room for --emit-relocs -no-pie/-pie link lines", errors);
        if (alloc_ok)
        {
            // -no-pie with DWARF: alloc section symbols >= BUSTER_EXECUTABLE_BASE, non-alloc .debug_* == 0.
            ForeignTestPath nopie_out;
            snprintf(nopie_out, sizeof(nopie_out), "%s/emit_sec_nopie", directory);
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, nopie_obj, true, true);
            foreign_test_pie_end(line, system);
            uint32_t count = 0;
            arguments[count++] = (char*)"/proc/self/exe";
            arguments[count++] = (char*)"link-foreign";
            arguments[count++] = (char*)"-no-pie";
            arguments[count++] = (char*)"--dynamic-linker";
            arguments[count++] = (char*)"/lib64/ld-linux-x86-64.so.2";
            arguments[count++] = (char*)"--emit-relocs";
            arguments[count++] = (char*)"--lanes=1";
            arguments[count++] = (char*)"-o";
            arguments[count++] = nopie_out;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count++] = line->ours[i];
            }
            arguments[count] = 0;
            const int nopie_status = test_run(arguments, "/dev/null", errors);
            const String8 nopie_bytes = foreign_test_read(arena, nopie_out);
            uint64_t nopie_syms = 0;
            uint64_t nopie_relocs = 0;
            const bool nopie_ok = nopie_status == 0 &&
                                  foreign_debug_test_verify_emit_relocs_bytes(nopie_bytes, ET_EXEC, BUSTER_EXECUTABLE_BASE, true, &nopie_syms, &nopie_relocs);
            char* run_nopie[] = {
                nopie_out,
                0,
            };
            const bool nopie_ran = nopie_ok && test_run(run_nopie, "/dev/null", errors) == 0;
            foreign_test_expect(tally, nopie_ok && nopie_syms >= 10 && nopie_relocs >= 4 && nopie_ran,
                                "--emit-relocs -no-pie -g section symbols match sh_addr (alloc and non-alloc) and recompute output bytes", errors);

            if (cross_check)
            {
                ForeignTestPath lld_nopie;
                snprintf(lld_nopie, sizeof(lld_nopie), "%s/emit_sec_nopie_lld", directory);
                uint32_t lld_count = 0;
                arguments[lld_count++] = (char*)"ld.lld";
                arguments[lld_count++] = (char*)"--dynamic-linker";
                arguments[lld_count++] = (char*)"/lib64/ld-linux-x86-64.so.2";
                arguments[lld_count++] = (char*)"--emit-relocs";
                arguments[lld_count++] = (char*)"-o";
                arguments[lld_count++] = lld_nopie;
                for (uint32_t i = 0; i < line->our_count; i += 1)
                {
                    arguments[lld_count++] = line->ours[i];
                }
                arguments[lld_count] = 0;
                const int lld_status = test_run(arguments, "/dev/null", errors);
                const String8 lld_bytes = foreign_test_read(arena, lld_nopie);
                uint64_t lld_syms = 0;
                uint64_t lld_relocs = 0;
                const bool lld_ok = lld_status == 0 && foreign_debug_test_verify_emit_relocs_bytes(lld_bytes, ET_EXEC, 0x200000, true, &lld_syms, &lld_relocs);
                foreign_test_expect(tally, lld_ok && lld_syms >= 8 && lld_relocs >= 4,
                                    "ld.lld -no-pie -g --emit-relocs passes the same relocation recomputation check", errors);
            }

            // -pie with DWARF (base 0).
            ForeignTestPath pie_out;
            snprintf(pie_out, sizeof(pie_out), "%s/emit_sec_pie", directory);
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, pic_obj, true, true);
            foreign_test_pie_end(line, system);
            count = 0;
            arguments[count++] = (char*)"/proc/self/exe";
            arguments[count++] = (char*)"link-foreign";
            arguments[count++] = (char*)"-pie";
            arguments[count++] = (char*)"--dynamic-linker";
            arguments[count++] = (char*)"/lib64/ld-linux-x86-64.so.2";
            arguments[count++] = (char*)"--emit-relocs";
            arguments[count++] = (char*)"--lanes=1";
            arguments[count++] = (char*)"-o";
            arguments[count++] = pie_out;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count++] = line->ours[i];
            }
            arguments[count] = 0;
            const int pie_status = test_run(arguments, "/dev/null", errors);
            const String8 pie_bytes = foreign_test_read(arena, pie_out);
            uint64_t pie_syms = 0;
            uint64_t pie_relocs = 0;
            const bool pie_ok = pie_status == 0 && foreign_debug_test_verify_emit_relocs_bytes(pie_bytes, ET_DYN, 0, true, &pie_syms, &pie_relocs);
            char* run_pie[] = {
                pie_out,
                0,
            };
            const bool pie_ran = pie_ok && test_run(run_pie, "/dev/null", errors) == 0;
            foreign_test_expect(tally, pie_ok && pie_syms >= 10 && pie_relocs >= 4 && pie_ran,
                                "--emit-relocs -pie -g section symbols match sh_addr and recompute output bytes", errors);
        }

        // -shared with DWARF (base 0).
        ForeignTestPath shared_out;
        snprintf(shared_out, sizeof(shared_out), "%s/emit_sec_shared.so", directory);
        char* shared_args[] = {
            (char*)"/proc/self/exe",
            (char*)"link-foreign",
            (char*)"-shared",
            (char*)"--emit-relocs",
            (char*)"--lanes=1",
            (char*)"-o",
            shared_out,
            pic_obj,
            0,
        };
        const int shared_status = test_run(shared_args, "/dev/null", errors);
        const String8 shared_bytes = foreign_test_read(arena, shared_out);
        uint64_t shared_syms = 0;
        uint64_t shared_relocs = 0;
        const bool shared_ok = shared_status == 0 && foreign_debug_test_verify_emit_relocs_bytes(shared_bytes, ET_DYN, 0, true, &shared_syms, &shared_relocs);
        foreign_test_expect(tally, shared_ok && shared_syms >= 5 && shared_relocs >= 2,
                            "--emit-relocs -shared -g section symbols match sh_addr and recompute output bytes", errors);
    }
    arena_pop_to(arena, mark);
}

// --emit-relocs: the dbg fixtures linked with it keep .rela.text and .rela.debug_info over the output's symbols
// (offsets sorted and in their sections, section symbols in .symtab); without it, neither.
static void foreign_debug_test_emit_relocs(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    for (uint32_t with = 0; with < 2; with += 1)
    {
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(output, sizeof(output), "%s/emit-relocs%u", directory, with);
        snprintf(errors, sizeof(errors), "%s.err", output);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        uint32_t count = 0;
        if (line != 0 && arguments != 0)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, foreign_test_path(directory, "gcc-O2-dbg_main.c.o", arena), true, true);
            foreign_test_add(line, foreign_test_path(directory, "gcc-O2-dbg_sum.c.o", arena), true, true);
            foreign_test_pie_end(line, system);
            static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2", "-o" };
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count++] = (char*)head[i];
            }
            arguments[count++] = output;
            if (with != 0)
            {
                arguments[count++] = (char*)"--emit-relocs";
            }
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count++] = line->ours[i];
            }
            arguments[count] = 0;
        }
        const int status = arguments != 0 ? test_run(arguments, "/dev/null", errors) : 0;
        const String8 bytes = foreign_test_read(arena, output);
        ImportElf elf;
        bool checked = status == 0 && bytes.pointer != 0 && import_elf(&elf, bytes, ET_DYN, NULL).error == IMPORT_ERROR_NONE;
        bool have_text_rela = false;
        bool have_debug_rela = false;
        bool ordered = true;
        bool in_range = true;
        bool symbols_ok = true;
        bool section_symbols = false;
        uint64_t symtab_count = 0;
        uint64_t text_addr = 0;
        uint64_t text_size = 0;
        uint64_t debug_size = 0;
        for (uint32_t s = 1; checked && s < elf.section_count; s += 1)
        {
            const Elf64_Shdr header = import_section_header(&elf, s);
            const char* name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
            if (strcmp(name, ".text") == 0)
            {
                text_addr = header.sh_addr;
                text_size = header.sh_size;
            }
            else if (strcmp(name, ".debug_info") == 0)
            {
                debug_size = header.sh_size;
            }
            else if (header.sh_type == SHT_SYMTAB)
            {
                symtab_count = header.sh_size / sizeof(Elf64_Sym);
                const String8 symbols = import_section_bytes(&elf, &header);
                for (uint64_t at = 0; at < symtab_count; at += 1)
                {
                    Elf64_Sym symbol;
                    memcpy(&symbol, symbols.pointer + at * sizeof(Elf64_Sym), sizeof(symbol));
                    section_symbols = section_symbols || ELF64_ST_TYPE(symbol.st_info) == STT_SECTION;
                }
            }
        }
        for (uint32_t s = 1; checked && s < elf.section_count; s += 1)
        {
            const Elf64_Shdr header = import_section_header(&elf, s);
            const char* name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
            const bool text_rela = strcmp(name, ".rela.text") == 0;
            const bool debug_rela = strcmp(name, ".rela.debug_info") == 0;
            if ((text_rela || debug_rela) && header.sh_type == SHT_RELA)
            {
                have_text_rela = have_text_rela || text_rela;
                have_debug_rela = have_debug_rela || debug_rela;
                const String8 entries = import_section_bytes(&elf, &header);
                const uint64_t entries_count = header.sh_size / sizeof(Elf64_Rela);
                ordered = ordered && entries_count != 0;
                uint64_t previous = 0;
                for (uint64_t at = 0; at < entries_count; at += 1)
                {
                    Elf64_Rela relocation;
                    memcpy(&relocation, entries.pointer + at * sizeof(Elf64_Rela), sizeof(relocation));
                    ordered = ordered && (at == 0 || relocation.r_offset > previous);
                    previous = relocation.r_offset;
                    symbols_ok = symbols_ok && ELF64_R_SYM(relocation.r_info) < symtab_count && ELF64_R_TYPE(relocation.r_info) != R_X86_64_NONE;
                    in_range = in_range &&
                               (text_rela ? relocation.r_offset >= text_addr && text_size >= relocation.r_offset - text_addr : relocation.r_offset < debug_size);
                }
            }
        }
        foreign_test_expect(tally, checked && (with == 0 ? !have_text_rela && !have_debug_rela : have_text_rela && have_debug_rela && ordered && in_range && symbols_ok && section_symbols),
                            with != 0 ? "--emit-relocs keeps sorted .rela.text/.rela.debug_info over output symbols, with section symbols" :
                                        "without --emit-relocs no .rela.text",
                            errors);
    }
    foreign_debug_test_emit_relocs_lanes(tally, directory, system, arena);
    foreign_debug_test_emit_relocs_section_values(tally, directory, system, cross_check, arena);
    arena_pop_to(arena, mark);
}

// -r partial linking: the dbg fixtures merged into one relocatable (sections merged, globals kept, relocations
// rewritten sorted over the merged sections, commons none here), relinked through a final link; -r with
// --gc-sections, or with --merge-strings or --dedup-unwind written out, refused, and without them by default (#5841).
static void foreign_debug_test_relink(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, Arena* arena)
{
    const uint64_t mark = arena->length;
    const char* const names[] = { "gcc-O2-dbg_main.c.o", "gcc-O2-dbg_sum.c.o" };
    ForeignTestPath merged;
    ForeignTestPath errors;
    snprintf(merged, sizeof(merged), "%s/relinked.o", directory);
    snprintf(errors, sizeof(errors), "%s.err", merged);
    char* arguments[8] = { "/proc/self/exe", "link-foreign", "-r", "-o", merged, 0, 0, 0 };
    uint32_t count = 5;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(names); i += 1)
    {
        arguments[count++] = foreign_test_path(directory, names[i], arena);
    }
    arguments[count] = 0;
    const int status = test_run(arguments, "/dev/null", errors);
    const String8 bytes = foreign_test_read(arena, merged);
    ImportElf elf;
    const bool parsed = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
    bool have_text = false;
    bool have_debug = false;
    bool ordered = true;
    bool in_range = true;
    bool have_sum = false;
    bool have_main = false;
    uint64_t text_size = 0;
    uint64_t symtab_count = 0;
    for (uint32_t s = 1; parsed && s < elf.section_count; s += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, s);
        const char* name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
        if (strcmp(name, ".text") == 0)
        {
            have_text = header.sh_size != 0;
            text_size = header.sh_size;
        }
        else if (strcmp(name, ".debug_info") == 0)
        {
            have_debug = header.sh_size != 0;
        }
        else if (header.sh_type == SHT_SYMTAB)
        {
            symtab_count = header.sh_size / sizeof(Elf64_Sym);
        }
    }
    // The symbol names, through .symtab's linked .strtab.
    if (parsed)
    {
        for (uint32_t s = 1; s < elf.section_count; s += 1)
        {
            const Elf64_Shdr header = import_section_header(&elf, s);
            const char* name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
            if (header.sh_type == SHT_SYMTAB)
            {
                const Elf64_Shdr strings_header = import_section_header(&elf, header.sh_link);
                const String8 symbols = import_section_bytes(&elf, &header);
                const String8 strings = import_section_bytes(&elf, &strings_header);
                for (uint64_t at = 0; at < symtab_count; at += 1)
                {
                    Elf64_Sym symbol;
                    memcpy(&symbol, symbols.pointer + at * sizeof(Elf64_Sym), sizeof(symbol));
                    const char* symbol_name = symbol.st_name < strings.length ? strings.pointer + symbol.st_name : "";
                    have_sum = have_sum || strcmp(symbol_name, "dbg_sum") == 0;
                    have_main = have_main || strcmp(symbol_name, "main") == 0;
                }
            }
            if (strcmp(name, ".rela.text") == 0 && header.sh_type == SHT_RELA)
            {
                const String8 entries = import_section_bytes(&elf, &header);
                const uint64_t entries_count = header.sh_size / sizeof(Elf64_Rela);
                ordered = ordered && entries_count != 0;
                uint64_t previous = 0;
                for (uint64_t at = 0; at < entries_count; at += 1)
                {
                    Elf64_Rela relocation;
                    memcpy(&relocation, entries.pointer + at * sizeof(Elf64_Rela), sizeof(relocation));
                    ordered = ordered && (at == 0 || relocation.r_offset > previous);
                    previous = relocation.r_offset;
                    in_range = in_range && ELF64_R_SYM(relocation.r_info) < symtab_count && relocation.r_offset < text_size;
                }
            }
        }
    }
    foreign_test_expect(tally, status == 0 && parsed && have_text && have_debug && ordered && in_range && have_sum && have_main,
                        "-r merges the fixtures into a relocatable with rewritten relocations", errors);
    // The merged object links finally and runs (through the pie line the refusals test builds).
    {
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        ForeignTestPath output;
        ForeignTestPath final_errors;
        snprintf(output, sizeof(output), "%s/relinked-final", directory);
        snprintf(final_errors, sizeof(final_errors), "%s.err", output);
        char** final_arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        uint32_t final_count = 0;
        if (line != 0 && final_arguments != 0)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, merged, true, true);
            foreign_test_pie_end(line, system);
            static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2", "-o" };
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                final_arguments[final_count++] = (char*)head[i];
            }
            final_arguments[final_count++] = output;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                final_arguments[final_count++] = line->ours[i];
            }
            final_arguments[final_count] = 0;
        }
        const int final_status = final_arguments != 0 ? test_run(final_arguments, "/dev/null", final_errors) : 0;
        foreign_test_expect(tally, final_status == 0, "the relinked object links finally", final_errors);
    }
    {
        // Of the two of a kind, the last counts.
        static const char* const options[][2] = {
            { "--gc-sections" },
            { "--no-merge-strings", "--merge-strings" },
            { "--no-dedup-unwind", "--dedup-unwind" },
            { "--merge-strings", "--no-merge-strings" },
            { "--dedup-unwind", "--no-dedup-unwind" },
        };
        ForeignTestPath one;
        snprintf(one, sizeof(one), "%s/relinked-one.o", directory);
        char* line[] = { "/proc/self/exe", "link-foreign", "-r", "-o", one, foreign_test_path(directory, names[0], arena), 0, 0, 0 };
        const bool plain = test_run(line, "/dev/null", errors) == 0;
        const String8 reference = foreign_test_read(arena, one);
        foreign_test_expect(tally, plain && reference.length != 0, "-r takes one object by default", errors);
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(options); i += 1)
        {
            const bool refused = i < 3;
            line[6] = (char*)options[i][0];
            line[7] = (char*)options[i][1];
            const bool linked = test_run(line, "/dev/null", errors) == 0;
            foreign_test_expect(tally, linked == !refused && (refused || foreign_driver_test_same(reference, foreign_test_read(arena, one))),
                                refused ? "-r refuses the option" : "-r merges and pools nothing by default", options[i][0]);
        }
    }
    {
        // -r with absolute symbols (#5034): --defsym's ABS global and -b binary's _size keep one symtab
        // entry each (their names counted once), or the relink's string table overruns and it refuses.
        ForeignTestPath blob;
        ForeignTestPath merged_binary;
        ForeignTestPath merged_abs;
        snprintf(blob, sizeof(blob), "%s/relink_blob.bin", directory);
        snprintf(merged_binary, sizeof(merged_binary), "%s/relinked-binary.o", directory);
        snprintf(merged_abs, sizeof(merged_abs), "%s/relinked-abs.o", directory);
        static const char blob_bytes[] = "AB\0\1hello";
        const bool written = foreign_test_write(blob, blob_bytes, sizeof(blob_bytes) - 1);
        foreign_test_expect(tally, written, "write relink blob fixture", 0);
        if (written)
        {
            char* binary_arguments[] = { "/proc/self/exe", "link-foreign", "-r", "-b", "binary", "-o", merged_binary, blob, 0 };
            const int binary_status = test_run(binary_arguments, "/dev/null", errors);
            const String8 binary_bytes = foreign_test_read(arena, merged_binary);
            ImportElf binary_elf;
            const bool binary_parsed = binary_bytes.pointer != 0 && import_elf(&binary_elf, binary_bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
            bool have_size = false;
            bool have_start = false;
            for (uint32_t s = 1; binary_parsed && s < binary_elf.section_count; s += 1)
            {
                const Elf64_Shdr header = import_section_header(&binary_elf, s);
                if (header.sh_type == SHT_SYMTAB)
                {
                    const Elf64_Shdr strings_header = import_section_header(&binary_elf, header.sh_link);
                    const String8 symbols = import_section_bytes(&binary_elf, &header);
                    const String8 strings = import_section_bytes(&binary_elf, &strings_header);
                    for (uint64_t at = 0; at < header.sh_size / sizeof(Elf64_Sym); at += 1)
                    {
                        Elf64_Sym symbol;
                        memcpy(&symbol, symbols.pointer + at * sizeof(symbol), sizeof(symbol));
                        const char* symbol_name = symbol.st_name < strings.length ? strings.pointer + symbol.st_name : "";
                        const uint64_t length = strlen(symbol_name);
                        have_size = have_size || (length >= 9 && strcmp(symbol_name + length - 9, "_bin_size") == 0 && symbol.st_shndx == SHN_ABS &&
                                                  symbol.st_value == sizeof(blob_bytes) - 1);
                        have_start = have_start || (length >= 10 && strcmp(symbol_name + length - 10, "_bin_start") == 0 && symbol.st_shndx != SHN_ABS);
                    }
                }
            }
            foreign_test_expect(tally, binary_status == 0 && binary_parsed && have_size && have_start,
                                "-r -b binary relinks with its _binary_ symbols", errors);
            char* abs_arguments[] = { "/proc/self/exe", "link-foreign", "-r", "--defsym=absval=4660", "-u", "absval", "-o", merged_abs, foreign_test_path(directory, names[0], arena), 0 };
            const int abs_status = test_run(abs_arguments, "/dev/null", errors);
            const String8 abs_bytes = foreign_test_read(arena, merged_abs);
            ImportElf abs_elf;
            const bool abs_parsed = abs_bytes.pointer != 0 && import_elf(&abs_elf, abs_bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
            bool have_abs = false;
            for (uint32_t s = 1; abs_parsed && s < abs_elf.section_count; s += 1)
            {
                const Elf64_Shdr header = import_section_header(&abs_elf, s);
                if (header.sh_type == SHT_SYMTAB)
                {
                    const Elf64_Shdr strings_header = import_section_header(&abs_elf, header.sh_link);
                    const String8 symbols = import_section_bytes(&abs_elf, &header);
                    const String8 strings = import_section_bytes(&abs_elf, &strings_header);
                    for (uint64_t at = 0; at < header.sh_size / sizeof(Elf64_Sym); at += 1)
                    {
                        Elf64_Sym symbol;
                        memcpy(&symbol, symbols.pointer + at * sizeof(symbol), sizeof(symbol));
                        const char* symbol_name = symbol.st_name < strings.length ? strings.pointer + symbol.st_name : "";
                        have_abs = have_abs || (strcmp(symbol_name, "absval") == 0 && symbol.st_shndx == SHN_ABS && symbol.st_value == 4660);
                    }
                }
            }
            foreign_test_expect(tally, abs_status == 0 && abs_parsed && have_abs, "-r --defsym keeps its absolute symbol", errors);
        }
    }
    arena_pop_to(arena, mark);
}

// What foreign_debug_test_relink_fidelity reads of an -r output: its FILE symbols, its symbols, its build-id
// note's descriptor, a relocation that places a call through a section the script merged into .text, and a
// relocation to a merged-strings section's own symbol with an addend outside the section.
typedef struct ForeignDebugTestRelinkShape ForeignDebugTestRelinkShape;
struct ForeignDebugTestRelinkShape
{
    bool parsed;
    uint32_t file_symbols;
    uint64_t symbols;
    uint32_t build_ids;
    uint32_t descriptor_bytes;
    uint8_t descriptor[32];
    uint64_t text_relocations;
    bool merge_outside;
};

static ForeignDebugTestRelinkShape foreign_debug_test_relink_shape(Arena* arena, const char* path)
{
    ForeignDebugTestRelinkShape shape = { 0 };
    const String8 bytes = foreign_test_read(arena, path);
    ImportElf elf;
    shape.parsed = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
    Elf64_Shdr symtab = { 0 };
    for (uint32_t s = 1; shape.parsed && s < elf.section_count; s += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, s);
        symtab = header.sh_type == SHT_SYMTAB ? header : symtab;
    }
    const String8 symbols = shape.parsed ? import_section_bytes(&elf, &symtab) : (String8){ 0 };
    shape.symbols = symtab.sh_size / sizeof(Elf64_Sym);
    for (uint64_t at = 0; at < shape.symbols; at += 1)
    {
        Elf64_Sym symbol;
        memcpy(&symbol, symbols.pointer + at * sizeof(symbol), sizeof(symbol));
        shape.file_symbols += ELF64_ST_TYPE(symbol.st_info) == STT_FILE ? 1 : 0;
    }
    for (uint32_t s = 1; shape.parsed && s < elf.section_count; s += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, s);
        const char* name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
        const String8 contents = import_section_bytes(&elf, &header);
        if (strcmp(name, ".note.gnu.build-id") == 0 && header.sh_type == SHT_NOTE)
        {
            // Its last note: a chained -r appends one after the input's.
            uint64_t at = 0;
            while (at + sizeof(Elf64_Nhdr) + 4 <= contents.length)
            {
                Elf64_Nhdr note;
                memcpy(&note, contents.pointer + at, sizeof(note));
                const uint64_t descriptor = at + sizeof(note) + ((note.n_namesz + 3) & ~3u);
                const bool fits = note.n_type == NT_GNU_BUILD_ID && note.n_descsz <= sizeof(shape.descriptor) && descriptor + note.n_descsz <= contents.length;
                shape.build_ids += fits ? 1 : 0;
                shape.descriptor_bytes = fits ? note.n_descsz : 0;
                if (fits)
                {
                    memcpy(shape.descriptor, contents.pointer + descriptor, note.n_descsz);
                }
                at = fits ? descriptor + ((note.n_descsz + 3) & ~3u) : contents.length;
            }
        }
        if (header.sh_type == SHT_RELA && header.sh_info < elf.section_count)
        {
            const Elf64_Shdr target = import_section_header(&elf, header.sh_info);
            const char* target_name = target.sh_name < elf.section_names.length ? elf.section_names.pointer + target.sh_name : "";
            const uint64_t count = header.sh_size / sizeof(Elf64_Rela);
            shape.text_relocations += strcmp(target_name, ".text") == 0 ? count : 0;
            for (uint64_t at = 0; at < count; at += 1)
            {
                Elf64_Rela relocation;
                memcpy(&relocation, contents.pointer + at * sizeof(relocation), sizeof(relocation));
                Elf64_Sym symbol = { 0 };
                if (ELF64_R_SYM(relocation.r_info) < shape.symbols)
                {
                    memcpy(&symbol, symbols.pointer + ELF64_R_SYM(relocation.r_info) * sizeof(symbol), sizeof(symbol));
                }
                const Elf64_Shdr placed = symbol.st_shndx < elf.section_count ? import_section_header(&elf, symbol.st_shndx) : (Elf64_Shdr){ 0 };
                shape.merge_outside = shape.merge_outside ||
                                      (ELF64_ST_TYPE(symbol.st_info) == STT_SECTION && (placed.sh_flags & SHF_MERGE) != 0 &&
                                       (relocation.r_addend < 0 || (uint64_t)relocation.r_addend >= placed.sh_size));
            }
        }
    }
    return shape;
}

// -r fidelity (#5200): a relinked -r output keeps every FILE symbol its input carries (one per merged file, as GNU ld
// keeps them); a call through a section a script merges into .text keeps its relocation (dropped, the call jumped to
// its own next instruction), and a merged-strings local stays its relocation's target, so the output links finally
// and runs (with GNU ld too); and --build-id writes the note in its style, after an input's own in a chained -r.
static void foreign_debug_test_relink_fidelity(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath merged;
    ForeignTestPath again;
    ForeignTestPath errors;
    snprintf(merged, sizeof(merged), "%s/relinked.o", directory);
    snprintf(again, sizeof(again), "%s/relinked-again.o", directory);
    snprintf(errors, sizeof(errors), "%s.err", again);
    {
        char* arguments[] = { "/proc/self/exe", "link-foreign", "-r", "--build-id=sha1", "-o", again, merged, 0 };
        const int status = test_run(arguments, "/dev/null", errors);
        const ForeignDebugTestRelinkShape first = foreign_debug_test_relink_shape(arena, merged);
        const ForeignDebugTestRelinkShape second = foreign_debug_test_relink_shape(arena, again);
        foreign_test_expect(tally, status == 0 && first.parsed && second.parsed && first.file_symbols == 2 && second.file_symbols == 2 && first.symbols + 1 == second.symbols,
                            "-r of an -r output keeps each merged file's FILE symbol (and adds the build-id's section symbol)", errors);
        // sha1 over the whole file with the descriptor read as zeros.
        const String8 bytes = foreign_test_read(arena, again);
        uint8_t digest[20] = { 0 };
        bool matches = bytes.pointer != 0 && second.build_ids == 1 && second.descriptor_bytes == 20 && first.build_ids == 0;
        for (uint64_t at = 0; matches && at + 20 <= bytes.length; at += 1)
        {
            if (memcmp(bytes.pointer + at, second.descriptor, 20) == 0)
            {
                char* zeroed = arena_push(arena, bytes.length, 1);
                matches = zeroed != 0;
                if (matches)
                {
                    memcpy(zeroed, bytes.pointer, bytes.length);
                    memset(zeroed + at, 0, 20);
                    ExecutableSha1 sha1;
                    executable_sha1_begin(&sha1);
                    executable_sha1_bytes(&sha1, (const uint8_t*)zeroed, bytes.length);
                    executable_sha1_end(&sha1, digest);
                }
                break;
            }
        }
        foreign_test_expect(tally, matches && memcmp(digest, second.descriptor, 20) == 0, "-r --build-id=sha1 writes the file's sha1 in .note.gnu.build-id", again);
        ForeignTestPath chained;
        snprintf(chained, sizeof(chained), "%s/relinked-chained.o", directory);
        char* chain[] = { "/proc/self/exe", "link-foreign", "-r", "--build-id=0x0123456789", "-o", chained, again, 0 };
        const int chain_status = test_run(chain, "/dev/null", errors);
        const ForeignDebugTestRelinkShape third = foreign_debug_test_relink_shape(arena, chained);
        static const uint8_t given[5] = { 0x01, 0x23, 0x45, 0x67, 0x89 };
        foreign_test_expect(tally, chain_status == 0 && third.build_ids == 2 && third.descriptor_bytes == 5 && memcmp(third.descriptor, given, 5) == 0,
                            "-r --build-id=0xHEX appends its note after the input's", errors);
    }
    static const char source[] = "#include <stdio.h>\n"
                                 "__attribute__((noinline, section(\".text.helper\"))) static int helper(int x) { return x * 3 + 1; }\n"
                                 "int main(int argc, char** argv) { (void)argv; printf(\"helper %d\\n\", helper(argc + 4)); return 0; }\n";
    static const char script[] = "SECTIONS {\n    .text : { *(.text .text.[0-9a-zA-Z_]*) }\n}\n";
    ForeignTestPath source_path;
    ForeignTestPath script_path;
    ForeignTestPath object;
    ForeignTestPath scripted;
    snprintf(source_path, sizeof(source_path), "%s/relink_helper.c", directory);
    snprintf(script_path, sizeof(script_path), "%s/relink_helper.lds", directory);
    snprintf(object, sizeof(object), "%s/relink_helper.o", directory);
    snprintf(scripted, sizeof(scripted), "%s/relink_helper-r.o", directory);
    bool ready = foreign_test_write(source_path, source, sizeof(source) - 1) && foreign_test_write(script_path, script, sizeof(script) - 1);
    char* compile[] = { "gcc", "-O2", "-c", source_path, "-o", object, 0 };
    ready = ready && test_run(compile, "/dev/null", errors) == 0;
    char* relink[] = { "/proc/self/exe", "link-foreign", "-r", "-T", script_path, "-o", scripted, object, 0 };
    ready = ready && test_run(relink, "/dev/null", errors) == 0;
    const ForeignDebugTestRelinkShape shape = foreign_debug_test_relink_shape(arena, scripted);
    foreign_test_expect(tally, ready && shape.parsed && shape.text_relocations == 3 && !shape.merge_outside,
                        "-r keeps .text's three relocations, the merged-strings one to its symbol", errors);
    // Linked finally by link-foreign and by gcc (GNU ld), each program prints what it computes.
    for (uint32_t way = 0; ready && way < 2; way += 1)
    {
        ForeignTestPath program;
        ForeignTestPath printed_path;
        snprintf(program, sizeof(program), "%s/relink_helper-%u", directory, way);
        snprintf(printed_path, sizeof(printed_path), "%s.run", program);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        uint32_t count = 0;
        if (arguments != 0 && line != 0 && way == 0)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, scripted, true, true);
            foreign_test_pie_end(line, system);
            static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2", "-o" };
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count++] = (char*)head[i];
            }
            arguments[count++] = program;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count++] = line->ours[i];
            }
        }
        else if (arguments != 0)
        {
            arguments[count++] = "gcc";
            arguments[count++] = scripted;
            arguments[count++] = "-o";
            arguments[count++] = program;
        }
        if (arguments != 0)
        {
            arguments[count] = 0;
        }
        const bool linked = arguments != 0 && test_run(arguments, "/dev/null", errors) == 0;
        char* run[] = { program, 0 };
        const bool ran = linked && test_run(run, printed_path, "/dev/null") == 0;
        const String8 printed = ran ? foreign_test_read(arena, printed_path) : (String8){ 0 };
        foreign_test_expect(tally, ran && printed.pointer != 0 && strcmp(printed.pointer, "helper 16\n") == 0,
                            way == 0 ? "the scripted -r output links (link-foreign) and runs" : "the scripted -r output links (GNU ld) and runs", errors);
    }
    arena_pop_to(arena, mark);
}

// -r and SHF_EXCLUDE sections (#5909): clang's .llvm_addrsig, whose symbol indices the merge would make wrong, is
// dropped and the rest is written; any other such section is refused, naming it and its file.
static void foreign_debug_test_relink_exclude(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    const uint64_t mark = arena->length;
    static const char* const sources[] = {
        ".text\n.globl f\nf: ret\n.section .llvm_addrsig,\"e\",@0x6fff4c03\n.byte 1\n.section .note.GNU-stack,\"\",@progbits\n",
        ".text\n.globl g\ng: ret\n.section .excluded,\"e\",@progbits\n.byte 1\n.section .note.GNU-stack,\"\",@progbits\n",
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(sources); i += 1)
    {
        const bool refused = i == 1;
        ForeignTestPath source;
        ForeignTestPath object;
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(source, sizeof(source), "%s/relink_exclude-%u.s", directory, i);
        snprintf(object, sizeof(object), "%s/relink_exclude-%u.o", directory, i);
        snprintf(output, sizeof(output), "%s/relink_exclude-%u-r.o", directory, i);
        snprintf(errors, sizeof(errors), "%s.err", output);
        char* assemble[] = { "gcc", "-c", source, "-o", object, 0 };
        const bool ready = foreign_test_write(source, sources[i], strlen(sources[i])) && test_run(assemble, "/dev/null", errors) == 0;
        foreign_test_expect(tally, ready, "assemble the SHF_EXCLUDE fixture", errors);
        char* relink[] = { "/proc/self/exe", "link-foreign", "-r", "-o", output, object, 0 };
        const bool linked = ready && test_run(relink, "/dev/null", errors) == 0;
        if (refused)
        {
            const String8 report = foreign_test_read(arena, errors);
            foreign_test_expect(tally, ready && !linked && report.pointer != 0 && strstr(report.pointer, ".excluded") != 0 && strstr(report.pointer, object) != 0,
                                "-r refuses an SHF_EXCLUDE section by its name and file", errors);
        }
        else
        {
            const String8 bytes = linked ? foreign_test_read(arena, output) : (String8){ 0 };
            ImportElf elf;
            const bool parsed = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
            bool have_text = false;
            bool have_table = false;
            for (uint32_t s = 1; parsed && s < elf.section_count; s += 1)
            {
                const Elf64_Shdr header = import_section_header(&elf, s);
                have_text = have_text || (header.sh_type == SHT_PROGBITS && (header.sh_flags & SHF_EXECINSTR) != 0 && header.sh_size == 1);
                have_table = have_table || header.sh_type == BUSTER_IMPORT_SHT_LLVM_ADDRSIG;
            }
            foreign_test_expect(tally, linked && parsed && have_text && !have_table, "-r drops .llvm_addrsig and writes the rest", errors);
        }
    }
    arena_pop_to(arena, mark);
}

// The symbol of an object named `name`: its index in .symtab, or 0 for none.
static uint32_t foreign_debug_test_symbol_named(const ImportSymbols* symbols, const char* name)
{
    uint32_t result = 0;
    for (uint32_t at = 1; result == 0 && at < symbols->count; at += 1)
    {
        const Elf64_Sym symbol = import_symbol(symbols, at);
        result = symbol.st_name < symbols->names.length && strcmp(symbols->names.pointer + symbol.st_name, name) == 0 ? at : 0;
    }
    return result;
}

// An object's one .llvm_addrsig is valid and holds `name`: linked to .symtab, and ULEB128 indices within it to its end.
static bool foreign_debug_test_addrsig_holds(String8 bytes, const char* name)
{
    ImportElf elf;
    ImportSymbols symbols;
    const bool parsed = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE && import_symbols(&elf, &symbols).error == IMPORT_ERROR_NONE;
    const uint32_t wanted = parsed ? foreign_debug_test_symbol_named(&symbols, name) : 0;
    uint32_t tables = 0;
    bool valid = wanted != 0;
    bool holds = false;
    for (uint32_t s = 1; parsed && s < elf.section_count; s += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, s);
        if (header.sh_type == BUSTER_IMPORT_SHT_LLVM_ADDRSIG)
        {
            const String8 table = import_section_bytes(&elf, &header);
            tables += 1;
            valid = valid && (header.sh_flags & SHF_EXCLUDE) != 0 && header.sh_link == symbols.section;
            uint64_t index = 0;
            uint32_t shift = 0;
            for (uint64_t at = 0; valid && at < table.length; at += 1)
            {
                const uint8_t byte = (uint8_t)table.pointer[at];
                index |= (uint64_t)(byte & 0x7f) << shift;
                shift += 7;
                valid = shift < 64;
                if ((byte & 0x80) == 0)
                {
                    valid = valid && index != 0 && index < symbols.count;
                    holds = holds || index == wanted;
                    index = 0;
                    shift = 0;
                }
            }
            valid = valid && shift == 0;
        }
    }
    return valid && holds && tables == 1;
}

// Two objects of clang's defaults, whose .llvm_addrsig names functions whose addresses they take, merged by -r (#5909):
// the output has no table and every symbol, is buster-ld's bytes too where one is beside this executable, and links to a
// program that prints what the unmerged objects' does, by link-foreign, GNU ld and (cross-checked) lld.
static void foreign_debug_test_relink_addrsig(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    static const char* const sources[] = {
        "int printf(const char*, ...);\n"
        "extern int values[4];\n"
        "int twice(int);\n"
        "int apply(int (*)(int), int);\n"
        "int (*pick(void))(int);\n"
        "static int add(int x) { return x + values[1]; }\n"
        "int (*table[2])(int) = { add, twice };\n"
        "int main(void)\n"
        "{\n"
        "    int sum = 0;\n"
        "    for (int i = 0; i < 4; i += 1) sum += apply(table[i & 1], values[i]);\n"
        "    printf(\"sum %d %d %d\\n\", sum, table[0] != table[1], pick() == table[1]);\n"
        "    return 0;\n"
        "}\n",
        "int values[4] = { 1, 2, 3, 4 };\n"
        "int twice(int x) { return x * 2; }\n"
        "int apply(int (*function)(int), int x) { return function(x); }\n"
        "int (*pick(void))(int) { return twice; }\n",
    };
    static const char* const taken[] = { "add", "twice" };
    static const char* const names[] = { "add", "table", "main", "values", "twice", "apply", "pick", "printf" };
    ForeignTestPath objects[2];
    ForeignTestPath merged;
    ForeignTestPath standalone;
    ForeignTestPath errors;
    snprintf(merged, sizeof(merged), "%s/relink_addrsig-r.o", directory);
    snprintf(standalone, sizeof(standalone), "%s/relink_addrsig-standalone.o", directory);
    snprintf(errors, sizeof(errors), "%s.err", merged);
    bool ready = true;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(sources); i += 1)
    {
        ForeignTestPath source;
        snprintf(source, sizeof(source), "%s/relink_addrsig-%u.c", directory, i);
        snprintf(objects[i], sizeof(objects[i]), "%s/relink_addrsig-%u.o", directory, i);
        char* compile[] = { "clang", "-O2", "-c", source, "-o", objects[i], 0 };
        ready = ready && foreign_test_write(source, sources[i], strlen(sources[i])) && test_run(compile, "/dev/null", errors) == 0;
        foreign_test_expect(tally, ready && foreign_debug_test_addrsig_holds(foreign_test_read(arena, objects[i]), taken[i]),
                            "clang's object has a valid .llvm_addrsig with the function whose address it takes", errors);
    }
    char* relink[] = { "/proc/self/exe", "link-foreign", "-r", "-o", merged, objects[0], objects[1], 0 };
    ready = ready && test_run(relink, "/dev/null", errors) == 0;
    const String8 bytes = ready ? foreign_test_read(arena, merged) : (String8){ 0 };
    ImportElf elf;
    ImportSymbols symbols;
    bool kept = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE && import_symbols(&elf, &symbols).error == IMPORT_ERROR_NONE;
    for (uint32_t s = 1; kept && s < elf.section_count; s += 1)
    {
        kept = import_section_header(&elf, s).sh_type != BUSTER_IMPORT_SHT_LLVM_ADDRSIG;
    }
    for (uint32_t i = 0; kept && i < BUSTER_ARRAY_LENGTH(names); i += 1)
    {
        kept = foreign_debug_test_symbol_named(&symbols, names[i]) != 0;
    }
    foreign_test_expect(tally, kept, "-r of clang's objects drops .llvm_addrsig and keeps every symbol", errors);
    // The standalone linker of this configuration, which a Release build has beside the compiler.
    ForeignTestPath linker;
    const ssize_t self = readlink("/proc/self/exe", linker, sizeof(linker) - 1);
    linker[self > 0 ? self : 0] = 0;
    char* const slash = strrchr(linker, '/');
    const uint64_t prefix = slash != 0 ? (uint64_t)(slash + 1 - linker) : 0;
    if (prefix != 0 && prefix + sizeof("buster-ld") <= sizeof(linker))
    {
        memcpy(linker + prefix, "buster-ld", sizeof("buster-ld"));
        if (access(linker, X_OK) == 0)
        {
            char* arguments[] = { linker, "-r", "-o", standalone, objects[0], objects[1], 0 };
            const bool linked = ready && test_run(arguments, "/dev/null", errors) == 0;
            foreign_test_expect(tally, linked && foreign_driver_test_same(bytes, foreign_test_read(arena, standalone)), "buster-ld -r writes link-foreign -r's bytes", errors);
        }
    }
    // The unmerged objects by link-foreign, then the merged one by link-foreign, GNU ld (gcc) and lld.
    static const char* const ways[] = {
        "clang's objects link (link-foreign) and run",
        "clang's objects merged by -r link (link-foreign) and run",
        "clang's objects merged by -r link (GNU ld) and run",
        "clang's objects merged by -r link (lld) and run",
    };
    for (uint32_t way = 0; ready && way < (cross_check ? 4 : 3); way += 1)
    {
        ForeignTestPath program;
        ForeignTestPath printed_path;
        snprintf(program, sizeof(program), "%s/relink_addrsig-%u", directory, way);
        snprintf(printed_path, sizeof(printed_path), "%s.run", program);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        const bool held = arguments != 0 && line != 0;
        uint32_t count = 0;
        if (held)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, way == 0 ? objects[0] : merged, true, true);
            if (way == 0)
            {
                foreign_test_add(line, objects[1], true, true);
            }
            foreign_test_pie_end(line, system);
            static const char* const ours[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" };
            const uint32_t head = way < 2 ? BUSTER_ARRAY_LENGTH(ours) : 1;
            for (uint32_t i = 0; i < head; i += 1)
            {
                arguments[count++] = (char*)(way < 2 ? ours[i] : way == 2 ? "gcc" : "ld.lld");
            }
            arguments[count++] = "-o";
            arguments[count++] = program;
            char** const inputs = way < 2 ? line->ours : line->theirs;
            const uint32_t input_count = way < 2 ? line->our_count : line->their_count;
            for (uint32_t i = 0; way != 2 && i < input_count; i += 1)
            {
                arguments[count++] = inputs[i];
            }
            if (way == 2)
            {
                arguments[count++] = merged;
            }
            arguments[count] = 0;
        }
        const bool linked = held && test_run(arguments, "/dev/null", errors) == 0;
        char* run[] = { program, 0 };
        const bool ran = linked && test_run(run, printed_path, "/dev/null") == 0;
        const String8 printed = ran ? foreign_test_read(arena, printed_path) : (String8){ 0 };
        foreign_test_expect(tally, printed.pointer != 0 && strcmp(printed.pointer, "sum 20 1 1\n") == 0, ways[way], errors);
    }
    arena_pop_to(arena, mark);
}

// A zstd-compressed debug section (objcopy's, where binutils has it) that a link now decompresses, and a zlib
// stream with a byte changed in its middle that a link refuses, naming it.
static void foreign_debug_test_refusals(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath object;
    ForeignTestPath zstd;
    ForeignTestPath damaged;
    snprintf(object, sizeof(object), "%s/gcc-O2-dbg_sum.c.o", directory);
    snprintf(zstd, sizeof(zstd), "%s/dbg_sum-zstd.o", directory);
    snprintf(damaged, sizeof(damaged), "%s/dbg_sum-damaged.o", directory);
    char* compress[] = { (char*)"objcopy", (char*)"--compress-debug-sections=zstd", object, zstd, 0 };
    const bool zstd_made = test_run(compress, "/dev/null", "/dev/null") == 0;
    // The damaged copy: .debug_info's stream with its middle byte's bits flipped.
    const String8 bytes = foreign_test_read(arena, object);
    ImportElf elf;
    bool made = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
    bool damaged_made = false;
    for (uint32_t section = 1; made && section < elf.section_count && !damaged_made; section += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, section);
        const char* name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
        if (strcmp(name, ".debug_info") == 0 && (header.sh_flags & SHF_COMPRESSED) != 0 && header.sh_size > sizeof(Elf64_Chdr) + 16)
        {
            char* copy = arena_push(arena, bytes.length, 1);
            if (copy != 0)
            {
                memcpy(copy, bytes.pointer, bytes.length);
                copy[header.sh_offset + sizeof(Elf64_Chdr) + (header.sh_size - sizeof(Elf64_Chdr)) / 2] ^= (char)0xff;
                damaged_made = foreign_test_write(damaged, copy, bytes.length);
            }
        }
    }
    foreign_test_expect(tally, damaged_made, "damage a zlib-compressed .debug_info", object);
    const char* inputs[2] = { zstd, damaged };
    const char* messages[2] = { "", "doesn't decompress to its size" };
    const bool present[2] = { zstd_made, damaged_made };
    for (uint32_t c = 0; c < 2; c += 1)
    {
        if (present[c])
        {
            ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
            ForeignTestPath output;
            ForeignTestPath errors;
            snprintf(output, sizeof(output), "%s/refused%u", directory, c);
            snprintf(errors, sizeof(errors), "%s.err", output);
            char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
            uint32_t count = 0;
            if (line != 0 && arguments != 0)
            {
                *line = (ForeignTestLine){ 0 };
                foreign_test_pie_begin(line, system);
                foreign_test_add(line, foreign_test_path(directory, "gcc-O2-dbg_main.c.o", arena), true, true);
                foreign_test_add(line, (char*)inputs[c], true, true);
                foreign_test_pie_end(line, system);
                static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2", "-o" };
                for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
                {
                    arguments[count] = (char*)head[i];
                    count += 1;
                }
                arguments[count] = output;
                count += 1;
                for (uint32_t i = 0; i < line->our_count; i += 1)
                {
                    arguments[count] = line->ours[i];
                    count += 1;
                }
                arguments[count] = 0;
            }
            const int status = arguments != 0 ? test_run(arguments, "/dev/null", errors) : 0;
            const String8 diagnostic = foreign_test_read(arena, errors);
            const char* file = strrchr(inputs[c], '/');
            const bool named = diagnostic.pointer != 0 && strstr(diagnostic.pointer, messages[c]) != 0 && file != 0 && strstr(diagnostic.pointer, file + 1) != 0 &&
                               strstr(diagnostic.pointer, ".debug") != 0;
            const String8 linked = foreign_test_read(arena, output);
            foreign_test_expect(tally, c == 0 ? status == 0 && linked.pointer != 0 && linked.length != 0 : status > 0 && named,
                                c == 0 ? "a zstd-compressed debug section decompresses and links" :
                                         "a compressed debug section that doesn't decompress refused, naming its object and section",
                                errors);
        }
    }
    if (!zstd_made)
    {
        printf("  (objcopy makes no zstd-compressed section here: that decompression isn't checked)\n");
    }
    arena_pop_to(arena, mark);
}

// An assembly fixture of debug sections a link leaves out or that are empty, beside the C program: an excluded (SHF_EXCLUDE,
// "e") .debug_str and .debug_ranges that a kept .debug_info, .debug_loc and .debug_names refer to, which lld gives its
// tombstones (0, 1 in .debug_loc, and all ones in .debug_names: 16 fields, R_X86_64_32's and R_X86_64_64's, two of the
// vector path's batches); two .debug_macro sections (GNU as's `unique`), the second empty, whose place .debug_info refers
// to (8, after the first); and a .debug_aranges that holds a function's address. Each contribution starts with a marker.
static const char foreign_debug_test_sections_source[] =
    "    .text\n"
    "    .globl dbg_sections_marker\n"
    "    .type dbg_sections_marker, @function\n"
    "dbg_sections_marker:\n"
    "    ret\n"
    "    .size dbg_sections_marker, .-dbg_sections_marker\n"
    "    .section .debug_str,\"MSe\",@progbits,1\n"
    ".Lexcluded_string:\n"
    "    .asciz \"EXCLUDED_DEBUG_STRING\"\n"
    "    .section .debug_ranges,\"e\",@progbits\n"
    ".Lexcluded_ranges:\n"
    "    .quad 0x7777777777777777\n"
    "    .section .debug_macro,\"\",@progbits,unique,1\n"
    "    .quad 0x5555555555555555\n"
    "    .section .debug_macro,\"\",@progbits,unique,2\n"
    ".Lempty:\n"
    "    .section .debug_info,\"\",@progbits\n"
    "    .long 0x11111111\n"
    "    .long .Lexcluded_string\n"
    "    .quad .Lexcluded_ranges\n"
    "    .long .Lempty\n"
    "    .long 0x22222222\n"
    "    .section .debug_loc,\"\",@progbits\n"
    "    .quad 0x3333333333333333\n"
    "    .quad .Lexcluded_ranges\n"
    "    .section .debug_aranges,\"\",@progbits\n"
    "    .quad 0x4444444444444444\n"
    "    .quad dbg_sections_marker\n"
    "    .section .debug_names,\"\",@progbits\n"
    "    .long 0x88888888\n"
    "    .rept 4\n"
    "    .long .Lexcluded_string\n"
    "    .quad .Lexcluded_ranges\n"
    "    .long .Lexcluded_string\n"
    "    .quad .Lexcluded_ranges\n"
    "    .endr\n"
    "    .long 0xaaaaaaaa\n";

// The empty sections' fixture for a link with no other debug section of their kinds and no debug relocation (with a
// main compiled without -g): an empty .debug_names, the only contribution of its kind, and a .debug_pubtypes whose
// relocation section the test empties.
static const char foreign_debug_test_empty_source[] =
    "    .text\n"
    "    .globl dbg_empty_marker\n"
    "    .type dbg_empty_marker, @function\n"
    "dbg_empty_marker:\n"
    "    ret\n"
    "    .size dbg_empty_marker, .-dbg_empty_marker\n"
    "    .section .debug_names,\"\",@progbits\n"
    "    .section .debug_pubtypes,\"\",@progbits\n"
    "    .quad 0x6666666666666666\n"
    "    .quad dbg_empty_marker\n";

// An output's bytes of section `name` from its marker on (the marker's `marker_length` bytes, little-endian), `length`
// of them, or none.
static const uint8_t* foreign_debug_test_marked(String8 file, const char* name, uint64_t marker, uint32_t marker_length, uint64_t length)
{
    const DynamicTestImage image = dynamic_test_image(file);
    const Elf64_Shdr* section = dynamic_test_section(&image, name);
    const uint8_t* result = 0;
    for (uint64_t at = 0; section != 0 && section->sh_type == SHT_PROGBITS && result == 0 && at + length <= section->sh_size; at += 1)
    {
        const uint8_t* place = (const uint8_t*)file.pointer + section->sh_offset + at;
        result = memcmp(place, &marker, marker_length) == 0 ? place : 0;
    }
    return result;
}

// The value of an output's regular symbol `name`, or UINT64_MAX.
static uint64_t foreign_debug_test_symbol(String8 file, const char* name)
{
    const DynamicTestImage image = dynamic_test_image(file);
    const Elf64_Shdr* table = dynamic_test_section(&image, ".symtab");
    const bool linked = table != 0 && table->sh_link < image.header->e_shnum && image.section_headers[table->sh_link].sh_offset + image.section_headers[table->sh_link].sh_size <= file.length;
    uint64_t result = UINT64_MAX;
    for (uint64_t i = 1; linked && result == UINT64_MAX && i < table->sh_size / sizeof(Elf64_Sym); i += 1)
    {
        Elf64_Sym symbol;
        memcpy(&symbol, file.pointer + table->sh_offset + i * sizeof(Elf64_Sym), sizeof(symbol));
        const Elf64_Shdr* strings = &image.section_headers[table->sh_link];
        const bool named = symbol.st_name < strings->sh_size && strcmp(file.pointer + strings->sh_offset + symbol.st_name, name) == 0;
        result = named ? symbol.st_value : UINT64_MAX;
    }
    return result;
}

// What an output must hold, by fixture (foreign_debug_test_sections): the sections fixture's, no excluded byte,
// .debug_info's references into the excluded sections tombstones and the one into the empty .debug_macro its place, 8,
// .debug_loc's tombstone 1, .debug_names' all ones and .debug_aranges' address dbg_sections_marker's (0 in the copy
// whose relocation section was emptied); the empty fixture's, no .debug_names and .debug_pubtypes' field 0 (its
// relocation section emptied).
static bool foreign_debug_test_sections_hold(String8 file, uint32_t fixture)
{
    static const char excluded[] = "EXCLUDED_DEBUG_STRING";
    const uint64_t ranges = UINT64_C(0x7777777777777777);
    bool result = file.pointer != 0;
    if (result && fixture < 2)
    {
        result = memmem(file.pointer, file.length, excluded, sizeof(excluded) - 1) == 0 && memmem(file.pointer, file.length, &ranges, 8) == 0;
        const uint8_t* info = foreign_debug_test_marked(file, ".debug_info", 0x11111111, 4, 24);
        const uint8_t* loc = foreign_debug_test_marked(file, ".debug_loc", UINT64_C(0x3333333333333333), 8, 16);
        const uint8_t* aranges = foreign_debug_test_marked(file, ".debug_aranges", UINT64_C(0x4444444444444444), 8, 16);
        const uint8_t* names = foreign_debug_test_marked(file, ".debug_names", 0x88888888, 4, 104);
        uint8_t ones[96];
        memset(ones, 0xff, sizeof(ones));
        const uint32_t names_end = 0xaaaaaaaa;
        const bool tombstoned = names != 0 && memcmp(names + 4, ones, sizeof(ones)) == 0 && memcmp(names + 100, &names_end, 4) == 0;
        uint32_t string = 1;
        uint64_t range = 1;
        uint32_t empty = 0;
        uint32_t end = 0;
        uint64_t tombstone = 0;
        uint64_t address = 1;
        if (info != 0 && loc != 0 && aranges != 0)
        {
            memcpy(&string, info + 4, 4);
            memcpy(&range, info + 8, 8);
            memcpy(&empty, info + 16, 4);
            memcpy(&end, info + 20, 4);
            memcpy(&tombstone, loc + 8, 8);
            memcpy(&address, aranges + 8, 8);
        }
        const uint64_t function = fixture == 1 ? 0 : foreign_debug_test_symbol(file, "dbg_sections_marker");
        result = result && info != 0 && loc != 0 && aranges != 0 && string == 0 && range == 0 && empty == 8 && end == 0x22222222 && tombstone == 1 && address == function &&
                 tombstoned;
    }
    else if (result)
    {
        const DynamicTestImage image = dynamic_test_image(file);
        const Elf64_Shdr* names = dynamic_test_section(&image, ".debug_names");
        const uint8_t* pubtypes = foreign_debug_test_marked(file, ".debug_pubtypes", UINT64_C(0x6666666666666666), 8, 16);
        uint64_t field = 1;
        if (pubtypes != 0)
        {
            memcpy(&field, pubtypes + 8, 8);
        }
        result = image.valid && (names == 0 || names->sh_size == 0) && pubtypes != 0 && field == 0;
    }
    return result;
}

// An object's copy whose relocation section `relocation_name` has size 0: an empty relocation section, whose fields
// keep their bytes (a RELA field's are 0).
static bool foreign_debug_test_empty_relocations(const char* object, const char* copy_path, const char* relocation_name, Arena* arena)
{
    const String8 bytes = foreign_test_read(arena, object);
    ImportElf elf = { 0 };
    bool result = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
    uint32_t relocation = 0;
    for (uint32_t section = 1; result && section < elf.section_count; section += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, section);
        const char* name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
        relocation = strcmp(name, relocation_name) == 0 ? section : relocation;
    }
    char* copy = result && relocation != 0 ? arena_push(arena, bytes.length, 8) : 0;
    result = copy != 0;
    if (result)
    {
        const uint64_t size = 0;
        memcpy(copy, bytes.pointer, bytes.length);
        memcpy(copy + elf.section_offset + (uint64_t)relocation * sizeof(Elf64_Shdr) + offsetof(Elf64_Shdr, sh_size), &size, sizeof(size));
        result = foreign_test_write(copy_path, copy, bytes.length);
    }
    return result;
}

// Debug sections a link leaves out or that are empty: the sections fixture (foreign_debug_test_sections_source) with the
// C program's -O2 objects, its copy whose .rela.debug_aranges is empty, and the empty fixture's copy whose
// .rela.debug_pubtypes is empty with a main compiled without -g (so that no section of .debug_names' kind has bytes and
// the link has no debug relocation). Each is linked on 1 lane, on 8 and by the exact path: the same bytes, which run
// (and print what the C program computes), holding what foreign_debug_test_sections_hold checks. With --cross-check, so
// does lld's output of the same objects.
static void foreign_debug_test_sections(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath sources[2];
    ForeignTestPath assembled[2];
    ForeignTestPath objects[3];
    ForeignTestPath plain_source;
    ForeignTestPath plain;
    ForeignTestPath errors;
    snprintf(sources[0], sizeof(sources[0]), "%s/dbg_sections.s", directory);
    snprintf(sources[1], sizeof(sources[1]), "%s/dbg_empty.s", directory);
    snprintf(assembled[0], sizeof(assembled[0]), "%s/dbg_sections.o", directory);
    snprintf(assembled[1], sizeof(assembled[1]), "%s/dbg_empty-full.o", directory);
    snprintf(objects[0], sizeof(objects[0]), "%s", assembled[0]);
    snprintf(objects[1], sizeof(objects[1]), "%s/dbg_sections-empty.o", directory);
    snprintf(objects[2], sizeof(objects[2]), "%s/dbg_empty.o", directory);
    snprintf(plain_source, sizeof(plain_source), "%s/dbg_plain.c", directory);
    snprintf(plain, sizeof(plain), "%s/dbg_plain.o", directory);
    snprintf(errors, sizeof(errors), "%s.err", assembled[0]);
    static const char plain_text[] = "int main(void)\n{\n    return 0;\n}\n";
    const char* texts[2] = { foreign_debug_test_sections_source, foreign_debug_test_empty_source };
    const uint64_t lengths[2] = { sizeof(foreign_debug_test_sections_source) - 1, sizeof(foreign_debug_test_empty_source) - 1 };
    bool ready = foreign_test_write(plain_source, plain_text, sizeof(plain_text) - 1);
    for (uint32_t s = 0; ready && s < 2; s += 1)
    {
        char* assemble[] = { (char*)"as", sources[s], (char*)"-o", assembled[s], 0 };
        ready = foreign_test_write(sources[s], texts[s], lengths[s]) && test_run(assemble, "/dev/null", errors) == 0;
    }
    char* compile[] = { (char*)BUSTER_TEST_CC, (char*)"-c", (char*)"-O2", plain_source, (char*)"-o", plain, 0 };
    ready = ready && test_run(compile, "/dev/null", errors) == 0;
    foreign_test_expect(tally, ready, "assemble the excluded and empty debug sections' fixtures", errors);
    const bool emptied = ready && foreign_debug_test_empty_relocations(assembled[0], objects[1], ".rela.debug_aranges", arena) &&
                         foreign_debug_test_empty_relocations(assembled[1], objects[2], ".rela.debug_pubtypes", arena);
    foreign_test_expect(tally, emptied, "empty the fixtures' relocation sections", objects[1]);
    for (uint32_t fixture = 0; emptied && fixture < 3; fixture += 1)
    {
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        const bool lined = line != 0 && arguments != 0;
        if (lined)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            if (fixture < 2)
            {
                foreign_test_add(line, foreign_test_path(directory, "gcc-O2-dbg_main.c.o", arena), true, true);
                foreign_test_add(line, foreign_test_path(directory, "gcc-O2-dbg_sum.c.o", arena), true, true);
            }
            else
            {
                foreign_test_add(line, plain, true, true);
            }
            foreign_test_add(line, objects[fixture], true, true);
            foreign_test_pie_end(line, system);
        }
        static const char* const ways[2] = { "--lanes=1", "--lanes=8" };
        String8 files[3] = { 0 };
        for (uint32_t way = 0; lined && way < 2; way += 1)
        {
            ForeignTestPath output;
            ForeignTestPath link_errors;
            snprintf(output, sizeof(output), "%s/sections%u.out%u", directory, fixture, way);
            snprintf(link_errors, sizeof(link_errors), "%s.err", output);
            static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = (char*)ways[way];
            arguments[count + 1] = (char*)"-o";
            arguments[count + 2] = output;
            count += 3;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count] = line->ours[i];
                count += 1;
            }
            arguments[count] = 0;
            const bool linked = test_run(arguments, "/dev/null", link_errors) == 0;
            foreign_test_expect(tally, linked, "link-foreign links excluded and empty debug sections", link_errors);
            files[way] = linked ? foreign_test_read(arena, output) : (String8){ 0 };
            if (linked)
            {
                ForeignTestPath run_output;
                snprintf(run_output, sizeof(run_output), "%s.run", output);
                char* run[] = { output, 0 };
                const bool ran = test_run(run, run_output, "/dev/null") == 0;
                const String8 printed = foreign_test_read(arena, run_output);
                const char* expected = fixture < 2 ? foreign_debug_test_expected[0] : "";
                foreign_test_expect(tally, ran && printed.pointer != 0 && strcmp(printed.pointer, expected) == 0, "the program runs and prints what it computes", output);
                foreign_test_expect(tally, foreign_debug_test_sections_hold(files[way], fixture),
                                    "no excluded debug byte, lld's tombstones into them, an empty section's place, and an empty relocation section's field", output);
            }
        }
        for (uint32_t way = 1; lined && way < 2; way += 1)
        {
            foreign_test_expect(tally, files[0].pointer != 0 && files[way].pointer != 0 && files[0].length == files[way].length &&
                                       memcmp(files[0].pointer, files[way].pointer, files[0].length) == 0,
                                "the same bytes on 8 lanes as on 1", objects[fixture]);
        }
        if (lined && cross_check)
        {
            ForeignTestPath theirs;
            ForeignTestPath lld_errors;
            snprintf(theirs, sizeof(theirs), "%s/sections%u.lld", directory, fixture);
            snprintf(lld_errors, sizeof(lld_errors), "%s.err", theirs);
            static const char* const head[] = { "ld.lld", "--hash-style=gnu", "--build-id", "--eh-frame-hdr", "-z", "now", "-z", "relro", "-o" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = theirs;
            count += 1;
            for (uint32_t i = 0; i < line->their_count; i += 1)
            {
                arguments[count] = line->theirs[i];
                count += 1;
            }
            arguments[count] = 0;
            const bool linked = test_run(arguments, "/dev/null", lld_errors) == 0;
            foreign_test_expect(tally, linked, "ld.lld links excluded and empty debug sections", lld_errors);
            foreign_test_expect(tally, linked && foreign_debug_test_sections_hold(foreign_test_read(arena, theirs), fixture),
                                "lld's output holds what ours does: no excluded byte, its tombstones, the empty section's place and field", theirs);
        }
    }
    arena_pop_to(arena, mark);
}

// The name index's fixture for section GC (foreign_debug_test_names): two functions in sections of their own that nothing
// calls, one global and one local, and a .debug_names whose 16 fields after a marker refer to them, R_X86_64_32's and
// R_X86_64_64's (two of the vector path's batches, which record them for the writer), then an end marker.
static const char foreign_debug_test_names_source[] =
    "    .section .text.dbg_names_dropped,\"ax\",@progbits\n"
    "    .globl dbg_names_dropped\n"
    "    .type dbg_names_dropped, @function\n"
    "dbg_names_dropped:\n"
    "    ret\n"
    "    .size dbg_names_dropped, .-dbg_names_dropped\n"
    "    .section .text.dbg_names_local,\"ax\",@progbits\n"
    "    .type dbg_names_local, @function\n"
    "dbg_names_local:\n"
    "    ret\n"
    "    .size dbg_names_local, .-dbg_names_local\n"
    "    .section .debug_names,\"\",@progbits\n"
    "    .long 0xbbbbbbbb\n"
    "    .rept 4\n"
    "    .long dbg_names_dropped\n"
    "    .quad dbg_names_dropped\n"
    "    .long dbg_names_local\n"
    "    .quad dbg_names_local\n"
    "    .endr\n"
    "    .long 0xcccccccc\n";

// Whether an output's .debug_names holds what the name index's fixture must: with section GC, which drops both
// functions, lld's tombstone for every field, all ones; without it, each field its function's address (an R_X86_64_32's
// 32 bits of it), from the output's symbol table.
static bool foreign_debug_test_names_hold(String8 file, bool gc)
{
    const uint8_t* names = file.pointer != 0 ? foreign_debug_test_marked(file, ".debug_names", 0xbbbbbbbb, 4, 104) : 0;
    const uint64_t dropped = file.pointer != 0 ? foreign_debug_test_symbol(file, "dbg_names_dropped") : UINT64_MAX;
    const uint64_t local = file.pointer != 0 ? foreign_debug_test_symbol(file, "dbg_names_local") : UINT64_MAX;
    const uint32_t end = 0xcccccccc;
    bool result = names != 0 && memcmp(names + 100, &end, 4) == 0 && (gc || (dropped != UINT64_MAX && local != UINT64_MAX && dropped != 0 && local != 0));
    for (uint32_t r = 0; result && r < 4; r += 1)
    {
        const uint8_t* at = names + 4 + 24 * r;
        uint32_t dropped32 = 0;
        uint64_t dropped64 = 0;
        uint32_t local32 = 0;
        uint64_t local64 = 0;
        memcpy(&dropped32, at, 4);
        memcpy(&dropped64, at + 4, 8);
        memcpy(&local32, at + 12, 4);
        memcpy(&local64, at + 16, 8);
        result = gc ? dropped32 == UINT32_MAX && dropped64 == UINT64_MAX && local32 == UINT32_MAX && local64 == UINT64_MAX :
                      dropped32 == (uint32_t)dropped && dropped64 == dropped && local32 == (uint32_t)local && local64 == local;
    }
    return result;
}

// .debug_names' tombstone for code section GC dropped (#413's review): the name index's fixture beside a main compiled
// without -g, linked with --gc-sections on 1 lane, on 8 and by the exact path into the same bytes, which run, and whose
// fields are all ones, as lld writes .debug_names' tombstone (R_X86_64_32's 32 bits of it); and linked without
// section GC, each field its function's address. With --cross-check, lld's outputs of the same objects hold the same.
static void foreign_debug_test_names(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath source;
    ForeignTestPath object;
    ForeignTestPath plain;
    ForeignTestPath errors;
    snprintf(source, sizeof(source), "%s/dbg_names.s", directory);
    snprintf(object, sizeof(object), "%s/dbg_names.o", directory);
    snprintf(plain, sizeof(plain), "%s/dbg_plain.o", directory);
    snprintf(errors, sizeof(errors), "%s.err", object);
    char* assemble[] = { (char*)"as", source, (char*)"-o", object, 0 };
    const bool assembled = foreign_test_write(source, foreign_debug_test_names_source, sizeof(foreign_debug_test_names_source) - 1) &&
                           test_run(assemble, "/dev/null", errors) == 0;
    foreign_test_expect(tally, assembled, "assemble the name index's fixture", errors);
    ForeignTestLine* line = assembled ? BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1) : 0;
    char** arguments = line != 0 ? BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16) : 0;
    const bool lined = arguments != 0;
    if (lined)
    {
        *line = (ForeignTestLine){ 0 };
        foreign_test_pie_begin(line, system);
        foreign_test_add(line, plain, true, true);
        foreign_test_add(line, object, true, true);
        foreign_test_pie_end(line, system);
    }
    for (uint32_t gc = 0; lined && gc < 2; gc += 1)
    {
        static const char* const ways[2] = { "--lanes=1", "--lanes=8" };
        String8 files[3] = { 0 };
        for (uint32_t way = 0; way < 2; way += 1)
        {
            ForeignTestPath output;
            ForeignTestPath link_errors;
            snprintf(output, sizeof(output), "%s/names%u.out%u", directory, gc, way);
            snprintf(link_errors, sizeof(link_errors), "%s.err", output);
            static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = gc != 0 ? (char*)"--gc-sections" : (char*)"--no-gc-sections";
            arguments[count + 1] = (char*)ways[way];
            arguments[count + 2] = (char*)"-o";
            arguments[count + 3] = output;
            count += 4;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count] = line->ours[i];
                count += 1;
            }
            arguments[count] = 0;
            char* run[] = { output, 0 };
            const bool linked = test_run(arguments, "/dev/null", link_errors) == 0;
            foreign_test_expect(tally, linked && test_run(run, "/dev/null", "/dev/null") == 0, "link-foreign links the name index's fixture, which runs", link_errors);
            files[way] = linked ? foreign_test_read(arena, output) : (String8){ 0 };
            foreign_test_expect(tally, foreign_debug_test_names_hold(files[way], gc != 0),
                                gc != 0 ? ".debug_names' fields to code section GC dropped are all ones, lld's tombstone" : ".debug_names' fields hold their functions' addresses", output);
        }
        for (uint32_t way = 1; way < 2; way += 1)
        {
            foreign_test_expect(tally, files[0].pointer != 0 && files[way].pointer != 0 && files[0].length == files[way].length &&
                                       memcmp(files[0].pointer, files[way].pointer, files[0].length) == 0,
                                "the same bytes on 8 lanes as on 1", object);
        }
        if (cross_check)
        {
            ForeignTestPath theirs;
            ForeignTestPath lld_errors;
            snprintf(theirs, sizeof(theirs), "%s/names%u.lld", directory, gc);
            snprintf(lld_errors, sizeof(lld_errors), "%s.err", theirs);
            static const char* const head[] = { "ld.lld", "--hash-style=gnu", "--build-id", "--eh-frame-hdr", "-z", "now", "-z", "relro" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = gc != 0 ? (char*)"--gc-sections" : (char*)"--no-gc-sections";
            arguments[count + 1] = (char*)"-o";
            arguments[count + 2] = theirs;
            count += 3;
            for (uint32_t i = 0; i < line->their_count; i += 1)
            {
                arguments[count] = line->theirs[i];
                count += 1;
            }
            arguments[count] = 0;
            const bool linked = test_run(arguments, "/dev/null", lld_errors) == 0;
            foreign_test_expect(tally, linked && foreign_debug_test_names_hold(foreign_test_read(arena, theirs), gc != 0), "lld's output of the name index's fixture holds the same", theirs);
        }
    }
    arena_pop_to(arena, mark);
}

// The thread-local offsets' fixtures (foreign_debug_test_offsets): a thread-local at module offset 0 (the link's only
// one, with a main that has none), and a .debug_info whose fields, after a marker, are R_X86_64_DTPOFF32's against it
// with addend -1 (0xffffffff, as GNU ld and lld write it) and -2^31 (the least a signed 32-bit field holds), then two
// without a symbol, whose value is their addend: a DTPOFF32 of -1 and an R_X86_64_32 of 2^32 - 1 (the most an unsigned
// one holds). Then four that a link refuses: a DTPOFF32 past the signed range either way (2^31 and -2^31 - 1, which GNU
// ld and lld refuse too), and without a symbol a DTPOFF32 of 2^31 and an R_X86_64_32 of -1. (lld gives every symbol-less
// relocation in a debug section its tombstone, and GNU ld a DTPOFF32 without a symbol a value from the TLS segment's
// address, so those aren't compared with theirs.)
static const char* const foreign_debug_test_offset_sources[5] = {
    "    .text\n    .globl dbg_tls_marker\n    .type dbg_tls_marker, @function\ndbg_tls_marker:\n    ret\n    .size dbg_tls_marker, .-dbg_tls_marker\n"
    "    .section .tdata,\"awT\",@progbits\n    .globl dbg_tls_value\n    .type dbg_tls_value, @object\n    .size dbg_tls_value, 4\ndbg_tls_value:\n    .long 5\n"
    "    .section .debug_info,\"\",@progbits\n    .long 0x99999999\n"
    "    .reloc ., R_X86_64_DTPOFF32, dbg_tls_value-1\n    .long 0\n"
    "    .reloc ., R_X86_64_DTPOFF32, dbg_tls_value-0x80000000\n    .long 0\n"
    "    .reloc ., R_X86_64_DTPOFF32, -1\n    .long 0\n"
    "    .reloc ., R_X86_64_32, 0xffffffff\n    .long 0\n",
    "    .section .tdata,\"awT\",@progbits\n    .globl dbg_tls_value\n    .type dbg_tls_value, @object\n    .size dbg_tls_value, 4\ndbg_tls_value:\n    .long 5\n"
    "    .section .debug_info,\"\",@progbits\n    .reloc ., R_X86_64_DTPOFF32, dbg_tls_value+0x80000000\n    .long 0\n",
    "    .section .tdata,\"awT\",@progbits\n    .globl dbg_tls_value\n    .type dbg_tls_value, @object\n    .size dbg_tls_value, 4\ndbg_tls_value:\n    .long 5\n"
    "    .section .debug_info,\"\",@progbits\n    .reloc ., R_X86_64_DTPOFF32, dbg_tls_value-0x80000001\n    .long 0\n",
    "    .section .debug_info,\"\",@progbits\n    .reloc ., R_X86_64_DTPOFF32, 0x80000000\n    .long 0\n",
    "    .section .debug_info,\"\",@progbits\n    .reloc ., R_X86_64_32, -1\n    .long 0\n",
};

// Thread-local offsets in debug sections (foreign_debug_test_offset_sources), each fixture linked with a main compiled
// without -g on 1 lane, on 8 (the writer's lane paths) and by the exact path: the first into the same bytes, which run,
// with each field as its comment says, and every other refused; with --cross-check, lld writes the first's fields with a
// symbol alike and refuses the two with a symbol past the range.
static void foreign_debug_test_offsets(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath plain;
    snprintf(plain, sizeof(plain), "%s/dbg_plain.o", directory);
    for (uint32_t fixture = 0; fixture < BUSTER_ARRAY_LENGTH(foreign_debug_test_offset_sources); fixture += 1)
    {
        ForeignTestPath source;
        ForeignTestPath object;
        ForeignTestPath errors;
        snprintf(source, sizeof(source), "%s/dbg_offsets%u.s", directory, fixture);
        snprintf(object, sizeof(object), "%s/dbg_offsets%u.o", directory, fixture);
        snprintf(errors, sizeof(errors), "%s.err", object);
        char* assemble[] = { (char*)"as", source, (char*)"-o", object, 0 };
        const bool assembled = foreign_test_write(source, foreign_debug_test_offset_sources[fixture], strlen(foreign_debug_test_offset_sources[fixture])) &&
                               test_run(assemble, "/dev/null", errors) == 0;
        foreign_test_expect(tally, assembled, "assemble a thread-local offsets' fixture", errors);
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        const bool lined = assembled && line != 0 && arguments != 0;
        if (lined)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, plain, true, true);
            foreign_test_add(line, object, true, true);
            foreign_test_pie_end(line, system);
        }
        static const char* const ways[2] = { "--lanes=1", "--lanes=8" };
        String8 files[3] = { 0 };
        for (uint32_t way = 0; lined && way < 2; way += 1)
        {
            ForeignTestPath output;
            ForeignTestPath link_errors;
            snprintf(output, sizeof(output), "%s/offsets%u.out%u", directory, fixture, way);
            snprintf(link_errors, sizeof(link_errors), "%s.err", output);
            static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = (char*)ways[way];
            arguments[count + 1] = (char*)"-o";
            arguments[count + 2] = output;
            count += 3;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count] = line->ours[i];
                count += 1;
            }
            arguments[count] = 0;
            const int status = test_run(arguments, "/dev/null", link_errors);
            if (fixture == 0)
            {
                foreign_test_expect(tally, status == 0, "link-foreign links thread-local offsets in range", link_errors);
                files[way] = status == 0 ? foreign_test_read(arena, output) : (String8){ 0 };
                const uint8_t* fields = files[way].pointer != 0 ? foreign_debug_test_marked(files[way], ".debug_info", 0x99999999, 4, 20) : 0;
                uint32_t values[4] = { 0 };
                if (fields != 0)
                {
                    memcpy(values, fields + 4, sizeof(values));
                }
                char* run[] = { output, 0 };
                foreign_test_expect(tally, status == 0 && test_run(run, "/dev/null", "/dev/null") == 0, "the program runs", output);
                foreign_test_expect(tally, fields != 0 && values[0] == 0xffffffffu && values[1] == 0x80000000u && values[2] == 0xffffffffu && values[3] == 0xffffffffu,
                                    "each thread-local offset and value in range as a signed or unsigned 32-bit field holds it", output);
            }
            else
            {
                foreign_test_expect(tally, status > 0, "link-foreign refuses a 32-bit field's value past its range", output);
            }
        }
        for (uint32_t way = 1; lined && fixture == 0 && way < 2; way += 1)
        {
            foreign_test_expect(tally, files[0].pointer != 0 && files[way].pointer != 0 && files[0].length == files[way].length &&
                                       memcmp(files[0].pointer, files[way].pointer, files[0].length) == 0,
                                "the same bytes on 8 lanes as on 1", object);
        }
        // lld's, where it agrees: the fields with a symbol, and the two with a symbol past the range refused.
        if (lined && cross_check && fixture <= 2)
        {
            ForeignTestPath theirs;
            ForeignTestPath lld_errors;
            snprintf(theirs, sizeof(theirs), "%s/offsets%u.lld", directory, fixture);
            snprintf(lld_errors, sizeof(lld_errors), "%s.err", theirs);
            static const char* const head[] = { "ld.lld", "--hash-style=gnu", "--build-id", "--eh-frame-hdr", "-z", "now", "-z", "relro", "-o" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = theirs;
            count += 1;
            for (uint32_t i = 0; i < line->their_count; i += 1)
            {
                arguments[count] = line->theirs[i];
                count += 1;
            }
            arguments[count] = 0;
            const int status = test_run(arguments, "/dev/null", lld_errors);
            if (fixture == 0)
            {
                const String8 file = status == 0 ? foreign_test_read(arena, theirs) : (String8){ 0 };
                const uint8_t* fields = file.pointer != 0 ? foreign_debug_test_marked(file, ".debug_info", 0x99999999, 4, 20) : 0;
                uint32_t values[2] = { 0 };
                if (fields != 0)
                {
                    memcpy(values, fields + 4, sizeof(values));
                }
                foreign_test_expect(tally, fields != 0 && values[0] == 0xffffffffu && values[1] == 0x80000000u, "lld writes the thread-local offsets with a symbol as ours", theirs);
            }
            else
            {
                foreign_test_expect(tally, status > 0, "lld refuses the thread-local offset past the signed range too", lld_errors);
            }
        }
    }
    arena_pop_to(arena, mark);
}

// The merged strings' fixtures (foreign_debug_test_strings): four objects linked in this order with a main compiled
// without -g. Each has a .debug_info of fields after a marker of its own, each a reference to a string:
//   - a: .debug_str's "shared_one", "only_a", an empty string and "tail_shared", then a reference five bytes into the
//     last ("shared"), one into .debug_line_str ("dir/file.c"), and an 8-byte one to "only_a";
//   - b: "only_b", "shared_one", "tail_shared" and an empty string in another order, five bytes into "tail_shared", and
//     .debug_line_str's "dir/file.c" and "dir/other.c"; then the two ways ELF has to name a place in a section to
//     merge, in the object whose strings the merge moves apart: by the section's own symbol, whose addend is the place
//     (23: five bytes into "tail_shared"; 31, the section's end), and by a symbol of the place's own, whose addend is
//     added to where the output has the symbol ("shared_one" and 13, past that string; "only_b" and 4096, past the
//     section; a symbol five bytes into "tail_shared" and 9, past that string, which no batch takes; and "only_b" and
//     7, which is where its section has another string);
//   - c: a .debug_str without the flags of strings to merge ("plain_first"), which is concatenated: a reference to it and
//     one three bytes in;
//   - d: assembled with zlib compression, a string of 512 bytes, which compresses, and "shared_one".
// Then the fixtures a link of them with the first refuses: a reference by the section's symbol past a section of
// strings to merge, one before it, and such a section whose last byte isn't a NUL. And one whose section of strings to
// merge has a string twice, linked with the third alone: the link's one such section, which is kept as it is. And one
// whose reference, by a string's own symbol and 2^32 - 1, has a value past its four bytes wherever the string is but at
// its section's start: refused after the first, by the writer where the strings are merged, which knows the place. And
// one whose section of strings to merge has a relocation of its own, a field after "rel" that refers to its .debug_info:
// linked with the first, it is a contribution as any other, ahead of the first's strings, its field relocated. And
// three whose sections to merge aren't of the kind that is merged: one of strings aligned to 4, with a string the first
// has; one of two-byte characters, whose second is an empty string to a reader of bytes; and one of bytes to merge
// that aren't strings, the first's string again: with the first, all three are whole in the output.
static const char* const foreign_debug_test_strings_sources[] = {
    "    .section .debug_str,\"MS\",@progbits,1\n.La0:\n    .asciz \"shared_one\"\n.La1:\n    .asciz \"only_a\"\n.La2:\n    .asciz \"\"\n.La3:\n    .asciz \"tail_shared\"\n"
    "    .section .debug_line_str,\"MS\",@progbits,1\n.Lal:\n    .asciz \"dir/file.c\"\n"
    "    .section .debug_info,\"\",@progbits\n    .long 0x5a5a5a01\n    .long .La0\n    .long .La1\n    .long .La2\n    .long .La3\n    .long .La3 + 5\n    .long .Lal\n    .quad .La1\n",
    "    .section .debug_str,\"MS\",@progbits,1\n.Lb0:\n    .asciz \"only_b\"\n.Lb1:\n    .asciz \"shared_one\"\n.Lb2:\n    .ascii \"tail_\"\n.Lb4:\n    .asciz \"shared\"\n.Lb3:\n"
    "    .asciz \"\"\n"
    "    .section .debug_line_str,\"MS\",@progbits,1\n.Lbl:\n    .asciz \"dir/file.c\"\n.Lbm:\n    .asciz \"dir/other.c\"\n"
    "    .section .debug_info,\"\",@progbits\n    .long 0x5a5a5a02\n    .long .Lb0\n    .long .Lb1\n    .long .Lb2\n    .long .Lb3\n    .long .Lb2 + 5\n    .long .Lbl\n    .long .Lbm\n"
    "    .long .debug_str + 23\n    .long .Lb1 + 13\n    .long .debug_str + 31\n    .long .Lb0 + 4096\n    .long .Lb4 + 9\n    .long .Lb0 + 7\n",
    "    .section .debug_str,\"\",@progbits\n.Lc0:\n    .asciz \"plain_first\"\n"
    "    .section .debug_info,\"\",@progbits\n    .long 0x5a5a5a03\n    .long .Lc0\n    .long .Lc0 + 3\n",
    "    .section .debug_str,\"MS\",@progbits,1\n.Ld0:\n    .rept 64\n    .ascii \"abcdefgh\"\n    .endr\n    .byte 0\n.Ld1:\n    .asciz \"shared_one\"\n"
    "    .section .debug_info,\"\",@progbits\n    .long 0x5a5a5a04\n    .long .Ld0\n    .long .Ld1\n",
    "    .section .debug_str,\"MS\",@progbits,1\n    .asciz \"past\"\n    .section .debug_info,\"\",@progbits\n    .long .debug_str + 6\n",
    "    .section .debug_str,\"MS\",@progbits,1\n    .asciz \"before\"\n    .section .debug_info,\"\",@progbits\n    .quad .debug_str - 1\n",
    "    .section .debug_str,\"MS\",@progbits,1\n.Lg0:\n    .ascii \"no_nul\"\n    .section .debug_info,\"\",@progbits\n    .long .Lg0\n",
    "    .section .debug_str,\"MS\",@progbits,1\n    .asciz \"dup\"\n    .asciz \"dup\"\n    .section .debug_info,\"\",@progbits\n    .long 0x5a5a5a08\n    .long .debug_str + 4\n",
    "    .section .debug_str,\"MS\",@progbits,1\n.Li0:\n    .asciz \"wide\"\n    .section .debug_info,\"\",@progbits\n    .long .Li0 + 0xffffffff\n",
    "    .section .debug_str,\"MS\",@progbits,1\n    .asciz \"rel\"\n    .long .Lj0\n    .section .debug_info,\"\",@progbits\n.Lj0:\n    .long 0x5a5a5a0b\n",
    "    .section .debug_str,\"MS\",@progbits,1\n    .p2align 2\n    .asciz \"shared_one\"\n",
    "    .section .debug_str,\"MS\",@progbits,2\n    .short 0x4141, 0x4141, 0\n",
    "    .section .debug_str,\"M\",@progbits,1\n    .asciz \"shared_one\"\n",
};

// The string an output's .debug_info field `field` (4 bytes, or 8 with `wide`) after marker `marker` refers to, in
// section `name`: where the field's value is within the section. Its place comes out in `place`.
static const char* foreign_debug_test_field_string(String8 file, uint32_t marker, uint32_t field, bool wide, const char* name, uint64_t* place)
{
    const DynamicTestImage image = dynamic_test_image(file);
    const Elf64_Shdr* section = dynamic_test_section(&image, name);
    const uint8_t* fields = foreign_debug_test_marked(file, ".debug_info", marker, 4, 4 + 4ull * field + (wide ? 8 : 4));
    uint64_t value = UINT64_MAX;
    if (fields != 0)
    {
        value = 0;
        memcpy(&value, fields + 4 + 4ull * field, wide ? 8 : 4);
    }
    *place = value;
    // The section ends with a NUL, so a string that starts within it ends within it.
    const bool held = section != 0 && value < section->sh_size && ((const char*)dynamic_test_bytes(&image, section))[section->sh_size - 1] == 0;
    return held ? (const char*)dynamic_test_bytes(&image, section) + value : 0;
}

// Whether an output of the strings' fixtures' link holds them: each field the string its comment says, the same string
// at one place whatever object refers to it, a place inside a string that far past the string's, a symbol's addend
// added to where the output has the symbol, and .debug_str's and .debug_line_str's sizes `strings` and `line_strings`
// bytes. `ours`: the section's end by the section's symbol is its last string's end, where lld writes the addend alone
// and GNU ld the output section's end.
static bool foreign_debug_test_strings_hold(String8 file, uint64_t strings, uint64_t line_strings, bool merged, bool ours)
{
    static const struct
    {
        uint32_t marker;
        uint32_t field;
        bool wide;
        const char* section;
        const char* expected;
    } fields[] = {
        { 0x5a5a5a01, 0, false, ".debug_str", "shared_one" },   { 0x5a5a5a01, 1, false, ".debug_str", "only_a" },      { 0x5a5a5a01, 2, false, ".debug_str", "" },
        { 0x5a5a5a01, 3, false, ".debug_str", "tail_shared" },  { 0x5a5a5a01, 4, false, ".debug_str", "shared" },      { 0x5a5a5a01, 5, false, ".debug_line_str", "dir/file.c" },
        { 0x5a5a5a01, 6, true, ".debug_str", "only_a" },        { 0x5a5a5a02, 0, false, ".debug_str", "only_b" },      { 0x5a5a5a02, 1, false, ".debug_str", "shared_one" },
        { 0x5a5a5a02, 2, false, ".debug_str", "tail_shared" },  { 0x5a5a5a02, 3, false, ".debug_str", "" },            { 0x5a5a5a02, 4, false, ".debug_str", "shared" },
        { 0x5a5a5a02, 5, false, ".debug_line_str", "dir/file.c" }, { 0x5a5a5a02, 6, false, ".debug_line_str", "dir/other.c" }, { 0x5a5a5a03, 0, false, ".debug_str", "plain_first" },
        { 0x5a5a5a03, 1, false, ".debug_str", "in_first" },     { 0x5a5a5a04, 1, false, ".debug_str", "shared_one" },  { 0x5a5a5a02, 7, false, ".debug_str", "shared" },
    };
    uint64_t places[BUSTER_ARRAY_LENGTH(fields)];
    bool result = true;
    for (uint32_t f = 0; result && f < BUSTER_ARRAY_LENGTH(fields); f += 1)
    {
        const char* string = foreign_debug_test_field_string(file, fields[f].marker, fields[f].field, fields[f].wide, fields[f].section, &places[f]);
        result = string != 0 && strcmp(string, fields[f].expected) == 0;
        // Merged, a string is at one place for every reference to it.
        for (uint32_t earlier = 0; result && merged && earlier < f; earlier += 1)
        {
            const bool same = strcmp(fields[earlier].section, fields[f].section) == 0 && strcmp(fields[earlier].expected, fields[f].expected) == 0;
            result = !same || places[earlier] == places[f];
        }
    }
    // Five bytes into "tail_shared", by its symbol and by the section's, and the compressed object's long string.
    result = result && places[4] == places[3] + 5 && places[11] == places[9] + 5 && places[17] == places[9] + 5;
    // "shared_one"'s symbol and 13, "only_b"'s and 4096, and the section's end, a byte past its last string, the empty
    // one.
    uint64_t past = 0;
    uint64_t end = 0;
    uint64_t far = 0;
    uint64_t inside = 0;
    uint64_t next = 0;
    foreign_debug_test_field_string(file, 0x5a5a5a02, 12, false, ".debug_str", &next);
    foreign_debug_test_field_string(file, 0x5a5a5a02, 8, false, ".debug_str", &past);
    foreign_debug_test_field_string(file, 0x5a5a5a02, 9, false, ".debug_str", &end);
    foreign_debug_test_field_string(file, 0x5a5a5a02, 10, false, ".debug_str", &far);
    foreign_debug_test_field_string(file, 0x5a5a5a02, 11, false, ".debug_str", &inside);
    result = result && past == places[8] + 13 && far == places[7] + 4096 && inside == places[9] + 5 + 9 && next == places[7] + 7 && (!ours || end == places[10] + 1);
    uint64_t long_place = 0;
    const char* long_string = result ? foreign_debug_test_field_string(file, 0x5a5a5a04, 0, false, ".debug_str", &long_place) : 0;
    result = result && long_string != 0 && strlen(long_string) == 512 && memcmp(long_string, "abcdefghabcdefgh", 16) == 0;
    const DynamicTestImage image = dynamic_test_image(file);
    const Elf64_Shdr* debug_str = dynamic_test_section(&image, ".debug_str");
    const Elf64_Shdr* debug_line_str = dynamic_test_section(&image, ".debug_line_str");
    return result && debug_str != 0 && debug_str->sh_size == strings && debug_line_str != 0 && debug_line_str->sh_size == line_strings;
}

// The sections of strings merged through link-foreign (foreign_debug_test_strings_sources): the first four objects
// link on 1 lane, on 8 and by the exact path into the same bytes, which run, in which each reference reads its string,
// a string referred to from several objects is at one place, and .debug_str is the concatenated section's 12 bytes and
// the six distinct strings' 551, .debug_line_str the two distinct strings' 23; with --no-merge-debug-strings every
// reference reads the same string from sections that are the objects' own, one after another (598 and 34 bytes). Each
// of the three after, linked with the first, is refused, naming its object, and links without the merge, where its
// section is bytes as any other's. The last one's section, the one of its link to merge, is the output's after the
// third's 12 bytes, whole, its string twice, and its reference reads it there. With --cross-check, lld's output of the
// four has sections of those sizes, with the same strings, each once, and each reference reading its string; and lld
// refuses the three too.
static void foreign_debug_test_strings(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath plain;
    snprintf(plain, sizeof(plain), "%s/dbg_plain.o", directory);
    ForeignTestPath objects[BUSTER_ARRAY_LENGTH(foreign_debug_test_strings_sources)];
    bool assembled = true;
    for (uint32_t fixture = 0; fixture < BUSTER_ARRAY_LENGTH(foreign_debug_test_strings_sources); fixture += 1)
    {
        ForeignTestPath source;
        ForeignTestPath errors;
        snprintf(source, sizeof(source), "%s/dbg_strings%u.s", directory, fixture);
        snprintf(objects[fixture], sizeof(objects[fixture]), "%s/dbg_strings%u.o", directory, fixture);
        snprintf(errors, sizeof(errors), "%s.err", objects[fixture]);
        char* assemble[] = { (char*)"as", fixture == 3 ? (char*)"--compress-debug-sections=zlib" : (char*)"--compress-debug-sections=none", source, (char*)"-o", objects[fixture], 0 };
        const bool made = foreign_test_write(source, foreign_debug_test_strings_sources[fixture], strlen(foreign_debug_test_strings_sources[fixture])) &&
                          test_run(assemble, "/dev/null", errors) == 0;
        foreign_test_expect(tally, made, "assemble a merged strings' fixture", errors);
        assembled = assembled && made;
    }
    if (assembled)
    {
        // The fourth object's .debug_str is compressed, as the fixture means it: the one section of the object with
        // the flags of strings to merge.
        const String8 compressed = foreign_test_read(arena, objects[3]);
        Elf64_Ehdr header = { 0 };
        bool found = false;
        if (compressed.pointer != 0 && compressed.length >= sizeof(header))
        {
            memcpy(&header, compressed.pointer, sizeof(header));
        }
        for (uint64_t s = 0; s < header.e_shnum && header.e_shoff + (s + 1) * sizeof(Elf64_Shdr) <= compressed.length; s += 1)
        {
            Elf64_Shdr section;
            memcpy(&section, compressed.pointer + header.e_shoff + s * sizeof(Elf64_Shdr), sizeof(section));
            found = found || (section.sh_flags & (SHF_MERGE | SHF_STRINGS | SHF_COMPRESSED)) == (SHF_MERGE | SHF_STRINGS | SHF_COMPRESSED);
        }
        foreign_test_expect(tally, found, "the assembler compresses the fixture's strings", objects[3]);
    }
    // link 0: the four objects; links 1 to 3 and 5: the first and a refused fixture; link 4: the third and the lone one;
    // link 6: the first and the relocated one; link 7: the first, the aligned one, the one of two-byte characters and
    // the one of bytes.
    for (uint32_t link = 0; assembled && link < 8; link += 1)
    {
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        const bool lined = line != 0 && arguments != 0;
        const uint32_t refused = link == 5 ? 8 : 3 + link;
        if (lined)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, plain, true, true);
            for (uint32_t object = 0; object < BUSTER_ARRAY_LENGTH(objects); object += 1)
            {
                const bool linked = link == 0 ? object < 4 : link == 4 ? object == 2 || object == 7 : link == 6 ? object == 0 || object == 9 : link == 7 ? object == 0 || object >= 10 : object == 0 || object == refused;
                if (linked)
                {
                    foreign_test_add(line, objects[object], true, true);
                }
            }
            foreign_test_pie_end(line, system);
        }
        static const char* const ways[3] = { "--lanes=1", "--lanes=8", "--no-merge-debug-strings" };
        String8 files[4] = { 0 };
        for (uint32_t way = 0; lined && way < 3; way += 1)
        {
            ForeignTestPath output;
            ForeignTestPath link_errors;
            snprintf(output, sizeof(output), "%s/strings%u.out%u", directory, link, way);
            snprintf(link_errors, sizeof(link_errors), "%s.err", output);
            static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = (char*)ways[way];
            arguments[count + 1] = (char*)"-o";
            arguments[count + 2] = output;
            count += 3;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count] = line->ours[i];
                count += 1;
            }
            arguments[count] = 0;
            const int status = test_run(arguments, "/dev/null", link_errors);
            if (link == 0)
            {
                foreign_test_expect(tally, status == 0, "link-foreign links the merged strings' fixtures", link_errors);
                files[way] = status == 0 ? foreign_test_read(arena, output) : (String8){ 0 };
                char* run[] = { output, 0 };
                foreign_test_expect(tally, status == 0 && test_run(run, "/dev/null", "/dev/null") == 0, "the program runs", output);
                const bool merged = way != 2;
                foreign_test_expect(tally, files[way].pointer != 0 && foreign_debug_test_strings_hold(files[way], merged ? 12 + 551 : 31 + 31 + 12 + 524, merged ? 23 : 11 + 23, merged, true),
                                    merged ? "each reference reads its string, each distinct string is once, and the sections have the distinct strings' bytes" :
                                             "without the merge each reference reads its string from the objects' own sections",
                                    output);
            }
            else if (link == 4)
            {
                const String8 file = status == 0 ? foreign_test_read(arena, output) : (String8){ 0 };
                const DynamicTestImage image = dynamic_test_image(file);
                const Elf64_Shdr* section = dynamic_test_section(&image, ".debug_str");
                uint64_t place = 0;
                const char* string = file.pointer != 0 ? foreign_debug_test_field_string(file, 0x5a5a5a08, 0, false, ".debug_str", &place) : 0;
                foreign_test_expect(tally, section != 0 && section->sh_size == 12 + 8 && string != 0 && strcmp(string, "dup") == 0 && place == 12 + 4,
                                    "a link's one section of strings to merge is kept as it is, after the name's other contributions", link_errors);
            }
            else if (link == 6)
            {
                const String8 file = status == 0 ? foreign_test_read(arena, output) : (String8){ 0 };
                const DynamicTestImage image = dynamic_test_image(file);
                const Elf64_Shdr* strings = dynamic_test_section(&image, ".debug_str");
                const Elf64_Shdr* info = dynamic_test_section(&image, ".debug_info");
                const uint8_t* marker = file.pointer != 0 ? foreign_debug_test_marked(file, ".debug_info", 0x5a5a5a0b, 4, 4) : 0;
                const uint8_t* bytes = strings != 0 ? dynamic_test_bytes(&image, strings) : 0;
                // Merged or not, the first's 31 bytes and this one's 8, which lead where the strings are merged.
                const uint64_t at = way != 2 ? 0 : 31;
                uint32_t field = UINT32_MAX;
                const bool held = bytes != 0 && info != 0 && marker != 0 && strings->sh_size == 31 + 8 && memcmp(bytes + at, "rel", 4) == 0;
                if (held)
                {
                    memcpy(&field, bytes + at + 4, sizeof(field));
                }
                foreign_test_expect(tally, held && field == (uint64_t)(marker - (const uint8_t*)dynamic_test_bytes(&image, info)),
                                    "a section of strings to merge with relocations of its own is a contribution as any other, relocated", link_errors);
            }
            else if (link == 7)
            {
                // The aligned section's 11 bytes, the wide one's 6, the bytes' 11 and the first's 31, the only one to
                // merge; without the merge the first's lead, and the aligned one starts at 32.
                const String8 file = status == 0 ? foreign_test_read(arena, output) : (String8){ 0 };
                const DynamicTestImage image = dynamic_test_image(file);
                const Elf64_Shdr* strings = dynamic_test_section(&image, ".debug_str");
                foreign_test_expect(tally, strings != 0 && strings->sh_size == (way != 2 ? 11 + 6 + 11 + 31 : 32 + 11 + 6 + 11) && strings->sh_addralign == 4,
                                    "sections to merge that are aligned, of wider characters or not of strings are contributions as any other", link_errors);
            }
            else if (link == 5)
            {
                foreign_test_expect(tally, status > 0, "a reference to a string whose value is past its four bytes is refused", link_errors);
            }
            else if (way != 2)
            {
                const String8 message = foreign_test_read(arena, link_errors);
                const char* file = strrchr(objects[refused], '/');
                foreign_test_expect(tally, status > 0 && message.pointer != 0 && file != 0 && strstr(message.pointer, file + 1) != 0,
                                    link == 3 ? "a section of strings to merge that doesn't end with a NUL is refused, naming its object" :
                                                "a reference by its symbol outside a section of strings to merge is refused, naming its object",
                                    link_errors);
            }
            else
            {
                // Concatenated, the section is bytes as any other's, and a place past it its place plus the distance.
                foreign_test_expect(tally, status == 0, "the same objects link without the merge", link_errors);
            }
        }
        for (uint32_t way = 1; lined && link == 0 && way < 2; way += 1)
        {
            foreign_test_expect(tally, files[0].pointer != 0 && files[way].pointer != 0 && files[0].length == files[way].length &&
                                       memcmp(files[0].pointer, files[way].pointer, files[0].length) == 0,
                                "the same bytes on 8 lanes as on 1", "merged strings");
        }
        if (lined && cross_check && link < 4)
        {
            ForeignTestPath theirs;
            ForeignTestPath lld_errors;
            snprintf(theirs, sizeof(theirs), "%s/strings%u.lld", directory, link);
            snprintf(lld_errors, sizeof(lld_errors), "%s.err", theirs);
            static const char* const head[] = { "ld.lld", "--hash-style=gnu", "--build-id", "--eh-frame-hdr", "-z", "now", "-z", "relro", "-o" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = theirs;
            count += 1;
            for (uint32_t i = 0; i < line->their_count; i += 1)
            {
                arguments[count] = line->theirs[i];
                count += 1;
            }
            arguments[count] = 0;
            const int status = test_run(arguments, "/dev/null", lld_errors);
            if (link == 0)
            {
                const String8 file = status == 0 ? foreign_test_read(arena, theirs) : (String8){ 0 };
                foreign_test_expect(tally, file.pointer != 0 && foreign_debug_test_strings_hold(file, 12 + 551, 23, true, false), "lld's output of the fixtures holds the same", lld_errors);
                foreign_test_expect(tally, file.pointer != 0 && files[0].pointer != 0 && foreign_debug_test_same_strings(files[0], file, ".debug_str", arena) &&
                                           foreign_debug_test_same_strings(files[0], file, ".debug_line_str", arena),
                                    "the fixtures' merged strings are lld's", theirs);
            }
            else
            {
                foreign_test_expect(tally, status > 0, "lld refuses the fixture too", lld_errors);
            }
        }
    }
    arena_pop_to(arena, mark);
}

// The fields' fixtures (foreign_debug_test_fields), each assembled (`compress` with GNU as's zlib compression, else
// none) and linked with a main compiled without -g. Two functions, f1 and f2, and a .debug_info whose relocations:
// write two R_X86_64_64 at one place against both (refused: which the writer's lanes patched last would decide it); an
// R_X86_64_64 against a debug section's place and one against f1 at one place (refused: the first is written in the
// pass, the second by the writer after); an R_X86_64_64 and an R_X86_64_32 whose fields overlap by 4 bytes (refused);
// and two fields out of order without overlapping (linked, as lld links them). Then a .debug_frame aligned to 16 behind
// a .debug_info of 3 bytes, uncompressed and compressed (ch_addralign): the output's section 16-aligned in the file and
// in its sh_addralign, as lld's.
typedef struct ForeignDebugTestFields ForeignDebugTestFields;
struct ForeignDebugTestFields
{
    const char* name;
    const char* text;
    bool compress;
    bool refused;
};

#define BUSTER_FOREIGN_DEBUG_TEST_FUNCTIONS \
    "    .text\n    .globl f1\n    .type f1, @function\nf1:\n    ret\n    .size f1, .-f1\n" \
    "    .globl f2\n    .type f2, @function\nf2:\n    ret\n    .size f2, .-f2\n"

static const ForeignDebugTestFields foreign_debug_test_fields_fixtures[] = {
    {
        "same",
        BUSTER_FOREIGN_DEBUG_TEST_FUNCTIONS "    .section .debug_info,\"\",@progbits\n    .reloc ., R_X86_64_64, f1\n    .reloc ., R_X86_64_64, f2\n    .quad 0\n",
        false,
        true,
    },
    {
        "mixed",
        BUSTER_FOREIGN_DEBUG_TEST_FUNCTIONS "    .section .debug_str,\"MS\",@progbits,1\n.Lname:\n    .asciz \"name\"\n"
                                             "    .section .debug_info,\"\",@progbits\n    .reloc ., R_X86_64_64, .Lname\n    .reloc ., R_X86_64_64, f1\n    .quad 0\n",
        false,
        true,
    },
    {
        "partial",
        BUSTER_FOREIGN_DEBUG_TEST_FUNCTIONS "    .section .debug_info,\"\",@progbits\n    .reloc ., R_X86_64_64, f1\n    .reloc .+4, R_X86_64_32, f2\n    .quad 0\n",
        false,
        true,
    },
    {
        "unsorted",
        BUSTER_FOREIGN_DEBUG_TEST_FUNCTIONS "    .section .debug_info,\"\",@progbits\n    .quad 0x7777777777777777\n    .reloc .+8, R_X86_64_64, f2\n"
                                             "    .reloc ., R_X86_64_64, f1\n    .quad 0\n    .quad 0\n",
        false,
        false,
    },
    {
        "aligned",
        "    .section .debug_info,\"\",@progbits\n    .byte 1, 2, 3\n    .section .debug_frame,\"\",@progbits\n    .balign 16\n    .quad 0x6565656565656565\n    .zero 4088\n",
        false,
        false,
    },
    {
        "aligned-zlib",
        "    .section .debug_info,\"\",@progbits\n    .byte 1, 2, 3\n    .section .debug_frame,\"\",@progbits\n    .balign 16\n    .quad 0x6565656565656565\n    .zero 4088\n",
        true,
        false,
    },
};

// What a linked fixture must hold: for "unsorted", f1's and f2's addresses in its two fields after the marker; for the
// aligned ones, .debug_frame 16-aligned in the file and in its sh_addralign, starting with its marker.
static bool foreign_debug_test_fields_hold(String8 file, const char* name)
{
    bool result = file.pointer != 0;
    if (result && strcmp(name, "unsorted") == 0)
    {
        const uint8_t* fields = foreign_debug_test_marked(file, ".debug_info", UINT64_C(0x7777777777777777), 8, 24);
        uint64_t values[2] = { 0 };
        if (fields != 0)
        {
            memcpy(values, fields + 8, sizeof(values));
        }
        result = fields != 0 && values[0] == foreign_debug_test_symbol(file, "f1") && values[1] == foreign_debug_test_symbol(file, "f2") && values[0] != values[1];
    }
    else if (result)
    {
        const DynamicTestImage image = dynamic_test_image(file);
        const Elf64_Shdr* frame = dynamic_test_section(&image, ".debug_frame");
        const uint64_t marker = UINT64_C(0x6565656565656565);
        result = frame != 0 && frame->sh_addralign == 16 && frame->sh_offset % 16 == 0 && frame->sh_size >= 8 && memcmp(file.pointer + frame->sh_offset, &marker, 8) == 0;
    }
    return result;
}

// Debug relocation fields that overlap, out of order, and debug sections' alignment (foreign_debug_test_fields_fixtures),
// each fixture linked on 1 lane, on 8 and by the exact path: refused alike, or linked into the same bytes, which run and
// hold what foreign_debug_test_fields_hold checks; then a fixture whose second relocation section relocates .debug_info
// too, which the importer refuses (as lld refuses it). With --cross-check, lld's outputs of the linked ones hold the
// same.
static void foreign_debug_test_fields(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath plain;
    snprintf(plain, sizeof(plain), "%s/dbg_plain.o", directory);
    for (uint32_t f = 0; f <= BUSTER_ARRAY_LENGTH(foreign_debug_test_fields_fixtures); f += 1)
    {
        // The last: the "partial" fixture's .rela.debug_info given a second relocation section's role, by turning
        // .rela.debug_aranges' target to .debug_info.
        const bool twice = f == BUSTER_ARRAY_LENGTH(foreign_debug_test_fields_fixtures);
        const ForeignDebugTestFields* fixture = twice ? 0 : &foreign_debug_test_fields_fixtures[f];
        const char* name = twice ? "twice" : fixture->name;
        ForeignTestPath source;
        ForeignTestPath object;
        ForeignTestPath errors;
        snprintf(source, sizeof(source), "%s/dbg_fields-%s.s", directory, name);
        snprintf(object, sizeof(object), "%s/dbg_fields-%s.o", directory, name);
        snprintf(errors, sizeof(errors), "%s.err", object);
        static const char twice_text[] = BUSTER_FOREIGN_DEBUG_TEST_FUNCTIONS "    .section .debug_info,\"\",@progbits\n    .reloc ., R_X86_64_64, f1\n    .quad 0\n"
                                         "    .section .debug_aranges,\"\",@progbits\n    .reloc ., R_X86_64_64, f2\n    .quad 0\n";
        const char* text = twice ? twice_text : fixture->text;
        char* assemble[] = { (char*)"as", fixture != 0 && fixture->compress ? (char*)"--compress-debug-sections=zlib" : (char*)"--compress-debug-sections=none", source,
                             (char*)"-o", object, 0 };
        bool assembled = foreign_test_write(source, text, strlen(text)) && test_run(assemble, "/dev/null", errors) == 0;
        if (assembled && twice)
        {
            // .rela.debug_aranges' sh_info turned to .debug_info's index.
            const String8 bytes = foreign_test_read(arena, object);
            ImportElf elf = { 0 };
            assembled = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
            uint32_t info = 0;
            uint32_t aranges = 0;
            for (uint32_t section = 1; assembled && section < elf.section_count; section += 1)
            {
                const Elf64_Shdr header = import_section_header(&elf, section);
                const char* section_name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
                info = strcmp(section_name, ".debug_info") == 0 ? section : info;
                aranges = strcmp(section_name, ".rela.debug_aranges") == 0 ? section : aranges;
            }
            char* copy = assembled && info != 0 && aranges != 0 ? arena_push(arena, bytes.length, 8) : 0;
            assembled = copy != 0;
            if (assembled)
            {
                memcpy(copy, bytes.pointer, bytes.length);
                memcpy(copy + elf.section_offset + (uint64_t)aranges * sizeof(Elf64_Shdr) + offsetof(Elf64_Shdr, sh_info), &info, sizeof(info));
                assembled = foreign_test_write(object, copy, bytes.length);
            }
        }
        foreign_test_expect(tally, assembled, "assemble a debug fields' fixture", errors);
        const bool refused = twice || fixture->refused;
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        const bool lined = assembled && line != 0 && arguments != 0;
        if (lined)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, plain, true, true);
            foreign_test_add(line, object, true, true);
            foreign_test_pie_end(line, system);
        }
        static const char* const ways[2] = { "--lanes=1", "--lanes=8" };
        String8 files[3] = { 0 };
        String8 messages[3] = { 0 };
        for (uint32_t way = 0; lined && way < 2; way += 1)
        {
            ForeignTestPath output;
            ForeignTestPath link_errors;
            snprintf(output, sizeof(output), "%s/fields-%s.out%u", directory, name, way);
            snprintf(link_errors, sizeof(link_errors), "%s.err", output);
            static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = (char*)ways[way];
            arguments[count + 1] = (char*)"-o";
            arguments[count + 2] = output;
            count += 3;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count] = line->ours[i];
                count += 1;
            }
            arguments[count] = 0;
            const int status = test_run(arguments, "/dev/null", link_errors);
            messages[way] = foreign_test_read(arena, link_errors);
            if (refused)
            {
                // The overlapping fields' refusal names their relocation section; the importer's of a second relocation
                // section names the object.
                foreign_test_expect(tally, status > 0 && messages[way].pointer != 0 && (twice || strstr(messages[way].pointer, ".debug") != 0),
                                    "link-foreign refuses overlapping debug fields, naming their relocation section", link_errors);
            }
            else
            {
                foreign_test_expect(tally, status == 0, "link-foreign links debug fields out of order and aligned debug sections", link_errors);
                files[way] = status == 0 ? foreign_test_read(arena, output) : (String8){ 0 };
                char* run[] = { output, 0 };
                foreign_test_expect(tally, status == 0 && test_run(run, "/dev/null", "/dev/null") == 0, "the program runs", output);
                foreign_test_expect(tally, foreign_debug_test_fields_hold(files[way], name), "fields out of order as they are, and a debug section at its alignment", output);
            }
        }
        for (uint32_t way = 1; lined && way < 2; way += 1)
        {
            const bool same = refused ? messages[0].pointer != 0 && messages[way].pointer != 0 && strcmp(messages[0].pointer, messages[way].pointer) == 0 :
                                        files[0].pointer != 0 && files[way].pointer != 0 && files[0].length == files[way].length &&
                                        memcmp(files[0].pointer, files[way].pointer, files[0].length) == 0;
            foreign_test_expect(tally, same, "the same refusal, or the same bytes, on 8 lanes and by the exact path as on 1", object);
        }
        if (lined && cross_check && !refused)
        {
            ForeignTestPath theirs;
            ForeignTestPath lld_errors;
            snprintf(theirs, sizeof(theirs), "%s/fields-%s.lld", directory, name);
            snprintf(lld_errors, sizeof(lld_errors), "%s.err", theirs);
            static const char* const head[] = { "ld.lld", "--hash-style=gnu", "--build-id", "--eh-frame-hdr", "-z", "now", "-z", "relro", "-o" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = theirs;
            count += 1;
            for (uint32_t i = 0; i < line->their_count; i += 1)
            {
                arguments[count] = line->theirs[i];
                count += 1;
            }
            arguments[count] = 0;
            const bool linked = test_run(arguments, "/dev/null", lld_errors) == 0;
            foreign_test_expect(tally, linked && foreign_debug_test_fields_hold(foreign_test_read(arena, theirs), name), "lld's output holds the same fields and alignment", theirs);
        }
    }
    arena_pop_to(arena, mark);
}

// The chunks' fixture (foreign_debug_test_chunks): sections of relocated fields long enough that three of the output's
// chunk boundaries in a row fall in each, whatever comes before them in the file, with a byte between the fields, so
// that the boundaries fall at three places in a row of the fields' period and one cuts a field: a .debug_addr of
// R_X86_64_64s against f1, each with its number in its addend (9 bytes a field: a chunk is 1 more than a multiple of 9),
// and a .debug_info of R_X86_64_32s against a place in .debug_str, each with its number too (5 bytes a field: a chunk
// is 4 more than a multiple of 5); the .debug_str is without the flags of strings to merge, so that it is
// concatenated, a place in it and past it its place in the output plus the number. Each addend has a nonzero byte at every place of its field
// (BUSTER_FOREIGN_DEBUG_TEST_CHUNK_QUAD and _LONG), so that a byte of a field that no chunk wrote, which the assembler
// left zero, shows. Before .debug_addr's fields, three more against the symbols whose addresses aren't a definition's
// place: an absolute symbol (its value), a weak one defined nowhere (address 0) and a name of the linker's own, _end.
// The counts are the source's .rept counts.
#define BUSTER_FOREIGN_DEBUG_TEST_CHUNK_QUADS 120000
#define BUSTER_FOREIGN_DEBUG_TEST_CHUNK_LONGS 220000
#define BUSTER_FOREIGN_DEBUG_TEST_CHUNK_QUAD 0x1122334455000000ull
#define BUSTER_FOREIGN_DEBUG_TEST_CHUNK_LONG 0x11000000u
static const char foreign_debug_test_chunks_source[] =
    BUSTER_FOREIGN_DEBUG_TEST_FUNCTIONS
    "    .globl dbg_chunks_absolute\n"
    "    .set dbg_chunks_absolute, 0x12345678\n"
    "    .weak dbg_chunks_missing\n"
    "    .section .debug_str,\"\",@progbits\n"
    "    .asciz \"dbg_chunks_before\"\n"
    ".Lplace:\n"
    "    .asciz \"dbg_chunks_place\"\n"
    "    .section .debug_addr,\"\",@progbits\n"
    "    .quad 0x6464615f6b6e6863\n"
    "    .quad dbg_chunks_absolute + 0x1122334455000000\n"
    "    .quad dbg_chunks_missing + 0x1122334455000000\n"
    "    .quad _end + 0x1122334455000000\n"
    "    .set number, 0\n"
    "    .rept 120000\n"
    "    .quad f1 + 0x1122334455000000 + number\n"
    "    .byte 0x11\n"
    "    .set number, number + 1\n"
    "    .endr\n"
    "    .section .debug_info,\"\",@progbits\n"
    "    .quad 0x666e695f6b6e6863\n"
    "    .set number, 0\n"
    "    .rept 220000\n"
    "    .long .Lplace + 0x11000000 + number\n"
    "    .byte 0x22\n"
    "    .set number, number + 1\n"
    "    .endr\n";

// Whether an output holds the chunks' fixture's fields: each quad f1's address plus its number, each long the place's
// offset in .debug_str plus its number, and each byte between them as assembled. *cut counts the fields that a chunk
// boundary of the file cuts.
static bool foreign_debug_test_chunks_hold(String8 file, uint64_t* cut)
{
    const DynamicTestImage image = dynamic_test_image(file);
    const Elf64_Shdr* strings = dynamic_test_section(&image, ".debug_str");
    const uint64_t quads = BUSTER_FOREIGN_DEBUG_TEST_CHUNK_QUADS;
    const uint64_t longs = BUSTER_FOREIGN_DEBUG_TEST_CHUNK_LONGS;
    const uint8_t* addresses = foreign_debug_test_marked(file, ".debug_addr", 0x6464615f6b6e6863ull, 8, 32 + 9 * quads);
    const uint8_t* offsets = foreign_debug_test_marked(file, ".debug_info", 0x666e695f6b6e6863ull, 8, 8 + 5 * longs);
    const uint8_t* place = foreign_debug_test_marked(file, ".debug_str", 0x6e7568635f676264ull, 8, sizeof("dbg_chunks_place"));
    const uint64_t function = foreign_debug_test_symbol(file, "f1");
    const uint64_t end = foreign_debug_test_symbol(file, "_end");
    bool result = strings != 0 && addresses != 0 && offsets != 0 && place != 0 && function != UINT64_MAX && end != UINT64_MAX;
    // The absolute symbol's value, address 0 for the weak one defined nowhere (a PIE's base), and _end's.
    const uint64_t others[3] = { 0x12345678, 0, end };
    for (uint32_t i = 0; result && i < 3; i += 1)
    {
        uint64_t value;
        memcpy(&value, addresses + 8 + 8 * i, sizeof(value));
        result = value == others[i] + BUSTER_FOREIGN_DEBUG_TEST_CHUNK_QUAD;
    }
    // The marker "dbg_chun" is the first string's start too: the place is the second string, 18 bytes on.
    const uint64_t place_offset = result ? (uint64_t)(place - ((const uint8_t*)file.pointer + strings->sh_offset)) + sizeof("dbg_chunks_before") : 0;
    *cut = 0;
    for (uint64_t i = 0; result && i < quads; i += 1)
    {
        const uint8_t* field = addresses + 32 + 9 * i;
        uint64_t value;
        memcpy(&value, field, sizeof(value));
        result = value == function + BUSTER_FOREIGN_DEBUG_TEST_CHUNK_QUAD + i && field[8] == 0x11;
        const uint64_t at = (uint64_t)(field - (const uint8_t*)file.pointer);
        *cut += at / BUSTER_EXECUTABLE_CHUNK_BYTES != (at + 7) / BUSTER_EXECUTABLE_CHUNK_BYTES ? 1 : 0;
    }
    for (uint64_t i = 0; result && i < longs; i += 1)
    {
        const uint8_t* field = offsets + 8 + 5 * i;
        uint32_t value;
        memcpy(&value, field, sizeof(value));
        result = value == place_offset + BUSTER_FOREIGN_DEBUG_TEST_CHUNK_LONG + i && field[4] == 0x22;
        const uint64_t at = (uint64_t)(field - (const uint8_t*)file.pointer);
        *cut += at / BUSTER_EXECUTABLE_CHUNK_BYTES != (at + 3) / BUSTER_EXECUTABLE_CHUNK_BYTES ? 1 : 0;
    }
    return result;
}

// Debug sections' relocations across the output's chunks (#4273, foreign_debug_test_chunks_source): the fixture linked
// on 1, 2, 3 and 8 lanes and by the exact path into the same bytes, which run, hold every field's value and the bytes
// between, and have fields that a chunk boundary cuts, in both sections; and written in order into a FIFO, whose
// reader gets those bytes, with the parts patched in the writer's copies.
static void foreign_debug_test_chunks(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath plain;
    ForeignTestPath source;
    ForeignTestPath object;
    ForeignTestPath errors;
    snprintf(plain, sizeof(plain), "%s/dbg_plain.o", directory);
    snprintf(source, sizeof(source), "%s/dbg_chunks.s", directory);
    snprintf(object, sizeof(object), "%s/dbg_chunks.o", directory);
    snprintf(errors, sizeof(errors), "%s.err", object);
    char* assemble[] = { (char*)"as", (char*)"--compress-debug-sections=none", source, (char*)"-o", object, 0 };
    const bool assembled = foreign_test_write(source, foreign_debug_test_chunks_source, sizeof(foreign_debug_test_chunks_source) - 1) &&
                           test_run(assemble, "/dev/null", errors) == 0;
    foreign_test_expect(tally, assembled, "assemble the chunks' fixture", errors);
    ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
    char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
    const bool lined = assembled && line != 0 && arguments != 0;
    foreign_test_expect(tally, lined, "room for the chunks' line", 0);
    if (lined)
    {
        *line = (ForeignTestLine){ 0 };
        foreign_test_pie_begin(line, system);
        foreign_test_add(line, plain, true, true);
        foreign_test_add(line, object, true, true);
        foreign_test_pie_end(line, system);
    }
    // The last way's output is a FIFO, which a reader copies to a file.
    static const char* const ways[5] = { "--lanes=1", "--lanes=2", "--lanes=3", "--lanes=8", "--lanes=3" };
    String8 files[6] = { 0 };
    for (uint32_t way = 0; lined && way < 5; way += 1)
    {
        const bool ordered = way == 4;
        ForeignTestPath output;
        ForeignTestPath copy;
        ForeignTestPath link_errors;
        snprintf(output, sizeof(output), "%s/chunks.out%u", directory, way);
        snprintf(copy, sizeof(copy), "%s.copy", output);
        snprintf(link_errors, sizeof(link_errors), "%s.err", output);
        pid_t reader = -1;
        bool ready = true;
        if (ordered)
        {
            // The reader opens the FIFO first, which the writer's open then finds, and reads it to its end.
            ready = mkfifo(output, 0644) == 0;
            reader = ready ? fork() : -1;
            if (reader == 0)
            {
                char* read_arguments[] = { (char*)"cat", output, 0 };
                _exit(test_run(read_arguments, copy, "/dev/null") == 0 ? 0 : 1);
            }
            ready = ready && reader > 0;
        }
        static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" };
        uint32_t count = 0;
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
        {
            arguments[count] = (char*)head[i];
            count += 1;
        }
        arguments[count] = (char*)ways[way];
        arguments[count + 1] = (char*)"-o";
        arguments[count + 2] = output;
        count += 3;
        for (uint32_t i = 0; i < line->our_count; i += 1)
        {
            arguments[count] = line->ours[i];
            count += 1;
        }
        arguments[count] = 0;
        const int status = ready ? test_run(arguments, "/dev/null", link_errors) : -1;
        int read_status = 0;
        const bool read = reader <= 0 || (waitpid(reader, &read_status, 0) == reader && WIFEXITED(read_status) && WEXITSTATUS(read_status) == 0);
        foreign_test_expect(tally, status == 0 && read, ordered ? "link-foreign writes the chunks' fixture into a FIFO" : "link-foreign links the chunks' fixture", link_errors);
        files[way] = status == 0 && read ? foreign_test_read(arena, ordered ? copy : output) : (String8){ 0 };
        if (way == 0)
        {
            uint64_t cut = 0;
            char* run[] = { output, 0 };
            foreign_test_expect(tally, status == 0 && test_run(run, "/dev/null", "/dev/null") == 0, "the program runs", output);
            const bool held = files[0].pointer != 0 && foreign_debug_test_chunks_hold(files[0], &cut);
            foreign_test_expect(tally, held, "every field of the chunks' fixture holds its value, and the bytes between are as assembled", output);
            foreign_test_expect(tally, held && cut >= 2, "chunk boundaries cut fields of the chunks' fixture", output);
            printf("  chunks: %u fields of 8 bytes and %u of 4 over %llu chunks, %llu of them cut by a boundary\n", BUSTER_FOREIGN_DEBUG_TEST_CHUNK_QUADS,
                   BUSTER_FOREIGN_DEBUG_TEST_CHUNK_LONGS, (unsigned long long)((files[0].length + BUSTER_EXECUTABLE_CHUNK_BYTES - 1) / BUSTER_EXECUTABLE_CHUNK_BYTES),
                   (unsigned long long)cut);
        }
        else
        {
            const bool same = files[0].pointer != 0 && files[way].pointer != 0 && files[0].length == files[way].length &&
                              memcmp(files[0].pointer, files[way].pointer, files[0].length) == 0;
            foreign_test_expect(tally, same, ordered ? "a FIFO's reader gets the bytes of the file" : "the same bytes on more lanes and by the exact path as on 1", output);
        }
    }
    arena_pop_to(arena, mark);
}

// Compressed debug sections that declare no bytes (Elf64_Chdr.ch_size 0), from a .debug_abbrev that GNU as compresses
// (without relocations, which a section of no bytes would have past its end): with the empty zlib stream
// (78 9c 03 00 00 00 00 01) as its contents, linked on 1 lane, on 8 and by the exact path; with its stream as GNU as
// compressed it, which gives more than no bytes, and with bytes that aren't a stream, refused alike, naming the object
// and the section. A stream of no bytes is checked as any other.
static void foreign_debug_test_zero_streams(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath source;
    ForeignTestPath object;
    ForeignTestPath plain;
    ForeignTestPath errors;
    snprintf(source, sizeof(source), "%s/dbg_zero.s", directory);
    snprintf(object, sizeof(object), "%s/dbg_zero.o", directory);
    snprintf(plain, sizeof(plain), "%s/dbg_plain.o", directory);
    snprintf(errors, sizeof(errors), "%s.err", object);
    static const char text[] = "    .section .debug_abbrev,\"\",@progbits\n    .quad 0x1234567812345678\n    .zero 1024\n";
    char* assemble[] = { (char*)"as", (char*)"--compress-debug-sections=zlib", source, (char*)"-o", object, 0 };
    const bool assembled = foreign_test_write(source, text, sizeof(text) - 1) && test_run(assemble, "/dev/null", errors) == 0;
    const String8 bytes = assembled ? foreign_test_read(arena, object) : (String8){ 0 };
    ImportElf elf = { 0 };
    bool found = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
    uint32_t abbrev = 0;
    for (uint32_t section = 1; found && section < elf.section_count; section += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, section);
        const char* name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
        abbrev = strcmp(name, ".debug_abbrev") == 0 && (header.sh_flags & SHF_COMPRESSED) != 0 && header.sh_size > sizeof(Elf64_Chdr) + 8 ? section : abbrev;
    }
    found = found && abbrev != 0;
    foreign_test_expect(tally, found, "assemble a zlib-compressed .debug_abbrev", errors);
    const Elf64_Shdr header = found ? import_section_header(&elf, abbrev) : (Elf64_Shdr){ 0 };
    static const char* const names[3] = { "empty", "compressed", "garbage" };
    for (uint32_t variant = 0; found && variant < 3; variant += 1)
    {
        ForeignTestPath copy_path;
        snprintf(copy_path, sizeof(copy_path), "%s/dbg_zero-%s.o", directory, names[variant]);
        uint8_t* copy = arena_push(arena, bytes.length, 8);
        bool made = copy != 0;
        if (made)
        {
            static const uint8_t empty_stream[8] = { 0x78, 0x9c, 0x03, 0x00, 0x00, 0x00, 0x00, 0x01 };
            const uint64_t zero = 0;
            memcpy(copy, bytes.pointer, bytes.length);
            memcpy(copy + header.sh_offset + offsetof(Elf64_Chdr, ch_size), &zero, sizeof(zero));
            if (variant == 0)
            {
                const uint64_t size = sizeof(Elf64_Chdr) + sizeof(empty_stream);
                memcpy(copy + header.sh_offset + sizeof(Elf64_Chdr), empty_stream, sizeof(empty_stream));
                memcpy(copy + elf.section_offset + (uint64_t)abbrev * sizeof(Elf64_Shdr) + offsetof(Elf64_Shdr, sh_size), &size, sizeof(size));
            }
            else if (variant == 2)
            {
                memset(copy + header.sh_offset + sizeof(Elf64_Chdr), 0xff, header.sh_size - sizeof(Elf64_Chdr));
            }
            made = foreign_test_write(copy_path, copy, bytes.length);
        }
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        const bool lined = made && line != 0 && arguments != 0;
        foreign_test_expect(tally, lined, "a compressed section of no bytes' copy", copy_path);
        if (lined)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, plain, true, true);
            foreign_test_add(line, copy_path, true, true);
            foreign_test_pie_end(line, system);
        }
        static const char* const ways[2] = { "--lanes=1", "--lanes=8" };
        for (uint32_t way = 0; lined && way < 2; way += 1)
        {
            ForeignTestPath output;
            ForeignTestPath link_errors;
            snprintf(output, sizeof(output), "%s/zero-%s.out%u", directory, names[variant], way);
            snprintf(link_errors, sizeof(link_errors), "%s.err", output);
            static const char* const head[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" };
            uint32_t count = 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(head); i += 1)
            {
                arguments[count] = (char*)head[i];
                count += 1;
            }
            arguments[count] = (char*)ways[way];
            arguments[count + 1] = (char*)"-o";
            arguments[count + 2] = output;
            count += 3;
            for (uint32_t i = 0; i < line->our_count; i += 1)
            {
                arguments[count] = line->ours[i];
                count += 1;
            }
            arguments[count] = 0;
            const int status = test_run(arguments, "/dev/null", link_errors);
            const String8 message = foreign_test_read(arena, link_errors);
            const char* file = strrchr(copy_path, '/');
            if (variant == 0)
            {
                char* run[] = { output, 0 };
                foreign_test_expect(tally, status == 0 && test_run(run, "/dev/null", "/dev/null") == 0, "a compressed section of no bytes and an empty stream links", link_errors);
            }
            else
            {
                foreign_test_expect(tally, status > 0 && message.pointer != 0 && strstr(message.pointer, "doesn't decompress to its size") != 0 && file != 0 &&
                                               strstr(message.pointer, file + 1) != 0 && strstr(message.pointer, ".debug") != 0,
                                    "a compressed section of no bytes whose stream isn't empty is refused, naming its object and section", link_errors);
            }
        }
    }
    arena_pop_to(arena, mark);
}

// The writer's side of a relocation section for foreign_debug_test_twins: a link of `BUSTER_FOREIGN_DEBUG_TEST_SYMBOLS`
// absolute symbols, symbol s at 0x400000 + 16 * s, so that a reference to one has a value without a layout.
#define BUSTER_FOREIGN_DEBUG_TEST_SYMBOLS 4400

// The check's twins and the writer's on one copy of the object: `file` (`length` bytes, its relocation section
// `relocation` moved to its end) ending at a PROT_NONE page. The vector check's run against the one-at-a-time check's:
// the same result, first field's offset, last field's end and R_X86_64_NONEs. Then, for a section that passes with its
// fields in order, the writer's batches (executable_debug_apply) against one relocation at a time over the whole part
// (executable_debug_exact): the same bytes and failures, with the part whole and cut in two at each of `cuts` places,
// as a chunk's boundary cuts it, each half applied alone to bytes with a PROT_NONE page where the other half would be.
static bool foreign_debug_test_twins(const uint8_t* file, uint64_t length, uint32_t relocation, const uint8_t* contents, uint64_t size)
{
    ImportElf elf = { 0 };
    ImportSymbols symbols = { 0 };
    bool same = import_elf(&elf, (String8){ .pointer = (char*)file, .length = length }, ET_REL, NULL).error == IMPORT_ERROR_NONE &&
                import_symbols(&elf, &symbols).error == IMPORT_ERROR_NONE;
    const Elf64_Shdr header = same ? import_section_header(&elf, relocation) : (Elf64_Shdr){ 0 };
    ForeignObject input = { .elf = elf, .symbols = symbols };
    uint32_t kind = 0;
    const uint64_t total = header.sh_size / sizeof(Elf64_Rela);
    same = same && foreign_debug_section(&input, header.sh_info, &kind) && total <= BUSTER_FOREIGN_DEBUG_TEST_RELOCATIONS;
    // Each kept debug section at a place of its own, and a third of the symbols without one in the link.
    uint64_t bases[256];
    SymbolId map[4096];
    same = same && elf.section_count <= BUSTER_ARRAY_LENGTH(bases) && symbols.count <= BUSTER_ARRAY_LENGTH(map);
    for (uint32_t section = 0; same && section < elf.section_count; section += 1)
    {
        uint32_t other = 0;
        bases[section] = foreign_debug_section(&input, section, &other) ? 0x1000ull * section + 0x30 : UINT64_MAX;
    }
    for (uint32_t index = 0; same && index < symbols.count; index += 1)
    {
        map[index] = index % 3 == 0 ? 0 : index + 100;
    }
    ImportObject object = { .symbols = map, .symbol_count = symbols.count };
    static uint64_t meanings[4096];
    // The object's sections of strings to merge, as one pool, merged as a link's are (on this thread), so that a
    // reference into one goes through its map on both sides.
    static uint32_t strings[256];
    static ForeignDebugStringSection string_sections[8];
    static ExecutableDebugStrings maps[8];
    static uint64_t string_costs[8];
    static uint8_t string_storage[1u << 21];
    Arena string_arena = { .base = string_storage, .capacity = sizeof(string_storage) };
    uint32_t string_count = 0;
    for (uint32_t s = 0; same && s < elf.section_count; s += 1)
    {
        const Elf64_Shdr candidate = import_section_header(&elf, s);
        uint32_t other = 0;
        strings[s] = BUSTER_FOREIGN_DEBUG_STRINGS_NONE;
        if (s != 0 && foreign_debug_section(&input, s, &other) && candidate.sh_size != 0 && string_count < BUSTER_ARRAY_LENGTH(maps) &&
            foreign_debug_strings_mergeable(&candidate, candidate.sh_addralign > 1 ? candidate.sh_addralign : 1))
        {
            ForeignDebugStringSection* merged = &string_sections[string_count];
            *merged = (ForeignDebugStringSection){ .section = s, .bytes = file + candidate.sh_offset, .size = candidate.sh_size };
            merged->index = BUSTER_ARENA_PUSH_ARRAY(&string_arena, uint32_t, (candidate.sh_size + BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET - 1) / BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET + 1);
            same = merged->index != 0;
            string_costs[string_count] = (string_count != 0 ? string_costs[string_count - 1] : 0) + candidate.sh_size;
            strings[s] = string_count;
            string_count += 1;
        }
    }
    if (same && string_count != 0)
    {
        ForeignDebugStringPool pool = { .sections = string_sections, .count = string_count, .costs = string_costs, .base = 0x2000, .limit = UINT32_MAX, .arena = &string_arena };
        foreign_debug_strings_merge(&pool);
        same = pool.result.error == FOREIGN_LINK_ERROR_NONE;
        for (uint32_t m = 0; same && m < string_count; m += 1)
        {
            const ForeignDebugStringSection* merged = &string_sections[m];
            maps[m] = (ExecutableDebugStrings){ .index = merged->index, .strings = merged->strings, .size = merged->size };
        }
    }
    if (same && symbols.count != 0)
    {
        foreign_debug_resolve(&input, &object, bases, strings, meanings);
    }
    const ForeignDebugSection section = {
        .input = &input,
        .relocation_section = relocation,
        .size = size,
        .bases = bases,
        .meanings = meanings,
        .strings = strings,
        .string_sections = string_sections,
    };
    ForeignDebugChecked checked[2] = { { .first_offset = UINT64_MAX }, { .first_offset = UINT64_MAX } };
    const ForeignLinkResult a = same ? foreign_debug_check_vector(&section, &checked[0]) : (ForeignLinkResult){ 0 };
    const ForeignLinkResult b = same ? foreign_debug_check(&section, 0, total, &checked[1]) : (ForeignLinkResult){ 0 };
    same = same && a.error == b.error && a.object == b.object && a.import.error == b.import.error && a.import.offset == b.import.offset &&
           a.import.section == b.import.section && a.import.relocation == b.import.relocation && a.import.type == b.import.type &&
           (a.error != FOREIGN_LINK_ERROR_NONE ||
            (checked[0].first_offset == checked[1].first_offset && checked[0].end == checked[1].end && checked[0].skips == checked[1].skips));
    // The writer's part, where the check passes it as it is.
    if (same && a.error == FOREIGN_LINK_ERROR_NONE && checked[0].end != UINT64_MAX && !checked[0].skips && size != 0)
    {
        static AtomId atoms[BUSTER_FOREIGN_DEBUG_TEST_SYMBOLS];
        static uint64_t values[BUSTER_FOREIGN_DEBUG_TEST_SYMBOLS + 8];
        static uint8_t sources[BUSTER_FOREIGN_DEBUG_TEST_SYMBOLS];
        static uint32_t references[BUSTER_FOREIGN_DEBUG_TEST_SYMBOLS];
        for (uint32_t symbol = 0; symbol < BUSTER_FOREIGN_DEBUG_TEST_SYMBOLS; symbol += 1)
        {
            values[symbol] = 0x400000 + 16ull * symbol;
            sources[symbol] = BUSTER_LINK_SOURCE_ABSOLUTE;
        }
        const Link link = { .symbols = { .atom = atoms, .value = values, .source = sources, .reference = references, .count = BUSTER_FOREIGN_DEBUG_TEST_SYMBOLS } };
        static ExecutableLayout layout;
        const ExecutableDebugPart part = {
            .size = size,
            .bytes = contents,
            .relocations = file + header.sh_offset,
            .relocation_count = total,
            .meanings = meanings,
            .meaning_count = symbols.count,
        };
        ExecutableDebugSections debug = { .parts = &part, .strings = maps, .string_count = string_count };
        debug.sizes[kind] = size;
        for (uint32_t k = kind + 1; k <= BUSTER_EXECUTABLE_DEBUG_KINDS; k += 1)
        {
            debug.part_begin[k] = 1;
        }
        const ExecutableDebugPatch patch = { .link = &link, .layout = &layout, .debug = &debug, .addresses = values };
        const uint32_t output_section = EXECUTABLE_SECTION_DEBUG_INFO + kind;
        // The first half's bytes end at a PROT_NONE page and the second half's start after one, so that a write outside
        // a half's range faults; the reference's are whole.
        const uint64_t page = 4096;
        const uint64_t pages = (size + page - 1) / page;
        ForeignTestEdge first_half = { 0 };
        ForeignTestEdge whole = { 0 };
        uint8_t* guarded = mmap(0, (pages + 1) * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        same = foreign_test_edge(&first_half, size) && foreign_test_edge(&whole, size) && guarded != MAP_FAILED && mprotect(guarded, page, PROT_NONE) == 0;
        // Whole, then cut at the places around the first fields and the last one's: inside a field, at its ends, and
        // between two.
        uint64_t cuts[64];
        uint32_t cut_count = 0;
        cuts[cut_count++] = size;
        for (uint64_t r = 0; r < total && cut_count + 10 <= BUSTER_ARRAY_LENGTH(cuts); r += r < 3 || r + 1 == total ? 1 : total - 1 - r)
        {
            Elf64_Rela entry;
            memcpy(&entry, part.relocations + r * sizeof(Elf64_Rela), sizeof(entry));
            for (uint64_t delta = 0; delta <= 9; delta += 1)
            {
                const uint64_t cut = entry.r_offset + delta;
                cuts[cut_count] = cut;
                cut_count += cut != 0 && cut < size ? 1 : 0;
            }
        }
        for (uint32_t c = 0; same && c < cut_count; c += 1)
        {
            const uint64_t cut = cuts[c];
            uint8_t* before = first_half.end - cut;
            uint8_t* after = guarded + page;
            uint8_t* exact = whole.end - size;
            // A relocation's value doesn't depend on what its field held: every byte starts as one that few values have,
            // so that a byte left unwritten shows.
            memset(before, 0xa5, cut);
            memset(after, 0xa5, size - cut);
            memset(exact, 0xa5, size);
            ExecutableLaneError vector_error = { 0 };
            ExecutableLaneError exact_error = { 0 };
            executable_debug_apply(&patch, &part, output_section, 0x1000, before, 0, cut, &vector_error);
            if (cut < size)
            {
                // The part's start in the second half's bytes, before them: only the bytes from the cut on are written.
                executable_debug_apply(&patch, &part, output_section, 0x1000, (uint8_t*)(uintptr_t)((uintptr_t)after - cut), cut, size, &vector_error);
            }
            for (uint64_t r = 0; r < total; r += 1)
            {
                Elf64_Rela entry;
                memcpy(&entry, part.relocations + r * sizeof(Elf64_Rela), sizeof(entry));
                SymbolId symbol = 0;
                if (!executable_debug_exact(&patch, &part, output_section, entry, exact, 0, size, &symbol))
                {
                    executable_lane_fail_debug(&exact_error, 0x1000 + entry.r_offset, symbol);
                }
            }
            same = memcmp(before, exact, cut) == 0 && memcmp(after, exact + cut, size - cut) == 0 && vector_error.error == exact_error.error &&
                   vector_error.value == exact_error.value && vector_error.symbol == exact_error.symbol;
        }
        foreign_test_edge_release(&first_half);
        foreign_test_edge_release(&whole);
        if (guarded != MAP_FAILED)
        {
            munmap(guarded, (pages + 1) * page);
        }
    }
    return same;
}

// A relocation's type is checked before its symbol index, including index zero.
static bool foreign_debug_test_missing_symbols(void)
{
    static const uint32_t types[] = { R_X86_64_NONE, R_X86_64_64, R_X86_64_32, R_X86_64_DTPOFF32, R_X86_64_DTPOFF64, R_X86_64_PC32, UINT32_MAX };
    enum
    {
        maximum = 17,
    };
    ForeignTestEdge edge;
    bool valid = foreign_test_edge(&edge, 2 * sizeof(Elf64_Shdr) + maximum * sizeof(Elf64_Rela));
    for (uint32_t n = 0; valid && n <= maximum; n += 1)
    {
        const uint64_t length = 2 * sizeof(Elf64_Shdr) + n * sizeof(Elf64_Rela);
        uint8_t* file = edge.end - length;
        const Elf64_Shdr header = { .sh_type = SHT_RELA, .sh_offset = 2 * sizeof(header), .sh_size = n * sizeof(Elf64_Rela) };
        memset(file, 0, sizeof(header));
        memcpy(file + sizeof(header), &header, sizeof(header));
        const ForeignObject input = { .elf = { .bytes = { (char*)file, length }, .section_count = 2 } };
        const ForeignDebugSection section = { .input = &input, .relocation_section = 1 };
        for (uint32_t t = 0; valid && t < BUSTER_ARRAY_LENGTH(types); t += 1)
        {
            const bool supported = t < 5;
            if (n != 0)
            {
                const Elf64_Rela first = { .r_offset = UINT64_MAX, .r_info = ELF64_R_INFO(t & 1, types[t]) };
                memcpy(file + header.sh_offset, &first, sizeof(first));
            }
            ForeignDebugChecked checked = { .end = 7 };
            const ForeignLinkResult result = foreign_debug_check_vector(&section, &checked);
            valid = checked.end == 7 && !checked.skips && result.error == (n == 0 ? FOREIGN_LINK_ERROR_NONE : supported ? FOREIGN_LINK_ERROR_IMPORT : FOREIGN_LINK_ERROR_UNSUPPORTED) &&
                    result.import.error == (n == 0 ? IMPORT_ERROR_NONE : supported ? IMPORT_ERROR_BOUNDS : IMPORT_ERROR_UNSUPPORTED) && result.import.relocation == 0 &&
                    result.import.section == (n != 0) && result.import.offset == (n == 0 ? 0 : header.sh_offset) && result.import.type == (n == 0 ? 0 : types[t]);
        }
    }
    foreign_test_edge_release(&edge);
    return valid;
}

// Change `change` of foreign_debug_test_kernels' list to relocation `j` of `entries` (`total` of them), whose section
// has `size` bytes, whose object `symbol_count` symbols and whose symbol's section `reach` bytes (0 without one);
// `symbol_entry` and `symbol_value` come out nonzero where the change is to the relocation's symbol instead: to its
// section's index, or to its value.
static void foreign_debug_test_change(uint32_t change, Elf64_Rela* entries, uint64_t j, uint64_t total, uint32_t symbol_count, uint64_t size, uint64_t reach,
                                      uint64_t* symbol_entry, uint64_t* symbol_value)
{
    Elf64_Rela* changed = &entries[j];
    const uint32_t index = (uint32_t)ELF64_R_SYM(changed->r_info);
    const uint32_t type = ELF64_R_TYPE(changed->r_info);
    switch (change)
    {
        case 1: changed->r_info = ELF64_R_INFO(index, R_X86_64_NONE); break;
        case 2: changed->r_info = ELF64_R_INFO(index, R_X86_64_PC32); break;
        case 3: changed->r_info = ELF64_R_INFO(index, R_X86_64_DTPOFF32); break;
        case 4: changed->r_offset = size; break;
        case 5: changed->r_info = ELF64_R_INFO(symbol_count, type); break;
        case 6: *symbol_entry = index; break;
        case 7: changed->r_info = ELF64_R_INFO(0, type); break;
        case 8:
            changed->r_info = ELF64_R_INFO(index, R_X86_64_32);
            changed->r_addend += 1ll << 32;
            break;
        case 9: changed->r_offset = j != 0 ? entries[j - 1].r_offset + 2 : changed->r_offset; break;
        case 10: changed->r_offset = j != 0 ? entries[j - 1].r_offset - 4 : changed->r_offset; break;
        case 11: changed->r_addend = -changed->r_addend - 3; break;
        case 12: *symbol_value = index; break;
        // No symbol: R_X86_64_DTPOFF32's value is signed, R_X86_64_32's unsigned.
        case 13:
            changed->r_info = ELF64_R_INFO(0, R_X86_64_DTPOFF32);
            changed->r_addend = -1;
            break;
        case 14:
            changed->r_info = ELF64_R_INFO(0, R_X86_64_DTPOFF32);
            changed->r_addend = INT64_C(0x80000000);
            break;
        case 15:
            changed->r_info = ELF64_R_INFO(0, R_X86_64_DTPOFF32);
            changed->r_addend = INT32_MIN;
            break;
        case 16:
            changed->r_info = ELF64_R_INFO(0, R_X86_64_32);
            changed->r_addend = -1;
            break;
        case 17:
            changed->r_info = ELF64_R_INFO(0, R_X86_64_32);
            changed->r_addend = INT64_C(0xffffffff);
            break;
        // An R_X86_64_NONE without a symbol, as tools write one; and eight of them from here, a batch of no field where
        // the relocation starts one.
        case 18: changed->r_info = ELF64_R_INFO(0, R_X86_64_NONE); break;
        case 19:
            for (uint64_t k = j; k < j + 8 && k < total; k += 1)
            {
                entries[k].r_info = ELF64_R_INFO(0, R_X86_64_NONE);
            }
            break;
        // A place at its symbol's section's end, and one past it: a section of strings' own symbol's is taken at its
        // end and refused past it, each against its own section's size.
        case 20: changed->r_addend = (int64_t)reach; break;
        case 21: changed->r_addend = (int64_t)reach + 1; break;
        // An R_X86_64_NONE whose symbol is past the table, and one whose symbol's section is through SHN_XINDEX
        // without the extended table: refused as any relocation's.
        case 22: changed->r_info = ELF64_R_INFO(symbol_count, R_X86_64_NONE); break;
        case 23:
            changed->r_info = ELF64_R_INFO(index, R_X86_64_NONE);
            *symbol_entry = index;
            break;
        default: break;
    }
}

// The relocations' check, 8 at a time, against one at a time (foreign_debug_check_vector, foreign_debug_check), and the
// writer's batches against one relocation at a time (executable_debug_apply, executable_debug_exact), on each debug
// relocation section of an object `compiler` compiles with -g (a thread-local among its variables), moved to the end of
// a copy of the object that ends at a PROT_NONE page, where a load past its entries faults: as compiled, cut to each
// count short of a batch, and with relocation j of the first 24 changed each way that sends its batch to the check one
// at a time, or that changes what a batch checks or writes: R_X86_64_NONE, a type debug sections don't take
// (R_X86_64_PC32), a thread-local offset (where its symbol is a debug section's, refused), a field past the section, a
// symbol past the table, its symbol's section through SHN_XINDEX without the extended table, no symbol, an ABS32 whose
// value doesn't fit, a field that overlaps the one before or comes before it, a negated addend, its symbol at a place
// in its section (a section's symbol, which compilers use, is at 0), and without a symbol (its value its addend) a
// thread-local offset of -1, of 2^31 (past a signed 32-bit field's reach), of -2^31 (its least), and an ABS32 of -1
// (past an unsigned one's) and of 2^32 - 1 (its most), R_X86_64_NONE without a symbol, eight of those from j (a batch
// of no field where j starts one), an addend at its symbol's section's end and one past it (gcc's first
// .rela.debug_info batch has references into .debug_str and .debug_line_str, each to be taken against its own section's
// size), and R_X86_64_NONE with its symbol past the table or through SHN_XINDEX; and each of these with a second change
// one or three relocations later, so that a batch has two changed relocations, or two batches one each. Each copy's
// runs must agree: the same failure, or the same last field's end (UINT64_MAX for fields out of order) and, where the
// writer takes the section as it is, the same bytes, applied whole and in two halves cut inside, at and between its
// fields (foreign_debug_test_twins).
static void foreign_debug_test_kernels_object(ForeignTestTally* tally, const char* directory, const char* compiler, Arena* arena)
{
    ForeignTestPath source;
    ForeignTestPath object;
    snprintf(source, sizeof(source), "%s/%s", directory, foreign_debug_test_sources[1].name);
    snprintf(object, sizeof(object), "%s/kernels-%s.o", directory, compiler);
    char include[BUSTER_FOREIGN_TEST_PATH_BYTES + 2];
    snprintf(include, sizeof(include), "-I%s", directory);
    char* arguments[] = { (char*)compiler, (char*)"-c", (char*)"-g", (char*)"-O2", (char*)"-gz=none", include, source, (char*)"-o", object, 0 };
    const bool compiled = test_run(arguments, "/dev/null", "/dev/null") == 0;
    foreign_test_expect(tally, compiled, "compile the kernels' fixture", object);
    const String8 bytes = compiled ? foreign_test_read(arena, object) : (String8){ 0 };
    ImportElf elf = { 0 };
    ImportSymbols symbols = { 0 };
    const bool read = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE && import_symbols(&elf, &symbols).error == IMPORT_ERROR_NONE;
    foreign_test_expect(tally, read, "read the kernels' fixture", object);
    ForeignObject input = { .elf = elf, .symbols = symbols };
    uint32_t sections = 0;
    uint64_t runs = 0;
    for (uint32_t relocation = 1; read && relocation < elf.section_count; relocation += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, relocation);
        uint32_t kind = 0;
        const bool debug = header.sh_type == SHT_RELA && header.sh_info < elf.section_count && foreign_debug_section(&input, header.sh_info, &kind);
        const Elf64_Shdr target = debug ? import_section_header(&elf, header.sh_info) : (Elf64_Shdr){ 0 };
        const String8 contents = debug ? import_section_bytes(&elf, &target) : (String8){ 0 };
        const uint64_t total = debug ? header.sh_size / sizeof(Elf64_Rela) : 0;
        // The copy: the object, then the relocations at a multiple of 8, the section's header pointing at them.
        const uint64_t place = (bytes.length + 7) & ~7ull;
        Elf64_Rela* entries = debug ? BUSTER_ARENA_PUSH_ARRAY(arena, Elf64_Rela, total + 1) : 0;
        uint8_t* copy = debug ? arena_push(arena, place + (total + 1) * sizeof(Elf64_Rela), 8) : 0;
        foreign_test_expect(tally, !debug || (entries != 0 && copy != 0), "room for the kernels' copies", object);
        sections += entries != 0 && copy != 0 ? 1 : 0;
        // Each change alone, then (`second`) with one more of those that need no symbol's change, one and three
        // relocations later: two changed relocations of a batch, or of two.
        static const uint8_t seconds[] = { 0, 1, 2, 4, 5, 8, 10 };
        for (uint32_t pair = 0; entries != 0 && copy != 0 && pair < 1 + 2 * (BUSTER_ARRAY_LENGTH(seconds) - 1); pair += 1)
        {
            const uint32_t second = seconds[(pair + 1) / 2];
            const uint64_t distance = pair % 2 != 0 ? 1 : 3;
            for (uint32_t change = second == 0 ? 0 : 1; change < 24; change += 1)
            {
                for (uint64_t j = 0; j < (change == 0 ? 9 : second == 0 ? 24 : 9) && j < total; j += 1)
                {
                    memcpy(entries, bytes.pointer + header.sh_offset, total * sizeof(Elf64_Rela));
                    const uint64_t count = change == 0 ? total - j : total;
                    const uint32_t index = (uint32_t)ELF64_R_SYM(entries[j].r_info);
                    uint64_t symbol_entry = 0;
                    uint64_t symbol_value = 0;
                    if (second != 0 && j + distance < total)
                    {
                        uint64_t unused = 0;
                        foreign_debug_test_change(second, entries, j + distance, total, symbols.count, target.sh_size, 0, &unused, &unused);
                    }
                    Elf64_Sym symbol = index != 0 && index < symbols.count ? import_symbol(&symbols, index) : (Elf64_Sym){ 0 };
                    uint32_t symbol_section = 0;
                    const bool sectioned = index != 0 && index < symbols.count && import_symbol_section(&symbols, index, &symbol, &symbol_section) && symbol_section != 0 &&
                                           symbol_section < elf.section_count;
                    const uint64_t reach = sectioned ? import_section_header(&elf, symbol_section).sh_size : 0;
                    foreign_debug_test_change(change, entries, j, total, symbols.count, target.sh_size, reach, &symbol_entry, &symbol_value);
                    memcpy(copy, bytes.pointer, bytes.length);
                    memset(copy + bytes.length, 0, place - bytes.length);
                    memcpy(copy + place, entries, count * sizeof(Elf64_Rela));
                    Elf64_Shdr moved = header;
                    moved.sh_offset = place;
                    moved.sh_size = count * sizeof(Elf64_Rela);
                    memcpy(copy + elf.section_offset + (uint64_t)relocation * sizeof(Elf64_Shdr), &moved, sizeof(moved));
                    if (symbol_entry != 0)
                    {
                        const uint16_t extended = SHN_XINDEX;
                        memcpy(copy + import_section_header(&elf, symbols.section).sh_offset + index * sizeof(Elf64_Sym) + 6, &extended, sizeof(extended));
                    }
                    if (symbol_value != 0)
                    {
                        // A symbol at a place in its section, as a section's symbols aren't.
                        const uint64_t value = 8 + 4 * j;
                        memcpy(copy + import_section_header(&elf, symbols.section).sh_offset + index * sizeof(Elf64_Sym) + 8, &value, sizeof(value));
                    }
                    const uint64_t length = place + count * sizeof(Elf64_Rela);
                    ForeignTestEdge edge;
                    bool same = foreign_test_edge(&edge, length);
                    if (same)
                    {
                        memcpy(edge.end - length, copy, length);
                        same = foreign_debug_test_twins(edge.end - length, length, relocation, (const uint8_t*)contents.pointer, target.sh_size);
                    }
                    foreign_test_edge_release(&edge);
                    char what[128];
                    snprintf(what, sizeof(what), "the relocation kernels agree: section %u, changes %u and %u, relocation %llu", relocation, change, second, (unsigned long long)j);
                    foreign_test_expect(tally, same, what, object);
                    runs += 1;
                }
            }
        }
    }
    foreign_test_expect(tally, sections != 0, "the kernels' fixture has debug relocation sections", object);
    printf("  relocation kernels (%s): %u sections, %llu copies, each the batches' run against one relocation at a time's\n", compiler, sections, (unsigned long long)runs);
}

// foreign_debug_test_kernels_object's runs on the fixture as clang compiles it and as gcc does: clang's DWARF 5 reaches
// its strings through .debug_str_offsets, gcc's first .rela.debug_info batch has references into both .debug_str and
// .debug_line_str, two sections of merged strings.
static void foreign_debug_test_kernels(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    foreign_test_expect(tally, foreign_debug_test_missing_symbols(), "empty symbol table reports the first relocation in input order", directory);
    foreign_debug_test_kernels_object(tally, directory, BUSTER_TEST_CC, arena);
    foreign_debug_test_kernels_object(tally, directory, "gcc", arena);
}

// The plan's parts (foreign_debug_build): a raw contribution beside a compressed empty stream of the same kind, which
// is checked and is no part; the other kind's two contributions of a byte, the second at its alignment after a gap,
// and an empty one whose alignment gives the section its last bytes. Each part's bytes are the input's own, which the
// build leaves as they are, with a relocation of the first too, which its part then has.
static void foreign_debug_test_storage(ForeignTestTally* tally)
{
    struct StorageFile
    {
        Elf64_Shdr sections[7];
        uint8_t payload[6];
        Elf64_Chdr compressed;
        uint8_t stream[9];
        Elf64_Rela relocation;
    } file = {
        .payload = { 1, 2, 3, 4, 5, 6 },
        .compressed = { .ch_type = ELFCOMPRESS_ZLIB, .ch_addralign = 1 },
        .stream = { 0x78, 1, 3, 0, 0, 0, 0, 1, 0 },
        .relocation = { .r_info = ELF64_R_INFO(0, R_X86_64_32), .r_addend = 7 },
    };
    const uint64_t payload = offsetof(struct StorageFile, payload);
    const uint32_t info = sizeof("\0.debug_str");
    file.sections[1] = (Elf64_Shdr){ .sh_name = 1, .sh_type = SHT_PROGBITS, .sh_offset = payload, .sh_size = 4 };
    file.sections[2] = (Elf64_Shdr){ .sh_name = 1, .sh_type = SHT_PROGBITS, .sh_flags = SHF_COMPRESSED, .sh_offset = offsetof(struct StorageFile, compressed),
                                     .sh_size = sizeof(Elf64_Chdr) + sizeof(file.stream) };
    file.sections[3] = (Elf64_Shdr){ .sh_name = info, .sh_type = SHT_PROGBITS, .sh_offset = payload + 4, .sh_size = 1 };
    file.sections[4] = (Elf64_Shdr){ .sh_name = info, .sh_type = SHT_PROGBITS, .sh_offset = payload + 5, .sh_size = 1, .sh_addralign = 8 };
    file.sections[5] = (Elf64_Shdr){ .sh_name = info, .sh_type = SHT_PROGBITS, .sh_addralign = 16 };
    file.sections[6] = (Elf64_Shdr){ .sh_type = SHT_RELA, .sh_offset = offsetof(struct StorageFile, relocation), .sh_info = 1 };
    uint32_t relocation = 6;
    ForeignObject objects[2] = { 0 };
    objects[1] = (ForeignObject){
        .elf = { .bytes = { .pointer = (char*)&file, .length = sizeof(file) }, .section_count = BUSTER_ARRAY_LENGTH(file.sections),
                 .section_names = BUSTER_S8("\0.debug_str\0.debug_info\0") },
        .symbols = { .count = 1 },
        .relocations = &relocation,
        .relocation_count = 1,
    };
    const Foreign foreign = { .objects = objects, .object_count = 2 };
    const uint32_t order[] = { 0, 1 };
    ImportObject imported[2] = { 0 };
    ForeignLink output = { .objects = imported };
    for (uint32_t variant = 0; variant < 4; variant += 1)
    {
        const bool relocated = variant == 1;
        const bool bad_stream = variant == 2;
        file.sections[6].sh_size = relocated ? sizeof(Elf64_Rela) : 0;
        file.stream[7] = bad_stream ? 0 : 1;
        if (variant == 3)
        {
            // An empty zstd frame in place of the zlib stream: the same empty contribution, decompressed by zstd.
            static const uint8_t empty_frame[] = { 0x28, 0xb5, 0x2f, 0xfd, 0x20, 0x00, 0x01, 0x00, 0x00 };
            memcpy(file.stream, empty_frame, sizeof(empty_frame));
            file.compressed.ch_type = ELFCOMPRESS_ZSTD;
            file.sections[2].sh_size = sizeof(Elf64_Chdr) + sizeof(empty_frame);
        }
        else
        {
            file.compressed.ch_type = ELFCOMPRESS_ZLIB;
            file.sections[2].sh_size = sizeof(Elf64_Chdr) + 8;
        }
        uint8_t storage[4096];
        memset(storage, 0xa5, sizeof(storage));
        Arena arena = { .base = storage, .capacity = sizeof(storage) };
        const ForeignLinkResult result = foreign_debug_build(&output, &foreign, order, true, &arena);
        if (bad_stream)
        {
            foreign_test_expect(tally, result.error == FOREIGN_LINK_ERROR_COMPRESSION && result.object == 1 && result.import.section == 2,
                                "validate an empty compressed stream beside a raw part", 0);
        }
        else
        {
            const uint32_t strings = EXECUTABLE_SECTION_DEBUG_STR - EXECUTABLE_SECTION_DEBUG_INFO;
            const ExecutableDebugSections* debug = &output.debug;
            const uint32_t original = 0x04030201;
            const bool built = result.error == FOREIGN_LINK_ERROR_NONE && debug->part_begin[BUSTER_EXECUTABLE_DEBUG_KINDS] == 3;
            const ExecutableDebugPart* raw = built ? &debug->parts[debug->part_begin[strings]] : 0;
            const ExecutableDebugPart* padded = built ? &debug->parts[debug->part_begin[0]] : 0;
            foreign_test_expect(tally, built && debug->sizes[strings] == 4 && debug->part_begin[strings + 1] - debug->part_begin[strings] == 1 && raw->offset == 0 &&
                                raw->size == 4 && raw->bytes == file.payload && raw->relocation_count == (relocated ? 1 : 0) &&
                                (!relocated || raw->relocations == (const uint8_t*)&file.relocation) && memcmp(file.payload, &original, 4) == 0,
                                "a raw section is a part of the input's own bytes, left as they are, with its relocations", 0);
            foreign_test_expect(tally, built && debug->sizes[0] == 16 && debug->alignments[0] == 16 && debug->part_begin[1] - debug->part_begin[0] == 2 &&
                                padded[0].offset == 0 && padded[0].size == 1 && padded[0].bytes == file.payload + 4 && padded[1].offset == 8 && padded[1].size == 1 &&
                                padded[1].bytes == file.payload + 5,
                                "contributions at their alignments are parts at their places, and an empty one is none", 0);
        }
    }
}

// The strings' merge (foreign_debug_strings_merge) against the rule it implements, taken one string at a time: a pool of
// sections of generated strings (the empty one, one of a byte, ones of 63, 64, 65, 127, 128, 129 and 300 bytes, ones
// that another starts or ends with, and many that differ in a late byte), some sections a multiple of 64 bytes, one a
// lone NUL, one whose strings are all another's. Expected: each distinct string where its first occurrence, by section
// and offset, puts it after the distinct strings before it, and each place of each section mapped to its string's place
// plus its distance from the string's start, the section's end its last string's (executable_debug_string_place). The same block and maps must come out on
// 1, 2, 3 and 8 lanes, from a table sized by the sections' bytes, from one sized by the strings' count and from one of 64
// slots at first, which larger ones replace as the lanes fill it, each moving the slots it has recorded. And again with
// each string at a multiple of 16 after zeros, as literals (linker/literals.c) may be, the last one unpadded. A section that doesn't end with a NUL is
// refused, naming it, and so is a block past its limit. Then 80,000 strings that differ, twice.
typedef struct ForeignDebugTestMerge ForeignDebugTestMerge;
struct ForeignDebugTestMerge
{
    ForeignDebugStringPool* pool;
};

static void foreign_debug_test_merge_lane(void* argument)
{
    ForeignDebugTestMerge* merge = argument;
    foreign_debug_strings_merge(merge->pool);
}

// A generated string's bytes into `out` (no NUL), and their count: `choice` picks its length's class and its contents.
static uint32_t foreign_debug_test_string(uint64_t choice, uint8_t* out)
{
    static const uint32_t lengths[] = { 0, 1, 5, 17, 63, 64, 65, 127, 128, 129, 300, 40, 90, 200 };
    const uint32_t length = lengths[choice % BUSTER_ARRAY_LENGTH(lengths)];
    const uint64_t variety = choice / BUSTER_ARRAY_LENGTH(lengths) % 9;
    for (uint32_t i = 0; i < length; i += 1)
    {
        // The strings of a length share their bytes but the last ones, where `variety` shows.
        out[i] = (uint8_t)('a' + (i * 7 + length) % 26);
    }
    if (length != 0)
    {
        out[length - 1] = (uint8_t)('A' + variety);
        out[length / 2] = (uint8_t)('0' + variety % 3);
    }
    return length;
}

// Where the merged blocks start in their output section: at every alignment that they are merged at.
#define BUSTER_FOREIGN_DEBUG_TEST_BASE 0x1230

// The rule and the merge at one alignment of the strings (see the test's comment). `strings_most` bounds their count.
static void foreign_debug_test_merge_aligned(ForeignTestTally* tally, Arena* arena, ForeignDebugStringSection* sections, uint64_t* costs, uint32_t section_count, uint64_t strings_most, uint32_t alignment)
{
    // The rule, one string at a time: the distinct strings so far, searched by their bytes.
    const uint64_t base = BUSTER_FOREIGN_DEBUG_TEST_BASE;
    const uint64_t align_mask = alignment - 1;
    const uint64_t expected_room = costs[section_count - 1] + strings_most * align_mask;
    uint8_t* expected = arena_push(arena, expected_room, 1);
    uint64_t expected_bytes = 0;
    uint64_t total_strings = 0;
    uint32_t* expected_places = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, costs[section_count - 1]);
    const bool held = expected != 0 && expected_places != 0;
    foreign_test_expect(tally, held, "room for the merge's expected block", 0);
    if (held)
    {
        // The bytes between strings.
        memset(expected, 0, expected_room);
    }
    for (uint32_t s = 0; held && s < section_count; s += 1)
    {
        const ForeignDebugStringSection* section = &sections[s];
        uint32_t* places = expected_places + (s != 0 ? costs[s - 1] : 0);
        for (uint64_t start = 0; start < section->size;)
        {
            const uint64_t length = strlen((const char*)section->bytes + start);
            uint64_t found = UINT64_MAX;
            for (uint64_t at = 0; found == UINT64_MAX && at < expected_bytes; at = (at + strlen((const char*)expected + at) + 1 + align_mask) & ~align_mask)
            {
                found = strcmp((const char*)expected + at, (const char*)section->bytes + start) == 0 ? at : UINT64_MAX;
            }
            if (found == UINT64_MAX)
            {
                found = (expected_bytes + align_mask) & ~align_mask;
                memcpy(expected + found, section->bytes + start, length + 1);
                expected_bytes = found + length + 1;
            }
            for (uint64_t k = 0; k <= length; k += 1)
            {
                places[start + k] = (uint32_t)(base + found + k);
            }
            start += length + 1;
            total_strings += 1;
        }
    }
    static const uint32_t lane_counts[] = { 1, 2, 3, 8 };
    for (uint32_t l = 0; held && l < BUSTER_ARRAY_LENGTH(lane_counts); l += 1)
    {
        for (uint32_t table = 0; table < 3; table += 1)
        {
            const uint64_t before = arena->length;
            for (uint32_t s = 0; s < section_count; s += 1)
            {
                sections[s].found = 0;
                sections[s].strings = 0;
                sections[s].count = 0;
                sections[s].kept_base = 0;
                sections[s].kept_bytes = 0;
            }
            ForeignDebugStringPool pool = {
                .sections = sections,
                .count = section_count,
                .costs = costs,
                .base = base,
                .limit = UINT32_MAX,
                .arena = arena,
                .first_capacity = table == 1 ? 64 : 0,
                .align_mask = align_mask,
                .strings = table == 2 ? total_strings : 0,
            };
            ForeignDebugTestMerge merge = { .pool = &pool };
            const bool ran = lane_run(lane_counts[l], foreign_debug_test_merge_lane, &merge, 0);
            static const char* const tables[] = { "a table by the sections' bytes", "a table of 64 slots at first", "a table by the strings' count" };
            char detail[96];
            snprintf(detail, sizeof(detail), "%u lanes, alignment %u, %s", lane_counts[l], alignment, tables[table]);
            const bool merged = ran && pool.result.error == FOREIGN_LINK_ERROR_NONE && pool.merged_bytes == expected_bytes && pool.merged != 0 &&
                                memcmp(pool.merged, expected, expected_bytes) == 0;
            foreign_test_expect(tally, merged, "the merged strings are the distinct ones, each where its first occurrence puts it", detail);
            bool mapped = merged;
            uint64_t counted = 0;
            for (uint32_t s = 0; mapped && s < section_count; s += 1)
            {
                const ForeignDebugStringSection* section = &sections[s];
                const ExecutableDebugStrings map = { .index = section->index, .strings = section->strings, .size = section->size };
                const uint32_t* places = expected_places + (s != 0 ? costs[s - 1] : 0);
                counted += section->count;
                for (uint64_t at = 0; mapped && at < section->size; at += 1)
                {
                    uint64_t place = 0;
                    mapped = executable_debug_string_place(&map, at, &place) && place == places[at];
                }
                // The section's end is its last string's, a byte past its NUL; no place is past it.
                uint64_t end = 0;
                uint64_t outside = 0;
                mapped = mapped && executable_debug_string_place(&map, section->size, &end) && end == (uint64_t)places[section->size - 1] + 1 &&
                         !executable_debug_string_place(&map, section->size + 1, &outside) && !executable_debug_string_place(&map, UINT64_MAX, &outside);
            }
            foreign_test_expect(tally, mapped && counted == total_strings, "each place of each section maps to its string's place in the block", detail);
            arena_pop_to(arena, before);
        }
    }
    // Refusals: a section whose last byte isn't a NUL, and a block past its limit.
    for (uint32_t refusal = 0; held && refusal < 2; refusal += 1)
    {
        const uint64_t before = arena->length;
        for (uint32_t s = 0; s < section_count; s += 1)
        {
            sections[s].found = 0;
            sections[s].strings = 0;
            sections[s].count = 0;
            sections[s].kept_base = 0;
            sections[s].kept_bytes = 0;
        }
        ForeignDebugStringPool pool = {
            .sections = sections,
            .count = section_count,
            .costs = costs,
            .base = base,
            .limit = refusal == 0 ? UINT32_MAX : expected_bytes - 1,
            .arena = arena,
            .align_mask = align_mask,
        };
        uint8_t* last = (uint8_t*)(uintptr_t)(sections[13].bytes + sections[13].size - 1);
        *last = refusal == 0 ? 'x' : 0;
        ForeignDebugTestMerge merge = { .pool = &pool };
        const bool ran = lane_run(3, foreign_debug_test_merge_lane, &merge, 0);
        *last = 0;
        const bool refused = ran && (refusal == 0 ? pool.result.error == FOREIGN_LINK_ERROR_UNSUPPORTED && pool.result.object == 14 && pool.result.import.section == 7 :
                                                    pool.result.error == FOREIGN_LINK_ERROR_CAPACITY);
        foreign_test_expect(tally, refused, refusal == 0 ? "a section of strings that doesn't end with a NUL is refused, naming it" : "merged strings past their limit are refused", 0);
        arena_pop_to(arena, before);
    }
    printf("  merged strings, alignment %u: %llu strings of %u sections, %llu bytes of %llu kept\n", alignment, (unsigned long long)total_strings, section_count, (unsigned long long)expected_bytes,
           (unsigned long long)costs[section_count - 1]);
}

static void foreign_debug_test_merge(ForeignTestTally* tally, Arena* arena)
{
    const uint64_t mark = arena->length;
    enum
    {
        section_count = 23,
        string_room = 4096,
    };
    static ForeignDebugStringSection sections[section_count];
    static uint64_t costs[section_count];
    // The sections' bytes: each a run of generated strings, the sections' sizes and contents from a counter.
    uint64_t state = 0x9e3779b97f4a7c15ull;
    // At most 702 strings and 63 NULs in a section.
    const uint64_t strings_most = section_count * 1024;
    bool held = true;
    for (uint32_t s = 0; held && s < section_count; s += 1)
    {
        const uint32_t wanted = s == 5 ? 1 : s == 9 ? 0 : 3 + (uint32_t)(state >> 40) % 700;
        uint8_t* bytes = arena_push(arena, (uint64_t)wanted * 301 + 128, 64);
        held = bytes != 0;
        uint64_t size = 0;
        for (uint32_t i = 0; held && i < wanted; i += 1)
        {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            // Section 11's strings are section 2's, and section 5 is a lone NUL.
            const uint64_t choice = s == 5 ? 0 : s == 11 ? (uint64_t)i * 3 : state >> 33;
            size += foreign_debug_test_string(choice, bytes + size);
            bytes[size] = 0;
            size += 1;
        }
        if (s == 9)
        {
            // A lone NUL after an empty string's: two empty strings.
            bytes[0] = 0;
            bytes[1] = 0;
            size = 2;
        }
        // Some sections end on a multiple of 64 bytes: more NULs, each an empty string.
        while (held && s % 4 == 1 && size % 64 != 0)
        {
            bytes[size] = 0;
            size += 1;
        }
        sections[s] = (ForeignDebugStringSection){ .object = s + 1, .section = 7, .bytes = bytes, .size = size };
        sections[s].index = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (size + BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET - 1) / BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET + 1);
        held = held && sections[s].index != 0;
        costs[s] = (s != 0 ? costs[s - 1] : 0) + size;
    }
    foreign_test_expect(tally, held, "room for the merge's sections", 0);
    for (uint32_t alignment = 1; held && alignment <= 16; alignment *= 16)
    {
        foreign_debug_test_merge_aligned(tally, arena, sections, costs, section_count, strings_most, alignment);
    }
    // Many strings that differ: four sections of 20,000 each, none twice, half of them alike for their first 70 bytes,
    // and the four again. Enough of them meet another's slot with its hash's tag that only their bytes, all of them,
    // tell them apart: the block must be the first four sections, and each string of the others where its first is.
    enum
    {
        many_sections = 8,
        many_strings = 20000,
    };
    static ForeignDebugStringSection many[many_sections];
    static uint64_t many_costs[many_sections];
    uint8_t* many_bytes = held ? arena_push(arena, (uint64_t)(many_sections / 2) * many_strings * 84, 64) : 0;
    uint64_t many_size = 0;
    bool many_held = many_bytes != 0;
    for (uint32_t s = 0; many_held && s < many_sections; s += 1)
    {
        const uint64_t begin = many_size;
        for (uint32_t i = 0; s < many_sections / 2 && i < many_strings; i += 1)
        {
            if (i % 2 == 0)
            {
                memset(many_bytes + many_size, 'p', 70);
                many_size += 70;
            }
            many_size += (uint64_t)snprintf((char*)many_bytes + many_size, 13, "n%u", s * 1000000 + i) + 1;
        }
        // The last four are the first four's bytes.
        const ForeignDebugStringSection* first = &many[s % (many_sections / 2)];
        many[s] = s < many_sections / 2 ? (ForeignDebugStringSection){ .object = s + 1, .section = 9, .bytes = many_bytes + begin, .size = many_size - begin } :
                                          (ForeignDebugStringSection){ .object = s + 1, .section = 9, .bytes = first->bytes, .size = first->size };
        many[s].index = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (many[s].size + BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET - 1) / BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET + 1);
        many_held = many[s].index != 0;
        many_costs[s] = (s != 0 ? many_costs[s - 1] : 0) + many[s].size;
    }
    if (many_held)
    {
        ForeignDebugStringPool pool = { .sections = many, .count = many_sections, .costs = many_costs, .base = BUSTER_FOREIGN_DEBUG_TEST_BASE, .limit = UINT32_MAX, .arena = arena };
        ForeignDebugTestMerge merge = { .pool = &pool };
        const bool ran = lane_run(3, foreign_debug_test_merge_lane, &merge, 0);
        bool apart = ran && pool.result.error == FOREIGN_LINK_ERROR_NONE && pool.merged_bytes == many_size && pool.merged != 0 && memcmp(pool.merged, many_bytes, many_size) == 0;
        for (uint32_t s = many_sections / 2; apart && s < many_sections; s += 1)
        {
            const ForeignDebugStringSection* first = &many[s - many_sections / 2];
            apart = many[s].count == many_strings && first->count == many_strings && memcmp(many[s].strings, first->strings, (uint64_t)many_strings * sizeof(uint64_t)) == 0;
        }
        foreign_test_expect(tally, apart, "strings that differ, however alike, are each kept, and each again has its first's place", "80,000 strings twice");
    }
    foreign_test_expect(tally, !held || many_held, "room for the merge's many strings", 0);
    arena_pop_to(arena, mark);
}

// -g3 COMDAT .debug_macro redirection (#6447): references from kept debug sections into a discarded
// COMDAT group's debug member point to the kept group's member when its name and uncompressed size
// match (matching GNU ld, instead of writing 0), and fall back to tombstone 0 when sizes differ.
static void foreign_debug_test_comdat_macros(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath errors;
    snprintf(errors, sizeof(errors), "%s/comdat_macros.err", directory);

    // 1. Hand-assembled COMDAT .debug_macro groups:
    //    obj1: 4-byte non-COMDAT .debug_macro header (offset 0) + 8-byte COMDAT group `g_macro` (offset 4).
    //    obj2: 4-byte non-COMDAT .debug_macro referencing its own 8-byte COMDAT `g_macro` -> must resolve to 4!
    //    obj3: 4-byte non-COMDAT .debug_macro referencing its own 12-byte COMDAT `g_macro` (size mismatch) -> must stay 0!
    static const char s1[] =
        ".text\n.globl _start\n_start:\nmov $60, %eax\nxor %edi, %edi\nsyscall\n"
        ".section .debug_macro,\"\",@progbits\n.long 0x11223344\n"
        ".section .debug_macro,\"G\",@progbits,g_macro,comdat\n.long 0xaaaaaaaa, 0xbbbbbbbb\n";
    static const char s2[] =
        ".section .debug_macro,\"G\",@progbits,g_macro,comdat\n.Lgrp2:\n.long 0xaaaaaaaa, 0xbbbbbbbb\n"
        ".section .debug_macro,\"\",@progbits\n.long .Lgrp2\n";
    static const char s3[] =
        ".section .debug_macro,\"G\",@progbits,g_macro,comdat\n.Lgrp3:\n.long 0x1, 0x2, 0x3\n"
        ".section .debug_macro,\"\",@progbits\n.long .Lgrp3\n";
    ForeignTestPath p_s1;
    ForeignTestPath p_s2;
    ForeignTestPath p_s3;
    ForeignTestPath p_o1;
    ForeignTestPath p_o2;
    ForeignTestPath p_o3;
    ForeignTestPath p_out1;
    ForeignTestPath p_out3;
    snprintf(p_s1, sizeof(p_s1), "%s/cmacro1.s", directory);
    snprintf(p_s2, sizeof(p_s2), "%s/cmacro2.s", directory);
    snprintf(p_s3, sizeof(p_s3), "%s/cmacro3.s", directory);
    snprintf(p_o1, sizeof(p_o1), "%s/cmacro1.o", directory);
    snprintf(p_o2, sizeof(p_o2), "%s/cmacro2.o", directory);
    snprintf(p_o3, sizeof(p_o3), "%s/cmacro3.o", directory);
    snprintf(p_out1, sizeof(p_out1), "%s/cmacro_out_1", directory);
    snprintf(p_out3, sizeof(p_out3), "%s/cmacro_out_3", directory);
    bool asm_ok = foreign_test_write(p_s1, s1, sizeof(s1) - 1) &&
                  foreign_test_write(p_s2, s2, sizeof(s2) - 1) &&
                  foreign_test_write(p_s3, s3, sizeof(s3) - 1);
    if (asm_ok)
    {
        char* a1[] = { (char*)BUSTER_TEST_CC, (char*)"-c", p_s1, (char*)"-o", p_o1, 0 };
        char* a2[] = { (char*)BUSTER_TEST_CC, (char*)"-c", p_s2, (char*)"-o", p_o2, 0 };
        char* a3[] = { (char*)BUSTER_TEST_CC, (char*)"-c", p_s3, (char*)"-o", p_o3, 0 };
        asm_ok = test_run(a1, "/dev/null", errors) == 0 && test_run(a2, "/dev/null", errors) == 0 && test_run(a3, "/dev/null", errors) == 0;
    }
    foreign_test_expect(tally, asm_ok, "write and assemble the COMDAT .debug_macro fixtures for #6447", errors);
    if (asm_ok)
    {
        char* l1[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-static", (char*)"-pie", (char*)"--lanes=1", p_o1, p_o2, p_o3, (char*)"-o", p_out1, 0 };
        char* l3[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-static", (char*)"-pie", (char*)"--lanes=3", p_o1, p_o2, p_o3, (char*)"-o", p_out3, 0 };
        const bool ok1 = test_run(l1, "/dev/null", errors) == 0;
        const bool ok3 = test_run(l3, "/dev/null", errors) == 0;
        const String8 b1 = ok1 ? foreign_test_read(arena, p_out1) : (String8){ 0 };
        const String8 b3 = ok3 ? foreign_test_read(arena, p_out3) : (String8){ 0 };
        const DynamicTestImage img1 = dynamic_test_image(b1);
        const DynamicTestImage img3 = dynamic_test_image(b3);
        const Elf64_Shdr* sh1 = dynamic_test_section(&img1, ".debug_macro");
        const Elf64_Shdr* sh3 = dynamic_test_section(&img3, ".debug_macro");
        const String8 m1 = sh1 != 0 && sh1->sh_offset + sh1->sh_size <= b1.length
                               ? (String8){ .pointer = b1.pointer + sh1->sh_offset, .length = sh1->sh_size }
                               : (String8){ 0 };
        const String8 m3 = sh3 != 0 && sh3->sh_offset + sh3->sh_size <= b3.length
                               ? (String8){ .pointer = b3.pointer + sh3->sh_offset, .length = sh3->sh_size }
                               : (String8){ 0 };
        uint32_t w0 = 0;
        uint32_t w3 = 0;
        uint32_t w4 = 0;
        if (m1.length == 20)
        {
            memcpy(&w0, m1.pointer + 0, 4);
            memcpy(&w3, m1.pointer + 12, 4);
            memcpy(&w4, m1.pointer + 16, 4);
        }
        // Expected layout: [0..3] 0x11223344, [4..11] kept COMDAT (8 bytes), [12..15] obj2 ref -> 4, [16..19] obj3 size-mismatch ref -> 0.
        foreign_test_expect(tally, ok1 && ok3 && m1.length == 20 && m3.length == 20 && memcmp(m1.pointer, m3.pointer, 20) == 0 &&
                                   w0 == 0x11223344u && w3 == 4u && w4 == 0u,
                            "COMDAT .debug_macro redirects same-size member to kept offset and keeps 0 on size mismatch", errors);
    }

    // 2. Real GCC -g3 (and -g3 -gz=zlib) reproducer from #6447: every object's DW_MACRO_import points
    //    to the kept header macro group (non-zero, matching GNU ld and gdb `included at a.c:1`).
    static const char h_src[] = "#define ANSWER 42\n";
    static const char b_src[] = "#include \"h.h\"\nint second(int x) { return x + ANSWER; }\n";
    static const char a_src[] = "#include \"h.h\"\nint second(int);\nint main(void) { return second(1) - ANSWER; }\n";
    ForeignTestPath p_h;
    ForeignTestPath p_b;
    ForeignTestPath p_a;
    snprintf(p_h, sizeof(p_h), "%s/h.h", directory);
    snprintf(p_b, sizeof(p_b), "%s/cmacro_b.c", directory);
    snprintf(p_a, sizeof(p_a), "%s/cmacro_a.c", directory);
    bool g3_ready = foreign_test_write(p_h, h_src, sizeof(h_src) - 1) &&
                    foreign_test_write(p_b, b_src, sizeof(b_src) - 1) &&
                    foreign_test_write(p_a, a_src, sizeof(a_src) - 1);
    foreign_test_expect(tally, g3_ready, "write the gcc -g3 sources for #6447", errors);
    for (uint32_t gz = 0; g3_ready && gz < 2; gz += 1)
    {
        ForeignTestPath o_b;
        ForeignTestPath o_a;
        ForeignTestPath out_ours;
        ForeignTestPath out_ours3;
        snprintf(o_b, sizeof(o_b), "%s/cmacro_b_%u.o", directory, gz);
        snprintf(o_a, sizeof(o_a), "%s/cmacro_a_%u.o", directory, gz);
        snprintf(out_ours, sizeof(out_ours), "%s/cmacro_g3_%u_1", directory, gz);
        snprintf(out_ours3, sizeof(out_ours3), "%s/cmacro_g3_%u_3", directory, gz);
        char* cb[] = { (char*)"gcc", (char*)"-g3", (char*)(gz != 0 ? "-gz=zlib" : "-gz=none"), (char*)"-c", p_b, (char*)"-o", o_b, 0 };
        char* ca[] = { (char*)"gcc", (char*)"-g3", (char*)(gz != 0 ? "-gz=zlib" : "-gz=none"), (char*)"-c", p_a, (char*)"-o", o_a, 0 };
        const bool compiled = test_run(cb, "/dev/null", errors) == 0 && test_run(ca, "/dev/null", errors) == 0;
        foreign_test_expect(tally, compiled, gz != 0 ? "compile gcc -g3 -gz=zlib fixtures for #6447" : "compile gcc -g3 fixtures for #6447", errors);
        if (!compiled)
        {
            continue;
        }
        bool linked1 = false;
        bool linked3 = false;
        for (uint32_t pass = 0; pass < 2; pass += 1)
        {
            ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
            char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
            if (line != 0 && arguments != 0)
            {
                *line = (ForeignTestLine){ 0 };
                foreign_test_pie_begin(line, system);
                foreign_test_add(line, o_b, true, true);
                foreign_test_add(line, o_a, true, true);
                foreign_test_pie_end(line, system);
                uint32_t count = 0;
                arguments[count++] = (char*)"/proc/self/exe";
                arguments[count++] = (char*)"link-foreign";
                arguments[count++] = (char*)"-pie";
                arguments[count++] = (char*)"--dynamic-linker";
                arguments[count++] = (char*)"/lib64/ld-linux-x86-64.so.2";
                arguments[count++] = (char*)(pass == 0 ? "--lanes=1" : "--lanes=3");
                arguments[count++] = (char*)"-o";
                arguments[count++] = pass == 0 ? out_ours : out_ours3;
                for (uint32_t i = 0; i < line->our_count; i += 1)
                {
                    arguments[count++] = line->ours[i];
                }
                arguments[count] = 0;
                const bool ok = test_run(arguments, "/dev/null", errors) == 0;
                if (pass == 0)
                {
                    linked1 = ok;
                }
                else
                {
                    linked3 = ok;
                }
            }
        }
        const String8 bytes1 = linked1 ? foreign_test_read(arena, out_ours) : (String8){ 0 };
        const String8 bytes3 = linked3 ? foreign_test_read(arena, out_ours3) : (String8){ 0 };
        const DynamicTestImage gimg1 = dynamic_test_image(bytes1);
        const DynamicTestImage gimg3 = dynamic_test_image(bytes3);
        const Elf64_Shdr* gsh1 = dynamic_test_section(&gimg1, ".debug_macro");
        const Elf64_Shdr* gsh3 = dynamic_test_section(&gimg3, ".debug_macro");
        const String8 mac1 = gsh1 != 0 && gsh1->sh_offset + gsh1->sh_size <= bytes1.length
                                 ? (String8){ .pointer = bytes1.pointer + gsh1->sh_offset, .length = gsh1->sh_size }
                                 : (String8){ 0 };
        const String8 mac3 = gsh3 != 0 && gsh3->sh_offset + gsh3->sh_size <= bytes3.length
                                 ? (String8){ .pointer = bytes3.pointer + gsh3->sh_offset, .length = gsh3->sh_size }
                                 : (String8){ 0 };
        foreign_test_expect(tally, linked1 && linked3 && mac1.length != 0 && mac1.length == mac3.length &&
                                   memcmp(mac1.pointer, mac3.pointer, mac1.length) == 0,
                            gz != 0 ? "gcc -g3 -gz=zlib .debug_macro matches across 1 and 3 lanes" :
                                      "gcc -g3 .debug_macro matches across 1 and 3 lanes",
                            errors);
        // Check with readelf --debug-dump=macro that no DW_MACRO_import points to offset 0, and
        // (with --cross-check) that gdb reports ANSWER included at cmacro_a.c:1 (not :3).
        ForeignTestPath dump_path;
        snprintf(dump_path, sizeof(dump_path), "%s/cmacro_dump_%u.txt", directory, gz);
        char* readelf_cmd[] = { (char*)"readelf", (char*)"--debug-dump=macro", out_ours, 0 };
        const bool dumped = linked1 && test_run(readelf_cmd, dump_path, errors) == 0;
        const String8 dump = dumped ? foreign_test_read(arena, dump_path) : (String8){ 0 };
        bool imports_ok = dump.pointer != 0 && dump.length != 0;
        uint32_t import_count = 0;
        for (uint64_t at = 0; imports_ok && at < dump.length; )
        {
            uint64_t end = at;
            while (end < dump.length && dump.pointer[end] != '\n')
            {
                end += 1;
            }
            const String8 line = { .pointer = dump.pointer + at, .length = end - at };
            const char* needle = "DW_MACRO_import - offset : ";
            const uint64_t nlen = strlen(needle);
            for (uint64_t p = 0; p + nlen <= line.length; p += 1)
            {
                if (memcmp(line.pointer + p, needle, nlen) == 0)
                {
                    import_count += 1;
                    const uint64_t rest = line.length - (p + nlen);
                    const bool is_zero = rest >= 3 && memcmp(line.pointer + p + nlen, "0x0", 3) == 0 &&
                                         (rest == 3 || line.pointer[p + nlen + 3] == ' ' || line.pointer[p + nlen + 3] == '\r');
                    const bool is_bare_zero = rest >= 1 && line.pointer[p + nlen] == '0' &&
                                              (rest == 1 || line.pointer[p + nlen + 1] == ' ' || line.pointer[p + nlen + 1] == '\r');
                    imports_ok = imports_ok && !is_zero && !is_bare_zero;
                    break;
                }
            }
            at = end + 1;
        }
        foreign_test_expect(tally, imports_ok && import_count >= 4,
                            gz != 0 ? "gcc -g3 -gz=zlib DW_MACRO_import offsets are all non-zero" :
                                      "gcc -g3 DW_MACRO_import offsets are all non-zero",
                            dump_path);
        if (cross_check && linked1 && gz == 0)
        {
            ForeignTestPath gdb_out;
            snprintf(gdb_out, sizeof(gdb_out), "%s/cmacro_gdb.txt", directory);
            char* gdb_cmd[] = {
                (char*)"gdb",
                (char*)"-nx",
                (char*)"-batch",
                (char*)"-ex",
                (char*)"set debuginfod enabled off",
                (char*)"-ex",
                (char*)"list main",
                (char*)"-ex",
                (char*)"info macro ANSWER",
                out_ours,
                0,
            };
            const bool gdb_ok = test_run(gdb_cmd, gdb_out, "/dev/null") == 0;
            const String8 gdb_text = gdb_ok ? foreign_test_read(arena, gdb_out) : (String8){ 0 };
            bool found_inc = false;
            const char* want = "cmacro_a.c:1";
            const uint64_t wlen = strlen(want);
            for (uint64_t p = 0; gdb_text.pointer != 0 && !found_inc && p + wlen <= gdb_text.length; p += 1)
            {
                found_inc = memcmp(gdb_text.pointer + p, want, wlen) == 0;
            }
            foreign_test_expect(tally, gdb_ok && found_inc, "gdb resolves ANSWER macro in second object at cmacro_a.c:1", gdb_out);
        }
    }
    arena_pop_to(arena, mark);
}

static bool foreign_debug_test(const char* directory, Arena* arena, bool cross_check, ForeignTestSystem* system)
{
    ForeignTestTally tally = {
        .check = "foreign DWARF",
    };
    foreign_debug_test_storage(&tally);
    foreign_debug_test_merge(&tally, arena);
    bool written = system->found;
    foreign_test_expect(&tally, written, "find the system's C runtime", 0);
    for (uint32_t s = 0; written && s < BUSTER_ARRAY_LENGTH(foreign_debug_test_sources); s += 1)
    {
        ForeignTestPath path;
        snprintf(path, sizeof(path), "%s/%s", directory, foreign_debug_test_sources[s].name);
        written = foreign_test_write(path, foreign_debug_test_sources[s].text, strlen(foreign_debug_test_sources[s].text));
        foreign_test_expect(&tally, written, "write the fixtures", path);
    }
    for (uint32_t v = 0; written && v < BUSTER_ARRAY_LENGTH(foreign_debug_test_variants); v += 1)
    {
        foreign_debug_test_variant(&tally, directory, &foreign_debug_test_variants[v], system, cross_check, arena);
    }
    if (written)
    {
        foreign_debug_test_refusals(&tally, directory, system, arena);
        foreign_debug_test_emit_relocs(&tally, directory, system, cross_check, arena);
        foreign_debug_test_relink(&tally, directory, system, arena);
        foreign_debug_test_relink_fidelity(&tally, directory, system, arena);
        foreign_debug_test_relink_exclude(&tally, directory, arena);
        foreign_debug_test_relink_addrsig(&tally, directory, system, cross_check, arena);
        foreign_debug_test_sections(&tally, directory, system, cross_check, arena);
        foreign_debug_test_names(&tally, directory, system, cross_check, arena);
        foreign_debug_test_offsets(&tally, directory, system, cross_check, arena);
        foreign_debug_test_fields(&tally, directory, system, cross_check, arena);
        foreign_debug_test_strings(&tally, directory, system, cross_check, arena);
        foreign_debug_test_chunks(&tally, directory, system, arena);
        foreign_debug_test_zero_streams(&tally, directory, system, arena);
        foreign_debug_test_kernels(&tally, directory, arena);
        foreign_debug_test_comdat_macros(&tally, directory, system, cross_check, arena);
    }
    return foreign_test_report(&tally);
}
