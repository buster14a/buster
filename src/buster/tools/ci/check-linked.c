// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Checks one output of a link of mold's benchmark suite, whichever linker made it (#6364, docs/commands/check-linked.md). It
// is the checker of `wf_bench --linker peers`:
//
//   check-linked prepare DIR LOCK                      fetches the packages of src/buster/tools/ci/linked-packages.lock into DIR/root
//   check-linked check DIR FOLDER OUTPUT LINKER [OPTION...]   0 if OUTPUT is right, 1 if not, 3 if it is right in part
//   check-linked lacks DIR FOLDER OUTPUT              what OUTPUT needs that neither FOLDER nor the packages have
//
// OUTPUT was made in FOLDER with `LINKER @rsp -o OUTPUT OPTION...`. DIR has `root` from the first step, and by name or as
// symbolic links `sandbox` (src/buster/tools/ci/sandbox.c), `compiler` (a build's, for test-foreign-corpus), `absent`
// (src/buster/tools/ci/linked-absent.lock) and the linker `ld.lld`. What is learned of a link once, for all of its
// outputs, stays in DIR/links/NAME, by the contents of the link's files, lld and the options.
//
// Checked are, each with a line of its own:
//   fields    its relocated fields, by test-foreign-corpus --output, for the files that this link of it loaded, as the linker says
//             itself, and which have to be lld's; and for a stripped output that -s changed nothing else;
//   names     beside lld's output, the libraries that it needs, the names that it exports with their versions, and the library that
//             each import comes from;
//   isolated  that the linker writes the same bytes with nothing there but the folder, itself and its libraries;
//   starts    that the program starts, or the library loads with all of its names. Nothing may be missing but what `absent` lists
//             for the link, which gets stand-ins: it is right in part then;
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
// Of the names that lld exports, how many another linker may leave out or have beside them: a copy of a COMDAT group that it keeps
// from another file brings other vague names with it.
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
    const char* library; // the one that an import's version is of, "-" for none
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

static void linked_add_from(LinkedNames* names, const char* text, bool weak, const char* library)
{
    names->items = linked_grow(names->items, &names->capacity, names->count, sizeof(names->items[0]));
    names->items[names->count] = (LinkedName){ .text = text, .library = library, .weak = weak };
    names->count += 1;
}

static void linked_add(LinkedNames* names, const char* text, bool weak)
{
    linked_add_from(names, text, weak, "-");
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
    static const char* libraries[32768];
    memset(names, 0, sizeof(names));
    memset(libraries, 0, sizeof(libraries));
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
            libraries[version.vna_other & 0x7fff] = one.vn_file < strings_size ? strings + one.vn_file : NULL;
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
            const char* library = defined ? NULL : libraries[index & 0x7fff];
            linked_add_from(defined ? &result.exported : &result.undefined, full, binding == STB_WEAK, library != NULL ? library : "-");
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
            fprintf(out, "%s %s %s %s\n", words[l], lists[l]->items[i].weak ? "weak" : "strong", lists[l]->items[i].library, lists[l]->items[i].text);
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
        char* library = strength != NULL ? strchr(strength + 1, ' ') : NULL;
        char* name = library != NULL ? strchr(library + 1, ' ') : NULL;
        result.valid = strcmp(line, "end") == 0;
        if (name != NULL)
        {
            LinkedNames* names = line[0] == 'n' ? &result.needed : line[0] == 'e' ? &result.exported : &result.undefined;
            linked_add_from(names, linked_text("%s", name + 1), strncmp(strength + 1, "weak ", 5) == 0, linked_text("%.*s", (int)(name - library - 1), library + 1));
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
    const char* named;   // the link's folder with a name of its own for each member of an archive
    const char* line;    // a response file with the link's whole line, its own and the options
    const char* work;    // for this check alone
    const char* hash;
    uint32_t failures;
    bool part; // whether it only starts with stand-ins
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

// The options of a linker for itself alone, which say nothing of the output: lld's link goes without them.
static bool linked_own_option(const char* option)
{
    return strcmp(option, "--no-incremental") == 0 || strncmp(option, "--cache=", 8) == 0;
}

// Writes the link's line, the response file's and then the options, a word on each line, but for those that strip the output where
// `strips` isn't null, which then says whether there was one. Returns the file.
static const char* linked_line(const Linked* linked, const char* name, bool own, bool* strips)
{
    const char* path = linked_text("%s/%s", linked->work, name);
    char* line = NULL;
    size_t room = 0;
    FILE* in = fopen(linked_text("%s/rsp", linked->folder), "r");
    FILE* out = fopen(path, "w");
    linked_expect(in != NULL && out != NULL, "reading the response file");
    if (strips != NULL)
    {
        *strips = false;
    }
    char** option = linked->options;
    for (bool more = true; more;)
    {
        const bool file = in != NULL && getline(&line, &room, in) > 0;
        if (!file && in != NULL)
        {
            fclose(in);
            in = NULL;
        }
        const char* word = file ? line : *option;
        more = word != NULL;
        const size_t length = more ? strcspn(word, "\n") : 0;
        const bool strip = (length == 2 && strncmp(word, "-s", 2) == 0) || (length == 11 && strncmp(word, "--strip-all", 11) == 0);
        const bool left = (strip && strips != NULL) || (!file && more && !own && linked_own_option(word));
        if (strip && strips != NULL)
        {
            *strips = true;
        }
        if (!file && more)
        {
            if (word[0] == '@' || word[length] != '\0')
            {
                linked_die("an option that isn't understood: %s", word);
            }
            option += 1;
        }
        if (more && !left)
        {
            fprintf(out, "%.*s\n", (int)length, word);
        }
    }
    linked_expect(fclose(out) == 0, "writing a response file");
    free(line);
    return path;
}

// The folder's files for the key of what is learned: regular ones, and links by what they lead to.
static FILE* linked_listed;

static int linked_list(const char* path, const struct stat* status, int kind, struct FTW* walk)
{
    struct stat target;
    (void)status;
    (void)walk;
    const bool there = stat(path, &target) == 0;
    if (kind == FTW_DNR || kind == FTW_NS || !there)
    {
        linked_die("can't read %s: %s", path, strerror(errno));
    }
    if (kind == FTW_SL && S_ISDIR(target.st_mode))
    {
        linked_die("%s leads to another folder, whose files aren't looked at", path);
    }
    if (S_ISREG(target.st_mode))
    {
        fwrite(path, strlen(path) + 1, 1, linked_listed);
    }
    return 0;
}

// The hash of the names and the contents of all files of the link's folder.
static const char* linked_contents(const Linked* linked)
{
    linked_listed = fopen(linked_text("%s/contents", linked->work), "w");
    linked_expect(linked_listed != NULL && nftw(linked->folder, linked_list, 32, FTW_PHYS) == 0 && fclose(linked_listed) == 0, "listing the link's files");
    // Each process writes a file of its own. xargs fails if one of them does.
    linked_expect(linked_shell(linked_text("mkdir '%s/sums' && xargs -0 -P 8 -n 256 sh -c 'sha256sum \"$@\" > \"$0/$$\"' '%s/sums' < '%s/contents'", linked->work, linked->work, linked->work)) == 0, "hashing the link's files");
    const char* result = linked_ask(linked_text("cat '%s'/sums/* | LC_ALL=C sort -k 2 | sha256sum | cut -c1-64", linked->work));
    linked_expect(strlen(result) == 64, "hashing the link's files");
    return result;
}

// A member of an archive: where its header is, and its name without folders.
typedef struct LinkedMember LinkedMember;
struct LinkedMember
{
    const char* name;
    uint64_t header;
};

static int linked_compare_members(const void* a, const void* b)
{
    const LinkedMember* first = a;
    const LinkedMember* second = b;
    const int names = strcmp(first->name, second->name);
    return names != 0 ? names : (first->header > second->header) - (first->header < second->header);
}

// The members of an archive, by their names and then in its order; none for another file. An archive that isn't understood stops the check.
static LinkedMember* linked_members(const char* path, const char* bytes, uint64_t size, size_t* count)
{
    LinkedMember* result = NULL;
    size_t room = 0;
    const char* names = NULL;
    uint64_t names_size = 0;
    *count = 0;
    const bool thin = size >= 8 && memcmp(bytes, "!<thin>\n", 8) == 0;
    const bool archive = thin || (size >= 8 && memcmp(bytes, "!<arch>\n", 8) == 0);
    for (uint64_t at = 8; archive && at < size;)
    {
        const char* header = linked_part(bytes, size, at, 60);
        const uint64_t length = header != NULL ? strtoull(linked_text("%.10s", header + 48), NULL, 10) : 0;
        const bool table = header != NULL && memcmp(header, "// ", 3) == 0;
        const bool index = header != NULL && (memcmp(header, "/ ", 2) == 0 || memcmp(header, "/SYM64/ ", 8) == 0);
        const uint64_t stored = thin && !table && !index ? 0 : length;
        if (header == NULL || memcmp(header + 58, "`\n", 2) != 0 || linked_part(bytes, size, at + 60, stored) == NULL || memcmp(header, "#1/", 3) == 0)
        {
            linked_die("an archive that isn't understood: %s", path);
        }
        if (table)
        {
            names = bytes + at + 60;
            names_size = length;
        }
        else if (!index)
        {
            const uint64_t place = header[0] == '/' ? strtoull(linked_text("%.15s", header + 1), NULL, 10) : 0;
            const char* name = header[0] == '/' ? (place < names_size ? names + place : NULL) : header;
            const uint64_t most = header[0] == '/' ? names_size - (name != NULL ? place : names_size) : 16;
            uint64_t end = 0;
            while (name != NULL && end < most && name[end] != '\n' && (header[0] == '/' || name[end] != '/'))
            {
                end += 1;
            }
            end -= end != 0 && name[end - 1] == '/' ? 1 : 0;
            if (end == 0)
            {
                linked_die("an archive that isn't understood: %s", path);
            }
            const char* text = linked_text("%.*s", (int)end, name);
            result = linked_grow(result, &room, *count, sizeof(result[0]));
            result[*count] = (LinkedMember){ .name = strrchr(text, '/') != NULL ? strrchr(text, '/') + 1 : text, .header = at };
            *count += 1;
        }
        at += 60 + stored + (stored & 1);
    }
    if (*count != 0)
    {
        qsort(result, *count, sizeof(result[0]), linked_compare_members);
    }
    return result;
}

// Whether two members have one name.
static bool linked_repeated(const LinkedMember* members, size_t count)
{
    bool result = false;
    for (size_t m = 1; m < count; m += 1)
    {
        result = result || strcmp(members[m - 1].name, members[m].name) == 0;
    }
    return result;
}

// Makes the link's folder once more in `folder`: hard links to its files, or copies where that can't be, but for the archives in which
// several members have one name. Symbolic links wouldn't do: mold sees a linker script outside of the sysroot then. No linker's list says
// which of those members it loaded, so they get names of their own, "~N.o" by their place. They are in the header, so that nothing else in
// the archive changes, and no output has an archive's member's name: a link here gives the same bytes.
static void linked_name_members(const Linked* linked, const char* folder)
{
    size_t size = 0;
    struct stat status = { 0 };
    const char* list = linked_text("%s/contents", linked->work);
    linked_expect(stat(list, &status) == 0, "reading the link's files");
    size = (size_t)status.st_size;
    char* paths = malloc(size + 1);
    FILE* file = fopen(list, "r");
    linked_expect(paths != NULL && file != NULL && fread(paths, 1, size, file) == size && fclose(file) == 0, "reading the link's files");
    for (const char* path = paths; path < paths + size; path += strlen(path) + 1)
    {
        char* place = linked_text("%s%s", folder, path + strlen(linked->folder));
        for (char* slash = strchr(place + strlen(folder) + 1, '/'); slash != NULL; slash = strchr(slash + 1, '/'))
        {
            *slash = '\0';
            linked_expect(mkdir(place, 0755) == 0 || errno == EEXIST, "making a folder");
            *slash = '/';
        }
        const int from = open(path, O_RDONLY | O_CLOEXEC);
        linked_expect(from >= 0 && fstat(from, &status) == 0, path);
        const uint64_t length = (uint64_t)status.st_size;
        char* bytes = length != 0 ? mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_PRIVATE, from, 0) : MAP_FAILED;
        linked_expect(length == 0 || bytes != MAP_FAILED, path);
        close(from);
        size_t count = 0;
        LinkedMember* members = length != 0 ? linked_members(path, bytes, length, &count) : NULL;
        bool renamed = false;
        for (size_t m = 0; m < count; m += 1)
        {
            const bool several = (m != 0 && strcmp(members[m - 1].name, members[m].name) == 0) || (m + 1 < count && strcmp(members[m + 1].name, members[m].name) == 0);
            if (several)
            {
                if (memcmp(bytes, "!<thin>\n", 8) == 0)
                {
                    linked_die("%s is a thin archive with several members of the name %s", path, members[m].name);
                }
                // Its place in the file, of 12 digits at most.
                char name[17];
                snprintf(name, sizeof(name), "%-16s", linked_text("~%" PRIu64 ".o/", members[m].header));
                memcpy(bytes + members[m].header, name, 16);
                renamed = true;
            }
        }
        if (renamed)
        {
            // Another member may have had such a name already.
            size_t again = 0;
            LinkedMember* named = linked_members(path, bytes, length, &again);
            if (again != count || linked_repeated(named, again))
            {
                linked_die("%s has several members of one name, and one that is named as they would be", path);
            }
            free(named);
        }
        if (renamed || linkat(AT_FDCWD, path, AT_FDCWD, place, AT_SYMLINK_FOLLOW) != 0)
        {
            FILE* out = fopen(place, "w");
            linked_expect(out != NULL && (length == 0 || fwrite(bytes, 1, length, out) == length) && fclose(out) == 0, "writing a file");
        }
        if (length != 0)
        {
            munmap(bytes, length);
        }
        free(members);
    }
    free(paths);
}

// The files that a trace names, by their resolved paths, each with its member's name; in order. `outside` gets one that isn't in the folder:
// an absolute path leads to the link's own folder, where members of one name can't be told apart. The libraries are for the names' check.
static LinkedNames linked_files(const char* trace, const char* folder, const char** outside)
{
    LinkedNames result = { 0 };
    const char* inside = realpath(folder, NULL);
    linked_expect(inside != NULL, folder);
    const size_t length = strlen(inside);
    char* line = NULL;
    size_t room = 0;
    char* last = linked_text("%s", "");
    char* resolved = NULL;
    FILE* in = fopen(trace, "r");
    while (in != NULL && getline(&line, &room, in) > 0)
    {
        line[strcspn(line, "\n")] = '\0';
        char* path = line;
        char* member = path[0] != '\0' && path[strlen(path) - 1] == ')' ? strrchr(path, '(') : NULL;
        const char* name = member != NULL ? linked_text("%s", member) : "";
        if (member != NULL)
        {
            *member = '\0';
        }
        if (strcmp(path, last) != 0)
        {
            last = linked_text("%s", path);
            resolved = realpath(path[0] == '/' ? path : linked_text("%s/%s", folder, path), NULL);
        }
        const bool there = resolved != NULL && strncmp(resolved, inside, length) == 0 && resolved[length] == '/';
        const bool library = resolved != NULL && member == NULL && strstr(strrchr(resolved, '/'), ".so") != NULL;
        if (!library)
        {
            *outside = there || (*outside)[0] != '\0' ? *outside : linked_text("%s%s", path, name);
            linked_add(&result, linked_text("%s%s", resolved != NULL ? resolved : path, name), false);
        }
    }
    if (in != NULL)
    {
        fclose(in);
    }
    free(line);
    linked_sort(&result);
    return result;
}

// What is learned of a link once: lld's files and dynamic names for the same line. Another lld, another line or other bytes in the
// link's folder get a folder of their own: a file's size and time don't tell its contents.
static void linked_learn(Linked* linked)
{
    const char* line = linked_line(linked, "line.lld", false, NULL);
    const char* key = linked_ask(linked_text("printf 'members 2 %%s %%s %%s\\n' %s %s %s | sha256sum | cut -c1-16", linked_hash(linked_text("%s/ld.lld", linked->directory)), linked_hash(line), linked_contents(linked)));
    linked_expect(strlen(key) == 16, "naming what is learned");
    linked->learned = linked_text("%s/links/%s-%s", linked->directory, strrchr(linked->folder, '/') + 1, key);
    if (access(linked_text("%s/done", linked->learned), F_OK) != 0)
    {
        const char* made = linked_text("%s.%ld", linked->learned, (long)getpid());
        linked_expect(linked_shell(linked_text("mkdir -p '%s' && rm -rf '%s'", made, linked->learned)) == 0, "making a folder");
        const char* output = linked_text("%s/output", made);
        const char* folder = linked_text("%s/folder", made);
        linked_expect(mkdir(folder, 0755) == 0, "making a folder");
        linked_name_members(linked, folder);
        LinkedWords words = { 0 };
        linked_word(&words, linked_text("%s/ld.lld", linked->directory));
        linked_word(&words, linked_text("@%s", line));
        linked_word(&words, "--trace");
        linked_word(&words, "-o");
        linked_word(&words, output);
        linked_expect(linked_run(&words, folder, linked_text("%s/trace", made), linked_text("%s/lld.log", made)) == 0, "lld's link of the same line");
        const LinkedFile names = linked_read(output);
        linked_expect(names.valid, "reading lld's names");
        linked_keep(&names, linked_text("%s/names", made));
        unlink(output);
        linked_expect(linked_shell(linked_text("touch '%s/done' && mv '%s' '%s'", made, made, linked->learned)) == 0, "keeping what was learned");
    }
    linked->named = linked_text("%s/folder", linked->learned);
}

// How a linker says which files it loaded.
typedef enum LinkedWay
{
    LINKED_WAY_UNKNOWN,
    LINKED_WAY_TRACE,  // --trace
    LINKED_WAY_MAP,    // -Map has each section with its file, and --trace all members that it opened
    LINKED_WAY_LAYOUT, // WILD_WRITE_LAYOUT=1 writes a file beside the output, with each file and where its sections are
} LinkedWay;

static LinkedWay linked_way(const char* linker)
{
    static const struct
    {
        const char* name;
        LinkedWay way;
    } ways[] = {
        { "buster-ld", LINKED_WAY_TRACE }, { "ld.lld", LINKED_WAY_TRACE }, { "auld", LINKED_WAY_TRACE }, { "bald", LINKED_WAY_TRACE }, { "mold", LINKED_WAY_MAP }, { "ld.mold", LINKED_WAY_MAP }, { "wild", LINKED_WAY_LAYOUT }, { "ld.wild", LINKED_WAY_LAYOUT },
    };
    LinkedWay result = LINKED_WAY_UNKNOWN;
    for (uint32_t i = 0; i < sizeof(ways) / sizeof(ways[0]); i += 1)
    {
        result = strcmp(strrchr(linker, '/') + 1, ways[i].name) == 0 ? ways[i].way : result;
    }
    return result;
}

// The files of a mold map, each once. A line is "ADDRESS SIZE ALIGNMENT" and then, after one space, the output's section, after nine an
// input's as FILE:(SECTION), where an archive's member is FILE(MEMBER), or after 17 a symbol, whose C++ name may look like a file.
static bool linked_read_map(const char* map, const char* path)
{
    char* line = NULL;
    size_t room = 0;
    FILE* in = fopen(map, "r");
    FILE* out = fopen(path, "w");
    linked_expect(out != NULL, "writing a list of files");
    uint64_t count = 0;
    bool right = true;
    while (in != NULL && getline(&line, &room, in) > 0)
    {
        char* end = NULL;
        for (char* at = strstr(line, ":("); at != NULL; at = strstr(at + 1, ":("))
        {
            end = at;
        }
        char* file = line + strspn(line, " ");
        size_t spaces = 0;
        for (uint32_t column = 0; column < 3; column += 1)
        {
            file += strcspn(file, " ");
            spaces = strspn(file, " ");
            file += spaces;
        }
        if (spaces == 9)
        {
            right = right && end != NULL && file < end;
            fprintf(out, "%.*s\n", right ? (int)(end - file) : 0, file);
            count += 1;
        }
    }
    if (in != NULL)
    {
        fclose(in);
    }
    free(line);
    linked_expect(fclose(out) == 0 && linked_shell(linked_text("LC_ALL=C sort -u -o '%s' '%s'", path, path)) == 0, "writing a list of files");
    return right && count != 0;
}

// A number of wild's layout file: seven bits a byte, the lowest first, and the eighth where more follow.
static uint64_t linked_number(const uint8_t* bytes, uint64_t size, uint64_t* at, bool* right)
{
    uint64_t result = 0;
    bool more = true;
    for (uint32_t shift = 0; *right && more; shift += 7)
    {
        *right = *at < size && shift < 64;
        const uint8_t byte = *right ? bytes[*at] : 0;
        result |= *right ? (uint64_t)(byte & 0x7f) << shift : 0;
        more = (byte & 0x80) != 0;
        *at += 1;
    }
    return result;
}

static const char* linked_letters(const uint8_t* bytes, uint64_t size, uint64_t* at, bool* right)
{
    const uint64_t length = linked_number(bytes, size, at, right);
    *right = *right && *at <= size && length <= size - *at;
    const char* result = *right ? linked_text("%.*s", (int)length, (const char*)bytes + *at) : "";
    *right = *right && strlen(result) == length && strchr(result, '\n') == NULL;
    *at += length;
    return result;
}

// The files of wild 0.10's layout: a count, and for each file its path, 0 or 1 and the range in the archive and the member's name, a
// count and for each section 0 or 1 and its range in memory, and a 0. A last 0 ends it. Anything else isn't understood, and fails.
static bool linked_read_layout(const char* layout, const char* path)
{
    struct stat status = { 0 };
    const int file = open(layout, O_RDONLY | O_CLOEXEC);
    const uint8_t* bytes = file >= 0 && fstat(file, &status) == 0 && status.st_size > 0 ? mmap(NULL, (size_t)status.st_size, PROT_READ, MAP_PRIVATE, file, 0) : MAP_FAILED;
    const uint64_t size = (uint64_t)status.st_size;
    bool right = bytes != MAP_FAILED;
    uint64_t at = 0;
    FILE* out = fopen(path, "w");
    linked_expect(out != NULL, "writing a list of files");
    const uint64_t count = linked_number(bytes, size, &at, &right);
    for (uint64_t f = 0; right && f < count; f += 1)
    {
        const char* name = linked_letters(bytes, size, &at, &right);
        const uint64_t member = linked_number(bytes, size, &at, &right);
        right = right && member <= 1;
        if (right && member == 1)
        {
            (void)linked_number(bytes, size, &at, &right);
            (void)linked_number(bytes, size, &at, &right);
            name = linked_text("%s(%s)", name, linked_letters(bytes, size, &at, &right));
        }
        const uint64_t sections = linked_number(bytes, size, &at, &right);
        for (uint64_t s = 0; right && s < sections; s += 1)
        {
            const uint64_t placed = linked_number(bytes, size, &at, &right);
            right = right && placed <= 1;
            for (uint32_t k = 0; right && k < 2 * placed; k += 1)
            {
                (void)linked_number(bytes, size, &at, &right);
            }
        }
        right = right && linked_number(bytes, size, &at, &right) == 0 && right;
        if (right)
        {
            fprintf(out, "%s\n", name);
        }
    }
    right = right && count != 0 && linked_number(bytes, size, &at, &right) == 0 && right && at == size;
    if (bytes != MAP_FAILED)
    {
        munmap((void*)(uintptr_t)bytes, (size_t)size);
    }
    if (file >= 0)
    {
        close(file);
    }
    linked_expect(fclose(out) == 0, "writing a list of files");
    return right;
}

// The files that the output's own link loaded, as the linker says itself by the same link again, or NULL with the reason in `why`.
// It runs in the folder where each member has a name of its own. Without the same bytes it would be another link's list. The file has the
// output's name, as a program that defines versions has it for the first of them. `opened` gets a list with files that it may have loaded
// beside those, whose code isn't in the output, but whose references may be: mold keeps the imports of what garbage collection drops.
static const char* linked_trace(const Linked* linked, const char** opened, const char** why)
{
    const LinkedWay way = linked_way(linked->linker);
    const char* files = linked_text("%s/files", linked->work);
    const char* trace = linked_text("%s/trace", linked->work);
    const char* made = linked_text("%s/traced/%s", linked->work, strrchr(linked->output, '/') + 1);
    const char* map = linked_text("%s/map", linked->work);
    const char* layout = linked_text("%s.layout", made);
    LinkedWords words = linked_command(linked, "@rsp", made);
    if (way == LINKED_WAY_TRACE || way == LINKED_WAY_MAP)
    {
        linked_word(&words, "--trace");
    }
    if (way == LINKED_WAY_MAP)
    {
        linked_word(&words, linked_text("-Map=%s", map));
    }
    if (way == LINKED_WAY_LAYOUT)
    {
        linked_expect(setenv("WILD_WRITE_LAYOUT", "1", 1) == 0, "setting a variable");
    }
    const bool ran = way != LINKED_WAY_UNKNOWN && linked_run(&words, linked->named, trace, linked_text("%s/trace.log", linked->work)) == 0;
    unsetenv("WILD_WRITE_LAYOUT");
    const bool same = ran && strcmp(linked_hash(made), linked->hash) == 0;
    const bool read = same && (way == LINKED_WAY_TRACE ? linked_shell(linked_text("test -s '%s' && cp '%s' '%s'", trace, trace, files)) == 0 :
                               way == LINKED_WAY_MAP   ? linked_read_map(map, files) && linked_shell(linked_text("sed -i 's/^trace: //' '%s'", trace)) == 0 :
                                                         linked_read_layout(layout, files));
    *opened = way == LINKED_WAY_MAP ? trace : files;
    *why = way == LINKED_WAY_UNKNOWN ? "how this linker names the files that it loads isn't known" : !ran ? "it doesn't link again with the option that names its files" : !same ? "it writes other bytes when it names its files" : !read ? "it doesn't name its files" : "";
    if (read)
    {
        // An archive's members are chosen by the line alone, so every linker has to choose lld's.
        const char* outside = "";
        const LinkedNames own = linked_files(files, linked->named, &outside);
        const LinkedNames lld = linked_files(linked_text("%s/trace", linked->learned), linked->named, &outside);
        linked_files(*opened, linked->named, &outside);
        *why = outside[0] != '\0' ? linked_text("it names %s, which isn't in the folder where each member has a name of its own", outside) : "";
        for (size_t f = 0; (*why)[0] == '\0' && f < own.count; f += 1)
        {
            *why = linked_find(&lld, own.items[f].text) == NULL ? linked_text("it loaded %s, which lld didn't", own.items[f].text) : "";
        }
        // A map has only what has a section in the output.
        for (size_t f = 0; way != LINKED_WAY_MAP && (*why)[0] == '\0' && f < lld.count; f += 1)
        {
            *why = linked_find(&own, lld.items[f].text) == NULL ? linked_text("it didn't load %s, which lld did", lld.items[f].text) : "";
        }
        *why = (*why)[0] == '\0' && (own.count == 0 || lld.count == 0) ? "it names no object file" : *why;
    }
    unlink(made);
    unlink(layout);
    return (*why)[0] == '\0' ? files : NULL;
}

static void linked_check_fields(Linked* linked)
{
    const char* base = strrchr(linked->linker, '/') + 1;
    const char* why = "";
    const char* opened = "";
    const char* files = linked_trace(linked, &opened, &why);
    const char* twin = linked_text("%s/twin/%s", linked->work, strrchr(linked->output, '/') + 1);
    bool strips = false;
    const char* line = linked_line(linked, "line", true, &strips);
    bool made = true;
    LinkedWords words = { 0 };
    linked_word(&words, linked_text("%s/compiler", linked->directory));
    linked_word(&words, "test-foreign-corpus");
    linked_word(&words, "--output");
    linked_word(&words, linked->named);
    linked_word(&words, linked->output);
    linked_word(&words, files != NULL ? files : "");
    linked_word(&words, "--opened");
    linked_word(&words, opened);
    linked_word(&words, "--line");
    linked_word(&words, line);
    // lld and the linkers made from it.
    if (strcmp(base, "ld.lld") == 0 || strcmp(base, "auld") == 0 || strcmp(base, "bald") == 0)
    {
        linked_word(&words, "--redirects");
    }
    if (strips && files != NULL)
    {
        LinkedWords command = { 0 };
        linked_word(&command, linked->linker);
        linked_word(&command, linked_text("@%s", line));
        linked_word(&command, "-o");
        linked_word(&command, twin);
        made = linked_run(&command, linked->folder, NULL, linked_text("%s/twin.log", linked->work)) == 0;
        linked_word(&words, "--twin");
        linked_word(&words, twin);
    }
    const char* log = linked_text("%s/fields.log", linked->work);
    const int status = made && files != NULL ? linked_run(&words, NULL, log, NULL) : 1;
    const char* said = files == NULL ? why : linked_ask(linked_text("grep -m 1 'contents:' '%s' | sed 's/^ *[^:]*: //; s/ (\\([0-9]* debug sections with [0-9]* fields\\), .*skipped/, \\1, skipped/; s/ (.*skipped/, skipped/; s/)$//'", log));
    linked_say(linked, "fields", status == 0 && made && files != NULL, "%s%s", said, files == NULL ? "" : !made ? "; no link without -s" : strips ? "; without -s the same program" : "");
    if (status != 0 && files != NULL)
    {
        (void)linked_shell(linked_text("tail -n 5 '%s'", log));
    }
    unlink(twin);
}

// The folder's libraries, for the names that an output takes from another one than lld's does: an older C library has some of
// its names, at one version, in two files. Each is read once.
typedef struct LinkedProvider LinkedProvider;
struct LinkedProvider
{
    const char* soname;
    LinkedNames exported;
};

static LinkedProvider* linked_providers;
static size_t linked_provider_count;
static size_t linked_provider_room;

static int linked_provider(const char* path, const struct stat* status, int kind, struct FTW* walk)
{
    const char* name = path + walk->base;
    char magic[4] = "";
    const int file = (kind == FTW_F || kind == FTW_SL) && strstr(name, ".so") != NULL ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    (void)status;
    if (file >= 0 && read(file, magic, sizeof(magic)) == sizeof(magic) && memcmp(magic, ELFMAG, SELFMAG) == 0)
    {
        const LinkedFile library = linked_read(path);
        linked_providers = linked_grow(linked_providers, &linked_provider_room, linked_provider_count, sizeof(linked_providers[0]));
        linked_providers[linked_provider_count] = (LinkedProvider){ .soname = library.soname != NULL ? library.soname : linked_text("%s", name), .exported = library.exported };
        linked_provider_count += 1;
    }
    if (file >= 0)
    {
        close(file);
    }
    return 0;
}

// Whether a library of the link's folder has an import, NAME@VERSION, at that version.
static bool linked_provides(const Linked* linked, const char* library, const char* text)
{
    if (linked_provider_count == 0)
    {
        linked_expect(nftw(linked->folder, linked_provider, 32, FTW_PHYS) == 0, "reading the folder's libraries");
    }
    const char* version = strchr(text, '@');
    const char* defaulted = version != NULL ? linked_text("%.*s@%s", (int)(version - text), text, version) : text;
    bool result = false;
    for (size_t i = 0; !result && i < linked_provider_count; i += 1)
    {
        result = strcmp(linked_providers[i].soname, library) == 0 && (linked_find(&linked_providers[i].exported, text) != NULL || linked_find(&linked_providers[i].exported, defaulted) != NULL);
    }
    return result;
}

static void linked_check_names(Linked* linked, const LinkedFile* file, const LinkedFile* lld)
{
    bool needed = lld->valid && file->valid && lld->needed.count == file->needed.count;
    for (size_t i = 0; needed && i < lld->needed.count; i += 1)
    {
        needed = linked_find(&file->needed, lld->needed.items[i].text) != NULL;
    }
    size_t left = 0;
    const char* first = "";
    for (size_t i = 0; i < lld->exported.count; i += 1)
    {
        const bool there = linked_find(&file->exported, lld->exported.items[i].text) != NULL;
        first = !there && left == 0 ? lld->exported.items[i].text : first;
        left += there ? 0 : 1;
    }
    size_t more = 0;
    const char* first_more = "";
    for (size_t i = 0; i < file->exported.count; i += 1)
    {
        const bool there = linked_find(&lld->exported, file->exported.items[i].text) != NULL;
        first_more = !there && more == 0 ? file->exported.items[i].text : first_more;
        more += there ? 0 : 1;
    }
    // An import comes from the same library, by its version, which its text has, or from another one that has it too, as
    // libpthread.so.0 and libc.so.6 have some. One that lld's output doesn't have has to be one that
    // the link's files refer to, which the fields' check looks at, and there when the program starts. One that is only lld's is
    // no fault: a linker may drop a weak one, relax a call of __tls_get_addr, or collect what used it. Neither is a weak one that
    // is strong in lld's output, as wild writes many: it has to be there too when the program starts.
    size_t lost = 0;
    size_t moved = 0;
    size_t weakened = 0;
    const char* first_moved = "";
    for (size_t i = 0; i < lld->undefined.count; i += 1)
    {
        const LinkedName* name = linked_find(&file->undefined, lld->undefined.items[i].text);
        const bool other = name != NULL && strcmp(name->library, lld->undefined.items[i].library) != 0 && (linked_find(&file->needed, name->library) == NULL || !linked_provides(linked, name->library, name->text));
        first_moved = other && moved == 0 ? name->text : first_moved;
        lost += name != NULL ? 0 : 1;
        moved += other ? 1 : 0;
        weakened += name != NULL && name->weak && !lld->undefined.items[i].weak ? 1 : 0;
    }
    const size_t most = lld->exported.count / BUSTER_LINKED_NAMES_LEFT;
    linked_say(linked, "names", needed && left <= most && more <= most && moved == 0, "%zu libraries%s, %zu names exported beside lld's %zu (%zu missing%s%s, %zu more%s%s), %zu imports beside its %zu (%zu missing, %zu weak that are strong there%s%s)", file->needed.count,
               needed ? "" : " (other ones than lld's)", file->exported.count, lld->exported.count, left, left != 0 ? ", first " : "", first, more, more != 0 ? ", first " : "", first_more, file->undefined.count, lld->undefined.count, lost, weakened,
               moved != 0 ? ", from another library " : "", first_moved);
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
    // src/tests/tools/ci/check-linked.c's.
    { .name = "fixture", .start = { "--version" }, .started = "fixture 1", .work = { "work" }, .worked = "fixture 1" },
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

// What a link needs that the suite doesn't have, from `absent`: lines of LINK KIND NAME [CALLEE|BYTES]. A `library` is an empty one,
// a `function` returns 0, an `allocator` calls the function that is named, and `data` is zeros.
typedef struct LinkedAbsent LinkedAbsent;
struct LinkedAbsent
{
    char kind[16];
    char name[1024];
    char value[64];
};

typedef struct LinkedAbsents LinkedAbsents;
struct LinkedAbsents
{
    LinkedAbsent* items;
    size_t count;
    size_t capacity;
};

static LinkedAbsents linked_absents(const char* directory, const char* link)
{
    LinkedAbsents result = { 0 };
    char* line = NULL;
    size_t room = 0;
    FILE* file = fopen(linked_text("%s/absent", directory), "r");
    linked_expect(file != NULL, "opening the list of what the suite doesn't have (DIR/absent)");
    while (getline(&line, &room, file) > 0)
    {
        char of[128];
        LinkedAbsent one = { 0 };
        const int read = sscanf(line, "%127s %15s %1023s %63s", of, one.kind, one.name, one.value);
        const bool valued = strcmp(one.kind, "allocator") == 0 || strcmp(one.kind, "data") == 0;
        const bool plain = strcmp(one.kind, "library") == 0 || strcmp(one.kind, "function") == 0;
        if (line[0] != '#' && line[0] != '\n')
        {
            if ((!valued || read != 4) && (!plain || read != 3))
            {
                linked_die("the list of what the suite doesn't have has a line that isn't understood: %s", line);
            }
            if (strcmp(of, link) == 0)
            {
                result.items = linked_grow(result.items, &result.capacity, result.count, sizeof(result.items[0]));
                result.items[result.count] = one;
                result.count += 1;
            }
        }
    }
    fclose(file);
    free(line);
    return result;
}

static const LinkedAbsent* linked_absent(const LinkedAbsents* absents, bool library, const char* name)
{
    const LinkedAbsent* result = NULL;
    for (size_t i = 0; result == NULL && i < absents->count; i += 1)
    {
        result = (strcmp(absents->items[i].kind, "library") == 0) == library && strcmp(absents->items[i].name, name) == 0 ? &absents->items[i] : NULL;
    }
    return result;
}

// What an output needs, itself and by the libraries that come with it: the names that they define, and what is missing.
typedef struct LinkedClosure LinkedClosure;
struct LinkedClosure
{
    LinkedNames defined;
    LinkedNames missing;   // names, each once, weak where the output alone refers to it and lets it be missing
    LinkedNames libraries; // that nobody has
};

static const char* linked_bare(const char* text)
{
    return linked_text("%.*s", (int)strcspn(text, "@"), text);
}

// `lld` has the names of lld's output, or is NULL: an import that is strong there has to be there, also where this output has it
// as a weak one.
static LinkedClosure linked_closure(const char* directory, const char* folder, const LinkedFile* output, const LinkedFile* lld)
{
    linked_libraries_own = true;
    linked_expect(nftw(folder, linked_library, 32, FTW_PHYS) == 0, "reading the folder's libraries");
    linked_libraries_own = false;
    // Below the root may be links to the machine's own folders, as in the test.
    linked_expect(nftw(linked_text("%s/root/usr/", directory), linked_library, 32, FTW_PHYS) == 0, "reading the packages' libraries");
    LinkedClosure result = { 0 };
    LinkedNames wanted = output->needed;
    LinkedNames undefined = { 0 };
    for (size_t i = 0; i < output->exported.count; i += 1)
    {
        linked_add(&result.defined, linked_bare(output->exported.items[i].text), false);
    }
    for (size_t i = 0; i < output->undefined.count; i += 1)
    {
        const LinkedName* there = lld != NULL ? linked_find(&lld->undefined, output->undefined.items[i].text) : NULL;
        linked_add(&undefined, linked_bare(output->undefined.items[i].text), output->undefined.items[i].weak && (there == NULL || there->weak));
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
                    linked_add(&result.defined, linked_bare(file.exported.items[k].text), false);
                }
                for (size_t k = 0; k < file.undefined.count; k += 1)
                {
                    if (!file.undefined.items[k].weak)
                    {
                        linked_add(&undefined, linked_bare(file.undefined.items[k].text), false);
                    }
                }
            }
        }
        bool again = false;
        for (size_t i = 0; !again && i < result.libraries.count; i += 1)
        {
            again = strcmp(result.libraries.items[i].text, wanted.items[w].text) == 0;
        }
        if (!found && !again)
        {
            linked_add(&result.libraries, wanted.items[w].text, false);
        }
    }
    linked_sort(&result.defined);
    linked_sort(&undefined);
    linked_sort(&result.libraries);
    for (size_t i = 0; i < undefined.count; i += 1)
    {
        const char* text = undefined.items[i].text;
        LinkedName* before = result.missing.count != 0 ? &result.missing.items[result.missing.count - 1] : NULL;
        if (before != NULL && strcmp(text, before->text) == 0)
        {
            before->weak = before->weak && undefined.items[i].weak;
        }
        else if (linked_find(&result.defined, text) == NULL)
        {
            linked_add(&result.missing, text, undefined.items[i].weak);
        }
    }
    return result;
}

// Links of the folder's libraries by their names go to `own`, and what `absents` lists goes to `stand`: a library `in.so` with the
// names, and the empty libraries. Which they are doesn't depend on the output.
static void linked_stand_ins(const Linked* linked, const LinkedAbsents* absents, const LinkedClosure* closure)
{
    for (size_t i = 0; i < linked_library_count; i += 1)
    {
        if (linked_libraries[i].own)
        {
            (void)!symlink(linked_text("/link%s", linked_libraries[i].path + strlen(linked->folder)), linked_text("%s/own/%s", linked->work, linked_libraries[i].soname));
        }
    }
    FILE* file = fopen(linked_text("%s/stand/in.s", linked->work), "w");
    linked_expect(file != NULL, "writing the stand-ins");
    fprintf(file, ".section .note.GNU-stack,\"\",@progbits\n.text\n");
    for (size_t i = 0; i < absents->count; i += 1)
    {
        const LinkedAbsent* one = &absents->items[i];
        const bool named = strspn(one->name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_$.") == strlen(one->name);
        // What a library has by now needs none, and one would take its place.
        const bool there = linked_find(&closure->defined, one->name) != NULL;
        if (strcmp(one->kind, "library") != 0 && !there)
        {
            linked_expect(named, "reading the name of a stand-in");
            if (strcmp(one->kind, "allocator") == 0)
            {
                fprintf(file, ".globl %s\n%s:\njmp %s@PLT\n", one->name, one->name, linked_plain(one->value));
            }
            else if (strcmp(one->kind, "data") == 0)
            {
                fprintf(file, ".pushsection .bss\n.globl %s\n%s:\n.skip %lu\n.popsection\n", one->name, one->name, strtoul(one->value, NULL, 10));
            }
            else
            {
                fprintf(file, ".globl %s\n%s:\nxor %%eax,%%eax\nret\n", one->name, one->name);
            }
        }
    }
    linked_expect(fclose(file) == 0, "writing the stand-ins");
    linked_expect(linked_shell(linked_text("cd '%s/stand' && clang -shared -nostdlib in.s -o in.so && echo > none.s", linked->work)) == 0, "making the stand-ins");
    for (size_t i = 0; i < absents->count; i += 1)
    {
        const char* name = absents->items[i].name;
        if (strcmp(absents->items[i].kind, "library") == 0)
        {
            linked_expect(strchr(linked_plain(name), '/') == NULL && linked_shell(linked_text("cd '%s/stand' && clang -shared -nostdlib -Wl,-soname,'%s' none.s -o '%s'", linked->work, name, name)) == 0, "making an empty library");
        }
    }
}

// Prints what an output lacks as lines for `absent`, with the kinds by their names: whoever keeps them looks at each. A weak name
// may be one that a program can't start without, as many of Firefox's are, but not those that are made to be missing.
static int linked_lacks(const char* directory, const char* folder, const char* output)
{
    static const char* const optional[] = { "__gmon_start__", "_ITM_", "_ZGTt", "_ZTH", "ZSTD_trace", "__lsan_", "__cxa_thread_atexit_impl", "__pthread_key_create" };
    static const char* const allocators[][2] = { { "moz_xmalloc", "malloc" }, { "moz_xcalloc", "calloc" }, { "moz_xrealloc", "realloc" }, { "moz_xmemalign", "memalign" }, { "moz_xstrdup", "strdup" } };
    char* name = linked_text("%s", strrchr(folder, '/') != NULL ? strrchr(folder, '/') + 1 : folder);
    char* kind = strrchr(name, '-');
    if (kind != NULL)
    {
        *kind = '\0';
    }
    const LinkedFile file = linked_read(output);
    linked_expect(file.valid, "reading the output's names");
    const LinkedClosure closure = linked_closure(directory, folder, &file, NULL);
    for (size_t i = 0; i < closure.libraries.count; i += 1)
    {
        printf("%s library %s\n", name, closure.libraries.items[i].text);
    }
    for (size_t i = 0; i < closure.missing.count; i += 1)
    {
        const char* text = closure.missing.items[i].text;
        const size_t length = strlen(text);
        const char* allocator = NULL;
        bool skipped = false;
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
            printf("%s %s %s%s%s\n", name, allocator != NULL ? "allocator" : data ? "data" : "function", text, allocator != NULL || data ? " " : "", allocator != NULL ? allocator : data ? "64" : "");
        }
    }
    return 0;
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

static void linked_check_program(Linked* linked, const LinkedFile* file, const LinkedFile* lld)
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
        const LinkedAbsents absents = linked_absents(linked->directory, linked->name);
        const LinkedClosure closure = linked_closure(linked->directory, linked->folder, file, lld);
        // Everything that is missing has to be known to be: a new name, or a library that nobody has, is the linker's.
        const char* unknown = NULL;
        size_t stand_ins = 0;
        for (size_t i = 0; i < closure.missing.count + closure.libraries.count; i += 1)
        {
            const bool library = i >= closure.missing.count;
            const char* text = library ? closure.libraries.items[i - closure.missing.count].text : closure.missing.items[i].text;
            const bool known = linked_absent(&absents, library, text) != NULL;
            const bool needed = library || !closure.missing.items[i].weak;
            unknown = unknown == NULL && !known && needed ? text : unknown;
            stand_ins += known ? 1 : 0;
        }
        linked_stand_ins(linked, &absents, &closure);
        linked->part = stand_ins != 0;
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
        bool right = strcmp(linked_hash(runs), linked->hash) == 0 && unknown == NULL;
        if (unknown != NULL)
        {
            linked_say(linked, "starts", false, "it needs %s, which neither the link's folder nor the packages have", unknown);
        }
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
                if (absents.count != 0)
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
                linked_say(linked, step == 0 ? "starts" : "works", right, "%s%s", told, right ? (stand_ins != 0 ? linked_text(", in part: with %zu stand-ins for what the suite doesn't have", stand_ins) : "") : linked_text(" (status %d)", status));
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
    linked_expect(linked.work[0] != '\0' && linked_shell(linked_text("cd '%s' && mkdir own stand program traced twin isolated", linked.work)) == 0, "making a folder");
    linked.hash = linked_hash(linked.output);
    const LinkedFile file = linked_read(linked.output);
    linked_learn(&linked);
    const LinkedFile lld = linked_kept(linked_text("%s/names", linked.learned));
    linked_check_fields(&linked);
    linked_check_names(&linked, &file, &lld);
    linked_check_isolated(&linked);
    linked_check_program(&linked, &file, &lld);
    printf("check-linked: %s by %s: %s\n", name, strrchr(linked.linker, '/') + 1, linked.failures != 0 ? linked_text("%u checks failed, see %s", linked.failures, linked.work) : linked.part ? "right in part, it starts with stand-ins" : "right");
    if (linked.failures == 0)
    {
        linked_expect(linked_shell(linked_text("rm -rf '%s'", linked.work)) == 0, "removing a folder");
    }
    return linked.failures != 0 ? 1 : linked.part ? 3 : 0;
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
    else if (count == 5 && strcmp(arguments[1], "lacks") == 0)
    {
        result = linked_lacks(arguments[2], arguments[3], arguments[4]);
    }
    else if ((count == 3 || count == 4) && strcmp(arguments[1], "load") == 0)
    {
        result = linked_load(arguments[2], count == 4 ? arguments[3] : NULL);
    }
    else
    {
        fputs("usage: check-linked prepare DIR LOCK\n       check-linked check DIR FOLDER OUTPUT LINKER [OPTION...]\n       check-linked lacks DIR FOLDER OUTPUT\n", stderr);
    }
    return result;
}
