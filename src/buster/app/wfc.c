// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Ultra-thin AF_UNIX client for buster-wfd (#7276 Phase 1, #5249), mirroring src/buster/app/ldc.c.
// Uses a 4 KiB stack wire buffer (with mmap/malloc fallback for larger payloads), supports both Linux
// abstract Unix sockets ('@name') and filesystem Unix sockets, forwards client cwd/umask/SOURCE_DATE_EPOCH/TZ
// and argv, and falls back transparently to execve of sibling buster-cc when no daemon answers or a request
// is declined.

#include <buster/base.h>
#include <buster/compiler/daemon_wire.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BUSTER_WF_WFC_STACK_WIRE 4096
#define BUSTER_WF_WFC_MAX_CWD 4096
#define BUSTER_WF_WFC_STACK_ARGV 256

static bool wfc_streq(const char* a, const char* b)
{
    size_t i = 0;
    while (a[i] != 0 && a[i] == b[i])
    {
        i += 1;
    }
    return a[i] == b[i];
}

static bool wfc_starts_with(const char* s, const char* prefix)
{
    size_t i = 0;
    while (prefix[i] != 0 && s[i] == prefix[i])
    {
        i += 1;
    }
    return prefix[i] == 0;
}

#if (defined(BUSTER_WF_CLIENT_LIBC) && BUSTER_WF_CLIENT_LIBC) || defined(__FTLC__)

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static size_t wfc_strlen(const char* s)
{
    return strlen(s);
}

static void wfc_copy(void* dst, const void* src, size_t len)
{
    if (len != 0)
    {
        memcpy(dst, src, len);
    }
}

static int wfc_connect_unix(const char* socket_path)
{
    int result = -1;
    if (socket_path != 0 && socket_path[0] != 0)
    {
        const size_t len = strlen(socket_path);
        const bool is_abstract = socket_path[0] == '@';
        struct sockaddr_un addr = { 0 };
        const bool fits = is_abstract ? (len > 1 && len <= sizeof(addr.sun_path)) : (len < sizeof(addr.sun_path));
        if (fits)
        {
            const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (fd >= 0)
            {
                addr.sun_family = AF_UNIX;
                socklen_t alen = 0;
                if (is_abstract)
                {
                    addr.sun_path[0] = '\0';
                    memcpy(addr.sun_path + 1, socket_path + 1, len - 1);
                    alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len);
                }
                else
                {
                    memcpy(addr.sun_path, socket_path, len + 1);
                    alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len + 1);
                }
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

static bool wfc_write_all(int fd, const void* buf, size_t len, bool is_socket)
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

static bool wfc_read_all(int fd, void* buf, size_t len)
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

static uint8_t* wfc_alloc_wire(size_t size, uint8_t* stack_buf)
{
    return size <= BUSTER_WF_WFC_STACK_WIRE ? stack_buf : malloc(size);
}

static void wfc_free_wire(uint8_t* ptr, size_t size, const uint8_t* stack_buf)
{
    BUSTER_UNUSED(size);
    if (ptr != 0 && ptr != stack_buf)
    {
        free(ptr);
    }
}

static char** wfc_alloc_argv(size_t count, char** stack_argv)
{
    return count <= BUSTER_WF_WFC_STACK_ARGV ? stack_argv : malloc(count * sizeof(char*));
}

static void wfc_free_argv(char** ptr, size_t count, char* const* stack_argv)
{
    BUSTER_UNUSED(count);
    if (ptr != 0 && ptr != stack_argv)
    {
        free(ptr);
    }
}

static void wfc_close(int fd)
{
    close(fd);
}

static int wfc_exec_sibling(char** argv, char** envp)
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
        memcpy(exe + base, "buster-cc", 10);
        execve(exe, argv, envp);
    }
    static const char msg[] = "buster-wfc: cannot execute sibling buster-cc\n";
    wfc_write_all(STDERR_FILENO, msg, sizeof(msg) - 1, false);
    return 127;
}

static const char* wfc_getcwd(char* buf, size_t size)
{
    const char* cwd = getcwd(buf, size);
    return cwd != 0 ? cwd : "";
}

static bool wfc_stat(const char* path, struct stat* status)
{
    return stat(path, status) == 0;
}

static uint32_t wfc_umask(void)
{
    const mode_t mask = umask(0);
    umask(mask);
    return (uint32_t)mask;
}

#else

#include <emmintrin.h>
#include <sys/stat.h>
#include <sys/syscall.h>

#define BUSTER_WFC_AF_UNIX 1
#define BUSTER_WFC_SOCK_STREAM 1
#define BUSTER_WFC_SOCK_CLOEXEC 0x80000
#define BUSTER_WFC_MSG_NOSIGNAL 0x4000
#define BUSTER_WFC_EINTR 4
#define BUSTER_WFC_PROT_READ 1
#define BUSTER_WFC_PROT_WRITE 2
#define BUSTER_WFC_MAP_PRIVATE 2
#define BUSTER_WFC_MAP_ANONYMOUS 0x20

typedef struct WfcSockaddrUn WfcSockaddrUn;
struct WfcSockaddrUn
{
    uint16_t sun_family;
    char sun_path[108];
};

static inline long wfc_sys1(long n, long a1)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a1) : "rcx", "r11", "memory");
    return ret;
}

static inline long wfc_sys2(long n, long a1, long a2)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2) : "rcx", "r11", "memory");
    return ret;
}

static inline long wfc_sys3(long n, long a1, long a2, long a3)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory");
    return ret;
}

static inline long wfc_sys6(long n, long a1, long a2, long a3, long a4, long a5, long a6)
{
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    register long r9 __asm__("r9") = a6;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return ret;
}

static size_t wfc_strlen(const char* s)
{
    const uintptr_t addr = (uintptr_t)s;
    const uintptr_t aligned = addr & ~(uintptr_t)15;
    const unsigned lead = (unsigned)(addr & 15);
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

static void wfc_copy(void* dst, const void* src, size_t len)
{
    if (len != 0)
    {
        memcpy(dst, src, len);
    }
}

static int wfc_connect_unix(const char* socket_path)
{
    int result = -1;
    if (socket_path != 0 && socket_path[0] != 0)
    {
        const size_t len = wfc_strlen(socket_path);
        const bool is_abstract = socket_path[0] == '@';
        WfcSockaddrUn addr = { 0 };
        const bool fits = is_abstract ? (len > 1 && len <= sizeof(addr.sun_path)) : (len < sizeof(addr.sun_path));
        if (fits)
        {
            const int fd = (int)wfc_sys3(SYS_socket, BUSTER_WFC_AF_UNIX, BUSTER_WFC_SOCK_STREAM | BUSTER_WFC_SOCK_CLOEXEC, 0);
            if (fd >= 0)
            {
                addr.sun_family = BUSTER_WFC_AF_UNIX;
                long alen = 0;
                if (is_abstract)
                {
                    addr.sun_path[0] = '\0';
                    wfc_copy(addr.sun_path + 1, socket_path + 1, len - 1);
                    alen = (long)(offsetof(WfcSockaddrUn, sun_path) + len);
                }
                else
                {
                    wfc_copy(addr.sun_path, socket_path, len + 1);
                    alen = (long)(offsetof(WfcSockaddrUn, sun_path) + len + 1);
                }
                long rc = -BUSTER_WFC_EINTR;
                while (rc == -BUSTER_WFC_EINTR)
                {
                    rc = wfc_sys3(SYS_connect, fd, (long)&addr, alen);
                }
                if (rc == 0)
                {
                    result = fd;
                }
                else
                {
                    wfc_sys1(SYS_close, fd);
                }
            }
        }
    }
    return result;
}

static bool wfc_write_all(int fd, const void* buf, size_t len, bool is_socket)
{
    const uint8_t* p = buf;
    size_t off = 0;
    bool ok = true;
    while (ok && off < len)
    {
        const long n = is_socket ? wfc_sys6(SYS_sendto, fd, (long)(p + off), (long)(len - off), BUSTER_WFC_MSG_NOSIGNAL, 0, 0)
                                 : wfc_sys3(SYS_write, fd, (long)(p + off), (long)(len - off));
        if (n > 0)
        {
            off += (size_t)n;
        }
        else if (n != -BUSTER_WFC_EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static bool wfc_read_all(int fd, void* buf, size_t len)
{
    uint8_t* p = buf;
    size_t off = 0;
    bool ok = true;
    while (ok && off < len)
    {
        const long n = wfc_sys3(SYS_read, fd, (long)(p + off), (long)(len - off));
        if (n > 0)
        {
            off += (size_t)n;
        }
        else if (n != -BUSTER_WFC_EINTR)
        {
            ok = false;
        }
    }
    return ok;
}

static uint8_t* wfc_alloc_wire(size_t size, uint8_t* stack_buf)
{
    uint8_t* result = stack_buf;
    if (size > BUSTER_WF_WFC_STACK_WIRE)
    {
        const long addr = wfc_sys6(SYS_mmap, 0, (long)size, BUSTER_WFC_PROT_READ | BUSTER_WFC_PROT_WRITE, BUSTER_WFC_MAP_PRIVATE | BUSTER_WFC_MAP_ANONYMOUS, -1, 0);
        result = (unsigned long)addr > (unsigned long)-4096L ? 0 : (uint8_t*)addr;
    }
    return result;
}

static void wfc_free_wire(uint8_t* ptr, size_t size, const uint8_t* stack_buf)
{
    if (ptr != 0 && ptr != stack_buf)
    {
        wfc_sys2(SYS_munmap, (long)ptr, (long)size);
    }
}

static char** wfc_alloc_argv(size_t count, char** stack_argv)
{
    char** result = stack_argv;
    if (count > BUSTER_WF_WFC_STACK_ARGV)
    {
        const long bytes = (long)(count * sizeof(char*));
        const long addr = wfc_sys6(SYS_mmap, 0, bytes, BUSTER_WFC_PROT_READ | BUSTER_WFC_PROT_WRITE, BUSTER_WFC_MAP_PRIVATE | BUSTER_WFC_MAP_ANONYMOUS, -1, 0);
        result = (unsigned long)addr > (unsigned long)-4096L ? 0 : (char**)addr;
    }
    return result;
}

static void wfc_free_argv(char** ptr, size_t count, char* const* stack_argv)
{
    if (ptr != 0 && ptr != stack_argv)
    {
        wfc_sys2(SYS_munmap, (long)ptr, (long)(count * sizeof(char*)));
    }
}

static void wfc_close(int fd)
{
    wfc_sys1(SYS_close, fd);
}

static int wfc_exec_sibling(char** argv, char** envp)
{
    char exe[4096];
    const long n = wfc_sys3(SYS_readlink, (long)"/proc/self/exe", (long)exe, (long)(sizeof(exe) - 16));
    if (n > 0)
    {
        long slash = n - 1;
        while (slash >= 0 && exe[slash] != '/')
        {
            slash -= 1;
        }
        const long base = slash >= 0 ? slash + 1 : 0;
        wfc_copy(exe + base, "buster-cc", 10);
        wfc_sys3(SYS_execve, (long)exe, (long)argv, (long)envp);
    }
    static const char msg[] = "buster-wfc: cannot execute sibling buster-cc\n";
    wfc_write_all(2, msg, sizeof(msg) - 1, false);
    return 127;
}

static const char* wfc_getcwd(char* buf, size_t size)
{
    const long r = wfc_sys2(SYS_getcwd, (long)buf, (long)size);
    return r > 0 && buf[0] == '/' ? buf : "";
}

static bool wfc_stat(const char* path, struct stat* status)
{
    return wfc_sys2(SYS_stat, (long)path, (long)status) == 0;
}

static uint32_t wfc_umask(void)
{
    const long mask = wfc_sys1(SYS_umask, 0);
    wfc_sys1(SYS_umask, mask);
    return (uint32_t)mask;
}

#endif

static const char* wfc_find_env(char** envp, const char* key)
{
    const char* found = 0;
    const size_t klen = wfc_strlen(key);
    for (size_t i = 0; found == 0 && envp != 0 && envp[i] != 0; i += 1)
    {
        if (wfc_starts_with(envp[i], key))
        {
            found = envp[i] + klen;
        }
    }
    return found;
}

static bool wfc_opt_takes_operand(const char* a)
{
    static const char* const exact[] = {
        "-o",
        "-I",
        "-D",
        "-U",
        "-MF",
        "-MT",
        "-MQ",
        "-iquote",
        "-isystem",
        "-idirafter",
        "-include",
        "-x",
        "--manifest",
        "--manifest-report",
        "--tile-target",
        "--lanes",
        "--lane-cpus",
        "-include-pch",
        "-imacros",
        "-isysroot",
        "-isystem-after",
        "-iprefix",
        "-iwithprefixbefore",
        "-iwithprefix",
        "-iframework",
        "-ivfsoverlay",
        "-imultilib",
        "-Xclang",
        "-Xpreprocessor",
        "-Xassembler",
        "-Xlinker",
        "-MJ",
        "-target",
        "-aux-info",
        "-L",
        "-l",
        "-T",
        "-B",
        "--sysroot",
        "--param",
        "--target",
    };
    bool takes = false;
    for (size_t i = 0; !takes && i < sizeof(exact) / sizeof(exact[0]); i += 1)
    {
        takes = wfc_streq(a, exact[i]);
    }
    return takes;
}

static size_t wfc_put(uint8_t* wire, size_t cursor, const char* text)
{
    const uint32_t length = (uint32_t)wfc_strlen(text);
    wfc_copy(wire + cursor, &length, sizeof(length));
    wfc_copy(wire + cursor + sizeof(length), text, (size_t)length + 1);
    return cursor + sizeof(length) + length + 1;
}

static bool wfc_stream_fd(int sock_fd, int dst_fd, uint32_t total, uint8_t* chunk_buf)
{
    uint32_t rem = total;
    bool ok = true;
    while (ok && rem != 0)
    {
        const size_t step = rem < BUSTER_WF_WFC_STACK_WIRE ? rem : BUSTER_WF_WFC_STACK_WIRE;
        ok = wfc_read_all(sock_fd, chunk_buf, step) && wfc_write_all(dst_fd, chunk_buf, step, false);
        rem -= (uint32_t)step;
    }
    return ok;
}

static int wfc_fallback_exec(int argc, char** argv, char** envp)
{
    char* stack_argv[BUSTER_WF_WFC_STACK_ARGV];
    const size_t cap = (size_t)(argc > 0 ? argc : 1) + 1;
    char** const stripped = wfc_alloc_argv(cap, stack_argv);
    int result = 127;
    if (stripped != 0)
    {
        size_t n = 0;
        stripped[n++] = argc > 0 ? argv[0] : (char*)"buster-cc";
        for (int i = 1; i < argc; i += 1)
        {
            if (wfc_streq(argv[i], "--socket") && i + 1 < argc)
            {
                i += 1;
            }
            else if (wfc_starts_with(argv[i], "--socket="))
            {
            }
            else
            {
                stripped[n++] = argv[i];
                if (wfc_opt_takes_operand(argv[i]) && i + 1 < argc)
                {
                    i += 1;
                    stripped[n++] = argv[i];
                }
            }
        }
        stripped[n] = 0;
        result = wfc_exec_sibling(stripped, envp);
        wfc_free_argv(stripped, cap, stack_argv);
    }
    else
    {
        result = wfc_exec_sibling(argv, envp);
    }
    return result;
}

int buster_wfc_entry(int argc, char** argv, char** envp);

int buster_wfc_entry(int argc, char** argv, char** envp)
{
    int result = 1;
    const char* socket_path = wfc_find_env(envp, "BUSTER_WF_SOCKET=");
    uint32_t kind = WF_DAEMON_REQ_COMPILE;
    bool mode_valid = true;

    for (int i = 1; mode_valid && i < argc; i += 1)
    {
        if (wfc_streq(argv[i], "--stop"))
        {
            kind = WF_DAEMON_REQ_STOP;
        }
        else if (wfc_streq(argv[i], "--ping"))
        {
            kind = WF_DAEMON_REQ_PING;
        }
        else if (wfc_streq(argv[i], "--stats"))
        {
            kind = WF_DAEMON_REQ_STATS;
        }
        else if (wfc_streq(argv[i], "--socket"))
        {
            mode_valid = i + 1 < argc && argv[i + 1][0] != 0;
            if (mode_valid)
            {
                socket_path = argv[++i];
            }
        }
        else if (wfc_starts_with(argv[i], "--socket="))
        {
            const char* const val = argv[i] + 9;
            mode_valid = val[0] != 0;
            socket_path = val;
        }
        else if (wfc_opt_takes_operand(argv[i]) && i + 1 < argc)
        {
            i += 1;
        }
    }

    if (!mode_valid)
    {
        static const char msg[] = "buster-wfc: invalid --socket option\n";
        wfc_write_all(2, msg, sizeof(msg) - 1, false);
    }
    else
    {
        const int fd = wfc_connect_unix(socket_path);
        if (fd < 0)
        {
            if (kind != WF_DAEMON_REQ_COMPILE)
            {
                static const char msg[] = "buster-wfc: cannot connect to daemon socket\n";
                wfc_write_all(2, msg, sizeof(msg) - 1, false);
            }
            else
            {
                result = wfc_fallback_exec(argc, argv, envp);
            }
        }
        else
        {
            char cwd_buf[BUSTER_WF_WFC_MAX_CWD];
            const char* const sde = wfc_find_env(envp, "SOURCE_DATE_EPOCH=");
            const char* const tz = wfc_find_env(envp, "TZ=");
            const char* const strings[WF_DAEMON_CLIENT_STRINGS] = {
                [WF_DAEMON_CLIENT_DIRECTORY] = wfc_getcwd(cwd_buf, sizeof(cwd_buf)),
                [WF_DAEMON_CLIENT_SOURCE_DATE_EPOCH] = sde != 0 ? sde : "",
                [WF_DAEMON_CLIENT_TZ] = tz != 0 ? tz : "",
            };
            uint64_t strings_bytes = 0;
            for (uint32_t s = 0; s < WF_DAEMON_CLIENT_STRINGS; s += 1)
            {
                strings_bytes += 4 + wfc_strlen(strings[s]) + 1;
            }
            uint64_t payload = strings_bytes;
            uint32_t fwd_argc = 0;
            struct stat directory = { 0 };
            const bool placed = strings[WF_DAEMON_CLIENT_DIRECTORY][0] != 0 && wfc_stat(".", &directory);
            bool ok = payload <= BUSTER_WF_DAEMON_MAX_PAYLOAD && (placed || kind != WF_DAEMON_REQ_COMPILE);
            if (kind == WF_DAEMON_REQ_COMPILE)
            {
                for (int i = 1; ok && i < argc; i += 1)
                {
                    if (wfc_streq(argv[i], "--socket") && i + 1 < argc)
                    {
                        i += 1;
                    }
                    else if (wfc_starts_with(argv[i], "--socket="))
                    {
                    }
                    else
                    {
                        payload += 4 + wfc_strlen(argv[i]) + 1;
                        fwd_argc += 1;
                        ok = fwd_argc <= BUSTER_WF_DAEMON_MAX_ARGC && payload <= BUSTER_WF_DAEMON_MAX_PAYLOAD;
                        if (ok && wfc_opt_takes_operand(argv[i]) && i + 1 < argc)
                        {
                            i += 1;
                            payload += 4 + wfc_strlen(argv[i]) + 1;
                            fwd_argc += 1;
                            ok = fwd_argc <= BUSTER_WF_DAEMON_MAX_ARGC && payload <= BUSTER_WF_DAEMON_MAX_PAYLOAD;
                        }
                    }
                }
            }
            const size_t total = sizeof(WfDaemonWireRequest) + (size_t)payload;
            uint8_t stack_buf[BUSTER_WF_WFC_STACK_WIRE];
            uint8_t* wire = ok ? wfc_alloc_wire(total, stack_buf) : 0;
            bool fallback = false;
            if (wire != 0)
            {
                const uint32_t flags = BUSTER_WF_DAEMON_FLAG_CLOSE |
                                       (sde != 0 ? BUSTER_WF_DAEMON_FLAG_HAS_SDE : 0) |
                                       (tz != 0 ? BUSTER_WF_DAEMON_FLAG_HAS_TZ : 0);
                const WfDaemonWireRequest req = {
                    .magic = BUSTER_WF_DAEMON_MAGIC,
                    .kind = kind,
                    .flags = flags,
                    .argc = fwd_argc,
                    .payload_bytes = (uint32_t)payload,
                    .mask = wfc_umask(),
                    .device = (uint64_t)directory.st_dev,
                    .inode = (uint64_t)directory.st_ino,
                };
                wfc_copy(wire, &req, sizeof(req));
                size_t cursor = sizeof(req);
                for (uint32_t s = 0; s < WF_DAEMON_CLIENT_STRINGS; s += 1)
                {
                    cursor = wfc_put(wire, cursor, strings[s]);
                }
                if (kind == WF_DAEMON_REQ_COMPILE)
                {
                    for (int i = 1; i < argc; i += 1)
                    {
                        if (wfc_streq(argv[i], "--socket") && i + 1 < argc)
                        {
                            i += 1;
                        }
                        else if (wfc_starts_with(argv[i], "--socket="))
                        {
                        }
                        else
                        {
                            cursor = wfc_put(wire, cursor, argv[i]);
                            if (wfc_opt_takes_operand(argv[i]) && i + 1 < argc)
                            {
                                i += 1;
                                cursor = wfc_put(wire, cursor, argv[i]);
                            }
                        }
                    }
                }
                const bool sent = wfc_write_all(fd, wire, total, true);
                wfc_free_wire(wire, total, stack_buf);
                WfDaemonWireResponse resp = { 0 };
                const bool got_hdr = sent && wfc_read_all(fd, &resp, sizeof(resp)) &&
                                     resp.magic == BUSTER_WF_DAEMON_MAGIC &&
                                     resp.stdout_bytes <= BUSTER_WF_DAEMON_MAX_PAYLOAD &&
                                     resp.stderr_bytes <= BUSTER_WF_DAEMON_MAX_PAYLOAD;
                if (got_hdr)
                {
                    const bool out_ok = wfc_stream_fd(fd, 1, resp.stdout_bytes, stack_buf);
                    const bool err_ok = out_ok && wfc_stream_fd(fd, 2, resp.stderr_bytes, stack_buf);
                    result = err_ok ? resp.exit_code : 1;
                }
                else
                {
                    fallback = kind == WF_DAEMON_REQ_COMPILE;
                }
            }
            else
            {
                fallback = kind == WF_DAEMON_REQ_COMPILE;
            }
            wfc_close(fd);
            if (fallback)
            {
                result = wfc_fallback_exec(argc, argv, envp);
            }
        }
    }
    return result;
}

#if (defined(BUSTER_WF_CLIENT_LIBC) && BUSTER_WF_CLIENT_LIBC) || defined(__FTLC__)
int main(int argc, char** argv, char** envp)
{
    return buster_wfc_entry(argc, argv, envp);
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
        "call buster_wfc_entry\n"
        "mov %%eax, %%edi\n"
        "mov $231, %%eax\n"
        "syscall\n"
        :
        :
        : "memory");
}
#endif
