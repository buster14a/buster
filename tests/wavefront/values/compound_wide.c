// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `a op= b` with a right operand wider than the object (#6060). The operation has the operands' common type and its result
// is converted to the object's type (C17 6.5.16.2p3), so `/=` and `%=` by an __int128 take all of the divisor, and a
// _Bool object is 0 only when the whole result is. compound_wide_main.c prints the values.
typedef __int128 S;
typedef unsigned __int128 U;
typedef _Bool b1;
typedef signed char i8;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned u32;
typedef unsigned long u64;

struct Fields
{
    unsigned pad : 3;
    b1 flag : 1;
    int narrow : 7;
    unsigned mid : 13;
    long wide : 40;
    b1 whole;
};

// One operator on an object behind a pointer, a parameter, a local with its address taken, and an operand of a wider
// expression; each result holds the object and the value of the assignment.
#define ONE(NAME, T, R, OP) \
    u64 NAME##_pointer(T* p, R r) { u64 v = (u64)(*p OP r); return v * 1000003 + (u64)*p; } \
    u64 NAME##_parameter(T t, R r) { t OP r; return (u64)t; } \
    u64 NAME##_local(T t, const R* r) { T x[2] = { t, 1 }; u64 v = (u64)(x[0] OP *r); return v * 7 + (u64)x[0] + (u64)x[1] * 100; } \
    u64 NAME##_operand(T* p, R r, u64 a, u64 c) \
    { \
        return (a + 1) * ((c ^ 3) + ((a - c) * ((a | 5) + ((c & 9) - ((a ^ c) + ((u64)(*p OP r) + ((a & 3) - (p[1] OP r)))))))); \
    }

#define OPS(NAME, T, R) \
    ONE(NAME##_add, T, R, +=) ONE(NAME##_sub, T, R, -=) ONE(NAME##_mul, T, R, *=) ONE(NAME##_div, T, R, /=) \
    ONE(NAME##_mod, T, R, %=) ONE(NAME##_and, T, R, &=) ONE(NAME##_or, T, R, |=) ONE(NAME##_xor, T, R, ^=)

#define TARGETS(NAME, R) \
    OPS(NAME##_b1, b1, R) OPS(NAME##_i8, i8, R) OPS(NAME##_u8, u8, R) OPS(NAME##_i16, short, R) OPS(NAME##_u16, u16, R) \
    OPS(NAME##_i32, int, R) OPS(NAME##_u32, u32, R) OPS(NAME##_i64, long, R) OPS(NAME##_u64, u64, R)

TARGETS(s, S)
TARGETS(u, U)
OPS(l_b1, b1, long)
OPS(ul_b1, b1, u64)

// Bit-fields and members.
#define FIELD(NAME, OP, R) \
    void NAME(struct Fields* f, R r, long* out) \
    { \
        out[0] = f->flag OP r; \
        out[1] = f->narrow OP r; \
        out[2] = f->mid OP r; \
        out[3] = f->wide OP r; \
        out[4] = f->whole OP r; \
    }
FIELD(field_div, /=, S)
FIELD(field_mod, %=, U)
FIELD(field_add, +=, S)
FIELD(field_or, |=, long)
FIELD(field_xor, ^=, u64)

// Globals, constant operands, and a 64-bit bit-field operand.
b1 global_flag;
int global_int;
int constants(int i, long l)
{
    int sum = 0;
    global_flag = 0;
    global_flag |= 1L << 40;
    sum += global_flag;
    global_flag *= 1L << 33;
    sum += 2 * global_flag;
    global_flag -= (1L << 32) + 1;
    sum += 4 * global_flag;
    global_flag = 0;
    global_flag += -1L;
    sum += 8 * global_flag;
    global_flag += -1L;
    sum += 16 * global_flag;
    global_flag ^= 2L;
    sum += 32 * global_flag;
    global_int = i;
    global_int /= (S)1 << 64;
    sum += 64 * global_int;
    global_int = i;
    global_int %= (S)1 << 64;
    sum += 128 * global_int;
    l /= (U)3 << 64;
    return sum + (int)l;
}

int any_bit(const u64* v, int n, u64 mask)
{
    b1 any = 0;
    b1 same = 1;
    for (int i = 0; i < n; i += 1)
    {
        any |= v[i] & mask;
        same &= v[i] == v[0];
    }
    return any + 2 * same;
}
