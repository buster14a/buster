// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Checks one output of a link of mold's benchmark suite, whichever linker made it (#6364, docs/commands/check-linked.md). It
// is the checker of `wf_bench --linker peers`:
//
//   check-linked prepare DIR LOCK                      fetches the packages of tools/ci/linked-packages.lock into DIR/root
//   check-linked check DIR FOLDER OUTPUT LINKER [OPTION...]   0 if OUTPUT is right, 1 if not
//
// OUTPUT was made in FOLDER with `LINKER @rsp -o OUTPUT OPTION...`. DIR has `root` from the first step, and by name or as
// symbolic links `sandbox` (tools/ci/sandbox.c), `compiler` (a build's, for test-foreign-corpus) and the linkers `buster-ld`
// and `ld.lld`. What is learned of a link once, for all of its outputs, stays in DIR/links/NAME.
//
// Checked are, each with a line of its own:
//   fields    its relocated fields, by test-foreign-corpus --output, and for a stripped output that -s changed nothing else;
//   names     the libraries that it needs, the names that it exports with their versions, and those it leaves undefined,
//             beside lld's output;
//   isolated  that the linker writes the same bytes with nothing there but the folder, itself and its libraries;
//   starts    that the program starts, or the library loads with all of its names;
//   works     that it does a small piece of its work, where that needs no display.

#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <inttypes.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_LINKED_WORDS 1024
// Of the names that lld exports, how many another linker may leave out: a copy of a COMDAT group that it keeps from another
// file brings other vague names with it.
#define BUSTER_LINKED_NAMES_LEFT 10000

extern char** environ;

__attribute__((format(printf, 1, 2), noreturn)) static void linked_die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("check-linked: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(2);
}

__attribute__((format(printf, 1, 2))) static char* linked_text(const char* format, ...)
{
    char* result = NULL;
    va_list arguments;
    va_start(arguments, format);
    if (vasprintf(&result, format, arguments) < 0)
    {
        linked_die("out of memory");
    }
    va_end(arguments);
    return result;
}

static void* linked_grow(void* items, size_t* capacity, size_t count, size_t size)
{
    if (count == *capacity)
    {
        *capacity = *capacity != 0 ? 2 * *capacity : 256;
        items = realloc(items, *capacity * size);
        if (items == NULL)
        {
            linked_die("out of memory");
        }
    }
    return items;
}

typedef struct LinkedWords LinkedWords;
struct LinkedWords
{
    char* items[BUSTER_LINKED_WORDS];
    uint32_t count;
};

static void linked_word(LinkedWords* words, const char* word)
{
    if (words->count + 1 >= BUSTER_LINKED_WORDS)
    {
        linked_die("too many arguments");
    }
    words->items[words->count] = (char*)word;
    words->count += 1;
    words->items[words->count] = NULL;
}

// Runs a command in `folder` with its output in `out` and its messages in `messages` (both NULL for this process's own), and
// returns its status as a shell gives it.
static int linked_run(const LinkedWords* words, const char* folder, const char* out, const char* messages)
{
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    if (out != NULL)
    {
        posix_spawn_file_actions_addopen(&actions, 1, out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    }
    if (messages != NULL)
    {
        posix_spawn_file_actions_addopen(&actions, 2, messages, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    }
    if (folder != NULL)
    {
        posix_spawn_file_actions_addchdir_np(&actions, folder);
    }
    fflush(NULL);
    pid_t child = -1;
    int status = 0;
    const int error = posix_spawnp(&child, words->items[0], &actions, NULL, words->items, environ);
    posix_spawn_file_actions_destroy(&actions);
    if (error != 0 || waitpid(child, &status, 0) != child)
    {
        linked_die("can't run %s: %s", words->items[0], strerror(error));
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static int linked_shell(const char* command)
{
    LinkedWords words = { 0 };
    linked_word(&words, "sh");
    linked_word(&words, "-c");
    linked_word(&words, command);
    return linked_run(&words, NULL, NULL, NULL);
}

static void linked_expect(bool right, const char* what)
{
    if (!right)
    {
        linked_die("%s failed", what);
    }
}

// A name that goes into a shell command as it is.
static const char* linked_plain(const char* text)
{
    if (text[0] == '\0' || text[0] == '-' || strspn(text, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._/,~^@+:=%-") != strlen(text))
    {
        linked_die("not a plain name: '%s'", text);
    }
    return text;
}

// The first line that a command prints; an empty text where it fails.
static char* linked_ask(const char* command)
{
    char text[4096] = "";
    FILE* pipe = popen(command, "r");
    const bool read = pipe != NULL && fgets(text, sizeof(text), pipe) != NULL;
    text[strcspn(text, "\n")] = '\0';
    const bool answered = pipe != NULL && pclose(pipe) == 0 && read;
    return linked_text("%s", answered ? text : "");
}

static char* linked_hash(const char* path)
{
    char* result = linked_ask(linked_text("sha256sum < '%s' | cut -c1-64", linked_plain(path)));
    linked_expect(strlen(result) == 64, "hashing a file");
    return result;
}

// ---------------------------------------------------------------------------
// The packages
// ---------------------------------------------------------------------------

static int linked_prepare(const char* directory, const char* lock)
{
    char line[1024];
    char snapshot[512] = "";
    FILE* file = fopen(lock, "r");
    linked_expect(file != NULL, "opening the lock file");
    linked_expect(linked_shell(linked_text("test ! -e '%s/root' && mkdir -p '%s/packages' '%s/root.new'", linked_plain(directory), directory, directory)) == 0, "making the folders (is there a root already?)");
    uint32_t count = 0;
    while (fgets(line, sizeof(line), file) != NULL)
    {
        char name[128];
        char version[128];
        char hash[65];
        char path[512];
        unsigned long long bytes = 0;
        if (sscanf(line, "snapshot %511s", snapshot) == 1)
        {
            linked_plain(snapshot);
        }
        else if (sscanf(line, "package %127s %127s %llu %64s %511s", name, version, &bytes, hash, path) == 5)
        {
            const char* kept = linked_text("%s/packages/%s.deb", directory, linked_plain(name));
            linked_plain(hash);
            linked_plain(path);
            // What has the wrong hash is never unpacked, and nothing of a package is run: its scripts stay in the archive.
            const int status = linked_shell(linked_text("{ [ -e '%s' ] || curl -sSfL --retry 4 -o '%s' '%s%s'; } && echo '%s  %s' | sha256sum -c --quiet && data=$(ar t '%s' | grep '^data.tar') && "
                                                        "ar p '%s' \"$data\" | tar -x $(case \"$data\" in *.zst) echo --zstd ;; *.xz) echo -J ;; *.gz) echo -z ;; esac) --no-same-owner --no-same-permissions -C '%s/root.new'",
                                                        kept, kept, snapshot, path, hash, kept, kept, kept, directory));
            linked_expect(status == 0, name);
            count += 1;
        }
        else if (line[0] != '#' && line[0] != '\n')
        {
            linked_die("the lock file has a line that isn't understood: %s", line);
        }
    }
    fclose(file);
    linked_expect(count != 0 && linked_shell(linked_text("mv '%s/root.new' '%s/root'", directory, directory)) == 0, "finishing the root");
    printf("check-linked: %u packages in %s/root\n", count, directory);
    return 0;
}

// ---------------------------------------------------------------------------
// The names of an ELF file
// ---------------------------------------------------------------------------

typedef struct LinkedName LinkedName;
struct LinkedName
{
    const char* text; // with its version, NAME@VERSION or NAME@@VERSION
    bool weak;
};

typedef struct LinkedNames LinkedNames;
struct LinkedNames
{
    LinkedName* items;
    size_t count;
    size_t capacity;
};

// What the loader reads of a file: its own name, the libraries that it needs, and its dynamic names.
typedef struct LinkedFile LinkedFile;
struct LinkedFile
{
    const char* soname;
    LinkedNames needed;
    LinkedNames exported;
    LinkedNames undefined;
    bool valid;
};

static void linked_add(LinkedNames* names, const char* text, bool weak)
{
    names->items = linked_grow(names->items, &names->capacity, names->count, sizeof(names->items[0]));
    names->items[names->count] = (LinkedName){ .text = text, .weak = weak };
    names->count += 1;
}

static int linked_compare(const void* a, const void* b)
{
    return strcmp(((const LinkedName*)a)->text, ((const LinkedName*)b)->text);
}

static void linked_sort(LinkedNames* names)
{
    if (names->count != 0)
    {
        qsort(names->items, names->count, sizeof(names->items[0]), linked_compare);
    }
}

static const LinkedName* linked_find(const LinkedNames* names, const char* text)
{
    const LinkedName key = { .text = text };
    return names->count != 0 ? bsearch(&key, names->items, names->count, sizeof(names->items[0]), linked_compare) : NULL;
}

// A part of a file's bytes, NULL where it doesn't have it.
static const char* linked_part(const char* bytes, uint64_t size, uint64_t offset, uint64_t length)
{
    return offset <= size && length <= size - offset ? bytes + offset : NULL;
}

// Reads a file that isn't trusted: everything is looked at within its bounds. The mapping stays, for the names point into it.
static LinkedFile linked_read(const char* path)
{
    LinkedFile result = { 0 };
    struct stat status = { 0 };
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    const char* bytes = file >= 0 && fstat(file, &status) == 0 && status.st_size >= (off_t)sizeof(Elf64_Ehdr) ? mmap(NULL, (size_t)status.st_size, PROT_READ, MAP_PRIVATE, file, 0) : MAP_FAILED;
    if (file >= 0)
    {
        close(file);
    }
    const uint64_t size = (uint64_t)status.st_size;
    Elf64_Ehdr header = { 0 };
    if (bytes != MAP_FAILED)
    {
        memcpy(&header, bytes, sizeof(header));
    }
    const uint64_t count = header.e_shnum;
    const Elf64_Shdr* sections = bytes != MAP_FAILED && memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shoff % 8 == 0
                                   ? (const Elf64_Shdr*)(const void*)linked_part(bytes, size, header.e_shoff, count * sizeof(Elf64_Shdr))
                                   : NULL;
    const Elf64_Shdr* symbols = NULL;
    const Elf64_Shdr* versions = NULL;
    const Elf64_Shdr* needs = NULL;
    const Elf64_Shdr* definitions = NULL;
    const Elf64_Shdr* dynamic = NULL;
    for (uint64_t i = 0; sections != NULL && i < count; i += 1)
    {
        const Elf64_Shdr* section = &sections[i];
        symbols = section->sh_type == SHT_DYNSYM ? section : symbols;
        versions = section->sh_type == SHT_GNU_versym ? section : versions;
        needs = section->sh_type == SHT_GNU_verneed ? section : needs;
        definitions = section->sh_type == SHT_GNU_verdef ? section : definitions;
        dynamic = section->sh_type == SHT_DYNAMIC ? section : dynamic;
    }
    const Elf64_Shdr* strings_section = symbols != NULL && symbols->sh_link < count ? &sections[symbols->sh_link] : NULL;
    const char* strings = strings_section != NULL ? linked_part(bytes, size, strings_section->sh_offset, strings_section->sh_size) : NULL;
    const uint64_t strings_size = strings != NULL && strings_section->sh_size != 0 && strings[strings_section->sh_size - 1] == '\0' ? strings_section->sh_size : 0;
    const Elf64_Sym* table = strings_size != 0 ? (const Elf64_Sym*)(const void*)linked_part(bytes, size, symbols->sh_offset, symbols->sh_size) : NULL;
    static const char* names[32768];
    memset(names, 0, sizeof(names));
    const char* need = needs != NULL ? linked_part(bytes, size, needs->sh_offset, needs->sh_size) : NULL;
    for (uint64_t at = 0, i = 0; need != NULL && i < needs->sh_info && at + sizeof(Elf64_Verneed) <= needs->sh_size; i += 1)
    {
        Elf64_Verneed one;
        memcpy(&one, need + at, sizeof(one));
        for (uint64_t part = at + one.vn_aux, k = 0; k < one.vn_cnt && part + sizeof(Elf64_Vernaux) <= needs->sh_size; k += 1)
        {
            Elf64_Vernaux version;
            memcpy(&version, need + part, sizeof(version));
            names[version.vna_other & 0x7fff] = version.vna_name < strings_size ? strings + version.vna_name : NULL;
            part += version.vna_next;
        }
        at += one.vn_next;
    }
    const char* definition = definitions != NULL ? linked_part(bytes, size, definitions->sh_offset, definitions->sh_size) : NULL;
    for (uint64_t at = 0, i = 0; definition != NULL && i < definitions->sh_info && at + sizeof(Elf64_Verdef) <= definitions->sh_size; i += 1)
    {
        Elf64_Verdef one;
        Elf64_Verdaux name = { 0 };
        memcpy(&one, definition + at, sizeof(one));
        if (at + one.vd_aux + sizeof(name) <= definitions->sh_size)
        {
            memcpy(&name, definition + at + one.vd_aux, sizeof(name));
        }
        // The first is the file's own, whose names have no version.
        names[one.vd_ndx & 0x7fff] = (one.vd_flags & VER_FLG_BASE) == 0 && name.vda_name < strings_size ? strings + name.vda_name : NULL;
        at += one.vd_next;
    }
    const uint64_t symbol_count = table != NULL ? symbols->sh_size / sizeof(Elf64_Sym) : 0;
    const char* version_bytes = versions != NULL && versions->sh_size >= symbol_count * sizeof(Elf64_Half) ? linked_part(bytes, size, versions->sh_offset, versions->sh_size) : NULL;
    for (uint64_t i = 1; i < symbol_count; i += 1)
    {
        const Elf64_Sym* symbol = &table[i];
        Elf64_Half index = VER_NDX_GLOBAL;
        if (version_bytes != NULL)
        {
            memcpy(&index, version_bytes + i * sizeof(index), sizeof(index));
        }
        const char* version = names[index & 0x7fff];
        const uint8_t binding = ELF64_ST_BIND(symbol->st_info);
        const uint8_t visibility = ELF64_ST_VISIBILITY(symbol->st_other);
        const char* text = symbol->st_name < strings_size ? strings + symbol->st_name : "";
        const bool defined = symbol->st_shndx != SHN_UNDEF;
        // GNU ld and buster-ld also write a name for each version, which has the version's own text.
        const bool versions_own = defined && symbol->st_shndx == SHN_ABS && version != NULL && strcmp(version, text) == 0;
        if (binding != STB_LOCAL && text[0] != '\0' && !versions_own && (!defined || (visibility != STV_HIDDEN && visibility != STV_INTERNAL)))
        {
            const char* full = version == NULL ? text : linked_text("%s%s%s", text, defined && (index & 0x8000) == 0 ? "@@" : "@", version);
            linked_add(defined ? &result.exported : &result.undefined, full, binding == STB_WEAK);
        }
    }
    const Elf64_Dyn* entries = dynamic != NULL ? (const Elf64_Dyn*)(const void*)linked_part(bytes, size, dynamic->sh_offset, dynamic->sh_size) : NULL;
    for (uint64_t i = 0; entries != NULL && i < dynamic->sh_size / sizeof(Elf64_Dyn) && entries[i].d_tag != DT_NULL; i += 1)
    {
        const char* text = entries[i].d_un.d_val < strings_size ? strings + entries[i].d_un.d_val : "";
        result.soname = entries[i].d_tag == DT_SONAME ? text : result.soname;
        if (entries[i].d_tag == DT_NEEDED)
        {
            linked_add(&result.needed, text, false);
        }
    }
    result.valid = table != NULL && entries != NULL;
    linked_sort(&result.needed);
    linked_sort(&result.exported);
    linked_sort(&result.undefined);
    return result;
}

// The same names as text, to be kept without the output: a line each.
static void linked_keep(const LinkedFile* file, const char* path)
{
    FILE* out = fopen(path, "w");
    linked_expect(out != NULL, "writing the names");
    const LinkedNames* const lists[] = { &file->needed, &file->exported, &file->undefined };
    static const char* const words[] = { "needed", "exported", "undefined" };
    for (uint32_t l = 0; l < 3; l += 1)
    {
        for (size_t i = 0; i < lists[l]->count; i += 1)
        {
            fprintf(out, "%s %s %s\n", words[l], lists[l]->items[i].weak ? "weak" : "strong", lists[l]->items[i].text);
        }
    }
    linked_expect(fprintf(out, "end\n") > 0 && fclose(out) == 0, "writing the names");
}

static LinkedFile linked_kept(const char* path)
{
    LinkedFile result = { 0 };
    char* line = NULL;
    size_t room = 0;
    FILE* in = fopen(path, "r");
    while (in != NULL && getline(&line, &room, in) > 0)
    {
        line[strcspn(line, "\n")] = '\0';
        char* strength = strchr(line, ' ');
        char* name = strength != NULL ? strchr(strength + 1, ' ') : NULL;
        result.valid = strcmp(line, "end") == 0;
        if (name != NULL)
        {
            LinkedNames* names = line[0] == 'n' ? &result.needed : line[0] == 'e' ? &result.exported : &result.undefined;
            linked_add(names, linked_text("%s", name + 1), strncmp(strength + 1, "weak ", 5) == 0);
        }
    }
    if (in != NULL)
    {
        fclose(in);
    }
    free(line);
    return result;
}

// ---------------------------------------------------------------------------
// The checks
// ---------------------------------------------------------------------------

typedef struct Linked Linked;
struct Linked
{
    const char* directory;
    const char* folder;
    const char* name; // the link's, without -release or -debug
    const char* output;
    const char* linker;
    char** options;
    const char* learned; // DIR/links/NAME
    const char* work;    // for this check alone
    const char* hash;
    uint32_t failures;
};

__attribute__((format(printf, 4, 5))) static void linked_say(Linked* linked, const char* what, bool right, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    printf("%s %s: ", right ? "pass" : "FAIL", what);
    vprintf(format, arguments);
    printf("\n");
    va_end(arguments);
    linked->failures += right ? 0 : 1;
}

// The linker's command: `response` is @rsp, or another file's.
static LinkedWords linked_command(const Linked* linked, const char* response, const char* output)
{
    LinkedWords result = { 0 };
    linked_word(&result, linked->linker);
    linked_word(&result, response);
    linked_word(&result, "-o");
    linked_word(&result, output);
    for (char** option = linked->options; *option != NULL; option += 1)
    {
        linked_word(&result, *option);
    }
    return result;
}

// What is learned of a link once: the files that it loads, as buster-ld names them, with the hash of that output, and lld's
// dynamic names. A changed linker or input gets a folder of its own.
static void linked_learn(Linked* linked)
{
    const char* key = linked_ask(linked_text("{ sha256sum '%s/buster-ld' '%s/ld.lld'; cd '%s' && find . -printf '%%p %%s %%T@ %%l\\n' | LC_ALL=C sort; } | sha256sum | cut -c1-16", linked_plain(linked->directory), linked->directory,
                                             linked_plain(linked->folder)));
    linked_expect(strlen(key) == 16, "naming what is learned");
    linked->learned = linked_text("%s/links/%s-%s", linked->directory, strrchr(linked->folder, '/') + 1, key);
    if (access(linked_text("%s/done", linked->learned), F_OK) != 0)
    {
        const char* made = linked_text("%s.%ld", linked->learned, (long)getpid());
        linked_expect(linked_shell(linked_text("mkdir -p '%s' && rm -rf '%s'", made, linked->learned)) == 0, "making a folder");
        const char* output = linked_text("%s/output", made);
        LinkedWords words = { 0 };
        linked_word(&words, linked_text("%s/buster-ld", linked->directory));
        linked_word(&words, "@rsp");
        linked_word(&words, "--trace");
        linked_word(&words, "-o");
        linked_word(&words, output);
        linked_expect(linked_run(&words, linked->folder, linked_text("%s/trace", made), NULL) == 0, "buster-ld's link with --trace");
        linked_expect(linked_shell(linked_text("sha256sum < '%s' | cut -c1-64 > '%s/traced'", output, made)) == 0, "hashing buster-ld's output");
        unlink(output);
        words = (LinkedWords){ 0 };
        linked_word(&words, linked_text("%s/ld.lld", linked->directory));
        linked_word(&words, "@rsp");
        linked_word(&words, "-o");
        linked_word(&words, output);
        linked_expect(linked_run(&words, linked->folder, NULL, linked_text("%s/lld.log", made)) == 0, "lld's link");
        const LinkedFile names = linked_read(output);
        linked_expect(names.valid, "reading lld's names");
        linked_keep(&names, linked_text("%s/names", made));
        unlink(output);
        linked_expect(linked_shell(linked_text("touch '%s/done' && mv '%s' '%s'", made, made, linked->learned)) == 0, "keeping what was learned");
    }
}

// Whether the response file strips the output; then one without that is written to `path`.
static bool linked_unstripped(const Linked* linked, const char* path)
{
    char* line = NULL;
    size_t room = 0;
    bool result = false;
    FILE* in = fopen(linked_text("%s/rsp", linked->folder), "r");
    FILE* out = fopen(path, "w");
    linked_expect(in != NULL && out != NULL, "reading the response file");
    while (getline(&line, &room, in) > 0)
    {
        const bool strips = strcmp(line, "-s\n") == 0 || strcmp(line, "--strip-all\n") == 0 || strcmp(line, "-s") == 0 || strcmp(line, "--strip-all") == 0;
        result = result || strips;
        if (!strips)
        {
            fputs(line, out);
        }
    }
    fclose(in);
    linked_expect(fclose(out) == 0, "writing a response file");
    free(line);
    return result;
}

static void linked_check_fields(Linked* linked)
{
    const char* base = strrchr(linked->linker, '/') + 1;
    const bool ours = strcmp(linked_hash(linked->linker), linked_hash(linked_text("%s/buster-ld", linked->directory))) == 0;
    const char* traced = linked_ask(linked_text("cat '%s/traced'", linked->learned));
    // The link that named the files is this one only if it wrote the same bytes.
    const bool same = !ours || strcmp(traced, linked->hash) == 0;
    const char* response = linked_text("%s/unstripped", linked->work);
    const char* twin = linked_text("%s/twin/output", linked->work);
    const bool strips = linked_unstripped(linked, response);
    bool made = true;
    LinkedWords words = { 0 };
    linked_word(&words, linked_text("%s/compiler", linked->directory));
    linked_word(&words, "test-foreign-corpus");
    linked_word(&words, "--output");
    linked_word(&words, linked->folder);
    linked_word(&words, linked->output);
    linked_word(&words, linked_text("%s/trace", linked->learned));
    // lld and the linkers made from it.
    if (strstr(base, "lld") != NULL || strcmp(base, "auld") == 0 || strcmp(base, "bald") == 0)
    {
        linked_word(&words, "--redirects");
    }
    if (strips)
    {
        const LinkedWords command = linked_command(linked, linked_text("@%s", response), twin);
        made = linked_run(&command, linked->folder, NULL, linked_text("%s/twin.log", linked->work)) == 0;
        linked_word(&words, "--twin");
        linked_word(&words, twin);
    }
    const char* log = linked_text("%s/fields.log", linked->work);
    const int status = made ? linked_run(&words, NULL, log, NULL) : 1;
    const char* line = linked_ask(linked_text("grep -m 1 'contents:' '%s' | sed 's/^ *[^:]*: //; s/ (\\([0-9]* debug sections with [0-9]* fields\\), .*skipped/, \\1, skipped/; s/ (.*skipped/, skipped/; s/)$//'", log));
    linked_say(linked, "fields", status == 0 && same && made, "%s%s%s", line, strips ? "; without -s the same program" : "", !same ? "; buster-ld wrote other bytes with --trace" : !made ? "; no link without -s" : "");
    if (status != 0)
    {
        (void)linked_shell(linked_text("tail -n 5 '%s'", log));
    }
    unlink(twin);
}

static void linked_check_names(Linked* linked, const LinkedFile* file)
{
    const LinkedFile lld = linked_kept(linked_text("%s/names", linked->learned));
    bool needed = lld.valid && file->valid && lld.needed.count == file->needed.count;
    for (size_t i = 0; needed && i < lld.needed.count; i += 1)
    {
        needed = linked_find(&file->needed, lld.needed.items[i].text) != NULL;
    }
    size_t left = 0;
    const char* first = "";
    for (size_t i = 0; i < lld.exported.count; i += 1)
    {
        const bool there = linked_find(&file->exported, lld.exported.items[i].text) != NULL;
        first = !there && left == 0 ? lld.exported.items[i].text : first;
        left += there ? 0 : 1;
    }
    size_t more = 0;
    for (size_t i = 0; i < file->exported.count; i += 1)
    {
        more += linked_find(&lld.exported, file->exported.items[i].text) == NULL ? 1 : 0;
    }
    // An undefined name that isn't there is no fault: a linker may drop a weak one, relax a call of __tls_get_addr, or collect
    // what used it. Whether a reference reaches its name is for the fields' check.
    size_t lost = 0;
    for (size_t i = 0; i < lld.undefined.count; i += 1)
    {
        lost += linked_find(&file->undefined, lld.undefined.items[i].text) != NULL ? 0 : 1;
    }
    linked_say(linked, "names", needed && left <= lld.exported.count / BUSTER_LINKED_NAMES_LEFT, "%zu libraries%s, %zu names exported beside lld's %zu (%zu missing%s%s, %zu more), %zu undefined beside its %zu (%zu missing)", file->needed.count,
               needed ? "" : " (other ones than lld's)", file->exported.count, lld.exported.count, left, left != 0 ? ", first " : "", first, more, file->undefined.count, lld.undefined.count, lost);
}

static LinkedWords linked_sandbox(const Linked* linked, uint32_t seconds)
{
    LinkedWords result = { 0 };
    linked_word(&result, linked_text("%s/sandbox", linked->directory));
    linked_word(&result, "--seconds");
    linked_word(&result, linked_text("%u", seconds));
    linked_word(&result, "--memory");
    linked_word(&result, linked_text("%ld", sysconf(_SC_PHYS_PAGES) / (1l << 20) * sysconf(_SC_PAGESIZE)));
    linked_word(&result, "--file");
    linked_word(&result, "65536");
    return result;
}

static void linked_check_isolated(Linked* linked)
{
    const char* made = linked_text("%s/isolated", linked->work);
    LinkedWords words = linked_sandbox(linked, 100);
    char* const paths = linked_ask(linked_text("{ echo '%s'; ldd '%s' 2> /dev/null | grep -o '/[^ ]*'; } | sort -u | tr '\\n' ' '", linked_plain(linked->linker), linked->linker));
    char* rest = NULL;
    for (char* path = strtok_r(paths, " ", &rest); path != NULL; path = strtok_r(NULL, " ", &rest))
    {
        linked_word(&words, "--read");
        linked_word(&words, path);
    }
    linked_word(&words, "--read");
    linked_word(&words, linked->folder);
    linked_word(&words, "--write");
    linked_word(&words, linked_text("%s:/made", made));
    linked_word(&words, "--folder");
    linked_word(&words, linked->folder);
    linked_word(&words, "--");
    const LinkedWords command = linked_command(linked, "@rsp", linked_text("/made/%s", strrchr(linked->output, '/') + 1));
    for (uint32_t i = 0; i < command.count; i += 1)
    {
        linked_word(&words, command.items[i]);
    }
    const char* log = linked_text("%s/isolated.log", linked->work);
    const char* output = linked_text("%s/%s", made, strrchr(linked->output, '/') + 1);
    const int status = linked_run(&words, NULL, NULL, log);
    const bool same = status == 0 && strcmp(linked_hash(output), linked->hash) == 0;
    linked_say(linked, "isolated", same, "%s", same ? "the same bytes" : status == 0 ? "other bytes than those given" : linked_ask(linked_text("tail -n 1 '%s'", log)));
    unlink(output);
}

// What a linked program is asked to do. A library is loaded by this program itself, in the sandbox.
typedef struct LinkedProgram LinkedProgram;
struct LinkedProgram
{
    const char* name;
    bool library;
    const char* start[6]; // the arguments with which it starts and ends at once
    const char* started;  // what it prints then
    const char* source;   // a file for its work
    const char* work[10];
    const char* worked;
};

static const LinkedProgram linked_programs[] = {
    {
        .name = "clang",
        .start = { "--version" },
        .started = "clang version 21.1",
        .source = "int next(int value)\n{\n    return value + 1;\n}\n",
        .work = { "-x", "c", "-O2", "-S", "-o", "-", "/work/source" },
        .worked = "leal\t1(%rdi), %eax",
    },
    {
        .name = "godot",
        .start = { "--headless", "--version" },
        .started = "4.6",
        .source = "extends SceneTree\nfunc _init():\n\tprint(\"it is \", 6 * 7)\n\tquit()\n",
        .work = { "--headless", "--script", "/work/source.gd" },
        .worked = "it is 42",
    },
    { .name = "blender", .start = { "--background", "--version" }, .started = "Blender 5" },
    { .name = "clickhouse", .start = { "local", "--version" }, .started = "26.1", .work = { "local", "--query", "select sum(number), count() from numbers(1000)" }, .worked = "499500\t1000" },
    { .name = "firefox", .library = true },
    { .name = "libmergedlo.so", .library = true },
    { .name = "pytorch", .library = true, .work = { "_ZN2at15get_num_threadsEv" }, .worked = "answers" },
    { .name = "tensorflow", .library = true, .work = { "TF_Version" }, .worked = "2.21" },
};

// Whether a library of this name belongs to the C or C++ library: those come from the packages, as they have to fit the
// loader.
static bool linked_runtime(const char* soname)
{
    static const char* const names[] = { "ld-linux", "libc.so", "libm.so", "libdl.so", "librt.so", "libpthread.so", "libresolv.so", "libutil.so", "libanl.so", "libmvec.so", "libnss_", "libgcc_s", "libstdc++" };
    bool result = false;
    for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        result = result || strncmp(soname, names[i], strlen(names[i])) == 0;
    }
    return result;
}

// The libraries that a program may load: those of the link's folder first, then the packages'.
typedef struct LinkedLibrary LinkedLibrary;
struct LinkedLibrary
{
    const char* soname;
    const char* path;
    bool own;
    bool loaded;
};

static LinkedLibrary* linked_libraries;
static size_t linked_library_count;
static size_t linked_library_room;
static bool linked_libraries_own;

static int linked_library(const char* path, const struct stat* status, int kind, struct FTW* walk)
{
    const char* name = path + walk->base;
    char magic[4] = "";
    const int file = (kind == FTW_F || kind == FTW_SL) && strstr(name, ".so") != NULL ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    (void)status;
    if (file >= 0 && read(file, magic, sizeof(magic)) == sizeof(magic) && memcmp(magic, ELFMAG, SELFMAG) == 0)
    {
        const LinkedFile library = linked_read(path);
        const char* soname = library.soname != NULL ? library.soname : name;
        if (!linked_libraries_own || !linked_runtime(soname))
        {
            linked_libraries = linked_grow(linked_libraries, &linked_library_room, linked_library_count, sizeof(linked_libraries[0]));
            linked_libraries[linked_library_count] = (LinkedLibrary){ .soname = linked_text("%s", soname), .path = linked_text("%s", path), .own = linked_libraries_own };
            linked_library_count += 1;
        }
    }
    if (file >= 0)
    {
        close(file);
    }
    return 0;
}

// Links of the folder's libraries by their names go to `own`, and a library with stand-ins to `stand/in.so`: for what the
// output, or a library that comes with it, takes from a program or a library that the suite doesn't have. Each stands for a
// function that returns 0, but for allocators, and flags and tables, which are zeros. Returns how many there are.
static size_t linked_stand_ins(const Linked* linked, const LinkedFile* output)
{
    linked_libraries_own = true;
    linked_expect(nftw(linked->folder, linked_library, 32, FTW_PHYS) == 0, "reading the folder's libraries");
    linked_libraries_own = false;
    linked_expect(nftw(linked_text("%s/root", linked->directory), linked_library, 32, FTW_PHYS) == 0, "reading the packages' libraries");
    for (size_t i = 0; i < linked_library_count; i += 1)
    {
        if (linked_libraries[i].own)
        {
            (void)!symlink(linked_text("/link%s", linked_libraries[i].path + strlen(linked->folder)), linked_text("%s/own/%s", linked->work, linked_libraries[i].soname));
        }
    }
    LinkedNames wanted = output->needed;
    LinkedNames defined = { 0 };
    LinkedNames missing = { 0 };
    LinkedNames absent = { 0 };
    for (size_t i = 0; i < output->exported.count; i += 1)
    {
        linked_add(&defined, output->exported.items[i].text, false);
    }
    for (size_t i = 0; i < output->undefined.count; i += 1)
    {
        linked_add(&missing, output->undefined.items[i].text, false);
    }
    for (size_t w = 0; w < wanted.count; w += 1)
    {
        bool found = false;
        for (size_t i = 0; !found && i < linked_library_count; i += 1)
        {
            LinkedLibrary* library = &linked_libraries[i];
            found = strcmp(library->soname, wanted.items[w].text) == 0;
            if (found && !library->loaded)
            {
                library->loaded = true;
                const LinkedFile file = linked_read(library->path);
                for (size_t k = 0; k < file.needed.count; k += 1)
                {
                    linked_add(&wanted, file.needed.items[k].text, false);
                }
                for (size_t k = 0; k < file.exported.count; k += 1)
                {
                    linked_add(&defined, file.exported.items[k].text, false);
                }
                for (size_t k = 0; k < file.undefined.count; k += 1)
                {
                    if (!file.undefined.items[k].weak)
                    {
                        linked_add(&missing, file.undefined.items[k].text, false);
                    }
                }
            }
        }
        if (!found)
        {
            linked_add(&absent, wanted.items[w].text, false);
        }
    }
    // By their names without versions.
    for (size_t i = 0; i < defined.count; i += 1)
    {
        defined.items[i].text = linked_text("%.*s", (int)strcspn(defined.items[i].text, "@"), defined.items[i].text);
    }
    for (size_t i = 0; i < missing.count; i += 1)
    {
        missing.items[i].text = linked_text("%.*s", (int)strcspn(missing.items[i].text, "@"), missing.items[i].text);
    }
    linked_sort(&defined);
    linked_sort(&missing);
    linked_sort(&absent);
    static const char* const optional[] = { "__gmon_start__", "_ITM_", "ZSTD_trace", "__lsan_", "__cxa_thread_atexit_impl", "__pthread_key_create" };
    static const char* const allocators[][2] = { { "moz_xmalloc", "malloc" }, { "moz_xcalloc", "calloc" }, { "moz_xrealloc", "realloc" }, { "moz_xmemalign", "memalign" }, { "moz_xstrdup", "strdup" } };
    const char* source = linked_text("%s/stand/in.s", linked->work);
    FILE* file = fopen(source, "w");
    linked_expect(file != NULL, "writing the stand-ins");
    fprintf(file, ".section .note.GNU-stack,\"\",@progbits\n.text\n");
    size_t result = 0;
    for (size_t i = 0; i < missing.count; i += 1)
    {
        const char* text = missing.items[i].text;
        const size_t length = strlen(text);
        bool skipped = (i != 0 && strcmp(text, missing.items[i - 1].text) == 0) || linked_find(&defined, text) != NULL || strspn(text, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_$.") != length;
        const char* allocator = NULL;
        for (uint32_t k = 0; k < sizeof(optional) / sizeof(optional[0]); k += 1)
        {
            skipped = skipped || strncmp(text, optional[k], strlen(optional[k])) == 0;
        }
        for (uint32_t k = 0; k < sizeof(allocators) / sizeof(allocators[0]); k += 1)
        {
            allocator = strcmp(text, allocators[k][0]) == 0 ? allocators[k][1] : allocator;
        }
        const bool data = (length > 9 && strcmp(text + length - 9, "_enabledE") == 0) || strncmp(text, "icudt", 5) == 0;
        if (!skipped)
        {
            fprintf(file, allocator != NULL ? ".globl %s\n%s:\njmp %s@PLT\n" : data ? ".pushsection .bss\n.globl %s\n%s:\n.skip 64\n.popsection\n%.0s" : ".globl %s\n%s:\nxor %%eax,%%eax\nret\n%.0s", text, text,
                    allocator != NULL ? allocator : "");
            result += 1;
        }
    }
    linked_expect(fclose(file) == 0, "writing the stand-ins");
    // An empty library for each one that nobody has.
    linked_expect(linked_shell(linked_text("cd '%s/stand' && clang -shared -nostdlib in.s -o in.so && echo > none.s", linked->work)) == 0, "making the stand-ins");
    for (size_t i = 0; i < absent.count; i += 1)
    {
        const char* name = linked_plain(absent.items[i].text);
        linked_expect(strchr(name, '/') == NULL && linked_shell(linked_text("cd '%s/stand' && { [ -e '%s' ] || clang -shared -nostdlib -Wl,-soname,'%s' none.s -o '%s'; }", linked->work, name, name, name)) == 0, "making an empty library");
    }
    return result;
}

static bool linked_prints(const char* path, const char* text)
{
    char* line = NULL;
    size_t room = 0;
    bool result = false;
    FILE* file = fopen(path, "r");
    while (file != NULL && !result && getline(&line, &room, file) > 0)
    {
        result = strstr(line, text) != NULL;
    }
    if (file != NULL)
    {
        fclose(file);
    }
    free(line);
    return result;
}

static void linked_check_program(Linked* linked, const LinkedFile* file)
{
    const LinkedProgram* program = NULL;
    for (uint32_t i = 0; i < sizeof(linked_programs) / sizeof(linked_programs[0]); i += 1)
    {
        program = strcmp(linked_programs[i].name, linked->name) == 0 ? &linked_programs[i] : program;
    }
    if (program == NULL)
    {
        linked_say(linked, "starts", false, "nothing is known of how %s starts", linked->name);
    }
    else
    {
        const size_t stand_ins = linked_stand_ins(linked, file);
        // A file system may be mounted so that nothing on it runs: then a copy does.
        struct statvfs system;
        const bool copied = statvfs(linked->output, &system) == 0 && (system.f_flag & ST_NOEXEC) != 0;
        const char* runs = copied ? linked_text("%s/copy", linked->work) : linked->output;
        linked_expect(!copied || linked_shell(linked_text("cp '%s' '%s' && chmod 755 '%s'", linked_plain(linked->output), runs, runs)) == 0, "copying the output");
        if (program->source != NULL)
        {
            FILE* source = fopen(linked_text("%s/program/source%s", linked->work, strcmp(program->name, "godot") == 0 ? ".gd" : ""), "w");
            linked_expect(source != NULL && fputs(program->source, source) >= 0 && fclose(source) == 0, "writing a source");
        }
        char self[4096] = "";
        linked_expect(readlink("/proc/self/exe", self, sizeof(self) - 1) > 0, "finding this program");
        bool right = strcmp(linked_hash(runs), linked->hash) == 0;
        for (uint32_t step = 0; step < 2 && right; step += 1)
        {
            const char* const* arguments = step == 0 ? program->start : program->work;
            const char* expected = step == 0 ? (program->library ? "loaded" : program->started) : program->worked;
            if (expected != NULL)
            {
                LinkedWords words = linked_sandbox(linked, 60);
                const char* const paths[] = {
                    "--read", linked_text("%s/root/usr:/usr", linked->directory),      "--read",  linked_text("%s/root/usr/lib:/lib", linked->directory), "--read", linked_text("%s/root/usr/lib64:/lib64", linked->directory),
                    "--read", linked_text("%s/root/etc:/etc", linked->directory),      "--read",  linked_text("%s:/link", linked->folder),                "--read", linked_text("%s/own:/own", linked->work),
                    "--read", linked_text("%s/stand:/stand", linked->work),            "--read",  linked_text("%s:/program", runs),                       "--read", linked_text("%s:/check", self),
                    "--write", linked_text("%s/program:/work", linked->work),          "--folder", "/work",                                               "--set",  "LD_LIBRARY_PATH=/own:/stand",
                };
                for (uint32_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i += 1)
                {
                    linked_word(&words, paths[i]);
                }
                if (stand_ins != 0)
                {
                    linked_word(&words, "--set");
                    linked_word(&words, "LD_PRELOAD=/stand/in.so");
                }
                linked_word(&words, "--");
                linked_word(&words, program->library ? "/check" : "/program");
                if (program->library)
                {
                    linked_word(&words, "load");
                    linked_word(&words, "/program");
                }
                for (uint32_t i = 0; arguments[i] != NULL; i += 1)
                {
                    linked_word(&words, arguments[i]);
                }
                const char* out = linked_text("%s/%s.out", linked->work, step == 0 ? "start" : "work");
                const char* messages = linked_text("%s/%s.log", linked->work, step == 0 ? "start" : "work");
                const int status = linked_run(&words, NULL, out, messages);
                right = status == 0 && linked_prints(out, expected);
                const char* told = right ? (program->library && step == 0 ? "it loads with all of its names" : linked_text("it prints \"%s\"", expected)) : linked_ask(linked_text("cat '%s' '%s' | tail -n 1", out, messages));
                linked_say(linked, step == 0 ? "starts" : "works", right, "%s%s", told, right ? (stand_ins != 0 ? linked_text(", with %zu stand-ins for names that the suite doesn't have", stand_ins) : "") : linked_text(" (status %d)", status));
            }
            else
            {
                printf("none works: %s needs more than the suite has\n", program->name);
            }
        }
        // It ran read-only, and what ran has to be what was given.
        right = strcmp(linked_hash(runs), linked->hash) == 0 && strcmp(linked_hash(linked->output), linked->hash) == 0;
        if (!right)
        {
            linked_say(linked, "output", false, "its bytes changed");
        }
        if (copied)
        {
            unlink(runs);
        }
    }
}

static int linked_check(const char* directory, const char* folder, const char* output, char** command)
{
    Linked linked = {
        .directory = realpath(directory, NULL),
        .folder = realpath(folder, NULL),
        .output = realpath(output, NULL),
        // By the name that was given, as lld goes by it.
        .linker = command[0],
        .options = command + 1,
    };
    linked_expect(linked.directory != NULL && linked.folder != NULL && linked.output != NULL && linked.linker[0] == '/' && access(linked.linker, X_OK) == 0, "finding what was named");
    char* name = linked_text("%s", strrchr(linked.folder, '/') + 1);
    char* kind = strrchr(name, '-');
    if (kind != NULL && (strcmp(kind, "-release") == 0 || strcmp(kind, "-debug") == 0))
    {
        *kind = '\0';
    }
    linked.name = name;
    linked.work = linked_ask(linked_text("mkdir -p '%s/links' && mktemp -d '%s/work-XXXXXX'", linked_plain(linked.directory), linked.directory));
    linked_expect(linked.work[0] != '\0' && linked_shell(linked_text("cd '%s' && mkdir own stand program twin isolated", linked.work)) == 0, "making a folder");
    linked.hash = linked_hash(linked.output);
    const LinkedFile file = linked_read(linked.output);
    linked_learn(&linked);
    linked_check_fields(&linked);
    linked_check_names(&linked, &file);
    linked_check_isolated(&linked);
    linked_check_program(&linked, &file);
    printf("check-linked: %s by %s: %s\n", name, strrchr(linked.linker, '/') + 1, linked.failures == 0 ? "right" : linked_text("%u checks failed, see %s", linked.failures, linked.work));
    if (linked.failures == 0)
    {
        linked_expect(linked_shell(linked_text("rm -rf '%s'", linked.work)) == 0, "removing a folder");
    }
    return linked.failures == 0 ? 0 : 1;
}

// In the sandbox: loads a library with all of its names, and calls a function of it that takes nothing.
static int linked_load(const char* path, const char* function)
{
    void* library = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
    int result = library != NULL ? 0 : 1;
    if (library == NULL)
    {
        fprintf(stderr, "%s\n", dlerror());
    }
    else
    {
        puts("loaded");
        fflush(stdout);
    }
    void* address = library != NULL && function != NULL ? dlsym(library, function) : NULL;
    if (result == 0 && function != NULL && address == NULL)
    {
        fprintf(stderr, "%s\n", dlerror());
        result = 1;
    }
    else if (address != NULL && strcmp(function, "TF_Version") == 0)
    {
        const char* (*version)(void) = NULL;
        memcpy(&version, &address, sizeof(address));
        puts(version());
    }
    else if (address != NULL)
    {
        int (*answer)(void) = NULL;
        memcpy(&answer, &address, sizeof(address));
        const int value = answer();
        printf("answers %d\n", value);
        result = value > 0 ? 0 : 1;
    }
    fflush(stdout);
    // Without the library's own end, which may wait for what the sandbox doesn't have.
    _exit(result);
}

int main(int count, char** arguments)
{
    int result = 2;
    if (count == 4 && strcmp(arguments[1], "prepare") == 0)
    {
        result = linked_prepare(arguments[2], arguments[3]);
    }
    else if (count >= 6 && strcmp(arguments[1], "check") == 0)
    {
        result = linked_check(arguments[2], arguments[3], arguments[4], arguments + 5);
    }
    else if ((count == 3 || count == 4) && strcmp(arguments[1], "load") == 0)
    {
        result = linked_load(arguments[2], count == 4 ? arguments[3] : NULL);
    }
    else
    {
        fputs("usage: check-linked prepare DIR LOCK\n       check-linked check DIR FOLDER OUTPUT LINKER [OPTION...]\n", stderr);
    }
    return result;
}
