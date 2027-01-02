// Minimal defined-C ABI regression test for unions containing an over-aligned >16-byte nested aggregate
// (#7234-#7237, #7240-#7241). Compiled twice with -DSIDE=a -DOTHER=b and -DSIDE=b -DOTHER=a so every
// case runs in both caller/callee directions across clang, gcc, buster-opt -O0 and buster-opt -O2.
//
// Every test explicitly initializes and reads only the active member (no raw union memcpy and no reads
// of padding bytes). Passing six GP arguments and a flanking double around each union forces trailing
// arguments onto the stack and occupies %xmm1 under psABI/Clang/GCC, preventing scratch-register luck.

#include <stdint.h>
#include <string.h>

#ifndef SIDE
#define SIDE a
#endif
#ifndef OTHER
#define OTHER b
#endif
#ifndef WIDE
#define WIDE 32
#endif

#define WF_CAT2(x, y) x##_##y
#define WF_CAT(x, y) WF_CAT2(x, y)
#define MINE(name) WF_CAT(name, SIDE)
#define THEIRS(name) WF_CAT(name, OTHER)

typedef signed char Char32 __attribute__((vector_size(32)));
typedef unsigned char UChar16 __attribute__((vector_size(16)));
typedef unsigned long ULong32 __attribute__((vector_size(32)));
typedef double Double32 __attribute__((vector_size(32)));
#if WIDE == 64
typedef signed char Char64 __attribute__((vector_size(64)));
#endif

// Group A (#7234-#7237): nested struct is 32 bytes > 16 with eightbytes [SSE, NO_CLASS, NO_CLASS, NO_CLASS] -> MEMORY.
typedef struct
{
    double m1;
} __attribute__((aligned(32))) OverAlignedDouble32;

typedef union
{
    OverAlignedDouble32 m3[1];
    Char32 m4;
} UnionA;

typedef union
{
    OverAlignedDouble32 m3;
    Char32 m4;
} UnionADirect;

// Group B (#7240-#7241): nested struct is 32 bytes > 16 with eightbytes [SSE, SSEUP, NO_CLASS, NO_CLASS] -> MEMORY.
typedef struct
{
    UChar16 m4;
} __attribute__((aligned(32))) OverAlignedVec16_32;

typedef union
{
    OverAlignedVec16_32 m6[1];
    ULong32 m7;
} UnionB;

typedef union
{
    OverAlignedVec16_32 m6;
    ULong32 m7;
} UnionBDirect;

typedef struct
{
    unsigned char m9;
    int : 19;
} TrailingBitfieldByte;

// Same-root-cause boundaries in wf_opt_wide_class_cold: over-aligned inner union, non-aligned >16B unnamed-bitfield struct,
// and a >16B padding-only struct with first_field == 0.
typedef union
{
    double m1;
} __attribute__((aligned(32))) OverAlignedInnerUnion32;

typedef union
{
    OverAlignedInnerUnion32 u[1];
    Char32 v;
} UnionInnerOverAligned;

typedef struct
{
    double m1;
    long : 64;
    long : 64;
} Bitfield24;

typedef union
{
    Bitfield24 s[1];
    Char32 v;
} UnionBitfield24;

typedef struct
{
    int : 1;
} __attribute__((aligned(32))) PadOnly32;

typedef union
{
    PadOnly32 s[1];
    Char32 v;
} UnionPadOnly32;

#if WIDE == 64
typedef struct
{
    Char32 v;
} __attribute__((aligned(64))) OverAlignedVec32_64;

typedef union
{
    OverAlignedVec32_64 m[1];
    Char64 v;
} UnionV4OverAligned;
#endif

// Positive controls where psABI, Clang, GCC and Buster all agree on register passing (ymm0 / zmm0).
typedef struct
{
    double m1;
} __attribute__((aligned(16))) Aligned16Double16;

typedef union
{
    Aligned16Double16 m3[1];
    Char32 m4;
} ControlAligned16Union;

typedef struct
{
    UChar16 m4;
} PlainVec16_16;

typedef union
{
    PlainVec16_16 m6[1];
    ULong32 m7;
} ControlPlainVec16Union;

typedef struct
{
    Char32 v;
} __attribute__((aligned(32))) FullVec32Aligned32;

typedef union
{
    FullVec32Aligned32 m[1];
    Char32 v;
} ControlFullVec32Union;

typedef struct
{
    double m1;
} PlainDouble8;

typedef union
{
    PlainDouble8 m __attribute__((aligned(32)));
    Char32 v;
} ControlFieldAligned32Union;

#if WIDE == 64
typedef struct
{
    Char32 v;
} PlainVec32_32;

typedef union
{
    PlainVec32_32 m[1];
    Char64 v;
} ControlV4PlainVec32Union;

typedef union
{
    Aligned16Double16 m[1];
    Char64 v;
} ControlV4Aligned16Union;
#endif

_Static_assert(sizeof(OverAlignedDouble32) == 32 && _Alignof(OverAlignedDouble32) == 32, "OverAlignedDouble32 layout");
_Static_assert(sizeof(UnionA) == 32 && _Alignof(UnionA) == 32, "UnionA layout");
_Static_assert(sizeof(OverAlignedVec16_32) == 32 && _Alignof(OverAlignedVec16_32) == 32, "OverAlignedVec16_32 layout");
_Static_assert(sizeof(UnionB) == 32 && _Alignof(UnionB) == 32, "UnionB layout");
_Static_assert(sizeof(TrailingBitfieldByte) == 4 && _Alignof(TrailingBitfieldByte) == 1, "TrailingBitfieldByte layout");
_Static_assert(sizeof(OverAlignedInnerUnion32) == 32 && _Alignof(OverAlignedInnerUnion32) == 32, "OverAlignedInnerUnion32 layout");
_Static_assert(sizeof(Bitfield24) == 24, "Bitfield24 layout");
_Static_assert(sizeof(PadOnly32) == 32 && _Alignof(PadOnly32) == 32, "PadOnly32 layout");
_Static_assert(sizeof(Aligned16Double16) == 16 && _Alignof(Aligned16Double16) == 16, "Aligned16Double16 layout");
_Static_assert(sizeof(PlainVec16_16) == 16, "PlainVec16_16 layout");
_Static_assert(sizeof(FullVec32Aligned32) == 32 && _Alignof(FullVec32Aligned32) == 32, "FullVec32Aligned32 layout");
_Static_assert(sizeof(PlainDouble8) == 8, "PlainDouble8 layout");
#if WIDE == 64
_Static_assert(sizeof(OverAlignedVec32_64) == 64 && _Alignof(OverAlignedVec32_64) == 64, "OverAlignedVec32_64 layout");
_Static_assert(sizeof(UnionV4OverAligned) == 64 && _Alignof(UnionV4OverAligned) == 64, "UnionV4OverAligned layout");
#endif

static Char32 make_char32(int base)
{
    Char32 v;
    for (int i = 0; i < 32; i += 1)
    {
        v[i] = (signed char)(base + i);
    }
    return v;
}

static int check_char32(Char32 v, int base)
{
    int ok = 1;
    for (int i = 0; i < 32; i += 1)
    {
        if (v[i] != (signed char)(base + i))
        {
            ok = 0;
        }
    }
    return ok;
}

static UChar16 make_uchar16(int base)
{
    UChar16 v;
    for (int i = 0; i < 16; i += 1)
    {
        v[i] = (unsigned char)(base + i);
    }
    return v;
}

static int check_uchar16(UChar16 v, int base)
{
    int ok = 1;
    for (int i = 0; i < 16; i += 1)
    {
        if (v[i] != (unsigned char)(base + i))
        {
            ok = 0;
        }
    }
    return ok;
}

static ULong32 make_ulong32(unsigned long base)
{
    ULong32 v;
    for (int i = 0; i < 4; i += 1)
    {
        v[i] = base + (unsigned long)i * 0x0101010101010101UL;
    }
    return v;
}

static int check_ulong32(ULong32 v, unsigned long base)
{
    int ok = 1;
    for (int i = 0; i < 4; i += 1)
    {
        if (v[i] != base + (unsigned long)i * 0x0101010101010101UL)
        {
            ok = 0;
        }
    }
    return ok;
}

static Double32 make_double32(double base)
{
    Double32 v = { base, base + 0.25, base + 0.5, base + 0.75 };
    return v;
}

static int check_double32(Double32 v, double base)
{
    return v[0] == base && v[1] == base + 0.25 && v[2] == base + 0.5 && v[3] == base + 0.75;
}

#if WIDE == 64
static Char64 make_char64(int base)
{
    Char64 v;
    for (int i = 0; i < 64; i += 1)
    {
        v[i] = (signed char)(base + i);
    }
    return v;
}

static int check_char64(Char64 v, int base)
{
    int ok = 1;
    for (int i = 0; i < 64; i += 1)
    {
        if (v[i] != (signed char)(base + i))
        {
            ok = 0;
        }
    }
    return ok;
}
#endif

static int check_gprs(long g1, long g2, long g3, long g4, long g5, long g6)
{
    return g1 == 11L && g2 == 22L && g3 == 33L && g4 == 44L && g5 == 55L && g6 == 66L;
}

// --- Defect cases: Group A (#7234-#7237) ---

int THEIRS(callee_a_m4_min)(UnionA a, double d0);
int MINE(callee_a_m4_min)(UnionA a, double d0)
{
    return check_char32(a.m4, 17) && d0 == 3.125;
}
int MINE(call_a_m4_min)(void)
{
    UnionA u = { .m4 = make_char32(17) };
    return THEIRS(callee_a_m4_min)(u, 3.125);
}

int THEIRS(callee_a_m4_sep)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionA a, double d1, long tail);
int MINE(callee_a_m4_sep)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionA a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 1.5 && check_char32(a.m4, 23) && d1 == 9.25 && tail == 0x7777L;
}
int MINE(call_a_m4_sep)(void)
{
    UnionA u = { .m4 = make_char32(23) };
    return THEIRS(callee_a_m4_sep)(11L, 22L, 33L, 44L, 55L, 66L, 1.5, u, 9.25, 0x7777L);
}

int THEIRS(callee_a_m3_active)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionA a, double d1, long tail);
int MINE(callee_a_m3_active)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionA a, double d1, long tail)
{
    // Read only the explicitly initialized active member a.m3[0].m1; bytes 8..31 are padding and never read.
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 2.5 && a.m3[0].m1 == 42.25 && d1 == 8.75 && tail == 0x7778L;
}
int MINE(call_a_m3_active)(void)
{
    UnionA u;
    memset(&u, 0xA5, sizeof(u));
    u.m3[0].m1 = 42.25;
    return THEIRS(callee_a_m3_active)(11L, 22L, 33L, 44L, 55L, 66L, 2.5, u, 8.75, 0x7778L);
}

int THEIRS(callee_a_dir_m4)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionADirect a, double d1, long tail);
int MINE(callee_a_dir_m4)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionADirect a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 3.5 && check_char32(a.m4, 31) && d1 == 7.25 && tail == 0x7779L;
}
int MINE(call_a_dir_m4)(void)
{
    UnionADirect u = { .m4 = make_char32(31) };
    return THEIRS(callee_a_dir_m4)(11L, 22L, 33L, 44L, 55L, 66L, 3.5, u, 7.25, 0x7779L);
}

UnionA THEIRS(callee_a_ret_m4)(long tag);
UnionA MINE(callee_a_ret_m4)(long tag)
{
    UnionA u = { .m4 = make_char32(tag == 0x12345678L ? 41 : 0) };
    return u;
}
int MINE(call_a_ret_m4)(void)
{
    UnionA u = THEIRS(callee_a_ret_m4)(0x12345678L);
    return check_char32(u.m4, 41);
}

// --- Defect cases: Group B (#7240-#7241) ---

int THEIRS(callee_b_m7_min)(UnionB a, double d0);
int MINE(callee_b_m7_min)(UnionB a, double d0)
{
    return check_ulong32(a.m7, 0x1280128112821283UL) && d0 == 4.125;
}
int MINE(call_b_m7_min)(void)
{
    UnionB u = { .m7 = make_ulong32(0x1280128112821283UL) };
    return THEIRS(callee_b_m7_min)(u, 4.125);
}

int THEIRS(callee_b_m7_ctx)(long g1, long g2, long g3, long g4, long g5, long g6, long g7, Double32 d0, UnionB a,
                            TrailingBitfieldByte s, double d1, long tail);
int MINE(callee_b_m7_ctx)(long g1, long g2, long g3, long g4, long g5, long g6, long g7, Double32 d0, UnionB a,
                          TrailingBitfieldByte s, double d1, long tail)
{
    // Read only s.m9; bytes 1..3 of TrailingBitfieldByte are unnamed bit-field/tail padding and never read.
    return check_gprs(g1, g2, g3, g4, g5, g6) && g7 == 77L && check_double32(d0, 4.0) &&
           check_ulong32(a.m7, 0x2280228122822283UL) && s.m9 == 0x93 && d1 == 6.5 && tail == 0x8881L;
}
int MINE(call_b_m7_ctx)(void)
{
    UnionB u = { .m7 = make_ulong32(0x2280228122822283UL) };
    TrailingBitfieldByte s;
    memset(&s, 0xA5, sizeof(s));
    s.m9 = 0x93;
    return THEIRS(callee_b_m7_ctx)(11L, 22L, 33L, 44L, 55L, 66L, 77L, make_double32(4.0), u, s, 6.5, 0x8881L);
}

int THEIRS(callee_b_m6_active)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionB a, double d1, long tail);
int MINE(callee_b_m6_active)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionB a, double d1, long tail)
{
    // Read only active a.m6[0].m4 (16 bytes); bytes 16..31 are padding and never read.
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 5.5 && check_uchar16(a.m6[0].m4, 0x40) && d1 == 11.25 && tail == 0x8882L;
}
int MINE(call_b_m6_active)(void)
{
    UnionB u;
    memset(&u, 0xA5, sizeof(u));
    u.m6[0].m4 = make_uchar16(0x40);
    return THEIRS(callee_b_m6_active)(11L, 22L, 33L, 44L, 55L, 66L, 5.5, u, 11.25, 0x8882L);
}

int THEIRS(callee_b_dir_m7)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionBDirect a, double d1, long tail);
int MINE(callee_b_dir_m7)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionBDirect a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 6.25 && check_ulong32(a.m7, 0x3380338133823383UL) && d1 == 12.5 && tail == 0x8883L;
}
int MINE(call_b_dir_m7)(void)
{
    UnionBDirect u = { .m7 = make_ulong32(0x3380338133823383UL) };
    return THEIRS(callee_b_dir_m7)(11L, 22L, 33L, 44L, 55L, 66L, 6.25, u, 12.5, 0x8883L);
}

UnionB THEIRS(callee_b_ret_m7)(long tag);
UnionB MINE(callee_b_ret_m7)(long tag)
{
    UnionB u = { .m7 = make_ulong32(tag == 0x23456789L ? 0x4480448144824483UL : 0UL) };
    return u;
}
int MINE(call_b_ret_m7)(void)
{
    UnionB u = THEIRS(callee_b_ret_m7)(0x23456789L);
    return check_ulong32(u.m7, 0x4480448144824483UL);
}

// --- Defect cases: same-root-cause boundaries in wf_opt_wide_class_cold ---

int THEIRS(callee_inner_u32_m4)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionInnerOverAligned a, double d1, long tail);
int MINE(callee_inner_u32_m4)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionInnerOverAligned a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 7.5 && check_char32(a.v, 53) && d1 == 13.25 && tail == 0x9991L;
}
int MINE(call_inner_u32_m4)(void)
{
    UnionInnerOverAligned u = { .v = make_char32(53) };
    return THEIRS(callee_inner_u32_m4)(11L, 22L, 33L, 44L, 55L, 66L, 7.5, u, 13.25, 0x9991L);
}

int THEIRS(callee_bf24_m4)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionBitfield24 a, double d1, long tail);
int MINE(callee_bf24_m4)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionBitfield24 a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 8.5 && check_char32(a.v, 61) && d1 == 14.25 && tail == 0x9992L;
}
int MINE(call_bf24_m4)(void)
{
    UnionBitfield24 u = { .v = make_char32(61) };
    return THEIRS(callee_bf24_m4)(11L, 22L, 33L, 44L, 55L, 66L, 8.5, u, 14.25, 0x9992L);
}

int THEIRS(callee_padonly32_m4)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionPadOnly32 a, double d1, long tail);
int MINE(callee_padonly32_m4)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionPadOnly32 a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 9.5 && check_char32(a.v, 67) && d1 == 15.25 && tail == 0x9993L;
}
int MINE(call_padonly32_m4)(void)
{
    UnionPadOnly32 u = { .v = make_char32(67) };
    return THEIRS(callee_padonly32_m4)(11L, 22L, 33L, 44L, 55L, 66L, 9.5, u, 15.25, 0x9993L);
}

#if WIDE == 64
int THEIRS(callee_v4_al64_v64)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionV4OverAligned a, double d1, long tail);
int MINE(callee_v4_al64_v64)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, UnionV4OverAligned a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 10.5 && check_char64(a.v, 11) && d1 == 16.25 && tail == 0x9994L;
}
int MINE(call_v4_al64_v64)(void)
{
    UnionV4OverAligned u = { .v = make_char64(11) };
    return THEIRS(callee_v4_al64_v64)(11L, 22L, 33L, 44L, 55L, 66L, 10.5, u, 16.25, 0x9994L);
}

UnionV4OverAligned THEIRS(callee_v4_al64_v64_ret)(long tag);
UnionV4OverAligned MINE(callee_v4_al64_v64_ret)(long tag)
{
    UnionV4OverAligned u = { .v = make_char64(tag == 0x3456789AL ? 19 : 0) };
    return u;
}
int MINE(call_v4_al64_v64_ret)(void)
{
    UnionV4OverAligned u = THEIRS(callee_v4_al64_v64_ret)(0x3456789AL);
    return check_char64(u.v, 19);
}
#endif

// --- Positive controls (must pass across every compiler pairing) ---

int THEIRS(callee_spill_a)(Double32 v0, Double32 v1, Double32 v2, Double32 v3, Double32 v4, Double32 v5, Double32 v6, Double32 v7,
                           UnionA a, long tail);
int MINE(callee_spill_a)(Double32 v0, Double32 v1, Double32 v2, Double32 v3, Double32 v4, Double32 v5, Double32 v6, Double32 v7,
                         UnionA a, long tail)
{
    return check_double32(v0, 1.0) && check_double32(v1, 2.0) && check_double32(v2, 3.0) && check_double32(v3, 4.0) &&
           check_double32(v4, 5.0) && check_double32(v5, 6.0) && check_double32(v6, 7.0) && check_double32(v7, 8.0) &&
           check_char32(a.m4, 71) && tail == 0x5551L;
}
int MINE(call_spill_a)(void)
{
    UnionA u = { .m4 = make_char32(71) };
    return THEIRS(callee_spill_a)(make_double32(1.0), make_double32(2.0), make_double32(3.0), make_double32(4.0), make_double32(5.0),
                                  make_double32(6.0), make_double32(7.0), make_double32(8.0), u, 0x5551L);
}

int THEIRS(callee_spill_b)(Double32 v0, Double32 v1, Double32 v2, Double32 v3, Double32 v4, Double32 v5, Double32 v6, Double32 v7,
                           UnionB a, long tail);
int MINE(callee_spill_b)(Double32 v0, Double32 v1, Double32 v2, Double32 v3, Double32 v4, Double32 v5, Double32 v6, Double32 v7,
                         UnionB a, long tail)
{
    return check_double32(v0, 11.0) && check_double32(v1, 12.0) && check_double32(v2, 13.0) && check_double32(v3, 14.0) &&
           check_double32(v4, 15.0) && check_double32(v5, 16.0) && check_double32(v6, 17.0) && check_double32(v7, 18.0) &&
           check_ulong32(a.m7, 0x5580558155825583UL) && tail == 0x5552L;
}
int MINE(call_spill_b)(void)
{
    UnionB u = { .m7 = make_ulong32(0x5580558155825583UL) };
    return THEIRS(callee_spill_b)(make_double32(11.0), make_double32(12.0), make_double32(13.0), make_double32(14.0), make_double32(15.0),
                                  make_double32(16.0), make_double32(17.0), make_double32(18.0), u, 0x5552L);
}

int THEIRS(callee_ctl_al16)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlAligned16Union a, double d1, long tail);
int MINE(callee_ctl_al16)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlAligned16Union a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 1.25 && check_char32(a.m4, 73) && d1 == 17.5 && tail == 0x5553L;
}
int MINE(call_ctl_al16)(void)
{
    ControlAligned16Union u = { .m4 = make_char32(73) };
    return THEIRS(callee_ctl_al16)(11L, 22L, 33L, 44L, 55L, 66L, 1.25, u, 17.5, 0x5553L);
}

int THEIRS(callee_ctl_plain_v16)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlPlainVec16Union a, double d1, long tail);
int MINE(callee_ctl_plain_v16)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlPlainVec16Union a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 2.25 && check_ulong32(a.m7, 0x6680668166826683UL) && d1 == 18.5 && tail == 0x5554L;
}
int MINE(call_ctl_plain_v16)(void)
{
    ControlPlainVec16Union u = { .m7 = make_ulong32(0x6680668166826683UL) };
    return THEIRS(callee_ctl_plain_v16)(11L, 22L, 33L, 44L, 55L, 66L, 2.25, u, 18.5, 0x5554L);
}

int THEIRS(callee_ctl_v32_al32)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlFullVec32Union a, double d1, long tail);
int MINE(callee_ctl_v32_al32)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlFullVec32Union a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 3.25 && check_char32(a.v, 79) && d1 == 19.5 && tail == 0x5555L;
}
int MINE(call_ctl_v32_al32)(void)
{
    ControlFullVec32Union u = { .v = make_char32(79) };
    return THEIRS(callee_ctl_v32_al32)(11L, 22L, 33L, 44L, 55L, 66L, 3.25, u, 19.5, 0x5555L);
}

int THEIRS(callee_ctl_fld_al32)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlFieldAligned32Union a, double d1, long tail);
int MINE(callee_ctl_fld_al32)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlFieldAligned32Union a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 4.25 && check_char32(a.v, 83) && d1 == 20.5 && tail == 0x5556L;
}
int MINE(call_ctl_fld_al32)(void)
{
    ControlFieldAligned32Union u = { .v = make_char32(83) };
    return THEIRS(callee_ctl_fld_al32)(11L, 22L, 33L, 44L, 55L, 66L, 4.25, u, 20.5, 0x5556L);
}

int THEIRS(callee_ctl_s11_pad)(long g1, long g2, long g3, long g4, long g5, long g6, Double32 d0, TrailingBitfieldByte s, long tail);
int MINE(callee_ctl_s11_pad)(long g1, long g2, long g3, long g4, long g5, long g6, Double32 d0, TrailingBitfieldByte s, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && check_double32(d0, 9.0) && s.m9 == 0x93 && tail == 0x5557L;
}
int MINE(call_ctl_s11_pad)(void)
{
    TrailingBitfieldByte s0;
    TrailingBitfieldByte s1;
    memset(&s0, 0xA5, sizeof(s0));
    s0.m9 = 0x93;
    memset(&s1, 0x5A, sizeof(s1));
    s1.m9 = 0x93;
    return THEIRS(callee_ctl_s11_pad)(11L, 22L, 33L, 44L, 55L, 66L, make_double32(9.0), s0, 0x5557L) &&
           THEIRS(callee_ctl_s11_pad)(11L, 22L, 33L, 44L, 55L, 66L, make_double32(9.0), s1, 0x5557L);
}

#if WIDE == 64
int THEIRS(callee_ctl_v4_v32_plain)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlV4PlainVec32Union a, double d1, long tail);
int MINE(callee_ctl_v4_v32_plain)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlV4PlainVec32Union a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 5.25 && check_char64(a.v, 29) && d1 == 21.5 && tail == 0x5558L;
}
int MINE(call_ctl_v4_v32_plain)(void)
{
    ControlV4PlainVec32Union u = { .v = make_char64(29) };
    return THEIRS(callee_ctl_v4_v32_plain)(11L, 22L, 33L, 44L, 55L, 66L, 5.25, u, 21.5, 0x5558L);
}

int THEIRS(callee_ctl_v4_d16)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlV4Aligned16Union a, double d1, long tail);
int MINE(callee_ctl_v4_d16)(long g1, long g2, long g3, long g4, long g5, long g6, double d0, ControlV4Aligned16Union a, double d1, long tail)
{
    return check_gprs(g1, g2, g3, g4, g5, g6) && d0 == 6.25 && check_char64(a.v, 37) && d1 == 22.5 && tail == 0x5559L;
}
int MINE(call_ctl_v4_d16)(void)
{
    ControlV4Aligned16Union u = { .v = make_char64(37) };
    return THEIRS(callee_ctl_v4_d16)(11L, 22L, 33L, 44L, 55L, 66L, 6.25, u, 22.5, 0x5559L);
}
#endif
