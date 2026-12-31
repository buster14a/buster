// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// src/buster/tools/ci/hosted-product.c's producer and shard sides on a fake checkout, toolchain and build: a product
// that installs, every way one must be refused (digest, files, entries, identity, libraries, native, no compiler), a
// vector configuration's product (#2033), which installs only where the runner's probe qualifies, and only as the same
// target, the inventory's ownership heading on a shard, and the producer's exclusive runtime-fixture dependency check.
// No network; tiny scripts stand in for the executables.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <regex.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static char work[PATH_MAX];
static char origin[PATH_MAX];
static char checkout[PATH_MAX];
static char runner_temp[PATH_MAX];
static char env_path[PATH_MAX];
static char output_path[PATH_MAX];
static unsigned checks;

static void fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("hosted-product fixture: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void pass(void)
{
    checks += 1;
}

static int run(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    int result = 1;
    if (size >= 0 && command != NULL)
    {
        int raw = system(command);
        result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
    }
    free(command);
    return result;
}

static char* capture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (size >= 0 && command != NULL)
    {
        FILE* pipe = popen(command, "r");
        if (pipe != NULL)
        {
            size_t capacity = 4096;
            size_t length = 0;
            result = malloc(capacity + 1);
            bool ok = result != NULL;
            while (ok)
            {
                if (length == capacity)
                {
                    capacity *= 2;
                    char* grown = realloc(result, capacity + 1);
                    ok = grown != NULL;
                    if (ok)
                    {
                        result = grown;
                    }
                }
                if (ok)
                {
                    size_t got = fread(result + length, 1, capacity - length, pipe);
                    length += got;
                    if (got == 0)
                    {
                        break;
                    }
                }
            }
            if (ok && result != NULL)
            {
                while (length > 0 && (result[length - 1] == '\n' || result[length - 1] == '\r'))
                {
                    result[--length] = 0;
                }
                result[length] = 0;
            }
            else
            {
                free(result);
                result = NULL;
            }
            (void)pclose(pipe);
        }
    }
    free(command);
    return result;
}

static char* slurp(const char* path)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long length = ftell(file);
            if (length >= 0 && fseek(file, 0, SEEK_SET) == 0)
            {
                data = malloc((size_t)length + 1);
                if (data != NULL)
                {
                    size_t got = fread(data, 1, (size_t)length, file);
                    data[got] = 0;
                }
            }
        }
        fclose(file);
    }
    return data;
}

static bool write_file(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = fputs(text, file) >= 0 && fclose(file) == 0 && ok;
    }
    return ok;
}

static bool write_executable(const char* path, const char* text)
{
    return write_file(path, text) && chmod(path, 0755) == 0;
}

static bool path_exists(const char* path)
{
    struct stat info;
    return lstat(path, &info) == 0;
}

static bool regular_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool file_contains(const char* path, const char* needle)
{
    char* data = slurp(path);
    bool found = data != NULL && strstr(data, needle) != NULL;
    free(data);
    return found;
}

static bool files_equal(const char* left, const char* right)
{
    char* a = slurp(left);
    char* b = slurp(right);
    bool same = a != NULL && b != NULL && strcmp(a, b) == 0;
    free(a);
    free(b);
    return same;
}

static bool has_line_starting(const char* path, const char* prefix)
{
    char* data = slurp(path);
    bool found = false;
    if (data != NULL)
    {
        size_t length = strlen(prefix);
        char* at = data;
        while (*at != 0)
        {
            if (strncmp(at, prefix, length) == 0)
            {
                found = true;
                break;
            }
            char* newline = strchr(at, '\n');
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    free(data);
    return found;
}

static char* file_last_value(const char* path, const char* key)
{
    char* result = NULL;
    char* data = slurp(path);
    if (data != NULL)
    {
        size_t key_length = strlen(key);
        char* at = data;
        while (*at != 0)
        {
            char* newline = strchr(at, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            if (strncmp(at, key, key_length) == 0 && at[key_length] == '=')
            {
                free(result);
                result = strdup(at + key_length + 1);
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
        free(data);
    }
    return result != NULL ? result : strdup("");
}

static char* sha256_file(const char* path)
{
    char* result = capture("sha256sum '%s' | cut -c 1-64", path);
    if (result == NULL)
    {
        fail("cannot hash %s", path);
    }
    return result;
}

static void print_log_and_fail(const char* message)
{
    char log_path[PATH_MAX];
    snprintf(log_path, sizeof(log_path), "%s/log", work);
    char* log = slurp(log_path);
    fail("%s%s", message, log != NULL ? log : "");
}

static void fresh_runner(const char* commit)
{
    char runner[PATH_MAX];
    char runner_work[PATH_MAX];
    snprintf(runner, sizeof(runner), "%s/runner", work);
    snprintf(runner_work, sizeof(runner_work), "%s/runner/work", work);
    if (run("rm -rf -- '%s' && mkdir -p '%s' '%s' && git clone -q '%s' '%s' && git -C '%s' checkout -q %s",
            runner, runner_work, runner_temp, origin, checkout, checkout, commit != NULL ? commit : "HEAD") != 0)
    {
        fail("cannot create fresh runner");
    }
    write_file(env_path, "");
    write_file(output_path, "");
}

static int run_product(const char* env_prefix, const char* arguments, const char* log_path)
{
    return run("cd '%s' && set -a && . '%s' && set +a && %s src/buster/tools/ci/hosted-product %s > '%s' 2>&1",
               checkout, env_path, env_prefix != NULL ? env_prefix : "", arguments, log_path);
}

static void produce(const char* name)
{
    fresh_runner(NULL);
    char log_path[PATH_MAX];
    snprintf(log_path, sizeof(log_path), "%s/log", work);
    if (run_product(NULL, "build", log_path) != 0)
    {
        print_log_and_fail("build failed");
    }
    if (run_product(NULL, "ownership", log_path) != 0)
    {
        print_log_and_fail("ownership failed");
    }
    char product_dir[PATH_MAX];
    snprintf(product_dir, sizeof(product_dir), "%s/product", runner_temp);
    char arguments[PATH_MAX];
    snprintf(arguments, sizeof(arguments), "pack '%s'", product_dir);
    if (run_product(NULL, arguments, log_path) != 0)
    {
        print_log_and_fail("pack failed");
    }
    char product_store[PATH_MAX];
    char archive[PATH_MAX];
    char digest_path[PATH_MAX];
    snprintf(product_store, sizeof(product_store), "%s/products/%s", work, name);
    snprintf(archive, sizeof(archive), "%s/products/%s/product.tar.zst", work, name);
    snprintf(digest_path, sizeof(digest_path), "%s/products/%s.digest", work, name);
    char product_archive[PATH_MAX];
    snprintf(product_archive, sizeof(product_archive), "%s/product.tar.zst", product_dir);
    if (run("mkdir -p '%s' && cp '%s' '%s'", product_store, product_archive, archive) != 0)
    {
        fail("%s: cannot copy product", name);
    }
    char* digest = file_last_value(output_path, "digest");
    write_file(digest_path, digest);
    char* actual = sha256_file(archive);
    if (strcmp(actual, digest) != 0)
    {
        fail("%s: the output digest isn't the archive's", name);
    }
    free(actual);
    free(digest);
}

static void consume_impl(const char* env_prefix, const char* commit, int expected, const char* what,
                         const char* directory, const char* digest)
{
    fresh_runner(commit);
    char arguments[PATH_MAX * 2];
    snprintf(arguments, sizeof(arguments), "install '%s' '%s'", directory, digest);
    char log_path[PATH_MAX];
    snprintf(log_path, sizeof(log_path), "%s/log", work);
    int status = run_product(env_prefix, arguments, log_path);
    if (expected == 0)
    {
        if (status != 0)
        {
            print_log_and_fail("refused");
        }
    }
    else
    {
        if (status == 0)
        {
            print_log_and_fail("accepted");
        }
        char compiler_path[PATH_MAX];
        snprintf(compiler_path, sizeof(compiler_path), "%s/build/compiler", checkout);
        if (path_exists(compiler_path))
        {
            fail("%s: installed a compiler it refused", what);
        }
        if (has_line_starting(env_path, "BUSTER_"))
        {
            fail("%s: exported paths it refused", what);
        }
        if (!file_contains(log_path, "::error"))
        {
            print_log_and_fail("refused without an error");
        }
    }
    pass();
}

static void consume(int expected, const char* what, const char* directory, const char* digest)
{
    consume_impl(NULL, NULL, expected, what, directory, digest);
}

static char* repack(const char* name, const char* edit)
{
    char edit_dir[PATH_MAX];
    char bad_dir[PATH_MAX];
    char archive[PATH_MAX];
    char plain[PATH_MAX];
    snprintf(edit_dir, sizeof(edit_dir), "%s/edit", work);
    snprintf(bad_dir, sizeof(bad_dir), "%s/bad/%s", work, name);
    snprintf(archive, sizeof(archive), "%s/bad/%s/product.tar.zst", work, name);
    snprintf(plain, sizeof(plain), "%s/products/plain/product.tar.zst", work);
    if (run("rm -rf -- '%s' && mkdir -p '%s' '%s' && tar --zstd -xf '%s' -C '%s'",
            edit_dir, edit_dir, bad_dir, plain, edit_dir) != 0)
    {
        fail("cannot unpack plain product for %s", name);
    }
    if (run("cd '%s' && %s", edit_dir, edit) != 0)
    {
        fail("cannot edit product for %s", name);
    }
    if (run("cd '%s' && tar --zstd -cf '%s' -- *", edit_dir, archive) != 0)
    {
        fail("cannot repack %s", name);
    }
    return sha256_file(archive);
}

static char* extract_member(const char* archive, const char* member)
{
    char* data = capture("tar --zstd -xOf '%s' %s", archive, member);
    if (data == NULL)
    {
        fail("cannot extract %s", member);
    }
    return data;
}

static const char fixture_clang[] =
    "#!/usr/bin/env bash\n"
    "case \" $* \" in\n"
    "    *' -dumpversion '*) echo 23.1.4 ;;\n"
    "    *' --version '*) echo 'clang version 23.1.4 (fixture)' ;;\n"
    "    *' -dM -E '*)\n"
    "        march=\n"
    "        for argument in \"$@\"; do case \"$argument\" in -march=*) march=${argument#-march=} ;; esac; done\n"
    "        # isa.h takes the explicit vector target's flags, unless the fixture says it refuses them (#2924).\n"
    "        if [ \"$march\" != x86-64-v4 ] || [ -n \"${FIXTURE_REFUSED_TARGET:-}\" ]; then\n"
    "            echo \"isa.h: error: buster's host needs AVX-512 (fixture, -march=$march)\" >&2\n"
    "            exit 1\n"
    "        fi\n"
    "        printf '#define __x86_64__ 1\\n#define FIXTURE_MARCH_%s 1\\n' \"${march//-/_}\" ;;\n"
    "    *) echo \"fixture clang: $*\" >&2; exit 1 ;;\n"
    "esac\n"
    ;

static const char fixture_build[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "tree=\"$PWD/build/cmake/fixture-${BUSTER_HOST_ARCH:-native}-${BUSTER_SANITIZER:-none}\"\n"
    "configure()\n"
    "{\n"
    "    mkdir -p \"$tree\"\n"
    "    printf 'clang %s\\nsettings %s %s %s\\nroot %s\\n' \"$(command -v clang)\" \"${BUSTER_HOST_ARCH:-native}\" \\\n"
    "        \"${BUSTER_SANITIZER:-}\" \"${BUSTER_SANITIZER_OPTIMIZATION:-3}\" \"$PWD\" > \"$tree/build.sh.configuration\"\n"
    "}\n"
    "case \"$1\" in\n"
    "    configure) configure ;;\n"
    "    print-output) printf '%s/Release/compiler\\n' \"$tree\" ;;\n"
    "    print-compile-flags) printf -- '-march=%s\\0-O3\\0' \"${BUSTER_HOST_ARCH:-native}\" ;;\n"
    "    print-sanitizer-flags) [ -z \"${BUSTER_SANITIZER:-}\" ] || [ \"$BUSTER_SANITIZER\" = none ] || printf -- '-fsanitize=%s\\0' \"$BUSTER_SANITIZER\" ;;\n"
    "    print-sources) printf 'src/buster/app/main.c\\0' ;;\n"
    "    print-host-flags)\n"
    "        if [ \"${BUSTER_HOST_ARCH:-native}\" = vector ]; then printf -- '-march=x86-64-v4\\0-mavx512vbmi\\0'; else printf -- '-march=%s\\0' \"${BUSTER_HOST_ARCH:-native}\"; fi ;;\n"
    "    --config)\n"
    "        configure\n"
    "        [ -z \"${FIXTURE_BUILD_FAIL:-}\" ] || exit 1\n"
    "        mkdir -p \"$tree/Release\"\n"
    "        cat > \"$tree/Release/compiler\" <<'COMPILER'\n"
    "#!/usr/bin/env bash\n"
    "# The fixture's compiler: --help (the install's check that it runs), and a parallel runner of one heading (its summary\n"
    "# line as the runner's).\n"
    "case \"$1\" in\n"
    "    --help) echo 'usage: buster fixture' ;;\n"
    "    parallel)\n"
    "        script=$(sed -n '/^== /,$p' | sed '1d')\n"
    "        status=0\n"
    "        BUSTER_COMPILER=$0 bash -e -c \"$script\" || status=$?\n"
    "        passed=0 failed=0 skipped=0\n"
    "        case \"$status\" in 0) passed=1 ;; 77) skipped=1 ;; *) failed=1 ;; esac\n"
    "        printf 'parallel: 1 commands in 0.0 s, 0.0 s of CPU, at most 1 CPUs at once: %s passed, %s failed, %s skipped, 0 not started\\n' \"$passed\" \"$failed\" \"$skipped\"\n"
    "        [ \"$failed\" -eq 0 ] ;;\n"
    "    *) exit 2 ;;\n"
    "esac\n"
    "COMPILER\n"
    "        chmod +x \"$tree/Release/compiler\"\n"
    "        ln -f \"$tree/Release/compiler\" build/compiler\n"
    "        # The fixture's buster-ld, which build.sh publishes beside the compiler (#5465).\n"
    "        printf '#!/usr/bin/env bash\\n# The fixture buster-ld.\\nexit 0\\n' > \"$tree/Release/buster-ld\"\n"
    "        chmod +x \"$tree/Release/buster-ld\"\n"
    "        ln -f \"$tree/Release/buster-ld\" build/buster-ld\n"
    "        printf '[]\\n' > build/compile_commands.json ;;\n"
    "    *) echo \"fixture build.sh: $*\" >&2; exit 2 ;;\n"
    "esac\n"
    ;

static const char fixture_tests[] =
    "== Another heading\n"
    "false\n"
    "== Check unity fixture ownership without rebuilding\n"
    "test -x \"$BUSTER_COMPILER\"\n"
    "if [ -n \"${FIXTURE_OWNERSHIP_SKIP:-}\" ]; then exit 77; fi\n"
    "echo ownership checked\n"
    "== A later heading\n"
    "false\n"
    ;

static const char fixture_probe[] =
    "#!/usr/bin/env bash\n"
    "case \"${FIXTURE_PROBE:-yes}\" in\n"
    "    yes) printf 'x86-64-v4\\tyes\\navx512vbmi\\tyes\\n' ;;\n"
    "    no) printf 'x86-64-v4\\tyes\\navx512vbmi\\tno\\n'; exit 1 ;;\n"
    "    lies) printf 'x86-64-v4\\tyes\\navx512vbmi\\tno\\n' ;;\n"
    "    stops) exit 132 ;;\n"
    "esac\n"
    ;

static bool has_line_exact(const char* data, const char* line)
{
    bool found = false;
    size_t length = strlen(line);
    const char* at = data;
    while (*at != 0 && !found)
    {
        const char* newline = strchr(at, '\n');
        size_t line_length = newline != NULL ? (size_t)(newline - at) : strlen(at);
        found = line_length == length && strncmp(at, line, length) == 0;
        if (newline == NULL)
        {
            break;
        }
        at = newline + 1;
    }
    return found;
}

int main(void)
{
    char template[] = "/tmp/hosted-product.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        fail("cannot create temporary directory");
    }
    snprintf(work, sizeof(work), "%s", template);
    snprintf(origin, sizeof(origin), "%s/origin", work);
    snprintf(checkout, sizeof(checkout), "%s/runner/work/checkout", work);
    snprintf(runner_temp, sizeof(runner_temp), "%s/runner/temp", work);
    snprintf(env_path, sizeof(env_path), "%s/env", runner_temp);
    snprintf(output_path, sizeof(output_path), "%s/output", runner_temp);
    setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
    setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
    setenv("LC_ALL", "C", 1);
    char toolchain[PATH_MAX];
    char toolchain_bin[PATH_MAX];
    char product_tool[PATH_MAX];
    snprintf(toolchain, sizeof(toolchain), "%s/toolchain", work);
    snprintf(toolchain_bin, sizeof(toolchain_bin), "%s/toolchain/llvm/bin", work);
    snprintf(product_tool, sizeof(product_tool), "%s/hosted-product", work);
    if (run("mkdir -p '%s/llvm/bin' '%s/src/buster/tools/ci' '%s/src/buster' '%s/bin'",
            toolchain, origin, origin, work) != 0)
    {
        fail("cannot create fixture directories");
    }
    char lock_path[PATH_MAX];
    char clang_path[PATH_MAX];
    char llvm_config[PATH_MAX];
    snprintf(lock_path, sizeof(lock_path), "%s/hosted-tools.lock", toolchain);
    snprintf(clang_path, sizeof(clang_path), "%s/clang", toolchain_bin);
    snprintf(llvm_config, sizeof(llvm_config), "%s/llvm-config", toolchain_bin);
    write_file(lock_path, "llvm 23.1.4 fixture\n");
    if (!write_executable(clang_path, fixture_clang) ||
        !write_executable(llvm_config, "#!/usr/bin/env bash\necho 23.1.4\n"))
    {
        fail("cannot write fixture toolchain");
    }
    if (run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/hosted-product.c -o '%s'", product_tool) != 0)
    {
        fail("cannot compile hosted-product.c");
    }
    const char* old_path = getenv("PATH");
    char* tool_path = NULL;
    if (asprintf(&tool_path, "%s:%s", toolchain_bin, old_path != NULL ? old_path : "/usr/bin:/bin") < 0)
    {
        fail("out of memory");
    }
    setenv("PATH", tool_path, 1);
    char origin_tool[PATH_MAX];
    char build_sh[PATH_MAX];
    char correctness_tests[PATH_MAX];
    char gitignore[PATH_MAX];
    char host_isa[PATH_MAX];
    snprintf(origin_tool, sizeof(origin_tool), "%s/src/buster/tools/ci/hosted-product", origin);
    snprintf(build_sh, sizeof(build_sh), "%s/build.sh", origin);
    snprintf(correctness_tests, sizeof(correctness_tests), "%s/src/buster/tools/ci/correctness.tests", origin);
    snprintf(gitignore, sizeof(gitignore), "%s/.gitignore", origin);
    snprintf(host_isa, sizeof(host_isa), "%s/src/buster/isa.h", origin);
    if (run("cp '%s' '%s'", product_tool, origin_tool) != 0)
    {
        fail("cannot copy hosted-product to origin");
    }
    write_file(gitignore, "build/\n");
    write_file(host_isa, "");
    if (!write_executable(build_sh, fixture_build) || !write_file(correctness_tests, fixture_tests))
    {
        fail("cannot write origin fixture files");
    }
    if (run("git -c init.templateDir= init -q -b main '%s' && git -C '%s' add -A && "
            "git -C '%s' -c user.name=Fixture -c user.email=fixture@example.invalid commit -q -m fixture && "
            "git -C '%s' -c user.name=Fixture -c user.email=fixture@example.invalid commit -q --allow-empty -m later",
            origin, origin, origin, origin) != 0)
    {
        fail("cannot create fixture git repository");
    }
    char probe[PATH_MAX];
    char script[PATH_MAX];
    char ldd_dir[PATH_MAX];
    snprintf(probe, sizeof(probe), "%s/probe", work);
    snprintf(script, sizeof(script), "%s/heading.sh", work);
    snprintf(ldd_dir, sizeof(ldd_dir), "%s/ldd", work);
    if (!write_executable(probe, fixture_probe))
    {
        fail("cannot write probe");
    }
    setenv("RUNNER_TEMP", runner_temp, 1);
    setenv("GITHUB_ENV", env_path, 1);
    setenv("GITHUB_OUTPUT", output_path, 1);
    char summary_path[PATH_MAX];
    snprintf(summary_path, sizeof(summary_path), "%s/summary", runner_temp);
    setenv("GITHUB_STEP_SUMMARY", summary_path, 1);
    setenv("GITHUB_REPOSITORY_ID", "1421805693", 1);
    setenv("GITHUB_RUN_ID", "42", 1);
    setenv("BUSTER_HOST_ARCH", "vector", 1);
    setenv("BUSTER_SANITIZER", "none", 1);
    setenv("BUSTER_SANITIZER_OPTIMIZATION", "3", 1);
    setenv("BUSTER_VECTOR_PROBE", probe, 1);
    unsetenv("BUSTER_PRODUCT");
    unsetenv("BUSTER_COMPILER");
    unsetenv("FIXTURE_BUILD_FAIL");
    unsetenv("FIXTURE_OWNERSHIP_SKIP");
    produce("plain");
    char* packed = file_last_value(env_path, "BUSTER_PRODUCT");
    char expected_packed[PATH_MAX];
    snprintf(expected_packed, sizeof(expected_packed), "%s/product/record", runner_temp);
    char provenance[PATH_MAX];
    char summary_file[PATH_MAX];
    snprintf(provenance, sizeof(provenance), "%s/provenance/ownership", packed);
    snprintf(summary_file, sizeof(summary_file), "%s/identity/summary", packed);
    if (strcmp(packed, expected_packed) != 0 || !regular_file(provenance) || !regular_file(summary_file))
    {
        fail("the pack's record of its product: '%s'", packed);
    }
    char* first = slurp(provenance);
    if (first == NULL || strncmp(first, "passed", 6) != 0)
    {
        fail("the pack's ownership record");
    }
    free(first);
    pass();
    char plain_dir[PATH_MAX];
    char plain_archive[PATH_MAX];
    char digest_path[PATH_MAX];
    snprintf(plain_dir, sizeof(plain_dir), "%s/products/plain", work);
    snprintf(plain_archive, sizeof(plain_archive), "%s/products/plain/product.tar.zst", work);
    snprintf(digest_path, sizeof(digest_path), "%s/products/plain.digest", work);
    char* digest = slurp(digest_path);
    if (digest == NULL)
    {
        fail("cannot read plain digest");
    }
    digest[strcspn(digest, "\n")] = 0;
    consume(0, "a verified product", plain_dir, digest);
    char compiler_env[PATH_MAX];
    snprintf(compiler_env, sizeof(compiler_env), "BUSTER_COMPILER=%s/build/compiler", checkout);
    if (!has_line_starting(env_path, compiler_env))
    {
        fail("BUSTER_COMPILER is not build/compiler");
    }
    char* keys = capture("sed 's/=.*//' '%s' | LC_ALL=C sort | tr '\\n' ' '", env_path);
    if (keys == NULL || strcmp(keys, "BUSTER_COMPILER BUSTER_PRODUCT ") != 0)
    {
        fail("the install exported more than the compiler and the product: %s", keys != NULL ? keys : "");
    }
    free(keys);
    char* binary_list = capture("tar --zstd -tf '%s' | grep '^product/bin/.' | tr '\\n' ' '", plain_archive);
    if (binary_list == NULL || strcmp(binary_list, "product/bin/buster-ld product/bin/compiler ") != 0)
    {
        fail("the product holds other executables than the compiler and buster-ld");
    }
    free(binary_list);
    char* product = file_last_value(env_path, "BUSTER_PRODUCT");
    char product_ownership[PATH_MAX];
    snprintf(product_ownership, sizeof(product_ownership), "%s/provenance/ownership", product);
    char* ownership_first = slurp(product_ownership);
    if (ownership_first == NULL || strncmp(ownership_first, "passed", 6) != 0)
    {
        fail("the ownership record");
    }
    free(ownership_first);
    char installed_compiler[PATH_MAX];
    char installed_linker[PATH_MAX];
    char installed_commands[PATH_MAX];
    snprintf(installed_compiler, sizeof(installed_compiler), "%s/build/compiler", checkout);
    snprintf(installed_linker, sizeof(installed_linker), "%s/build/buster-ld", checkout);
    snprintf(installed_commands, sizeof(installed_commands), "%s/build/compile_commands.json", checkout);
    char* executable_count = capture("find '%s/build' -maxdepth 1 -type f -executable | wc -l", checkout);
    if (access(installed_compiler, X_OK) != 0 || access(installed_linker, X_OK) != 0 || !regular_file(installed_commands) ||
        executable_count == NULL || atoi(executable_count) != 2)
    {
        free(executable_count);
        fail("not installed in build/ or build holds other executables");
    }
    free(executable_count);
    pass();
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) == NULL)
    {
        fail("cannot get current directory");
    }
    char correctness[PATH_MAX];
    snprintf(correctness, sizeof(correctness), "%s/src/buster/tools/ci/correctness.tests", cwd);
    if (run("awk '/^== / { selected = $0 == \"== Check unity fixture ownership without rebuilding\" } selected' '%s' | sed 1d > '%s'",
            correctness, script) != 0)
    {
        fail("cannot extract inventory ownership heading");
    }
    int heading_status = run("cd '%s' && BUSTER_PRODUCT='%s' BUSTER_COMPILER=/bin/false bash -e '%s' > /dev/null 2>&1",
                             checkout, product, script);
    if (heading_status != 77)
    {
        fail("the inventory's ownership heading on a shared product: status %d, not 77", heading_status);
    }
    pass();
    write_file(product_ownership, "skipped\n");
    heading_status = run("cd '%s' && BUSTER_PRODUCT='%s' BUSTER_COMPILER=/bin/false bash -e '%s' > /dev/null 2>&1",
                         checkout, product, script);
    if (heading_status == 0 || heading_status == 77)
    {
        fail("the inventory skipped ownership without a passing record");
    }
    pass();
    produce("again");
    char again_archive[PATH_MAX];
    snprintf(again_archive, sizeof(again_archive), "%s/products/again/product.tar.zst", work);
    if (!files_equal(plain_archive, again_archive))
    {
        fail("packing is not reproducible");
    }
    pass();
    fresh_runner(NULL);
    char log_path[PATH_MAX];
    snprintf(log_path, sizeof(log_path), "%s/log", work);
    if (run_product("FIXTURE_BUILD_FAIL=1", "build", log_path) == 0 || has_line_starting(env_path, "BUSTER_"))
    {
        fail("a failed build passed or exported paths");
    }
    pass();
    char other_digest[128];
    {
        char* other = capture("printf other | sha256sum | cut -c 1-64");
        if (other == NULL)
        {
            fail("cannot hash other");
        }
        snprintf(other_digest, sizeof(other_digest), "%s", other);
        free(other);
    }
    consume(1, "another digest", plain_dir, other_digest);
    consume(1, "no digest", plain_dir, "");
    char bad_truncated[PATH_MAX];
    snprintf(bad_truncated, sizeof(bad_truncated), "%s/bad/truncated", work);
    if (run("mkdir -p '%s' && head -c $(($(stat -c %%s '%s') / 2)) '%s' > '%s/product.tar.zst'",
            bad_truncated, plain_archive, plain_archive, bad_truncated) != 0)
    {
        fail("cannot create truncated fixture");
    }
    consume(1, "a truncated archive", bad_truncated, digest);
    char bad_flipped[PATH_MAX];
    snprintf(bad_flipped, sizeof(bad_flipped), "%s/bad/flipped", work);
    if (run("mkdir -p '%s' && cp '%s' '%s/product.tar.zst' && printf '\\xff' | dd of='%s/product.tar.zst' bs=1 seek=100 conv=notrunc status=none",
            bad_flipped, plain_archive, bad_flipped, bad_flipped) != 0)
    {
        fail("cannot create flipped fixture");
    }
    consume(1, "a changed byte", bad_flipped, digest);
    char bad_extra[PATH_MAX];
    snprintf(bad_extra, sizeof(bad_extra), "%s/bad/extra", work);
    if (run("mkdir -p '%s' && cp '%s' '%s/'", bad_extra, plain_archive, bad_extra) != 0)
    {
        fail("cannot create extra fixture");
    }
    char extra_file[PATH_MAX];
    snprintf(extra_file, sizeof(extra_file), "%s/other", bad_extra);
    write_file(extra_file, "");
    consume(1, "an artifact with another file", bad_extra, digest);
    char bad_empty[PATH_MAX];
    snprintf(bad_empty, sizeof(bad_empty), "%s/bad/empty", work);
    if (run("mkdir -p '%s'", bad_empty) != 0)
    {
        fail("cannot create empty fixture");
    }
    consume(1, "an empty artifact", bad_empty, digest);
    const char* bad_names[] = { "changed", "unlisted", "missing", "link", "outside", "unlisted-all" };
    const char* bad_edits[] = {
        "printf x >> product/bin/compiler",
        ": > product/bin/extra",
        "rm product/compile_commands.json",
        "ln -s /bin/sh product/link",
        "printf x > outside",
        "rm product/files.sha256"
    };
    const char* bad_messages[] = {
        "a file unlike its listed hash", "an unlisted file", "a missing file",
        "a symbolic link", "a path outside product/", "no list of files"
    };
    for (size_t i = 0; i < 6; i += 1)
    {
        char bad_path[PATH_MAX];
        snprintf(bad_path, sizeof(bad_path), "%s/bad/%s", work, bad_names[i]);
        char* bad_digest = repack(bad_names[i], bad_edits[i]);
        consume(1, bad_messages[i], bad_path, bad_digest);
        free(bad_digest);
    }
    char bad_compilerless[PATH_MAX];
    snprintf(bad_compilerless, sizeof(bad_compilerless), "%s/bad/compilerless", work);
    char* compilerless_digest = repack("compilerless",
        "rm product/bin/compiler && : > product/identity/libraries && "
        "(cd product && find . -type f ! -path ./files.sha256 -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > files.sha256)");
    consume(1, "a product without a compiler", bad_compilerless, compilerless_digest);
    free(compilerless_digest);
    if (!file_contains(log_path, "lacks its compiler"))
    {
        print_log_and_fail("a product without a compiler was refused for another reason");
    }
    char bad_linkerless[PATH_MAX];
    snprintf(bad_linkerless, sizeof(bad_linkerless), "%s/bad/linkerless", work);
    char* linkerless_digest = repack("linkerless",
        "rm product/bin/buster-ld && "
        "(cd product && find . -type f ! -path ./files.sha256 -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > files.sha256)");
    consume(1, "a product without buster-ld", bad_linkerless, linkerless_digest);
    free(linkerless_digest);
    if (!file_contains(log_path, "lacks its buster-ld"))
    {
        print_log_and_fail("a product without buster-ld was refused for another reason");
    }
    char bad_identity[PATH_MAX];
    snprintf(bad_identity, sizeof(bad_identity), "%s/bad/identity", work);
    char* identity_digest = repack("identity",
        "sed -i 's/^run\\t42/run\\t41/' product/identity/summary && "
        "(cd product && find . -type f ! -path ./files.sha256 -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > files.sha256)");
    consume(1, "another identity, listed", bad_identity, identity_digest);
    free(identity_digest);
    consume_impl("GITHUB_RUN_ID=43", NULL, 1, "another run", plain_dir, digest);
    consume_impl(NULL, "HEAD~1", 1, "another revision", plain_dir, digest);
    consume_impl("BUSTER_SANITIZER=address", NULL, 1, "another sanitizer", plain_dir, digest);
    consume_impl("BUSTER_SANITIZER_OPTIMIZATION=1", NULL, 1, "another optimization", plain_dir, digest);
    write_file(lock_path, "llvm 23.1.5 fixture\n");
    consume(1, "another toolchain", plain_dir, digest);
    write_file(lock_path, "llvm 23.1.4 fixture\n");
    consume(0, "the same product again", plain_dir, digest);
    char moved_lock[PATH_MAX];
    snprintf(moved_lock, sizeof(moved_lock), "%s/moved.lock", toolchain);
    if (run("mv -- '%s' '%s'", lock_path, moved_lock) != 0)
    {
        fail("cannot move toolchain lock");
    }
    consume(1, "a clang outside the hosted toolchain", plain_dir, digest);
    fresh_runner(NULL);
    if (run_product(NULL, "build", log_path) != 0 || run_product(NULL, "ownership", log_path) != 0)
    {
        print_log_and_fail("cannot build for outside-toolchain pack");
    }
    char pack_product[PATH_MAX];
    snprintf(pack_product, sizeof(pack_product), "%s/product", runner_temp);
    char pack_arguments[PATH_MAX];
    snprintf(pack_arguments, sizeof(pack_arguments), "pack '%s'", pack_product);
    if (run_product(NULL, pack_arguments, log_path) == 0 || !file_contains(log_path, "::error"))
    {
        fail("packed with a clang outside the hosted toolchain or without an error");
    }
    pass();
    if (run("mv -- '%s' '%s'", moved_lock, lock_path) != 0)
    {
        fail("cannot restore toolchain lock");
    }
    if (run("mkdir -p '%s'", ldd_dir) != 0)
    {
        fail("cannot create ldd directory");
    }
    char ldd_script[PATH_MAX];
    snprintf(ldd_script, sizeof(ldd_script), "%s/ldd", ldd_dir);
    if (!write_executable(ldd_script, "#!/usr/bin/env bash\nprintf \"\\tlibfixture.so.1 => not found\\n\"\n"))
    {
        fail("cannot write ldd fixture");
    }
    char* ldd_path = NULL;
    if (asprintf(&ldd_path, "PATH='%s:%s'", ldd_dir, tool_path) < 0)
    {
        fail("out of memory");
    }
    consume_impl(ldd_path, NULL, 1, "a missing library", plain_dir, digest);
    free(ldd_path);
    produce("vector");
    char vector_dir[PATH_MAX];
    char vector_archive[PATH_MAX];
    char vector_digest_path[PATH_MAX];
    snprintf(vector_dir, sizeof(vector_dir), "%s/products/vector", work);
    snprintf(vector_archive, sizeof(vector_archive), "%s/products/vector/product.tar.zst", work);
    snprintf(vector_digest_path, sizeof(vector_digest_path), "%s/products/vector.digest", work);
    char* vector_digest = slurp(vector_digest_path);
    if (vector_digest == NULL)
    {
        fail("cannot read vector digest");
    }
    vector_digest[strcspn(vector_digest, "\n")] = 0;
    char* summary_member = extract_member(vector_archive, "product/identity/summary");
    if (!has_line_exact(summary_member, "host-flags\t-march=x86-64-v4 -mavx512vbmi"))
    {
        fail("the vector product's identity lacks its flags");
    }
    free(summary_member);
    char* target_member = extract_member(vector_archive, "product/identity/target");
    if (!has_line_exact(target_member, "#define FIXTURE_MARCH_x86_64_v4 1"))
    {
        fail("the vector product's identity lacks its target's macros");
    }
    free(target_member);
    char* probe_member = extract_member(vector_archive, "product/identity/probe");
    if (!has_line_exact(probe_member, "avx512vbmi\tyes"))
    {
        fail("the vector product's identity lacks the probe's answers");
    }
    free(probe_member);
    pass();
    consume(0, "a vector product on a qualifying runner", vector_dir, vector_digest);
    consume_impl("FIXTURE_PROBE=no", NULL, 1, "a vector product on a runner that lacks a feature", vector_dir, vector_digest);
    if (!file_contains(log_path, "doesn't run the vector target"))
    {
        print_log_and_fail("an unqualified runner was refused for another reason");
    }
    consume_impl("FIXTURE_PROBE=lies", NULL, 1, "a vector product on a runner whose probe answers no but passes",
                 vector_dir, vector_digest);
    consume_impl("FIXTURE_PROBE=stops", NULL, 1, "a vector product on a runner whose probe stops", vector_dir, vector_digest);
    consume_impl("BUSTER_VECTOR_PROBE=", NULL, 1, "a vector product without the probe", vector_dir, vector_digest);
    consume_impl("BUSTER_SANITIZER=address", NULL, 1, "another configuration's vector product", vector_dir, vector_digest);
    consume_impl("BUSTER_HOST_ARCH=x86-64", NULL, 1, "a product on a baseline shard, whose target is none to share",
                 vector_dir, vector_digest);
    consume_impl("FIXTURE_REFUSED_TARGET=1", NULL, 1, "a target isa.h refuses", vector_dir, vector_digest);
    if (!file_contains(log_path, "isa.h refuses the vector target"))
    {
        print_log_and_fail("a refused target was refused for another reason");
    }
    fresh_runner(NULL);
    if (run_product(NULL, "build", log_path) != 0 || run_product(NULL, "ownership", log_path) != 0 ||
        run_product("FIXTURE_PROBE=no", pack_arguments, log_path) == 0)
    {
        print_log_and_fail("a vector product packed where the probe fails");
    }
    pass();
    unsetenv("BUSTER_VECTOR_PROBE");
    fresh_runner(NULL);
    if (run_product(NULL, "build", log_path) != 0 || run_product(NULL, "ownership", log_path) != 0 ||
        run_product("BUSTER_HOST_ARCH=native", pack_arguments, log_path) == 0)
    {
        print_log_and_fail("a native product was packed");
    }
    pass();
    consume_impl("BUSTER_HOST_ARCH=native", NULL, 1, "a native shard", plain_dir, digest);
    fresh_runner(NULL);
    if (run_product(NULL, "build", log_path) != 0 || run_product(NULL, pack_arguments, log_path) == 0)
    {
        print_log_and_fail("packed without the ownership check");
    }
    pass();
    if (run_product("FIXTURE_OWNERSHIP_SKIP=1", "ownership", log_path) == 0)
    {
        fail("a skipped ownership check passed");
    }
    char ownership_record[PATH_MAX];
    snprintf(ownership_record, sizeof(ownership_record), "%s/product-ownership", runner_temp);
    if (path_exists(ownership_record))
    {
        fail("a skipped ownership check left a record");
    }
    pass();
    if (run_product(NULL, "ownership", log_path) != 0 || !regular_file(ownership_record))
    {
        fail("a passed ownership check left no record");
    }
    printf("hosted-product fixture: %u checks passed\n", checks);
    free(digest);
    free(vector_digest);
    free(product);
    free(packed);
    free(tool_path);
    return 0;
}
