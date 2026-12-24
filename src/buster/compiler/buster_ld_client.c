// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Ultra-thin AF_UNIX client for buster-ld daemon, falling back to execve of sibling buster-ld when no daemon is live.

#include <buster/base.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BUSTER_LD_MAGIC 0x37444C42u // "BLD7"
#define BUSTER_LD_MAX_PAYLOAD (32u << 20)
#define BUSTER_LD_STACK_WIRE 65536u
#define BUSTER_LD_MAX_CWD 4096u

typedef struct BldWireRequest BldWireRequest;
struct BldWireRequest
{
    uint32_t magic;
    uint32_t kind;
    uint32_t argc;
    uint32_t payload_bytes;
    uint32_t mask;
    uint32_t reserved;
    uint64_t device;
    uint64_t inode;
};

typedef struct BldWireResponse BldWireResponse;
struct BldWireResponse
{
    uint32_t magic;
    int32_t exit_code;
    uint32_t stderr_bytes;
};

static bool bld_streq(const char* a, const char* b)
{
    size_t i = 0;
    while (a[i] != 0 && a[i] == b[i])
    {
        i += 1;
    }
    return a[i] == b[i];
}

static bool bld_starts_with(const char* s, const char* prefix)
{
    size_t i = 0;
    while (prefix[i] != 0 && s[i] == prefix[i])
    {
        i += 1;
    }
    return prefix[i] == 0;
}

#if defined(BUSTER_LD_CLIENT_LIBC) && BUSTER_LD_CLIENT_LIBC

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static size_t bld_strlen(const char* s)
{
    return strlen(s);
}

static void bld_copy(void* dst, const void* src, size_t len)
{
    if (len != 0)
    {
        memcpy(dst, src, len);
    }
}

static int bld_connect_unix(const char* socket_path)
{
    int result = -1;
    if (socket_path != 0 && socket_path[0] != 0)
    {
        const size_t len = strlen(socket_path);
        struct sockaddr_un addr = { 0 };
        if (len < sizeof(addr.sun_path))
        {
            const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (fd >= 0)
            {
                addr.sun_family = AF_UNIX;
                memcpy(addr.sun_path, socket_path, len + 1);
                const socklen_t alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len + 1);
                int rc = -1;
                do
                {
                    rc = connect(fd, (const struct sockaddr*)&addr, alen);
                }
                while (rc < 0 && errno == EINTR);
                if (rc == 0)
                {
                    result = fd;
                }
                else
                {
                    close(fd);
                }
            }
        }
    }
    return result;
}

static bool bld_write_all(int fd, const void* buf, size_t len, bool is_socket)
{
    const uint8_t* p = buf;
    size_t off = 0;
    bool ok = true;
    while (ok && off < len)
    {
        const ssize_t n = is_socket ? send(fd, p + off, len - off, MSG_NOSIGNAL) : write(fd, p + off, len - off);
        if (n > 0)
        {
            off += (size_t)n;
        }
        else if (n == 0 || errno != EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static bool bld_read_all(int fd, void* buf, size_t len)
{
    uint8_t* p = buf;
    size_t off = 0;
    bool ok = true;
    while (ok && off < len)
    {
        const ssize_t n = read(fd, p + off, len - off);
        if (n > 0)
        {
            off += (size_t)n;
        }
        else if (n == 0 || errno != EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static uint8_t* bld_alloc_wire(size_t size, uint8_t* stack_buf)
{
    return size <= BUSTER_LD_STACK_WIRE ? stack_buf : malloc(size);
}

static void bld_free_wire(uint8_t* ptr, size_t size, const uint8_t* stack_buf)
{
    BUSTER_UNUSED(size);
    if (ptr != stack_buf)
    {
        free(ptr);
    }
}

static int bld_exec_sibling(char** argv, char** envp)
{
    char exe[4096];
    const ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 16);
    if (n > 0)
    {
        ssize_t slash = n - 1;
        while (slash >= 0 && exe[slash] != '/')
        {
            slash -= 1;
        }
        const ssize_t base = slash >= 0 ? slash + 1 : 0;
        memcpy(exe + base, "buster-ld", 10);
        execve(exe, argv, envp);
    }
    static const char msg[] = "buster-ldc: cannot execute sibling buster-ld\n";
    bld_write_all(STDERR_FILENO, msg, sizeof(msg) - 1, false);
    return 127;
}

static const char* bld_getcwd(char* buf, size_t size)
{
    const char* cwd = getcwd(buf, size);
    return cwd != 0 ? cwd : "";
}

static bool bld_stat(const char* path, struct stat* status)
{
    return stat(path, status) == 0;
}

// A process reads its umask by setting it.
static uint32_t bld_umask(void)
{
    const mode_t mask = umask(0);
    umask(mask);
    return (uint32_t)mask;
}

#else // Raw Linux x86-64 syscalls (-nostdlib)

#include <sys/stat.h>
#include <sys/syscall.h>

#define BUSTER_BLD_AF_UNIX 1
#define BUSTER_BLD_SOCK_STREAM 1
#define BUSTER_BLD_SOCK_CLOEXEC 0x80000
#define BUSTER_BLD_MSG_NOSIGNAL 0x4000
#define BUSTER_BLD_EINTR 4
#define BUSTER_BLD_PROT_READ 1
#define BUSTER_BLD_PROT_WRITE 2
#define BUSTER_BLD_MAP_PRIVATE 2
#define BUSTER_BLD_MAP_ANONYMOUS 0x20

struct bld_sockaddr_un
{
    uint16_t sun_family;
    char sun_path[108];
};

static inline long bld_sys1(long n, long a1)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a1) : "rcx", "r11", "memory");
    return ret;
}

static inline long bld_sys2(long n, long a1, long a2)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2) : "rcx", "r11", "memory");
    return ret;
}

static inline long bld_sys3(long n, long a1, long a2, long a3)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory");
    return ret;
}

static inline long bld_sys6(long n, long a1, long a2, long a3, long a4, long a5, long a6)
{
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    register long r9 __asm__("r9") = a6;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return ret;
}

#include <emmintrin.h>

static size_t bld_strlen(const char* s)
{
    const uintptr_t addr = (uintptr_t)s;
    const uintptr_t aligned = addr & ~(uintptr_t)15;
    const unsigned lead = (unsigned)(addr & 15u);
    const __m128i zero = _mm_setzero_si128();
    const unsigned m0 = ((unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_load_si128((const __m128i*)(const void*)aligned), zero))) >> lead;
    size_t len = 0;
    if (m0 != 0)
    {
        len = (size_t)__builtin_ctz(m0);
    }
    else
    {
        const char* cur = (const char*)(aligned + 16);
        for (;;)
        {
            const __m128i v = _mm_load_si128((const __m128i*)(const void*)cur);
            const unsigned m = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(v, zero));
            if (m != 0)
            {
                len = (size_t)(cur - s) + (size_t)__builtin_ctz(m);
                break;
            }
            cur += 16;
        }
    }
    return len;
}

void* memcpy(void* dst, const void* src, size_t n);
void* memset(void* dst, int c, size_t n);
void _start(void);

void* memcpy(void* dst, const void* src, size_t n)
{
    void* d = dst;
    const void* s = src;
    size_t cnt = n;
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(cnt) : : "memory");
    return dst;
}

void* memset(void* dst, int c, size_t n)
{
    void* d = dst;
    size_t cnt = n;
    __asm__ volatile("rep stosb" : "+D"(d), "+c"(cnt) : "a"((unsigned char)c) : "memory");
    return dst;
}

static void bld_copy(void* dst, const void* src, size_t len)
{
    if (len != 0)
    {
        memcpy(dst, src, len);
    }
}

static int bld_connect_unix(const char* socket_path)
{
    int result = -1;
    if (socket_path != 0 && socket_path[0] != 0)
    {
        const size_t len = bld_strlen(socket_path);
        struct bld_sockaddr_un addr = { 0 };
        if (len < sizeof(addr.sun_path))
        {
            const int fd = (int)bld_sys3(SYS_socket, BUSTER_BLD_AF_UNIX, BUSTER_BLD_SOCK_STREAM | BUSTER_BLD_SOCK_CLOEXEC, 0);
            if (fd >= 0)
            {
                addr.sun_family = BUSTER_BLD_AF_UNIX;
                bld_copy(addr.sun_path, socket_path, len + 1);
                const long alen = (long)(offsetof(struct bld_sockaddr_un, sun_path) + len + 1);
                long rc = -BUSTER_BLD_EINTR;
                while (rc == -BUSTER_BLD_EINTR)
                {
                    rc = bld_sys3(SYS_connect, fd, (long)&addr, alen);
                }
                if (rc == 0)
                {
                    result = fd;
                }
                else
                {
                    bld_sys1(SYS_close, fd);
                }
            }
        }
    }
    return result;
}

static bool bld_write_all(int fd, const void* buf, size_t len, bool is_socket)
{
    const uint8_t* p = buf;
    size_t off = 0;
    bool ok = true;
    while (ok && off < len)
    {
        const long n = is_socket ? bld_sys6(SYS_sendto, fd, (long)(p + off), (long)(len - off), BUSTER_BLD_MSG_NOSIGNAL, 0, 0)
                                 : bld_sys3(SYS_write, fd, (long)(p + off), (long)(len - off));
        if (n > 0)
        {
            off += (size_t)n;
        }
        else if (n != -BUSTER_BLD_EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static bool bld_read_all(int fd, void* buf, size_t len)
{
    uint8_t* p = buf;
    size_t off = 0;
    bool ok = true;
    while (ok && off < len)
    {
        const long n = bld_sys3(SYS_read, fd, (long)(p + off), (long)(len - off));
        if (n > 0)
        {
            off += (size_t)n;
        }
        else if (n != -BUSTER_BLD_EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static uint8_t* bld_alloc_wire(size_t size, uint8_t* stack_buf)
{
    uint8_t* result = stack_buf;
    if (size > BUSTER_LD_STACK_WIRE)
    {
        const long addr = bld_sys6(SYS_mmap, 0, (long)size, BUSTER_BLD_PROT_READ | BUSTER_BLD_PROT_WRITE, BUSTER_BLD_MAP_PRIVATE | BUSTER_BLD_MAP_ANONYMOUS, -1, 0);
        result = (unsigned long)addr > (unsigned long)-4096L ? 0 : (uint8_t*)addr;
    }
    return result;
}

static void bld_free_wire(uint8_t* ptr, size_t size, const uint8_t* stack_buf)
{
    if (ptr != 0 && ptr != stack_buf)
    {
        bld_sys2(SYS_munmap, (long)ptr, (long)size);
    }
}

static int bld_exec_sibling(char** argv, char** envp)
{
    char exe[4096];
    const long n = bld_sys3(SYS_readlink, (long)"/proc/self/exe", (long)exe, (long)(sizeof(exe) - 16));
    if (n > 0)
    {
        long slash = n - 1;
        while (slash >= 0 && exe[slash] != '/')
        {
            slash -= 1;
        }
        const long base = slash >= 0 ? slash + 1 : 0;
        bld_copy(exe + base, "buster-ld", 10);
        bld_sys3(SYS_execve, (long)exe, (long)argv, (long)envp);
    }
    static const char msg[] = "buster-ldc: cannot execute sibling buster-ld\n";
    bld_write_all(2, msg, sizeof(msg) - 1, false);
    return 127;
}

static const char* bld_getcwd(char* buf, size_t size)
{
    const long r = bld_sys2(SYS_getcwd, (long)buf, (long)size);
    return r > 0 && buf[0] == '/' ? buf : "";
}

// The kernel's struct stat is libc's on x86-64.
static bool bld_stat(const char* path, struct stat* status)
{
    return bld_sys2(SYS_stat, (long)path, (long)status) == 0;
}

// A process reads its umask by setting it.
static uint32_t bld_umask(void)
{
    const long mask = bld_sys1(SYS_umask, 0);
    bld_sys1(SYS_umask, mask);
    return (uint32_t)mask;
}

#endif

static const char* bld_find_env(char** envp, const char* key)
{
    const char* found = 0;
    const size_t klen = bld_strlen(key);
    for (size_t i = 0; found == 0 && envp != 0 && envp[i] != 0; i += 1)
    {
        if (bld_starts_with(envp[i], key))
        {
            found = envp[i] + klen;
        }
    }
    return found;
}

// Writes a string of a request at `cursor`, its length, its bytes and a NUL: where the next one starts.
static size_t bld_put(uint8_t* wire, size_t cursor, const char* text)
{
    const uint32_t length = (uint32_t)bld_strlen(text);
    bld_copy(wire + cursor, &length, sizeof(length));
    bld_copy(wire + cursor + sizeof(length), text, (size_t)length + 1);
    return cursor + sizeof(length) + length + 1;
}

int buster_ldc_entry(int argc, char** argv, char** envp);

int buster_ldc_entry(int argc, char** argv, char** envp)
{
    int result = 1;
    const char* socket_path = bld_find_env(envp, "BUSTER_LD_SOCKET=");
    uint32_t kind = 0;
    bool is_daemon = false;
    bool mode_valid = true;

    for (int i = 1; mode_valid && i < argc; i += 1)
    {
        if (bld_streq(argv[i], "--daemon"))
        {
            is_daemon = true;
        }
        else if (bld_streq(argv[i], "--stop"))
        {
            kind = 1;
        }
        else if (bld_streq(argv[i], "--ping"))
        {
            kind = 2;
        }
        else if (bld_streq(argv[i], "--socket"))
        {
            mode_valid = i + 1 < argc && argv[i + 1][0] != 0;
            if (mode_valid)
            {
                socket_path = argv[++i];
            }
        }
        else if (bld_starts_with(argv[i], "--socket="))
        {
            const char* val = argv[i] + 9;
            mode_valid = val[0] != 0;
            socket_path = val;
        }
    }

    if (!mode_valid)
    {
        static const char msg[] = "buster-ldc: invalid --socket option\n";
        bld_write_all(2, msg, sizeof(msg) - 1, false);
    }
    else if (is_daemon)
    {
        result = bld_exec_sibling(argv, envp);
    }
    else
    {
        const int fd = bld_connect_unix(socket_path);
        if (fd < 0)
        {
            if (kind != 0)
            {
                static const char msg[] = "buster-ldc: cannot connect to daemon socket\n";
                bld_write_all(2, msg, sizeof(msg) - 1, false);
            }
            else
            {
                result = bld_exec_sibling(argv, envp);
            }
        }
        else
        {
            char cwd_buf[BUSTER_LD_MAX_CWD];
            const char* const run_path = bld_find_env(envp, "LD_RUN_PATH=");
            const char* const library_path = bld_find_env(envp, "LD_LIBRARY_PATH=");
            // What decides the link beside its arguments, in the order of DaemonClientString (buster_ld_daemon.c).
            const char* const strings[3] = { bld_getcwd(cwd_buf, sizeof(cwd_buf)), run_path != 0 ? run_path : "", library_path != 0 ? library_path : "" };
            uint64_t strings_bytes = 0;
            for (uint32_t s = 0; s < 3; s += 1)
            {
                strings_bytes += 4ull + bld_strlen(strings[s]) + 1ull;
            }
            uint64_t payload = strings_bytes;
            uint32_t fwd_argc = 0;
            // A client whose working directory has no path, as a deleted one, links by itself.
            struct stat directory = { 0 };
            const bool placed = strings[0][0] != 0 && bld_stat(".", &directory);
            bool ok = payload <= BUSTER_LD_MAX_PAYLOAD && (placed || kind != 0);
            const int start_i = argc > 1 && bld_streq(argv[1], "link-foreign") ? 2 : 1;
            for (int i = start_i; ok && i < argc; i += 1)
            {
                if (bld_streq(argv[i], "--socket") && i + 1 < argc)
                {
                    i += 1;
                }
                else if (bld_starts_with(argv[i], "--socket=") || bld_streq(argv[i], "--stop") || bld_streq(argv[i], "--ping"))
                {
                }
                else
                {
                    payload += 4ull + bld_strlen(argv[i]) + 1ull;
                    fwd_argc += 1;
                    ok = payload <= BUSTER_LD_MAX_PAYLOAD;
                }
            }
            if (kind != 0)
            {
                fwd_argc = 0;
                payload = strings_bytes;
            }
            const size_t total = sizeof(BldWireRequest) + (size_t)payload;
            uint8_t stack_buf[BUSTER_LD_STACK_WIRE];
            uint8_t* wire = ok ? bld_alloc_wire(total, stack_buf) : 0;
            bool fallback = false;
            if (wire != 0)
            {
                const BldWireRequest req = {
                    .magic = BUSTER_LD_MAGIC,
                    .kind = kind,
                    .argc = fwd_argc,
                    .payload_bytes = (uint32_t)payload,
                    .mask = bld_umask(),
                    .device = (uint64_t)directory.st_dev,
                    .inode = (uint64_t)directory.st_ino,
                };
                bld_copy(wire, &req, sizeof(req));
                size_t cursor = sizeof(req);
                for (uint32_t s = 0; s < 3; s += 1)
                {
                    cursor = bld_put(wire, cursor, strings[s]);
                }
                if (kind == 0)
                {
                    for (int i = start_i; i < argc; i += 1)
                    {
                        if (bld_streq(argv[i], "--socket") && i + 1 < argc)
                        {
                            i += 1;
                        }
                        else if (bld_starts_with(argv[i], "--socket=") || bld_streq(argv[i], "--stop") || bld_streq(argv[i], "--ping"))
                        {
                        }
                        else
                        {
                            cursor = bld_put(wire, cursor, argv[i]);
                        }
                    }
                }
                bool wire_ok = bld_write_all(fd, wire, total, true);
                bld_free_wire(wire, total, stack_buf);
                BldWireResponse resp = { 0 };
                wire_ok = wire_ok && bld_read_all(fd, &resp, sizeof(resp)) && resp.magic == BUSTER_LD_MAGIC && resp.stderr_bytes <= BUSTER_LD_MAX_PAYLOAD;
                if (wire_ok && resp.stderr_bytes != 0)
                {
                    uint8_t* ebuf = bld_alloc_wire(resp.stderr_bytes, stack_buf);
                    if (ebuf != 0)
                    {
                        wire_ok = bld_read_all(fd, ebuf, resp.stderr_bytes);
                        if (wire_ok)
                        {
                            bld_write_all(2, ebuf, resp.stderr_bytes, false);
                        }
                        bld_free_wire(ebuf, resp.stderr_bytes, stack_buf);
                    }
                    else
                    {
                        wire_ok = false;
                    }
                }
                if (wire_ok)
                {
                    result = resp.exit_code;
                }
                else
                {
                    fallback = kind == 0;
                }
            }
            else
            {
                fallback = kind == 0;
            }
#if defined(BUSTER_LD_CLIENT_LIBC) && BUSTER_LD_CLIENT_LIBC
            close(fd);
#else
            bld_sys1(SYS_close, fd);
#endif
            if (fallback)
            {
                result = bld_exec_sibling(argv, envp);
            }
        }
    }
    return result;
}

#if defined(BUSTER_LD_CLIENT_LIBC) && BUSTER_LD_CLIENT_LIBC
int main(int argc, char** argv, char** envp)
{
    return buster_ldc_entry(argc, argv, envp);
}
#else
__attribute__((naked)) void _start(void)
{
    __asm__ volatile(
        "xor %%rbp, %%rbp\n"
        "mov (%%rsp), %%rdi\n"
        "lea 8(%%rsp), %%rsi\n"
        "lea 16(%%rsp, %%rdi, 8), %%rdx\n"
        "and $-16, %%rsp\n"
        "call buster_ldc_entry\n"
        "mov %%eax, %%edi\n"
        "mov $231, %%eax\n"
        "syscall\n"
        :
        :
        : "memory");
}
#endif
