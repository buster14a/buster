// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Defines half_float_fn_type.c's functions, calls them through its own and prints what they get.
#include <stdio.h>

#define HFT_DEFINE(n)            \
    long hft_long_##n(long x)    \
    {                            \
        return x * 3;            \
    }                            \
    float hft_float_##n(float x) \
    {                            \
        return x * 0.5f;         \
    }                            \
    int hft_mixed_##n(const char* s, long x, float f) \
    {                            \
        return s[0] + (int)(x >> 3) + (int)(f * 8); \
    }

HFT_DEFINE(typeof)
HFT_DEFINE(address)
HFT_DEFINE(auto)
HFT_DEFINE(star)
HFT_DEFINE(choice)
HFT_DEFINE(comma)
HFT_DEFINE(generic)
HFT_DEFINE(object)
HFT_DEFINE(table)
HFT_DEFINE(group)

extern long hft_typeof(int i, float f, const char* s);
extern long hft_address(int i, float f, const char* s);
extern long hft_auto(int i, float f, const char* s);
extern long hft_star(int i, float f, const char* s);
extern long hft_choice(int i, float f, const char* s);
extern long hft_comma(int i, float f, const char* s);
extern long hft_group(int i, float f, const char* s);
extern int hft_generic(void);
extern long hft_objects(int i, float f);

int main(void)
{
    static const int integers[] = { -1, 5, -70000 };
    static const float floats[] = { 1.5f, -2.25f, 1000.0f };
    printf("%d\n", hft_generic());
    for (int k = 0; k < 3; k += 1)
    {
        const int i = integers[k];
        const float f = floats[k];
        printf("%ld %ld %ld %ld\n", hft_typeof(i, f, "a"), hft_address(i, f, "b"), hft_auto(i, f, "c"), hft_star(i, f, "d"));
        printf("%ld %ld %ld %ld\n", hft_choice(i, f, "e"), hft_comma(i, f, "f"), hft_group(i, f, "g"), hft_objects(i, f));
    }
    return 0;
}
