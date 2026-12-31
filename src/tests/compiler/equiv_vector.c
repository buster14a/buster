// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The vector instructions of wf_equiv (#6249), which includes this file: those of AVX, AVX2 and AVX-512 that clang makes for the
// engine's kernels, so that `wf_equiv pair` can compare two versions of one. The ones that tests/compiler/equiv_x86.c
// knows are SSE's.
//
// A register is eight terms of 64 bits. An instruction takes its operands apart into lanes, makes the lanes of the result, and puts
// them together where its mask says so. The bits that choose something, such as those of an index or a mask, are noted as such
// (eq_mark_control): they come first in the decision diagrams' order, or a permutation would have none of a useful size.
//
// eq_decode only finds the operand in memory. The rest of the text is read when the instruction runs (eq_read_wide), since few do.
#pragma once

#include <immintrin.h>

#define BUSTER_EQ_LANES 64u // of 8 bits in the longest vector
#define BUSTER_EQ_N_BLOCK UINT64_C(0xE00000000) // the first name of a function of 128 bits: 8 times what it does, and 1 more for its upper half

enum EqWideKind
{
    EQ_V_MOVE,        // a vector, from or to memory or between registers
    EQ_V_LOW,         // vmovd, vmovq: the low part alone, zeros above
    EQ_V_SCALAR,      // vmovss, vmovsd: the same from memory, but the rest of another register between registers
    EQ_V_HALF,        // vmovlps, vmovhps: one half from or to memory
    EQ_V_ZIP,         // each lane of two vectors
    EQ_V_ONE,         // each lane of one
    EQ_V_COMPARE,     // each lane of two, into a mask
    EQ_V_COMPARE_FLOATS, // vcmpps and the like, into a mask or a vector. FROM if only the lowest lane is compared
    EQ_V_TEST,        // whether two lanes have a bit in common, into a mask
    EQ_V_SHIFT,       // every lane by one count
    EQ_V_SHIFT_EACH,  // by a count of its own
    EQ_V_SHIFT_BYTES, // of each 128 bits, by whole bytes
    EQ_V_LOGIC3,      // any function of three bits
    EQ_V_SHIFT_PAIR,  // two lanes beside each other, of which one half is left
    EQ_V_SPREAD,      // FROM bits again and again
    EQ_V_PART,        // FROM bits of a vector
    EQ_V_JOIN,        // a vector with other FROM bits
    EQ_V_PICK,        // lanes of one vector by an index each
    EQ_V_PICK2,       // of two
    EQ_V_SHUFFLE,     // bytes of the same 128 bits by an index each
    EQ_V_SHUFFLE_BY,  // lanes by an immediate
    EQ_V_ALIGN,       // lanes from some place on in two vectors
    EQ_V_UNPACK,
    EQ_V_PACK,
    EQ_V_BLEND,       // lanes of two by a mask register
    EQ_V_BLEND_TOP,   // by the top bits of another vector
    EQ_V_BLEND_BY,    // by an immediate
    EQ_V_SQUEEZE,     // the lanes of the mask, one after the other
    EQ_V_STRETCH,     // and back
    EQ_V_WIDEN,
    EQ_V_NARROW,
    EQ_V_TO_MASK,     // the top bit of each lane
    EQ_V_FROM_MASK,
    EQ_V_TO_GENERAL,  // the same with a general register
    EQ_V_LANE_OUT,
    EQ_V_LANE_IN,
    EQ_V_PRODUCTS,    // sums of the products, or of the differences, of narrower lanes
    EQ_V_GATHER,
    EQ_V_BLOCKS,      // a function of 128 bits and 128 more
    EQ_V_AFFINE,
    EQ_V_CONFLICT,
    EQ_V_FLAGS,       // vptest
    EQ_V_MASKED_MOVE, // from or to memory by the top bits of another vector
    EQ_V_MASK_MOVE,   // kmov
    EQ_V_MASK_ZIP,
    EQ_V_MASK_NOT,
    EQ_V_MASK_SHIFT,
    EQ_V_MASK_JOIN,
    EQ_V_MASK_FLAGS,  // kortest, ktest
    EQ_V_CLEAR,       // vzeroupper
};

enum EqLaneOp
{
    EQ_L_NONE,
    EQ_L_ADD,
    EQ_L_SUB,
    EQ_L_AND,
    EQ_L_ANDN,
    EQ_L_OR,
    EQ_L_XOR,
    EQ_L_XNOR,
    EQ_L_EQUAL,
    EQ_L_GREATER, // as signed numbers
    EQ_L_MIN,
    EQ_L_MAX,
    EQ_L_MIN_SIGNED,
    EQ_L_MAX_SIGNED,
    EQ_L_MULTIPLY,
    EQ_L_MULTIPLY_HIGH,
    EQ_L_MULTIPLY_HIGH_SIGNED,
    EQ_L_MULTIPLY_EVEN, // of the low halves
    EQ_L_MULTIPLY_EVEN_SIGNED,
    EQ_L_AVERAGE,
    EQ_L_ADD_CLAMP, // to the largest or least number
    EQ_L_ADD_CLAMP_SIGNED,
    EQ_L_SUB_CLAMP,
    EQ_L_SUB_CLAMP_SIGNED,
    EQ_L_SHL,
    EQ_L_SHR,
    EQ_L_SAR,
    EQ_L_ROL,
    EQ_L_ROR,
    EQ_L_COUNT, // the bits that are 1
    EQ_L_LEADING, // zeros
    EQ_L_ABSOLUTE,
    EQ_L_SIGNED,   // of a comparison, or how lanes are widened
    EQ_L_UNSIGNED,
    EQ_L_BYTES,    // vpmaddubsw
    EQ_L_WORDS,    // vpmaddwd
    EQ_L_DISTANCE, // vpsadbw
    EQ_L_BOTH,     // ktest, against kortest
    EQ_L_QUARTERS, // of 128 bits by two bits each: vpshufd
    EQ_L_LOW_WORDS,
    EQ_L_HIGH_WORDS,
    EQ_L_ACROSS,   // vpermq, whose lanes may come from anywhere
    EQ_L_TWO,      // vshufps, vshufpd: the first half of a block from one vector, the second from the other
    EQ_L_BLOCKS,   // vshufi64x2, vshufi32x4: whole blocks in the same way
    EQ_L_HALVES,   // vperm2i128
    EQ_L_MULTIPLY_BITS, // vpclmulqdq
};

// What a comparison asks, by the number that the instruction has for it.
static const char* const eq_wide_tests[8] = { "eq", "lt", "le", "false", "neq", "nlt", "nle", "true" };

// The same for floating-point numbers. The second half only differs in the exceptions that they raise, which nothing here compares (eq_test_signals).
static const char* const eq_float_tests[32] = {
    "eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord", "eq_uq", "nge", "ngt", "false", "neq_oq", "ge", "gt", "true",
    "eq_os", "lt_oq", "le_oq", "unord_s", "neq_us", "nlt_uq", "nle_uq", "ord_s", "eq_us", "nge_uq", "ngt_uq", "false_os", "neq_os", "ge_oq", "gt_oq", "true_us",
};
// When each holds: 1 if the first number is less, 2 if they are equal, 4 if it is greater, and 8 if one isn't a number.
static const uint8_t eq_float_answers[16] = { 2u, 1u, 3u, 8u, 13u, 14u, 12u, 7u, 10u, 9u, 11u, 0u, 5u, 6u, 4u, 15u };

typedef struct EqWideName EqWideName;
struct EqWideName
{
    const char* text;
    uint8_t kind;
    uint8_t op;
    uint8_t lane; // in bits: of the result, or what a bit of its mask is for
    uint8_t from; // where another width matters, in bytes
};

#define BUSTER_EQ_DQ(text, kind, op) { text "d", kind, op, 32u, 0u }, { text "q", kind, op, 64u, 0u }
#define BUSTER_EQ_BWDQ(text, kind, op) { text "b", kind, op, 8u, 0u }, { text "w", kind, op, 16u, 0u }, BUSTER_EQ_DQ(text, kind, op)

static const EqWideName eq_wide_names[] = {
    { "vmovdqu", EQ_V_MOVE, 0u, 32u, 0u },
    { "vlddqu", EQ_V_MOVE, 0u, 32u, 0u },
    { "vmovdqu8", EQ_V_MOVE, 0u, 8u, 0u },
    { "vmovdqu16", EQ_V_MOVE, 0u, 16u, 0u },
    { "vmovdqu32", EQ_V_MOVE, 0u, 32u, 0u },
    { "vmovdqu64", EQ_V_MOVE, 0u, 64u, 0u },
    { "vmovups", EQ_V_MOVE, 0u, 32u, 0u },
    { "vmovupd", EQ_V_MOVE, 0u, 64u, 0u },
    { "vmovdqa", EQ_V_MOVE, 0u, 32u, 1u }, // aligned
    { "vmovdqa32", EQ_V_MOVE, 0u, 32u, 1u },
    { "vmovdqa64", EQ_V_MOVE, 0u, 64u, 1u },
    { "vmovaps", EQ_V_MOVE, 0u, 32u, 1u },
    { "vmovapd", EQ_V_MOVE, 0u, 64u, 1u },
    { "vmovntdq", EQ_V_MOVE, 0u, 64u, 1u },
    { "vmovntdqa", EQ_V_MOVE, 0u, 64u, 1u },
    { "vmovd", EQ_V_LOW, 0u, 32u, 0u },
    { "vmovq", EQ_V_LOW, 0u, 64u, 0u },
    { "vmovss", EQ_V_SCALAR, 0u, 32u, 0u },
    { "vmovsd", EQ_V_SCALAR, 0u, 64u, 0u },
    { "vmovlps", EQ_V_HALF, 0u, 64u, 0u },
    { "vmovlpd", EQ_V_HALF, 0u, 64u, 0u },
    { "vmovhps", EQ_V_HALF, 0u, 64u, 1u },
    { "vmovhpd", EQ_V_HALF, 0u, 64u, 1u },
    { "vzeroupper", EQ_V_CLEAR, 0u, 0u, 0u },
    BUSTER_EQ_BWDQ("vpadd", EQ_V_ZIP, EQ_L_ADD),
    BUSTER_EQ_BWDQ("vpsub", EQ_V_ZIP, EQ_L_SUB),
    { "vpand", EQ_V_ZIP, EQ_L_AND, 64u, 0u },
    BUSTER_EQ_DQ("vpand", EQ_V_ZIP, EQ_L_AND),
    { "vandps", EQ_V_ZIP, EQ_L_AND, 32u, 0u },
    { "vandpd", EQ_V_ZIP, EQ_L_AND, 64u, 0u },
    { "vpandn", EQ_V_ZIP, EQ_L_ANDN, 64u, 0u },
    BUSTER_EQ_DQ("vpandn", EQ_V_ZIP, EQ_L_ANDN),
    { "vandnps", EQ_V_ZIP, EQ_L_ANDN, 32u, 0u },
    { "vandnpd", EQ_V_ZIP, EQ_L_ANDN, 64u, 0u },
    { "vpor", EQ_V_ZIP, EQ_L_OR, 64u, 0u },
    BUSTER_EQ_DQ("vpor", EQ_V_ZIP, EQ_L_OR),
    { "vorps", EQ_V_ZIP, EQ_L_OR, 32u, 0u },
    { "vorpd", EQ_V_ZIP, EQ_L_OR, 64u, 0u },
    { "vpxor", EQ_V_ZIP, EQ_L_XOR, 64u, 0u },
    BUSTER_EQ_DQ("vpxor", EQ_V_ZIP, EQ_L_XOR),
    { "vxorps", EQ_V_ZIP, EQ_L_XOR, 32u, 0u },
    { "vxorpd", EQ_V_ZIP, EQ_L_XOR, 64u, 0u },
    BUSTER_EQ_BWDQ("vpminu", EQ_V_ZIP, EQ_L_MIN),
    BUSTER_EQ_BWDQ("vpmaxu", EQ_V_ZIP, EQ_L_MAX),
    BUSTER_EQ_BWDQ("vpmins", EQ_V_ZIP, EQ_L_MIN_SIGNED),
    BUSTER_EQ_BWDQ("vpmaxs", EQ_V_ZIP, EQ_L_MAX_SIGNED),
    { "vpmullw", EQ_V_ZIP, EQ_L_MULTIPLY, 16u, 0u },
    { "vpmulld", EQ_V_ZIP, EQ_L_MULTIPLY, 32u, 0u },
    { "vpmullq", EQ_V_ZIP, EQ_L_MULTIPLY, 64u, 0u },
    { "vpmulhuw", EQ_V_ZIP, EQ_L_MULTIPLY_HIGH, 16u, 0u },
    { "vpmulhw", EQ_V_ZIP, EQ_L_MULTIPLY_HIGH_SIGNED, 16u, 0u },
    { "vpmuludq", EQ_V_ZIP, EQ_L_MULTIPLY_EVEN, 64u, 0u },
    { "vpmuldq", EQ_V_ZIP, EQ_L_MULTIPLY_EVEN_SIGNED, 64u, 0u },
    { "vpavgb", EQ_V_ZIP, EQ_L_AVERAGE, 8u, 0u },
    { "vpavgw", EQ_V_ZIP, EQ_L_AVERAGE, 16u, 0u },
    { "vpaddusb", EQ_V_ZIP, EQ_L_ADD_CLAMP, 8u, 0u },
    { "vpaddusw", EQ_V_ZIP, EQ_L_ADD_CLAMP, 16u, 0u },
    { "vpaddsb", EQ_V_ZIP, EQ_L_ADD_CLAMP_SIGNED, 8u, 0u },
    { "vpaddsw", EQ_V_ZIP, EQ_L_ADD_CLAMP_SIGNED, 16u, 0u },
    { "vpsubusb", EQ_V_ZIP, EQ_L_SUB_CLAMP, 8u, 0u },
    { "vpsubusw", EQ_V_ZIP, EQ_L_SUB_CLAMP, 16u, 0u },
    { "vpsubsb", EQ_V_ZIP, EQ_L_SUB_CLAMP_SIGNED, 8u, 0u },
    { "vpsubsw", EQ_V_ZIP, EQ_L_SUB_CLAMP_SIGNED, 16u, 0u },
    BUSTER_EQ_BWDQ("vpabs", EQ_V_ONE, EQ_L_ABSOLUTE),
    BUSTER_EQ_BWDQ("vpopcnt", EQ_V_ONE, EQ_L_COUNT),
    BUSTER_EQ_DQ("vplzcnt", EQ_V_ONE, EQ_L_LEADING),
    BUSTER_EQ_DQ("vpconflict", EQ_V_CONFLICT, 0u),
    // vpcmpeq and vpcmpgt also make vectors. The other comparisons are found by their parts.
    BUSTER_EQ_BWDQ("vpcmpeq", EQ_V_ZIP, EQ_L_EQUAL),
    BUSTER_EQ_BWDQ("vpcmpgt", EQ_V_ZIP, EQ_L_GREATER),
    BUSTER_EQ_BWDQ("vptestm", EQ_V_TEST, EQ_L_NONE),
    BUSTER_EQ_BWDQ("vptestnm", EQ_V_TEST, EQ_L_EQUAL),
    { "vptest", EQ_V_FLAGS, 0u, 64u, 0u },
    { "vpsllw", EQ_V_SHIFT, EQ_L_SHL, 16u, 0u },
    BUSTER_EQ_DQ("vpsll", EQ_V_SHIFT, EQ_L_SHL),
    { "vpsrlw", EQ_V_SHIFT, EQ_L_SHR, 16u, 0u },
    BUSTER_EQ_DQ("vpsrl", EQ_V_SHIFT, EQ_L_SHR),
    { "vpsraw", EQ_V_SHIFT, EQ_L_SAR, 16u, 0u },
    BUSTER_EQ_DQ("vpsra", EQ_V_SHIFT, EQ_L_SAR),
    BUSTER_EQ_DQ("vprol", EQ_V_SHIFT, EQ_L_ROL),
    BUSTER_EQ_DQ("vpror", EQ_V_SHIFT, EQ_L_ROR),
    { "vpsllvw", EQ_V_SHIFT_EACH, EQ_L_SHL, 16u, 0u },
    BUSTER_EQ_DQ("vpsllv", EQ_V_SHIFT_EACH, EQ_L_SHL),
    { "vpsrlvw", EQ_V_SHIFT_EACH, EQ_L_SHR, 16u, 0u },
    BUSTER_EQ_DQ("vpsrlv", EQ_V_SHIFT_EACH, EQ_L_SHR),
    { "vpsravw", EQ_V_SHIFT_EACH, EQ_L_SAR, 16u, 0u },
    BUSTER_EQ_DQ("vpsrav", EQ_V_SHIFT_EACH, EQ_L_SAR),
    BUSTER_EQ_DQ("vprolv", EQ_V_SHIFT_EACH, EQ_L_ROL),
    BUSTER_EQ_DQ("vprorv", EQ_V_SHIFT_EACH, EQ_L_ROR),
    { "vpslldq", EQ_V_SHIFT_BYTES, EQ_L_SHL, 8u, 0u },
    { "vpsrldq", EQ_V_SHIFT_BYTES, EQ_L_SHR, 8u, 0u },
    BUSTER_EQ_DQ("vpternlog", EQ_V_LOGIC3, 0u),
    { "vpshldw", EQ_V_SHIFT_PAIR, EQ_L_SHL, 16u, 1u }, // by an immediate
    { "vpshldd", EQ_V_SHIFT_PAIR, EQ_L_SHL, 32u, 1u },
    { "vpshldq", EQ_V_SHIFT_PAIR, EQ_L_SHL, 64u, 1u },
    { "vpshrdw", EQ_V_SHIFT_PAIR, EQ_L_SHR, 16u, 1u },
    { "vpshrdd", EQ_V_SHIFT_PAIR, EQ_L_SHR, 32u, 1u },
    { "vpshrdq", EQ_V_SHIFT_PAIR, EQ_L_SHR, 64u, 1u },
    { "vpshldvw", EQ_V_SHIFT_PAIR, EQ_L_SHL, 16u, 0u },
    BUSTER_EQ_DQ("vpshldv", EQ_V_SHIFT_PAIR, EQ_L_SHL),
    { "vpshrdvw", EQ_V_SHIFT_PAIR, EQ_L_SHR, 16u, 0u },
    BUSTER_EQ_DQ("vpshrdv", EQ_V_SHIFT_PAIR, EQ_L_SHR),
    { "vpbroadcastb", EQ_V_SPREAD, 0u, 8u, 1u },
    { "vpbroadcastw", EQ_V_SPREAD, 0u, 16u, 2u },
    { "vpbroadcastd", EQ_V_SPREAD, 0u, 32u, 4u },
    { "vpbroadcastq", EQ_V_SPREAD, 0u, 64u, 8u },
    { "vbroadcastss", EQ_V_SPREAD, 0u, 32u, 4u },
    { "vbroadcastsd", EQ_V_SPREAD, 0u, 64u, 8u },
    { "vbroadcastf128", EQ_V_SPREAD, 0u, 64u, 16u },
    { "vbroadcasti128", EQ_V_SPREAD, 0u, 64u, 16u },
    { "vbroadcastf32x4", EQ_V_SPREAD, 0u, 32u, 16u },
    { "vbroadcasti32x4", EQ_V_SPREAD, 0u, 32u, 16u },
    { "vbroadcasti64x2", EQ_V_SPREAD, 0u, 64u, 16u },
    { "vbroadcastf64x4", EQ_V_SPREAD, 0u, 64u, 32u },
    { "vbroadcasti64x4", EQ_V_SPREAD, 0u, 64u, 32u },
    { "vbroadcasti32x8", EQ_V_SPREAD, 0u, 32u, 32u },
    { "vextractf128", EQ_V_PART, 0u, 64u, 16u },
    { "vextracti128", EQ_V_PART, 0u, 64u, 16u },
    { "vextractf32x4", EQ_V_PART, 0u, 32u, 16u },
    { "vextracti32x4", EQ_V_PART, 0u, 32u, 16u },
    { "vextracti64x2", EQ_V_PART, 0u, 64u, 16u },
    { "vextractf64x4", EQ_V_PART, 0u, 64u, 32u },
    { "vextracti64x4", EQ_V_PART, 0u, 64u, 32u },
    { "vextracti32x8", EQ_V_PART, 0u, 32u, 32u },
    { "vinsertf128", EQ_V_JOIN, 0u, 64u, 16u },
    { "vinserti128", EQ_V_JOIN, 0u, 64u, 16u },
    { "vinsertf32x4", EQ_V_JOIN, 0u, 32u, 16u },
    { "vinserti32x4", EQ_V_JOIN, 0u, 32u, 16u },
    { "vinserti64x2", EQ_V_JOIN, 0u, 64u, 16u },
    { "vinsertf64x4", EQ_V_JOIN, 0u, 64u, 32u },
    { "vinserti64x4", EQ_V_JOIN, 0u, 64u, 32u },
    { "vinserti32x8", EQ_V_JOIN, 0u, 32u, 32u },
    BUSTER_EQ_BWDQ("vperm", EQ_V_PICK, 0u),
    { "vpermps", EQ_V_PICK, 0u, 32u, 0u },
    { "vpermpd", EQ_V_PICK, 0u, 64u, 0u },
    BUSTER_EQ_BWDQ("vpermi2", EQ_V_PICK2, 0u),
    BUSTER_EQ_BWDQ("vpermt2", EQ_V_PICK2, 1u),
    { "vpshufb", EQ_V_SHUFFLE, 0u, 8u, 0u },
    { "vpshufd", EQ_V_SHUFFLE_BY, EQ_L_QUARTERS, 32u, 0u },
    { "vpermilps", EQ_V_SHUFFLE_BY, EQ_L_QUARTERS, 32u, 0u },
    { "vpshuflw", EQ_V_SHUFFLE_BY, EQ_L_LOW_WORDS, 16u, 0u },
    { "vpshufhw", EQ_V_SHUFFLE_BY, EQ_L_HIGH_WORDS, 16u, 0u },
    { "vshufps", EQ_V_SHUFFLE_BY, EQ_L_TWO, 32u, 0u },
    { "vshufpd", EQ_V_SHUFFLE_BY, EQ_L_TWO, 64u, 0u },
    { "vshuff64x2", EQ_V_SHUFFLE_BY, EQ_L_BLOCKS, 64u, 0u },
    { "vshufi64x2", EQ_V_SHUFFLE_BY, EQ_L_BLOCKS, 64u, 0u },
    { "vshuff32x4", EQ_V_SHUFFLE_BY, EQ_L_BLOCKS, 32u, 0u },
    { "vshufi32x4", EQ_V_SHUFFLE_BY, EQ_L_BLOCKS, 32u, 0u },
    { "vperm2f128", EQ_V_SHUFFLE_BY, EQ_L_HALVES, 64u, 0u },
    { "vperm2i128", EQ_V_SHUFFLE_BY, EQ_L_HALVES, 64u, 0u },
    { "vpalignr", EQ_V_ALIGN, EQ_L_BLOCKS, 8u, 0u },
    BUSTER_EQ_DQ("valign", EQ_V_ALIGN, 0u),
    { "vpunpcklbw", EQ_V_UNPACK, 0u, 8u, 0u },
    { "vpunpcklwd", EQ_V_UNPACK, 0u, 16u, 0u },
    { "vpunpckldq", EQ_V_UNPACK, 0u, 32u, 0u },
    { "vpunpcklqdq", EQ_V_UNPACK, 0u, 64u, 0u },
    { "vunpcklps", EQ_V_UNPACK, 0u, 32u, 0u },
    { "vunpcklpd", EQ_V_UNPACK, 0u, 64u, 0u },
    { "vmovlhps", EQ_V_UNPACK, 0u, 64u, 0u },
    { "vpunpckhbw", EQ_V_UNPACK, 1u, 8u, 0u },
    { "vpunpckhwd", EQ_V_UNPACK, 1u, 16u, 0u },
    { "vpunpckhdq", EQ_V_UNPACK, 1u, 32u, 0u },
    { "vpunpckhqdq", EQ_V_UNPACK, 1u, 64u, 0u },
    { "vunpckhps", EQ_V_UNPACK, 1u, 32u, 0u },
    { "vunpckhpd", EQ_V_UNPACK, 1u, 64u, 0u },
    { "vpacksswb", EQ_V_PACK, EQ_L_SIGNED, 8u, 2u },
    { "vpackssdw", EQ_V_PACK, EQ_L_SIGNED, 16u, 4u },
    { "vpackuswb", EQ_V_PACK, EQ_L_UNSIGNED, 8u, 2u },
    { "vpackusdw", EQ_V_PACK, EQ_L_UNSIGNED, 16u, 4u },
    BUSTER_EQ_BWDQ("vpblendm", EQ_V_BLEND, 0u),
    { "vblendmps", EQ_V_BLEND, 0u, 32u, 0u },
    { "vblendmpd", EQ_V_BLEND, 0u, 64u, 0u },
    { "vpblendvb", EQ_V_BLEND_TOP, 0u, 8u, 0u },
    { "vblendvps", EQ_V_BLEND_TOP, 0u, 32u, 0u },
    { "vblendvpd", EQ_V_BLEND_TOP, 0u, 64u, 0u },
    { "vpblendw", EQ_V_BLEND_BY, 0u, 16u, 0u },
    { "vpblendd", EQ_V_BLEND_BY, 0u, 32u, 0u },
    { "vblendps", EQ_V_BLEND_BY, 0u, 32u, 0u },
    { "vblendpd", EQ_V_BLEND_BY, 0u, 64u, 0u },
    BUSTER_EQ_BWDQ("vpcompress", EQ_V_SQUEEZE, 0u),
    BUSTER_EQ_BWDQ("vpexpand", EQ_V_STRETCH, 0u),
    { "vpmovzxbw", EQ_V_WIDEN, EQ_L_UNSIGNED, 16u, 1u },
    { "vpmovzxbd", EQ_V_WIDEN, EQ_L_UNSIGNED, 32u, 1u },
    { "vpmovzxbq", EQ_V_WIDEN, EQ_L_UNSIGNED, 64u, 1u },
    { "vpmovzxwd", EQ_V_WIDEN, EQ_L_UNSIGNED, 32u, 2u },
    { "vpmovzxwq", EQ_V_WIDEN, EQ_L_UNSIGNED, 64u, 2u },
    { "vpmovzxdq", EQ_V_WIDEN, EQ_L_UNSIGNED, 64u, 4u },
    { "vpmovsxbw", EQ_V_WIDEN, EQ_L_SIGNED, 16u, 1u },
    { "vpmovsxbd", EQ_V_WIDEN, EQ_L_SIGNED, 32u, 1u },
    { "vpmovsxbq", EQ_V_WIDEN, EQ_L_SIGNED, 64u, 1u },
    { "vpmovsxwd", EQ_V_WIDEN, EQ_L_SIGNED, 32u, 2u },
    { "vpmovsxwq", EQ_V_WIDEN, EQ_L_SIGNED, 64u, 2u },
    { "vpmovsxdq", EQ_V_WIDEN, EQ_L_SIGNED, 64u, 4u },
    { "vpmovwb", EQ_V_NARROW, 0u, 8u, 2u },
    { "vpmovdb", EQ_V_NARROW, 0u, 8u, 4u },
    { "vpmovqb", EQ_V_NARROW, 0u, 8u, 8u },
    { "vpmovdw", EQ_V_NARROW, 0u, 16u, 4u },
    { "vpmovqw", EQ_V_NARROW, 0u, 16u, 8u },
    { "vpmovqd", EQ_V_NARROW, 0u, 32u, 8u },
    { "vpmovb2m", EQ_V_TO_MASK, 0u, 8u, 0u },
    { "vpmovw2m", EQ_V_TO_MASK, 0u, 16u, 0u },
    { "vpmovd2m", EQ_V_TO_MASK, 0u, 32u, 0u },
    { "vpmovq2m", EQ_V_TO_MASK, 0u, 64u, 0u },
    BUSTER_EQ_BWDQ("vpmovm2", EQ_V_FROM_MASK, 0u),
    { "vpmovmskb", EQ_V_TO_GENERAL, 0u, 8u, 0u },
    { "vmovmskps", EQ_V_TO_GENERAL, 0u, 32u, 0u },
    { "vmovmskpd", EQ_V_TO_GENERAL, 0u, 64u, 0u },
    BUSTER_EQ_BWDQ("vpextr", EQ_V_LANE_OUT, 0u),
    { "vextractps", EQ_V_LANE_OUT, 0u, 32u, 0u },
    BUSTER_EQ_BWDQ("vpinsr", EQ_V_LANE_IN, 0u),
    { "vpmaddubsw", EQ_V_PRODUCTS, EQ_L_BYTES, 16u, 1u },
    { "vpmaddwd", EQ_V_PRODUCTS, EQ_L_WORDS, 32u, 2u },
    { "vpsadbw", EQ_V_PRODUCTS, EQ_L_DISTANCE, 64u, 1u },
    { "vpgatherdd", EQ_V_GATHER, 0u, 32u, 4u },
    { "vpgatherdq", EQ_V_GATHER, 0u, 64u, 4u },
    { "vpgatherqd", EQ_V_GATHER, 0u, 32u, 8u },
    { "vpgatherqq", EQ_V_GATHER, 0u, 64u, 8u },
    { "vaesenc", EQ_V_BLOCKS, 1u, 64u, 0u },
    { "vaesenclast", EQ_V_BLOCKS, 2u, 64u, 0u },
    { "vaesdec", EQ_V_BLOCKS, 3u, 64u, 0u },
    { "vaesdeclast", EQ_V_BLOCKS, 4u, 64u, 0u },
    { "vpclmulqdq", EQ_V_BLOCKS, EQ_L_MULTIPLY_BITS, 64u, 0u },
    { "vgf2p8affineqb", EQ_V_AFFINE, 0u, 8u, 0u },
    { "vpmaskmovd", EQ_V_MASKED_MOVE, 0u, 32u, 0u },
    { "vpmaskmovq", EQ_V_MASKED_MOVE, 0u, 64u, 0u },
    { "vmaskmovps", EQ_V_MASKED_MOVE, 0u, 32u, 0u },
    { "vmaskmovpd", EQ_V_MASKED_MOVE, 0u, 64u, 0u },
    BUSTER_EQ_BWDQ("kmov", EQ_V_MASK_MOVE, 0u),
    BUSTER_EQ_BWDQ("kand", EQ_V_MASK_ZIP, EQ_L_AND),
    BUSTER_EQ_BWDQ("kandn", EQ_V_MASK_ZIP, EQ_L_ANDN),
    BUSTER_EQ_BWDQ("kor", EQ_V_MASK_ZIP, EQ_L_OR),
    BUSTER_EQ_BWDQ("kxor", EQ_V_MASK_ZIP, EQ_L_XOR),
    BUSTER_EQ_BWDQ("kxnor", EQ_V_MASK_ZIP, EQ_L_XNOR),
    BUSTER_EQ_BWDQ("kadd", EQ_V_MASK_ZIP, EQ_L_ADD),
    BUSTER_EQ_BWDQ("knot", EQ_V_MASK_NOT, 0u),
    BUSTER_EQ_BWDQ("kshiftl", EQ_V_MASK_SHIFT, EQ_L_SHL),
    BUSTER_EQ_BWDQ("kshiftr", EQ_V_MASK_SHIFT, EQ_L_SHR),
    { "kunpckbw", EQ_V_MASK_JOIN, 0u, 8u, 0u },
    { "kunpckwd", EQ_V_MASK_JOIN, 0u, 16u, 0u },
    { "kunpckdq", EQ_V_MASK_JOIN, 0u, 32u, 0u },
    BUSTER_EQ_BWDQ("kortest", EQ_V_MASK_FLAGS, 0u),
    BUSTER_EQ_BWDQ("ktest", EQ_V_MASK_FLAGS, EQ_L_BOTH),
};

// A vector instruction as it runs. The last operand is the result.
typedef struct EqWide EqWide;
struct EqWide
{
    EqWideName name;
    EqOperand v[5];
    uint32_t count;
    uint32_t bits;    // of the vectors
    uint8_t test;     // of a comparison
    uint8_t mask;     // the mask register that says which lanes are written, or 0
    uint8_t times;    // the operand in memory is one lane, so often, or 0
    uint8_t places;   // the vector register with the lanes' places in memory, and
    uint8_t place_bytes; // how long it is, or 0
    uint8_t place_scale;
    bool zeroes;      // the lanes that aren't written
    bool sse;         // 128-bit legacy SSE form: keeps bits 128..511
};

// Finds what the instruction NAME does. Returns whether it is known.
static bool eq_find_wide(const char* name, EqWideName* out, uint8_t* test)
{
    const size_t length = strlen(name);
    bool found = false;
    *test = 0u;
    for (uint32_t i = 0u; i < sizeof(eq_wide_names) / sizeof(eq_wide_names[0]) && !found; i += 1u)
    {
        found = strcmp(eq_wide_names[i].text, name) == 0;
        *out = found ? eq_wide_names[i] : *out;
    }
    if (!found && name[0] != 'v' && name[0] != 'k' && length < 16u)
    {
        char prefixed[18];
        prefixed[0] = 'v';
        memcpy(prefixed + 1, name, length + 1u);
        for (uint32_t i = 0u; i < sizeof(eq_wide_names) / sizeof(eq_wide_names[0]) && !found; i += 1u)
        {
            const uint8_t kind = eq_wide_names[i].kind;
            const bool sse_ok = kind == EQ_V_PACK || kind == EQ_V_SHUFFLE || kind == EQ_V_ZIP;
            found = sse_ok && strcmp(eq_wide_names[i].text, prefixed) == 0;
            *out = found ? eq_wide_names[i] : *out;
        }
    }
    for (uint8_t i = 0u; i < 8u && !found && length > 7u && strncmp(name, "vpcmp", 5u) == 0; i += 1u)
    {
        // Such as vpcmpnltub: the test, u if the numbers have no sign, and the width.
        const size_t part = strlen(eq_wide_tests[i]);
        const size_t rest = length > 5u + part ? length - 5u - part : 0u;
        const bool same = strncmp(name + 5, eq_wide_tests[i], part) == 0;
        const char last = name[length - 1u];
        const uint8_t lane = last == 'b' ? 8u : last == 'w' ? 16u : last == 'd' ? 32u : last == 'q' ? 64u : 0u;
        found = same && lane != 0u && (rest == 1u || (rest == 2u && name[length - 2u] == 'u'));
        if (found)
        {
            *out = (EqWideName){ .text = name, .kind = EQ_V_COMPARE, .op = rest == 2u ? EQ_L_UNSIGNED : EQ_L_SIGNED, .lane = lane };
            *test = i;
        }
    }
    for (uint8_t i = 0u; i < 32u && !found && length > 7u && strncmp(name, "vcmp", 4u) == 0; i += 1u)
    {
        // Such as vcmpneq_oqsd: the test, s if it is for one lane or p for all, and the width.
        const size_t part = strlen(eq_float_tests[i]);
        const char lanes = name[length - 2u];
        const char last = name[length - 1u];
        found = length == 6u + part && strncmp(name + 4, eq_float_tests[i], part) == 0 && (lanes == 's' || lanes == 'p') && (last == 's' || last == 'd');
        if (found)
        {
            *out = (EqWideName){ .text = name, .kind = EQ_V_COMPARE_FLOATS, .lane = last == 'd' ? 64u : 32u, .from = lanes == 's' ? 1u : 0u };
            *test = i & 15u;
        }
    }
    return found;
}

// Reads one operand of LENGTH characters, with what is in braces after it. Returns whether all of it is understood.
static bool eq_read_wide_operand(EqWide* w, const char* text, size_t length)
{
    bool ok = w->count < 5u;
    EqOperand* const o = &w->v[ok ? w->count : 4u];
    const char* const brace = (const char*)memchr(text, '{', length);
    const char* const end = text + length;
    for (const char* at = brace; at != NULL && at < end && ok; at = (const char*)memchr(at + 1, '{', (size_t)(end - at) - 1u))
    {
        if (strncmp(at, "{%k", 3u) == 0)
        {
            w->mask = (uint8_t)(at[3] - '0');
        }
        else if (strncmp(at, "{z}", 3u) == 0)
        {
            w->zeroes = true;
        }
        else
        {
            ok = strncmp(at, "{1to", 4u) == 0;
            w->times = (uint8_t)strtoul(at + 4, NULL, 10);
        }
    }
    length = brace != NULL ? (size_t)(brace - text) : length;
    while (length != 0u && text[length - 1u] == ' ')
    {
        length -= 1u;
    }
    const char* const vectors = (const char*)memmem(text, length, ",%", 2u);
    const bool gathers = vectors != NULL && length > (size_t)(vectors - text) + 5u && memcmp(vectors + 3, "mm", 2u) == 0;
    memset(o, 0, sizeof(*o));
    if (length > 4u && text[0] == '%' && text[2] == 'm' && text[3] == 'm')
    {
        o->kind = 'x';
        o->reg = (uint8_t)strtoul(text + 4, NULL, 10);
        o->width = text[1] == 'z' ? 64u : text[1] == 'y' ? 32u : 16u; // in bytes
        ok = ok && o->reg < 32u;
    }
    else if (length == 3u && text[0] == '%' && text[1] == 'k')
    {
        o->kind = 'k';
        o->reg = (uint8_t)(text[2] - '0');
    }
    else if (gathers)
    {
        // The places are in a vector, which the reader for general registers doesn't know.
        char plain[64];
        char* scale = NULL;
        const size_t first = (size_t)(vectors - text);
        w->place_bytes = vectors[2] == 'z' ? 64u : vectors[2] == 'y' ? 32u : 16u;
        w->places = (uint8_t)strtoul(vectors + 5, &scale, 10);
        w->place_scale = scale[0] == ',' ? (scale[1] == '8' ? 3u : scale[1] == '4' ? 2u : scale[1] == '2' ? 1u : 0u) : 0u;
        ok = ok && first + 2u < sizeof(plain);
        snprintf(plain, sizeof(plain), "%.*s)", (int)first, text);
        ok = ok && eq_read_operand(o, plain, strlen(plain));
    }
    else
    {
        ok = ok && eq_read_operand(o, text, length);
    }
    w->count += w->count < 5u ? 1u : 0u;
    return ok;
}

// Reads the instruction IN again, with all of its operands. Returns whether they are understood.
static bool eq_read_wide(EqWide* w, const EqInsn* in)
{
    memset(w, 0, sizeof(*w));
    bool ok = eq_find_wide(in->name, &w->name, &w->test);
    uint32_t depth = 0u;
    const char* start = in->text;
    for (const char* at = in->text; ok && start[0] != '\0'; at += 1)
    {
        depth += *at == '(' ? 1u : 0u;
        depth -= *at == ')' && depth != 0u ? 1u : 0u;
        const bool last = *at == '\0';
        if (last || (*at == ',' && depth == 0u))
        {
            size_t length = (size_t)(at - start);
            while (length != 0u && start[length - 1u] == ' ')
            {
                length -= 1u;
            }
            ok = eq_read_wide_operand(w, start, length);
            start = last ? at : at + 1 + strspn(at + 1, " ");
        }
    }
    w->sse = in->name[0] != 'v' && in->name[0] != 'k';
    if (w->sse && w->count == 2u)
    {
        w->v[2] = w->v[1];
        w->count = 3u;
    }
    for (uint32_t i = 0u; i < w->count; i += 1u)
    {
        const EqOperand* const o = &w->v[i];
        w->v[i].rel = o->kind == 'm' ? in->v[0].rel : o->rel;
        w->bits = o->kind == 'x' && 8u * o->width > w->bits ? 8u * o->width : w->bits;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Lanes
// ---------------------------------------------------------------------------

typedef struct EqVector EqVector;
struct EqVector
{
    EqTerm q[8];
};

// Notes that the bits that F depends on choose something, for the next run's order (eq_word_bits).
static void eq_mark_control(Eq* q, EqBit f)
{
    if (q->marks && f > BUSTER_EQ_TRUE)
    {
        EqWords words = { 0 };
        eq_add_words(q, f, &words);
        for (uint32_t i = 0u; i < words.count; i += 1u)
        {
            q->word_chooses[words.list[i]] = 1u;
        }
    }
}

// The value with the bits BITS, as eq_cat would put it together from single ones.
static EqTerm eq_from_bits(Eq* q, const EqBit* bits, uint32_t width)
{
    const EqTerm one = eq_const(q, 1u, 1u);
    const EqTerm zero = eq_const(q, 0u, 1u);
    EqTerm v = eq_choose(q, bits[0], one, zero);
    for (uint32_t i = 1u; i < width; i += 1u)
    {
        const EqTermNode n = *eq_at(q, v);
        if (n.op == EQ_CONST && bits[i] <= BUSTER_EQ_TRUE)
        {
            v = eq_const(q, (uint64_t)bits[i] << i | n.imm, i + 1u);
        }
        else if (bits[i] == BUSTER_EQ_FALSE)
        {
            v = eq_zext_part(q, v, i + 1u);
        }
        else
        {
            v = eq_term(q, EQ_CAT, i + 1u, eq_choose(q, bits[i], one, zero), v, 0u, 0u, n.flags);
        }
    }
    return v;
}

static EqTerm eq_wide_lane(Eq* q, const EqVector* v, uint32_t lane, uint32_t width)
{
    return eq_ext(q, v->q[lane * width / 64u], lane * width % 64u, width);
}

// The vector of COUNT lanes, with zeros above.
static EqVector eq_join_lanes(Eq* q, const EqTerm* lanes, uint32_t width, uint32_t count)
{
    EqVector out;
    const uint32_t per = 64u / width;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        EqTerm v[8];
        for (uint32_t k = 0u; k < per; k += 1u)
        {
            v[k] = i * per + k < count ? lanes[i * per + k] : eq_const(q, 0u, width);
        }
        out.q[i] = eq_join_parts(q, v, per);
    }
    return out;
}

// How many bits of X are 1: the sum of what its bytes have, so that the counts of its parts add up to the same term.
static EqTerm eq_count_ones(Eq* q, EqTerm x)
{
    const uint32_t width = eq_at(q, x)->width;
    EqTerm total = eq_const(q, 0u, width);
    for (uint32_t at = 0u; at < width; at += 8u)
    {
        EqBit bits[8];
        EqBit sum[8] = { BUSTER_EQ_FALSE };
        memcpy(bits, eq_bits(q, eq_ext(q, x, at, 8u)), sizeof(bits));
        for (uint32_t i = 0u; i < 8u; i += 1u)
        {
            EqBit carry = bits[i];
            for (uint32_t k = 0u; k < 4u; k += 1u)
            {
                const EqBit digit = sum[k];
                sum[k] = eq_xor(q, digit, carry);
                carry = eq_and(q, digit, carry);
            }
        }
        total = eq_add(q, total, eq_zext(q, eq_from_bits(q, sum, 8u), width));
    }
    return total;
}

// X shifted by BY bits as OP says, with zeros or the sign from the width on. Written with its parts, which have their bits already.
static EqTerm eq_shift_by(Eq* q, uint8_t op, EqTerm x, uint64_t by)
{
    const uint32_t width = eq_at(q, x)->width;
    const uint32_t n = (uint32_t)(op == EQ_L_ROL || op == EQ_L_ROR ? by % width : by < width ? by : width);
    EqTerm result = x;
    if (n == width)
    {
        result = op == EQ_L_SAR ? eq_sext(q, eq_ext(q, x, width - 1u, 1u), width) : eq_const(q, 0u, width);
    }
    else if (n != 0u && op == EQ_L_SHL)
    {
        result = eq_cat(q, eq_ext(q, x, 0u, width - n), eq_const(q, 0u, n));
    }
    else if (n != 0u && (op == EQ_L_SHR || op == EQ_L_SAR))
    {
        const EqTerm high = eq_ext(q, x, n, width - n);
        result = op == EQ_L_SHR ? eq_zext(q, high, width) : eq_sext(q, high, width);
    }
    else if (n != 0u)
    {
        const uint32_t low = op == EQ_L_ROL ? width - n : n; // where the lowest bit of the result comes from
        result = eq_cat(q, eq_ext(q, x, 0u, low), eq_ext(q, x, low, width - low));
    }
    return result;
}

// X shifted by the number COUNT, bit by bit of the count.
static EqTerm eq_shift_by_term(Eq* q, uint8_t op, EqTerm x, EqTerm count)
{
    const uint32_t width = eq_at(q, x)->width;
    const uint32_t digits = eq_at(q, count)->width;
    const bool turns = op == EQ_L_ROL || op == EQ_L_ROR;
    EqTerm result = x;
    if (eq_is_const(q, count))
    {
        result = eq_shift_by(q, op, x, eq_at(q, count)->imm);
    }
    else
    {
        EqBit bits[64];
        EqBit all = BUSTER_EQ_FALSE; // the count is the width or more
        memcpy(bits, eq_bits(q, count), digits * sizeof(EqBit));
        for (uint32_t i = 0u; i < digits; i += 1u)
        {
            eq_mark_control(q, bits[i]);
            if ((UINT32_C(1) << (i < 7u ? i : 7u)) < width)
            {
                result = eq_choose(q, bits[i], eq_shift_by(q, op, result, UINT64_C(1) << i), result);
            }
            else if (!turns)
            {
                all = eq_or(q, all, bits[i]);
            }
        }
        result = eq_choose(q, all, eq_shift_by(q, op, x, width), result);
    }
    return result;
}

// Shifts lane X by COUNT, taking EQ_SHL / EQ_SHR / EQ_SAR from equiv_x86.c.
static EqTerm eq_shift_lane_by_term(Eq* q, uint8_t op, EqTerm x, EqTerm count)
{
    const uint8_t lane_op = op == EQ_SHL ? EQ_L_SHL : op == EQ_SHR ? EQ_L_SHR : EQ_L_SAR;
    return eq_shift_by_term(q, lane_op, x, count);
}

// X, a number of twice WIDTH bits with a sign, as the nearest one of WIDTH bits with or without one.
static EqTerm eq_clamp(Eq* q, EqTerm x, uint32_t width, bool is_signed)
{
    const uint32_t wide = eq_at(q, x)->width;
    const EqTerm least = eq_const(q, is_signed ? ~(eq_mask(width) >> 1) : 0u, wide);
    const EqTerm most = eq_const(q, is_signed ? eq_mask(width) >> 1 : eq_mask(width), wide);
    const EqTerm low = eq_choose(q, eq_test(q, EQ_IS_LESS, x, least), least, x);
    return eq_ext(q, eq_choose(q, eq_test(q, EQ_IS_LESS, most, x), most, low), 0u, width);
}

static EqTerm eq_choose_lane(Eq* q, uint32_t what, EqTerm x, EqTerm y, EqTerm yes, EqTerm no)
{
    return eq_choose(q, eq_test(q, what, x, y), yes, no);
}

// The product of the lanes X and Y of 64 bits. AVX2 has none and puts it together from products of 32 bits. So here it is that sum, too.
static EqTerm eq_long_product(Eq* q, EqTerm x, EqTerm y)
{
    const EqTerm low[2] = { eq_zext(q, eq_ext(q, x, 0u, 32u), 64u), eq_zext(q, eq_ext(q, y, 0u, 32u), 64u) };
    const EqTerm high[2] = { eq_zext(q, eq_ext(q, x, 32u, 32u), 64u), eq_zext(q, eq_ext(q, y, 32u, 32u), 64u) };
    const EqTerm cross = eq_add(q, eq_mul(q, low[0], high[1]), eq_mul(q, high[0], low[1]));
    return eq_add(q, eq_mul(q, low[0], low[1]), eq_shift_by(q, EQ_L_SHL, cross, 32u));
}

// What the operation OP makes of the lanes X and Y, or of X alone.
static EqTerm eq_lane_op(Eq* q, uint8_t op, EqTerm x, EqTerm y)
{
    const uint32_t width = eq_at(q, x)->width;
    const uint32_t twice = 2u * width;
    const EqTerm zero = eq_const(q, 0u, width);
    const EqTerm ones = eq_const(q, UINT64_MAX, width);
    const EqTerm early = x < y ? x : y; // so that the lesser of two has one form whichever comes first
    const EqTerm late = x < y ? y : x;
    EqTerm r = x;
    switch (op)
    {
        case EQ_L_ADD: r = eq_add(q, x, y); break;
        case EQ_L_SUB: r = eq_sub(q, x, y); break;
        case EQ_L_AND: r = eq_logic(q, EQ_AND, x, y); break;
        case EQ_L_ANDN: r = eq_logic(q, EQ_AND, eq_invert(q, x), y); break;
        case EQ_L_OR: r = eq_logic(q, EQ_OR, x, y); break;
        case EQ_L_XOR: r = eq_logic(q, EQ_XOR, x, y); break;
        case EQ_L_XNOR: r = eq_invert(q, eq_logic(q, EQ_XOR, x, y)); break;
        case EQ_L_EQUAL: r = eq_choose_lane(q, EQ_IS_EQUAL, x, y, ones, zero); break;
        case EQ_L_GREATER: r = eq_choose_lane(q, EQ_IS_LESS, y, x, ones, zero); break;
        case EQ_L_MIN: r = eq_choose_lane(q, EQ_IS_BELOW, early, late, early, late); break;
        case EQ_L_MAX: r = eq_choose_lane(q, EQ_IS_BELOW, early, late, late, early); break;
        case EQ_L_MIN_SIGNED: r = eq_choose_lane(q, EQ_IS_LESS, early, late, early, late); break;
        case EQ_L_MAX_SIGNED: r = eq_choose_lane(q, EQ_IS_LESS, early, late, late, early); break;
        case EQ_L_MULTIPLY: r = q->lanes && width == 64u ? eq_long_product(q, x, y) : eq_mul(q, x, y); break;
        case EQ_L_MULTIPLY_HIGH: r = eq_ext(q, eq_mul(q, eq_zext(q, x, twice), eq_zext(q, y, twice)), width, width); break;
        case EQ_L_MULTIPLY_HIGH_SIGNED: r = eq_ext(q, eq_mul(q, eq_sext(q, x, twice), eq_sext(q, y, twice)), width, width); break;
        case EQ_L_MULTIPLY_EVEN: r = eq_mul(q, eq_zext(q, eq_ext(q, x, 0u, 32u), 64u), eq_zext(q, eq_ext(q, y, 0u, 32u), 64u)); break;
        case EQ_L_MULTIPLY_EVEN_SIGNED: r = eq_mul(q, eq_sext(q, eq_ext(q, x, 0u, 32u), 64u), eq_sext(q, eq_ext(q, y, 0u, 32u), 64u)); break;
        case EQ_L_AVERAGE: r = eq_ext(q, eq_lin(q, eq_zext(q, x, twice), 1u, eq_zext(q, y, twice), 1u, 1u), 1u, width); break;
        case EQ_L_ADD_CLAMP: r = eq_clamp(q, eq_add(q, eq_zext(q, x, twice), eq_zext(q, y, twice)), width, false); break;
        case EQ_L_ADD_CLAMP_SIGNED: r = eq_clamp(q, eq_add(q, eq_sext(q, x, twice), eq_sext(q, y, twice)), width, true); break;
        case EQ_L_SUB_CLAMP: r = eq_choose_lane(q, EQ_IS_BELOW, x, y, zero, eq_sub(q, x, y)); break;
        case EQ_L_SUB_CLAMP_SIGNED: r = eq_clamp(q, eq_sub(q, eq_sext(q, x, twice), eq_sext(q, y, twice)), width, true); break;
        case EQ_L_ABSOLUTE: r = eq_choose_lane(q, EQ_IS_LESS, x, zero, eq_sub(q, zero, x), x); break;
        case EQ_L_COUNT: r = eq_count_ones(q, x); break;
        case EQ_L_LEADING:
        {
            EqBit bits[64];
            memcpy(bits, eq_bits(q, x), width * sizeof(EqBit));
            r = eq_const(q, width, width);
            for (uint32_t i = 0u; i < width; i += 1u)
            {
                r = eq_choose(q, bits[i], eq_const(q, width - 1u - i, width), r); // the place of the highest bit so far
            }
            break;
        }
        default: break;
    }
    return r;
}

// A bit of the first of two terms' tables: what a function of two bits, whose four values are in TABLE, makes of B and C.
static EqTerm eq_logic_by_table(Eq* q, uint32_t table, EqTerm b, EqTerm c)
{
    const uint32_t width = eq_at(q, b)->width;
    const EqTerm none = eq_const(q, 0u, width);
    EqTerm r = none;
    switch (table > 7u ? 15u - table : table)
    {
        case 1u: r = eq_logic(q, EQ_AND, eq_invert(q, b), eq_invert(q, c)); break;
        case 2u: r = eq_logic(q, EQ_AND, eq_invert(q, b), c); break;
        case 3u: r = eq_invert(q, b); break;
        case 4u: r = eq_logic(q, EQ_AND, b, eq_invert(q, c)); break;
        case 5u: r = eq_invert(q, c); break;
        case 6u: r = eq_logic(q, EQ_XOR, b, c); break;
        case 7u: r = eq_invert(q, eq_logic(q, EQ_AND, b, c)); break;
        default: break;
    }
    return table > 7u ? eq_invert(q, r) : r;
}

// vpternlog: bit 4a + 2b + c of TABLE.
static EqTerm eq_logic3(Eq* q, uint32_t table, EqTerm a, EqTerm b, EqTerm c)
{
    const uint32_t low = table & 15u;
    const uint32_t high = table >> 4 & 15u;
    const EqTerm x = eq_logic_by_table(q, low, b, c);
    const EqTerm y = eq_logic_by_table(q, high, b, c);
    const EqTerm rest = eq_logic(q, EQ_AND, eq_invert(q, a), x);
    return low == high ? x : low == 15u - high ? eq_logic(q, EQ_XOR, a, x) : eq_logic(q, EQ_OR, eq_logic(q, EQ_AND, a, y), rest);
}

// Lane INDEX of the COUNT lanes at TABLE, a power of two. Bits of the index above that don't matter.
static EqTerm eq_pick_lane(Eq* q, const EqTerm* table, uint32_t count, EqTerm index)
{
    EqTerm left[2u * BUSTER_EQ_LANES];
    memcpy(left, table, count * sizeof(EqTerm));
    if (eq_is_const(q, index))
    {
        left[0] = table[eq_at(q, index)->imm & (count - 1u)];
    }
    else
    {
        EqBit bits[64];
        memcpy(bits, eq_bits(q, index), eq_at(q, index)->width * sizeof(EqBit));
        for (uint32_t i = 0u; count != 1u; i += 1u)
        {
            count /= 2u;
            eq_mark_control(q, bits[i]);
            for (uint32_t k = 0u; k < count; k += 1u)
            {
                left[k] = eq_choose(q, bits[i], left[2u * k + 1u], left[2u * k]);
            }
        }
    }
    return left[0];
}

// ---------------------------------------------------------------------------
// Registers and memory
// ---------------------------------------------------------------------------

// What is in *AT, a part of a vector register or a mask register, whose place among all of them is NUMBER. Nothing is known of one that
// the code hasn't written, but it stays what it is.
static EqTerm eq_wide_register(EqRun* run, EqState* s, EqTerm* at, uint32_t number)
{
    if (*at == 0u)
    {
        *at = eq_word(eq_of(run), 64u, EQ_W_CLOBBER, s->version * 512u + number, s->side + 2u, s->side == 0u ? BUSTER_EQ_CLANG_GARBAGE : BUSTER_EQ_OUR_GARBAGE);
    }
    return *at;
}

static EqTerm eq_mask_register(EqRun* run, EqState* s, uint32_t number)
{
    return eq_wide_register(run, s, &s->k[number], 256u + number);
}

// The first COUNT bits of the mask register NUMBER.
static void eq_register_bits(EqRun* run, EqState* s, uint32_t number, uint32_t count, EqBit* out)
{
    Eq* const q = eq_of(run);
    memcpy(out, eq_bits(q, eq_mask_register(run, s, number)), count * sizeof(EqBit));
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        eq_mark_control(q, out[i]);
    }
}

// Which of COUNT lanes the mask register NUMBER of an instruction chooses. All, if that is 0.
static void eq_mask_bits(EqRun* run, EqState* s, uint32_t number, uint32_t count, EqBit* out)
{
    if (number != 0u)
    {
        eq_register_bits(run, s, number, count, out);
    }
    for (uint32_t i = 0u; i < count && number == 0u; i += 1u)
    {
        out[i] = BUSTER_EQ_TRUE;
    }
}

// The BYTES bytes at ADDR, in pieces of at most 8, as the first terms of OUT.
static void eq_load_vector(EqRun* run, EqState* s, EqTerm addr, uint32_t bytes, EqVector* out)
{
    Eq* const q = eq_of(run);
    for (uint32_t at = 0u; at < bytes; at += 8u)
    {
        const uint32_t size = bytes - at < 8u ? bytes - at : 8u;
        out->q[at / 8u] = eq_zext(q, eq_read_memory(run, s, eq_offset(q, addr, at), size), 64u);
    }
}

// Reads COUNT lanes at ADDR, those that CHOOSES says. The others are zero, and their bytes aren't touched.
static void eq_load_lanes(EqRun* run, EqState* s, EqTerm addr, uint32_t width, uint32_t count, const EqBit* chooses, EqTerm* lanes)
{
    Eq* const q = eq_of(run);
    bool all = true;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        all = all && chooses[i] == BUSTER_EQ_TRUE;
    }
    if (all)
    {
        EqVector v;
        eq_load_vector(run, s, addr, count * width / 8u, &v);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            lanes[i] = eq_wide_lane(q, &v, i, width);
        }
    }
    for (uint32_t i = 0u; i < count && !all; i += 1u)
    {
        lanes[i] = eq_const(q, 0u, width);
        if (chooses[i] != BUSTER_EQ_FALSE)
        {
            const EqBit before = eq_only_if(run, chooses[i]);
            lanes[i] = eq_choose(q, chooses[i], eq_read_memory(run, s, eq_offset(q, addr, i * width / 8u), width / 8u), lanes[i]);
            (void)eq_only_if(run, before);
        }
    }
}

// Writes COUNT lanes to ADDR, those that CHOOSES says. The other bytes aren't touched.
static void eq_store_lanes(EqRun* run, EqState* s, EqTerm addr, uint32_t width, uint32_t count, const EqBit* chooses, const EqTerm* lanes)
{
    Eq* const q = eq_of(run);
    bool all = true;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        all = all && chooses[i] == BUSTER_EQ_TRUE;
    }
    const EqVector v = eq_join_lanes(q, lanes, width, count);
    const uint32_t bytes = count * width / 8u;
    for (uint32_t at = 0u; at < bytes && all; at += 8u)
    {
        const uint32_t size = bytes - at < 8u ? bytes - at : 8u;
        eq_write_memory(run, s, eq_offset(q, addr, at), eq_ext(q, v.q[at / 8u], 0u, 8u * size));
    }
    for (uint32_t i = 0u; i < count && !all; i += 1u)
    {
        if (chooses[i] != BUSTER_EQ_FALSE)
        {
            // What stays was there before, which nobody reads.
            const EqTerm at = eq_offset(q, addr, i * width / 8u);
            const EqTerm old = eq_peek_memory(run, s, at, width / 8u);
            const EqBit before = eq_only_if(run, chooses[i]);
            eq_write_memory(run, s, at, eq_choose(q, chooses[i], lanes[i], old));
            (void)eq_only_if(run, before);
        }
    }
}

// The vector operand O, of BITS bits. The rest is zero.
static EqVector eq_wide_value(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w, const EqOperand* o, uint32_t bits)
{
    Eq* const q = eq_of(run);
    EqVector v;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        v.q[i] = eq_const(q, 0u, 64u);
    }
    if (o->kind == 'x')
    {
        for (uint32_t i = 0u; i < bits / 64u; i += 1u)
        {
            v.q[i] = eq_wide_register(run, s, &s->x[o->reg][i], 8u * o->reg + i);
        }
    }
    else if (o->kind == 'm' && w->times != 0u)
    {
        const EqTerm one = eq_read_memory(run, s, eq_operand_address(run, s, in, o), w->name.lane / 8u);
        EqTerm lanes[BUSTER_EQ_LANES];
        for (uint32_t i = 0u; i < bits / w->name.lane; i += 1u)
        {
            lanes[i] = one;
        }
        v = eq_join_lanes(q, lanes, w->name.lane, bits / w->name.lane);
    }
    else if (o->kind == 'm')
    {
        const EqTerm addr = eq_operand_address(run, s, in, o);
        const bool sse_aligned = w->sse && bits == 128u && !(w->name.kind == EQ_V_MOVE && w->name.from == 0u);
        if (sse_aligned)
        {
            eq_check_alignment(run, s, o, addr);
        }
        else if (w->name.kind == EQ_V_MOVE && w->name.from != 0u)
        {
            eq_check_wide_alignment(run, s, o, addr, bits / 8u);
        }
        if (!(bits >= 64u && eq_is_linked_load(run, s, in, o, bits / 8u, v.q)))
        {
            eq_load_vector(run, s, addr, bits / 8u, &v);
        }
    }
    return v;
}

static void eq_split_lanes(Eq* q, const EqVector* v, uint32_t width, uint32_t count, EqTerm* lanes)
{
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        lanes[i] = eq_wide_lane(q, v, i, width);
    }
}

// Puts COUNT lanes into the register TO, where the mask says so, and zeros above them.
static void eq_put_lanes(EqRun* run, EqState* s, const EqWide* w, const EqOperand* to, EqTerm* lanes, uint32_t width, uint32_t count)
{
    Eq* const q = eq_of(run);
    if (w->mask != 0u)
    {
        EqBit chooses[BUSTER_EQ_LANES];
        EqTerm old[BUSTER_EQ_LANES];
        eq_mask_bits(run, s, w->mask, count, chooses);
        const EqVector was = w->zeroes ? (EqVector){ { 0u } } : eq_wide_value(run, s, NULL, w, to, count * width < 128u ? 128u : count * width);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            old[i] = w->zeroes ? eq_const(q, 0u, width) : eq_wide_lane(q, &was, i, width);
            lanes[i] = eq_choose(q, chooses[i], lanes[i], old[i]);
        }
    }
    const EqVector v = eq_join_lanes(q, lanes, width, count);
    memcpy(s->x[to->reg], v.q, w->sse ? 2u * sizeof(v.q[0]) : sizeof(v.q));
}

static void eq_put_vector(EqRun* run, EqState* s, const EqWide* w, const EqOperand* to, const EqVector* v, uint32_t bits)
{
    if (w->mask == 0u)
    {
        memcpy(s->x[to->reg], v->q, w->sse ? 2u * sizeof(v->q[0]) : sizeof(v->q));
    }
    else
    {
        EqTerm lanes[BUSTER_EQ_LANES];
        eq_split_lanes(eq_of(run), v, w->name.lane, bits / w->name.lane, lanes);
        eq_put_lanes(run, s, w, to, lanes, w->name.lane, bits / w->name.lane);
    }
}

// Puts COUNT bits into the mask register TO, with zeros above, and where the instruction has a mask, zeros elsewhere.
static void eq_put_mask(EqRun* run, EqState* s, const EqWide* w, const EqOperand* to, EqBit* bits, uint32_t count)
{
    Eq* const q = eq_of(run);
    if (w->mask != 0u)
    {
        EqBit chooses[BUSTER_EQ_LANES];
        eq_mask_bits(run, s, w->mask, count, chooses);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            bits[i] = eq_and(q, bits[i], chooses[i]);
        }
    }
    s->k[to->reg] = eq_zext(q, eq_from_bits(q, bits, count), 64u);
}

// ---------------------------------------------------------------------------
// Instructions
// ---------------------------------------------------------------------------

static void eq_wide_move(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const EqOperand* const from = &w->v[0];
    const EqOperand* const to = &w->v[w->count - 1u];
    const uint32_t width = w->name.lane;
    const uint32_t count = w->bits / width;
    EqBit chooses[BUSTER_EQ_LANES];
    EqTerm lanes[BUSTER_EQ_LANES];
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        chooses[i] = BUSTER_EQ_TRUE;
    }
    if (w->mask != 0u)
    {
        eq_mask_bits(run, s, w->mask, count, chooses);
    }
    if (to->kind == 'm')
    {
        const EqVector v = eq_wide_value(run, s, in, w, from, w->bits);
        const EqTerm addr = eq_operand_address(run, s, in, to);
        if (w->name.from != 0u)
        {
            eq_check_wide_alignment(run, s, to, addr, w->bits / 8u);
        }
        eq_split_lanes(q, &v, width, count, lanes);
        eq_store_lanes(run, s, addr, width, count, chooses, lanes);
    }
    else if (from->kind == 'm' && w->mask != 0u)
    {
        const EqTerm addr = eq_operand_address(run, s, in, from);
        if (w->name.from != 0u)
        {
            eq_check_wide_alignment(run, s, from, addr, w->bits / 8u);
        }
        eq_load_lanes(run, s, addr, width, count, chooses, lanes);
        eq_put_lanes(run, s, w, to, lanes, width, count);
    }
    else
    {
        const EqVector v = eq_wide_value(run, s, in, w, from, w->bits);
        eq_put_vector(run, s, w, to, &v, w->bits);
    }
}

// Those that move a part of 128 bits.
static void eq_wide_part_move(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const EqOperand* const from = &w->v[0];
    const EqOperand* const to = &w->v[w->count - 1u];
    const uint32_t width = w->name.lane;
    const EqTerm zero = eq_const(q, 0u, 64u);
    EqVector v = { { zero, zero, zero, zero, zero, zero, zero, zero } };
    if (to->kind != 'x')
    {
        const EqVector have = eq_wide_value(run, s, in, w, from, 128u);
        eq_put(run, s, in, to, eq_ext(q, have.q[w->name.from], 0u, width));
    }
    else if (w->name.kind == EQ_V_HALF)
    {
        v = eq_wide_value(run, s, in, w, &w->v[1], 128u);
        v.q[w->name.from] = eq_value(run, s, in, from, 64u);
    }
    else
    {
        const EqVector have = from->kind == 'x' ? eq_wide_value(run, s, in, w, from, 128u) : v;
        const EqTerm low = from->kind == 'x' ? eq_ext(q, have.q[0], 0u, width) : eq_value(run, s, in, from, width);
        if (w->name.kind == EQ_V_SCALAR && from->kind == 'x')
        {
            v = eq_wide_value(run, s, in, w, &w->v[1], 128u);
        }
        v.q[0] = width == 64u ? low : eq_cat(q, eq_ext(q, v.q[0], 32u, 32u), low);
    }
    if (to->kind == 'x')
    {
        memcpy(s->x[to->reg], v.q, sizeof(v.q));
    }
}

// Whether lane I of a comparison of A and B says yes.
static EqBit eq_wide_test(Eq* q, const EqWide* w, EqTerm a, EqTerm b)
{
    const uint32_t less = w->name.op == EQ_L_UNSIGNED ? EQ_IS_BELOW : EQ_IS_LESS;
    const uint32_t what = w->test & 3u;
    const EqBit yes = what == 0u ? eq_test(q, EQ_IS_EQUAL, a, b) : what == 1u ? eq_test(q, less, a, b) : what == 2u ? eq_not(eq_test(q, less, b, a)) : BUSTER_EQ_FALSE;
    return (w->test & 4u) != 0u ? eq_not(yes) : yes;
}

// Whether the comparison TEST holds for the floating-point numbers A and B.
static EqBit eq_wide_float_test(Eq* q, uint32_t test, EqTerm a, EqTerm b)
{
    // The number is greater if none of the others holds.
    const uint32_t answers = eq_float_answers[test];
    const uint32_t others = (answers & 4u) != 0u ? answers ^ 15u : answers;
    EqBit yes = (others & 1u) != 0u ? eq_float_test(q, a, b, 1u) : BUSTER_EQ_FALSE;
    yes = (others & 2u) != 0u ? eq_or(q, yes, eq_float_test(q, a, b, 2u)) : yes;
    yes = (others & 8u) != 0u ? eq_or(q, yes, eq_float_test(q, a, b, 0u)) : yes;
    return (answers & 4u) != 0u ? eq_not(yes) : yes;
}

// vcmpps and the like. Those for one lane leave the others of the first vector in a vector, and none in a mask.
static void eq_wide_compare_floats(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t width = w->name.lane;
    const bool one = w->name.from != 0u;
    const uint32_t count = w->bits / width;
    const EqOperand* const to = &w->v[2];
    const EqVector b = eq_wide_value(run, s, in, w, &w->v[0], one && w->v[0].kind == 'm' ? width : w->bits);
    const EqVector a = eq_wide_value(run, s, in, w, &w->v[1], w->bits);
    EqTerm lanes[BUSTER_EQ_LANES];
    EqBit bits[BUSTER_EQ_LANES];
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const EqTerm x = eq_wide_lane(q, &a, i, width);
        const bool counts = !one || i == 0u;
        bits[i] = counts ? eq_wide_float_test(q, w->test, x, eq_wide_lane(q, &b, i, width)) : BUSTER_EQ_FALSE;
        lanes[i] = counts ? eq_choose(q, bits[i], eq_const(q, UINT64_MAX, width), eq_const(q, 0u, width)) : x;
    }
    if (to->kind == 'k')
    {
        eq_put_mask(run, s, w, to, bits, one ? 1u : count);
    }
    else
    {
        eq_put_lanes(run, s, w, to, lanes, width, count);
    }
}

// Each lane of the result comes from the same lane of one to three vectors.
static void eq_wide_lanes(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t width = w->name.lane;
    const uint32_t count = w->bits / width;
    const uint32_t kind = w->name.kind;
    const EqOperand* const to = &w->v[w->count - 1u];
    const bool table = kind == EQ_V_LOGIC3;
    const bool counts = kind == EQ_V_SHIFT_PAIR && w->name.from == 0u; // its result is an operand, too
    const uint32_t at = table || kind == EQ_V_BLEND_TOP || kind == EQ_V_BLEND_BY || (kind == EQ_V_SHIFT_PAIR && !counts) ? 1u : 0u; // where the two are
    const EqVector b = eq_wide_value(run, s, in, w, &w->v[at], w->bits);
    const EqVector a = kind == EQ_V_ONE ? b : eq_wide_value(run, s, in, w, &w->v[at + 1u], w->bits);
    EqVector third = b;
    if (table || counts || kind == EQ_V_BLEND_TOP)
    {
        third = eq_wide_value(run, s, in, w, &w->v[table ? 3u : counts ? 2u : 0u], w->bits);
    }
    const uint64_t imm = (uint64_t)w->v[0].value;
    EqTerm lanes[BUSTER_EQ_LANES];
    EqBit bits[BUSTER_EQ_LANES];
    if (kind == EQ_V_BLEND)
    {
        eq_mask_bits(run, s, w->mask, count, bits);
    }
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const EqTerm x = eq_wide_lane(q, &a, i, width);
        const EqTerm y = eq_wide_lane(q, &b, i, width);
        switch (kind)
        {
            case EQ_V_ZIP: lanes[i] = eq_lane_op(q, w->name.op, x, y); break;
            case EQ_V_ONE: lanes[i] = eq_lane_op(q, w->name.op, y, 0u); break;
            case EQ_V_SHIFT_EACH: lanes[i] = eq_shift_by_term(q, w->name.op, x, y); break;
            case EQ_V_COMPARE: bits[i] = eq_wide_test(q, w, x, y); break;
            case EQ_V_TEST: bits[i] = eq_is_zero(q, eq_logic(q, EQ_AND, x, y)) ^ (w->name.op == EQ_L_EQUAL ? 0u : 1u); break;
            // Its operands are c, b and then a, which the result replaces.
            // With an immediate X goes on in Y, and with a count for each lane, Y, the result's lane goes on in X.
            case EQ_V_SHIFT_PAIR:
            {
                const EqTerm count = eq_logic(q, EQ_AND, counts ? eq_ext(q, y, 0u, 8u) : eq_const(q, imm, 8u), eq_const(q, width - 1u, 8u));
                const EqTerm back = eq_sub(q, eq_const(q, width, 8u), count); // the width if nothing is shifted
                const EqTerm stays = eq_shift_by_term(q, w->name.op, counts ? eq_wide_lane(q, &third, i, width) : x, count);
                lanes[i] = eq_logic(q, EQ_OR, stays, eq_shift_by_term(q, w->name.op == EQ_L_SHL ? EQ_L_SHR : EQ_L_SHL, counts ? x : y, back));
                break;
            }
            case EQ_V_LOGIC3: lanes[i] = eq_logic3(q, (uint32_t)imm, eq_wide_lane(q, &third, i, width), x, y); break;
            case EQ_V_BLEND: lanes[i] = eq_choose(q, bits[i], y, w->zeroes ? eq_const(q, 0u, width) : x); break;
            case EQ_V_BLEND_TOP:
            {
                const EqBit top = eq_bits(q, eq_ext(q, eq_wide_lane(q, &third, i, width), width - 1u, 1u))[0];
                eq_mark_control(q, top);
                lanes[i] = eq_choose(q, top, y, x);
                break;
            }
            default: lanes[i] = (imm >> (i % 8u) & 1u) != 0u ? y : x; break;
        }
    }
    if (kind == EQ_V_COMPARE || kind == EQ_V_TEST)
    {
        eq_put_mask(run, s, w, to, bits, count);
    }
    else if (kind == EQ_V_ZIP && to->kind == 'k')
    {
        // vpcmpeq or vpcmpgt with a mask for its result.
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            bits[i] = eq_bits(q, eq_ext(q, lanes[i], 0u, 1u))[0];
        }
        eq_put_mask(run, s, w, to, bits, count);
    }
    else
    {
        EqWide plain = *w;
        plain.mask = kind == EQ_V_BLEND ? 0u : w->mask;
        eq_put_lanes(run, s, &plain, to, lanes, width, count);
    }
}

static void eq_wide_shift(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t width = w->name.lane;
    const uint32_t bits = w->bits;
    const uint32_t count = bits / width;
    const EqOperand* const by = &w->v[0];
    const EqVector x = eq_wide_value(run, s, in, w, &w->v[1], bits);
    const EqTerm n = by->kind == 'i' ? eq_const(q, (uint64_t)by->value & 0xFFu, 64u) : eq_wide_value(run, s, in, w, by, 128u).q[0];
    EqTerm lanes[BUSTER_EQ_LANES];
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        if (w->name.kind == EQ_V_SHIFT)
        {
            lanes[i] = eq_shift_by_term(q, w->name.op, eq_wide_lane(q, &x, i, width), n);
        }
        else
        {
            const uint64_t at = w->name.op == EQ_L_SHR ? (i & 15u) + (uint64_t)by->value : (i & 15u) - (uint64_t)by->value;
            lanes[i] = at < 16u ? eq_wide_lane(q, &x, (i & ~15u) + (uint32_t)at, 8u) : eq_const(q, 0u, 8u);
        }
    }
    eq_put_lanes(run, s, w, &w->v[w->count - 1u], lanes, width, count);
}

// Whole blocks of FROM bytes: again and again, out of a vector or into one.
static void eq_wide_blocks(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t size = w->name.from;
    const EqOperand* const to = &w->v[w->count - 1u];
    if (w->name.kind == EQ_V_SPREAD)
    {
        const EqOperand* const from = &w->v[0];
        EqVector one = { { 0u } };
        if (size > 8u)
        {
            one = eq_wide_value(run, s, in, w, from, 8u * size);
        }
        else
        {
            one.q[0] = from->kind == 'x' ? eq_wide_value(run, s, in, w, from, 128u).q[0] : eq_value(run, s, in, from, 8u * size);
        }
        EqTerm lanes[BUSTER_EQ_LANES];
        const uint32_t width = w->name.lane;
        for (uint32_t i = 0u; i < w->bits / width; i += 1u)
        {
            lanes[i] = eq_wide_lane(q, &one, i % (8u * size / width), width);
        }
        eq_put_lanes(run, s, w, to, lanes, width, w->bits / width);
    }
    else
    {
        const bool out = w->name.kind == EQ_V_PART;
        const EqVector whole = eq_wide_value(run, s, in, w, &w->v[out ? 1u : 2u], w->bits);
        const uint32_t block = (uint32_t)w->v[0].value & (w->bits / 8u / size - 1u);
        EqVector v = whole;
        const EqVector part = out ? whole : eq_wide_value(run, s, in, w, &w->v[1], 8u * size);
        for (uint32_t i = 0u; i < 8u; i += 1u)
        {
            const bool there = i / (size / 8u) == block;
            v.q[i] = out ? (i < size / 8u ? whole.q[block * (size / 8u) + i] : eq_const(q, 0u, 64u)) : there ? part.q[i % (size / 8u)] : whole.q[i];
        }
        if (to->kind == 'm')
        {
            EqTerm lanes[BUSTER_EQ_LANES];
            EqBit chooses[BUSTER_EQ_LANES];
            const uint32_t count = 8u * size / w->name.lane;
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                chooses[i] = BUSTER_EQ_TRUE;
            }
            if (w->mask != 0u)
            {
                eq_mask_bits(run, s, w->mask, count, chooses);
            }
            eq_split_lanes(q, &v, w->name.lane, count, lanes);
            eq_store_lanes(run, s, eq_operand_address(run, s, in, to), w->name.lane, count, chooses, lanes);
        }
        else
        {
            eq_put_vector(run, s, w, to, &v, out ? 8u * size : w->bits);
        }
    }
}

// Where lane I of the result comes from: a lane of A, or from COUNT on of B.
static uint32_t eq_wide_source(const EqWide* w, uint32_t i, uint32_t count)
{
    const uint32_t width = w->name.lane;
    const uint32_t per = 128u / width; // lanes in a block
    const uint32_t imm = (uint32_t)w->v[0].value;
    const uint32_t block = i / per * per;
    const uint32_t in_block = i % per;
    uint32_t from = i;
    switch (w->name.op)
    {
        case EQ_L_QUARTERS: from = block + (imm >> (2u * in_block) & 3u); break;
        case EQ_L_LOW_WORDS: from = in_block < 4u ? block + (imm >> (2u * in_block) & 3u) : i; break;
        case EQ_L_HIGH_WORDS: from = in_block >= 4u ? block + 4u + (imm >> (2u * (in_block - 4u)) & 3u) : i; break;
        case EQ_L_ACROSS: from = i / 4u * 4u + (imm >> (2u * (i % 4u)) & 3u); break;
        case EQ_L_TWO: from = (in_block < per / 2u ? 0u : count) + block + (width == 32u ? imm >> (2u * in_block) & 3u : imm >> i & 1u); break;
        case EQ_L_BLOCKS:
        {
            const uint32_t blocks = count / per;
            const uint32_t which = blocks == 4u ? imm >> (2u * (i / per)) & 3u : imm >> (i / per) & 1u;
            from = (i < count / 2u ? 0u : count) + which * per + in_block;
            break;
        }
        default: from = (imm >> (4u * (i / per)) & 1u) * per + (imm >> (4u * (i / per) + 1u) & 1u) * count + in_block; break;
    }
    return from;
}

// Lanes from other places, which an immediate, an index or the instruction itself says.
static void eq_wide_permute(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t kind = w->name.kind;
    const uint32_t width = w->name.lane;
    const uint32_t count = w->bits / width;
    const uint32_t per = 128u / width;
    const EqOperand* const to = &w->v[w->count - 1u];
    const uint32_t imm = (uint32_t)w->v[0].value;
    const bool by = w->v[0].kind == 'i'; // the sources come after an immediate
    const EqVector first = eq_wide_value(run, s, in, w, &w->v[by ? 1u : 0u], w->bits);
    const EqVector second = w->count > (by ? 3u : 2u) || kind == EQ_V_PICK2 ? eq_wide_value(run, s, in, w, &w->v[by ? 2u : 1u], w->bits) : first;
    EqTerm x[2u * BUSTER_EQ_LANES];
    EqTerm lanes[BUSTER_EQ_LANES];
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        x[i] = eq_wide_lane(q, &second, i, width);
        x[count + i] = eq_wide_lane(q, &first, i, width);
    }
    if (kind == EQ_V_PICK2)
    {
        // vpermt2 replaces the first table, vpermi2 the index.
        const EqVector third = eq_wide_value(run, s, in, w, to, w->bits);
        const EqVector* const table = w->name.op != 0u ? &third : &second;
        const EqVector* const index = w->name.op != 0u ? &second : &third;
        eq_split_lanes(q, table, width, count, x);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            lanes[i] = eq_pick_lane(q, x, 2u * count, eq_wide_lane(q, index, i, width));
        }
    }
    else if (kind == EQ_V_PICK && !by)
    {
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            lanes[i] = eq_pick_lane(q, x + count, count, eq_wide_lane(q, &second, i, width));
        }
    }
    else if (kind == EQ_V_SHUFFLE)
    {
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const EqTerm index = eq_wide_lane(q, &first, i, 8u);
            const EqBit none = eq_bits(q, eq_ext(q, index, 7u, 1u))[0];
            eq_mark_control(q, none);
            lanes[i] = eq_choose(q, none, eq_const(q, 0u, 8u), eq_pick_lane(q, x + i / 16u * 16u, 16u, index));
        }
    }
    else
    {
        EqWide what = *w;
        what.name.op = kind == EQ_V_PICK ? EQ_L_ACROSS : w->name.op;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const uint32_t half = kind == EQ_V_UNPACK ? w->name.op * per / 2u : 0u;
            const uint32_t block = i / per * per;
            const uint32_t place = (kind == EQ_V_ALIGN && w->name.op != 0u ? i % 16u : i) + imm;
            uint32_t from;
            bool none = false;
            if (kind == EQ_V_UNPACK)
            {
                from = ((i & 1u) == 0u ? 0u : count) + block + half + i % per / 2u;
            }
            else if (kind == EQ_V_ALIGN && w->name.op != 0u)
            {
                // The immediate counts from the first operand's block on.
                from = place < 16u ? count + block + place : block + place - 16u;
                none = place >= 32u;
            }
            else if (kind == EQ_V_ALIGN)
            {
                const uint32_t at = i + (imm & (count - 1u));
                from = at < count ? count + at : at - count;
            }
            else
            {
                from = eq_wide_source(&what, i, count);
                none = w->name.op == EQ_L_HALVES && (imm >> (4u * (i / per)) & 8u) != 0u;
                from = w->count == 3u ? from % count + count : from; // one source, which is the first operand
            }
            lanes[i] = none ? eq_const(q, 0u, width) : x[from];
        }
    }
    eq_put_lanes(run, s, w, to, lanes, width, count);
}

// Lanes of another width.
static void eq_wide_convert(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t kind = w->name.kind;
    const uint32_t width = w->name.lane;
    const uint32_t from = 8u * w->name.from;
    const EqOperand* const to = &w->v[w->count - 1u];
    const bool is_signed = w->name.op == EQ_L_SIGNED;
    EqTerm lanes[BUSTER_EQ_LANES];
    if (kind == EQ_V_WIDEN)
    {
        const uint32_t count = w->bits / width;
        const uint32_t need = count * from;
        const EqVector x = eq_wide_value(run, s, in, w, &w->v[0], w->v[0].kind == 'x' && need < 128u ? 128u : need);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const EqTerm lane = eq_wide_lane(q, &x, i, from);
            lanes[i] = is_signed ? eq_sext(q, lane, width) : eq_zext(q, lane, width);
        }
        eq_put_lanes(run, s, w, to, lanes, width, count);
    }
    else if (kind == EQ_V_NARROW)
    {
        const uint32_t count = w->bits / from;
        const EqVector x = eq_wide_value(run, s, in, w, &w->v[0], w->bits);
        EqBit chooses[BUSTER_EQ_LANES];
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            lanes[i] = eq_ext(q, eq_wide_lane(q, &x, i, from), 0u, width);
            chooses[i] = BUSTER_EQ_TRUE;
        }
        if (to->kind == 'm')
        {
            if (w->mask != 0u)
            {
                eq_mask_bits(run, s, w->mask, count, chooses);
            }
            eq_store_lanes(run, s, eq_operand_address(run, s, in, to), width, count, chooses, lanes);
        }
        else
        {
            eq_put_lanes(run, s, w, to, lanes, width, count);
        }
    }
    else
    {
        // Two vectors into one, block by block: first the lanes of the second operand.
        const uint32_t count = w->bits / width;
        const uint32_t half = 64u / width;
        const EqVector b = eq_wide_value(run, s, in, w, &w->v[0], w->bits);
        const EqVector a = eq_wide_value(run, s, in, w, &w->v[1], w->bits);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const uint32_t block = i / (2u * half);
            const uint32_t at = i % (2u * half);
            const EqTerm x = eq_wide_lane(q, at < half ? &a : &b, block * half + at % half, from);
            lanes[i] = eq_clamp(q, x, width, is_signed);
        }
        eq_put_lanes(run, s, w, to, lanes, width, count);
    }
}

// The lanes of the mask one after the other, or back from there.
static void eq_wide_squeeze(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t width = w->name.lane;
    const uint32_t count = w->bits / width;
    const EqOperand* const from = &w->v[0];
    const EqOperand* const to = &w->v[1];
    const bool in_order = w->name.kind == EQ_V_SQUEEZE;
    EqBit chooses[BUSTER_EQ_LANES];
    EqTerm x[BUSTER_EQ_LANES];
    EqTerm lanes[BUSTER_EQ_LANES];
    EqBit counts[BUSTER_EQ_LANES + 1u] = { BUSTER_EQ_TRUE }; // whether so many lanes before this one are chosen
    EqBit enough[BUSTER_EQ_LANES];                           // whether more than I are, in all
    const EqTerm zero = eq_const(q, 0u, width);
    eq_mask_bits(run, s, w->mask, count, chooses);
    const EqVector v = eq_wide_value(run, s, in, w, from, w->bits);
    const EqVector was = to->kind == 'x' && !w->zeroes ? eq_wide_value(run, s, in, w, to, w->bits) : v;
    eq_split_lanes(q, &v, width, count, x);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        lanes[i] = to->kind != 'x' || w->zeroes ? zero : eq_wide_lane(q, &was, i, width);
    }
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        EqTerm expanded = lanes[i];
        for (uint32_t k = 0u; k <= i; k += 1u)
        {
            // Lane I goes to place K, or comes from there.
            const EqBit here = eq_and(q, chooses[i], counts[k]);
            lanes[k] = in_order ? eq_choose(q, here, x[i], lanes[k]) : lanes[k];
            expanded = in_order ? expanded : eq_choose(q, here, x[k], expanded);
        }
        lanes[i] = in_order ? lanes[i] : expanded;
        for (uint32_t k = i + 2u; k-- != 0u;)
        {
            counts[k] = eq_ite(q, chooses[i], k != 0u ? counts[k - 1u] : BUSTER_EQ_FALSE, k <= i ? counts[k] : BUSTER_EQ_FALSE);
        }
    }
    EqBit rest = BUSTER_EQ_TRUE;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        rest = eq_and(q, rest, eq_not(counts[i]));
        enough[i] = rest;
    }
    if (to->kind == 'm')
    {
        eq_store_lanes(run, s, eq_operand_address(run, s, in, to), width, count, enough, lanes);
    }
    else
    {
        EqWide plain = *w;
        plain.mask = 0u;
        eq_put_lanes(run, s, &plain, to, lanes, width, count);
    }
}

// Between vectors and masks or general registers.
static void eq_wide_bits(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t kind = w->name.kind;
    const uint32_t width = w->name.lane;
    const EqOperand* const to = &w->v[w->count - 1u];
    EqTerm lanes[BUSTER_EQ_LANES];
    EqBit bits[BUSTER_EQ_LANES];
    if (kind == EQ_V_FROM_MASK)
    {
        const uint32_t count = w->bits / width;
        eq_register_bits(run, s, w->v[0].reg, count, bits);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            lanes[i] = eq_choose(q, bits[i], eq_const(q, UINT64_MAX, width), eq_const(q, 0u, width));
        }
        eq_put_lanes(run, s, w, to, lanes, width, count);
    }
    else if (kind == EQ_V_TO_MASK || kind == EQ_V_TO_GENERAL)
    {
        const uint32_t count = w->bits / width;
        const EqVector x = eq_wide_value(run, s, in, w, &w->v[0], w->bits);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            bits[i] = eq_bits(q, eq_ext(q, eq_wide_lane(q, &x, i, width), width - 1u, 1u))[0];
        }
        if (kind == EQ_V_TO_MASK)
        {
            eq_put_mask(run, s, w, to, bits, count);
        }
        else
        {
            eq_put(run, s, in, to, eq_zext(q, eq_from_bits(q, bits, count), to->width));
        }
    }
    else if (kind == EQ_V_LANE_OUT)
    {
        const EqVector x = eq_wide_value(run, s, in, w, &w->v[1], 128u);
        const EqTerm lane = eq_wide_lane(q, &x, (uint32_t)w->v[0].value & (128u / width - 1u), width);
        eq_put(run, s, in, to, to->kind == 'm' ? lane : eq_zext(q, lane, width == 64u ? 64u : 32u));
    }
    else
    {
        const EqVector x = eq_wide_value(run, s, in, w, &w->v[2], 128u);
        eq_split_lanes(q, &x, width, 128u / width, lanes);
        lanes[(uint32_t)w->v[0].value & (128u / width - 1u)] = eq_value(run, s, in, &w->v[1], width);
        eq_put_lanes(run, s, w, to, lanes, width, 128u / width);
    }
}

// Sums of products or of distances.
static void eq_wide_products(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t width = w->name.lane;
    const uint32_t from = 8u * w->name.from;
    const uint32_t per = width / from;
    const EqVector b = eq_wide_value(run, s, in, w, &w->v[0], w->bits);
    const EqVector a = eq_wide_value(run, s, in, w, &w->v[1], w->bits);
    EqTerm lanes[BUSTER_EQ_LANES];
    for (uint32_t i = 0u; i < w->bits / width; i += 1u)
    {
        EqTerm sum = eq_const(q, 0u, w->name.op == EQ_L_DISTANCE ? 16u : 32u);
        for (uint32_t k = 0u; k < per; k += 1u)
        {
            const EqTerm x = eq_wide_lane(q, &a, i * per + k, from);
            const EqTerm y = eq_wide_lane(q, &b, i * per + k, from);
            EqTerm part;
            if (w->name.op == EQ_L_DISTANCE)
            {
                part = eq_zext(q, eq_choose_lane(q, EQ_IS_BELOW, x, y, eq_sub(q, y, x), eq_sub(q, x, y)), 16u);
            }
            else
            {
                part = eq_mul(q, w->name.op == EQ_L_BYTES ? eq_zext(q, x, 32u) : eq_sext(q, x, 32u), eq_sext(q, y, 32u));
            }
            sum = eq_add(q, sum, part);
        }
        lanes[i] = w->name.op == EQ_L_BYTES ? eq_clamp(q, sum, 16u, true) : w->name.op == EQ_L_WORDS ? sum : eq_zext(q, sum, 64u);
    }
    eq_put_lanes(run, s, w, &w->v[w->count - 1u], lanes, width, w->bits / width);
}

// Lanes from places in memory that a vector has.
static void eq_wide_gather(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t width = w->name.lane;
    const uint32_t wide = 8u * w->name.from;
    const bool top = w->v[0].kind == 'x'; // AVX2's has the mask in a vector
    const EqOperand* const to = &w->v[w->count - 1u];
    const EqOperand* const place = &w->v[top ? 1u : 0u];
    const EqOperand at = { .kind = 'x', .reg = w->places, .width = w->place_bytes };
    const uint32_t fit = 8u * w->place_bytes / wide;
    const uint32_t count = fit < 8u * to->width / width ? fit : 8u * to->width / width;
    const EqTerm base = eq_operand_address(run, s, in, place);
    const EqVector index = eq_wide_value(run, s, in, w, &at, 8u * w->place_bytes);
    const EqVector was = eq_wide_value(run, s, in, w, to, 8u * to->width);
    EqBit chooses[BUSTER_EQ_LANES];
    EqTerm lanes[BUSTER_EQ_LANES];
    if (top)
    {
        const EqVector mask = eq_wide_value(run, s, in, w, &w->v[0], 8u * w->v[0].width);
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            chooses[i] = eq_bits(q, eq_ext(q, eq_wide_lane(q, &mask, i, width), width - 1u, 1u))[0];
        }
    }
    else
    {
        eq_mask_bits(run, s, w->mask, count, chooses);
    }
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const EqTerm n = eq_sext(q, eq_wide_lane(q, &index, i, wide), 64u);
        const EqTerm addr = eq_lin(q, n, UINT64_C(1) << w->place_scale, base, 1u, 0u);
        lanes[i] = eq_wide_lane(q, &was, i, width);
        if (chooses[i] != BUSTER_EQ_FALSE)
        {
            const EqBit before = eq_only_if(run, chooses[i]);
            lanes[i] = eq_choose(q, chooses[i], eq_read_memory(run, s, addr, width / 8u), lanes[i]);
            (void)eq_only_if(run, before);
        }
    }
    const EqVector v = eq_join_lanes(q, lanes, width, count);
    memcpy(s->x[to->reg], v.q, sizeof(v.q));
    for (uint32_t i = 0u; i < 8u && top; i += 1u)
    {
        s->x[w->v[0].reg][i] = eq_const(q, 0u, 64u);
    }
    s->k[w->mask] = top ? s->k[w->mask] : eq_const(q, 0u, 64u);
}

// Functions of whole blocks that only their names tell apart, and that of vgf2p8affineqb, which is a product of bits.
static void eq_wide_functions(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const bool by = w->v[0].kind == 'i';
    const uint64_t imm = by ? (uint64_t)w->v[0].value : 0u;
    const EqVector b = eq_wide_value(run, s, in, w, &w->v[by ? 1u : 0u], w->bits);
    const EqVector a = eq_wide_value(run, s, in, w, &w->v[by ? 2u : 1u], w->bits);
    EqVector v = a;
    for (uint32_t i = 0u; i < w->bits / 64u; i += 1u)
    {
        const uint32_t block = i & ~1u;
        if (w->name.kind == EQ_V_AFFINE)
        {
            EqBit x[64];
            EqBit m[64];
            EqBit r[64];
            memcpy(x, eq_bits(q, a.q[i]), sizeof(x));
            memcpy(m, eq_bits(q, b.q[i]), sizeof(m));
            for (uint32_t k = 0u; k < 64u; k += 1u)
            {
                EqBit sum = (EqBit)(imm >> (k % 8u) & 1u);
                for (uint32_t j = 0u; j < 8u; j += 1u)
                {
                    sum = eq_xor(q, sum, eq_and(q, m[8u * (7u - k % 8u) + j], x[k / 8u * 8u + j]));
                }
                r[k] = sum;
            }
            v.q[i] = eq_from_bits(q, r, 64u);
        }
        else if (w->name.op == EQ_L_MULTIPLY_BITS)
        {
            const EqTerm x = a.q[block + (uint32_t)(imm & 1u)];
            const EqTerm y = b.q[block + (uint32_t)(imm >> 4 & 1u)];
            v.q[i] = eq_func(q, 64u, BUSTER_EQ_N_BLOCK + 8u * w->name.op + (i & 1u), x < y ? x : y, x < y ? y : x, 0u);
        }
        else
        {
            // All four add the key last, so the function is one of 128 bits.
            v.q[i] = eq_logic(q, EQ_XOR, eq_func(q, 64u, BUSTER_EQ_N_BLOCK + 8u * w->name.op + (i & 1u), a.q[block], a.q[block + 1u], 0u), b.q[i]);
        }
    }
    eq_put_vector(run, s, w, &w->v[w->count - 1u], &v, w->bits);
}

static void eq_wide_conflict(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t width = w->name.lane;
    const uint32_t count = w->bits / width;
    const EqVector x = eq_wide_value(run, s, in, w, &w->v[0], w->bits);
    EqTerm lanes[BUSTER_EQ_LANES];
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        EqBit bits[64];
        for (uint32_t k = 0u; k < width; k += 1u)
        {
            bits[k] = k < i ? eq_test(q, EQ_IS_EQUAL, eq_wide_lane(q, &x, k, width), eq_wide_lane(q, &x, i, width)) : BUSTER_EQ_FALSE;
        }
        lanes[i] = eq_from_bits(q, bits, width);
    }
    eq_put_lanes(run, s, w, &w->v[1], lanes, width, count);
}

// vpmaskmov: the top bit of each lane of a vector says which lanes of memory count.
static void eq_wide_masked_move(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t width = w->name.lane;
    const uint32_t count = w->bits / width;
    const EqOperand* const to = &w->v[2];
    const EqVector mask = eq_wide_value(run, s, in, w, &w->v[1], w->bits);
    EqBit chooses[BUSTER_EQ_LANES];
    EqTerm lanes[BUSTER_EQ_LANES];
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        chooses[i] = eq_bits(q, eq_ext(q, eq_wide_lane(q, &mask, i, width), width - 1u, 1u))[0];
        eq_mark_control(q, chooses[i]);
    }
    if (to->kind == 'm')
    {
        const EqVector x = eq_wide_value(run, s, in, w, &w->v[0], w->bits);
        eq_split_lanes(q, &x, width, count, lanes);
        eq_store_lanes(run, s, eq_operand_address(run, s, in, to), width, count, chooses, lanes);
    }
    else
    {
        eq_load_lanes(run, s, eq_operand_address(run, s, in, &w->v[0]), width, count, chooses, lanes);
        eq_put_lanes(run, s, w, to, lanes, width, count);
    }
}

// Whether all bits of the COUNT terms at V are 0.
static EqBit eq_all_zero(Eq* q, const EqTerm* v, uint32_t count)
{
    EqBit all = BUSTER_EQ_TRUE;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        all = eq_and(q, all, eq_is_zero(q, v[i]));
    }
    return all;
}

// The instructions on mask registers, and vptest.
static void eq_wide_masks(EqRun* run, EqState* s, const EqInsn* in, const EqWide* w)
{
    Eq* const q = eq_of(run);
    const uint32_t kind = w->name.kind;
    const uint32_t width = w->name.lane;
    const EqOperand* const to = &w->v[w->count - 1u];
    EqTerm x[2] = { 0u, 0u }; // the last source and the one before it
    for (uint32_t i = 0u; i < 2u && kind != EQ_V_FLAGS; i += 1u)
    {
        const uint32_t sources = kind == EQ_V_MASK_FLAGS ? 2u : w->count - 1u;
        const EqOperand* const o = &w->v[sources - 1u - (i < sources ? i : 0u)];
        x[i] = eq_ext(q, o->kind == 'k' ? eq_mask_register(run, s, o->reg) : eq_const(q, 0u, 64u), 0u, width);
    }
    EqTerm r = x[0];
    if (kind == EQ_V_FLAGS || kind == EQ_V_MASK_FLAGS)
    {
        EqTerm both[4];
        EqTerm rest[4];
        uint32_t count = 1u;
        if (kind == EQ_V_FLAGS)
        {
            const EqVector b = eq_wide_value(run, s, in, w, &w->v[0], w->bits);
            const EqVector a = eq_wide_value(run, s, in, w, &w->v[1], w->bits);
            count = w->bits / 64u;
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                both[i] = eq_logic(q, EQ_AND, a.q[i], b.q[i]);
                rest[i] = eq_logic(q, EQ_AND, eq_invert(q, a.q[i]), b.q[i]);
            }
        }
        else if (w->name.op == EQ_L_BOTH)
        {
            both[0] = eq_logic(q, EQ_AND, x[0], x[1]);
            rest[0] = eq_logic(q, EQ_AND, eq_invert(q, x[0]), x[1]);
        }
        else
        {
            both[0] = eq_logic(q, EQ_OR, x[0], x[1]);
            rest[0] = eq_invert(q, both[0]);
        }
        const EqBit flags[5] = { eq_all_zero(q, rest, count), BUSTER_EQ_FALSE, eq_all_zero(q, both, count), BUSTER_EQ_FALSE, BUSTER_EQ_FALSE };
        eq_set_bits(s, EQ_F_ALL, flags);
    }
    else if (kind == EQ_V_MASK_MOVE && to->kind != 'k')
    {
        eq_put(run, s, in, to, to->kind == 'm' ? r : eq_zext(q, r, width == 64u ? 64u : 32u));
    }
    else
    {
        const uint64_t by = (uint64_t)w->v[0].value & 0xFFu;
        switch (kind)
        {
            case EQ_V_MASK_MOVE: r = w->v[0].kind == 'k' ? r : eq_value(run, s, in, &w->v[0], width); break;
            case EQ_V_MASK_ZIP: r = eq_lane_op(q, w->name.op, x[0], x[1]); break;
            case EQ_V_MASK_NOT: r = eq_invert(q, r); break;
            case EQ_V_MASK_SHIFT: r = eq_shift_by(q, w->name.op, x[0], by); break;
            default: r = eq_cat(q, x[0], x[1]); break;
        }
        s->k[to->reg] = eq_zext(q, r, 64u);
    }
}

// Forms of instructions that eq_step_wide leaves undecided, since clang doesn't make them for the engine, or no processor here has them. FORMS says how
// many of each group are among those that the self-test writes (eq_write_wide_forms). It fails for another number, and for any other form that isn't
// tested.
enum EqWideGap
{
    EQ_GAP_EXPAND,
    EQ_GAP_LANE,
    EQ_GAP_PERMUTE,
    EQ_GAP_NEWER,
    EQ_GAPS,
};

static const struct
{
    const char* what;
    uint32_t forms;
} eq_wide_gaps[EQ_GAPS] = {
    { "expansions from memory", 36u },
    { "moves of one lane with a mask", 10u },
    { "vpermilps with a vector of indices", 9u },
    { "vmovd between vector registers, which is AVX10.2's", 1u },
};

// The group that W is in, or EQ_GAPS if eq_step_wide says what it does.
static uint32_t eq_wide_gap(const EqWide* w)
{
    const uint32_t kind = w->name.kind;
    uint32_t gap = EQ_GAPS;
    gap = kind == EQ_V_STRETCH && w->v[0].kind == 'm' ? EQ_GAP_EXPAND : gap;
    gap = kind == EQ_V_SCALAR && w->mask != 0u ? EQ_GAP_LANE : gap;
    gap = kind == EQ_V_SHUFFLE_BY && w->v[0].kind != 'i' ? EQ_GAP_PERMUTE : gap;
    gap = kind == EQ_V_LOW && w->name.lane == 32u && w->v[0].kind == 'x' && w->v[1].kind == 'x' ? EQ_GAP_NEWER : gap;
    return gap;
}

// What the vector instruction IN does.
static void eq_step_wide(EqRun* run, EqState* s, const EqInsn* in)
{
    Eq* const q = eq_of(run);
    EqWide w;
    const bool known = eq_read_wide(&w, in);
    const uint32_t gap = known ? eq_wide_gap(&w) : EQ_GAPS;
    if (!known || gap != EQ_GAPS)
    {
        eq_undecided(s, known ? eq_wide_gaps[gap].what : in->name);
    }
    else
    {
        switch (w.name.kind)
        {
            case EQ_V_MOVE: eq_wide_move(run, s, in, &w); break;
            case EQ_V_LOW:
            case EQ_V_SCALAR:
            case EQ_V_HALF: eq_wide_part_move(run, s, in, &w); break;
            case EQ_V_ZIP:
            case EQ_V_ONE:
            case EQ_V_COMPARE:
            case EQ_V_TEST:
            case EQ_V_SHIFT_EACH:
            case EQ_V_LOGIC3:
            case EQ_V_SHIFT_PAIR:
            case EQ_V_BLEND:
            case EQ_V_BLEND_TOP:
            case EQ_V_BLEND_BY: eq_wide_lanes(run, s, in, &w); break;
            case EQ_V_COMPARE_FLOATS: eq_wide_compare_floats(run, s, in, &w); break;
            case EQ_V_SHIFT:
            case EQ_V_SHIFT_BYTES: eq_wide_shift(run, s, in, &w); break;
            case EQ_V_SPREAD:
            case EQ_V_PART:
            case EQ_V_JOIN: eq_wide_blocks(run, s, in, &w); break;
            case EQ_V_PICK:
            case EQ_V_PICK2:
            case EQ_V_SHUFFLE:
            case EQ_V_SHUFFLE_BY:
            case EQ_V_ALIGN:
            case EQ_V_UNPACK: eq_wide_permute(run, s, in, &w); break;
            case EQ_V_PACK:
            case EQ_V_WIDEN:
            case EQ_V_NARROW: eq_wide_convert(run, s, in, &w); break;
            case EQ_V_SQUEEZE:
            case EQ_V_STRETCH: eq_wide_squeeze(run, s, in, &w); break;
            case EQ_V_TO_MASK:
            case EQ_V_FROM_MASK:
            case EQ_V_TO_GENERAL:
            case EQ_V_LANE_OUT:
            case EQ_V_LANE_IN: eq_wide_bits(run, s, in, &w); break;
            case EQ_V_PRODUCTS: eq_wide_products(run, s, in, &w); break;
            case EQ_V_GATHER: eq_wide_gather(run, s, in, &w); break;
            case EQ_V_BLOCKS:
            case EQ_V_AFFINE: eq_wide_functions(run, s, in, &w); break;
            case EQ_V_CONFLICT: eq_wide_conflict(run, s, in, &w); break;
            case EQ_V_MASKED_MOVE: eq_wide_masked_move(run, s, in, &w); break;
            case EQ_V_CLEAR:
                for (uint32_t i = 0u; i < 16u; i += 1u)
                {
                    for (uint32_t k = 2u; k < 8u; k += 1u)
                    {
                        s->x[i][k] = eq_const(q, 0u, 64u);
                    }
                }
                break;
            default: eq_wide_masks(run, s, in, &w); break;
        }
    }
}

// Half of what the function NAME of a block makes of A and B, as the processor does it.
__attribute__((target("aes,pclmul")))
static uint64_t eq_block_value(uint64_t name, uint64_t a, uint64_t b)
{
    const uint32_t what = (uint32_t)(name - BUSTER_EQ_N_BLOCK) / 8u;
    const __m128i x = _mm_set_epi64x((long long)b, (long long)a);
    const __m128i none = _mm_setzero_si128();
    __m128i r;
    switch (what)
    {
        case 1u: r = _mm_aesenc_si128(x, none); break;
        case 2u: r = _mm_aesenclast_si128(x, none); break;
        case 3u: r = _mm_aesdec_si128(x, none); break;
        case 4u: r = _mm_aesdeclast_si128(x, none); break;
        default: r = _mm_clmulepi64_si128(x, x, 0x10); break;
    }
    return (uint64_t)((name & 1u) != 0u ? _mm_extract_epi64(r, 1) : _mm_cvtsi128_si64(r));
}

static bool eq_is_wide_name(const char* name)
{
    EqWideName found;
    uint8_t test;
    return eq_find_wide(name, &found, &test);
}
