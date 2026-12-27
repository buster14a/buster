// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// tools/ci/check-linked.c on a link of its own, with right outputs and wrong ones (#6364):
//
//   check-linked-test CHECK_LINKED SANDBOX COMPILER BUSTER_LD LD_LLD
//
// The link is a program without a C library: main.o, an archive of two members of which it needs one, and two libraries. One of
// these needs a third, which isn't there: the list of what is absent has it. Each case says which of the checks have to fail. An output
// that was changed by hand always fails `isolated`, as its linker writes other bytes.

#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

enum
{
    FIELDS = 1,
    NAMES = 2,
    ISOLATED = 4,
    STARTS = 8,
    WORKS = 16,
};

static const char* const checks[] = { "fields", "names", "isolated", "starts", "works" };
static char work[] = "/tmp/check-linked-test-XXXXXX";
static uint32_t failures;

__attribute__((format(printf, 1, 2), noreturn)) static void die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("check-linked-test: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(2);
}

__attribute__((format(printf, 1, 2))) static char* text(const char* format, ...)
{
    char* result = NULL;
    va_list arguments;
    va_start(arguments, format);
    if (vasprintf(&result, format, arguments) < 0)
    {
        die("out of memory");
    }
    va_end(arguments);
    return result;
}

static int shell(const char* command)
{
    const int status = system(command);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static void must(const char* command)
{
    if (shell(command) != 0)
    {
        die("this fails: %s", command);
    }
}

static void put(const char* name, const char* contents)
{
    FILE* file = fopen(text("%s/%s", work, name), "w");
    if (file == NULL || fputs(contents, file) < 0 || fclose(file) != 0)
    {
        die("can't write %s: %s", name, strerror(errno));
    }
}

// A file's bytes, with one more that is 0.
static char* get(const char* path, size_t* size)
{
    struct stat status = { 0 };
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    char* result = file >= 0 && fstat(file, &status) == 0 ? calloc((size_t)status.st_size + 1, 1) : NULL;
    if (result == NULL || read(file, result, (size_t)status.st_size) != status.st_size)
    {
        die("can't read %s: %s", path, strerror(errno));
    }
    close(file);
    *size = (size_t)status.st_size;
    return result;
}

// Writes a file's bytes in place, so that its size and its mode stay, and gives it its old times back.
static void set(const char* path, const char* bytes, size_t size)
{
    struct stat status = { 0 };
    const int file = open(path, O_WRONLY | O_CLOEXEC);
    if (file < 0 || fstat(file, &status) != 0 || pwrite(file, bytes, size, 0) != (ssize_t)size || futimens(file, (const struct timespec[]){ status.st_atim, status.st_mtim }) != 0)
    {
        die("can't change %s: %s", path, strerror(errno));
    }
    close(file);
}

// Puts `after` in place of each `before`, of the same length, and returns how many there were.
static uint32_t replace(char* bytes, size_t size, const char* before, const char* after)
{
    uint32_t result = 0;
    const size_t length = strlen(before);
    for (char* at = memmem(bytes, size, before, length); at != NULL; at = memmem(at, size - (size_t)(at - bytes), before, length))
    {
        memcpy(at, after, length);
        at += length;
        result += 1;
    }
    return result;
}

static const Elf64_Shdr* section(const char* bytes, uint32_t type)
{
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)(const void*)bytes;
    const Elf64_Shdr* sections = (const Elf64_Shdr*)(const void*)(bytes + header->e_shoff);
    const Elf64_Shdr* result = NULL;
    for (uint32_t i = 0; result == NULL && i < header->e_shnum; i += 1)
    {
        result = sections[i].sh_type == type ? &sections[i] : NULL;
    }
    if (result == NULL)
    {
        die("an output has no section of type %u", type);
    }
    return result;
}

// Where the file has a function's code.
static char* code(char* bytes, const char* name)
{
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)(const void*)bytes;
    const Elf64_Shdr* sections = (const Elf64_Shdr*)(const void*)(bytes + header->e_shoff);
    const Elf64_Shdr* table = section(bytes, SHT_SYMTAB);
    const Elf64_Sym* symbols = (const Elf64_Sym*)(const void*)(bytes + table->sh_offset);
    const char* names = bytes + sections[table->sh_link].sh_offset;
    char* result = NULL;
    for (uint64_t i = 1; result == NULL && i < table->sh_size / sizeof(Elf64_Sym); i += 1)
    {
        const Elf64_Shdr* place = symbols[i].st_shndx < header->e_shnum ? &sections[symbols[i].st_shndx] : NULL;
        result = place != NULL && strcmp(names + symbols[i].st_name, name) == 0 ? bytes + place->sh_offset + (symbols[i].st_value - place->sh_addr) : NULL;
    }
    if (result == NULL)
    {
        die("an output has no %s", name);
    }
    return result;
}

// One output through check-linked: which checks fail, and what it exits with.
static void expect(const char* what, const char* output, const char* linker, const char* options, uint32_t wanted, int status)
{
    const char* log = text("%s/log", work);
    const int exits = shell(text("%s/check-linked check %s/linked %s/fixture-release %s %s %s > %s 2>&1", work, work, work, output, linker, options, log));
    size_t size = 0;
    const char* said = get(log, &size);
    uint32_t failed = 0;
    for (uint32_t c = 0; c < sizeof(checks) / sizeof(checks[0]); c += 1)
    {
        failed |= strstr(said, text("FAIL %s:", checks[c])) != NULL ? 1u << c : 0;
    }
    const bool right = failed == wanted && exits == status;
    printf("%s %s", right ? "PASS" : "FAIL", what);
    if (!right)
    {
        printf(": it exits with %d, not %d, and the checks that fail are %#x, not %#x:\n%s", exits, status, failed, wanted, said);
    }
    printf("\n");
    failures += right ? 0 : 1;
}

// Links the fixture with `linker` and its options, and returns the output's path.
static const char* link_with(const char* name, const char* linker, const char* options)
{
    const char* output = text("%s/%s", work, name);
    must(text("cd %s/fixture-release && %s @rsp -o %s %s > %s/link.log 2>&1 || { cat %s/link.log; exit 1; }", work, linker, output, options, work, work));
    return output;
}

// A copy of an output, to be changed.
static const char* copy_of(const char* output, const char* name, char** bytes, size_t* size)
{
    const char* result = text("%s/%s", work, name);
    must(text("cp %s %s", output, result));
    *bytes = get(result, size);
    return result;
}

static const char main_text[] = "long own_value(void);\nlong more_value(void);\nint first(void);\nint exported_one(void) { return first(); }\n"
                                "__attribute__((noreturn, used)) void begin(void)\n{\n"
                                "    char line[] = \"fixture 0\\n\";\n    line[8] += (char)(exported_one() + own_value() + more_value());\n"
                                "    long wrote;\n    __asm__ volatile(\"syscall\" : \"=a\"(wrote) : \"a\"(1L), \"D\"(1L), \"S\"(line), \"d\"(10L) : \"rcx\", \"r11\", \"memory\");\n"
                                "    __asm__ volatile(\"syscall\" : : \"a\"(231L), \"D\"(0L) : \"rcx\", \"r11\", \"memory\");\n    __builtin_unreachable();\n}\n"
                                "__asm__(\".globl _start\\n.type _start,@function\\n_start:\\nand $-16,%rsp\\ncall begin\\n.size _start,.-_start\\n\");\n";
static const char first_text[] = "int first(void) { return 3; }\n";
static const char second_text[] = "int first(void);\n__attribute__((visibility(\"hidden\"))) int second(void) { return first() + 1; }\n";
static const char own_text[] = "long outside_value(void);\nlong own_value(void) { return -4; }\nlong own_other(void) { return outside_value(); }\n";
static const char more_text[] = "long more_value(void) { return 2; }\n";

int main(int count, char** arguments)
{
    if (count != 6)
    {
        die("usage: check-linked-test CHECK_LINKED SANDBOX COMPILER BUSTER_LD LD_LLD");
    }
    if (mkdtemp(work) == NULL || chmod(work, 0755) != 0)
    {
        die("can't make a folder: %s", strerror(errno));
    }
    // The tools, and a root with the loader alone. What runs in the sandbox is copied: not even root gets through another user's
    // private folder there, as a CI runner's is. lld goes by the name that it is started with.
    static const char* const places[] = { "check-linked", "linked/sandbox", "linked/compiler", "linked/buster-ld", "linked/ld.lld" };
    must(text("mkdir -p %s/linked/root/usr/lib64 %s/linked/root/usr/lib %s/linked/root/etc %s/fixture-release && cp -L /lib64/ld-linux-x86-64.so.2 %s/linked/root/usr/lib64/", work, work, work, work, work));
    for (uint32_t i = 0; i < 5; i += 1)
    {
        char* path = realpath(arguments[i + 1], NULL);
        const char* place = text("%s/%s", work, places[i]);
        const bool made = path != NULL && (strcmp(places[i], "linked/compiler") == 0 ? symlink(path, place) == 0 : shell(text("cp '%s' '%s' && chmod 755 '%s'", path, place, place)) == 0);
        if (!made)
        {
            die("can't find %s", arguments[i + 1]);
        }
    }
    static const char* const sources[][2] = { { "main", main_text }, { "first", first_text }, { "second", second_text }, { "own", own_text }, { "more", more_text }, { "outside", "long outside_value(void) { return 0; }\n" } };
    for (uint32_t i = 0; i < sizeof(sources) / sizeof(sources[0]); i += 1)
    {
        put(text("%s.c", sources[i][0]), sources[i][1]);
        must(text("cd %s && clang -O1 -fPIC -ffreestanding -fno-stack-protector -fno-asynchronous-unwind-tables -c %s.c -o %s.o", work, sources[i][0], sources[i][0]));
    }
    put("own.map", "OWN_1 { global: own_value; own_other; };\n");
    put("more.map", "MORE_1 { global: more_value; };\n");
    must(text("cd %s && L='linked/ld.lld -shared' && $L outside.o -soname liboutside.so -o liboutside.so && $L own.o liboutside.so -soname libown.so --version-script=own.map -o fixture-release/libown.so && "
              "$L more.o -soname libmore.so --version-script=more.map -o fixture-release/libmore.so && ar rc fixture-release/lib.a first.o second.o && cp main.o fixture-release/",
              work));
    put("fixture-release/rsp", "main.o\nlib.a\nlibown.so\nlibmore.so\n-pie\n-dynamic-linker\n/lib64/ld-linux-x86-64.so.2\n--export-dynamic\n--allow-shlib-undefined\n--hash-style=gnu\n");
    static const char absent[] = "# What libown.so needs.\nfixture library liboutside.so\nfixture function outside_value\nanother function exported_none\n";
    put("linked/absent", absent);
    const char* lld = text("%s/linked/ld.lld", work);
    const char* ours = text("%s/linked/buster-ld", work);
    size_t size = 0;
    char* bytes = NULL;

    // Right ones, which start only with the stand-ins.
    const char* right = link_with("right", lld, "");
    expect("lld's output", right, lld, "", 0, 3);
    expect("buster-ld's output", link_with("ours", ours, ""), ours, "", 0, 3);

    // Without the list nothing may be missing.
    put("linked/absent", "# Nothing.\n");
    expect("a library and a name that are missing and aren't known to be", right, lld, "", STARTS, 1);
    put("linked/absent", absent);

    // An option that loads another member: its files are the ones that the link with the option names.
    const char* option = link_with("option", lld, "--undefined=second");
    expect("an option that loads another member of the archive", option, lld, "--undefined=second", 0, 3);
    const char* changed = copy_of(option, "option.changed", &bytes, &size);
    char* call = memchr(code(bytes, "second"), (char)0xe8, 16);
    if (call == NULL)
    {
        die("second has no call");
    }
    call[1] ^= 0x10;
    set(changed, bytes, size);
    expect("a wrong call in that member", changed, lld, "--undefined=second", FIELDS | ISOLATED, 1);
    expect("that output, said to be made without the option", option, lld, "", FIELDS | ISOLATED, 1);

    // Linkers that don't say what they load: one that loads what buster-ld does, and one that takes another member too.
    static const char quiet[] = "#!/bin/sh\nfor a in \"$@\"; do shift; [ \"$a\" = --trace ] || set -- \"$@\" \"$a\"; done\nexec %s \"$@\" %s\n";
    put("quiet", text(quiet, lld, ""));
    put("other", text(quiet, lld, "--undefined=second"));
    must(text("chmod 755 %s/quiet %s/other", work, work));
    const char* scripts[] = { text("%s/quiet", work), text("%s/other", work) };
    // The sandbox has no shell for them, which `isolated` finds.
    expect("a linker that doesn't say what it loads", link_with("quiet.out", scripts[0], ""), scripts[0], "", ISOLATED, 1);
    expect("such a linker with another member of the archive", link_with("other.out", scripts[1], ""), scripts[1], "", FIELDS | ISOLATED, 1);

    // Another input of the same size and time.
    const char* input = text("%s/fixture-release/main.o", work);
    char* before = get(input, &size);
    char* after = get(input, &size);
    if (replace(after, size, "exported_one", "exported_two") == 0)
    {
        die("main.o has no exported_one");
    }
    set(input, after, size);
    expect("the output of an input that has changed, with its size and time as they were", right, lld, "", FIELDS | NAMES | ISOLATED, 1);
    expect("the output of the changed input", link_with("again", lld, ""), lld, "", 0, 3);
    set(input, before, size);

    // Outputs that no linker should write.
    changed = copy_of(right, "changed", &bytes, &size);
    call = memchr(code(bytes, "begin"), (char)0xe8, 64);
    if (call == NULL)
    {
        die("begin has no call");
    }
    call[1] ^= 0x10;
    set(changed, bytes, size);
    must(text("%s/check-linked check %s/linked %s/fixture-release %s %s > %s/log 2>&1; grep -q '^FAIL fields' %s/log", work, work, work, changed, lld, work, work));
    printf("PASS a wrong call\n");
    changed = copy_of(right, "undefined", &bytes, &size);
    if (replace(bytes, size, "more_value", "mere_value") == 0)
    {
        die("the output has no more_value");
    }
    set(changed, bytes, size);
    expect("a new undefined name", changed, lld, "", FIELDS | ISOLATED | STARTS, 1);
    changed = copy_of(right, "library", &bytes, &size);
    if (replace(bytes, size, "libmore.so", "libmire.so") == 0)
    {
        die("the output has no libmore.so");
    }
    set(changed, bytes, size);
    expect("a library that nobody has", changed, lld, "", NAMES | ISOLATED | STARTS, 1);
    changed = copy_of(right, "provider", &bytes, &size);
    const Elf64_Shdr* needs = section(bytes, SHT_GNU_verneed);
    Elf64_Verneed* one = (Elf64_Verneed*)(void*)(bytes + needs->sh_offset);
    Elf64_Verneed* two = (Elf64_Verneed*)(void*)((char*)one + one->vn_next);
    two->vn_file = one->vn_file;
    set(changed, bytes, size);
    expect("an import from a library that doesn't have it", changed, lld, "", NAMES | ISOLATED | STARTS, 1);

    if (failures == 0)
    {
        must(text("rm -rf %s", work));
    }
    printf("check-linked-test: %u failures%s%s\n", failures, failures != 0 ? ", the files are in " : "", failures != 0 ? work : "");
    return failures == 0 ? 0 : 1;
}
