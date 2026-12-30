// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `write` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/isa.h>
#include <buster/arena.h>
#include <buster/lane.h>
#include <buster/linker/link.h>
#include <buster/linker/write.h>
#include <string.h>
#include <sys/uio.h>

#define BUSTER_EXECUTABLE_MAP_MIN_BYTES (4ull * 1024 * 1024)

// ---------------------------------------------------------------------------------------------------------------------
// API

// Where the image starts: GNU ld's base for an executable that isn't a PIE. A dynamic PIE starts at 0, as GNU ld's and
// lld's do, and the loader places it.
#define BUSTER_EXECUTABLE_BASE 0x400000ull
#define BUSTER_EXECUTABLE_PAGE_BYTES 4096ull

// The image's end, as an address: every image offset and PC-relative value fits in int32 below it.
#define BUSTER_EXECUTABLE_MAX_ADDRESS (1ull << 31)
// The image's largest end, as an address. A zero-fill atom may extend the image past the 32-bit reference reach above,
// since it needs address space but no bytes; its fixups, and every symbol a fixup names, are then checked against the
// 32-bit reach, as GNU ld and lld allow a large .bss in the small code model. The image still stays inside x86-64's
// 47-bit user address space.
#define BUSTER_EXECUTABLE_MAX_IMAGE_ADDRESS (1ull << 47)

#define BUSTER_EXECUTABLE_MAX_TLS_BYTES (1ull << 31)
#define BUSTER_EXECUTABLE_MAX_ZERO_FILL_BYTES (1ull << 47)
// A generous bound on the linker's own sections, which a link's atom counts don't include: if the atoms come this close
// to the 32-bit reach, GOT candidates keep slots for a symbol the linker sections may put past it.
#define BUSTER_EXECUTABLE_FAR_SLACK (64ull << 20)
// Functions start on 16 bytes and are padded with int3, as lld pads them.
#define BUSTER_EXECUTABLE_FUNCTION_ALIGNMENT_LOG2 4

// Patching, hashing and writing go a chunk at a time: a quarter of Zen 5's 1 MB L2.
#define BUSTER_EXECUTABLE_CHUNK_BYTES (256ull << 10)
#define BUSTER_EXECUTABLE_STAGE_LIMIT (512ull << 10)
#define BUSTER_EXECUTABLE_DEBUG_TILE_BYTES (32ull << 10)

#define BUSTER_EXECUTABLE_NOTE_BYTES (sizeof(Elf64_Nhdr) + 4 + BUSTER_EXECUTABLE_BUILD_ID_BYTES)

// A dynamic PIE's stub for an import that calls reach: jmp [rip + its GOT slot] and a two-byte nop, as GNU ld's .plt.got
// entries are.
#define BUSTER_EXECUTABLE_STUB_BYTES 8

__m512i executable_hash_round(__m512i accumulator, __m512i block, __m512i key);

// Hashes and non-temporally streams 64-byte-aligned `src` to `dest`, equivalent to executable_hash_bytes on a fresh hash
// followed by copying `src` to `dest`. Both `dest` and `src` must be 64-byte aligned and `hash->length == 0`.
static inline void executable_hash_stream_aligned(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length)
{
    const __m512i key = executable_hash_key();
    __m512i a0 = hash->accumulators[0];
    __m512i a1 = hash->accumulators[1];
    __m512i a2 = hash->accumulators[2];
    __m512i a3 = hash->accumulators[3];
    __m512i a4 = hash->accumulators[4];
    __m512i a5 = hash->accumulators[5];
    __m512i a6 = hash->accumulators[6];
    __m512i a7 = hash->accumulators[7];
    const uint64_t strides = length / BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
#pragma clang loop unroll(disable)
    for (uint64_t i = 0; i < strides; i += 1)
    {
        const uint8_t* stride = src + i * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
        uint8_t* out = dest + i * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
        const __m512i b0 = _mm512_load_si512(stride + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b1 = _mm512_load_si512(stride + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b2 = _mm512_load_si512(stride + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b3 = _mm512_load_si512(stride + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        a0 = executable_hash_round(a0, b0, key);
        a1 = executable_hash_round(a1, b1, key);
        a2 = executable_hash_round(a2, b2, key);
        a3 = executable_hash_round(a3, b3, key);
        _mm512_stream_si512((void*)(out + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b0);
        _mm512_stream_si512((void*)(out + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b1);
        _mm512_stream_si512((void*)(out + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b2);
        _mm512_stream_si512((void*)(out + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b3);
        const __m512i b4 = _mm512_load_si512(stride + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b5 = _mm512_load_si512(stride + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b6 = _mm512_load_si512(stride + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        const __m512i b7 = _mm512_load_si512(stride + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
        a4 = executable_hash_round(a4, b4, key);
        a5 = executable_hash_round(a5, b5, key);
        a6 = executable_hash_round(a6, b6, key);
        a7 = executable_hash_round(a7, b7, key);
        _mm512_stream_si512((void*)(out + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b4);
        _mm512_stream_si512((void*)(out + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b5);
        _mm512_stream_si512((void*)(out + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b6);
        _mm512_stream_si512((void*)(out + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b7);
    }
    hash->accumulators[0] = a0;
    hash->accumulators[1] = a1;
    hash->accumulators[2] = a2;
    hash->accumulators[3] = a3;
    hash->accumulators[4] = a4;
    hash->accumulators[5] = a5;
    hash->accumulators[6] = a6;
    hash->accumulators[7] = a7;
    uint64_t used = strides * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
    uint64_t block = strides * BUSTER_EXECUTABLE_HASH_LANES;
    while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        const __m512i v = _mm512_load_si512(src + used);
        const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
        hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
        _mm512_stream_si512((void*)(dest + used), v);
        used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        block += 1;
    }
    const uint64_t tail = length - used;
    if (tail != 0)
    {
        memcpy(hash->carry, src + used, tail);
        memcpy(dest + used, src + used, tail);
    }
    hash->length = length;
}

// Copies `src` to `dest` via non-temporal 64-byte stores for aligned 64-byte interior blocks.
static inline void executable_stream_copy(uint8_t* dest, const uint8_t* src, uint64_t length)
{
    const uint64_t misalign = (uint64_t)((uintptr_t)dest & 63);
    const uint64_t head = misalign == 0 ? 0 : 64 - misalign;
    if (length < head + 64)
    {
        if (length != 0)
        {
            memcpy(dest, src, length);
        }
    }
    else
    {
        if (head != 0)
        {
            memcpy(dest, src, head);
        }
        uint64_t offset = head;
        const uint64_t limit = head + ((length - head) & ~UINT64_C(63));
        while (offset + 256 <= limit)
        {
            const __m512i v0 = _mm512_loadu_si512(src + offset + 0 * 64);
            const __m512i v1 = _mm512_loadu_si512(src + offset + 1 * 64);
            const __m512i v2 = _mm512_loadu_si512(src + offset + 2 * 64);
            const __m512i v3 = _mm512_loadu_si512(src + offset + 3 * 64);
            _mm512_stream_si512((void*)(dest + offset + 0 * 64), v0);
            _mm512_stream_si512((void*)(dest + offset + 1 * 64), v1);
            _mm512_stream_si512((void*)(dest + offset + 2 * 64), v2);
            _mm512_stream_si512((void*)(dest + offset + 3 * 64), v3);
            offset += 256;
        }
        while (offset < limit)
        {
            const __m512i v = _mm512_loadu_si512(src + offset);
            _mm512_stream_si512((void*)(dest + offset), v);
            offset += 64;
        }
        if (limit < length)
        {
            memcpy(dest + limit, src + limit, length - limit);
        }
    }
}

// Hashes and non-temporally streams `src` into mapped `dest`, advancing an active chunk hash across tiles.
// Produces the exact same hash as executable_hash_bytes(hash, src, length) followed by memcpy(dest, src, length).
static inline void executable_hash_stream_continue(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length)
{
    if ((((uintptr_t)dest ^ hash->length) & (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1)) == 0 && length >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        const uint64_t carried = hash->length % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        if (carried != 0)
        {
            const uint64_t head = BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - carried;
            memcpy(hash->carry + carried, src, head);
            memcpy(dest, src, head);
            executable_hash_block(hash, hash->carry, hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            hash->length += head;
            dest += head;
            src += head;
            length -= head;
        }
        const __m512i key = executable_hash_key();
        uint64_t used = 0;
        uint64_t block = hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES && block % BUSTER_EXECUTABLE_HASH_LANES != 0)
        {
            const __m512i v = _mm512_loadu_si512(src + used);
            const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
            hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
            _mm512_stream_si512((void*)(dest + used), v);
            used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
            block += 1;
        }
        __m512i a0 = hash->accumulators[0];
        __m512i a1 = hash->accumulators[1];
        __m512i a2 = hash->accumulators[2];
        __m512i a3 = hash->accumulators[3];
        __m512i a4 = hash->accumulators[4];
        __m512i a5 = hash->accumulators[5];
        __m512i a6 = hash->accumulators[6];
        __m512i a7 = hash->accumulators[7];
        const uint64_t strides = (length - used) / BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
#pragma clang loop unroll(disable)
        for (uint64_t s = 0; s < strides; s += 1)
        {
            const uint8_t* stride = src + used + s * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
            uint8_t* out = dest + used + s * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
            const __m512i b0 = _mm512_loadu_si512(stride + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b1 = _mm512_loadu_si512(stride + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b2 = _mm512_loadu_si512(stride + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b3 = _mm512_loadu_si512(stride + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            a0 = executable_hash_round(a0, b0, key);
            a1 = executable_hash_round(a1, b1, key);
            a2 = executable_hash_round(a2, b2, key);
            a3 = executable_hash_round(a3, b3, key);
            _mm512_stream_si512((void*)(out + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b0);
            _mm512_stream_si512((void*)(out + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b1);
            _mm512_stream_si512((void*)(out + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b2);
            _mm512_stream_si512((void*)(out + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b3);
            const __m512i b4 = _mm512_loadu_si512(stride + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b5 = _mm512_loadu_si512(stride + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b6 = _mm512_loadu_si512(stride + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b7 = _mm512_loadu_si512(stride + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            a4 = executable_hash_round(a4, b4, key);
            a5 = executable_hash_round(a5, b5, key);
            a6 = executable_hash_round(a6, b6, key);
            a7 = executable_hash_round(a7, b7, key);
            _mm512_stream_si512((void*)(out + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b4);
            _mm512_stream_si512((void*)(out + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b5);
            _mm512_stream_si512((void*)(out + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b6);
            _mm512_stream_si512((void*)(out + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b7);
        }
        hash->accumulators[0] = a0;
        hash->accumulators[1] = a1;
        hash->accumulators[2] = a2;
        hash->accumulators[3] = a3;
        hash->accumulators[4] = a4;
        hash->accumulators[5] = a5;
        hash->accumulators[6] = a6;
        hash->accumulators[7] = a7;
        used += strides * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
        block += strides * BUSTER_EXECUTABLE_HASH_LANES;
        while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
        {
            const __m512i v = _mm512_loadu_si512(src + used);
            const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
            hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
            _mm512_stream_si512((void*)(dest + used), v);
            used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
            block += 1;
        }
        const uint64_t tail = length - used;
        if (tail != 0)
        {
            memcpy(hash->carry, src + used, tail);
            memcpy(dest + used, src + used, tail);
        }
        hash->length += length;
    }
    else
    {
        executable_hash_bytes(hash, src, length);
        executable_stream_copy(dest, src, length);
    }
}

void executable_hash_stream_unaligned(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length);

// Hashes `length` repeated `fill` bytes into `hash` in registers without reading a fill table.
static inline void executable_hash_fill_bytes(ExecutableHash* hash, uint8_t fill, uint64_t length)
{
    if (length != 0)
    {
        uint64_t used = 0;
        const uint64_t carried = hash->length % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        if (carried != 0)
        {
            const uint64_t room = BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - carried;
            used = length < room ? length : room;
            memset(hash->carry + carried, fill, used);
            if (used == room)
            {
                executable_hash_block(hash, hash->carry, hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            }
        }
        uint64_t block = (hash->length + used) / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        const __m512i key = executable_hash_key();
        const __m512i v = _mm512_set1_epi8((char)fill);
        while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES && block % BUSTER_EXECUTABLE_HASH_LANES != 0)
        {
            const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
            hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
            used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
            block += 1;
        }
        const uint64_t strides = (length - used) / BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
        if (strides != 0)
        {
            __m512i a0 = hash->accumulators[0];
            __m512i a1 = hash->accumulators[1];
            __m512i a2 = hash->accumulators[2];
            __m512i a3 = hash->accumulators[3];
            __m512i a4 = hash->accumulators[4];
            __m512i a5 = hash->accumulators[5];
            __m512i a6 = hash->accumulators[6];
            __m512i a7 = hash->accumulators[7];
#pragma clang loop unroll(disable)
            for (uint64_t s = 0; s < strides; s += 1)
            {
                a0 = executable_hash_round(a0, v, key);
                a1 = executable_hash_round(a1, v, key);
                a2 = executable_hash_round(a2, v, key);
                a3 = executable_hash_round(a3, v, key);
                a4 = executable_hash_round(a4, v, key);
                a5 = executable_hash_round(a5, v, key);
                a6 = executable_hash_round(a6, v, key);
                a7 = executable_hash_round(a7, v, key);
            }
            hash->accumulators[0] = a0;
            hash->accumulators[1] = a1;
            hash->accumulators[2] = a2;
            hash->accumulators[3] = a3;
            hash->accumulators[4] = a4;
            hash->accumulators[5] = a5;
            hash->accumulators[6] = a6;
            hash->accumulators[7] = a7;
            used += strides * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
            block += strides * BUSTER_EXECUTABLE_HASH_LANES;
        }
        while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
        {
            const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
            hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
            used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
            block += 1;
        }
        if (length > used)
        {
            memset(hash->carry + (hash->length + used) % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES, fill, length - used);
        }
        hash->length += length;
    }
}

// Hashes `length` bytes of `fill` into `hash` and fills `dest` (using aligned 64-byte non-temporal stores when
// `non_temporal` is true).
static inline void executable_hash_stream_fill(ExecutableHash* hash, uint8_t* dest, uint8_t fill, uint64_t length, bool non_temporal)
{
    if (length != 0)
    {
        executable_hash_fill_bytes(hash, fill, length);
        const uint64_t head = (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - ((uint64_t)(uintptr_t)dest & (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1))) &
                              (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1);
        const __m512i v = _mm512_set1_epi8((char)fill);
        if (length < head + BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
        {
            if (length <= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
            {
                _mm512_mask_storeu_epi8(dest, _bzhi_u64(~0ull, (uint32_t)length), v);
            }
            else
            {
                memset(dest, fill, length);
            }
        }
        else
        {
            if (head != 0)
            {
                _mm512_mask_storeu_epi8(dest, _bzhi_u64(~0ull, (uint32_t)head), v);
            }
            uint64_t offset = head;
            const uint64_t limit = head + ((length - head) & ~UINT64_C(63));
            if (non_temporal)
            {
                while (offset + 256 <= limit)
                {
                    _mm512_stream_si512((void*)(dest + offset + 0 * 64), v);
                    _mm512_stream_si512((void*)(dest + offset + 1 * 64), v);
                    _mm512_stream_si512((void*)(dest + offset + 2 * 64), v);
                    _mm512_stream_si512((void*)(dest + offset + 3 * 64), v);
                    offset += 256;
                }
                while (offset < limit)
                {
                    _mm512_stream_si512((void*)(dest + offset), v);
                    offset += 64;
                }
            }
            else
            {
                while (offset + 256 <= limit)
                {
                    _mm512_store_si512((void*)(dest + offset + 0 * 64), v);
                    _mm512_store_si512((void*)(dest + offset + 1 * 64), v);
                    _mm512_store_si512((void*)(dest + offset + 2 * 64), v);
                    _mm512_store_si512((void*)(dest + offset + 3 * 64), v);
                    offset += 256;
                }
                while (offset < limit)
                {
                    _mm512_store_si512((void*)(dest + offset), v);
                    offset += 64;
                }
            }
            if (limit < length)
            {
                _mm512_mask_storeu_epi8(dest + limit, _bzhi_u64(~0ull, (uint32_t)(length - limit)), v);
            }
        }
    }
}

// Single-pass AVX-512 load + AES hash + temporal stores for unpatched mapped chunks on freshly populated pages.
static inline void executable_hash_copy_regular(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length)
{
    if (length >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        const uint64_t carried = hash->length % BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        if (carried != 0)
        {
            const uint64_t head = BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - carried;
            memcpy(hash->carry + carried, src, head);
            memcpy(dest, src, head);
            executable_hash_block(hash, hash->carry, hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            hash->length += head;
            dest += head;
            src += head;
            length -= head;
        }
        const __m512i key = executable_hash_key();
        uint64_t used = 0;
        uint64_t block = hash->length / BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
        while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES && block % BUSTER_EXECUTABLE_HASH_LANES != 0)
        {
            const __m512i v = _mm512_loadu_si512(src + used);
            const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
            hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
            _mm512_storeu_si512((void*)(dest + used), v);
            used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
            block += 1;
        }
        __m512i a0 = hash->accumulators[0];
        __m512i a1 = hash->accumulators[1];
        __m512i a2 = hash->accumulators[2];
        __m512i a3 = hash->accumulators[3];
        __m512i a4 = hash->accumulators[4];
        __m512i a5 = hash->accumulators[5];
        __m512i a6 = hash->accumulators[6];
        __m512i a7 = hash->accumulators[7];
        const uint64_t strides = (length - used) / BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
#pragma clang loop unroll(disable)
        for (uint64_t s = 0; s < strides; s += 1)
        {
            const uint8_t* stride = src + used + s * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
            uint8_t* out = dest + used + s * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
            const __m512i b0 = _mm512_loadu_si512(stride + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b1 = _mm512_loadu_si512(stride + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b2 = _mm512_loadu_si512(stride + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b3 = _mm512_loadu_si512(stride + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b4 = _mm512_loadu_si512(stride + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b5 = _mm512_loadu_si512(stride + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b6 = _mm512_loadu_si512(stride + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            const __m512i b7 = _mm512_loadu_si512(stride + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES);
            a0 = executable_hash_round(a0, b0, key);
            a1 = executable_hash_round(a1, b1, key);
            a2 = executable_hash_round(a2, b2, key);
            a3 = executable_hash_round(a3, b3, key);
            a4 = executable_hash_round(a4, b4, key);
            a5 = executable_hash_round(a5, b5, key);
            a6 = executable_hash_round(a6, b6, key);
            a7 = executable_hash_round(a7, b7, key);
            _mm512_storeu_si512((void*)(out + 0 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b0);
            _mm512_storeu_si512((void*)(out + 1 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b1);
            _mm512_storeu_si512((void*)(out + 2 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b2);
            _mm512_storeu_si512((void*)(out + 3 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b3);
            _mm512_storeu_si512((void*)(out + 4 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b4);
            _mm512_storeu_si512((void*)(out + 5 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b5);
            _mm512_storeu_si512((void*)(out + 6 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b6);
            _mm512_storeu_si512((void*)(out + 7 * BUSTER_EXECUTABLE_HASH_BLOCK_BYTES), b7);
        }
        hash->accumulators[0] = a0;
        hash->accumulators[1] = a1;
        hash->accumulators[2] = a2;
        hash->accumulators[3] = a3;
        hash->accumulators[4] = a4;
        hash->accumulators[5] = a5;
        hash->accumulators[6] = a6;
        hash->accumulators[7] = a7;
        used += strides * BUSTER_EXECUTABLE_HASH_STRIDE_BYTES;
        block += strides * BUSTER_EXECUTABLE_HASH_LANES;
        while (length - used >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
        {
            const __m512i v = _mm512_loadu_si512(src + used);
            const uint64_t i = block % BUSTER_EXECUTABLE_HASH_LANES;
            hash->accumulators[i] = executable_hash_round(hash->accumulators[i], v, key);
            _mm512_storeu_si512((void*)(dest + used), v);
            used += BUSTER_EXECUTABLE_HASH_BLOCK_BYTES;
            block += 1;
        }
        const uint64_t tail = length - used;
        if (tail != 0)
        {
            memcpy(hash->carry, src + used, tail);
            memcpy(dest + used, src + used, tail);
        }
        hash->length += length;
    }
    else
    {
        executable_hash_bytes(hash, src, length);
        if (length != 0)
        {
            memcpy(dest, src, length);
        }
    }
}

// Dispatches 1-pass chunk hash+write onto regular stores, aligned/continued non-temporal stores, or arbitrary VBMI stream.
BUSTER_INLINE void executable_hash_stream_any(ExecutableHash* hash, uint8_t* dest, const uint8_t* src, uint64_t length, bool non_temporal)
{
    if (!non_temporal)
    {
        executable_hash_copy_regular(hash, dest, src, length);
    }
    else if (hash->length == 0 && (((uintptr_t)dest | (uintptr_t)src) & (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1)) == 0 &&
             length >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        executable_hash_stream_aligned(hash, dest, src, length);
    }
    else if ((((uintptr_t)dest ^ hash->length) & (BUSTER_EXECUTABLE_HASH_BLOCK_BYTES - 1)) == 0 && length >= BUSTER_EXECUTABLE_HASH_BLOCK_BYTES)
    {
        executable_hash_stream_continue(hash, dest, src, length);
    }
    else
    {
        executable_hash_stream_unaligned(hash, dest, src, length);
    }
}

// The sections' names, types and flags, for .shstrtab and the section headers.
extern const char* const executable_section_names[EXECUTABLE_SECTION_COUNT];

// .eh_frame_hdr's first 12 bytes: version 1; the encodings of .eh_frame's address (pc-relative sdata4), of the count
// (udata4) and of the table's entries (datarel sdata4: from the header's start); .eh_frame's address and the count.
// Then the table, two int32 per FDE: its function's initial location and its own address.
#define BUSTER_EXECUTABLE_EH_FRAME_HDR_BYTES 12

#define BUSTER_EXECUTABLE_EH_PE_UDATA4 0x03
#define BUSTER_EXECUTABLE_EH_PE_DATAREL_SDATA4 0x3b
// The CIEs an atom's walk keeps in its vector register (and the most an atom pools); further CIEs spill to the overflow index.
#define BUSTER_EXECUTABLE_EH_FRAME_CIES 8
// An FDE's distance back to its CIE, between its length and its pc_begin.
#define BUSTER_EXECUTABLE_CIE_POINTER_BYTES 4

uint32_t executable_cie_fde_width(const uint8_t* bytes, uint64_t cie, uint32_t length);

uint64_t executable_pair_slot(uint32_t slot, uint8_t kind);

void executable_patch_pc32(const ExecutablePatch* patch, uint8_t* bytes, uint32_t address, FixupId begin, FixupId end);

int64_t executable_address(const ExecutablePatch* patch, SymbolId symbol);

bool executable_relax_tls(const ExecutablePatch* patch, uint8_t* bytes, uint32_t address, FixupId begin, FixupId end, FixupId fixup);

bool executable_relaxes(const ExecutablePatch* patch, uint8_t kind, int32_t addend, SymbolId target);

bool executable_got_jump(const uint8_t* bytes, uint32_t offset, uint8_t kind);

void executable_relax_got(uint8_t* bytes, uint32_t offset, uint8_t kind, bool jump, uint32_t field);

bool executable_relaxed_call(const ExecutablePatch* patch, FixupId begin, FixupId fixup);

// Fixup `fixup` of an atom at image offset `address`, of any kind and either addend, among the atom's fixups [begin,
// end) that the patch takes (a TLS access's relaxation reads its call's): whether its value fits its field. The patch
// comes by value, so that once inlined its columns stay in registers across the stores to the bytes, which could alias
// anything.
BUSTER_INLINE bool executable_patch_other(ExecutablePatch patch, uint8_t* bytes, uint32_t address, FixupId begin, FixupId end, FixupId fixup)
{
    const uint8_t kind = patch.kinds[fixup] & BUSTER_LINK_FIXUP_KIND;
    const SymbolId target = patch.targets[fixup];
    const int32_t addend_column = patch.addends[fixup];
    const uint32_t offset = patch.offsets[fixup];
    // A dynamic executable's local TLS descriptor access relaxes to local-exec (#5579) as lld and GNU ld do:
    // `lea x@tlsdesc(%rip), %rax; call *x@tlscall(%rax)` (48 8d 05 disp32; ff 10) becomes `mov $imm32, %rax;
    // xchg %ax, %ax` (48 c7 c0 imm32; 66 90), and a static executable's every one does. The module base's immediate
    // is 0; a TLS symbol's is its TPOFF.
    const bool tlsdesc_relaxing = kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC &&
                                  (patch.tlsdesc_local || (patch.imports != 0 && (patch.imports[target / 64] >> (target % 64) & 1) == 0));
    const FixupId tlsdesc_next = fixup + 1;
    const bool tlsdesc_paired = !tlsdesc_relaxing ||
                                (offset >= 3 && tlsdesc_next < end && (patch.kinds[tlsdesc_next] & BUSTER_LINK_FIXUP_KIND) == BUSTER_LINK_FIXUP_TLSDESC_CALL &&
                                 patch.targets[tlsdesc_next] == target && patch.offsets[tlsdesc_next] == offset + 4 && bytes[offset - 3] == 0x48 &&
                                 bytes[offset - 2] == 0x8d && bytes[offset - 1] == 0x05 && bytes[offset + 4] == 0xff && bytes[offset + 5] == 0x10);
    const bool tlsdesc_relaxed = tlsdesc_relaxing && tlsdesc_paired;
    const int64_t addend = (patch.kinds[fixup] & BUSTER_LINK_FIXUP_WIDE) != 0 ? patch.wide_addends[(uint32_t)addend_column] : addend_column;
    // P, S and G as addresses: P and G are in the image, below 2^31, and S is as executable_address gives it. P's sum is
    // modulo 2^32, since a run of an .eh_frame atom can have an `address` before the image (ExecutableFrameRun).
    const int64_t place = (int64_t)(patch.base + (uint32_t)(address + offset));
    const int64_t symbol = executable_address(&patch, target);
    const int64_t slot = (int64_t)(patch.base + patch.got) + 8 * (int64_t)patch.got_slots[target];
    const bool relaxes = executable_relaxes(&patch, patch.kinds[fixup], addend_column, target);
    const bool jump = relaxes && executable_got_jump(bytes, offset, kind);
    // The value modulo 2^64 (#4819): a wide addend is a crafted ELF's r_addend in full int64 range and a size is a
    // symbol's st_size, so symbol + addend can pass int64's end; every linker computes these additions modulo 2^64,
    // and the width 4 range tests below ask the same of the wrapped value, never of a signed sum.
    uint64_t value = 0;
    // The value's width and range: 8 bytes, 4 that must sign-extend to it, or 4 that must zero-extend to it.
    uint32_t width = 4;
    bool zero_extended = false;
    bool either_extended = false;
    switch (kind)
    {
        case BUSTER_LINK_FIXUP_CALL:
        case BUSTER_LINK_FIXUP_PC32:
            value = (uint64_t)symbol + (uint64_t)addend - (uint64_t)place;
            break;
        case BUSTER_LINK_FIXUP_CALL_GOT:
        case BUSTER_LINK_FIXUP_LOAD_GOT:
            // A relaxing one's S + A - P, a jmp's from its end a byte nearer.
            value = relaxes ? (uint64_t)symbol + (uint64_t)addend - (uint64_t)place + (jump ? 1 : 0) : (uint64_t)slot + (uint64_t)addend - (uint64_t)place;
            break;
        case BUSTER_LINK_FIXUP_GOTPCREL:
        case BUSTER_LINK_FIXUP_GOTTPOFF:
        case BUSTER_LINK_FIXUP_GOTPC32:
            value = (uint64_t)slot + (uint64_t)addend - (uint64_t)place;
            break;
        case BUSTER_LINK_FIXUP_GOTPC64:
            value = (uint64_t)slot + (uint64_t)addend - (uint64_t)place;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_GOT64:
            // The slot's offset from the GOT's base, a link-time constant (#5581).
            value = 8 * (uint64_t)patch.got_slots[target] + (uint64_t)addend;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_GOTOFF64:
        case BUSTER_LINK_FIXUP_PLTOFF64:
            // S (or its stub) measured from the GOT's base: patch.got is the base's offset in the image.
            value = (uint64_t)symbol + (uint64_t)addend - (uint64_t)(patch.base + patch.got);
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_TPOFF32:
            // A TLS symbol's reference is its offset from the thread pointer.
            value = (uint64_t)(int64_t)(int32_t)patch.reference[target] + (uint64_t)addend;
            break;
        case BUSTER_LINK_FIXUP_ABS64:
        {
            const bool canonical = patch.canonical != 0 && (patch.canonical[target / 64] >> (target % 64) & 1) != 0;
            value = (uint64_t)(patch.zero_abs64 != 0 && (patch.zero_abs64[target / 64] >> (target % 64) & 1) != 0 && !canonical ? 0 : symbol) + (uint64_t)addend;
            width = 8;
            break;
        }
        case BUSTER_LINK_FIXUP_PC64:
            value = (uint64_t)symbol + (uint64_t)addend - (uint64_t)place;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_ABS32:
            value = (uint64_t)symbol + (uint64_t)addend;
            zero_extended = true;
            break;
        case BUSTER_LINK_FIXUP_ABS32S:
            value = (uint64_t)symbol + (uint64_t)addend;
            break;
        case BUSTER_LINK_FIXUP_ABS8:
            value = (uint64_t)symbol + (uint64_t)addend;
            width = 1;
            either_extended = true;
            break;
        case BUSTER_LINK_FIXUP_ABS16:
            value = (uint64_t)symbol + (uint64_t)addend;
            width = 2;
            either_extended = true;
            break;
        case BUSTER_LINK_FIXUP_PC8:
            value = (uint64_t)symbol + (uint64_t)addend - (uint64_t)place;
            width = 1;
            break;
        case BUSTER_LINK_FIXUP_PC16:
            value = (uint64_t)symbol + (uint64_t)addend - (uint64_t)place;
            width = 2;
            break;
        case BUSTER_LINK_FIXUP_GOT32:
            value = 8 * (uint64_t)patch.got_slots[target] + (uint64_t)addend;
            zero_extended = true;
            break;
        case BUSTER_LINK_FIXUP_SIZE32:
            value = patch.sizes[target] + (uint64_t)addend;
            zero_extended = true;
            break;
        case BUSTER_LINK_FIXUP_SIZE64:
            value = patch.sizes[target] + (uint64_t)addend;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_DTPOFF32:
            // A shared library keeps the module base; a relaxed executable uses the thread pointer.
            value = (uint64_t)(int64_t)(int32_t)patch.reference[target] + (uint64_t)addend + (uint64_t)patch.tls_block;
            break;
        case BUSTER_LINK_FIXUP_TPOFF64:
            value = (uint64_t)(int64_t)(int32_t)patch.reference[target] + (uint64_t)addend;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_DTPOFF64:
            value = (uint64_t)(int64_t)(int32_t)patch.reference[target] + (uint64_t)addend + (uint64_t)patch.tls_block;
            width = 8;
            break;
        case BUSTER_LINK_FIXUP_TLSGD:
        case BUSTER_LINK_FIXUP_TLSLD:
        case BUSTER_LINK_FIXUP_GOTPC32_TLSDESC:
            // A relaxed descriptor's immediate is its symbol's thread-pointer offset or the module base's 0.
            value = tlsdesc_relaxing ? (uint64_t)patch.reference[target]
                    : patch.tlsgd_slots != 0 ? patch.base + patch.got + 8 * (kind == BUSTER_LINK_FIXUP_TLSLD ? patch.tlsld_slot : executable_pair_slot(patch.tlsgd_slots[target], kind)) +
                                                   (uint64_t)addend - (uint64_t)place
                                             : 0;
            break;
        case BUSTER_LINK_FIXUP_TLSDESC_CALL:
            // The access's call marker (#4944): no field of its own, patched nowhere.
            value = 0;
            break;
        default:
            // No other kind fits a field: link_check refuses kinds that don't exist, and TLSGD and TLSLD, relaxed with
            // their calls below, write their sequences' bytes.
            width = 0;
            break;
    }
    // A TLS access's relaxation, and its call, which writes nothing (the access did): in every executable, whose pairs
    // are only its descriptors'.
    const bool tls_access = (kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_TLSLD) && (patch.tlsgd_slots == 0 || patch.imports != 0);
    const bool relaxed_call = !tls_access && patch.relaxed != 0 && target == patch.relaxed && executable_relaxed_call(&patch, begin, fixup);
    width = tls_access || relaxed_call ? 0 : width;
    const bool sequence = tls_access ? executable_relax_tls(&patch, bytes, address, begin, end, fixup) : relaxed_call;
    // Width 4 sign-extended fits exactly when the wrapped value passes int32's ends: +2^31 wraps the negative half
    // onto [0, 2^31), so one unsigned test covers both (#4819).
    const uint64_t limit = width == 1 ? 0xffu : width == 2 ? 0xffffu : (uint64_t)UINT32_MAX;
    const uint64_t half = width == 1 ? 0x80u : width == 2 ? 0x8000u : (uint64_t)0x80000000u;
    const bool fits = tlsdesc_paired && (sequence || kind == BUSTER_LINK_FIXUP_TLSDESC_CALL || width == 8 || tlsdesc_relaxed ||
                                         (width != 0 && ((zero_extended ? value <= limit : value + half <= limit) || (either_extended && value + half <= limit))));
    // An unpaired TLSDESC access (a static image) has no descriptor to name: the value above is 0 for it, which
    // must fail the link rather than patch silently (#4944).
    const bool unpaired_tlsdesc = kind == BUSTER_LINK_FIXUP_GOTPC32_TLSDESC && patch.tlsgd_slots == 0 && !tlsdesc_relaxing;
    // A value that doesn't fit fails the link, and its field is zeroed over what executable_patch_pc32 wrote, so that
    // either path leaves the same bytes.
    value = fits && !unpaired_tlsdesc ? value : 0;
    if (sequence)
    {
        // The relaxation wrote the access's bytes, its call's among them.
    }
    else if (relaxes)
    {
        executable_relax_got(bytes, offset, kind, jump, (uint32_t)value);
    }
    else if (width == 8)
    {
        memcpy(bytes + offset, &value, 8);
    }
    else if (width == 1)
    {
        bytes[offset] = (uint8_t)value;
    }
    else if (width == 2)
    {
        const uint16_t narrow = (uint16_t)value;
        memcpy(bytes + offset, &narrow, 2);
    }
    else if (kind != BUSTER_LINK_FIXUP_TLSDESC_CALL)
    {
        const uint32_t narrow = (uint32_t)value;
        memcpy(bytes + offset, &narrow, 4);
    }
    if (tlsdesc_relaxed)
    {
        bytes[offset - 3] = 0x48;
        bytes[offset - 2] = 0xc7;
        bytes[offset - 1] = 0xc0;
        bytes[offset + 4] = 0x66;
        bytes[offset + 5] = 0x90;
    }
    return fits && !unpaired_tlsdesc;
}

int executable_write_all(int file, const struct iovec* pieces, uint64_t piece_count, uint64_t offset, bool sequential);

// The output, open for writing: its descriptor, how it is being written, and for a renamed one the name it is written
// under. Paths are copied with a NUL for the system calls.
#define BUSTER_EXECUTABLE_PATH_BYTES 4096
// The name of the file written beside the output, in its directory: its own, since the output's may leave no room under
// NAME_MAX for a suffix. The prefix, the process id, a dash and 16 random hexadecimal digits: at most 46 bytes and a NUL.
// And how many random names to try before giving up.
#define BUSTER_EXECUTABLE_TEMPORARY_PREFIX ".buster-executable-"
#define BUSTER_EXECUTABLE_TEMPORARY_NAME_BYTES 48

typedef struct ExecutableFile ExecutableFile;
struct ExecutableFile
{
    int descriptor;
    ExecutableWrite write;
    // A normal shared-library output is published by rename, including its first creation.
    bool temporary;
    // The output's size and mode when it existed and is written in place.
    uint64_t old_size;
    uint32_t old_mode;
    // A MAP_SHARED writable mapping of the whole output (a multi-lane link's, ExecutableShared.mapped_output), which
    // executable_close unmaps: until then it holds the output open for writing, as its descriptor does.
    uint8_t* mapped;
    uint64_t mapped_size;
    char path[BUSTER_EXECUTABLE_PATH_BYTES];
    char written_path[BUSTER_EXECUTABLE_PATH_BYTES + BUSTER_EXECUTABLE_TEMPORARY_NAME_BYTES];
};

bool executable_open(ExecutableFile* file, String8 path, bool replace, ExecutableResult* result);

bool executable_close(ExecutableFile* file, uint64_t size, bool keep, ExecutableResult* result);

uint8_t executable_class_section(uint8_t class, bool crt);

// The range of the image of each class's allocated named runs (#6760).
extern const uint8_t executable_named_sections[EXECUTABLE_NAMED_COUNT];

uint32_t executable_named_slot(uint8_t class);

// What the layout reads of a class, each a table of 16 bytes: the atoms' pass looks 16 atoms' classes up in one at once
// (executable_atom_block), and the helpers below index the same tables. A class's flags, without the C runtime and
// with it (`crt`): whether it has a section (executable_class_section); whether its atoms are entries of an array
// (.init_array's and .fini_array's); whether they keep their id order without padding between them, as fragments of one
// piece (.init's and .fini's with the C runtime, which run into each other, and .eh_frame's, whose records follow one
// another: each must start at a multiple of its own alignment where the ones before it end, but .eh_frame's at a
// multiple of 4, as its records' lengths are and lld writes them whatever their sections' alignment); whether they
// have no bytes (link_class_is_zero_fill); and whether a block of them alone is summed and scanned as one run
// (ExecutableAtomBlock.uniform): the classes whose alignment is their atoms' own, or for TEXT a function's at least.
#define BUSTER_EXECUTABLE_CLASS_SECTIONED 0x01
#define BUSTER_EXECUTABLE_CLASS_ARRAY 0x02
#define BUSTER_EXECUTABLE_CLASS_ORDERED 0x04
#define BUSTER_EXECUTABLE_CLASS_ZERO_FILL 0x08
#define BUSTER_EXECUTABLE_CLASS_RUN 0x10

extern const uint8_t executable_class_flags[2][16];

// The least and the most alignment an atom of a class has as its bucket has it: a function's at least for TEXT, an
// entry's and no other for the arrays, a byte's for the classes that keep id order (their atoms all go in one bucket),
// and its own up to a page's for every other.
extern const uint8_t executable_class_least_log2[16];

extern const uint8_t executable_class_most_log2[16];

extern const uint8_t executable_class_last_bucket[16];

uint32_t executable_bucket(uint8_t class, uint32_t alignment_log2);

const char* executable_section_name(const ExecutableLayout* layout, uint32_t section);

// Fill for the gaps between pieces: int3 in .text, zeros elsewhere.
#define BUSTER_EXECUTABLE_FILL_BYTES 4096
extern const uint8_t executable_zeros[BUSTER_EXECUTABLE_FILL_BYTES];

// ---------------------------------------------------------------------------------------------------------------------
// Unwind tables
//
// .eh_frame holds its atoms' records one after another (executable_class_is_ordered), and .eh_frame_hdr indexes their
// FDEs, so that an unwinder looks a return address up in its table rather than walk the records: the LSB's format,
// which lld writes with --eh-frame-hdr. An atom's records must be ones the header can index: CIEs whose augmentation is
// 'z' and 'R', 'P', 'L' or 'S', with 'R''s FDE pointers pc-relative sdata4, as GCC and clang give every x86-64 one; and
// FDEs that point back to one of them in the same atom, each with its pc_begin a PC32 fixup's field, which gives the
// function's address (S + A). A zero length ends the records, as crtendS.o's terminator does. An atom with others fails
// the link (EXECUTABLE_ERROR_UNWIND), and so does one with an FDE whose function is farther from the header than an
// int32 reaches, which GNU ld and lld refuse too.
//   - The count, before the layout, by lanes that share the .eh_frame atoms by cost, their runs in id order
//     (executable_count_frames): each atom's FDEs from its fixups, 16 at a time, each a candidate 8 bytes before its
//     field, whose length and CIE pointer are loaded for all 16 before any is compared, since no candidate's place
//     depends on another's as a walk's next record does on its last (executable_eh_frame_fdes). An atom the candidates
//     don't describe (its records laid out otherwise, or other fixups among them) goes to the exact walk, record by
//     record, which leaves which of the atom's fixups are its FDEs', a byte each (executable_eh_frame_walk): it stays
//     for the count of such atoms, measured against five vector forms of it (#3454) and seven more (#4477). Both
//     check an atom's CIEs after their loops, each lane parsing only a CIE whose bytes differ from the last two it
//     found indexable (executable_cie_known, #5018).
//   - The table, once every symbol's reference is known: each lane the entries of its share's FDEs, in .eh_frame's
//     order, every atom's from its fixups' columns alone, 16 fixups at a time, an atom the walk read by the marks it
//     left (executable_eh_frame_entries), and an atom with an entry outside int32 failing (executable_eh_frame_table);
//     then lane 0 checks that they are sorted by initial location, 16 at a time, as they are when the functions'
//     addresses go in the order of their FDEs, as in a link of a compiler's objects without cold parts (a static
//     executable's libc has them, each function's two FDEs together); only if they aren't does it sort them
//     (executable_eh_frame_sort).

// The CIEs a lane's count found indexable lately, by their bytes, whole records of at most 64 (`totals` has each one's
// bytes, 0 for none, and `widths` its FDE pointer width, 4 or 8): a CIE the same as one of them, length and all, is
// indexable with the same FDE width too, since executable_cie_fde_width reads only the record's bytes, and a link's
// CIEs are a few compilers' copies, the same in every object (#5018). And the CIEs of the atom the walk read last:
// their count, and unless they are more than BUSTER_EXECUTABLE_EH_FRAME_CIES, their offsets in it. `out_of_memory`
// records an arena failure while growing the overflow CIE index on an atom with more than BUSTER_EXECUTABLE_EH_FRAME_CIES CIEs.
typedef struct ExecutableCieCache ExecutableCieCache;
struct ExecutableCieCache
{
    __m512i records[2];
    _Alignas(64) uint64_t walked_cies[BUSTER_EXECUTABLE_EH_FRAME_CIES];
    uint32_t totals[2];
    uint32_t next;
    uint32_t walked_count;
    uint8_t widths[2];
    bool out_of_memory;
};

__attribute__((noinline)) uint32_t executable_eh_frame_walk(const Link* link, AtomId atom, uint8_t* marks, ExecutableCieCache* cache);

uint32_t executable_eh_frame(const Link* link, AtomId atom, uint8_t* marks, bool* plain, ExecutableCieCache* cache);

__attribute__((noinline)) bool executable_eh_frame_entries(const Link* link, FixupId first, uint32_t fixup_count, uint32_t count, const uint8_t* marks, int32_t* entries,
                                                                  uint64_t header, uint64_t address);

bool executable_named(const Link* link, SymbolId symbol, const char* text);

// The names the linker defines (BUSTER_LINK_SOURCE_LINKER), each one's image offset in the layout's linker_values (by
// its index here), as GNU ld defines them: the init and fini arrays' bounds and the GOT's _GLOBAL_OFFSET_TABLE_ (step
// 4's executables have them, and a dynamic PIE); .dynamic's address (_DYNAMIC), which binding gives the PIEs; and,
// which binding gives every executable with the C runtime (runtime_linker_names), including a dynamic PIE, the ELF
// header's address and the image's start, the preinit array's bounds (where .init_array starts, the empty
// .preinit_array coinciding with it as GNU ld defines them), the text's end (the RX segment's), the end of the sections with bytes in the file (lld's _edata) and
// .bss's start, and the image's end; and a static executable alone, .rela.iplt's IRELATIVE relocations' bounds; and
// __dso_handle, the image's start, as lld defines it. Each name is a row of 32 bytes, zeros after it, which a symbol's
// name is compared with whole (executable_linker_index), two rows at once: a last one without a name fills the pair.
#define BUSTER_EXECUTABLE_LINKER_NAME_BYTES 32
#define BUSTER_EXECUTABLE_LINKER_NAME_PAIRS ((BUSTER_EXECUTABLE_LINKER_NAMES + 1) / 2)
extern const char executable_linker_names[2 * BUSTER_EXECUTABLE_LINKER_NAME_PAIRS][BUSTER_EXECUTABLE_LINKER_NAME_BYTES];

void executable_linker_values(ExecutableLayout* layout);

uint32_t executable_linker_index(const Link* link, SymbolId symbol);

uint32_t executable_bound_symbols(const Link* link, ExecutableSectionGroups* groups);

bool executable_bound_sections(Link* link, bool crt, Arena* arena, ExecutableShared* shared, ExecutableResult* result, bool link_order,
                                      const ExecutablePlacement* placement);

// A lane's share of the .eh_frame atoms (executable_count_frames): in id order, each atom and its FDEs' count, with
// BUSTER_EXECUTABLE_FRAMES_WALKED for one that the exact walk read, whose FDEs' fixups are then in `marks`, a byte for
// each of the atom's fixups and one more, the walked atoms' bytes one after another. In a link that pools its CIEs, also
// `cies`, the share's, atom after atom, `cie_counts` of each atom's (0 for one whose CIEs aren't pooled), `pieces`, how
// many pieces each atom is.
#define BUSTER_EXECUTABLE_FRAMES_WALKED 0x80000000u

void executable_check_relocations(const Link* link, const ExecutableShared* shared, uint32_t lanes, ExecutableLaneError* error);

__attribute__((noinline)) void executable_resolve_symbols(Link* link, ExecutableShared* shared, const ExecutableLayout* layout, SymbolId first, SymbolId symbol_end, int64_t* absolute_bounds, ExecutableLaneError* error);

void executable_lane_fail_debug(ExecutableLaneError* error, uint64_t file_offset, SymbolId symbol);

void executable_debug_apply(const ExecutableDebugPatch* patch, const ExecutableDebugPart* part, uint32_t section, uint64_t file_offset,
                                                           uint8_t* bytes, uint64_t lo, uint64_t hi, ExecutableLaneError* error);

bool executable_eh_frame_sort(uint8_t* bytes, uint64_t fdes, Arena* arena, bool* in_order);

bool executable_symbol_ids_valid(const ExecutableSymbols* symbols, uint32_t limit, Range64 range, bool ordered);
