// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Eight bounded register spellings at a time. The two short-name tables fit in registers; indexed memory gathers
// are deliberately absent. The full scalar spelling grammar stays independent in asm_register.

#define BUSTER_ASM_REGISTER_CACHED (1u << 31)

static __m512i asm_word_registers_vector(__m512i words, __m512i sizes)
{
    // Fold only ASCII uppercase letters. Padding, numbers, punctuation and non-ASCII bytes retain their value.
    const __mmask64 uppercase = _mm512_cmple_epu8_mask(_mm512_sub_epi8(words, _mm512_set1_epi8('A')), _mm512_set1_epi8('Z' - 'A'));
    words = _mm512_mask_add_epi8(words, uppercase, words, _mm512_set1_epi8('a' - 'A'));
    // (first + 3 * second) & 31 is collision-free for these sixteen two-character roots. Compare the full key after
    // the permute: an unknown name with the same hash must never acquire a register's meaning.
    static const uint16_t keys[32] __attribute__((aligned(64))) =
    {
        [3] = 's' | 'p' << 8,
        [5] = 'a' | 'l' << 8,
        [6] = 'b' | 'l' << 8,
        [7] = 'c' | 'l' << 8,
        [8] = 'd' | 'l' << 8,
        [9] = 'a' | 'x' << 8,
        [10] = 'b' | 'x' << 8,
        [11] = 'c' | 'x' << 8,
        [12] = 'd' | 'x' << 8,
        [14] = 's' | 'i' << 8,
        // The x87's stack, st (its top; asm_read_register reads st(i) after it).
        [15] = 's' | 't' << 8,
        [18] = 'b' | 'p' << 8,
        [25] = 'a' | 'h' << 8,
        [26] = 'b' | 'h' << 8,
        [27] = 'c' | 'h' << 8,
        [28] = 'd' | 'h' << 8,
        [31] = 'd' | 'i' << 8,
    };
    static const uint16_t properties[32] __attribute__((aligned(64))) =
    {
        [3] = 4 | BUSTER_X86_CLASS_GPR16 << 8,
        [5] = 0 | BUSTER_X86_CLASS_GPR8 << 8,
        [6] = 3 | BUSTER_X86_CLASS_GPR8 << 8,
        [7] = 1 | BUSTER_X86_CLASS_GPR8 << 8,
        [8] = 2 | BUSTER_X86_CLASS_GPR8 << 8,
        [9] = 0 | BUSTER_X86_CLASS_GPR16 << 8,
        [10] = 3 | BUSTER_X86_CLASS_GPR16 << 8,
        [11] = 1 | BUSTER_X86_CLASS_GPR16 << 8,
        [12] = 2 | BUSTER_X86_CLASS_GPR16 << 8,
        [14] = 6 | BUSTER_X86_CLASS_GPR16 << 8,
        [15] = 0 | BUSTER_X86_CLASS_ST << 8,
        [18] = 5 | BUSTER_X86_CLASS_GPR16 << 8,
        [25] = X86_REGISTER_AH | BUSTER_X86_CLASS_GPR8 << 8,
        [26] = X86_REGISTER_BH | BUSTER_X86_CLASS_GPR8 << 8,
        [27] = X86_REGISTER_CH | BUSTER_X86_CLASS_GPR8 << 8,
        [28] = X86_REGISTER_DH | BUSTER_X86_CLASS_GPR8 << 8,
        [31] = 7 | BUSTER_X86_CLASS_GPR16 << 8,
    };
    const __m512i byte_mask = _mm512_set1_epi64(255);
    const __m512i first = _mm512_and_si512(words, byte_mask);
    const __mmask8 three = _mm512_cmpeq_epi64_mask(sizes, _mm512_set1_epi64(3));
    const __mmask8 rex = _mm512_cmpeq_epi64_mask(first, _mm512_set1_epi64('r'));
    const __mmask8 eax = _mm512_cmpeq_epi64_mask(first, _mm512_set1_epi64('e'));
    const __mmask8 prefix = three & (rex | eax);
    const __m512i roots = _mm512_mask_srli_epi64(words, prefix, words, 8);
    const __m512i second = _mm512_and_si512(_mm512_srli_epi64(roots, 8), byte_mask);
    const __m512i hash = _mm512_add_epi64(_mm512_and_si512(roots, byte_mask), _mm512_add_epi64(second, _mm512_slli_epi64(second, 1)));
    const __m512i expected = _mm512_and_si512(_mm512_permutexvar_epi16(hash, _mm512_load_si512(keys)), _mm512_set1_epi64(65535));
    const __m512i properties_found = _mm512_and_si512(_mm512_permutexvar_epi16(hash, _mm512_load_si512(properties)), _mm512_set1_epi64(65535));
    const __m512i reg = _mm512_and_si512(properties_found, byte_mask);
    const __m512i root_class = _mm512_srli_epi64(properties_found, 8);
    const __mmask8 word = _mm512_cmpeq_epi64_mask(root_class, _mm512_set1_epi64(BUSTER_X86_CLASS_GPR16));
    const __mmask8 suffix = three & ~prefix & word & _mm512_cmpge_epi64_mask(reg, _mm512_set1_epi64(4)) & _mm512_cmpeq_epi64_mask(_mm512_srli_epi64(words, 16), _mm512_set1_epi64('l'));
    __mmask8 short_name = _mm512_cmpeq_epi64_mask(_mm512_and_si512(roots, _mm512_set1_epi64(65535)), expected);
    short_name &= _mm512_test_epi64_mask(root_class, root_class);
    short_name &= _mm512_cmpeq_epi64_mask(sizes, _mm512_set1_epi64(2)) | (prefix & word) | suffix;
    __m512i class = _mm512_mask_mov_epi64(root_class, prefix & eax, _mm512_set1_epi64(BUSTER_X86_CLASS_GPR32));
    class = _mm512_mask_mov_epi64(class, prefix & rex, _mm512_set1_epi64(BUSTER_X86_CLASS_GPR64));
    class = _mm512_mask_mov_epi64(class, suffix, _mm512_set1_epi64(BUSTER_X86_CLASS_GPR8));
    // The x87's registers have no width (asm_register's).
    const __mmask8 stack = _mm512_cmpeq_epi64_mask(class, _mm512_set1_epi64(BUSTER_X86_CLASS_ST));
    const __m512i width = _mm512_maskz_sllv_epi64(~stack, _mm512_set1_epi64(1), _mm512_sub_epi64(class, _mm512_set1_epi64(1)));
    __m512i descriptions = _mm512_or_si512(_mm512_set1_epi64(X86_OPERAND_REGISTER), _mm512_or_si512(_mm512_slli_epi64(reg, 8), _mm512_or_si512(_mm512_slli_epi64(class, 16), _mm512_slli_epi64(width, 24))));
    descriptions = _mm512_maskz_mov_epi64(short_name, descriptions);

    const __mmask8 vector_name = _mm512_cmpeq_epi64_mask(_mm512_and_si512(_mm512_srli_epi64(words, 8), _mm512_set1_epi64(65535)), _mm512_set1_epi64('m' | 'm' << 8)) & _mm512_cmpge_epu64_mask(first, _mm512_set1_epi64('x')) & _mm512_cmple_epu64_mask(first, _mm512_set1_epi64('z'));
    const __m512i next = _mm512_sub_epi64(_mm512_and_si512(_mm512_srli_epi64(words, 8), byte_mask), _mm512_set1_epi64('0'));
    const __mmask8 numbered_gpr = rex & _mm512_cmple_epu64_mask(next, _mm512_set1_epi64(9));
    const __mmask8 opmask = _mm512_cmpeq_epi64_mask(first, _mm512_set1_epi64('k'));
    const __mmask8 numbered = numbered_gpr | vector_name | opmask;
    const __m512i last_shift = _mm512_slli_epi64(_mm512_sub_epi64(sizes, _mm512_set1_epi64(1)), 3);
    const __m512i last = _mm512_and_si512(_mm512_srlv_epi64(words, last_shift), byte_mask);
    const __mmask8 byte_suffix = numbered_gpr & _mm512_cmpeq_epi64_mask(last, _mm512_set1_epi64('b'));
    const __mmask8 word_suffix = numbered_gpr & _mm512_cmpeq_epi64_mask(last, _mm512_set1_epi64('w'));
    const __mmask8 dword_suffix = numbered_gpr & _mm512_cmpeq_epi64_mask(last, _mm512_set1_epi64('d'));
    const __mmask8 sized = byte_suffix | word_suffix | dword_suffix;
    const __m512i start = _mm512_mask_mov_epi64(_mm512_set1_epi64(1), vector_name, _mm512_set1_epi64(3));
    const __m512i digits = _mm512_sub_epi64(_mm512_sub_epi64(sizes, start), _mm512_maskz_set1_epi64(sized, 1));
    const __m512i text = _mm512_srlv_epi64(words, _mm512_slli_epi64(start, 3));
    const __m512i first_digit = _mm512_sub_epi64(_mm512_and_si512(text, byte_mask), _mm512_set1_epi64('0'));
    const __m512i second_digit = _mm512_sub_epi64(_mm512_and_si512(_mm512_srli_epi64(text, 8), byte_mask), _mm512_set1_epi64('0'));
    const __mmask8 one = _mm512_cmpeq_epi64_mask(digits, _mm512_set1_epi64(1));
    const __mmask8 two = _mm512_cmpeq_epi64_mask(digits, _mm512_set1_epi64(2));
    __mmask8 number_valid = numbered & (one | two) & _mm512_cmple_epu64_mask(first_digit, _mm512_set1_epi64(9));
    number_valid &= one | _mm512_cmple_epu64_mask(second_digit, _mm512_set1_epi64(9));
    number_valid &= one | _mm512_cmpneq_epi64_mask(first_digit, _mm512_setzero_si512());
    const __m512i number = _mm512_mask_mov_epi64(first_digit, two, _mm512_add_epi64(_mm512_mullo_epi64(first_digit, _mm512_set1_epi64(10)), second_digit));
    number_valid &= (~numbered_gpr | _mm512_cmpge_epi64_mask(number, _mm512_set1_epi64(8)));
    const __m512i limit = _mm512_mask_mov_epi64(_mm512_mask_mov_epi64(_mm512_set1_epi64(16), vector_name, _mm512_set1_epi64(32)), opmask, _mm512_set1_epi64(8));
    number_valid &= _mm512_cmplt_epu64_mask(number, limit);
    class = _mm512_set1_epi64(BUSTER_X86_CLASS_GPR64);
    class = _mm512_mask_mov_epi64(class, byte_suffix, _mm512_set1_epi64(BUSTER_X86_CLASS_GPR8));
    class = _mm512_mask_mov_epi64(class, word_suffix, _mm512_set1_epi64(BUSTER_X86_CLASS_GPR16));
    class = _mm512_mask_mov_epi64(class, dword_suffix, _mm512_set1_epi64(BUSTER_X86_CLASS_GPR32));
    __m512i number_width = _mm512_sllv_epi64(_mm512_set1_epi64(1), _mm512_sub_epi64(class, _mm512_set1_epi64(1)));
    const __m512i vector_kind = _mm512_sub_epi64(first, _mm512_set1_epi64('x'));
    class = _mm512_mask_mov_epi64(class, vector_name, _mm512_add_epi64(vector_kind, _mm512_set1_epi64(BUSTER_X86_CLASS_XMM)));
    number_width = _mm512_mask_mov_epi64(number_width, vector_name, _mm512_sllv_epi64(_mm512_set1_epi64(16), vector_kind));
    class = _mm512_mask_mov_epi64(class, opmask, _mm512_set1_epi64(BUSTER_X86_CLASS_OPMASK));
    number_width = _mm512_mask_mov_epi64(number_width, opmask, _mm512_setzero_si512());
    const __m512i numbered_description = _mm512_or_si512(_mm512_set1_epi64(X86_OPERAND_REGISTER), _mm512_or_si512(_mm512_slli_epi64(number, 8), _mm512_or_si512(_mm512_slli_epi64(class, 16), _mm512_slli_epi64(number_width, 24))));
    descriptions = _mm512_mask_mov_epi64(descriptions, number_valid, numbered_description);
    // MMX's mm0 to mm7 (#1846), 8 bytes wide.
    const __m512i mmx_number = _mm512_sub_epi64(_mm512_and_si512(_mm512_srli_epi64(words, 16), byte_mask), _mm512_set1_epi64('0'));
    const __mmask8 mmx = three & _mm512_cmpeq_epi64_mask(_mm512_and_si512(words, _mm512_set1_epi64(65535)), _mm512_set1_epi64('m' | 'm' << 8)) &
                         _mm512_cmple_epu64_mask(mmx_number, _mm512_set1_epi64(7));
    const __m512i mmx_description = _mm512_or_si512(_mm512_set1_epi64(X86_OPERAND_REGISTER | BUSTER_X86_CLASS_MMX << 16 | 8u << 24), _mm512_slli_epi64(mmx_number, 8));
    descriptions = _mm512_mask_mov_epi64(descriptions, mmx, mmx_description);
    const __mmask8 rip = three & _mm512_cmpeq_epi64_mask(words, _mm512_set1_epi64('r' | 'i' << 8 | 'p' << 16));
    descriptions = _mm512_mask_mov_epi64(descriptions, rip, _mm512_set1_epi64(X86_OPERAND_REGISTER | 255u << 16 | 8u << 24));
    // EIP, a 32-bit address's RIP (#2339), 4 bytes wide.
    const __mmask8 eip = three & _mm512_cmpeq_epi64_mask(words, _mm512_set1_epi64('e' | 'i' << 8 | 'p' << 16));
    descriptions = _mm512_mask_mov_epi64(descriptions, eip, _mm512_set1_epi64(X86_OPERAND_REGISTER | 255u << 16 | 4u << 24));
    // Register numbers have canonical spelling: leading-zero names such as r08 and xmm00 are symbols.
    return _mm512_or_si512(descriptions, _mm512_set1_epi64(BUSTER_ASM_REGISTER_CACHED));
}

// The registers of up to eight words, cached in their tokens' records (AsmToken.reserved): each word's eight bytes by
// a gather of its text, cut to its length, and asm_word_registers_vector. `starts`, `lengths` and `places` hold the
// words' first bytes, sizes and tokens, eight of each; `valid` has a bit a word. A word in the source's last eight
// bytes takes its eight from `tail`, a copy of them with zeros after it, so that no gather reads past the source.
static inline void asm_cache_words(AsmParser* parser, const uint32_t* starts, const uint32_t* lengths, const uint32_t* places, __mmask8 valid, const uint8_t* tail, uint32_t tail_first)
{
    const uint8_t* source = (const uint8_t*)parser->source.pointer;
    const __m512i zero = _mm512_setzero_si512();
    const __m256i first = _mm256_loadu_si256((const __m256i*)starts);
    const __mmask8 near = valid & _mm256_cmplt_epu32_mask(first, _mm256_set1_epi32((int)tail_first));
    const __mmask8 far = valid & ~near;
    __m512i text = _mm512_mask_i32gather_epi64(zero, near, first, (const void*)source, 1);
    if (far != 0)
    {
        text = _mm512_mask_i32gather_epi64(text, far, _mm256_sub_epi32(first, _mm256_set1_epi32((int)tail_first)), (const void*)tail, 1);
    }
    // The word's bytes alone: a shift by 64, a word of eight bytes, leaves zero, whose mask is every byte.
    const __m512i sizes = _mm512_cvtepu32_epi64(_mm256_loadu_si256((const __m256i*)lengths));
    const __m512i kept = _mm512_sub_epi64(_mm512_sllv_epi64(_mm512_set1_epi64(1), _mm512_slli_epi64(sizes, 3)), _mm512_set1_epi64(1));
    uint32_t cached[8];
    _mm256_storeu_si256((__m256i*)cached, _mm512_cvtepi64_epi32(asm_word_registers_vector(_mm512_and_si512(text, kept), sizes)));
    // Each word's record takes its own: a scatter's eight stores cost more than these on Zen 5.
    const uint32_t count = (uint32_t)_mm_popcnt_u32(valid);
    for (uint32_t i = 0; i < count; i += 1)
    {
        parser->tokens[places[i]].reserved = cached[i];
    }
}

// Every token's register, cached in its record, and its kind in its byte of AsmParser.codes (a word's and a string's
// as 255), eight records at a time. The words of eight bytes or fewer, which alone can name a register, are packed
// into a queue as they come, and classified eight at a time (asm_cache_words): whole vectors of words, whatever
// their share of the tokens. Any other token's record keeps the zero its lexer wrote.
static void asm_cache_registers(AsmParser* parser)
{
    const uint32_t count = parser->token_count;
    const uint8_t* source = (const uint8_t*)parser->source.pointer;
    const uint32_t length = (uint32_t)parser->source.length;
    const uint32_t tail_first = length < 8 ? 0 : length - 8;
    uint8_t tail[16] __attribute__((aligned(16)));
    // No masked load of an empty source: an empty mask at a null address faults nothing but takes an assist.
    _mm_store_si128((__m128i*)tail, length != 0 ? _mm_maskz_loadu_epi8((__mmask16)_bzhi_u32(0xffff, length - tail_first), source + tail_first) : _mm_setzero_si128());
    const __m512i zero = _mm512_setzero_si512();
    const __m512i fields = _mm512_setr_epi32(0, 4, 8, 12, 16, 20, 24, 28, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m256i lanes = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
    // Seven words may wait when eight more come.
    uint32_t starts[16] = { 0 };
    uint32_t lengths[16] = { 0 };
    uint32_t places[16] = { 0 };
    uint32_t queued = 0;
    for (uint32_t at = 0; at < count; at += 8)
    {
        const uint32_t left = count - at;
        const uint32_t dwords = left >= 8 ? 0xffffffffu : _bzhi_u32(0xffffffffu, 4 * left);
        const __mmask16 high = (__mmask16)(dwords >> 16);
        const AsmToken* records = parser->tokens + at;
        const __m512i first = _mm512_maskz_loadu_epi32((__mmask16)dwords, records);
        // No load of a second vector past the tokens: a masked load of untouched pages takes a slow path.
        const __m512i second = high != 0 ? _mm512_maskz_loadu_epi32(high, records + 4) : zero;
        const __m256i begins = _mm512_castsi512_si256(_mm512_permutex2var_epi32(first, fields, second));
        const __m256i ends = _mm512_castsi512_si256(_mm512_permutex2var_epi32(first, _mm512_add_epi32(fields, _mm512_set1_epi32(1)), second));
        const __m256i kinds = _mm512_castsi512_si256(_mm512_permutex2var_epi32(first, _mm512_add_epi32(fields, _mm512_set1_epi32(2)), second));
        // Eight bytes each time: the codes end on a whole block of 64.
        _mm_storel_epi64((__m128i*)(parser->codes + at), _mm256_cvtusepi32_epi8(kinds));
        const __m256i sizes = _mm256_sub_epi32(ends, begins);
        const __mmask8 words = _mm256_cmpeq_epi32_mask(kinds, _mm256_set1_epi32(BUSTER_ASM_WORD)) & _mm256_cmple_epu32_mask(sizes, _mm256_set1_epi32(8));
        // Packed in the register and stored whole: a compress to memory is slow.
        _mm256_storeu_si256((__m256i*)(starts + queued), _mm256_maskz_compress_epi32(words, begins));
        _mm256_storeu_si256((__m256i*)(lengths + queued), _mm256_maskz_compress_epi32(words, sizes));
        _mm256_storeu_si256((__m256i*)(places + queued), _mm256_maskz_compress_epi32(words, _mm256_add_epi32(lanes, _mm256_set1_epi32((int)at))));
        queued += (uint32_t)_mm_popcnt_u32(words);
        if (queued >= 8)
        {
            asm_cache_words(parser, starts, lengths, places, 0xff, tail, tail_first);
            queued -= 8;
            _mm256_storeu_si256((__m256i*)starts, _mm256_loadu_si256((const __m256i*)(starts + 8)));
            _mm256_storeu_si256((__m256i*)lengths, _mm256_loadu_si256((const __m256i*)(lengths + 8)));
            _mm256_storeu_si256((__m256i*)places, _mm256_loadu_si256((const __m256i*)(places + 8)));
        }
    }
    if (queued != 0)
    {
        asm_cache_words(parser, starts, lengths, places, (__mmask8)_bzhi_u32(0xff, queued), tail, tail_first);
    }
}

// `value`'s bytes `by` lanes up, zeros below them.
static inline __m512i asm_bytes_up(__m512i value, __m512i lanes, uint32_t by)
{
    return _mm512_maskz_permutexvar_epi8(~0ull << by, _mm512_sub_epi8(lanes, _mm512_set1_epi8((char)by)), value);
}

// A bit a token, 64 tokens at a time from their kinds' bytes (AsmParser.codes): the statements' ends, the commas
// outside every operand delimiter, and the delimiters that fail a statement: one closed with none open, and a
// statement's end with one still open. The depth before each token is a prefix sum of the block's delimiters over the
// depth carried in. Nothing but a failing delimiter breaks that sum: it leaves the depth at zero, as a statement's end
// finds it otherwise, so the tokens after one are summed again from zero. The source's end ends the last statement,
// and the statements' ends bound the instructions (AsmParser.instruction_capacity).
static void asm_token_marks(AsmParser* parser)
{
    const uint32_t count = parser->token_count + 1;
    parser->codes[parser->token_count] = '\n';
    const __m512i lanes = _mm512_set_epi8(63, 62, 61, 60, 59, 58, 57, 56, 55, 54, 53, 52, 51, 50, 49, 48, 47, 46, 45, 44, 43, 42, 41, 40, 39, 38, 37, 36, 35, 34, 33, 32,
                                          31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    const __m512i one = _mm512_set1_epi8(1);
    uint32_t depth = 0;
    uint32_t lines = 0;
    for (uint32_t first = 0; first < count; first += 64)
    {
        const uint32_t left = count - first;
        const uint64_t valid = left >= 64 ? ~0ull : _bzhi_u64(~0ull, left);
        const __m512i codes = _mm512_maskz_loadu_epi8(valid, parser->codes + first);
        const uint64_t line = _mm512_cmpeq_epi8_mask(codes, _mm512_set1_epi8('\n'));
        const uint64_t comma = _mm512_cmpeq_epi8_mask(codes, _mm512_set1_epi8(','));
        const uint64_t opened = _mm512_cmpeq_epi8_mask(codes, _mm512_set1_epi8('(')) | _mm512_cmpeq_epi8_mask(codes, _mm512_set1_epi8('[')) | _mm512_cmpeq_epi8_mask(codes, _mm512_set1_epi8('{'));
        const uint64_t closed = _mm512_cmpeq_epi8_mask(codes, _mm512_set1_epi8(')')) | _mm512_cmpeq_epi8_mask(codes, _mm512_set1_epi8(']')) | _mm512_cmpeq_epi8_mask(codes, _mm512_set1_epi8('}'));
        uint64_t rest = valid;
        uint64_t commas = 0;
        uint64_t faults = 0;
        while (rest != 0)
        {
            const __m512i steps = _mm512_sub_epi8(_mm512_maskz_mov_epi8(opened & rest, one), _mm512_maskz_mov_epi8(closed & rest, one));
            __m512i sums = _mm512_add_epi8(steps, asm_bytes_up(steps, lanes, 1));
            sums = _mm512_add_epi8(sums, asm_bytes_up(sums, lanes, 2));
            sums = _mm512_add_epi8(sums, asm_bytes_up(sums, lanes, 4));
            sums = _mm512_add_epi8(sums, asm_bytes_up(sums, lanes, 8));
            sums = _mm512_add_epi8(sums, asm_bytes_up(sums, lanes, 16));
            sums = _mm512_add_epi8(sums, asm_bytes_up(sums, lanes, 32));
            // No depth before a token: the block's own sum before it undoes the depth carried in, which a block's 64
            // tokens can do to a depth of 64 at most.
            const uint64_t shallow = 0 - (uint64_t)(depth <= 64);
            const uint64_t zero = _mm512_cmpeq_epi8_mask(_mm512_sub_epi8(sums, steps), _mm512_set1_epi8((char)(0 - depth))) & shallow;
            const uint64_t failing = rest & ((closed & zero) | (line & ~zero));
            // The tokens up to the first failing one, which are all of them where none fails.
            const uint64_t through = _blsmsk_u64(failing);
            commas |= comma & zero & rest & through;
            faults |= _blsi_u64(failing);
            const uint32_t after = depth + (uint32_t)_mm_popcnt_u64(opened & rest) - (uint32_t)_mm_popcnt_u64(closed & rest);
            depth = failing != 0 ? 0 : after;
            rest &= ~through;
        }
        parser->line_bits[first >> 6] = line;
        parser->comma_bits[first >> 6] = commas;
        parser->fault_bits[first >> 6] = faults;
        lines += (uint32_t)_mm_popcnt_u64(line);
    }
    parser->instruction_capacity = lines;
}
