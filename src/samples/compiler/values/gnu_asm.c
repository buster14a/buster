// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU alternate keyword `asm` and empty inline-asm barriers (#5588): the barrier's operand must keep its value,
// including when `asm` is used as a trailing symbol-rename keyword. The x87 supported templates, musl's atomics and
// the accepted cpuid forms (#5574) also keep their values. gnu_asm_main.c prints the results and the values suite compares them with clang's.
// `typeof` is the other keyword of the GNU modes alone (#5637): as a specifier, in type names, in macros, and pasted together.

int ga_barrier(int x)
{
    asm volatile ("" : : "g" (x) : "memory");
    return x;
}

int ga_barrier_two(int x, int y)
{
    int v = x;
    asm volatile ("" : : "g" (v), "r" (y) : "memory");
    return v + y;
}

int ga_barrier_rw(int x)
{
    int v = x * 3 + 5;
    asm volatile ("" : "+r" (v) : : "memory");
    return v;
}

int ga_underscore_barrier(int x)
{
    __asm__ volatile ("" : : "g" (x) : "memory");
    return x;
}

int ga_renamed(int v) asm ("ga_real_impl");

int ga_use_rename(int v)
{
    return ga_renamed(v);
}

#define GA_BARRIER(x) asm volatile ("" : "+r" (x) : : "memory")
int ga_macro_barrier(int v)
{
    GA_BARRIER(v);
    return v;
}

long double ga_fabsl(long double x)
{
    __asm__("fabs" : "+t"(x));
    return x;
}

long double ga_sqrtl(long double x)
{
    __asm__("fsqrt" : "+t"(x));
    return x;
}

long double ga_rintl(long double x)
{
    __asm__("frndint" : "+t"(x));
    return x;
}

long long ga_llrintl(long double x)
{
    long long r;
    __asm__("fistpll %0" : "=m"(r) : "t"(x) : "st");
    return r;
}

long double ga_fmodl(long double x, long double y)
{
    unsigned short fpsr;
    do
    {
        __asm__("fprem; fnstsw %%ax" : "+t"(x), "=a"(fpsr) : "u"(y));
    }
    while (fpsr & 0x400);
    return x;
}

long double ga_remainderl(long double x, long double y)
{
    unsigned short fpsr;
    do
    {
        __asm__("fprem1; fnstsw %%ax" : "+t"(x), "=a"(fpsr) : "u"(y));
    }
    while (fpsr & 0x400);
    return x;
}

// musl's x86_64 atomics (arch/x86_64/atomic_arch.h), matched whole with their operand constraints (#5574).
// ga_store is a_store: its template contains "lock ; or", which the substring matcher compiled as an atomic OR, so
// a store of 0 left the old value (pthread_spin_unlock, pthread_barrier_wait's lock release).
int ga_store(int old, int x)
{
    volatile int v = old;
    __asm__ __volatile__("mov %1, %0 ; lock ; orl $0,(%%rsp)" : "=m"(v) : "r"(x) : "memory");
    return v;
}

int ga_cas(int old, int t, int s)
{
    volatile int v = old;
    __asm__ __volatile__("lock ; cmpxchg %3, %1" : "=a"(t), "=m"(v) : "a"(t), "r"(s) : "memory");
    return t * 1000 + v;
}

long ga_cas_long(long old, long t, long s)
{
    volatile long v = old;
    __asm__ __volatile__("lock ; cmpxchg %3, %1" : "=a"(t), "=m"(v) : "a"(t), "r"(s) : "memory");
    return t * 1000 + v;
}

int ga_swap(int old, int x)
{
    volatile int v = old;
    __asm__ __volatile__("xchg %0, %1" : "=r"(x), "=m"(v) : "0"(x) : "memory");
    return x * 1000 + v;
}

int ga_fetch_add(int old, int x)
{
    volatile int v = old;
    __asm__ __volatile__("lock ; xadd %0, %1" : "=r"(x), "=m"(v) : "0"(x) : "memory");
    return x * 1000 + v;
}

int ga_and_or(int old, int a, int o)
{
    volatile int v = old;
    __asm__ __volatile__("lock ; and %1, %0" : "=m"(v) : "r"(a) : "memory");
    __asm__ __volatile__("lock ; or %1, %0" : "=m"(v) : "r"(o) : "memory");
    return v;
}

long ga_inc_dec(int i, long l)
{
    volatile int vi = i;
    volatile long vl = l;
    __asm__ __volatile__("lock ; incl %0" : "=m"(vi) : "m"(vi) : "memory");
    __asm__ __volatile__("lock ; incl %0" : "=m"(vi) : "m"(vi) : "memory");
    __asm__ __volatile__("lock ; decq %0" : "=m"(vl) : "m"(vl) : "memory");
    return vi * 1000L + vl;
}

// The same on variables that aren't volatile, which -O0 may hold in registers: the operand is the variable and not what its value
// points at, and it has the new value behind the instruction. musl's spellings, which are the ones that are supported, say `=m` of an
// operand that `and`, `or`, `xadd`, `cmpxchg` and `xchg` also read. For a variable that nothing else can reach, a compiler that optimizes
// may then leave out the store before the instruction, as gcc does from -O1 on in ga_held_pointer. So clang's code is a reference at -O0
// only, and gnu_asm_main.c compares with the results of the same steps in plain C.
int ga_held_int(int v, int x, int s)
{
    int t = v;
    __asm__ __volatile__("lock ; incl %0" : "=m"(v) : "m"(v) : "memory");
    __asm__ __volatile__("lock ; xadd %0, %1" : "=r"(x), "=m"(v) : "0"(x) : "memory");
    __asm__ __volatile__("lock ; and %1, %0" : "=m"(v) : "r"(-3) : "memory");
    __asm__ __volatile__("lock ; or %1, %0" : "=m"(v) : "r"(s) : "memory");
    __asm__ __volatile__("lock ; cmpxchg %3, %1" : "=a"(t), "=m"(v) : "a"(v), "r"(v - 100) : "memory");
    __asm__ __volatile__("lock ; decl %0" : "=m"(t) : "m"(t) : "memory");
    return v * 10000 + x * 100 + t;
}

long ga_held_long(long l, unsigned u)
{
    long old = l;
    __asm__ __volatile__("lock ; decq %0" : "=m"(l) : "m"(l) : "memory");
    __asm__ __volatile__("lock ; cmpxchg %3, %1" : "=a"(old), "=m"(l) : "a"(old), "r"(1L) : "memory"); // l isn't old
    __asm__ __volatile__("lock ; incl %0" : "=m"(u) : "m"(u) : "memory");
    return l * 3 + old * 5 + (long)u;
}

int* ga_held_pointer(int* p, int* q)
{
    int* was = q;
    __asm__ __volatile__("xchg %0, %1" : "=r"(was), "=m"(p) : "0"(was) : "memory");
    __asm__ __volatile__("mov %1, %0 ; lock ; orl $0,(%%rsp)" : "=m"(q) : "r"(p) : "memory");
    return p == q ? was : 0;
}

// cpuid with the leaf as an in-out eax (the issue's form), and as clang's <cpuid.h> writes it on x86-64 (rbx swapped
// through an "=r" operand, the leaf and subleaf through matching constraints; clang 18's xchgq and clang 23's
// dialect-alternative spellings). Leaf 0's maximum and vendor words are
// the same in either build on one machine.
unsigned ga_cpuid_plus(void)
{
    unsigned a = 0u;
    unsigned b;
    unsigned c;
    unsigned d;
    __asm__("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return a ^ b ^ c ^ d;
}

unsigned ga_cpuid_header(void)
{
    unsigned a;
    unsigned b;
    unsigned c;
    unsigned d;
    __asm("  xchgq  %%rbx,%q1\n"
          "  cpuid\n"
          "  xchgq  %%rbx,%q1"
          : "=a"(a), "=r"(b), "=c"(c), "=d"(d)
          : "0"(0u), "2"(0u));
    return a ^ b ^ c ^ d;
}

unsigned ga_cpuid_header_dialects(void)
{
    unsigned a;
    unsigned b;
    unsigned c;
    unsigned d;
    __asm("  xchg{q|}  {%%|}rbx,%q1\n"
          "  cpuid\n"
          "  xchg{q|}  {%%|}rbx,%q1"
          : "=a"(a), "=r"(b), "=c"(c), "=d"(d)
          : "0"(0u));
    return a ^ b ^ c ^ d;
}

struct GaMember
{
    char c;
    short s;
    int i;
};

typedef struct
{
    char x[5];
} GaFive;

#define GA_PASTE(a, b) a##b
#define GA_TYPE typeof
#define GA_MAX(a, b) ({ typeof(a) a_ = (a); GA_TYPE(b) b_ = (b); a_ > b_ ? a_ : b_; })
#define GA_OWNER(p, type, member) ({ const typeof(((type*)0)->member)* p_ = (p); (type*)((char*)p_ - __builtin_offsetof(type, member)); })

static const typeof(1.5f) ga_static = 2;
extern typeof(ga_barrier) ga_barrier;

static int ga_variadic(int n, ...)
{
    GaFive five;
    double d;
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    five = __builtin_va_arg(ap, typeof(five));
    d = __builtin_va_arg(ap, __typeof(d));
    const typeof(five) again = __builtin_va_arg(ap, __typeof__(five));
    __builtin_va_end(ap);
    return five.x[4] * 100 + (int)d * 10 + again.x[0];
}

long ga_typeof(short s, typeof(int) i, const typeof(double)* d)
{
    typeof(s) narrow = i;
    GA_PASTE(type, of)(s) pasted = 4;
    const typeof(s)* volatile p = &narrow;
    typeof(int[3]) three = { 1, 2, i };
    struct GaMember m = { 1, 2, i };
    const GaFive five = { { 1, 2, 3, 4, 5 } };
    long sum = GA_MAX(s, i) + (long)GA_MAX(*d, 1) * 3 + (typeof(s))(i + 65536) * 5L;
    for (typeof(s) k = 0; k < 2; k += 1)
    {
        sum += *p * 7 + three[k + 1] * 11 + pasted + sizeof(typeof(s)*) * 13;
    }
    sum += GA_OWNER(&m.s, struct GaMember, s)->i * 17 + ((typeof(m)){ 1, 2, 3 }).i * 19 + __builtin_offsetof(typeof(m), i) * 23;
    sum += _Generic(m.s, typeof(m.c): 1, typeof(m.s): 2, default: 3) * 29 + _Alignof(typeof(m)) * 31 + sizeof(typeof(five)) * 37 + (long)ga_static * 41;
    return sum * 1000 + ga_variadic(1, five, *d, five);
}
