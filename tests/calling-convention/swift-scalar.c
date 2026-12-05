// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SWIFT __attribute__((swiftcall, noinline))
#define INDIRECT_RESULT __attribute__((swift_indirect_result))

SWIFT signed char negate_byte(signed char value, unsigned char amount, _Bool add);
SWIFT double fold_scalars(long *out INDIRECT_RESULT, void *pointer,
                          long a, long b, long c, long d, long e, long f, long g,
                          double x, double y, double z, double u, double v, double w, double p, double q, float r);

#if __STDC_VERSION__ >= 202311L
SWIFT signed _BitInt(9) rotate_bits(signed _BitInt(9) value, unsigned _BitInt(13) amount);
#endif

#ifdef CALLER
int main(void)
{
    signed char (*volatile byte)(signed char, unsigned char, _Bool) __attribute__((swiftcall)) = negate_byte;
    __typeof__(fold_scalars) *volatile fold = fold_scalars;
    long out = 0;
    double value = fold_scalars(&out, &out, 1, 2, 3, 4, 5, 6, 7, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0f);
    if (out != 297 || value != 385.0 || negate_byte(17, 91, 1) != -73)
    {
        return 1;
    }

    long second = 0;
    value = fold(&second, &out, 2, 4, 6, 8, 10, 12, 14, 2.0, 4.0, 6.0, 8.0, 10.0, 12.0, 14.0, 16.0, 18.0f);
    if (second != 436 || value != 670.0 || byte(-35, 51, 0) != -86)
    {
        return 2;
    }

#if __STDC_VERSION__ >= 202311L
    if (rotate_bits(-251, 8190) != -253)
    {
        return 3;
    }
#endif
    return 0;
}
#else
SWIFT signed char negate_byte(signed char value, unsigned char amount, _Bool add)
{
    return (signed char)(value - amount + add);
}

SWIFT double fold_scalars(long *out INDIRECT_RESULT, void *pointer,
                          long a, long b, long c, long d, long e, long f, long g,
                          double x, double y, double z, double u, double v, double w, double p, double q, float r)
{
    *out = a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + (out == pointer) + 156;
    return x + 2 * y + 3 * z + 4 * u + 5 * v + 6 * w + 7 * p + 8 * q + 9 * r + 100.0;
}

#if __STDC_VERSION__ >= 202311L
SWIFT signed _BitInt(9) rotate_bits(signed _BitInt(9) value, unsigned _BitInt(13) amount)
{
    return (signed _BitInt(9))((int)value + (int)amount);
}
#endif
#endif
