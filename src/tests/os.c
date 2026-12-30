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
#include <tests/paths.h>
#include <tests/test.h>
#include <dirent.h>
#include <limits.h>
#if __has_feature(address_sanitizer)
#include <sanitizer/common_interface_defs.h>
#endif
#include <sched.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>

BUSTER_TEST(os_form)
{
#if __has_feature(address_sanitizer) || __has_feature(memory_sanitizer) || __has_feature(thread_sanitizer)
    // These see only what the C library's functions read and write.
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

// ---------------------------------------------------------------------------------------------------------------------
// The functions with names of their own

// No call's error, so that a caller which still asks errno would see that it has nothing to do with the call.
#define BUSTER_OS_TEST_ERRNO 12345
// The call's value is VALUE, and errno is what it was before.
#define BUSTER_OS_CHECK(call, value) \
    do \
    { \
        errno = BUSTER_OS_TEST_ERRNO; \
        const long returned = (call); \
        BUSTER_CHECK(returned == (value) && errno == BUSTER_OS_TEST_ERRNO); \
    } while (false)

// Each function's own error comes back as its value.
BUSTER_TEST(os_function_errors)
{
    char byte = 0;
    struct iovec range = { .iov_base = &byte, .iov_len = 1 };
    struct stat status;
    struct statfs system;
    struct rlimit limit;
    uint64_t mask[128] = { 0 };
    uint32_t word = 1;
    BUSTER_OS_CHECK(os_open("/none/such", O_RDONLY | O_CLOEXEC, 0), -ENOENT);
    BUSTER_OS_CHECK(os_close(-1), -EBADF);
    BUSTER_OS_CHECK(os_close_range(2, 1), -EINVAL);
    BUSTER_OS_CHECK(os_read(-1, &byte, 1), -EBADF);
    BUSTER_OS_CHECK(os_pread(-1, &byte, 1, 0), -EBADF);
    BUSTER_OS_CHECK(os_pwrite(-1, &byte, 1, 0), -EBADF);
    BUSTER_OS_CHECK(os_writev(-1, &range, 1), -EBADF);
    BUSTER_OS_CHECK(os_pwritev(-1, &range, 1, 0), -EBADF);
    BUSTER_OS_CHECK(os_fstat(-1, &status), -EBADF);
    BUSTER_OS_CHECK(os_stat("/none/such", &status), -ENOENT);
    BUSTER_OS_CHECK(os_lstat("/none/such", &status), -ENOENT);
    BUSTER_OS_CHECK(os_fstatfs(-1, &system), -EBADF);
    BUSTER_OS_CHECK(os_ftruncate(-1, 0), -EBADF);
    BUSTER_OS_CHECK(os_fallocate(-1, 0, 0, 1), -EBADF);
    BUSTER_OS_CHECK(os_flock(-1, LOCK_EX), -EBADF);
    BUSTER_OS_CHECK(os_fchmod(-1, 0600), -EBADF);
    BUSTER_OS_CHECK(os_unlink("/none/such"), -ENOENT);
    BUSTER_OS_CHECK(os_rename("/none/such", "/none/other"), -ENOENT);
    BUSTER_OS_CHECK(os_getcwd(&byte, 1), -ERANGE);
    BUSTER_OS_CHECK(os_ioctl(-1, FIONREAD, &word), -EBADF);
    BUSTER_OS_CHECK(os_mmap(0, 0, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), -EINVAL);
    BUSTER_OS_CHECK(os_munmap((void*)1, 4096), -EINVAL);
    BUSTER_OS_CHECK(os_madvise((void*)1, 4096, MADV_DONTNEED), -EINVAL);
    BUSTER_OS_CHECK(os_mprotect((void*)1, 4096, PROT_READ), -EINVAL);
    BUSTER_OS_CHECK(os_pidfd_open(-1), -EINVAL);
    BUSTER_OS_CHECK(os_getrandom(&byte, 1, ~0u), -EINVAL);
    BUSTER_OS_CHECK(os_getrlimit(1000, &limit), -EINVAL);
    BUSTER_OS_CHECK(os_prctl(-1, 0), -EINVAL);
    BUSTER_OS_CHECK(os_futex_wait(&word, 2), -EAGAIN);
    BUSTER_OS_CHECK(os_get_affinity(mask, 1), -EINVAL);
    BUSTER_OS_CHECK(os_set_affinity(mask, sizeof(mask)), -EINVAL);
    BUSTER_OS_CHECK(os_sleep(&(struct timespec){ .tv_nsec = -1 }), -EINVAL);
    // A kernel or a sandbox can refuse this one before it looks at the descriptor.
    errno = BUSTER_OS_TEST_ERRNO;
    BUSTER_CHECK(os_failed(os_process_madvise(-1, &range, 1, MADV_DONTNEED)) && errno == BUSTER_OS_TEST_ERRNO);
}

BUSTER_TEST(os_failed_values)
{
    BUSTER_CHECK(os_failed(-1) && os_failed(-ENOENT) && os_failed(-4095));
    BUSTER_CHECK(!os_failed(-4096) && !os_failed(LONG_MIN) && !os_failed(0) && !os_failed(1) && !os_failed(LONG_MAX));
    // An error that went through an int is still one.
    const int file = -ENOENT;
    BUSTER_CHECK(os_failed(file));
}

// Files, by what the C library's functions then say of them.
BUSTER_TEST(os_files)
{
    char directory[PATH_MAX];
    char first[PATH_MAX + 16];
    char second[PATH_MAX + 16];
    char link[PATH_MAX + 16];
    snprintf(directory, sizeof(directory), "%s/buster-test-os-XXXXXX", oracle_temporary_directory());
    if (BUSTER_CHECK(mkdtemp(directory) != NULL))
    {
        snprintf(first, sizeof(first), "%s/first", directory);
        snprintf(second, sizeof(second), "%s/second", directory);
        snprintf(link, sizeof(link), "%s/link", directory);
        const mode_t mask = os_umask(0);
        const int file = os_open(first, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0640);
        BUSTER_CHECK(os_umask(mask) == 0 && umask(mask) == mask);
        struct stat ours;
        struct stat theirs;
        BUSTER_CHECK(file >= 0 && stat(first, &theirs) == 0 && (theirs.st_mode & 07777) == 0640);
        BUSTER_CHECK(os_open(first, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0640) == -EEXIST);
        struct iovec parts[] = {
            { .iov_base = (char[]){ "ab" }, .iov_len = 2 },
            { .iov_base = (char[]){ "cde" }, .iov_len = 3 },
        };
        char bytes[16] = { 0 };
        BUSTER_CHECK(os_pwritev(file, parts, 2, 4) == 5 && os_writev(file, parts, 2) == 5 && os_pwrite(file, "X", 1, 1) == 1);
        BUSTER_CHECK(os_pread(file, bytes, sizeof(bytes), 0) == 9 && memcmp(bytes, "aXcdebcde", 9) == 0);
        BUSTER_CHECK(os_read(file, bytes, 1) == 1 && bytes[0] == 'b' && os_pread(file, bytes, 1, 9) == 0);
        BUSTER_CHECK(os_ftruncate(file, 5) == 0 && os_fstat(file, &ours) == 0 && ours.st_size == 5);
        const int allocated = os_fallocate(file, 0, 0, 8192);
        BUSTER_CHECK(allocated == -EOPNOTSUPP || (allocated == 0 && fstat(file, &theirs) == 0 && theirs.st_size == 8192));
        BUSTER_CHECK(os_fchmod(file, 0600) == 0 && fstat(file, &theirs) == 0 && (theirs.st_mode & 07777) == 0600);
        const int again = os_open(first, O_RDONLY | O_CLOEXEC, 0);
        BUSTER_CHECK(os_flock(file, LOCK_EX | LOCK_NB) == 0 && os_flock(again, LOCK_EX | LOCK_NB) == -EWOULDBLOCK && os_flock(file, LOCK_UN) == 0 && os_flock(again, LOCK_EX | LOCK_NB) == 0);
        BUSTER_CHECK(os_close(again) == 0);
        struct statfs system;
        struct statfs same;
        BUSTER_CHECK(os_fstatfs(file, &system) == 0 && fstatfs(file, &same) == 0 && system.f_type == same.f_type && system.f_bsize == same.f_bsize && system.f_frsize == same.f_frsize);
        BUSTER_CHECK(symlink("first", link) == 0 && os_stat(link, &ours) == 0 && S_ISREG(ours.st_mode) && ours.st_ino == theirs.st_ino && os_lstat(link, &ours) == 0 && S_ISLNK(ours.st_mode));
        BUSTER_CHECK(os_rename(first, second) == 0 && os_stat(first, &ours) == -ENOENT && os_stat(second, &ours) == 0 && ours.st_ino == theirs.st_ino);
        const long mapped = os_mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
        if (BUSTER_CHECK(!os_failed(mapped)))
        {
            uint8_t* const page = (uint8_t*)mapped;
            BUSTER_CHECK(page[1] == 'X');
            page[0] = 'z';
            BUSTER_CHECK(os_pread(file, bytes, 2, 0) == 2 && bytes[0] == 'z' && bytes[1] == 'X');
            BUSTER_CHECK(os_mprotect(page, 4096, PROT_READ) == 0 && os_madvise(page, 4096, MADV_DONTNEED) == 0 && page[0] == 'z');
            BUSTER_CHECK(os_munmap(page, 4096) == 0);
        }
        // A pipe's bytes, which the call writes through a pointer.
        int ends[2] = { -1, -1 };
        int waiting = 0;
        BUSTER_CHECK(pipe(ends) == 0 && write(ends[1], "abc", 3) == 3 && os_ioctl(ends[0], FIONREAD, &waiting) == 0 && waiting == 3);
        BUSTER_CHECK(os_close(ends[0]) == 0 && os_close(ends[1]) == 0 && os_close(file) == 0 && os_close(file) == -EBADF);
        BUSTER_CHECK(os_unlink(link) == 0 && os_unlink(second) == 0 && rmdir(directory) == 0);
    }
}

// The process and the machine.
BUSTER_TEST(os_process)
{
    char ours[4096];
    char theirs[4096];
    BUSTER_CHECK(getcwd(theirs, sizeof(theirs)) != NULL && os_getcwd(ours, sizeof(ours)) == (long)strlen(theirs) + 1 && strcmp(ours, theirs) == 0);
    BUSTER_CHECK(os_getpid() == getpid() && os_geteuid() == geteuid());
    struct rlimit limit;
    struct rlimit same;
    BUSTER_CHECK(os_getrlimit(RLIMIT_NOFILE, &limit) == 0 && getrlimit(RLIMIT_NOFILE, &same) == 0 && limit.rlim_cur == same.rlim_cur && limit.rlim_max == same.rlim_max);
    struct utsname kernel;
    struct utsname other;
    BUSTER_CHECK(os_uname(&kernel) == 0 && uname(&other) == 0 && strcmp(kernel.sysname, "Linux") == 0 && strcmp(kernel.release, other.release) == 0);
    BUSTER_CHECK(os_prctl(PR_GET_THP_DISABLE, 0) == prctl(PR_GET_THP_DISABLE, 0, 0, 0, 0));
    uint64_t mask[128] = { 0 };
    cpu_set_t set;
    const long bytes = os_get_affinity(mask, sizeof(mask));
    BUSTER_CHECK(bytes > 0 && sched_getaffinity(0, sizeof(set), &set) == 0 && memcmp(mask, &set, (size_t)bytes < sizeof(set) ? (size_t)bytes : sizeof(set)) == 0);
    BUSTER_CHECK(os_set_affinity(mask, sizeof(mask)) == 0);
    uint64_t numbers[4] = { 0 };
    BUSTER_CHECK(os_getrandom(numbers, sizeof(numbers), 0) == sizeof(numbers) && (numbers[0] != numbers[1] || numbers[2] != numbers[3]));
    uint32_t word = 0;
    BUSTER_CHECK(os_futex_wake(&word, 1) == 0);
    const int self = os_pidfd_open(os_getpid());
    BUSTER_CHECK(self >= 0 ? os_close(self) == 0 : self == -ENOSYS || self == -EPERM);
    // A page that is there has a node, one that isn't has an error in its place. A sandbox can refuse the question.
    const long mapped = os_mmap(0, 2 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (BUSTER_CHECK(!os_failed(mapped)))
    {
        uint8_t* const page = (uint8_t*)mapped;
        page[0] = 1;
        const void* const pages[2] = { page, page + 4096 };
        int nodes[2] = { -1, 0 };
        const long asked = os_page_nodes(pages, 2, nodes);
        BUSTER_CHECK(asked == 0 ? nodes[0] >= 0 && nodes[1] < 0 : asked == -ENOSYS || asked == -EPERM);
        BUSTER_CHECK(os_munmap(page, 2 * 4096) == 0);
    }
}

// The clock reads as the C library's, and goes on while the process sleeps.
BUSTER_TEST(os_clock)
{
    struct timespec before;
    struct timespec after;
    clock_gettime(CLOCK_MONOTONIC, &before);
    const uint64_t now = os_now_ns();
    clock_gettime(CLOCK_MONOTONIC, &after);
    BUSTER_CHECK((uint64_t)before.tv_sec * 1000000000u + (uint64_t)before.tv_nsec <= now && now <= (uint64_t)after.tv_sec * 1000000000u + (uint64_t)after.tv_nsec);
    BUSTER_CHECK(os_sleep(&(struct timespec){ .tv_nsec = 2000000 }) == 0 && os_now_ns() - now >= 2000000);
    clock_gettime(CLOCK_REALTIME_COARSE, &before);
    const uint64_t tick = os_clock_ns(CLOCK_REALTIME_COARSE);
    clock_gettime(CLOCK_REALTIME_COARSE, &after);
    BUSTER_CHECK((uint64_t)before.tv_sec * 1000000000u + (uint64_t)before.tv_nsec <= tick && tick <= (uint64_t)after.tv_sec * 1000000000u + (uint64_t)after.tv_nsec);
}

#if __has_feature(address_sanitizer)
// What the kernel writes past the end of a buffer is found, which only the C library's form shows to AddressSanitizer. The child's report comes here and is
// checked. It may not go where ASAN_OPTIONS says, since CI refuses whatever is there (src/buster/tools/ci/sanitizers.c, `audit`).
BUSTER_TEST(os_overflow)
{
    int ends[2];
    if (BUSTER_CHECK(pipe(ends) == 0))
    {
        const pid_t child = fork();
        if (child == 0)
        {
            close(ends[0]);
            __sanitizer_set_report_fd((void*)(intptr_t)ends[1]);
            char* const bytes = malloc(16);
            const int file = os_open("/proc/self/exe", O_RDONLY | O_CLOEXEC, 0);
            (void)os_read(file, bytes, 17);
            _exit(0);
        }
        close(ends[1]);
        // The start of the report says what happened. The rest is read too, so that the child can write it.
        char report[4096] = { 0 };
        char rest[4096];
        size_t length = 0;
        ssize_t got = 1;
        while (child > 0 && got > 0)
        {
            const size_t room = sizeof(report) - 1 - length;
            got = read(ends[0], room > 0 ? report + length : rest, room > 0 ? room : sizeof(rest));
            length += room > 0 && got > 0 ? (size_t)got : 0;
        }
        close(ends[0]);
        int status = 0;
        BUSTER_CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) != 0);
        BUSTER_CHECK(strstr(report, "AddressSanitizer: heap-buffer-overflow") != NULL && strstr(report, "WRITE of size 17") != NULL);
    }
}
#endif
