// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The type of a function that has only a prototype, in a unit with a typedef of a half float, as each one with <emmintrin.h> has (#6028). Every function
// is named once, since the first name is where its stored prototype is read. Without the parameters' types an int goes to a long as it is, and a
// float as a double.
typedef __bf16 HftBrain;
typedef _Float16 HftHalf;

#define HFT_DECLARE(n)            \
    long hft_long_##n(long x);    \
    float hft_float_##n(float x); \
    int hft_mixed_##n(const char* s, long x, float f);

HFT_DECLARE(typeof)
HFT_DECLARE(address)
HFT_DECLARE(auto)
HFT_DECLARE(star)
HFT_DECLARE(choice)
HFT_DECLARE(comma)
HFT_DECLARE(generic)
HFT_DECLARE(object)
HFT_DECLARE(table)
HFT_DECLARE(group)

static long (*const hft_object)(long) = hft_long_object;
static float (*hft_table[2])(float) = { hft_float_object, hft_float_table };

long hft_typeof(int i, float f, const char* s)
{
    __typeof__(&hft_long_typeof) p = hft_long_typeof;
    __typeof__(hft_float_typeof)* q = hft_float_typeof;
    __typeof__(&hft_mixed_typeof) r = &hft_mixed_typeof;
    return p(i) + (long)(q(f) * 4) + r(s, i, f);
}

long hft_address(int i, float f, const char* s)
{
    return (&hft_long_address)(i) + (long)((&hft_float_address)(f) * 4) + (&hft_mixed_address)(s, i, f);
}

long hft_auto(int i, float f, const char* s)
{
    __auto_type p = hft_long_auto;
    __auto_type q = &hft_float_auto;
    __auto_type r = hft_mixed_auto;
    return p(i) + (long)(q(f) * 4) + r(s, i, f);
}

long hft_star(int i, float f, const char* s)
{
    return (*hft_long_star)(i) + (long)((**hft_float_star)(f) * 4) + (*&hft_mixed_star)(s, i, f);
}

long hft_choice(int i, float f, const char* s)
{
    return (i ? hft_long_choice : hft_long_table)(i) + (long)((i ? hft_float_choice : 0)(f) * 4) + (i ? hft_mixed_choice : hft_mixed_table)(s, i, f);
}

long hft_comma(int i, float f, const char* s)
{
    // Each call in a statement of its own, and what the designators change is no argument: C leaves open which of the two is evaluated first.
    int steps = 0;
    const long whole = (steps += 1, hft_long_comma)(i);
    const float real = (steps += 2, hft_float_comma)(f);
    const int mixed = ({ steps += 4; hft_mixed_comma; })(s, i, f);
    return whole + (long)(real * 4) + mixed + steps;
}

long hft_group(int i, float f, const char* s)
{
    return (hft_long_group)(i) + (long)(((hft_float_group))(f) * 4) + (hft_mixed_group)(s, i, f);
}

int hft_generic(void)
{
    return _Generic(hft_long_generic, long (*)(long): 1, long (*)(void): 2, default: 3) * 100 + _Generic(&hft_float_generic, float (*)(float): 1, default: 3) * 10 +
           _Generic(hft_mixed_generic, int (*)(const char*, long, float): 1, default: 3);
}

long hft_objects(int i, float f)
{
    return hft_object(i) + (long)(hft_table[0](f) * 4) + (long)(hft_table[1](f) * 4);
}
