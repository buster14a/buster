// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The vector instructions of wf_opt_enc_test.c, which includes this file (#6125): each as AT&T text, with the lengths and
// operands it takes, from the instruction set's manual and not from the encoder's tables; ops drawn from that; and which
// features an instruction needs, by GNU as.
#pragma once

#define BUSTER_WF_EV_16 1u
#define BUSTER_WF_EV_32 2u
#define BUSTER_WF_EV_64 4u
#define BUSTER_WF_EV_ALL 7u
#define BUSTER_WF_EV_UNMASKED 1u // takes no mask
#define BUSTER_WF_EV_G64 2u      // its general register is a 64-bit one
#define BUSTER_WF_EV_LAX 4u      // GNU as 2.42 takes its EVEX form of 16 and 32 bytes without AVX512VL, which the manual asks for
#define BUSTER_WF_EV_VEX 8u      // has no EVEX form, and so no register from 16 on
#define BUSTER_WF_EV_ONE(bytes) ((bytes) << 4) // its memory operand, or each lane's, is one element of 1, 2, 4 or 8 bytes

typedef struct EncVec EncVec;
struct EncVec
{
    const char* evex;
    const char* vex;
    uint8_t lengths;
    int8_t narrow;    // the register or memory operand, or a gather's index, is 2^N times shorter than the width, or for a
                      // negative N the result (a scatter's value)
    uint8_t repeat;   // the bytes of an element that it repeats, or 0
    uint16_t imms;    // immediates 0 to this one, less 1; 0 for none
    uint8_t flags;
};

static const uint8_t enc_vec_shapes[WF_VI_COUNT] = {
#define BUSTER_WF_VI(name, opcode, prefix, feature, vex, shape, masking, tuple, rest) [WF_VI_##name] = shape,
    BUSTER_WF_VI_LIST(BUSTER_WF_VI)
#undef BUSTER_WF_VI
};

#define BUSTER_WF_EV(name, evex, vex, lengths, narrow, repeat, imms, flags) [WF_VI_##name] = { evex, vex, lengths, narrow, repeat, imms, flags }
#define BUSTER_WF_EV_SAME(name, text, repeat) BUSTER_WF_EV(name, text, text, BUSTER_WF_EV_ALL, 0, repeat, 0u, 0u)
#define BUSTER_WF_EV_ONLY(name, text, repeat) BUSTER_WF_EV(name, text, NULL, BUSTER_WF_EV_ALL, 0, repeat, 0u, 0u)
#define BUSTER_WF_EV_SAME_LAX(name, text, repeat) BUSTER_WF_EV(name, text, text, BUSTER_WF_EV_ALL, 0, repeat, 0u, BUSTER_WF_EV_LAX)
#define BUSTER_WF_EV_FMA(name, text) \
    BUSTER_WF_EV_SAME_LAX(name##_PS, text "ps", 4u), \
    BUSTER_WF_EV_SAME_LAX(name##_PD, text "pd", 8u)

static const EncVec enc_vecs[WF_VI_COUNT] = {
    BUSTER_WF_EV(MOV_B, "vmovdqu8", "vmovdqa", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(MOV_W, "vmovdqu16", "vmovdqa", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(MOV_D, "vmovdqa32", "vmovdqa", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(MOV_Q, "vmovdqa64", "vmovdqa", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(LOAD_B, "vmovdqu8", "vmovdqu", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(LOAD_W, "vmovdqu16", "vmovdqu", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(LOAD_D, "vmovdqu32", "vmovdqu", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(LOAD_Q, "vmovdqu64", "vmovdqu", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(STORE_B, "vmovdqu8", "vmovdqu", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(STORE_W, "vmovdqu16", "vmovdqu", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(STORE_D, "vmovdqu32", "vmovdqu", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(STORE_Q, "vmovdqu64", "vmovdqu", BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(REPEAT_B, "vpbroadcastb", "vpbroadcastb", BUSTER_WF_EV_ALL, 7, 0u, 0u, BUSTER_WF_EV_ONE(1u)),
    BUSTER_WF_EV(REPEAT_W, "vpbroadcastw", "vpbroadcastw", BUSTER_WF_EV_ALL, 7, 0u, 0u, BUSTER_WF_EV_ONE(2u)),
    BUSTER_WF_EV(REPEAT_D, "vpbroadcastd", "vpbroadcastd", BUSTER_WF_EV_ALL, 7, 0u, 0u, BUSTER_WF_EV_LAX | BUSTER_WF_EV_ONE(4u)),
    BUSTER_WF_EV(REPEAT_Q, "vpbroadcastq", "vpbroadcastq", BUSTER_WF_EV_ALL, 7, 0u, 0u, BUSTER_WF_EV_ONE(8u)),
    BUSTER_WF_EV(REPEAT_GB, "vpbroadcastb", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(REPEAT_GW, "vpbroadcastw", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(REPEAT_GD, "vpbroadcastd", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(REPEAT_GQ, "vpbroadcastq", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_G64),
    BUSTER_WF_EV(FROM_GD, "vmovd", "vmovd", BUSTER_WF_EV_16, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED),
    BUSTER_WF_EV(FROM_GQ, "vmovq", "vmovq", BUSTER_WF_EV_16, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED | BUSTER_WF_EV_G64),
    BUSTER_WF_EV(TO_GD, "vmovd", "vmovd", BUSTER_WF_EV_16, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED),
    BUSTER_WF_EV(TO_GQ, "vmovq", "vmovq", BUSTER_WF_EV_16, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED | BUSTER_WF_EV_G64),
    BUSTER_WF_EV(LOAD_4, "vmovd", "vmovd", BUSTER_WF_EV_16, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED | BUSTER_WF_EV_ONE(4u)),
    BUSTER_WF_EV(LOAD_8, "vmovq", "vmovq", BUSTER_WF_EV_16, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED | BUSTER_WF_EV_ONE(8u)),
    BUSTER_WF_EV(STORE_4, "vmovd", "vmovd", BUSTER_WF_EV_16, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED | BUSTER_WF_EV_ONE(4u)),
    BUSTER_WF_EV(STORE_8, "vmovq", "vmovq", BUSTER_WF_EV_16, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED | BUSTER_WF_EV_ONE(8u)),
    BUSTER_WF_EV(FROM_K_B, "vpmovm2b", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED),
    BUSTER_WF_EV(FROM_K_W, "vpmovm2w", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED),
    BUSTER_WF_EV(FROM_K_D, "vpmovm2d", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED),
    BUSTER_WF_EV(FROM_K_Q, "vpmovm2q", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED),
    BUSTER_WF_EV(SIGNS_B, "vpmovmskb", "vpmovmskb", BUSTER_WF_EV_16 | BUSTER_WF_EV_32, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED | BUSTER_WF_EV_VEX),
    BUSTER_WF_EV_SAME(ADD_B, "vpaddb", 0u),
    BUSTER_WF_EV_SAME(ADD_W, "vpaddw", 0u),
    BUSTER_WF_EV_SAME(ADD_D, "vpaddd", 4u),
    BUSTER_WF_EV_SAME(ADD_Q, "vpaddq", 8u),
    BUSTER_WF_EV_SAME(SUB_B, "vpsubb", 0u),
    BUSTER_WF_EV_SAME(SUB_W, "vpsubw", 0u),
    BUSTER_WF_EV_SAME(SUB_D, "vpsubd", 4u),
    BUSTER_WF_EV_SAME(SUB_Q, "vpsubq", 8u),
    BUSTER_WF_EV_SAME(MUL_W, "vpmullw", 0u),
    BUSTER_WF_EV_SAME(MUL_D, "vpmulld", 4u),
    BUSTER_WF_EV_ONLY(MUL_Q, "vpmullq", 8u),
    BUSTER_WF_EV_SAME(MULHI_SW, "vpmulhw", 0u),
    BUSTER_WF_EV_SAME(MULHI_UW, "vpmulhuw", 0u),
    BUSTER_WF_EV_SAME(MUL_SDQ, "vpmuldq", 8u),
    BUSTER_WF_EV_SAME(MUL_UDQ, "vpmuludq", 8u),
    BUSTER_WF_EV_SAME(DOT_WD, "vpmaddwd", 0u),
    BUSTER_WF_EV_SAME(MIN_SB, "vpminsb", 0u),
    BUSTER_WF_EV_SAME(MIN_SW, "vpminsw", 0u),
    BUSTER_WF_EV_SAME(MIN_SD, "vpminsd", 4u),
    BUSTER_WF_EV_ONLY(MIN_SQ, "vpminsq", 8u),
    BUSTER_WF_EV_SAME(MAX_SB, "vpmaxsb", 0u),
    BUSTER_WF_EV_SAME(MAX_SW, "vpmaxsw", 0u),
    BUSTER_WF_EV_SAME(MAX_SD, "vpmaxsd", 4u),
    BUSTER_WF_EV_ONLY(MAX_SQ, "vpmaxsq", 8u),
    BUSTER_WF_EV_SAME(MIN_UB, "vpminub", 0u),
    BUSTER_WF_EV_SAME(MIN_UW, "vpminuw", 0u),
    BUSTER_WF_EV_SAME(MIN_UD, "vpminud", 4u),
    BUSTER_WF_EV_ONLY(MIN_UQ, "vpminuq", 8u),
    BUSTER_WF_EV_SAME(MAX_UB, "vpmaxub", 0u),
    BUSTER_WF_EV_SAME(MAX_UW, "vpmaxuw", 0u),
    BUSTER_WF_EV_SAME(MAX_UD, "vpmaxud", 4u),
    BUSTER_WF_EV_ONLY(MAX_UQ, "vpmaxuq", 8u),
    BUSTER_WF_EV_SAME(ABS_B, "vpabsb", 0u),
    BUSTER_WF_EV_SAME(ABS_W, "vpabsw", 0u),
    BUSTER_WF_EV_SAME(ABS_D, "vpabsd", 4u),
    BUSTER_WF_EV_ONLY(ABS_Q, "vpabsq", 8u),
    BUSTER_WF_EV(AND_D, "vpandd", "vpand", BUSTER_WF_EV_ALL, 0, 4u, 0u, 0u),
    BUSTER_WF_EV(AND_Q, "vpandq", "vpand", BUSTER_WF_EV_ALL, 0, 8u, 0u, 0u),
    BUSTER_WF_EV(ANDN_D, "vpandnd", "vpandn", BUSTER_WF_EV_ALL, 0, 4u, 0u, 0u),
    BUSTER_WF_EV(ANDN_Q, "vpandnq", "vpandn", BUSTER_WF_EV_ALL, 0, 8u, 0u, 0u),
    BUSTER_WF_EV(OR_D, "vpord", "vpor", BUSTER_WF_EV_ALL, 0, 4u, 0u, 0u),
    BUSTER_WF_EV(OR_Q, "vporq", "vpor", BUSTER_WF_EV_ALL, 0, 8u, 0u, 0u),
    BUSTER_WF_EV(XOR_D, "vpxord", "vpxor", BUSTER_WF_EV_ALL, 0, 4u, 0u, 0u),
    BUSTER_WF_EV(XOR_Q, "vpxorq", "vpxor", BUSTER_WF_EV_ALL, 0, 8u, 0u, 0u),
    BUSTER_WF_EV(TERN_D, "vpternlogd", NULL, BUSTER_WF_EV_ALL, 0, 4u, 256u, 0u),
    BUSTER_WF_EV(TERN_Q, "vpternlogq", NULL, BUSTER_WF_EV_ALL, 0, 8u, 256u, 0u),
    BUSTER_WF_EV_ONLY(SHLV_W, "vpsllvw", 0u),
    BUSTER_WF_EV_SAME_LAX(SHLV_D, "vpsllvd", 4u),
    BUSTER_WF_EV_SAME_LAX(SHLV_Q, "vpsllvq", 8u),
    BUSTER_WF_EV_ONLY(SHRV_W, "vpsrlvw", 0u),
    BUSTER_WF_EV_SAME_LAX(SHRV_D, "vpsrlvd", 4u),
    BUSTER_WF_EV_SAME_LAX(SHRV_Q, "vpsrlvq", 8u),
    BUSTER_WF_EV_ONLY(SARV_W, "vpsravw", 0u),
    BUSTER_WF_EV_SAME_LAX(SARV_D, "vpsravd", 4u),
    BUSTER_WF_EV_ONLY(SARV_Q, "vpsravq", 8u),
    BUSTER_WF_EV(SHLI_W, "vpsllw", "vpsllw", BUSTER_WF_EV_ALL, 0, 0u, 256u, 0u),
    BUSTER_WF_EV(SHLI_D, "vpslld", "vpslld", BUSTER_WF_EV_ALL, 0, 4u, 256u, 0u),
    BUSTER_WF_EV(SHLI_Q, "vpsllq", "vpsllq", BUSTER_WF_EV_ALL, 0, 8u, 256u, 0u),
    BUSTER_WF_EV(SHRI_W, "vpsrlw", "vpsrlw", BUSTER_WF_EV_ALL, 0, 0u, 256u, 0u),
    BUSTER_WF_EV(SHRI_D, "vpsrld", "vpsrld", BUSTER_WF_EV_ALL, 0, 4u, 256u, 0u),
    BUSTER_WF_EV(SHRI_Q, "vpsrlq", "vpsrlq", BUSTER_WF_EV_ALL, 0, 8u, 256u, 0u),
    BUSTER_WF_EV(SARI_W, "vpsraw", "vpsraw", BUSTER_WF_EV_ALL, 0, 0u, 256u, 0u),
    BUSTER_WF_EV(SARI_D, "vpsrad", "vpsrad", BUSTER_WF_EV_ALL, 0, 4u, 256u, 0u),
    BUSTER_WF_EV(SARI_Q, "vpsraq", NULL, BUSTER_WF_EV_ALL, 0, 8u, 256u, 0u),
    BUSTER_WF_EV(CMP_SB, "vpcmpb", NULL, BUSTER_WF_EV_ALL, 0, 0u, 8u, 0u),
    BUSTER_WF_EV(CMP_SW, "vpcmpw", NULL, BUSTER_WF_EV_ALL, 0, 0u, 8u, 0u),
    BUSTER_WF_EV(CMP_SD, "vpcmpd", NULL, BUSTER_WF_EV_ALL, 0, 4u, 8u, 0u),
    BUSTER_WF_EV(CMP_SQ, "vpcmpq", NULL, BUSTER_WF_EV_ALL, 0, 8u, 8u, 0u),
    BUSTER_WF_EV(CMP_UB, "vpcmpub", NULL, BUSTER_WF_EV_ALL, 0, 0u, 8u, 0u),
    BUSTER_WF_EV(CMP_UW, "vpcmpuw", NULL, BUSTER_WF_EV_ALL, 0, 0u, 8u, 0u),
    BUSTER_WF_EV(CMP_UD, "vpcmpud", NULL, BUSTER_WF_EV_ALL, 0, 4u, 8u, 0u),
    BUSTER_WF_EV(CMP_UQ, "vpcmpuq", NULL, BUSTER_WF_EV_ALL, 0, 8u, 8u, 0u),
    BUSTER_WF_EV_ONLY(TEST_B, "vptestmb", 0u),
    BUSTER_WF_EV_ONLY(TEST_W, "vptestmw", 0u),
    BUSTER_WF_EV_ONLY(TEST_D, "vptestmd", 4u),
    BUSTER_WF_EV_ONLY(TEST_Q, "vptestmq", 8u),
    BUSTER_WF_EV_ONLY(TESTN_B, "vptestnmb", 0u),
    BUSTER_WF_EV_ONLY(TESTN_W, "vptestnmw", 0u),
    BUSTER_WF_EV_ONLY(TESTN_D, "vptestnmd", 4u),
    BUSTER_WF_EV_ONLY(TESTN_Q, "vptestnmq", 8u),
    BUSTER_WF_EV(CMP_PS, "vcmpps", NULL, BUSTER_WF_EV_ALL, 0, 4u, 32u, 0u),
    BUSTER_WF_EV(CMP_PD, "vcmppd", NULL, BUSTER_WF_EV_ALL, 0, 8u, 32u, 0u),
    BUSTER_WF_EV_SAME(ADD_PS, "vaddps", 4u),
    BUSTER_WF_EV_SAME(ADD_PD, "vaddpd", 8u),
    BUSTER_WF_EV_SAME(SUB_PS, "vsubps", 4u),
    BUSTER_WF_EV_SAME(SUB_PD, "vsubpd", 8u),
    BUSTER_WF_EV_SAME(MUL_PS, "vmulps", 4u),
    BUSTER_WF_EV_SAME(MUL_PD, "vmulpd", 8u),
    BUSTER_WF_EV_SAME(DIV_PS, "vdivps", 4u),
    BUSTER_WF_EV_SAME(DIV_PD, "vdivpd", 8u),
    BUSTER_WF_EV_SAME(MIN_PS, "vminps", 4u),
    BUSTER_WF_EV_SAME(MIN_PD, "vminpd", 8u),
    BUSTER_WF_EV_SAME(MAX_PS, "vmaxps", 4u),
    BUSTER_WF_EV_SAME(MAX_PD, "vmaxpd", 8u),
    BUSTER_WF_EV_SAME(SQRT_PS, "vsqrtps", 4u),
    BUSTER_WF_EV_SAME(SQRT_PD, "vsqrtpd", 8u),
    BUSTER_WF_EV(ROUND_PS, "vrndscaleps", NULL, BUSTER_WF_EV_ALL, 0, 4u, 256u, 0u),
    BUSTER_WF_EV(ROUND_PD, "vrndscalepd", NULL, BUSTER_WF_EV_ALL, 0, 8u, 256u, 0u),
    BUSTER_WF_EV_FMA(MADD213, "vfmadd213"),
    BUSTER_WF_EV_FMA(MSUB213, "vfmsub213"),
    BUSTER_WF_EV_FMA(NMADD213, "vfnmadd213"),
    BUSTER_WF_EV_FMA(NMSUB213, "vfnmsub213"),
    BUSTER_WF_EV_FMA(MADD231, "vfmadd231"),
    BUSTER_WF_EV_FMA(MSUB231, "vfmsub231"),
    BUSTER_WF_EV_FMA(NMADD231, "vfnmadd231"),
    BUSTER_WF_EV_FMA(NMSUB231, "vfnmsub231"),
    BUSTER_WF_EV_FMA(MADD132, "vfmadd132"),
    BUSTER_WF_EV_FMA(MSUB132, "vfmsub132"),
    BUSTER_WF_EV_FMA(NMADD132, "vfnmadd132"),
    BUSTER_WF_EV_FMA(NMSUB132, "vfnmsub132"),
    BUSTER_WF_EV_ONLY(BLEND_B, "vpblendmb", 0u),
    BUSTER_WF_EV_ONLY(BLEND_W, "vpblendmw", 0u),
    BUSTER_WF_EV_ONLY(BLEND_D, "vpblendmd", 4u),
    BUSTER_WF_EV_ONLY(BLEND_Q, "vpblendmq", 8u),
    BUSTER_WF_EV(COMPRESS_B, "vpcompressb", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(1u)),
    BUSTER_WF_EV(COMPRESS_W, "vpcompressw", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(2u)),
    BUSTER_WF_EV(COMPRESS_D, "vpcompressd", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(4u)),
    BUSTER_WF_EV(COMPRESS_Q, "vpcompressq", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(8u)),
    BUSTER_WF_EV(EXPAND_B, "vpexpandb", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(1u)),
    BUSTER_WF_EV(EXPAND_W, "vpexpandw", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(2u)),
    BUSTER_WF_EV(EXPAND_D, "vpexpandd", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(4u)),
    BUSTER_WF_EV(EXPAND_Q, "vpexpandq", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(8u)),
    BUSTER_WF_EV_ONLY(PERM_B, "vpermb", 0u),
    BUSTER_WF_EV_ONLY(PERM_W, "vpermw", 0u),
    BUSTER_WF_EV(PERM_D, "vpermd", "vpermd", BUSTER_WF_EV_32 | BUSTER_WF_EV_64, 0, 4u, 0u, BUSTER_WF_EV_LAX),
    BUSTER_WF_EV(PERM_Q, "vpermq", NULL, BUSTER_WF_EV_32 | BUSTER_WF_EV_64, 0, 8u, 0u, 0u),
    BUSTER_WF_EV_ONLY(PERM2T_B, "vpermt2b", 0u),
    BUSTER_WF_EV_ONLY(PERM2T_W, "vpermt2w", 0u),
    BUSTER_WF_EV_ONLY(PERM2T_D, "vpermt2d", 4u),
    BUSTER_WF_EV_ONLY(PERM2T_Q, "vpermt2q", 8u),
    BUSTER_WF_EV_ONLY(PERM2I_B, "vpermi2b", 0u),
    BUSTER_WF_EV_ONLY(PERM2I_W, "vpermi2w", 0u),
    BUSTER_WF_EV_ONLY(PERM2I_D, "vpermi2d", 4u),
    BUSTER_WF_EV_ONLY(PERM2I_Q, "vpermi2q", 8u),
    BUSTER_WF_EV_SAME(SHUF_B, "vpshufb", 0u),
    BUSTER_WF_EV(SHUF_D, "vpshufd", "vpshufd", BUSTER_WF_EV_ALL, 0, 4u, 256u, 0u),
    BUSTER_WF_EV(ALIGN_D, "valignd", NULL, BUSTER_WF_EV_ALL, 0, 4u, 256u, 0u),
    BUSTER_WF_EV(ALIGN_Q, "valignq", NULL, BUSTER_WF_EV_ALL, 0, 8u, 256u, 0u),
    BUSTER_WF_EV(GET_16, "vextracti32x4", "vextracti128", BUSTER_WF_EV_32 | BUSTER_WF_EV_64, -7, 0u, 4u, 0u),
    BUSTER_WF_EV(GET_32, "vextracti64x4", NULL, BUSTER_WF_EV_64, -1, 0u, 2u, 0u),
    BUSTER_WF_EV(PUT_16, "vinserti32x4", "vinserti128", BUSTER_WF_EV_32 | BUSTER_WF_EV_64, 7, 0u, 4u, 0u),
    BUSTER_WF_EV(PUT_32, "vinserti64x4", NULL, BUSTER_WF_EV_64, 1, 0u, 2u, 0u),
    BUSTER_WF_EV(ZEXT_BW, "vpmovzxbw", "vpmovzxbw", BUSTER_WF_EV_ALL, 1, 0u, 0u, 0u),
    BUSTER_WF_EV(ZEXT_BD, "vpmovzxbd", "vpmovzxbd", BUSTER_WF_EV_ALL, 2, 0u, 0u, 0u),
    BUSTER_WF_EV(ZEXT_BQ, "vpmovzxbq", "vpmovzxbq", BUSTER_WF_EV_ALL, 3, 0u, 0u, 0u),
    BUSTER_WF_EV(ZEXT_WD, "vpmovzxwd", "vpmovzxwd", BUSTER_WF_EV_ALL, 1, 0u, 0u, 0u),
    BUSTER_WF_EV(ZEXT_WQ, "vpmovzxwq", "vpmovzxwq", BUSTER_WF_EV_ALL, 2, 0u, 0u, 0u),
    BUSTER_WF_EV(ZEXT_DQ, "vpmovzxdq", "vpmovzxdq", BUSTER_WF_EV_ALL, 1, 0u, 0u, 0u),
    BUSTER_WF_EV(SEXT_BW, "vpmovsxbw", "vpmovsxbw", BUSTER_WF_EV_ALL, 1, 0u, 0u, 0u),
    BUSTER_WF_EV(SEXT_BD, "vpmovsxbd", "vpmovsxbd", BUSTER_WF_EV_ALL, 2, 0u, 0u, 0u),
    BUSTER_WF_EV(SEXT_BQ, "vpmovsxbq", "vpmovsxbq", BUSTER_WF_EV_ALL, 3, 0u, 0u, 0u),
    BUSTER_WF_EV(SEXT_WD, "vpmovsxwd", "vpmovsxwd", BUSTER_WF_EV_ALL, 1, 0u, 0u, 0u),
    BUSTER_WF_EV(SEXT_WQ, "vpmovsxwq", "vpmovsxwq", BUSTER_WF_EV_ALL, 2, 0u, 0u, 0u),
    BUSTER_WF_EV(SEXT_DQ, "vpmovsxdq", "vpmovsxdq", BUSTER_WF_EV_ALL, 1, 0u, 0u, 0u),
    BUSTER_WF_EV(TRUNC_WB, "vpmovwb", NULL, BUSTER_WF_EV_ALL, -1, 0u, 0u, 0u),
    BUSTER_WF_EV(TRUNC_DB, "vpmovdb", NULL, BUSTER_WF_EV_ALL, -2, 0u, 0u, 0u),
    BUSTER_WF_EV(TRUNC_QB, "vpmovqb", NULL, BUSTER_WF_EV_ALL, -3, 0u, 0u, 0u),
    BUSTER_WF_EV(TRUNC_DW, "vpmovdw", NULL, BUSTER_WF_EV_ALL, -1, 0u, 0u, 0u),
    BUSTER_WF_EV(TRUNC_QW, "vpmovqw", NULL, BUSTER_WF_EV_ALL, -2, 0u, 0u, 0u),
    BUSTER_WF_EV(TRUNC_QD, "vpmovqd", NULL, BUSTER_WF_EV_ALL, -1, 0u, 0u, 0u),
    BUSTER_WF_EV_SAME(SD_TO_PS, "vcvtdq2ps", 4u),
    BUSTER_WF_EV_ONLY(UD_TO_PS, "vcvtudq2ps", 4u),
    BUSTER_WF_EV_ONLY(SQ_TO_PD, "vcvtqq2pd", 8u),
    BUSTER_WF_EV_ONLY(UQ_TO_PD, "vcvtuqq2pd", 8u),
    BUSTER_WF_EV_SAME(PS_TO_SD, "vcvttps2dq", 4u),
    BUSTER_WF_EV_ONLY(PS_TO_UD, "vcvttps2udq", 4u),
    BUSTER_WF_EV_ONLY(PD_TO_SQ, "vcvttpd2qq", 8u),
    BUSTER_WF_EV_ONLY(PD_TO_UQ, "vcvttpd2uqq", 8u),
    BUSTER_WF_EV(SD_TO_PD, "vcvtdq2pd", "vcvtdq2pd", BUSTER_WF_EV_ALL, 1, 4u, 0u, 0u),
    BUSTER_WF_EV(UD_TO_PD, "vcvtudq2pd", NULL, BUSTER_WF_EV_ALL, 1, 4u, 0u, 0u),
    BUSTER_WF_EV(PS_TO_PD, "vcvtps2pd", "vcvtps2pd", BUSTER_WF_EV_ALL, 1, 4u, 0u, 0u),
    BUSTER_WF_EV(PS_TO_SQ, "vcvttps2qq", NULL, BUSTER_WF_EV_ALL, 1, 4u, 0u, 0u),
    BUSTER_WF_EV(PS_TO_UQ, "vcvttps2uqq", NULL, BUSTER_WF_EV_ALL, 1, 4u, 0u, 0u),
    BUSTER_WF_EV(PD_TO_PS, "vcvtpd2ps", "vcvtpd2ps", BUSTER_WF_EV_ALL, -1, 8u, 0u, 0u),
    BUSTER_WF_EV(PD_TO_SD, "vcvttpd2dq", "vcvttpd2dq", BUSTER_WF_EV_ALL, -1, 8u, 0u, 0u),
    BUSTER_WF_EV(PD_TO_UD, "vcvttpd2udq", NULL, BUSTER_WF_EV_ALL, -1, 8u, 0u, 0u),
    BUSTER_WF_EV(SQ_TO_PS, "vcvtqq2ps", NULL, BUSTER_WF_EV_ALL, -1, 8u, 0u, 0u),
    BUSTER_WF_EV(UQ_TO_PS, "vcvtuqq2ps", NULL, BUSTER_WF_EV_ALL, -1, 8u, 0u, 0u),
    BUSTER_WF_EV(GATHER_DD, "vpgatherdd", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(4u)),
    BUSTER_WF_EV(GATHER_DQ, "vpgatherdq", NULL, BUSTER_WF_EV_ALL, 1, 0u, 0u, BUSTER_WF_EV_ONE(8u)),
    BUSTER_WF_EV(GATHER_QD, "vpgatherqd", NULL, BUSTER_WF_EV_ALL, -1, 0u, 0u, BUSTER_WF_EV_ONE(4u)),
    BUSTER_WF_EV(GATHER_QQ, "vpgatherqq", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(8u)),
    BUSTER_WF_EV(SCATTER_DD, "vpscatterdd", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(4u)),
    BUSTER_WF_EV(SCATTER_DQ, "vpscatterdq", NULL, BUSTER_WF_EV_ALL, 1, 0u, 0u, BUSTER_WF_EV_ONE(8u)),
    BUSTER_WF_EV(SCATTER_QD, "vpscatterqd", NULL, BUSTER_WF_EV_ALL, -1, 0u, 0u, BUSTER_WF_EV_ONE(4u)),
    BUSTER_WF_EV(SCATTER_QQ, "vpscatterqq", NULL, BUSTER_WF_EV_ALL, 0, 0u, 0u, BUSTER_WF_EV_ONE(8u)),
    // The letter for the mask's size follows, and K_UNPACK has both its halves' and its own.
    BUSTER_WF_EV(K_MOV, "kmov", "kmov", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_STORE, "kmov", "kmov", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_FROM_G, "kmov", "kmov", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_TO_G, "kmov", "kmov", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_AND, "kand", "kand", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_ANDN, "kandn", "kandn", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_OR, "kor", "kor", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_XNOR, "kxnor", "kxnor", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_XOR, "kxor", "kxor", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_ADD, "kadd", "kadd", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_UNPACK, "kunpck", "kunpck", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_NOT, "knot", "knot", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_SHL, "kshiftl", "kshiftl", 0u, 0, 0u, 256u, 0u),
    BUSTER_WF_EV(K_SHR, "kshiftr", "kshiftr", 0u, 0, 0u, 256u, 0u),
    BUSTER_WF_EV(K_ORTEST, "kortest", "kortest", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(K_TEST, "ktest", "ktest", 0u, 0, 0u, 0u, 0u),
    BUSTER_WF_EV(ZEROUPPER, "vzeroupper", "vzeroupper", BUSTER_WF_EV_16, 0, 0u, 0u, BUSTER_WF_EV_UNMASKED | BUSTER_WF_EV_VEX),
};

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------

static bool enc_vec_on_masks(uint32_t vi)
{
    return enc_vec_shapes[vi] >= WF_VS_K_MOV;
}

// A vector register of BYTES bytes, at least 16.
static EncText enc_vec_reg(uint8_t r, uint32_t bytes)
{
    const uint32_t own = r >= BUSTER_WF_B2_XMM_HIGH_BASE ? r - 32u : r - 16u;
    return enc_fmt("%%%cmm%u", bytes >= 64u ? 'z' : (bytes >= 32u ? 'y' : 'x'), (unsigned)own);
}

static EncText enc_vec_mask(uint8_t r)
{
    return enc_fmt("%%k%u", (unsigned)(r - 32u));
}

// BYTES bytes, 2^N times fewer.
static uint32_t enc_vec_part(uint32_t bytes, int32_t n)
{
    return n > 0 ? bytes >> n : bytes;
}

static EncText enc_vec_mem(const WfOptPhysMop* m, uint8_t base, uint8_t index, uint32_t index_bytes)
{
    EncText t;
    if (index_bytes == 0u)
    {
        t = enc_mem(m, base, index);
    }
    else
    {
        const bool local = (m->flags & BUSTER_WF_ENC_F_MEM_TPOFF) == BUSTER_WF_ENC_F_MEM_TPOFF;
        const uint8_t b = (m->flags & BUSTER_WF_ENC_F_MEM_TPOFF) == BUSTER_WF_PMOP_F_MEM_FRAME ? BUSTER_WF_B2_GPR_RBP : base;
        const EncText from = b != BUSTER_WF_ENC_TEST_NONE ? enc_reg(b, 8u) : enc_fmt("%s", "");
        const EncText lanes = enc_vec_reg(index, index_bytes);
        const uint32_t scale = 1u << wf_b2_unpack_scale(m->cc_scale);
        t = local ? enc_fmt("%s@TPOFF%+d(%s,%s,%u)", enc_sym_names[(uint32_t)m->imm32 % BUSTER_WF_ENC_TEST_SYMS], m->disp, from.s, lanes.s, scale)
                  : enc_fmt("%d(%s,%s,%u)", m->disp, from.s, lanes.s, scale);
    }
    return t;
}

// Whether every vector register of the op is one of the first 16, and it asks for nothing else that VEX lacks.
static bool enc_vec_fits_vex(const WfOptPhysMop* m)
{
    const uint32_t vi = wf_vi_of(m->op, m->cc_scale);
    const bool high = (m->dst_reg >= 48u && m->dst_reg < 64u) || (m->src0_reg >= 48u && m->src0_reg < 64u) ||
                      (m->src1_reg >= 48u && m->src1_reg < 64u) || (m->idx_reg >= 48u && m->idx_reg < 64u);
    const bool mem = (m->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u;
    return enc_vecs[vi].vex != NULL && m->width <= 32u && !high && (m->cc_scale & 15u) == 0u && (m->flags & 1u) == 0u &&
           !(mem && enc_vec_shapes[vi] == WF_VS_SHIFT);
}

static EncText enc_vec_print_masks(const WfOptPhysMop* m)
{
    static const char* const halves[9] = { [2] = "bw", [4] = "wd", [8] = "dq" };
    const uint32_t vi = wf_vi_of(m->op, m->cc_scale);
    const uint8_t shape = enc_vec_shapes[vi];
    const char size = m->width == 1u ? 'b' : (m->width == 2u ? 'w' : (m->width == 4u ? 'd' : 'q'));
    const EncText name = vi == WF_VI_K_UNPACK ? enc_fmt("kunpck%s", halves[m->width]) : enc_fmt("%s%c", enc_vecs[vi].vex, size);
    const uint32_t g = m->width == 8u ? 8u : 4u;
    const bool mem = (m->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u;
    EncText t;
    switch (shape)
    {
        case WF_VS_K_MOV:
            t = enc_fmt("%s %s, %s", name.s, mem ? enc_mem(m, m->src0_reg, m->src1_reg).s : enc_vec_mask(m->src0_reg).s, enc_vec_mask(m->dst_reg).s);
            break;
        case WF_VS_K_STORE:
            t = enc_fmt("%s %s, %s", name.s, enc_vec_mask(m->idx_reg).s, enc_mem(m, m->src0_reg, m->src1_reg).s);
            break;
        case WF_VS_K_FROM_G:
            t = enc_fmt("%s %s, %s", name.s, enc_reg(m->src0_reg, g).s, enc_vec_mask(m->dst_reg).s);
            break;
        case WF_VS_K_TO_G:
            t = enc_fmt("%s %s, %s", name.s, enc_vec_mask(m->src0_reg).s, enc_reg(m->dst_reg, g).s);
            break;
        case WF_VS_K_UN:
            t = enc_vecs[vi].imms != 0u ? enc_fmt("%s $%d, %s, %s", name.s, m->disp, enc_vec_mask(m->src0_reg).s, enc_vec_mask(m->dst_reg).s)
                                        : enc_fmt("%s %s, %s", name.s, enc_vec_mask(m->src0_reg).s, enc_vec_mask(m->dst_reg).s);
            break;
        case WF_VS_K_TEST:
            t = enc_fmt("%s %s, %s", name.s, enc_vec_mask(m->src1_reg).s, enc_vec_mask(m->src0_reg).s);
            break;
        default:
            t = enc_fmt("%s %s, %s, %s", name.s, enc_vec_mask(m->src1_reg).s, enc_vec_mask(m->src0_reg).s, enc_vec_mask(m->dst_reg).s);
            break;
    }
    return t;
}

// An op as one instruction: in its VEX form if there is one for these operands and EVEX doesn't ask for the other.
static EncText enc_vec_print(const WfOptPhysMop* m, bool evex)
{
    const uint32_t vi = wf_vi_of(m->op, m->cc_scale);
    const EncVec* const v = &enc_vecs[vi];
    const uint8_t shape = enc_vec_shapes[vi];
    const bool mem = (m->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u;
    const bool vex = !evex && enc_vec_fits_vex(m);
    const uint32_t g = (v->flags & BUSTER_WF_EV_G64) != 0u ? 8u : 4u;
    const uint32_t from = enc_vec_part(m->width, v->narrow);
    const uint32_t to = enc_vec_part(m->width, -v->narrow);
    EncText t = enc_fmt("%s", "vzeroupper");
    if (enc_vec_on_masks(vi))
    {
        t = enc_vec_print_masks(m);
    }
    else if (shape != WF_VS_NONE)
    {
        // A result that is shorter than the memory operand doesn't say how long that is.
        const char* const longer = shape == WF_VS_UN && mem && v->narrow < 0 && m->width < 64u ? (m->width == 32u ? "y" : "x") : "";
        const bool chosen = evex && v->vex != NULL && (v->flags & BUSTER_WF_EV_VEX) == 0u;
        EncText name = enc_fmt("%s%s%s ", chosen ? "{evex} " : "", vex ? v->vex : v->evex, longer);
        if (v->imms != 0u)
        {
            const EncText imm = enc_fmt("$%d, ", enc_imm(m) & 255);
            strncat(name.s, imm.s, sizeof(name.s) - strlen(name.s) - 1u);
        }
        const EncText mask = (m->cc_scale & 7u) != 0u ? enc_fmt("{%%k%u}%s", (unsigned)(m->cc_scale & 7u), (m->cc_scale & 8u) != 0u ? "{z}" : "") : enc_fmt("%s", "");
        const EncText same = (m->flags & 1u) != 0u ? enc_fmt("{1to%u}", from / v->repeat) : enc_fmt("%s", "");
        const EncText dst = shape == WF_VS_CMP ? enc_vec_mask(m->dst_reg) : shape == WF_VS_TO_G || shape == WF_VS_SIGNS ? enc_reg(m->dst_reg, g) : enc_vec_reg(m->dst_reg, to);
        switch (shape)
        {
            case WF_VS_UN:
            case WF_VS_MOV:
            case WF_VS_LOAD:
            case WF_VS_SHIFT:
                t = enc_fmt("%s%s%s, %s%s", name.s, mem ? enc_vec_mem(m, m->src0_reg, m->src1_reg, 0u).s : enc_vec_reg(m->src0_reg, from).s, same.s, dst.s, mask.s);
                break;
            case WF_VS_UN_G:
                t = enc_fmt("%s%s, %s%s", name.s, enc_reg(m->src0_reg, g).s, dst.s, mask.s);
                break;
            case WF_VS_UN_K:
                t = enc_fmt("%s%s, %s%s", name.s, enc_vec_mask(m->src0_reg).s, dst.s, mask.s);
                break;
            case WF_VS_TO_G:
            case WF_VS_SIGNS:
                t = enc_fmt("%s%s, %s", name.s, enc_vec_reg(m->src0_reg, m->width).s, dst.s);
                break;
            case WF_VS_STORE:
                t = enc_fmt("%s%s, %s%s", name.s, enc_vec_reg(m->idx_reg, m->width).s, enc_vec_mem(m, m->src0_reg, m->src1_reg, 0u).s, mask.s);
                break;
            case WF_VS_NARROW:
                t = enc_fmt("%s%s, %s%s", name.s, enc_vec_reg(mem ? m->idx_reg : m->src0_reg, m->width).s,
                            mem ? enc_vec_mem(m, m->src0_reg, m->src1_reg, 0u).s : dst.s, mask.s);
                break;
            case WF_VS_BIN:
            case WF_VS_CMP:
                t = enc_fmt("%s%s%s, %s, %s%s", name.s, mem ? enc_vec_mem(m, m->src1_reg, m->idx_reg, 0u).s : enc_vec_reg(m->src1_reg, from).s, same.s,
                            enc_vec_reg(m->src0_reg, m->width).s, dst.s, mask.s);
                break;
            case WF_VS_TRI:
                t = enc_fmt("%s%s%s, %s, %s%s", name.s, mem ? enc_vec_mem(m, m->idx_reg, BUSTER_WF_ENC_TEST_NONE, 0u).s : enc_vec_reg(m->idx_reg, m->width).s, same.s,
                            enc_vec_reg(m->src1_reg, m->width).s, dst.s, mask.s);
                break;
            case WF_VS_GATHER:
                t = enc_fmt("%s%s, %s%s", name.s, enc_vec_mem(m, m->src0_reg, m->src1_reg, from).s, dst.s, mask.s);
                break;
            case WF_VS_SCATTER:
                t = enc_fmt("%s%s, %s%s", name.s, enc_vec_reg(m->idx_reg, to).s, enc_vec_mem(m, m->src0_reg, m->src1_reg, from).s, mask.s);
                break;
            default:
                break;
        }
    }
    return t;
}

// ---------------------------------------------------------------------------
// Ops drawn from the table
// ---------------------------------------------------------------------------

// Half of them one of the first 16, which VEX reaches.
static uint8_t enc_vec_pick(EncRandom* r)
{
    const uint32_t own = enc_random(r, enc_random(r, 2u) == 0u ? 16u : 32u);
    return (uint8_t)(own < 16u ? own + 16u : own + 32u);
}

static uint8_t enc_vec_pick_mask(EncRandom* r)
{
    return (uint8_t)(32u + enc_random(r, 8u));
}

// A displacement near an end of what one byte reaches in units of UNIT bytes, or not a multiple of them.
static int32_t enc_vec_pick_disp(EncRandom* r, uint32_t unit)
{
    static const int32_t ends[] = { 0, 1, -1, 2, 126, 127, 128, 129, -127, -128, -129, 64, -64 };
    const int32_t off = enc_random(r, 4u) == 0u ? (int32_t)enc_random(r, unit) : 0;
    return ends[enc_random(r, (uint32_t)(sizeof(ends) / sizeof(ends[0])))] * (int32_t)unit + off;
}

static void enc_vec_pick_mem(EncRandom* r, WfOptPhysMop* m, uint8_t* base, uint8_t* index, bool has_imm, bool lanes)
{
    uint8_t none = BUSTER_WF_ENC_TEST_NONE;
    enc_pick_mem(r, m, base, index != NULL ? index : &none, has_imm);
    const uint8_t kind = m->flags & BUSTER_WF_ENC_F_MEM_TPOFF;
    if (index == NULL && none != BUSTER_WF_ENC_TEST_NONE)
    {
        m->cc_scale &= (uint8_t)~BUSTER_WF_VI_CS_SCALE;
    }
    if (kind != BUSTER_WF_PMOP_F_MEM_RIP && enc_random(r, 4u) != 0u)
    {
        m->disp = enc_vec_pick_disp(r, UINT32_C(1) << enc_random(r, 7u));
    }
    if (lanes)
    {
        // rip has no index, so such an operand gets a base.
        if (kind == BUSTER_WF_PMOP_F_MEM_RIP)
        {
            m->flags &= (uint8_t)~BUSTER_WF_PMOP_F_MEM_RIP;
            m->imm32 = 0;
            *base = enc_pick_reg(r, false);
        }
        *index = enc_vec_pick(r);
        m->cc_scale = (uint8_t)((m->cc_scale & ~BUSTER_WF_VI_CS_SCALE) | enc_random(r, 4u) << 4);
    }
}

// The bytes that an EVEX instruction's short displacement counts in.
static uint32_t enc_vec_unit(const WfOptPhysMop* m)
{
    const uint32_t vi = wf_vi_of(m->op, m->cc_scale);
    const EncVec* const v = &enc_vecs[vi];
    const uint32_t shorter = enc_vec_shapes[vi] == WF_VS_NARROW ? (uint32_t)-v->narrow : (v->narrow > 0 ? (uint32_t)v->narrow : 0u);
    uint32_t unit = (uint32_t)m->width >> shorter;
    unit = vi == WF_VI_GET_16 || vi == WF_VI_PUT_16 ? 16u : unit;
    unit = (v->flags >> 4) != 0u ? (uint32_t)v->flags >> 4 : unit;
    return (m->flags & BUSTER_WF_VI_F_REPEAT) != 0u ? v->repeat : unit;
}

// Instruction VI with random operands of WIDTH bytes, or of any width that it takes when that is 0.
static WfOptPhysMop enc_vec_make(EncRandom* r, uint32_t vi, uint32_t width)
{
    const EncVec* const v = &enc_vecs[vi];
    const uint8_t shape = enc_vec_shapes[vi];
    const bool masks = enc_vec_on_masks(vi);
    WfOptPhysMop m;
    memset(&m, 0, sizeof(m));
    m.op = wf_vi_op(vi);
    m.cc_scale = wf_vi_cs(vi);
    m.width = (uint8_t)(width != 0u ? width : masks ? enc_pick_width(r, vi == WF_VI_K_UNPACK ? 14u : 15u) : 16u * enc_pick_width(r, v->lengths));
    m.dst_reg = BUSTER_WF_ENC_TEST_NONE;
    m.src0_reg = BUSTER_WF_ENC_TEST_NONE;
    m.src1_reg = BUSTER_WF_ENC_TEST_NONE;
    m.idx_reg = BUSTER_WF_ENC_TEST_NONE;
    const bool imm = v->imms != 0u;
    const bool lanes = shape == WF_VS_GATHER || shape == WF_VS_SCATTER;
    const bool only_mem = lanes || shape == WF_VS_LOAD || shape == WF_VS_STORE || shape == WF_VS_K_STORE;
    const bool may_mem = only_mem || shape == WF_VS_UN || shape == WF_VS_BIN || shape == WF_VS_CMP || shape == WF_VS_TRI ||
                         shape == WF_VS_SHIFT || shape == WF_VS_NARROW || shape == WF_VS_K_MOV;
    const bool mem = only_mem || (may_mem && enc_random(r, 2u) == 0u);
    switch (shape)
    {
        case WF_VS_UN:
        case WF_VS_MOV:
        case WF_VS_SHIFT:
        case WF_VS_LOAD:
        case WF_VS_GATHER:
            m.dst_reg = enc_vec_pick(r);
            if (mem)
            {
                enc_vec_pick_mem(r, &m, &m.src0_reg, &m.src1_reg, imm, lanes);
                m.dst_reg ^= lanes && m.dst_reg == m.src1_reg ? 1u : 0u;
            }
            else
            {
                m.src0_reg = enc_vec_pick(r);
            }
            break;
        case WF_VS_UN_G:
            m.dst_reg = enc_vec_pick(r);
            m.src0_reg = enc_pick_reg(r, false);
            break;
        case WF_VS_UN_K:
            m.dst_reg = enc_vec_pick(r);
            m.src0_reg = enc_vec_pick_mask(r);
            break;
        case WF_VS_TO_G:
        case WF_VS_SIGNS:
            m.dst_reg = enc_pick_reg(r, false);
            m.src0_reg = (v->flags & BUSTER_WF_EV_VEX) != 0u ? (uint8_t)(16u + enc_random(r, 16u)) : enc_vec_pick(r);
            break;
        case WF_VS_STORE:
        case WF_VS_SCATTER:
            enc_vec_pick_mem(r, &m, &m.src0_reg, &m.src1_reg, imm, lanes);
            m.idx_reg = enc_vec_pick(r);
            break;
        case WF_VS_NARROW:
            if (mem)
            {
                enc_vec_pick_mem(r, &m, &m.src0_reg, &m.src1_reg, imm, false);
                m.idx_reg = enc_vec_pick(r);
            }
            else
            {
                m.dst_reg = enc_vec_pick(r);
                m.src0_reg = enc_vec_pick(r);
            }
            break;
        case WF_VS_BIN:
        case WF_VS_CMP:
            m.dst_reg = shape == WF_VS_CMP ? enc_vec_pick_mask(r) : enc_vec_pick(r);
            m.src0_reg = enc_vec_pick(r);
            m.src1_reg = enc_vec_pick(r);
            if (mem)
            {
                m.src1_reg = BUSTER_WF_ENC_TEST_NONE;
                enc_vec_pick_mem(r, &m, &m.src1_reg, &m.idx_reg, imm, false);
            }
            break;
        case WF_VS_TRI:
            m.dst_reg = enc_vec_pick(r);
            m.src0_reg = m.dst_reg;
            m.src1_reg = enc_vec_pick(r);
            m.idx_reg = enc_vec_pick(r);
            if (mem)
            {
                m.idx_reg = BUSTER_WF_ENC_TEST_NONE;
                enc_vec_pick_mem(r, &m, &m.idx_reg, NULL, imm, false);
            }
            break;
        case WF_VS_K_MOV:
            m.dst_reg = enc_vec_pick_mask(r);
            m.src0_reg = enc_vec_pick_mask(r);
            if (mem)
            {
                m.src0_reg = BUSTER_WF_ENC_TEST_NONE;
                enc_vec_pick_mem(r, &m, &m.src0_reg, &m.src1_reg, imm, false);
            }
            break;
        case WF_VS_K_STORE:
            enc_vec_pick_mem(r, &m, &m.src0_reg, &m.src1_reg, imm, false);
            m.idx_reg = enc_vec_pick_mask(r);
            break;
        case WF_VS_K_FROM_G:
            m.dst_reg = enc_vec_pick_mask(r);
            m.src0_reg = enc_pick_reg(r, false);
            break;
        case WF_VS_K_TO_G:
            m.dst_reg = enc_pick_reg(r, false);
            m.src0_reg = enc_vec_pick_mask(r);
            break;
        case WF_VS_K_UN:
            m.dst_reg = enc_vec_pick_mask(r);
            m.src0_reg = enc_vec_pick_mask(r);
            break;
        case WF_VS_K_BIN:
            m.dst_reg = enc_vec_pick_mask(r);
            m.src0_reg = enc_vec_pick_mask(r);
            m.src1_reg = enc_vec_pick_mask(r);
            break;
        case WF_VS_K_TEST:
            m.src0_reg = enc_vec_pick_mask(r);
            m.src1_reg = enc_vec_pick_mask(r);
            break;
        default:
            break;
    }
    if (imm)
    {
        const int32_t x = (int32_t)enc_random(r, v->imms);
        m.disp = mem ? m.disp : x;
        m.imm32 = mem ? x : 0;
    }
    if (mem && v->repeat != 0u && enc_random(r, 3u) == 0u)
    {
        m.flags |= BUSTER_WF_VI_F_REPEAT;
    }
    if (mem && !masks && (m.flags & BUSTER_WF_ENC_F_MEM_TPOFF) != BUSTER_WF_PMOP_F_MEM_RIP && enc_random(r, 2u) == 0u)
    {
        m.disp = enc_vec_pick_disp(r, enc_vec_unit(&m));
    }
    if (lanes)
    {
        m.cc_scale |= (uint8_t)(1u + enc_random(r, 7u));
    }
    else if (!masks && (v->flags & BUSTER_WF_EV_UNMASKED) == 0u && enc_random(r, 2u) == 0u)
    {
        const bool to_mask_or_mem = shape == WF_VS_CMP || shape == WF_VS_STORE || (shape == WF_VS_NARROW && mem);
        m.cc_scale |= (uint8_t)(1u + enc_random(r, 7u));
        m.cc_scale |= !to_mask_or_mem && enc_random(r, 2u) == 0u ? BUSTER_WF_VI_CS_ZERO : 0u;
    }
    return m;
}

static void enc_vec_build(EncStream* s, uint32_t draws, uint64_t seed)
{
    EncRandom r = {
        .state = seed,
    };
    enc_begin(s);
    for (uint32_t vi = 0u; vi < WF_VI_COUNT; vi += 1u)
    {
        for (uint32_t k = 0u; k < draws; k += 1u)
        {
            enc_push(s, enc_vec_make(&r, vi, 0u));
        }
    }
    enc_end(s);
}

// ---------------------------------------------------------------------------
// Features: the encoder takes an instruction exactly where GNU as does
// ---------------------------------------------------------------------------

typedef struct EncFeature EncFeature;
struct EncFeature
{
    uint64_t isa;
    const char* arch;
};

static const EncFeature enc_vec_features[] = {
    { BUSTER_WF_ISA_AVX, "avx" },
    { BUSTER_WF_ISA_AVX2, "avx2" },
    { BUSTER_WF_ISA_FMA, "fma" },
    { BUSTER_WF_ISA_AVX512F, "avx512f" },
    { BUSTER_WF_ISA_AVX512BW, "avx512bw" },
    { BUSTER_WF_ISA_AVX512DQ, "avx512dq" },
    { BUSTER_WF_ISA_AVX512VL, "avx512vl" },
    { BUSTER_WF_ISA_AVX512VBMI, "avx512vbmi" },
    { BUSTER_WF_ISA_AVX512VBMI2, "avx512_vbmi2" },
};
#define BUSTER_WF_ENC_FEATURES ((uint32_t)(sizeof(enc_vec_features) / sizeof(enc_vec_features[0])))

// Moves every vector register of M past the first 16, or below them.
static void enc_vec_registers(WfOptPhysMop* m, bool far)
{
    uint8_t* const regs[4] = { &m->dst_reg, &m->src0_reg, &m->src1_reg, &m->idx_reg };
    for (uint32_t k = 0u; k < 4u; k += 1u)
    {
        if ((*regs[k] & 0x10u) != 0u && *regs[k] < 64u)
        {
            *regs[k] = (uint8_t)(far ? *regs[k] | 0x20u : *regs[k] & 0x1Fu);
        }
    }
}

// Every instruction at every length, with a register and with memory, in the first 16 registers and past them.
static void enc_vec_build_forms(EncStream* s)
{
    EncRandom r = {
        .state = UINT64_C(6125),
    };
    enc_begin(s);
    for (uint32_t vi = 0u; vi < WF_VI_COUNT; vi += 1u)
    {
        const uint32_t widths = enc_vec_on_masks(vi) ? (vi == WF_VI_K_UNPACK ? 14u : 15u) : 16u * enc_vecs[vi].lengths;
        for (uint32_t left = widths; left != 0u; left &= left - 1u)
        {
            uint32_t seen = 0u;
            for (uint32_t k = 0u; k < 24u && seen != 3u; k += 1u)
            {
                WfOptPhysMop m = enc_vec_make(&r, vi, left & (0u - left));
                const uint32_t kind = (m.flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u ? 2u : 1u;
                if ((seen & kind) == 0u && (m.flags & BUSTER_WF_ENC_F_MEM_TPOFF) == 0u)
                {
                    seen |= kind;
                    m.cc_scale &= (uint8_t)(enc_vec_shapes[vi] == WF_VS_GATHER || enc_vec_shapes[vi] == WF_VS_SCATTER ? 0xF7u : 0xF0u);
                    m.flags &= (uint8_t)~BUSTER_WF_VI_F_REPEAT;
                    enc_vec_registers(&m, false);
                    enc_push(s, m);
                    enc_vec_registers(&m, true);
                    enc_push(s, m);
                }
            }
        }
    }
    enc_end(s);
}

// Which of the stream's instructions GNU as takes with the features ISA, one byte each. False when it can't be asked.
static bool enc_vec_ask_as(const EncTools* tools, const EncStream* s, uint64_t isa, uint8_t* takes)
{
    char asm_path[128];
    char out_path[128];
    snprintf(asm_path, sizeof(asm_path), "%s/features-%llx.s", tools->dir, (unsigned long long)isa);
    snprintf(out_path, sizeof(out_path), "%s/features-%llx.o", tools->dir, (unsigned long long)isa);
    FILE* const f = fopen(asm_path, "w");
    bool ok = f != NULL;
    uint32_t before = 1u;
    if (ok)
    {
        fprintf(f, "\t.arch generic64\n");
        for (uint32_t k = 0u; k < BUSTER_WF_ENC_FEATURES; k += 1u)
        {
            if ((isa & enc_vec_features[k].isa) != 0u)
            {
                fprintf(f, "\t.arch .%s\n", enc_vec_features[k].arch);
                before += 1u;
            }
        }
        for (uint32_t i = 0u; i < s->op_count; i += 1u)
        {
            fprintf(f, "\t%s\n", enc_vec_print(&s->ops[i], false).s);
        }
        ok = ferror(f) == 0;
        ok = fclose(f) == 0 && ok;
    }
    // A line that as refuses is an error with its number, and as exits with 1. The last line says that it ran.
    char* argv[] = { (char*)"/bin/sh", (char*)"-c", (char*)"\"$0\" -o \"$2\" \"$1\" 2>&1; echo status $?", (char*)tools->as, asm_path, out_path, NULL };
    char* const said = ok ? wf_obj_run(argv, NULL, 0u) : NULL;
    ok = said != NULL && (strstr(said, "status 0") != NULL || strstr(said, "status 1") != NULL);
    memset(takes, 1, s->op_count);
    for (const char* line = said; ok && line != NULL && *line != '\0'; line = strchr(line, '\n') != NULL ? strchr(line, '\n') + 1 : NULL)
    {
        const char* const colon = strncmp(line, asm_path, strlen(asm_path)) == 0 ? line + strlen(asm_path) : NULL;
        const uint32_t number = colon != NULL && *colon == ':' ? (uint32_t)strtoul(colon + 1, NULL, 10) : 0u;
        if (number > before && number - before - 1u < s->op_count)
        {
            takes[number - before - 1u] = 0u;
        }
        ok = number == 0u || number > before; // it knows each feature's name
    }
    if (!ok)
    {
        fprintf(stderr, "features: '%s' doesn't run: %s\n", tools->as, said != NULL ? said : "no output");
    }
    free(said);
    (void)unlink(asm_path);
    (void)unlink(out_path);
    return ok;
}

static bool enc_vec_takes(const WfOptPhysMop* m, uint64_t isa, WfOptEncWork* work)
{
    uint8_t out[16u + BUSTER_WF_ENC_OUT_SLACK];
    WfOptEncReloc rel;
    const WfOptEncJob job = {
        .ops = m,
        .op_count = 1u,
        .out = out,
        .out_cap = sizeof(out),
        .relocs = &rel,
        .reloc_cap = 1u,
        .isa = isa,
    };
    return wf_opt_enc_job(&job, work).status == WF_ENC_OK;
}

// Every combination of the features that some instruction needs: those before AVX512F with none of the ones after it, and the
// two VBMI ones only with AVX512BW, which GNU as takes them to imply.
static bool enc_vec_test_features(const EncTools* tools, WfOptEncWork* work, bool quiet)
{
    EncStream s;
    memset(&s, 0, sizeof(s));
    enc_vec_build_forms(&s);
    uint8_t* const takes = (uint8_t*)malloc((size_t)s.op_count + 1u);
    const uint64_t vex = BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_AVX2 | BUSTER_WF_ISA_FMA;
    bool ok = takes != NULL;
    uint32_t sets = 0u;
    uint64_t taken = 0u;
    uint64_t refused = 0u;
    uint32_t manual = 0u;
    for (uint32_t set = 0u; set < 5u + 32u && ok; set += 1u)
    {
        static const uint64_t early[5] = {
            0u,
            BUSTER_WF_ISA_AVX,
            BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_AVX2,
            BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_FMA,
            BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_AVX2 | BUSTER_WF_ISA_FMA,
        };
        uint64_t isa = set < 5u ? early[set] : vex | BUSTER_WF_ISA_AVX512F;
        for (uint32_t k = 0u; k < 5u && set >= 5u; k += 1u)
        {
            isa |= (((set - 5u) >> k) & 1u) != 0u ? enc_vec_features[4u + k].isa : 0u;
        }
        if ((isa & (BUSTER_WF_ISA_AVX512VBMI | BUSTER_WF_ISA_AVX512VBMI2)) != 0u && (isa & BUSTER_WF_ISA_AVX512BW) == 0u)
        {
            continue;
        }
        ok = enc_vec_ask_as(tools, &s, isa, takes);
        uint32_t wrong = 0u;
        for (uint32_t i = 0u; i < s.op_count && ok; i += 1u)
        {
            const WfOptPhysMop* const m = &s.ops[i];
            const bool ours = enc_vec_takes(m, isa, work);
            const bool lax = (enc_vecs[wf_vi_of(m->op, m->cc_scale)].flags & BUSTER_WF_EV_LAX) != 0u && (isa & BUSTER_WF_ISA_AVX512F) != 0u &&
                             (isa & BUSTER_WF_ISA_AVX512VL) == 0u && m->width < 64u && !enc_vec_fits_vex(m);
            const bool same = ours == (takes[i] != 0u && !lax);
            manual += lax ? 1u : 0u;
            taken += ours ? 1u : 0u;
            refused += ours ? 0u : 1u;
            wrong += same ? 0u : 1u;
            if (!same && wrong <= 12u)
            {
                fprintf(stderr, "features %#llx: the encoder %s '%s' and %s\n", (unsigned long long)isa, ours ? "takes" : "refuses", enc_vec_print(m, false).s,
                        lax ? "the manual doesn't" : takes[i] != 0u ? "GNU as takes it" : "GNU as refuses it");
            }
        }
        ok = ok && wrong == 0u;
        sets += 1u;
    }
    if (ok && !quiet)
    {
        printf("  features   %u instructions, %u ops under %u sets of features: %llu taken and %llu refused, as GNU as does, but for %u refused by the manual\n",
               (uint32_t)WF_VI_COUNT, s.op_count, sets, (unsigned long long)taken, (unsigned long long)refused, manual);
    }
    free(takes);
    enc_free(&s);
    return ok;
}

// ---------------------------------------------------------------------------
// Refusals
// ---------------------------------------------------------------------------

typedef struct EncVecRefusal EncVecRefusal;
struct EncVecRefusal
{
    const char* what;
    uint32_t vi;
    WfOptPhysMop m; // op and cc_scale's top bits come from vi
};

static bool enc_vec_test_refusals(WfOptEncWork* work, bool quiet)
{
    const uint8_t none = BUSTER_WF_ENC_TEST_NONE;
    const uint8_t mem = BUSTER_WF_PMOP_F_HAS_MEM;
    const uint8_t rip = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_PMOP_F_MEM_RIP;
    const uint8_t tpoff = BUSTER_WF_PMOP_F_HAS_MEM | BUSTER_WF_ENC_F_MEM_TPOFF;
    const uint8_t same = BUSTER_WF_VI_F_REPEAT;
    const uint8_t v = 16u;
    const uint8_t k = 32u;
    const uint8_t zero = BUSTER_WF_VI_CS_ZERO;
    const EncVecRefusal cases[] = {
        { "a number past the last instruction", WF_VI_COUNT, { 0u, 64u, 0u, 0u, v, v, v, none, 0, 0 } },
        { "a width of 8", WF_VI_ADD_D, { 0u, 8u, 0u, 0u, v, v, v, none, 0, 0 } },
        { "a width of 48", WF_VI_ADD_D, { 0u, 48u, 0u, 0u, v, v, v, none, 0, 0 } },
        { "a width of 66", WF_VI_ADD_D, { 0u, 66u, 0u, 0u, v, v, v, none, 0, 0 } },
        { "a width of 128", WF_VI_ADD_D, { 0u, 128u, 0u, 0u, v, v, v, none, 0, 0 } },
        { "16 bytes where the shortest form has 32", WF_VI_PERM_D, { 0u, 16u, 0u, 0u, v, v, v, none, 0, 0 } },
        { "32 bytes where the only form has 64", WF_VI_GET_32, { 0u, 32u, 0u, 0u, v, v, none, none, 1, 0 } },
        { "a mask of 3 bytes", WF_VI_K_AND, { 0u, 3u, 0u, 0u, k, k, k, none, 0, 0 } },
        { "a mask of 16 bytes", WF_VI_K_AND, { 0u, 16u, 0u, 0u, k, k, k, none, 0, 0 } },
        { "halves for a mask of 1 byte", WF_VI_K_UNPACK, { 0u, 1u, 0u, 0u, k, k, k, none, 0, 0 } },
        { "no result", WF_VI_ADD_D, { 0u, 64u, 0u, 0u, none, v, v, none, 0, 0 } },
        { "no first source", WF_VI_ADD_D, { 0u, 64u, 0u, 0u, v, none, v, none, 0, 0 } },
        { "no second source", WF_VI_ADD_D, { 0u, 64u, 0u, 0u, v, v, none, none, 0, 0 } },
        { "a general register as a vector", WF_VI_ADD_D, { 0u, 64u, 0u, 0u, v, 3u, v, none, 0, 0 } },
        { "a mask as a vector", WF_VI_ADD_D, { 0u, 64u, 0u, 0u, v, v, k, none, 0, 0 } },
        { "a vector as a mask", WF_VI_CMP_UD, { 0u, 64u, 0u, 0u, v, v, v, none, 1, 0 } },
        { "a vector as a general register", WF_VI_REPEAT_GD, { 0u, 64u, 0u, 0u, v, v, none, none, 0, 0 } },
        { "a vector as the source mask", WF_VI_K_AND, { 0u, 8u, 0u, 0u, k, v, k, none, 0, 0 } },
        { "register 40", WF_VI_K_AND, { 0u, 8u, 0u, 0u, 40u, k, k, none, 0, 0 } },
        { "register 47", WF_VI_ADD_D, { 0u, 64u, 0u, 0u, v, 47u, v, none, 0, 0 } },
        { "register 64", WF_VI_ADD_D, { 0u, 64u, 0u, 0u, v, v, 64u, none, 0, 0 } },
        { "register 40 where there is no operand", WF_VI_ADD_D, { 0u, 64u, 0u, 0u, v, v, v, 40u, 0, 0 } },
        { "a load without memory", WF_VI_LOAD_D, { 0u, 64u, 0u, 0u, v, 1u, none, none, 0, 0 } },
        { "a move with memory", WF_VI_MOV_D, { 0u, 64u, 0u, mem, v, 1u, none, none, 0, 0 } },
        { "memory where there is no form", WF_VI_REPEAT_GD, { 0u, 64u, 0u, mem, v, 1u, none, none, 0, 0 } },
        { "no base", WF_VI_LOAD_D, { 0u, 64u, 0u, mem, v, none, none, none, 0, 0 } },
        { "a vector as the base", WF_VI_LOAD_D, { 0u, 64u, 0u, mem, v, v, none, none, 0, 0 } },
        { "rsp as the index", WF_VI_LOAD_D, { 0u, 64u, 0u, mem, v, 1u, BUSTER_WF_B2_GPR_RSP, none, 0, 0 } },
        { "a vector as a plain index", WF_VI_LOAD_D, { 0u, 64u, 0u, mem, v, 1u, v, none, 0, 0 } },
        { "an index beside rip", WF_VI_LOAD_D, { 0u, 64u, 0u, rip, v, none, 1u, none, 0, 0 } },
        { "an immediate beside rip", WF_VI_TERN_D, { 0u, 64u, 0u, rip, v, v, v, none, 0, 1 } },
        { "an immediate beside a thread-local symbol", WF_VI_TERN_D, { 0u, 64u, 0u, tpoff, v, v, v, 1u, 0, 4 } },
        { "a third operand in another register than the result", WF_VI_MADD231_PS, { 0u, 64u, 0u, 0u, v, v + 1u, v, v, 0, 0 } },
        { "a gather without a mask", WF_VI_GATHER_DD, { 0u, 64u, 0u, mem, v, 1u, v + 1u, none, 0, 0 } },
        { "a gather into its index", WF_VI_GATHER_DD, { 0u, 64u, 1u, mem, v, 1u, v, none, 0, 0 } },
        { "a gather that zeroes", WF_VI_GATHER_DD, { 0u, 64u, (uint8_t)(zero | 1u), mem, v, 1u, v + 1u, none, 0, 0 } },
        { "a gather with a general index", WF_VI_GATHER_DD, { 0u, 64u, 1u, mem, v, 1u, 2u, none, 0, 0 } },
        { "a gather without an index", WF_VI_GATHER_DD, { 0u, 64u, 1u, mem, v, 1u, none, none, 0, 0 } },
        { "a gather beside rip", WF_VI_GATHER_DD, { 0u, 64u, 1u, rip, v, none, v + 1u, none, 0, 0 } },
        { "a gather of one repeated element", WF_VI_GATHER_DD, { 0u, 64u, 1u, (uint8_t)(mem | same), v, 1u, v + 1u, none, 0, 0 } },
        { "a scatter without a mask", WF_VI_SCATTER_DD, { 0u, 64u, 0u, mem, none, 1u, v + 1u, v, 0, 0 } },
        { "a scatter that zeroes", WF_VI_SCATTER_DD, { 0u, 64u, (uint8_t)(zero | 1u), mem, none, 1u, v + 1u, v, 0, 0 } },
        { "zeroing without a mask", WF_VI_ADD_D, { 0u, 64u, zero, 0u, v, v, v, none, 0, 0 } },
        { "a store that zeroes", WF_VI_STORE_D, { 0u, 64u, (uint8_t)(zero | 1u), mem, none, 1u, none, v, 0, 0 } },
        { "a comparison that zeroes", WF_VI_CMP_UD, { 0u, 64u, (uint8_t)(zero | 1u), 0u, k, v, v, none, 1, 0 } },
        { "a compression to memory that zeroes", WF_VI_COMPRESS_D, { 0u, 64u, (uint8_t)(zero | 1u), mem, none, 1u, none, v, 0, 0 } },
        { "a truncation to memory that zeroes", WF_VI_TRUNC_DB, { 0u, 64u, (uint8_t)(zero | 1u), mem, none, 1u, none, v, 0, 0 } },
        { "a masked operation on masks", WF_VI_K_AND, { 0u, 8u, 1u, 0u, k, k, k, none, 0, 0 } },
        { "a masked move from a general register", WF_VI_FROM_GD, { 0u, 16u, 1u, 0u, v, 1u, none, none, 0, 0 } },
        { "one repeated register", WF_VI_ADD_D, { 0u, 64u, 0u, same, v, v, v, none, 0, 0 } },
        { "one repeated byte", WF_VI_ADD_B, { 0u, 64u, 0u, (uint8_t)(mem | same), v, v, 1u, none, 0, 0 } },
        { "a load of one repeated element", WF_VI_LOAD_D, { 0u, 64u, 0u, (uint8_t)(mem | same), v, 1u, none, none, 0, 0 } },
        { "a repeated element that is one already", WF_VI_REPEAT_D, { 0u, 64u, 0u, (uint8_t)(mem | same), v, 1u, none, none, 0, 0 } },
        { "a repeated element of a mask", WF_VI_K_MOV, { 0u, 8u, 0u, (uint8_t)(mem | same), k, 1u, none, none, 0, 0 } },
    };
    const uint32_t count = (uint32_t)(sizeof(cases) / sizeof(cases[0]));
    static const uint32_t places[] = { 0u, 1u, 15u, 16u, 63u, 64u, 127u, 129u };
    const WfOptPhysMop scalar = { WF_MOP2_ADD_RR, 8u, 0u, 0u, 1u, 1u, 2u, none, 0, 0 };
    const WfOptPhysMop vector = { wf_vi_op(WF_VI_ADD_D), 64u, wf_vi_cs(WF_VI_ADD_D), 0u, v, v, v, none, 0, 0 };
    uint8_t out[2048];
    WfOptEncReloc relocs[64];
    WfOptPhysMop ops[130];
    bool ok = true;
    for (uint32_t c = 0u; c < count && ok; c += 1u)
    {
        for (uint32_t p = 0u; p < 2u * (uint32_t)(sizeof(places) / sizeof(places[0])) && ok; p += 1u)
        {
            const uint32_t place = places[p / 2u];
            for (uint32_t i = 0u; i < 130u; i += 1u)
            {
                ops[i] = (p & 1u) != 0u && i % 3u == 0u ? vector : scalar;
            }
            ops[place] = cases[c].m;
            ops[place].op = wf_vi_op(cases[c].vi);
            ops[place].cc_scale |= wf_vi_cs(cases[c].vi);
            const WfOptEncJob job = {
                .ops = ops,
                .op_count = 130u,
                .out = out,
                .out_cap = sizeof(out),
                .relocs = relocs,
                .reloc_cap = 64u,
                .isa = BUSTER_WF_ENC_ISA_ALL,
            };
            const WfOptEncResult r = wf_opt_enc_job(&job, work);
            ok = r.status == WF_ENC_ERR_OP && r.fail_op == place;
            if (!ok)
            {
                fprintf(stderr, "refusal: %s at op %u: status %u at op %u\n", cases[c].what, place, r.status, r.fail_op);
            }
        }
    }
    if (ok && !quiet)
    {
        printf("  refusals   %u kinds of vector op, each at %zu places\n", count, sizeof(places) / sizeof(places[0]));
    }
    return ok;
}

// Whether the encoder refuses M, which WHAT makes wrong.
static bool enc_vec_refuses(const WfOptPhysMop* m, const char* what, WfOptEncWork* work, uint32_t* tried)
{
    const bool ok = !enc_vec_takes(m, BUSTER_WF_ENC_ISA_ALL, work);
    *tried += 1u;
    if (!ok)
    {
        fprintf(stderr, "refusal: %s: op=%u w=%u cs=%#x fl=%#x regs=%u,%u,%u,%u, instruction %u (%s)\n", what, m->op, m->width, m->cc_scale, m->flags,
                m->dst_reg, m->src0_reg, m->src1_reg, m->idx_reg, wf_vi_of(m->op, m->cc_scale), enc_vecs[wf_vi_of(m->op, m->cc_scale)].evex);
    }
    return ok;
}

// Every instruction made wrong in each way that its row of the table rules out: another length, a mask, zeroing or a repeated
// element that it doesn't take, memory where it has none and none where it needs it, no mask where it needs one, and a register
// of another class or none in each place it reads.
static bool enc_vec_test_illegal(WfOptEncWork* work, bool quiet)
{
    EncRandom r = {
        .state = UINT64_C(61252),
    };
    uint32_t tried = 0u;
    bool ok = true;
    // The numbers past the last instruction, at every width and with registers of each class.
    for (uint32_t k = 0u; k < (256u - WF_VI_COUNT) * 256u * 3u && ok; k += 1u)
    {
        const uint32_t vi = WF_VI_COUNT + k / (256u * 3u);
        const uint8_t reg = (uint8_t)(1u + 16u * (k % 3u));
        const WfOptPhysMop m = { wf_vi_op(vi), (uint8_t)(k / 3u % 256u), wf_vi_cs(vi), 0u, reg, reg, reg, reg, 0, 0 };
        ok = !enc_vec_takes(&m, BUSTER_WF_ENC_ISA_ALL, work);
        tried += 1u;
        if (!ok)
        {
            fprintf(stderr, "refusal: number %u, which is no instruction, of width %u\n", vi, m.width);
        }
    }
    for (uint32_t vi = 0u; vi < WF_VI_COUNT && ok; vi += 1u)
    {
        const EncVec* const v = &enc_vecs[vi];
        const uint8_t shape = enc_vec_shapes[vi];
        const bool masks = enc_vec_on_masks(vi);
        const bool lanes = shape == WF_VS_GATHER || shape == WF_VS_SCATTER;
        const bool unmasked = masks || (v->flags & BUSTER_WF_EV_UNMASKED) != 0u;
        for (uint32_t k = 0u; k < 12u && ok; k += 1u)
        {
            const WfOptPhysMop good = enc_vec_make(&r, vi, 0u);
            const bool mem = (good.flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u;
            const bool to_mask_or_mem = shape == WF_VS_CMP || shape == WF_VS_STORE || (shape == WF_VS_NARROW && mem);
            const bool zeroes = !unmasked && !lanes && !to_mask_or_mem;
            WfOptPhysMop m = good;
            ok = enc_vec_takes(&good, BUSTER_WF_ENC_ISA_ALL, work);
            if (!ok)
            {
                fprintf(stderr, "the encoder refuses '%s'\n", enc_vec_print(&good, false).s);
            }
            for (uint32_t width = 0u; width < 256u && ok; width += 1u)
            {
                const bool one_bit = width != 0u && (width & (width - 1u)) == 0u;
                const bool taken = one_bit && (masks ? width <= 8u && !(vi == WF_VI_K_UNPACK && width == 1u) : width >= 16u && width <= 64u && (v->lengths & (width >> 4)) != 0u);
                m.width = (uint8_t)width;
                ok = taken || enc_vec_refuses(&m, "another length", work, &tried);
            }
            m = good;
            m.cc_scale = (uint8_t)((m.cc_scale & 0xF0u) | 3u);
            ok = ok && (!unmasked || enc_vec_refuses(&m, "a mask", work, &tried));
            m.cc_scale |= BUSTER_WF_VI_CS_ZERO;
            ok = ok && (zeroes || enc_vec_refuses(&m, "zeroing", work, &tried));
            m.cc_scale &= (uint8_t)~7u;
            ok = ok && enc_vec_refuses(&m, "zeroing without a mask", work, &tried);
            m.cc_scale &= (uint8_t)~BUSTER_WF_VI_CS_ZERO;
            ok = ok && (!lanes || enc_vec_refuses(&m, "no mask", work, &tried));
            m = good;
            m.flags |= BUSTER_WF_VI_F_REPEAT;
            ok = ok && ((mem && v->repeat != 0u) || enc_vec_refuses(&m, "a repeated element", work, &tried));
            m = good;
            m.flags ^= BUSTER_WF_PMOP_F_HAS_MEM;
            const bool has_both = shape == WF_VS_UN || shape == WF_VS_BIN || shape == WF_VS_CMP || shape == WF_VS_TRI || shape == WF_VS_SHIFT ||
                                  shape == WF_VS_NARROW || shape == WF_VS_K_MOV;
            ok = ok && (has_both || enc_vec_refuses(&m, mem ? "no memory" : "memory", work, &tried));
            m = good;
            m.src0_reg = m.dst_reg ^ 1u;
            ok = ok && (shape != WF_VS_TRI || enc_vec_refuses(&m, "a result in another register", work, &tried));

            // A register that is read or written, one of each other class and one that is none. A missing base is one of these, a
            // missing index is right, and a thread-local symbol needs no base.
            const bool symbol = (good.flags & (BUSTER_WF_PMOP_F_MEM_RIP | BUSTER_WF_PMOP_F_MEM_FRAME)) != 0u;
            for (uint32_t place = 0u; place < 4u && ok; place += 1u)
            {
                static const uint8_t others[] = { 3u, 19u, 35u, 43u, 51u, 77u, 127u, BUSTER_WF_ENC_TEST_NONE };
                const uint8_t was = place == 0u ? good.dst_reg : (place == 1u ? good.src0_reg : (place == 2u ? good.src1_reg : good.idx_reg));
                const bool in_address = mem && ((shape == WF_VS_BIN || shape == WF_VS_CMP) ? place >= 2u : shape == WF_VS_TRI ? place == 3u : (place == 1u || place == 2u));
                const uint32_t kind = was < 16u ? 0u : (was >= 32u && was < 40u ? 2u : 1u);
                for (uint32_t o = 0u; o < sizeof(others) && ok && was != BUSTER_WF_ENC_TEST_NONE; o += 1u)
                {
                    const uint32_t other = others[o] < 16u ? 0u : (others[o] >= 32u && others[o] < 40u ? 2u : (others[o] >= 40u && others[o] < 48u) || others[o] >= 64u ? 3u : 1u);
                    const bool may_be_absent = others[o] == BUSTER_WF_ENC_TEST_NONE && in_address && (symbol || (!lanes && kind == 0u));
                    m = good;
                    m.dst_reg = place == 0u ? others[o] : m.dst_reg;
                    m.src0_reg = place == 1u ? others[o] : m.src0_reg;
                    m.src1_reg = place == 2u ? others[o] : m.src1_reg;
                    m.idx_reg = place == 3u ? others[o] : m.idx_reg;
                    m.src0_reg = shape == WF_VS_TRI && place == 0u ? others[o] : m.src0_reg;
                    const bool beyond = (v->flags & BUSTER_WF_EV_VEX) != 0u && others[o] >= BUSTER_WF_B2_XMM_HIGH_BASE;
                    ok = (other == kind && !beyond) || may_be_absent || enc_vec_refuses(&m, "another class of register", work, &tried);
                }
            }
        }
    }
    if (ok && !quiet)
    {
        printf("  illegal    %u ops that an instruction's row rules out\n", tried);
    }
    return ok;
}

// What the drawn ops have to include, whatever the draws are: every index register of a gather and a scatter, among them the
// ones whose low bits are rsp's; every unit of the short displacement at both ends of its reach, a step past them and between
// two multiples, each in an op that only EVEX can encode; and the bases with encodings of their own.
static bool enc_vec_test_coverage(const EncStream* s, bool quiet)
{
    uint32_t indexes[2] = { 0u, 0u };
    uint32_t units[7] = { 0u };
    uint32_t bases = 0u;
    for (uint32_t i = 0u; i < s->op_count; i += 1u)
    {
        const WfOptPhysMop* const m = &s->ops[i];
        const uint32_t vi = wf_vi_of(m->op, m->cc_scale);
        const uint8_t shape = enc_vec_shapes[vi];
        const bool mem = (m->flags & BUSTER_WF_PMOP_F_HAS_MEM) != 0u;
        const bool plain = mem && (m->flags & BUSTER_WF_ENC_F_MEM_TPOFF) == 0u;
        if (shape == WF_VS_GATHER || shape == WF_VS_SCATTER)
        {
            indexes[shape == WF_VS_GATHER ? 0 : 1] |= UINT32_C(1) << (m->src1_reg >= BUSTER_WF_B2_XMM_HIGH_BASE ? m->src1_reg - 32u : m->src1_reg - 16u);
        }
        if (plain && !enc_vec_on_masks(vi) && !enc_vec_fits_vex(m))
        {
            const uint32_t unit = enc_vec_unit(m);
            const uint32_t which = (uint32_t)__builtin_ctz(unit);
            const int32_t steps = m->disp / (int32_t)unit;
            const bool exact = steps * (int32_t)unit == m->disp;
            const uint8_t base = shape == WF_VS_BIN || shape == WF_VS_CMP ? m->src1_reg : shape == WF_VS_TRI ? m->idx_reg : m->src0_reg;
            units[which] |= exact && steps == 127 ? 1u : 0u;
            units[which] |= exact && steps == -128 ? 2u : 0u;
            units[which] |= exact && steps == 128 ? 4u : 0u;
            units[which] |= exact && steps == -129 ? 8u : 0u;
            units[which] |= !exact && steps > -128 && steps < 127 ? 16u : 0u;
            bases |= m->disp == 0 && base < 16u ? UINT32_C(1) << base : 0u;
        }
    }
    bool ok = indexes[0] == UINT32_MAX && indexes[1] == UINT32_MAX && bases == 0xFFFFu;
    for (uint32_t k = 0u; k < 7u; k += 1u)
    {
        ok = ok && (units[k] | (k == 0u ? 16u : 0u)) == 31u; // every displacement is a multiple of 1
    }
    if (!ok || !quiet)
    {
        fprintf(ok ? stdout : stderr, "  coverage   index registers %#x and %#x, bases without a displacement %#x, the ends of units 1 to 64: %u %u %u %u %u %u %u%s\n",
                indexes[0], indexes[1], bases, units[0], units[1], units[2], units[3], units[4], units[5], units[6], ok ? "" : ", which is not all of them");
    }
    return ok;
}
