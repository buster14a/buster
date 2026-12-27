// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Mandatory Track-2 legality fixture variants (#5521 M0.1, #4967-#4971):
//   - T1 (#4967): non-restrict matmul & FIR overlap variants
//   - T2 (#4968): non-restrict in-place (out == in) & overlapping (out != in) compaction
//   - T3 (#4969): bounded & sentinel early-exit byte scans
//   - T4 (#4970): non-restrict overlap (out = in + 1), known-size static array objects,
//                 pointer-to-known-array (*table)[N], and unknown-extent decayed-param/pointer refusal
//   - T5 (#4971): arbitrary-pointer unknown-extent refusal, constant IEEE CRC-32 table,
//                 provably 256-entry visible runtime array & (*table)[256] guarded fixtures
// Compiles cleanly under both CI clang (-O0/-O2/-O3) and Wavefront -O0.
#include "track2.h"

#define BUSTER_T2_NOINLINE __attribute__((noinline))

BUSTER_T2_NOINLINE void t1_matmul_f32_norestrict(size_t n, const float* a, const float* b, float* c)
{
    for (size_t i = 0; i < n; i += 1)
    {
        for (size_t j = 0; j < n; j += 1)
        {
            float s = 0.0f;
            for (size_t k = 0; k < n; k += 1)
            {
                s += a[i * n + k] * b[k * n + j];
            }
            c[i * n + j] = s;
        }
    }
}

BUSTER_T2_NOINLINE void t1_matmul_f64_norestrict(size_t n, const double* a, const double* b, double* c)
{
    for (size_t i = 0; i < n; i += 1)
    {
        for (size_t j = 0; j < n; j += 1)
        {
            double s = 0.0;
            for (size_t k = 0; k < n; k += 1)
            {
                s += a[i * n + k] * b[k * n + j];
            }
            c[i * n + j] = s;
        }
    }
}

BUSTER_T2_NOINLINE void t1_fir_f32_norestrict(float* y, const float* x, const float* h, size_t outputs, size_t taps)
{
    for (size_t i = 0; i < outputs; i += 1)
    {
        float s = 0.0f;
        for (size_t j = 0; j < taps; j += 1)
        {
            s += h[j] * x[i + j];
        }
        y[i] = s;
    }
}

BUSTER_T2_NOINLINE size_t t2_compact_u8_norestrict(uint8_t* out, const uint8_t* in, size_t n, uint8_t t)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

BUSTER_T2_NOINLINE size_t t2_compact_u32_norestrict(uint32_t* out, const uint32_t* in, size_t n, uint32_t t)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

BUSTER_T2_NOINLINE size_t t2_compact_u64_norestrict(uint64_t* out, const uint64_t* in, size_t n, uint64_t t)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i += 1)
    {
        if (in[i] < t)
        {
            out[k++] = in[i];
        }
    }
    return k;
}

BUSTER_T2_NOINLINE size_t t3_find_u8_bounded(const uint8_t* p, size_t n, uint8_t c)
{
    size_t i = 0;
    for (; i < n; i += 1)
    {
        if (p[i] == c)
        {
            break;
        }
    }
    return i;
}

BUSTER_T2_NOINLINE size_t t3_find_u8_sentinel(const uint8_t* p, uint8_t c)
{
    size_t i = 0;
    while (p[i] != c)
    {
        i += 1;
    }
    return i;
}

BUSTER_T2_NOINLINE void t4_lut16_norestrict(uint8_t* out, const uint8_t* in, const uint8_t* table, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = table[in[i] & 15u];
    }
}

BUSTER_T2_NOINLINE void t4_lut64_norestrict(uint8_t* out, const uint8_t* in, const uint8_t* table, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = table[in[i] & 63u];
    }
}

BUSTER_T2_NOINLINE void t4_lut256_norestrict(uint8_t* out, const uint8_t* in, const uint8_t* table, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = table[in[i]];
    }
}

static const uint8_t g_t4_tbl16[16] = {
    '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', 'E', 'F',
};

static const uint8_t g_t4_tbl64[64] = {
    'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O', 'P',
    'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z', 'a', 'b', 'c', 'd', 'e', 'f',
    'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v',
    'w', 'x', 'y', 'z', '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', '+', '/',
};

static const uint8_t g_t4_tbl256[256] = {
    0x63u, 0x7cu, 0x77u, 0x7bu, 0xf2u, 0x6bu, 0x6fu, 0xc5u, 0x30u, 0x01u, 0x67u, 0x2bu, 0xfeu, 0xd7u, 0xabu, 0x76u,
    0xcau, 0x82u, 0xc9u, 0x7du, 0xfau, 0x59u, 0x47u, 0xf0u, 0xadu, 0xd4u, 0xa2u, 0xafu, 0x9cu, 0xa4u, 0x72u, 0xc0u,
    0xb7u, 0xfdu, 0x93u, 0x26u, 0x36u, 0x3fu, 0xf7u, 0xccu, 0x34u, 0xa5u, 0xe5u, 0xf1u, 0x71u, 0xd8u, 0x31u, 0x15u,
    0x04u, 0xc7u, 0x23u, 0xc3u, 0x18u, 0x96u, 0x05u, 0x9au, 0x07u, 0x12u, 0x80u, 0xe2u, 0xebu, 0x27u, 0xb2u, 0x75u,
    0x09u, 0x83u, 0x2cu, 0x1au, 0x1bu, 0x6eu, 0x5au, 0xa0u, 0x52u, 0x3bu, 0xd6u, 0xb3u, 0x29u, 0xe3u, 0x2fu, 0x84u,
    0x53u, 0xd1u, 0x00u, 0xedu, 0x20u, 0xfcu, 0xb1u, 0x5bu, 0x6au, 0xcbu, 0xbeu, 0x39u, 0x4au, 0x4cu, 0x58u, 0xcfu,
    0xd0u, 0xefu, 0xaau, 0xfbu, 0x43u, 0x4du, 0x33u, 0x85u, 0x45u, 0xf9u, 0x02u, 0x7fu, 0x50u, 0x3cu, 0x9fu, 0xa8u,
    0x51u, 0xa3u, 0x40u, 0x8fu, 0x92u, 0x9du, 0x38u, 0xf5u, 0xbcu, 0xb6u, 0xdau, 0x21u, 0x10u, 0xffu, 0xf3u, 0xd2u,
    0xcdu, 0x0cu, 0x13u, 0xecu, 0x5fu, 0x97u, 0x44u, 0x17u, 0xc4u, 0xa7u, 0x7eu, 0x3du, 0x64u, 0x5du, 0x19u, 0x73u,
    0x60u, 0x81u, 0x4fu, 0xdcu, 0x22u, 0x2au, 0x90u, 0x88u, 0x46u, 0xeeu, 0xb8u, 0x14u, 0xdeu, 0x5eu, 0x0bu, 0xdbu,
    0xe0u, 0x32u, 0x3au, 0x0au, 0x49u, 0x06u, 0x24u, 0x5cu, 0xc2u, 0xd3u, 0xacu, 0x62u, 0x91u, 0x95u, 0xe4u, 0x79u,
    0xe7u, 0xc8u, 0x37u, 0x6du, 0x8du, 0xd5u, 0x4eu, 0xa9u, 0x6cu, 0x56u, 0xf4u, 0xeau, 0x65u, 0x7au, 0xaeu, 0x08u,
    0xbau, 0x78u, 0x25u, 0x2eu, 0x1cu, 0xa6u, 0xb4u, 0xc6u, 0xe8u, 0xddu, 0x74u, 0x1fu, 0x4bu, 0xbdu, 0x8bu, 0x8au,
    0x70u, 0x3eu, 0xb5u, 0x66u, 0x48u, 0x03u, 0xf6u, 0x0eu, 0x61u, 0x35u, 0x57u, 0xb9u, 0x86u, 0xc1u, 0x1du, 0x9eu,
    0xe1u, 0xf8u, 0x98u, 0x11u, 0x69u, 0xd9u, 0x8eu, 0x94u, 0x9bu, 0x1eu, 0x87u, 0xe9u, 0xceu, 0x55u, 0x28u, 0xdfu,
    0x8cu, 0xa1u, 0x89u, 0x0du, 0xbfu, 0xe6u, 0x42u, 0x68u, 0x41u, 0x99u, 0x2du, 0x0fu, 0xb0u, 0x54u, 0xbbu, 0x16u,
};

BUSTER_T2_NOINLINE void t4_lut16_static_obj(uint8_t* restrict out, const uint8_t* restrict in, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = g_t4_tbl16[in[i] & 15u];
    }
}

BUSTER_T2_NOINLINE void t4_lut64_static_obj(uint8_t* restrict out, const uint8_t* restrict in, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = g_t4_tbl64[in[i] & 63u];
    }
}

BUSTER_T2_NOINLINE void t4_lut256_static_obj(uint8_t* restrict out, const uint8_t* restrict in, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = g_t4_tbl256[in[i]];
    }
}

BUSTER_T2_NOINLINE void t4_lut16_ptr_arr(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t (*table)[16], size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = (*table)[in[i] & 15u];
    }
}

BUSTER_T2_NOINLINE void t4_lut64_ptr_arr(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t (*table)[64], size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = (*table)[in[i] & 63u];
    }
}

BUSTER_T2_NOINLINE void t4_lut256_ptr_arr(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t (*table)[256], size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = (*table)[in[i]];
    }
}

// Plain decayed C array parameter: decays to const uint8_t*, NO guaranteed 256-byte extent (must refuse speculative loads).
BUSTER_T2_NOINLINE void t4_lut256_decayed_param(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t table[256], size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = table[in[i]];
    }
}

BUSTER_T2_NOINLINE void t4_lut256_unknown_ptr(uint8_t* restrict out, const uint8_t* restrict in, const uint8_t* table, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        out[i] = table[in[i]];
    }
}

// T5: original #2743 arbitrary-pointer kernel (no proven 256-entry extent -> must refuse speculative 256-entry check).
BUSTER_T2_NOINLINE uint32_t t5_crc_unknown_ptr(const uint8_t* a, size_t n, const uint32_t* t)
{
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i += 1)
    {
        c = t[(c ^ a[i]) & 0xffu] ^ (c >> 8);
    }
    return ~c;
}

static const uint32_t g_t5_const_crc_tbl[256] = {
    0x00000000u, 0x77073096u, 0xee0e612cu, 0x990951bau, 0x076dc419u, 0x706af48fu, 0xe963a535u, 0x9e6495a3u,
    0x0edb8832u, 0x79dcb8a4u, 0xe0d5e91eu, 0x97d2d988u, 0x09b64c2bu, 0x7eb17cbdu, 0xe7b82d07u, 0x90bf1d91u,
    0x1db71064u, 0x6ab020f2u, 0xf3b97148u, 0x84be41deu, 0x1adad47du, 0x6ddde4ebu, 0xf4d4b551u, 0x83d385c7u,
    0x136c9856u, 0x646ba8c0u, 0xfd62f97au, 0x8a65c9ecu, 0x14015c4fu, 0x63066cd9u, 0xfa0f3d63u, 0x8d080df5u,
    0x3b6e20c8u, 0x4c69105eu, 0xd56041e4u, 0xa2677172u, 0x3c03e4d1u, 0x4b04d447u, 0xd20d85fdu, 0xa50ab56bu,
    0x35b5a8fau, 0x42b2986cu, 0xdbbbc9d6u, 0xacbcf940u, 0x32d86ce3u, 0x45df5c75u, 0xdcd60dcfu, 0xabd13d59u,
    0x26d930acu, 0x51de003au, 0xc8d75180u, 0xbfd06116u, 0x21b4f4b5u, 0x56b3c423u, 0xcfba9599u, 0xb8bda50fu,
    0x2802b89eu, 0x5f058808u, 0xc60cd9b2u, 0xb10be924u, 0x2f6f7c87u, 0x58684c11u, 0xc1611dabu, 0xb6662d3du,
    0x76dc4190u, 0x01db7106u, 0x98d220bcu, 0xefd5102au, 0x71b18589u, 0x06b6b51fu, 0x9fbfe4a5u, 0xe8b8d433u,
    0x7807c9a2u, 0x0f00f934u, 0x9609a88eu, 0xe10e9818u, 0x7f6a0dbbu, 0x086d3d2du, 0x91646c97u, 0xe6635c01u,
    0x6b6b51f4u, 0x1c6c6162u, 0x856530d8u, 0xf262004eu, 0x6c0695edu, 0x1b01a57bu, 0x8208f4c1u, 0xf50fc457u,
    0x65b0d9c6u, 0x12b7e950u, 0x8bbeb8eau, 0xfcb9887cu, 0x62dd1ddfu, 0x15da2d49u, 0x8cd37cf3u, 0xfbd44c65u,
    0x4db26158u, 0x3ab551ceu, 0xa3bc0074u, 0xd4bb30e2u, 0x4adfa541u, 0x3dd895d7u, 0xa4d1c46du, 0xd3d6f4fbu,
    0x4369e96au, 0x346ed9fcu, 0xad678846u, 0xda60b8d0u, 0x44042d73u, 0x33031de5u, 0xaa0a4c5fu, 0xdd0d7cc9u,
    0x5005713cu, 0x270241aau, 0xbe0b1010u, 0xc90c2086u, 0x5768b525u, 0x206f85b3u, 0xb966d409u, 0xce61e49fu,
    0x5edef90eu, 0x29d9c998u, 0xb0d09822u, 0xc7d7a8b4u, 0x59b33d17u, 0x2eb40d81u, 0xb7bd5c3bu, 0xc0ba6cadu,
    0xedb88320u, 0x9abfb3b6u, 0x03b6e20cu, 0x74b1d29au, 0xead54739u, 0x9dd277afu, 0x04db2615u, 0x73dc1683u,
    0xe3630b12u, 0x94643b84u, 0x0d6d6a3eu, 0x7a6a5aa8u, 0xe40ecf0bu, 0x9309ff9du, 0x0a00ae27u, 0x7d079eb1u,
    0xf00f9344u, 0x8708a3d2u, 0x1e01f268u, 0x6906c2feu, 0xf762575du, 0x806567cbu, 0x196c3671u, 0x6e6b06e7u,
    0xfed41b76u, 0x89d32be0u, 0x10da7a5au, 0x67dd4accu, 0xf9b9df6fu, 0x8ebeeff9u, 0x17b7be43u, 0x60b08ed5u,
    0xd6d6a3e8u, 0xa1d1937eu, 0x38d8c2c4u, 0x4fdff252u, 0xd1bb67f1u, 0xa6bc5767u, 0x3fb506ddu, 0x48b2364bu,
    0xd80d2bdau, 0xaf0a1b4cu, 0x36034af6u, 0x41047a60u, 0xdf60efc3u, 0xa867df55u, 0x316e8eefu, 0x4669be79u,
    0xcb61b38cu, 0xbc66831au, 0x256fd2a0u, 0x5268e236u, 0xcc0c7795u, 0xbb0b4703u, 0x220216b9u, 0x5505262fu,
    0xc5ba3bbeu, 0xb2bd0b28u, 0x2bb45a92u, 0x5cb36a04u, 0xc2d7ffa7u, 0xb5d0cf31u, 0x2cd99e8bu, 0x5bdeae1du,
    0x9b64c2b0u, 0xec63f226u, 0x756aa39cu, 0x026d930au, 0x9c0906a9u, 0xeb0e363fu, 0x72076785u, 0x05005713u,
    0x95bf4a82u, 0xe2b87a14u, 0x7bb12baeu, 0x0cb61b38u, 0x92d28e9bu, 0xe5d5be0du, 0x7cdcefb7u, 0x0bdbdf21u,
    0x86d3d2d4u, 0xf1d4e242u, 0x68ddb3f8u, 0x1fda836eu, 0x81be16cdu, 0xf6b9265bu, 0x6fb077e1u, 0x18b74777u,
    0x88085ae6u, 0xff0f6a70u, 0x66063bcau, 0x11010b5cu, 0x8f659effu, 0xf862ae69u, 0x616bffd3u, 0x166ccf45u,
    0xa00ae278u, 0xd70dd2eeu, 0x4e048354u, 0x3903b3c2u, 0xa7672661u, 0xd06016f7u, 0x4969474du, 0x3e6e77dbu,
    0xaed16a4au, 0xd9d65adcu, 0x40df0b66u, 0x37d83bf0u, 0xa9bcae53u, 0xdebb9ec5u, 0x47b2cf7fu, 0x30b5ffe9u,
    0xbdbdf21cu, 0xcabac28au, 0x53b39330u, 0x24b4a3a6u, 0xbad03605u, 0xcdd70693u, 0x54de5729u, 0x23d967bfu,
    0xb3667a2eu, 0xc4614ab8u, 0x5d681b02u, 0x2a6f2b94u, 0xb40bbe37u, 0xc30c8ea1u, 0x5a05df1bu, 0x2d02ef8du,
};

BUSTER_T2_NOINLINE uint32_t t5_crc_const_table(const uint8_t* p, size_t n, uint32_t crc)
{
    for (size_t i = 0; i < n; i += 1)
    {
        crc = g_t5_const_crc_tbl[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

uint32_t g_t5_runtime_crc_tbl[256];

BUSTER_T2_NOINLINE uint32_t t5_crc_visible_runtime_obj(uint32_t crc, const uint8_t* p, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        crc = g_t5_runtime_crc_tbl[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

BUSTER_T2_NOINLINE uint32_t t5_crc_ptr_arr256(const uint32_t (*table)[256], uint32_t crc, const uint8_t* p, size_t n)
{
    for (size_t i = 0; i < n; i += 1)
    {
        crc = (*table)[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}
