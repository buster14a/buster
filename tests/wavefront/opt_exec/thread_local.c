// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Thread-local objects in optimized code (#5994). Each place that one can be in has its own instructions: this unit (own, and
// hidden, which is static), another unit of the program (other, in thread_local_main.c) and a shared library (lib, in
// thread_local_lib.c). Every type is loaded, stored, stepped, compared, converted and pointed to in each of them. Then come the
// places where the instructions that an access needs could hurt what is around them. thread_local_main.c runs all of it in
// three threads and prints every value. With WEAK, the objects from outside are weak ones instead (thread_local.h).

#include "thread_local.h"

typedef void (*Emit)(const char* what, long value);

#define DEFINE(T, name, value) _Thread_local T name = value;
#define DEFINE_STATIC(T, name, value) static _Thread_local T name = value;
#define DECLARE(T, name, value) OUTSIDE T name;
SCALARS(own, DEFINE)
SCALARS(hidden, DEFINE_STATIC)
SCALARS(other, DECLARE)
SCALARS(lib, DECLARE)

_Thread_local struct Large own_large = { 1, { 2, 3, 4, 5, 6, 7 }, 8.5, "own" };
static _Thread_local struct Large hidden_large; // .tbss
OUTSIDE struct Large other_large;
OUTSIDE struct Large lib_large;
_Thread_local long double own_f80 = 1.25L;
OUTSIDE long double other_f80;
_Thread_local __int128 own_i128 = 3; // its upper half is set below (#6011)
OUTSIDE __int128 other_i128;
_Thread_local _Atomic int own_atomic = 10;
OUTSIDE _Atomic long other_atomic;
_Thread_local int own_weak __attribute__((weak)) = 77;
extern _Thread_local int own_alias __attribute__((alias("own_weak")));
extern _Thread_local int own_later;

// wf_gates also leaves thread_local_run and most of the others to -O0's lowering, but not this one.
static int alias_get(void)
{
    return own_alias;
}

#ifdef FALLBACK
extern _Thread_local int other_block; // with WEAK, weak only by a declaration in a body below, which is read after this one
#else
OUTSIDE int other_block;
#endif
static int block_get(void)
{
    return other_block;
}

// One function for each access, so that each is selected by itself.
#define ACCESS(T, name, value)                                                                    \
    static T name##_get(void) { return name; }                                                    \
    static void name##_set(T v) { name = v; }                                                     \
    static void name##_step(T v) { name += v; }                                                   \
    static T name##_down(T v) { name -= v; return name; }                                         \
    static T name##_after(void) { return name++; }                                                \
    static int name##_less(T v) { return name < v; }                                              \
    static int name##_equal(T v) { return v == name ? 5 : 9; }                                    \
    static T name##_sum(T v) { return (T)(v * 3 + name); }                                        \
    static double name##_real(void) { return (double)name; }                                      \
    static long name##_wide(void) { return (long)name; }                                          \
    static int name##_branch(void) { if (name) { return 1; } return 2; }                          \
    static T* name##_at(void) { return &name; }                                                   \
    static void name##_all(Emit emit)                                                             \
    {                                                                                             \
        emit(#name, (long)name##_get());                                                          \
        name##_set((T)(name##_get() + 3));                                                        \
        name##_step((T)2);                                                                        \
        emit("stepped", (long)name##_down((T)1));                                                 \
        emit("after", (long)name##_after());                                                      \
        emit("less", name##_less((T)50) * 10 + name##_less((T)0));                                \
        emit("equal", name##_equal(name##_get()) * 10 + name##_equal((T)(name##_get() + 1)));      \
        emit("sum", (long)name##_sum((T)4));                                                      \
        emit("real", (long)(name##_real() / 4));                                                  \
        emit("wide", name##_wide());                                                              \
        emit("branch", name##_branch());                                                          \
        *name##_at() += (T)1;                                                                     \
        emit("at", (long)name + (name##_at() == &name));                                          \
    }
SCALARS(own, ACCESS)
SCALARS(hidden, ACCESS)
SCALARS(other, ACCESS)
SCALARS(lib, ACCESS)

#define BITS(name)                                                                  \
    static void name##_bits(unsigned v) { name &= v | 0xF0u; name |= v; name ^= 5u; } \
    static void name##_shift(void) { name <<= 1; name >>= 3; name *= 7; name /= 3; }
BITS(own_u32)
BITS(other_u32)
BITS(own_u64)
BITS(other_u64)

// Aggregates: members, elements, copies in both directions, arguments and results.
#define LARGE(name)                                                                              \
    static long name##_member(int i) { return name.b[i] + name.b[3] + name.c[i] + (long)(name.d * 2); } \
    static void name##_fill(int i, long v) { name.b[i] = (int)v; name.a += v; name.c[i & 3] = 'x'; name.d *= 1.5; } \
    static struct Large name##_copy(void) { struct Large l = name; l.a += 1; return l; }          \
    static void name##_assign(const struct Large* l) { name = *l; }                               \
    static long name##_unaligned(void) { return *(Unaligned*)(name.c + 1); }
LARGE(own_large)
LARGE(hidden_large)
LARGE(other_large)
LARGE(lib_large)

static long by_value(struct Large l, int k)
{
    return l.a * k + l.b[1] + l.c[0];
}

static void aggregates(Emit emit)
{
    emit("own_large", own_large_member(2) + own_large_unaligned());
    own_large_fill(1, 40);
    hidden_large_assign(&own_large);
    hidden_large_fill(2, 50);
    other_large_fill(4, 60);
    lib_large_fill(5, 70);
    struct Large l = other_large_copy();
    emit("other_large", other_large_member(4) + l.a + l.b[4] + other_large_unaligned());
    lib_large_assign(&l);
    emit("lib_large", lib_large_member(4) + lib_large_copy().a + lib_large_unaligned());
    emit("hidden_large", hidden_large_member(2) + hidden_large_copy().a + hidden_large_unaligned());
    emit("by_value", by_value(own_large, 3) + by_value(other_large, 5) + by_value(lib_large, 7));
}

static void wides(Emit emit)
{
    own_f80 = own_f80 * 3 + other_f80;
    other_f80 -= own_f80 / 2;
    own_i128 += (__int128)5 << 70;
    own_i128 = own_i128 * 5 + other_i128;
    other_i128 ^= own_i128 >> 3;
    emit("f80", (long)(own_f80 * 16) + (long)(other_f80 * 256));
    emit("i128", (long)(own_i128 >> 64));
    emit("i128", (long)own_i128);
    emit("i128", (long)(other_i128 >> 64));
    emit("i128", (long)other_i128);
    own_atomic += 5;
    other_atomic |= 0x100;
    const long before = __atomic_exchange_n(&other_i64, 9, __ATOMIC_SEQ_CST);
    emit("atomic", own_atomic++ * 1000 + other_atomic + __atomic_fetch_add(&own_i32, 4, __ATOMIC_RELAXED));
    emit("exchanged", before + other_i64);
}

// Every general register holds a value over the accesses to objects from outside, which need one more.
static long pressure(unsigned long a, unsigned long b, unsigned long c, unsigned long d, unsigned long e, unsigned long f)
{
    unsigned long g = a ^ b;
    unsigned long h = c ^ d;
    unsigned long i = e ^ f;
    unsigned long j = a + d;
    unsigned long k = b + e;
    unsigned long s = 0;
    for (int n = 0; n < 5; n += 1)
    {
        s += a * other_i32 + b * other_i16 + c * other_u8 + d * lib_u64 + e * n + f;
        other_i32 += (int)(s & 7);
        lib_u64 = s < b ? lib_u64 - 1 : s;
        other_u16 = (unsigned short)(s + g);
        s += (other_i8 < g) + (lib_u32 > (unsigned)h) + (long)other_f32 + (&other_i32 != &own_i32);
        lib_f64 += (double)(s & 15);
        g += h ^ s;
        h -= i;
        i ^= j + n;
        j += k;
        k -= g;
        a ^= s;
        b += a;
        c -= b;
        d ^= c;
        e += d;
        f -= e;
    }
    return (long)(s + a + b + c + d + e + f + g + h + i + j + k);
}

// The atomic operation takes its operands in the registers that they arrive in, r8 and r9. No other operation names those, and
// the access must not take one of them.
static __attribute__((noinline)) long beside_atomic(long a, long b, long c, long d, long* p, long v)
{
    other_i32 = (int)(a ^ b);
    lib_i32 = (int)(c - d);
    return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST);
}

// A comparison's flags stay in use past an address or an access.
static long flags(long x, long y, const int* p)
{
    const int* q = x < y ? &other_i32 : p;
    const int* r = x > y ? &own_i32 : p;
    long n = (x == y) + (q == &other_i32) * 2 + (r == &own_i32) * 4;
    n += x < y ? lib_i32 : other_i16;
    n += x > y ? own_i32 : hidden_i32;
    n += (own_f64 < other_f64) * 8 + (lib_f64 >= own_f64) * 16;
    return n + (y == x && other_i32 != own_i32 ? *q : 3);
}

// Pointers that meet over edges, some with moves of their own.
static long edges(int n)
{
    int* p = &own_i32;
    int* q = &other_i32;
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        int* const t = p;
        p = i % 3 == 0 ? &lib_i32 : q;
        q = i % 5 == 2 ? &hidden_i32 : t;
        s = s * 3 + (p == &lib_i32) + (q == &hidden_i32) * 2 + (p == &own_i32) * 4 + (q == &other_i32) * 8;
        *p += i;
    }
    return s + *p + *q;
}

// Outgoing arguments on the stack around loads that may need the stack, and addresses among register arguments.
static __attribute__((noinline)) long many(const int* a, long b, const void* c, long d, const int* e, long f, long g, long h, int i, long j)
{
    return *a + b * 2 + (c != 0) + d * 3 + *e * 4 + f * 5 + g * 6 + h * 7 + i * 8 + j * 9;
}

static long arguments(long x)
{
    return many(&other_i32, lib_i64, &own_large, own_i64, &hidden_i32, other_i16, lib_u8, other_i64 + x, own_i16, lib_i16) +
           many(&own_i32, 1, &lib_large, x, &lib_i32, 2, 3, own_u8, other_i8, x);
}

// The stack pointer moves while the function runs.
static long dynamic(int n)
{
    long s = 0;
    for (int i = 1; i < n; i += 1)
    {
#ifdef FALLBACK
        int v[12]; // -O0's lowering has no __builtin_alloca
#else
        int* const v = __builtin_alloca((unsigned long)i * 8);
#endif
        v[0] = other_i32;
        v[i] = lib_i32 + own_i32;
        other_i32 += v[i] & 3;
        lib_i32 -= v[0] & 3;
        s += v[0] * i + v[i];
    }
    return s;
}

static long variable(int n, ...)
{
    __builtin_va_list ap;
    long s = own_i64;
    __builtin_va_start(ap, n);
    while (n-- > 0)
    {
        other_i64 += __builtin_va_arg(ap, int);
        s += other_i64 + (long)(__builtin_va_arg(ap, double) * own_f64);
    }
    __builtin_va_end(ap);
    return s;
}

// A jump table and addresses of labels, whose places the accesses before them move.
#define CASE4(n)                          \
    case n: other_i32 += n; break;        \
    case n + 1: own_i32 -= n; break;      \
    case n + 2: s += lib_i32 + n; break;  \
    case n + 3: hidden_i32 ^= n; break;
#define CASE16(n) CASE4(n) CASE4(n + 4) CASE4(n + 8) CASE4(n + 12)
static long table(int n)
{
    long s = 0;
    for (int i = 0; i < n; i += 1)
    {
        switch (i)
        {
            CASE16(0)
            CASE16(16)
            CASE16(32)
            CASE16(48)
            default: s += own_i32; break;
        }
    }
    return s + other_i32 * 3 + hidden_i32;
}

static long labels(const unsigned char* ops)
{
    void* const way[4] = { &&add, &&take, &&keep, &&done };
    long s = 0;
    goto *way[*ops++];
add:
    other_i32 += 3;
    s += lib_i32;
    goto *way[*ops++];
take:
    own_i32 -= 2;
    s ^= other_i32;
    goto *way[*ops++];
keep:
    hidden_i32 = (int)s;
    goto *way[*ops++];
done:
    return s + own_i32 + hidden_i32;
}

// Static locals: in .tbss, in .tdata, with addresses, large, and of the same name in two functions.
static const int thirty_one = 31;

static int twice(int v)
{
    return v * 2;
}

static long locals(int k)
{
    static _Thread_local int calls;
    static _Thread_local int from = 100;
    static _Thread_local int (*fn)(int) = twice;
    static _Thread_local const char* text[3] = { "zero", "one" + 1 };
    static _Thread_local struct { const int* p; const char* s; long n; } rows[2] = { { &thirty_one, "row", 1 }, { .n = 2 } };
    static _Thread_local char big[3000];
    static int shared = 7;
    calls += 1;
    from -= k;
    big[calls * 100] = (char)from;
    text[2] = text[calls & 1];
    return calls * 1000 + from + fn(k) + text[2][1] + *rows[0].p + rows[0].s[1] + rows[1].n + big[calls * 100] * 2 + big[2999] + shared;
}

static long more_locals(void)
{
    static _Thread_local int calls = 50;
    static _Thread_local double real = 0.5;
    real *= 3;
    calls += 1;
    return calls + (long)(real * 8);
}

// Declared only here, and as an alias, a weak definition and one that comes after its uses.
static long declarations(int k)
{
    extern _Thread_local int block_only;
#ifdef FALLBACK
    OUTSIDE int other_block; // -O0's lowering takes a function with such an attribute
#endif
    other_block += k;
    block_only += k;
    own_alias += k;
    own_later -= k;
    return block_only + own_weak * 100 + own_later * 10000;
}

_Thread_local int own_later = 6;

void thread_local_run(Emit emit, int k)
{
#define RUN(T, name, value) name##_all(emit);
    SCALARS(own, RUN)
    SCALARS(hidden, RUN)
    SCALARS(other, RUN)
    SCALARS(lib, RUN)
    own_u32_bits(0x3C);
    other_u32_bits(0x3D);
    own_u64_bits(0x3E);
    other_u64_bits(0x3F);
    own_u32_shift();
    other_u32_shift();
    own_u64_shift();
    other_u64_shift();
    emit("bits", (long)own_u32 + (long)other_u32 * 3 + (long)own_u64 * 5 + (long)other_u64 * 7);
    aggregates(emit);
    wides(emit);
    emit("pressure", pressure(k, 2, 3, 4, 5, 6));
    long cell = 70;
    emit("beside_atomic", beside_atomic(k, 2, 3, 4, &cell, 5) + cell);
    emit("flags", flags(k, 4, &own_i32) * 3 + flags(4, k, &lib_i32) + flags(k, k, &hidden_i32));
    emit("edges", edges(20 + k));
    emit("arguments", arguments(k));
    emit("dynamic", dynamic(6));
    emit("variable", variable(3, 1, 1.5, k, 2.5, 3, -3.5));
    emit("table", table(70));
    emit("labels", labels((const unsigned char[]){ 0, 1, 2, 1, 0, 2, 3 }));
    emit("locals", locals(k));
    emit("locals", locals(k + 1) + more_locals() + more_locals());
    own_alias += 1;
    emit("declarations", declarations(k) + declarations(1) + alias_get() + block_get());
#define LAST(T, name, value) emit(#name, (long)name);
    SCALARS(own, LAST)
    SCALARS(hidden, LAST)
}
