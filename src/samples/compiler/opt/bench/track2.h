// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared declarations for restored Track-2 plain loops, new legality fixture variants,
// C17 [static N] extent fixtures, and hand-written AVX-512 ceilings (#5521 M0.1, #4967-#4971).
#ifndef BUSTER_WF_OPT_BENCH_TRACK2_H
#define BUSTER_WF_OPT_BENCH_TRACK2_H

#include <stddef.h>
#include <stdint.h>

// Historical plain loops (optimizing-path-design-2026-12-12/ceilings/plain.c).
void plain_matmul_f32(size_t n, const float* restrict a, const float* restrict b, float* restrict c);
void plain_matmul_f32_nofma(size_t n, const float* restrict a, const float* restrict b, float* restrict c);
void plain_matmul_f64(size_t n, const double* restrict a, const double* restrict b, double* restrict c);
void plain_matmul_f64_nofma(size_t n, const double* restrict a, const double* restrict b, double* restrict c);
void plain_matvec_f32(size_t n, const float* restrict a, const float* restrict x, float* restrict y);
void plain_fir_f32(float* restrict y, const float* restrict x, const float* restrict h, size_t outputs, size_t taps);
void plain_fir_f32_nofma(float* restrict y, const float* restrict x, const float* restrict h, size_t outputs, size_t taps);
uint32_t plain_crc(const uint32_t* restrict table, uint32_t crc, const uint8_t* restrict p, size_t n);
size_t plain_compact_u8(uint8_t* restrict out, const uint8_t* restrict in, size_t n, uint8_t t);
size_t plain_compact_u64(uint64_t* restrict out, const uint64_t* restrict in, size_t n, uint64_t t);
void plain_lut64(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t* restrict table, size_t n);
void plain_lut256(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t* restrict table, size_t n);

// Historical naive loops (wavefront-opt-review-2026-12-12/ceilings/naive.c).
size_t naive_compact(uint32_t* restrict out, const uint32_t* restrict in, size_t n, uint32_t t);
size_t naive_compact_branchless(uint32_t* restrict out, const uint32_t* restrict in, size_t n, uint32_t t);
size_t naive_find(const uint8_t* p, size_t n, uint8_t c);
void naive_prefix_u32(uint32_t* a, size_t n);
void naive_prefix_u8(uint8_t* a, size_t n);
void naive_hist(uint32_t* restrict h, const uint8_t* restrict p, size_t n);
void naive_lut16(uint8_t* restrict out, const uint8_t* restrict in, size_t n);
void naive_bitrev8(uint8_t* restrict out, const uint8_t* restrict in, size_t n);
uint32_t naive_crc(const uint32_t* restrict table, uint32_t crc, const uint8_t* restrict p, size_t n);
void naive_matmul_ijk(size_t n, const float* restrict a, const float* restrict b, float* restrict c);
void naive_matmul_ikj(size_t n, const float* restrict a, const float* restrict b, float* restrict c);
void naive_sort16(uint32_t* a);

// New legality fixture variants (#5521 M0.1, #4967-#4971).
void t1_matmul_f32_norestrict(size_t n, const float* a, const float* b, float* c);
void t1_matmul_f64_norestrict(size_t n, const double* a, const double* b, double* c);
void t1_fir_f32_norestrict(float* y, const float* x, const float* h, size_t outputs, size_t taps);

size_t t2_compact_u8_norestrict(uint8_t* out, const uint8_t* in, size_t n, uint8_t t);
size_t t2_compact_u32_norestrict(uint32_t* out, const uint32_t* in, size_t n, uint32_t t);
size_t t2_compact_u64_norestrict(uint64_t* out, const uint64_t* in, size_t n, uint64_t t);

size_t t3_find_u8_bounded(const uint8_t* p, size_t n, uint8_t c);
size_t t3_find_u8_sentinel(const uint8_t* p, uint8_t c);

void t4_lut16_norestrict(uint8_t* out, const uint8_t* in, const uint8_t* table, size_t n);
void t4_lut64_norestrict(uint8_t* out, const uint8_t* in, const uint8_t* table, size_t n);
void t4_lut256_norestrict(uint8_t* out, const uint8_t* in, const uint8_t* table, size_t n);
void t4_lut16_static_obj(uint8_t* restrict out, const uint8_t* restrict in, size_t n);
void t4_lut64_static_obj(uint8_t* restrict out, const uint8_t* restrict in, size_t n);
void t4_lut256_static_obj(uint8_t* restrict out, const uint8_t* restrict in, size_t n);
void t4_lut16_ptr_arr(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t (*table)[16], size_t n);
void t4_lut64_ptr_arr(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t (*table)[64], size_t n);
void t4_lut256_ptr_arr(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t (*table)[256], size_t n);
void t4_lut256_decayed_param(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t table[256], size_t n);
void t4_lut256_unknown_ptr(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t* table, size_t n);

extern uint32_t g_t5_runtime_crc_tbl[256];
uint32_t t5_crc_unknown_ptr(const uint8_t* a, size_t n, const uint32_t* t);
uint32_t t5_crc_const_table(const uint8_t* p, size_t n, uint32_t crc);
uint32_t t5_crc_visible_runtime_obj(uint32_t crc, const uint8_t* p, size_t n);
uint32_t t5_crc_ptr_arr256(const uint32_t (*table)[256], uint32_t crc, const uint8_t* p, size_t n);

// Dedicated C17 [static N] extent-contract fixtures (track2_c17_static.c; Wavefront #5531 fixed in #5533).
void t4_lut16_c17_static(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t table[static 16], size_t n);
void t4_lut64_c17_static(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t table[static 64], size_t n);
void t4_lut256_c17_static(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t table[static 256], size_t n);
uint32_t t5_crc_c17_static256(const uint32_t table[static 256], uint32_t crc, const uint8_t* restrict p, size_t n);

// Hand-written AVX-512 ceilings (track2_hand.c, always built with CI clang -O3 -march=znver5).
void hand_matmul_f32(size_t n, const float* restrict a, const float* restrict b, float* restrict c, size_t block);
void hand_matmul_f32_nofma(size_t n, const float* restrict a, const float* restrict b, float* restrict c, size_t block);
void hand_matmul_f64(size_t n, const double* restrict a, const double* restrict b, double* restrict c, size_t block);
void hand_matmul_f64_nofma(size_t n, const double* restrict a, const double* restrict b, double* restrict c, size_t block);
void hand_matvec_f32(size_t n, const float* restrict a, const float* restrict x, float* restrict y);
void hand_fir_f32(float* restrict y, const float* restrict x, const float* restrict h, size_t outputs, size_t taps);
void hand_fir_f32_nofma(float* restrict y, const float* restrict x, const float* restrict h, size_t outputs, size_t taps);
int hand_crc_constants_ok(void);
uint32_t hand_crc(const uint32_t* restrict table, uint32_t crc, const uint8_t* restrict p, size_t n);
size_t hand_compact_u8(uint8_t* restrict out, const uint8_t* restrict in, size_t n, uint8_t t);
size_t hand_compact_u64(uint64_t* restrict out, const uint64_t* restrict in, size_t n, uint64_t t);
void hand_lut64(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t* restrict table, size_t n);
void hand_lut256(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t* restrict table, size_t n);

size_t best_compact_masked(uint32_t* restrict out, const uint32_t* restrict in, size_t n, uint32_t t);
size_t best_compact_fullstore(uint32_t* restrict out, const uint32_t* restrict in, size_t n, uint32_t t);
size_t best_find(const uint8_t* p, size_t n, uint8_t c);
size_t best_find_x4(const uint8_t* p, size_t n, uint8_t c);
void best_prefix_u32(uint32_t* a, size_t n);
void best_prefix_u8(uint8_t* a, size_t n);
void best_hist(uint32_t* restrict h, const uint8_t* restrict p, size_t n);
void best_lut16(uint8_t* restrict out, const uint8_t* restrict in, size_t n);
void best_bitrev8(uint8_t* restrict out, const uint8_t* restrict in, size_t n);
void best_matmul(size_t n, const float* restrict a, const float* restrict b, float* restrict c, float* restrict pack_a, float* restrict pack_b);
void best_sort16(uint32_t* a);

#endif
