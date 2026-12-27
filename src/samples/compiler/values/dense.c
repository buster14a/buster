// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Dense integer runs, short calls and comments across SIMD lanes.

// A slash at the end of one window, then a star in the next.
#if 0
int inactive;                                                  /*/ still a comment
#endif
*/
const char* text = "/*";
#if 1
/**/ /* #endif */
#endif
// #else
#elif 1
#define BASE 37
#else
#error wrong arm
#endif

/* A long block comment followed immediately by consecutive line comments.
   The continuation after the second line hides an apparent directive. */
// The next physical line also starts a comment, well past the end of this vector.
// continued \
#error spliced line
static const unsigned values[] = {
    0,1,2,3,4,5,6,7,8,9,10,11,100,999,1000,10000,
    0,1,2,3,4,5,6,7,8,9,10,11,100,999,1000,10000,
    0,1,2,3,4,5,6,7,8,9,10,11,100,999,1000,10000,
    1,99,777,8888,99999,0,0,10000, 0,00,0123,01234,0x13,1U,700000,65535,
    13,33,12,17,313,1432,954,0,7,0,3,0,15,0,8,0,
    13,33,12,17,313,1432,954,0,7,0,3,0,15,0,8,0,
    13,33,12,17,313,1432,954,0,7,0,3,0,15,0,8,0,
    13,33,12,17,313,1432,954,0,7,0,3,0,15,0,8,BASE
};

// Starting a new lexing slice here puts the hex list inside the lookahead.
#define BYTE_TAIL 0xffu
static const unsigned char bytes[] = {
    0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f,
    0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x1e,0x1f,
    0X20,0X21,0X22,0X23,0X24,0X25,0X26,0X27,0X28,0X29,0X2A,0X2B,0X2C,0X2D,0X2E,0X2F,
    0x30, 0x31,  0x32,0x33,0x34, 0x35,0x36,0x37,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f,
    0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x4b,0x4c,0x4d,0x4e,0x4f,
    0x50,0x51,0x52,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x5b,0x5c,0x5d,0x5e,0x5f,
    0x60 + 1, 010, BYTE_TAIL, /* resume */ 0xAA , BASE, 0xFF
};

struct Row
{
    unsigned a : 10;
    unsigned b : 6;
    unsigned c : 5;
    unsigned d : 5;
    unsigned e : 6;
    unsigned short f;
    unsigned char g;
    unsigned char h;
};

static const struct Row rows[] = {
    { 0, 0, 0, 0, 0, 0, 0, 0 },
    { 1023, 63, 31, 31, 63, 65535, 255, 255 },
    { 211, 7, 0, 2, 33, 43210, 70, 199 },
    { 1, 2, 3, 4, 5, 6, 7, 8 },
    { 99, 32, 16, 23, 45, 995, 65, 16 },
    { 777, 45, 0, 10, 33, 55432, 70, 199 },
    { 10, 12, 14, 16, 18, 12345, 22, 24 },
    { 301, 7, 3, 12, 0, 101, 57, 199 }
};

// Multi-line #define with \\\n splices, bare division, escaped string, and 8 params (16-wide param match).
#define DENSE_SPLICE_CALC(p0, p1, p2, p3, p4, p5, p6, p7) \
    (((p0) + (p1) + (p2) + (p3)) / 1 + \
     ((p4) + (p5) + (p6) + (p7)) + (int)(sizeof("a\\\"b\\\\c\\\\\\\"d") - 1))
#define DENSE_TEMP_FLAG 1
#ifdef DENSE_TEMP_FLAG
#undef DENSE_TEMP_FLAG
#endif
#if defined(DENSE_TEMP_FLAG) && (10 / 2 == 5) // trailing // inside short-circuited &&
#error undef failed
#endif
#if 0
/* Multi-line comment inside inactive #if containing apostrophes (don't, it's),
   quotes ("#endif"), line comments (// #endif), and fake directives (#endif)
   spanning well past a 64-byte AVX-512 window boundary to test active_mask.
   Padding line: 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
*/
#endif

// Long string literals with odd/even backslash runs crossing 64-byte SIMD boundaries.
static const char dense_esc_str[] =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcd\\\"still_in_str"
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abc\\\\"
    "after_even_bs_0123456789abcdef0123456789abcdef0123456789abcdef\\\\\\\"still_in";

// 64-entry (320-byte) packed 0xHH, lines to exercise the 160B fast path plus partial tail.
static const unsigned char dense_packed320[] = {
0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f,0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x1e,0x1f,0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x28,0x29,0x2a,0x2b,0x2c,0x2d,0x2e,0x2f,0x30,0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f,
0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x4b,0x4c,0x4d,0x4e,0x4f,0x50,0x51,0x52,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x5b,0x5c,0x5d,0x5e,0x5f,0x60,0x61,0x62,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x6b,0x6c,0x6d,0x6e,0x6f,0x70,0x71,0x72,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x7b,0x7c,0x7d,0x7e,0x7f,
0X80,0X81,0X82,0X83,0X84,0X85,0X86,0X87,0X88,0X89,0X8A,0X8B,0X8C,0X8D,0X8E,0X8F,0X90,0X91,0X92,0X93,0X94,0X95,0X96,0X97,0X98,0X99,0X9A,0X9B,0X9C,0X9D,0X9E,0X9F,0Xa0,0Xa1,0Xa2,0Xa3,0Xa4,0Xa5,0Xa6,0Xa7,0Xa8,0Xa9,0Xaa,0Xab,0Xac,0Xad,0Xae,0Xaf,0Xb0,0Xb1,0Xb2,0Xb3,0Xb4,0Xb5,0Xb6,0Xb7,0Xb8,0Xb9,0Xba,0Xbb,0Xbc,0Xbd,0Xbe,0Xbf,
0xc0,0xc1,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xcb,0xcc,0xcd,0xce,0xcf,0xd0,0xd1,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xdb,0xdc,0xdd,0xde,0xdf,0xe0,0xe1,0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xeb,0xec,0xed,0xee,0xef,0xf0,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa,0xfb,0xfc,0xfd,0xfe,0xff
};

// Decimal byte runs include the comma after each value. The next element
// may require the ordinary lexer even when its first few bytes look similar.
#define DECIMAL_TAIL 213
static const unsigned decimal[] = {
    0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,
    24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,
    48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,
    72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,
    96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,
    120,121,122,123,124,125,126,127,128,129,130,131,132,133,134,135,136,137,138,139,140,141,142,143,
    144,145,146,147,148,149,150,151,152,153,154,155,156,157,158,159,160,161,162,163,164,165,166,167,
    168,169,170,171,172,173,174,175,176,177,178,179,180,181,182,183,184,185,186,187,188,189,190,191,
    192,193,194,195,196,197,198,199,200,201,202,203,204,205,206,207,208,209,210,211,212,213,214,215,
    216,217,218,219,220,221,222,223,224,225,226,227,228,229,230,231,232,233,234,235,236,237,238,239,
    240,241,242,243,244,245,246,247,248,249,250,251,252,253,254,255,
    256,257,300,511,999,010,00,000013,65535,0xface,1U,7 + 4,DECIMAL_TAIL,
    0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,
    255, /* gap */ 253,252,251,250,249,248,247,246,245,244,243,242,241,240,
    0, 9, 10, 99, 100, 101, 109, 110, 125, 199, 205, 209, 250, 254, 255, 0,
    1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 1, 2, 3,
    012, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 1,
    255 + 3, 5u, 254, 249, DECIMAL_TAIL
};

// Reopen the probe for the local array. Its size must include each compacted byte.
#define LOCAL_TAIL 7
unsigned dense_values(void)
{
    const unsigned char local[] = {
        0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f,
        0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x1e,0x1f,
        0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x28,0x29,0x2a,0x2b,0x2c,0x2d,0x2e,0x2f,
        0x30,0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f,
        0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x4b,0x4c,0x4d,0x4e,0x4f,
        0x50,0x51,0x52,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x5b,0x5c,0x5d,0x5e,0x5f,
        LOCAL_TAIL
    };
    unsigned h = sizeof(bytes) + sizeof(local) + sizeof(dense_packed320) + sizeof(dense_esc_str);
    h = h * 33u + sizeof(decimal);
    for (unsigned i = 0; i < sizeof(decimal) / sizeof(decimal[0]); ++i) h = h * 33u + decimal[i];
    h = h * 33u + (unsigned)DENSE_SPLICE_CALC(1, 2, 3, 4, 5, 6, 7, 8);
    for (unsigned i = 0; i < sizeof(bytes); ++i) h = h * 33u + bytes[i];
    for (unsigned i = 0; i < sizeof(local); ++i) h = h * 33u + local[i];
    for (unsigned i = 0; i < sizeof(dense_packed320); ++i) h = h * 33u + dense_packed320[i];
    for (unsigned i = 0; i < sizeof(dense_esc_str); ++i) h = h * 33u + (unsigned char)dense_esc_str[i];
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); ++i) h = h * 33u + values[i];
    const unsigned char* raw = (const unsigned char*)rows;
    for (unsigned i = 0; i < sizeof(rows); ++i) h = h * 33u + raw[i];
    return h;
}

static int six(int a, int b, int c, int d, int e, int f)
{
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f;
}

static int seven(int a, int b, int c, int d, int e, int f, int g)
{
    return six(a, b, c, d, e, f) + g;
}

static int zero(void)
{
    return BASE;
}

int dense_calls(int x)
{
    int a = six(x, 2, zero(), 4, 5, 6) + six(1, x, 3, 4, 5, 6);
    return seven(a, x, 3, 4, 5, 6, 7) + six(x + 1, (x, 2), 3, 4, 5, zero());
}
