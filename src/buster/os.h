// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The only way to the system (docs/hosts.md, "The system layer"): Linux/x86-64's system calls, and the gate in front of the glibc
// functions that need glibc's start-up to have run (#4961).
//
// buster-cc is entered at its own start symbol and compiles before glibc has initialised
// (src/buster/app/cc_start.c): on the 9700X a static glibc program that only returns costs 0.168 M cycles and
// 26 page faults a process, one that enters at its own symbol and exits 0.029 M and 1. Until glibc has started
// there is no thread pointer, no errno, no allocator, no stdio, and glibc's string functions are unrelocated
// IFUNCs. So the engine reaches the kernel through the inline calls below, which leave errno alone, and a glibc
// function that needs the start-up is called behind wf_libc_need(), which runs that start-up first, once, in place.
// In every other program wf_libc_late stays false and the gate is one predicted branch.
//
// Clang's static analyzer and the sanitizers can't see through an inline `syscall`: the analyzer reads a struct stat
// that fstat filled as garbage, MSan reports a read() buffer as uninitialised, since neither knows what the kernel
// wrote, and ASan misses a read() past a buffer's end. Under those, BUSTER_WF_LIBC_SYSCALLS is 1 and the two calls below
// take glibc's wrappers, which the analyzer models and the sanitizers intercept, and return what the kernel does
// (#5465), with errno as it was. Every other build, buster-cc's among them, keeps the inline calls.
//
// The base and the linker call the os_* functions at the end. Each returns what the kernel does: a value, or an error
// from -4,095 to -1, for which os_failed() is the test. None changes errno, in either form, so a caller that still
// reads it goes wrong in every build.
#pragma once

#include "base.h"
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <linux/futex.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(leak_sanitizer)
#include <sanitizer/lsan_interface.h>
#endif
#if __has_feature(address_sanitizer) || __has_feature(memory_sanitizer) || __has_feature(thread_sanitizer)
#include <sanitizer/linux_syscall_hooks.h>
#endif
#elif defined(__SANITIZE_ADDRESS__)
#include <sanitizer/lsan_interface.h>
#endif

#if defined(__clang_analyzer__)
#define BUSTER_WF_LIBC_SYSCALLS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(memory_sanitizer) || __has_feature(thread_sanitizer)
#define BUSTER_WF_LIBC_SYSCALLS 1
#endif
#endif

#ifndef BUSTER_WF_LIBC_SYSCALLS
#define BUSTER_WF_LIBC_SYSCALLS 0
#endif

// The drivers leave by exit_group, past atexit, where LeakSanitizer checks a process: under ASan (or LSan alone) the
// exit below checks first, as the end of the process would, so that `detect_leaks=1` checks the drivers at all (#5467).
// The engine's arenas are mmap'd and LeakSanitizer tracks only the allocator's blocks.
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(leak_sanitizer)
#define BUSTER_WF_LEAK_CHECK 1
#endif
#elif defined(__SANITIZE_ADDRESS__)
#define BUSTER_WF_LEAK_CHECK 1
#endif

#ifndef BUSTER_WF_LEAK_CHECK
#define BUSTER_WF_LEAK_CHECK 0
#endif

// True while glibc has not initialised: set and cleared by the driver that owns the entry point.
extern bool wf_libc_late;
extern void (*wf_libc_late_init)(void);

static inline void wf_libc_need(void)
{
    if (BUSTER_UNLIKELY(wf_libc_late))
    {
        wf_libc_late_init();
    }
}

#if BUSTER_WF_LIBC_SYSCALLS
// The kernel's call `number` through glibc's wrapper of it, returning the kernel's value: -errno for an error. Each
// caller passes a constant number, so the switch folds to the one wrapper. The calls the engine makes through
// syscall() itself go to glibc's syscall(), which no sanitizer intercepts: for the ones that write memory, the
// sanitizer's hook marks what the kernel wrote.
static inline long wf_sys_call6(long number, long a0, long a1, long a2, long a3, long a4, long a5)
{
    const int before = errno;
    long result;
    switch (number)
    {
        case SYS_openat:
            result = openat((int)a0, (const char*)a1, (int)a2, (mode_t)a3);
            break;
        case SYS_close:
            result = close((int)a0);
            break;
        case SYS_read:
            result = read((int)a0, (void*)a1, (size_t)a2);
            break;
        case SYS_pread64:
            result = pread((int)a0, (void*)a1, (size_t)a2, (off_t)a3);
            break;
        case SYS_write:
            result = write((int)a0, (const void*)a1, (size_t)a2);
            break;
        case SYS_pwrite64:
            result = pwrite((int)a0, (const void*)a1, (size_t)a2, (off_t)a3);
            break;
        case SYS_writev:
            result = writev((int)a0, (const struct iovec*)a1, (int)a2);
            break;
        case SYS_pwritev:
            result = pwritev((int)a0, (const struct iovec*)a1, (int)a2, (off_t)a3);
            break;
        case SYS_fstat:
            result = fstat((int)a0, (struct stat*)a1);
            break;
        case SYS_stat:
            result = stat((const char*)a0, (struct stat*)a1);
            break;
        case SYS_newfstatat:
            result = fstatat((int)a0, (const char*)a1, (struct stat*)a2, (int)a3);
            break;
        case SYS_fstatfs:
            result = fstatfs((int)a0, (struct statfs*)a1);
            break;
        case SYS_ftruncate:
            result = ftruncate((int)a0, (off_t)a1);
            break;
        case SYS_utimensat:
            // glibc's utimensat refuses the null path that the kernel's takes for the open file itself.
            result = a1 == 0 ? futimens((int)a0, (const struct timespec*)a2) : utimensat((int)a0, (const char*)a1, (const struct timespec*)a2, (int)a3);
            break;
        case SYS_access:
            result = access((const char*)a0, (int)a1);
            break;
        case SYS_faccessat:
        case SYS_faccessat2:
            result = faccessat((int)a0, (const char*)a1, (int)a2, (int)a3);
            break;
        case SYS_mmap:
            result = (long)mmap((void*)a0, (size_t)a1, (int)a2, (int)a3, (int)a4, (off_t)a5);
            break;
        case SYS_munmap:
            result = munmap((void*)a0, (size_t)a1);
            break;
        case SYS_madvise:
            result = madvise((void*)a0, (size_t)a1, (int)a2);
            break;
        case SYS_mprotect:
            result = mprotect((void*)a0, (size_t)a1, (int)a2);
            break;
        case SYS_unlink:
            result = unlink((const char*)a0);
            break;
        case SYS_rename:
            result = rename((const char*)a0, (const char*)a1);
            break;
        case SYS_getpid:
            result = getpid();
            break;
        case SYS_getrandom:
            result = getrandom((void*)a0, (size_t)a1, (unsigned)a2);
            break;
        case SYS_uname:
            result = uname((struct utsname*)a0);
            break;
        case SYS_ioctl:
            result = ioctl((int)a0, (unsigned long)a1, (void*)a2);
            break;
        case SYS_getcwd:
            result = getcwd((char*)a0, (size_t)a1) != NULL ? (long)(strlen((const char*)a0) + 1u) : -1;
            break;
        case SYS_readlinkat:
            result = readlinkat((int)a0, (const char*)a1, (char*)a2, (size_t)a3);
            break;
        case SYS_execve:
            result = execve((const char*)a0, (char* const*)a1, (char* const*)a2);
            break;
        case SYS_exit_group:
            _exit((int)a0);
            break;
        default:
            result = syscall(number, a0, a1, a2, a3, a4, a5);
#if defined(__sanitizer_syscall_post_getdents64)
            if (number == SYS_getdents64)
            {
                __sanitizer_syscall_post_getdents64(result, a0, a1, a2);
            }
            else if (number == SYS_sched_getaffinity)
            {
                __sanitizer_syscall_post_sched_getaffinity(result, a0, a1, a2);
            }
            else if (number == SYS_prlimit64)
            {
                __sanitizer_syscall_post_prlimit64(result, a0, a1, a2, a3);
            }
            else if (number == SYS_move_pages)
            {
                __sanitizer_syscall_post_move_pages(result, a0, a1, a2, a3, a4, a5);
            }
#endif
            break;
    }
    const long returned = result == -1 ? -(long)errno : result;
    errno = before;
    return returned;
}

static inline long wf_sys_call3(long number, long a0, long a1, long a2)
{
    return wf_sys_call6(number, a0, a1, a2, 0, 0, 0);
}
#else
static inline long wf_sys_call3(long number, long a0, long a1, long a2)
{
    long result = number;
    __asm__ volatile("syscall" : "+a"(result) : "D"(a0), "S"(a1), "d"(a2) : "rcx", "r11", "memory");
    return result;
}

static inline long wf_sys_call6(long number, long a0, long a1, long a2, long a3, long a4, long a5)
{
    long result = number;
    register long r10 __asm__("r10") = a3;
    register long r8 __asm__("r8") = a4;
    register long r9 __asm__("r9") = a5;
    __asm__ volatile("syscall" : "+a"(result) : "D"(a0), "S"(a1), "d"(a2), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return result;
}
#endif

// Whether `result`, a call's, is an error: the kernel returns -errno in [-4095, -1].
static inline bool os_failed(long result)
{
    return (unsigned long)result >= (unsigned long)-4095L;
}

static inline long wf_sys_result(long raw)
{
    return os_failed(raw) ? -1L : raw;
}

__attribute__((noreturn)) static inline void wf_sys_exit(int code)
{
#if BUSTER_WF_LEAK_CHECK
    __lsan_do_leak_check();
#endif
    for (;;)
    {
        (void)wf_sys_call3(SYS_exit_group, code, 0, 0);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The calls by their names, for the base and the linker. The engine has names of its own (compiler/os_names.h).

static inline int os_open(const char* path, int flags, mode_t mode)
{
    return (int)wf_sys_call6(SYS_openat, AT_FDCWD, (long)path, flags, (long)mode, 0, 0);
}

static inline int os_close(int file)
{
    return (int)wf_sys_call3(SYS_close, file, 0, 0);
}

static inline int os_close_range(unsigned first, unsigned last)
{
    return (int)wf_sys_call3(SYS_close_range, (long)first, (long)last, 0);
}

static inline long os_read(int file, void* bytes, size_t count)
{
    return wf_sys_call3(SYS_read, file, (long)bytes, (long)count);
}

static inline long os_pread(int file, void* bytes, size_t count, off_t offset)
{
    return wf_sys_call6(SYS_pread64, file, (long)bytes, (long)count, (long)offset, 0, 0);
}

static inline long os_pwrite(int file, const void* bytes, size_t count, off_t offset)
{
    return wf_sys_call6(SYS_pwrite64, file, (long)bytes, (long)count, (long)offset, 0, 0);
}

static inline long os_writev(int file, const struct iovec* ranges, int count)
{
    return wf_sys_call3(SYS_writev, file, (long)ranges, count);
}

// The kernel takes the offset in two halves of its registers, of which x86-64 needs the first alone.
static inline long os_pwritev(int file, const struct iovec* ranges, int count, off_t offset)
{
    return wf_sys_call6(SYS_pwritev, file, (long)ranges, count, (long)offset, 0, 0);
}

static inline int os_fstat(int file, struct stat* status)
{
    return (int)wf_sys_call3(SYS_fstat, file, (long)status, 0);
}

static inline int os_stat(const char* path, struct stat* status)
{
    return (int)wf_sys_call6(SYS_newfstatat, AT_FDCWD, (long)path, (long)status, 0, 0, 0);
}

static inline int os_lstat(const char* path, struct stat* status)
{
    return (int)wf_sys_call6(SYS_newfstatat, AT_FDCWD, (long)path, (long)status, AT_SYMLINK_NOFOLLOW, 0, 0);
}

static inline int os_fstatfs(int file, struct statfs* status)
{
    return (int)wf_sys_call3(SYS_fstatfs, file, (long)status, 0);
}

static inline int os_ftruncate(int file, off_t size)
{
    return (int)wf_sys_call3(SYS_ftruncate, file, (long)size, 0);
}

static inline int os_fallocate(int file, int mode, off_t offset, off_t size)
{
    return (int)wf_sys_call6(SYS_fallocate, file, mode, (long)offset, (long)size, 0, 0);
}

static inline int os_flock(int file, int operation)
{
    return (int)wf_sys_call3(SYS_flock, file, operation, 0);
}

static inline int os_fchmod(int file, mode_t mode)
{
    return (int)wf_sys_call3(SYS_fchmod, file, (long)mode, 0);
}

// Returns the mask before. It can't fail.
static inline mode_t os_umask(mode_t mask)
{
    return (mode_t)wf_sys_call3(SYS_umask, (long)mask, 0, 0);
}

static inline int os_unlink(const char* path)
{
    return (int)wf_sys_call3(SYS_unlink, (long)path, 0, 0);
}

static inline int os_rename(const char* from, const char* to)
{
    return (int)wf_sys_call3(SYS_rename, (long)from, (long)to, 0);
}

// Returns the path's bytes, its zero among them.
static inline long os_getcwd(char* path, size_t size)
{
    return wf_sys_call3(SYS_getcwd, (long)path, (long)size, 0);
}

static inline long os_ioctl(int file, unsigned long request, void* argument)
{
    return wf_sys_call3(SYS_ioctl, file, (long)request, (long)argument);
}

// The mapping's address, or an error: a pointer only once os_failed() has said that it is one.
static inline long os_mmap(void* address, size_t size, int protection, int flags, int file, off_t offset)
{
    return wf_sys_call6(SYS_mmap, (long)address, (long)size, protection, flags, file, (long)offset);
}

static inline int os_munmap(void* address, size_t size)
{
    return (int)wf_sys_call3(SYS_munmap, (long)address, (long)size, 0);
}

static inline int os_madvise(void* address, size_t size, int advice)
{
    return (int)wf_sys_call3(SYS_madvise, (long)address, (long)size, advice);
}

static inline int os_mprotect(void* address, size_t size, int protection)
{
    return (int)wf_sys_call3(SYS_mprotect, (long)address, (long)size, protection);
}

// Returns the bytes advised.
static inline long os_process_madvise(int process_file, const struct iovec* ranges, size_t count, int advice)
{
    return wf_sys_call6(SYS_process_madvise, process_file, (long)ranges, (long)count, advice, 0, 0);
}

static inline int os_pidfd_open(pid_t process)
{
    return (int)wf_sys_call3(SYS_pidfd_open, process, 0, 0);
}

// The node of each of `count` pages of this process, or an error in its place.
static inline long os_page_nodes(const void* const* pages, size_t count, int* nodes)
{
    return wf_sys_call6(SYS_move_pages, 0, (long)count, (long)pages, 0, (long)nodes, 0);
}

// Returns the bytes that it wrote.
static inline long os_getrandom(void* bytes, size_t count, unsigned flags)
{
    return wf_sys_call3(SYS_getrandom, (long)bytes, (long)count, (long)flags);
}

static inline int os_getrlimit(int resource, struct rlimit* limit)
{
    return (int)wf_sys_call6(SYS_prlimit64, 0, resource, 0, (long)limit, 0, 0);
}

static inline int os_prctl(int operation, unsigned long argument)
{
    return (int)wf_sys_call6(SYS_prctl, operation, (long)argument, 0, 0, 0, 0);
}

static inline int os_uname(struct utsname* system)
{
    return (int)wf_sys_call3(SYS_uname, (long)system, 0, 0);
}

static inline pid_t os_getpid(void)
{
    return (pid_t)wf_sys_call3(SYS_getpid, 0, 0, 0);
}

static inline uid_t os_geteuid(void)
{
    return (uid_t)wf_sys_call3(SYS_geteuid, 0, 0, 0);
}

// Sleeps until a wake of `word`, or returns at once if it no longer holds `value`.
static inline int os_futex_wait(uint32_t* word, uint32_t value)
{
    return (int)wf_sys_call6(SYS_futex, (long)word, FUTEX_WAIT_PRIVATE, (long)value, 0, 0, 0);
}

// Returns how many threads it woke.
static inline int os_futex_wake(uint32_t* word, int count)
{
    return (int)wf_sys_call6(SYS_futex, (long)word, FUTEX_WAKE_PRIVATE, count, 0, 0, 0);
}

// The calling thread's CPUs, a bit each. Returns the bytes of the mask that the kernel wrote.
static inline long os_get_affinity(uint64_t* mask, size_t bytes)
{
    return wf_sys_call3(SYS_sched_getaffinity, 0, (long)bytes, (long)mask);
}

static inline int os_set_affinity(const uint64_t* mask, size_t bytes)
{
    return (int)wf_sys_call3(SYS_sched_setaffinity, 0, (long)bytes, (long)mask);
}

static inline int os_sleep(const struct timespec* duration)
{
    return (int)wf_sys_call3(SYS_nanosleep, (long)duration, 0, 0);
}

// The time of `clock` in nanoseconds. By the C library's function, which reads it without the kernel (vDSO, about 20 ns).
static inline uint64_t os_clock_ns(clockid_t clock)
{
    struct timespec now = { 0 };
    wf_libc_need();
    clock_gettime(clock, &now);
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

static inline uint64_t os_now_ns(void)
{
    return os_clock_ns(CLOCK_MONOTONIC);
}
