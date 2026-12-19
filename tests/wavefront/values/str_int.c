// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `#` on a hex, octal or binary integer constant written in an argument keeps its spelling (C17 6.10.3.2, #5448), not
// its value: alone, inside a larger operand, as the second of two parameters and through one more macro level, in a
// global initializer, in a function and through an identity macro argument or a token paste. A decimal constant, 0
// itself and an incomplete `0x` or `0b` pp-number keep their spelling too.
#define STR(a) #a
#define XSTR(a) STR(a)
#define ID(a) a
#define STR2(a, b) #a "|" #b
#define RH 0x10
#define RO 07
#define RB 0b101
#define RZ 00
#define RUC 0XfF
#define RHX (0x20 + 1)
#define CAT(a, b) a##b

const char* si_strs[] = {
    STR(0x10),
    STR(07),
    STR(00),
    STR(0),
    STR(0b101),
    STR(0XfF),
    STR(0x7fffffff),
    STR(f(0x1, 010)),
    STR(1 + 0x2),
    STR(-0x8),
    STR([0x3]),
    STR2(0x1, 017),
    XSTR(0x20),
    STR(97),
    STR(0.5),
    XSTR(RH),
    XSTR(RO),
    XSTR(RB),
    XSTR(RZ),
    XSTR(RUC),
    XSTR(RHX),
    XSTR(ID(RH)),
    XSTR(ID(ID(RB))),
    XSTR(ID(0x10)),
    XSTR(ID(0XfF)),
    XSTR(ID(07)),
    XSTR(ID(0010)),
    XSTR(ID(0b101)),
    STR(0x),
    XSTR(ID(0x)),
    STR(0b),
    XSTR(CAT(0x, 10)),
    XSTR(CAT(07, 0)),
    XSTR(CAT(100000, 000000)),
    STR(CAT(0x, 10)),
};
unsigned long si_count = sizeof(si_strs) / sizeof(si_strs[0]);

const char* si_local(void)
{
    return STR((0x40 | 0100) & 0b1);
}
