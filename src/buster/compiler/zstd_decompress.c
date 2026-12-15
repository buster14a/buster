// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
//
// Zstandard frames (RFC 8878), decompressed into a buffer of the size their container gives: the SHF_COMPRESSED
// sections of type ELFCOMPRESS_ZSTD that GCC's and clang's -gz=zstd ask for. Written from the RFC; no dependency on
// libzstd. A stream is one chain of dependent blocks and sequences, each starting where the one before ended, so a
// stream decompresses in order: streams don't depend on each other, and a caller with several spreads them over its
// lanes (foreign_debug.c). Within a block the literals section is decoded whole into a scratch buffer (at most a
// block's 128 KB), then the sequences run over it; the FSE and Huffman bitstreams are read backward from their ends
// (a 64-bit buffer refilled from below, its last byte's highest set bit the end marker), the FSE table descriptions
// forward. Every read stays within the input and every write within the output. A frame that doesn't decode into
// exactly the output's size, or a frame whose content size disagrees, is an error; a dictionary (a nonzero DictID in
// a frame header) is refused, as no external dictionary exists here. A frame's optional content checksum (the low
// 32 bits of xxHash64) is verified when present. Consecutive frames in one stream are decoded in turn, a skippable
// frame skipped.

typedef enum ZstdError
{
    ZSTD_ERROR_NONE,
    // The frame header: a bad magic, a reserved block type, a dictionary, or a table description that doesn't close.
    ZSTD_ERROR_FORMAT,
    // A block's data: an FSE or Huffman code the counts don't have, a match before the output's start, or a block
    // past the 128 KB regenerated limit.
    ZSTD_ERROR_DATA,
    // The data needs bits or bytes past the input's end.
    ZSTD_ERROR_TRUNCATED,
    // The frames decode into more or fewer bytes than the output has, or a content checksum that differs.
    ZSTD_ERROR_SIZE,
} ZstdError;

#define BUSTER_ZSTD_BLOCK_MAX 131072u
#define BUSTER_ZSTD_MAX_ACCURACY 9u
// The predefined FSE distributions (RFC 8878, "predefined" tables), as the normalized counts of their symbols.
#define BUSTER_ZSTD_PREDEFINED_LL 36u
#define BUSTER_ZSTD_PREDEFINED_ML 53u
#define BUSTER_ZSTD_PREDEFINED_OF 29u
#define BUSTER_ZSTD_HUFFMAN_MAX_LOG 12u
#define BUSTER_ZSTD_WEIGHTS_MAX_LOG 6u
#define BUSTER_ZSTD_SYMBOLS 256u

// A forward bit reader (the FSE table descriptions): bits leave from the low end of one buffer refilled a byte at a
// time; a read past the end pads with zeros and sets `overrun`, which the caller turns into an error once the
// bounded parse that reads it stops.
typedef struct ZstdForward ZstdForward;
struct ZstdForward
{
    const uint8_t* next;
    const uint8_t* end;
    uint64_t bits;
    uint32_t count;
    bool overrun;
};

static uint32_t zstd_forward_read(ZstdForward* forward, uint32_t bits)
{
    while (forward->count < bits && forward->next < forward->end)
    {
        forward->bits |= (uint64_t)(*forward->next) << forward->count;
        forward->next += 1;
        forward->count += 8;
    }
    forward->overrun = forward->overrun || forward->count < bits;
    const uint32_t value = bits == 0 ? 0 : (uint32_t)(forward->bits & ((1ull << bits) - 1));
    forward->bits >>= bits;
    forward->count = forward->count >= bits ? forward->count - bits : 0;
    return value;
}

// The byte the forward reader stands at, counting the byte its buffered bits partly hold as not yet passed.
static size_t zstd_forward_tell(const ZstdForward* forward, const uint8_t* start)
{
    const size_t loaded = (size_t)(forward->next - start);
    const size_t buffered = (forward->count + 7) / 8;
    return loaded >= buffered ? loaded - buffered : 0;
}

// Drop the bits to the next byte boundary, discarding whole buffered bytes past it: a table description ends where
// its last byte ends, and the next description (or an RLE symbol, or the backward stream) starts at a fresh byte.
static void zstd_forward_align(ZstdForward* forward)
{
    const uint32_t drop = forward->count % 8;
    forward->bits >>= drop;
    forward->count -= drop;
    forward->next -= forward->count / 8;
    forward->bits = 0;
    forward->count = 0;
}

// A backward bit reader (the FSE and Huffman streams): bits leave from the high end of a 64-bit buffer refilled
// from below, eight bytes at a time without a branch while eight remain to load; the stream's last byte's highest
// set bit is the end marker, below it the stream's first bits. `consumed` counts every bit read against `total`,
// the stream's bit length, so a read past the stream's start is caught at the block's end.
typedef struct ZstdBackward ZstdBackward;
struct ZstdBackward
{
    const uint8_t* data;
    const uint8_t* ptr;
    uint64_t bits;
    uint32_t count;
    uint64_t total;
    uint64_t consumed;
    bool valid;
};

static void zstd_backward_init(ZstdBackward* backward, const uint8_t* data, size_t size)
{
    const bool held = size != 0 && data[size - 1] != 0;
    const uint32_t last = held ? data[size - 1] : 0;
    const uint32_t marker = held ? 31u - (uint32_t)__builtin_clz(last) : 0;
    backward->data = data;
    backward->ptr = held ? data + size - 1 : data;
    backward->bits = marker == 0 ? 0 : ((uint64_t)(last & ((1u << marker) - 1)) << (64 - marker));
    backward->count = marker;
    backward->total = held ? (uint64_t)(size - 1) * 8 + marker : 0;
    backward->consumed = 0;
    backward->valid = held;
}

static void zstd_backward_refill(ZstdBackward* backward)
{
    while (backward->count <= 56 && backward->ptr > backward->data)
    {
        backward->ptr -= 1;
        backward->bits |= (uint64_t)(*backward->ptr) << (64 - backward->count - 8);
        backward->count += 8;
    }
}

static uint32_t zstd_backward_read(ZstdBackward* backward, uint32_t bits)
{
    uint32_t value = 0;
    if (bits != 0)
    {
        zstd_backward_refill(backward);
        value = (uint32_t)(backward->bits >> (64 - bits));
        backward->bits <<= bits;
        backward->count -= bits;
        backward->consumed += bits;
    }
    return value;
}

static uint32_t zstd_backward_peek(ZstdBackward* backward, uint32_t bits)
{
    uint32_t value = 0;
    if (bits != 0)
    {
        zstd_backward_refill(backward);
        value = (uint32_t)(backward->bits >> (64 - bits));
    }
    return value;
}

// One FSE decoding entry: the symbol at a state, how many bits the transition to the next state reads, and the
// base of that next state before the read bits are added.
typedef struct ZstdFseEntry ZstdFseEntry;
struct ZstdFseEntry
{
    uint16_t symbol;
    uint8_t nb_bits;
    uint16_t base;
};

// An FSE table description (RFC 8878, "FSE table description"): the accuracy log in four bits, then each symbol's
// normalized count in as many bits as the remaining mass needs, a count of zero repeating through a 2-bit run flag
// (each 3 one more run). `counts` (of `max_symbol + 1` entries, zeroed by the caller) takes the counts; symbols the
// description never reaches keep 0. The caller byte-aligns the reader after (zstd_forward_align).
static ZstdError zstd_read_counts(ZstdForward* forward, int16_t* counts, uint32_t max_symbol, uint32_t* accuracy)
{
    ZstdError result = ZSTD_ERROR_NONE;
    const uint32_t acc = zstd_forward_read(forward, 4) + 5;
    int32_t remaining = (int32_t)(1u << acc) + 1;
    uint32_t threshold = 1u << acc;
    uint32_t nb_bits = acc + 1;
    uint32_t charnum = 0;
    bool previous0 = false;
    if (acc > 15)
    {
        result = ZSTD_ERROR_FORMAT;
    }
    while (result == ZSTD_ERROR_NONE && remaining > 1)
    {
        if (previous0)
        {
            uint32_t zeros = charnum;
            uint32_t run = 3;
            while (run == 3)
            {
                run = zstd_forward_read(forward, 2);
                zeros += run;
            }
            if (zeros > max_symbol + 1)
            {
                result = ZSTD_ERROR_FORMAT;
            }
            while (result == ZSTD_ERROR_NONE && charnum < zeros)
            {
                counts[charnum] = 0;
                charnum += 1;
            }
            previous0 = false;
        }
        while (result == ZSTD_ERROR_NONE && threshold > (uint32_t)remaining)
        {
            threshold >>= 1;
            nb_bits -= 1;
        }
        if (result == ZSTD_ERROR_NONE)
        {
            const int32_t maximum = (int32_t)(2 * threshold - 1) - remaining;
            uint32_t value = zstd_forward_read(forward, nb_bits - 1);
            if ((int32_t)value >= maximum)
            {
                value += zstd_forward_read(forward, 1) << (nb_bits - 1);
                if (value >= threshold)
                {
                    value -= (uint32_t)maximum;
                }
            }
            const int32_t count = (int32_t)value - 1;
            if (charnum > max_symbol)
            {
                result = ZSTD_ERROR_FORMAT;
            }
            else
            {
                counts[charnum] = (int16_t)count;
                charnum += 1;
                remaining -= count < 0 ? -count : count;
                previous0 = count == 0;
            }
        }
    }
    if (result == ZSTD_ERROR_NONE && remaining != 1)
    {
        result = ZSTD_ERROR_FORMAT;
    }
    if (result == ZSTD_ERROR_NONE && forward->overrun)
    {
        result = ZSTD_ERROR_TRUNCATED;
    }
    *accuracy = acc;
    return result;
}

// The decoding table of a normalized-count distribution: symbols spread over the states by the FSE step (half the
// table plus an eighth plus three, skipping the low-probability area at the top), each state's entry carrying the
// next occurrence's bit count and base.
static ZstdError zstd_build_fse(const int16_t* counts, uint32_t count_count, uint32_t accuracy, ZstdFseEntry* entries)
{
    ZstdError result = ZSTD_ERROR_NONE;
    const uint32_t size = 1u << accuracy;
    uint16_t placed[1u << BUSTER_ZSTD_MAX_ACCURACY];
    uint32_t sym_next[BUSTER_ZSTD_SYMBOLS];
    uint32_t high = size - 1;
    if (accuracy > BUSTER_ZSTD_MAX_ACCURACY || count_count > BUSTER_ZSTD_SYMBOLS)
    {
        result = ZSTD_ERROR_FORMAT;
    }
    for (uint32_t symbol = 0; result == ZSTD_ERROR_NONE && symbol < count_count; symbol += 1)
    {
        sym_next[symbol] = 0;
        if (counts[symbol] == -1)
        {
            placed[high] = (uint16_t)symbol;
            high -= 1;
            sym_next[symbol] = 1;
        }
        else if (counts[symbol] > 0)
        {
            sym_next[symbol] = (uint32_t)counts[symbol];
        }
    }
    {
        const uint32_t step = (size >> 1) + (size >> 3) + 3;
        const uint32_t mask = size - 1;
        uint32_t position = 0;
        for (uint32_t symbol = 0; result == ZSTD_ERROR_NONE && symbol < count_count; symbol += 1)
        {
            for (int32_t at = 0; at < counts[symbol]; at += 1)
            {
                placed[position] = (uint16_t)symbol;
                position = (position + step) & mask;
                while (position > high)
                {
                    position = (position + step) & mask;
                }
            }
        }
        if (result == ZSTD_ERROR_NONE && position != 0)
        {
            result = ZSTD_ERROR_FORMAT;
        }
    }
    for (uint32_t state = 0; result == ZSTD_ERROR_NONE && state < size; state += 1)
    {
        const uint16_t symbol = placed[state];
        const uint32_t next = sym_next[symbol];
        sym_next[symbol] = next + 1;
        const uint32_t nb_bits = accuracy - (31u - (uint32_t)__builtin_clz(next));
        entries[state] = (ZstdFseEntry){ .symbol = symbol, .nb_bits = (uint8_t)nb_bits, .base = (uint16_t)((next << nb_bits) - size) };
    }
    return result;
}

static const int16_t zstd_predefined_ll[BUSTER_ZSTD_PREDEFINED_LL] = {
    4, 3, 2, 2, 2, 2, 2, 2,
    2, 2, 2, 2, 2, 1, 1, 1,
    2, 2, 2, 2, 2, 2, 2, 2,
    2, 3, 2, 1, 1, 1, 1, 1,
    -1, -1, -1, -1,
};

static const int16_t zstd_predefined_ml[BUSTER_ZSTD_PREDEFINED_ML] = {
    1, 4, 3, 2, 2, 2, 2, 2,
    2, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, -1, -1,
    -1, -1, -1, -1, -1,
};

static const int16_t zstd_predefined_of[BUSTER_ZSTD_PREDEFINED_OF] = {
    1, 1, 1, 1, 1, 1, 2, 2,
    2, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    -1, -1, -1, -1, -1,
};

// A generic FSE stream (the Huffman weights): one backward stream decoded by two interleaved states, the symbols
// alternating between them until the stream's bits run out (the last symbol's transition reads past the stream's
// start into zeros). The table description leads the stream and aligns the reader to the stream's first byte.
static ZstdError zstd_fse_decompress(const uint8_t* source, size_t size, uint8_t* output, size_t capacity, size_t* produced)
{
    ZstdError result = ZSTD_ERROR_NONE;
    int16_t counts[BUSTER_ZSTD_SYMBOLS];
    ZstdFseEntry entries[1u << BUSTER_ZSTD_WEIGHTS_MAX_LOG];
    uint32_t accuracy = 0;
    size_t count = 0;
    ZstdForward forward = { .next = source, .end = source + size };
    for (uint32_t symbol = 0; symbol < BUSTER_ZSTD_SYMBOLS; symbol += 1)
    {
        counts[symbol] = 0;
    }
    result = size == 0 ? ZSTD_ERROR_TRUNCATED : zstd_read_counts(&forward, counts, BUSTER_ZSTD_SYMBOLS - 1, &accuracy);
    if (result == ZSTD_ERROR_NONE && accuracy > BUSTER_ZSTD_WEIGHTS_MAX_LOG)
    {
        result = ZSTD_ERROR_FORMAT;
    }
    if (result == ZSTD_ERROR_NONE)
    {
        zstd_forward_align(&forward);
        result = zstd_build_fse(counts, BUSTER_ZSTD_SYMBOLS, accuracy, entries);
    }
    {
        const size_t stream_size = result == ZSTD_ERROR_NONE ? size - (size_t)(forward.next - source) : 0;
        ZstdBackward backward = { 0 };
        zstd_backward_init(&backward, forward.next, stream_size);
        if (result == ZSTD_ERROR_NONE && !backward.valid)
        {
            result = ZSTD_ERROR_DATA;
        }
        uint32_t state1 = result == ZSTD_ERROR_NONE ? zstd_backward_read(&backward, accuracy) : 0;
        uint32_t state2 = result == ZSTD_ERROR_NONE ? zstd_backward_read(&backward, accuracy) : 0;
        bool done = result != ZSTD_ERROR_NONE;
        while (!done)
        {
            const ZstdFseEntry first = entries[state1];
            if (count >= capacity)
            {
                result = ZSTD_ERROR_DATA;
                done = true;
            }
            else
            {
                output[count] = (uint8_t)first.symbol;
                count += 1;
                state1 = first.base + zstd_backward_read(&backward, first.nb_bits);
                if (backward.consumed > backward.total)
                {
                    if (count >= capacity)
                    {
                        result = ZSTD_ERROR_DATA;
                    }
                    else
                    {
                        output[count] = (uint8_t)entries[state2].symbol;
                        count += 1;
                    }
                    done = true;
                }
                else
                {
                    const ZstdFseEntry second = entries[state2];
                    if (count >= capacity)
                    {
                        result = ZSTD_ERROR_DATA;
                        done = true;
                    }
                    else
                    {
                        output[count] = (uint8_t)second.symbol;
                        count += 1;
                        state2 = second.base + zstd_backward_read(&backward, second.nb_bits);
                        if (backward.consumed > backward.total)
                        {
                            if (count >= capacity)
                            {
                                result = ZSTD_ERROR_DATA;
                            }
                            else
                            {
                                output[count] = (uint8_t)entries[state1].symbol;
                                count += 1;
                            }
                            done = true;
                        }
                    }
                }
            }
        }
    }
    *produced = count;
    return result;
}

// A Huffman decoding table: the entry at each value of the next `table_log` stream bits (as the backward reader
// peeks them, first bit highest), holding the symbol and the code's bit length. An entry of zero bits is no code.
typedef struct ZstdHuffmanEntry ZstdHuffmanEntry;
struct ZstdHuffmanEntry
{
    uint8_t symbol;
    uint8_t bits;
};

typedef struct ZstdHuffman ZstdHuffman;
struct ZstdHuffman
{
    uint32_t table_log;
    ZstdHuffmanEntry entries[1u << BUSTER_ZSTD_HUFFMAN_MAX_LOG];
};

// The Huffman tree description: a header byte past 127 gives the weights directly, two per byte high nibble first;
// below it, the weights are a generic FSE stream of that many bytes. The last symbol's weight is implied (the rest
// of the 2^tableLog mass after the coded weights, a clean power of two). Codes are assigned as the decoder's table
// fills: longest codes first (weight 1), symbols ascending within a weight. `header_size` takes the description's
// byte length in the source.
static ZstdError zstd_huffman_read(const uint8_t* source, size_t size, ZstdHuffman* huffman, size_t* header_size)
{
    ZstdError result = ZSTD_ERROR_NONE;
    uint8_t weights[BUSTER_ZSTD_SYMBOLS];
    size_t o_size = 0;
    size_t consumed = 0;
    memset(weights, 0, sizeof(weights));
    if (size == 0)
    {
        result = ZSTD_ERROR_TRUNCATED;
    }
    if (result == ZSTD_ERROR_NONE && source[0] >= 128)
    {
        o_size = (size_t)source[0] - 127;
        consumed = 1 + (o_size + 1) / 2;
        if (consumed > size)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        for (size_t symbol = 0; result == ZSTD_ERROR_NONE && symbol < o_size; symbol += 1)
        {
            const uint8_t byte = source[1 + symbol / 2];
            weights[symbol] = symbol % 2 == 0 ? (uint8_t)(byte >> 4) : (uint8_t)(byte & 15);
        }
    }
    if (result == ZSTD_ERROR_NONE && source[0] < 128)
    {
        const size_t stream = source[0];
        consumed = stream + 1;
        if (consumed > size)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else
        {
            result = zstd_fse_decompress(source + 1, stream, weights, BUSTER_ZSTD_SYMBOLS - 1, &o_size);
        }
    }
    uint32_t weight_total = 0;
    for (size_t symbol = 0; result == ZSTD_ERROR_NONE && symbol < o_size; symbol += 1)
    {
        if (weights[symbol] > BUSTER_ZSTD_HUFFMAN_MAX_LOG)
        {
            result = ZSTD_ERROR_FORMAT;
        }
        else
        {
            weight_total += ((1u << weights[symbol]) >> 1);
        }
    }
    const uint32_t table_log = result == ZSTD_ERROR_NONE && weight_total != 0 ? 32u - (uint32_t)__builtin_clz(weight_total) : 0;
    if (result == ZSTD_ERROR_NONE && weight_total == 0)
    {
        result = ZSTD_ERROR_FORMAT;
    }
    if (result == ZSTD_ERROR_NONE && table_log > BUSTER_ZSTD_HUFFMAN_MAX_LOG)
    {
        result = ZSTD_ERROR_FORMAT;
    }
    if (result == ZSTD_ERROR_NONE)
    {
        const uint32_t rest = (1u << table_log) - weight_total;
        if (rest == 0 || (rest & (rest - 1)) != 0)
        {
            result = ZSTD_ERROR_FORMAT;
        }
        else
        {
            weights[o_size] = (uint8_t)(32u - (uint32_t)__builtin_clz(rest));
        }
    }
    if (result == ZSTD_ERROR_NONE)
    {
        const size_t nb_symbols = o_size + 1;
        uint32_t entry = 0;
        memset(huffman->entries, 0, sizeof(huffman->entries));
        huffman->table_log = table_log;
        for (uint32_t weight = 1; weight <= table_log; weight += 1)
        {
            const uint32_t length = 1u << (weight - 1);
            const uint32_t nb_bits = table_log + 1 - weight;
            const uint32_t span = 1u << (table_log - nb_bits);
            for (size_t symbol = 0; symbol < nb_symbols; symbol += 1)
            {
                if (weights[symbol] == weight)
                {
                    const uint32_t code = entry >> (weight - 1);
                    for (uint32_t at = 0; at < span; at += 1)
                    {
                        huffman->entries[(code << (table_log - nb_bits)) + at] = (ZstdHuffmanEntry){ .symbol = (uint8_t)symbol, .bits = (uint8_t)nb_bits };
                    }
                    entry += length;
                }
            }
        }
        if (entry != (1u << table_log))
        {
            result = ZSTD_ERROR_FORMAT;
        }
    }
    *header_size = consumed;
    return result;
}

// One Huffman stream (a whole literals section in single-stream mode, or one of four quarters): `count` symbols
// from the backward stream.
static ZstdError zstd_huffman_decode_stream(const uint8_t* source, size_t size, const ZstdHuffman* huffman, uint8_t* output, size_t count)
{
    ZstdError result = ZSTD_ERROR_NONE;
    ZstdBackward backward = { 0 };
    zstd_backward_init(&backward, source, size);
    if (count != 0 && !backward.valid)
    {
        result = ZSTD_ERROR_DATA;
    }
    for (size_t at = 0; result == ZSTD_ERROR_NONE && at < count; at += 1)
    {
        const ZstdHuffmanEntry entry = huffman->entries[zstd_backward_peek(&backward, huffman->table_log)];
        if (entry.bits == 0)
        {
            result = ZSTD_ERROR_DATA;
        }
        else
        {
            zstd_backward_read(&backward, entry.bits);
            output[at] = entry.symbol;
        }
    }
    if (result == ZSTD_ERROR_NONE && backward.consumed > backward.total)
    {
        result = ZSTD_ERROR_DATA;
    }
    return result;
}

// One sequence table (literal lengths, offsets or match lengths): an RLE symbol, or an FSE table built from a
// description, carried over a frame's blocks when a later block repeats it.
typedef struct ZstdSequenceTable ZstdSequenceTable;
struct ZstdSequenceTable
{
    bool present;
    bool rle;
    uint16_t symbol;
    uint32_t accuracy;
    ZstdFseEntry entries[1u << BUSTER_ZSTD_MAX_ACCURACY];
};

// What a frame carries between its blocks: the three sequence tables, the Huffman table, the repeat offsets, and
// the literals scratch (the caller's, at most a block's regenerated size).
typedef struct ZstdFrameState ZstdFrameState;
struct ZstdFrameState
{
    ZstdSequenceTable ll;
    ZstdSequenceTable of;
    ZstdSequenceTable ml;
    ZstdHuffman huffman;
    bool have_huffman;
    uint64_t repeats[3];
    uint8_t* literals;
};

static const uint32_t zstd_ll_base[36] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536,
};

static const uint8_t zstd_ll_extra[36] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
};

static const uint32_t zstd_ml_base[53] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 12,
    13, 14, 15, 16, 17, 18, 19, 20, 21, 22,
    23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
    33, 34, 35, 37, 39, 41, 43, 47, 51, 59,
    67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195,
    16387, 32771, 65539,
};

static const uint8_t zstd_ml_extra[53] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11,
    12, 13, 14, 15, 16,
};

// One sequence table from its mode byte: predefined (its distribution built), a single repeated symbol (one byte
// of the descriptions, at the forward reader's byte), a described FSE table, or the previous block's table again.
static ZstdError zstd_read_sequence_table(ZstdForward* forward, const uint8_t* start, ZstdSequenceTable* table, uint32_t mode, uint32_t max_symbol,
                                          uint32_t max_accuracy, const int16_t* predefined, uint32_t predefined_count, uint32_t predefined_accuracy)
{
    ZstdError result = ZSTD_ERROR_NONE;
    if (mode == 0)
    {
        result = zstd_build_fse(predefined, predefined_count, predefined_accuracy, table->entries);
        table->rle = result == ZSTD_ERROR_NONE ? false : table->rle;
        table->accuracy = predefined_accuracy;
        table->present = result == ZSTD_ERROR_NONE ? true : table->present;
    }
    else if (mode == 1)
    {
        const size_t at = zstd_forward_tell(forward, start);
        if (at >= (size_t)(forward->end - start))
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else if (start[at] > max_symbol)
        {
            result = ZSTD_ERROR_FORMAT;
        }
        else
        {
            table->rle = true;
            table->symbol = start[at];
            table->present = true;
            forward->next = start + at + 1;
            forward->bits = 0;
            forward->count = 0;
        }
    }
    else if (mode == 2)
    {
        int16_t counts[BUSTER_ZSTD_SYMBOLS];
        uint32_t accuracy = 0;
        memset(counts, 0, sizeof(counts));
        result = zstd_read_counts(forward, counts, max_symbol, &accuracy);
        if (result == ZSTD_ERROR_NONE && accuracy > max_accuracy)
        {
            result = ZSTD_ERROR_FORMAT;
        }
        if (result == ZSTD_ERROR_NONE)
        {
            zstd_forward_align(forward);
            result = zstd_build_fse(counts, max_symbol + 1, accuracy, table->entries);
        }
        table->rle = result == ZSTD_ERROR_NONE ? false : table->rle;
        table->accuracy = accuracy;
        table->present = result == ZSTD_ERROR_NONE ? true : table->present;
    }
    else if (!table->present)
    {
        result = ZSTD_ERROR_FORMAT;
    }
    return result;
}

// A block's literals section: raw bytes, one repeated byte, or a Huffman stream (one stream or four, its tree
// described in the section or reused from the frame's previous block). The literals land in the state's scratch;
// `consumed` takes the section's byte length in the source and `literal_size` the regenerated length.
static ZstdError zstd_decode_literals(const uint8_t* source, size_t size, ZstdFrameState* state, size_t* consumed, size_t* literal_size)
{
    ZstdError result = ZSTD_ERROR_NONE;
    const uint32_t lit_type = size == 0 ? 0 : source[0] & 3;
    if (size == 0)
    {
        result = ZSTD_ERROR_TRUNCATED;
    }
    if (result == ZSTD_ERROR_NONE && lit_type <= 1)
    {
        const uint32_t size_format = (source[0] >> 2) & 3;
        size_t header = 0;
        size_t regen = 0;
        if (size_format == 0 || size_format == 2)
        {
            header = 1;
            regen = source[0] >> 3;
        }
        else if (size_format == 1)
        {
            header = 2;
            regen = size >= 2 ? (size_t)(((uint32_t)source[0] | ((uint32_t)source[1] << 8)) >> 4) : 0;
        }
        else
        {
            header = 3;
            regen = size >= 3 ? (size_t)(((uint32_t)source[0] | ((uint32_t)source[1] << 8) | ((uint32_t)source[2] << 16)) >> 4) : 0;
        }
        if (header > size)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else if (lit_type == 0 && regen > size - header)
        {
            result = ZSTD_ERROR_DATA;
        }
        else if (regen > BUSTER_ZSTD_BLOCK_MAX)
        {
            result = ZSTD_ERROR_DATA;
        }
        else if (lit_type == 0)
        {
            memcpy(state->literals, source + header, regen);
        }
        else if (header >= size)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else
        {
            memset(state->literals, source[header], regen);
        }
        *consumed = lit_type == 0 ? header + regen : header + 1;
        *literal_size = regen;
    }
    if (result == ZSTD_ERROR_NONE && lit_type >= 2)
    {
        const uint32_t code = (source[0] >> 2) & 3;
        size_t header = 0;
        size_t lit_size = 0;
        size_t lit_csize = 0;
        bool single = false;
        header = code <= 1 ? 3 : code == 2 ? 4 : 5;
        single = code == 0;
        if (size < 4)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else if (header > size)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else
        {
            const uint32_t packed = (uint32_t)source[0] | ((uint32_t)source[1] << 8) | ((uint32_t)source[2] << 16) | ((uint32_t)source[3] << 24);
            if (code <= 1)
            {
                lit_size = (packed >> 4) & 0x3FF;
                lit_csize = (packed >> 14) & 0x3FF;
            }
            else if (code == 2)
            {
                lit_size = (packed >> 4) & 0x3FFF;
                lit_csize = packed >> 18;
            }
            else
            {
                lit_size = (packed >> 4) & 0x3FFFF;
                lit_csize = (packed >> 22) + ((size_t)source[4] << 10);
            }
        }
        if (result == ZSTD_ERROR_NONE && !single && lit_size < 6)
        {
            result = ZSTD_ERROR_DATA;
        }
        if (result == ZSTD_ERROR_NONE && lit_csize > size - header)
        {
            result = ZSTD_ERROR_DATA;
        }
        if (result == ZSTD_ERROR_NONE && lit_size > BUSTER_ZSTD_BLOCK_MAX)
        {
            result = ZSTD_ERROR_DATA;
        }
        size_t header_size = 0;
        if (result == ZSTD_ERROR_NONE && lit_type == 2)
        {
            result = zstd_huffman_read(source + header, lit_csize, &state->huffman, &header_size);
            state->have_huffman = result == ZSTD_ERROR_NONE ? true : state->have_huffman;
        }
        else if (result == ZSTD_ERROR_NONE && !state->have_huffman)
        {
            result = ZSTD_ERROR_FORMAT;
        }
        const uint8_t* streams = source + header + header_size;
        const size_t streams_size = result == ZSTD_ERROR_NONE && lit_csize >= header_size ? lit_csize - header_size : 0;
        if (result == ZSTD_ERROR_NONE && single)
        {
            result = zstd_huffman_decode_stream(streams, streams_size, &state->huffman, state->literals, lit_size);
        }
        if (result == ZSTD_ERROR_NONE && !single)
        {
            if (streams_size < 6)
            {
                result = ZSTD_ERROR_DATA;
            }
            else
            {
                const size_t length1 = (size_t)streams[0] | ((size_t)streams[1] << 8);
                const size_t length2 = (size_t)streams[2] | ((size_t)streams[3] << 8);
                const size_t length3 = (size_t)streams[4] | ((size_t)streams[5] << 8);
                const size_t quarters = length1 + length2 + length3 + 6;
                const size_t segment = (lit_size + 3) / 4;
                const size_t lengths[4] = { length1, length2, length3, quarters <= streams_size ? streams_size - quarters : 0 };
                const size_t counts[4] = { segment, segment, segment, lit_size - 3 * segment };
                if (quarters > streams_size)
                {
                    result = ZSTD_ERROR_DATA;
                }
                const uint8_t* at = streams + 6;
                uint8_t* into = state->literals;
                for (uint32_t stream = 0; result == ZSTD_ERROR_NONE && stream < 4; stream += 1)
                {
                    result = zstd_huffman_decode_stream(at, lengths[stream], &state->huffman, into, counts[stream]);
                    at += lengths[stream];
                    into += counts[stream];
                }
            }
        }
        *consumed = header + lit_csize;
        *literal_size = lit_size;
    }
    return result;
}

static uint32_t zstd_sequence_symbol(const ZstdSequenceTable* table, uint32_t state)
{
    return table->rle ? table->symbol : table->entries[state].symbol;
}

static uint32_t zstd_sequence_next(ZstdBackward* backward, const ZstdSequenceTable* table, uint32_t state)
{
    uint32_t next = state;
    if (!table->rle)
    {
        const ZstdFseEntry entry = table->entries[state];
        next = entry.base + zstd_backward_read(backward, entry.nb_bits);
    }
    return next;
}

// A block's sequences section, executed over the literals in the state's scratch into the output at `frame_out`
// (the frame's start, so a match may reach into earlier blocks): each sequence copies its literals, then its match
// from its offset back, resolving the repeat codes 1, 2 and 3 against the frame's repeat offsets. `produced` is
// the frame's output before this block, `capacity` the frame output's room, `block_produced` what this block made.
static ZstdError zstd_decode_sequences(const uint8_t* source, size_t size, ZstdFrameState* state, uint8_t* frame_out, size_t produced,
                                       size_t capacity, size_t literal_size, size_t* block_produced)
{
    ZstdError result = ZSTD_ERROR_NONE;
    uint32_t nseq = 0;
    size_t header = 0;
    if (size == 0)
    {
        result = ZSTD_ERROR_TRUNCATED;
    }
    else if (source[0] == 0)
    {
        header = 1;
    }
    else if (source[0] < 128)
    {
        nseq = source[0];
        header = 2;
    }
    else if (source[0] < 255)
    {
        nseq = ((uint32_t)(source[0] - 128) << 8) + (size > 1 ? source[1] : 0);
        header = 3;
    }
    else
    {
        nseq = (size > 2 ? source[1] : 0) + ((size > 2 ? source[2] : 0) << 8) + 0x7F00;
        header = 4;
    }
    if (result == ZSTD_ERROR_NONE && header > size)
    {
        result = ZSTD_ERROR_TRUNCATED;
    }
    const uint32_t modes = result == ZSTD_ERROR_NONE && nseq != 0 ? source[header - 1] : 0;
    ZstdForward forward = { .next = source + (header < size ? header : size), .end = source + size };
    if (result == ZSTD_ERROR_NONE && nseq != 0)
    {
        result = zstd_read_sequence_table(&forward, source + header, &state->ll, (modes >> 6) & 3, 35, 9, zstd_predefined_ll, BUSTER_ZSTD_PREDEFINED_LL, 6);
    }
    if (result == ZSTD_ERROR_NONE && nseq != 0)
    {
        result = zstd_read_sequence_table(&forward, source + header, &state->of, (modes >> 4) & 3, 31, 8, zstd_predefined_of, BUSTER_ZSTD_PREDEFINED_OF, 5);
    }
    if (result == ZSTD_ERROR_NONE && nseq != 0)
    {
        result = zstd_read_sequence_table(&forward, source + header, &state->ml, (modes >> 2) & 3, 52, 9, zstd_predefined_ml, BUSTER_ZSTD_PREDEFINED_ML, 6);
    }
    size_t made = 0;
    size_t lit_pos = 0;
    if (result == ZSTD_ERROR_NONE && nseq == 0)
    {
        if (literal_size > capacity - produced)
        {
            result = ZSTD_ERROR_DATA;
        }
        else
        {
            memcpy(frame_out + produced, state->literals, literal_size);
            made = literal_size;
        }
    }
    {
        const size_t stream_at = result == ZSTD_ERROR_NONE ? (size_t)(forward.next - source) : size;
        ZstdBackward backward = { 0 };
        zstd_backward_init(&backward, source + stream_at, size - stream_at);
        if (result == ZSTD_ERROR_NONE && nseq != 0 && !backward.valid)
        {
            result = ZSTD_ERROR_DATA;
        }
        uint32_t ll_state = 0;
        uint32_t of_state = 0;
        uint32_t ml_state = 0;
        if (result == ZSTD_ERROR_NONE && nseq != 0)
        {
            ll_state = state->ll.rle ? 0 : zstd_backward_read(&backward, state->ll.accuracy);
            of_state = state->of.rle ? 0 : zstd_backward_read(&backward, state->of.accuracy);
            ml_state = state->ml.rle ? 0 : zstd_backward_read(&backward, state->ml.accuracy);
        }
        for (uint32_t sequence = 0; result == ZSTD_ERROR_NONE && sequence < nseq; sequence += 1)
        {
            const uint32_t ll_code = zstd_sequence_symbol(&state->ll, ll_state);
            const uint32_t ml_code = zstd_sequence_symbol(&state->ml, ml_state);
            const uint32_t of_code = zstd_sequence_symbol(&state->of, of_state);
            const uint64_t of_value = ((uint64_t)1 << of_code) + zstd_backward_read(&backward, of_code);
            const size_t match_length = zstd_ml_base[ml_code] + zstd_backward_read(&backward, zstd_ml_extra[ml_code]);
            const size_t lit_length = zstd_ll_base[ll_code] + zstd_backward_read(&backward, zstd_ll_extra[ll_code]);
            if (sequence + 1 < nseq)
            {
                ll_state = zstd_sequence_next(&backward, &state->ll, ll_state);
                ml_state = zstd_sequence_next(&backward, &state->ml, ml_state);
                of_state = zstd_sequence_next(&backward, &state->of, of_state);
            }
            uint64_t offset = 0;
            if (of_value > 3)
            {
                offset = of_value - 3;
                state->repeats[2] = state->repeats[1];
                state->repeats[1] = state->repeats[0];
                state->repeats[0] = offset;
            }
            else if (lit_length == 0 && of_value == 1)
            {
                offset = state->repeats[1];
                state->repeats[1] = state->repeats[0];
                state->repeats[0] = offset;
            }
            else if (lit_length == 0 && of_value == 2)
            {
                offset = state->repeats[2];
                state->repeats[2] = state->repeats[1];
                state->repeats[1] = state->repeats[0];
                state->repeats[0] = offset;
            }
            else if (lit_length == 0)
            {
                offset = state->repeats[0] >= 1 ? state->repeats[0] - 1 : 0;
                state->repeats[2] = state->repeats[1];
                state->repeats[1] = state->repeats[0];
                state->repeats[0] = offset;
            }
            else if (of_value == 1)
            {
                offset = state->repeats[0];
            }
            else if (of_value == 2)
            {
                offset = state->repeats[1];
                state->repeats[1] = state->repeats[0];
                state->repeats[0] = offset;
            }
            else
            {
                offset = state->repeats[2];
                state->repeats[2] = state->repeats[1];
                state->repeats[1] = state->repeats[0];
                state->repeats[0] = offset;
            }
            if (offset == 0 || offset > produced + made + lit_length)
            {
                result = ZSTD_ERROR_DATA;
            }
            else if (lit_length > literal_size - lit_pos)
            {
                result = ZSTD_ERROR_DATA;
            }
            else if (lit_length + match_length > capacity - produced - made)
            {
                result = ZSTD_ERROR_DATA;
            }
            else
            {
                uint8_t* const into = frame_out + produced + made;
                memcpy(into, state->literals + lit_pos, lit_length);
                const uint8_t* const from = into + lit_length - (size_t)offset;
                if (offset >= match_length)
                {
                    memcpy(into + lit_length, from, match_length);
                }
                else
                {
                    for (size_t at = 0; at < match_length; at += 1)
                    {
                        into[lit_length + at] = from[at];
                    }
                }
                lit_pos += lit_length;
                made += lit_length + match_length;
            }
        }
        if (result == ZSTD_ERROR_NONE && nseq != 0 && backward.consumed > backward.total)
        {
            result = ZSTD_ERROR_DATA;
        }
        // The literals no sequence took are the block's tail.
        if (result == ZSTD_ERROR_NONE && nseq != 0)
        {
            const size_t trailing = literal_size - lit_pos;
            if (trailing > capacity - produced - made)
            {
                result = ZSTD_ERROR_DATA;
            }
            else
            {
                memcpy(frame_out + produced + made, state->literals + lit_pos, trailing);
                made += trailing;
            }
        }
    }
    *block_produced = made;
    return result;
}

// xxHash64 (the frame content checksum is its low 32 bits): four accumulators over 32-byte stripes, a final mix.
static uint64_t zstd_xxhash64(const uint8_t* source, size_t size)
{
    const uint64_t prime1 = 0x9E3779B185EBCA87ull;
    const uint64_t prime2 = 0xC2B2AE3D27D4EB4Full;
    const uint64_t prime3 = 0x165667B19E3779F9ull;
    const uint64_t prime4 = 0x85EBCA77C2B2AE63ull;
    const uint64_t prime5 = 0x27D4EB2F165667C5ull;
    uint64_t hash = 0;
    const uint8_t* next = source;
    const uint8_t* const end = source + size;
    if (size >= 32)
    {
        uint64_t acc1 = prime1 + prime2;
        uint64_t acc2 = prime2;
        uint64_t acc3 = 0;
        uint64_t acc4 = -prime1;
        const uint8_t* const limit = end - 31;
        while (next < limit)
        {
            uint64_t lane = 0;
            memcpy(&lane, next, 8);
            acc1 += lane * prime2;
            acc1 = (acc1 << 31) | (acc1 >> 33);
            acc1 *= prime1;
            memcpy(&lane, next + 8, 8);
            acc2 += lane * prime2;
            acc2 = (acc2 << 31) | (acc2 >> 33);
            acc2 *= prime1;
            memcpy(&lane, next + 16, 8);
            acc3 += lane * prime2;
            acc3 = (acc3 << 31) | (acc3 >> 33);
            acc3 *= prime1;
            memcpy(&lane, next + 24, 8);
            acc4 += lane * prime2;
            acc4 = (acc4 << 31) | (acc4 >> 33);
            acc4 *= prime1;
            next += 32;
        }
        hash = ((acc1 << 1) | (acc1 >> 63)) + ((acc2 << 7) | (acc2 >> 57)) + ((acc3 << 12) | (acc3 >> 52)) + ((acc4 << 18) | (acc4 >> 46));
        uint64_t merged = acc1 * prime2;
        merged = (merged << 31) | (merged >> 33);
        merged *= prime1;
        hash ^= merged;
        hash = hash * prime1 + prime4;
        merged = acc2 * prime2;
        merged = (merged << 31) | (merged >> 33);
        merged *= prime1;
        hash ^= merged;
        hash = hash * prime1 + prime4;
        merged = acc3 * prime2;
        merged = (merged << 31) | (merged >> 33);
        merged *= prime1;
        hash ^= merged;
        hash = hash * prime1 + prime4;
        merged = acc4 * prime2;
        merged = (merged << 31) | (merged >> 33);
        merged *= prime1;
        hash ^= merged;
        hash = hash * prime1 + prime4;
    }
    else
    {
        hash = prime5;
    }
    hash += (uint64_t)size;
    while (next + 8 <= end)
    {
        uint64_t lane = 0;
        memcpy(&lane, next, 8);
        lane *= prime2;
        lane = (lane << 31) | (lane >> 33);
        lane *= prime1;
        hash ^= lane;
        hash = ((hash << 27) | (hash >> 37)) * prime1 + prime4;
        next += 8;
    }
    if (next + 4 <= end)
    {
        uint32_t lane = 0;
        memcpy(&lane, next, 4);
        hash ^= (uint64_t)lane * prime1;
        hash = ((hash << 23) | (hash >> 41)) * prime2 + prime3;
        next += 4;
    }
    while (next < end)
    {
        hash ^= (uint64_t)(*next) * prime5;
        hash = ((hash << 11) | (hash >> 53)) * prime1;
        next += 1;
    }
    hash ^= hash >> 33;
    hash *= prime2;
    hash ^= hash >> 29;
    hash *= prime3;
    hash ^= hash >> 32;
    return hash;
}

#define BUSTER_ZSTD_MAGIC 0xFD2FB528u
#define BUSTER_ZSTD_SKIPPABLE_MAGIC 0x184D2A50u
#define BUSTER_ZSTD_SKIPPABLE_MASK 0xFFFFFFF0u

static uint32_t zstd_le32(const uint8_t* source)
{
    return (uint32_t)source[0] | ((uint32_t)source[1] << 8) | ((uint32_t)source[2] << 16) | ((uint32_t)source[3] << 24);
}

// One regular frame: its header (window, dictionary, content size), its blocks to the last, and its content
// checksum when present. The frame's tables start empty (a block repeating one is then an error). `consumed` takes
// the frame's byte length in the source, `produced` its regenerated length within `capacity`.
static ZstdError zstd_decompress_frame(const uint8_t* source, size_t size, ZstdFrameState* state, uint8_t* destination, size_t capacity,
                                       size_t* consumed, size_t* produced)
{
    static const uint8_t dictid_sizes[4] = { 0, 1, 2, 4 };
    static const uint8_t fcs_sizes[4] = { 0, 2, 4, 8 };
    static const uint8_t fcs_sizes_single[4] = { 1, 2, 4, 8 };
    ZstdError result = ZSTD_ERROR_NONE;
    size_t pos = 0;
    size_t made = 0;
    if (size < 4)
    {
        result = ZSTD_ERROR_TRUNCATED;
    }
    else if (zstd_le32(source) != BUSTER_ZSTD_MAGIC)
    {
        result = ZSTD_ERROR_FORMAT;
    }
    else if (size < 5)
    {
        result = ZSTD_ERROR_TRUNCATED;
    }
    const uint32_t descriptor = result == ZSTD_ERROR_NONE ? source[4] : 0;
    const uint32_t fcs_flag = descriptor >> 6;
    const bool single_segment = (descriptor & 0x20) != 0;
    const bool checksum = (descriptor & 0x04) != 0;
    const uint32_t dictid_flag = descriptor & 3;
    pos = 5;
    if (result == ZSTD_ERROR_NONE && !single_segment)
    {
        if (pos >= size)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else
        {
            pos += 1;
        }
    }
    const uint32_t dictid_size = dictid_sizes[dictid_flag];
    if (result == ZSTD_ERROR_NONE && dictid_size != 0)
    {
        if (dictid_size > size - pos)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else
        {
            for (uint32_t at = 0; at < dictid_size; at += 1)
            {
                if (source[pos + at] != 0)
                {
                    result = ZSTD_ERROR_FORMAT;
                }
            }
            pos += dictid_size;
        }
    }
    const uint32_t fcs_size = single_segment ? fcs_sizes_single[fcs_flag] : fcs_sizes[fcs_flag];
    uint64_t fcs = 0;
    if (result == ZSTD_ERROR_NONE && fcs_size != 0)
    {
        if (fcs_size > size - pos)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else
        {
            for (uint32_t at = 0; at < fcs_size; at += 1)
            {
                fcs |= (uint64_t)source[pos + at] << (8 * at);
            }
            if (fcs_size == 2)
            {
                fcs += 256;
            }
            pos += fcs_size;
        }
    }
    state->ll.present = false;
    state->of.present = false;
    state->ml.present = false;
    state->have_huffman = false;
    state->repeats[0] = 1;
    state->repeats[1] = 4;
    state->repeats[2] = 8;
    bool last = false;
    while (result == ZSTD_ERROR_NONE && !last)
    {
        if (pos + 3 > size)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else
        {
            const uint32_t header = (uint32_t)source[pos] | ((uint32_t)source[pos + 1] << 8) | ((uint32_t)source[pos + 2] << 16);
            const uint32_t type = (header >> 1) & 3;
            const size_t block_size = header >> 3;
            const uint8_t* const block = source + pos + 3;
            const size_t block_left = size - (pos + 3);
            last = (header & 1) != 0;
            if (type == 3)
            {
                result = ZSTD_ERROR_FORMAT;
            }
            else if (type == 0)
            {
                if (block_size > block_left)
                {
                    result = ZSTD_ERROR_TRUNCATED;
                }
                else if (block_size > BUSTER_ZSTD_BLOCK_MAX || block_size > capacity - made)
                {
                    result = ZSTD_ERROR_DATA;
                }
                else
                {
                    memcpy(destination + made, block, block_size);
                    made += block_size;
                    pos += 3 + block_size;
                }
            }
            else if (type == 1)
            {
                if (block_left < 1)
                {
                    result = ZSTD_ERROR_TRUNCATED;
                }
                else if (block_size > BUSTER_ZSTD_BLOCK_MAX || block_size > capacity - made)
                {
                    result = ZSTD_ERROR_DATA;
                }
                else
                {
                    memset(destination + made, block[0], block_size);
                    made += block_size;
                    pos += 4;
                }
            }
            else
            {
                if (block_size > block_left)
                {
                    result = ZSTD_ERROR_TRUNCATED;
                }
                else
                {
                    size_t lit_consumed = 0;
                    size_t lit_size = 0;
                    size_t block_made = 0;
                    result = zstd_decode_literals(block, block_size, state, &lit_consumed, &lit_size);
                    if (result == ZSTD_ERROR_NONE)
                    {
                        result = zstd_decode_sequences(block + lit_consumed, block_size - lit_consumed, state, destination, made, capacity, lit_size,
                                                       &block_made);
                    }
                    if (result == ZSTD_ERROR_NONE && block_made > BUSTER_ZSTD_BLOCK_MAX)
                    {
                        result = ZSTD_ERROR_DATA;
                    }
                    if (result == ZSTD_ERROR_NONE)
                    {
                        made += block_made;
                        pos += 3 + block_size;
                    }
                }
            }
        }
    }
    if (result == ZSTD_ERROR_NONE && checksum)
    {
        if (pos + 4 > size)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else if (zstd_le32(source + pos) != (uint32_t)zstd_xxhash64(destination, made))
        {
            result = ZSTD_ERROR_SIZE;
        }
        else
        {
            pos += 4;
        }
    }
    if (result == ZSTD_ERROR_NONE && fcs_size != 0 && fcs != made)
    {
        result = ZSTD_ERROR_SIZE;
    }
    *consumed = pos;
    *produced = made;
    return result;
}

// All the frames of one stream (a compressed section's bytes), decompressed into `destination_size` bytes: regular
// frames in turn, skippable frames skipped. The stream must decode into exactly the destination's size.
static ZstdError zstd_decompress(const uint8_t* source, size_t source_size, uint8_t* destination, size_t destination_size)
{
    ZstdError result = ZSTD_ERROR_NONE;
    ZstdFrameState state = { 0 };
    uint8_t* const scratch = malloc(BUSTER_ZSTD_BLOCK_MAX);
    if (scratch == 0)
    {
        result = ZSTD_ERROR_FORMAT;
    }
    state.literals = scratch;
    size_t pos = 0;
    size_t produced = 0;
    while (result == ZSTD_ERROR_NONE && pos < source_size)
    {
        if (source_size - pos < 4)
        {
            result = ZSTD_ERROR_TRUNCATED;
        }
        else if ((zstd_le32(source + pos) & BUSTER_ZSTD_SKIPPABLE_MASK) == BUSTER_ZSTD_SKIPPABLE_MAGIC)
        {
            const size_t skip = source_size - pos >= 8 ? (size_t)zstd_le32(source + pos + 4) : 0;
            if (source_size - pos < 8 || skip > source_size - pos - 8)
            {
                result = ZSTD_ERROR_TRUNCATED;
            }
            else
            {
                pos += 8 + skip;
            }
        }
        else
        {
            size_t consumed = 0;
            size_t made = 0;
            result = zstd_decompress_frame(source + pos, source_size - pos, &state, destination + produced, destination_size - produced, &consumed, &made);
            pos += consumed;
            produced += made;
        }
    }
    if (result == ZSTD_ERROR_NONE && produced != destination_size)
    {
        result = ZSTD_ERROR_SIZE;
    }
    if (result == ZSTD_ERROR_NONE && source_size == 0 && destination_size != 0)
    {
        result = ZSTD_ERROR_SIZE;
    }
    free(scratch);
    return result;
}
