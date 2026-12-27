// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Focused fixture and childless publication harness for src/buster/tools/ci/campaign-worker.c's publish_file.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define main campaign_worker_program_main
#include "../../../buster/tools/ci/campaign-worker.c"
#undef main

static char publication_directory[PATH_MAX];
static unsigned int publication_sequence;
static unsigned int publication_cases;

typedef struct PublicationCall PublicationCall;
struct PublicationCall
{
    int status;
    char diagnostic[4096];
    size_t diagnostic_length;
};

static void publication_cleanup(void);

static void publication_fail(const char* message)
{
    fprintf(stderr, "campaign-publication: %s\n", message);
    publication_cleanup();
    exit(1);
}

static void publication_expect(bool condition, const char* message)
{
    if (!condition)
    {
        publication_fail(message);
    }
}

static int publication_remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    int result = remove(path) == 0 || errno == ENOENT ? 0 : -1;
    return result;
}

static void publication_cleanup(void)
{
    if (publication_directory[0] != 0)
    {
        (void)nftw(publication_directory, publication_remove_entry, 32, FTW_DEPTH | FTW_PHYS);
        publication_directory[0] = 0;
    }
}

static void publication_unique_path(char out[PATH_MAX], const char* role)
{
    char name[64];
    int length = snprintf(name, sizeof(name), "case-%u-%s", publication_sequence, role);
    publication_sequence += 1;
    int full = length >= 0 && (size_t)length < sizeof(name) ?
               snprintf(out, PATH_MAX, "%s/%s", publication_directory, name) : -1;
    if (full < 0 || (size_t)full >= PATH_MAX)
    {
        publication_fail("path too long");
    }
}

static unsigned char* publication_content(size_t length, unsigned char seed)
{
    unsigned char* data = malloc(length == 0 ? 1 : length);
    if (data == NULL)
    {
        publication_fail("out of memory");
    }
    for (size_t i = 0; i < length; i += 1)
    {
        data[i] = (unsigned char)(seed + (unsigned char)(i * 37u) + (unsigned char)(i >> 8));
    }
    return data;
}

static bool publication_write(const char* path, const unsigned char* data, size_t length)
{
    int descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool ok = descriptor >= 0;
    size_t offset = 0;
    while (ok && offset < length)
    {
        ssize_t wrote = write(descriptor, data + offset, length - offset);
        if (wrote > 0)
        {
            offset += (size_t)wrote;
        }
        else if (wrote < 0 && errno == EINTR)
        {
            continue;
        }
        else
        {
            ok = false;
        }
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    return ok;
}

static bool publication_matches(const char* path, const unsigned char* data, size_t length)
{
    int descriptor = open(path, O_RDONLY | O_CLOEXEC);
    bool ok = descriptor >= 0;
    size_t offset = 0;
    unsigned char block[4096];
    bool reading = ok;
    while (reading)
    {
        ssize_t got = read(descriptor, block, sizeof(block));
        if (got > 0)
        {
            size_t size = (size_t)got;
            ok = offset <= length && size <= length - offset && memcmp(block, data + offset, size) == 0;
            offset += size;
            reading = ok;
        }
        else if (got == 0)
        {
            reading = false;
        }
        else if (errno != EINTR)
        {
            ok = false;
            reading = false;
        }
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    ok = ok && offset == length;
    return ok;
}

static bool publication_exists(const char* path)
{
    struct stat info;
    bool exists = stat(path, &info) == 0 && S_ISREG(info.st_mode);
    return exists;
}

static bool publication_deny_children(void)
{
#ifndef __NR_clone3
#define __NR_clone3 (-1)
#endif
    struct sock_filter filter[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (unsigned int)offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_fork, 5, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_vfork, 4, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_clone, 3, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_clone3, 2, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_execve, 1, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_execveat, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA)),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
    };
    struct sock_fprog program = {
        .len = (unsigned short)(sizeof(filter) / sizeof(filter[0])),
        .filter = filter
    };
    bool ok = prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
              prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
    return ok;
}

static int publication_publish_guarded(const char* temporary, const char* destination)
{
    int result = 0;
    if (!publication_deny_children())
    {
        fputs("campaign-publication: cannot install the child-process guard\n", stderr);
        result = 2;
    }
    if (result == 0)
    {
        publish_file(temporary, destination);
        result = 0;
    }
    return result;
}

static bool publication_call(const char* temporary, const char* destination, PublicationCall* call)
{
    call->status = 1;
    call->diagnostic[0] = 0;
    call->diagnostic_length = 0;
    int descriptors[2] = { -1, -1 };
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        bool ready = dup2(descriptors[1], STDERR_FILENO) >= 0;
        close(descriptors[1]);
        if (ready)
        {
            _exit(publication_publish_guarded(temporary, destination));
        }
        _exit(127);
    }
    if (child > 0)
    {
        close(descriptors[1]);
        bool reading = true;
        while (reading)
        {
            char block[512];
            ssize_t got = read(descriptors[0], block, sizeof(block));
            if (got > 0)
            {
                size_t available = sizeof(call->diagnostic) - 1 - call->diagnostic_length;
                size_t copied = (size_t)got < available ? (size_t)got : available;
                if (copied > 0)
                {
                    memcpy(call->diagnostic + call->diagnostic_length, block, copied);
                    call->diagnostic_length += copied;
                }
            }
            else if (got == 0)
            {
                reading = false;
            }
            else if (errno != EINTR)
            {
                ok = false;
                reading = false;
            }
        }
        close(descriptors[0]);
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (waited != child)
        {
            ok = false;
        }
        else
        {
            call->status = WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
        }
        call->diagnostic[call->diagnostic_length] = 0;
    }
    else
    {
        if (ok)
        {
            close(descriptors[0]);
            close(descriptors[1]);
        }
        ok = false;
    }
    bool result = ok && child > 0;
    return result;
}

static PublicationCall publication_execute(const char* temporary, const char* destination)
{
    PublicationCall call;
    if (!publication_call(temporary, destination, &call))
    {
        publication_fail("cannot run a publication case");
    }
    publication_cases += 1;
    return call;
}

static void publication_expect_byte(const PublicationCall* call, uint64_t zero_based_offset)
{
    char text[128];
    int length = snprintf(text, sizeof(text), "differ: byte %llu", (unsigned long long)(zero_based_offset + 1));
    publication_expect(length > 0 && (size_t)length < sizeof(text) && strstr(call->diagnostic, text) != NULL,
                       "difference diagnostic lost its byte offset");
}

static void publication_test_new_destination(void)
{
    static const size_t sizes[] = { 0, 17, BUSTER_CAMPAIGN_COMPARE_BLOCK * 2u + 123u };
    for (size_t index = 0; index < sizeof(sizes) / sizeof(sizes[0]); index += 1)
    {
        size_t length = sizes[index];
        unsigned char* data = publication_content(length, (unsigned char)(index + 1));
        char temporary[PATH_MAX];
        char destination[PATH_MAX];
        publication_unique_path(temporary, "temporary");
        publication_unique_path(destination, "destination");
        publication_expect(publication_write(temporary, data, length), "new destination: cannot write temporary");
        struct stat before;
        publication_expect(stat(temporary, &before) == 0, "new destination: cannot stat temporary");
        PublicationCall call = publication_execute(temporary, destination);
        publication_expect(call.status == 0, "new destination: publication failed");
        publication_expect(call.diagnostic_length == 0, "new destination: unexpected diagnostic");
        publication_expect(!publication_exists(temporary), "new destination: temporary survived");
        publication_expect(publication_matches(destination, data, length), "new destination: wrong contents");
        struct stat after;
        publication_expect(stat(destination, &after) == 0 && after.st_dev == before.st_dev && after.st_ino == before.st_ino,
                           "new destination: publication did not hard-link the temporary");
        free(data);
    }
}

static void publication_test_identical_destination(void)
{
    static const size_t sizes[] = { 0, 17, BUSTER_CAMPAIGN_COMPARE_BLOCK * 2u + 123u };
    for (size_t index = 0; index < sizeof(sizes) / sizeof(sizes[0]); index += 1)
    {
        size_t length = sizes[index];
        unsigned char* data = publication_content(length, (unsigned char)(index + 11));
        char temporary[PATH_MAX];
        char destination[PATH_MAX];
        publication_unique_path(temporary, "temporary");
        publication_unique_path(destination, "destination");
        publication_expect(publication_write(temporary, data, length) && publication_write(destination, data, length),
                           "identical destination: cannot write files");
        struct stat before;
        publication_expect(stat(destination, &before) == 0, "identical destination: cannot stat destination");
        PublicationCall call = publication_execute(temporary, destination);
        publication_expect(call.status == 0, "identical destination: publication failed");
        publication_expect(call.diagnostic_length == 0, "identical destination: unexpected diagnostic");
        publication_expect(!publication_exists(temporary), "identical destination: temporary survived");
        publication_expect(publication_matches(destination, data, length), "identical destination: contents changed");
        struct stat after;
        publication_expect(stat(destination, &after) == 0 && after.st_dev == before.st_dev && after.st_ino == before.st_ino &&
                           after.st_mode == before.st_mode, "identical destination: destination was replaced");
        free(data);
    }
}

static void publication_check_difference(const unsigned char* temporary_data, size_t temporary_length,
                                         const unsigned char* destination_data, size_t destination_length,
                                         uint64_t difference_offset, const char* label)
{
    char temporary[PATH_MAX];
    char destination[PATH_MAX];
    publication_unique_path(temporary, "temporary");
    publication_unique_path(destination, "destination");
    publication_expect(publication_write(temporary, temporary_data, temporary_length) &&
                       publication_write(destination, destination_data, destination_length),
                       label);
    struct stat temporary_before;
    struct stat destination_before;
    publication_expect(stat(temporary, &temporary_before) == 0 && stat(destination, &destination_before) == 0,
                       "differing destination: cannot stat inputs");
    PublicationCall call = publication_execute(temporary, destination);
    publication_expect(call.status == 1, "differing destination: expected status 1");
    publication_expect(strstr(call.diagnostic, "campaign:") != NULL && strstr(call.diagnostic, "differ: byte") != NULL,
                       "differing destination: missing diagnostic");
    publication_expect_byte(&call, difference_offset);
    publication_expect(publication_exists(temporary) && publication_matches(temporary, temporary_data, temporary_length),
                       "differing destination: temporary was changed or removed");
    publication_expect(publication_matches(destination, destination_data, destination_length),
                       "differing destination: destination was overwritten");
    struct stat temporary_after;
    struct stat destination_after;
    publication_expect(stat(temporary, &temporary_after) == 0 && stat(destination, &destination_after) == 0 &&
                       temporary_after.st_dev == temporary_before.st_dev && temporary_after.st_ino == temporary_before.st_ino &&
                       destination_after.st_dev == destination_before.st_dev && destination_after.st_ino == destination_before.st_ino,
                       "differing destination: an input inode changed");
}

static void publication_test_differing_destination(void)
{
    size_t length = BUSTER_CAMPAIGN_COMPARE_BLOCK * 2u + 123u;
    unsigned char* original = publication_content(length, 41);
    unsigned char* altered = publication_content(length, 41);
    altered[0] = (unsigned char)(altered[0] ^ 0xffu);
    publication_check_difference(original, length, altered, length, 0, "differing destination: first byte");
    altered[0] = original[0];
    altered[BUSTER_CAMPAIGN_COMPARE_BLOCK] = (unsigned char)(altered[BUSTER_CAMPAIGN_COMPARE_BLOCK] ^ 0xffu);
    publication_check_difference(original, length, altered, length, BUSTER_CAMPAIGN_COMPARE_BLOCK, "differing destination: chunk boundary");
    altered[BUSTER_CAMPAIGN_COMPARE_BLOCK] = original[BUSTER_CAMPAIGN_COMPARE_BLOCK];
    altered[length - 1] = (unsigned char)(altered[length - 1] ^ 0xffu);
    publication_check_difference(original, length, altered, length, length - 1, "differing destination: last byte");
    altered[length - 1] = original[length - 1];
    publication_check_difference(original, length - 7, original, length, length - 7, "differing destination: shorter temporary");
    publication_check_difference(original, length, original, length - 7, length - 7, "differing destination: longer temporary");
    unsigned char* empty = publication_content(0, 0);
    publication_check_difference(empty, 0, original, 1, 0, "differing destination: empty temporary");
    publication_check_difference(original, 1, empty, 0, 0, "differing destination: empty destination");
    free(empty);
    free(altered);
    free(original);
}

static void publication_test_missing_source(void)
{
    unsigned char content[] = "existing destination\n";
    char temporary[PATH_MAX];
    char destination[PATH_MAX];
    publication_unique_path(temporary, "missing-temporary");
    publication_unique_path(destination, "destination");
    publication_expect(publication_write(destination, content, sizeof(content) - 1), "missing source: cannot write destination");
    struct stat before;
    publication_expect(stat(destination, &before) == 0, "missing source: cannot stat destination");
    PublicationCall call = publication_execute(temporary, destination);
    publication_expect(call.status == 2, "missing source: expected status 2");
    publication_expect(strstr(call.diagnostic, "campaign:") != NULL && strstr(call.diagnostic, temporary) != NULL,
                       "missing source: missing diagnostic");
    publication_expect(!publication_exists(temporary), "missing source: temporary appeared");
    publication_expect(publication_matches(destination, content, sizeof(content) - 1), "missing source: destination changed");
    struct stat after;
    publication_expect(stat(destination, &after) == 0 && after.st_dev == before.st_dev && after.st_ino == before.st_ino,
                       "missing source: destination inode changed");

    char absent_temporary[PATH_MAX];
    char absent_destination[PATH_MAX];
    publication_unique_path(absent_temporary, "missing-temporary");
    publication_unique_path(absent_destination, "absent-destination");
    call = publication_execute(absent_temporary, absent_destination);
    publication_expect(call.status == 1, "missing source: absent destination expected status 1");
    publication_expect(call.diagnostic_length == 0, "missing source: absent destination unexpected diagnostic");
    publication_expect(!publication_exists(absent_temporary) && !publication_exists(absent_destination),
                       "missing source: absent destination created output");
}

static int publication_run_tests(void)
{
    int result = 0;
    char template[] = "/tmp/campaign-publication.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        fputs("campaign-publication: cannot create fixture directory\n", stderr);
        result = 1;
    }
    else
    {
        memcpy(publication_directory, template, strlen(template) + 1);
        publication_test_new_destination();
        publication_test_identical_destination();
        publication_test_differing_destination();
        publication_test_missing_source();
        publication_cleanup();
        printf("campaign publication: %u cases passed with child-process creation denied during publication\n", publication_cases);
    }
    return result;
}

int main(int argc, char** argv)
{
    int result = 0;
    if (argc == 4 && strcmp(argv[1], "publish") == 0)
    {
        result = publication_publish_guarded(argv[2], argv[3]);
    }
    else if (argc == 1)
    {
        result = publication_run_tests();
    }
    else
    {
        fputs("usage: campaign-publication\n"
              "       campaign-publication publish TEMPORARY DESTINATION\n", stderr);
        result = 2;
    }
    return result;
}
