// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Engine: raw Linux/x86-64 system calls, and the gate in front of the glibc functions that need glibc's
// start-up to have run (#4961).
//
// buster-wf-cc is entered at its own start symbol and compiles before glibc has initialised
// (tools/wavefront/wf_cc_start.c): on the 9700X a static glibc program that only returns costs 0.168 M cycles and
// 26 page faults a process, one that enters at its own symbol and exits 0.029 M and 1. Until glibc has started
// there is no thread pointer, no errno, no allocator, no stdio, and glibc's string functions are unrelocated
// IFUNCs. So the engine reaches the kernel through the inline calls below, which return what glibc's wrappers do
// (-1 for an error) and leave errno alone, and a glibc function that needs the start-up is called behind
// wf_libc_need(), which runs that start-up first, once, in place. In every other program wf_libc_late stays false and
// the gate is one predicted branch.
//
// The names below are glibc's on purpose: the function-like macros send every call in the engine and its drivers
// through here, including calls written later. `struct stat` and `struct statfs` are the kernel's own on x86-64.
// A new glibc function needs a line here; wf_gates' build gate lists what the driver's object still asks glibc for.
#pragma once

// True while glibc has not initialised: set and cleared by the driver that owns the entry point.
static bool wf_libc_late;
static void (*wf_libc_late_init)(void);

static inline void wf_libc_need(void)
{
    if (BUSTER_UNLIKELY(wf_libc_late))
    {
        wf_libc_late_init();
    }
}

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

// The kernel returns -errno in [-4095, -1].
static inline long wf_sys_result(long raw)
{
    return (unsigned long)raw >= (unsigned long)-4095L ? -1L : raw;
}

static inline long wf_sys_syscall(long number, long a0, long a1, long a2, long a3, long a4, long a5)
{
    return wf_sys_result(wf_sys_call6(number, a0, a1, a2, a3, a4, a5));
}

static inline int wf_sys_open3(const char* path, int flags, int mode)
{
    return (int)wf_sys_result(wf_sys_call6(SYS_openat, AT_FDCWD, (long)path, flags, mode, 0, 0));
}

static inline int wf_sys_open2(const char* path, int flags)
{
    return wf_sys_open3(path, flags, 0);
}

static inline long wf_sys_openat_raw(int dir_fd, const char* path, int flags, int mode)
{
    return wf_sys_call6(SYS_openat, dir_fd, (long)path, flags, mode, 0, 0);
}

static inline int wf_sys_openat4(int dir_fd, const char* path, int flags, int mode)
{
    return (int)wf_sys_result(wf_sys_openat_raw(dir_fd, path, flags, mode));
}

static inline int wf_sys_openat3(int dir_fd, const char* path, int flags)
{
    return wf_sys_openat4(dir_fd, path, flags, 0);
}

static inline int wf_sys_close(int fd)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_close, fd, 0, 0));
}

static inline long wf_sys_read_raw(int fd, void* buffer, size_t count)
{
    return wf_sys_call3(SYS_read, fd, (long)buffer, (long)count);
}

static inline ssize_t wf_sys_read(int fd, void* buffer, size_t count)
{
    return (ssize_t)wf_sys_result(wf_sys_read_raw(fd, buffer, count));
}

static inline ssize_t wf_sys_pread(int fd, void* buffer, size_t count, off_t offset)
{
    return (ssize_t)wf_sys_result(wf_sys_call6(SYS_pread64, fd, (long)buffer, (long)count, (long)offset, 0, 0));
}

static inline long wf_sys_write_raw(int fd, const void* buffer, size_t count)
{
    return wf_sys_call3(SYS_write, fd, (long)buffer, (long)count);
}

static inline ssize_t wf_sys_write(int fd, const void* buffer, size_t count)
{
    return (ssize_t)wf_sys_result(wf_sys_write_raw(fd, buffer, count));
}

static inline long wf_sys_writev_raw(int fd, const struct iovec* vectors, int count)
{
    return wf_sys_call3(SYS_writev, fd, (long)vectors, count);
}

static inline ssize_t wf_sys_writev(int fd, const struct iovec* vectors, int count)
{
    return (ssize_t)wf_sys_result(wf_sys_writev_raw(fd, vectors, count));
}

static inline int wf_sys_fstat(int fd, struct stat* out)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_fstat, fd, (long)out, 0));
}

static inline int wf_sys_stat(const char* path, struct stat* out)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_stat, (long)path, (long)out, 0));
}

static inline int wf_sys_fstatfs(int fd, struct statfs* out)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_fstatfs, fd, (long)out, 0));
}

static inline int wf_sys_ftruncate(int fd, off_t length)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_ftruncate, fd, (long)length, 0));
}

// futimens(fd, NULL): utimensat with no path sets the open file's access and modification times to now.
static inline int wf_sys_futimens(int fd, const struct timespec* times)
{
    return (int)wf_sys_result(wf_sys_call6(SYS_utimensat, fd, 0, (long)times, 0, 0, 0));
}

static inline int wf_sys_access(const char* path, int mode)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_access, (long)path, mode, 0));
}

// The kernel's faccessat takes no flags; faccessat2 does.
static inline int wf_sys_faccessat(int dir_fd, const char* path, int mode, int flags)
{
    return (int)wf_sys_result(wf_sys_call6(flags == 0 ? SYS_faccessat : SYS_faccessat2, dir_fd, (long)path, mode, flags, 0, 0));
}

static inline void* wf_sys_mmap(void* address, size_t length, int protection, int flags, int fd, off_t offset)
{
    const long raw = wf_sys_call6(SYS_mmap, (long)address, (long)length, protection, flags, fd, (long)offset);
    return (unsigned long)raw >= (unsigned long)-4095L ? MAP_FAILED : (void*)raw;
}

static inline int wf_sys_munmap(void* address, size_t length)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_munmap, (long)address, (long)length, 0));
}

static inline int wf_sys_madvise(void* address, size_t length, int advice)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_madvise, (long)address, (long)length, advice));
}

static inline int wf_sys_mprotect(void* address, size_t length, int protection)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_mprotect, (long)address, (long)length, protection));
}

static inline int wf_sys_unlink(const char* path)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_unlink, (long)path, 0, 0));
}

static inline int wf_sys_rename(const char* from, const char* to)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_rename, (long)from, (long)to, 0));
}

static inline int wf_sys_mkdir(const char* path, mode_t mode)
{
    return (int)wf_sys_result(wf_sys_call3(SYS_mkdir, (long)path, (long)mode, 0));
}

static inline pid_t wf_sys_getpid(void)
{
    return (pid_t)wf_sys_call3(SYS_getpid, 0, 0, 0);
}

__attribute__((noreturn)) static inline void wf_sys_exit(int code)
{
    for (;;)
    {
        (void)wf_sys_call3(SYS_exit_group, code, 0, 0);
    }
}

static inline void wf_libc_free(void* pointer)
{
    if (pointer != NULL)
    {
        wf_libc_need();
        free(pointer);
    }
}

#define BUSTER_WF_SYS_PICK3(a0, a1, a2, name, ...) name
#define BUSTER_WF_SYS_PICK4(a0, a1, a2, a3, name, ...) name
#define BUSTER_WF_SYS_PAD7(a0, a1, a2, a3, a4, a5, a6, ...) (long)(a0), (long)(a1), (long)(a2), (long)(a3), (long)(a4), (long)(a5), (long)(a6)

#define open(...) BUSTER_WF_SYS_PICK3(__VA_ARGS__, wf_sys_open3, wf_sys_open2, 0)(__VA_ARGS__)
#define openat(...) BUSTER_WF_SYS_PICK4(__VA_ARGS__, wf_sys_openat4, wf_sys_openat3, 0, 0)(__VA_ARGS__)
#define close(fd) wf_sys_close(fd)
#define read(fd, buffer, count) wf_sys_read(fd, buffer, count)
#define pread(fd, buffer, count, offset) wf_sys_pread(fd, buffer, count, offset)
#define write(fd, buffer, count) wf_sys_write(fd, buffer, count)
#define writev(fd, vectors, count) wf_sys_writev(fd, vectors, count)
#define fstat(fd, out) wf_sys_fstat(fd, out)
#define stat(path, out) wf_sys_stat(path, out)
#define fstatfs(fd, out) wf_sys_fstatfs(fd, out)
#define ftruncate(fd, length) wf_sys_ftruncate(fd, length)
#define futimens(fd, times) wf_sys_futimens(fd, times)
#define access(path, mode) wf_sys_access(path, mode)
#define faccessat(dir_fd, path, mode, flags) wf_sys_faccessat(dir_fd, path, mode, flags)
#define mmap(address, length, protection, flags, fd, offset) wf_sys_mmap(address, length, protection, flags, fd, offset)
#define munmap(address, length) wf_sys_munmap(address, length)
#define madvise(address, length, advice) wf_sys_madvise(address, length, advice)
#define unlink(path) wf_sys_unlink(path)
#define rename(from, to) wf_sys_rename(from, to)
#define mkdir(path, mode) wf_sys_mkdir(path, mode)
#define getpid() wf_sys_getpid()
#define syscall(...) wf_sys_syscall(BUSTER_WF_SYS_PAD7(__VA_ARGS__, 0, 0, 0, 0, 0, 0))
#define _exit(code) wf_sys_exit(code)

// glibc functions that need its start-up. A macro's own name is not expanded again, so each calls the function.
#define snprintf(...) (wf_libc_need(), snprintf(__VA_ARGS__))
#define fprintf(...) (wf_libc_need(), fprintf(__VA_ARGS__))
#define fwrite(data, size, count, stream) (wf_libc_need(), fwrite(data, size, count, stream))
#define strtod(text, end) (wf_libc_need(), strtod(text, end))
#define strtoul(text, end, base) (wf_libc_need(), strtoul(text, end, base))
#define time(out) (wf_libc_need(), time(out))
#define localtime_r(when, out) (wf_libc_need(), localtime_r(when, out))
#define clock_gettime(clock, out) (wf_libc_need(), clock_gettime(clock, out))
#define malloc(size) (wf_libc_need(), malloc(size))
#define realloc(pointer, size) (wf_libc_need(), realloc(pointer, size))
#define free(pointer) wf_libc_free(pointer)
#define pthread_create(...) (wf_libc_need(), pthread_create(__VA_ARGS__))
#define pthread_join(thread, out) (wf_libc_need(), pthread_join(thread, out))

// Appends count bytes of text at out + used and terminates, keeping the whole within capacity - 1 bytes as snprintf
// does; returns the new length. Include paths and -D lines are built with it, on every #include and every unit.
static inline uint32_t wf_str_put(char* out, uint32_t capacity, uint32_t used, const char* text, uint32_t count)
{
    uint32_t result = used;
    if (capacity != 0u && used < capacity)
    {
        const uint32_t room = capacity - 1u - used;
        const uint32_t take = count < room ? count : room;
        memcpy(out + used, text, take);
        out[used + take] = '\0';
        result = used + take;
    }
    return result;
}

// Decimal digits of value at out, no terminator; returns their count (at most 10).
static inline uint32_t wf_str_u32(char* out, uint32_t value)
{
    char reversed[10];
    uint32_t count = 0u;
    do
    {
        reversed[count] = (char)('0' + value % 10u);
        count += 1u;
        value /= 10u;
    }
    while (value != 0u);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        out[i] = reversed[count - 1u - i];
    }
    return count;
}
