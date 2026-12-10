// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4641: native _Complex float, double, and long double operations, layout, and local ABI calls.

#define MK(t, re, im) ((union { _Complex t z; t xy[2]; }){ .xy = { (re), (im) } }.z)
#define RE(t, v) ((union { _Complex t z; t xy[2]; }){ .z = (v) }.xy[0])
#define IM(t, v) ((union { _Complex t z; t xy[2]; }){ .z = (v) }.xy[1])

struct ComplexLayout
{
    char before;
    _Complex float value;
    char after;
};

_Static_assert(sizeof(_Complex float) == 8 && _Alignof(_Complex float) == 4, "float _Complex layout");
_Static_assert(sizeof(_Complex double) == 16 && _Alignof(_Complex double) == 8, "double _Complex layout");
_Static_assert(sizeof(_Complex long double) == 32 && _Alignof(_Complex long double) == 16, "long double _Complex layout");
_Static_assert(sizeof(struct ComplexLayout) == 16 && _Alignof(struct ComplexLayout) == 4, "struct with _Complex float");

static _Complex double g_static_cd = 3.0;
static _Complex float g_static_cf = 2.0f;
static _Complex long double g_static_cld = 7.0L;

static _Complex float add_cf(_Complex float a, _Complex float b)
{
    return a + b;
}

static _Complex double add_cd_spill(
    double d0, double d1, double d2, double d3, double d4, double d5, double d6,
    _Complex double spilled)
{
    return MK(double, RE(double, spilled) + d0 + d1 + d2 + d3 + d4 + d5 + d6, IM(double, spilled) + 1.0);
}

static _Complex long double scale_cld(_Complex long double z, long double k)
{
    return z * k + MK(long double, 1.0L, -1.0L);
}

long run(long x)
{
    long acc = 0;

    // Static initializers & component reads
    acc += (long)RE(double, g_static_cd) * 10 + (long)IM(double, g_static_cd); // 30
    acc += (long)RE(float, g_static_cf) + (long)IM(float, g_static_cf); // +2 = 32
    acc += (long)RE(long double, g_static_cld) - (long)IM(long double, g_static_cld); // +7 = 39

    // Struct layout with _Complex float
    struct ComplexLayout box = { (char)x, MK(float, 1.5f, -2.5f), 2 };
    acc += (long)sizeof(struct ComplexLayout) + box.before + box.after; // +16+x+2 = 57+x
    acc += (long)(RE(float, box.value) * 2.0f) + (long)(IM(float, box.value) * -2.0f); // +3+5 = 65+x

    // Unary + / - / ~ / ! and _Complex float calls
    _Complex float cf = MK(float, 1.0f, 2.0f);
    _Complex float cf2 = MK(float, 3.0f, 4.0f);
    _Complex float cf_sum = add_cf(+cf, cf2);
    _Complex float cf_conj = ~cf_sum; // 4 - 6i
    _Complex float cf_neg = -cf_conj; // -4 + 6i
    acc += (long)RE(float, cf_neg) + (long)IM(float, cf_neg); // +2 = 67+x

    // Compound assignment & arithmetic
    _Complex double cd = MK(double, (double)x + 3.0, 7.0);
    cd += MK(double, 1.0, 2.0); // (x+4) + 9i
    cd -= MK(double, 0.0, 1.0); // (x+4) + 8i
    acc += (long)RE(double, cd) + (long)IM(double, cd); // +(x+12) = 79+2x

    // Scalar * complex, complex * scalar, complex / scalar
    _Complex double scaled = 2.0 * MK(double, 3.0, -5.0);
    scaled = scaled / 2.0; // 3 - 5i
    acc += (long)RE(double, scaled) - (long)IM(double, scaled); // +8 = 87+2x

    // XMM register-boundary spill (7 doubles in xmm0..xmm6, _Complex double spills to stack)
    _Complex double sp = add_cd_spill(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, MK(double, 10.0, 20.0));
    acc += (long)RE(double, sp) + (long)IM(double, sp); // 38 + 21 = +59 = 146+2x

    // long double _Complex arithmetic, x87 st(0)/st(1) return, and stack arguments
    _Complex long double cld = scale_cld(MK(long double, 2.0L, 3.0L), 4.0L); // 9 + 11i
    acc += (long)RE(long double, cld) + (long)IM(long double, cld); // +20 = 166+2x

    // Equality, inequality, truthiness, NaN, ternary ?:
    _Complex double zero_z = MK(double, 0.0, 0.0);
    _Complex double imag_only = MK(double, 0.0, 3.0);
    double nan_v = 0.0 / 0.0;
    _Complex double nan_z = MK(double, 1.0, nan_v);
    _Complex double nan_z2 = nan_z;
    int eq_ok = (cd == MK(double, (double)(x + 4), 8.0))
        && (cd != zero_z)
        && !(nan_z == nan_z2)
        && (nan_z != nan_z2)
        && !zero_z
        && (int)(_Bool)imag_only;
    _Complex double pick = eq_ok ? MK(double, 5.0, 6.0) : MK(double, 0.0, 0.0);
    acc += (long)RE(double, pick) + (long)IM(double, pick); // +11 = 177+2x

    // For x = 5: 177 + 10 = 187
    return acc;
}
