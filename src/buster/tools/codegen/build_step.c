// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The build's own steps, which CMakeLists.txt and the files in cmake/ run (docs/commands/build.md):
//
//   build_step ir | split | merge | post-link | absent | call-graph | shift-padding | compile-commands NAME=VALUE...
//
// Each step's comment has its settings; a list's elements are separated by semicolons, as CMake's are, and empty ones
// are dropped. A step that fails says why, removes what it had begun to write and exits with 1. An output is written
// beside its place and renamed into it, so that an interrupted step leaves none that Ninja could take for finished.
// Build tooling outside the compiler's compile path, with no vector path.

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct StepText StepText;
struct StepText
{
    char* data;
    size_t length;
    size_t capacity;
};

// Strings: a list's elements, a file's lines, a command's arguments. `items` ends with a null pointer.
typedef struct StepList StepList;
struct StepList
{
    char** items;
    size_t count;
    size_t capacity;
};

static const char* step_name;
static char** step_settings;
static int step_setting_count;
// What a failure removes: the files the step writes before its output is whole.
static StepList step_partial;

__attribute__((noreturn, format(printf, 1, 2))) static void step_fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "build_step %s: ", step_name);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    for (size_t i = 0; i < step_partial.count; i += 1)
    {
        unlink(step_partial.items[i]);
    }
    exit(1);
}

static void* step_grow(void* data, size_t size)
{
    void* grown = realloc(data, size);
    if (grown == 0)
    {
        step_fail("out of memory");
    }
    return grown;
}

static void list_add(StepList* list, char* item)
{
    if (list->count + 1 >= list->capacity)
    {
        list->capacity = list->capacity == 0 ? 32 : 2 * list->capacity;
        list->items = step_grow(list->items, list->capacity * sizeof(list->items[0]));
    }
    list->items[list->count] = item;
    list->count += 1;
    list->items[list->count] = 0;
}

static void list_add_all(StepList* list, const StepList* others)
{
    for (size_t i = 0; i < others->count; i += 1)
    {
        list_add(list, others->items[i]);
    }
}

static bool list_has(const StepList* list, const char* item)
{
    bool found = false;
    for (size_t i = 0; !found && i < list->count; i += 1)
    {
        found = strcmp(list->items[i], item) == 0;
    }
    return found;
}

__attribute__((format(printf, 2, 3))) static void text_add(StepText* text, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    va_list again;
    va_copy(again, arguments);
    const int size = vsnprintf(0, 0, format, arguments);
    va_end(arguments);
    if (size < 0)
    {
        step_fail("can't format text");
    }
    if (text->length + (size_t)size + 1 > text->capacity)
    {
        text->capacity = 2 * (text->length + (size_t)size + 1);
        text->data = step_grow(text->data, text->capacity);
    }
    vsnprintf(text->data + text->length, (size_t)size + 1, format, again);
    va_end(again);
    text->length += (size_t)size;
}

__attribute__((format(printf, 1, 2))) static char* step_format(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* result = 0;
    if (vasprintf(&result, format, arguments) < 0)
    {
        step_fail("out of memory");
    }
    va_end(arguments);
    return result;
}

// Everything `descriptor` holds, ended with a zero byte.
static StepText text_from(int descriptor, const char* what)
{
    StepText text = { 0 };
    ssize_t got = 1;
    while (got != 0)
    {
        if (text.capacity - text.length < 65536)
        {
            text.capacity = 2 * text.capacity + 65536;
            text.data = step_grow(text.data, text.capacity);
        }
        got = read(descriptor, text.data + text.length, text.capacity - text.length - 1);
        if (got > 0)
        {
            text.length += (size_t)got;
        }
        else if (got < 0 && errno != EINTR)
        {
            step_fail("can't read %s: %s", what, strerror(errno));
        }
    }
    text.data[text.length] = 0;
    return text;
}

static StepText read_file(const char* path)
{
    const int descriptor = open(path, O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        step_fail("can't read %s: %s", path, strerror(errno));
    }
    StepText text = text_from(descriptor, path);
    close(descriptor);
    return text;
}

static void write_file(const char* path, const char* data, size_t length)
{
    FILE* file = fopen(path, "wbe");
    bool written = file != 0 && fwrite(data, 1, length, file) == length;
    written = file != 0 && fclose(file) == 0 && written;
    if (!written)
    {
        step_fail("can't write %s: %s", path, strerror(errno));
    }
}

static void rename_file(const char* from, const char* to)
{
    if (rename(from, to) != 0)
    {
        step_fail("can't rename %s to %s: %s", from, to, strerror(errno));
    }
}

static void remove_file(const char* path)
{
    if (unlink(path) != 0 && errno != ENOENT)
    {
        step_fail("can't remove %s: %s", path, strerror(errno));
    }
}

static int remove_entry(const char* path, const struct stat* status, int kind, struct FTW* walk)
{
    (void)status;
    (void)kind;
    (void)walk;
    return remove(path);
}

static void remove_tree(const char* path)
{
    if (access(path, F_OK) == 0 && nftw(path, remove_entry, 16, FTW_DEPTH | FTW_PHYS) != 0)
    {
        step_fail("can't remove %s: %s", path, strerror(errno));
    }
}

static void make_directories(const char* path)
{
    char* prefix = step_format("%s", path);
    for (char* at = prefix + 1; *at != 0; at += 1)
    {
        if (*at == '/')
        {
            *at = 0;
            mkdir(prefix, 0777);
            *at = '/';
        }
    }
    if (mkdir(prefix, 0777) != 0 && errno != EEXIST)
    {
        step_fail("can't make %s: %s", path, strerror(errno));
    }
    free(prefix);
}

static bool same_files(const char* left, const char* right)
{
    bool same = access(left, F_OK) == 0 && access(right, F_OK) == 0;
    if (same)
    {
        StepText a = read_file(left);
        StepText b = read_file(right);
        same = a.length == b.length && memcmp(a.data, b.data, a.length) == 0;
        free(a.data);
        free(b.data);
    }
    return same;
}

// The setting NAME's value, or null where the step's arguments don't have it.
static char* setting(const char* name)
{
    const size_t length = strlen(name);
    char* value = 0;
    for (int i = 0; i < step_setting_count; i += 1)
    {
        if (strncmp(step_settings[i], name, length) == 0 && step_settings[i][length] == '=')
        {
            value = step_settings[i] + length + 1;
        }
    }
    return value;
}

static char* required(const char* name)
{
    char* value = setting(name);
    if (value == 0 || value[0] == 0)
    {
        step_fail("%s is required", name);
    }
    return value;
}

// Whether the setting is given and not empty or 0.
static bool enabled(const char* name)
{
    const char* value = setting(name);
    return value != 0 && value[0] != 0 && strcmp(value, "0") != 0;
}

// The pieces of `text` between `separator`s, without the empty ones. The list points into a copy it keeps.
static StepList split_text(const char* text, char separator)
{
    StepList list = { 0 };
    char* at = step_format("%s", text != 0 ? text : "");
    while (at != 0)
    {
        char* end = strchr(at, separator);
        if (end != 0)
        {
            *end = 0;
        }
        if (at[0] != 0)
        {
            list_add(&list, at);
        }
        at = end != 0 ? end + 1 : 0;
    }
    return list;
}

static StepList file_lines(const char* path)
{
    StepText text = read_file(path);
    StepList lines = split_text(text.data, '\n');
    free(text.data);
    return lines;
}

// Runs `command`, in `directory` where it isn't null, with its standard output into `captured` where that isn't null;
// its exit status, or 128 and the signal's number.
static int run(const StepList* command, const char* directory, StepText* captured)
{
    int channel[2] = { -1, -1 };
    if (captured != 0 && pipe2(channel, O_CLOEXEC) != 0)
    {
        step_fail("can't make a pipe: %s", strerror(errno));
    }
    const pid_t child = fork();
    if (child < 0)
    {
        step_fail("can't start %s: %s", command->items[0], strerror(errno));
    }
    if (child == 0)
    {
        const bool ready = (captured == 0 || dup2(channel[1], STDOUT_FILENO) >= 0) && (directory == 0 || chdir(directory) == 0);
        if (ready)
        {
            execvp(command->items[0], command->items);
        }
        fprintf(stderr, "build_step %s: can't run %s: %s\n", step_name, command->items[0], strerror(errno));
        _exit(127);
    }
    if (captured != 0)
    {
        close(channel[1]);
        *captured = text_from(channel[0], command->items[0]);
        close(channel[0]);
    }
    int status = 0;
    while (waitpid(child, &status, 0) < 0)
    {
        if (errno != EINTR)
        {
            step_fail("can't wait for %s: %s", command->items[0], strerror(errno));
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

// A command of `count` arguments.
static StepList command_of(size_t count, ...)
{
    StepList command = { 0 };
    va_list arguments;
    va_start(arguments, count);
    for (size_t i = 0; i < count; i += 1)
    {
        list_add(&command, va_arg(arguments, char*));
    }
    va_end(arguments);
    return command;
}

// Replaces `output` with `input` where they differ. An unchanged one keeps its time, so that Ninja reuses what was made
// of it.
static void publish(const char* directory, const char* name)
{
    char* input = step_format("%s/partial/%s", directory, name);
    char* output = step_format("%s/%s", directory, name);
    if (same_files(input, output))
    {
        remove_file(input);
    }
    else
    {
        rename_file(input, output);
    }
    free(input);
    free(output);
}

// The number behind `text`, up to `end`, and where it ends. It is UINT32_MAX if there is none.
static uint32_t ir_number(const char** text, const char* end)
{
    uint64_t number = 0;
    const char* at = *text;
    while (at < end && *at >= '0' && *at <= '9' && number < UINT32_MAX)
    {
        number = number * 10 + (uint64_t)(*at - '0');
        at += 1;
    }
    const bool found = at != *text && number < UINT32_MAX;
    *text = at;
    return found ? (uint32_t)number : UINT32_MAX;
}

// ir OUTPUT=FILE COMMAND=LIST
//
// The first step of a file's compile in Develop: COMMAND writes the file's LLVM IR as text to standard output, and OUTPUT gets it if it is another one than
// before. An unchanged one keeps its time, so that Ninja doesn't optimize it again. The text of a file is the same after an edit that only moves its code in the
// files that it includes, but for the places of inline assembly, which clang numbers through all of them (`!7 = !{i64 PLACE}` for a `!srcloc !7`) for messages
// that no build here gives. Those become 0.
static void step_ir(void)
{
    static const char mark[] = "!srcloc !";
    char* output = required("OUTPUT");
    const StepList command = split_text(required("COMMAND"), ';');
    StepText text;
    const int status = run(&command, 0, &text);
    if (status != 0)
    {
        // The compiler has said why.
        exit(1);
    }
    const char* const end = text.data + text.length;
    uint32_t last = 0;
    for (const char* at = memmem(text.data, text.length, mark, sizeof(mark) - 1); at != 0; at = memmem(at, (size_t)(end - at), mark, sizeof(mark) - 1))
    {
        at += sizeof(mark) - 1;
        const uint32_t node = ir_number(&at, end);
        last = node != UINT32_MAX && node > last ? node : last;
    }
    bool* const places = calloc((size_t)last + 1, sizeof(bool));
    char* const kept = malloc(text.length + 1);
    if (places == 0 || kept == 0)
    {
        step_fail("out of memory");
    }
    for (const char* at = memmem(text.data, text.length, mark, sizeof(mark) - 1); at != 0; at = memmem(at, (size_t)(end - at), mark, sizeof(mark) - 1))
    {
        at += sizeof(mark) - 1;
        const uint32_t node = ir_number(&at, end);
        places[node <= last ? node : 0] |= node <= last;
    }
    size_t length = 0;
    for (const char* line = text.data; line < end;)
    {
        const char* const stop = memchr(line, '\n', (size_t)(end - line));
        const char* const next = stop != 0 ? stop + 1 : end;
        const char* at = line + 1;
        const uint32_t node = line[0] == '!' ? ir_number(&at, next) : UINT32_MAX;
        const bool place = node <= last && places[node];
        for (at = line; at < next;)
        {
            // Each `i64 NUMBER` of such a line.
            const char* const value = place ? memmem(at, (size_t)(next - at), "i64 ", 4) : 0;
            const char* number = value != 0 ? value + 4 : next;
            memcpy(kept + length, at, (size_t)(number - at));
            length += (size_t)(number - at);
            at = number;
            if (value != 0 && ir_number(&at, next) != UINT32_MAX)
            {
                kept[length] = '0';
                length += 1;
            }
        }
        line = next;
    }
    char* const partial = step_format("%s.partial", output);
    list_add(&step_partial, partial);
    write_file(partial, kept, length);
    if (same_files(partial, output))
    {
        remove_file(partial);
    }
    else
    {
        rename_file(partial, output);
    }
}

// split INPUT=MODULE DIRECTORY=OUTPUTS SPLIT=SPLITTER NM=LLVM-NM PARTITIONS=N [OPTIONS=LIST]
//
// Splits one source module into PARTITIONS code parts and the part of its global variables, recording its public
// definitions before the split hides local ones another part refers to: SPLIT is src/buster/tools/codegen/split.c (a
// sanitizer build's Release's fully optimized module, in module order) or src/buster/tools/codegen/presplit.c
// (Release's and Develop's, before the optimizer), with OPTIONS. Unchanged parts and exports keep their times, so that
// Ninja can reuse their native objects. Changed files are renamed into place, and the stamp is written last: an
// interrupted split can't publish a successful collection.
static void step_split(void)
{
    char* input = required("INPUT");
    const char* directory = required("DIRECTORY");
    char* splitter = required("SPLIT");
    char* nm = required("NM");
    char* partitions = required("PARTITIONS");
    const StepList options = split_text(setting("OPTIONS"), ';');
    char* partial = step_format("%s/partial", directory);
    char* stamp = step_format("%s/split.stamp", directory);
    remove_file(stamp);
    remove_tree(partial);
    make_directories(partial);
    StepText exports = { 0 };
    const StepList read_exports = command_of(5, nm, "--extern-only", "--defined-only", "--format=just-symbols", input);
    if (run(&read_exports, 0, &exports) != 0)
    {
        step_fail("couldn't read %s's public definitions", input);
    }
    write_file(step_format("%s/exports.txt", partial), exports.data, exports.length);
    StepList split = command_of(4, splitter, input, partitions, partial);
    list_add_all(&split, &options);
    if (run(&split, 0, 0) != 0)
    {
        step_fail("couldn't split %s", input);
    }
    if (access(step_format("%s/locals.txt", partial), F_OK) != 0)
    {
        step_fail("missing the local names of %s", input);
    }
    const unsigned long last = strtoul(partitions, 0, 10);
    for (unsigned long part = 0; part <= last; part += 1)
    {
        if (access(step_format("%s/part%lu.bc", partial, part), F_OK) != 0)
        {
            step_fail("missing partition %lu of %s", part, input);
        }
    }
    for (unsigned long part = 0; part <= last; part += 1)
    {
        publish(directory, step_format("part%lu.bc", part));
    }
    publish(directory, "exports.txt");
    publish(directory, "locals.txt");
    // presplit's sections the start's order gave its functions (presplit --first, the merge's SECTIONS).
    if (access(step_format("%s/sections.txt", partial), F_OK) == 0)
    {
        publish(directory, "sections.txt");
    }
    remove_tree(partial);
    write_file(stamp, "", 0);
}

// The objcopy options, a line each, that take SHF_MERGE from `object`'s allocated sections, read from llvm-readobj's
// section header rows: [Nr] Name Type Address Off Size ES Flg Lk Inf Al, with no Flg for a section without flags.
static StepText merge_flags(char* readelf, char* object)
{
    StepText sections = { 0 };
    StepText options = { 0 };
    const StepList command = command_of(5, readelf, "--elf-output-style=GNU", "-S", "--wide", object);
    if (run(&command, 0, &sections) != 0)
    {
        step_fail("couldn't read %s's sections", object);
    }
    const StepList rows = split_text(sections.data, '\n');
    for (size_t i = 0; i < rows.count; i += 1)
    {
        char* bracket = strchr(rows.items[i], '[');
        char* after = bracket != 0 ? strchr(bracket, ']') : 0;
        if (after != 0 && strspn(bracket + 1, " 0123456789") == (size_t)(after - bracket - 1))
        {
            const StepList fields = split_text(after + 1, ' ');
            // Name, Type, Address, Off, Size, ES, Flg.
            if (fields.count > 6)
            {
                const char* flags = fields.items[6];
                if (strchr(flags, 'A') != 0 && strchr(flags, 'M') != 0)
                {
                    text_add(&options, "--set-section-flags=%s=alloc,readonly\n", fields.items[0]);
                }
            }
        }
    }
    text_add(&options, "\n");
    free(sections.data);
    return options;
}

static int name_order(const void* left, const void* right)
{
    return strcmp(*(char* const*)left, *(char* const*)right);
}

// The first of the names in `symbols`, a line each, that one of `lists`' files has too, or null.
static const char* first_shared(const char* symbols, const StepList* lists)
{
    StepList names = { 0 };
    for (size_t i = 0; i < lists->count; i += 1)
    {
        const StepList lines = file_lines(lists->items[i]);
        list_add_all(&names, &lines);
    }
    const char* shared = 0;
    if (names.count != 0)
    {
        qsort(names.items, names.count, sizeof(names.items[0]), name_order);
        const StepList wanted = split_text(symbols, '\n');
        for (size_t i = 0; shared == 0 && i < wanted.count; i += 1)
        {
            char** found = bsearch(&wanted.items[i], names.items, names.count, sizeof(names.items[0]), name_order);
            shared = found != 0 ? *found : 0;
        }
    }
    return shared;
}

// merge OUTPUT=OBJECT EXPORTS=FILE LOCALS=LIST OBJECTS=LIST LLD=PATH OBJCOPY=PATH NM=PATH READELF=PATH COMDAT=PATH
//       [MERGES=1] [SECTIONS=LIST] [UNREFERENCED=PATH]
//
// Rejoins a source unit's native parts in fixed order, restoring its original public definitions. The split
// (src/buster/tools/codegen/split.c) hides the private functions, data and TLS another part refers to, and names a
// private function's alias for them, so its pieces can refer to one another. After the relocatable link those names
// must become local again, before another unity unit's independent copies are linked. Undefined external references
// keep their binding; only definitions absent from EXPORTS are localized.
//
// A relocatable link merges SHF_MERGE sections, which the final link at -O0 copies whole from the single object (the
// checker's parts lost 27,904 bytes of duplicate constants that way): the allocated ones lose the flag first, so that
// the parts' constants are concatenated in order, as one object's are. A final link that merges them itself (MERGES:
// wild, mold or GNU ld, the sanitizer builds' dynamic links) merges the single object's with every other object's, so
// the parts keep the flag there: cleared, their 548 KB of strings that other units repeat stayed in an MSan executable.
//
// SECTIONS, where given, is presplit's list of the named sections whose start-ordered functions it gave sections of
// their own (presplit --first, #1444): the relocatable link puts each into one section again, part 0's section first
// (the module's assembly starts it on a page), then those functions in the list's order, part 0's other functions of it
// and the other parts' section.
//
// UNREFERENCED, where given (the units in parts, presplit's), is src/buster/tools/codegen/unreferenced.c: the
// relocatable link discards the parts' local functions, and the data the code generator gave them, that no live section
// refers to. A local function another part names keeps presplit's alias there, which the whole unit's optimizer, seeing
// every call inlined or folded away, would have dropped (the checker's unit kept 170 such sections, 115 KB).
//
// llvm-objcopy clears GRP_COMDAT on every section group whose signature symbol is local, as the code generator's
// sanitizer groups are (AddressSanitizer's module constructor and destructor, which the linker keeps once among the
// units): COMDAT, src/buster/tools/codegen/comdat.c, sets it again on the joined object's groups that the parts had as
// comdats.
static void step_merge(void)
{
    char* output = required("OUTPUT");
    const char* exports = required("EXPORTS");
    const StepList locals = split_text(required("LOCALS"), ';');
    const StepList objects = split_text(required("OBJECTS"), ';');
    char* lld = required("LLD");
    char* objcopy = required("OBJCOPY");
    char* nm = required("NM");
    char* readelf = required("READELF");
    char* comdat = required("COMDAT");
    char* unreferenced = setting("UNREFERENCED");
    char* merged = step_format("%s.merged", output);
    char* partial = step_format("%s.partial", output);
    char* keep = step_format("%s.globals", output);
    remove_file(merged);
    remove_file(partial);
    remove_file(keep);
    list_add(&step_partial, merged);
    list_add(&step_partial, partial);
    list_add(&step_partial, keep);
    StepList unmerged = objects;
    StepList copies = { 0 };
    if (!enabled("MERGES"))
    {
        for (size_t i = 0; i < objects.count; i += 1)
        {
            // A data part can have thousands of merge sections, more than fit in the process argument list.
            char* copy = step_format("%s.part%zu.o", output, i);
            char* response = step_format("%s.flags.rsp", output);
            StepText options = merge_flags(readelf, objects.items[i]);
            list_add(&step_partial, copy);
            list_add(&step_partial, response);
            write_file(response, options.data, options.length);
            const StepList clear = command_of(4, objcopy, step_format("@%s", response), objects.items[i], copy);
            const int status = run(&clear, 0, 0);
            remove_file(response);
            if (status != 0)
            {
                step_fail("couldn't clear %s's merge flags (%d)", objects.items[i], status);
            }
            list_add(&copies, copy);
            free(options.data);
        }
        unmerged = copies;
    }
    StepText rules = { 0 };
    if (unreferenced != 0 && unreferenced[0] != 0)
    {
        char* dead_path = step_format("%s.unreferenced", output);
        list_add(&step_partial, dead_path);
        StepList find = command_of(2, unreferenced, dead_path);
        list_add_all(&find, &unmerged);
        if (run(&find, 0, 0) != 0)
        {
            step_fail("couldn't find %s's unreferenced sections", output);
        }
        const StepText dead = read_file(dead_path);
        remove_file(dead_path);
        if (dead.length != 0)
        {
            // First, so that a discarded section matches nothing after it.
            text_add(&rules, "    /DISCARD/ :\n    {\n%s    }\n", dead.data);
        }
    }
    const StepList section_lists = split_text(setting("SECTIONS"), ';');
    StepList named = { 0 };
    for (size_t i = 0; i < section_lists.count; i += 1)
    {
        if (access(section_lists.items[i], F_OK) == 0)
        {
            const StepList lines = file_lines(section_lists.items[i]);
            for (size_t k = 0; k < lines.count; k += 1)
            {
                const char* section = lines.items[k];
                if (!list_has(&named, section))
                {
                    list_add(&named, lines.items[k]);
                    text_add(&rules, "    %s : { \"%s\"(%s) *(SORT_BY_NAME(%s.buster_first.*)) *(%s.buster_rest) *(%s) }\n", section,
                             unmerged.items[0], section, section, section, section);
                }
            }
        }
    }
    StepList join = command_of(4, lld, "-r", "-O0", "--threads=1");
    if (rules.length != 0)
    {
        char* script = step_format("%s.ld", output);
        StepText text = { 0 };
        text_add(&text, "SECTIONS\n{\n%s}\n", rules.data);
        write_file(script, text.data, text.length);
        list_add(&join, "-T");
        list_add(&join, script);
    }
    list_add_all(&join, &unmerged);
    list_add(&join, "-o");
    list_add(&join, merged);
    if (run(&join, 0, 0) != 0)
    {
        step_fail("couldn't combine %s's partitions", output);
    }
    for (size_t i = 0; i < copies.count; i += 1)
    {
        remove_file(copies.items[i]);
    }
    // Read undefined symbols after merging: unresolved references between partitions were private definitions in the
    // source module. Only references still unresolved in the native unit are part of its actual external boundary.
    const StepText expected = read_file(exports);
    StepText undefined = { 0 };
    StepText bindings = { 0 };
    const StepList read_undefined = command_of(5, nm, "--extern-only", "--undefined-only", "--format=just-symbols", merged);
    const StepList read_bindings = command_of(5, nm, "--extern-only", "--undefined-only", "--format=posix", merged);
    if (run(&read_undefined, 0, &undefined) != 0)
    {
        step_fail("couldn't read %s's unresolved symbols", output);
    }
    if (run(&read_bindings, 0, &bindings) != 0)
    {
        step_fail("couldn't read %s's unresolved bindings", output);
    }
    // A name the unit defined locally (LOCALS, the split's list, with its aliases) must be defined again here: one still
    // undefined was a local definition no part kept, which lld accepts unreferenced but GNU ld refuses as a hidden symbol.
    const char* lost = first_shared(undefined.data, &locals);
    if (lost != 0)
    {
        step_fail("%s leaves the unit's own %s undefined", output, lost);
    }
    StepText globals = { 0 };
    text_add(&globals, "%s%s", expected.data, undefined.data);
    write_file(keep, globals.data, globals.length);
    const StepList localize = command_of(4, objcopy, step_format("--keep-global-symbols=%s", keep), merged, partial);
    if (run(&localize, 0, 0) != 0)
    {
        step_fail("couldn't restore %s's private definitions", output);
    }
    StepList restore = command_of(2, comdat, partial);
    list_add_all(&restore, &objects);
    if (run(&restore, 0, 0) != 0)
    {
        step_fail("couldn't restore %s's comdat groups", output);
    }
    StepText actual = { 0 };
    StepText bindings_after = { 0 };
    const StepList read_actual = command_of(5, nm, "--extern-only", "--defined-only", "--format=just-symbols", partial);
    const StepList read_after = command_of(5, nm, "--extern-only", "--undefined-only", "--format=posix", partial);
    if (run(&read_actual, 0, &actual) != 0 || strcmp(actual.data, expected.data) != 0)
    {
        step_fail("%s's public definitions changed", output);
    }
    if (run(&read_after, 0, &bindings_after) != 0 || strcmp(bindings_after.data, bindings.data) != 0)
    {
        step_fail("%s's unresolved bindings changed", output);
    }
    remove_file(merged);
    remove_file(keep);
    rename_file(partial, output);
}

// The address nm gives `symbol`, a code symbol of type T, into `address`: whether it has one.
static bool text_symbol(const char* symbols, const char* symbol, int64_t* address)
{
    char* suffix = step_format(" T %s\n", symbol);
    const char* found = strstr(symbols, suffix);
    if (found != 0)
    {
        const char* line = found;
        while (line != symbols && line[-1] != '\n')
        {
            line -= 1;
        }
        *address = (int64_t)strtoull(line, 0, 16);
    }
    free(suffix);
    return found != 0;
}

// post-link INPUT=LINKED OUTPUT=EXECUTABLE NM=PATH [OBJECTS=LIST] [PADDING=1 [UNSHIFTED=EXECUTABLE [MOVED=1 SHIFT=BYTES]]]
//
// The step after each link: writes OUTPUT, a copy of the linked INPUT, which it leaves as it is, so that an unchanged
// build links nothing. (The step baked the encoder's tables into the copy, #590, until #5396 deleted the encoder.)
//
// The executable must not reference the stack canary's runtime (#916): -fno-stack-protector pins the policy, and this
// checks that the toolchain's configured default didn't add it back, in the compiler's own OBJECTS (a static link's
// libc.a defines and calls __stack_chk_fail itself, as libc.so.6 does where the executable doesn't see it), or without
// them in the executable. With PADDING, it is a shifted link (build.sh shifts): its padding must be in it, and with
// UNSHIFTED, it must not be that executable byte for byte. With MOVED (a link with the start's code order, whose
// padding also goes first in .text), main_unit_link, an entry in .text, must be SHIFT's multiple of 64 bytes later
// than in UNSHIFTED, give or take whole pages (the C library's string functions, first in .text, and some of the units'
// functions are aligned to 64, which takes up the rest, and the start's padding can push the page-aligned checker's
// sections before .text by a page): before #2728 each unit's page-aligned checker section and .text's page alignment
// absorbed every shift short of a page there.
//
// OUTPUT is removed first and written last, by a rename of the finished file, so that a failed step leaves no
// executable there, rather than one that the inputs no longer make.
static void step_post_link(void)
{
    const char* input = required("INPUT");
    const char* output = required("OUTPUT");
    char* nm = required("NM");
    const StepList objects = split_text(setting("OBJECTS"), ';');
    const char* unshifted = setting("UNSHIFTED");
    const bool padded = enabled("PADDING");
    char* partial = step_format("%s.partial", output);
    remove_file(output);
    remove_file(partial);
    list_add(&step_partial, partial);
    // The copy keeps the linked file's permissions.
    const StepText linked = read_file(input);
    struct stat status;
    write_file(partial, linked.data, linked.length);
    if (stat(input, &status) != 0 || chmod(partial, status.st_mode & 07777) != 0)
    {
        step_fail("couldn't copy %s", input);
    }
    // Only shifted links and the no-objects fallback need the executable's full symbol table. Ordinary links check the
    // compiler's objects below, so reading the linked runtime's symbols as well would produce unused work.
    StepText symbols = { 0 };
    if (padded || objects.count == 0)
    {
        const StepList read_symbols = command_of(2, nm, partial);
        if (run(&read_symbols, 0, &symbols) != 0)
        {
            step_fail("%s couldn't read %s", nm, partial);
        }
    }
    StepText checked = symbols;
    if (objects.count != 0)
    {
        StepList read_objects = command_of(2, nm, "-u");
        list_add_all(&read_objects, &objects);
        if (run(&read_objects, 0, &checked) != 0)
        {
            step_fail("%s couldn't read the objects %s links", nm, output);
        }
    }
    if (strstr(checked.data, "__stack_chk_fail") != 0)
    {
        step_fail("%s references __stack_chk_fail; -fno-stack-protector didn't take effect", output);
    }
    if (padded)
    {
        const bool same = unshifted != 0 && same_files(unshifted, partial);
        if (strstr(symbols.data, " buster_shift_padding\n") == 0 || same)
        {
            step_fail("build.sh shifts: the linker dropped %s's padding", output);
        }
        if (enabled("MOVED"))
        {
            StepText before = { 0 };
            const StepList read_before = command_of(2, nm, required("UNSHIFTED"));
            int64_t from = 0;
            int64_t to = 0;
            const bool found = run(&read_before, 0, &before) == 0 && text_symbol(before.data, "main_unit_link", &from) &&
                               text_symbol(symbols.data, "main_unit_link", &to);
            const int64_t shift = strtoll(required("SHIFT"), 0, 10);
            const int64_t expected = (shift - shift % 64) % 4096;
            if (!found)
            {
                step_fail("build.sh shifts: can't find how far %s's .text moved, for want of main_unit_link", output);
            }
            if ((to - from) % 4096 != expected)
            {
                step_fail("build.sh shifts: %s's .text moved by %lld bytes, not %lld bytes and whole pages", output, (long long)(to - from),
                          (long long)expected);
            }
        }
    }
    rename_file(partial, output);
}

// The entry's name in `line`, where that is `int run_NAME(int argc, char** argv)`: its length, or 0.
static size_t entry_length(const char* line)
{
    static const char head[] = "int run_";
    size_t length = 0;
    if (strncmp(line, head, sizeof(head) - 1) == 0)
    {
        const size_t name = strspn(line + sizeof(head) - 1, "abcdefghijklmnopqrstuvwxyz0123456789_");
        const bool entry = name != 0 && strcmp(line + sizeof(head) - 1 + name, "(int argc, char** argv)") == 0;
        length = entry ? strlen("run_") + name : 0;
    }
    return length;
}

// absent OUTPUT=OBJECT SOURCES=LIST CLANG=PATH FLAGS=LIST [REASON=develop|sanitizer|omitted]
//
// The stand-ins for the benchmark units a build leaves out (docs/commands/build.md, "Develop"): the Develop
// configuration's (REASON develop, BusterSettings.cmake's BUSTER_DEVELOP_ON_DEMAND), or every configuration of a
// sanitizer tree's (REASON sanitizer, BUSTER_SANITIZER_ON_DEMAND, #2639) or a BUSTER_OMIT_BENCHMARKS=1 tree's (REASON
// omitted, the same units, #4617).
//
// Every entry point a left-out unit defines for main.c, `int run_NAME(int argc, char** argv)` at the start of a line,
// gets a definition that says on standard error which configurations have its command, and fails: the executable then
// links, and a benchmark command run on it names its remedy rather than failing to link. A unit with no such entry fails
// the step, as does any other definition main.c takes from one, which the link then reports as undefined: such a unit
// serves more than benchmarks and stays in Develop (test-floors-input's floors_benchmark.c does).
static void step_absent(void)
{
    static const struct
    {
        const char* reason;
        const char* message;
    } reasons[] = {
        { "develop", "this command is in the Release and Debug configurations' executables; Develop's leaves %s out (docs/commands/build.md, "
                     "\\\"Develop\\\"): build Release with ./build.sh --config Release" },
        { "sanitizer", "this command is in the executables built without a sanitizer; a sanitizer build leaves %s out (docs/commands/build.md, "
                       "\\\"Develop\\\"): build without BUSTER_SANITIZER" },
        { "omitted", "this command is in the executables built without BUSTER_OMIT_BENCHMARKS; this build leaves %s out (docs/commands/build.md, "
                     "\\\"Develop\\\"): build with BUSTER_OMIT_BENCHMARKS=0" },
    };
    char* output = required("OUTPUT");
    const StepList sources = split_text(required("SOURCES"), ';');
    char* clang = required("CLANG");
    const StepList flags = split_text(required("FLAGS"), ';');
    const char* given = setting("REASON");
    const char* reason = given != 0 && given[0] != 0 ? given : reasons[0].reason;
    const char* message = 0;
    for (size_t i = 0; i < sizeof(reasons) / sizeof(reasons[0]); i += 1)
    {
        message = strcmp(reason, reasons[i].reason) == 0 ? reasons[i].message : message;
    }
    if (message == 0)
    {
        step_fail("REASON must be develop, sanitizer or omitted");
    }
    StepText text = { 0 };
    text_add(&text, "// Generated by src/buster/tools/codegen/build_step.c: the stand-ins for the benchmark units the %s build leaves\n", reason);
    text_add(&text, "// out (docs/commands/build.md, \"Develop\").\n\n#include <stdio.h>\n\n");
    text_add(&text, "static int buster_develop_absent(const char* unit)\n{\n    fprintf(stderr, \"buster: %s\\n\", unit);\n    return 1;\n}\n", message);
    StepList entries = { 0 };
    for (size_t i = 0; i < sources.count; i += 1)
    {
        const char* slash = strrchr(sources.items[i], '/');
        const char* unit = slash != 0 ? slash + 1 : sources.items[i];
        const StepList lines = file_lines(sources.items[i]);
        const size_t before = entries.count;
        // The unit's own entries, so that a line it has twice counts once.
        StepList own = { 0 };
        for (size_t k = 0; k < lines.count; k += 1)
        {
            const size_t length = entry_length(lines.items[k]);
            char* entry = length != 0 ? step_format("%.*s", (int)length, lines.items[k] + strlen("int ")) : 0;
            if (entry != 0 && !list_has(&own, entry))
            {
                if (list_has(&entries, entry))
                {
                    step_fail("two left-out units define %s", entry);
                }
                list_add(&own, entry);
                list_add(&entries, entry);
                text_add(&text, "\nint %s(int argc, char** argv);\nint %s(int argc, char** argv)\n{\n", entry, entry);
                text_add(&text, "    (void)argc;\n    (void)argv;\n    return buster_develop_absent(\"%s\");\n}\n", unit);
            }
        }
        if (entries.count == before)
        {
            step_fail("%s defines no `int run_NAME(int argc, char** argv)` entry", unit);
        }
    }
    char* source = step_format("%s.c", output);
    char* source_partial = step_format("%s.partial", source);
    char* partial = step_format("%s.partial", output);
    char* directory = step_format("%s", output);
    char* slash = strrchr(directory, '/');
    if (slash != 0 && slash != directory)
    {
        *slash = 0;
        make_directories(directory);
    }
    list_add(&step_partial, source_partial);
    list_add(&step_partial, partial);
    write_file(source_partial, text.data, text.length);
    rename_file(source_partial, source);
    StepList compile = command_of(1, clang);
    list_add_all(&compile, &flags);
    list_add(&compile, "-c");
    list_add(&compile, source);
    list_add(&compile, "-o");
    list_add(&compile, partial);
    if (run(&compile, 0, 0) != 0)
    {
        step_fail("couldn't compile %s", source);
    }
    rename_file(partial, output);
}

// call-graph COMPILER=EXECUTABLE IR=DIRECTORY
//
// The no-recursion rule on the compiler's call graph. DIRECTORY holds the call-graph-ir target's captures
// (CMakeLists.txt): each translation unit's LLVM IR, NAME.ll, their names in units.txt in the sources' order
// (BusterSettings.cmake), and capture/inline.ll and capture/strong.ll. The IR is clang's before any LLVM pass, so a call
// in it is a call in the source, at the Release configuration's optimization level, so it holds every body the build
// may inline (at -O0, clang doesn't emit an extern inline body at all). First EXECUTABLE checks the captures of
// src/samples/tools/dev/call-graph, whose cycle runs through such a body, and the step fails if the check doesn't
// report it; then it checks the units' IR, then buster-ld's unit alone (buster-ld/buster_ld.ll), and last each of the
// wavefront engine's drivers alone (wavefront/NAME.ll, --wavefront).
static void step_call_graph(void)
{
    static const char expected[] = "cycle: inline.ll:recurse -> inline.ll:again -> inline.ll:recurse";
    // The wavefront engine's drivers and IR stack: each defines main, so each is checked in a run of its own, against the
    // engine's allowlist (--wavefront, --wavefront-opt-b1, #5365, #5522, #5523, #5524) or --no-allowlist (no cycle).
    static const struct
    {
        const char* name;
        const char* allowlist;
    } drivers[] = {
        { "wf_cc", "--wavefront" },
        { "wf_opt_cc", "--wavefront" },
        { "wf_opt_test", "--wavefront" },
        { "wf_opt_b1_test", "--wavefront-opt-b1" },
        { "wf_opt_b2_test", "--no-allowlist" },
        { "wf_opt_corpus_test", "--no-allowlist" },
        { "wf_opt_enc_test", "--no-allowlist" },
        { "wf_objcheck", "--no-allowlist" },
        { "wf_equiv", "--no-allowlist" },
        { "wf_number_test", "--no-allowlist" },
        { "wf_driver", "--wavefront" },
    };
    char* compiler = required("COMPILER");
    const char* ir = required("IR");
    if (access(compiler, F_OK) != 0)
    {
        step_fail("build.sh check-call-graph: %s is missing; run ./build.sh first", compiler);
    }
    StepText report = { 0 };
    const StepList capture = command_of(4, compiler, "check-call-graph", "inline.ll", "strong.ll");
    const int captured = run(&capture, step_format("%s/capture", ir), &report);
    const StepList lines = split_text(report.data, '\n');
    if (captured == 0 || !list_has(&lines, expected))
    {
        step_fail("build.sh check-call-graph: the capture lost the cycle through an inline body; expected \"%s\", got:\n%s", expected, report.data);
    }
    StepList units = command_of(2, compiler, "check-call-graph");
    const StepList names = file_lines(step_format("%s/units.txt", ir));
    list_add_all(&units, &names);
    if (names.count == 0 || run(&units, ir, 0) != 0)
    {
        step_fail("build.sh check-call-graph: the call graph breaks the no-recursion rule");
    }
    // buster-ld's unit: the linker's sources again with app/ld.c's main, so it is checked in a run of its own, against
    // the compiler's allowlist, whose cycles are all the linker's (#5465).
    const StepList linker = command_of(3, compiler, "check-call-graph", "buster_ld.ll");
    if (run(&linker, step_format("%s/buster-ld", ir), 0) != 0)
    {
        step_fail("build.sh check-call-graph: buster-ld's call graph (app/ld.c) breaks the no-recursion rule");
    }
    for (size_t i = 0; i < sizeof(drivers) / sizeof(drivers[0]); i += 1)
    {
        const StepList driver = command_of(4, compiler, "check-call-graph", drivers[i].allowlist, step_format("%s.ll", drivers[i].name));
        if (run(&driver, step_format("%s/wavefront", ir), 0) != 0)
        {
            step_fail("build.sh check-call-graph: the wavefront engine's call graph (%s.c) breaks the no-recursion rule", drivers[i].name);
        }
    }
}

// shift-padding OBJECT=UNIT.o SOURCE=NAME SHIFT=BYTES OUTPUT=PADDING.o CLANG=PATH READELF=PATH [CLANG_FLAGS=LIST] [TEXT=1]
//
// The padding of a shifted link (build.sh shifts): SHIFT bytes in a section of their own, .text.buster_shift_padding,
// which the linkers put in .text in the objects' order, with UNIT.o's .text's alignment and SHF_GNU_RETAIN: wild
// collects sections nothing refers to (0.10 even what -u names, which 0.11 keeps), and places .text's by their
// alignment, the largest first, in the objects' order within each, so only padding of the same alignment goes right
// before the unit's. The link puts it right before UNIT.o, the object of the source named SOURCE. Fails for a shift
// that isn't a multiple of that alignment, which would round it up. With TEXT (a link with the start's code order,
// BusterStartOrder.cmake), a second section of SHIFT bytes, .text.buster_shift_padding_text, which that link's symbol
// ordering puts first in .text, moves every unit's code there.
static void step_shift_padding(void)
{
    char* object = required("OBJECT");
    const char* source = required("SOURCE");
    const char* shift = required("SHIFT");
    char* output = required("OUTPUT");
    char* clang = required("CLANG");
    char* readelf = required("READELF");
    const StepList flags = split_text(setting("CLANG_FLAGS"), ';');
    StepText sections = { 0 };
    const StepList read_sections = command_of(3, readelf, "-SW", object);
    unsigned long alignment = 0;
    if (run(&read_sections, 0, &sections) == 0)
    {
        // The .text row's last column.
        const StepList rows = split_text(sections.data, '\n');
        for (size_t i = 0; alignment == 0 && i < rows.count; i += 1)
        {
            const char* row = strstr(rows.items[i], "] .text ");
            const char* column = row != 0 ? strrchr(row, ' ') : 0;
            alignment = column != 0 ? strtoul(column + 1, 0, 10) : 0;
        }
    }
    if (alignment == 0)
    {
        step_fail("build.sh shifts: can't read the alignment of %s's .text", source);
    }
    if (strtoul(shift, 0, 10) % alignment != 0)
    {
        step_fail("build.sh shifts: %s isn't a multiple of %s's .text's alignment, %lu", shift, source, alignment);
    }
    StepText text = { 0 };
    static const char* const names[] = { "buster_shift_padding", "buster_shift_padding_text" };
    for (size_t i = 0; i < (enabled("TEXT") ? 2 : 1); i += 1)
    {
        text_add(&text, "\t.section .text.%s,\"axR\",@progbits\n\t.balign %lu\n\t.globl %s\n%s:\n\t.skip %s\n", names[i], alignment, names[i], names[i], shift);
    }
    char* assembly = step_format("%s.s", output);
    list_add(&step_partial, assembly);
    list_add(&step_partial, output);
    write_file(assembly, text.data, text.length);
    StepList assemble = command_of(1, clang);
    list_add_all(&assemble, &flags);
    list_add(&assemble, "-c");
    list_add(&assemble, "-x");
    list_add(&assemble, "assembler");
    list_add(&assemble, assembly);
    list_add(&assemble, "-o");
    list_add(&assemble, output);
    if (run(&assemble, 0, 0) != 0)
    {
        step_fail("build.sh shifts: couldn't assemble %s", output);
    }
    remove_file(assembly);
    fprintf(stderr, "build.sh shifts: %s's code %s bytes later (its .text is aligned to %lu)\n", source, shift, alignment);
}

// A compile database is an array of flat objects whose members' values are strings. Each of these reads one part of it at
// `at` and gives the text after it, or null where that part isn't there whole.
static const char* json_space(const char* at)
{
    return at + strspn(at, " \t\r\n");
}

static const char* json_character(const char* at, char character)
{
    const char* begin = json_space(at);
    return *begin == character ? begin + 1 : 0;
}

// A string's value without its quotes and as it is escaped, [value, value + length).
static const char* json_string(const char* at, const char** value, size_t* length)
{
    const char* begin = json_character(at, '"');
    const char* end = begin;
    while (end != 0 && *end != 0 && *end != '"')
    {
        end += end[0] == '\\' && end[1] != 0 ? 2 : 1;
    }
    const bool whole = end != 0 && *end == '"';
    *value = whole ? begin : "";
    *length = whole ? (size_t)(end - begin) : 0;
    return whole ? end + 1 : 0;
}

// An entry, with its `output` and `command` members' values, null where it lacks them.
static const char* json_entry(const char* at, char** output, char** command)
{
    const char* next = json_character(at, '{');
    bool more = next != 0;
    *output = 0;
    *command = 0;
    while (more)
    {
        const char* name = 0;
        const char* value = 0;
        size_t name_length = 0;
        size_t value_length = 0;
        next = json_string(next, &name, &name_length);
        next = next != 0 ? json_character(next, ':') : 0;
        next = next != 0 ? json_string(next, &value, &value_length) : 0;
        if (next != 0 && name_length == 6 && memcmp(name, "output", 6) == 0)
        {
            *output = step_format("%.*s", (int)value_length, value);
        }
        else if (next != 0 && name_length == 7 && memcmp(name, "command", 7) == 0)
        {
            *command = step_format("%.*s", (int)value_length, value);
        }
        const char* comma = next != 0 ? json_character(next, ',') : 0;
        more = comma != 0;
        next = more ? comma : next != 0 ? json_character(next, '}') : 0;
    }
    return next;
}

// compile-commands INPUT=TREE/compile_commands.json OUTPUT=FILE CONFIG=Debug|Release|Develop
//
// One configuration's compile commands. Ninja Multi-Config's compile_commands.json has every unit once per
// configuration, which leaves an editor or a static analyzer to pick one of each by chance; build.sh publishes the
// configuration it built, as build/compile_commands.json. Each entry is copied as CMake wrote it. An input that isn't a
// whole database is refused, and the output stays as it was.
static void step_compile_commands(void)
{
    const char* input = required("INPUT");
    const char* output = required("OUTPUT");
    char* directory = step_format(".dir/%s/", required("CONFIG"));
    const StepText commands = read_file(input);
    StepText selected = { 0 };
    const char* next = json_character(commands.data, '[');
    const char* end = next != 0 ? json_character(next, ']') : 0;
    bool more = next != 0 && end == 0;
    while (more)
    {
        const char* begin = json_space(next);
        char* object = 0;
        char* command = 0;
        next = json_entry(begin, &object, &command);
        if (next != 0 && object == 0)
        {
            // CMake 3.25's entries have no output member; the object is the command's -o argument.
            const char* argument = command != 0 ? strstr(command, " -o ") : 0;
            const char* path = argument != 0 ? argument + strlen(" -o ") : "";
            object = step_format("%.*s", (int)strcspn(path, " "), path);
        }
        if (next != 0 && strstr(object, directory) != 0)
        {
            text_add(&selected, "%s%.*s", selected.length == 0 ? "[\n" : ",\n", (int)(next - begin), begin);
        }
        const char* comma = next != 0 ? json_character(next, ',') : 0;
        more = comma != 0;
        end = more || next == 0 ? 0 : json_character(next, ']');
        next = comma;
        free(object);
        free(command);
    }
    if (end == 0 || (size_t)(json_space(end) - commands.data) != commands.length)
    {
        step_fail("%s isn't a whole compile database", input);
    }
    if (selected.length == 0)
    {
        step_fail("%s has no %s commands", input, required("CONFIG"));
    }
    text_add(&selected, "\n]\n");
    // Keep an interrupted write from leaving a newer, partial cached output that Ninja could consider up to date.
    char* partial = step_format("%s.tmp", output);
    list_add(&step_partial, partial);
    write_file(partial, selected.data, selected.length);
    rename_file(partial, output);
}

int main(int argc, char** argv)
{
    static const struct
    {
        const char* name;
        void (*run)(void);
    } steps[] = {
        { "ir", step_ir },
        { "split", step_split },
        { "merge", step_merge },
        { "post-link", step_post_link },
        { "absent", step_absent },
        { "call-graph", step_call_graph },
        { "shift-padding", step_shift_padding },
        { "compile-commands", step_compile_commands },
    };
    int result = 2;
    for (size_t i = 0; result != 0 && argc > 1 && i < sizeof(steps) / sizeof(steps[0]); i += 1)
    {
        if (strcmp(argv[1], steps[i].name) == 0)
        {
            step_name = steps[i].name;
            step_settings = argv + 2;
            step_setting_count = argc - 2;
            steps[i].run();
            result = 0;
        }
    }
    if (result != 0)
    {
        fprintf(stderr, "usage: build_step ir | split | merge | post-link | absent | call-graph | shift-padding | compile-commands NAME=VALUE...\n");
    }
    return result;
}
