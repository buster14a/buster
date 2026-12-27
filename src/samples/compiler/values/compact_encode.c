// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Regression fixture for #5239: compact AVX-512 x86-64 encodings in wf_encode_flush
// (disp0/disp8 with rbp/r13 Mod=01+disp8=0 and rsp/r12 SIB 0x24, imm8 ALU/CMP/IMUL,
// MOV_RI32 0 -> XOR vs non-zero C7 32/64-bit forms, bare REX 0x40 omission preserving
// spl/bpl/sil/dil byte ops and 2B PUSH_R, RIP reloc offset sync, and flushed prologue).

#include <stdint.h>

extern int64_t ce_ext_mix(int64_t a, int64_t b);
extern int64_t ce_ext_mix8(int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6, int64_t a7);

int32_t ce_glob32 = 0x11223344;
int64_t ce_glob64 = 0x0102030405060708LL;
static int32_t ce_stat32 = -77;
static int64_t ce_stat64 = 1234567890123LL;

static int64_t ce_local_add(int64_t x, int64_t y)
{
    return (x ^ 0x55AA55AA55AA55AALL) + y * 3;
}

typedef struct CeWide
{
    uint8_t pad0[120];
    int64_t at_120;
    int32_t at_128;
    int16_t at_132;
    uint16_t at_134;
    int8_t at_136;
    uint8_t at_137;
    uint8_t pad1[126];
    int64_t at_264;
} CeWide;

// disp0, disp8 boundary (-129/-128/-1/0/+127/+128), and disp32 across 8/16/32/64 loads, stores, LEA, and mem-ALU.
int64_t ce_disp_bounds(uint8_t* mid, CeWide* w)
{
    int64_t acc = 0;

    // Negative and positive byte offsets right around -129/-128/+127/+128 and 0.
    mid[0] = (uint8_t)0xA1;
    mid[-1] = (uint8_t)0xB2;
    mid[-128] = (uint8_t)0xC3;
    mid[-129] = (uint8_t)0xD4;
    mid[127] = (uint8_t)0xE5;
    mid[128] = (uint8_t)0xF6;
    mid[-260] = (uint8_t)0x37;
    mid[260] = (uint8_t)0x48;

    acc += (int64_t)(uint8_t)mid[0];
    acc += (int64_t)(int8_t)mid[-1] * 3;
    acc += (int64_t)(uint8_t)mid[-128] * 5;
    acc += (int64_t)(int8_t)mid[-129] * 7;
    acc += (int64_t)(uint8_t)mid[127] * 11;
    acc += (int64_t)(int8_t)mid[128] * 13;
    acc += (int64_t)(uint8_t)mid[-260] * 17;
    acc += (int64_t)(int8_t)mid[260] * 19;

    // 16/32/64-bit stores & loads at disp0, disp8 (+120), disp32 (+128, +132, +134, +264).
    *(int64_t*)(void*)w->pad0 = 0x1020304050607080LL;
    w->at_120 = -9876543210LL;
    w->at_128 = 0x13572468;
    w->at_132 = -12345;
    w->at_134 = 54321u;
    w->at_136 = -99;
    w->at_137 = 201u;
    w->at_264 = 0x7766554433221100LL;

    // 16-bit store at disp0 and disp8 via raw uint16_t pointer.
    uint16_t* p16 = (uint16_t*)(void*)(mid + 16);
    p16[0] = 0xBEEFu;
    p16[1] = 0xCAFEu;
    p16[-1] = 0x1234u;
    p16[63] = 0x4321u;
    p16[64] = 0x8765u;
    acc += (int64_t)p16[0] + (int64_t)(int16_t)p16[1] + (int64_t)p16[-1];
    acc += (int64_t)p16[63] + (int64_t)(int16_t)p16[64];

    // LEA_DISP at disp0, disp8, disp32.
    uint8_t* l0 = &mid[0];
    uint8_t* l8 = &mid[127];
    uint8_t* l32 = &mid[128];
    acc += (int64_t)(l8 - l0) * 100 + (int64_t)(l32 - l0);

    acc ^= *(int64_t*)(void*)w->pad0;
    acc += w->at_120 + (int64_t)w->at_128 + (int64_t)w->at_132 + (int64_t)w->at_134;
    acc += (int64_t)w->at_136 * 23 + (int64_t)w->at_137 * 29 + w->at_264;
    return acc;
}

// Exercises callee-saved pointer bases (rbx, r13 -> Mod=01+disp8=0!) and 8-arg (%rsp)/0x8(%rsp) SIB 0x24 encodings!
int64_t ce_r13_r12_bases(int64_t* p0, int64_t* p1, int64_t* p2, int64_t* p3, int64_t* p4)
{
    int64_t* q = p4;
    int64_t h = ce_ext_mix8(p0[0], p1[0], p2[0], p3[0], q[0], p1[1], q[1], p1[16]);

    // r13 base (p1): disp0 MUST encode Mod=01 disp8=0 (NOT RIP-relative!), disp8, disp32.
    int64_t r13_sum = p1[0] + p1[1] + p1[15] + p1[16] + p1[32];
    p1[0] = r13_sum ^ h;
    p1[1] = p1[0] + 17;
    p1[16] = p1[1] - 31;

    // r12 base (q): disp0, disp8, disp32 ALL require SIB byte 0x24 after ModRM!
    int64_t r12_sum = q[0] + q[1] + q[15] + q[16] + q[32];
    q[0] = r12_sum + h;
    q[1] = q[0] ^ 0x55;
    q[16] = q[1] + 99;

    // Narrow byte and 16-bit loads/stores through r13 (Mod=01 disp8=0) and r12 (SIB 0x24).
    uint8_t* b13 = (uint8_t*)(void*)p1;
    uint8_t* b12 = (uint8_t*)(void*)q;
    uint16_t* w13 = (uint16_t*)(void*)p1;
    uint16_t* w12 = (uint16_t*)(void*)q;
    b13[0] = (uint8_t)(h & 0xff);
    b12[0] = (uint8_t)((h >> 8) & 0xff);
    b13[8] = (uint8_t)((h >> 16) & 0xff);
    b12[8] = (uint8_t)((h >> 24) & 0xff);
    w13[2] = (uint16_t)(h & 0xffff);
    w12[2] = (uint16_t)((h >> 16) & 0xffff);

    // Stack frame locals spanning rbp disp8 (-8..-128) and rbp disp32 (-136..-280).
    int64_t stk[36];
    stk[0] = p0[0] + p3[0];
    stk[15] = p2[1] + (int64_t)b13[0] + (int64_t)(int8_t)b12[0];
    stk[16] = p3[1] + (int64_t)b13[8] + (int64_t)(int8_t)b12[8];
    stk[35] = (int64_t)w13[2] + (int64_t)(int16_t)w12[2];

    return p0[0] + p1[0] + p1[1] + p1[16] + p2[0] + p3[0] + q[0] + q[1] + q[16] +
           stk[0] + stk[15] + stk[16] + stk[35];
}

// imm8 ALU/CMP/IMUL boundaries (-129, -128, -1, 0, 1, 127, 128, 256, -256) in 32-bit and 64-bit.
int64_t ce_imm8_alu(int32_t a, int64_t b)
{
    int32_t x = a;
    x = x + (-129);
    x = x + (-128);
    x = x + (-1);
    x = x + 1;
    x = x + 127;
    x = x + 128;
    x = x - (-129);
    x = x - (-128);
    x = x - 127;
    x = x - 128;
    x = x ^ (-128);
    x = x ^ 127;
    x = x ^ 128;
    x = x ^ (-129);
    x = x | 0x55;
    x = x | 0x155;
    x = x & (-16);
    x = x & 0x7fffffff;
    x = x * (-128);
    x = x * 127;
    x = x * (-129);
    x = x * 128;
    x = x * 3;
    x = x * (-5);

    int64_t y = b;
    y = y + (-129);
    y = y + (-128);
    y = y + (-1);
    y = y + 1;
    y = y + 127;
    y = y + 128;
    y = y - (-129);
    y = y - (-128);
    y = y - 127;
    y = y - 128;
    y = y ^ (-128);
    y = y ^ 127;
    y = y ^ 128;
    y = y ^ (-129);
    y = y | 0x5A;
    y = y | 0x15A;
    y = y & (-32);
    y = y & 0x1234567F;
    y = y * (-128);
    y = y * 127;
    y = y * (-129);
    y = y * 128;
    y = y * 7;
    y = y * (-9);

    int32_t c32 = (a == -128) + ((a < 127) << 1) + ((a > 128) << 2) + ((a >= -129) << 3);
    int32_t c64 = (b == -128) + ((b < 127) << 1) + ((b > 128) << 2) + ((b >= -129) << 3);
    return (int64_t)x + y + (int64_t)((c32 << 4) | c64);
}

// CMP_RI r, 0 -> TEST r, r across all 6 signed and unsigned condition codes in 32-bit and 64-bit.
uint32_t ce_cmp_zero_ccs(int32_t s32, uint32_t u32, int64_t s64, uint64_t u64)
{
    uint32_t m = 0u;
    if (s32 == 0) { m |= (1u << 0); }
    if (s32 != 0) { m |= (1u << 1); }
    if (s32 < 0)  { m |= (1u << 2); }
    if (s32 <= 0) { m |= (1u << 3); }
    if (s32 > 0)  { m |= (1u << 4); }
    if (s32 >= 0) { m |= (1u << 5); }

    if (u32 == 0u) { m |= (1u << 6); }
    if (u32 != 0u) { m |= (1u << 7); }
    if (u32 < 0u)  { m |= (1u << 8); }
    if (u32 <= 0u) { m |= (1u << 9); }
    if (u32 > 0u)  { m |= (1u << 10); }
    if (u32 >= 0u) { m |= (1u << 11); }

    if (s64 == 0) { m |= (1u << 12); }
    if (s64 != 0) { m |= (1u << 13); }
    if (s64 < 0)  { m |= (1u << 14); }
    if (s64 <= 0) { m |= (1u << 15); }
    if (s64 > 0)  { m |= (1u << 16); }
    if (s64 >= 0) { m |= (1u << 17); }

    if (u64 == 0ULL) { m |= (1u << 18); }
    if (u64 != 0ULL) { m |= (1u << 19); }
    if (u64 < 0ULL)  { m |= (1u << 20); }
    if (u64 <= 0ULL) { m |= (1u << 21); }
    if (u64 > 0ULL)  { m |= (1u << 22); }
    if (u64 >= 0ULL) { m |= (1u << 23); }
    return m;
}

// MOV_RI32: 0 -> xor r32,r32 (clears upper 32b!), positive/u32 -> B8+r, i64 neg -> 48/49 C7 sign-ext, plus flag safety.
uint64_t ce_mov_imm_forms(uint64_t dirty, int sel)
{
    uint64_t r = dirty;
    if (sel == 0)
    {
        r = 0ULL;
    }
    else if (sel == 1)
    {
        r = 1ULL;
    }
    else if (sel == 2)
    {
        r = 0x7fffffffULL;
    }
    else if (sel == 3)
    {
        uint32_t u = 0x80000000U;
        r = (uint64_t)u;
    }
    else if (sel == 4)
    {
        uint32_t u = 0xFFFFFFFFU;
        r = (uint64_t)u;
    }
    else if (sel == 5)
    {
        int64_t s = -1LL;
        r = (uint64_t)s;
    }
    else if (sel == 6)
    {
        int64_t s = -128LL;
        r = (uint64_t)s;
    }
    else if (sel == 7)
    {
        int64_t s = -129LL;
        r = (uint64_t)s;
    }
    else if (sel == 8)
    {
        int64_t s = -2147483647LL - 1LL;
        r = (uint64_t)s;
    }
    else
    {
        // High registers (r13, r14, r15, r12) zeroed and loaded across comparisons.
        int64_t a = (int64_t)dirty;
        int64_t b = a ^ 0x12345678LL;
        int64_t c = (a < b) ? 0LL : -1LL;
        int64_t d = (b == 0LL) ? 0LL : 42LL;
        uint32_t e = (sel > 9) ? 0U : 0xDEADBEEFU;
        int64_t z0 = 0LL;
        int64_t z1 = 0LL;
        int64_t z2 = 0LL;
        r = (uint64_t)(c + d + (int64_t)e + z0 + z1 + z2 + ce_ext_mix(z0, z1));
    }
    return r;
}

// Byte-reg ops on spl/bpl/sil/dil vs al/cl/dl/bl: nonzero bits [15:8] catch any missing bare REX 0x40 (ah..bh)!
uint64_t ce_byte_regs_rex40(int32_t a, int32_t b, int32_t c, int32_t d, int32_t e, int32_t f, uint8_t* out)
{
    // a in edi (dil!), b in esi (sil!), c in edx (dl), d in ecx (cl), e in r8d, f in r9d.
    out[0] = (uint8_t)a;
    out[1] = (uint8_t)b;
    out[2] = (uint8_t)c;
    out[3] = (uint8_t)d;
    out[4] = (uint8_t)e;
    out[5] = (uint8_t)f;

    uint32_t u0 = (uint8_t)a;
    uint32_t u1 = (uint8_t)b;
    uint32_t u2 = (uint8_t)c;
    uint32_t u3 = (uint8_t)d;
    uint32_t u4 = (uint8_t)e;
    uint32_t u5 = (uint8_t)f;

    int32_t s0 = (int8_t)a;
    int32_t s1 = (int8_t)b;
    int32_t s2 = (int8_t)c;
    int32_t s3 = (int8_t)d;
    int32_t s4 = (int8_t)e;
    int32_t s5 = (int8_t)f;

    uint64_t acc = (uint64_t)(u0 + (u1 << 8) + (u2 << 16) + (u3 << 24));
    acc ^= ((uint64_t)(u4 + (u5 << 8)) << 32);
    acc += (uint64_t)(int64_t)(s0 * 3 + s1 * 5 + s2 * 7 + s3 * 11 + s4 * 13 + s5 * 17);

    // Repeat after a call so values live in callee-saved registers too.
    int64_t m = ce_ext_mix((int64_t)a, (int64_t)b);
    out[6] = (uint8_t)b;
    out[7] = (uint8_t)a;
    acc += (uint64_t)(uint8_t)b + ((uint64_t)(uint8_t)a << 8) + (uint64_t)m;
    return acc;
}

// RIP-relative 32-bit (REX 0x40 dropped -> 6B!) and 64-bit loads/stores + local folded call + extern PLT32 call.
int64_t ce_rip_relocs(int32_t x, int64_t y)
{
    int32_t g32 = ce_glob32;
    int32_t s32 = ce_stat32;
    int64_t g64 = ce_glob64;
    int64_t s64 = ce_stat64;
    ce_glob32 = g32 + x;
    ce_stat32 = s32 - x;
    ce_glob64 = g64 ^ y;
    ce_stat64 = s64 + y;
    int64_t l = ce_local_add((int64_t)ce_glob32 + ce_glob64, (int64_t)ce_stat32 + ce_stat64);
    int64_t e = ce_ext_mix(l, (int64_t)g32 + s64);
    return l + e;
}

// Flushed large-frame function (>6144 mops + frame >256 bytes + 5 callee-saved regs) exercising prologue sub rsp patch_off!
#define CE_STEP(k) \
    do \
    { \
        a = (a + arr[(k) & 63]) ^ ((k) * 17 + b); \
        b = (b - arr[((k) + 1) & 63]) + (c & 0xff); \
        c = (c ^ a) + ((k) & 7 ? (k) : 0); \
        d = (d + b) ^ (e - 1); \
        e = (e + c + 3) ^ (a >> 3); \
        arr[(k) & 63] = a ^ b ^ c ^ d ^ e; \
    } \
    while (0)
#define CE_STEP8(k) CE_STEP(k); CE_STEP((k)+1); CE_STEP((k)+2); CE_STEP((k)+3); CE_STEP((k)+4); CE_STEP((k)+5); CE_STEP((k)+6); CE_STEP((k)+7)
#define CE_STEP64(k) CE_STEP8(k); CE_STEP8((k)+8); CE_STEP8((k)+16); CE_STEP8((k)+24); CE_STEP8((k)+32); CE_STEP8((k)+40); CE_STEP8((k)+48); CE_STEP8((k)+56)

int64_t ce_flushed_large_frame(int64_t seed)
{
    int64_t arr[64];
    int64_t a = seed + 1;
    int64_t b = seed * 3 - 7;
    int64_t c = seed ^ 0x5A5A5A5ALL;
    int64_t d = seed + 127;
    int64_t e = seed - 128;
    for (int i = 0; i < 64; i += 1)
    {
        arr[i] = seed + (int64_t)i * 13;
    }
    CE_STEP64(0);
    CE_STEP64(64);
    CE_STEP64(128);
    CE_STEP64(192);
    int64_t tail = ce_ext_mix(a + b + c, d + e + arr[0] + arr[63]);
    return a + b + c + d + e + arr[7] + arr[41] + tail;
}
