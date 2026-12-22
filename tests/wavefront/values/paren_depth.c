// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Parentheses nested up to 255 levels deep (#5373): the tile stores each token's paren depth in a byte, so depth 255
// is the deepest the engine compiles; the values suite's refusal cases cover 256 and beyond. Every result must match clang's.
#define PD1(x) (x + 1)
#define PD2(x) PD1(PD1(x))
#define PD4(x) PD2(PD2(x))
#define PD8(x) PD4(PD4(x))
#define PD16(x) PD8(PD8(x))
#define PD32(x) PD16(PD16(x))
#define PD64(x) PD32(PD32(x))
#define PD128(x) PD64(PD64(x))
#define PD191(x) PD128(PD32(PD16(PD8(PD4(PD2(PD1(x)))))))
#define PD255(x) PD128(PD64(PD32(PD16(PD8(PD4(PD2(PD1(x))))))))
#define PAIRS8 (1) + (2) + (3) + (4) + (5) + (6) + (7) + (8)
#define PAIRS64 PAIRS8 + PAIRS8 + PAIRS8 + PAIRS8 + PAIRS8 + PAIRS8 + PAIRS8 + PAIRS8

int pd_global = PD255(0);

int pd_191(void)
{
    return PD191(0);
}

int pd_192(void)
{
    return PD191(PD1(0));
}

int pd_255(void)
{
    return PD255(0);
}

int pd_255_pairs(void)
{
    return PD128(PD64(PD32(PD16(PD8(PD4(PD2(PAIRS64 + 0)))))));
}

int pd_255_arg(int v)
{
    return PD255(v);
}
