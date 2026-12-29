// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// The first | converts the enum to unsigned int before any widening (#6506).
enum
{
    WO_NEG = -3
};
typedef struct
{
    unsigned tag;
    unsigned long long mask;
} WoFlags;

#define WO_ENTRY(x) { x, WO_NEG | 1u }
#define WO_GROUP WO_ENTRY(0), WO_ENTRY(1), WO_ENTRY(2), WO_ENTRY(3), WO_ENTRY(4), WO_ENTRY(5), WO_ENTRY(6), WO_ENTRY(7)
static const WoFlags wo_flags[] = {
    WO_GROUP, WO_GROUP, WO_ENTRY(8), { 9, WO_NEG | 1 }, { 10, WO_NEG | 1u | 0x1000000000ULL }
};

typedef struct
{
    unsigned long long mask : 33;
    unsigned tag : 7;
} WoBits;

#define WO_BITS(x) { 1u | WO_NEG, x }
#define WO_LINE { WO_BITS(0), WO_BITS(1) }
static const WoBits wo_lines[][2] = {
    WO_LINE, WO_LINE, WO_LINE, WO_LINE, WO_LINE, WO_LINE, WO_LINE, WO_LINE, WO_LINE, WO_LINE
};

typedef struct
{
    WoBits bits;
    unsigned end;
} WoNested;

#define WO_NESTED(x) { WO_BITS(x), 2 }
static const WoNested wo_nested[] = {
    WO_NESTED(0), WO_NESTED(1), WO_NESTED(2), WO_NESTED(3), WO_NESTED(4)
};

unsigned wo_errors(void)
{
    unsigned wrong = 0u;
    for (unsigned i = 0u; i < 17u; i += 1u)
    {
        wrong += wo_flags[i].mask != 0xfffffffdu;
    }
    wrong += wo_flags[17].mask != 0xfffffffffffffffdULL;
    wrong += wo_flags[18].mask != 0x10fffffffdULL;
    for (unsigned i = 0u; i < 10u; i += 1u)
    {
        wrong += wo_lines[i][0].mask != 0xfffffffdu;
        wrong += wo_lines[i][1].mask != 0xfffffffdu;
    }
    for (unsigned i = 0u; i < 5u; i += 1u)
    {
        wrong += wo_nested[i].bits.mask != 0xfffffffdu;
    }
    return wrong;
}
