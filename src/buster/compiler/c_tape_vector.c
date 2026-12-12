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

// How the System V convention passes and returns a record that holds a vector (#4252), as clang's X86_64ABIInfo
// classifies it: whole in one vector register, like the vector, where every member that takes room is a vector as
// large as the record, at its start (SSE then SSEUP: `struct { __m256i v; }`, a union of an __m512i and an __m512d,
// one of those in a record or an array of one); in memory where it is longer than 16 bytes otherwise. A record of 16
// bytes whose eightbytes meet another class (a union of an __m128i and four ints is two INTEGERs) the path leaves.
// (BUSTER_TAPE_VECTOR_RECORD_MEMORY, _OTHER, or the vector's bytes: c_tape_values.c.)
static __attribute__((noinline, cold)) uint32_t tape_cc_vector_record(const TapeCC* cc, uint32_t type)
{
    // An explicit stack of the records to look into (no recursion over the input's types).
    uint32_t stack[32];
    uint32_t depth = 0;
    const uint32_t size = tape_cc_size(cc, type);
    bool whole = size == 16u || size == 32u || size == 64u;
    bool found = false;
    stack[depth++] = type;
    while (depth != 0 && whole)
    {
        const TapeType* const record = cc->types + (stack[--depth] >> BUSTER_TAPE_TYPE_SHIFT);
        for (uint32_t m = 0; m < record->count && whole; m += 1)
        {
            uint32_t member = cc->members[record->first + m].type;
            const uint32_t offset = cc->members[record->first + m].offset;
            uint64_t count = 1;
            while (tape_cc_class(cc, member) == TAPE_CLASS_ARRAY)
            {
                count *= cc->types[member >> BUSTER_TAPE_TYPE_SHIFT].count;
                member = cc->types[member >> BUSTER_TAPE_TYPE_SHIFT].inner;
            }
            const uint32_t member_size = tape_cc_size(cc, member);
            if (count == 0 || member_size == 0)
            {
                // (A member of no bytes is no eightbyte's.)
            }
            else if (count != 1u || offset != 0 || member_size != size || tape_cc_class(cc, member) != TAPE_CLASS_RECORD)
            {
                whole = false;
            }
            else if (tape_cc_is_vector(cc, member))
            {
                found = true;
            }
            else if (depth < 32u)
            {
                stack[depth++] = member;
            }
            else
            {
                whole = false;
            }
        }
    }
    return whole && found ? size : (size > 16u ? BUSTER_TAPE_VECTOR_RECORD_MEMORY : BUSTER_TAPE_VECTOR_RECORD_OTHER);
}

// Whether a type is a vector or holds one: in a record's member, or an array's element.
static __attribute__((noinline, cold)) bool tape_cc_holds_vector(const TapeCC* cc, uint32_t type)
{
    for (uint32_t steps = 0; steps < 8u && tape_cc_class(cc, type) == TAPE_CLASS_ARRAY; steps += 1)
    {
        type = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner;
    }
    return tape_cc_class(cc, type) == TAPE_CLASS_ARRAY || tape_cc_is_vector(cc, type) || tape_cc_record_holds_vector_walk(cc, type);
}

// What clang may know (#4252). It folds an operation on vectors it knows (an element at a constant index, an x86
// builtin, an operator) and may warn of the scalar it gets (-Wconstant-conversion, -Warray-bounds, -Wdivision-by-zero),
// which the path, making the scalar at run time, can't do: where a scalar is read out of operands clang may know, the
// unit leaves. It may know a constant; a compound literal's object, a const vector an initializer it knows set, and a
// result made of such alone (BUSTER_TAPE_VALUE_KNOWN); and a const object in a function, or a unit's static one, where
// a const array or record holding vectors was initialized so (TapeCC.vector_const_function, vector_const_unit: their
// elements and members carry no mark). Not known: what a pointer the program made reaches, a call's result (a header's
// inline function's too), a statement expression's, an object that isn't const.
static inline bool tape_cc_vector_known(const TapeCC* cc, const TapeValue* v)
{
    bool known = v->kind == TAPE_VALUE_IMM;
    if (!known && ((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0)
    {
        const bool is_const = (v->type & BUSTER_TAPE_TYPE_CONST) != 0;
        known = (v->flags & BUSTER_TAPE_VALUE_KNOWN) != 0 ||
                (is_const && (v->kind == TAPE_VALUE_GLOBAL ? cc->vector_const_unit != 0 : cc->vector_const_function == cc->function_start + 1u));
    }
    return known;
}

// Whether clang may know every one of a builtin's operands, and so its result.
static bool tape_cc_vector_all_known(const TapeCC* cc, const TapeValue* operands, uint32_t count)
{
    bool known = count != 0;
    for (uint32_t i = 0; i < count && known; i += 1)
    {
        known = tape_cc_vector_known(cc, operands + i);
    }
    return known;
}

// A value marked as one clang may know.
static inline void tape_cc_vector_mark(TapeCC* cc, TapeValue* v)
{
    if (((BUSTER_TAPE_KINDS_MEMORY >> v->kind) & 1u) != 0 && tape_cc_class(cc, v->type) == TAPE_CLASS_RECORD)
    {
        v->flags |= BUSTER_TAPE_VALUE_KNOWN;
    }
}

// A compound literal's object, where it holds a vector: one clang may know (whatever its elements are).
static __attribute__((noinline, cold)) void tape_cc_vector_literal(TapeCC* cc, TapeValue* value)
{
    if (tape_cc_holds_vector(cc, value->type))
    {
        if (tape_cc_class(cc, value->type) == TAPE_CLASS_RECORD)
        {
            tape_cc_vector_mark(cc, value);
        }
        else
        {
            // (An array's elements carry no mark.)
            cc->vector_const_function = cc->function_start + 1u;
        }
    }
}

// An object declared with an initializer, `known` where clang may know what it set (constants alone, or a value marked
// so, its own or the value it copied; a static object's always): a const vector's binding is marked, and a const array or record that holds vectors
// marks its function, or the unit.
static __attribute__((noinline, cold)) void tape_cc_vector_declared(TapeCC* cc, uint32_t name, uint32_t type, bool known, bool is_static)
{
    uint32_t element = type;
    for (uint32_t steps = 0; steps < 8u && tape_cc_class(cc, element) == TAPE_CLASS_ARRAY; steps += 1)
    {
        element = cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].inner;
    }
    if (known && tape_cc_class(cc, element) == TAPE_CLASS_RECORD && (element & BUSTER_TAPE_TYPE_CONST) != 0 && tape_cc_holds_vector(cc, element))
    {
        if (element == type && tape_cc_is_vector(cc, type))
        {
            cc->bindings[name].flags |= BUSTER_TAPE_VALUE_KNOWN;
        }
        else if (is_static)
        {
            cc->vector_const_unit = 1;
        }
        else
        {
            cc->vector_const_function = cc->function_start + 1u;
        }
    }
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

// The function's features hold `needs` (BUSTER_C_TAPE_FEATURE_*): a choice between two forms of code, where
// tape_cc_target_lacks would leave.
static bool tape_cc_target_holds(TapeCC* cc, uint32_t needs)
{
    if ((cc->function_features & BUSTER_C_TAPE_FEATURE_READ) == 0)
    {
        cc->function_features = tape_cc_target_unit(cc);
    }
    return (needs & ~cc->function_features) == 0;
}

// Whether a token is a zero constant: an int's `0`, or a number's whose bits are a zero of its own type (0LL, 0.0f;
// a long double's spelling is its consumer's).
static bool tape_cc_token_zero(const TapeCC* cc, uint32_t kind, uint32_t data)
{
    const bool number = kind == TAPE_NUMBER && cc->tape->numbers[data].bits == 0 && cc->tape->numbers[data].type <= TAPE_NUMBER_DOUBLE;
    return (BUSTER_TAPE_KIND_INT(kind) && data == 0) || number;
}

// A vector's compound literal at its `{` (#3817), as the intrinsic headers write _mm512_setzero_si512 and
// _mm512_set1_epi32: every element listed `0` (and those not listed zeros), or one name, an automatic object of the
// element's own type that isn't volatile, listed once for each element. Its object `place` is filled whole: a zeroed
// register stored (VEX's vpxor, at 32 bytes with AVX, at 64 with AVX-512F; plain zero stores otherwise), or the
// name's object broadcast from memory and stored (vpbroadcastb/w/d/q, VEX's at 16 and 32 bytes with AVX2, EVEX's at 64
// with AVX-512F, and AVX-512BW for bytes and words). The offset of its `}` from the `{`, the list read; 0 where the
// literal is none of these, or the broadcast's features are missing (its elements are stored one by one).
static __attribute__((noinline, cold)) uint32_t tape_cc_vector_fill(TapeCC* cc, uint32_t type, const TapeValue* place)
{
    const uint32_t element = tape_cc_vector_element(cc, type);
    const uint32_t element_bytes = tape_cc_size(cc, element);
    const uint32_t bytes = tape_cc_size(cc, type);
    const uint32_t lanes = element_bytes != 0 ? bytes / element_bytes : 0u;
    const uint32_t first = tape_cc_peek(cc, 1);
    const uint32_t name = first == TAPE_IDENT ? cc->data[cc->pos + 1u] : 0u;
    const bool zeros = tape_cc_token_zero(cc, first, cc->data[cc->pos + 1u]);
    uint32_t outer;
    uint32_t start;
    uint32_t count = 0;
    uint32_t ahead = 1;
    uint32_t close = 0;
    bool reading = (zeros || first == TAPE_IDENT) && lanes != 0 && (bytes == 16u || bytes == 32u || bytes == 64u);
    BUSTER_TAPE_HOLD_BEGIN(cc, start, outer);
    while (reading)
    {
        // An element, then `,` or `}` (`, }` too).
        const uint32_t kind = tape_cc_peek(cc, ahead);
        const uint32_t data = cc->data[cc->pos + ahead];
        const bool same = zeros ? tape_cc_token_zero(cc, kind, data) : kind == TAPE_IDENT && data == name;
        const uint32_t after = same ? tape_cc_peek(cc, ahead + 1u) : TAPE_EOF;
        const uint32_t ending = after == TAPE_COMMA ? tape_cc_peek(cc, ahead + 2u) : after;
        count += 1;
        close = ending == TAPE_RBRACE ? ahead + 1u + (uint32_t)(after == TAPE_COMMA) : 0u;
        reading = same && count < lanes && after == TAPE_COMMA && ending != TAPE_RBRACE;
        ahead += 2;
    }
    BUSTER_TAPE_HOLD_END(cc, start, outer);
    const TapeValue* const binding = cc->bindings + name;
    const bool splat = !zeros && close != 0 && count == lanes && binding->kind == TAPE_VALUE_LOCAL && (binding->type & ~BUSTER_TAPE_TYPE_CONST) == element;
    // (A home's object is its register, #3820: EVEX broadcasts a general register; VEX's take a vector register's.)
    const bool home = binding->reg != TAPE_RBP;
    const uint32_t narrow = element_bytes <= 2u ? BUSTER_C_TAPE_FEATURE_AVX512BW : 0u;
    const bool evex = splat && tape_cc_target_holds(cc, BUSTER_C_TAPE_FEATURE_AVX512F | narrow | (bytes != 64u ? BUSTER_C_TAPE_FEATURE_AVX512VL : 0u)) && (bytes == 64u || home);
    const bool vex = splat && !evex && bytes != 64u && tape_cc_target_holds(cc, BUSTER_C_TAPE_FEATURE_AVX2);
    if (zeros && close != 0)
    {
        if (bytes != 16u && tape_cc_target_holds(cc, bytes == 64u ? BUSTER_C_TAPE_FEATURE_AVX512F : BUSTER_C_TAPE_FEATURE_AVX))
        {
            const uint32_t reg = tape_cc_xmm_alloc(cc);
            TapeValue to = *place;
            tape_v_emit(cc, TAPE_V_OP(1, 1, 0, 0xef), TAPE_V_VEX, 16, reg, reg, reg, 0, false, TAPE_V_NO_IMM);
            tape_v_move(cc, reg, bytes, true, &to);
            cc->xmm_free |= 1u << reg;
        }
        else
        {
            tape_cc_zero(cc, place, bytes);
        }
    }
    else if (evex || vex)
    {
        // vpbroadcastb, w, d and q (map 0F38, 66): of memory or a vector register 78, 79, 58 and 59 (EVEX's q W1), of
        // a general register 7A, 7B and 7C (q W1), EVEX's alone. VEX's of a home take the register's bits by vmovd or
        // vmovq first.
        static const uint8_t vector_opcodes[9] = { [1] = 0x78, [2] = 0x79, [4] = 0x58, [8] = 0x59 };
        static const uint8_t general_opcodes[9] = { [1] = 0x7a, [2] = 0x7b, [4] = 0x7c, [8] = 0x7c };
        const uint32_t quad = (uint32_t)(element_bytes == 8u);
        const uint32_t reg = tape_cc_xmm_alloc(cc);
        TapeValue to = *place;
        if (!home)
        {
            const uint32_t encoding = evex ? (uint32_t)TAPE_V_EVEX : (uint32_t)TAPE_V_VEX;
            tape_v_emit(cc, TAPE_V_OP(2, 1, quad & (uint32_t)evex, vector_opcodes[element_bytes & 15u]), encoding, bytes, reg, 0, TAPE_V_MEMORY | 0x80u | TAPE_RBP, 0, false, TAPE_V_NO_IMM);
            tape_x_imm32(cc, binding->disp);
        }
        else if (evex)
        {
            tape_v_emit(cc, TAPE_V_OP(2, 1, quad, general_opcodes[element_bytes & 15u]), TAPE_V_EVEX, bytes, reg, 0, binding->reg, 0, false, TAPE_V_NO_IMM);
        }
        else
        {
            tape_v_emit(cc, TAPE_V_OP(1, 1, quad, 0x6e), TAPE_V_VEX, 16, reg, 0, binding->reg, 0, false, TAPE_V_NO_IMM);
            tape_v_emit(cc, TAPE_V_OP(2, 1, 0, vector_opcodes[element_bytes & 15u]), TAPE_V_VEX, bytes, reg, 0, reg, 0, false, TAPE_V_NO_IMM);
        }
        tape_v_move(cc, reg, bytes, true, &to);
        cc->xmm_free |= 1u << reg;
    }
    else
    {
        close = 0;
    }
    return close;
}

// A literal tape_cc_vector_fill filled: its list's names are read, as its elements' would be (-Wall's counts of
// uses), its `}` the current token, and its value is made there (tape_cc_compound_filled).
static __attribute__((noinline, cold)) void tape_cc_vector_fill_names(TapeCC* cc, uint32_t close)
{
    const uint32_t brace = cc->pos - 1u;
    for (uint32_t ahead = 1; ahead < close; ahead += 2)
    {
        if (cc->kinds[brace + ahead] == TAPE_IDENT)
        {
            BUSTER_TAPE_WALL_NAME(cc, cc->kinds + brace + ahead, cc->data + brace + ahead);
        }
    }
    cc->last = 0;
    cc->pos = brace + close;
}

// ---------------------------------------------------------------------------------------------------------------------
// Operators.

// `a op b` on two vectors of one size (c_tape_values.c's refusal of non-scalar operands): the result replaces `a`.
// False where they aren't vectors.
static TapeValue tape_cc_row_run(TapeCC* cc, const CTapeX86Row* row, TapeValue** operands, const uint32_t* types, uint32_t count, uint32_t result_type);
static inline const uint8_t* tape_cc_row_target(const TapeCC* cc, uint32_t* length);

// The driver's row of a vector operation (CTapeRequest.x86_vector), run on `operands`: its value of `result_type`, or
// the unit leaves where the full pipeline has no row for it.
static __attribute__((noinline, cold)) TapeValue tape_cc_vector_request(TapeCC* cc, const CTapeX86Vector* request, TapeValue** operands, const uint32_t* types, uint32_t count,
                                                                       uint32_t result_type)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    CTapeX86Row row;
    uint32_t target_length = 0;
    const uint8_t* const target = tape_cc_row_target(cc, &target_length);
    const char* const reason = cc->request->x86_vector == NULL || request->operation == C_TAPE_X86_NONE ? "a vector operator the path doesn't make" :
        cc->request->x86_vector(cc->request->feature_context, request, target, target_length, &row);
    if (reason != NULL)
    {
        tape_cc_bail(cc, reason);
    }
    else
    {
        result = tape_cc_row_run(cc, &row, operands, types, count, result_type);
    }
    return result;
}

// The driver's row of an operation (CTapeX86Operation) on vectors of `vector`'s type, run on `operands`
// (tape_cc_vector_request).
static __attribute__((noinline, cold)) TapeValue tape_cc_vector_row(TapeCC* cc, uint32_t operation, uint32_t vector, TapeValue** operands, const uint32_t* types, uint32_t count, uint32_t result_type)
{
    const uint32_t element = tape_cc_vector_element(cc, vector);
    const uint32_t cls = tape_cc_class(cc, element);
    const CTapeX86Vector request = {
        .operation = (uint8_t)operation,
        .element_bytes = (uint8_t)tape_cc_size(cc, element),
        .bytes = (uint8_t)tape_cc_size(cc, vector),
        .floating = tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT),
        .is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED),
    };
    return tape_cc_vector_request(cc, &request, operands, types, count, result_type);
}

// __builtin_elementwise_max, _min, clzg, popcount, fshl and fshr (c_tape_builtins.c, #4252; the intrinsic headers'
// _mm_max_epu8, _mm512_min_epi8, _mm512_lzcnt_epi64, _mm512_popcnt_epi64, _mm512_rolv_epi32 and _mm512_rorv_epi32):
// the full pipeline's row of the builtin at the operands' type (C_TAPE_X86_ELEMENTWISE:
// check_vector_elementwise_shape_row), which the result has (and that clang may know where it knows every operand),
// the operands consumed (tape_cc_row_run). Its operands are vectors of integers of one type (unqualified): two of
// max's and min's, one or two of clzg's (the second the count of a zero element), one of popcount's, three of the
// funnel shifts' (VPSHLDV's and VPSHRDV's, AVX-512 VBMI2's: the row's refusal without it, as of 8-bit elements, which
// take constants). Clang's errors (vectors of two types, pointers, another count of arguments), a scalar's, which
// clang takes, and floating elements' (max's and min's are llvm.maxnum's and minnum's) leave.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_elementwise(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    // (abs takes one operand, the saturating sums two: #4252's headers' _mm512_abs_epi32 and _mm512_subs_epu8.)
    const bool funnel = id == CBUILTIN_ELEMENTWISE_FSHL || id == CBUILTIN_ELEMENTWISE_FSHR;
    const bool pair = id == CBUILTIN_ELEMENTWISE_MAX || id == CBUILTIN_ELEMENTWISE_MIN || id == CBUILTIN_ELEMENTWISE_ADD_SAT || id == CBUILTIN_ELEMENTWISE_SUB_SAT;
    const uint32_t least = funnel ? 3u : pair ? 2u : 1u;
    const uint32_t most = funnel ? 3u : id == CBUILTIN_ELEMENTWISE_POPCOUNT || id == CBUILTIN_ELEMENTWISE_ABS ? 1u : 2u;
    const bool counted = argc >= least && argc <= most;
    const uint32_t type = counted && tape_cc_is_vector(cc, args[0].type) ? tape_cc_unqualified(args[0].type) : BUSTER_TAPE_T_VOID;
    const uint32_t element = type != BUSTER_TAPE_T_VOID ? tape_cc_vector_element(cc, type) : BUSTER_TAPE_T_VOID;
    const uint32_t cls = tape_cc_class(cc, element);
    bool typed = type != BUSTER_TAPE_T_VOID && tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER);
    for (uint32_t i = 1; i < argc && typed; i += 1)
    {
        typed = tape_cc_unqualified(args[i].type) == type;
    }
    if (!typed)
    {
        tape_cc_bail(cc, "an elementwise builtin of something but vectors of integers of one type, as many as it takes");
    }
    else
    {
        const CTapeX86Vector request = {
            .operation = C_TAPE_X86_ELEMENTWISE,
            .element_bytes = (uint8_t)tape_cc_size(cc, element),
            .bytes = (uint8_t)tape_cc_size(cc, type),
            .is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED),
            .builtin = (uint16_t)id,
            .arguments = (uint8_t)argc,
        };
        TapeValue* operands[3] = { args, args + 1, args + 2 };
        const uint32_t types[3] = { type, type, type };
        result = tape_cc_vector_request(cc, &request, operands, types, argc, type);
    }
    return result;
}

// __builtin_reduce_add, _mul, _and, _or, _xor, _min and _max of a vector of integers (c_tape_builtins.c, #4252; the
// intrinsic headers' _mm512_reduce_or_epi64 and the like): the full pipeline's rows of the reduction
// (C_TAPE_X86_REDUCE: check_vector_reduce_shape_rows), its halvings and the element's move to a general register, the
// value of the element's type (tape_cc_row_run's conversion from the row's class). Where they are two, the first's
// vector of its bytes is the second's operand. The operand is one vector of integers; clang's errors (a scalar,
// another count of arguments) and floating elements (the rows' refusal) leave, as do a constant expression and an
// operand clang may know (it folds the call and may warn of the scalar: tape_cc_row_run's refusal).
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_reduce(TapeCC* cc, uint32_t id, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    const uint32_t type = argc == 1u && tape_cc_is_vector(cc, args[0].type) ? tape_cc_unqualified(args[0].type) : BUSTER_TAPE_T_VOID;
    const uint32_t element = type != BUSTER_TAPE_T_VOID ? tape_cc_unqualified(tape_cc_vector_element(cc, type)) : BUSTER_TAPE_T_VOID;
    const uint32_t cls = tape_cc_class(cc, element);
    if (type == BUSTER_TAPE_T_VOID)
    {
        tape_cc_bail(cc, "a vector reduction of something but one vector");
    }
    else if (cc->constant != 0)
    {
        tape_cc_bail(cc, "a vector reduction in a constant expression");
    }
    else
    {
        const uint32_t bytes = tape_cc_size(cc, type);
        TapeValue value = args[0];
        uint32_t value_type = type;
        uint32_t target_length = 0;
        const uint8_t* const target = tape_cc_row_target(cc, &target_length);
        bool done = false;
        for (uint32_t r = 0; r < 2u && cc->bail == NULL && !done; r += 1)
        {
            const CTapeX86Vector request = {
                .operation = C_TAPE_X86_REDUCE,
                .element_bytes = (uint8_t)tape_cc_size(cc, element),
                .bytes = (uint8_t)bytes,
                .floating = tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT),
                .is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED),
                .builtin = (uint16_t)id,
                .row = (uint8_t)r,
            };
            CTapeX86Row row;
            const char* const reason = cc->request->x86_vector == NULL ? "a vector operator the path doesn't make" :
                                       cc->request->x86_vector(cc->request->feature_context, &request, target, target_length, &row);
            if (reason != NULL)
            {
                tape_cc_bail(cc, reason);
            }
            else
            {
                // The first of two rows gives a vector of its bytes, the last the element.
                done = row.result != C_TAPE_X86_RESULT_VECTOR;
                const uint32_t result_type = done ? element : tape_cc_vector_make(cc, element, row.result_bytes);
                TapeValue* operands[1] = { &value };
                const uint32_t types[1] = { value_type };
                const TapeValue made = tape_cc_row_run(cc, &row, operands, types, 1, result_type);
                value = done ? value : made;
                value_type = result_type;
                result = done ? made : result;
            }
        }
        if (cc->bail == NULL && !done)
        {
            tape_cc_bail(cc, "a vector reduction of more rows than two");
        }
        args[0].kind = TAPE_VALUE_VOID;
    }
    return result;
}

static bool tape_cc_vector_narrowing(TapeCC* cc, const CTapeX86Vector* request, TapeValue* v, uint32_t source, uint32_t result_type);

// __builtin_convertvector(v, type) (c_tape_expr.c's keyword, #4252; the intrinsic headers' _mm256_cvtepu8_epi16,
// _mm512_cvtepi32_ps and the like): each of the vector's elements converted to `type`'s element, as C converts them (an
// integer to a narrower one truncated, a floating element to an integer toward zero), into the value `v` becomes. Where
// `prefix` isn't 0, `v` stands for a shuffle's first `prefix` elements (tape_cc_vector_shuffle), which are converted.
// `type` is a vector of the elements' count; anything else (a scalar on either side, two counts) is clang's error.
// Between elements of one size and kind (integers of one size, floating elements of one format) the bits are kept: the
// value is copied as the type's, known where the operand is (tape_cc_vector_known); any other is the full pipeline's
// row of the pair (C_TAPE_X86_CONVERT), which consumes the operand (tape_cc_row_run). (A prefix's elements are fewer
// than 16 bytes, and the result's at least 16: they are never of one size.)
static __attribute__((noinline, cold)) void tape_cc_vector_convert(TapeCC* cc, TapeValue* v, uint32_t type, uint32_t prefix)
{
    const uint32_t source = tape_cc_unqualified(v->type);
    const uint32_t result_type = tape_cc_unqualified(type);
    const bool vectors = tape_cc_is_vector(cc, source) && tape_cc_is_vector(cc, result_type);
    const uint32_t from = vectors ? tape_cc_vector_element(cc, source) : BUSTER_TAPE_T_INT;
    const uint32_t to = vectors ? tape_cc_vector_element(cc, result_type) : BUSTER_TAPE_T_INT;
    const uint32_t bytes = tape_cc_size(cc, source);
    const uint32_t lanes = prefix != 0 ? prefix : bytes / tape_cc_size(cc, from);
    const bool floating = tape_class_in(tape_cc_class(cc, from), BUSTER_TAPE_CLASSES_FLOAT);
    if (!vectors || lanes != tape_cc_size(cc, result_type) / tape_cc_size(cc, to))
    {
        tape_cc_bail(cc, "a __builtin_convertvector of something but a vector to a vector type of its count of elements");
    }
    else if (cc->constant != 0)
    {
        tape_cc_bail(cc, "a __builtin_convertvector in a constant expression");
    }
    else if (tape_cc_size(cc, from) == tape_cc_size(cc, to) && floating == tape_class_in(tape_cc_class(cc, to), BUSTER_TAPE_CLASSES_FLOAT))
    {
        const bool known = tape_cc_vector_known(cc, v);
        const uint32_t reg = tape_v_to_reg(cc, v, bytes);
        if (cc->bail == NULL)
        {
            tape_v_result(cc, v, result_type, reg, bytes);
            if (known)
            {
                tape_cc_vector_mark(cc, v);
            }
        }
    }
    else
    {
        const uint32_t from_class = tape_cc_class(cc, from);
        const uint32_t to_class = tape_cc_class(cc, to);
        const CTapeX86Vector request = {
            .operation = C_TAPE_X86_CONVERT,
            .element_bytes = (uint8_t)tape_cc_size(cc, from),
            .bytes = (uint8_t)bytes,
            .floating = floating,
            .is_signed = tape_class_in(from_class, BUSTER_TAPE_CLASSES_SIGNED),
            .result_element_bytes = (uint8_t)tape_cc_size(cc, to),
            .result_bytes = (uint8_t)tape_cc_size(cc, result_type),
            .result_floating = tape_class_in(to_class, BUSTER_TAPE_CLASSES_FLOAT),
            .result_signed = tape_class_in(to_class, BUSTER_TAPE_CLASSES_SIGNED),
            .converted_bytes = (uint8_t)(lanes * tape_cc_size(cc, from)),
        };
        TapeValue* operands[1] = { v };
        const uint32_t types[1] = { source };
        // (A vector of fewer than 16 bytes the path doesn't make: a narrowing conversion's that a shuffle widens.)
        if (request.result_bytes >= 16u || !tape_cc_vector_narrowing(cc, &request, v, source, result_type))
        {
            *v = tape_cc_vector_request(cc, &request, operands, types, 1, result_type);
        }
    }
}

// A basic integer type's conversion rank, from a char's 1 to a long long's 5; 0 for any other type.
static uint32_t tape_integer_rank(uint32_t type)
{
    const uint32_t basic = tape_cc_unqualified(type) >> BUSTER_TAPE_TYPE_SHIFT;
    uint32_t rank = 0;
    if ((type & BUSTER_TAPE_TYPE_DEPTH) == 0)
    {
        rank = basic >= TAPE_BASIC_CHAR && basic <= TAPE_BASIC_UCHAR ? 1u : (basic >= TAPE_BASIC_SHORT && basic <= TAPE_BASIC_ULLONG ? 2u + (basic - TAPE_BASIC_SHORT) / 2u : 0u);
    }
    return rank;
}

// An operator's scalar operand `scalar` beside a vector of type `vector`, made a vector of that type with the scalar
// in every element, as clang's GNU vectors have it: a shift's count, any integer, converted to the element's type from
// its own bits (LLVM's shift promotion extends it with zeros); another operator's operand only where it converts to the
// element's type without loss (clang's tryGCCVectorConvertAndSplat, read narrowly: an integer no wider than the
// element, or a constant that is no negative number and takes fewer bits; a floating one of the element's type, or a
// constant the element holds exactly). Anything else leaves, a shift of a scalar by a vector too.
static __attribute__((noinline, cold)) void tape_cc_vector_splat(TapeCC* cc, uint32_t token, TapeValue* scalar, uint32_t vector, bool scalar_left)
{
    const uint32_t element = tape_cc_vector_element(cc, vector);
    const uint32_t to = tape_cc_class(cc, element);
    const uint32_t from = tape_cc_class(cc, scalar->type);
    const uint32_t bits = tape_class_sizes[to] * 8u;
    const bool shift = token == TAPE_SHL || token == TAPE_SHR;
    const bool integers = tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER) && from != TAPE_CLASS_BOOL && tape_class_in(to, BUSTER_TAPE_CLASSES_INTEGER);
    bool converts = false;
    if (scalar->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, scalar);
    }
    if (shift)
    {
        converts = integers && !scalar_left;
    }
    else if (integers)
    {
        const int64_t value = tape_imm_normalize(from, scalar->imm);
        converts = scalar->kind == TAPE_VALUE_IMM ? (value >= 0 && (bits >= 64u || value < (INT64_C(1) << (bits - 1u)))) && from != TAPE_CLASS_U64 :
                                                    tape_class_sizes[from] < tape_class_sizes[to] || (tape_integer_rank(scalar->type) != 0u && tape_integer_rank(scalar->type) <= tape_integer_rank(element));
    }
    else if (tape_class_in(from, BUSTER_TAPE_CLASSES_FLOAT) && tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
    {
        const double value = scalar->kind == TAPE_VALUE_IMM ? tape_imm_double(scalar->imm) : 0.0;
        converts = from == to || (scalar->kind == TAPE_VALUE_IMM ? (double)(float)value == value : to == TAPE_CLASS_F64);
    }
    if (!converts)
    {
        tape_cc_bail(cc, "a vector operator's scalar operand the path doesn't splat");
    }
    else
    {
        if (shift && tape_class_in(from, BUSTER_TAPE_CLASSES_SIGNED))
        {
            // The count's own bits, extended with zeros.
            const uint32_t plain = from == TAPE_CLASS_I8 ? TAPE_CLASS_U8 : (from == TAPE_CLASS_I16 ? TAPE_CLASS_U16 : (from == TAPE_CLASS_I32 ? TAPE_CLASS_U32 : TAPE_CLASS_U64));
            tape_cc_convert(cc, scalar, from, tape_class_types[plain]);
        }
        tape_cc_convert(cc, scalar, tape_cc_class(cc, scalar->type), element);
        TapeValue* operands[1] = { scalar };
        const uint32_t types[1] = { element };
        const TapeValue splat = tape_cc_vector_row(cc, C_TAPE_X86_SPLAT, vector, operands, types, 1, vector);
        if (cc->bail == NULL)
        {
            *scalar = splat;
        }
    }
}

static uint32_t tape_vector_operation(uint32_t token)
{
    uint32_t operation = C_TAPE_X86_NONE;
    switch (token)
    {
        case TAPE_PLUS: operation = C_TAPE_X86_ADD; break;
        case TAPE_MINUS: operation = C_TAPE_X86_SUBTRACT; break;
        case TAPE_STAR: operation = C_TAPE_X86_MULTIPLY; break;
        case TAPE_SLASH: operation = C_TAPE_X86_DIVIDE; break;
        case TAPE_PERCENT: operation = C_TAPE_X86_REMAINDER; break;
        case TAPE_SHL: operation = C_TAPE_X86_SHIFT_LEFT; break;
        case TAPE_SHR: operation = C_TAPE_X86_SHIFT_RIGHT; break;
        case TAPE_AMP: operation = C_TAPE_X86_AND; break;
        case TAPE_PIPE: operation = C_TAPE_X86_OR; break;
        case TAPE_CARET: operation = C_TAPE_X86_XOR; break;
        case TAPE_LT: operation = C_TAPE_X86_LESS; break;
        case TAPE_LE: operation = C_TAPE_X86_LESS_EQUAL; break;
        case TAPE_GT: operation = C_TAPE_X86_GREATER; break;
        case TAPE_GE: operation = C_TAPE_X86_GREATER_EQUAL; break;
        case TAPE_EQ: operation = C_TAPE_X86_EQUAL; break;
        case TAPE_NE: operation = C_TAPE_X86_NOT_EQUAL; break;
        default: break;
    }
    return operation;
}

static __attribute__((noinline, cold)) bool tape_cc_vector_binary(TapeCC* cc, uint32_t token, TapeValue* a, TapeValue* b)
{
    const bool a_vector = tape_cc_is_vector(cc, a->type);
    const bool b_vector = tape_cc_is_vector(cc, b->type);
    if (!a_vector && !b_vector)
    {
        return false;
    }
    const bool known = tape_cc_vector_known(cc, a) && tape_cc_vector_known(cc, b);
    if (a_vector != b_vector)
    {
        // A scalar beside a vector: in every element of a vector of the other's type first.
        TapeValue* const scalar = a_vector ? b : a;
        if (!tape_class_in(tape_cc_class(cc, scalar->type), BUSTER_TAPE_CLASSES_INTEGER | BUSTER_TAPE_CLASSES_FLOAT))
        {
            return false;
        }
        tape_cc_vector_splat(cc, token, scalar, a_vector ? a->type : b->type, !a_vector);
        if (cc->bail != NULL)
        {
            return true;
        }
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
    if (tape_cc_size(cc, b->type) != bytes || tape_cc_vector_element(cc, b->type) >> BUSTER_TAPE_TYPE_SHIFT != element >> BUSTER_TAPE_TYPE_SHIFT)
    {
        tape_cc_bail(cc, "a vector operator the path doesn't make");
    }
    else if (op == 0u)
    {
        // The full pipeline's row of the operator (#4252).
        const uint32_t operation = tape_vector_operation(token);
        const bool compared = operation >= C_TAPE_X86_LESS && operation <= C_TAPE_X86_NOT_EQUAL;
        const uint32_t type = compared ? tape_cc_vector_type(cc, tape_cc_vector_signed(size), bytes / size) : a->type;
        TapeValue* operands[2] = { a, b };
        const uint32_t types[2] = { a->type, a->type };
        const TapeValue value = tape_cc_vector_row(cc, operation, a->type, operands, types, 2, type);
        if (cc->bail == NULL)
        {
            *a = value;
            b->kind = TAPE_VALUE_VOID;
        }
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
    if (known && cc->bail == NULL)
    {
        tape_cc_vector_mark(cc, a);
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
    const bool known = tape_cc_vector_known(cc, v);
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
    if (known && cc->bail == NULL)
    {
        tape_cc_vector_mark(cc, v);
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
    else if (__builtin_expect((tape_cc_own_qualifiers(a->type) & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0, 0))
    {
        // Clang reads a volatile vector whole and writes an element by reading, inserting and storing it whole, which
        // an access at the element's address doesn't keep: the full pipeline refuses it ("unsupported: element access
        // through volatile vectors"), so the unit leaves (#4722).
        tape_cc_bail(cc, "an element access through a volatile vector");
    }
    else if (i->kind == TAPE_VALUE_IMM)
    {
        const bool const_derived = BUSTER_TAPE_CONST_FOLDED(a) || BUSTER_TAPE_CONST_DERIVED(a);
        const uint32_t qualifiers = tape_cc_own_qualifiers(a->type);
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
        if (tape_cc_vector_known(cc, a))
        {
            tape_cc_bail(cc, "an element at a constant index of a vector clang may know, and fold");
        }
        a->disp = (int32_t)disp;
        // (An element of a const vector is const as an array's is: its read is a const object's read above.)
        a->type = qualifiers != 0 ? tape_cc_qualify(cc, element, qualifiers) : element;
        a->flags = (uint8_t)((const_derived ? BUSTER_TAPE_VALUE_CONST_DERIVED : 0u) | BUSTER_TAPE_VALUE_VECTOR_ELEMENT);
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
        *a = (TapeValue){ .type = element, .kind = TAPE_VALUE_IND, .reg = (uint8_t)base, .flags = BUSTER_TAPE_VALUE_VECTOR_ELEMENT, .index = (uint8_t)(BUSTER_TAPE_INDEX_PRESENT | (scale << 4) | i->reg) };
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
// the first. A record that holds a vector goes as tape_cc_vector_record says, and a vector past the eighth register in
// memory: in the stack's arguments at its own alignment, which a call makes rsp's (tape_cc_call_general).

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
#if BUSTER_TAPE_CACHE
            tape_cc_mark_bind_dirty(cc, id);
#endif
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

// __builtin_nontemporal_store(value, pointer) of a 64-byte vector (c_tape_builtins.c, #4252: the intrinsic headers'
// _mm512_stream_si512, _pd and _ps): vmovntdq, vmovntpd or vmovntps by the element's type, as clang selects them,
// through a pointer to a vector of the value's type aligned to 64 (the instruction's own alignment), AVX-512F's. Clang's
// errors (another count of arguments, a pointer to another type) and what the path doesn't make (a scalar's store, a
// 16- or 32-byte vector's, an unaligned or qualified vector's pointee) leave.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_nontemporal(TapeCC* cc, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const uint32_t type = argc == 2u ? tape_cc_unqualified(args[0].type) : BUSTER_TAPE_T_VOID;
    const bool vector = argc == 2u && tape_cc_is_vector(cc, type) && tape_cc_size(cc, type) == 64u;
    const uint32_t pointer_class = argc == 2u ? tape_cc_decay(cc, args + 1) : TAPE_CLASS_VOID;
    const uint32_t pointee = pointer_class == TAPE_CLASS_PTR ? tape_cc_pointee(cc, args[1].type) : BUSTER_TAPE_T_VOID;
    if (!vector || pointer_class != TAPE_CLASS_PTR || tape_cc_own_qualifiers(pointee) != 0 || !tape_cc_types_compatible(cc, tape_cc_unqualified(pointee), type) ||
        tape_cc_align(cc, pointee) < 64u)
    {
        tape_cc_bail(cc, "a nontemporal store the path doesn't make (but of a 64-byte vector through an aligned pointer to its type)");
    }
    else
    {
        const uint32_t element = tape_cc_class(cc, tape_cc_vector_element(cc, type));
        // vmovntps (0F 2B), vmovntpd (66 0F 2B W1), vmovntdq (66 0F E7).
        const uint32_t op = element == TAPE_CLASS_F32 ? TAPE_V_OP(1, 0, 0, 0x2b) : element == TAPE_CLASS_F64 ? TAPE_V_OP(1, 1, 1, 0x2b) : TAPE_V_OP(1, 1, 0, 0xe7);
        const uint32_t v = tape_v_to_reg(cc, args, 64);
        const uint32_t address = tape_cc_vector_gp_arg(cc, args + 1, TAPE_CLASS_U64);
        tape_x_rr(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_R11, address);
        cc->gp_free |= (1u << address) & BUSTER_TAPE_GP_TEMPS;
        args[1].kind = TAPE_VALUE_VOID;
        tape_v_emit(cc, op, TAPE_V_EVEX, 64, v, 0, TAPE_V_MEM_R11, 0, false, TAPE_V_NO_IMM);
        cc->xmm_free |= 1u << v;
    }
    return result;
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

// The intrinsic headers' narrowing conversions (#4252: c_check_program_batch.c's _mm_cvtepi32_epi8, in
// main_unit_checker.c): `__builtin_shufflevector(__builtin_convertvector(v, N), (N){0, ...}, 0, 1, ..., n - 1, ...)`,
// a conversion to a vector N of n elements and fewer than 16 bytes, a type the path doesn't make, widened by a shuffle
// with N's zero into a vector of 16 bytes whose first n elements are the conversion's and the rest zeros (_mm_cvtepi32_epi8,
// _mm256_cvtepi64_epi16, _mm_cvtepi64_epi32 and the rest). At the conversion's `)`, where the shuffle's tokens follow
// (a zero of N written as the headers write it, then the selectors: the first n in order, every other one an element of
// the zero), they are read here, and the row of the conversion (`request`, N's) makes the shuffle's vector of 16 bytes:
// its instruction's destination is a register, whose bytes past the conversion's it zeroes (the EVEX and VEX forms;
// the baseline's sequences, without AVX-512F and VL, may not, and the path leaves). The shuffle takes the value as
// its own (TapeCC.vector_narrowed). Any other shape leaves, as a conversion to N does. False where the tokens aren't
// the shuffle's.
static __attribute__((noinline, cold)) bool tape_cc_vector_narrowing(TapeCC* cc, const CTapeX86Vector* request, TapeValue* v, uint32_t source, uint32_t result_type)
{
    const uint32_t element = tape_cc_unqualified(tape_cc_vector_element(cc, result_type));
    const uint32_t element_bytes = tape_cc_size(cc, element);
    const uint32_t lanes = request->result_bytes / element_bytes;
    const uint32_t count = 16u / element_bytes;
    const uint32_t evex = BUSTER_C_TAPE_FEATURE_AVX512F | BUSTER_C_TAPE_FEATURE_AVX512VL;
    // The conversion the first argument of a call of __builtin_shufflevector (the frame under the conversion's).
    const TapeOp* const call = cc->otop;
    const TapeValue* const callee = cc->values + call->a;
    const bool first = call->kind == TAPE_OP_CALL && callee->kind == TAPE_VALUE_BUILTIN && callee->imm == TAPE_BUILTIN_VECTOR + TAPE_VB_SHUFFLEVECTOR && v == callee + 1;
    // `, ( N ) {` and the zero's n elements, `0 ,` each but the last's comma; then `}` and each selector's `, i`; `)`.
    bool shape = first && lanes != 0 && lanes < count && (tape_cc_target_unit(cc) & evex) == evex && tape_cc_peek(cc, 0) == TAPE_COMMA && tape_cc_peek(cc, 1) == TAPE_LPAREN &&
                 tape_cc_peek(cc, 2) == TAPE_IDENT && tape_cc_peek(cc, 3) == TAPE_RPAREN && tape_cc_peek(cc, 4) == TAPE_LBRACE;
    shape = shape && cc->bindings[cc->data[cc->pos + 2u]].kind == TAPE_VALUE_TYPEDEF && tape_cc_unqualified(cc->bindings[cc->data[cc->pos + 2u]].type) == result_type;
    uint32_t at = 5;
    for (uint32_t i = 0; i < lanes && shape; i += 1)
    {
        shape = BUSTER_TAPE_KIND_INT(tape_cc_peek(cc, at)) && cc->data[cc->pos + at] == 0u && tape_cc_peek(cc, at + 1u) == (i + 1u < lanes ? TAPE_COMMA : TAPE_RBRACE);
        at += 2u;
    }
    for (uint32_t k = 0; k < count && shape; k += 1)
    {
        const uint32_t selector = BUSTER_TAPE_KIND_INT(tape_cc_peek(cc, at + 1u)) ? cc->data[cc->pos + at + 1u] : UINT32_MAX;
        shape = tape_cc_peek(cc, at) == TAPE_COMMA && (k < lanes ? selector == k : selector >= lanes && selector < 2u * lanes);
        at += 2u;
    }
    shape = shape && tape_cc_peek(cc, at) == TAPE_RPAREN;
    if (shape)
    {
        CTapeX86Row row;
        uint32_t target_length = 0;
        const uint8_t* const target = tape_cc_row_target(cc, &target_length);
        const char* const reason = cc->request->x86_vector == NULL ? "a vector operator the path doesn't make" :
                                   cc->request->x86_vector(cc->request->feature_context, request, target, target_length, &row);
        if (reason != NULL)
        {
            tape_cc_bail(cc, reason);
        }
        else if (row.result != C_TAPE_X86_RESULT_VECTOR || row.result_bytes != request->result_bytes)
        {
            tape_cc_bail(cc, "an x86 row whose operands and result aren't its operation's");
        }
        else
        {
            const uint32_t wide = tape_cc_vector_type(cc, element, count);
            row.result_bytes = 16u;
            TapeValue* operands[1] = { v };
            const uint32_t types[1] = { source };
            *v = tape_cc_row_run(cc, &row, operands, types, 1, wide);
            cc->vector_narrowed = (uint32_t)(v - cc->values) + 1u;
            // (The shuffle's `)` next: its other operand and selectors are read.)
            cc->pos += at;
        }
    }
    return shape;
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

// The unpack instruction a shuffle's selectors (`indices`, `count` of them, checked) are, of two operands of `n`
// elements of `size` bytes (`bytes` in all) and a result of as many (#3817: the intrinsic headers' _mm512_unpacklo_epi32
// and the rest): in each 128-bit lane, the low (or high) halves of a's lane and b's interleaved, a's first. Its opcode
// (map 0F, 66: PUNPCKLBW, LWD, LDQ, LQDQ 60, 61, 62, 6C; the high ones 68, 69, 6A, 6D), or 0.
static uint32_t tape_cc_shuffle_unpack(const TapeValue* indices, uint32_t count, uint32_t n, uint32_t size, uint32_t bytes)
{
    static const uint8_t lows[9] = { [1] = 0x60, [2] = 0x61, [4] = 0x62, [8] = 0x6c };
    static const uint8_t highs[9] = { [1] = 0x68, [2] = 0x69, [4] = 0x6a, [8] = 0x6d };
    const uint32_t lane = 16u / (size != 0 ? size : 16u);
    bool low = count == n && count * size == bytes && (bytes == 16u || bytes == 32u || bytes == 64u) && size <= 8u && (size & (size - 1u)) == 0;
    bool high = low;
    for (uint32_t k = 0; k < count && (low || high); k += 1)
    {
        const uint32_t within = k % lane;
        const int64_t from_low = (int64_t)((within & 1u) * n + (k - within) + within / 2u);
        low = low && indices[k].imm == from_low;
        high = high && indices[k].imm == from_low + (int64_t)(lane / 2u);
    }
    return low ? lows[size & 15u] : (high ? highs[size & 15u] : 0u);
}

// The stores tape_cc_zero makes of `size` bytes (more than 128: rep stosb's seven instructions).
static uint32_t tape_cc_zero_stores(uint32_t size)
{
    return size > 128u ? 7u : size / 8u + ((size >> 2) & 1u) + ((size >> 1) & 1u) + (size & 1u);
}

// A shuffle's result at `target` (#3817), its selectors' runs in turn: a run of `-1` selectors zeroed, and a run of
// consecutive elements of one operand copied by the widest moves that fit (16 bytes by an XMM register, SSE2's, every
// function's; then 8, 4, 2 and 1 through r11). A run of one element is a load and a store, as an element was before;
// the `-1` runs are zeroed one by one, or the whole result first where that takes fewer stores (as it was), so that
// no shuffle's code grows.
static void tape_cc_shuffle_runs(TapeCC* cc, const TapeValue* args, const TapeValue* target, uint32_t count, uint32_t n, uint32_t size)
{
    static const uint16_t loads[9] = { 0, 0xb6 | BUSTER_TAPE_X_0F, 0xb7 | BUSTER_TAPE_X_0F, 0, 0x8b, 0, 0, 0, 0x8b | BUSTER_TAPE_X_W };
    static const uint16_t stores[9] = { 0, 0x88 | BUSTER_TAPE_X_BYTE, 0x89 | BUSTER_TAPE_X_66, 0, 0x89, 0, 0, 0, 0x89 | BUSTER_TAPE_X_W };
    uint32_t hole_stores = 0;
    uint32_t hole = 0;
    for (uint32_t k = 0; k <= count; k += 1)
    {
        const bool undefined = k < count && args[2u + k].imm < 0;
        hole_stores += undefined || hole == 0 ? 0u : tape_cc_zero_stores(hole * size);
        hole = undefined ? hole + 1u : 0u;
    }
    const bool whole = hole_stores > tape_cc_zero_stores(count * size);
    if (whole)
    {
        tape_cc_zero(cc, target, count * size);
    }
    uint32_t reg = UINT32_MAX;
    // The operand (0 or 1) and offset of the 16 bytes the register holds, kept for the next run that reads them (the
    // headers' _mm512_broadcast_i32x4): the stores go to the result's new slot, which no operand is.
    uint32_t held = UINT32_MAX;
    int32_t held_disp = 0;
    uint32_t k = 0;
    while (k < count)
    {
        const int64_t first = args[2u + k].imm;
        const bool from_a = first < (int64_t)n;
        uint32_t run = 1;
        while (k + run < count && (first < 0 ? args[2u + k + run].imm < 0 : args[2u + k + run].imm == first + (int64_t)run && (first + (int64_t)run < (int64_t)n) == from_a))
        {
            run += 1;
        }
        TapeValue to = *target;
        to.disp += (int32_t)(k * size);
        if (first < 0)
        {
            if (!whole)
            {
                tape_cc_zero(cc, &to, run * size);
            }
        }
        else
        {
            const uint32_t operand = from_a ? 0u : 1u;
            TapeValue from = args[operand];
            from.disp += (int32_t)(((uint32_t)first % n) * size);
            uint32_t left = run * size;
            while (left >= 16u)
            {
                if (reg == UINT32_MAX)
                {
                    reg = tape_cc_xmm_alloc(cc);
                }
                if (held != operand || held_disp != from.disp)
                {
                    tape_v_move(cc, reg, 16, false, &from);
                    held = operand;
                    held_disp = from.disp;
                }
                tape_v_move(cc, reg, 16, true, &to);
                from.disp += 16;
                to.disp += 16;
                left -= 16u;
            }
            while (left != 0)
            {
                const uint32_t step = left >= 8u ? 8u : (left >= 4u ? 4u : (left >= 2u ? 2u : 1u));
                tape_x_rm(cc, loads[step], TAPE_R11, &from, 0);
                tape_x_rm(cc, stores[step], TAPE_R11, &to, 0);
                from.disp += (int32_t)step;
                to.disp += (int32_t)step;
                left -= step;
            }
        }
        k += run;
    }
    if (reg != UINT32_MAX)
    {
        cc->xmm_free |= 1u << reg;
    }
}

// __builtin_shufflevector(a, b, indices...): a packed shuffle where the selector fits (four 32-bit lanes, an unpack),
// otherwise its runs of elements (tape_cc_shuffle_runs).
static TapeValue tape_cc_vector_shuffle(TapeCC* cc, TapeValue* args, uint32_t argc)
{
    TapeValue result = { .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    if (__builtin_expect(cc->vector_narrowed != 0, 0) && argc == 1u && cc->vector_narrowed == (uint32_t)(args - cc->values) + 1u)
    {
        // A narrowing conversion's, which read the shuffle's other operand and selectors (tape_cc_vector_narrowing).
        cc->vector_narrowed = 0;
        result = args[0];
        args[0].kind = TAPE_VALUE_VOID;
        return result;
    }
    cc->vector_narrowed = 0;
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
    // A __builtin_convertvector's operand (the frame on top its: tape_cc_special) of a's first elements, fewer than 16
    // bytes of them (the intrinsic headers' _mm512_cvtepu8_epi64 and the like): no vector the path makes, so a's copy,
    // no object, stands for it, and the conversion converts the first elements of its register, as the full pipeline
    // fuses the pair (check_lower_vector_builtin). The frame keeps their count and the copy's slot and type, by which
    // the conversion knows the copy where nothing else took it (b's value is unread: its effects were made).
    TapeOp* const frame = cc->otop;
    bool prefix = count * size < 16u && frame->kind == TAPE_OP_PAREN && frame->token == TAPE_KW_CONVERTVECTOR;
    for (uint32_t k = 0; k < count && prefix; k += 1)
    {
        prefix = tape_cc_shuffle_selector(cc, args + 2u + k, n) && args[2u + k].imm == (int64_t)k;
    }
    if (prefix)
    {
        const uint32_t wide = tape_cc_unqualified(args[0].type);
        tape_cc_release(cc, args + 1);
        args[1].kind = TAPE_VALUE_VOID;
        const uint32_t reg = tape_v_to_reg(cc, args, bytes);
        if (cc->bail == NULL)
        {
            tape_v_result(cc, &result, wide, reg, bytes);
            result.flags |= BUSTER_TAPE_VALUE_TEMPORARY;
            frame->a = count;
            frame->b = (uint32_t)result.disp;
            frame->c = wide;
        }
        return result;
    }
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
    const uint32_t unpack = tape_cc_shuffle_unpack(args + 2u, count, n, size, bytes);
    const uint32_t needs = bytes == 64u ? BUSTER_C_TAPE_FEATURE_AVX512F | (size <= 2u ? BUSTER_C_TAPE_FEATURE_AVX512BW : 0u) : (bytes == 32u ? BUSTER_C_TAPE_FEATURE_AVX2 : 0u);
    if (unpack != 0 && tape_cc_target_holds(cc, needs))
    {
        // PUNPCKL/H (#3817): EVEX's of quadwords is W1.
        const uint32_t reg = tape_v_to_reg(cc, args, bytes);
        const uint32_t other = tape_v_to_reg(cc, args + 1, bytes);
        tape_v_op(cc, TAPE_V_OP(1, 1, (uint32_t)(bytes == 64u && size == 8u), unpack), bytes, reg, other, TAPE_V_NO_IMM);
        cc->xmm_free |= 1u << other;
        tape_v_result(cc, &result, type, reg, bytes);
        return result;
    }
    const int32_t slot = tape_cc_temp_slot(cc, count * size, 16);
    TapeValue target = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
    tape_cc_ready(cc, args);
    tape_cc_ready(cc, args + 1);
    tape_cc_shuffle_runs(cc, args, &target, count, n, size);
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
    const bool known = tape_cc_vector_all_known(cc, args, argc);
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
    else if (result.kind != TAPE_VALUE_VOID && known && tape_cc_class(cc, result.type) == TAPE_CLASS_RECORD)
    {
        tape_cc_vector_mark(cc, &result);
    }
    else if (result.kind != TAPE_VALUE_VOID && known && builtin != TAPE_VB_XGETBV)
    {
        // (xgetbv reads the processor's state, which clang doesn't evaluate: #4252, main.c's AVX-512 check.)
        tape_cc_bail(cc, "a scalar a vector builtin gives of operands clang may know, and fold");
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The x86 builtins of the lowering's rows (#4252).
//
// A name no declaration binds that clang's record and the full pipeline's table of rows know (CTapeRequest.x86_builtin)
// is bound for the rest of the unit. Its call checks its arguments against clang's prototype, asks for its row with
// the constants among them (CTapeRequest.x86_row: the records the full pipeline makes of it, in the function's target),
// puts each operand in a register of its own, and writes the records' code with those registers (CTapeRequest.x86_code).
// So a builtin's instructions are the full pipeline's, and the path knows none of them.

#define BUSTER_TAPE_X86_BOUND 2048u

typedef struct TapeX86Bound TapeX86Bound;
struct TapeX86Bound
{
    CTapeX86Builtin builtin;
    uint32_t result;
    uint32_t params[BUSTER_C_TAPE_X86_ARGUMENTS];
    uint8_t count;
    uint8_t constants;         // the parameters whose argument clang wants an integer constant expression for
    uint8_t read;              // 0 the prototype isn't read yet, 1 it is, 2 the path doesn't read it
};

static __attribute__((noinline, cold)) bool tape_cc_x86_bind(TapeCC* cc, TapeValue* v, uint32_t ident)
{
    const TapeIdents* const names = cc->tape->names;
    CTapeX86Builtin builtin;
    bool bound = false;
    if (cc->request->x86_builtin != NULL && cc->request->x86_builtin(cc->request->feature_context, (const uint8_t*)tape_ident_text(names, ident), tape_ident_length(names, ident), &builtin))
    {
        if (cc->x86_bound == NULL)
        {
            cc->x86_bound = (TapeX86Bound*)tape_arena_span(cc->arena, BUSTER_TAPE_X86_BOUND * sizeof(TapeX86Bound));
        }
        if (cc->x86_bound == NULL || cc->x86_bound_count >= BUSTER_TAPE_X86_BOUND)
        {
            tape_cc_bail(cc, "more x86 builtins than the path binds");
        }
        else
        {
            const uint32_t index = cc->x86_bound_count;
            const TapeValue value = { .type = BUSTER_TAPE_T_UNSUPPORTED, .kind = TAPE_VALUE_BUILTIN, .imm = (int64_t)(TAPE_BUILTIN_ROW | (builtin.pure ? TAPE_BUILTIN_ROW_PURE : 0u) | index) };
            cc->x86_bound[index] = (TapeX86Bound){ .builtin = builtin };
            cc->x86_bound_count = index + 1u;
            cc->bindings[ident] = value;
            *v = value;
            bound = true;
        }
    }
    return bound;
}

// clang's prototype of a builtin (Builtins.def's encoding) as the path's types: the result, then each parameter. A
// type is its prefixes (V and a count: a vector of as many; I: an integer constant expression is required; U, S: the
// sign; O: long long), its base (v void, c char, s short, i int, f float, d double) and its suffixes (C: const, *: a
// pointer to it). Any other letter is a type the path doesn't read.
static __attribute__((noinline, cold)) void tape_cc_x86_prototype(TapeCC* cc, TapeX86Bound* entry)
{
    const char* const text = entry->builtin.descriptor;
    const uint32_t length = entry->builtin.descriptor_length;
    uint32_t at = 0;
    uint32_t count = 0;
    bool read = length != 0;
    while (read && at < length)
    {
        uint32_t lanes = 0;
        bool is_unsigned = false;
        bool is_signed = false;
        bool is_wide = false;
        bool constant = false;
        bool prefix = true;
        while (prefix && at < length)
        {
            const char c = text[at];
            if (c == 'V' && lanes == 0)
            {
                at += 1;
                while (at < length && text[at] >= '0' && text[at] <= '9' && lanes < 1024u)
                {
                    lanes = lanes * 10u + (uint32_t)(text[at] - '0');
                    at += 1;
                }
                read = read && lanes != 0;
                prefix = lanes != 0;
            }
            else if (c == 'I' || c == 'U' || c == 'S' || c == 'O')
            {
                constant = constant || c == 'I';
                is_unsigned = is_unsigned || c == 'U';
                is_signed = is_signed || c == 'S';
                is_wide = is_wide || c == 'O';
                at += 1;
            }
            else
            {
                prefix = false;
            }
        }
        const char base = at < length ? text[at] : 0;
        uint32_t type = BUSTER_TAPE_T_UNSUPPORTED;
        at += 1;
        switch (base)
        {
            case 'v': type = BUSTER_TAPE_T_VOID; break;
            case 'c': type = BUSTER_TAPE_TYPE(is_unsigned ? TAPE_BASIC_UCHAR : (is_signed ? TAPE_BASIC_SCHAR : TAPE_BASIC_CHAR)); break;
            case 's': type = BUSTER_TAPE_TYPE(is_unsigned ? TAPE_BASIC_USHORT : TAPE_BASIC_SHORT); break;
            case 'i': type = is_wide ? (is_unsigned ? BUSTER_TAPE_T_ULLONG : BUSTER_TAPE_T_LLONG) : (is_unsigned ? BUSTER_TAPE_T_UINT : BUSTER_TAPE_T_INT); break;
            case 'f': type = BUSTER_TAPE_T_FLOAT; break;
            case 'd': type = BUSTER_TAPE_T_DOUBLE; break;
            default: read = false; break;
        }
        // (A sign or a width only an int's or a char's has.)
        read = read && (!is_wide || base == 'i') && (!(is_unsigned || is_signed) || base == 'c' || base == 's' || base == 'i');
        if (read && lanes != 0)
        {
            type = base == 'v' ? BUSTER_TAPE_T_UNSUPPORTED : tape_cc_vector_type(cc, type, lanes);
            read = type != BUSTER_TAPE_T_UNSUPPORTED && tape_cc_class(cc, type) == TAPE_CLASS_RECORD;
        }
        bool suffix = true;
        while (read && suffix && at < length)
        {
            if (text[at] == 'C')
            {
                type = tape_cc_qualify(cc, type, BUSTER_TAPE_QUALIFIER_CONST);
                at += 1;
            }
            else if (text[at] == '*')
            {
                type = tape_cc_pointer_to(cc, type);
                at += 1;
            }
            else
            {
                suffix = false;
            }
        }
        const uint32_t cls = read ? tape_cc_class(cc, type) : (uint32_t)TAPE_CLASS_UNSUPPORTED;
        if (count == 0)
        {
            entry->result = type;
            read = read && !constant && (cls == TAPE_CLASS_VOID || cls == TAPE_CLASS_RECORD || tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR));
        }
        else if (count - 1u < BUSTER_C_TAPE_X86_ARGUMENTS)
        {
            entry->params[count - 1u] = type;
            entry->constants |= (uint8_t)(constant ? 1u << (count - 1u) : 0u);
            read = read && (cls == TAPE_CLASS_RECORD || tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR)) && (!constant || tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER));
        }
        else
        {
            read = false;
        }
        count += 1;
    }
    entry->count = (uint8_t)(count != 0 ? count - 1u : 0u);
    entry->read = read && count != 0 && cc->bail == NULL ? 1u : 2u;
}

// A row's code (CTapeX86Row), its operands the values `operands`, each at its type `types` (a vector's, an integer's, a
// pointer's or a floating one's): the value of `result_type` it leaves, or the unit leaves where the row isn't one of
// those operands and that result, or takes more registers than the temporaries.
static __attribute__((noinline, cold)) TapeValue tape_cc_row_run(TapeCC* cc, const CTapeX86Row* row, TapeValue** operands, const uint32_t* types, uint32_t count, uint32_t result_type)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    uint8_t classes[BUSTER_C_TAPE_X86_OPERANDS] = { 0 };
    uint32_t general = 0;
    uint32_t floating = 0;
    bool matches = count == row->operand_count && count <= BUSTER_C_TAPE_X86_OPERANDS && row->vectors <= BUSTER_C_TAPE_X86_VECTORS && row->scratch <= BUSTER_C_TAPE_X86_SCRATCH;
    for (uint32_t j = 0; j < count && matches; j += 1)
    {
        const uint32_t to = tape_cc_class(cc, types[j]);
        const bool is_floating = ((row->operand_floating >> j) & 1u) != 0;
        const uint32_t bytes = row->operand_bytes[j];
        matches = to == TAPE_CLASS_RECORD ? (bytes == tape_cc_size(cc, types[j]) && tape_cc_is_vector(cc, types[j])) :
                                            (bytes == 0u && tape_class_in(to, BUSTER_TAPE_CLASSES_SCALAR) && is_floating == tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT));
        general += (uint32_t)tape_class_in(to, BUSTER_TAPE_CLASSES_GP);
        floating += (uint32_t)tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT);
        classes[j] = (uint8_t)to;
    }
    const uint32_t result_class = tape_cc_class(cc, result_type);
    const uint32_t result_bytes = row->result_bytes;
    switch (row->result)
    {
        case C_TAPE_X86_RESULT_VOID: matches = matches && result_class == TAPE_CLASS_VOID; break;
        case C_TAPE_X86_RESULT_VECTOR: matches = matches && result_class == TAPE_CLASS_RECORD && tape_cc_size(cc, result_type) == result_bytes && row->vectors != 0; break;
        case C_TAPE_X86_RESULT_INTEGER: matches = matches && tape_class_in(result_class, BUSTER_TAPE_CLASSES_INTEGER) && (result_bytes == 1u || result_bytes == 2u || result_bytes == 4u || result_bytes == 8u); break;
        case C_TAPE_X86_RESULT_FLOAT: matches = matches && result_class == TAPE_CLASS_F32; break;
        case C_TAPE_X86_RESULT_DOUBLE: matches = matches && result_class == TAPE_CLASS_F64; break;
        default: matches = false; break;
    }
    const bool scalar = row->result == C_TAPE_X86_RESULT_INTEGER || row->result == C_TAPE_X86_RESULT_FLOAT || row->result == C_TAPE_X86_RESULT_DOUBLE;
    bool known = count != 0;
    for (uint32_t j = 0; j < count && known; j += 1)
    {
        known = tape_cc_vector_known(cc, operands[j]);
    }
    if (!matches)
    {
        tape_cc_bail(cc, "an x86 row whose operands and result aren't its operation's");
    }
    else if (general + row->scratch + 1u > 7u || row->vectors + floating + 1u > 15u)
    {
        tape_cc_bail(cc, "an x86 row that takes more registers than the path's temporaries");
    }
    else if (known && scalar)
    {
        tape_cc_bail(cc, "a scalar an x86 row gives of operands clang may know, and fold");
    }
    else if (cc->request->x86_code == NULL)
    {
        tape_cc_bail(cc, "an x86 row without the driver's encoder");
    }
    if (cc->bail == NULL)
    {
        // Each operand in a register of its own: a vector's by its operand's number, the row's vector role; an
        // integer's at its type, widened to 32 bits (the full pipeline's check_lower_x86_operand_class), with the
        // register's other bits its extension; a floating one's as it is.
        CTapeX86Registers registers;
        memset(&registers, 0, sizeof(registers));
        uint32_t vectors_held = 0;
        uint32_t xmm_held = 0;
        uint32_t gp_held = 0;
        uint32_t first_general = UINT32_MAX;
        uint32_t first_floating = UINT32_MAX;
        for (uint32_t j = 0; j < count && cc->bail == NULL; j += 1)
        {
            TapeValue* const v = operands[j];
            const uint32_t to = classes[j];
            if (to == TAPE_CLASS_RECORD)
            {
                const uint32_t reg = tape_v_to_reg(cc, v, row->operand_bytes[j]);
                registers.vectors[j] = (uint8_t)reg;
                vectors_held |= 1u << j;
                xmm_held |= 1u << reg;
            }
            else if (tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
            {
                tape_cc_to_xmm(cc, v, to);
                registers.operands[j] = v->reg;
                xmm_held |= 1u << v->reg;
                first_floating = first_floating == UINT32_MAX ? v->reg : first_floating;
                v->kind = TAPE_VALUE_VOID;
            }
            else
            {
                const uint32_t from = tape_cc_class(cc, v->type);
                const uint32_t narrow = to == TAPE_CLASS_PTR ? (uint32_t)TAPE_CLASS_U64 : to;
                const uint32_t wide = tape_class_sizes[narrow] == 8u ? narrow : (tape_class_in(narrow, BUSTER_TAPE_CLASSES_SIGNED) ? (uint32_t)TAPE_CLASS_I32 : (uint32_t)TAPE_CLASS_U32);
                if (to != TAPE_CLASS_PTR && from != to)
                {
                    tape_cc_convert(cc, v, from, types[j]);
                }
                tape_cc_arith_reg(cc, v, narrow, wide);
                if (v->kind == TAPE_VALUE_REG)
                {
                    tape_cc_clean(cc, v, wide);
                    registers.operands[j] = v->reg;
                    gp_held |= 1u << v->reg;
                    first_general = first_general == UINT32_MAX ? v->reg : first_general;
                    v->kind = TAPE_VALUE_VOID;
                }
                else if (cc->bail == NULL)
                {
                    tape_cc_bail(cc, "an x86 row's integer operand the path doesn't put in a register");
                }
            }
        }
        // The row's other registers: its vector roles that are no operand's, its scratch, and its result's where no
        // operand's register is the result's (Tier 0's: an integer result takes the first integer operand's, a floating
        // one the first floating operand's).
        for (uint32_t k = 0; k < row->vectors && cc->bail == NULL; k += 1)
        {
            if (((vectors_held >> k) & 1u) == 0)
            {
                const uint32_t reg = tape_cc_xmm_alloc(cc);
                registers.vectors[k] = (uint8_t)reg;
                xmm_held |= 1u << reg;
            }
        }
        for (uint32_t k = 0; k < row->scratch && cc->bail == NULL; k += 1)
        {
            const uint32_t reg = tape_cc_gp_alloc(cc);
            registers.scratch[k] = (uint8_t)reg;
            gp_held |= 1u << reg;
        }
        if (row->result == C_TAPE_X86_RESULT_INTEGER && cc->bail == NULL)
        {
            const uint32_t reg = first_general != UINT32_MAX ? first_general : tape_cc_gp_alloc(cc);
            registers.integer_result = (uint8_t)reg;
            gp_held |= 1u << reg;
        }
        if ((row->result == C_TAPE_X86_RESULT_FLOAT || row->result == C_TAPE_X86_RESULT_DOUBLE) && cc->bail == NULL)
        {
            const uint32_t reg = first_floating != UINT32_MAX ? first_floating : tape_cc_xmm_alloc(cc);
            registers.floating_result = (uint8_t)reg;
            xmm_held |= 1u << reg;
        }
        uint8_t code[BUSTER_C_TAPE_X86_CODE];
        const int32_t length = cc->bail == NULL ? cc->request->x86_code(cc->request->feature_context, row, &registers, code) : 0;
        if (length < 0)
        {
            tape_cc_bail(cc, "an x86 row the path doesn't encode");
        }
        else if (cc->bail == NULL)
        {
            memcpy(cc->cp, code, (size_t)length);
            cc->cp += length;
            // The result; every other register is free again.
            if (row->result == C_TAPE_X86_RESULT_VECTOR)
            {
                xmm_held &= ~(1u << registers.vectors[0]);
                tape_v_result(cc, &result, result_type, registers.vectors[0], result_bytes);
                if (known)
                {
                    tape_cc_vector_mark(cc, &result);
                }
            }
            else if (row->result == C_TAPE_X86_RESULT_INTEGER)
            {
                // The row's integer: of its bytes and sign, the register's bits past it unspecified.
                const uint32_t reg = registers.integer_result;
                const uint32_t row_class = result_bytes == 8u ? (row->result_signed ? TAPE_CLASS_I64 : TAPE_CLASS_U64) : (result_bytes == 4u ? (row->result_signed ? TAPE_CLASS_I32 : TAPE_CLASS_U32) :
                                           (result_bytes == 2u ? (row->result_signed ? TAPE_CLASS_I16 : TAPE_CLASS_U16) : (row->result_signed ? TAPE_CLASS_I8 : TAPE_CLASS_U8)));
                gp_held &= ~(1u << reg);
                result = (TapeValue){ .type = tape_class_types[row_class], .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg, .flags = (uint8_t)(result_bytes <= 4u ? BUSTER_TAPE_VALUE_DIRTY : 0u) };
                if (row->zero_test)
                {
                    // Whether the row's value is 0, as an int: test, sete, movzx.
                    tape_cc_clean(cc, &result, row_class);
                    tape_x_rr(cc, 0x85 | (result_bytes == 8u ? BUSTER_TAPE_X_W : 0u), reg, reg);
                    tape_x_rr(cc, 0x94 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, 0, reg);
                    tape_x_rr(cc, 0xb6 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_BYTE_RM, reg, reg);
                    result = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_REG, .reg = (uint8_t)reg };
                    tape_cc_convert(cc, &result, TAPE_CLASS_I32, result_type);
                }
                else
                {
                    tape_cc_convert(cc, &result, row_class, result_type);
                }
            }
            else if (row->result == C_TAPE_X86_RESULT_FLOAT || row->result == C_TAPE_X86_RESULT_DOUBLE)
            {
                xmm_held &= ~(1u << registers.floating_result);
                result = (TapeValue){ .type = result_type, .kind = TAPE_VALUE_XMM, .reg = registers.floating_result };
            }
            cc->xmm_free |= xmm_held;
            cc->gp_free |= gp_held & BUSTER_TAPE_GP_TEMPS;
        }
    }
    return result;
}

// The function's target attribute's string for the driver's rows (none: the unit's target).
static inline const uint8_t* tape_cc_row_target(const TapeCC* cc, uint32_t* length)
{
    const uint32_t string = (uint32_t)(cc->function_target >> 32);
    const TapeString* const target = string != 0 ? cc->tape->strings + (string - 1u) : NULL;
    *length = target != NULL ? target->length : 0u;
    return target != NULL ? (const uint8_t*)cc->tape->string_bytes + target->offset : NULL;
}

static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_row(TapeCC* cc, uint32_t index, TapeValue* args, uint32_t argc, uint32_t ice)
{
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    TapeX86Bound* const entry = cc->x86_bound + index;
    if (entry->read == 0)
    {
        tape_cc_x86_prototype(cc, entry);
    }
    int64_t constants[BUSTER_C_TAPE_X86_ARGUMENTS] = { 0 };
    uint32_t constant_bits = 0;
    if (entry->read != 1u)
    {
        tape_cc_bail(cc, "an x86 builtin whose prototype the path doesn't read");
    }
    else if (cc->constant != 0)
    {
        tape_cc_bail(cc, "an x86 builtin in a constant expression");
    }
    else if (argc != entry->count)
    {
        tape_cc_bail(cc, "an x86 builtin's argument count");
    }
    // The arguments against the prototype, as a call's are against its parameters; a constant converted to its
    // parameter's type.
    for (uint32_t i = 0; i < argc && cc->bail == NULL; i += 1)
    {
        TapeValue* const v = args + i;
        const uint32_t from = tape_cc_decay(cc, v);
        const uint32_t to_type = entry->params[i];
        const uint32_t to = tape_cc_class(cc, to_type);
        if (v->kind == TAPE_VALUE_FLAGS)
        {
            tape_cc_flags_to_reg(cc, v);
        }
        if (to == TAPE_CLASS_RECORD)
        {
            if (from != TAPE_CLASS_RECORD || !tape_cc_is_vector(cc, v->type) || tape_cc_size(cc, v->type) != tape_cc_size(cc, to_type))
            {
                tape_cc_bail(cc, "an x86 builtin's argument that isn't a vector of its parameter's size");
            }
        }
        else if (to == TAPE_CLASS_PTR)
        {
            if (from != TAPE_CLASS_PTR)
            {
                tape_cc_bail(cc, "an x86 builtin's argument that isn't a pointer, for a pointer's parameter");
            }
            else if (BUSTER_TAPE_POINTERS_DIFFER(v->type, to_type, from))
            {
                tape_cc_qualifier_check(cc, v, to_type);
            }
        }
        else if (tape_class_in(to, BUSTER_TAPE_CLASSES_FLOAT))
        {
            if (from != to)
            {
                tape_cc_bail(cc, "an x86 builtin's argument of another type than its floating parameter's");
            }
        }
        else if (!tape_class_in(from, BUSTER_TAPE_CLASSES_INTEGER))
        {
            tape_cc_bail(cc, "an x86 builtin's argument that isn't an integer, for an integer's parameter");
        }
        else
        {
            if (BUSTER_TAPE_TYPES_DIFFER(v->type, to_type))
            {
                if (BUSTER_TAPE_CONVERSION_TARGET(from, to) && BUSTER_TAPE_CONVERSION_SUSPECT(v, from, to, 0u))
                {
                    tape_cc_conversion_check(cc, v, to_type, 0u, BUSTER_TAPE_GATE_EVALUATED);
                }
                if (BUSTER_TAPE_ENUMS_DIFFER(v->type, to_type))
                {
                    tape_cc_enum_conversion(cc, v->type, to_type);
                }
            }
            if (v->kind == TAPE_VALUE_IMM)
            {
                tape_cc_convert(cc, v, from, to_type);
                constants[i] = tape_imm_normalize(to, v->imm);
                constant_bits |= v->kind == TAPE_VALUE_IMM ? 1u << i : 0u;
            }
            if (((entry->constants >> i) & 1u) != 0 && ((constant_bits >> i) & 1u) == 0)
            {
                tape_cc_bail(cc, "an x86 builtin's argument that isn't the integer constant its parameter wants");
            }
            else if (((entry->constants >> i) & 1u) != 0 && ((ice >> i) & 1u) == 0)
            {
                // A constant the path folds that is no integer constant expression (tape_cc_ice_scan): clang's error.
                tape_cc_bail(cc, "an x86 builtin's constant argument that isn't an integer constant expression");
            }
        }
    }
    // The row, in the function's target.
    CTapeX86Row row;
    memset(&row, 0, sizeof(row));
    if (cc->bail == NULL)
    {
        uint32_t target_length = 0;
        const uint8_t* const target = tape_cc_row_target(cc, &target_length);
        const char* const reason = cc->request->x86_row == NULL ? "an x86 builtin without the driver's rows" :
            cc->request->x86_row(cc->request->feature_context, &entry->builtin, target, target_length, constants, constant_bits, argc, &row);
        if (reason != NULL)
        {
            tape_cc_bail(cc, reason);
        }
    }
    // Its operands are the arguments but its immediates, in order.
    TapeValue* operands[BUSTER_C_TAPE_X86_ARGUMENTS] = { 0 };
    uint32_t types[BUSTER_C_TAPE_X86_ARGUMENTS] = { 0 };
    uint32_t operand_count = 0;
    for (uint32_t i = 0; i < argc; i += 1)
    {
        if (((row.immediates >> i) & 1u) == 0)
        {
            operands[operand_count] = args + i;
            types[operand_count] = entry->params[i];
            operand_count += 1;
        }
    }
    if (cc->bail == NULL)
    {
        result = tape_cc_row_run(cc, &row, operands, types, operand_count, entry->result);
    }
    return result;
}

#endif
