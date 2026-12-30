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

#include <tests/linker/debug.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/write.h>
#include <buster/linker/write_internal.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <buster/linker/debug.h>
#include <buster/linker/debug_internal.h>
#include <buster/linker/relink_internal.h>
#include <tests/linker/driver.h>
#include <tests/linker/driver_dedup.h>
#include <tests/linker/dynamic_image.h>
#include <tests/linker/relink_frames.h>
#include <tests/linker/resolve.h>
#include <tests/linker/write.h>
#include <tests/paths.h>
#include <tests/process.h>
#include <elf.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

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

static bool foreign_debug_test_verify_emit_relocs32_bytes(String8 bytes, uint16_t elf_type, bool require_gotoff, bool require_abs32_hi,
                                                          uint64_t* section_symbols_out, uint64_t* reloc_count_out)
{
    Elf32_Ehdr ehdr = { 0 };
    bool ok = bytes.pointer != 0 && bytes.length >= sizeof(ehdr);
    if (ok)
    {
        memcpy(&ehdr, bytes.pointer, sizeof(ehdr));
        ok = memcmp(ehdr.e_ident, ELFMAG, SELFMAG) == 0 && ehdr.e_ident[EI_CLASS] == ELFCLASS32 &&
             ehdr.e_type == elf_type && ehdr.e_machine == EM_386 && ehdr.e_shentsize == sizeof(Elf32_Shdr) &&
             (uint64_t)ehdr.e_shoff + (uint64_t)ehdr.e_shnum * sizeof(Elf32_Shdr) <= bytes.length;
    }
    uint32_t symtab_sec = 0;
    Elf32_Shdr symtab_sh = { 0 };
    for (uint32_t s = 1; ok && s < ehdr.e_shnum; s += 1)
    {
        Elf32_Shdr sh = { 0 };
        memcpy(&sh, bytes.pointer + ehdr.e_shoff + (uint64_t)s * sizeof(Elf32_Shdr), sizeof(sh));
        if (sh.sh_type == SHT_SYMTAB)
        {
            symtab_sec = s;
            symtab_sh = sh;
            break;
        }
    }
    ok = ok && symtab_sec != 0 && symtab_sh.sh_entsize == sizeof(Elf32_Sym) &&
         (uint64_t)symtab_sh.sh_offset + (uint64_t)symtab_sh.sh_size <= bytes.length;
    const uint32_t sym_count = ok ? symtab_sh.sh_size / sizeof(Elf32_Sym) : 0;
    uint64_t sec_syms = 0;
    uint64_t reloc_count = 0;
    bool saw_gotoff = false;
    bool saw_abs32_hi = false;
    for (uint32_t i = 1; ok && i < sym_count; i += 1)
    {
        Elf32_Sym sym = { 0 };
        memcpy(&sym, bytes.pointer + symtab_sh.sh_offset + (uint64_t)i * sizeof(Elf32_Sym), sizeof(sym));
        if (ELF32_ST_TYPE(sym.st_info) == STT_SECTION)
        {
            ok = sym.st_shndx != 0 && sym.st_shndx < ehdr.e_shnum;
            if (ok)
            {
                Elf32_Shdr tsh = { 0 };
                memcpy(&tsh, bytes.pointer + ehdr.e_shoff + (uint64_t)sym.st_shndx * sizeof(Elf32_Shdr), sizeof(tsh));
                const bool alloc = (tsh.sh_flags & SHF_ALLOC) != 0;
                ok = sym.st_value == (alloc ? tsh.sh_addr : 0u);
                sec_syms += 1;
            }
        }
    }
    for (uint32_t s = 1; ok && s < ehdr.e_shnum; s += 1)
    {
        Elf32_Shdr sh = { 0 };
        memcpy(&sh, bytes.pointer + ehdr.e_shoff + (uint64_t)s * sizeof(Elf32_Shdr), sizeof(sh));
        if (sh.sh_type != SHT_REL || (sh.sh_flags & SHF_ALLOC) != 0)
        {
            continue;
        }
        ok = (sh.sh_flags & SHF_INFO_LINK) != 0 && sh.sh_link == symtab_sec && sh.sh_info != 0 && sh.sh_info < ehdr.e_shnum &&
             sh.sh_entsize == sizeof(Elf32_Rel) && (uint64_t)sh.sh_offset + (uint64_t)sh.sh_size <= bytes.length;
        Elf32_Shdr tsh = { 0 };
        if (ok)
        {
            memcpy(&tsh, bytes.pointer + ehdr.e_shoff + (uint64_t)sh.sh_info * sizeof(Elf32_Shdr), sizeof(tsh));
        }
        const uint32_t count = ok ? sh.sh_size / sizeof(Elf32_Rel) : 0;
        uint32_t prev = 0;
        for (uint32_t k = 0; ok && k < count; k += 1)
        {
            Elf32_Rel rel = { 0 };
            memcpy(&rel, bytes.pointer + sh.sh_offset + (uint64_t)k * sizeof(Elf32_Rel), sizeof(rel));
            const uint32_t rsym = ELF32_R_SYM(rel.r_info);
            const uint32_t rtype = ELF32_R_TYPE(rel.r_info);
            ok = (k == 0 || rel.r_offset > prev) && rsym < sym_count && rel.r_offset >= tsh.sh_addr && rel.r_offset - tsh.sh_addr < tsh.sh_size;
            prev = rel.r_offset;
            if (ok)
            {
                Elf32_Sym sym = { 0 };
                memcpy(&sym, bytes.pointer + symtab_sh.sh_offset + (uint64_t)rsym * sizeof(Elf32_Sym), sizeof(sym));
                saw_gotoff = saw_gotoff || rtype == 9u;
                saw_abs32_hi = saw_abs32_hi || (rtype == 1u && sym.st_shndx == SHN_ABS && sym.st_value == 0x80001234u);
                reloc_count += 1;
            }
        }
    }
    ok = ok && sec_syms > 0 && reloc_count > 0 && (!require_gotoff || saw_gotoff) && (!require_abs32_hi || saw_abs32_hi);
    if (section_symbols_out != 0)
    {
        *section_symbols_out = sec_syms;
    }
    if (reloc_count_out != 0)
    {
        *reloc_count_out = reloc_count;
    }
    return ok;
}

// --emit-relocs with a -T linker script (#6922): 64-bit -static (normal and high kernel VMA), -shared -Bsymbolic,
// and 32-bit -m elf_i386 (including relaxed R_386_GOT32X -> R_386_GOTOFF and high 32-bit SHN_ABS), cross-checked
// against GNU ld and ld.lld.
static void foreign_debug_test_emit_relocs_scripted(ForeignTestTally* tally, const char* directory, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath errors;
    snprintf(errors, sizeof(errors), "%s/emit_scripted.err", directory);

    static const char asm64_src[] =
        ".globl abs6922_hi\n"
        ".set abs6922_hi, 0x123456789abc\n"
        ".text\n"
        ".globl _start\n"
        "_start:\n"
        "  call helper6922\n"
        "  leaq .Lmsg6922(%rip), %rax\n"
        "  movq .Ldat6922(%rip), %rcx\n"
        "  leaq .Lempty_bss6922(%rip), %rsi\n"
        "  movl $42, %edi\n"
        "  movl $60, %eax\n"
        "  syscall\n"
        "helper6922:\n"
        "  ret\n"
        ".rodata\n"
        ".Lmsg6922:\n"
        "  .ascii \"hello\\0\"\n"
        ".data\n"
        ".Ldat6922:\n"
        "  .quad helper6922\n"
        "  .quad .Lmsg6922\n"
        "  .quad abs6922_hi\n"
        ".bss\n"
        ".Lempty_bss6922:\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char lds64_exec[] =
        "SECTIONS {\n"
        "  . = 0x401000;\n"
        "  .text : { *(.text) }\n"
        "  . = ALIGN(0x1000);\n"
        "  .rodata : { *(.rodata) }\n"
        "  . = ALIGN(0x1000);\n"
        "  .data : { *(.data) }\n"
        "  .bss : { *(.bss) }\n"
        "}\n";
    static const char lds64_hi[] =
        "SECTIONS {\n"
        "  . = 0xffffffff80000000;\n"
        "  .text : { *(.text) }\n"
        "  .rodata : { *(.rodata) }\n"
        "  .data : { *(.data) }\n"
        "  .bss : { *(.bss) }\n"
        "}\n";
    static const char asm64_sh_src[] =
        ".text\n"
        ".globl fn6922\n"
        "fn6922:\n"
        "  call helper6922\n"
        "  leaq .Lmsg6922(%rip), %rax\n"
        "  leaq .Lempty_bss6922(%rip), %rsi\n"
        "  ret\n"
        "helper6922:\n"
        "  ret\n"
        ".rodata\n"
        ".Lmsg6922:\n"
        "  .ascii \"hello\\0\"\n"
        ".bss\n"
        ".Lempty_bss6922:\n"
        ".section .note.GNU-stack,\"\",@progbits\n";
    static const char lds64_sh[] =
        "SECTIONS {\n"
        "  . = 0x1000;\n"
        "  .text : { *(.text) }\n"
        "  .rodata : { *(.rodata) }\n"
        "  .bss : { *(.bss) }\n"
        "  .dynamic : { *(.dynamic) }\n"
        "  .dynsym : { *(.dynsym) }\n"
        "  .dynstr : { *(.dynstr) }\n"
        "  .gnu.hash : { *(.gnu.hash) }\n"
        "  .hash : { *(.hash) }\n"
        "}\n";
    ForeignTestPath s64;
    ForeignTestPath o64;
    ForeignTestPath s64_sh;
    ForeignTestPath o64_sh;
    ForeignTestPath l64_exec;
    ForeignTestPath l64_hi;
    ForeignTestPath l64_sh;
    snprintf(s64, sizeof(s64), "%s/emit6922_64.s", directory);
    snprintf(o64, sizeof(o64), "%s/emit6922_64.o", directory);
    snprintf(s64_sh, sizeof(s64_sh), "%s/emit6922_64sh.s", directory);
    snprintf(o64_sh, sizeof(o64_sh), "%s/emit6922_64sh.o", directory);
    snprintf(l64_exec, sizeof(l64_exec), "%s/emit6922_exec.lds", directory);
    snprintf(l64_hi, sizeof(l64_hi), "%s/emit6922_hi.lds", directory);
    snprintf(l64_sh, sizeof(l64_sh), "%s/emit6922_sh.lds", directory);
    char* asm64_cmd[] = { (char*)BUSTER_TEST_CC, (char*)"-c", s64, (char*)"-o", o64, 0 };
    char* asm64_sh_cmd[] = { (char*)BUSTER_TEST_CC, (char*)"-fPIC", (char*)"-c", s64_sh, (char*)"-o", o64_sh, 0 };
    const bool ready64 =
        foreign_test_write(s64, asm64_src, sizeof(asm64_src) - 1) &&
        foreign_test_write(s64_sh, asm64_sh_src, sizeof(asm64_sh_src) - 1) &&
        foreign_test_write(l64_exec, lds64_exec, sizeof(lds64_exec) - 1) &&
        foreign_test_write(l64_hi, lds64_hi, sizeof(lds64_hi) - 1) &&
        foreign_test_write(l64_sh, lds64_sh, sizeof(lds64_sh) - 1) &&
        test_run(asm64_cmd, "/dev/null", errors) == 0 && test_run(asm64_sh_cmd, "/dev/null", errors) == 0;
    foreign_test_expect(tally, ready64, "assemble #6922 scripted --emit-relocs 64-bit fixtures", errors);
    if (ready64)
    {
        const uint32_t linkers = cross_check ? 3u : 1u;
        for (uint32_t mode = 0; mode < 3; mode += 1)
        {
            const char* lds = mode == 0 ? l64_exec : mode == 1 ? l64_hi : l64_sh;
            const char* obj = mode == 2 ? o64_sh : o64;
            const uint16_t etype = mode == 2 ? ET_DYN : ET_EXEC;
            const uint64_t min_addr = mode == 0 ? 0x401000ull : mode == 1 ? 0xffffffff80000000ull : 0x1000ull;
            for (uint32_t l = 0; l < linkers; l += 1)
            {
                ForeignTestPath out;
                snprintf(out, sizeof(out), "%s/emit6922_m%u_l%u", directory, mode, l);
                char* args[12];
                uint32_t argc = 0;
                if (l == 0)
                {
                    args[argc++] = (char*)"/proc/self/exe";
                    args[argc++] = (char*)"link-foreign";
                }
                else
                {
                    args[argc++] = (char*)(l == 1 ? "ld" : "ld.lld");
                }
                args[argc++] = (char*)(mode == 2 ? "-shared" : "-static");
                if (mode == 2)
                {
                    args[argc++] = (char*)"-Bsymbolic";
                }
                args[argc++] = (char*)"--emit-relocs";
                args[argc++] = (char*)"-T";
                args[argc++] = (char*)lds;
                args[argc++] = (char*)"-o";
                args[argc++] = out;
                args[argc++] = (char*)obj;
                args[argc] = 0;
                const int st = test_run(args, "/dev/null", errors);
                const String8 bytes = st == 0 ? foreign_test_read(arena, out) : (String8){ 0 };
                uint64_t sec_syms = 0;
                uint64_t sec_relocs = 0;
                const bool verified = st == 0 && foreign_debug_test_verify_emit_relocs_bytes(bytes, etype, min_addr, false, &sec_syms, &sec_relocs);
                char* run_cmd[] = { out, 0 };
                const bool ran = mode != 0 || (verified && test_run(run_cmd, "/dev/null", errors) == 42);
                static const char* const mode_labels[3] = {
                    "-T --emit-relocs (-static 0x401000) section symbols and relocations recompute (#6922)",
                    "-T --emit-relocs (-static high VMA) section symbols and relocations recompute (#6922)",
                    "-T --emit-relocs (-shared -Bsymbolic) section symbols and relocations recompute (#6922)",
                };
                foreign_test_expect(tally, verified && sec_syms >= 3 && sec_relocs >= 2 && ran, mode_labels[mode], errors);
            }
        }
    }

    // 32-bit -m elf_i386 -T --emit-relocs with separate high SHN_ABS (0x80001234) and relaxed GOT32X -> R_386_GOTOFF.
    static const char abs32_src[] =
        ".globl abs32_hi6922\n"
        ".set abs32_hi6922, 0x80001234\n";
    static const char use32_src[] =
        ".text\n"
        ".globl _start\n"
        "_start:\n"
        "  movl gvar6922@GOT(%ebx), %eax\n"
        "  movl $lvar6922, %ecx\n"
        "  movl $abs32_hi6922, %edx\n"
        "  ret\n"
        ".data\n"
        ".globl gvar6922\n"
        "gvar6922: .long 42\n"
        "lvar6922: .long abs32_hi6922\n";
    static const char lds32_text[] =
        "SECTIONS {\n"
        "  . = 0x08048000;\n"
        "  .text : { *(.text) }\n"
        "  .data : { *(.data) }\n"
        "}\n";
    ForeignTestPath a32_s;
    ForeignTestPath a32_o;
    ForeignTestPath u32_s;
    ForeignTestPath u32_o;
    ForeignTestPath l32;
    snprintf(a32_s, sizeof(a32_s), "%s/emit6922_a32.s", directory);
    snprintf(a32_o, sizeof(a32_o), "%s/emit6922_a32.o", directory);
    snprintf(u32_s, sizeof(u32_s), "%s/emit6922_u32.s", directory);
    snprintf(u32_o, sizeof(u32_o), "%s/emit6922_u32.o", directory);
    snprintf(l32, sizeof(l32), "%s/emit6922_32.lds", directory);
    char* asm32_a[] = { (char*)BUSTER_TEST_CC, (char*)"-m32", (char*)"-fPIC", (char*)"-c", a32_s, (char*)"-o", a32_o, 0 };
    char* asm32_u[] = { (char*)BUSTER_TEST_CC, (char*)"-m32", (char*)"-fPIC", (char*)"-c", u32_s, (char*)"-o", u32_o, 0 };
    const bool ready32 =
        foreign_test_write(a32_s, abs32_src, sizeof(abs32_src) - 1) &&
        foreign_test_write(u32_s, use32_src, sizeof(use32_src) - 1) &&
        foreign_test_write(l32, lds32_text, sizeof(lds32_text) - 1) &&
        test_run(asm32_a, "/dev/null", errors) == 0 && test_run(asm32_u, "/dev/null", errors) == 0;
    foreign_test_expect(tally, ready32, "assemble #6922 scripted --emit-relocs 32-bit fixtures", errors);
    if (ready32)
    {
        const uint32_t linkers = cross_check ? 3u : 1u;
        for (uint32_t l = 0; l < linkers; l += 1)
        {
            ForeignTestPath out32;
            snprintf(out32, sizeof(out32), "%s/emit6922_32_l%u", directory, l);
            char* args[14];
            uint32_t argc = 0;
            if (l == 0)
            {
                args[argc++] = (char*)"/proc/self/exe";
                args[argc++] = (char*)"link-foreign";
            }
            else
            {
                args[argc++] = (char*)(l == 1 ? "ld" : "ld.lld");
            }
            args[argc++] = (char*)"-m";
            args[argc++] = (char*)"elf_i386";
            args[argc++] = (char*)"-static";
            args[argc++] = (char*)"--emit-relocs";
            args[argc++] = (char*)"-T";
            args[argc++] = l32;
            args[argc++] = (char*)"-o";
            args[argc++] = out32;
            args[argc++] = a32_o;
            args[argc++] = u32_o;
            args[argc] = 0;
            const int st = test_run(args, "/dev/null", errors);
            const String8 bytes = st == 0 ? foreign_test_read(arena, out32) : (String8){ 0 };
            uint64_t sec_syms = 0;
            uint64_t relocs = 0;
            const bool verified = st == 0 && foreign_debug_test_verify_emit_relocs32_bytes(bytes, ET_EXEC, l == 0, true, &sec_syms, &relocs);
            foreign_test_expect(tally, verified && sec_syms >= 2 && relocs >= 4,
                                "-m elf_i386 -T --emit-relocs emits valid SHT_REL with SHF_INFO_LINK, STT_SECTION values, and R_386_GOTOFF (#6922)", errors);
        }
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
    foreign_debug_test_emit_relocs_scripted(tally, directory, cross_check, arena);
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

// Looks up a symbol by exact name in an ET_REL object's .symtab, returning true if found along with its
// ELF symbol entry and the target section's name (empty for SHN_ABS/SHN_UNDEF).
static bool foreign_debug_test_relink_find_sym(String8 bytes, const char* target_name, Elf64_Sym* sym_out, String8* sec_name_out)
{
    ImportElf elf;
    bool found = bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
    Elf64_Shdr symtab = { 0 };
    Elf64_Shdr strtab = { 0 };
    bool have_tables = false;
    for (uint32_t s = 1; found && s < elf.section_count; s += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, s);
        if (header.sh_type == SHT_SYMTAB && header.sh_link != 0 && header.sh_link < elf.section_count)
        {
            symtab = header;
            strtab = import_section_header(&elf, header.sh_link);
            have_tables = true;
            break;
        }
    }
    found = false;
    if (have_tables)
    {
        const String8 sym_bytes = import_section_bytes(&elf, &symtab);
        const String8 str_bytes = import_section_bytes(&elf, &strtab);
        const uint64_t count = symtab.sh_size / sizeof(Elf64_Sym);
        const uint64_t want_len = strlen(target_name);
        for (uint64_t at = 1; !found && at < count; at += 1)
        {
            Elf64_Sym entry;
            memcpy(&entry, sym_bytes.pointer + at * sizeof(Elf64_Sym), sizeof(entry));
            if (entry.st_name < str_bytes.length)
            {
                const char* text = str_bytes.pointer + entry.st_name;
                if (strlen(text) == want_len && memcmp(text, target_name, want_len) == 0)
                {
                    found = true;
                    if (sym_out != 0)
                    {
                        *sym_out = entry;
                    }
                    if (sec_name_out != 0)
                    {
                        *sec_name_out = (String8){ 0 };
                        if (entry.st_shndx != SHN_UNDEF && entry.st_shndx < SHN_LORESERVE && entry.st_shndx < elf.section_count)
                        {
                            const Elf64_Shdr sec = import_section_header(&elf, entry.st_shndx);
                            if (sec.sh_name < elf.section_names.length)
                            {
                                const char* sname = elf.section_names.pointer + sec.sh_name;
                                *sec_name_out = (String8){
                                    .pointer = (char*)sname,
                                    .length = strlen(sname),
                                };
                            }
                        }
                    }
                }
            }
        }
    }
    return found;
}

static bool foreign_debug_test_relink_sec_size(String8 bytes, const char* sec_name, uint64_t* size_out)
{
    ImportElf elf;
    bool found = false;
    if (bytes.pointer != 0 && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE)
    {
        for (uint32_t s = 1; !found && s < elf.section_count; s += 1)
        {
            const Elf64_Shdr header = import_section_header(&elf, s);
            const char* name = header.sh_name < elf.section_names.length ? elf.section_names.pointer + header.sh_name : "";
            if (strcmp(name, sec_name) == 0)
            {
                found = true;
                *size_out = header.sh_size;
            }
        }
    }
    return found;
}

// -r with a -T script (#6399): evaluates script symbol assignments (constants, arithmetic, forward refs, +=,
// HIDDEN, PROVIDE, PROVIDE_HIDDEN, --defsym precedence, overrides, SIZEOF, ADDR, section-relative dot and
// object symbol offsets) and refuses expressions that cannot be evaluated instead of silently writing 0.
static void foreign_debug_test_relink_script_symbols(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath errors;
    snprintf(errors, sizeof(errors), "%s/relink_script_syms.err", directory);

    static const char obj_source[] =
        "#include <stdint.h>\n"
        "extern char plain[];\n"
        "extern char prov_ref[];\n"
        "extern char prov_hid[];\n"
        "extern char hid_sym[];\n"
        "extern char t_start[];\n"
        "extern char t_end[];\n"
        "extern char alias_foo[];\n"
        "int defined_var = 7;\n"
        "int override_me = 9;\n"
        "__attribute__((noinline, section(\".text.a\"))) int foo(void) { return 42; }\n"
        "__attribute__((noinline, section(\".text.b\"))) int bar(void) { return foo() + 1; }\n"
        "uintptr_t get_plain(void) { return (uintptr_t)plain; }\n"
        "uintptr_t get_prov_ref(void) { return (uintptr_t)prov_ref; }\n"
        "uintptr_t get_prov_hid(void) { return (uintptr_t)prov_hid; }\n"
        "uintptr_t get_hid(void) { return (uintptr_t)hid_sym; }\n"
        "uintptr_t get_text_span(void) { return (uintptr_t)t_end - (uintptr_t)t_start; }\n"
        "uintptr_t get_alias_delta(void) { return (uintptr_t)alias_foo - (uintptr_t)&foo; }\n";
    static const char main_source[] =
        "#include <stdint.h>\n"
        "uintptr_t get_plain(void);\n"
        "uintptr_t get_prov_ref(void);\n"
        "uintptr_t get_prov_hid(void);\n"
        "uintptr_t get_hid(void);\n"
        "uintptr_t get_text_span(void);\n"
        "uintptr_t get_alias_delta(void);\n"
        "extern int defined_var;\n"
        "extern char override_me[];\n"
        "int main(void)\n"
        "{\n"
        "    if (get_plain() != 0x1000) { return 1; }\n"
        "    if (get_prov_ref() != 0x3000) { return 2; }\n"
        "    if (get_prov_hid() != 0x4000) { return 3; }\n"
        "    if (get_hid() != 0x2000) { return 4; }\n"
        "    if (get_text_span() == 0) { return 5; }\n"
        "    if (get_alias_delta() != 4) { return 6; }\n"
        "    if (defined_var != 7) { return 7; }\n"
        "    if ((uintptr_t)override_me != 0x8888) { return 8; }\n"
        "    return 0;\n"
        "}\n";
    ForeignTestPath obj_src;
    ForeignTestPath main_src;
    ForeignTestPath obj_file;
    ForeignTestPath main_file;
    snprintf(obj_src, sizeof(obj_src), "%s/rsym_a.c", directory);
    snprintf(main_src, sizeof(main_src), "%s/rsym_main.c", directory);
    snprintf(obj_file, sizeof(obj_file), "%s/rsym_a.o", directory);
    snprintf(main_file, sizeof(main_file), "%s/rsym_main.o", directory);
    bool ready = foreign_test_write(obj_src, obj_source, sizeof(obj_source) - 1) &&
                 foreign_test_write(main_src, main_source, sizeof(main_source) - 1);
    if (ready)
    {
        char* c1[] = {
            (char*)"clang",
            (char*)"-O1",
            (char*)"-fno-pie",
            (char*)"-c",
            obj_src,
            (char*)"-o",
            obj_file,
            0,
        };
        char* c2[] = {
            (char*)"clang",
            (char*)"-O1",
            (char*)"-fno-pie",
            (char*)"-c",
            main_src,
            (char*)"-o",
            main_file,
            0,
        };
        ready = test_run(c1, "/dev/null", errors) == 0 && test_run(c2, "/dev/null", errors) == 0;
    }
    foreign_test_expect(tally, ready, "compile -r -T script-symbol fixtures", errors);

    if (ready)
    {
        // 1. Rich script covering constants, forward refs, +=/-=, HIDDEN, PROVIDE, PROVIDE_HIDDEN,
        // section-relative dot/ADDR/SIZEOF/symbol-offset, override, and ASSERT.
        static const char full_script[] =
            "top_const = 0x500;\n"
            "SECTIONS {\n"
            "    fwd_sym = later_sym + 0x10;\n"
            "    later_sym = 0x200;\n"
            "    .text 0 : {\n"
            "        t_start = .;\n"
            "        *(.text .text.*)\n"
            "        t_end = .;\n"
            "    }\n"
            "    after_text = .;\n"
            "    .data 0 : { *(.data) }\n"
            "    plain = 0x1000;\n"
            "    chain_sym = (top_const + 0x20) * 2;\n"
            "    acc_sym = 0x10;\n"
            "    acc_sym += 0x20;\n"
            "    acc_sym -= 4;\n"
            "    aligned_sym = ALIGN(0x1003, 16);\n"
            "    minmax_sym = MAX(10, 25) + MIN(7, 3);\n"
            "    cond_sym = DEFINED(foo) ? (DEFINED(no_such_symbol) ? 1 : 0x55) : 2;\n"
            "    page_sym = CONSTANT(COMMONPAGESIZE);\n"
            "    unreferenced = 0x9999;\n"
            "    HIDDEN(hid_sym = 0x2000);\n"
            "    PROVIDE(prov_ref = 0x3000);\n"
            "    PROVIDE(prov_unref = no_such_symbol + 1);\n"
            "    PROVIDE(prov_helper = 0x100);\n"
            "    from_prov = prov_helper + 5;\n"
            "    PROVIDE(defined_var = 0x3002);\n"
            "    PROVIDE_HIDDEN(prov_hid = 0x4000);\n"
            "    override_me = 0x8888;\n"
            "    sz_text = SIZEOF(.text);\n"
            "    addr_text = ADDR(.text) + 4;\n"
            "    diff_text = t_end - t_start;\n"
            "    abs_end = ABSOLUTE(t_end);\n"
            "    alias_foo = foo + 4;\n"
            "    ASSERT(plain == 0x1000 && diff_text == sz_text && sz_text > 0, \"script check\");\n"
            "}\n";
        ForeignTestPath lds_path;
        ForeignTestPath out1;
        ForeignTestPath out3;
        snprintf(lds_path, sizeof(lds_path), "%s/rsym_full.lds", directory);
        snprintf(out1, sizeof(out1), "%s/rsym_full_1.o", directory);
        snprintf(out3, sizeof(out3), "%s/rsym_full_3.o", directory);
        bool wrote = foreign_test_write(lds_path, full_script, sizeof(full_script) - 1);
        char* relink1[] = {
            (char*)"/proc/self/exe",
            (char*)"link-foreign",
            (char*)"-r",
            (char*)"-T",
            lds_path,
            (char*)"--lanes=1",
            (char*)"-o",
            out1,
            obj_file,
            0,
        };
        char* relink3[] = {
            (char*)"/proc/self/exe",
            (char*)"link-foreign",
            (char*)"-r",
            (char*)"-T",
            lds_path,
            (char*)"--lanes=3",
            (char*)"-o",
            out3,
            obj_file,
            0,
        };
        const bool ok1 = wrote && test_run(relink1, "/dev/null", errors) == 0;
        const bool ok3 = wrote && test_run(relink3, "/dev/null", errors) == 0;
        const String8 b1 = ok1 ? foreign_test_read(arena, out1) : (String8){ 0 };
        const String8 b3 = ok3 ? foreign_test_read(arena, out3) : (String8){ 0 };
        foreign_test_expect(tally, ok1 && ok3 && b1.pointer != 0 && b3.pointer != 0 && b1.length == b3.length &&
                                   memcmp(b1.pointer, b3.pointer, b1.length) == 0,
                            "-r -T evaluates full script identically on 1 and 3 lanes", errors);

        if (ok1 && b1.pointer != 0)
        {
            uint64_t text_size = 0;
            const bool have_text = foreign_debug_test_relink_sec_size(b1, ".text", &text_size) && text_size > 0;
            Elf64_Sym sym;
            String8 sec;
            bool syms_ok = have_text;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "plain", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x1000;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "top_const", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x500;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "fwd_sym", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x210;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "chain_sym", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0xa40;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "acc_sym", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x2c;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "aligned_sym", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x1010;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "minmax_sym", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 28;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "cond_sym", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x55;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "page_sym", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x1000;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "unreferenced", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x9999;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "hid_sym", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x2000 &&
                      ELF64_ST_BIND(sym.st_info) == STB_LOCAL;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "prov_ref", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x3000;
            syms_ok = syms_ok && !foreign_debug_test_relink_find_sym(b1, "prov_unref", &sym, &sec);
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "prov_helper", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x100;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "from_prov", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x105;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "defined_var", &sym, &sec) && sym.st_shndx != SHN_ABS &&
                      sec.length == 5 && memcmp(sec.pointer, ".data", 5) == 0;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "prov_hid", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x4000 &&
                      ELF64_ST_BIND(sym.st_info) == STB_LOCAL;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "override_me", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == 0x8888;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "t_start", &sym, &sec) && sym.st_value == 0 &&
                      sec.length == 5 && memcmp(sec.pointer, ".text", 5) == 0;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "t_end", &sym, &sec) && sym.st_value == text_size &&
                      sec.length == 5 && memcmp(sec.pointer, ".text", 5) == 0;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "after_text", &sym, &sec) && sym.st_value == text_size &&
                      sec.length == 5 && memcmp(sec.pointer, ".text", 5) == 0;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "sz_text", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == text_size;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "addr_text", &sym, &sec) && sym.st_value == 4 &&
                      sec.length == 5 && memcmp(sec.pointer, ".text", 5) == 0;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "diff_text", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == text_size;
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "abs_end", &sym, &sec) && sym.st_shndx == SHN_ABS && sym.st_value == text_size;
            Elf64_Sym foo_sym = { 0 };
            syms_ok = syms_ok && foreign_debug_test_relink_find_sym(b1, "foo", &foo_sym, &sec) &&
                      foreign_debug_test_relink_find_sym(b1, "alias_foo", &sym, &sec) &&
                      sym.st_shndx == foo_sym.st_shndx && sym.st_value == foo_sym.st_value + 4;
            foreign_test_expect(tally, syms_ok, "-r -T script symbols have exact ABS and section-relative values", errors);

            // Final-link and execute the -r -T output with link-foreign (and clang/GNU ld when cross_check).
            for (uint32_t way = 0; way < (cross_check ? 2u : 1u); way += 1)
            {
                ForeignTestPath prog;
                snprintf(prog, sizeof(prog), "%s/rsym_prog_%u", directory, way);
                ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
                char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
                uint32_t count = 0;
                if (line != 0 && arguments != 0 && way == 0)
                {
                    *line = (ForeignTestLine){ 0 };
                    foreign_test_pie_begin(line, system);
                    foreign_test_add(line, out1, true, true);
                    foreign_test_add(line, main_file, true, true);
                    foreign_test_pie_end(line, system);
                    arguments[count++] = (char*)"/proc/self/exe";
                    arguments[count++] = (char*)"link-foreign";
                    arguments[count++] = (char*)"-no-pie";
                    arguments[count++] = (char*)"--dynamic-linker";
                    arguments[count++] = (char*)"/lib64/ld-linux-x86-64.so.2";
                    arguments[count++] = (char*)"-o";
                    arguments[count++] = prog;
                    for (uint32_t i = 0; i < line->our_count; i += 1)
                    {
                        arguments[count++] = line->ours[i];
                    }
                    arguments[count] = 0;
                }
                else if (arguments != 0)
                {
                    arguments[count++] = (char*)"clang";
                    arguments[count++] = (char*)"-no-pie";
                    arguments[count++] = out1;
                    arguments[count++] = main_file;
                    arguments[count++] = (char*)"-o";
                    arguments[count++] = prog;
                    arguments[count] = 0;
                }
                const bool linked = arguments != 0 && test_run(arguments, "/dev/null", errors) == 0;
                char* run_cmd[] = {
                    prog,
                    0,
                };
                const bool ran = linked && test_run(run_cmd, "/dev/null", errors) == 0;
                foreign_test_expect(tally, ran,
                                    way == 0 ? "-r -T output final-links with link-foreign and runs with exact script values" :
                                               "-r -T output final-links with clang/GNU ld and runs with exact script values",
                                    errors);
            }
        }

        // 2. --defsym precedence over -T script assignment in -r.
        {
            ForeignTestPath defsym_out;
            snprintf(defsym_out, sizeof(defsym_out), "%s/rsym_defsym.o", directory);
            char* relink_ds[] = {
                (char*)"/proc/self/exe",
                (char*)"link-foreign",
                (char*)"-r",
                (char*)"-T",
                lds_path,
                (char*)"--defsym=plain=0x7777",
                (char*)"-o",
                defsym_out,
                obj_file,
                0,
            };
            const bool ds_ok = test_run(relink_ds, "/dev/null", errors) == 0;
            const String8 ds_bytes = ds_ok ? foreign_test_read(arena, defsym_out) : (String8){ 0 };
            Elf64_Sym sym;
            String8 sec;
            foreign_test_expect(tally, ds_ok && foreign_debug_test_relink_find_sym(ds_bytes, "plain", &sym, &sec) &&
                                       sym.st_shndx == SHN_ABS && sym.st_value == 0x7777,
                                "-r -T keeps --defsym precedence over script assignment", errors);
        }

        // 3. Cross-check plain constant + PROVIDE + section-relative values against GNU ld and ld.lld.
        if (cross_check)
        {
            static const char cmp_script[] =
                "SECTIONS {\n"
                "    .text 0 : { t_start = .; *(.text .text.*) t_end = .; }\n"
                "    .data 0 : { *(.data) }\n"
                "    plain = 0x1000;\n"
                "    PROVIDE(prov_ref = 0x3000);\n"
                "    sz_text = SIZEOF(.text);\n"
                "}\n";
            ForeignTestPath cmp_lds;
            snprintf(cmp_lds, sizeof(cmp_lds), "%s/rsym_cmp.lds", directory);
            const bool cmp_wrote = foreign_test_write(cmp_lds, cmp_script, sizeof(cmp_script) - 1);
            static const char* const ext_linkers[2] = {
                "ld.bfd",
                "ld.lld",
            };
            for (uint32_t e = 0; cmp_wrote && e < 2; e += 1)
            {
                ForeignTestPath ext_out;
                snprintf(ext_out, sizeof(ext_out), "%s/rsym_ext_%u.o", directory, e);
                char* ext_cmd[] = {
                    (char*)ext_linkers[e],
                    (char*)"-r",
                    (char*)"-T",
                    cmp_lds,
                    (char*)"-o",
                    ext_out,
                    obj_file,
                    0,
                };
                const bool ext_ok = test_run(ext_cmd, "/dev/null", errors) == 0;
                const String8 eb = ext_ok ? foreign_test_read(arena, ext_out) : (String8){ 0 };
                uint64_t etext = 0;
                Elf64_Sym esym;
                String8 esec;
                bool match = ext_ok && foreign_debug_test_relink_sec_size(eb, ".text", &etext) && etext > 0;
                match = match && foreign_debug_test_relink_find_sym(eb, "plain", &esym, &esec) && esym.st_shndx == SHN_ABS && esym.st_value == 0x1000;
                match = match && foreign_debug_test_relink_find_sym(eb, "prov_ref", &esym, &esec) && esym.st_shndx == SHN_ABS && esym.st_value == 0x3000;
                match = match && foreign_debug_test_relink_find_sym(eb, "sz_text", &esym, &esec) && esym.st_shndx == SHN_ABS && esym.st_value == etext;
                match = match && foreign_debug_test_relink_find_sym(eb, "t_start", &esym, &esec) && esym.st_value == 0 && esec.length == 5 && memcmp(esec.pointer, ".text", 5) == 0;
                match = match && foreign_debug_test_relink_find_sym(eb, "t_end", &esym, &esec) && esym.st_value == etext && esec.length == 5 && memcmp(esec.pointer, ".text", 5) == 0;
                foreign_test_expect(tally, match, e == 0 ? "GNU ld -r -T matches expected script symbol values" : "ld.lld -r -T matches expected script symbol values", errors);
            }
        }

        // 4. Script-order multi-pass, first-PROVIDE, no-op '.', and section-relative ASSERT cases (PR #6728 review).
        {
            static const char* const order_scripts[5] = {
                "SECTIONS { .text 0 : { *(.text .text.*) } x = later; z = x; x = 3; later = 1; }\n",
                "SECTIONS { .text 0 : { *(.text .text.*) } x = 1; y = later + x; x = 2; later = 5; }\n",
                "SECTIONS { .text 0 : { *(.text .text.*) } PROVIDE(x = 4); PROVIDE(x = 5); y = x; }\n",
                "SECTIONS { .text 0 : { . = ALIGN(8); x = .; *(.text .text.*) y = .; } }\n",
                "SECTIONS { .text 0 : { *(.text .text.*) y = .; } ASSERT(y, \"r\") }\n",
            };
            static const char* const order_labels[5] = {
                "-r -T script-order forward ref preserves later overwrite (x=3, z=1, later=1)",
                "-r -T script-order forward ref reads earlier assignment in pass (x=2, y=6, later=5)",
                "-r -T first PROVIDE wins and emits script-referenced symbol (x=4, y=4)",
                "-r -T accepts no-op '. = ALIGN(8)' at section start (x=0, y=sizeof(.text))",
                "-r -T ASSERT on non-zero section-relative symbol succeeds (y=sizeof(.text))",
            };
            for (uint32_t k = 0; k < 5; k += 1)
            {
                ForeignTestPath o_lds;
                ForeignTestPath o_out;
                snprintf(o_lds, sizeof(o_lds), "%s/rsym_order_%u.lds", directory, k);
                snprintf(o_out, sizeof(o_out), "%s/rsym_order_%u.o", directory, k);
                const bool o_wrote = foreign_test_write(o_lds, order_scripts[k], strlen(order_scripts[k]));
                char* o_cmd[] = {
                    (char*)"/proc/self/exe",
                    (char*)"link-foreign",
                    (char*)"-r",
                    (char*)"-T",
                    o_lds,
                    (char*)"-o",
                    o_out,
                    obj_file,
                    0,
                };
                const bool o_ok = o_wrote && test_run(o_cmd, "/dev/null", errors) == 0;
                const String8 ob = o_ok ? foreign_test_read(arena, o_out) : (String8){ 0 };
                uint64_t otext = 0;
                Elf64_Sym osym;
                String8 osec;
                bool ok = o_ok && ob.pointer != 0 && foreign_debug_test_relink_sec_size(ob, ".text", &otext) && otext > 0;
                if (k == 0)
                {
                    ok = ok && foreign_debug_test_relink_find_sym(ob, "x", &osym, &osec) && osym.st_shndx == SHN_ABS && osym.st_value == 3 &&
                         foreign_debug_test_relink_find_sym(ob, "z", &osym, &osec) && osym.st_shndx == SHN_ABS && osym.st_value == 1 &&
                         foreign_debug_test_relink_find_sym(ob, "later", &osym, &osec) && osym.st_shndx == SHN_ABS && osym.st_value == 1;
                }
                else if (k == 1)
                {
                    ok = ok && foreign_debug_test_relink_find_sym(ob, "x", &osym, &osec) && osym.st_shndx == SHN_ABS && osym.st_value == 2 &&
                         foreign_debug_test_relink_find_sym(ob, "y", &osym, &osec) && osym.st_shndx == SHN_ABS && osym.st_value == 6 &&
                         foreign_debug_test_relink_find_sym(ob, "later", &osym, &osec) && osym.st_shndx == SHN_ABS && osym.st_value == 5;
                }
                else if (k == 2)
                {
                    ok = ok && foreign_debug_test_relink_find_sym(ob, "x", &osym, &osec) && osym.st_shndx == SHN_ABS && osym.st_value == 4 &&
                         foreign_debug_test_relink_find_sym(ob, "y", &osym, &osec) && osym.st_shndx == SHN_ABS && osym.st_value == 4;
                }
                else if (k == 3)
                {
                    ok = ok && foreign_debug_test_relink_find_sym(ob, "x", &osym, &osec) && osym.st_value == 0 &&
                         osec.length == 5 && memcmp(osec.pointer, ".text", 5) == 0 &&
                         foreign_debug_test_relink_find_sym(ob, "y", &osym, &osec) && osym.st_value == otext &&
                         osec.length == 5 && memcmp(osec.pointer, ".text", 5) == 0;
                }
                else
                {
                    ok = ok && foreign_debug_test_relink_find_sym(ob, "y", &osym, &osec) && osym.st_value == otext &&
                         osec.length == 5 && memcmp(osec.pointer, ".text", 5) == 0;
                }
                foreign_test_expect(tally, ok, order_labels[k], errors);
            }
        }

        // 4b. Logical &&, ||, and ! on section-relative values (#6922), cross-checked against GNU ld and ld.lld.
        {
            static const char logic_script[] =
                "SECTIONS {\n"
                "  .text 0 : { t_beg = .; *(.text) t_end = .; }\n"
                "  .data 0 : { d_beg = .; *(.data) d_end = .; }\n"
                "  sz = t_end - t_beg;\n"
                "  not_tbeg = !t_beg;\n"
                "  not_tend = !t_end;\n"
                "  and_sz_tend = (sz > 0) && t_end;\n"
                "  and_sz_tbeg = (sz > 0) && t_beg;\n"
                "  and_two = t_end && d_end;\n"
                "  and_zero = 0 && t_end;\n"
                "  or_both = t_beg || t_end;\n"
                "  or_abs = 0 || t_end;\n"
                "  or_one = 1 || t_beg;\n"
                "  ASSERT(sz > 0 && t_end, \"and nonzero\")\n"
                "  ASSERT(!t_beg && !!t_end, \"not zero and double-not nonzero\")\n"
                "  ASSERT(t_beg || t_end, \"or nonzero\")\n"
                "}\n";
            ForeignTestPath l_lds;
            snprintf(l_lds, sizeof(l_lds), "%s/rsym_logic6922.lds", directory);
            const bool l_wrote = foreign_test_write(l_lds, logic_script, sizeof(logic_script) - 1);
            const uint32_t linkers = cross_check ? 3u : 1u;
            for (uint32_t l = 0; l_wrote && l < linkers; l += 1)
            {
                ForeignTestPath l_out;
                snprintf(l_out, sizeof(l_out), "%s/rsym_logic6922_l%u.o", directory, l);
                char* cmd[10];
                uint32_t argc = 0;
                if (l == 0)
                {
                    cmd[argc++] = (char*)"/proc/self/exe";
                    cmd[argc++] = (char*)"link-foreign";
                }
                else
                {
                    cmd[argc++] = (char*)(l == 1 ? "ld" : "ld.lld");
                }
                cmd[argc++] = (char*)"-r";
                cmd[argc++] = (char*)"-T";
                cmd[argc++] = l_lds;
                cmd[argc++] = (char*)"-o";
                cmd[argc++] = l_out;
                cmd[argc++] = obj_file;
                cmd[argc] = 0;
                const bool ran = test_run(cmd, "/dev/null", errors) == 0;
                const String8 lb = ran ? foreign_test_read(arena, l_out) : (String8){ 0 };
                Elf64_Sym lsym;
                String8 lsec;
                bool ok = ran && lb.pointer != 0;
                ok = ok && foreign_debug_test_relink_find_sym(lb, "not_tbeg", &lsym, &lsec) && lsym.st_value == 1;
                ok = ok && foreign_debug_test_relink_find_sym(lb, "not_tend", &lsym, &lsec) && lsym.st_value == 0;
                ok = ok && foreign_debug_test_relink_find_sym(lb, "and_sz_tend", &lsym, &lsec) && lsym.st_shndx == SHN_ABS && lsym.st_value == 1;
                ok = ok && foreign_debug_test_relink_find_sym(lb, "and_sz_tbeg", &lsym, &lsec) && lsym.st_shndx == SHN_ABS && lsym.st_value == 0;
                ok = ok && foreign_debug_test_relink_find_sym(lb, "and_two", &lsym, &lsec) && lsym.st_shndx == SHN_ABS && lsym.st_value == 1;
                ok = ok && foreign_debug_test_relink_find_sym(lb, "and_zero", &lsym, &lsec) && lsym.st_shndx == SHN_ABS && lsym.st_value == 0;
                ok = ok && foreign_debug_test_relink_find_sym(lb, "or_both", &lsym, &lsec) && lsym.st_shndx == SHN_ABS && lsym.st_value == 1;
                ok = ok && foreign_debug_test_relink_find_sym(lb, "or_abs", &lsym, &lsec) && lsym.st_shndx == SHN_ABS && lsym.st_value == 1;
                ok = ok && foreign_debug_test_relink_find_sym(lb, "or_one", &lsym, &lsec) && lsym.st_shndx == SHN_ABS && lsym.st_value == 1;
                foreign_test_expect(tally, ok, "-r -T evaluates &&, ||, and ! on section-relative values (#6922)", errors);
            }
        }

        // 5. Refusals: un-evaluatable script assignments/ASSERTs must fail instead of silently writing 0.
        static const char* const bad_scripts[] = {
            "SECTIONS { .text 0 : { *(.text) } plain = no_such_sym + 1; }\n",
            "SECTIONS { .text 0 : { *(.text) } PROVIDE(prov_ref = no_such_sym + 1); }\n",
            "SECTIONS { .text 0 : { *(.text) } cyc_a = cyc_b + 1; cyc_b = cyc_a + 1; }\n",
            "SECTIONS { .text 0 : { *(.text) } plain = 1 / 0; }\n",
            "SECTIONS { .text 0 : { *(.text) } ASSERT(0, \"must fail\") }\n",
            "SECTIONS { .text 0 : { x = .; *(.text) } ASSERT(x, \"zero offset fails\") }\n",
            "SECTIONS { .text 0 : { x = .; *(.text) y = .; } ASSERT(y && x, \"and zero fails\") }\n",
            "SECTIONS { .text 0 : { x = .; *(.text) } ASSERT(x || 0, \"or zero fails\") }\n",
            "SECTIONS { .text 0 : { *(.text) y = .; } ASSERT(!y, \"not nonzero fails\") }\n",
            "SECTIONS { .text 0 : { *(.text) y = .; } plain = -y; }\n",
            "SECTIONS { .text 0 : { *(.text) y = .; } plain = ~y; }\n",
            "SECTIONS { plain = .; .text 0 : { *(.text) } }\n",
            "SECTIONS { .text 0 : { *(.text.a) plain = .; *(.text.b) } }\n",
            "SECTIONS { .text 0 : { *(.text) . = . + 16; } plain = 0x1000; }\n",
            "SECTIONS { .text 0 : { *(.text) } plain = SIZEOF_HEADERS; }\n",
            "SECTIONS { .text 0 : { *(.text) } plain = LOADADDR(.text); }\n",
            "SECTIONS { .text 0 : { *(.text) } plain = foo * 2; }\n",
            "SECTIONS { .text 0 : { *(.text) } .data 0 : { *(.data) } plain = ADDR(.text) - ADDR(.data); }\n",
            "SECTIONS { .text 0 : { *(.text) } plain = SIZEOF(.no_such_sec); }\n",
        };
        static const char* const bad_labels[] = {
            "-r -T refuses undefined symbol in plain assignment",
            "-r -T refuses undefined symbol in referenced PROVIDE",
            "-r -T refuses circular script assignments",
            "-r -T refuses division by zero in script assignment",
            "-r -T refuses failed ASSERT in script",
            "-r -T refuses ASSERT on zero section-relative offset",
            "-r -T refuses ASSERT on && with zero section-relative offset (#6922)",
            "-r -T refuses ASSERT on || with zero section-relative offset (#6922)",
            "-r -T refuses ASSERT on ! of nonzero section-relative offset (#6922)",
            "-r -T refuses unary minus on section-relative value (#6922)",
            "-r -T refuses unary bitwise not on section-relative value (#6922)",
            "-r -T refuses '.' before any section",
            "-r -T refuses '.' between multiple input patterns",
            "-r -T refuses moving location-counter assignment '.' = ...",
            "-r -T refuses SIZEOF_HEADERS in script assignment",
            "-r -T refuses LOADADDR in script assignment",
            "-r -T refuses non-linear arithmetic on section-relative symbol",
            "-r -T refuses subtraction across different sections",
            "-r -T refuses SIZEOF of unknown section",
        };
        for (uint32_t b = 0; b < BUSTER_ARRAY_LENGTH(bad_scripts); b += 1)
        {
            ForeignTestPath bad_lds;
            ForeignTestPath bad_out;
            ForeignTestPath bad_err;
            snprintf(bad_lds, sizeof(bad_lds), "%s/rsym_bad_%u.lds", directory, b);
            snprintf(bad_out, sizeof(bad_out), "%s/rsym_bad_%u.o", directory, b);
            snprintf(bad_err, sizeof(bad_err), "%s/rsym_bad_%u.err", directory, b);
            const bool bad_wrote = foreign_test_write(bad_lds, bad_scripts[b], strlen(bad_scripts[b]));
            char* bad_cmd[] = {
                (char*)"/proc/self/exe",
                (char*)"link-foreign",
                (char*)"-r",
                (char*)"-T",
                bad_lds,
                (char*)"-o",
                bad_out,
                obj_file,
                0,
            };
            const int status = bad_wrote ? test_run(bad_cmd, "/dev/null", bad_err) : 0;
            const String8 diag = foreign_test_read(arena, bad_err);
            foreign_test_expect(tally, bad_wrote && status != 0 && diag.length != 0, bad_labels[b], bad_err);
        }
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

// -r scaling and bucket-table growth (#6599): 512 tiny objects merge to the exact bytes of one packed object, and
// 512 function/data sections (>1,024 distinct merged sections across multiple bucket resizes) with a COMDAT group
// and --build-id=sha1 relink identically across lanes, link finally, and execute.
static bool foreign_debug_test_relink_members_hold(String8 file, uint32_t expected_grouped)
{
    static const uint64_t expected_ungrouped[3] = {
        UINT64_C(0x1111111111111111),
        UINT64_C(0x2222222222222222),
        UINT64_C(0x3333333333333333),
    };
    const ExecutableTestImage image = executable_test_image_of(file, ET_REL);
    uint32_t grouped = 0;
    uint32_t ungrouped = 0;
    bool valid = image.valid;
    for (uint32_t s = 1; valid && s < image.header->e_shnum; s += 1)
    {
        const Elf64_Shdr* section = &image.section_headers[s];
        if (strcmp(image.names + section->sh_name, ".relink_member") == 0)
        {
            if ((section->sh_flags & SHF_GROUP) != 0)
            {
                grouped += 1;
                valid = section->sh_size == sizeof(uint64_t);
            }
            else
            {
                ungrouped += 1;
                valid = section->sh_size == sizeof(expected_ungrouped) && section->sh_offset + section->sh_size <= file.length &&
                        memcmp(file.pointer + section->sh_offset, expected_ungrouped, sizeof(expected_ungrouped)) == 0;
            }
        }
    }
    return valid && grouped == expected_grouped && ungrouped == 1;
}

// Direct index invariant and O(live) rebuild check (#6599): retired ended sections and unindexed RELINK_MERGED_ALONE
// sections stay out of merged_live, so repeated distinct-key retirements and rebuilds scan only live entries.
static void foreign_debug_test_relink_index_live_rebuilds(ForeignTestTally* tally, Arena* arena)
{
    const uint64_t mark = arena->length;
    RelinkState state = { .arena = arena, .build_id_merged = UINT32_MAX };
    const String8 alone_name = { .pointer = (char*)".relink_alone", .length = 13 };
    const String8 frames_name = { .pointer = (char*)".eh_frame", .length = 9 };
    const uint32_t alone_count = 4096;
    const uint32_t live_count = 16;
    const uint32_t rounds = 16;
    const uint32_t batch = 48;
    uint32_t live_ids[16] = { 0 };
    uint32_t batch_ids[48] = { 0 };
    uint32_t retired_first = UINT32_MAX;

    bool ok = true;
    for (uint32_t i = 0; ok && i < alone_count; i += 1)
    {
        const uint32_t idx = relink_find_merged(&state, alone_name, SHT_PROGBITS, SHF_ALLOC, 0, RELINK_MERGED_ALONE);
        ok = !state.failed && idx == i;
    }
    ok = ok && state.merged_live_count == 0;

    for (uint32_t i = 0; ok && i < live_count; i += 1)
    {
        const uint32_t idx = relink_find_merged(&state, alone_name, SHT_PROGBITS, SHF_ALLOC, (uint64_t)i + 1, RELINK_MERGED_ANY);
        live_ids[i] = idx;
        ok = !state.failed && idx != UINT32_MAX;
    }
    ok = ok && state.merged_live_count == live_count;

    // Batched distinct-key insert + retire rounds force repeated table rebuilds while live_count stays small (<= 64).
    for (uint32_t r = 0; ok && r < rounds; r += 1)
    {
        for (uint32_t k = 0; ok && k < batch; k += 1)
        {
            const uint64_t key_entsize = (uint64_t)(r * batch + k) + 1;
            const uint32_t idx = relink_find_merged(&state, frames_name, SHT_PROGBITS, SHF_ALLOC, key_entsize, RELINK_MERGED_FRAMES);
            batch_ids[k] = idx;
            if (r == 0 && k == 0)
            {
                retired_first = idx;
            }
            ok = !state.failed && idx != UINT32_MAX;
        }
        for (uint32_t k = 0; ok && k < batch; k += 1)
        {
            relink_retire_merged(&state, batch_ids[k]);
        }
    }
    ok = ok && state.merged_count == alone_count + live_count + rounds * batch && state.merged_live_count == live_count;
    // Without merged_live, even one rebuild scans >= alone_count entries; with merged_live, all rebuilds scan <= 64 each.
    const bool rebuild_bounded = ok && state.merged_rebuild_scans > 0 && state.merged_rebuild_scans < alone_count;
    foreign_test_expect(tally, rebuild_bounded,
                        "relink_index_rebuild scans only live indexed entries across repeated distinct-key retirements and ALONE sections", "");

    bool lookup_ok = ok;
    for (uint32_t i = 0; lookup_ok && i < live_count; i += 1)
    {
        const uint32_t found = relink_find_merged(&state, alone_name, SHT_PROGBITS, SHF_ALLOC, (uint64_t)i + 1, RELINK_MERGED_ANY);
        lookup_ok = found == live_ids[i];
    }
    const uint32_t readded = lookup_ok ? relink_find_merged(&state, frames_name, SHT_PROGBITS, SHF_ALLOC, 1, RELINK_MERGED_FRAMES) : UINT32_MAX;
    lookup_ok = lookup_ok && readded != UINT32_MAX && readded != retired_first && state.merged_live_count == live_count + 1;
    const uint32_t extra_alone = lookup_ok ? relink_find_merged(&state, alone_name, SHT_PROGBITS, SHF_ALLOC, 1, RELINK_MERGED_ALONE) : UINT32_MAX;
    lookup_ok = lookup_ok && extra_alone != UINT32_MAX && extra_alone != live_ids[0] && state.merged_live_count == live_count + 1;
    for (uint32_t i = 0; lookup_ok && i < state.merged_live_count; i += 1)
    {
        const uint32_t idx = state.merged_live[i];
        lookup_ok = idx < state.merged_count && state.merged[idx].live_pos == i && !state.merged[idx].ended &&
                    state.merged[idx].kind != RELINK_MERGED_ALONE && state.merged[idx].group == 0;
    }
    foreign_test_expect(tally, lookup_ok,
                        "merged_live invariants hold after tombstones, rebuilds, re-insertion and ALONE sections", "");

    // Retiring while buckets are invalidated (as after relink_place_build_id) must still remove from merged_live.
    bool invalid_ok = lookup_ok;
    if (invalid_ok)
    {
        state.merged_buckets = 0;
        state.merged_bucket_count = 0;
        state.merged_bucket_used = 0;
        relink_retire_merged(&state, live_ids[0]);
        invalid_ok = state.merged_live_count == live_count && state.merged[live_ids[0]].live_pos == UINT32_MAX;
        const uint32_t kept = relink_find_merged(&state, alone_name, SHT_PROGBITS, SHF_ALLOC, 2, RELINK_MERGED_ANY);
        const uint32_t replaced = relink_find_merged(&state, alone_name, SHT_PROGBITS, SHF_ALLOC, 1, RELINK_MERGED_ANY);
        invalid_ok = invalid_ok && kept == live_ids[1] && replaced != UINT32_MAX && replaced != live_ids[0] &&
                     state.merged_live_count == live_count + 1;
        for (uint32_t i = 0; invalid_ok && i < state.merged_live_count; i += 1)
        {
            const uint32_t idx = state.merged_live[i];
            invalid_ok = idx < state.merged_count && state.merged[idx].live_pos == i && !state.merged[idx].ended;
        }
    }
    foreign_test_expect(tally, invalid_ok,
                        "relink_retire_merged updates merged_live even when buckets are invalidated", "");
    arena_pop_to(arena, mark);
}

static void foreign_debug_test_relink_scaling(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    foreign_debug_test_relink_index_live_rebuilds(tally, arena);
    const uint64_t mark = arena->length;
    ForeignTestPath errors;
    snprintf(errors, sizeof(errors), "%s/relink_scale.err", directory);

    ForeignTestPath nop_src;
    ForeignTestPath packed_src;
    ForeignTestPath nop_obj;
    ForeignTestPath packed_obj;
    ForeignTestPath many1_obj;
    ForeignTestPath many3_obj;
    ForeignTestPath one_obj;
    snprintf(nop_src, sizeof(nop_src), "%s/relink_scale_nop.s", directory);
    snprintf(packed_src, sizeof(packed_src), "%s/relink_scale_packed.s", directory);
    snprintf(nop_obj, sizeof(nop_obj), "%s/relink_scale_nop.o", directory);
    snprintf(packed_obj, sizeof(packed_obj), "%s/relink_scale_packed.o", directory);
    snprintf(many1_obj, sizeof(many1_obj), "%s/relink_scale_many1.o", directory);
    snprintf(many3_obj, sizeof(many3_obj), "%s/relink_scale_many3.o", directory);
    snprintf(one_obj, sizeof(one_obj), "%s/relink_scale_one.o", directory);

    static const char nop_asm[] = ".text\nnop\n.section .note.GNU-stack,\"\",@progbits\n";
    static const char packed_asm[] = ".text\n.rept 511\nnop\n.zero 3\n.endr\nnop\n.section .note.GNU-stack,\"\",@progbits\n";
    bool ready = foreign_test_write(nop_src, nop_asm, sizeof(nop_asm) - 1) &&
                 foreign_test_write(packed_src, packed_asm, sizeof(packed_asm) - 1);
    char* asm_nop[] = { (char*)BUSTER_TEST_CC, "-c", nop_src, "-o", nop_obj, 0 };
    char* asm_packed[] = { (char*)BUSTER_TEST_CC, "-c", packed_src, "-o", packed_obj, 0 };
    ready = ready && test_run(asm_nop, "/dev/null", errors) == 0 && test_run(asm_packed, "/dev/null", errors) == 0;

    static const uint32_t scale_count = 512;
    static const uint32_t half_count = 256;
    char** many_args = BUSTER_ARENA_PUSH_ARRAY(arena, char*, scale_count + 16);
    ready = ready && many_args != 0;
    if (ready)
    {
        uint32_t at = 0;
        many_args[at++] = "/proc/self/exe";
        many_args[at++] = "link-foreign";
        many_args[at++] = "--lanes";
        many_args[at++] = "1";
        many_args[at++] = "-r";
        many_args[at++] = "-o";
        many_args[at++] = many1_obj;
        for (uint32_t i = 0; i < scale_count; i += 1)
        {
            many_args[at++] = nop_obj;
        }
        many_args[at] = 0;
        char* one_args[] = { "/proc/self/exe", "link-foreign", "--lanes", "1", "-r", "-o", one_obj, packed_obj, 0 };
        const bool ok1 = test_run(many_args, "/dev/null", errors) == 0 && test_run(one_args, "/dev/null", errors) == 0;
        many_args[3] = "3";
        many_args[6] = many3_obj;
        const bool ok3 = ok1 && test_run(many_args, "/dev/null", errors) == 0;
        const String8 one_bytes = ok3 ? foreign_test_read(arena, one_obj) : (String8){ 0 };
        const String8 many1_bytes = ok3 ? foreign_test_read(arena, many1_obj) : (String8){ 0 };
        const String8 many3_bytes = ok3 ? foreign_test_read(arena, many3_obj) : (String8){ 0 };
        foreign_test_expect(tally, ok3 && one_bytes.length != 0 && foreign_driver_test_same(one_bytes, many1_bytes) &&
                            foreign_driver_test_same(one_bytes, many3_bytes),
                            "-r of 512 objects writes the exact bytes of one packed object across lanes", errors);
    }

    // Combined #6598 + #6599 scaling fixture: interleave ended .eh_frame sections (both @progbits and @unwind, ended
    // by terminators and by an empty label section) and equal-name COMDAT group members (.relink_member) alongside
    // ungrouped .relink_member sections across two 512-section split objects (1,024+ distinct sections, forcing bucket
    // resizes before, between, and after retirements and in-place tombstone reuse).
    ForeignTestPath split_a_src;
    ForeignTestPath split_b_src;
    ForeignTestPath entry_src;
    ForeignTestPath grp0_src;
    ForeignTestPath grp1_src;
    ForeignTestPath split_a_obj;
    ForeignTestPath split_b_obj;
    ForeignTestPath entry_obj;
    ForeignTestPath grp0_obj;
    ForeignTestPath grp1_obj;
    ForeignTestPath split_r1;
    ForeignTestPath split_r3;
    snprintf(split_a_src, sizeof(split_a_src), "%s/relink_scale_split_a.c", directory);
    snprintf(split_b_src, sizeof(split_b_src), "%s/relink_scale_split_b.c", directory);
    snprintf(entry_src, sizeof(entry_src), "%s/relink_scale_entry.c", directory);
    snprintf(grp0_src, sizeof(grp0_src), "%s/relink_scale_grp0.s", directory);
    snprintf(grp1_src, sizeof(grp1_src), "%s/relink_scale_grp1.s", directory);
    snprintf(split_a_obj, sizeof(split_a_obj), "%s/relink_scale_split_a.o", directory);
    snprintf(split_b_obj, sizeof(split_b_obj), "%s/relink_scale_split_b.o", directory);
    snprintf(entry_obj, sizeof(entry_obj), "%s/relink_scale_entry.o", directory);
    snprintf(grp0_obj, sizeof(grp0_obj), "%s/relink_scale_grp0.o", directory);
    snprintf(grp1_obj, sizeof(grp1_obj), "%s/relink_scale_grp1.o", directory);
    snprintf(split_r1, sizeof(split_r1), "%s/relink_scale_split-r1.o", directory);
    snprintf(split_r3, sizeof(split_r3), "%s/relink_scale_split-r3.o", directory);

    static const char* const eh_sources[5] = {
        "member scale_grp_1\nmember scale_grp_dup\n.section .relink_member,\"\",@progbits\n.quad 0x1111111111111111\n"
        "hop 1, relink_hop_2, 4, 3, @progbits\nterminator @progbits\n",
        "member scale_grp_dup\nmember scale_grp_2\nhop 2, relink_hop_3, 4\n",
        "label 1, 2, @progbits\n",
        ".section .relink_member,\"\",@progbits\n.quad 0x2222222222222222\nhop 3, relink_hop_4, 4\nterminator\n",
        "member scale_grp_3\n.section .relink_member,\"\",@progbits\n.quad 0x3333333333333333\n"
        "hop 4, relink_scale_observe, 4, 3, @progbits\n",
    };
    static const bool eh_progbits[5] = { true, false, true, false, true };
    char* eh_objs[5] = { 0 };
    bool split_built = ready;
    for (uint32_t e = 0; split_built && e < 5; e += 1)
    {
        char eh_name[48];
        snprintf(eh_name, sizeof(eh_name), "relink_scale_eh_%u", e);
        eh_objs[e] = foreign_driver_dedup_compile(tally, directory, eh_name, foreign_relink_frames_macros, eh_sources[e], "s",
                                                  eh_progbits[e] ? "gcc" : BUSTER_TEST_CC, arena);
        split_built = eh_objs[e] != 0;
    }

    const uint64_t split_cap = 65536;
    char* const split_buf = BUSTER_ARENA_PUSH_ARRAY(arena, char, split_cap);
    split_built = split_built && split_buf != 0;
    if (split_built)
    {
        for (uint32_t half = 0; split_built && half < 2; half += 1)
        {
            uint64_t split_len = 0;
            const uint32_t begin = half * half_count;
            const uint32_t end = begin + half_count;
            for (uint32_t i = begin; i < end && split_len + 128 < split_cap; i += 1)
            {
                split_len += (uint64_t)snprintf(split_buf + split_len, split_cap - split_len,
                                                "static int d%03u = %u;\n__attribute__((noinline)) int f%03u(void) { return d%03u; }\n",
                                                i, i, i, i);
            }
            char* const src_path = half == 0 ? split_a_src : split_b_src;
            char* const obj_path = half == 0 ? split_a_obj : split_b_obj;
            char* c_split[] = { (char*)BUSTER_TEST_CC, "-std=c17", "-O0", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
                                "-ffunction-sections", "-fdata-sections", "-c", src_path, "-o", obj_path, 0 };
            split_built = foreign_test_write(src_path, split_buf, split_len) && test_run(c_split, "/dev/null", errors) == 0;
        }
        static const char entry_c[] =
            "#include <stdio.h>\n"
            "#include <unwind.h>\n"
            "int f000(void); int f255(void); int f511(void); int comdat_val(void);\n"
            "int relink_hop_1(void); int relink_hop_2(void); int relink_hop_3(void); int relink_hop_4(void); int main(void);\n"
            "struct Walk { int frames; int found; };\n"
            "static _Unwind_Reason_Code visit(struct _Unwind_Context* context, void* data)\n"
            "{\n"
            "    int (*const chain[])(void) = { relink_hop_4, relink_hop_3, relink_hop_2, relink_hop_1, main };\n"
            "    struct Walk* walk = data;\n"
            "    const int at = walk->frames++ - 1;\n"
            "    if (at >= 0 && at < 5 && walk->found == at && _Unwind_GetRegionStart(context) == (_Unwind_Ptr)chain[at]) walk->found += 1;\n"
            "    return _URC_NO_REASON;\n"
            "}\n"
            "int relink_scale_observe(void) { struct Walk walk = { 0, 0 }; _Unwind_Backtrace(visit, &walk); return walk.found; }\n"
            "int main(void) { int found = relink_hop_1(); __asm__ volatile(\"\"); printf(\"scale %d %d %d %d %d\\n\", f000(), f255(), f511(), comdat_val(), found); return 0; }\n";
        static const char grp_asm[] = ".section .text.comdat_val,\"axG\",@progbits,comdat_val,comdat\n"
                                      ".globl comdat_val\ncomdat_val:\nmovl $77, %eax\nret\n"
                                      ".section .note.GNU-stack,\"\",@progbits\n";
        split_built = split_built && foreign_test_write(entry_src, entry_c, sizeof(entry_c) - 1) &&
                      foreign_test_write(grp0_src, grp_asm, sizeof(grp_asm) - 1) &&
                      foreign_test_write(grp1_src, grp_asm, sizeof(grp_asm) - 1);
        char* c_entry[] = { (char*)BUSTER_TEST_CC, "-std=c17", "-O0", "-c", entry_src, "-o", entry_obj, 0 };
        char* c_grp0[] = { (char*)BUSTER_TEST_CC, "-c", grp0_src, "-o", grp0_obj, 0 };
        char* c_grp1[] = { (char*)BUSTER_TEST_CC, "-c", grp1_src, "-o", grp1_obj, 0 };
        split_built = split_built && test_run(c_entry, "/dev/null", errors) == 0 &&
                      test_run(c_grp0, "/dev/null", errors) == 0 && test_run(c_grp1, "/dev/null", errors) == 0;
    }
    char* r_split1[] = { "/proc/self/exe", "link-foreign", "--lanes", "1", "-r", "--build-id=sha1", "-o", split_r1,
                         eh_objs[0], split_a_obj, eh_objs[1], eh_objs[2], eh_objs[3], split_b_obj, eh_objs[4], grp0_obj, grp1_obj, 0 };
    char* r_split3[] = { "/proc/self/exe", "link-foreign", "--lanes", "3", "-r", "--build-id=sha1", "-o", split_r3,
                         eh_objs[0], split_a_obj, eh_objs[1], eh_objs[2], eh_objs[3], split_b_obj, eh_objs[4], grp0_obj, grp1_obj, 0 };
    const bool split_relinked = split_built && test_run(r_split1, "/dev/null", errors) == 0 && test_run(r_split3, "/dev/null", errors) == 0;
    const String8 r1_bytes = split_relinked ? foreign_test_read(arena, split_r1) : (String8){ 0 };
    const String8 r3_bytes = split_relinked ? foreign_test_read(arena, split_r3) : (String8){ 0 };
    foreign_test_expect(tally, split_relinked && r1_bytes.length != 0 && foreign_driver_test_same(r1_bytes, r3_bytes),
                        "-r of 1,024+ sections with ended .eh_frame sections, equal-name COMDAT groups and --build-id writes identical bytes across lanes", errors);
    if (split_relinked)
    {
        const ForeignRelinkFramesShape shape = foreign_relink_frames_shape(r1_bytes);
        foreign_test_expect(tally, shape.valid && shape.sections == 4 && shape.fdes == 4 && shape.terminators == 2,
                            "ended .eh_frame sections stay retired across bucket resizes and mixed PROGBITS/UNWIND types", errors);
        foreign_test_expect(tally, foreign_relink_frames_labels(r1_bytes, ET_REL) == 1,
                            "empty .eh_frame label after retirement starts a fresh section for the following CIE across rehashes", errors);
        foreign_test_expect(tally, foreign_relink_frames_locals_first(r1_bytes),
                            "combined scaling -r object keeps local symbols first", errors);
        foreign_test_expect(tally, foreign_debug_test_relink_members_hold(r1_bytes, 4),
                            "equal-name COMDAT group members stay separate while ungrouped sections of the same name merge across rehashes", errors);
    }

    ForeignTestPath linker;
    const ssize_t self = readlink("/proc/self/exe", linker, sizeof(linker) - 1);
    linker[self > 0 ? self : 0] = 0;
    char* const slash = strrchr(linker, '/');
    const uint64_t prefix = slash != 0 ? (uint64_t)(slash + 1 - linker) : 0;
    if (split_relinked && prefix != 0 && prefix + sizeof("buster-ld") <= sizeof(linker))
    {
        memcpy(linker + prefix, "buster-ld", sizeof("buster-ld"));
        if (access(linker, X_OK) == 0)
        {
            ForeignTestPath split_ld;
            snprintf(split_ld, sizeof(split_ld), "%s/relink_scale_split-ld.o", directory);
            char* r_ld[] = { linker, "--lanes", "1", "-r", "--build-id=sha1", "-o", split_ld,
                             eh_objs[0], split_a_obj, eh_objs[1], eh_objs[2], eh_objs[3], split_b_obj, eh_objs[4], grp0_obj, grp1_obj, 0 };
            const bool ld_ok = test_run(r_ld, "/dev/null", errors) == 0;
            foreign_test_expect(tally, ld_ok && foreign_driver_test_same(r1_bytes, foreign_test_read(arena, split_ld)),
                                "buster-ld -r matches link-foreign -r bytes on combined 1,024+ section fixture", errors);
        }
    }

    static const char* const ways[] = {
        "combined split-section and frames -r output links (link-foreign) and runs",
        "combined split-section and frames -r output links (GNU ld) and runs",
        "combined split-section and frames -r output links (lld) and runs",
    };
    for (uint32_t way = 0; split_relinked && way < (cross_check ? 3 : 2); way += 1)
    {
        ForeignTestPath program;
        ForeignTestPath printed_path;
        snprintf(program, sizeof(program), "%s/relink_scale_prog-%u", directory, way);
        snprintf(printed_path, sizeof(printed_path), "%s.run", program);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        const bool held = arguments != 0 && line != 0;
        uint32_t count = 0;
        if (held)
        {
            *line = (ForeignTestLine){ 0 };
            foreign_test_pie_begin(line, system);
            foreign_test_add(line, (char*)"--eh-frame-hdr", false, true);
            foreign_test_add(line, split_r1, true, true);
            foreign_test_add(line, entry_obj, true, true);
            foreign_test_pie_end(line, system);
            static const char* const ours[] = { "/proc/self/exe", "link-foreign", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2" };
            const uint32_t head = way == 0 ? BUSTER_ARRAY_LENGTH(ours) : 1;
            for (uint32_t i = 0; i < head; i += 1)
            {
                arguments[count++] = (char*)(way == 0 ? ours[i] : way == 1 ? "gcc" : "ld.lld");
            }
            arguments[count++] = "-o";
            arguments[count++] = program;
            char** const inputs = way == 0 ? line->ours : line->theirs;
            const uint32_t input_count = way == 0 ? line->our_count : line->their_count;
            for (uint32_t i = 0; way != 1 && i < input_count; i += 1)
            {
                arguments[count++] = inputs[i];
            }
            if (way == 1)
            {
                arguments[count++] = split_r1;
                arguments[count++] = entry_obj;
            }
            arguments[count] = 0;
        }
        const bool linked = held && test_run(arguments, "/dev/null", errors) == 0;
        char* run[] = { program, 0 };
        const bool ran = linked && test_run(run, printed_path, "/dev/null") == 0;
        const String8 printed = ran ? foreign_test_read(arena, printed_path) : (String8){ 0 };
        foreign_test_expect(tally, printed.pointer != 0 && strcmp(printed.pointer, "scale 0 255 511 77 5\n") == 0, ways[way], errors);
    }
    arena_pop_to(arena, mark);
}

// -r with 65,280 or more sections (#6674): extended section numbering (e_shnum=0 with shdr[0].sh_size,
// e_shstrndx=SHN_XINDEX with shdr[0].sh_link, and .symtab_shndx with SHN_XINDEX for symbols in sections
// >= SHN_LORESERVE, keeping SHN_ABS distinct from section 65521). Also covers SHF_GROUP on COMDAT .rela
// members, chained -r, objcopy/readelf cleanliness, and final linking + execution with buster-ld, GNU ld and lld.
static void foreign_debug_test_relink_extended_sections(ForeignTestTally* tally, const char* directory, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    static const char many_asm[] =
        ".file \"relink_ext.c\"\n"
        ".altmacro\n"
        ".macro f n\n"
        ".section .text.f\\n,\"axG\",@progbits,f\\n,comdat\n"
        ".weak f\\n\n"
        "f\\n:\n"
        "movl $\\n, %eax\n"
        "ret\n"
        ".endm\n"
        ".set i,0\n"
        ".rept 32800\n"
        "f %i\n"
        ".set i,i+1\n"
        ".endr\n"
        ".section .text.ext_grp,\"axG\",@progbits,ext_grp_sig,comdat\n"
        ".globl ext_grp_fn\n"
        "ext_grp_fn:\n"
        "call f0\n"
        "addl $7, %eax\n"
        "ret\n"
        ".section .text.ext_local,\"ax\",@progbits\n"
        "ext_local_helper:\n"
        "movl $11, %eax\n"
        "ret\n"
        ".section .data.ext_local,\"aw\",@progbits\n"
        "ext_local_val:\n"
        ".long 19\n"
        ".section .text.ext_high_caller,\"ax\",@progbits\n"
        ".globl ext_high_caller\n"
        "ext_high_caller:\n"
        "pushq %rbx\n"
        "xorl %ebx, %ebx\n"
        "call f32640\n"
        "addl %eax, %ebx\n"
        "call f32760\n"
        "addl %eax, %ebx\n"
        "call f32799\n"
        "addl %eax, %ebx\n"
        "call ext_grp_fn\n"
        "addl %eax, %ebx\n"
        "call ext_local_helper\n"
        "addl %eax, %ebx\n"
        "addl ext_local_val(%rip), %ebx\n"
        "movl %ebx, %eax\n"
        "popq %rbx\n"
        "ret\n"
        ".section .data.ext_ptrs,\"aw\",@progbits\n"
        ".globl ext_ptrs\n"
        "ext_ptrs:\n"
        ".quad f0\n"
        ".quad f32760\n"
        ".quad ext_grp_fn\n";
    static const char main_c[] =
        "#include <stdint.h>\n"
        "extern int ext_high_caller(void);\n"
        "extern int (*ext_ptrs[3])(void);\n"
        "extern char ext_abs[];\n"
        "void _start(void)\n"
        "{\n"
        "    int expected = 32640 + 32760 + 32799 + 7 + 11 + 19;\n"
        "    int ok = ext_high_caller() == expected && ext_ptrs[0]() == 0 && ext_ptrs[1]() == 32760 && ext_ptrs[2]() == 7 && (uintptr_t)ext_abs == 42;\n"
        "    int status = ok ? 42 : 1;\n"
        "    __asm__ volatile(\"syscall\" : : \"a\"(231), \"D\"(status) : \"rcx\", \"r11\", \"memory\");\n"
        "}\n";
    ForeignTestPath asm_path;
    ForeignTestPath main_path;
    ForeignTestPath obj_path;
    ForeignTestPath main_obj;
    ForeignTestPath merged;
    ForeignTestPath chained;
    ForeignTestPath copied;
    ForeignTestPath errors;
    snprintf(asm_path, sizeof(asm_path), "%s/relink_ext.s", directory);
    snprintf(main_path, sizeof(main_path), "%s/relink_ext_main.c", directory);
    snprintf(obj_path, sizeof(obj_path), "%s/relink_ext.o", directory);
    snprintf(main_obj, sizeof(main_obj), "%s/relink_ext_main.o", directory);
    snprintf(merged, sizeof(merged), "%s/relink_ext_merged.o", directory);
    snprintf(chained, sizeof(chained), "%s/relink_ext_chained.o", directory);
    snprintf(copied, sizeof(copied), "%s/relink_ext_copied.o", directory);
    snprintf(errors, sizeof(errors), "%s/relink_ext.err", directory);
    char* compile_asm[] = { (char*)"clang", (char*)"-c", asm_path, (char*)"-o", obj_path, 0 };
    char* compile_main[] = { (char*)"clang", (char*)"-c", (char*)"-O2", (char*)"-fno-PIC", (char*)"-fno-stack-protector", main_path, (char*)"-o", main_obj, 0 };
    const bool prepared = foreign_test_write(asm_path, many_asm, strlen(many_asm)) &&
                          foreign_test_write(main_path, main_c, strlen(main_c)) &&
                          test_run(compile_asm, "/dev/null", errors) == 0 &&
                          test_run(compile_main, "/dev/null", errors) == 0;
    foreign_test_expect(tally, prepared, "compile extended-section relink fixtures", errors);
    char* relink_first[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-r", (char*)"--defsym", (char*)"ext_abs=42", (char*)"-o", merged, obj_path, 0 };
    const bool linked_first = prepared && test_run(relink_first, "/dev/null", errors) == 0;
    foreign_test_expect(tally, linked_first, "-r writes an object with 65,280+ sections", errors);
    const String8 bytes = linked_first ? foreign_test_read(arena, merged) : (String8){ 0 };
    ImportElf elf = { 0 };
    ImportSymbols symbols = { 0 };
    bool header_ok = bytes.length >= sizeof(Elf64_Ehdr) && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE &&
                     import_symbols(&elf, &symbols).error == IMPORT_ERROR_NONE && elf.section_count >= 65600;
    if (header_ok)
    {
        Elf64_Ehdr ehdr = { 0 };
        memcpy(&ehdr, bytes.pointer, sizeof(ehdr));
        const Elf64_Shdr sh0 = import_section_header(&elf, 0);
        header_ok = ehdr.e_shnum == 0 && sh0.sh_size == elf.section_count && ehdr.e_shstrndx == SHN_XINDEX &&
                    sh0.sh_link == elf.section_count - 1 && symbols.extended.length == (uint64_t)symbols.count * sizeof(uint32_t);
    }
    foreign_test_expect(tally, header_ok, "-r emits extended section header count, shstrndx and .symtab_shndx", merged);
    uint32_t high_sym_index = 0;
    uint32_t abs_sym_index = 0;
    if (header_ok)
    {
        high_sym_index = foreign_debug_test_symbol_named(&symbols, "ext_high_caller");
        abs_sym_index = foreign_debug_test_symbol_named(&symbols, "ext_abs");
    }
    bool sym_ok = high_sym_index != 0 && abs_sym_index != 0;
    if (sym_ok)
    {
        const Elf64_Sym high_sym = import_symbol(&symbols, high_sym_index);
        const Elf64_Sym abs_sym = import_symbol(&symbols, abs_sym_index);
        uint32_t high_sec = 0;
        uint32_t abs_sec = 0;
        const bool high_resolved = import_symbol_section(&symbols, high_sym_index, &high_sym, &high_sec);
        const bool abs_resolved = import_symbol_section(&symbols, abs_sym_index, &abs_sym, &abs_sec);
        sym_ok = high_resolved && high_sym.st_shndx == SHN_XINDEX && high_sec >= SHN_LORESERVE && high_sec < elf.section_count &&
                 abs_resolved && abs_sym.st_shndx == SHN_ABS && abs_sec == SHN_ABS && abs_sym.st_value == 42;
    }
    foreign_test_expect(tally, sym_ok, "extended symbols use SHN_XINDEX while SHN_ABS stays distinct from section 65521", merged);
    // Chained -r reads our own extended-section output without duplicating .symtab_shndx.
    char* relink_chain[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-r", (char*)"-o", chained, merged, 0 };
    const bool linked_chain = header_ok && test_run(relink_chain, "/dev/null", errors) == 0;
    ImportElf chain_elf = { 0 };
    const String8 chain_bytes = linked_chain ? foreign_test_read(arena, chained) : (String8){ 0 };
    const bool chain_ok = chain_bytes.pointer != 0 && import_elf(&chain_elf, chain_bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE &&
                          chain_elf.section_count == elf.section_count;
    foreign_test_expect(tally, chain_ok, "chained -r preserves section count on 65,280+ section input", errors);
    // objcopy and readelf accept the output cleanly with empty stderr.
    char* copy_cmd[] = { (char*)"objcopy", merged, copied, 0 };
    const bool copy_ok = header_ok && test_run(copy_cmd, "/dev/null", errors) == 0 && foreign_test_read(arena, errors).length == 0;
    foreign_test_expect(tally, copy_ok, "objcopy accepts -r output with 65,280+ sections cleanly", errors);
    char* readelf_cmd[] = { (char*)"readelf", (char*)"-hSgW", merged, 0 };
    const bool readelf_ok = header_ok && test_run(readelf_cmd, "/dev/null", errors) == 0 && foreign_test_read(arena, errors).length == 0;
    foreign_test_expect(tally, readelf_ok, "readelf validates -r output with 65,280+ sections without warnings", errors);
    // Final link and execute with buster-ld (both first and chained -r), plus GNU ld and lld under --cross-check.
    const uint32_t ways = cross_check ? 4 : 2;
    for (uint32_t way = 0; chain_ok && way < ways; way += 1)
    {
        ForeignTestPath program;
        snprintf(program, sizeof(program), "%s/relink_ext_prog_%u", directory, way);
        const char* const input_obj = way == 1 ? chained : merged;
        char* link_ours[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-static", (char*)"-o", program, main_obj, (char*)input_obj, 0 };
        char* link_bfd[] = { (char*)"ld.bfd", (char*)"-static", (char*)"-o", program, main_obj, (char*)input_obj, 0 };
        char* link_lld[] = { (char*)"ld.lld", (char*)"-static", (char*)"-o", program, main_obj, (char*)input_obj, 0 };
        char** const cmd = way < 2 ? link_ours : way == 2 ? link_bfd : link_lld;
        const bool linked = test_run(cmd, "/dev/null", errors) == 0;
        char* run[] = { program, 0 };
        const int exit_code = linked ? test_run(run, "/dev/null", "/dev/null") : -1;
        foreign_test_expect(tally, exit_code == 42,
                            way == 0   ? "link-foreign links and runs 65,280+ section -r output"
                            : way == 1 ? "link-foreign links and runs chained 65,280+ section -r output"
                            : way == 2 ? "GNU ld links and runs 65,280+ section -r output"
                                       : "lld links and runs 65,280+ section -r output",
                            errors);
    }
    arena_pop_to(arena, mark);
}

// One expected versioned dynamic export in a shared library's .dynsym/.gnu.version/.gnu.version_d.
typedef struct ForeignDebugVersionExpect ForeignDebugVersionExpect;
struct ForeignDebugVersionExpect
{
    const char* name;
    const char* version;
    bool hidden;
    bool absolute;
    uint64_t value;
};

// Whether `bytes` (an ET_DYN shared library) exports `expect->name` at `expect->version` (with hidden bit
// `expect->hidden`) as SHN_ABS == `expect->value` (when `expect->absolute`) or in a real section (when not), and
// whether the total count of .dynsym entries matching `expect->name` equals `expected_matches`.
static bool foreign_debug_test_dynsym_check(String8 bytes, const ForeignDebugVersionExpect* expect, uint32_t expected_matches, Arena* arena)
{
    const uint64_t mark = arena->length;
    ImportLibrary library = { 0 };
    const ExecutableTestImage image = executable_test_image_of(bytes, ET_DYN);
    const Elf64_Shdr* dynsym = image.valid ? executable_test_section(&image, ".dynsym") : 0;
    const Elf64_Shdr* dynstr = image.valid ? executable_test_section(&image, ".dynstr") : 0;
    const Elf64_Shdr* versym = image.valid ? executable_test_section(&image, ".gnu.version") : 0;
    const bool ready = dynsym != 0 && dynstr != 0 && versym != 0 && dynsym->sh_entsize == sizeof(Elf64_Sym) &&
                       import_library(&library, bytes, arena).error == IMPORT_ERROR_NONE;
    const uint64_t count = ready ? dynsym->sh_size / sizeof(Elf64_Sym) : 0;
    uint32_t matches = 0;
    bool found = false;
    const size_t name_len = strlen(expect->name);
    const size_t ver_len = strlen(expect->version);
    for (uint64_t i = 1; ready && i < count && i * sizeof(uint16_t) + sizeof(uint16_t) <= versym->sh_size; i += 1)
    {
        Elf64_Sym sym;
        uint16_t ver_raw = 0;
        memcpy(&sym, bytes.pointer + dynsym->sh_offset + i * sizeof(sym), sizeof(sym));
        memcpy(&ver_raw, bytes.pointer + versym->sh_offset + i * sizeof(ver_raw), sizeof(ver_raw));
        if (sym.st_name >= dynstr->sh_size || sym.st_shndx == SHN_UNDEF)
        {
            continue;
        }
        const char* sym_name = bytes.pointer + dynstr->sh_offset + sym.st_name;
        if (strlen(sym_name) != name_len || memcmp(sym_name, expect->name, name_len) != 0)
        {
            continue;
        }
        matches += 1;
        const bool is_hidden = (ver_raw & 0x8000u) != 0;
        const uint16_t ver_index = (uint16_t)(ver_raw & 0x7fffu);
        String8 ver_name = { 0 };
        for (uint32_t v = 0; v < library.version_count; v += 1)
        {
            if (library.versions[v].index == ver_index)
            {
                ver_name = library.versions[v].name;
            }
        }
        const bool ver_ok = ver_name.length == ver_len && memcmp(ver_name.pointer, expect->version, ver_len) == 0 && is_hidden == expect->hidden;
        const bool place_ok = expect->absolute ? (sym.st_shndx == SHN_ABS && sym.st_value == expect->value)
                                               : (sym.st_shndx != SHN_UNDEF && sym.st_shndx != SHN_ABS && sym.st_value != 0);
        if (ver_ok && place_ok)
        {
            found = true;
        }
    }
    arena_pop_to(arena, mark);
    return ready && found && matches == expected_matches;
}

// Regression test for #6674 / #6813: when a plain symbol sits in real section 65521 (0xfff1, via SHN_XINDEX) and a
// .symver definition of the same base name is SHN_ABS (0xfff1) at the same value (or vice versa, or across default
// and hidden versions), foreign_link_version_twin and foreign_link_version_alias must keep special and section-backed
// symbols apart, matching GNU ld and lld across lane counts.
static void foreign_debug_test_extended_version_twin(ForeignTestTally* tally, const char* directory, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    static const char coll_asm[] =
        ".altmacro\n"
        ".macro mkp n\n"
        ".section .text.pad\\n,\"ax\",@progbits\n"
        "pad_\\n: ret\n"
        ".endm\n"
        ".set i, 0\n"
        ".rept 65518\n"
        "mkp %i\n"
        ".set i, i+1\n"
        ".endr\n"
        ".section .text.hit0,\"ax\",@progbits\n"
        ".globl hit0\n"
        ".type hit0, @function\n"
        "hit0: movl $10, %eax; ret\n"
        // Reported #6813 case: plain twin_b in real section 65521 (0xfff1) val 0, hidden twin_b@V1 is SHN_ABS val 0.
        ".globl twin_b\n"
        ".type twin_b, @function\n"
        ".set twin_b, hit0\n"
        ".globl abs_b\n"
        ".set abs_b, 0\n"
        ".symver abs_b, twin_b@V1\n"
        // Reverse: plain twin_a is SHN_ABS val 0, hidden twin_a@V1 in real section 65521 val 0.
        ".globl twin_a\n"
        ".set twin_a, 0\n"
        ".symver hit0, twin_a@V1\n"
        // Default twin_c@@V2 in real section 65521 val 0, hidden twin_c@V1 is SHN_ABS val 0.
        ".globl twin_c_fn\n"
        ".type twin_c_fn, @function\n"
        ".set twin_c_fn, hit0\n"
        ".symver twin_c_fn, twin_c@@V2\n"
        ".globl abs_c\n"
        ".set abs_c, 0\n"
        ".symver abs_c, twin_c@V1\n"
        // Plain + hidden twin_d@V1 in real section 65521 val 0, default twin_d@@V2 is SHN_ABS val 0.
        ".globl twin_d\n"
        ".type twin_d, @function\n"
        ".set twin_d, hit0\n"
        ".symver twin_d, twin_d@V1\n"
        ".globl abs_d\n"
        ".set abs_d, 0\n"
        ".symver abs_d, twin_d@@V2\n"
        // Mirror: plain + hidden twin_e@V1 both SHN_ABS val 0, default twin_e@@V2 in real section 65521 val 0.
        ".globl twin_e\n"
        ".set twin_e, 0\n"
        ".symver twin_e, twin_e@V1\n"
        ".globl twin_e_fn\n"
        ".type twin_e_fn, @function\n"
        ".set twin_e_fn, hit0\n"
        ".symver twin_e_fn, twin_e@@V2\n"
        // Genuine SHN_ABS twin: plain abs_same and hidden abs_same@V1 both SHN_ABS val 0x1234.
        ".globl abs_same\n"
        ".set abs_same, 0x1234\n"
        ".symver abs_same, abs_same@V1\n";
    static const char vmap[] =
        "V1 { global: twin_a; twin_b; twin_c; twin_d; twin_e; abs_same; hit0; };\n"
        "V2 { global: twin_c; twin_d; twin_e; };\n";
    static const ForeignDebugVersionExpect expects[] = {
        { .name = "hit0", .version = "V1", .hidden = false, .absolute = false, .value = 0 },
        { .name = "twin_b", .version = "V1", .hidden = true, .absolute = true, .value = 0 },
        { .name = "twin_a", .version = "V1", .hidden = true, .absolute = false, .value = 0 },
        { .name = "twin_c", .version = "V1", .hidden = true, .absolute = true, .value = 0 },
        { .name = "twin_c", .version = "V2", .hidden = false, .absolute = false, .value = 0 },
        { .name = "twin_d", .version = "V1", .hidden = true, .absolute = false, .value = 0 },
        { .name = "twin_d", .version = "V2", .hidden = false, .absolute = true, .value = 0 },
        { .name = "twin_e", .version = "V1", .hidden = true, .absolute = true, .value = 0 },
        { .name = "twin_e", .version = "V2", .hidden = false, .absolute = false, .value = 0 },
        { .name = "abs_same", .version = "V1", .hidden = true, .absolute = true, .value = 0x1234 },
    };
    static const uint32_t expected_counts[] = { 1, 1, 1, 2, 2, 2, 2, 2, 2, 1 };
    ForeignTestPath asm_path;
    ForeignTestPath map_path;
    ForeignTestPath obj_path;
    ForeignTestPath relink_obj;
    ForeignTestPath so_l1;
    ForeignTestPath so_l3;
    ForeignTestPath so_relink;
    ForeignTestPath errors;
    snprintf(asm_path, sizeof(asm_path), "%s/relink_twin.s", directory);
    snprintf(map_path, sizeof(map_path), "%s/relink_twin.map", directory);
    snprintf(obj_path, sizeof(obj_path), "%s/relink_twin.o", directory);
    snprintf(relink_obj, sizeof(relink_obj), "%s/relink_twin_r.o", directory);
    snprintf(so_l1, sizeof(so_l1), "%s/relink_twin_l1.so", directory);
    snprintf(so_l3, sizeof(so_l3), "%s/relink_twin_l3.so", directory);
    snprintf(so_relink, sizeof(so_relink), "%s/relink_twin_r.so", directory);
    snprintf(errors, sizeof(errors), "%s/relink_twin.err", directory);
    char* compile_asm[] = { (char*)"clang", (char*)"-c", asm_path, (char*)"-o", obj_path, 0 };
    const bool prepared = foreign_test_write(asm_path, coll_asm, strlen(coll_asm)) &&
                          foreign_test_write(map_path, vmap, strlen(vmap)) &&
                          test_run(compile_asm, "/dev/null", errors) == 0;
    foreign_test_expect(tally, prepared, "assemble extended section 65521 / SHN_ABS version-twin fixture", errors);
    char* link_l1[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"--lanes", (char*)"1", (char*)"-shared", (char*)"-soname", (char*)"librelink_twin.so", (char*)"--version-script", map_path, (char*)"-o", so_l1, obj_path, 0 };
    char* link_l3[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"--lanes", (char*)"3", (char*)"-shared", (char*)"-soname", (char*)"librelink_twin.so", (char*)"--version-script", map_path, (char*)"-o", so_l3, obj_path, 0 };
    char* relink_cmd[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-r", (char*)"-o", relink_obj, obj_path, 0 };
    char* link_r[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-shared", (char*)"--version-script", map_path, (char*)"-o", so_relink, relink_obj, 0 };
    const bool ok_l1 = prepared && test_run(link_l1, "/dev/null", errors) == 0;
    const bool ok_l3 = prepared && test_run(link_l3, "/dev/null", errors) == 0;
    const bool ok_r = prepared && test_run(relink_cmd, "/dev/null", errors) == 0 && test_run(link_r, "/dev/null", errors) == 0;
    const String8 bytes_l1 = ok_l1 ? foreign_test_read(arena, so_l1) : (String8){ 0 };
    const String8 bytes_l3 = ok_l3 ? foreign_test_read(arena, so_l3) : (String8){ 0 };
    const String8 bytes_r = ok_r ? foreign_test_read(arena, so_relink) : (String8){ 0 };
    foreign_test_expect(tally, ok_l1 && ok_l3 && bytes_l1.length == bytes_l3.length && memcmp(bytes_l1.pointer, bytes_l3.pointer, bytes_l1.length) == 0,
                        "shared link with section 65521 vs SHN_ABS symvers is identical across lanes 1 and 3", errors);
    bool all_ours = ok_l1 && ok_r;
    for (uint32_t e = 0; all_ours && e < BUSTER_ARRAY_LENGTH(expects); e += 1)
    {
        all_ours = foreign_debug_test_dynsym_check(bytes_l1, &expects[e], expected_counts[e], arena) &&
                   foreign_debug_test_dynsym_check(bytes_r, &expects[e], expected_counts[e], arena);
    }
    foreign_test_expect(tally, all_ours, "section 65521 and SHN_ABS versioned symbols stay distinct (direct and via -r)", errors);
    if (cross_check && prepared)
    {
        for (uint32_t ref = 0; ref < 2; ref += 1)
        {
            ForeignTestPath ref_so;
            snprintf(ref_so, sizeof(ref_so), "%s/relink_twin_%s.so", directory, ref == 0 ? "bfd" : "lld");
            char* ref_cmd[] = { (char*)(ref == 0 ? "ld.bfd" : "ld.lld"), (char*)"-shared", (char*)"--version-script", map_path, (char*)"-o", ref_so, obj_path, 0 };
            const bool ref_linked = test_run(ref_cmd, "/dev/null", errors) == 0;
            const String8 ref_bytes = ref_linked ? foreign_test_read(arena, ref_so) : (String8){ 0 };
            bool ref_ok = ref_linked;
            for (uint32_t e = 0; ref_ok && e < BUSTER_ARRAY_LENGTH(expects); e += 1)
            {
                ref_ok = foreign_debug_test_dynsym_check(ref_bytes, &expects[e], expected_counts[e], arena);
            }
            foreign_test_expect(tally, ref_ok, ref == 0 ? "GNU ld matches section 65521 vs SHN_ABS versioned exports" : "lld matches section 65521 vs SHN_ABS versioned exports", errors);
        }
    }
    arena_pop_to(arena, mark);
}

// Verifies one extended-section -r object produced by foreign_debug_test_relink_together: extended ELF headers,
// locals-first .symtab, section-relative and SHN_ABS script symbols (both regular and script_extra hidden/global)
// with proper SHN_XINDEX/.symtab_shndx encoding above section 65521, 7 merged/retired .eh_frame sections (6 above
// 65521) with 8 FDEs, 5 terminators and 2 empty CIE labels, and equal-name COMDAT + ungrouped .relink_member.
static bool foreign_debug_test_relink_together_verify(String8 bytes, uint32_t expected_eh_count, uint32_t expected_eh_high, uint32_t* out_section_count)
{
    static const uint64_t expected_ungrouped[3] = {
        UINT64_C(0x1111111111111111),
        UINT64_C(0x2222222222222222),
        UINT64_C(0x3333333333333333),
    };
    ImportElf elf = { 0 };
    ImportSymbols symbols = { 0 };
    bool ok = bytes.length >= sizeof(Elf64_Ehdr) && import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE &&
              import_symbols(&elf, &symbols).error == IMPORT_ERROR_NONE && elf.section_count >= 65600;
    if (out_section_count != 0)
    {
        *out_section_count = ok ? elf.section_count : 0;
    }
    if (ok)
    {
        Elf64_Ehdr ehdr = { 0 };
        memcpy(&ehdr, bytes.pointer, sizeof(ehdr));
        const Elf64_Shdr sh0 = import_section_header(&elf, 0);
        ok = ehdr.e_shnum == 0 && sh0.sh_size == elf.section_count && ehdr.e_shstrndx == SHN_XINDEX &&
             sh0.sh_link == elf.section_count - 1 && symbols.extended.length == (uint64_t)symbols.count * sizeof(uint32_t);
    }
    uint32_t eh_secs[16] = { 0 };
    uint32_t eh_relas[16] = { 0 };
    uint32_t eh_count = 0;
    uint32_t eh_high = 0;
    uint32_t member_grouped = 0;
    uint32_t member_grouped_high = 0;
    uint32_t member_ungrouped = 0;
    uint32_t late_data_sec = 0;
    uint32_t late_code_sec = 0;
    for (uint32_t s = 1; ok && s < elf.section_count; s += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, s);
        String8 name = { 0 };
        if (!import_section_name(&elf, &header, &name))
        {
            continue;
        }
        if (name.length == 9 && memcmp(name.pointer, ".eh_frame", 9) == 0)
        {
            if (eh_count < BUSTER_ARRAY_LENGTH(eh_secs))
            {
                eh_secs[eh_count] = s;
            }
            eh_count += 1;
            eh_high += s > 65521 ? 1 : 0;
        }
        else if (name.length == 14 && memcmp(name.pointer, ".relink_member", 14) == 0)
        {
            if ((header.sh_flags & SHF_GROUP) != 0)
            {
                member_grouped += 1;
                member_grouped_high += s > 65521 ? 1 : 0;
                ok = header.sh_size == sizeof(uint64_t);
            }
            else
            {
                const String8 sec_bytes = import_section_bytes(&elf, &header);
                member_ungrouped += 1;
                ok = sec_bytes.length == sizeof(expected_ungrouped) && memcmp(sec_bytes.pointer, expected_ungrouped, sizeof(expected_ungrouped)) == 0;
            }
        }
        else if (name.length == 10 && memcmp(name.pointer, ".late_data", 10) == 0)
        {
            late_data_sec = s;
        }
        else if (name.length == 10 && memcmp(name.pointer, ".late_code", 10) == 0)
        {
            late_code_sec = s;
        }
    }
    ok = ok && eh_count == expected_eh_count && eh_high == expected_eh_high && member_grouped == 4 && member_grouped_high == 2 &&
         member_ungrouped == 1 && late_data_sec > 65521 && late_code_sec > 65521;
    for (uint32_t s = 1; ok && s < elf.section_count; s += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, s);
        if (header.sh_type == SHT_RELA)
        {
            for (uint32_t k = 0; k < eh_count; k += 1)
            {
                eh_relas[k] = header.sh_info == eh_secs[k] ? s : eh_relas[k];
            }
        }
    }
    uint32_t fdes = 0;
    uint32_t terminators = 0;
    for (uint32_t k = 0; ok && k < eh_count; k += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, eh_secs[k]);
        const String8 sec_bytes = import_section_bytes(&elf, &header);
        const Elf64_Shdr rela_hdr = eh_relas[k] != 0 ? import_section_header(&elf, eh_relas[k]) : (Elf64_Shdr){ 0 };
        const String8 rela_bytes = eh_relas[k] != 0 ? import_section_bytes(&elf, &rela_hdr) : (String8){ 0 };
        const uint64_t rela_count = rela_bytes.length / sizeof(Elf64_Rela);
        uint64_t at = 0;
        bool ended = false;
        while (ok && !ended && at < sec_bytes.length)
        {
            const uint64_t left = sec_bytes.length - at;
            const uint32_t length = left >= 4 ? executable_load32((const uint8_t*)sec_bytes.pointer + at) : UINT32_MAX;
            ended = length == 0;
            terminators += ended ? 1 : 0;
            ok = ended || (length >= 4 && length <= left - 4);
            if (ok && !ended)
            {
                const uint32_t pointer = executable_load32((const uint8_t*)sec_bytes.pointer + at + 4);
                if (pointer != 0)
                {
                    bool placed = false;
                    for (uint64_t r = 0; r < rela_count; r += 1)
                    {
                        Elf64_Rela rel;
                        memcpy(&rel, rela_bytes.pointer + r * sizeof(rel), sizeof(rel));
                        placed = placed || (rel.r_offset == at + 8 && ELF64_R_TYPE(rel.r_info) == R_X86_64_PC32);
                    }
                    fdes += 1;
                    ok = placed && pointer <= at + 4 &&
                         executable_load32((const uint8_t*)sec_bytes.pointer + at + 4 - pointer) == 20 &&
                         executable_load32((const uint8_t*)sec_bytes.pointer + at + 8 - pointer) == 0;
                }
                at += 4 + (uint64_t)length;
            }
        }
    }
    ok = ok && fdes == 8 && terminators == 5;
    // Locals-first .symtab invariant and extended .eh_frame empty-label checks.
    const Elf64_Shdr symtab_hdr = ok ? import_section_header(&elf, symbols.section) : (Elf64_Shdr){ 0 };
    uint32_t labels_ok = 0;
    for (uint32_t i = 0; ok && i < symbols.count; i += 1)
    {
        const Elf64_Sym sym = import_symbol(&symbols, i);
        ok = (i < symtab_hdr.sh_info) == (ELF64_ST_BIND(sym.st_info) == STB_LOCAL);
        if (ok && sym.st_name < symbols.names.length && strncmp(symbols.names.pointer + sym.st_name, "relink_label_", 13) == 0)
        {
            uint32_t sec = 0;
            const bool resolved = import_symbol_section(&symbols, i, &sym, &sec) && sym.st_shndx == SHN_XINDEX && sec > 65521 && sec < elf.section_count;
            const Elf64_Shdr sec_hdr = resolved ? import_section_header(&elf, sec) : (Elf64_Shdr){ 0 };
            const String8 sec_bytes = resolved ? import_section_bytes(&elf, &sec_hdr) : (String8){ 0 };
            String8 sec_name = { 0 };
            const bool at_cie = resolved && import_section_name(&elf, &sec_hdr, &sec_name) && sec_name.length == 9 &&
                                memcmp(sec_name.pointer, ".eh_frame", 9) == 0 && sym.st_value + 24 <= sec_bytes.length &&
                                executable_load32((const uint8_t*)sec_bytes.pointer + sym.st_value) == 20 &&
                                executable_load32((const uint8_t*)sec_bytes.pointer + sym.st_value + 4) == 0;
            ok = at_cie;
            labels_ok += at_cie ? 1 : 0;
        }
    }
    ok = ok && labels_ok == 2;
    // Verify script symbols in extended sections (regular + PROVIDE + script_extra global + script_extra hidden local)
    // and SHN_ABS script symbols, plus absence of unreferenced PROVIDE.
    static const char* const expected_names[] = {
        "tog_data_start",
        "tog_prov_mid",
        "tog_prov_helper",
        "tog_from_prov",
        "tog_data_end",
        "tog_from_addr",
        "tog_hidden_extra",
        "tog_from_sym",
        "tog_data_size",
        "tog_abs",
    };
    const uint32_t expected_secs[] = {
        late_data_sec,
        late_data_sec,
        late_data_sec,
        late_data_sec,
        late_data_sec,
        late_data_sec,
        late_data_sec,
        late_code_sec,
        SHN_ABS,
        SHN_ABS,
    };
    const uint64_t expected_vals[] = { 0, 8, 4, 8, 16, 0, 16, 0, 16, 0x4242 };
    const bool expected_xindex[] = { true, true, true, true, true, true, true, true, false, false };
    const bool expected_hidden_local[] = { false, false, false, false, false, false, true, false, false, false };
    for (uint32_t i = 0; ok && i < BUSTER_ARRAY_LENGTH(expected_names); i += 1)
    {
        const uint32_t sym_idx = foreign_debug_test_symbol_named(&symbols, expected_names[i]);
        ok = sym_idx != 0;
        if (ok)
        {
            const Elf64_Sym sym = import_symbol(&symbols, sym_idx);
            uint32_t sec = 0;
            uint32_t raw_shndx = 0;
            memcpy(&raw_shndx, symbols.extended.pointer + (uint64_t)sym_idx * sizeof(uint32_t), sizeof(raw_shndx));
            const bool resolved = import_symbol_section(&symbols, sym_idx, &sym, &sec);
            const bool shndx_ok = expected_xindex[i] ? (sym.st_shndx == SHN_XINDEX && raw_shndx == expected_secs[i])
                                                     : (sym.st_shndx == SHN_ABS && raw_shndx == 0);
            const bool bind_ok = expected_hidden_local[i] ? (ELF64_ST_BIND(sym.st_info) == STB_LOCAL && ELF64_ST_VISIBILITY(sym.st_other) == STV_HIDDEN)
                                                          : (ELF64_ST_BIND(sym.st_info) == STB_GLOBAL);
            ok = resolved && sec == expected_secs[i] && sym.st_value == expected_vals[i] && shndx_ok && bind_ok;
        }
    }
    ok = ok && foreign_debug_test_symbol_named(&symbols, "tog_prov_unused") == 0;
    return ok;
}

// Cross-PR integration test (#6685 + #6686 + #6813 + #6728): -r with >65,280 sections, --build-id=sha1,
// -T script symbols (section-relative above 65,521, PROVIDE, HIDDEN script_extra, SHN_ABS, ASSERT, and ambiguous
// split .eh_frame refusal), and 7 interleaved merged/retired .eh_frame sections + equal-name COMDAT groups.
static void foreign_debug_test_relink_together(ForeignTestTally* tally, const char* directory, ForeignTestSystem* system, bool cross_check, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignTestPath errors;
    snprintf(errors, sizeof(errors), "%s/relink_together.err", directory);

    static const char many_asm[] =
        ".altmacro\n"
        ".macro tog_fn n\n"
        ".section .text.tog_f\\n,\"axG\",@progbits,tog_f\\n,comdat\n"
        ".weak tog_f\\n\n"
        "tog_f\\n:\n"
        "movl $\\n, %eax\n"
        "ret\n"
        ".endm\n"
        ".set i, 0\n"
        ".rept 32800\n"
        "tog_fn %i\n"
        ".set i, i+1\n"
        ".endr\n"
        ".section .late_data,\"aw\",@progbits\n"
        ".p2align 3\n"
        ".quad 0x1122334455667788\n"
        ".quad 0x99aabbccddeeff00\n"
        ".section .late_code,\"ax\",@progbits\n"
        ".globl late_fn\n"
        ".type late_fn, @function\n"
        "late_fn:\n"
        "movl $1234, %eax\n"
        "ret\n"
        ".section .late_refs,\"aw\",@progbits\n"
        ".p2align 3\n"
        ".globl tog_refs\n"
        "tog_refs:\n"
        ".quad tog_data_start\n"
        ".quad tog_prov_mid\n"
        ".quad tog_abs\n"
        ".section .note.GNU-stack,\"\",@progbits\n";

    static const char* const eh_sources[11] = {
        "member tog_grp_1\nmember tog_grp_dup\n.section .relink_member,\"\",@progbits\n.quad 0x1111111111111111\n"
        "hop 1, relink_hop_2, 4, 3, @progbits\nterminator @progbits\n",
        "member tog_grp_dup\nmember tog_grp_2\nhop 2, relink_hop_3, 4\n",
        "hop 3, relink_hop_4, 4, 3, @progbits\n",
        "label 1, 2, @progbits\n",
        ".section .relink_member,\"\",@progbits\n.quad 0x2222222222222222\nhop 4, relink_hop_5, 4\nterminator\n",
        "hop 5, relink_hop_6, 4, 3, @progbits\nterminator @progbits\n",
        "terminator\n",
        "hop 6, relink_hop_7, 4, 3, @progbits\n",
        "hop 7, relink_hop_8, 4\nterminator\n",
        "label 2, 3, @progbits\n",
        "member tog_grp_3\n.section .relink_member,\"\",@progbits\n.quad 0x3333333333333333\nhop 8, relink_tog_observe, 4\n",
    };
    static const bool eh_progbits[11] = { true, false, true, true, false, true, false, true, false, true, false };

    static const char script_text[] =
        "SECTIONS\n"
        "{\n"
        "    .late_data :\n"
        "    {\n"
        "        tog_data_start = .;\n"
        "        *(.late_data)\n"
        "        HIDDEN(tog_hidden_extra = .);\n"
        "        tog_data_end = .;\n"
        "    }\n"
        "}\n"
        "tog_from_addr = ADDR(.late_data);\n"
        "tog_from_sym = late_fn;\n"
        "PROVIDE(tog_prov_mid = tog_from_addr + 8);\n"
        "PROVIDE(tog_prov_helper = tog_from_addr + 4);\n"
        "tog_from_prov = tog_prov_helper + 4;\n"
        "PROVIDE(tog_prov_unused = no_such_sym + 1);\n"
        "tog_data_size = SIZEOF(.late_data);\n"
        "tog_abs = 0x4242;\n"
        "ASSERT(tog_data_end - tog_data_start == SIZEOF(.late_data) && tog_data_size == 16 && tog_from_addr == tog_data_start, \"together script check\");\n";

    static const char ambig_script[] = "bad_eh = ADDR(.eh_frame);\n";

    static const char entry_c[] =
        "#include <stdint.h>\n"
        "#include <stdio.h>\n"
        "#include <unwind.h>\n"
        "extern char tog_data_start[];\n"
        "extern char tog_prov_mid[];\n"
        "extern char tog_data_end[];\n"
        "extern char tog_from_addr[];\n"
        "extern int tog_from_sym(void);\n"
        "extern char tog_data_size[];\n"
        "extern char tog_abs[];\n"
        "extern uintptr_t tog_refs[3];\n"
        "int tog_f0(void); int tog_f32760(void); int tog_f32799(void);\n"
        "int relink_hop_1(void); int relink_hop_2(void); int relink_hop_3(void); int relink_hop_4(void);\n"
        "int relink_hop_5(void); int relink_hop_6(void); int relink_hop_7(void); int relink_hop_8(void); int main(void);\n"
        "struct Walk { int frames; int found; };\n"
        "static _Unwind_Reason_Code visit(struct _Unwind_Context* context, void* data)\n"
        "{\n"
        "    int (*const chain[])(void) = { relink_hop_8, relink_hop_7, relink_hop_6, relink_hop_5, relink_hop_4, relink_hop_3, relink_hop_2, relink_hop_1, main };\n"
        "    struct Walk* walk = data;\n"
        "    const int at = walk->frames++ - 1;\n"
        "    if (at >= 0 && at < 9 && walk->found == at && _Unwind_GetRegionStart(context) == (_Unwind_Ptr)chain[at]) walk->found += 1;\n"
        "    return _URC_NO_REASON;\n"
        "}\n"
        "int relink_tog_observe(void) { struct Walk walk = { 0, 0 }; _Unwind_Backtrace(visit, &walk); return walk.found; }\n"
        "int main(void)\n"
        "{\n"
        "    int found = relink_hop_1();\n"
        "    __asm__ volatile(\"\");\n"
        "    uint64_t q0 = *(const uint64_t*)tog_data_start;\n"
        "    uint64_t q1 = *(const uint64_t*)tog_prov_mid;\n"
        "    int ok = found == 9 && q0 == UINT64_C(0x1122334455667788) && q1 == UINT64_C(0x99aabbccddeeff00) &&\n"
        "             (uintptr_t)(tog_data_end - tog_data_start) == 16 && tog_from_addr == tog_data_start &&\n"
        "             tog_from_sym() == 1234 && (uintptr_t)tog_data_size == 16 && (uintptr_t)tog_abs == 0x4242 &&\n"
        "             tog_refs[0] == (uintptr_t)tog_data_start && tog_refs[1] == (uintptr_t)tog_prov_mid && tog_refs[2] == 0x4242 &&\n"
        "             tog_f0() == 0 && tog_f32760() == 32760 && tog_f32799() == 32799;\n"
        "    printf(\"together %d %d\\n\", found, ok);\n"
        "    return ok ? 0 : 1;\n"
        "}\n";

    ForeignTestPath many_src;
    ForeignTestPath many_obj;
    ForeignTestPath entry_src;
    ForeignTestPath entry_obj;
    ForeignTestPath script_path;
    ForeignTestPath ambig_path;
    ForeignTestPath out_l1;
    ForeignTestPath out_l3;
    ForeignTestPath out_chain;
    ForeignTestPath out_ambig;
    ForeignTestPath out_copied;
    ForeignTestPath ambig_err;
    snprintf(many_src, sizeof(many_src), "%s/relink_tog_many.s", directory);
    snprintf(many_obj, sizeof(many_obj), "%s/relink_tog_many.o", directory);
    snprintf(entry_src, sizeof(entry_src), "%s/relink_tog_entry.c", directory);
    snprintf(entry_obj, sizeof(entry_obj), "%s/relink_tog_entry.o", directory);
    snprintf(script_path, sizeof(script_path), "%s/relink_tog.lds", directory);
    snprintf(ambig_path, sizeof(ambig_path), "%s/relink_tog_ambig.lds", directory);
    snprintf(out_l1, sizeof(out_l1), "%s/relink_tog_l1.o", directory);
    snprintf(out_l3, sizeof(out_l3), "%s/relink_tog_l3.o", directory);
    snprintf(out_chain, sizeof(out_chain), "%s/relink_tog_chain.o", directory);
    snprintf(out_ambig, sizeof(out_ambig), "%s/relink_tog_ambig.o", directory);
    snprintf(out_copied, sizeof(out_copied), "%s/relink_tog_copied.o", directory);
    snprintf(ambig_err, sizeof(ambig_err), "%s/relink_tog_ambig.err", directory);

    char* asm_many[] = { (char*)"clang", (char*)"-c", many_src, (char*)"-o", many_obj, 0 };
    char* cc_entry[] = { (char*)"clang", (char*)"-std=c17", (char*)"-O1", (char*)"-fno-pie", (char*)"-c", entry_src, (char*)"-o", entry_obj, 0 };
    bool ready = foreign_test_write(many_src, many_asm, sizeof(many_asm) - 1) &&
                 foreign_test_write(entry_src, entry_c, sizeof(entry_c) - 1) &&
                 foreign_test_write(script_path, script_text, sizeof(script_text) - 1) &&
                 foreign_test_write(ambig_path, ambig_script, sizeof(ambig_script) - 1) &&
                 test_run(asm_many, "/dev/null", errors) == 0 &&
                 test_run(cc_entry, "/dev/null", errors) == 0;
    char* eh_objs[11] = { 0 };
    for (uint32_t e = 0; ready && e < 11; e += 1)
    {
        char eh_name[48];
        snprintf(eh_name, sizeof(eh_name), "relink_tog_eh_%u", e);
        eh_objs[e] = foreign_driver_dedup_compile(tally, directory, eh_name, foreign_relink_frames_macros, eh_sources[e], "s",
                                                  eh_progbits[e] ? "gcc" : BUSTER_TEST_CC, arena);
        ready = eh_objs[e] != 0;
    }
    foreign_test_expect(tally, ready, "compile cross-PR relink-together fixtures", errors);

    char* relink_l1[] = {
        (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"--lanes", (char*)"1", (char*)"-r", (char*)"--build-id=sha1",
        (char*)"-T", script_path, (char*)"-o", out_l1,
        eh_objs[0], many_obj, eh_objs[1], eh_objs[2], eh_objs[3], eh_objs[4], eh_objs[5], eh_objs[6], eh_objs[7], eh_objs[8], eh_objs[9], eh_objs[10], 0,
    };
    char* relink_l3[] = {
        (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"--lanes", (char*)"3", (char*)"-r", (char*)"--build-id=sha1",
        (char*)"-T", script_path, (char*)"-o", out_l3,
        eh_objs[0], many_obj, eh_objs[1], eh_objs[2], eh_objs[3], eh_objs[4], eh_objs[5], eh_objs[6], eh_objs[7], eh_objs[8], eh_objs[9], eh_objs[10], 0,
    };
    const bool linked = ready && test_run(relink_l1, "/dev/null", errors) == 0 && test_run(relink_l3, "/dev/null", errors) == 0;
    const String8 b1 = linked ? foreign_test_read(arena, out_l1) : (String8){ 0 };
    const String8 b3 = linked ? foreign_test_read(arena, out_l3) : (String8){ 0 };
    foreign_test_expect(tally, linked && b1.length != 0 && foreign_driver_test_same(b1, b3),
                        "-r -T --build-id with >65,280 sections, script symbols and 7 .eh_frame sections writes identical bytes across lanes", errors);

    uint32_t section_count = 0;
    const bool verified = linked && foreign_debug_test_relink_together_verify(b1, 7, 6, &section_count);
    foreign_test_expect(tally, verified,
                        "extended -r output encodes script symbols via SHN_XINDEX/.symtab_shndx and preserves 7 .eh_frame sections and COMDAT members", errors);

    // Ambiguous ADDR(.eh_frame) refusal when .eh_frame is split across >65,280 sections.
    char* relink_ambig[] = {
        (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-r", (char*)"-T", ambig_path, (char*)"-o", out_ambig,
        eh_objs[0], many_obj, eh_objs[1], eh_objs[2], eh_objs[3], eh_objs[4], eh_objs[5], eh_objs[6], eh_objs[7], eh_objs[8], eh_objs[9], eh_objs[10], 0,
    };
    const int ambig_status = ready ? test_run(relink_ambig, "/dev/null", ambig_err) : 0;
    foreign_test_expect(tally, ready && ambig_status != 0 && foreign_test_read(arena, ambig_err).length != 0,
                        "-r -T refuses ADDR(.eh_frame) when .eh_frame is split across >65,280 sections", ambig_err);

    // Standalone buster-ld byte parity when present beside the compiler binary.
    ForeignTestPath linker;
    const ssize_t self = readlink("/proc/self/exe", linker, sizeof(linker) - 1);
    linker[self > 0 ? self : 0] = 0;
    char* const slash = strrchr(linker, '/');
    const uint64_t prefix = slash != 0 ? (uint64_t)(slash + 1 - linker) : 0;
    if (verified && prefix != 0 && prefix + sizeof("buster-ld") <= sizeof(linker))
    {
        memcpy(linker + prefix, "buster-ld", sizeof("buster-ld"));
        if (access(linker, X_OK) == 0)
        {
            ForeignTestPath out_ld;
            snprintf(out_ld, sizeof(out_ld), "%s/relink_tog_ld.o", directory);
            char* relink_ld[] = {
                linker, (char*)"--lanes", (char*)"1", (char*)"-r", (char*)"--build-id=sha1",
                (char*)"-T", script_path, (char*)"-o", out_ld,
                eh_objs[0], many_obj, eh_objs[1], eh_objs[2], eh_objs[3], eh_objs[4], eh_objs[5], eh_objs[6], eh_objs[7], eh_objs[8], eh_objs[9], eh_objs[10], 0,
            };
            const bool ld_ok = test_run(relink_ld, "/dev/null", errors) == 0;
            foreign_test_expect(tally, ld_ok && foreign_driver_test_same(b1, foreign_test_read(arena, out_ld)),
                                "buster-ld -r matches link-foreign -r bytes on >65,280-section script + frames fixture", errors);
        }
    }

    // Chained -r merges the unterminated .eh_frame (#2) with the following non-empty label-started .eh_frame (#3)
    // while keeping both CIE labels, all 8 FDEs, 5 terminators, COMDAT members, and extended script symbols intact.
    char* chain_cmd[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-r", (char*)"-o", out_chain, out_l1, 0 };
    const bool chained = verified && test_run(chain_cmd, "/dev/null", errors) == 0;
    uint32_t chain_sections = 0;
    const String8 b_chain = chained ? foreign_test_read(arena, out_chain) : (String8){ 0 };
    foreign_test_expect(tally, chained && foreign_debug_test_relink_together_verify(b_chain, 6, 5, &chain_sections) && chain_sections == section_count - 2,
                        "chained -r preserves >65,280 sections, extended script symbols and merged .eh_frame sections", errors);

    // readelf and objcopy accept the extended output with empty stderr.
    char* readelf_cmd[] = { (char*)"readelf", (char*)"-hSgW", out_l1, 0 };
    char* objcopy_cmd[] = { (char*)"objcopy", out_l1, out_copied, 0 };
    foreign_test_expect(tally, verified && test_run(readelf_cmd, "/dev/null", errors) == 0 && foreign_test_read(arena, errors).length == 0,
                        "readelf accepts >65,280-section script + frames -r output cleanly", errors);
    foreign_test_expect(tally, verified && test_run(objcopy_cmd, "/dev/null", errors) == 0 && foreign_test_read(arena, errors).length == 0,
                        "objcopy accepts >65,280-section script + frames -r output cleanly", errors);

    // Final-link and execute with link-foreign (direct and chained), GNU ld (gcc), and lld (--eh-frame-hdr).
    static const char* const ways[] = {
        "cross-PR >65,280-section -r output links (link-foreign) and runs with all 9 unwind frames and script symbols",
        "cross-PR chained >65,280-section -r output links (link-foreign) and runs with all 9 unwind frames and script symbols",
        "cross-PR >65,280-section -r output links (GNU ld) and runs with all 9 unwind frames and script symbols",
        "cross-PR >65,280-section -r output links (lld) and runs with all 9 unwind frames and script symbols",
    };
    const uint32_t way_count = cross_check ? 4 : 3;
    for (uint32_t way = 0; chained && way < way_count; way += 1)
    {
        ForeignTestPath program;
        ForeignTestPath printed_path;
        snprintf(program, sizeof(program), "%s/relink_tog_prog_%u", directory, way);
        snprintf(printed_path, sizeof(printed_path), "%s.run", program);
        char** arguments = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_TEST_MAX_ARGUMENTS + 16);
        ForeignTestLine* line = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignTestLine, 1);
        const bool held = arguments != 0 && line != 0;
        uint32_t count = 0;
        char* const relinked = way == 1 ? out_chain : out_l1;
        if (held)
        {
            if (way < 2)
            {
                *line = (ForeignTestLine){ 0 };
                foreign_test_pie_begin(line, system);
                foreign_test_add(line, (char*)"--eh-frame-hdr", false, true);
                foreign_test_add(line, relinked, true, true);
                foreign_test_add(line, entry_obj, true, true);
                foreign_test_pie_end(line, system);
                arguments[count++] = (char*)"/proc/self/exe";
                arguments[count++] = (char*)"link-foreign";
                arguments[count++] = (char*)"-no-pie";
                arguments[count++] = (char*)"--dynamic-linker";
                arguments[count++] = (char*)"/lib64/ld-linux-x86-64.so.2";
                arguments[count++] = (char*)"-o";
                arguments[count++] = program;
                for (uint32_t i = 0; i < line->our_count; i += 1)
                {
                    arguments[count++] = line->ours[i];
                }
            }
            else if (way == 2)
            {
                arguments[count++] = (char*)"gcc";
                arguments[count++] = (char*)"-no-pie";
                arguments[count++] = (char*)"-Wl,--eh-frame-hdr";
                arguments[count++] = (char*)"-o";
                arguments[count++] = program;
                arguments[count++] = relinked;
                arguments[count++] = entry_obj;
            }
            else
            {
                arguments[count++] = (char*)"clang";
                arguments[count++] = (char*)"-no-pie";
                arguments[count++] = (char*)"-fuse-ld=lld";
                arguments[count++] = (char*)"-Wl,--eh-frame-hdr";
                arguments[count++] = (char*)"-o";
                arguments[count++] = program;
                arguments[count++] = relinked;
                arguments[count++] = entry_obj;
            }
            arguments[count] = 0;
        }
        const bool final_linked = held && test_run(arguments, "/dev/null", errors) == 0;
        char* run[] = { program, 0 };
        const bool ran = final_linked && test_run(run, printed_path, "/dev/null") == 0;
        const String8 printed = ran ? foreign_test_read(arena, printed_path) : (String8){ 0 };
        foreign_test_expect(tally, printed.pointer != 0 && strcmp(printed.pointer, "together 9 1\n") == 0, ways[way], errors);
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

bool foreign_debug_test(const char* directory, Arena* arena, bool cross_check, ForeignTestSystem* system)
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
        foreign_debug_test_relink_script_symbols(&tally, directory, system, cross_check, arena);
        foreign_debug_test_relink_exclude(&tally, directory, arena);
        foreign_debug_test_relink_addrsig(&tally, directory, system, cross_check, arena);
        foreign_debug_test_relink_scaling(&tally, directory, system, cross_check, arena);
        foreign_debug_test_relink_extended_sections(&tally, directory, cross_check, arena);
        foreign_debug_test_extended_version_twin(&tally, directory, cross_check, arena);
        foreign_debug_test_relink_together(&tally, directory, system, cross_check, arena);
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
