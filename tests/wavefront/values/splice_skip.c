// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Splices in skipped groups (#5293, card #5327): a `#` is a directive only at the start of a logical line. A physical
// line that ends in a splice continues onto the next, so a `#endif`, `#else`, `#elif` or `#if` that starts the next
// physical line is part of the line before it, unless only whitespace and comments precede it there. Each sk_NN
// returns what its group leaves in r; splice_skip_main.c prints them. The values suite also compiles a CRLF copy and every
// tile target from 16 to 80. Joining splices inside tokens and directive names are splice_token's (#5326, #5312).

// The header's include guard only looks complete if its spliced `#if` and `#endif` lines count as directives; it
// isn't one, so the second include must reach the text after its `#endif`.
#define SPLICE_SKIP_SEEN 1
#include "splice_skip.h"
#include "splice_skip.h"
int sk_guard(void)
{
    return SPLICE_SKIP_SEEN;
}

// 01: `#define X 1 \` onto `#endif`
int sk_01(void)
{
    int r = 0;
#if 0
#define X 1 \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 02: `#define X 1 \` onto `#else`
int sk_02(void)
{
    int r = 0;
#if 0
#define X 1 \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 03: `#define X 1 \` onto `#elif 1`
int sk_03(void)
{
    int r = 0;
#if 0
#define X 1 \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 04: `#define X 1 \` onto `#  endif`
int sk_04(void)
{
    int r = 0;
#if 0
#define X 1 \
#  endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 05: `#define X 1 \` onto `  # else`
int sk_05(void)
{
    int r = 0;
#if 0
#define X 1 \
  # else
    r += 1;
#endif
    r += 2;
    return r;
}

// 06: `#define X 1 \` onto `#if 1`, then `#else`
int sk_06(void)
{
    int r = 0;
#if 0
#define X 1 \
#if 1
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 07: `#define X 1 \` onto `#ifdef X`, then `#elif 1`
int sk_07(void)
{
    int r = 0;
#if 0
#define X 1 \
#ifdef X
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 08: `#  define Y(a) a \` onto `#endif`
int sk_08(void)
{
    int r = 0;
#if 0
#  define Y(a) a \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 09: `#  define Y(a) a \` onto `#else`
int sk_09(void)
{
    int r = 0;
#if 0
#  define Y(a) a \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 10: `#  define Y(a) a \` onto `#elif 1`
int sk_10(void)
{
    int r = 0;
#if 0
#  define Y(a) a \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 11: `#  define Y(a) a \` onto `#  endif`
int sk_11(void)
{
    int r = 0;
#if 0
#  define Y(a) a \
#  endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 12: `#  define Y(a) a \` onto `  # else`
int sk_12(void)
{
    int r = 0;
#if 0
#  define Y(a) a \
  # else
    r += 1;
#endif
    r += 2;
    return r;
}

// 13: `#  define Y(a) a \` onto `#if 1`, then `#else`
int sk_13(void)
{
    int r = 0;
#if 0
#  define Y(a) a \
#if 1
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 14: `#  define Y(a) a \` onto `#ifdef X`, then `#elif 1`
int sk_14(void)
{
    int r = 0;
#if 0
#  define Y(a) a \
#ifdef X
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 15: `#pragma pack(1) \` onto `#endif`
int sk_15(void)
{
    int r = 0;
#if 0
#pragma pack(1) \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 16: `#pragma pack(1) \` onto `#else`
int sk_16(void)
{
    int r = 0;
#if 0
#pragma pack(1) \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 17: `#pragma pack(1) \` onto `#elif 1`
int sk_17(void)
{
    int r = 0;
#if 0
#pragma pack(1) \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 18: `#pragma pack(1) \` onto `#  endif`
int sk_18(void)
{
    int r = 0;
#if 0
#pragma pack(1) \
#  endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 19: `#pragma pack(1) \` onto `  # else`
int sk_19(void)
{
    int r = 0;
#if 0
#pragma pack(1) \
  # else
    r += 1;
#endif
    r += 2;
    return r;
}

// 20: `#pragma pack(1) \` onto `#if 1`, then `#else`
int sk_20(void)
{
    int r = 0;
#if 0
#pragma pack(1) \
#if 1
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 21: `#pragma pack(1) \` onto `#ifdef X`, then `#elif 1`
int sk_21(void)
{
    int r = 0;
#if 0
#pragma pack(1) \
#ifdef X
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 22: `#undef X \` onto `#endif`
int sk_22(void)
{
    int r = 0;
#if 0
#undef X \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 23: `#undef X \` onto `#else`
int sk_23(void)
{
    int r = 0;
#if 0
#undef X \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 24: `#undef X \` onto `#elif 1`
int sk_24(void)
{
    int r = 0;
#if 0
#undef X \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 25: `#undef X \` onto `#  endif`
int sk_25(void)
{
    int r = 0;
#if 0
#undef X \
#  endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 26: `#undef X \` onto `  # else`
int sk_26(void)
{
    int r = 0;
#if 0
#undef X \
  # else
    r += 1;
#endif
    r += 2;
    return r;
}

// 27: `#undef X \` onto `#if 1`, then `#else`
int sk_27(void)
{
    int r = 0;
#if 0
#undef X \
#if 1
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 28: `#undef X \` onto `#ifdef X`, then `#elif 1`
int sk_28(void)
{
    int r = 0;
#if 0
#undef X \
#ifdef X
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 29: `#line 10 \` onto `#endif`
int sk_29(void)
{
    int r = 0;
#if 0
#line 10 \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 30: `#line 10 \` onto `#else`
int sk_30(void)
{
    int r = 0;
#if 0
#line 10 \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 31: `#line 10 \` onto `#elif 1`
int sk_31(void)
{
    int r = 0;
#if 0
#line 10 \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 32: `#line 10 \` onto `#  endif`
int sk_32(void)
{
    int r = 0;
#if 0
#line 10 \
#  endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 33: `#line 10 \` onto `  # else`
int sk_33(void)
{
    int r = 0;
#if 0
#line 10 \
  # else
    r += 1;
#endif
    r += 2;
    return r;
}

// 34: `#line 10 \` onto `#if 1`, then `#else`
int sk_34(void)
{
    int r = 0;
#if 0
#line 10 \
#if 1
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 35: `#line 10 \` onto `#ifdef X`, then `#elif 1`
int sk_35(void)
{
    int r = 0;
#if 0
#line 10 \
#ifdef X
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 36: `#error x \` onto `#endif`
int sk_36(void)
{
    int r = 0;
#if 0
#error x \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 37: `#error x \` onto `#else`
int sk_37(void)
{
    int r = 0;
#if 0
#error x \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 38: `#error x \` onto `#elif 1`
int sk_38(void)
{
    int r = 0;
#if 0
#error x \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 39: `#error x \` onto `#  endif`
int sk_39(void)
{
    int r = 0;
#if 0
#error x \
#  endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 40: `#error x \` onto `  # else`
int sk_40(void)
{
    int r = 0;
#if 0
#error x \
  # else
    r += 1;
#endif
    r += 2;
    return r;
}

// 41: `#error x \` onto `#if 1`, then `#else`
int sk_41(void)
{
    int r = 0;
#if 0
#error x \
#if 1
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 42: `#error x \` onto `#ifdef X`, then `#elif 1`
int sk_42(void)
{
    int r = 0;
#if 0
#error x \
#ifdef X
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 43: `#warning w \` onto `#endif`
int sk_43(void)
{
    int r = 0;
#if 0
#warning w \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 44: `#warning w \` onto `#else`
int sk_44(void)
{
    int r = 0;
#if 0
#warning w \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 45: `#warning w \` onto `#elif 1`
int sk_45(void)
{
    int r = 0;
#if 0
#warning w \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 46: `#warning w \` onto `#  endif`
int sk_46(void)
{
    int r = 0;
#if 0
#warning w \
#  endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 47: `#warning w \` onto `  # else`
int sk_47(void)
{
    int r = 0;
#if 0
#warning w \
  # else
    r += 1;
#endif
    r += 2;
    return r;
}

// 48: `#warning w \` onto `#if 1`, then `#else`
int sk_48(void)
{
    int r = 0;
#if 0
#warning w \
#if 1
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 49: `#warning w \` onto `#ifdef X`, then `#elif 1`
int sk_49(void)
{
    int r = 0;
#if 0
#warning w \
#ifdef X
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 50: `# \` onto `#endif`
int sk_50(void)
{
    int r = 0;
#if 0
# \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 51: `# \` onto `#else`
int sk_51(void)
{
    int r = 0;
#if 0
# \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 52: `# \` onto `#elif 1`
int sk_52(void)
{
    int r = 0;
#if 0
# \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 53: `# \` onto `#  endif`
int sk_53(void)
{
    int r = 0;
#if 0
# \
#  endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 54: `# \` onto `  # else`
int sk_54(void)
{
    int r = 0;
#if 0
# \
  # else
    r += 1;
#endif
    r += 2;
    return r;
}

// 55: `# \` onto `#if 1`, then `#else`
int sk_55(void)
{
    int r = 0;
#if 0
# \
#if 1
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 56: `# \` onto `#ifdef X`, then `#elif 1`
int sk_56(void)
{
    int r = 0;
#if 0
# \
#ifdef X
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 57: `    int x; \` onto `#endif`
int sk_57(void)
{
    int r = 0;
#if 0
    int x; \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 58: `    int x; \` onto `#else`
int sk_58(void)
{
    int r = 0;
#if 0
    int x; \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 59: `    int x; \` onto `#elif 1`
int sk_59(void)
{
    int r = 0;
#if 0
    int x; \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 60: `    int x; \` onto `#  endif`
int sk_60(void)
{
    int r = 0;
#if 0
    int x; \
#  endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 61: `    int x; \` onto `  # else`
int sk_61(void)
{
    int r = 0;
#if 0
    int x; \
  # else
    r += 1;
#endif
    r += 2;
    return r;
}

// 62: `    int x; \` onto `#if 1`, then `#else`
int sk_62(void)
{
    int r = 0;
#if 0
    int x; \
#if 1
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 63: `    int x; \` onto `#ifdef X`, then `#elif 1`
int sk_63(void)
{
    int r = 0;
#if 0
    int x; \
#ifdef X
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 64: `    r += 100; \` onto `#endif`
int sk_64(void)
{
    int r = 0;
#if 0
    r += 100; \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 65: `    r += 100; \` onto `#else`
int sk_65(void)
{
    int r = 0;
#if 0
    r += 100; \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 66: `    r += 100; \` onto `#elif 1`
int sk_66(void)
{
    int r = 0;
#if 0
    r += 100; \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 67: `    r += 100; \` onto `#  endif`
int sk_67(void)
{
    int r = 0;
#if 0
    r += 100; \
#  endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 68: `    r += 100; \` onto `  # else`
int sk_68(void)
{
    int r = 0;
#if 0
    r += 100; \
  # else
    r += 1;
#endif
    r += 2;
    return r;
}

// 69: `    r += 100; \` onto `#if 1`, then `#else`
int sk_69(void)
{
    int r = 0;
#if 0
    r += 100; \
#if 1
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 70: `    r += 100; \` onto `#ifdef X`, then `#elif 1`
int sk_70(void)
{
    int r = 0;
#if 0
    r += 100; \
#ifdef X
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 71: `#define X 1 \`, two more spliced lines, then `#endif`
int sk_71(void)
{
    int r = 0;
#if 0
#define X 1 \
  + 2 \
  + 3 \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 72: `int y; \`, blank spliced lines, then `#else`
int sk_72(void)
{
    int r = 0;
#if 0
    int y; \
  \
\
   \
  #else
    r += 1;
#endif
    r += 2;
    return r;
}

// 73: `#ifdef A \` onto `#endif \` onto `#endif`
int sk_73(void)
{
    int r = 0;
#if 0
#ifdef A \
#endif \
#endif
    r += 1;
#endif
    r += 16;
#endif
    r += 2;
    return r;
}

// 74: `#if 1 \` onto `#else \` onto `#elif 1 \` onto `#endif` (one #if line)
int sk_74(void)
{
    int r = 0;
#if 0
#if 1 \
#else \
#elif 1 \
#endif
    r += 1;
#else
    r += 32;
#endif
    r += 64;
#endif
    r += 2;
    return r;
}

// 75: `int z; \` onto `#endif \` onto `#else`
int sk_75(void)
{
    int r = 0;
#if 0
    int z; \
#endif \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 76: `// c \` onto `#endif`
int sk_76(void)
{
    int r = 0;
#if 0
// c \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 77: `// c \` onto `#else`
int sk_77(void)
{
    int r = 0;
#if 0
// c \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 78: `/* c */ // d \` onto `#elif 1`
int sk_78(void)
{
    int r = 0;
#if 0
/* c */ // d \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 79: `  \` onto `// c \` onto `#endif`
int sk_79(void)
{
    int r = 0;
#if 0
  \
// c \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 80: `/* c */ int x; \` onto `#endif`
int sk_80(void)
{
    int r = 0;
#if 0
/* c */ int x; \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 81: `int x; /* c */ \` onto `#else`
int sk_81(void)
{
    int r = 0;
#if 0
    int x; /* c */ \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 82: `/* " */ x \` onto `#else`
int sk_82(void)
{
    int r = 0;
#if 0
/* " */ x \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 83: `s = "x"; \` onto `#endif`
int sk_83(void)
{
    int r = 0;
#if 0
    s = "x"; \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 84: `c = '"'; \` onto `#else`
int sk_84(void)
{
    int r = 0;
#if 0
    c = '"'; \
#else
    r += 1;
#endif
    r += 2;
    return r;
}

// 85: a string spliced onto `#endif b";`
int sk_85(void)
{
    int r = 0;
#if 0
    s = "a \
#endif b";
    r += 1;
#endif
    r += 2;
    return r;
}

// 86: an apostrophe (`don't \`) onto `#elif 1`
int sk_86(void)
{
    int r = 0;
#if 0
    don't \
#elif 1
    r += 1;
#endif
    r += 2;
    return r;
}

// 87: `   \` onto `  #endif` (a directive)
int sk_87(void)
{
    int r = 0;
#if 0
    r += 1;
   \
  #endif
    r += 4;
    r += 2;
    return r;
}

// 88: `   \` onto `#else` (a directive)
int sk_88(void)
{
    int r = 0;
#if 0
    r += 1;
   \
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 89: `   \` onto `#elif 1` (a directive)
int sk_89(void)
{
    int r = 0;
#if 0
    r += 1;
   \
#elif 1
    r += 4;
#endif
    r += 2;
    return r;
}

// 90: `   \` onto `#if 1`, a nested group (a directive)
int sk_90(void)
{
    int r = 0;
#if 0
   \
#if 1
#else
    r += 1;
#endif
    r += 8;
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 91: `\` onto `  #endif` (a directive)
int sk_91(void)
{
    int r = 0;
#if 0
    r += 1;
 \
  #endif
    r += 4;
    r += 2;
    return r;
}

// 92: `\` onto `#else` (a directive)
int sk_92(void)
{
    int r = 0;
#if 0
    r += 1;
 \
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 93: `\` onto `#elif 1` (a directive)
int sk_93(void)
{
    int r = 0;
#if 0
    r += 1;
 \
#elif 1
    r += 4;
#endif
    r += 2;
    return r;
}

// 94: `\` onto `#if 1`, a nested group (a directive)
int sk_94(void)
{
    int r = 0;
#if 0
 \
#if 1
#else
    r += 1;
#endif
    r += 8;
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 95: `	 \` onto `  #endif` (a directive)
int sk_95(void)
{
    int r = 0;
#if 0
    r += 1;
	 \
  #endif
    r += 4;
    r += 2;
    return r;
}

// 96: `	 \` onto `#else` (a directive)
int sk_96(void)
{
    int r = 0;
#if 0
    r += 1;
	 \
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 97: `	 \` onto `#elif 1` (a directive)
int sk_97(void)
{
    int r = 0;
#if 0
    r += 1;
	 \
#elif 1
    r += 4;
#endif
    r += 2;
    return r;
}

// 98: `	 \` onto `#if 1`, a nested group (a directive)
int sk_98(void)
{
    int r = 0;
#if 0
	 \
#if 1
#else
    r += 1;
#endif
    r += 8;
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 99: `/* c */ \` onto `  #endif` (a directive)
int sk_99(void)
{
    int r = 0;
#if 0
    r += 1;
/* c */ \
  #endif
    r += 4;
    r += 2;
    return r;
}

// 100: `/* c */ \` onto `#else` (a directive)
int sk_100(void)
{
    int r = 0;
#if 0
    r += 1;
/* c */ \
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 101: `/* c */ \` onto `#elif 1` (a directive)
int sk_101(void)
{
    int r = 0;
#if 0
    r += 1;
/* c */ \
#elif 1
    r += 4;
#endif
    r += 2;
    return r;
}

// 102: `/* c */ \` onto `#if 1`, a nested group (a directive)
int sk_102(void)
{
    int r = 0;
#if 0
/* c */ \
#if 1
#else
    r += 1;
#endif
    r += 8;
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 103: `/* " */ \` onto `  #endif` (a directive)
int sk_103(void)
{
    int r = 0;
#if 0
    r += 1;
/* " */ \
  #endif
    r += 4;
    r += 2;
    return r;
}

// 104: `/* " */ \` onto `#else` (a directive)
int sk_104(void)
{
    int r = 0;
#if 0
    r += 1;
/* " */ \
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 105: `/* " */ \` onto `#elif 1` (a directive)
int sk_105(void)
{
    int r = 0;
#if 0
    r += 1;
/* " */ \
#elif 1
    r += 4;
#endif
    r += 2;
    return r;
}

// 106: `/* " */ \` onto `#if 1`, a nested group (a directive)
int sk_106(void)
{
    int r = 0;
#if 0
/* " */ \
#if 1
#else
    r += 1;
#endif
    r += 8;
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 107: `/* ' */ \` onto `  #endif` (a directive)
int sk_107(void)
{
    int r = 0;
#if 0
    r += 1;
/* ' */ \
  #endif
    r += 4;
    r += 2;
    return r;
}

// 108: `/* ' */ \` onto `#else` (a directive)
int sk_108(void)
{
    int r = 0;
#if 0
    r += 1;
/* ' */ \
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 109: `/* ' */ \` onto `#elif 1` (a directive)
int sk_109(void)
{
    int r = 0;
#if 0
    r += 1;
/* ' */ \
#elif 1
    r += 4;
#endif
    r += 2;
    return r;
}

// 110: `/* ' */ \` onto `#if 1`, a nested group (a directive)
int sk_110(void)
{
    int r = 0;
#if 0
/* ' */ \
#if 1
#else
    r += 1;
#endif
    r += 8;
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 111: `/* a */ /* b */ \` onto `  #endif` (a directive)
int sk_111(void)
{
    int r = 0;
#if 0
    r += 1;
/* a */ /* b */ \
  #endif
    r += 4;
    r += 2;
    return r;
}

// 112: `/* a */ /* b */ \` onto `#else` (a directive)
int sk_112(void)
{
    int r = 0;
#if 0
    r += 1;
/* a */ /* b */ \
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 113: `/* a */ /* b */ \` onto `#elif 1` (a directive)
int sk_113(void)
{
    int r = 0;
#if 0
    r += 1;
/* a */ /* b */ \
#elif 1
    r += 4;
#endif
    r += 2;
    return r;
}

// 114: `/* a */ /* b */ \` onto `#if 1`, a nested group (a directive)
int sk_114(void)
{
    int r = 0;
#if 0
/* a */ /* b */ \
#if 1
#else
    r += 1;
#endif
    r += 8;
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 115: `/* // */ \` onto `  #endif` (a directive)
int sk_115(void)
{
    int r = 0;
#if 0
    r += 1;
/* // */ \
  #endif
    r += 4;
    r += 2;
    return r;
}

// 116: `/* // */ \` onto `#else` (a directive)
int sk_116(void)
{
    int r = 0;
#if 0
    r += 1;
/* // */ \
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 117: `/* // */ \` onto `#elif 1` (a directive)
int sk_117(void)
{
    int r = 0;
#if 0
    r += 1;
/* // */ \
#elif 1
    r += 4;
#endif
    r += 2;
    return r;
}

// 118: `/* // */ \` onto `#if 1`, a nested group (a directive)
int sk_118(void)
{
    int r = 0;
#if 0
/* // */ \
#if 1
#else
    r += 1;
#endif
    r += 8;
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 119: `  \`, `/* c */ \`, `\` onto `#else` (a directive)
int sk_119(void)
{
    int r = 0;
#if 0
    r += 1;
  \
/* c */ \
\
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 120: `/* a \` onto ` b */ \` onto `#else` (a directive)
int sk_120(void)
{
    int r = 0;
#if 0
    r += 1;
/* a \
 b */ \
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 121: `/* a` onto `b */ \` onto `#else` (the comment hides the newline, a directive)
int sk_121(void)
{
    int r = 0;
#if 0
    r += 1;
/* a
 * b */ \
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 122: `#define X 1 \` onto ` 2` onto `#else` (the second newline is not escaped)
int sk_122(void)
{
    int r = 0;
#if 0
#define X 1 \
 2
#else
    r += 4;
#endif
    r += 2;
    return r;
}

// 123: nested: an inactive `#if 0` group holding `int x; \` onto `#endif`
int sk_123(void)
{
    int r = 0;
#if 0
#if 0
    int x; \
#endif
    r += 1;
#endif
    r += 8;
#endif
    r += 2;
    return r;
}

// 124: active `#if 1` with an inactive `#else` holding `int x; \` onto `#endif`
int sk_124(void)
{
    int r = 0;
#if 1
    r += 4;
#else
    int x; \
#endif
    r += 1;
#endif
    r += 2;
    return r;
}

// 125: `#elif 0` group holding `int x; \` onto `#else`
int sk_125(void)
{
    int r = 0;
#if 0
#elif 0
    int x; \
#else
    r += 1;
#endif
    r += 2;
    return r;
}
