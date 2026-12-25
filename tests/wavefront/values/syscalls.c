// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// System calls by `syscall` and the thread pointer by `mov %%fs:0,%0` (#6094), as musl's syscall_arch.h and pthread_arch.h have them:
// each number of arguments, the last three in locals that are bound to r10, r8 and r9, and results and arguments of other types. The
// kernel says whether each register had what it should: a file's bytes at an offset, a word that FUTEX_WAKE_OP changes, the old
// signal mask. syscalls_main.c prints what each function returns, and never a number that another process or run would change.

typedef unsigned long uptr;

enum
{
    N_READ = 0,
    N_WRITE = 1,
    N_CLOSE = 3,
    N_LSEEK = 8,
    N_MMAP = 9,
    N_MUNMAP = 11,
    N_RT_SIGPROCMASK = 14,
    N_PREAD64 = 17,
    N_PIPE = 22,
    N_MREMAP = 25,
    N_GETPID = 39,
    N_EXIT_GROUP = 231,
    N_FUTEX = 202,
    N_NONE = 100000,
};

static inline long sy0(long n)
{
    unsigned long ret;
    __asm__ __volatile__("syscall" : "=a"(ret) : "a"(n) : "rcx", "r11", "memory");
    return ret;
}

static inline long sy1(long n, long a1)
{
    unsigned long ret;
    __asm__ __volatile__("syscall" : "=a"(ret) : "a"(n), "D"(a1) : "rcx", "r11", "memory");
    return ret;
}

static inline long sy2(long n, long a1, long a2)
{
    unsigned long ret;
    __asm__ __volatile__("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2) : "rcx", "r11", "memory");
    return ret;
}

static inline long sy3(long n, long a1, long a2, long a3)
{
    unsigned long ret;
    __asm__ __volatile__("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory");
    return ret;
}

static inline long sy4(long n, long a1, long a2, long a3, long a4)
{
    unsigned long ret;
    register long r10 __asm__("r10") = a4;
    __asm__ __volatile__("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10) : "rcx", "r11", "memory");
    return ret;
}

static inline long sy5(long n, long a1, long a2, long a3, long a4, long a5)
{
    unsigned long ret;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    __asm__ __volatile__("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8) : "rcx", "r11", "memory");
    return ret;
}

static inline long sy6(long n, long a1, long a2, long a3, long a4, long a5, long a6)
{
    unsigned long ret;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    register long r9 __asm__("r9") = a6;
    __asm__ __volatile__("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return ret;
}

static inline uptr sy_tp(void)
{
    uptr tp;
    __asm__("mov %%fs:0,%0" : "=r"(tp));
    return tp;
}

// ---- Each number of arguments ----

long sy_getpid(void)
{
    return sy0(N_GETPID);
}

long sy_close_nothing(void)
{
    return sy1(N_CLOSE, -1);
}

// Two arguments, and objects of this function that only the kernel writes to. What it reads has to be there before each call.
long sy_pipe(char* out)
{
    int fds[2] = { -1, -1 };
    char part[4] = { 'a', 'b', 'c', 'd' };
    long sum = sy2(N_PIPE, (long)fds, 0) * 1000;
    sum += sy3(N_WRITE, fds[1], (long)part, 4);
    part[1] = 'X';
    part[3] = 'Y';
    sum += sy3(N_WRITE, fds[1], (long)part, 3);
    part[0] = part[1] = part[2] = 'z';
    sum += sy3(N_READ, fds[0], (long)out, 16);
    sum += sy3(N_WRITE, fds[1], (long)&out[2], 2);
    out[2] = '-';
    sum += sy3(N_READ, fds[0], (long)part, 4) * 100;
    out[8] = part[0];
    out[9] = part[1];
    out[10] = part[2];
    return sum + sy1(N_CLOSE, fds[0]) + sy1(N_CLOSE, fds[1]);
}

int sy_global;

// A variable that a system call writes to through its address has its new value after it.
long sy_rereads(int fd)
{
    sy_global = 5;
    int own = 6;
    long got = sy4(N_PREAD64, fd, (long)&sy_global, 4, 8);
    got += sy4(N_PREAD64, fd, (long)&own, 4, 12);
    return got * 1000000 + sy_global * 1000L + own;
}

long sy_seek(int fd, long at)
{
    const long before = sy3(N_LSEEK, fd, 0, 1);
    const long there = sy3(N_LSEEK, fd, at, 0);
    const long back = sy3(N_LSEEK, fd, before - there, 1);
    return there * 10 + (back == before);
}

// Six arguments: the page of FD that starts at byte AT, and five: the same page elsewhere.
long sy_map(int fd, long at, long page)
{
    unsigned char* const p = (unsigned char*)sy6(N_MMAP, 0, page, 1, 2, fd, at);
    unsigned char* const free_page = (unsigned char*)sy6(N_MMAP, 0, page, 0, 0x22, -1, 0);
    long sum = p[0] + 256 * p[page - 1];
    unsigned char* const q = (unsigned char*)sy5(N_MREMAP, (long)p, page, page, 3, (long)free_page);
    sum = sum * 256 + (q == free_page ? q[1] : 0);
    return sum * 10 + sy2(N_MUNMAP, (long)q, page) + (sy6(N_MMAP, 0, page, 1, 2, fd, at + 1) == -22);
}

// Every argument comes in another register than the kernel's, some of them in each other's.
__attribute__((noinline)) long sy_wake_op(long op, unsigned* second, long count2, long count, long how, unsigned* first)
{
    return sy6(N_FUTEX, (long)first, how, count, count2, (long)second, op);
}

__attribute__((noinline)) long sy_wake_op_there(unsigned* first, long how, long count, long count2, unsigned* second, long op)
{
    return sy6(N_FUTEX, (long)first, how, count, count2, (long)second, op);
}

// What FUTEX_WAKE_OP does to a word that nobody waits for: 0 sets, 1 adds, 2 ors, 3 clears and 4 flips the bits of the operand.
unsigned sy_change(unsigned word, unsigned op, unsigned with)
{
    unsigned words[3] = { 77u, word, 88u };
    long r = sy_wake_op((long)(op << 28 | with << 12), &words[1], 1, 1, 5 | 128, &words[0]);
    r |= sy_wake_op_there(&words[0], 5 | 128, 1, 1, &words[1], (long)(op << 28 | (with + 1u) << 12));
    return r == 0 && words[0] == 77u && words[2] == 88u ? words[1] : 0xBADu;
}

long sy_old_mask(unsigned long* old, long size)
{
    return sy4(N_RT_SIGPROCMASK, 0, 0, (long)old, size);
}

void sy_exit(int status)
{
    for (;;)
    {
        __asm__ volatile("syscall" : : "a"(N_EXIT_GROUP), "D"(status));
    }
}

// ---- What is around a call ----

// More values than registers live across the calls of a loop, and the last calls' arguments are among them.
__attribute__((noinline)) long sy_crowded(long a, long b, double x, double y, int rounds)
{
    long v[4] = { a, b, a ^ b, a + b };
    long c = a * 3 - b, d = b * 5 + a, e = a - 7 * b, f = c ^ d, g = d - e, h = e * f, i = g ^ h, j = h + a, k = i - b, l = j ^ c;
    double z = x * y, w = x - y;
    for (int n = 0; n < rounds; n += 1)
    {
        const long r = sy6(N_NONE + n, c, d, e, f, g, h);
        a += r;
        c = d ^ a;
        d = e - c;
        e = f + d + v[n & 3];
        f = g ^ e;
        g = h - f;
        h = i + g;
        i = j ^ h;
        j = k - i;
        k = l + j;
        l = b ^ k;
        z = z * 0.5 + w;
        w -= x;
        v[n & 3] = sy2(N_NONE, k, l) + n;
    }
    return a ^ c ^ d ^ e ^ f ^ g ^ h ^ i ^ j ^ k ^ l ^ (long)(z * 64.0) ^ (long)(w * 64.0) ^ v[0] ^ v[1] ^ v[2] ^ v[3];
}

static int sy_seen[8];
static int sy_seen_count;

static long sy_note(int which, long value)
{
    sy_seen[sy_seen_count++ & 7] = which;
    return value;
}

// Each operand is evaluated once, and the inputs in their order.
long sy_once(void)
{
    long results[4] = { 1, 1, 1, 1 };
    int at = 1;
    sy_seen_count = 0;
    __asm__ __volatile__("syscall" : "=a"(results[at++]) : "a"(sy_note(1, N_CLOSE)), "D"(sy_note(2, -1)) : "rcx", "r11", "memory");
    return results[1] * 10000 + results[0] * 1000 + results[2] * 100 + at * 10 + (sy_seen_count == 2 && sy_seen[0] == 1 && sy_seen[1] == 2);
}

// Operands with branches, assignments and calls of their own, some of variables that a later one changes.
long sy_chosen(int fd, int n, long at)
{
    long sum = 0;
    for (long k = 0; k < 3; k += 1)
    {
        long there = 1000;
        __asm__ __volatile__("syscall" : "=a"(there) : "a"((long)N_LSEEK), "D"(fd), "S"(n > k ? at + k : (at += 7) - k), "d"(k == 1 && n != 1 ? sy_note(3, 1L) : 0L) : "rcx", "r11", "memory");
        sum = sum * 1000 + there;
    }
    return sum;
}

// ---- Types ----

struct SyResults
{
    int first;
    short second;
    signed char third;
    unsigned char fourth;
    unsigned fifth;
    void* sixth;
};

void sy_results(struct SyResults* s, volatile long* watched)
{
    // The kernel reads 32 bits of these. What a register has above an operand's own bits is open.
    const unsigned number = N_CLOSE;
    const int fd = -1;
    __asm__ __volatile__("syscall" : "=a"(s->first) : "a"(N_CLOSE), "D"(-1) : "rcx", "r11");
    __asm__ __volatile__("syscall" : "=a"(s->second) : "a"(number), "D"(fd) : "rcx", "r11");
    __asm__ __volatile__("syscall" : "=a"(s->third) : "a"((long)number), "D"((unsigned)fd) : "rcx", "r11");
    __asm__ __volatile__("syscall" : "=a"(s->fourth) : "a"(*watched), "D"((void*)-1L) : "rcx", "r11");
    __asm__("syscall" : "=a"(s->fifth) : "a"(3ULL), "D"(~0UL) : "rcx", "r11", "cc", "memory");
    __asm__ __volatile__("syscall" : "=a"(s->sixth) : "a"(3L), "D"(-1L) : "rcx", "r11");
    __asm__ __volatile__("syscall" : "=a"(*watched) : "a"(3L), "D"(-1L) : "rcx", "r11");
}

// Without a result that anyone reads, and with white space around the instruction.
void sy_ignored(void)
{
    long ret;
    __asm__ __volatile__("\n\tsyscall\n" : "=a"(ret) : "a"(N_GETPID) : "rcx", "r11");
}

// ---- Locals that are bound to a register ----

// In any order, without a first value, changed between two calls, of other types, and read again as the variables that they are.
long sy_bound(int fd, char* out)
{
    register int r9 __asm__("r9");
    register const char* r8 __asm("r8");
    register unsigned long r10 asm("r10") = 3;
    long ret, sum = 0;
    r9 = 0;
    r8 = 0;
    for (int n = 0; n < 3; n += 1)
    {
        __asm__ __volatile__("syscall" : "=a"(ret) : "a"(N_PREAD64), "D"(fd), "S"(out + n), "d"(1), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
        r10 += 16;
        r9 -= 1;
        sum += ret;
    }
    return sum * 1000 + (long)r10 * 10 + r9 + (r8 == 0);
}

// Two scopes have a variable of one register, one after the other, and a third has another variable of the same name.
long sy_scopes(int fd)
{
    long sum = 0;
    unsigned char c = 0;
    register long there __asm__("r10");
    {
        register long there __asm__("r10") = 7;
        long ret;
        __asm__ __volatile__("syscall" : "=a"(ret) : "a"(17L), "D"(fd), "S"(&c), "d"(1L), "r"(there) : "rcx", "r11", "memory");
        sum += ret * 1000 + c;
    }
    there = 5;
    {
        long ret;
        __asm__ __volatile__("syscall" : "=a"(ret) : "a"(17L), "D"(fd), "S"(&c), "d"(1L), "r"(there) : "rcx", "r11", "memory");
        sum = sum * 1000 + ret * 1000 + c;
    }
    {
        long there = 9;
        sum += sy4(17, fd, (long)&c, 1, there) + c + there;
    }
    return sum;
}

// ---- The thread pointer ----

uptr sy_thread(void)
{
    return sy_tp();
}

struct SyThread
{
    struct SyThread* tcb;
    void* dtv;
    struct SyThread* self;
};

// A thread's first word leads to itself, and with glibc so does its third.
int sy_thread_self(void)
{
    struct SyThread* t;
    void* again;
    __asm__ __volatile__("mov %%fs:0,%0" : "=r"(t));
    __asm__("mov %%fs:0,%0" : "=r"(again));
    return (t->tcb == t) + 2 * (t->self == t) + 4 * (again == (void*)t) + 8 * (((struct SyThread*)sy_tp())->self == again);
}

_Thread_local long sy_own = 41;

// It comes to each register, and to a slot of the frame, while other values and a thread-local object's address live.
__attribute__((noinline)) long sy_thread_crowded(long a, long b, long c, long d, long e, long f)
{
    const uptr t0 = sy_tp();
    const long g = a * b, h = b * c, i = c * d, j = d * e, k = e * f, l = f * a, m = a ^ d;
    const uptr t1 = sy_tp(), t2 = sy_tp(), t3 = sy_tp(), t4 = sy_tp(), t5 = sy_tp(), t6 = sy_tp(), t7 = sy_tp();
    long* const own = &sy_own;
    *own += a;
    const long gone = sy0(N_NONE);
    const uptr t8 = sy_tp();
    *own -= a;
    return (long)((t0 - t1) | (t1 - t2) | (t2 - t3) | (t3 - t4) | (t4 - t5) | (t5 - t6) | (t6 - t7) | (t7 - t8)) + (a + b + c + d + e + f) + (g ^ h ^ i ^ j ^ k ^ l ^ m) + gone + sy_own;
}
