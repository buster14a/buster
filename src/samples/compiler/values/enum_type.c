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

// GNU C's `packed` enums have the smallest integer type that holds their constants (#6691).
enum EtP8 { ET_P0, ET_P255 = 255 } __attribute__((packed));
enum EtP16 { ET_P256 = 256, ET_P65535 = 65535 } __attribute__((packed));
enum EtP32 { ET_P65536 = 65536 } __attribute__((packed));
enum EtP64 { ET_PLONG = 0x100000000ll } __attribute__((packed));
enum EtN8 { ET_NM128 = -128, ET_N127 = 127 } __attribute__((__packed__));
enum EtN16 { ET_NM1 = -1, ET_N128 = 128 } __attribute__((unused, packed));
enum EtN32 { ET_NM2 = -2, ET_N32768 = 32768 } __attribute__((unused)) __attribute__((packed));
enum __attribute__((packed)) EtFront { ET_FRONT = 7 };
enum __attribute__((packed)) { ET_NO_TAG = 300 } et_no_tag = ET_NO_TAG;
enum EtUsual { ET_USUAL = 1 } __attribute__((unused));
typedef enum { ET_TYPEDEF = 200 } __attribute__((packed)) EtTypedef;

struct EtPacked
{
    char c;
    enum EtP8 a;
    enum EtP16 b;
    char d;
    enum { ET_IN = 1000 } __attribute__((packed)) in; // the enum's own attribute: this member stays aligned
    char e;
    enum EtN8 bits : 5;
    enum EtFront front;
    enum EtP32 wide;
};

// `aligned` is the enum's, too, larger or smaller than its integer type's, and so every later use has it.
enum EtWide { ET_WIDE } __attribute__((aligned(32))) et_wide_first;
enum __attribute__((packed, aligned(8))) EtBoth { ET_BOTH = -3 };
enum EtLess { ET_LESS = 70000 } __attribute__((aligned(2)));
enum EtWide et_wide_later;
struct EtAligned
{
    char a;
    enum EtWide b;
    char c;
    enum EtBoth d;
    char e;
    enum EtLess f;
};

// One that is used before its body, and packed by that.
enum EtLate;
enum EtLate* et_late_pointer;
extern enum EtLate et_late_object;
int et_late_size(void);
enum EtLate { ET_LATE = -1, ET_LATE_MOST = 100 } __attribute__((packed));
enum EtLate et_late_object = ET_LATE;

static enum EtN8 et_packed_table[5] = { ET_NM128, ET_N127, -1, 0, ET_N127 };
static struct EtPacked et_packed_object = { 1, ET_P255, ET_P65535, 2, ET_IN, 3, -7, ET_FRONT, ET_P65536 };

__attribute__((noinline)) enum EtP8 et_packed_return(int x)
{
    return (enum EtP8)x;
}

__attribute__((noinline)) long et_packed_take(enum EtN8 a, enum EtP8 b, enum EtN16 c, enum EtP16 d, enum EtP8* e)
{
    *e = b;
    return a + 1000l * b + 1000000l * c + 1000000000000l * d;
}

// The enum's type and the integer's are compatible, so this pointer may point to both.
__attribute__((noinline)) unsigned short et_packed_alias(enum EtP16* a, unsigned short* b)
{
    *a = ET_P256;
    *b = 5;
    return *a;
}

long et_packed(long* out)
{
    enum EtLocal { ET_LOCAL_A = 3 } __attribute__((packed));
    enum EtLocal local[3] = { ET_LOCAL_A, ET_LOCAL_A, ET_LOCAL_A };
    enum EtP8 taken = ET_P0;
    enum EtP16 alias = ET_P256;
    struct EtPacked o = et_packed_object;
    o.a -= 254;
    o.bits += 3;
    o.b += 2;
    out[0] = (long)(sizeof(enum EtP8) + 10 * sizeof(enum EtP16) + 100 * sizeof(enum EtP32) + 1000 * sizeof(enum EtP64));
    out[1] = (long)(sizeof(enum EtN8) + 10 * sizeof(enum EtN16) + 100 * sizeof(enum EtN32) + 1000 * sizeof(enum EtFront));
    out[2] = (long)(sizeof(et_no_tag) + 10 * sizeof(enum EtUsual) + 100 * sizeof(EtTypedef) + 1000 * sizeof(local));
    out[3] = (long)(sizeof(ET_P255) + 10 * sizeof(ET_PLONG) + 100 * _Alignof(enum EtP16) + 1000 * sizeof(+o.a));
    out[4] = (long)sizeof(struct EtPacked);
    out[5] = (long)(__builtin_offsetof(struct EtPacked, b) + 100 * __builtin_offsetof(struct EtPacked, in) + 10000 * __builtin_offsetof(struct EtPacked, wide));
    out[6] = o.c + 10l * o.a + 100l * o.b + 10000l * o.d + 100000l * o.in + 1000000000l * o.e;
    out[7] = o.bits + 100l * o.front + 10000l * o.wide;
    out[8] = et_packed_take(ET_NM128, et_packed_return(0x1fe), ET_NM1, ET_P65535, &taken);
    out[9] = taken;
    out[10] = et_packed_table[0] + 1000l * et_packed_table[1] + 1000000l * et_packed_table[2];
    out[11] = et_packed_alias(&alias, (unsigned short*)&alias);
    out[12] = (enum EtP8)-1 > 0;
    out[13] = (enum EtN8)200 < 0;
    out[14] = _Generic((enum EtP8)0, unsigned char: 1, default: 2) + 10 * _Generic((enum EtP16)0, unsigned short: 1, default: 2);
    out[15] = et_no_tag + 1000l * local[2];
    out[16] = _Generic((enum EtN8)0, char: 1, signed char: 2, default: 3) + 10 * _Generic((enum EtN16*)0, short*: 1, default: 2);
    out[17] = (long)(_Alignof(enum EtWide) + 100 * _Alignof(enum EtBoth) + 1000 * _Alignof(enum EtLess) + 10000 * sizeof(enum EtBoth));
    out[18] = (long)(sizeof(struct EtAligned) + 1000 * __builtin_offsetof(struct EtAligned, d) + 100000 * __builtin_offsetof(struct EtAligned, f));
    enum EtWide wide = ET_WIDE;
    enum EtWide* volatile places[3] = { &wide, &et_wide_first, &et_wide_later };
    out[19] = (long)(((unsigned long)places[0] | (unsigned long)places[1] | (unsigned long)places[2]) % 32);
    et_late_pointer = &et_late_object;
    out[20] = (long)(10 * sizeof(*et_late_pointer) + 100 * et_late_size()) + *et_late_pointer;
    {
        // Another enum of the same name in a block, and the outer one again behind it.
        enum EtP8 { ET_P0 = -5, ET_INNER = 40000 } __attribute__((packed));
        out[21] = (long)sizeof(enum EtP8) * 1000 + ET_P0;
    }
    out[21] += (long)sizeof(enum EtP8) * 100000 + ET_P0;
    return 22;
}

int et_late_size(void)
{
    return (int)sizeof(enum EtLate);
}
