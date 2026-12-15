// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Assembly input/output boundary; the reusable frontend itself does no I/O. The input is assembly source (.s): a .S
// file, which needs a C preprocessor, is refused (#5156 deleted the C preprocessor).

static Object asm_object(AsmResult* result, String8 name, Arena* arena)
{
    ObjectUnits units;
    ObjectSymbols symbols;
    Object object = {.error = OBJECT_ERROR_FULL};
    if (result->error == 0 && object_prepare(&units, &result->link, 1, arena) && object_map_symbols(&symbols, &result->link, arena))
    {
        object = object_build(&result->link, &units, &symbols, 0, result->object_options, result->source_name.pointer != 0 ? result->source_name : name, arena);
    }
    return object;
}

// Size ordinary input from the file, but read to EOF: a pipe or /proc file can report zero, and a file can grow.
// This is the arena's last allocation throughout the read, so growth appends without moving or copying the bytes.
// Keep one terminator byte; a full buffer probes EOF before growing, including at the representation/arena limit.
static bool asm_read_descriptor(int fd, Arena* arena, String8* source)
{
    const uint64_t saved = arena->length;
    struct stat stats;
    const bool sized = fstat(fd, &stats) == 0 && (!S_ISREG(stats.st_mode) || (uint64_t)stats.st_size <= BUSTER_ASM_MAX_SOURCE);
    const uint64_t available = saved < arena->capacity ? arena->capacity - saved - 1 : 0;
    const uint64_t limit = available < BUSTER_ASM_MAX_SOURCE ? available : BUSTER_ASM_MAX_SOURCE;
    uint64_t capacity = sized && S_ISREG(stats.st_mode) && stats.st_size > 0 ? (uint64_t)stats.st_size : 1u << 16;
    capacity = capacity < limit ? capacity : limit;
    *source = (String8){.pointer = sized ? arena_push(arena, capacity + 1, 1) : 0};
    bool result = source->pointer != 0;
    bool done = false;
    while (result && !done)
    {
        uint8_t extra;
        const bool full = source->length == capacity;
        const ssize_t count = read(fd, full ? &extra : (uint8_t*)source->pointer + source->length, full ? 1 : capacity - source->length);
        if (count > 0)
        {
            if (full)
            {
                const uint64_t doubled = capacity != 0 ? capacity * 2 : 1;
                const uint64_t grown = doubled < limit ? doubled : limit;
                result = grown > capacity && arena_push(arena, grown - capacity, 1) != NULL;
                if (result)
                {
                    source->pointer[source->length] = extra;
                    capacity = grown;
                }
            }
            source->length += result ? (uint64_t)count : 0;
        }
        else
        {
            done = count == 0;
            result = done || errno == EINTR;
        }
    }
    if (result)
    {
        source->pointer[source->length] = 0;
    }
    else
    {
        *source = (String8){0};
    }
    arena_pop_to(arena, result ? (uint64_t)((uint8_t*)source->pointer - arena->base) + source->length + 1 : saved);
    return result;
}

static bool asm_read_file(const char* path, Arena* arena, String8* source)
{
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    bool result = fd >= 0 && asm_read_descriptor(fd, arena, source);
    if (fd >= 0 && close(fd) != 0)
    {
        result = false;
    }
    return result;
}

static void asm_diagnostic_to(FILE* errors, const char* path, String8 source, AsmResult result)
{
    uint32_t line = 1;
    uint32_t column = 1;
    for (uint32_t at = 0; at < result.location && at < source.length; at += 1)
    {
        if (source.pointer[at] == '\n')
        {
            line += 1;
            column = 1;
        }
        else
        {
            column += 1;
        }
    }
    if (result.error_name.length != 0)
    {
        fprintf(errors, "%s:%u:%u: error: %s: %.*s\n", path, line, column, result.error, (int)result.error_name.length, result.error_name.pointer);
    }
    else
    {
        fprintf(errors, "%s:%u:%u: error: %s\n", path, line, column, result.error);
    }
}

static void asm_diagnostic(const char* path, String8 source, AsmResult result)
{
    asm_diagnostic_to(stderr, path, source, result);
}

// Whether `path` names a .S file, which a C preprocessor would have to read first.
static bool asm_path_preprocessed(const char* path)
{
    const size_t length = strlen(path);
    return length >= 2 && strcmp(path + length - 2, ".S") == 0;
}

static int run_assembler_command(int count, char** arguments)
{
    Arena arena = arena_reserve(1ull << 36);
    AsmOptions options = {0};
    // The instruction set: -march's, or an --isa alias's, the last one given; x86-64's without one. -mtune changes
    // nothing an assembler emits.
    const char* architecture = "x86-64";
    const char* input = 0;
    const char* output = 0;
    bool timing = false;
    bool valid = true;
    for (int i = 0; i < count && valid; i += 1)
    {
        const char* argument = arguments[i];
        if (strcmp(argument, "-c") == 0)
        {
        }
        else if (strcmp(argument, "--intel") == 0)
        {
            options.intel = true;
        }
        else if (strcmp(argument, "--timing") == 0)
        {
            timing = true;
        }
        else if (strcmp(argument, "--isa=x86-64") == 0)
        {
            architecture = "x86-64";
        }
        else if (strcmp(argument, "--isa=avx2") == 0)
        {
            architecture = "x86-64-v3";
        }
        else if (strcmp(argument, "--isa=avx512f") == 0)
        {
            architecture = "x86-64-v4";
        }
        else if (strncmp(argument, "-march=", 7) == 0)
        {
            architecture = argument + 7;
        }
        else if (strncmp(argument, "-mtune=", 7) == 0)
        {
        }
        else if (strcmp(argument, "-o") == 0)
        {
            valid = i + 1 < count;
            output = valid ? arguments[++i] : output;
        }
        else if (argument[0] != '-' && input == 0)
        {
            input = argument;
        }
        else
        {
            // A second input, or an option the assembler doesn't follow: it must not silently accept -m32 or another
            // output-mode request it cannot honor.
            valid = false;
        }
    }
    X86Target target = {0};
    const bool targeted = valid && x86_target_parse(architecture, strlen(architecture), &target);
    int status = 1;
    if (!valid || input == 0)
    {
        fprintf(stderr, "usage: compiler assemble [--intel] [-march=CPU] [-mtune=CPU] [--timing] -o output.o input.s\n");
    }
    else if (!targeted)
    {
        fprintf(stderr, "compiler assemble: unsupported -march=%s (x86-64, x86-64-v2, x86-64-v3, x86-64-v4, znver5 or native)\n", architecture);
    }
    else if (asm_path_preprocessed(input))
    {
        fprintf(stderr, "compiler assemble: %s: a .S file needs a C preprocessor; preprocess it first (clang -E -x assembler-with-cpp)\n", input);
    }
    else
    {
        String8 source = {0};
        char default_output[PATH_MAX];
        if (output == 0)
        {
            const char* name = strrchr(input, '/');
            name = name != 0 ? name + 1 : input;
            const char* extension = strrchr(name, '.');
            const size_t length = extension != 0 ? (size_t)(extension - name) : strlen(name);
            valid = length + 3 <= sizeof(default_output);
            if (valid)
            {
                memcpy(default_output, name, length);
                memcpy(default_output + length, ".o", 3);
                output = default_output;
            }
        }
        const uint64_t start = asm_clock();
        X86MatchIndex* index = BUSTER_ARENA_PUSH_ARRAY(&arena, X86MatchIndex, 1);
        // A baked executable starts with the semantics tables built (baked.h, #590): only one that isn't builds them
        // (#1571), since x86_semantics_initialize rebuilds them unconditionally.
        if (!valid || index == 0 || !x86_encoder_initialize() || !(x86_semantics_initialized || x86_semantics_initialize()) ||
            !asm_read_file(input, &arena, &source))
        {
            // A refused reservation or commit says so below (arena_failure), as the arena words it.
            if (arena_failure.error == 0)
            {
                fprintf(stderr, "%s: unable to initialize or read assembly input (I/O, memory, or 32-bit source-offset implementation limit)\n", input);
            }
        }
        else
        {
            x86_match_initialize(index, &target);
            const uint64_t initialized = asm_clock();
            AsmResult result = asm_assemble(source, index, options, &arena);
            if (result.error != 0)
            {
                asm_diagnostic(input, source, result);
            }
            else
            {
                const uint64_t assembled = asm_clock();
                const String8 name = {.pointer = (char*)input, .length = strlen(input)};
                const Object object = asm_object(&result, name, &arena);
                if (object.error != OBJECT_ERROR_NONE || object_write_file(output, object.bytes, object.size) != OBJECT_ERROR_NONE)
                {
                    fprintf(stderr, "%s: unable to build or write ELF object\n", output);
                }
                else
                {
                    status = 0;
                }
                if (timing)
                {
                    const uint64_t finished = asm_clock();
                    fprintf(stderr, "assembly: instructions=%u rounds=%u arena_bytes=%llu init_read_ns=%llu lex_ns=%llu parse_ns=%llu match_ns=%llu layout_ns=%llu encode_link_ns=%llu object_write_ns=%llu total_ns=%llu\n", result.instructions, result.rounds, (unsigned long long)arena.length, (unsigned long long)(initialized - start), (unsigned long long)result.lex_ns, (unsigned long long)result.parse_ns, (unsigned long long)result.match_ns, (unsigned long long)result.layout_ns, (unsigned long long)result.emit_ns, (unsigned long long)(finished - assembled), (unsigned long long)(finished - start));
                }
            }
        }
    }
    // A failure whose cause was a refused reservation or commit (arena_failure, which the arena sets only when even its
    // compact shape was refused) names it, as lane.c words it (#5164): tests/arena/resources.c runs the command under
    // such refusals.
    if (status != 0 && arena_failure.error != 0)
    {
        arena_report_failure(stderr, "the assembly", 0);
    }
    arena_release(&arena);
    return status;
}
