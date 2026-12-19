// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A tiny private Linux runtime proves the target build never falls back to the preparation machine's headers or
// GCC/startfiles. Configure the real graph and link only the fixture; no Buster or znver5 executable is run.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static char root[4096];
static char work[4096];
static bool packages_mode;
static long seen_targets;
static long seen_helpers;
static long seen_parts;

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void cleanup_fixture(void)
{
    if (work[0] != 0)
    {
        (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static void fail_fixture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("sysroot fixture: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fail_fixture("formatted path or command too long");
    }
}

static int status_value(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int run_bash(const char* command)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        char buffer[16384];
        format_text(buffer, sizeof(buffer), "set -euo pipefail\n%s", command);
        char* arguments[] = { "bash", "-c", buffer, NULL };
        execvp(arguments[0], arguments);
        _exit(127);
    }
    if (child > 0)
    {
        int status = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &status, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            result = status_value(status);
        }
    }
    return result;
}

static char* capture_bash(const char* command)
{
    int descriptors[2];
    if (pipe(descriptors) != 0)
    {
        fail_fixture("cannot create pipe");
    }
    pid_t child = fork();
    if (child == 0)
    {
        close(descriptors[0]);
        if (dup2(descriptors[1], STDOUT_FILENO) < 0)
        {
            _exit(127);
        }
        close(descriptors[1]);
        char buffer[16384];
        format_text(buffer, sizeof(buffer), "set -euo pipefail\n%s", command);
        char* arguments[] = { "bash", "-c", buffer, NULL };
        execvp(arguments[0], arguments);
        _exit(127);
    }
    close(descriptors[1]);
    size_t capacity = 4096;
    size_t length = 0;
    char* data = malloc(capacity);
    bool ok = child > 0 && data != NULL;
    while (ok)
    {
        if (length + 1 >= capacity)
        {
            capacity *= 2;
            char* grown = realloc(data, capacity);
            ok = grown != NULL;
            data = grown != NULL ? grown : data;
        }
        if (ok)
        {
            ssize_t got = read(descriptors[0], data + length, capacity - length - 1);
            if (got > 0)
            {
                length += (size_t)got;
            }
            else if (got == 0)
            {
                break;
            }
            else if (errno != EINTR)
            {
                ok = false;
            }
        }
    }
    close(descriptors[0]);
    if (child > 0)
    {
        int status = 0;
        (void)waitpid(child, &status, 0);
    }
    if (!ok)
    {
        free(data);
        fail_fixture("cannot capture command");
    }
    while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
    {
        length -= 1;
    }
    data[length] = 0;
    return data;
}

static void must_bash(const char* command, const char* message)
{
    int status = run_bash(command);
    if (status != 0)
    {
        fail_fixture("%s (status %d)", message, status);
    }
}

static void export_env(const char* name, const char* value)
{
    if (setenv(name, value, 1) != 0)
    {
        fail_fixture("cannot set %s", name);
    }
}

static void write_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    if (file == NULL || fputs(text, file) < 0 || fclose(file) != 0)
    {
        fail_fixture("cannot write %s", path);
    }
}

static void check_package_headers(const char* headers_path, const char* package_root, const char* resource)
{
    FILE* file = fopen(headers_path, "r");
    if (file == NULL)
    {
        fail_fixture("missing package header trace");
    }
    char* line = NULL;
    size_t capacity = 0;
    ssize_t got = 0;
    while ((got = getline(&line, &capacity, file)) >= 0)
    {
        size_t length = (size_t)got;
        while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r'))
        {
            length -= 1;
        }
        line[length] = 0;
        if (line[0] != '.')
        {
            continue;
        }
        const char* start = line;
        while (*start == '.')
        {
            start += 1;
        }
        if (*start != ' ')
        {
            continue;
        }
        start += 1;
        bool inside = strncmp(start, package_root, strlen(package_root)) == 0 ||
                      strncmp(start, resource, strlen(resource)) == 0;
        if (!inside)
        {
            free(line);
            fclose(file);
            fail_fixture("package compilation read a host header: %s", start);
        }
    }
    free(line);
    fclose(file);
}

int main(int argc, char** argv)
{
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--packages") != 0))
    {
        fputs("usage: zen5-sysroot-worker [--packages]\n", stderr);
        return 2;
    }
    packages_mode = argc == 2;
    if (getcwd(root, sizeof(root)) == NULL)
    {
        return 1;
    }
    char template[] = "/tmp/zen5-sysroot.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        return 1;
    }
    format_text(work, sizeof(work), "%s", template);
    atexit(cleanup_fixture);
    char* clang = capture_bash("command -v clang");
    char* cmake = capture_bash("command -v cmake");
    char* ninja = capture_bash("command -v ninja");
    if (clang[0] == 0 || cmake[0] == 0 || ninja[0] == 0)
    {
        fail_fixture("clang, cmake and ninja are required");
    }
    export_env("root", root);
    export_env("work", work);
    export_env("clang", clang);
    export_env("cmake", cmake);
    export_env("ninja", ninja);
    char sysroot[4096];
    char gcc_root[4096];
    char libroot[4096];
    char bundle_tool[4096];
    format_text(sysroot, sizeof(sysroot), "%s/pinned root", work);
    format_text(gcc_root, sizeof(gcc_root), "%s/usr/lib/gcc/x86_64-linux-gnu/99.0.0", sysroot);
    format_text(libroot, sizeof(libroot), "%s/usr/lib/x86_64-linux-gnu", sysroot);
    format_text(bundle_tool, sizeof(bundle_tool), "%s/zen5-bundle", work);
    export_env("sysroot", sysroot);
    export_env("gcc_root", gcc_root);
    export_env("libroot", libroot);
    export_env("bundle_tool", bundle_tool);
    export_env("ZEN5_BUNDLE_ROOT", root);
    {
        char source[4096];
        char command[8192];
        format_text(source, sizeof(source), "%s/tools/ci/zen5-bundle.c", root);
        format_text(command, sizeof(command), "cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \"%s\" -o \"%s\"", source, bundle_tool);
        must_bash(command, "compile bundle worker");
    }
    must_bash("mkdir -p \"$sysroot/usr/include\" \"$gcc_root/include\" \"$libroot\"", "sysroot directories");
    {
        char path[4096];
        format_text(path, sizeof(path), "%s/usr/include/buster-sysroot-fixture.h", sysroot);
        write_text(path, "#define BUSTER_SYSROOT_SENTINEL 2035\n");
        format_text(path, sizeof(path), "%s/usr/include/stdlib.h", sysroot);
        write_text(path, "#include <stddef.h>\nvoid *malloc(size_t);\nvoid free(void *);\n");
        format_text(path, sizeof(path), "%s/start.s", work);
        write_text(path,
            ".text\n"
            ".globl _start\n"
            "_start:\n"
            "    xorl %edi, %edi\n"
            "    movl $60, %eax\n"
            "    syscall\n"
            ".section .note.GNU-stack,\"\",@progbits\n");
        format_text(path, sizeof(path), "%s/empty.s", work);
        write_text(path, ".section .note.GNU-stack,\"\",@progbits\n");
        format_text(path, sizeof(path), "%s/library.s", work);
        write_text(path,
            ".text\n"
            ".globl buster_sysroot_fixture\n"
            "buster_sysroot_fixture:\n"
            "    xorl %eax, %eax\n"
            "    ret\n"
            ".section .note.GNU-stack,\"\",@progbits\n");
        format_text(path, sizeof(path), "%s/probe.c", work);
        write_text(path,
            "#include <buster-sysroot-fixture.h>\n"
            "#if BUSTER_SYSROOT_SENTINEL != 2035\n"
            "#error \"the build used another root's headers\"\n"
            "#endif\n"
            "int buster_sysroot_fixture(void);\n"
            "int main(void)\n"
            "{\n"
            "    return buster_sysroot_fixture();\n"
            "}\n");
        format_text(path, sizeof(path), "%s/host-header.c", work);
        write_text(path, "#include <stdio.h>\n");
        format_text(path, sizeof(path), "%s/package-probe.c", work);
        write_text(path,
            "#include <math.h>\n"
            "#include <stdint.h>\n"
            "#include <stdio.h>\n"
            "#include <stdlib.h>\n"
            "#include <linux/limits.h>\n"
            "volatile double angle = 0.75;\n"
            "volatile __int128 numerator = (__int128)UINT64_MAX * UINT32_MAX;\n"
            "volatile __int128 denominator = 32769;\n"
            "int main(void)\n"
            "{\n"
            "    printf(\"%f %ld %d\\n\", sin(angle), (long)(numerator / denominator), PATH_MAX);\n"
            "    return 0;\n"
            "}\n");
    }
    must_bash("\"$clang\" --target=x86_64-unknown-linux-gnu -c \"$work/start.s\" -o \"$libroot/crt1.o\" && "
        "\"$clang\" --target=x86_64-unknown-linux-gnu -c \"$work/empty.s\" -o \"$work/empty.o\" && "
        "cp \"$libroot/crt1.o\" \"$libroot/Scrt1.o\" && "
        "for name in crti crtn; do cp \"$work/empty.o\" \"$libroot/$name.o\"; done && "
        "for name in crtbegin crtbeginS crtbeginT crtend crtendS; do cp \"$work/empty.o\" \"$gcc_root/$name.o\"; done && "
        "for name in libc libm libdl; do ar cr \"$libroot/$name.a\" \"$work/empty.o\"; done && "
        "for name in libgcc libgcc_eh; do ar cr \"$gcc_root/$name.a\" \"$work/empty.o\"; done && "
        "\"$clang\" --target=x86_64-unknown-linux-gnu -c \"$work/library.s\" -o \"$work/library.o\" && "
        "ar r \"$libroot/libc.a\" \"$work/library.o\"", "build private runtime");
    must_bash("\"$cmake\" \"-DBUSTER_C_COMPILER=$clang\" -DBUSTER_PRINT=compile-flags \"-DBUSTER_PRINT_OUTPUT=$work/flags\" "
        "-DBUSTER_HOST_ARCH=znver5 -DBUSTER_DEBUG_INFO=0 -DBUSTER_BAKE=0 -DBUSTER_LINKER=lld "
        "\"-DBUSTER_SYSROOT=$sysroot\" \"-DBUSTER_GCC_TOOLCHAIN=$sysroot/usr\" -P \"$root/cmake/BusterPrint.cmake\"", "describe flags");
    must_bash("grep -Fx -- \"--target=x86_64-unknown-linux-gnu\" \"$work/flags\" && "
        "grep -Fx -- \"--sysroot=$sysroot\" \"$work/flags\" && "
        "grep -Fx -- \"--gcc-toolchain=$sysroot/usr\" \"$work/flags\"", "compile flags");
    must_bash("env -u BUSTER_SANITIZER BUSTER_TOOLCHAIN=path BUSTER_HOST_ARCH=znver5 BUSTER_DEBUG_INFO=0 BUSTER_BAKE=0 BUSTER_LINKER=lld "
        "BUSTER_SYSROOT=\"$sysroot\" BUSTER_GCC_TOOLCHAIN= BUSTER_SANITIZER=none BUSTER_BUILD_DEFINES= "
        "BUSTER_FUZZ_AVAILABLE=0 BUSTER_FUZZ_ENTRY= \"$root/build.sh\" print-compile-flags --config Release | "
        "tr '\\0' '\\n' > \"$work/wrapper-flags\"", "wrapper flags clean");
    must_bash("cmp \"$work/flags\" \"$work/wrapper-flags\"", "wrapper flags match");
    must_bash("mapfile -t flags < \"$work/flags\"; \"$clang\" \"${flags[@]}\" -c \"$work/probe.c\" -o \"$work/probe.o\" && "
        "\"$clang\" \"${flags[@]}\" -static -fuse-ld=lld -Wl,--trace \"$work/probe.o\" -o \"$work/probe\" > \"$work/link-inputs\" && "
        "while IFS= read -r input; do case \"$input\" in \"$work/probe.o\"|\"$sysroot/\"*) ;; *) "
        "echo \"sysroot fixture: link read outside its closure: $input\" >&2; exit 1 ;; esac; done < \"$work/link-inputs\" && "
        "grep -F \"$libroot/libc.a(library.o)\" \"$work/link-inputs\" > /dev/null && "
        "grep -F \"$gcc_root/crtbeginT.o\" \"$work/link-inputs\" > /dev/null && "
        "readelf -h \"$work/probe\" | grep -q 'Advanced Micro Devices X86-64'", "target link");
    if (run_bash("mapfile -t flags < \"$work/flags\"; \"$clang\" \"${flags[@]}\" -fsyntax-only \"$work/host-header.c\" > \"$work/host-header.log\" 2>&1") == 0)
    {
        fail_fixture("target compilation used host stdio.h");
    }
    must_bash("grep -q \"stdio.h.*file not found\" \"$work/host-header.log\"", "host header diagnostic");
    if (run_bash("\"$cmake\" \"-DBUSTER_C_COMPILER=$clang\" -DBUSTER_PRINT=compile-flags -DBUSTER_PRINT_OUTPUT=/dev/null "
        "-DBUSTER_HOST_ARCH=znver5 -DBUSTER_DEBUG_INFO=0 -DBUSTER_BAKE=0 -DBUSTER_LINKER=lld "
        "\"-DBUSTER_SYSROOT=$sysroot\" -DBUSTER_GCC_TOOLCHAIN=/usr -P \"$root/cmake/BusterPrint.cmake\" > \"$work/outside.log\" 2>&1") == 0)
    {
        fail_fixture("accepted GCC outside the private root");
    }
    must_bash("grep -q 'BUSTER_GCC_TOOLCHAIN must stay inside' \"$work/outside.log\"", "outside GCC diagnostic");
    must_bash("mv \"$gcc_root/libgcc.a\" \"$work/libgcc.a\" && ln -s \"$work/libgcc.a\" \"$gcc_root/libgcc.a\" && "
        "if \"$cmake\" \"-DBUSTER_C_COMPILER=$clang\" -DBUSTER_PRINT=compile-flags -DBUSTER_PRINT_OUTPUT=\"$work/escape-flags\" "
        "-DBUSTER_HOST_ARCH=znver5 -DBUSTER_DEBUG_INFO=0 -DBUSTER_BAKE=0 -DBUSTER_LINKER=lld "
        "\"-DBUSTER_SYSROOT=$sysroot\" \"-DBUSTER_GCC_TOOLCHAIN=$sysroot/usr\" -P \"$root/cmake/BusterPrint.cmake\" > \"$work/escape.log\" 2>&1; then "
        "echo 'sysroot fixture: accepted a runtime link outside the private root' >&2; exit 1; fi && "
        "grep -q 'outside its tree' \"$work/escape.log\" && "
        "rm \"$gcc_root/libgcc.a\" && mv \"$work/libgcc.a\" \"$gcc_root/libgcc.a\"", "escape link refusal");
    must_bash("mv \"$gcc_root/crtbeginT.o\" \"$work/crtbeginT.o\" && "
        "if \"$cmake\" \"-DBUSTER_C_COMPILER=$clang\" -DBUSTER_PRINT=compile-flags -DBUSTER_PRINT_OUTPUT=\"$work/missing-flags\" "
        "-DBUSTER_HOST_ARCH=znver5 -DBUSTER_DEBUG_INFO=0 -DBUSTER_BAKE=0 -DBUSTER_LINKER=lld "
        "\"-DBUSTER_SYSROOT=$sysroot\" \"-DBUSTER_GCC_TOOLCHAIN=$sysroot/usr\" -P \"$root/cmake/BusterPrint.cmake\" > \"$work/missing.log\" 2>&1; then "
        "echo 'sysroot fixture: accepted missing crtbeginT.o' >&2; exit 1; fi && "
        "grep -q 'BUSTER_SYSROOT has no crtbeginT.o' \"$work/missing.log\" && "
        "mv \"$work/crtbeginT.o\" \"$gcc_root/crtbeginT.o\"", "missing startfile refusal");
    must_bash("\"$cmake\" -S \"$root\" -B \"$work/cmake\" -G 'Ninja Multi-Config' \"-DCMAKE_C_COMPILER=$clang\" "
        "\"-DCMAKE_MAKE_PROGRAM=$ninja\" -DBUSTER_HOST_ARCH=znver5 -DBUSTER_DEBUG_INFO=0 -DBUSTER_BAKE=0 -DBUSTER_LINKER=lld "
        "\"-DBUSTER_SYSROOT=$sysroot\" \"-DBUSTER_GCC_TOOLCHAIN=$sysroot/usr\" -DBUSTER_PARALLEL_CODEGEN=1 "
        "-DBUSTER_SHIFT_SOURCE=main_unit_link.c '-DBUSTER_SHIFTS=0;16;32;48' > \"$work/configure.log\" 2>&1 || "
        "{ cat \"$work/configure.log\"; exit 1; }", "configure cmake");
    must_bash(": > \"$work/commands\" && for configuration in Release Develop; do "
        "\"$ninja\" -C \"$work/cmake\" -f \"build-$configuration.ninja\" -t commands compiler shifts call-graph-ir >> \"$work/commands\"; done", "ninja commands");
    {
        FILE* file = fopen("/dev/null", "r");
        if (file != NULL)
        {
            fclose(file);
        }
        char commands_path[4096];
        format_text(commands_path, sizeof(commands_path), "%s/commands", work);
        FILE* commands = fopen(commands_path, "r");
        if (commands == NULL)
        {
            fail_fixture("missing ninja commands");
        }
        char* line = NULL;
        size_t capacity = 0;
        ssize_t got = 0;
        long targets = 0;
        long helpers = 0;
        long parts = 0;
        seen_targets = 0;
        seen_helpers = 0;
        seen_parts = 0;
        char sysroot_flag[4096];
        char gcc_flag[4096];
        format_text(sysroot_flag, sizeof(sysroot_flag), "--sysroot=%s", sysroot);
        format_text(gcc_flag, sizeof(gcc_flag), "--gcc-toolchain=%s/usr", sysroot);
        while ((got = getline(&line, &capacity, commands)) >= 0)
        {
            size_t length = (size_t)got;
            while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r'))
            {
                length -= 1;
            }
            line[length] = 0;
            char* cleaned = malloc(length + 1);
            if (cleaned == NULL)
            {
                fail_fixture("out of memory");
            }
            size_t at = 0;
            for (size_t i = 0; i < length; i += 1)
            {
                if (line[i] != '"')
                {
                    cleaned[at++] = line[i];
                }
            }
            cleaned[at] = 0;
            if (strstr(cleaned, clang) != NULL)
            {
                if (strstr(cleaned, "/tools/codegen/") != NULL)
                {
                    if (strstr(cleaned, "--sysroot=") != NULL || strstr(cleaned, "--gcc-toolchain=") != NULL ||
                        strstr(cleaned, "-march=znver5") != NULL)
                    {
                        free(cleaned);
                        fail_fixture("host helper command carried target flags");
                    }
                    helpers += 1;
                }
                else if (strstr(cleaned, "/src/") != NULL || strstr(cleaned, "-x ir ") != NULL ||
                         strstr(cleaned, " -o Release/compiler.link ") != NULL ||
                         strstr(cleaned, " -o Release/shifts/compiler-") != NULL ||
                         strstr(cleaned, " -o Develop/compiler.link ") != NULL ||
                         strstr(cleaned, " -o Develop/shifts/compiler-") != NULL)
                {
                    if (strstr(cleaned, sysroot_flag) == NULL || strstr(cleaned, gcc_flag) == NULL)
                    {
                        free(cleaned);
                        fail_fixture("target command missed its sysroot or GCC prefix");
                    }
                    targets += 1;
                    if (strstr(cleaned, "-x ir ") != NULL)
                    {
                        parts += 1;
                    }
                }
            }
            free(cleaned);
        }
        free(line);
        fclose(commands);
        if (targets <= 40 || helpers <= 0 || parts <= 0)
        {
            fail_fixture("real graph did not produce target, helper and native-part commands");
        }
        seen_targets = targets;
        seen_helpers = helpers;
        seen_parts = parts;
        for (int configuration = 0; configuration < 2; configuration += 1)
        {
            const char* name = configuration == 0 ? "Release" : "Develop";
            char check[8192];
            format_text(check, sizeof(check),
                "tr -d '\"' < \"$work/commands\" | grep -F \" -o %s/shifts/compiler-\" | grep -F -- \"--sysroot=$sysroot\" > /dev/null",
                name);
            must_bash(check, "shift commands");
        }
    }
    must_bash("grep -F -- '-DBAKE=0' \"$work/commands\" > /dev/null", "bake flag");
    must_bash("\"$cmake\" -DBUSTER_PRINT=host-flags -DBUSTER_PRINT_OUTPUT=/dev/stdout -DBUSTER_HOST_ARCH=znver5 "
        "-P \"$root/cmake/BusterPrint.cmake\" > \"$work/native-flags\" && "
        "printf '%s\\n' -march=znver5 | cmp -s - \"$work/native-flags\"", "native host flags");
    if (packages_mode)
    {
        char package_root[4096];
        char package_records[4096];
        format_text(package_root, sizeof(package_root), "%s/package root", work);
        format_text(package_records, sizeof(package_records), "%s/package-records", work);
        export_env("package_root", package_root);
        export_env("package_records", package_records);
        must_bash("\"$bundle_tool\" sysroot \"$package_root\" \"$work/package-records\"", "package sysroot snapshot");
        must_bash("\"$cmake\" \"-DBUSTER_C_COMPILER=$clang\" -DBUSTER_PRINT=compile-flags \"-DBUSTER_PRINT_OUTPUT=$work/package-flags\" "
            "-DBUSTER_HOST_ARCH=znver5 -DBUSTER_DEBUG_INFO=0 -DBUSTER_BAKE=0 -DBUSTER_LINKER=lld "
            "\"-DBUSTER_SYSROOT=$package_root\" \"-DBUSTER_GCC_TOOLCHAIN=$package_root/usr\" -P \"$root/cmake/BusterPrint.cmake\"", "package flags");
        must_bash("mapfile -t package_flags < \"$work/package-flags\"; "
            "\"$clang\" \"${package_flags[@]}\" -H -c \"$work/package-probe.c\" -o \"$work/package-probe.o\" 2> \"$work/package-headers\"", "package compile");
        char* resource = capture_bash("\"$clang\" --print-resource-dir");
        char headers_path[4096];
        format_text(headers_path, sizeof(headers_path), "%s/package-headers", work);
        check_package_headers(headers_path, package_root, resource);
        free(resource);
        must_bash("mapfile -t package_flags < \"$work/package-flags\"; "
            "\"$clang\" \"${package_flags[@]}\" -static -fuse-ld=lld -Wl,--trace \"$work/package-probe.o\" -lm -ldl "
            "-o \"$work/package-probe\" > \"$work/package-link-inputs\" && "
            "while IFS= read -r input; do case \"$input\" in \"$work/package-probe.o\"|\"$package_root/\"*) ;; *) "
            "echo \"sysroot fixture: package link read outside its closure: $input\" >&2; exit 1 ;; esac; done < \"$work/package-link-inputs\" && "
            "grep -F 'libc.a(' \"$work/package-link-inputs\" > /dev/null && "
            "grep -F 'libgcc.a(' \"$work/package-link-inputs\" > /dev/null && "
            "grep -E '/libm[^/]*\\.a\\(' \"$work/package-link-inputs\" > /dev/null && "
            "readelf -h \"$work/package-probe\" | grep -q 'Advanced Micro Devices X86-64' && "
            "if readelf -l \"$work/package-probe\" | grep -q INTERP; then echo 'sysroot fixture: package link created a dynamic executable' >&2; exit 1; fi", "package link");
        must_bash("\"$cmake\" -S \"$root\" -B \"$work/package-cmake\" -G 'Ninja Multi-Config' \"-DCMAKE_C_COMPILER=$clang\" "
            "\"-DCMAKE_MAKE_PROGRAM=$ninja\" -DBUSTER_HOST_ARCH=znver5 -DBUSTER_DEBUG_INFO=0 -DBUSTER_BAKE=0 -DBUSTER_LINKER=lld "
            "\"-DBUSTER_SYSROOT=$package_root\" \"-DBUSTER_GCC_TOOLCHAIN=$package_root/usr\" -DBUSTER_PARALLEL_CODEGEN=1 "
            "-DBUSTER_SHIFT_SOURCE=main_unit_link.c '-DBUSTER_SHIFTS=0;16;32;48' > \"$work/package-configure.log\" 2>&1 || "
            "{ cat \"$work/package-configure.log\"; exit 1; }", "package configure");
        puts("Zen 5 package sysroot: passed (real headers, static libc/libm/libgcc link, repository CMake configuration)");
    }
    printf("Zen 5 sysroot fixtures: passed (%ld target commands, %ld host helper commands, %ld native parts)\n", seen_targets, seen_helpers, seen_parts);
    free(clang);
    free(cmake);
    free(ninja);
    return 0;
}
