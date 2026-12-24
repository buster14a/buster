// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary C integer promotion of unsigned bit-field values (#5582): widths 1, 3 and 31 promote to signed int,
// while width 32 remains unsigned int. The signed bit-field and ordinary unsigned object are controls.
// The last ten keep the promoted type where the value waits in the frame under pending operands, and where it is
// the value of an assignment to the field (#6287).
// The type of an assignment in an unevaluated operand stays the field's declared one.
// bp_types is the same rule in operands that are not evaluated (#6302, #6024): for a field of each width class, signed and
// unsigned, the type and size of each form in `_Generic`, `sizeof`, `__typeof__`, `__auto_type` and constant expressions.
// A field of more than 32 bits keeps its declared type, as in clang; gcc makes a type of its width.
// bitfield_promote_main.c prints every expression; the values suite compares them with clang.

struct BpFields
{
    unsigned int one : 1;
    unsigned int three : 3;
    unsigned int thirty_one : 31;
    unsigned int thirty_two : 32;
    int sfour : 4;
};

static struct BpFields bp = { 1u, 5u, 0x40000000u, 1u, -3 };
static unsigned int bp_unsigned = 5u;

void bp_values(long* longs, double* doubles)
{
    longs[0] = (long)(-bp.one);
    longs[1] = (long)(~bp.one);
    longs[2] = (long)(bp.one - 2);
    longs[3] = (bp.one - 2) < 0;
    longs[4] = bp.one > -1;
    longs[5] = bp.one < -1;
    longs[6] = (long)((bp.one - 2) / 2);
    doubles[0] = (double)(~bp.one);
    doubles[1] = (double)(bp.one - 2);

    longs[7] = (long)(-bp.three);
    longs[8] = (long)(~bp.three);
    longs[9] = (long)(bp.three - 6);
    longs[10] = (bp.three - 6) < 0;
    longs[11] = bp.three > -1;
    longs[12] = bp.three < -1;
    longs[13] = (long)((bp.three - 6) / 2);
    longs[14] = (long)(bp.three / -2);
    doubles[2] = (double)(-bp.three);
    doubles[3] = (double)(bp.three - 6);

    longs[15] = (long)(-bp.thirty_one);
    longs[16] = (long)(~bp.thirty_one);
    longs[17] = (long)(bp.thirty_one - 0x40000001);
    longs[18] = (bp.thirty_one - 0x40000001) < 0;
    longs[19] = bp.thirty_one > -1;
    longs[20] = bp.thirty_one < -1;
    longs[21] = (long)((bp.thirty_one - 0x40000001) / 2);
    longs[22] = (long)(bp.thirty_one / -2);
    doubles[4] = (double)(-bp.thirty_one);
    doubles[5] = (double)(~bp.thirty_one);

    longs[23] = (long)(-bp.thirty_two);
    longs[24] = (long)(~bp.thirty_two);
    longs[25] = (long)(bp.thirty_two - 2);
    longs[26] = (bp.thirty_two - 2) < 0;
    longs[27] = bp.thirty_two > -1;
    longs[28] = bp.thirty_two < -1;
    longs[29] = (long)((bp.thirty_two - 2) / 2);
    longs[30] = (long)((bp.thirty_two - 2) / -2);
    doubles[6] = (double)(-bp.thirty_two);
    doubles[7] = (double)(bp.thirty_two - 2);

    longs[31] = (long)(-bp.sfour);
    longs[32] = (long)(~bp.sfour);
    longs[33] = (long)(bp.sfour - 1);
    longs[34] = (bp.sfour - 1) < 0;
    longs[35] = bp.sfour > -1;
    longs[36] = bp.sfour < -1;
    longs[37] = (long)(bp.sfour / 2);
    longs[38] = (long)(bp.sfour / -2);
    doubles[8] = (double)bp.sfour;
    doubles[9] = (double)(bp.sfour - 1);

    longs[39] = (long)(-bp_unsigned);
    longs[40] = (long)(~bp_unsigned);
    longs[41] = (long)(bp_unsigned - 6);
    longs[42] = (bp_unsigned - 6) < 0;
    longs[43] = bp_unsigned > -1;
    longs[44] = bp_unsigned < -1;
    longs[45] = (long)((bp_unsigned - 6) / 2);
    longs[46] = (long)(bp_unsigned / -2);
    doubles[10] = (double)(-bp_unsigned);
    doubles[11] = (double)(bp_unsigned - 6);

    int a = 1;
    int b = 2;
    int c = 3;
    int d = 4;
    int e = 5;
    int m3 = -3;
    struct BpFields w = bp;
    longs[47] = e + (d + (c + (b + (a / (bp.three + (-6))))));
    longs[48] = e + (d + (c + (b + (m3 % (bp.one + 7)))));
    longs[49] = e + (d + (c + (b + ((bp.thirty_one - 0x40000001) / m3))));
    longs[50] = e + (d + (c + (b + ((bp.thirty_two - 2) / m3))));
    longs[51] = (w.three = 9) - 2;
    longs[52] = (w.three += 8) - 3;
    longs[53] = m3 / (w.thirty_one = 7);
    longs[54] = m3 / (w.thirty_one += a);
    longs[55] = m3 / (w.thirty_two = 7);
    longs[56] = e + (d + (c + (b + (m3 / (w.three -= b)))));

    longs[57] = _Generic((w.three = 1), int: 1, unsigned: 2, default: 3);
    longs[58] = _Generic((w.three += 1), int: 1, unsigned: 2, default: 3);
    longs[59] = _Generic((w.sfour = 1), int: 1, unsigned: 2, default: 3);
    longs[60] = _Generic((w.sfour -= 1), int: 1, unsigned: 2, default: 3);
    longs[61] = _Generic((w.thirty_two = 1), int: 1, unsigned: 2, default: 3);
    longs[62] = _Generic((w.thirty_two += 1), int: 1, unsigned: 2, default: 3);
    longs[63] = (long)(sizeof(w.three = 1) * 10 + sizeof(w.thirty_two += 1));
}

struct BpWidths
{
    unsigned int u5 : 5;
    int s5 : 5;
    unsigned int u31 : 31;
    int s31 : 31;
    unsigned int u32 : 32;
    int s32 : 32;
    unsigned long ul20 : 20;
    long sl20 : 20;
    unsigned long ul32 : 32;
    long sl32 : 32;
    unsigned long ul33 : 33;
    long sl33 : 33;
    unsigned long long ull63 : 63;
    long long sll63 : 63;
    unsigned long ul64 : 64;
    long sl64 : 64;
    unsigned char uc3 : 3;
    short ss9 : 9;
    _Bool b1 : 1;
    struct
    {
        unsigned int u7 : 7;
    } in[2];
};

#define BP_KIND(x)                                                                                                             \
    _Generic((x), _Bool: 1, signed char: 2, unsigned char: 3, short: 4, int: 5, unsigned: 6, long: 7, unsigned long: 8,        \
             long long: 9, unsigned long long: 10, default: 11)
#define BP_TYPE(x) (long)(BP_KIND(x) * 100 + sizeof(x))
#define BP_FIELD(m)                                                                                                            \
    do                                                                                                                         \
    {                                                                                                                          \
        out[n++] = BP_TYPE(+t.m);                                                                                              \
        out[n++] = BP_TYPE(-t.m);                                                                                              \
        out[n++] = BP_TYPE(~t.m);                                                                                              \
        out[n++] = BP_TYPE(t.m << 1);                                                                                          \
        out[n++] = BP_TYPE(t.m >> t.m);                                                                                        \
        out[n++] = BP_TYPE(t.m + 0);                                                                                           \
        out[n++] = BP_TYPE(t.m & t.m);                                                                                         \
        out[n++] = BP_TYPE(c ? t.m : t.m);                                                                                     \
        out[n++] = BP_TYPE(c ? 0 : t.m);                                                                                       \
        out[n++] = BP_TYPE(t.m ?: t.m);                                                                                        \
        out[n++] = BP_TYPE(+(0, t.m));                                                                                         \
        out[n++] = BP_TYPE(+(t.m = 1));                                                                                        \
        out[n++] = BP_TYPE(+(t.m += 1));                                                                                       \
        out[n++] = BP_TYPE(+(++t.m));                                                                                          \
        out[n++] = BP_TYPE((0, t.m));                                                                                          \
        out[n++] = BP_TYPE((t.m = 1));                                                                                         \
        out[n++] = BP_TYPE(({ t.m; }));                                                                                        \
        out[n++] = BP_TYPE(+({ t.m; }));                                                                                       \
        out[n++] = BP_TYPE(t.m++ + 0);                                                                                         \
        out[n++] = BP_TYPE(_Generic(0, default: t.m) + 0);                                                                     \
        __typeof__(-t.m) v = -1;                                                                                               \
        out[n++] = v < 0;                                                                                                      \
        out[n++] = (long)v;                                                                                                    \
    } while (0)

// buster-wf-opt doesn't lower `__auto_type`, so these are in a function of their own, which takes -O0's code.
#define BP_AUTO(m)                                                                                                             \
    do                                                                                                                         \
    {                                                                                                                          \
        __auto_type a = c ? t.m : t.m;                                                                                         \
        __auto_type b = +t.m;                                                                                                  \
        __auto_type d = (0, t.m);                                                                                              \
        a = -1;                                                                                                                \
        out[n++] = BP_TYPE(a);                                                                                                 \
        out[n++] = BP_TYPE(b);                                                                                                 \
        out[n++] = BP_TYPE(d);                                                                                                 \
        out[n++] = a < 0;                                                                                                      \
    } while (0)

#define BP_EVERY_FIELD(M)                                                                                                      \
    M(u5);                                                                                                                     \
    M(s5);                                                                                                                     \
    M(u31);                                                                                                                    \
    M(s31);                                                                                                                    \
    M(u32);                                                                                                                    \
    M(s32);                                                                                                                    \
    M(ul20);                                                                                                                   \
    M(sl20);                                                                                                                   \
    M(ul32);                                                                                                                   \
    M(sl32);                                                                                                                   \
    M(ul33);                                                                                                                   \
    M(sl33);                                                                                                                   \
    M(ull63);                                                                                                                  \
    M(sll63);                                                                                                                  \
    M(ul64);                                                                                                                   \
    M(sl64);                                                                                                                   \
    M(uc3);                                                                                                                    \
    M(ss9);                                                                                                                    \
    M(b1)

int bp_auto_types(long* out)
{
    struct BpWidths t = { 0 };
    int c = 1;
    int n = 0;
    BP_EVERY_FIELD(BP_AUTO);
    return n;
}

int bp_types(long* out)
{
    struct BpWidths t = { 0 };
    struct BpWidths* p = &t;
    int c = 1;
    int n = 0;
    BP_EVERY_FIELD(BP_FIELD);

    out[n++] = BP_TYPE(+p->ul20);
    out[n++] = BP_TYPE(p->in[1].u7 + 0);
    out[n++] = BP_TYPE(+1 [p->in].u7);
    out[n++] = BP_TYPE(-((struct BpWidths){ 0 }).u5);
    out[n++] = BP_TYPE(__extension__ +t.u5);

    static const int sized = sizeof(-t.ul20);
    enum
    {
        BP_PICKED = _Generic(+t.u5, int: 1, default: 2)
    };
    int picked[_Generic(t.u5 + 0, int: 3, default: 4)];
    out[n++] = sized;
    out[n++] = BP_PICKED;
    out[n++] = sizeof(picked);
    switch (c)
    {
        case _Generic(+t.u5, int: 1, default: 2):
            out[n++] = 1;
            break;
        default:
            out[n++] = 2;
            break;
    }
    return n;
}
