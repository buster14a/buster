// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Enumeration types and values (#5602): enumerators outside int keep their values and types, enumerations choose
// unsigned int, unsigned long, int or long like GCC/clang, and constants, casts, sizeof, function arguments, global
// initializers and switch cases all see the full type and value. enum_type_main.c prints every result; the values suite
// compares it with clang.

enum EtU
{
    ET_U0,
    ET_UBIG = 0x80000000,
};

enum EtL
{
    ET_LBIG = 0x100000000ll,
    ET_LNEXT,
};

enum EtN
{
    ET_NEG = -1,
    ET_NBIG = 0xffffffffu,
};

enum
{
    ET_ANON = 5000000000,
};

enum EtUL
{
    ET_ULBIG = 0xffffffffffffffffull,
};

enum EtP
{
    ET_P1 = 1,
    ET_P2 = 2,
};

enum EtQ
{
    ET_Q1 = 1,
    ET_Q2 = -1,
};

enum EtB
{
    ET_B1 = 0x7fffffff,
};

enum EtC
{
    ET_C0 = 0,
    ET_C1 = 0x80000000u,
};

enum EtD
{
    ET_D0 = 0,
    ET_D1 = 0x100000000,
};

enum EtE
{
    ET_E0 = -1,
    ET_E1 = 1,
};

enum EtF
{
    ET_F0 = -1,
    ET_F1 = 0x80000000,
};

enum EtG
{
    ET_G0 = -2147483649,
    ET_G1,
};

enum EtBits
{
    ET_BT0 = 0,
    ET_BT1 = 0x100000000,
    ET_BT2 = ET_BT1 + 5,
    ET_BT3,
};

enum EtSum
{
    ET_S1 = 0xffffffffu,
    ET_S2 = ET_S1 + 1,
};

// The last value of a group sets the next implicit value. An old spelling
// from another namespace can interrupt consecutive identifier numbers.
struct EtField
{
    int ET_DOT;
};

enum EtRun
{
    ET_BEGIN = -6, ET_I0, ET_I1, ET_I2, ET_I3, ET_I4, ET_I5, ET_I6, ET_I7, ET_I8,
    ET_R0 = 14, ET_R1 = 0, ET_R2 = 2147483647, ET_R3 = 3, ET_R4 = 8, ET_R5 = 5, ET_R6 = 1, ET_R7 = 2,
    ET_R8, ET_R9, ET_DOT, ET_AFTER __attribute__((unused)), ET_RESULT = ET_AFTER + ET_I0 + (ET_R2 - ET_R2),
};

enum EtHigh
{
    ET_TOP = 2147483639, ET_H0, ET_H1, ET_H2, ET_H3, ET_H4, ET_H5, ET_H6, ET_H7,
    ET_H8, ET_H9, ET_H10, ET_H11, ET_H12 = 0x80000000u, ET_H13 = 1ull << 52, ET_H14
};

// Parenthesized integer columns in both sums and scalar arrays (#6506).
// The second group can need a signed operand or the full width of long.
#define ET_TEST(x, n) ((((unsigned long)(x) >> (n)) & 3) != 0)
#define ET_EIGHT(x, n) (ET_TEST(ET_R2, 2)) + (ET_TEST(ET_I8, 1)) + (ET_TEST(ET_R6, 0)) + (ET_TEST(ET_R2, 7)) + \
                       (ET_TEST(ET_R1, 5)) + (ET_TEST(ET_R0, 3)) + (ET_TEST(x, n)) + (ET_TEST(ET_R4, 3))
#define ET_GROUP ET_EIGHT(ET_R2, 24) + ET_EIGHT(ET_R7, 1)
enum EtSeries
{
    ET_TOTAL = (ET_GROUP + ET_GROUP + (ET_TEST(ET_R2, 25))),
    ET_TAIL = (ET_GROUP + ET_EIGHT(ET_I0, 31)),
    ET_WIDER = (ET_GROUP + ET_EIGHT(ET_R2, 37)),
    ET_OTHER = (ET_GROUP + ET_EIGHT(ET_R3, 0) + 7),
    ET_NEXT,
};

#define ET_PAIR(x, y) (((x) << 6) | ((y) << 3) | ((x) ^ (y)))
#define ET_FOUR(x) ET_PAIR(1, 2), ET_PAIR(3, 8), ET_PAIR(4, x), ET_PAIR(9, 3)
#define ET_MANY ET_FOUR(2), ET_FOUR(9), ET_FOUR(1), ET_FOUR(3)
#define ET_PACK(x, d) ((((x) / d | (x) * 32) + 7) % 4096)
#define ET_RUN(d) ET_PACK(11, 4), ET_PACK(128, 4), ET_PACK(26, d), ET_PACK(70, 4)
#define ET_FIXED ET_RUN(4), ET_RUN(4), ET_RUN(4), ET_RUN(4)
static const unsigned short et_codes[] = { ET_FIXED, ET_RUN(4), ET_RUN(4), ET_RUN(4), ET_RUN(3), ET_RUN(4) };
static const unsigned char et_bytes[] = { ET_MANY, ET_MANY, ET_FOUR(1) };
static const unsigned short et_half[] = { ET_MANY, ET_MANY, [33] = 7 };
static const int et_words[] = { ET_MANY, ET_MANY, [3] = 89, [32] = 1, 2, 3 };
static const long et_longs[] = { ET_MANY, ET_MANY, ET_PAIR(17, 5), ET_PAIR(2, 12) };

typedef enum EtL EtLType;

const long long et_global_l = ET_LBIG;
const unsigned long long et_global_ul = ET_ULBIG;
const unsigned long long et_global_arr[] = { ET_UBIG, ET_LBIG, ET_ULBIG, ET_NEG, ET_P1, ET_ANON };
const int et_global_checks[] = { ET_UBIG > 0, ET_LBIG > 0, ET_NBIG > 0, ET_NEG < 0, ET_S2 == 0 };

static long long et_take_ll(long long v)
{
    return v;
}

static unsigned long long et_take_ull(unsigned long long v)
{
    return v;
}

static int et_switch_long(long long v)
{
    int result = 0;
    switch (v)
    {
    case ET_LBIG: result = 1; break;
    case ET_LNEXT: result = 2; break;
    case ET_NEG: result = 3; break;
    case ET_NBIG: result = 4; break;
    case 0x80000000: result = 5; break;
    default: break;
    }
    return result;
}

static int et_switch_uint(unsigned v)
{
    int result = 0;
    switch (v)
    {
    case ET_UBIG: result = 11; break;
    case 0x80000001u: result = 12; break;
    default: break;
    }
    return result;
}

static unsigned long long et_sum7(unsigned long long a, unsigned long long b, unsigned long long c,
                                  unsigned long long d, unsigned long long e, unsigned long long f,
                                  unsigned long long g)
{
    return a + b + c + d + e + f + g;
}

struct EtS
{
    int a;
    unsigned long long b;
};

long et_sizes(long* out)
{
    out[0] = (long)sizeof(enum EtU);
    out[1] = (long)sizeof(enum EtL);
    out[2] = (long)sizeof(enum EtN);
    out[3] = (long)sizeof(ET_ANON);
    out[4] = (long)sizeof(enum EtUL);
    out[5] = (long)sizeof(enum EtP);
    out[6] = (long)sizeof(enum EtQ);
    return 7;
}

long et_constant_sizes(long* out)
{
    out[0] = (long)sizeof(ET_U0);
    out[1] = (long)sizeof(ET_UBIG);
    out[2] = (long)sizeof(ET_LBIG);
    out[3] = (long)sizeof(ET_NEG);
    out[4] = (long)sizeof(ET_NBIG);
    out[5] = (long)sizeof(ET_ULBIG);
    out[6] = (long)sizeof(ET_P1);
    out[7] = (long)sizeof(ET_E0);
    return 8;
}

long et_signed_checks(long* out)
{
    out[0] = (enum EtP)-1 < 0;
    out[1] = (enum EtU)-1 < 0;
    out[2] = (enum EtL)-1 < 0;
    out[3] = (enum EtN)-1 < 0;
    out[4] = (enum EtE)-1 < 0;
    out[5] = (enum EtG)-1 < 0;
    out[6] = (enum EtUL)-1 < 0;
    return 7;
}

long et_values(long long* out)
{
    enum EtL el = ET_LBIG;
    enum EtN en = ET_NBIG;
    enum EtU eu = ET_UBIG;
    EtLType lt = ET_LNEXT;
    out[0] = (long long)ET_UBIG;
    out[1] = (long long)ET_LBIG;
    out[2] = (long long)ET_LNEXT;
    out[3] = (long long)ET_NBIG;
    out[4] = (long long)ET_ANON;
    out[5] = (long long)ET_BT2;
    out[6] = (long long)ET_BT3;
    out[7] = (long long)el;
    out[8] = (long long)en;
    out[9] = (long long)eu;
    out[10] = (long long)lt;
    out[11] = (long long)et_global_l;
    out[12] = (long long)et_global_arr[1];
    return 13;
}

long et_unsigned_values(unsigned long long* out)
{
    out[0] = (unsigned long long)ET_ULBIG;
    out[1] = et_global_ul;
    out[2] = et_global_arr[0];
    out[3] = et_global_arr[2];
    out[4] = et_global_arr[3];
    out[5] = et_take_ull(ET_UBIG);
    out[6] = et_take_ull(ET_ULBIG);
    out[7] = (unsigned long long)(ET_UBIG + 1u);
    out[8] = (unsigned long long)ET_ULBIG >> 63;
    out[9] = (unsigned long long)-ET_UBIG;
    out[10] = (unsigned long long)~ET_UBIG;
    out[11] = (unsigned long long)(ET_UBIG >> 1);
    out[12] = et_sum7(ET_UBIG, ET_UBIG, ET_UBIG, ET_UBIG, ET_UBIG, ET_UBIG, ET_UBIG);
    out[13] = et_global_arr[5];
    return 14;
}

long et_runtime_checks(long* out)
{
    unsigned long long a = ET_UBIG;
    unsigned long long b = -ET_LBIG;
    struct EtS s = { 3, ET_ULBIG };
    out[0] = ET_UBIG > 0;
    out[1] = ET_LBIG > 0;
    out[2] = ET_NBIG > 0;
    out[3] = ET_NEG < 0;
    out[4] = ET_UBIG == 0x80000000u;
    out[5] = ET_UBIG < 0;
    out[6] = et_switch_long(ET_LBIG);
    out[7] = et_switch_long(ET_LNEXT);
    out[8] = et_switch_long(ET_NEG);
    out[9] = et_switch_long(ET_NBIG);
    out[10] = et_switch_uint(ET_UBIG);
    out[11] = et_switch_uint(0x80000001u);
    out[12] = et_global_checks[0] + et_global_checks[1] * 2 + et_global_checks[2] * 4 +
              et_global_checks[3] * 8 + et_global_checks[4] * 16;
    out[13] = (long)(a >> 31);
    out[14] = (long)(b >> 32);
    out[15] = (long)s.a + (long)(s.b >> 63);
    out[16] = et_take_ll(ET_LBIG) == ET_LNEXT - 1;
    return 17;
}

long et_local_constants(long* out)
{
    enum
    {
        ET_LOCAL = 0x100000001ll,
        ET_LOCAL_NEXT,
    };
    {
        enum
        {
            ET_LOCAL = 7,
        };
        out[0] = (long)ET_LOCAL;
    }
    out[1] = (long)sizeof(ET_LOCAL);
    out[2] = (long)(ET_LOCAL == 0x100000001ll);
    out[3] = (long)(ET_LOCAL_NEXT == 0x100000002ll);
    out[4] = (long)sizeof(ET_LOCAL);
    return 5;
}

unsigned long long et_columns(void)
{
    unsigned long long h = ET_H14 + ET_H12 + ET_H11 + ET_H8 + ET_H7 + ET_H0;
    {
        enum
        {
            ET_I0 = 10, ET_I1, ET_I2, ET_I3, ET_I4, ET_I5, ET_I6, ET_I7, ET_I8,
        };
        h = h * 31 + ET_I0 + ET_I3 + ET_I8;
    }
    h = h * 31 + ET_I0 + ET_I5 + ET_I8 + ET_R8 + ET_R9 + ET_DOT + ET_RESULT;
    h = h * 31 + ((enum EtRun)-1 < 0) + 2 * sizeof(ET_R1) + 32 * sizeof(enum EtHigh);
    h = h * 31 + ET_TOTAL + ET_TAIL * 41 + ET_WIDER * 109 + ET_NEXT * 251;
    for (int i = 0; i < 34; i += 1)
    {
        h = h * 331 + et_bytes[i] + 5 * et_half[i] + 7 * et_words[i] + 19 * et_longs[i] + 97 * et_codes[i];
    }
    return h;
}
