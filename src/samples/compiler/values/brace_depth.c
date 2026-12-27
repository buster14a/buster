// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Compound statements nested 253 levels deep inside a function body (#5418): the tile stores each token's brace depth
// in a byte and the control stack keeps 255 for a brace-less body, so brace depth 254 (the body's `{` counts as 1) is
// the deepest the engine compiles; the values suite's refusal cases cover 254 nested statements and beyond. Every result must
// match clang's.
#define BL1(x) { int v = ++k; x r += v; }
#define BL2(x) BL1(BL1(x))
#define BL4(x) BL2(BL2(x))
#define BL8(x) BL4(BL4(x))
#define BL16(x) BL8(BL8(x))
#define BL32(x) BL16(BL16(x))
#define BL64(x) BL32(BL32(x))
#define BL128(x) BL64(BL64(x))
#define BL252(x) BL128(BL64(BL32(BL16(BL8(BL4(x))))))
#define BL253(x) BL252(BL1(x))
#define BP1(x) { x }
#define BP2(x) BP1(BP1(x))
#define BP4(x) BP2(BP2(x))
#define BP8(x) BP4(BP4(x))
#define BP16(x) BP8(BP8(x))
#define BP32(x) BP16(BP16(x))
#define BP64(x) BP32(BP32(x))
#define BP128(x) BP64(BP64(x))
#define BP252(x) BP128(BP64(BP32(BP16(BP8(BP4(x))))))
#define BP253(x) BP252(BP1(x))

int bd_253_locals(void)
{
    int r = 0;
    int k = 0;
    BL253()
    return r;
}

int bd_253_plain(int a)
{
    int r = 0;
    BP253(r = a;)
    return r;
}

int bd_252_unbraced(int a)
{
    int r = 0;
    int k = 0;
    BL252(if (a > 0) r += 5; else r += 7; while (a-- > 0) r += 2; for (int i = 0; i < 3; i++) if (i != 1) r += i;)
    return r + k;
}

int bd_253_twice(int a)
{
    int r = 0;
    BP253(r += a;)
    BP253(r += 2 * a;)
    return r;
}
