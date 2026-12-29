// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Examples for wf_equiv (#6249), which includes this file: numbers for which two codes really differ.
//
// eq_can_hold takes a division, a product or a floating-point operation for a function that may give any result. So a difference
// that it finds may not be one: x / 3 is also a product and a shift. eq_show therefore looks for a world, in which every
// register, every byte of memory and every result of a call is a number, and computes all terms in it, those functions as the
// processor does. Only a difference that is one in such a world counts, and a report has its numbers.
#pragma once

#define BUSTER_EQ_WORLD_BYTES 65536u // a power of two
#define BUSTER_EQ_WORLD_PASSES 8u
#define BUSTER_EQ_WORLDS 256u // that eq_show tries at most
#define BUSTER_EQ_WORLD_TERMS 3000000u // and how many terms it gives values

// A byte of memory as it is at first, or after a call.
typedef struct EqByte EqByte;
struct EqByte
{
    uint64_t addr;
    uint32_t version; // 1 more than the calls made, or 0 if the place is free
    uint8_t value;
};

// If the byte at ADDR is constant in both objects, it is the same in every world. In tests/compiler/equiv_run.c, or
// NULL.
typedef bool EqConstantByte(const void* of, uint64_t addr, uint8_t* out);

// A number that clang's code says is a multiple of ODD, which is no power of two.
typedef struct EqExact EqExact;
struct EqExact
{
    EqTerm x; // after the shift that the even part of the divisor is
    uint64_t odd;
};

typedef struct EqWorld EqWorld;
struct EqWorld
{
    EqConstantByte* constant;
    const void* of; // its first argument
    uint64_t* values; // of all terms
    uint64_t* chosen; // of words: the bits that were chosen for them, where KNOWN has ones. The seed gives the others
    uint64_t* known;
    const EqExact* exact; // what else must be so
    uint32_t exact_count;
    EqTerm* given; // the words with chosen bits
    EqByte* bytes; // the bytes that were chosen, by a hash of the address
    uint32_t* filled; // their places there
    uint64_t seed;
    uint32_t mode; // what numbers are likely, as in eq_likely
    uint32_t given_count;
    uint32_t byte_count;
    uint32_t valued; // the terms that have their values
    bool more;       // bytes were chosen that terms may have used before
};

static void eq_open_world(EqWorld* w)
{
    w->values = (uint64_t*)malloc(BUSTER_EQ_TERMS * sizeof(uint64_t));
    w->chosen = (uint64_t*)calloc(BUSTER_EQ_TERMS, sizeof(uint64_t));
    w->known = (uint64_t*)calloc(BUSTER_EQ_TERMS, sizeof(uint64_t));
    w->given = (EqTerm*)malloc(BUSTER_EQ_TERMS * sizeof(EqTerm));
    w->bytes = (EqByte*)calloc(BUSTER_EQ_WORLD_BYTES, sizeof(EqByte));
    w->filled = (uint32_t*)malloc(BUSTER_EQ_WORLD_BYTES * sizeof(uint32_t));
    if (w->values == NULL || w->chosen == NULL || w->known == NULL || w->given == NULL || w->bytes == NULL || w->filled == NULL)
    {
        fprintf(stderr, "wf_equiv: out of memory\n");
        exit(2);
    }
}

// A number for the word or the 8 bytes with the hash H. Random bits are few differences' example: two numbers that are added are
// then so far apart that the sum is the larger one. So some worlds have numbers near 1, and some many edges.
static uint64_t eq_likely(const EqWorld* w, uint64_t h)
{
    static const uint64_t edges[8] = { 0u, UINT64_C(0x8000000000000000), 1u, UINT64_MAX, UINT64_C(0x7FFFFFFF7FFFFFFF), UINT64_C(0x8000000080000000), UINT64_C(0x7FF0000000000000), UINT64_C(0x3FF0000000000000) };
    const uint64_t r = eq_mix(h, w->seed);
    const uint32_t dice = (uint32_t)(r >> 50) & 7u;
    const uint64_t near_one = (r & UINT64_C(0x800FFFFFFFFFFFFF)) | (uint64_t)(1020u + (r >> 53 & 7u)) << 52;
    const uint64_t two_near_one = (r & UINT64_C(0x807FFFFF807FFFFF)) | (uint64_t)(124u + (r >> 53 & 7u)) << 55 | (uint64_t)(124u + (r >> 24 & 7u)) << 23;
    const uint64_t edge = edges[r >> 47 & 7u];
    uint64_t v = r;
    switch (w->mode)
    {
        case 1: v = dice != 0u ? near_one : edge; break;
        case 2: v = dice != 0u ? two_near_one : edge; break;
        case 3: v = dice < 4u ? edge : dice < 6u ? near_one : r; break;
        default: v = dice < 2u ? r & 0xFFu : r; break;
    }
    return v;
}

// Another world, where nothing is chosen.
static void eq_clear_world(EqWorld* w, uint64_t seed, uint32_t mode)
{
    for (uint32_t i = 0u; i < w->given_count; i += 1u)
    {
        w->known[w->given[i]] = 0u;
        w->chosen[w->given[i]] = 0u;
    }
    for (uint32_t i = 0u; i < w->byte_count; i += 1u)
    {
        w->bytes[w->filled[i]] = (EqByte){ 0 };
    }
    w->given_count = 0u;
    w->byte_count = 0u;
    w->valued = 0u;
    w->seed = seed;
    w->mode = mode;
}

// Chooses the bits MASK of the word T, a term.
static void eq_give(EqWorld* w, EqTerm t, uint64_t mask, uint64_t value)
{
    if (w->known[t] == 0u)
    {
        w->given[w->given_count] = t;
        w->given_count += 1u;
    }
    w->known[t] |= mask;
    w->chosen[t] = (w->chosen[t] & ~mask) | (value & mask);
}

// The place of the byte at ADDR after VERSION calls, or a free one.
static EqByte* eq_byte_place(const EqWorld* w, uint32_t version, uint64_t addr)
{
    uint32_t at = (uint32_t)(eq_mix(addr, version) >> 17) & (BUSTER_EQ_WORLD_BYTES - 1u);
    while (w->bytes[at].version != 0u && !(w->bytes[at].version == version + 1u && w->bytes[at].addr == addr))
    {
        at = (at + 1u) & (BUSTER_EQ_WORLD_BYTES - 1u);
    }
    return &w->bytes[at];
}

// Chooses the byte at ADDR, whose empty place is B.
static void eq_fill_byte(EqWorld* w, EqByte* b, uint32_t version, uint64_t addr, uint8_t value)
{
    *b = (EqByte){ .addr = addr, .version = version + 1u, .value = value };
    w->filled[w->byte_count] = (uint32_t)(b - w->bytes);
    w->byte_count += 1u;
}

static uint8_t eq_first_byte(const EqWorld* w, uint32_t version, uint64_t addr)
{
    const EqByte* const b = eq_byte_place(w, version, addr);
    uint8_t fixed = 0u;
    const bool constant = w->constant != NULL && w->constant(w->of, addr, &fixed);
    return constant ? fixed : b->version != 0u ? b->value : (uint8_t)(eq_likely(w, eq_mix(addr >> 3, version)) >> (8u * (addr & 7u)));
}

// The byte at ADDR after the stores MEM.
static uint8_t eq_stored_byte(const Eq* q, const EqWorld* w, EqTerm mem, uint64_t addr)
{
    bool found = false;
    uint8_t result = 0u;
    while (!found && eq_at(q, mem)->op == EQ_STORE)
    {
        const EqTermNode* const st = eq_at(q, mem);
        const uint64_t away = addr - w->values[st->a];
        found = away < eq_at(q, st->b)->width / 8u;
        result = found ? (uint8_t)(w->values[st->b] >> (8u * away)) : result;
        mem = st->c;
    }
    return found ? result : eq_first_byte(w, (uint32_t)eq_at(q, mem)->imm, addr);
}

static uint64_t eq_stored(const Eq* q, const EqWorld* w, EqTerm mem, uint64_t addr, uint32_t bytes)
{
    uint64_t v = 0u;
    for (uint32_t i = 0u; i < bytes; i += 1u)
    {
        v |= (uint64_t)eq_stored_byte(q, w, mem, addr + i) << (8u * i);
    }
    return v;
}

static uint32_t eq_bit_value(const Eq* q, const EqWorld* w, EqBit f)
{
    while (f > 1u)
    {
        const EqNode* const n = &q->nodes[f >> 1];
        const uint32_t word = n->level & (BUSTER_EQ_WORDS - 1u);
        const uint32_t bit = eq_bit_of_level(q, n->level);
        const bool high = (w->values[q->word_terms[word]] >> bit & 1u) != 0u;
        f = (high ? n->hi : n->lo) ^ (f & 1u);
    }
    return f;
}

static uint64_t eq_word_value(const Eq* q, EqWorld* w, EqTerm t)
{
    const EqTermNode* const n = eq_at(q, t);
    const uint64_t* const v = w->values;
    uint64_t result = 0u;
    if (n->a == EQ_W_CUT)
    {
        result = v[n->b];
    }
    else if (n->a == EQ_W_FUNC)
    {
        result = n->c == 0u ? v[n->b] : v[n->b] * v[n->c];
    }
    else
    {
        const uint64_t any = eq_likely(w, eq_mix(((uint64_t)n->a << 32) | n->b, n->c));
        const bool byte = n->a == EQ_W_BYTE;
        const uint32_t version = byte ? (uint32_t)eq_at(q, n->b)->imm : 0u;
        const bool first = byte && eq_at(q, n->b)->op == EQ_MEM;
        if (first && w->known[t] != 0u && w->byte_count < BUSTER_EQ_WORLD_BYTES / 2u)
        {
            EqByte* const b = eq_byte_place(w, version, v[n->c]);
            if (b->version == 0u)
            {
                const uint8_t before = eq_first_byte(w, version, v[n->c]);
                eq_fill_byte(w, b, version, v[n->c], (uint8_t)((w->chosen[t] & w->known[t]) | (before & ~w->known[t])));
                w->more = w->more || b->value != before;
            }
        }
        result = byte ? eq_stored_byte(q, w, n->b, v[n->c]) : (w->chosen[t] & w->known[t]) | (any & ~w->known[t]);
    }
    return result;
}

static uint64_t eq_compare_numbers(uint32_t what, uint32_t width, uint64_t a, uint64_t b)
{
    const __int128 x = eq_signed(a, width);
    const __int128 y = eq_signed(b, width);
    const __int128 most = (__int128)(eq_mask(width) >> 1);
    const __int128 r = what == EQ_ADD_OVERFLOWS ? x + y : x - y;
    bool result = false;
    switch (what)
    {
        case EQ_IS_EQUAL: result = a == b; break;
        case EQ_IS_BELOW: result = a < b; break;
        case EQ_IS_LESS: result = x < y; break;
        case EQ_ADD_CARRIES: result = ((unsigned __int128)a + b) >> width != 0u; break;
        default: result = r > most || r < -most - 1; break;
    }
    return result ? 1u : 0u;
}

// Which of several numbers that aren't one an operation gives isn't said by C, so all are the same here.
static uint64_t eq_one_nan(uint32_t width, uint64_t v)
{
    const bool nan = width == 32u ? (v & 0x7FFFFFFFu) > 0x7F800000u : (v & INT64_MAX) > UINT64_C(0x7FF0000000000000);
    return !nan ? v : width == 32u ? 0x7FC00000u : UINT64_C(0x7FF8000000000000);
}

static uint64_t eq_float_number(uint64_t name, uint32_t width, uint64_t a, uint64_t b)
{
    uint64_t r = 0u;
    if (width == 32u)
    {
        const float x = eq_as_float(a);
        const float y = eq_as_float(b);
        r = eq_from_float(name == EQ_N_FADD ? x + y : name == EQ_N_FSUB ? x - y : name == EQ_N_FMUL ? x * y : name == EQ_N_FDIV ? x / y : __builtin_sqrtf(x));
    }
    else
    {
        const double x = eq_as_double(a);
        const double y = eq_as_double(b);
        r = eq_from_double(name == EQ_N_FADD ? x + y : name == EQ_N_FSUB ? x - y : name == EQ_N_FMUL ? x * y : name == EQ_N_FDIV ? x / y : __builtin_sqrt(x));
    }
    return eq_one_nan(width, r);
}

// The quotient or, with REST, the rest of HI and LO by BY. 0 where the processor would trap.
static uint64_t eq_divide_numbers(uint32_t width, uint64_t lo, uint64_t hi, uint64_t by, bool is_signed, bool rest)
{
    const unsigned __int128 all = ((unsigned __int128)hi << width) | lo;
    const uint32_t above = 128u - 2u * width;
    const __int128 x = (__int128)(all << above) >> above;
    const __int128 y = eq_signed(by, width);
    const bool lowest = x == (__int128)((unsigned __int128)1 << 127) && y == -1;
    unsigned __int128 q = 0u;
    unsigned __int128 r = 0u;
    if (by != 0u && is_signed && !lowest)
    {
        q = (unsigned __int128)(x / y);
        r = (unsigned __int128)(x % y);
    }
    else if (by != 0u && !is_signed)
    {
        q = all / by;
        r = all % by;
    }
    return (uint64_t)(rest ? r : q);
}

static __float128 eq_as_f128(uint64_t lo, uint64_t hi)
{
    const uint64_t raw[2] = { lo, hi };
    __float128 v;
    memcpy(&v, raw, sizeof(v));
    return v;
}

static unsigned __int128 eq_from_f128(__float128 v)
{
    unsigned __int128 bits = 0u;
    memcpy(&bits, &v, sizeof(bits));
    const uint64_t hi = (uint64_t)(bits >> 64);
    const uint64_t lo = (uint64_t)bits;
    const bool nan = (hi & UINT64_C(0x7FFF000000000000)) == UINT64_C(0x7FFF000000000000) && ((hi & UINT64_C(0x0000FFFFFFFFFFFF)) != 0u || lo != 0u);
    return nan ? ((unsigned __int128)UINT64_C(0x7FFF800000000000) << 64) : bits;
}

// What a function of a library gives for the numbers V.
static uint64_t eq_library_number(uint32_t name, const uint64_t v[4])
{
    const bool second = name >= BUSTER_EQ_SECOND;
    const uint32_t which = name - (second ? BUSTER_EQ_SECOND : 0u);
    const unsigned __int128 a = ((unsigned __int128)v[1] << 64) | v[0];
    const unsigned __int128 b = ((unsigned __int128)v[3] << 64) | v[2];
    const __int128 x = (__int128)a;
    const __int128 y = (__int128)b;
    const double d = eq_as_double(v[0]);
    const float f = eq_as_float(v[0]);
    const __float128 qa = eq_as_f128(v[0], v[1]);
    const __float128 qb = eq_as_f128(v[2], v[3]);
    const double high = 170141183460469231731687303715884105728.0; // 2 to the 127
    const bool divides = b != 0u && !(y == -1 && x == (__int128)((unsigned __int128)1 << 127));
    unsigned __int128 wide = 0u;
    double number = 0.0;
    bool is_number = false;
    uint64_t r = 0u;
    switch (which)
    {
        case EQ_N_TI_SDIV: wide = divides ? (unsigned __int128)(x / y) : 0u; break;
        case EQ_N_TI_SREM: wide = divides ? (unsigned __int128)(x % y) : 0u; break;
        case EQ_N_TI_UDIV: wide = b != 0u ? a / b : 0u; break;
        case EQ_N_TI_UREM: wide = b != 0u ? a % b : 0u; break;
        case EQ_N_TI_MUL: wide = a * b; break;
        case EQ_N_D_TI: wide = d < high && d >= -high ? (unsigned __int128)(__int128)d : 0u; break;
        case EQ_N_D_UTI: wide = d < 2.0 * high && d > -1.0 ? (unsigned __int128)d : 0u; break;
        case EQ_N_F_TI: wide = f < (float)high && f >= -(float)high ? (unsigned __int128)(__int128)f : 0u; break;
        case EQ_N_F_UTI: wide = f <= 340282346638528859811704183484516925440.0f && f > -1.0f ? (unsigned __int128)f : 0u; break;
        case EQ_N_TI_F: wide = eq_from_float((float)x); break;
        case EQ_N_UTI_F: wide = eq_from_float((float)a); break;
        case EQ_N_TF_ADD: wide = eq_from_f128(qa + qb); break;
        case EQ_N_TF_SUB: wide = eq_from_f128(qa - qb); break;
        case EQ_N_TF_MUL: wide = eq_from_f128(qa * qb); break;
        case EQ_N_TF_DIV: wide = eq_from_f128(qa / qb); break;
        case EQ_N_TF_NEG: wide = ((unsigned __int128)(v[1] ^ (UINT64_C(1) << 63)) << 64) | v[0]; break;
        case EQ_N_TF_IS_EQ: wide = qa == qb ? 1u : 0u; break;
        case EQ_N_TF_EQ: wide = 1u; break;
        case EQ_N_TF_NE: wide = 0xFFFFFFFFu; break;
        case EQ_N_TF_LT:
        case EQ_N_TF_LE: wide = qa < qb ? 0xFFFFFFFFu : qa == qb ? 0u : 1u; break;
        case EQ_N_TF_GT:
        case EQ_N_TF_GE: wide = qa > qb ? 1u : qa == qb ? 0u : 0xFFFFFFFFu; break;
        case EQ_N_TF_UNORD: wide = qa != qa || qb != qb ? 1u : 0u; break;
        case EQ_N_F_TF: wide = eq_from_f128((__float128)f); break;
        case EQ_N_D_TF: wide = eq_from_f128((__float128)d); break;
        case EQ_N_TF_F: wide = eq_one_nan(32u, eq_from_float((float)qa)); break;
        case EQ_N_TF_D:
            number = (double)qa;
            is_number = true;
            break;
        case EQ_N_SI_TF: wide = eq_from_f128((__float128)(int32_t)v[0]); break;
        case EQ_N_DI_TF: wide = eq_from_f128((__float128)(int64_t)v[0]); break;
        case EQ_N_TI_TF: wide = eq_from_f128((__float128)x); break;
        case EQ_N_USI_TF: wide = eq_from_f128((__float128)(uint32_t)v[0]); break;
        case EQ_N_UDI_TF: wide = eq_from_f128((__float128)v[0]); break;
        case EQ_N_UTI_TF: wide = eq_from_f128((__float128)a); break;
        case EQ_N_TF_SI: wide = qa < (__float128)0x1p31 && qa > -(__float128)0x1p31 - (__float128)1.0 ? (uint32_t)(int32_t)qa : 0u; break;
        case EQ_N_TF_DI: wide = qa < (__float128)0x1p63 && qa > -(__float128)0x1p63 - (__float128)1.0 ? (uint64_t)(int64_t)qa : 0u; break;
        case EQ_N_TF_TI: wide = qa < (__float128)high && qa >= -(__float128)high ? (unsigned __int128)(__int128)qa : 0u; break;
        case EQ_N_TF_USI: wide = qa < (__float128)0x1p32 && qa > -(__float128)1.0 ? (uint32_t)qa : 0u; break;
        case EQ_N_TF_UDI: wide = qa < (__float128)0x1p64 && qa > -(__float128)1.0 ? (uint64_t)qa : 0u; break;
        case EQ_N_TF_UTI: wide = qa < (__float128)(2.0 * high) && qa > -(__float128)1.0 ? (unsigned __int128)qa : 0u; break;
        case EQ_N_MULDC:
        case EQ_N_DIVDC:
        {
            const double _Complex p = __builtin_complex(eq_as_double(v[0]), eq_as_double(v[1]));
            const double _Complex o = __builtin_complex(eq_as_double(v[2]), eq_as_double(v[3]));
            const double _Complex z = which == EQ_N_MULDC ? p * o : p / o;
            number = second ? __imag__ z : __real__ z;
            is_number = true;
            break;
        }
        case EQ_N_MULSC:
        case EQ_N_DIVSC:
        {
            const float _Complex p = __builtin_complex(eq_as_float(v[0]), eq_as_float(v[1]));
            const float _Complex o = __builtin_complex(eq_as_float(v[2]), eq_as_float(v[3]));
            const float _Complex z = which == EQ_N_MULSC ? p * o : p / o;
            wide = eq_one_nan(32u, eq_from_float(__real__ z)) | eq_one_nan(32u, eq_from_float(__imag__ z)) << 32;
            break;
        }
        default:
            number = which == EQ_N_TI_D ? (double)x : which == EQ_N_UTI_D ? (double)a : which == EQ_N_CEIL ? __builtin_ceil(d) : which == EQ_N_FLOOR ? __builtin_floor(d) : which == EQ_N_TRUNC ? __builtin_trunc(d)
                     : which == EQ_N_ROUND ? __builtin_round(d) : which == EQ_N_RINT ? __builtin_rint(d) : which == EQ_N_FMIN ? __builtin_fmin(d, eq_as_double(v[1])) : __builtin_fmax(d, eq_as_double(v[1]));
            is_number = true;
            break;
    }
    r = (uint64_t)(second ? wide >> 64 : wide);
    return is_number ? eq_one_nan(64u, eq_from_double(number)) : r;
}

// A library function's value for the operands A, B and C, as a term.
static EqTerm eq_library_value(Eq* q, uint32_t width, uint32_t name, EqTerm a, EqTerm b, EqTerm c)
{
    const EqTermNode pair = *eq_at(q, c);
    const EqTerm parts[4] = { a, b, c != 0u ? pair.a : 0u, c != 0u ? pair.b : 0u };
    uint64_t v[4] = { 0u, 0u, 0u, 0u };
    bool constant = true;
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        constant = constant && (parts[i] == 0u || eq_is_const(q, parts[i]));
        v[i] = parts[i] != 0u && constant ? eq_at(q, parts[i])->imm : 0u;
    }
    return !constant ? eq_func(q, width, name, a, b, c) : eq_const(q, name == EQ_N_FSQRT ? eq_float_number(name, 64u, v[0], 0u) : eq_library_number(name, v), width);
}

// What the function N, an EQ_FUNC, gives for its operands A and B.
static uint64_t eq_function_value(const Eq* q, const EqWorld* w, const EqTermNode* n, uint64_t a, uint64_t b)
{
    const uint32_t from = eq_at(q, n->a)->width;
    const uint32_t width = n->width;
    uint64_t r = 0u;
    if (n->imm >= BUSTER_EQ_OVERLAP)
    {
        // What a load finds that overlaps a store in an odd place.
        for (uint32_t k = 0u; k < width / 8u; k += 1u)
        {
            const uint64_t away = a + k;
            const uint64_t byte = away < n->imm - BUSTER_EQ_OVERLAP ? b >> (8u * away) : w->values[n->c] >> (8u * k);
            r |= (byte & 0xFFu) << (8u * k);
        }
    }
    else if (n->imm >= BUSTER_EQ_N_BLOCK && n->imm < BUSTER_EQ_N_BLOCK + 0x1000u)
    {
        r = eq_block_value(n->imm, a, b);
    }
    else
    {
        switch (n->imm)
        {
            case EQ_N_FADD:
            case EQ_N_FSUB:
            case EQ_N_FMUL:
            case EQ_N_FDIV:
            case EQ_N_FSQRT: r = eq_float_number(n->imm, width, a, b); break;
            case EQ_N_INT_F: r = width == 32u ? eq_from_float((float)(int64_t)a) : eq_from_double((double)(int64_t)a); break;
            case EQ_N_F_INT:
            {
                const double d = from == 32u ? (double)eq_as_float(a) : eq_as_double(a);
                r = d < 9223372036854775808.0 && d >= -9223372036854775808.0 ? (uint64_t)(int64_t)d : UINT64_C(1) << 63;
                break;
            }
            case EQ_N_F_RINT:
            {
                const double d = __builtin_rint(from == 32u ? (double)eq_as_float(a) : eq_as_double(a));
                const double limit = width == 64u ? 9223372036854775808.0 : 2147483648.0;
                r = d < limit && d >= -limit ? (uint64_t)(int64_t)d : UINT64_C(1) << (width - 1u);
                break;
            }
            case EQ_N_F_F: r = eq_one_nan(width, width == 32u ? eq_from_float((float)eq_as_double(a)) : eq_from_double((double)eq_as_float(a))); break;
            case EQ_N_UDIV: r = eq_divide_numbers(width, a, 0u, b, false, false); break;
            case EQ_N_UREM: r = eq_divide_numbers(width, a, 0u, b, false, true); break;
            case EQ_N_SDIV: r = eq_divide_numbers(width, a, (uint64_t)(eq_signed(a, width) >> 63) & eq_mask(width), b, true, false); break;
            case EQ_N_SREM: r = eq_divide_numbers(width, a, (uint64_t)(eq_signed(a, width) >> 63) & eq_mask(width), b, true, true); break;
            case EQ_N_UDIV_WIDE: r = eq_divide_numbers(width, a, b, w->values[n->c], false, false); break;
            case EQ_N_UREM_WIDE: r = eq_divide_numbers(width, a, b, w->values[n->c], false, true); break;
            case EQ_N_SDIV_WIDE: r = eq_divide_numbers(width, a, b, w->values[n->c], true, false); break;
            case EQ_N_SREM_WIDE: r = eq_divide_numbers(width, a, b, w->values[n->c], true, true); break;
            case EQ_N_UMULH: r = (uint64_t)((unsigned __int128)a * b >> width); break;
            case EQ_N_SMULH: r = (uint64_t)((__int128)eq_signed(a, width) * eq_signed(b, width) >> width); break;
            case EQ_N_MUL_OVERFLOWS:
            {
                const __int128 product = (__int128)eq_signed(a, from) * eq_signed(b, from);
                const uint32_t above = 128u - from;
                r = (__int128)((unsigned __int128)product << above) >> above != product ? 1u : 0u;
                break;
            }
            case EQ_N_CLZ: r = a != 0u ? (uint64_t)__builtin_clzll(a) - (64u - from) : 0u; break;
            case EQ_N_CTZ: r = a != 0u ? (uint64_t)__builtin_ctzll(a) : 0u; break;
            case EQ_N_PEXT:
            case EQ_N_PDEP:
                r = 0u;
                for (uint32_t i = 0u, k = 0u; i < width; i += 1u)
                {
                    const uint64_t chosen = b >> i & 1u;
                    r |= n->imm == EQ_N_PEXT ? (a >> i & chosen) << (k & 63u) : (a >> (k & 63u) & chosen) << i;
                    k += (uint32_t)chosen;
                }
                break;
            case EQ_N_EXACT_DIV:
                r = b;
                for (uint32_t i = 0u; i < 6u; i += 1u)
                {
                    r *= 2u - b * r; // its inverse
                }
                r *= a;
                break;
            default:
                if (n->imm > EQ_N_PAIR && n->imm < 2u * BUSTER_EQ_SECOND)
                {
                    const EqTermNode* const pair = eq_at(q, n->c);
                    const uint64_t numbers[4] = { a, b, n->c != 0u ? w->values[pair->a] : 0u, n->c != 0u ? w->values[pair->b] : 0u };
                    r = eq_library_number((uint32_t)n->imm, numbers);
                }
                else
                {
                    r = eq_mix(eq_mix(eq_mix(a, b), n->imm), w->seed);
                }
                break;
        }
    }
    return r;
}

// Gives every term from VALUED on its value. A term's operands have lower numbers.
static void eq_value_terms(const Eq* q, EqWorld* w)
{
    uint64_t* const v = w->values;
    v[0] = 0u;
    for (uint32_t i = w->valued != 0u ? w->valued : 1u; i < q->term_count; i += 1u)
    {
        const EqTermNode* const n = eq_at(q, i);
        const bool leaf = n->op == EQ_CONST || n->op == EQ_WORD || n->op == EQ_MEM;
        const uint64_t a = leaf ? 0u : v[n->a];
        const uint64_t b = leaf ? 0u : v[n->b];
        uint64_t r = 0u;
        switch (n->op)
        {
            case EQ_CONST: r = n->imm; break;
            case EQ_WORD: r = eq_word_value(q, w, i); break;
            case EQ_LIN: r = a * n->imm + b; break;
            case EQ_AND: r = a & b; break;
            case EQ_OR: r = a | b; break;
            case EQ_XOR: r = a ^ b; break;
            case EQ_EXT: r = a >> n->imm; break;
            case EQ_ZEXT: r = a; break;
            case EQ_SEXT: r = (uint64_t)eq_signed(a, eq_at(q, n->a)->width); break;
            case EQ_CAT: r = a << eq_at(q, n->b)->width | b; break;
            case EQ_ITE: r = eq_bit_value(q, w, n->c) != 0u ? a : b; break;
            case EQ_SHL: r = b >= n->width ? 0u : a << b; break;
            case EQ_SHR: r = b >= n->width ? 0u : a >> b; break;
            case EQ_SAR: r = (uint64_t)(eq_signed(a, n->width) >> (b >= n->width ? n->width - 1u : b)); break;
            case EQ_LOW: r = a * b; break;
            case EQ_LOAD: r = eq_stored(q, w, n->b, a, n->width / 8u); break;
            case EQ_TEST: r = eq_compare_numbers((uint32_t)n->imm, eq_at(q, n->a)->width, a, b); break;
            case EQ_FUNC: r = eq_function_value(q, w, n, a, b); break;
            default: break;
        }
        v[i] = r & eq_mask(n->width);
    }
    w->valued = q->term_count;
}

static EqWorld eq_example; // the last one that eq_show found

// Chooses bits for which F holds, which isn't FALSE: mostly those that the words have by themselves, where they will do. Zeros
// and small numbers would hardly be left otherwise.
static void eq_give_bits(const Eq* q, EqWorld* w, EqBit f, uint64_t* random)
{
    while (f > 1u)
    {
        const EqNode* const n = &q->nodes[f >> 1];
        const uint32_t word = n->level & (BUSTER_EQ_WORDS - 1u);
        const uint32_t bit = eq_bit_of_level(q, n->level);
        const EqBit lo = n->lo ^ (f & 1u);
        const EqBit hi = n->hi ^ (f & 1u);
        *random = eq_mix(*random, f);
        const bool own = (w->values[q->word_terms[word]] >> bit & 1u) != 0u;
        const bool likes = (*random >> 24 & 7u) != 0u ? own : (*random >> 23 & 1u) != 0u;
        const bool high = lo == BUSTER_EQ_FALSE || (hi != BUSTER_EQ_FALSE && likes);
        eq_give(w, q->word_terms[word], UINT64_C(1) << bit, high ? UINT64_MAX : 0u);
        f = high ? hi : lo;
    }
}

// Whether T is the result of an operation on floating-point numbers.
static bool eq_gives_float(const Eq* q, EqTerm t)
{
    const EqTermNode* const n = eq_at(q, t);
    const uint64_t name = n->op == EQ_FUNC ? n->imm : 0u;
    return (name >= EQ_N_FADD && name <= EQ_N_INT_F) || name == EQ_N_F_F || (name >= EQ_N_TI_D && name <= EQ_N_UTI_F) || (name >= EQ_N_MULDC && name <= EQ_N_FMAX) || (name >= EQ_N_MULDC + BUSTER_EQ_SECOND && name <= EQ_N_DIVDC + BUSTER_EQ_SECOND) || name == EQ_N_TF_F || name == EQ_N_TF_D;
}

// The bits of T that are open in the world: the sign and the fraction of each result of such an operation in it that isn't a number. If all of
// that result is in T, OTHER, the value that T is compared with, has to be no number there either: infinity has the same exponent.
static uint64_t eq_open_bits(const Eq* q, const EqWorld* w, EqTerm t, uint64_t other)
{
    const uint32_t width = eq_at(q, t)->width;
    uint64_t open = 0u;
    for (uint32_t at = 0u; at < width;)
    {
        EqTerm part = t; // has COUNT bits of T from AT on at most, which start at its bit FROM
        uint32_t from = at;
        uint32_t count = width - at;
        bool more = true;
        while (more)
        {
            const EqTermNode* const n = eq_at(q, part);
            const uint32_t below = n->op == EQ_CAT ? eq_at(q, n->b)->width : n->op == EQ_ZEXT || n->op == EQ_SEXT ? eq_at(q, n->a)->width : 0u;
            const bool above = n->op == EQ_CAT && from >= below;
            more = n->op == EQ_CAT || n->op == EQ_EXT || n->op == EQ_ITE || from < below;
            count = from < below && below - from < count ? below - from : count;
            from = n->op == EQ_EXT ? from + (uint32_t)n->imm : above ? from - below : from;
            const bool second = (n->op == EQ_CAT && !above) || (n->op == EQ_ITE && eq_bit_value(q, w, n->c) != BUSTER_EQ_TRUE);
            part = !more ? part : second ? n->b : n->a;
        }
        const uint32_t whole = eq_at(q, part)->width;
        const bool nan = (whole == 32u || whole == 64u) && eq_gives_float(q, part) && w->values[part] == eq_one_nan(whole, UINT64_MAX);
        const bool both = count != whole || eq_one_nan(whole, other >> at & eq_mask(whole)) == eq_one_nan(whole, UINT64_MAX);
        const uint64_t bits = !nan || !both ? 0u : whole == 32u ? 0x807FFFFFu : UINT64_C(0x800FFFFFFFFFFFFF);
        open |= (bits >> from & eq_mask(count)) << at;
        at += count;
    }
    return open;
}

// Whether THEIRS and OURS differ in the world. That both aren't a number is no difference where one of them is a computed one.
static bool eq_differ_in(const Eq* q, const EqWorld* w, EqTerm theirs, EqTerm ours)
{
    const uint32_t width = eq_at(q, theirs)->width;
    const bool floats = (width == 32u || width == 64u) && (eq_gives_float(q, theirs) || eq_gives_float(q, ours));
    const uint64_t a = w->values[theirs];
    const uint64_t b = w->values[ours];
    return floats ? eq_one_nan(width, a) != eq_one_nan(width, b) : ((a ^ b) & ~(eq_open_bits(q, w, theirs, b) | eq_open_bits(q, w, ours, a))) != 0u;
}

// Looks for a world in which the facts of PATH hold and APART, from the case C, where they can. If there are values THEIRS and
// OURS, any difference of these will do.
static bool eq_show(Eq* q, const EqPath* path, const EqCase* c, EqBit apart, EqTerm theirs, EqTerm ours)
{
    EqWorld* const w = &eq_example;
    bool shown = false;
    const uint32_t room = BUSTER_EQ_WORLD_TERMS / q->term_count;
    if (w->values == NULL)
    {
        eq_open_world(w);
    }
    for (uint32_t tries = 0u; tries < BUSTER_EQ_WORLDS && tries < room + 8u && !shown; tries += 1u)
    {
        uint64_t random = eq_mix(tries + 1u, UINT64_C(0x9E3779B97F4A7C15));
        eq_clear_world(w, random, tries & 3u);
        eq_value_terms(q, w);
        for (uint32_t i = 0u; i < c->group_count; i += 1u)
        {
            eq_give_bits(q, w, c->groups[i].bit, &random);
        }
        w->more = true;
        for (uint32_t pass = 0u; pass < BUSTER_EQ_WORLD_PASSES && w->more; pass += 1u)
        {
            w->more = false;
            w->valued = 0u;
            eq_value_terms(q, w);
        }
        const bool whole = theirs != 0u && eq_flags(q, theirs, ours) == 0u;
        shown = whole ? eq_differ_in(q, w, theirs, ours) : eq_bit_value(q, w, apart) == BUSTER_EQ_TRUE;
        for (uint32_t i = 0u; i < path->count && shown; i += 1u)
        {
            shown = eq_bit_value(q, w, path->facts[i].bit) == BUSTER_EQ_TRUE;
        }
        for (uint32_t i = 0u; i < w->exact_count && shown; i += 1u)
        {
            const EqExact* const e = &w->exact[i];
            shown = eq_signed(w->values[e->x], eq_at(q, e->x)->width) % (__int128)e->odd == 0;
        }
    }
    return shown;
}

// Looks for a world in which the facts of PATH hold and the values THEIRS and OURS differ, without going into their bits.
static bool eq_show_values(Eq* q, const EqPath* path, EqTerm theirs, EqTerm ours)
{
    static EqCase c;
    c.group_count = path->count < sizeof(c.groups) / sizeof(c.groups[0]) ? path->count : (uint32_t)(sizeof(c.groups) / sizeof(c.groups[0]));
    memcpy(c.groups, path->facts, c.group_count * sizeof(c.groups[0]));
    return eq_flags(q, theirs, ours) == 0u && eq_show(q, path, &c, BUSTER_EQ_TRUE, theirs, ours);
}
