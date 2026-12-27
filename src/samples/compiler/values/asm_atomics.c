// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The atomic operations, bit scans and SSE instructions that musl's headers and mathematics have as inline assembly (#6094:
// arch/x86_64/atomic_arch.h, src/math/x86_64), on integers of both sizes, pointers, members, elements and locals. A function's name says
// what wf_gates looks for in the object, as in atomic_paths.c, since threads show a missing lock only by luck: update_* has a lock,
// store_* an xchg with memory or a store with a fence behind it, and plain_* none of them.
#include "asm_atomics.h"

#define DEFINE_WORD(T, n)                                                                                                                      \
    static inline T cas_##n(volatile T* p, T t, T s)                                                                                           \
    {                                                                                                                                          \
        __asm__ __volatile__("lock ; cmpxchg %3, %1" : "=a"(t), "=m"(*p) : "a"(t), "r"(s) : "memory");                                         \
        return t;                                                                                                                              \
    }                                                                                                                                          \
    static inline T swap_##n(volatile T* p, T v)                                                                                               \
    {                                                                                                                                          \
        __asm__ __volatile__("xchg %0, %1" : "=r"(v), "=m"(*p) : "0"(v) : "memory");                                                           \
        return v;                                                                                                                              \
    }                                                                                                                                          \
    static inline void put_##n(volatile T* p, T x)                                                                                             \
    {                                                                                                                                          \
        __asm__ __volatile__("mov %1, %0 ; lock ; orl $0,(%%rsp)" : "=m"(*p) : "r"(x) : "memory");                                             \
    }                                                                                                                                          \
    T update_cas_##n(volatile T* p, T t, T s) { return cas_##n(p, t, s); }                                                                     \
    T store_swap_##n(volatile T* p, T v) { return swap_##n(p, v); }                                                                           \
    void store_put_##n(volatile T* p, T x) { put_##n(p, x); }                                                                                  \
    T update_member_##n(struct Words_##n* w, T t, T s) { return cas_##n(&w->second, swap_##n(&w->first, t), s); }                              \
    T store_element_##n(struct Words_##n* w, int i, T s)                                                                                      \
    {                                                                                                                                          \
        /* The object's address is computed once, whatever the statement does with it. */                                                      \
        T old = s;                                                                                                                             \
        __asm__ __volatile__("xchg %0, %1" : "=r"(old), "=m"(w->more[i++]) : "0"(s) : "memory");                                               \
        w->index = i;                                                                                                                          \
        return old;                                                                                                                            \
    }
#define DEFINE_NUMBER(T, n, SUFFIX)                                                                                                            \
    static inline T fetch_add_##n(volatile T* p, T v)                                                                                          \
    {                                                                                                                                          \
        __asm__ __volatile__("lock ; xadd %0, %1" : "=r"(v), "=m"(*p) : "0"(v) : "memory");                                                    \
        return v;                                                                                                                              \
    }                                                                                                                                          \
    static inline void and_##n(volatile T* p, T v) { __asm__ __volatile__("lock ; and %1, %0" : "=m"(*p) : "r"(v) : "memory"); }                \
    static inline void or_##n(volatile T* p, T v) { __asm__ __volatile__("lock ; or %1, %0" : "=m"(*p) : "r"(v) : "memory"); }                  \
    static inline void inc_##n(volatile T* p) { __asm__ __volatile__("lock ; inc" SUFFIX " %0" : "=m"(*p) : "m"(*p) : "memory"); }              \
    static inline void dec_##n(volatile T* p) { __asm__ __volatile__("lock ; dec" SUFFIX " %0" : "=m"(*p) : "m"(*p) : "memory"); }              \
    T update_fetch_add_##n(volatile T* p, T v) { return fetch_add_##n(p, v); }                                                                 \
    void update_add_unread_##n(volatile T* p, T v) { (void)fetch_add_##n(p, v); }                                                              \
    void update_and_##n(volatile T* p, T v) { and_##n(p, v); }                                                                                 \
    T update_or_##n(volatile T* p, T v) { or_##n(p, v); return v; }                                                                            \
    void update_inc_##n(volatile T* p) { inc_##n(p); }                                                                                         \
    void update_dec_##n(volatile T* p) { dec_##n(p); }                                                                                         \
    T update_retry_##n(volatile T* p, T v)                                                                                                     \
    {                                                                                                                                          \
        /* An update that the processor has no instruction for: multiply by 3, add, and give the old value. */                                 \
        T old = *p, seen;                                                                                                                      \
        while ((seen = cas_##n(p, old, (T)((unsigned long)old * 3u + (unsigned long)v))) != old)                                               \
        {                                                                                                                                      \
            old = seen;                                                                                                                        \
            __asm__ __volatile__("pause" : : : "memory");                                                                                      \
        }                                                                                                                                      \
        return old;                                                                                                                            \
    }                                                                                                                                          \
    T update_local_##n(T a, T b)                                                                                                               \
    {                                                                                                                                          \
        /* Objects of the function's own, which only volatile or an address keeps in memory, and values that live across. */                   \
        volatile T v = a;                                                                                                                      \
        T w[2] = { b, a };                                                                                                                     \
        const T sum = a ^ b;                                                                                                                   \
        inc_##n(&v);                                                                                                                           \
        and_##n(&w[1], b);                                                                                                                     \
        or_##n(&w[0], v);                                                                                                                      \
        dec_##n(&w[1]);                                                                                                                        \
        put_##n(&w[0], (T)(w[0] ^ w[1]));                                                                                                      \
        return (T)(w[0] ^ (sum & v)) ^ fetch_add_##n(&v, b);                                                                                   \
    }

WORDS(DEFINE_WORD)
NUMBERS(DEFINE_NUMBER)

// The lock and the unlock of musl's stdio, and one that turns until it has the lock.
static volatile int mutex;
static int counted;

int update_lock_and_count(int rounds)
{
    for (int i = 0; i < rounds; i += 1)
    {
        while (cas_int(&mutex, 0, 1) != 0)
        {
            __asm__ __volatile__("pause" : : : "memory");
        }
        // A plain variable that the lock protects: nothing of it may move out of the two statements.
        counted = counted * 5 + 1;
        counted = (counted - 1) / 5 + 1;
        put_int(&mutex, 0);
    }
    return counted;
}

volatile int waiting;

int store_leave(int* data, int x)
{
    *data = x;
    put_int(&waiting, 0);
    return *data;
}

void plain_halt(void)
{
    __asm__ __volatile__("hlt" : : : "memory");
}

// ---- Bits ----

int plain_ctz(unsigned long x)
{
    __asm__("bsf %1,%0" : "=r"(x) : "r"(x));
    return (int)x;
}

// The one function here that takes -O0's code: a volatile statement has to be there even where nobody reads its value.
int plain_ctz_volatile(unsigned long x)
{
    __asm__ __volatile__("bsf %1,%0" : "=r"(x) : "r"(x));
    return (int)x;
}

unsigned plain_ctz_int(unsigned x)
{
    unsigned r;
    __asm__("bsf %1,%0" : "=r"(r) : "r"(x));
    return r * 2u + x;
}

int plain_clz(unsigned long x)
{
    __asm__("bsr %1,%0 ; xor $63,%0" : "=r"(x) : "r"(x));
    return (int)x;
}

long plain_log2(const char* x)
{
    long r;
    __asm__("bsr %1,%0" : "=r"(r) : "r"(x));
    return r;
}

// ---- Floating point ----

double plain_fabs(double x)
{
    double t;
    __asm__("pcmpeqd %0, %0" : "=x"(t));
    __asm__("psrlq   $1, %0" : "+x"(t));
    __asm__("andps   %1, %0" : "+x"(x) : "x"(t));
    return x;
}

float plain_fabsf(float x)
{
    float t;
    __asm__("pcmpeqd %0, %0" : "=x"(t));
    __asm__("psrld   $1, %0" : "+x"(t));
    __asm__("andps   %1, %0" : "+x"(x) : "x"(t));
    return x;
}

double plain_halved(double x, double y, float* f)
{
    // The same instructions on numbers that aren't constants.
    __asm__("psrlq $1, %0" : "+x"(x));
    __asm__("psrld $1, %0" : "+x"(*f));
    __asm__("andps %1, %0" : "+x"(x) : "x"(y));
    __asm__("andps %1, %0" : "+x"(f[1]) : "x"(*f));
    return x;
}

double plain_sqrt(double x, double* also)
{
    double r;
    __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    __asm__("sqrtsd %1, %0" : "=x"(*also) : "x"(x + 1.0));
    return r + x;
}

float plain_sqrtf(float x)
{
    __asm__("sqrtss %1, %0" : "=x"(x) : "x"(x));
    return x;
}

long plain_lrint(double x)
{
    long r;
    __asm__("cvtsd2si %1, %0" : "=r"(r) : "x"(x));
    return r;
}

long long plain_llrintf(float x)
{
    long long r;
    __asm__("cvtss2si %1, %0" : "=r"(r) : "x"(x));
    return r;
}

static inline struct Rounded round_all(double x, double square)
{
    struct Rounded r;
    float f = (float)square;
    (void)take_flags();
    __asm__("cvtsd2si %1, %0" : "=r"(r.whole) : "x"(x));
    __asm__("cvtss2si %1, %0" : "=r"(r.wholef) : "x"((float)x));
    r.flags = take_flags();
    __asm__("sqrtsd %1, %0" : "=x"(r.root) : "x"(square));
    __asm__("sqrtss %1, %0" : "=x"(f) : "x"(f));
    r.flags = r.flags * 256 + take_flags();
    r.rootf = f;
    return r;
}

// The same operands again and again in one function, with another rounding mode each time. The statements aren't volatile, so a compiler may
// give all of them the first one's results, as clang and gcc do at -O2. Ours keeps each in its place, and its flags with it. So the
// reference has to be clang's code at -O0, and the harness checks every result by itself as well.
void plain_modes(double x, double square, struct Rounded* to)
{
    change_mode(1);
    to[0] = round_all(x, square);
    change_mode(2);
    to[1] = round_all(x, square);
    change_mode(0);
    to[2] = round_all(x, square);
    for (int mode = 0; mode < 4; mode += 1)
    {
        change_mode(mode);
        to[3 + mode] = round_all(x, square);
    }
    change_mode(0);
}
