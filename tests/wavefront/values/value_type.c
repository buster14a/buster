// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A value has its operation's type and is already converted to it (#5853), whoever uses it. An assignment has the type and the value of its
// object (C17 6.5.16p3): where a `char` in memory was assigned last in a `return`, an argument, an initializer or a condition, the right operand
// was used as it was (#5741). Unary `+`, `-` and `~` promote their operand (6.5.3.3p2 to p4): those of a `_Bool` or of an atomic `char` or
// `short` kept the operand's type, and a wider use cut the result down to it (#5839). value_type_main.c prints what each function returns.

#include <stdarg.h>
#include "value_type.h"

static __attribute__((noinline)) int vt_int(int v) { return v; }
static __attribute__((noinline)) long vt_long(long v) { return v; }
static __attribute__((noinline)) long vt_short(short v) { return v; }
static __attribute__((noinline)) long vt_double(double v) { return (long)(v * 4); }
static __attribute__((noinline)) long vt_last(int a, int b, int c, int d, int e, int f, long g) { return a + b + c + d + e + f + g * 32; }
static __attribute__((noinline)) long vt_variadic(int count, ...)
{
    va_list list;
    va_start(list, count);
    const int v = va_arg(list, int);
    va_end(list);
    return v;
}

static char vt_span[1 << 18];
#define VT_MIDDLE (vt_span + (1 << 17)) // any value here is an index of vt_span from its middle, converted or not

// The contexts of a value V. SETUP comes first in each function, and X is the function's argument.
#define USES(ID, SETUP, V)                                                                                               \
    static long ID##_return(int x) { SETUP return V; }                                                                   \
    static int ID##_int(int x) { SETUP return (V); }                                                                     \
    static long ID##_return_int(int x) { return ID##_int(x); }                                                           \
    static long ID##_argument(int x) { SETUP return vt_int(V); }                                                         \
    static long ID##_argument_long(int x) { SETUP return vt_long((V)); }                                                 \
    static long ID##_argument_short(int x) { SETUP return vt_short(V); }                                                 \
    static long ID##_argument_double(int x) { SETUP return vt_double(V); }                                               \
    static long ID##_argument_last(int x) { SETUP return vt_last(1, 2, 3, 4, 5, 6, V); }                                 \
    static long ID##_argument_variadic(int x) { SETUP return vt_variadic(1, V); }                                        \
    static long ID##_argument_pointer(int x) { SETUP long (*volatile to)(long) = vt_long; return to(V); }                \
    static long ID##_initializer(int x) { SETUP int y = V; return y; }                                                   \
    static long ID##_initializer_long(int x) { SETUP long y = (V); return y; }                                           \
    static long ID##_initializer_array(int x) { SETUP long y[2] = { 1, V }; return y[0] + y[1] * 2; }                    \
    static long ID##_initializer_member(int x) { SETUP struct { int a; int b; } y = { .b = V }; return y.a + y.b; }      \
    static long ID##_if(int x) { SETUP if (V) { return 1; } return 2; }                                                  \
    static long ID##_while(int x) { SETUP int n = 0; while (V) { n += 1; if (n == 3) { break; } } return n; }            \
    static long ID##_do(int x) { SETUP int n = 0; do { n += 1; if (n == 3) { break; } } while (V); return n; }           \
    static long ID##_for(int x) { SETUP int n = 0; for (; V;) { n += 1; if (n == 3) { break; } } return n; }             \
    static long ID##_switch(int x) { SETUP switch (V) { case 0: return 1; case 1: return 2; case 129: return 3; case -127: return 4; default: return 5; } } \
    static long ID##_comma(int x) { SETUP return (x, V); }                                                               \
    static long ID##_statement(int x) { SETUP return ({ V; }); }                                                         \
    static long ID##_conditional(int x) { SETUP return x == 7 ? 6 : (V); }                                               \
    static long ID##_sum(int x) { SETUP return 1 + (V); }                                                                \
    static long ID##_minus(int x) { SETUP return -(V); }                                                                 \
    static long ID##_not(int x) { SETUP return !(V); }                                                                   \
    static long ID##_index(int x) { SETUP return &VT_MIDDLE[V] - VT_MIDDLE; }                                            \
    static long ID##_offset(int x) { SETUP const char* moved = VT_MIDDLE; moved += V; return moved - VT_MIDDLE; }        \
    static long ID##_target(int x) { SETUP static signed char narrow; return vt_int(narrow = V); }                       \
    static long ID##_target_long(int x) { SETUP static long wide; wide = V; return wide; }

// An expression statement and the first and the last expression of a `for`, which don't use the value: the object has it afterwards.
#define STATEMENTS(ID, SETUP, V, OBJECT)                                                                                 \
    static long ID##_alone(int x) { SETUP V; return OBJECT; }                                                            \
    static long ID##_for_first(int x) { SETUP int n = 0; for (V; n < 2; n += 1) { } return OBJECT; }                     \
    static long ID##_for_last(int x) { SETUP for (int n = 0; n < 2; n += 1, V) { } return OBJECT; }

#define USE_ROWS(ID)                                                                                                     \
    ROW(ID, return) ROW(ID, return_int) ROW(ID, argument) ROW(ID, argument_long) ROW(ID, argument_short) ROW(ID, argument_double) ROW(ID, argument_last) \
    ROW(ID, argument_variadic) ROW(ID, argument_pointer) ROW(ID, initializer) ROW(ID, initializer_long) ROW(ID, initializer_array) ROW(ID, initializer_member) \
    ROW(ID, if) ROW(ID, while) ROW(ID, do) ROW(ID, for) ROW(ID, switch) ROW(ID, comma) ROW(ID, statement) ROW(ID, conditional) ROW(ID, sum) ROW(ID, minus) \
    ROW(ID, not) ROW(ID, index) ROW(ID, offset) ROW(ID, target) ROW(ID, target_long)
#define STATEMENT_ROWS(ID) ROW(ID, alone) ROW(ID, for_first) ROW(ID, for_last)
#define ROW(ID, USE) { #ID " " #USE, ID##_##USE },

// Assignments to an object of type T: by name, through a pointer, as an element and a member, a local in memory and one in a register.
#define ASSIGN(ID, SETUP, OBJECT) USES(ID, SETUP, OBJECT = x) STATEMENTS(ID, SETUP, OBJECT = x, OBJECT)
#define PLACES(T, ID)                                                                                                    \
    static T ID##_object;                                                                                                \
    static T ID##_elements[3];                                                                                           \
    static struct { int before; T member; } ID##_struct;                                                                 \
    static volatile T ID##_volatile;                                                                                     \
    ASSIGN(ID##_name, , ID##_object)                                                                                     \
    ASSIGN(ID##_pointer, T* p = &ID##_object;, *p)                                                                       \
    ASSIGN(ID##_element, int i = 1; vt_keep(&i);, ID##_elements[i])                                                      \
    ASSIGN(ID##_member, , ID##_struct.member)                                                                            \
    ASSIGN(ID##_volatile, , ID##_volatile)                                                                               \
    ASSIGN(ID##_memory, T c; vt_keep(&c);, c)                                                                            \
    ASSIGN(ID##_register, T c;, c)
#define PLACE_ROWS(ID)                                                                                                   \
    ALL_ROWS(ID##_name) ALL_ROWS(ID##_pointer) ALL_ROWS(ID##_element) ALL_ROWS(ID##_member) ALL_ROWS(ID##_volatile) ALL_ROWS(ID##_memory) ALL_ROWS(ID##_register)
#define ALL_ROWS(ID) USE_ROWS(ID) STATEMENT_ROWS(ID)

PLACES(signed char, char)
PLACES(unsigned char, uchar)
PLACES(short, short)
PLACES(unsigned short, ushort)
PLACES(_Bool, bool)
PLACES(int, int)

// A constant is converted as well, and so are a value of a narrower type and a floating one.
static unsigned char vt_byte;
static short vt_half;
USES(constant, , vt_byte = 0x18281)
USES(narrower, short s = (short)x;, vt_byte = s)
USES(floating, , vt_half = (x & 0x3fff) * 0.5)

// The promoted result of a unary operator on an object of type T, and on a value.
#define UNARY(T, ID)                                                                                                     \
    static T ID##_operand;                                                                                               \
    USES(ID##_plus, ID##_operand = x;, +ID##_operand)                                                                    \
    USES(ID##_negated, ID##_operand = x;, -ID##_operand)                                                                 \
    USES(ID##_inverted, ID##_operand = x;, ~ID##_operand)                                                                \
    USES(ID##_local, T c = x;, -c)                                                                                       \
    USES(ID##_assigned, , -(ID##_operand = x))                                                                           \
    USES(ID##_updated, ID##_operand = x;, ~(ID##_operand += 1))
#define UNARY_ROWS(ID) USE_ROWS(ID##_plus) USE_ROWS(ID##_negated) USE_ROWS(ID##_inverted) USE_ROWS(ID##_local) USE_ROWS(ID##_assigned) USE_ROWS(ID##_updated)

UNARY(_Bool, ubool)
UNARY(_Atomic _Bool, atomic_bool)
UNARY(_Atomic signed char, atomic_char)
UNARY(_Atomic unsigned char, atomic_uchar)
UNARY(_Atomic short, atomic_short)
UNARY(_Atomic unsigned short, atomic_ushort)
UNARY(unsigned char, plain_uchar)
USES(cast_negated, , -(_Bool)x)

const VtCase vt_cases[] = {
    PLACE_ROWS(char) PLACE_ROWS(uchar) PLACE_ROWS(short) PLACE_ROWS(ushort) PLACE_ROWS(bool) PLACE_ROWS(int)
    USE_ROWS(constant) USE_ROWS(narrower) USE_ROWS(floating)
    UNARY_ROWS(ubool) UNARY_ROWS(atomic_bool) UNARY_ROWS(atomic_char) UNARY_ROWS(atomic_uchar) UNARY_ROWS(atomic_short) UNARY_ROWS(atomic_ushort) UNARY_ROWS(plain_uchar)
    USE_ROWS(cast_negated)
};
const int vt_case_count = sizeof(vt_cases) / sizeof(vt_cases[0]);
