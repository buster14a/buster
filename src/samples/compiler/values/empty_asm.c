// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `asm` statements with an empty template (#5856): every operand is evaluated once and an output tied to an input
// takes its value. EA_TIE and EA_KEEP are a matrix of constraint, type and storage class; the functions after them
// hold the forms with several operands. Every value goes through ea_log, which empty_asm_main.c prints, and the values suite
// compares them with clang's. gcc -O0 prints the same. Only values both compilers define are logged: the upper bits
// of a narrow value that is no object, and an output with no tied input, are not.
#include "empty_asm.h"

typedef struct EaPair EaPair;
struct EaPair
{
    int a;
    int b;
};

typedef struct EaBig EaBig;
struct EaBig
{
    long a;
    long b;
    long c;
};

typedef struct EaBits EaBits;
struct EaBits
{
    unsigned a : 3;
    int b : 5;
    unsigned long long c : 40;
    _Bool d : 1;
    signed char e : 4;
};

typedef enum EaEnum
{
    EA_SMALL = 1,
    EA_LARGE = 70000,
} EaEnum;

typedef union EaUnion
{
    long l;
    char c[8];
} EaUnion;

typedef float EaVec __attribute__((vector_size(16)));
typedef int (*EaFn)(int);

extern void ea_log(const char* name, const void* value, size_t size);

int ea_calls;
int ea_order;
int ea_ints[4];

// Counts an evaluation and returns the object, so that a form that drops or repeats an operand changes the count.
#define EA_PLACE(name, type)                      \
    static type* ea_place_##name(type* p)         \
    {                                             \
        ea_calls += 1;                            \
        return p;                                 \
    }

// An OUT_T output of constraint OUT_C tied to an IN_T input, for each kind of object the output and input can be.
#define EA_TIE(name, out_t, out_c, in_t, size, ...)                                     \
    static out_t ea_static_##name;                                                      \
    static _Thread_local out_t ea_tls_##name;                                           \
    static in_t ea_in_##name;                                                           \
    EA_PLACE(out_##name, out_t)                                                         \
    EA_PLACE(in_##name, in_t)                                                           \
    static void ea_tie_param_##name(in_t v)                                             \
    {                                                                                   \
        out_t plain;                                                                    \
        register out_t in_register;                                                     \
        __asm__("" : out_c(plain) : "0"(v));                                            \
        ea_log(#name " param", &plain, size);                                           \
        __asm__("" : out_c(in_register) : "0"(ea_in_##name));                           \
        plain = in_register;                                                            \
        ea_log(#name " register", &plain, size);                                        \
    }                                                                                   \
    static void ea_tie_##name(void)                                                     \
    {                                                                                   \
        in_t first = __VA_ARGS__;                                                       \
        struct                                                                          \
        {                                                                               \
            char before;                                                                \
            out_t value;                                                                \
            char after;                                                                 \
        } member = { 1, { 0 }, 2 };                                                     \
        static out_t row[4];                                                            \
        out_t* next = row;                                                              \
        volatile int index = 2;                                                         \
        ea_in_##name = first;                                                           \
        ea_tie_param_##name(first);                                                     \
        __asm__("" : out_c(ea_static_##name) : "0"(first));                             \
        ea_log(#name " static", &ea_static_##name, size);                               \
        __asm__("" : out_c(ea_tls_##name) : "0"(*ea_place_in_##name(&first)));          \
        ea_log(#name " tls", &ea_tls_##name, size);                                     \
        __asm__ volatile("" : out_c(member.value) : "0"(ea_in_##name) : "memory");      \
        ea_log(#name " member", &member.value, size);                                   \
        ea_log(#name " around", &member.after, 1u);                                     \
        __asm__("" : out_c((*ea_place_out_##name(&row[1]))) : "0"((ea_calls++, first))); \
        __asm__("" : [out] out_c(row[index]) : [in] "[out]"(first));                    \
        __asm__("" : out_c(*next++) : "0"(first));                                      \
        ea_log(#name " row 0", &row[0], size);                                          \
        ea_log(#name " row 1", &row[1], size);                                          \
        ea_log(#name " row 2", &row[2], size);                                          \
        ea_log(#name " row 3", &row[3], size);                                          \
        index = (int)(next - row);                                                      \
        ea_log(#name " next", (const void*)&index, sizeof(index));                      \
    }

// A type's in-out, memory and input operands of the constraints given leave its object as it was.
#define EA_KEEP(name, type, inout_c, in_c, size, ...)                                    \
    static type ea_kept_##name;                                                          \
    EA_PLACE(kept_##name, type)                                                          \
    static void ea_keep_##name(void)                                                     \
    {                                                                                    \
        type local = __VA_ARGS__;                                                        \
        type row[3] = { __VA_ARGS__, __VA_ARGS__, __VA_ARGS__ };                         \
        type* next = row;                                                                \
        ea_kept_##name = local;                                                          \
        __asm__("" : inout_c(local));                                                    \
        __asm__("" : inout_c(ea_kept_##name));                                           \
        __asm__("" : inout_c(*ea_place_kept_##name(&local)));                            \
        __asm__("" : "+m"(*ea_place_kept_##name(&ea_kept_##name)));                      \
        __asm__("" : "=m"(*ea_place_kept_##name(&row[0])));                              \
        __asm__("" : "=m"(local) : "0"(local));                                          \
        __asm__ volatile("" : : in_c(local) : "memory");                                 \
        __asm__ volatile("" : : in_c(*ea_place_kept_##name(&local)) : "memory");         \
        __asm__ volatile("" : : "m"(*ea_place_kept_##name(&local)) : "memory");          \
        __asm__("" : inout_c(*next++));                                                  \
        __asm__("" : : in_c(*next++));                                                   \
        ea_log(#name " local", &local, size);                                            \
        ea_log(#name " global", &ea_kept_##name, size);                                  \
        ea_log(#name " row 0", &row[0], size);                                           \
        ea_log(#name " row 1", &row[1], size);                                           \
        ea_log(#name " row 2", &row[2], size);                                           \
        const int moved = (int)(next - row);                                             \
        ea_log(#name " next", &moved, sizeof(moved));                                    \
    }

// The same width, narrower and wider: an integer or pointer is truncated or zero-extended, whatever its sign.
#define EA_INT_TIES(X)                                                       \
    X(int_int, int, "=r", int, 4u, -7)                                       \
    X(int_early, int, "=&r", int, 4u, 70000)                                 \
    X(int_long, int, "=r", long, 4u, -5L)                                    \
    X(int_llong_rm, int, "=rm", long long, 4u, 0x1234567890LL)               \
    X(int_schar, int, "=r", signed char, 4u, -5)                             \
    X(int_uchar_g, int, "=g", unsigned char, 4u, 250)                        \
    X(int_short, int, "=q", short, 4u, -300)                                 \
    X(int_bool, int, "=r", _Bool, 4u, 1)                                     \
    X(int_pointer, int, "=r", int*, 4u, (int*)0x123456789L)                  \
    X(int_sse, int, "=x", int, 4u, -9)                                       \
    X(int_a, int, "=a", int, 4u, -11)                                        \
    X(uint_long, unsigned, "=r", long, 4u, -1L)                              \
    X(long_int, long, "=r", int, 8u, -5)                                     \
    X(long_int_rm, long, "=rm", int, 8u, -6)                                 \
    X(long_uint, long, "=r", unsigned, 8u, 0xfffffff0u)                      \
    X(long_long, long, "=r", long, 8u, -0x123456789abLL)                     \
    X(long_short, long, "=g", short, 8u, -3)                                 \
    X(long_enum, long, "=r", EaEnum, 8u, EA_LARGE)                           \
    X(long_sse, long, "=x", int, 8u, 9)                                      \
    X(ullong_schar, unsigned long long, "=r", signed char, 8u, -1)           \
    X(schar_int, signed char, "=r", int, 1u, 0x1ff)                          \
    X(uchar_long, unsigned char, "=q", long, 1u, 0x1234567890L)              \
    X(short_int, short, "=r", int, 2u, 0x18001)                              \
    X(ushort_schar, unsigned short, "=r", signed char, 2u, -2)               \
    X(bool_int, _Bool, "=r", int, 1u, 1)                                     \
    X(bool_bool, _Bool, "=q", _Bool, 1u, 1)                                  \
    X(enum_int, EaEnum, "=r", int, 4u, 70000)                                \
    X(pointer_pointer, int*, "=r", int*, 8u, (int*)0x123456789abL)           \
    X(pointer_int, int*, "=r", int, 8u, 77)                                  \
    X(pointer_ulong, int*, "=rm", unsigned long, 8u, 0xfedcba9876543210uL)   \
    X(function_pointer, EaFn, "=r", EaFn, 8u, (EaFn)0x1234L)                 \
    X(long_int128, long, "=r", __int128, 8u, ((__int128)3 << 64) - 9)        \
    X(int128_int128, __int128, "=r", __int128, 16u, ((__int128)-3 << 64) + 9)

#define EA_OTHER_TIES(X)                                                      \
    X(float_x, float, "=x", float, 4u, 2.5f)                                  \
    X(float_r, float, "=r", float, 4u, -0.0f)                                 \
    X(double_x, double, "=x", double, 8u, -2.25)                              \
    X(double_r, double, "=&r", double, 8u, 1e300)                             \
    X(double_g, double, "=g", double, 8u, 0.1)                                \
    X(double_t, double, "=t", double, 8u, 3.5)                                \
    X(long_double_t, long double, "=t", long double, 10u, -1e4000L)           \
    X(struct_r, EaPair, "=r", EaPair, 8u, { 3, -4 })                          \
    X(struct_rm, EaPair, "=rm", EaPair, 8u, { 5, -6 })                        \
    X(union_r, EaUnion, "=r", EaUnion, 8u, { -77 })                           \
    X(vector_x, EaVec, "=x", EaVec, 16u, { 1.0f, -2.0f, 3.0f, 4.0f })

#define EA_KEPT(X)                                                                \
    X(kept_bool, _Bool, "+r", "r", 1u, 1)                                         \
    X(kept_char, char, "+q", "g", 1u, 'x')                                        \
    X(kept_short, short, "+rm", "rm", 2u, -300)                                   \
    X(kept_int, int, "+r", "g", 4u, -7)                                           \
    X(kept_int_a, int, "+a", "a", 4u, -8)                                         \
    X(kept_int_alternatives, int, "+r,m", "r,m", 4u, 12)                          \
    X(kept_int_x, int, "+x", "x", 4u, 13)                                         \
    X(kept_int_any, int, "+g", "X", 4u, 14)                                       \
    X(kept_int_early, int, "+&r", "ri", 4u, 15)                                   \
    X(kept_long, long, "+r", "irm", 8u, -9L)                                      \
    X(kept_pointer, int*, "+r", "r", 8u, (int*)0x123456789abL)                    \
    X(kept_volatile, volatile long, "+r", "r", 8u, 21)                            \
    X(kept_float, float, "+x", "x", 4u, 2.5f)                                     \
    X(kept_double, double, "+x", "rm", 8u, -2.25)                                 \
    X(kept_double_r, double, "+r", "g", 8u, 1e300)                                \
    X(kept_double_t, double, "+t", "t", 8u, 1.5)                                  \
    X(kept_long_double, long double, "+t", "m", 10u, 2.5L)                        \
    X(kept_int128, __int128, "+r", "r", 16u, ((__int128)5 << 70) + 3)             \
    X(kept_struct, EaPair, "+r", "g", 8u, { 3, -4 })                              \
    X(kept_big_struct, EaBig, "+m", "g", 24u, { 3, -4, 5 })                       \
    X(kept_vector, EaVec, "+x", "x", 16u, { 1.0f, 2.0f, 3.0f, 4.0f })

#define EA_CALL_TIE(name, out_t, out_c, in_t, size, ...) ea_tie_##name();
#define EA_CALL_KEEP(name, type, inout_c, in_c, size, ...) ea_keep_##name();

EA_INT_TIES(EA_TIE)
EA_OTHER_TIES(EA_TIE)
EA_KEPT(EA_KEEP)

void ea_matrix(void)
{
    EA_INT_TIES(EA_CALL_TIE)
    EA_OTHER_TIES(EA_CALL_TIE)
    EA_KEPT(EA_CALL_KEEP)
}

static int ea_count;
static int ea_dummy = 5;
static int* ea_bar(void)
{
    ++ea_count;
    return &ea_dummy;
}

// The program of #5856: `42 -5 1 1`.
void ea_issue(int* out)
{
    int l;
    int i;
    long long x = -5;
    int* p;
    __asm__("" : "=r"(l) : "0"(42));
    __asm__("" : "=r"(i) : "0"(x));
    __asm__ volatile("" : "=r"(p) : "0"(&ea_dummy) : "memory");
    __asm__("" : "+r"(*ea_bar()));
    out[0] = l;
    out[1] = i;
    out[2] = p == &ea_dummy;
    out[3] = ea_count;
}

// Every input is read before any output is stored.
void ea_crossed(int a, int b, double x, double y, int* out, double* fout)
{
    int c = 3;
    long d = 4;
    signed char e = 5;
    int* p = &a;
    int* q = &b;
    __asm__("" : "=r"(a), "=r"(b) : "0"(b), "1"(a));
    out[0] = a * 100 + b;
    __asm__("" : "=r"(a), "=r"(b) : "1"(a), "0"(b));
    out[1] = a * 100 + b;
    __asm__("" : [a] "=r"(a), [a_name_of_some_length] "=r"(b) : "[a_name_of_some_length]"(a), "[a]"(b));
    out[2] = a * 100 + b;
    __asm__("" : "=r"(*p), "=r"(*q) : "0"(*q), "1"(*p));
    out[3] = a * 100 + b;
    __asm__("" : "=r"(p), "=r"(q) : "0"(q), "1"(p));
    out[4] = *p * 100 + *q;
    __asm__("" : "=r"(a), "=r"(b), "=r"(c), "=r"(d), "=r"(e) : "0"(b), "1"(c), "2"(d), "3"((long)e), "4"(a));
    out[5] = a * 10000 + b * 1000 + c * 100 + (int)d * 10 + e;
    __asm__("" : "=a"(a), "=b"(b) : "b"(a), "a"(b));
    out[6] = a * 100 + b;
    __asm__("" : "=r"(a), "+r"(b), "=m"(c) : "0"(b), "m"(c), "i"(sizeof(int)));
    out[7] = a * 100 + b;
    __asm__("" : "=x"(x), "=x"(y) : "0"(y), "1"(x));
    fout[0] = x;
    fout[1] = y;
}

static int ea_next(int k)
{
    ea_order = ea_order * 10 + k;
    return k;
}

static int* ea_slot(int k)
{
    return &ea_ints[ea_next(k)];
}

// Outputs, then inputs, each once and in the order written.
void ea_evaluation(int* out)
{
    int a;
    int b;
    __asm__("" : "=r"(a), "=r"(b) : "0"(ea_next(1)), "1"(ea_next(2)), "r"(ea_next(3)));
    out[0] = a * 10 + b;
    out[1] = ea_order;
    ea_order = 0;
    __asm__("" : "=r"(*ea_slot(1)), "+r"(*ea_slot(2)), "=m"(*ea_slot(3)) : "0"(*ea_slot(0) + 7), "m"(*ea_slot(3)));
    out[2] = ea_ints[1] * 10 + ea_ints[2];
    out[3] = ea_order;
    a = 4;
    __asm__("" : : "r"(++a), "g"(a++), "rm"(a += 3));
    out[4] = a;
    __asm__("" : "=r"(b) : "0"(a++));
    out[5] = a * 100 + b;
    __asm__("" : "=r"(b) : "0"((a++, a * 2)));
    out[6] = b;
    __asm__("" : "=r"(*(b ? &a : &b)) : "0"(b > 1 ? 21 : ea_next(4)));
    out[7] = a;
    __asm__("" : "=r"(*ea_slot(1)));
    out[8] = ea_order;
}

void ea_bits(EaBits* s, long* out)
{
    const int five = 5;
    __asm__("" : "=r"(s->a), "=r"(s->b), "=r"(s->c), "=r"(s->d), "=r"(s->e)
            : "0"(0x1d), "1"(0x1d), "2"((long)five << 35), "3"(1), "4"(five));
    __asm__("" : "+r"(s->a), "+r"(s->b), "+r"(s->c));
    __asm__("" : : "r"(s->a), "r"(s->b), "r"(s->c));
    out[0] = s->a;
    out[1] = s->b;
    out[2] = (long)s->c;
    out[3] = s->d;
    out[4] = s->e;
    __asm__("" : "=r"(out[5]), "=r"(out[6]) : "0"(s->c), "1"(s->a));
}

// Linux's OPTIMIZER_HIDE_VAR and RELOC_HIDE, and the barriers of common benchmark harnesses.
#define EA_HIDE_VAR(var) __asm__("" : "=r"(var) : "0"(var))
#define EA_RELOC_HIDE(ptr, off)                         \
    ({                                                  \
        unsigned long ptr_value;                        \
        __asm__("" : "=r"(ptr_value) : "0"(ptr));       \
        (__typeof__(ptr))(ptr_value + (off));           \
    })
#define EA_DO_NOT_OPTIMIZE(value) __asm__ volatile("" : : "r,m"(value) : "memory")
#define EA_DO_NOT_OPTIMIZE_IN_OUT(value) __asm__ volatile("" : "+r,m"(value) : : "memory")

int ea_idioms(int n, char* text, int* out)
{
    int row[4] = { 1, 2, 3, 4 };
    int (*rows)[2] = (int (*)[2])row;
    long total = 0;
    double d = 1.5;
    EA_HIDE_VAR(n);
    out[0] = n;
    out[1] = *EA_RELOC_HIDE(&row[1], 4);
    for (int i = 0; i < n; i++)
        __asm__("" : "=r"(total) : "0"(total + i));
    if (total > 1000)
        __asm__("" : "=r"(n) : "0"(1));
    else
        __asm__("" : "=r"(n) : "0"(2));
    out[2] = (int)total;
    out[3] = n;
    EA_DO_NOT_OPTIMIZE(n);
    EA_DO_NOT_OPTIMIZE(d);
    EA_DO_NOT_OPTIMIZE_IN_OUT(n);
    EA_DO_NOT_OPTIMIZE_IN_OUT(d);
    __asm__ volatile("" : : : "memory", "cc", "rbx", "r12");
    __asm__("");
    __asm__ volatile("" ::);
    __asm__(" \n\t " : "=r"(out[4]) : "0"((int)d + n));
    __asm__("" : "+m"(row) : "r"(row), "g"(row));
    __asm__("" : "+m"(rows[1]), "=m"(*rows) : "m"(*rows), "m"(*(const char (*)[n])text));
    __asm__("" : "=m"(*(char (*)[n])text) : "m"(*(const EaPair*)text));
    __asm__("" : "=r"(text) : "0"("text"));
    out[5] = text[1];
    __asm__("" : : "i"(42), "n"(sizeof(row)), "i"(&ea_dummy), "i"(ea_bar), "r"(ea_bar), "m"((EaPair){ 1, 2 }), "ri"(n + 1));
    out[6] = row[0] + row[3];
    // One statement inside another's operands.
    __asm__("" : "=r"(row[({ int t; __asm__("" : "=r"(t) : "0"(1)); t; })])
            : "0"(({ int t; __asm__("" : "=r"(t) : "0"(n * 3)); t + 1; })));
    out[7] = row[1];
    return n;
}

int ea_register_variables(int v)
{
    register int in_rbx __asm__("ebx");
    register long in_r12 __asm__("r12") = v;
    __asm__("" : "=r"(in_rbx) : "0"(v + 1));
    __asm__("" : "+r"(in_r12));
    __asm__("" : : "r"(in_rbx), "r"(in_r12));
    return in_rbx * 100 + (int)in_r12;
}

// Its locals have the names of ea_register_variables' and none of their registers (#5903).
int ea_plain_after_register(int v)
{
    int in_rbx = v;
    long in_r12;
    __asm__("" : "=r"(in_r12) : "0"((long)in_rbx + 2));
    __asm__("" : "=r"(in_rbx) : "0"(in_rbx));
    {
        register int in_rbx __asm__("ebx") = v;
        in_r12 += in_rbx;
    }
    __asm__("" : "=r"(v) : "0"(in_rbx));
    return v * 100 + (int)in_r12;
}

int ea_atomic(int v)
{
    _Atomic int a = v;
    int b;
    __asm__("" : "+r"(a));
    __asm__("" : "=r"(b) : "0"(a));
    __asm__("" : "=r"(a) : "0"(b * 2));
    return a * 100 + b;
}

// The harness closes the pages to count touches. A register operand reads its volatile variable and a memory
// operand touches nothing. The padding keeps the linker's data out of the protected region.
EaPages ea_pages = { 31, 32, 33 };

void ea_volatile(int which)
{
    switch (which)
    {
        case 0:
            __asm__("" : : "r"(ea_pages.i));
            break;
        case 1:
            __asm__("" : "+r"(ea_pages.i));
            break;
        case 2:
            __asm__("" : : "r"(ea_pages.wide));
            break;
        case 3:
            __asm__("" : "+r"(ea_pages.wide));
            break;
        case 4:
            __asm__("" : : "x"(ea_pages.d));
            break;
        case 5:
            __asm__("" : "+m"(ea_pages.i), "=m"(ea_pages.wide) : "m"(ea_pages.d));
            break;
        case 6:
            __asm__("" : "=r"(ea_pages.i) : "0"(which));
            break;
    }
}
