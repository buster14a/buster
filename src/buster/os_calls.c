// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The kernel's calls by their names (os.h). They aren't in os.c because the engine, which has names of its own, includes that one for its two variables.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "os.h"

int os_open(const char* path, int flags, mode_t mode)
{
    return (int)wf_sys_call6(SYS_openat, AT_FDCWD, (long)path, flags, (long)mode, 0, 0);
}

int os_close(int file)
{
    return (int)wf_sys_call3(SYS_close, file, 0, 0);
}

int os_close_range(unsigned first, unsigned last)
{
    return (int)wf_sys_call3(SYS_close_range, (long)first, (long)last, 0);
}

long os_read(int file, void* bytes, size_t count)
{
    return wf_sys_call3(SYS_read, file, (long)bytes, (long)count);
}

long os_pread(int file, void* bytes, size_t count, off_t offset)
{
    return wf_sys_call6(SYS_pread64, file, (long)bytes, (long)count, (long)offset, 0, 0);
}

long os_pwrite(int file, const void* bytes, size_t count, off_t offset)
{
    return wf_sys_call6(SYS_pwrite64, file, (long)bytes, (long)count, (long)offset, 0, 0);
}

long os_writev(int file, const struct iovec* ranges, int count)
{
    return wf_sys_call3(SYS_writev, file, (long)ranges, count);
}

// The kernel takes the offset in two halves of its registers, of which x86-64 needs the first alone.
long os_pwritev(int file, const struct iovec* ranges, int count, off_t offset)
{
    return wf_sys_call6(SYS_pwritev, file, (long)ranges, count, (long)offset, 0, 0);
}

int os_fstat(int file, struct stat* status)
{
    return (int)wf_sys_call3(SYS_fstat, file, (long)status, 0);
}

int os_stat(const char* path, struct stat* status)
{
    return (int)wf_sys_call6(SYS_newfstatat, AT_FDCWD, (long)path, (long)status, 0, 0, 0);
}

int os_lstat(const char* path, struct stat* status)
{
    return (int)wf_sys_call6(SYS_newfstatat, AT_FDCWD, (long)path, (long)status, AT_SYMLINK_NOFOLLOW, 0, 0);
}

int os_fstatfs(int file, struct statfs* status)
{
    return (int)wf_sys_call3(SYS_fstatfs, file, (long)status, 0);
}

int os_ftruncate(int file, off_t size)
{
    return (int)wf_sys_call3(SYS_ftruncate, file, (long)size, 0);
}

int os_fallocate(int file, int mode, off_t offset, off_t size)
{
    return (int)wf_sys_call6(SYS_fallocate, file, mode, (long)offset, (long)size, 0, 0);
}

int os_flock(int file, int operation)
{
    return (int)wf_sys_call3(SYS_flock, file, operation, 0);
}

int os_fchmod(int file, mode_t mode)
{
    return (int)wf_sys_call3(SYS_fchmod, file, (long)mode, 0);
}

// Returns the mask before. It can't fail.
mode_t os_umask(mode_t mask)
{
    return (mode_t)wf_sys_call3(SYS_umask, (long)mask, 0, 0);
}

int os_unlink(const char* path)
{
    return (int)wf_sys_call3(SYS_unlink, (long)path, 0, 0);
}

int os_rename(const char* from, const char* to)
{
    return (int)wf_sys_call3(SYS_rename, (long)from, (long)to, 0);
}

// Returns the path's bytes, its zero among them.
long os_getcwd(char* path, size_t size)
{
    return wf_sys_call3(SYS_getcwd, (long)path, (long)size, 0);
}

long os_ioctl(int file, unsigned long request, void* argument)
{
    return wf_sys_call3(SYS_ioctl, file, (long)request, (long)argument);
}

// The mapping's address, or an error: a pointer only once os_failed() has said that it is one.
long os_mmap(void* address, size_t size, int protection, int flags, int file, off_t offset)
{
    return wf_sys_call6(SYS_mmap, (long)address, (long)size, protection, flags, file, (long)offset);
}

int os_munmap(void* address, size_t size)
{
    return (int)wf_sys_call3(SYS_munmap, (long)address, (long)size, 0);
}

int os_madvise(void* address, size_t size, int advice)
{
    return (int)wf_sys_call3(SYS_madvise, (long)address, (long)size, advice);
}

int os_mprotect(void* address, size_t size, int protection)
{
    return (int)wf_sys_call3(SYS_mprotect, (long)address, (long)size, protection);
}

// Returns the bytes advised.
long os_process_madvise(int process_file, const struct iovec* ranges, size_t count, int advice)
{
    return wf_sys_call6(SYS_process_madvise, process_file, (long)ranges, (long)count, advice, 0, 0);
}

int os_pidfd_open(pid_t process)
{
    return (int)wf_sys_call3(SYS_pidfd_open, process, 0, 0);
}

// The node of each of `count` pages of this process, or an error in its place.
long os_page_nodes(const void* const* pages, size_t count, int* nodes)
{
    return wf_sys_call6(SYS_move_pages, 0, (long)count, (long)pages, 0, (long)nodes, 0);
}

// Returns the bytes that it wrote.
long os_getrandom(void* bytes, size_t count, unsigned flags)
{
    return wf_sys_call3(SYS_getrandom, (long)bytes, (long)count, (long)flags);
}

int os_getrlimit(int resource, struct rlimit* limit)
{
    return (int)wf_sys_call6(SYS_prlimit64, 0, resource, 0, (long)limit, 0, 0);
}

int os_prctl(int operation, unsigned long argument)
{
    return (int)wf_sys_call6(SYS_prctl, operation, (long)argument, 0, 0, 0, 0);
}

int os_uname(struct utsname* system)
{
    return (int)wf_sys_call3(SYS_uname, (long)system, 0, 0);
}

pid_t os_getpid(void)
{
    return (pid_t)wf_sys_call3(SYS_getpid, 0, 0, 0);
}

uid_t os_geteuid(void)
{
    return (uid_t)wf_sys_call3(SYS_geteuid, 0, 0, 0);
}

// Sleeps until a wake of `word`, or returns at once if it no longer holds `value`.
int os_futex_wait(uint32_t* word, uint32_t value)
{
    return (int)wf_sys_call6(SYS_futex, (long)word, FUTEX_WAIT_PRIVATE, (long)value, 0, 0, 0);
}

// Returns how many threads it woke.
int os_futex_wake(uint32_t* word, int count)
{
    return (int)wf_sys_call6(SYS_futex, (long)word, FUTEX_WAKE_PRIVATE, count, 0, 0, 0);
}

// The calling thread's CPUs, a bit each. Returns the bytes of the mask that the kernel wrote.
long os_get_affinity(uint64_t* mask, size_t bytes)
{
    return wf_sys_call3(SYS_sched_getaffinity, 0, (long)bytes, (long)mask);
}

int os_set_affinity(const uint64_t* mask, size_t bytes)
{
    return (int)wf_sys_call3(SYS_sched_setaffinity, 0, (long)bytes, (long)mask);
}

int os_sleep(const struct timespec* duration)
{
    return (int)wf_sys_call3(SYS_nanosleep, (long)duration, 0, 0);
}
