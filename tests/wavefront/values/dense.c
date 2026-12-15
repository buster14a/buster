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
    unsigned h = sizeof(bytes) + sizeof(local);
    for (unsigned i = 0; i < sizeof(bytes); ++i) h = h * 33u + bytes[i];
    for (unsigned i = 0; i < sizeof(local); ++i) h = h * 33u + local[i];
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
