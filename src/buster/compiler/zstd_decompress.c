// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
//
// Zstandard frames (RFC 8878), decompressed into a buffer of the size their container gives: the SHF_COMPRESSED
// sections of type ELFCOMPRESS_ZSTD that GCC's and clang's -gz=zstd ask for. Written from the RFC; no dependency on
// libzstd. A stream is one chain of dependent blocks and sequences, each starting where the one before ended, so a
// stream decompresses in order: streams don't depend on each other, and a caller with several spreads them over its
// lanes (foreign_debug.c). Within a block the literals section is decoded whole into a scratch buffer (at most a
// block's 128 KB; raw literals stay where they are), then the sequences run over it.
//
// The FSE and Huffman bitstreams are read backward from their ends, their last byte's highest set bit the end marker. A reader is
// a position alone, the bits that are left (zstd_window): the eight bytes that end at the position's are loaded and shifted so that the
// next bit is the highest, which gives at least 56 bits. No byte is loaded one at a time and no stream needs a tail: the load can
// begin up to seven bytes before the stream, where a frame has its magic, its header and its block's. A position below zero is a
// read past the start; each loop stops before it loads there.
//   - Huffman literals: a table entry gives one or two symbols (ZstdHuffman), and the four streams are decoded side by side, five
//     entries each to a window, for as many rounds as no stream can run out (zstd_huffman_four).
//   - Sequences: an entry of eight bytes has a code's base value, its extra bits, its state's bits and the next state's base
//     (ZstdFseEntry), so that a sequence is three loads, one window and one sum of bit counts; the repeat offsets are one vector,
//     permuted (zstd_decode_sequences). Copies store whole vectors past their end where the block's output has the room.
// A symbol's place in its stream is known only when the one before it is decoded, so both loops are chains: what runs side by side is the
// four streams, a sequence's three codes and the copies' bytes.
//
// The FSE table descriptions are read forward. Every read stays within the input and every write within the output. A frame that doesn't decode into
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
#define BUSTER_ZSTD_HUFFMAN_MAX_LOG 11u // RFC 8878, 4.2.1
#define BUSTER_ZSTD_TWO_LITERALS 1024u // from which `two` is worth making
#define BUSTER_ZSTD_WINDOW_BITS 56 // that a window has at least
#define BUSTER_ZSTD_COPY_ROOM 64u  // that a copy may write past its end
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

// The bits of the backward stream at START of which POS are left: the next one is the highest. POS isn't negative, and seven bytes
// before START can be read.
static inline uint64_t zstd_window(const uint8_t* start, int64_t pos)
{
    uint64_t bytes;
    memcpy(&bytes, start + (pos >> 3) - 7, sizeof(bytes));
    return bytes << (8u - ((uint32_t)pos & 7u));
}

// The highest COUNT bits of WINDOW, of which it has 0 to 32.
static inline uint32_t zstd_top(uint64_t window, uint32_t count)
{
    return (uint32_t)_bzhi_u64(__builtin_rotateleft64(window, count), count);
}

// The bits of the backward stream of SIZE bytes at START, without its end marker; -1 where it has none.
static int64_t zstd_backward_bits(const uint8_t* start, size_t size)
{
    const uint32_t last = size != 0 ? start[size - 1] : 0;
    return last != 0 ? (int64_t)(size - 1) * 8 + 31 - __builtin_clz(last) : -1;
}

// One FSE decoding entry: what its symbol stands for, how many bits the transition to the next state reads, and the base of that next state
// before the read bits are added. For a sequence's code the value is its base and `extra` its extra bits; for a Huffman weight it is the weight.
typedef struct ZstdFseEntry ZstdFseEntry;
struct ZstdFseEntry
{
    uint32_t value;
    uint16_t base;
    uint8_t bits;
    uint8_t extra;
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
// next occurrence's bit count and base. VALUES and EXTRAS have what each symbol stands for; without them it stands for itself.
static ZstdError zstd_build_fse(const int16_t* counts, uint32_t count_count, uint32_t accuracy, const uint32_t* values, const uint8_t* extras, ZstdFseEntry* entries)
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
        entries[state] = (ZstdFseEntry){
            .value = values != 0 ? values[symbol] : symbol,
            .base = (uint16_t)((next << nb_bits) - size),
            .bits = (uint8_t)nb_bits,
            .extra = extras != 0 ? extras[symbol] : 0,
        };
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
        result = zstd_build_fse(counts, BUSTER_ZSTD_SYMBOLS, accuracy, 0, 0, entries);
    }
    {
        // The two states take turns. The one whose transition reads past the stream's start has given its last symbol, and the other
        // gives one more.
        const size_t stream_size = result == ZSTD_ERROR_NONE ? size - (size_t)(forward.next - source) : 0;
        int64_t pos = zstd_backward_bits(forward.next, stream_size) - 2 * (int64_t)accuracy;
        if (result == ZSTD_ERROR_NONE && pos < 0)
        {
            result = ZSTD_ERROR_DATA;
        }
        uint32_t states[2] = { 0, 0 };
        if (result == ZSTD_ERROR_NONE)
        {
            states[0] = zstd_top(zstd_window(forward.next, pos + 2 * (int64_t)accuracy), accuracy);
            states[1] = zstd_top(zstd_window(forward.next, pos + accuracy), accuracy);
        }
        uint32_t turn = 0;
        bool more = result == ZSTD_ERROR_NONE;
        while (more)
        {
            const ZstdFseEntry entry = entries[states[turn]];
            if (count + 2 > capacity)
            {
                result = ZSTD_ERROR_DATA;
                more = false;
            }
            else
            {
                output[count] = (uint8_t)entry.value;
                count += 1;
                states[turn] = entry.base + zstd_top(zstd_window(forward.next, pos), entry.bits);
                pos -= entry.bits;
                turn ^= 1u;
                more = pos >= 0;
            }
        }
        if (result == ZSTD_ERROR_NONE)
        {
            output[count] = (uint8_t)entries[states[turn]].value;
            count += 1;
        }
    }
    *produced = count;
    return result;
}

// The Huffman decoding tables, by the next `table_log` bits. `one` has the first symbol and its code's bits. `two` has as many whole codes as those
// bits hold, one or two: the symbols in the low two bytes, then the bits that they take, then how many they are.
typedef struct ZstdHuffman ZstdHuffman;
struct ZstdHuffman
{
    uint32_t table_log;
    bool have_two;
    uint8_t symbols[(1u << BUSTER_ZSTD_HUFFMAN_MAX_LOG) + 64u]; // `one`: vectors are stored past a code's entries
    uint8_t bits[(1u << BUSTER_ZSTD_HUFFMAN_MAX_LOG) + 64u];
    uint32_t two[1u << BUSTER_ZSTD_HUFFMAN_MAX_LOG];
};

// The Huffman tree description: a header byte past 127 gives the weights directly, two per byte high nibble first;
// below it, the weights are a generic FSE stream of that many bytes. The last symbol's weight is implied (the rest
// of the 2^tableLog mass after the coded weights, a clean power of two). Codes are assigned as the decoder's table
// fills: longest codes first (weight 1), symbols ascending within a weight, each code a run of equal entries. `header_size` takes the description's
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
        // The symbols by weight, ascending within one, then their runs in that order: a run's vectors go past its end, where the next begins.
        const size_t nb_symbols = o_size + 1;
        uint8_t order[BUSTER_ZSTD_SYMBOLS];
        uint32_t places[BUSTER_ZSTD_HUFFMAN_MAX_LOG + 2u] = { 0 };
        uint32_t entry = 0;
        for (size_t symbol = 0; symbol < nb_symbols; symbol += 1)
        {
            places[weights[symbol] + 1u] += 1;
        }
        const uint32_t absent = places[1];
        for (uint32_t weight = 1; weight <= BUSTER_ZSTD_HUFFMAN_MAX_LOG; weight += 1)
        {
            places[weight + 1u] += places[weight];
        }
        for (size_t symbol = 0; symbol < nb_symbols; symbol += 1)
        {
            order[places[weights[symbol]]] = (uint8_t)symbol;
            places[weights[symbol]] += 1;
        }
        huffman->table_log = table_log;
        huffman->have_two = false;
        for (size_t at = absent; at < nb_symbols; at += 1)
        {
            const uint32_t weight = weights[order[at]];
            const uint32_t length = 1u << (weight - 1);
            const __m512i symbols = _mm512_set1_epi8((char)order[at]);
            const __m512i bits = _mm512_set1_epi8((char)(table_log + 1 - weight));
            for (uint32_t done = 0; done < length; done += 64u)
            {
                _mm512_storeu_si512(huffman->symbols + entry + done, symbols);
                _mm512_storeu_si512(huffman->bits + entry + done, bits);
            }
            entry += length;
        }
        if (entry != (1u << table_log))
        {
            result = ZSTD_ERROR_FORMAT;
        }
    }
    *header_size = consumed;
    return result;
}

// Makes `two` from `one`: a prefix's first code, and the one that follows it where the prefix holds that one whole.
static void zstd_huffman_two(ZstdHuffman* huffman)
{
    const uint32_t size = 1u << huffman->table_log;
    const __m512i mask = _mm512_set1_epi32((int)(size - 1));
    const __m512i log = _mm512_set1_epi32((int)huffman->table_log);
    const __m512i byte = _mm512_set1_epi32(255);
    __m512i index = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    for (uint32_t at = 0; at < size; at += 16u)
    {
        const __m512i symbol1 = _mm512_cvtepu8_epi32(_mm_loadu_si128((const __m128i*)(huffman->symbols + at)));
        const __m512i bits1 = _mm512_cvtepu8_epi32(_mm_loadu_si128((const __m128i*)(huffman->bits + at)));
        const __m512i next = _mm512_and_si512(_mm512_sllv_epi32(index, bits1), mask);
        const __m512i symbol2 = _mm512_and_si512(_mm512_i32gather_epi32(next, huffman->symbols, 1), byte);
        const __m512i bits2 = _mm512_and_si512(_mm512_i32gather_epi32(next, huffman->bits, 1), byte);
        const __m512i both = _mm512_add_epi32(bits1, bits2);
        const __mmask16 fits = _mm512_cmple_epu32_mask(both, log);
        const __m512i single = _mm512_or_si512(_mm512_or_si512(symbol1, _mm512_slli_epi32(bits1, 16)), _mm512_set1_epi32(1 << 24));
        const __m512i pair = _mm512_or_si512(_mm512_or_si512(symbol1, _mm512_slli_epi32(symbol2, 8)), _mm512_or_si512(_mm512_slli_epi32(both, 16), _mm512_set1_epi32(2 << 24)));
        const __m512i entries = _mm512_mask_mov_epi32(single, fits, pair);
        // A table of fewer than 16 entries is stored whole: `two` has room.
        _mm512_storeu_si512(huffman->two + at, entries);
        index = _mm512_add_epi32(index, _mm512_set1_epi32(16));
    }
    huffman->have_two = true;
}

// Decodes COUNT symbols one at a time: a short stream, or what zstd_huffman_four leaves of one. POS is the stream's position, and they must
// take all of its bits.
static ZstdError zstd_huffman_one(const uint8_t* start, int64_t pos, const ZstdHuffman* huffman, uint8_t* output, size_t count)
{
    const uint32_t shift = 64u - huffman->table_log;
    size_t at = 0;
    while (at < count && pos >= 0)
    {
        const size_t stop = at + 5u < count ? at + 5u : count; // five codes of at most eleven bits are in a window
        uint64_t window = zstd_window(start, pos);
        while (at < stop)
        {
            const uint32_t entry = (uint32_t)(window >> shift);
            const uint32_t bits = huffman->bits[entry];
            output[at] = huffman->symbols[entry];
            window <<= bits;
            pos -= bits;
            at += 1;
        }
    }
    return at < count || pos != 0 ? ZSTD_ERROR_DATA : ZSTD_ERROR_NONE;
}

// One entry of `two`: its symbols are stored, and WINDOW and OUTPUT move past them. Returns the entry's bits and count, to be summed.
static inline __attribute__((always_inline)) uint32_t zstd_huffman_step(const uint32_t* two, uint32_t shift, uint64_t* window, uint8_t** output)
{
    const uint32_t entry = two[*window >> shift];
    const uint16_t symbols = (uint16_t)entry;
    memcpy(*output, &symbols, sizeof(symbols));
    *window <<= (entry >> 16) & 63u;
    *output += entry >> 24;
    return entry >> 16;
}

// The four streams of a literals section side by side: stream K has SIZES[K] bytes and gives COUNTS[K] symbols, which follow the ones
// of the stream before it. A round takes five entries of each stream from one window: at most 55 bits and 10 symbols. The rounds that
// every stream surely has are made without a test inside; the few symbols after them are decoded one at a time.
static ZstdError zstd_huffman_four(const uint8_t* source, const size_t sizes[4], ZstdHuffman* huffman, uint8_t* output, const size_t counts[4])
{
    const uint8_t* start[4];
    uint8_t* at[4];
    uint8_t* end[4];
    int64_t pos[4];
    ZstdError result = ZSTD_ERROR_NONE;
    for (uint32_t k = 0; k < 4u; k += 1)
    {
        start[k] = k == 0 ? source : start[k - 1] + sizes[k - 1];
        at[k] = k == 0 ? output : end[k - 1];
        end[k] = at[k] + counts[k];
        pos[k] = zstd_backward_bits(start[k], sizes[k]);
        result = pos[k] < 0 ? ZSTD_ERROR_DATA : result;
    }
    const uint32_t shift = 64u - huffman->table_log;
    const uint32_t* const two = huffman->two;
    size_t rounds = result == ZSTD_ERROR_NONE && huffman->have_two ? 1u : 0u;
    while (rounds != 0)
    {
        rounds = SIZE_MAX;
        for (uint32_t k = 0; k < 4u; k += 1)
        {
            const size_t by_room = (size_t)(end[k] - at[k]) / 10u;
            const size_t by_bits = pos[k] < 0 ? 0u : (size_t)pos[k] / 55u;
            rounds = by_room < rounds ? by_room : rounds;
            rounds = by_bits < rounds ? by_bits : rounds;
        }
        uint8_t* at0 = at[0];
        uint8_t* at1 = at[1];
        uint8_t* at2 = at[2];
        uint8_t* at3 = at[3];
        int64_t pos0 = pos[0];
        int64_t pos1 = pos[1];
        int64_t pos2 = pos[2];
        int64_t pos3 = pos[3];
        for (size_t round = 0; round < rounds; round += 1)
        {
            uint64_t window0 = zstd_window(start[0], pos0);
            uint64_t window1 = zstd_window(start[1], pos1);
            uint64_t window2 = zstd_window(start[2], pos2);
            uint64_t window3 = zstd_window(start[3], pos3);
            uint32_t sum0 = 0;
            uint32_t sum1 = 0;
            uint32_t sum2 = 0;
            uint32_t sum3 = 0;
#pragma clang loop unroll(full)
            for (uint32_t step = 0; step < 5u; step += 1)
            {
                sum0 += zstd_huffman_step(two, shift, &window0, &at0);
                sum1 += zstd_huffman_step(two, shift, &window1, &at1);
                sum2 += zstd_huffman_step(two, shift, &window2, &at2);
                sum3 += zstd_huffman_step(two, shift, &window3, &at3);
            }
            pos0 -= sum0 & 255u;
            pos1 -= sum1 & 255u;
            pos2 -= sum2 & 255u;
            pos3 -= sum3 & 255u;
        }
        at[0] = at0;
        at[1] = at1;
        at[2] = at2;
        at[3] = at3;
        pos[0] = pos0;
        pos[1] = pos1;
        pos[2] = pos2;
        pos[3] = pos3;
    }
    for (uint32_t k = 0; k < 4u && result == ZSTD_ERROR_NONE; k += 1)
    {
        result = zstd_huffman_one(start[k], pos[k], huffman, at[k], (size_t)(end[k] - at[k]));
    }
    return result;
}

// One sequence table (literal lengths, offsets or match lengths): an FSE table built from a description, or a repeated symbol, which is
// a table of one state that no bits leave. It is carried over a frame's blocks when a later block repeats it.
typedef struct ZstdSequenceTable ZstdSequenceTable;
struct ZstdSequenceTable
{
    bool present;
    uint32_t accuracy;
    ZstdFseEntry entries[1u << BUSTER_ZSTD_MAX_ACCURACY];
};

// What a frame carries between its blocks: the three sequence tables, the Huffman table, the repeat offsets, and
// the literals scratch (the caller's, a block's regenerated size and a copy's room). `source_end` is the end of the whole input.
typedef struct ZstdFrameState ZstdFrameState;
struct ZstdFrameState
{
    ZstdSequenceTable ll;
    ZstdSequenceTable of;
    ZstdSequenceTable ml;
    ZstdHuffman huffman;
    bool have_huffman;
    uint32_t repeats[3];
    uint8_t* literals;
    const uint8_t* source_end;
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

// An offset code N: 2^N and N extra bits. The values 1 to 3 name a repeat offset; a larger one is the offset and 3.
static const uint32_t zstd_of_base[32] = {
    1u << 0, 1u << 1, 1u << 2, 1u << 3, 1u << 4, 1u << 5, 1u << 6, 1u << 7, 1u << 8, 1u << 9, 1u << 10, 1u << 11, 1u << 12, 1u << 13, 1u << 14, 1u << 15,
    1u << 16, 1u << 17, 1u << 18, 1u << 19, 1u << 20, 1u << 21, 1u << 22, 1u << 23, 1u << 24, 1u << 25, 1u << 26, 1u << 27, 1u << 28, 1u << 29, 1u << 30, 1u << 31,
};

static const uint8_t zstd_of_extra[32] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
};

// One sequence table from its mode byte: predefined (its distribution built), a single repeated symbol (one byte
// of the descriptions, at the forward reader's byte), a described FSE table, or the previous block's table again.
static ZstdError zstd_read_sequence_table(ZstdForward* forward, const uint8_t* start, ZstdSequenceTable* table, uint32_t mode, uint32_t max_symbol,
                                          uint32_t max_accuracy, const int16_t* predefined, uint32_t predefined_count, uint32_t predefined_accuracy, const uint32_t* values, const uint8_t* extras)
{
    ZstdError result = ZSTD_ERROR_NONE;
    if (mode == 0)
    {
        result = zstd_build_fse(predefined, predefined_count, predefined_accuracy, values, extras, table->entries);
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
            table->accuracy = 0;
            table->entries[0] = (ZstdFseEntry){
                .value = values[start[at]],
                .extra = extras[start[at]],
            };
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
            result = zstd_build_fse(counts, max_symbol + 1, accuracy, values, extras, table->entries);
        }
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
// described in the section or reused from the frame's previous block). `literals` takes where they are, in the state's scratch or,
// raw ones, in the source, with a copy's room of readable bytes after them; `consumed` takes the section's byte length in the source and `literal_size` the regenerated length.
static ZstdError zstd_decode_literals(const uint8_t* source, size_t size, ZstdFrameState* state, const uint8_t** literals, size_t* consumed, size_t* literal_size)
{
    ZstdError result = ZSTD_ERROR_NONE;
    const uint32_t lit_type = size == 0 ? 0 : source[0] & 3;
    *literals = state->literals;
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
        else if (lit_type == 0 && (size_t)(state->source_end - (source + header)) >= regen + BUSTER_ZSTD_COPY_ROOM)
        {
            *literals = source + header;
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
            result = zstd_huffman_one(streams, zstd_backward_bits(streams, streams_size), &state->huffman, state->literals, lit_size);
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
                if (quarters > streams_size || 3 * segment > lit_size)
                {
                    result = ZSTD_ERROR_DATA;
                }
                else
                {
                    if (!state->huffman.have_two && lit_size >= BUSTER_ZSTD_TWO_LITERALS)
                    {
                        zstd_huffman_two(&state->huffman);
                    }
                    result = zstd_huffman_four(streams + 6, lengths, &state->huffman, state->literals, counts);
                }
            }
        }
        *consumed = header + lit_csize;
        *literal_size = lit_size;
    }
    return result;
}

// How the vector of the repeat offsets and a new offset (r0, r1, r2, new) becomes the next one, by which of them the sequence uses. That one is
// first, and those before it move back; a new one pushes the last out.
static const uint8_t zstd_repeat_moves[4][16] __attribute__((aligned(64))) = {
    { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 4, 5, 6, 7, 0, 1, 2, 3, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 8, 9, 10, 11, 0, 1, 2, 3, 4, 5, 6, 7, 12, 13, 14, 15 },
    { 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 12, 13, 14, 15 },
};

// Byte I is I mod D, by D: the order that repeats D bytes over a vector.
#define BUSTER_ZSTD_ORDER4(d, i) (i) % (d), ((i) + 1) % (d), ((i) + 2) % (d), ((i) + 3) % (d)
#define BUSTER_ZSTD_ORDER16(d, i) BUSTER_ZSTD_ORDER4(d, i), BUSTER_ZSTD_ORDER4(d, (i) + 4), BUSTER_ZSTD_ORDER4(d, (i) + 8), BUSTER_ZSTD_ORDER4(d, (i) + 12)
#define BUSTER_ZSTD_ORDER(d) { BUSTER_ZSTD_ORDER16(d, 0), BUSTER_ZSTD_ORDER16(d, 16) }
static const uint8_t zstd_repeat_orders[16][32] __attribute__((aligned(64))) = {
    BUSTER_ZSTD_ORDER(1),  BUSTER_ZSTD_ORDER(1),  BUSTER_ZSTD_ORDER(2),  BUSTER_ZSTD_ORDER(3),
    BUSTER_ZSTD_ORDER(4),  BUSTER_ZSTD_ORDER(5),  BUSTER_ZSTD_ORDER(6),  BUSTER_ZSTD_ORDER(7),
    BUSTER_ZSTD_ORDER(8),  BUSTER_ZSTD_ORDER(9),  BUSTER_ZSTD_ORDER(10), BUSTER_ZSTD_ORDER(11),
    BUSTER_ZSTD_ORDER(12), BUSTER_ZSTD_ORDER(13), BUSTER_ZSTD_ORDER(14), BUSTER_ZSTD_ORDER(15),
};

// Writes LENGTH bytes at INTO that repeat the OFFSET bytes before it, and at most BUSTER_ZSTD_COPY_ROOM more.
static inline void zstd_copy_match(uint8_t* into, size_t offset, size_t length)
{
    const uint8_t* const from = into - offset;
    if (BUSTER_LIKELY(offset >= 16u))
    {
        // Sixteen bytes at a time: a match often copies what the sequence before it stored, and a load is served from one store only.
        size_t at = 0;
        do
        {
            _mm_storeu_si128((__m128i*)(into + at), _mm_loadu_si128((const __m128i*)(from + at)));
            _mm_storeu_si128((__m128i*)(into + at + 16), _mm_loadu_si128((const __m128i*)(from + at + 16)));
            at += 32u;
        }
        while (at < length);
    }
    else
    {
        // The offset's bytes, repeated over a vector. The stores go on by the whole repetitions that it holds.
        const __m256i near = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i*)from));
        const __m256i bytes = _mm256_shuffle_epi8(near, _mm256_load_si256((const __m256i*)zstd_repeat_orders[offset]));
        const size_t step = 32u - 32u % (uint32_t)offset;
        for (size_t at = 0; at < length; at += step)
        {
            _mm256_storeu_si256((__m256i*)(into + at), bytes);
        }
    }
}

// The same without a byte more, where the output has no room: the end of a stream. Only the last bytes go one at a time.
static void zstd_copy_match_exact(uint8_t* into, size_t offset, size_t length)
{
    const size_t wide = length > BUSTER_ZSTD_COPY_ROOM ? length - BUSTER_ZSTD_COPY_ROOM : 0;
    if (wide != 0)
    {
        zstd_copy_match(into, offset, wide);
    }
    const uint8_t* const from = into - offset;
    for (size_t at = wide; at < length; at += 1)
    {
        into[at] = from[at];
    }
}

// A block's sequences section, executed over its literals (LITERAL_SIZE, and a copy's room) into the output at `frame_out`
// (the frame's start, so a match may reach into earlier blocks): each sequence copies its literals, then its match
// from its offset back, resolving the repeat codes 1, 2 and 3 against the frame's repeat offsets. `produced` is
// the frame's output before this block, `capacity` the frame output's room, `block_produced` what this block made.
static ZstdError zstd_decode_sequences(const uint8_t* source, size_t size, ZstdFrameState* state, const uint8_t* literals, uint8_t* frame_out,
                                       size_t produced, size_t capacity, size_t literal_size, size_t* block_produced)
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
        result = zstd_read_sequence_table(&forward, source + header, &state->ll, (modes >> 6) & 3, 35, 9, zstd_predefined_ll, BUSTER_ZSTD_PREDEFINED_LL, 6, zstd_ll_base, zstd_ll_extra);
    }
    if (result == ZSTD_ERROR_NONE && nseq != 0)
    {
        result = zstd_read_sequence_table(&forward, source + header, &state->of, (modes >> 4) & 3, 31, 8, zstd_predefined_of, BUSTER_ZSTD_PREDEFINED_OF, 5, zstd_of_base, zstd_of_extra);
    }
    if (result == ZSTD_ERROR_NONE && nseq != 0)
    {
        result = zstd_read_sequence_table(&forward, source + header, &state->ml, (modes >> 2) & 3, 52, 9, zstd_predefined_ml, BUSTER_ZSTD_PREDEFINED_ML, 6, zstd_ml_base, zstd_ml_extra);
    }
    uint8_t* const block_out = frame_out + produced;
    uint8_t* const out_end = frame_out + capacity;
    uint8_t* out = block_out;
    const uint8_t* literal = literals;
    const uint8_t* const literal_end = literals + literal_size;
    if (result == ZSTD_ERROR_NONE && nseq != 0)
    {
        const uint8_t* const start = forward.next;
        const ZstdFseEntry* const ll_entries = state->ll.entries;
        const ZstdFseEntry* const of_entries = state->of.entries;
        const ZstdFseEntry* const ml_entries = state->ml.entries;
        int64_t pos = zstd_backward_bits(start, (size_t)(source + size - start));
        uint32_t ll_state = 0;
        uint32_t of_state = 0;
        uint32_t ml_state = 0;
        if (pos >= 0)
        {
            uint64_t window = zstd_window(start, pos);
            ll_state = zstd_top(window, state->ll.accuracy);
            window <<= state->ll.accuracy;
            of_state = zstd_top(window, state->of.accuracy);
            window <<= state->of.accuracy;
            ml_state = zstd_top(window, state->ml.accuracy);
            pos -= state->ll.accuracy + state->of.accuracy + state->ml.accuracy;
        }
        __m128i repeats = _mm_setr_epi32((int)state->repeats[0], (int)state->repeats[1], (int)state->repeats[2], 0);
        uint32_t state_bits = 0;
        uint32_t left = nseq;
        while (left != 0 && pos >= 0)
        {
            const ZstdFseEntry ll = ll_entries[ll_state];
            const ZstdFseEntry of = of_entries[of_state];
            const ZstdFseEntry ml = ml_entries[ml_state];
            const uint32_t value_bits = (uint32_t)of.extra + ml.extra + ll.extra;
            state_bits = (uint32_t)ll.bits + ml.bits + of.bits;
            const uint32_t all_bits = value_bits + state_bits;
            uint32_t of_value = of.value;
            size_t match_length = ml.value;
            size_t literal_length = ll.value;
            if (BUSTER_LIKELY(all_bits <= BUSTER_ZSTD_WINDOW_BITS))
            {
                // All six fields from one word, the last one lowest: the states' bits, then the values'.
                uint64_t fields = zstd_window(start, pos) >> ((64u - all_bits) & 63u);
                of_state = of.base + (uint32_t)_bzhi_u64(fields, of.bits);
                fields >>= of.bits;
                ml_state = ml.base + (uint32_t)_bzhi_u64(fields, ml.bits);
                fields >>= ml.bits;
                ll_state = ll.base + (uint32_t)_bzhi_u64(fields, ll.bits);
                fields >>= ll.bits;
                literal_length += _bzhi_u64(fields, ll.extra);
                fields >>= ll.extra;
                match_length += _bzhi_u64(fields, ml.extra);
                fields >>= ml.extra;
                of_value += (uint32_t)_bzhi_u64(fields, of.extra);
            }
            else
            {
                // Long lengths beside a far offset: a window for the offset, one for the lengths and one for the states. The later ones may lie
                // past the stream's start, where nothing is loaded and the position, negative after them, ends the loop.
                const int64_t lengths = pos - of.extra;
                const int64_t states = pos - value_bits;
                uint64_t window = lengths >= 0 ? zstd_window(start, lengths) : 0;
                of_value += zstd_top(zstd_window(start, pos), of.extra);
                match_length += zstd_top(window, ml.extra);
                literal_length += zstd_top(window << ml.extra, ll.extra);
                window = states >= 0 ? zstd_window(start, states) : 0;
                ll_state = ll.base + zstd_top(window, ll.bits);
                window <<= ll.bits;
                ml_state = ml.base + zstd_top(window, ml.bits);
                window <<= ml.bits;
                of_state = of.base + zstd_top(window, of.bits);
            }
            // The last sequence moves the states too; its bits are given back after the loop.
            pos -= all_bits;

            // The offset: a new one, or a repeated one by its number, which counts from one further where no literals come first. The fourth
            // is then the first less one.
            const bool is_new = of_value > 3u;
            const uint32_t number = is_new ? 3u : of_value - 1u + (literal_length == 0 ? 1u : 0u);
            const uint32_t fourth = is_new ? of_value - 3u : (uint32_t)_mm_cvtsi128_si32(repeats) - 1u;
            repeats = _mm_shuffle_epi8(_mm_insert_epi32(repeats, (int)fourth, 3), _mm_load_si128((const __m128i*)zstd_repeat_moves[number]));
            const size_t offset = (uint32_t)_mm_cvtsi128_si32(repeats);

            const size_t room = (size_t)(out_end - out);
            const size_t length = literal_length + match_length;
            const bool bad = offset - 1u >= (size_t)(out - frame_out) + literal_length || literal_length > (size_t)(literal_end - literal) || length > room;
            if (BUSTER_UNLIKELY(bad))
            {
                result = ZSTD_ERROR_DATA;
                left = 1u;
            }
            else if (BUSTER_LIKELY(length + BUSTER_ZSTD_COPY_ROOM <= room))
            {
                _mm_storeu_si128((__m128i*)out, _mm_loadu_si128((const __m128i*)literal));
                for (size_t at = 16u; at < literal_length; at += 32u)
                {
                    _mm256_storeu_si256((__m256i*)(out + at), _mm256_loadu_si256((const __m256i*)(literal + at)));
                }
                zstd_copy_match(out + literal_length, offset, match_length);
            }
            else
            {
                memcpy(out, literal, literal_length);
                zstd_copy_match_exact(out + literal_length, offset, match_length);
            }
            out += bad ? 0u : length;
            literal += bad ? 0u : literal_length;
            left -= 1;
        }
        // The sequences must take all of the stream's bits and no more.
        if (result == ZSTD_ERROR_NONE && (left != 0 || pos + (int64_t)state_bits != 0))
        {
            result = ZSTD_ERROR_DATA;
        }
        _Alignas(16) uint32_t kept[4];
        _mm_store_si128((__m128i*)kept, repeats);
        memcpy(state->repeats, kept, sizeof(state->repeats));
    }
    // The literals that no sequence took are the block's tail.
    if (result == ZSTD_ERROR_NONE)
    {
        const size_t trailing = (size_t)(literal_end - literal);
        if (trailing > (size_t)(out_end - out))
        {
            result = ZSTD_ERROR_DATA;
        }
        else
        {
            memcpy(out, literal, trailing);
            out += trailing;
        }
    }
    const size_t made = (size_t)(out - block_out);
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
    if ((descriptor & 0x08) != 0)
    {
        result = ZSTD_ERROR_FORMAT; // a reserved bit
    }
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
                    const uint8_t* literals = 0;
                    result = zstd_decode_literals(block, block_size, state, &literals, &lit_consumed, &lit_size);
                    if (result == ZSTD_ERROR_NONE)
                    {
                        result = zstd_decode_sequences(block + lit_consumed, block_size - lit_consumed, state, literals, destination, made, capacity, lit_size,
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
    ZstdFrameState state; // a frame sets what it reads: the tables are large
    uint8_t* const scratch = malloc(BUSTER_ZSTD_BLOCK_MAX + BUSTER_ZSTD_COPY_ROOM);
    if (scratch == 0)
    {
        result = ZSTD_ERROR_FORMAT;
    }
    state.literals = scratch;
    state.source_end = source + source_size;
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
