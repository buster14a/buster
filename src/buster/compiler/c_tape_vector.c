// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape generator's vectors (#3743): the GNU vector types clang's intrinsic headers make with vector_size, their
// operators, casts and elements, the System V convention for them in calls, and the ia32 builtins of the intrinsics
// the RAD Debugger's sources use. Included by c_tape_cc.c after c_tape_expr.c; nothing here runs for a unit that has
// no vector type, and every entry is reached from a branch that refused such a value before.
//
// A vector's value is an object in memory, as a record's is (its class is TAPE_CLASS_RECORD, its type's kind
// TAPE_TYPE_VECTOR, one unnamed member an element so that initializer lists fill it as a record's): a computed one is
// a frame temporary. An operation loads its operands into vector registers no value of the expression holds,
// computes, and stores its result to a new temporary. A 16-byte operation is SSE in its legacy encoding (the code runs
// where SSE2 is all there is, as clang's for the same options would), a 32-byte one VEX (AVX2), a 64-byte one EVEX
// (AVX-512): the headers give the functions that make those the target attributes that allow them.
//
// Layout:
//   tape_cc_is_vector, tape_cc_vector_type          the types
//   tape_v_emit, tape_v_load, tape_v_store           the encodings: legacy SSE, VEX, EVEX; memory at [r11] alone
//   tape_v_to_reg, tape_v_result                     a value into a register, a register into a new temporary
//   tape_cc_vector_binary, _unary, _index, _cast     the operators (from c_tape_values.c's and c_tape_expr.c's refusals)
//   tape_cc_vector_arg_load, _result, _param, _return  the calling convention: xmm0-7, ymm0-7, zmm0-7
//   tape_cc_builtin_vector                           __builtin_shufflevector and the ia32 builtins

#ifndef BUSTER_C_TAPE_VECTOR_C
#define BUSTER_C_TAPE_VECTOR_C

#include "buster/compiler/c_tape_expr.c"

// ---------------------------------------------------------------------------------------------------------------------
// Types.

static inline bool tape_cc_is_vector(const TapeCC* cc, uint32_t type)
{
    return (type & BUSTER_TAPE_TYPE_DEPTH) == 0 && cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].kind == TAPE_TYPE_VECTOR;
}

// A vector's element and its size.
static inline uint32_t tape_cc_vector_element(const TapeCC* cc, uint32_t type)
{
    return cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner;
}

// A vector type of `count` elements of `element` (a scalar): its members are its elements, so that an initializer list
// fills it as it fills a record. TAPE_CLASS_UNSUPPORTED where the path makes no code for it: elements that aren't an
// integer or a floating type, or a size but 16, 32 or 64 bytes.
static uint32_t tape_cc_vector_make(TapeCC* cc, uint32_t element, uint32_t bytes)
{
    const uint32_t cls = tape_cc_class(cc, element);
    const uint32_t element_size = tape_cc_size(cc, element);
    const bool supported = (bytes == 16u || bytes == 32u || bytes == 64u) && tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR) && cls != TAPE_CLASS_PTR && cls != TAPE_CLASS_BOOL;
    const uint32_t count = cls == TAPE_CLASS_UNSUPPORTED || element_size == 0 ? 0u : bytes / element_size;
    TapeType vector = { .kind = TAPE_TYPE_VECTOR, .flags = BUSTER_TAPE_TYPE_COMPLETE, .abi = BUSTER_TAPE_ABI_MEMORY, .size = bytes, .align = bytes < 64u ? bytes : 64u, .inner = element, .count = 0 };
    cc->vectors_made += 1;
    if (supported)
    {
        if (cc->member_count + count > cc->member_capacity)
        {
            tape_cc_bail(cc, "the member table is full");
        }
        else
        {
            vector.first = cc->member_count;
            vector.count = count;
            for (uint32_t i = 0; i < count; i += 1)
            {
                cc->members[cc->member_count + i] = (TapeMember){ .name = 0, .type = element, .offset = i * element_size };
            }
            cc->member_count += count;
        }
    }
    return tape_cc_type_new(cc, vector, supported ? (uint32_t)TAPE_CLASS_RECORD : (uint32_t)TAPE_CLASS_UNSUPPORTED);
}

// The vector type of `count` elements of the basic type `element` the operators' results have, made once.
static uint32_t tape_cc_vector_type(TapeCC* cc, uint32_t element, uint32_t count)
{
    const uint32_t basic = element >> BUSTER_TAPE_TYPE_SHIFT;
    const uint32_t bytes = count * tape_cc_size(cc, element);
    const uint32_t width = bytes == 16u ? 0u : (bytes == 32u ? 1u : (bytes == 64u ? 2u : 3u));
    uint32_t type = BUSTER_TAPE_T_UNSUPPORTED;
    if (width == 3u || basic >= TAPE_BASIC_COUNT || (element & BUSTER_TAPE_TYPE_DEPTH) != 0)
    {
        tape_cc_bail(cc, "a vector the path doesn't make (a size but 16, 32 or 64 bytes)");
    }
    else
    {
        type = cc->vector_types[basic][width];
        if (type == 0)
        {
            type = tape_cc_vector_make(cc, BUSTER_TAPE_TYPE(basic), bytes);
            cc->vector_types[basic][width] = type;
        }
    }
    return type;
}

// Whether a record holds a vector, in a member or a member's member: such a record passed or returned by value leaves
// the path, whose convention for it isn't clang's. A vector itself isn't one.
static __attribute__((noinline, cold)) bool tape_cc_record_holds_vector_walk(const TapeCC* cc, uint32_t type)
{
    // An explicit stack of the records to look into (no recursion over the input's types).
    uint32_t stack[32];
    uint32_t depth = 0;
    bool holds = false;
    if (tape_cc_class(cc, type) == TAPE_CLASS_RECORD && !tape_cc_is_vector(cc, type))
    {
        stack[depth++] = type;
    }
    while (depth != 0 && !holds)
    {
        const TapeType* const record = cc->types + (stack[--depth] >> BUSTER_TAPE_TYPE_SHIFT);
        for (uint32_t m = 0; m < record->count && !holds; m += 1)
        {
            uint32_t member = cc->members[record->first + m].type;
            while (tape_cc_class(cc, member) == TAPE_CLASS_ARRAY)
            {
                member = cc->types[member >> BUSTER_TAPE_TYPE_SHIFT].inner;
            }
            if (tape_cc_is_vector(cc, member))
            {
                holds = true;
            }
            else if (tape_cc_class(cc, member) == TAPE_CLASS_RECORD)
            {
                if (depth < 32u)
                {
                    stack[depth++] = member;
                }
                else
                {
                    holds = true;
                }
            }
        }
    }
    return holds;
}

// The signed integer basic type of `size` bytes: a comparison's lanes.
static uint32_t tape_cc_vector_signed(uint32_t size)
{
    return size == 1u ? BUSTER_TAPE_TYPE(TAPE_BASIC_SCHAR) : (size == 2u ? BUSTER_TAPE_TYPE(TAPE_BASIC_SHORT) : (size == 4u ? BUSTER_TAPE_T_INT : BUSTER_TAPE_T_LLONG));
}

// ---------------------------------------------------------------------------------------------------------------------
// Encodings.

// An opcode with its map (1 0F, 2 0F38, 3 0F3A), its mandatory prefix (0 none, 1 66, 2 F3, 3 F2) and W.
#define TAPE_V_OP(map, pp, w, op) ((uint32_t)(op) | ((uint32_t)(map) << 8) | ((uint32_t)(pp) << 10) | ((uint32_t)(w) << 12))
#define TAPE_V_MEMORY 0x100u   // the low byte carries the ModRM mode and the full base register
#define TAPE_V_MEM_R11 (TAPE_V_MEMORY | TAPE_R11)
#define TAPE_V_NO_IMM (-1)

typedef enum TapeVectorEncoding
{
    TAPE_V_LEGACY,
    TAPE_V_VEX,
    TAPE_V_EVEX
} TapeVectorEncoding;

// The function's features hold `needs` (BUSTER_C_TAPE_FEATURE_*), or the unit leaves (#3820): an x86 builtin whose
// features the function lacks is clang's error, and a vector past 16 bytes in a function without AVX (AVX512F past 32)
// clang gives SSE code (or AVX's) and passes in memory (-Wpsabi). tape_v_needs says what an instruction needs.
static __attribute__((noinline, cold)) void tape_cc_target_lacks(TapeCC* cc, uint32_t needs)
{
    if ((cc->function_features & BUSTER_C_TAPE_FEATURE_READ) == 0)
    {
        cc->function_features = tape_cc_target_unit(cc);
    }
    if ((needs & ~cc->function_features) != 0)
    {
        tape_cc_bail(cc, "code the function's target features don't allow (a vector's instructions or convention, an x86 builtin)");
    }
}

#define BUSTER_TAPE_TARGET_NEEDS(cc, needs)                                  \
    do                                                                       \
    {                                                                        \
        if (__builtin_expect(((needs) & ~(cc)->function_features) != 0, 0)) \
        {                                                                    \
            tape_cc_target_lacks((cc), (needs));                             \
        }                                                                    \
    } while (0)

// The features an instruction needs, of those the path makes (#3820): of VEX's encoding on 32 bytes AVX, and AVX2 for
// an integer operation (66's prefix, but a double's arithmetic, 0x50 to 0x5f of map 1, and vptest) or a lane's insert
// (map 3); of EVEX's, on 64 bytes alone, AVX512F, and AVX512BW for a byte's or a word's: vpaddb, vpaddw, vpsubb,
// vpsubw, vpmullw, vpblendmb, vpermi2b, vpcmpub and vmovdqu8 (64-byte comparisons leave the path). VEX's 16-byte
// instructions, kmovq and bzhi, are their builtins' (tape_vector_builtin_needs); legacy SSE is SSE2, every function's.
static inline uint32_t tape_v_needs(uint32_t op, uint32_t encoding, uint32_t bytes)
{
    const uint32_t map = (op >> 8) & 3u;
    const uint32_t pp = (op >> 10) & 3u;
    const uint32_t opcode = op & 0xffu;
    const bool avx2 = (pp == 1u && !(map == 1u && (opcode & 0xf0u) == 0x50u) && !(map == 2u && opcode == 0x17u)) || map == 3u;
    const bool bw = (map == 1u && pp == 1u && (opcode == 0xfcu || opcode == 0xfdu || opcode == 0xf8u || opcode == 0xf9u || opcode == 0xd5u)) ||
                    (map == 2u && pp == 1u && (opcode == 0x66u || opcode == 0x75u)) || (map == 3u && pp == 1u && (opcode & 0xfeu) == 0x3eu) ||
                    (map == 1u && pp == 3u);
    uint32_t needs = 0;
    if (encoding == TAPE_V_VEX && bytes == 32u)
    {
        needs = BUSTER_C_TAPE_FEATURE_AVX | (avx2 ? BUSTER_C_TAPE_FEATURE_AVX2 : 0u);
    }
    else if (encoding == TAPE_V_EVEX)
    {
        needs = BUSTER_C_TAPE_FEATURE_AVX512F | (bw ? BUSTER_C_TAPE_FEATURE_AVX512BW : 0u);
    }
    return needs;
}

// One instruction: `reg` the ModRM reg field (a register or an opcode's extension), `vvvv` VEX's and EVEX's other
// source (0 where the instruction has none), `rm` a register or a memory base and ModRM mode, `mask` EVEX's opmask (0 none),
// `zeroing` its {z}. `bytes` is the vector length: 16, 32 or 64. Registers are 0 to 15.
static void tape_v_emit(TapeCC* cc, uint32_t op, uint32_t encoding, uint32_t bytes, uint32_t reg, uint32_t vvvv, uint32_t rm, uint32_t mask, bool zeroing, int32_t imm)
{
    BUSTER_TAPE_TARGET_NEEDS(cc, tape_v_needs(op, encoding, bytes));
    uint8_t* p = cc->cp;
    const uint32_t map = (op >> 8) & 3u;
    const uint32_t pp = (op >> 10) & 3u;
    const uint32_t w = (op >> 12) & 1u;
    const uint32_t r = (reg >> 3) & 1u;
    const uint32_t b = (rm >> 3) & 1u;
    const uint32_t mode = (rm & TAPE_V_MEMORY) != 0 ? rm & 0xc0u : 0xc0u;
    const uint32_t modrm = mode | ((reg & 7u) << 3) | (rm & 7u);
    if (encoding == TAPE_V_LEGACY)
    {
        static const uint8_t prefixes[4] = { 0, 0x66, 0xf3, 0xf2 };
        if (pp != 0)
        {
            *p++ = prefixes[pp];
        }
        const uint32_t rex = (w << 3) | (r << 2) | b;
        if (rex != 0)
        {
            *p++ = (uint8_t)(0x40u | rex);
        }
        *p++ = 0x0f;
        if (map == 2u)
        {
            *p++ = 0x38;
        }
        else if (map == 3u)
        {
            *p++ = 0x3a;
        }
    }
    else if (encoding == TAPE_V_VEX)
    {
        *p++ = 0xc4;
        *p++ = (uint8_t)(((r ^ 1u) << 7) | (1u << 6) | ((b ^ 1u) << 5) | map);
        *p++ = (uint8_t)((w << 7) | ((~vvvv & 15u) << 3) | ((bytes == 32u ? 1u : 0u) << 2) | pp);
    }
    else
    {
        const uint32_t length = bytes == 64u ? 2u : (bytes == 32u ? 1u : 0u);
        *p++ = 0x62;
        *p++ = (uint8_t)(((r ^ 1u) << 7) | (1u << 6) | ((b ^ 1u) << 5) | (1u << 4) | map);
        *p++ = (uint8_t)((w << 7) | ((~vvvv & 15u) << 3) | (1u << 2) | pp);
        *p++ = (uint8_t)(((zeroing ? 1u : 0u) << 7) | (length << 5) | (1u << 3) | (mask & 7u));
    }
    *p++ = (uint8_t)(op & 0xffu);
    *p++ = (uint8_t)modrm;
    if (imm >= 0)
    {
        *p++ = (uint8_t)imm;
    }
    cc->cp = p;
}

// The encoding an operation of `bytes` takes: SSE's legacy one for 16, VEX for 32, EVEX for 64.
static inline uint32_t tape_v_encoding(uint32_t bytes)
{
    return bytes == 16u ? (uint32_t)TAPE_V_LEGACY : (bytes == 32u ? (uint32_t)TAPE_V_VEX : (uint32_t)TAPE_V_EVEX);
}

// A two-source operation `reg = reg op rm` in the width's encoding (the legacy one writes its first source).
static void tape_v_op(TapeCC* cc, uint32_t op, uint32_t bytes, uint32_t reg, uint32_t rm, int32_t imm)
{
    tape_v_emit(cc, op, tape_v_encoding(bytes), bytes, reg, reg, rm, 0, false, imm);
}

// Move a whole unaligned vector. SSE shares the scalar emitter's memory addressing, including indexed and
// RIP-relative objects. The wider moves encode a base and displacement directly; EVEX's disp8 counts whole vectors.
static void tape_v_move(TapeCC* cc, uint32_t reg, uint32_t bytes, bool store, TapeValue* v)
{
    tape_cc_ready(cc, v);
    const uint32_t opcode = store ? 0x7fu : 0x6fu;
    if (bytes == 16u)
    {
        tape_x_rm(cc, opcode | BUSTER_TAPE_X_F3 | BUSTER_TAPE_X_0F, reg, v, 0);
    }
    else
    {
        const uint32_t op = TAPE_V_OP(1, 2, bytes == 64u, opcode);
        if ((v->kind == TAPE_VALUE_LOCAL || v->kind == TAPE_VALUE_IND) && v->index == 0 && (v->reg & 7u) != 4u)
        {
            const int32_t disp = v->disp;
            const int32_t scale = bytes == 64u ? 64 : 1;
            const int32_t scaled = disp / scale;
            const bool none = disp == 0 && (v->reg & 7u) != 5u;
            const bool small = scaled == (int8_t)scaled && scaled * scale == disp;
            const uint32_t mode = none ? 0u : (small ? 0x40u : 0x80u);
            tape_v_emit(cc, op, tape_v_encoding(bytes), bytes, reg, 0, TAPE_V_MEMORY | mode | v->reg, 0, false, TAPE_V_NO_IMM);
            if (!none)
            {
                if (small) { tape_x_imm8(cc, scaled); }
                else { tape_x_imm32(cc, disp); }
            }
        }
        else
        {
            tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, TAPE_R11, v, 0);
            tape_v_emit(cc, op, tape_v_encoding(bytes), bytes, reg, 0, TAPE_V_MEM_R11, 0, false, TAPE_V_NO_IMM);
        }
    }
}

static void tape_v_store_slot(TapeCC* cc, uint32_t reg, uint32_t bytes, int32_t slot)
{
    TapeValue target = { .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    tape_v_move(cc, reg, bytes, true, &target);
}

// A vector value into a vector register of its own; the value's own registers are free after it.
static uint32_t tape_v_to_reg(TapeCC* cc, TapeValue* v, uint32_t bytes)
{
    const uint32_t reg = tape_cc_xmm_alloc(cc);
    if (((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) == 0)
    {
        tape_cc_bail(cc, "a vector value that isn't an object");
    }
    else
    {
        tape_v_move(cc, reg, bytes, false, v);
        tape_cc_release(cc, v);
    }
    v->kind = TAPE_VALUE_VOID;
    return reg;
}

// A register's vector stored to a new temporary, which becomes `into`; the register is free again.
static void tape_v_result(TapeCC* cc, TapeValue* into, uint32_t type, uint32_t reg, uint32_t bytes)
{
    const int32_t slot = tape_cc_temp_slot(cc, bytes, 16);
    tape_v_store_slot(cc, reg, bytes, slot);
    cc->xmm_free |= 1u << reg;
    *into = (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
}

// Every bit of a register set: pcmpeqd with itself.
static void tape_v_ones(TapeCC* cc, uint32_t reg, uint32_t bytes)
{
    if (bytes == 64u)
    {
        // vpternlogd zmm, zmm, zmm, 0xff.
        tape_v_emit(cc, TAPE_V_OP(3, 1, 0, 0x25), TAPE_V_EVEX, 64, reg, reg, reg, 0, false, 0xff);
    }
    else
    {
        tape_v_op(cc, TAPE_V_OP(1, 1, 0, 0x76), bytes, reg, reg, TAPE_V_NO_IMM);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Operators.

// `a op b` on two vectors of one size (c_tape_values.c's refusal of non-scalar operands): the result replaces `a`.
// False where they aren't vectors.
static __attribute__((noinline, cold)) bool tape_cc_vector_binary(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b)
{
    if (!tape_cc_is_vector(cc, a->type) || !tape_cc_is_vector(cc, b->type))
    {
        return false;
    }
    const uint32_t bytes = tape_cc_size(cc, a->type);
    const uint32_t element = tape_cc_vector_element(cc, a->type);
    const uint32_t cls = tape_cc_class(cc, element);
    const uint32_t size = tape_cc_size(cc, element);
    const bool is_float = tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT);
    const bool is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
    const uint32_t lane = size == 1u ? 0u : (size == 2u ? 1u : (size == 4u ? 2u : 3u));
    const bool wide = bytes == 64u;
    uint32_t op = 0;
    bool swap = false;
    bool invert = false;
    bool compare = false;
    switch (token)
    {
        case TAPE_PLUS:
        {
            static const uint8_t ops[4] = { 0xfc, 0xfd, 0xfe, 0xd4 };
            op = is_float ? TAPE_V_OP(1, size == 8u ? 1u : 0u, size == 8u && wide, 0x58) : TAPE_V_OP(1, 1, lane == 3u && wide, ops[lane]);
            break;
        }
        case TAPE_MINUS:
        {
            static const uint8_t ops[4] = { 0xf8, 0xf9, 0xfa, 0xfb };
            op = is_float ? TAPE_V_OP(1, size == 8u ? 1u : 0u, size == 8u && wide, 0x5c) : TAPE_V_OP(1, 1, lane == 3u && wide, ops[lane]);
            break;
        }
        case TAPE_STAR:
            op = is_float ? TAPE_V_OP(1, size == 8u ? 1u : 0u, size == 8u && wide, 0x59) : (lane == 1u ? TAPE_V_OP(1, 1, 0, 0xd5) : (lane == 2u ? TAPE_V_OP(2, 1, 0, 0x40) : 0u));
            break;
        case TAPE_SLASH:
            op = is_float ? TAPE_V_OP(1, size == 8u ? 1u : 0u, size == 8u && wide, 0x5e) : 0u;
            break;
        case TAPE_AMP:
            op = is_float ? 0u : TAPE_V_OP(1, 1, wide, 0xdb);
            break;
        case TAPE_PIPE:
            op = is_float ? 0u : TAPE_V_OP(1, 1, wide, 0xeb);
            break;
        case TAPE_CARET:
            op = is_float ? 0u : TAPE_V_OP(1, 1, wide, 0xef);
            break;
        case TAPE_EQ:
        case TAPE_NE:
        case TAPE_GT:
        case TAPE_LT:
        case TAPE_GE:
        case TAPE_LE:
        {
            // Lanes of all ones where true: pcmpeq or the signed pcmpgt, operands swapped for <, the result
            // inverted for !=, <= and >=. (64-byte comparisons make masks, not vectors.)
            static const uint32_t equal[4] = { TAPE_V_OP(1, 1, 0, 0x74), TAPE_V_OP(1, 1, 0, 0x75), TAPE_V_OP(1, 1, 0, 0x76), TAPE_V_OP(2, 1, 0, 0x29) };
            static const uint32_t greater[4] = { TAPE_V_OP(1, 1, 0, 0x64), TAPE_V_OP(1, 1, 0, 0x65), TAPE_V_OP(1, 1, 0, 0x66), TAPE_V_OP(2, 1, 0, 0x37) };
            const bool equality = token == TAPE_EQ || token == TAPE_NE;
            if (!is_float && !wide && (equality || is_signed))
            {
                op = equality ? equal[lane] : greater[lane];
                swap = token == TAPE_LT || token == TAPE_GE;
                invert = token == TAPE_NE || token == TAPE_LE || token == TAPE_GE;
                compare = true;
            }
            break;
        }
        default:
            break;
    }
    if (op == 0u || tape_cc_size(cc, b->type) != bytes || tape_cc_vector_element(cc, b->type) >> BUSTER_TAPE_TYPE_SHIFT != element >> BUSTER_TAPE_TYPE_SHIFT)
    {
        tape_cc_bail(cc, "a vector operator the path doesn't make");
    }
    else
    {
        uint32_t left = tape_v_to_reg(cc, a, bytes);
        uint32_t right = tape_v_to_reg(cc, b, bytes);
        if (swap)
        {
            const uint32_t t = left;
            left = right;
            right = t;
        }
        tape_v_op(cc, op, bytes, left, right, TAPE_V_NO_IMM);
        if (invert)
        {
            tape_v_ones(cc, right, bytes);
            tape_v_op(cc, TAPE_V_OP(1, 1, wide, 0xef), bytes, left, right, TAPE_V_NO_IMM);
        }
        cc->xmm_free |= 1u << right;
        const uint32_t type = compare ? tape_cc_vector_type(cc, tape_cc_vector_signed(size), bytes / size) : a->type;
        tape_v_result(cc, a, type, left, bytes);
        b->kind = TAPE_VALUE_VOID;
        if (__builtin_expect(token == TAPE_STAR && is_float, 0))
        {
            // (A floating vector's product, which clang fuses with its sum and the path leaves: #4451.)
            tape_cc_fma_product(cc, (uint32_t)(a - cc->values));
        }
    }
    return true;
}

// `op v` on a vector: ~, - and +. False where it isn't one.
static __attribute__((noinline, cold)) bool tape_cc_vector_unary(TapeCC* cc, uint32_t token, TapeValue* v)
{
    if (!tape_cc_is_vector(cc, v->type))
    {
        return false;
    }
    const uint32_t bytes = tape_cc_size(cc, v->type);
    const uint32_t element = tape_cc_vector_element(cc, v->type);
    const uint32_t cls = tape_cc_class(cc, element);
    const uint32_t size = tape_cc_size(cc, element);
    if (token == TAPE_PLUS)
    {
        // Its value as it is.
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT) || (token != TAPE_TILDE && token != TAPE_MINUS))
    {
        tape_cc_bail(cc, "a vector operator the path doesn't make");
    }
    else
    {
        const uint32_t type = v->type;
        const uint32_t value = tape_v_to_reg(cc, v, bytes);
        const uint32_t other = tape_cc_xmm_alloc(cc);
        if (token == TAPE_TILDE)
        {
            tape_v_ones(cc, other, bytes);
            tape_v_op(cc, TAPE_V_OP(1, 1, bytes == 64u, 0xef), bytes, value, other, TAPE_V_NO_IMM);
            tape_v_result(cc, v, type, value, bytes);
            cc->xmm_free |= 1u << other;
        }
        else
        {
            // 0 - v.
            static const uint8_t ops[9] = { 0, 0xf8, 0xf9, 0, 0xfa, 0, 0, 0, 0xfb };
            tape_v_op(cc, TAPE_V_OP(1, 1, bytes == 64u, 0xef), bytes, other, other, TAPE_V_NO_IMM);
            tape_v_op(cc, TAPE_V_OP(1, 1, size == 8u && bytes == 64u, ops[size]), bytes, other, value, TAPE_V_NO_IMM);
            tape_v_result(cc, v, type, other, bytes);
            cc->xmm_free |= 1u << value;
        }
    }
    return true;
}

// v[i] on a vector object: its element, an object in memory as well. False where `a` isn't a vector.
static __attribute__((noinline, cold)) bool tape_cc_vector_index(TapeCC* cc, TapeValue* a, TapeValue* i, uint32_t ci)
{
    if (!tape_cc_is_vector(cc, a->type) || ((BUSTER_TAPE_KINDS_MEMORY >> a->kind) & 1u) == 0)
    {
        return false;
    }
    const uint32_t element = tape_cc_vector_element(cc, a->type);
    const uint32_t size = tape_cc_size(cc, element);
    if (!tape_class_in(ci, BUSTER_TAPE_CLASSES_INTEGER))
    {
        tape_cc_bail(cc, "a vector's index that isn't an integer");
    }
    else if (i->kind == TAPE_VALUE_IMM)
    {
        tape_cc_ready(cc, a);
        // Bound the index before the product: a displacement in int32 needs |imm * size| below 2^33 (size >= 1), so any
        // index outside that bound is too far, and the signed product below cannot overflow (size is a scalar's, <= 2^16).
        const int64_t reach = (int64_t)1 << 33;
        const bool near = i->imm >= -reach && i->imm <= reach && size <= 0xffffu;
        const int64_t disp = near ? (int64_t)a->disp + i->imm * (int64_t)size : 0;
        if (!near || disp != (int64_t)(int32_t)disp || a->kind == TAPE_VALUE_IND_SLOT)
        {
            tape_cc_bail(cc, "a vector's index too far for the path");
        }
        a->disp = (int32_t)disp;
        a->type = element;
        a->flags = 0;
    }
    else
    {
        // The element at [base + index * size]: the vector's address in a register of its own, the index sign-extended.
        const uint32_t base = tape_cc_gp_alloc(cc);
        tape_cc_ready(cc, a);
        tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, base, a, 0);
        tape_cc_release(cc, a);
        cc->gp_free &= ~(1u << base);
        tape_cc_arith_reg(cc, i, ci, TAPE_CLASS_I64);
        const uint32_t scale = size == 1u ? 0u : (size == 2u ? 1u : (size == 4u ? 2u : 3u));
        *a = (TapeValue){ .type = element, .kind = TAPE_VALUE_IND, .reg = (uint8_t)base, .index = (uint8_t)(BUSTER_TAPE_INDEX_PRESENT | (scale << 4) | i->reg) };
    }
    i->kind = TAPE_VALUE_VOID;
    return true;
}

// A cast between two vector types: of one size, their bits as they are. False where they aren't both vectors.
static __attribute__((noinline, cold)) bool tape_cc_vector_cast(TapeCC* cc, TapeValue* v, uint32_t to_type)
{
    if (!tape_cc_is_vector(cc, v->type) || !tape_cc_is_vector(cc, to_type))
    {
        return false;
    }
    if (tape_cc_size(cc, v->type) != tape_cc_size(cc, to_type))
    {
        tape_cc_bail(cc, "a cast between vectors of different sizes");
    }
    v->type = to_type;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// The calling convention: a vector of 16, 32 or 64 bytes in xmm, ymm or zmm 0 to 7, as an SSE class's whole; a result in
// the first. A record that holds a vector, or a vector past the eighth register, leaves the path.

// An argument into its register.
static __attribute__((noinline, cold)) void tape_cc_vector_arg_load(TapeCC* cc, TapeValue* v, uint32_t reg)
{
    const uint32_t bytes = tape_cc_size(cc, v->type);
    tape_v_move(cc, reg, bytes, false, v);
    tape_cc_release(cc, v);
}

// A call's result from its first register to its slot.
static __attribute__((noinline, cold)) void tape_cc_vector_result(TapeCC* cc, uint32_t type, int32_t slot)
{
    tape_v_store_slot(cc, 0, tape_cc_size(cc, type), slot);
}

// A parameter from its register to its slot.
static __attribute__((noinline, cold)) void tape_cc_vector_param(TapeCC* cc, uint32_t type, uint32_t reg, int32_t slot)
{
    tape_v_store_slot(cc, reg, tape_cc_size(cc, type), slot);
}

// A return's value into the first register.
static __attribute__((noinline, cold)) void tape_cc_vector_return(TapeCC* cc, TapeValue* v)
{
    tape_cc_vector_arg_load(cc, v, 0);
}

// ---------------------------------------------------------------------------------------------------------------------
// Builtins.

typedef enum TapeVectorBuiltin
{
    TAPE_VB_SHUFFLEVECTOR,
    TAPE_VB_NONDETERMINISTIC,
    TAPE_VB_PMOVMSKB128,
    TAPE_VB_PMOVMSKB256,
    TAPE_VB_PTESTZ256,
    TAPE_VB_PSHUFD,
    TAPE_VB_PALIGNR128,
    TAPE_VB_SHA1RNDS4,
    TAPE_VB_SHA1MSG1,
    TAPE_VB_SHA1MSG2,
    TAPE_VB_SHA1NEXTE,
    TAPE_VB_SHA256MSG1,
    TAPE_VB_SHA256MSG2,
    TAPE_VB_SHA256RNDS2,
    TAPE_VB_PSHUFB128,
    TAPE_VB_PMULUDQ128,
    TAPE_VB_PSLLQI128,
    TAPE_VB_PSRLQI128,
    TAPE_VB_INSERT128I256,
    TAPE_VB_UCMPB512_MASK,
    TAPE_VB_VPERMI2VARQI512,
    TAPE_VB_SELECTB_512,
    TAPE_VB_LOADDQUQI512_MASK,
    TAPE_VB_BZHI_SI,
    TAPE_VB_BZHI_DI,
    TAPE_VB_XGETBV,
    TAPE_VB_TZCNT_U32,
    TAPE_VB_TZCNT_U64,
    TAPE_VB_KMOVQ,
    TAPE_VB_KORTESTZDI,
    TAPE_VB_COUNT
} TapeVectorBuiltin;

static const char* const tape_vector_builtin_names[TAPE_VB_COUNT] = {
    [TAPE_VB_SHUFFLEVECTOR] = "__builtin_shufflevector",
    [TAPE_VB_NONDETERMINISTIC] = "__builtin_nondeterministic_value",
    [TAPE_VB_PMOVMSKB128] = "__builtin_ia32_pmovmskb128",
    [TAPE_VB_PMOVMSKB256] = "__builtin_ia32_pmovmskb256",
    [TAPE_VB_PTESTZ256] = "__builtin_ia32_ptestz256",
    [TAPE_VB_PSHUFD] = "__builtin_ia32_pshufd",
    [TAPE_VB_PALIGNR128] = "__builtin_ia32_palignr128",
    [TAPE_VB_SHA1RNDS4] = "__builtin_ia32_sha1rnds4",
    [TAPE_VB_SHA1MSG1] = "__builtin_ia32_sha1msg1",
    [TAPE_VB_SHA1MSG2] = "__builtin_ia32_sha1msg2",
    [TAPE_VB_SHA1NEXTE] = "__builtin_ia32_sha1nexte",
    [TAPE_VB_SHA256MSG1] = "__builtin_ia32_sha256msg1",
    [TAPE_VB_SHA256MSG2] = "__builtin_ia32_sha256msg2",
    [TAPE_VB_SHA256RNDS2] = "__builtin_ia32_sha256rnds2",
    [TAPE_VB_PSHUFB128] = "__builtin_ia32_pshufb128",
    [TAPE_VB_PMULUDQ128] = "__builtin_ia32_pmuludq128",
    [TAPE_VB_PSLLQI128] = "__builtin_ia32_psllqi128",
    [TAPE_VB_PSRLQI128] = "__builtin_ia32_psrlqi128",
    [TAPE_VB_INSERT128I256] = "__builtin_ia32_insert128i256",
    [TAPE_VB_UCMPB512_MASK] = "__builtin_ia32_ucmpb512_mask",
    [TAPE_VB_VPERMI2VARQI512] = "__builtin_ia32_vpermi2varqi512",
    [TAPE_VB_SELECTB_512] = "__builtin_ia32_selectb_512",
    [TAPE_VB_LOADDQUQI512_MASK] = "__builtin_ia32_loaddquqi512_mask",
    [TAPE_VB_BZHI_SI] = "__builtin_ia32_bzhi_si",
    [TAPE_VB_BZHI_DI] = "__builtin_ia32_bzhi_di",
    [TAPE_VB_XGETBV] = "__builtin_ia32_xgetbv",
    [TAPE_VB_TZCNT_U32] = "__builtin_ia32_tzcnt_u32",
    [TAPE_VB_TZCNT_U64] = "__builtin_ia32_tzcnt_u64",
    [TAPE_VB_KMOVQ] = "__builtin_ia32_kmovq",
    [TAPE_VB_KORTESTZDI] = "__builtin_ia32_kortestzdi",
};

// The features each builtin needs, clang's (its Builtins table's, clang_builtin_metadata_23_1_1.inc): a function
// without them calling it is clang's error (#3820, err_builtin_needs_feature).
static const uint16_t tape_vector_builtin_needs[TAPE_VB_COUNT] = {
    [TAPE_VB_PMOVMSKB128] = BUSTER_C_TAPE_FEATURE_SSE2,
    [TAPE_VB_PMOVMSKB256] = BUSTER_C_TAPE_FEATURE_AVX2,
    [TAPE_VB_PTESTZ256] = BUSTER_C_TAPE_FEATURE_AVX,
    [TAPE_VB_PSHUFD] = BUSTER_C_TAPE_FEATURE_SSE2,
    [TAPE_VB_PALIGNR128] = BUSTER_C_TAPE_FEATURE_SSSE3,
    [TAPE_VB_SHA1RNDS4] = BUSTER_C_TAPE_FEATURE_SHA,
    [TAPE_VB_SHA1MSG1] = BUSTER_C_TAPE_FEATURE_SHA,
    [TAPE_VB_SHA1MSG2] = BUSTER_C_TAPE_FEATURE_SHA,
    [TAPE_VB_SHA1NEXTE] = BUSTER_C_TAPE_FEATURE_SHA,
    [TAPE_VB_SHA256MSG1] = BUSTER_C_TAPE_FEATURE_SHA,
    [TAPE_VB_SHA256MSG2] = BUSTER_C_TAPE_FEATURE_SHA,
    [TAPE_VB_SHA256RNDS2] = BUSTER_C_TAPE_FEATURE_SHA,
    [TAPE_VB_PSHUFB128] = BUSTER_C_TAPE_FEATURE_SSSE3,
    [TAPE_VB_PMULUDQ128] = BUSTER_C_TAPE_FEATURE_SSE2,
    [TAPE_VB_PSLLQI128] = BUSTER_C_TAPE_FEATURE_SSE2,
    [TAPE_VB_PSRLQI128] = BUSTER_C_TAPE_FEATURE_SSE2,
    [TAPE_VB_INSERT128I256] = BUSTER_C_TAPE_FEATURE_AVX2,
    [TAPE_VB_UCMPB512_MASK] = BUSTER_C_TAPE_FEATURE_AVX512BW,
    [TAPE_VB_VPERMI2VARQI512] = BUSTER_C_TAPE_FEATURE_AVX512VBMI,
    [TAPE_VB_SELECTB_512] = BUSTER_C_TAPE_FEATURE_AVX512BW,
    [TAPE_VB_LOADDQUQI512_MASK] = BUSTER_C_TAPE_FEATURE_AVX512BW,
    [TAPE_VB_BZHI_SI] = BUSTER_C_TAPE_FEATURE_BMI2,
    [TAPE_VB_BZHI_DI] = BUSTER_C_TAPE_FEATURE_BMI2,
    [TAPE_VB_XGETBV] = BUSTER_C_TAPE_FEATURE_XSAVE,
    [TAPE_VB_KMOVQ] = BUSTER_C_TAPE_FEATURE_AVX512BW,
    [TAPE_VB_KORTESTZDI] = BUSTER_C_TAPE_FEATURE_AVX512BW,
};

// What a vector of `type` passed or returned needs of both functions (#3820): past 16 bytes AVX, past 32 AVX512F, as
// clang's AVX calling-convention check has it (an error where one function lacks it, -Wpsabi where both do).
static uint32_t tape_cc_vector_convention(const TapeCC* cc, uint32_t type)
{
    const uint32_t bytes = tape_cc_is_vector(cc, type) ? tape_cc_size(cc, type) : 0u;
    return bytes > 32u ? BUSTER_C_TAPE_FEATURE_AVX512F : (bytes > 16u ? BUSTER_C_TAPE_FEATURE_AVX : 0u);
}

// Whether a function whose target string is `callee` (its index from 1, 0: none) holds only features one whose string
// is `caller` holds (#3820): the driver's answer, kept by the two strings.
static __attribute__((noinline, cold)) bool tape_cc_target_covers(TapeCC* cc, uint32_t caller, uint32_t callee)
{
    const uint32_t slot = (caller * 31u + callee) % BUSTER_TAPE_TARGET_CACHE;
    bool covers = false;
    if (cc->target_pair_answers[slot] != 0 && cc->target_pair_callers[slot] == caller && cc->target_pair_callees[slot] == callee)
    {
        covers = cc->target_pair_answers[slot] == 2u;
    }
    else if (cc->request->target_covers != NULL)
    {
        const TapeString* const caller_string = cc->tape->strings + (caller != 0 ? caller - 1u : 0u);
        const TapeString* const callee_string = cc->tape->strings + (callee != 0 ? callee - 1u : 0u);
        covers = cc->request->target_covers(cc->request->feature_context,
                                            caller != 0 ? (const uint8_t*)cc->tape->string_bytes + caller_string->offset : NULL, caller != 0 ? caller_string->length : 0u,
                                            callee != 0 ? (const uint8_t*)cc->tape->string_bytes + callee_string->offset : NULL, callee != 0 ? callee_string->length : 0u);
        cc->target_pair_callers[slot] = caller;
        cc->target_pair_callees[slot] = callee;
        cc->target_pair_answers[slot] = covers ? 2u : 1u;
    }
    return covers;
}

// A direct call in a unit with a target attribute (#3820): clang's check of target features, where either function has
// one, looks at an always_inline callee's call, or any in a flatten function, and refuses one whose callee's features
// hold one its caller's lack; and its AVX calling-convention check looks at each vector past 16 bytes it passes or
// returns. A callee's features within the unit's and a caller's that hold them are a callee's its caller holds, without
// the driver's answer.
static __attribute__((noinline, cold)) void tape_cc_target_call(TapeCC* cc, uint32_t sym, const TapeValue* args, uint32_t argc, const uint32_t* params, uint32_t param_count, uint32_t result_type)
{
    const uint64_t callee = cc->sym_targets[sym];
    const uint64_t caller = cc->function_target;
    if (((callee | caller) & BUSTER_TAPE_TARGET_ATTRIBUTE) != 0)
    {
        const uint32_t unit = tape_cc_target_unit(cc);
        const uint32_t callee_features = (callee & BUSTER_TAPE_TARGET_ATTRIBUTE) != 0 ? (uint32_t)(callee & BUSTER_TAPE_TARGET_FEATURES) : unit;
        const uint32_t caller_features = (caller & BUSTER_TAPE_TARGET_ATTRIBUTE) != 0 ? (uint32_t)(caller & BUSTER_TAPE_TARGET_FEATURES) : unit;
        const bool inlined = ((callee & BUSTER_TAPE_TARGET_ALWAYS_INLINE) | (caller & BUSTER_TAPE_TARGET_FLATTEN)) != 0;
        const bool plain = (callee_features & BUSTER_C_TAPE_FEATURE_WITHIN_UNIT) != 0 && (caller_features & BUSTER_C_TAPE_FEATURE_HOLDS_UNIT) != 0;
        uint32_t needs = tape_cc_vector_convention(cc, result_type);
        for (uint32_t i = 0; i < argc; i += 1)
        {
            needs |= tape_cc_vector_convention(cc, i < param_count ? params[i] : args[i].type);
        }
        if (inlined && !plain && !tape_cc_target_covers(cc, (uint32_t)(caller >> 32), (uint32_t)(callee >> 32)))
        {
            tape_cc_bail(cc, "an always_inline function's call, or a flatten function's, whose callee's target features are past its caller's");
        }
        else if ((needs & ~(callee_features & caller_features)) != 0)
        {
            tape_cc_bail(cc, "a vector past 16 bytes passed or returned where a function's target features lack its convention's (-Wpsabi)");
        }
    }
}

// The vector builtins' names bound, once a unit has the intrinsic headers (tape_cc_defer): a unit without them interns
// none. Their TapeBuiltin is TAPE_BUILTIN_VECTOR + their TapeVectorBuiltin.
static __attribute__((noinline, cold)) void tape_cc_vector_builtins_bind(TapeCC* cc)
{
    for (uint32_t i = 0; i < TAPE_VB_COUNT; i += 1)
    {
        const uint32_t id = cc->vector_ids != NULL && cc->vector_ids[i] != 0 ? cc->vector_ids[i] : tape_intern(cc->tape->names, tape_vector_builtin_names[i], (uint32_t)strlen(tape_vector_builtin_names[i]));
        if (id == 0 || id >= cc->ident_capacity)
        {
            tape_cc_bail(cc, "the identifier table is full");
        }
        else if (cc->bindings[id].kind == TAPE_VALUE_NONE)
        {
            cc->bindings[id] = (TapeValue){ .type = BUSTER_TAPE_T_UNSUPPORTED, .kind = TAPE_VALUE_BUILTIN, .imm = TAPE_BUILTIN_VECTOR + i };
        }
    }
}

// A vector argument's size, or 0 (with the path left) where it isn't a vector of `bytes` (any size for 0).
static uint32_t tape_cc_vector_arg(TapeCC* cc, TapeValue* v, uint32_t bytes)
{
    uint32_t size = 0;
    (void)tape_cc_decay(cc, v);
    if (tape_cc_is_vector(cc, v->type) && (bytes == 0u || tape_cc_size(cc, v->type) == bytes))
    {
        size = tape_cc_size(cc, v->type);
    }
    else
    {
        tape_cc_bail(cc, "a vector builtin's argument that isn't a vector of its size");
    }
    return size;
}

// An integer argument in a general register of its own, as `to`.
static uint32_t tape_cc_vector_gp_arg(TapeCC* cc, TapeValue* v, uint32_t to)
{
    const uint32_t cls = tape_cc_decay(cc, v);
    uint32_t reg = 0;
    if (v->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, v);
    }
    if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
    {
        tape_cc_bail(cc, "a vector builtin's argument that isn't an integer");
    }
    else
    {
        tape_cc_arith_reg(cc, v, cls == TAPE_CLASS_PTR ? TAPE_CLASS_U64 : cls, to);
        reg = v->reg;
    }
    return reg;
}

// An opmask argument in k`k`: none needed (false) where it is a constant of all ones.
static bool tape_cc_vector_mask_arg(TapeCC* cc, TapeValue* v, uint32_t k)
{
    bool masked = true;
    if (v->kind == TAPE_VALUE_IMM && v->imm == -1)
    {
        masked = false;
    }
    else
    {
        const uint32_t reg = tape_cc_vector_gp_arg(cc, v, TAPE_CLASS_U64);
        // kmovq k, r64: VEX.L0.F2.0F.W1 92 /r.
        tape_v_emit(cc, TAPE_V_OP(1, 3, 1, 0x92), TAPE_V_VEX, 16, k, 0, reg, 0, false, TAPE_V_NO_IMM);
        cc->gp_free |= (1u << reg) & BUSTER_TAPE_GP_TEMPS;
    }
    v->kind = TAPE_VALUE_VOID;
    return masked;
}

// xmm0 for an instruction that reads it: whatever value holds it moves to a slot.
static void tape_cc_vector_take_xmm0(TapeCC* cc)
{
    if ((cc->xmm_free & 1u) == 0)
    {
        for (TapeValue* v = cc->values; v <= cc->vtop; v += 1)
        {
            if (v->kind == TAPE_VALUE_XMM && v->reg == 0)
            {
                tape_cc_spill_xmm_value(cc, v);
            }
        }
    }
    cc->xmm_free &= ~1u;
}

// The four 32-bit lanes of a register in immediate order. 0xe4 selects 0,1,2,3.
static void tape_v_permute_words(TapeCC* cc, uint32_t reg, uint32_t lanes)
{
    if (lanes != 0xe4)
    {
        tape_v_emit(cc, TAPE_V_OP(1, 1, 0, 0x70), TAPE_V_LEGACY, 16, reg, 0, reg, 0, false, (int32_t)lanes);
    }
}

// Any four defined 32-bit lanes take at most two SSE2 shuffles. These move integer and floating-point bits alike.
static bool tape_cc_shuffle4x32(TapeCC* cc, TapeValue* args, uint32_t type, TapeValue* result)
{
    uint32_t positions[2][4]; // each input's selected result positions, in order
    uint32_t counts[2] = { 0, 0 };
    uint32_t lane[4];
    uint32_t sources = 0;
    uint32_t lanes = 0;
    bool defined = true;
    for (uint32_t k = 0; k < 4 && defined; k += 1)
    {
        const TapeValue* const index = &args[2 + k];
        defined = index->kind == TAPE_VALUE_IMM && (uint64_t)index->imm < 8;
        if (defined)
        {
            const uint32_t input = (uint32_t)index->imm >> 2;
            positions[input][counts[input]++] = k;
            lane[k] = (uint32_t)index->imm & 3u;
            sources |= input << k;
            lanes |= lane[k] << (2u * k);
        }
    }
    if (defined)
    {
        const uint32_t first = sources & 1u;
        const uint32_t second = first ^ 1u;
        uint32_t reg = tape_v_to_reg(cc, &args[first], 16);
        if (counts[first] == 4)
        {
            tape_cc_release(cc, &args[second]);
            args[second].kind = TAPE_VALUE_VOID;
            tape_v_permute_words(cc, reg, lanes);
        }
        else
        {
            uint32_t other = tape_v_to_reg(cc, &args[second], 16);
            // UNPCKLPS and UNPCKHPS alternate sources, taking lanes 0,0,1,1 and 2,2,3,3 respectively.
            if ((sources == 5 || sources == 10) && (lanes == 0x50 || lanes == 0xfa))
            {
                tape_v_op(cc, TAPE_V_OP(1, 0, 0, lanes == 0x50 ? 0x14u : 0x15u), 16, reg, other, TAPE_V_NO_IMM);
            }
            else if (counts[first] == 2)
            {
                // SHUFPS puts the first input's two selections in the low half and the other's in the high half.
                // When the result interleaves them, PSHUFD puts those four selections back in result order.
                const uint32_t a = positions[first][0];
                const uint32_t b = positions[first][1];
                const uint32_t c = positions[second][0];
                const uint32_t d = positions[second][1];
                const uint32_t gather = lane[a] | (lane[b] << 2) | (lane[c] << 4) | (lane[d] << 6);
                tape_v_op(cc, TAPE_V_OP(1, 0, 0, 0xc6), 16, reg, other, (int32_t)gather);
                tape_v_permute_words(cc, reg, (1u << (2u * b)) | (2u << (2u * c)) | (3u << (2u * d)));
            }
            else
            {
                // The lone selection and its neighbor go in slots 0 and 2 of a scratch register. The other output
                // pair comes straight from the three-selection input, which the first SHUFPS leaves intact.
                const bool lone_first = counts[first] == 1;
                const uint32_t lone = positions[lone_first ? first : second][0];
                const uint32_t scratch = lone_first ? reg : other;
                const uint32_t common = lone_first ? other : reg;
                tape_v_op(cc, TAPE_V_OP(1, 0, 0, 0xc6), 16, scratch, common, (int32_t)(lane[lone] | (lane[lone ^ 1u] << 4)));
                const uint32_t shift = (lone & 2u) * 2u;
                const uint32_t pair = (lone & 1u) == 0 ? 8u : 2u;
                const uint32_t combine = (lanes & ~(15u << shift)) | (pair << shift);
                reg = lone < 2 ? scratch : common;
                other = lone < 2 ? common : scratch;
                tape_v_op(cc, TAPE_V_OP(1, 0, 0, 0xc6), 16, reg, other, (int32_t)combine);
            }
            cc->xmm_free |= 1u << other;
        }
        tape_v_result(cc, result, type, reg, 16);
    }
    return defined;
}

// A __builtin_shufflevector selector, as clang takes it: an integer constant of a signed type from -1 (a don't-care
// lane) to 2n - 1, or of an unsigned type from 0 to 2n - 1 (a negative bit pattern there is a huge value). A float,
// a bool and any other value leave the path, so the full pipeline diagnoses them.
static bool tape_cc_shuffle_selector(const TapeCC* cc, const TapeValue* index, uint32_t n)
{
    const uint32_t cls = tape_cc_class(cc, index->type);
    const bool integer = index->kind == TAPE_VALUE_IMM && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) && cls != TAPE_CLASS_BOOL;
    const int64_t least = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) ? -1 : 0;
    return integer && index->imm >= least && index->imm < (int64_t)(2u * n);
}

// __builtin_shufflevector(a, b, indices...): a packed shuffle where the selector fits, otherwise individual elements.
static TapeValue tape_cc_vector_shuffle(TapeCC* cc, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    const uint32_t bytes = argc >= 3u ? tape_cc_vector_arg(cc, args, 0) : 0u;
    if (bytes == 0u || tape_cc_vector_arg(cc, args + 1, bytes) == 0u)
    {
        tape_cc_bail(cc, "__builtin_shufflevector of operands the path doesn't take");
        return result;
    }
    const uint32_t element = tape_cc_vector_element(cc, args[0].type);
    if (tape_cc_vector_element(cc, args[1].type) >> BUSTER_TAPE_TYPE_SHIFT != element >> BUSTER_TAPE_TYPE_SHIFT)
    {
        tape_cc_bail(cc, "__builtin_shufflevector of operands with different element types");
        return result;
    }
    const uint32_t size = tape_cc_size(cc, element);
    const uint32_t n = bytes / size;
    const uint32_t count = argc - 2u;
    const uint32_t type = tape_cc_vector_type(cc, element >> BUSTER_TAPE_TYPE_SHIFT << BUSTER_TAPE_TYPE_SHIFT, count);
    if (cc->bail != NULL)
    {
        return result;
    }
    for (uint32_t k = 0; k < count; k += 1)
    {
        if (!tape_cc_shuffle_selector(cc, args + 2u + k, n))
        {
            tape_cc_bail(cc, "__builtin_shufflevector with a selector that isn't an integer constant in range or -1");
            return result;
        }
    }
    if (bytes == 16 && size == 4 && count == 4 && tape_cc_shuffle4x32(cc, args, type, &result))
    {
        return result;
    }
    const int32_t slot = tape_cc_temp_slot(cc, count * size, 16);
    TapeValue target = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    tape_cc_zero(cc, &target, count * size);
    tape_cc_ready(cc, args);
    tape_cc_ready(cc, args + 1);
    static const uint16_t loads[9] = { 0, 0xb6 | BUSTER_TAPE_X_0F, 0xb7 | BUSTER_TAPE_X_0F, 0, 0x8b, 0, 0, 0, 0x8b | BUSTER_TAPE_X_W };
    static const uint16_t stores[9] = { 0, 0x88 | BUSTER_TAPE_X_BYTE, 0x89 | BUSTER_TAPE_X_66, 0, 0x89, 0, 0, 0, 0x89 | BUSTER_TAPE_X_W };
    for (uint32_t k = 0; k < count; k += 1)
    {
        const TapeValue* const index = args + 2u + k;
        if (index->imm >= 0)
        {
            TapeValue from = args[index->imm < (int64_t)n ? 0 : 1];
            from.disp += (int32_t)(((uint32_t)index->imm % n) * size);
            TapeValue to = target;
            to.disp += (int32_t)(k * size);
            tape_x_rm(cc, loads[size], TAPE_R11, &from, 0);
            tape_x_rm(cc, stores[size], TAPE_R11, &to, 0);
        }
    }
    tape_cc_release(cc, args);
    tape_cc_release(cc, args + 1);
    args[0].kind = TAPE_VALUE_VOID;
    args[1].kind = TAPE_VALUE_VOID;
    return target;
}

// The ia32 builtins of RAD Debugger's intrinsics and __builtin_shufflevector: each consumes `args` and gives its result.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_vector(TapeCC* cc, uint32_t builtin, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    BUSTER_TAPE_TARGET_NEEDS(cc, tape_vector_builtin_needs[builtin]);
    switch (builtin)
    {
        case TAPE_VB_SHUFFLEVECTOR:
            result = tape_cc_vector_shuffle(cc, args, argc);
            break;
        case TAPE_VB_NONDETERMINISTIC:
            // Any value of the operand's type: the operand's own.
            if (argc != 1u)
            {
                tape_cc_bail(cc, "__builtin_nondeterministic_value without its argument");
            }
            else
            {
                (void)tape_cc_decay(cc, args);
                result = args[0];
                args[0].kind = TAPE_VALUE_VOID;
            }
            break;
        case TAPE_VB_PMOVMSKB128:
        case TAPE_VB_PMOVMSKB256:
        {
            const uint32_t bytes = builtin == TAPE_VB_PMOVMSKB128 ? 16u : 32u;
            if (argc == 1u && tape_cc_vector_arg(cc, args, bytes) != 0u)
            {
                const uint32_t v = tape_v_to_reg(cc, args, bytes);
                const uint32_t reg = tape_cc_gp_alloc(cc);
                tape_v_emit(cc, TAPE_V_OP(1, 1, 0, 0xd7), tape_v_encoding(bytes), bytes, reg, 0, v, 0, false, TAPE_V_NO_IMM);
                cc->xmm_free |= 1u << v;
                result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
            }
            break;
        }
        case TAPE_VB_PTESTZ256:
        {
            if (argc == 2u && tape_cc_vector_arg(cc, args, 32) != 0u && tape_cc_vector_arg(cc, args + 1, 32) != 0u)
            {
                const uint32_t a = tape_v_to_reg(cc, args, 32);
                const uint32_t b = tape_v_to_reg(cc, args + 1, 32);
                // vptest ymm, ymm; sete; movzx.
                tape_v_emit(cc, TAPE_V_OP(2, 1, 0, 0x17), TAPE_V_VEX, 32, a, 0, b, 0, false, TAPE_V_NO_IMM);
                cc->xmm_free |= (1u << a) | (1u << b);
                const uint32_t reg = tape_cc_gp_alloc(cc);
                tape_x_rr(cc, 0x94 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, 0, reg);
                tape_x_rr(cc, 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, reg, reg);
                result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
            }
            break;
        }
        case TAPE_VB_PSHUFD:
        case TAPE_VB_PSLLQI128:
        case TAPE_VB_PSRLQI128:
        {
            // An operation of one vector and a count: pshufd's an immediate, a shift's an immediate or a register.
            if (argc == 2u && tape_cc_vector_arg(cc, args, 16) != 0u)
            {
                const uint32_t type = args[0].type;
                const uint32_t v = tape_v_to_reg(cc, args, 16);
                const uint32_t count_class = tape_cc_decay(cc, args + 1);
                if (builtin == TAPE_VB_PSHUFD)
                {
                    if (args[1].kind != TAPE_VALUE_IMM)
                    {
                        tape_cc_bail(cc, "pshufd with an order that isn't a constant");
                    }
                    tape_v_emit(cc, TAPE_V_OP(1, 1, 0, 0x70), TAPE_V_LEGACY, 16, v, 0, v, 0, false, (int32_t)(args[1].imm & 0xff));
                }
                else if (args[1].kind == TAPE_VALUE_IMM)
                {
                    // psllq or psrlq xmm, imm8 (66 0F 73 /6 or /2); a count past 63 makes zero, as clang's does.
                    const int64_t count = args[1].imm;
                    if (count < 0 || count > 63)
                    {
                        tape_v_op(cc, TAPE_V_OP(1, 1, 0, 0xef), 16, v, v, TAPE_V_NO_IMM);
                    }
                    else
                    {
                        tape_v_emit(cc, TAPE_V_OP(1, 1, 0, 0x73), TAPE_V_LEGACY, 16, builtin == TAPE_VB_PSLLQI128 ? 6u : 2u, 0, v, 0, false, (int32_t)count);
                    }
                }
                else
                {
                    // The count to a vector register's low quadword (movq xmm, r64), then psllq or psrlq by it.
                    const uint32_t reg = tape_cc_vector_gp_arg(cc, args + 1, tape_class_in(count_class, BUSTER_TAPE_CLASSES_SIGNED) ? TAPE_CLASS_I64 : TAPE_CLASS_U64);
                    const uint32_t c = tape_cc_xmm_alloc(cc);
                    tape_v_emit(cc, TAPE_V_OP(1, 1, 1, 0x6e), TAPE_V_LEGACY, 16, c, 0, reg, 0, false, TAPE_V_NO_IMM);
                    cc->gp_free |= (1u << reg) & BUSTER_TAPE_GP_TEMPS;
                    tape_v_op(cc, TAPE_V_OP(1, 1, 0, builtin == TAPE_VB_PSLLQI128 ? 0xf3 : 0xd3), 16, v, c, TAPE_V_NO_IMM);
                    cc->xmm_free |= 1u << c;
                }
                args[1].kind = TAPE_VALUE_VOID;
                tape_v_result(cc, &result, type, v, 16);
            }
            break;
        }
        case TAPE_VB_PALIGNR128:
        case TAPE_VB_SHA1RNDS4:
        case TAPE_VB_SHA1MSG1:
        case TAPE_VB_SHA1MSG2:
        case TAPE_VB_SHA1NEXTE:
        case TAPE_VB_SHA256MSG1:
        case TAPE_VB_SHA256MSG2:
        case TAPE_VB_SHA256RNDS2:
        case TAPE_VB_PSHUFB128:
        case TAPE_VB_PMULUDQ128:
        {
            // Two 16-byte vectors, the first the destination; an immediate third (palignr, sha1rnds4) or a third
            // vector in xmm0 (sha256rnds2).
            static const uint32_t ops[TAPE_VB_COUNT] = {
                [TAPE_VB_PALIGNR128] = TAPE_V_OP(3, 1, 0, 0x0f),
                [TAPE_VB_SHA1RNDS4] = TAPE_V_OP(3, 0, 0, 0xcc),
                [TAPE_VB_SHA1MSG1] = TAPE_V_OP(2, 0, 0, 0xc9),
                [TAPE_VB_SHA1MSG2] = TAPE_V_OP(2, 0, 0, 0xca),
                [TAPE_VB_SHA1NEXTE] = TAPE_V_OP(2, 0, 0, 0xc8),
                [TAPE_VB_SHA256MSG1] = TAPE_V_OP(2, 0, 0, 0xcc),
                [TAPE_VB_SHA256MSG2] = TAPE_V_OP(2, 0, 0, 0xcd),
                [TAPE_VB_SHA256RNDS2] = TAPE_V_OP(2, 0, 0, 0xcb),
                [TAPE_VB_PSHUFB128] = TAPE_V_OP(2, 1, 0, 0x00),
                [TAPE_VB_PMULUDQ128] = TAPE_V_OP(1, 1, 0, 0xf4),
            };
            const bool immediate = builtin == TAPE_VB_PALIGNR128 || builtin == TAPE_VB_SHA1RNDS4;
            const bool third = builtin == TAPE_VB_SHA256RNDS2;
            const uint32_t wanted = immediate || third ? 3u : 2u;
            if (argc == wanted && tape_cc_vector_arg(cc, args, 16) != 0u && tape_cc_vector_arg(cc, args + 1, 16) != 0u && (!third || tape_cc_vector_arg(cc, args + 2, 16) != 0u))
            {
                const uint32_t type = args[0].type;
                if (immediate && args[2].kind != TAPE_VALUE_IMM)
                {
                    tape_cc_bail(cc, "a vector builtin whose immediate isn't a constant");
                }
                if (third)
                {
                    tape_cc_vector_take_xmm0(cc);
                    tape_v_move(cc, 0, 16, false, args + 2);
                    tape_cc_release(cc, args + 2);
                    args[2].kind = TAPE_VALUE_VOID;
                }
                const uint32_t a = tape_v_to_reg(cc, args, 16);
                const uint32_t b = tape_v_to_reg(cc, args + 1, 16);
                tape_v_emit(cc, ops[builtin], TAPE_V_LEGACY, 16, a, 0, b, 0, false, immediate ? (int32_t)(args[2].imm & 0xff) : TAPE_V_NO_IMM);
                cc->xmm_free |= (1u << b) | (third ? 1u : 0u);
                if (immediate)
                {
                    args[2].kind = TAPE_VALUE_VOID;
                }
                tape_v_result(cc, &result, type, a, 16);
            }
            break;
        }
        case TAPE_VB_INSERT128I256:
        {
            // vinserti128 ymm, ymm, xmm, imm8.
            if (argc == 3u && tape_cc_vector_arg(cc, args, 32) != 0u && tape_cc_vector_arg(cc, args + 1, 16) != 0u && args[2].kind == TAPE_VALUE_IMM)
            {
                const uint32_t type = args[0].type;
                const uint32_t a = tape_v_to_reg(cc, args, 32);
                const uint32_t b = tape_v_to_reg(cc, args + 1, 16);
                tape_v_emit(cc, TAPE_V_OP(3, 1, 0, 0x38), TAPE_V_VEX, 32, a, a, b, 0, false, (int32_t)(args[2].imm & 1));
                cc->xmm_free |= 1u << b;
                args[2].kind = TAPE_VALUE_VOID;
                tape_v_result(cc, &result, type, a, 32);
            }
            else
            {
                tape_cc_bail(cc, "vinserti128 with operands the path doesn't take");
            }
            break;
        }
        case TAPE_VB_UCMPB512_MASK:
        {
            // vpcmpub k1 {k2}, zmm, zmm, imm8; the mask to a general register (kmovq r64, k1).
            if (argc == 4u && tape_cc_vector_arg(cc, args, 64) != 0u && tape_cc_vector_arg(cc, args + 1, 64) != 0u && args[2].kind == TAPE_VALUE_IMM)
            {
                const uint32_t predicate = (uint32_t)args[2].imm & 7u;
                const bool masked = tape_cc_vector_mask_arg(cc, args + 3, 2);
                const uint32_t a = tape_v_to_reg(cc, args, 64);
                const uint32_t b = tape_v_to_reg(cc, args + 1, 64);
                tape_v_emit(cc, TAPE_V_OP(3, 1, 0, 0x3e), TAPE_V_EVEX, 64, 1, a, b, masked ? 2u : 0u, false, (int32_t)predicate);
                cc->xmm_free |= (1u << a) | (1u << b);
                const uint32_t reg = tape_cc_gp_alloc(cc);
                tape_v_emit(cc, TAPE_V_OP(1, 3, 1, 0x93), TAPE_V_VEX, 16, reg, 0, 1, 0, false, TAPE_V_NO_IMM);
                args[2].kind = TAPE_VALUE_VOID;
                result = (TapeValue){ .type = BUSTER_TAPE_T_ULLONG, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
            }
            else
            {
                tape_cc_bail(cc, "vpcmpub with operands the path doesn't take");
            }
            break;
        }
        case TAPE_VB_VPERMI2VARQI512:
        {
            // vpermi2b zmm_index, zmm_a, zmm_b: the index register becomes the result.
            if (argc == 3u && tape_cc_vector_arg(cc, args, 64) != 0u && tape_cc_vector_arg(cc, args + 1, 64) != 0u && tape_cc_vector_arg(cc, args + 2, 64) != 0u)
            {
                const uint32_t type = args[0].type;
                const uint32_t a = tape_v_to_reg(cc, args, 64);
                const uint32_t index = tape_v_to_reg(cc, args + 1, 64);
                const uint32_t b = tape_v_to_reg(cc, args + 2, 64);
                tape_v_emit(cc, TAPE_V_OP(2, 1, 0, 0x75), TAPE_V_EVEX, 64, index, a, b, 0, false, TAPE_V_NO_IMM);
                cc->xmm_free |= (1u << a) | (1u << b);
                tape_v_result(cc, &result, type, index, 64);
            }
            break;
        }
        case TAPE_VB_SELECTB_512:
        {
            // mask ? x : y by bytes: vpblendmb zmm {k1}, zmm_y, zmm_x.
            if (argc == 3u && tape_cc_vector_arg(cc, args + 1, 64) != 0u && tape_cc_vector_arg(cc, args + 2, 64) != 0u)
            {
                const uint32_t type = args[1].type;
                const bool masked = tape_cc_vector_mask_arg(cc, args, 1);
                const uint32_t x = tape_v_to_reg(cc, args + 1, 64);
                const uint32_t y = tape_v_to_reg(cc, args + 2, 64);
                if (masked)
                {
                    tape_v_emit(cc, TAPE_V_OP(2, 1, 0, 0x66), TAPE_V_EVEX, 64, x, y, x, 1, false, TAPE_V_NO_IMM);
                }
                cc->xmm_free |= 1u << y;
                tape_v_result(cc, &result, type, x, 64);
            }
            break;
        }
        case TAPE_VB_LOADDQUQI512_MASK:
        {
            // The source vector, then vmovdqu8 zmm {k1}, [p] over it.
            if (argc == 3u && tape_cc_decay(cc, args) == TAPE_CLASS_PTR && tape_cc_vector_arg(cc, args + 1, 64) != 0u)
            {
                const uint32_t type = args[1].type;
                const bool masked = tape_cc_vector_mask_arg(cc, args + 2, 1);
                const uint32_t v = tape_v_to_reg(cc, args + 1, 64);
                const uint32_t pointer = tape_cc_vector_gp_arg(cc, args, TAPE_CLASS_U64);
                tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, pointer);
                cc->gp_free |= (1u << pointer) & BUSTER_TAPE_GP_TEMPS;
                args[0].kind = TAPE_VALUE_VOID;
                tape_v_emit(cc, TAPE_V_OP(1, 3, 0, 0x6f), TAPE_V_EVEX, 64, v, 0, TAPE_V_MEM_R11, masked ? 1u : 0u, false, TAPE_V_NO_IMM);
                tape_v_result(cc, &result, type, v, 64);
            }
            else
            {
                tape_cc_bail(cc, "a masked load with operands the path doesn't take");
            }
            break;
        }
        case TAPE_VB_BZHI_SI:
        case TAPE_VB_BZHI_DI:
        {
            // bzhi r, r/m, r (VEX.LZ.0F38 F5 /r): the value's bits from the index on cleared.
            const bool wide = builtin == TAPE_VB_BZHI_DI;
            if (argc == 2u)
            {
                const uint32_t value = tape_cc_vector_gp_arg(cc, args, wide ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
                const uint32_t index = tape_cc_vector_gp_arg(cc, args + 1, wide ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
                tape_v_emit(cc, TAPE_V_OP(2, 0, wide ? 1u : 0u, 0xf5), TAPE_V_VEX, 16, value, index, value, 0, false, TAPE_V_NO_IMM);
                cc->gp_free |= (1u << index) & BUSTER_TAPE_GP_TEMPS;
                args[1].kind = TAPE_VALUE_VOID;
                result = (TapeValue){ .type = wide ? BUSTER_TAPE_T_ULLONG : BUSTER_TAPE_T_UINT, .kind = TAPE_VALUE_REG, .reg = (uint8_t)value };
                args[0].kind = TAPE_VALUE_VOID;
            }
            break;
        }
        case TAPE_VB_XGETBV:
        {
            // xgetbv reads ecx and writes edx:eax.
            if (argc == 1u)
            {
                tape_cc_gp_evict(cc, TAPE_RCX);
                tape_cc_gp_take(cc, TAPE_RCX);
                const uint32_t cls = tape_cc_decay(cc, args);
                if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
                {
                    tape_cc_bail(cc, "xgetbv of a value that isn't an integer");
                }
                else
                {
                    TapeValue copy = args[0];
                    tape_cc_ready(cc, &copy);
                    tape_cc_load_into(cc, &copy, cls, TAPE_CLASS_U32, TAPE_RCX);
                    tape_cc_release(cc, args);
                    args[0].kind = TAPE_VALUE_VOID;
                    tape_cc_gp_evict(cc, TAPE_RAX);
                    tape_cc_gp_take(cc, TAPE_RAX);
                    tape_cc_gp_evict(cc, TAPE_RDX);
                    tape_cc_gp_take(cc, TAPE_RDX);
                    tape_x_byte(cc, 0x0f);
                    tape_x_byte(cc, 0x01);
                    tape_x_byte(cc, 0xd0);
                    // rax |= rdx << 32.
                    tape_x_rr(cc, 0xc1 | BUSTER_TAPE_X_W, 4, TAPE_RDX);
                    tape_x_imm8(cc, 32);
                    tape_x_rr(cc, 0x0b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RDX);
                    cc->gp_free |= (1u << TAPE_RDX) | (1u << TAPE_RCX);
                    result = (TapeValue){ .type = BUSTER_TAPE_T_ULLONG, .kind = TAPE_VALUE_REG, .reg = TAPE_RAX };
                }
            }
            break;
        }
        case TAPE_VB_TZCNT_U32:
        case TAPE_VB_TZCNT_U64:
        {
            // tzcnt (F3 0F BC): the operand's width where it is zero, as clang's.
            const bool wide = builtin == TAPE_VB_TZCNT_U64;
            if (argc == 1u)
            {
                const uint32_t reg = tape_cc_vector_gp_arg(cc, args, wide ? TAPE_CLASS_U64 : TAPE_CLASS_U32);
                tape_x_rr(cc, 0xbc | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F3 | (wide ? BUSTER_TAPE_X_W : 0u), reg, reg);
                result = (TapeValue){ .type = wide ? BUSTER_TAPE_T_ULLONG : BUSTER_TAPE_T_UINT, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
                args[0].kind = TAPE_VALUE_VOID;
            }
            break;
        }
        case TAPE_VB_KMOVQ:
            // A 64-bit mask through an opmask register and back: the same bits.
            if (argc == 1u)
            {
                const uint32_t reg = tape_cc_vector_gp_arg(cc, args, TAPE_CLASS_U64);
                result = (TapeValue){ .type = BUSTER_TAPE_T_ULLONG, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
                args[0].kind = TAPE_VALUE_VOID;
            }
            break;
        case TAPE_VB_KORTESTZDI:
        {
            // Whether no bit is set in either mask: (a | b) == 0.
            if (argc == 2u)
            {
                const uint32_t a = tape_cc_vector_gp_arg(cc, args, TAPE_CLASS_U64);
                const uint32_t b = tape_cc_vector_gp_arg(cc, args + 1, TAPE_CLASS_U64);
                tape_x_rr(cc, 0x0b | BUSTER_TAPE_X_W, a, b);
                tape_x_rr(cc, 0x94 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, 0, a);
                tape_x_rr(cc, 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, a, a);
                cc->gp_free |= (1u << b) & BUSTER_TAPE_GP_TEMPS;
                args[1].kind = TAPE_VALUE_VOID;
                result = (TapeValue){ .type = BUSTER_TAPE_TYPE(TAPE_BASIC_UCHAR), .kind = TAPE_VALUE_REG, .reg = (uint8_t)a };
                args[0].kind = TAPE_VALUE_VOID;
            }
            break;
        }
        default:
            break;
    }
    if (result.kind == TAPE_VALUE_VOID && builtin != TAPE_VB_COUNT && cc->bail == NULL && builtin != TAPE_VB_NONDETERMINISTIC)
    {
        tape_cc_bail(cc, "a vector builtin with arguments the path doesn't take");
    }
    return result;
}

#endif
