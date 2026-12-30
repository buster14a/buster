// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tests of `os`: what a call of the kernel returns, by the form of os.h that this build has. An ordinary build tests both, since module-tests
// builds this file twice. A sanitizer's build has the form that os.h picks for it, and the first test says whether that is the right one.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#if defined(BUSTER_WF_LIBC_SYSCALLS)
#define BUSTER_OS_TEST_ASKED 1
#else
#define BUSTER_OS_TEST_ASKED 0
#endif
#include <buster/os.h>
#include <tests/test.h>
#include <dirent.h>
#include <limits.h>
#include <sched.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>

BUSTER_TEST(os_form)
{
#if __has_feature(memory_sanitizer) || __has_feature(thread_sanitizer)
    // These two see only what the C library's functions write.
    BUSTER_CHECK(BUSTER_WF_LIBC_SYSCALLS == 1);
#else
    BUSTER_CHECK(BUSTER_WF_LIBC_SYSCALLS == BUSTER_OS_TEST_ASKED);
#endif
}

// An error is its number below zero, whatever the call.
BUSTER_TEST(os_errors)
{
    char byte = 0;
    struct stat status;
    BUSTER_CHECK(wf_sys_call6(SYS_openat, AT_FDCWD, (long)"/none/such", O_RDONLY, 0, 0, 0) == -ENOENT);
    BUSTER_CHECK(wf_sys_call3(SYS_close, -1, 0, 0) == -EBADF);
    BUSTER_CHECK(wf_sys_call3(SYS_read, -1, (long)&byte, 1) == -EBADF);
    BUSTER_CHECK(wf_sys_call6(SYS_pread64, -1, (long)&byte, 1, 0, 0, 0) == -EBADF);
    BUSTER_CHECK(wf_sys_call3(SYS_write, -1, (long)&byte, 1) == -EBADF);
    BUSTER_CHECK(wf_sys_call3(SYS_fstat, -1, (long)&status, 0) == -EBADF);
    BUSTER_CHECK(wf_sys_call3(SYS_stat, (long)"/none/such", (long)&status, 0) == -ENOENT);
    BUSTER_CHECK(wf_sys_call6(SYS_newfstatat, AT_FDCWD, (long)"/none/such", (long)&status, 0, 0, 0) == -ENOENT);
    BUSTER_CHECK(wf_sys_call3(SYS_ftruncate, -1, 0, 0) == -EBADF);
    BUSTER_CHECK(wf_sys_call3(SYS_access, (long)"/none/such", F_OK, 0) == -ENOENT);
    BUSTER_CHECK(wf_sys_call6(SYS_readlinkat, AT_FDCWD, (long)"/", (long)&byte, 1, 0, 0) == -EINVAL);
    BUSTER_CHECK(wf_sys_call3(SYS_unlink, (long)"/none/such", 0, 0) == -ENOENT);
    BUSTER_CHECK(wf_sys_call3(SYS_rename, (long)"/none/such", (long)"/none/other", 0) == -ENOENT);
    BUSTER_CHECK(wf_sys_call6(SYS_mmap, 0, 0, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == -EINVAL);
    BUSTER_CHECK(wf_sys_call3(SYS_munmap, 1, 4096, 0) == -EINVAL);
    BUSTER_CHECK(wf_sys_call3(SYS_getcwd, (long)&byte, 1, 0) == -ERANGE);
    BUSTER_CHECK(wf_sys_call3(SYS_getdents64, -1, (long)&byte, 1) == -EBADF);
}

// What a call returns or writes, against the C library's own functions.
BUSTER_TEST(os_results)
{
    BUSTER_CHECK(wf_sys_call3(SYS_getpid, 0, 0, 0) == getpid());
    char ours[4096];
    char theirs[4096];
    if (BUSTER_CHECK(getcwd(theirs, sizeof(theirs)) != NULL))
    {
        // The kernel counts the zero at the end.
        BUSTER_CHECK(wf_sys_call3(SYS_getcwd, (long)ours, sizeof(ours), 0) == (long)strlen(theirs) + 1 && strcmp(ours, theirs) == 0);
    }
    const ssize_t length = readlink("/proc/self/exe", theirs, sizeof(theirs));
    BUSTER_CHECK(length > 0 && wf_sys_call6(SYS_readlinkat, AT_FDCWD, (long)"/proc/self/exe", (long)ours, sizeof(ours), 0, 0) == length && memcmp(ours, theirs, (size_t)length) == 0);
    struct stat by_path;
    struct stat by_file;
    const long file = wf_sys_call6(SYS_openat, AT_FDCWD, (long)"/proc/self/exe", O_RDONLY | O_CLOEXEC, 0, 0, 0);
    BUSTER_CHECK(file >= 0 && wf_sys_call3(SYS_fstat, file, (long)&by_file, 0) == 0 && stat("/proc/self/exe", &by_path) == 0 && by_file.st_ino == by_path.st_ino && by_file.st_size == by_path.st_size);
    unsigned char magic[4] = { 0 };
    BUSTER_CHECK(wf_sys_call6(SYS_pread64, file, (long)magic, 3, 1, 0, 0) == 3 && memcmp(magic, "ELF", 3) == 0);
    const long mapped = wf_sys_call6(SYS_mmap, 0, 4096, PROT_READ, MAP_PRIVATE, file, 0);
    BUSTER_CHECK(wf_sys_result(mapped) != -1 && memcmp((const void*)mapped, "\177ELF", 4) == 0);
    BUSTER_CHECK(wf_sys_call3(SYS_munmap, mapped, 4096, 0) == 0);
    BUSTER_CHECK(wf_sys_call3(SYS_close, file, 0, 0) == 0);
    BUSTER_CHECK(wf_sys_call3(SYS_close, file, 0, 0) == -EBADF);
}

BUSTER_TEST(os_pipe)
{
    int ends[2] = { -1, -1 };
    char read_back[8] = { 0 };
    struct iovec parts[] = {
        { .iov_base = (char[]){ "ab" }, .iov_len = 2 },
        { .iov_base = (char[]){ "cde" }, .iov_len = 3 },
    };
    if (BUSTER_CHECK(pipe(ends) == 0))
    {
        BUSTER_CHECK(wf_sys_call3(SYS_write, ends[1], (long)"xy", 2) == 2);
        BUSTER_CHECK(wf_sys_call3(SYS_writev, ends[1], (long)parts, 2) == 5);
        BUSTER_CHECK(wf_sys_call3(SYS_read, ends[0], (long)read_back, sizeof(read_back)) == 7 && memcmp(read_back, "xyabcde", 8) == 0);
        close(ends[1]);
        BUSTER_CHECK(wf_sys_call3(SYS_read, ends[0], (long)read_back, sizeof(read_back)) == 0);
        close(ends[0]);
    }
}

// Calls without a wrapper of their own that write memory: a sanitizer has to know what the kernel wrote.
BUSTER_TEST(os_other_calls)
{
    cpu_set_t ours;
    cpu_set_t theirs;
    CPU_ZERO(&theirs);
    const long bytes = wf_sys_call3(SYS_sched_getaffinity, 0, sizeof(ours), (long)&ours);
    BUSTER_CHECK(bytes > 0 && sched_getaffinity(0, sizeof(theirs), &theirs) == 0 && memcmp(&ours, &theirs, (size_t)bytes) == 0);
    const long directory = wf_sys_call6(SYS_openat, AT_FDCWD, (long)"/proc/self", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, 0, 0);
    _Alignas(16) char entries[4096];
    const long filled = wf_sys_call3(SYS_getdents64, directory, (long)entries, sizeof(entries));
    uint32_t dots = 0;
    for (long at = 0; at < filled;)
    {
        const struct dirent64* const entry = (const struct dirent64*)(const void*)(entries + at);
        dots += strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 ? 1 : 0;
        at += entry->d_reclen;
    }
    BUSTER_CHECK(filled > 0 && dots == 2);
    BUSTER_CHECK(wf_sys_call3(SYS_close, directory, 0, 0) == 0);
}

// The kernel's errors are the last 4,095 numbers. The next one is a value, and so is every address.
BUSTER_TEST(os_result)
{
    BUSTER_CHECK(wf_sys_result(-1) == -1 && wf_sys_result(-ENOENT) == -1 && wf_sys_result(-4095) == -1);
    BUSTER_CHECK(wf_sys_result(-4096) == -4096 && wf_sys_result(LONG_MIN) == LONG_MIN);
    BUSTER_CHECK(wf_sys_result(0) == 0 && wf_sys_result(1) == 1 && wf_sys_result(LONG_MAX) == LONG_MAX);
}

static uint32_t os_test_starts;

static void os_test_start(void)
{
    os_test_starts += 1;
    wf_libc_late = false;
}

BUSTER_TEST(os_late_start)
{
    // In a program that starts through the C library nothing is late.
    BUSTER_CHECK(!wf_libc_late && wf_libc_late_init == NULL);
    wf_libc_need();
    wf_libc_late_init = os_test_start;
    wf_libc_need();
    BUSTER_CHECK(os_test_starts == 0);
    wf_libc_late = true;
    wf_libc_need();
    wf_libc_need();
    BUSTER_CHECK(os_test_starts == 1);
    wf_libc_late_init = NULL;
}

static uint64_t os_test_random(uint64_t* state)
{
    *state = *state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return *state >> 20;
}

static bool os_test_same_time(const WfLocalTime* ours, const struct tm* theirs)
{
    return ours->year == theirs->tm_year + 1900 && ours->month == (uint32_t)theirs->tm_mon && ours->day == (uint32_t)theirs->tm_mday &&
           ours->hour == (uint32_t)theirs->tm_hour && ours->minute == (uint32_t)theirs->tm_min && ours->second == (uint32_t)theirs->tm_sec;
}

BUSTER_TEST(os_calendar)
{
    uint64_t state = 1;
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < 200000; i += 1)
    {
        // From the year -1200 to 5100, and each day around 1970 and 2000.
        const time_t seconds = i < 100000 ? (time_t)(os_test_random(&state) % UINT64_C(200000000000)) - INT64_C(100000000000) : ((time_t)i - 130000) * 43201;
        struct tm theirs;
        const WfLocalTime ours = wf_os_calendar(seconds);
        wrong += gmtime_r(&seconds, &theirs) == NULL || !os_test_same_time(&ours, &theirs) ? 1 : 0;
    }
    BUSTER_CHECK(wrong == 0);
}

// What a zone's table says, against the C library's reading of the same file. A file that isn't there is left out: some hosts have no zones.
BUSTER_TEST(os_zones)
{
    static const char* const names[] = {
        "Africa/Casablanca", "America/New_York", "America/Sao_Paulo", "America/St_Johns", "Asia/Kolkata", "Asia/Tehran", "Asia/Tokyo",
        "Australia/Lord_Howe", "Etc/GMT+12", "Etc/UTC", "Europe/Dublin", "Europe/London", "Europe/Madrid", "Pacific/Apia", "Pacific/Kiritimati",
        "right/Europe/Madrid",
    };
    uint64_t state = 2;
    uint32_t wrong = 0;
    uint32_t cut = 0;
    for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        char path[128];
        snprintf(path, sizeof(path), ":/usr/share/zoneinfo/%s", names[i]);
        uint8_t zone[16384];
        const int file = open(path + 1, O_RDONLY);
        const ssize_t size = file >= 0 ? read(file, zone, sizeof(zone)) : -1;
        if (file >= 0)
        {
            close(file);
        }
        if (size > 0)
        {
            setenv("TZ", path, 1);
            tzset();
            for (uint32_t k = 0; k < 3000; k += 1)
            {
                const time_t seconds = (time_t)(os_test_random(&state) % UINT64_C(10000000000)) - INT64_C(4000000000); // 1843 to 2160
                struct tm theirs;
                int32_t offset = 0;
                if (wf_os_zone_offset(zone, (size_t)size, seconds, &offset))
                {
                    wrong += localtime_r(&seconds, &theirs) == NULL || theirs.tm_gmtoff != offset ? 1 : 0;
                }
            }
            // A file that ends too early has no answer, and none of it is read behind its end.
            for (ssize_t length = 0; length < size; length += 1)
            {
                uint8_t* const part = malloc((size_t)length + 1);
                int32_t offset = 0;
                memcpy(part, zone, (size_t)length);
                cut += zone[size - 1] == '\n' && wf_os_zone_offset(part, (size_t)length, 1000000000, &offset) && length < size - 64 ? 1 : 0;
                free(part);
            }
        }
    }
    unsetenv("TZ");
    tzset();
    BUSTER_CHECK(wrong == 0);
    BUSTER_CHECK(cut == 0);
}

BUSTER_TEST(os_local_time)
{
    char* plain[] = { (char[]){ "HOME=/" }, (char[]){ "TZX=1" }, NULL };
    char* set[] = { (char[]){ "TZ=Asia/Tokyo" }, NULL };
    const time_t now = time(NULL);
    WfLocalTime ours;
    BUSTER_CHECK(wf_os_now() - now <= 1);
    // The C library has started: it is asked.
    BUSTER_CHECK(!wf_os_local_time(now, &ours));
    wf_libc_late = true;
    BUSTER_CHECK(wf_os_now() - now <= 1);
    wf_libc_late_environment = set;
    BUSTER_CHECK(!wf_os_local_time(now, &ours));
    wf_libc_late_environment = plain;
    struct tm theirs;
    BUSTER_CHECK(!wf_os_local_time(now, &ours) || (localtime_r(&now, &theirs) != NULL && os_test_same_time(&ours, &theirs)));
    wf_libc_late_environment = NULL;
    wf_libc_late = false;
}

static void os_test_at_exit(void)
{
    _exit(9);
}

// The process ends at once, with the status given, and nothing that the C library would do at its end runs.
BUSTER_TEST(os_exit)
{
    const pid_t child = fork();
    if (child == 0)
    {
        atexit(os_test_at_exit);
        wf_sys_exit(37);
    }
    int status = 0;
    BUSTER_CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 37);
}
