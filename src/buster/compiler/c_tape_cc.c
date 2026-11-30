// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's generator (#3743): reads the tape once, in order, and writes x86-64 System V code and an ELF64
// relocatable object. Included by c_tape.c after the front (c_tape_front.c).
//
// Its parts, each a file included here:
//   c_tape_elf.c       the object: sections, symbols, relocations, the file
//   c_tape_x86.c       values, the generator's state, instructions, jumps, registers
//   c_tape_types.c     types, bindings, declaration specifiers and declarators
//   c_tape_values.c    loads, conversions, stores, operators
//   c_tape_expr.c      expressions and calls
// and here:
//   tape_cc_init                               the tables and the names the generator knows
//   tape_cc_constant, tape_cc_initializer      constant expressions and initializers
//   tape_cc_declare_*, tape_cc_declaration     declarations, at file scope and in blocks
//   tape_cc_function                           a function: its frame, its statements
//   tape_cc_compile                            the unit
//
// A unit is compiled as it streams: a declaration when its tokens arrive, a function's code while its body is read,
// with nothing kept of the tokens but a for statement's third expression. Whatever the generator doesn't support
// sets a reason (tape_cc_bail) and the unit leaves the path: no diagnostics are made here.

#ifndef BUSTER_C_TAPE_CC_C
#define BUSTER_C_TAPE_CC_C

#include "buster/compiler/c_tape_expr.c"

#define BUSTER_TAPE_TYPES_MAX (UINT32_C(1) << 21)
#define BUSTER_TAPE_MEMBERS_MAX (UINT32_C(1) << 21)
#define BUSTER_TAPE_PARAMS_MAX (UINT32_C(1) << 22)
#define BUSTER_TAPE_UNDO_MAX (UINT32_C(1) << 18)
#define BUSTER_TAPE_LABELS_MAX (UINT32_C(1) << 14)
#define BUSTER_TAPE_CASES_MAX (UINT32_C(1) << 20)
#define BUSTER_TAPE_REPLAY_MAX (UINT32_C(1) << 20)
#define BUSTER_TAPE_PARAM_NAMES 256u
// The deferred bodies' tables (tape_cc_defer): address space alone until a unit defers one.
#define BUSTER_TAPE_DEFERRED_MAX (UINT32_C(1) << 17)
#define BUSTER_TAPE_DEFERRED_TOKENS (UINT32_C(1) << 25)
#define BUSTER_TAPE_DEFERRED_NAMES (UINT32_C(1) << 20)
// A function gives up when its code comes this close to .text's end.
#define BUSTER_TAPE_TEXT_MARGIN (UINT64_C(1) << 24)

typedef enum TapeControlKind
{
    TAPE_CONTROL_FUNCTION,
    TAPE_CONTROL_BLOCK,
    TAPE_CONTROL_IF,           // a: the jumps to its else or its end
    TAPE_CONTROL_ELSE,         // a: the jump over the else
    TAPE_CONTROL_WHILE,
    TAPE_CONTROL_DO,
    TAPE_CONTROL_FOR,          // a: its third expression's first replay token; b: the replay's length before it; c: 1 if it has one
    TAPE_CONTROL_SWITCH        // a: the jump to the dispatch; b: the first of its cases; c: the value's slot; top: default + 1
} TapeControlKind;

static bool tape_cc_init(TapeCC* cc, Tape* tape, TapeArena* arena, const CDirectRequest* request, TapeCompiled* compiled)
{
    cc->tape = tape;
    cc->compiled = compiled;
    cc->request = request;
    cc->pic = request != NULL && request->pic;
    cc->unsigned_char = request != NULL && request->unsigned_char;
    cc->ident_capacity = BUSTER_TAPE_IDENT_SLOTS_MAX;
    cc->bindings = (TapeValue*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * sizeof(TapeValue));
    cc->tags = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u);
    cc->globals = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_IDENT_SLOTS_MAX * 4u);
    cc->types = (TapeType*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_TYPES_MAX * sizeof(TapeType));
    cc->type_classes = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_TYPES_MAX);
    cc->type_capacity = BUSTER_TAPE_TYPES_MAX;
    cc->members = (TapeMember*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_MEMBERS_MAX * sizeof(TapeMember));
    cc->member_capacity = BUSTER_TAPE_MEMBERS_MAX;
    cc->member_slots = (TapeMemberSlot*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_MEMBER_SLOTS_MAX * sizeof(TapeMemberSlot));
    cc->member_slots_other = (TapeMemberSlot*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_MEMBER_SLOTS_MAX * sizeof(TapeMemberSlot));
    cc->member_slot_mask = BUSTER_TAPE_MEMBER_SLOTS_FIRST - 1u;
    cc->params = (uint32_t*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_PARAMS_MAX * 4u);
    cc->param_capacity = BUSTER_TAPE_PARAMS_MAX;
    cc->param_names = (uint32_t*)tape_arena_span(arena, BUSTER_TAPE_PARAM_NAMES * 4u);
    cc->undo = (TapeUndo*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_UNDO_MAX * sizeof(TapeUndo));
    cc->undo_capacity = BUSTER_TAPE_UNDO_MAX;
    cc->controls = (TapeControl*)tape_arena_span(arena, BUSTER_TAPE_CONTROL_STACK * sizeof(TapeControl));
    cc->labels = (TapeLabel*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_LABELS_MAX * sizeof(TapeLabel));
    cc->label_capacity = BUSTER_TAPE_LABELS_MAX;
    cc->cases = (TapeCase*)tape_arena_span(arena, (uint64_t)BUSTER_TAPE_CASES_MAX * sizeof(TapeCase));
    cc->case_capacity = BUSTER_TAPE_CASES_MAX;
    cc->replay_kinds = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_REPLAY_MAX + BUSTER_TAPE_WINDOW_PAD);
    cc->replay_data = (uint32_t*)tape_arena_span(arena, ((uint64_t)BUSTER_TAPE_REPLAY_MAX + BUSTER_TAPE_WINDOW_PAD) * 4u);
    cc->replay_capacity = BUSTER_TAPE_REPLAY_MAX;
    cc->replay_pairs = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_REPLAY_MAX + 2u * BUSTER_TAPE_WINDOW_PAD);
    cc->window_pairs = (uint8_t*)tape_arena_span(arena, BUSTER_TAPE_WINDOW_PAIRS_MAX + 2u * BUSTER_TAPE_WINDOW_PAD);
    bool ok = cc->replay_pairs != NULL && cc->window_pairs != NULL && cc->bindings != NULL && cc->tags != NULL && cc->globals != NULL && cc->types != NULL && cc->type_classes != NULL && cc->members != NULL && cc->member_slots != NULL && cc->member_slots_other != NULL &&
              cc->params != NULL && cc->param_names != NULL && cc->undo != NULL && cc->controls != NULL && cc->labels != NULL && cc->cases != NULL && cc->replay_kinds != NULL && cc->replay_data != NULL;
    if (ok)
    {
        cc->tape = tape;
        tape_cc_window(cc);
        cc->pos = 0;
        cc->hold = UINT32_MAX;
        cc->text = compiled->sections[TAPE_SECTION_TEXT].bytes;
        cc->cp = cc->text;
        cc->text_limit = cc->text + compiled->sections[TAPE_SECTION_TEXT].capacity - BUSTER_TAPE_TEXT_MARGIN;
        cc->vtop = cc->values;
        cc->otop = cc->ops;
        cc->ops[0] = (TapeOp){ .kind = TAPE_OP_BASE, .prec = 0 };
        cc->gp_free = BUSTER_TAPE_GP_TEMPS;
        cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
        cc->arena = arena;

        // The basic types, at their indices.
        static const struct
        {
            uint8_t cls;
            uint8_t size;
        } basics[TAPE_BASIC_COUNT] = {
            [TAPE_BASIC_VOID] = { TAPE_CLASS_VOID, 1 },
            [TAPE_BASIC_BOOL] = { TAPE_CLASS_BOOL, 1 },
            [TAPE_BASIC_CHAR] = { TAPE_CLASS_I8, 1 },
            [TAPE_BASIC_SCHAR] = { TAPE_CLASS_I8, 1 },
            [TAPE_BASIC_UCHAR] = { TAPE_CLASS_U8, 1 },
            [TAPE_BASIC_SHORT] = { TAPE_CLASS_I16, 2 },
            [TAPE_BASIC_USHORT] = { TAPE_CLASS_U16, 2 },
            [TAPE_BASIC_INT] = { TAPE_CLASS_I32, 4 },
            [TAPE_BASIC_UINT] = { TAPE_CLASS_U32, 4 },
            [TAPE_BASIC_LONG] = { TAPE_CLASS_I64, 8 },
            [TAPE_BASIC_ULONG] = { TAPE_CLASS_U64, 8 },
            [TAPE_BASIC_LLONG] = { TAPE_CLASS_I64, 8 },
            [TAPE_BASIC_ULLONG] = { TAPE_CLASS_U64, 8 },
            [TAPE_BASIC_FLOAT] = { TAPE_CLASS_F32, 4 },
            [TAPE_BASIC_DOUBLE] = { TAPE_CLASS_F64, 8 },
            [TAPE_BASIC_LDOUBLE] = { TAPE_CLASS_F80, 16 },
            [TAPE_BASIC_UNSUPPORTED] = { TAPE_CLASS_UNSUPPORTED, 16 },
            [TAPE_BASIC_INT128] = { TAPE_CLASS_I128, 16 },
            [TAPE_BASIC_UINT128] = { TAPE_CLASS_U128, 16 },
        };
        for (uint32_t i = 0; i <= TAPE_BASIC_UINT128; i += 1)
        {
            const uint32_t cls = i == TAPE_BASIC_CHAR && cc->unsigned_char ? (uint32_t)TAPE_CLASS_U8 : basics[i].cls;
            cc->types[i] = (TapeType){ .kind = TAPE_TYPE_BASIC, .flags = (uint8_t)(i == TAPE_BASIC_VOID ? 0 : BUSTER_TAPE_TYPE_COMPLETE), .abi = BUSTER_TAPE_ABI_MEMORY, .size = basics[i].size, .align = basics[i].size };
            cc->type_classes[i] = (uint8_t)cls;
        }
        // __builtin_va_list: an array of one record of 24 bytes.
        cc->types[TAPE_BASIC_VA_TAG] = (TapeType){ .kind = TAPE_TYPE_STRUCT, .flags = BUSTER_TAPE_TYPE_COMPLETE, .abi = BUSTER_TAPE_ABI_MEMORY, .size = 24, .align = 8 };
        cc->type_classes[TAPE_BASIC_VA_TAG] = TAPE_CLASS_RECORD;
        cc->types[TAPE_BASIC_VA_LIST] = (TapeType){ .kind = TAPE_TYPE_ARRAY, .flags = BUSTER_TAPE_TYPE_COMPLETE, .abi = BUSTER_TAPE_ABI_MEMORY, .size = 24, .align = 8, .inner = BUSTER_TAPE_TYPE(TAPE_BASIC_VA_TAG), .count = 1 };
        cc->type_classes[TAPE_BASIC_VA_LIST] = TAPE_CLASS_ARRAY;
        cc->type_count = TAPE_BASIC_COUNT;

        TapeIdents* const idents = &tape->idents;
        cc->id_va_list = tape_intern(idents, "__builtin_va_list", 17);
        cc->id_func = tape_intern(idents, "__func__", 8);
        cc->id_function = tape_intern(idents, "__FUNCTION__", 12);
        cc->id_pretty_function = tape_intern(idents, "__PRETTY_FUNCTION__", 19);
        cc->id_main = tape_intern(idents, "main", 4);
        ok = cc->id_va_list != 0 && cc->id_func != 0 && cc->id_function != 0 && cc->id_pretty_function != 0 && cc->id_main != 0;
        const uint32_t id_int128 = tape_intern(idents, "__int128_t", 10);
        const uint32_t id_uint128 = tape_intern(idents, "__uint128_t", 11);
        ok = ok && id_int128 != 0 && id_uint128 != 0;
        if (ok)
        {
            cc->bindings[cc->id_va_list] = (TapeValue){ .type = BUSTER_TAPE_T_VA_LIST, .kind = TAPE_VALUE_TYPEDEF };
            cc->bindings[id_int128] = (TapeValue){ .type = BUSTER_TAPE_T_INT128, .kind = TAPE_VALUE_TYPEDEF };
            cc->bindings[id_uint128] = (TapeValue){ .type = BUSTER_TAPE_T_UINT128, .kind = TAPE_VALUE_TYPEDEF };
        }
        for (uint32_t i = 0; i < BUSTER_TAPE_BUILTIN_NAMES && ok; i += 1)
        {
            const uint32_t id = tape_intern(idents, tape_builtin_names[i].text, (uint32_t)strlen(tape_builtin_names[i].text));
            ok = id != 0;
            if (ok)
            {
                cc->bindings[id] = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_BUILTIN, .imm = tape_builtin_names[i].builtin };
            }
        }
        for (uint32_t i = 0; i < BUSTER_TAPE_ATTRIBUTE_NAMES && ok; i += 1)
        {
            char wrapped[64];
            const uint32_t length = (uint32_t)strlen(tape_attribute_names[i].text);
            memcpy(wrapped, "__", 2);
            memcpy(wrapped + 2, tape_attribute_names[i].text, length);
            memcpy(wrapped + 2 + length, "__", 2);
            cc->attribute_ids[i * 2u] = tape_intern(idents, tape_attribute_names[i].text, length);
            cc->attribute_ids[i * 2u + 1u] = tape_intern(idents, wrapped, length + 4u);
            ok = cc->attribute_ids[i * 2u] != 0 && cc->attribute_ids[i * 2u + 1u] != 0;
        }
        for (uint32_t i = 0; i < BUSTER_TAPE_MODE_NAMES && ok; i += 1)
        {
            char wrapped[64];
            const uint32_t length = (uint32_t)strlen(tape_mode_names[i].text);
            memcpy(wrapped, "__", 2);
            memcpy(wrapped + 2, tape_mode_names[i].text, length);
            memcpy(wrapped + 2 + length, "__", 2);
            cc->mode_ids[i * 2u] = tape_intern(idents, tape_mode_names[i].text, length);
            cc->mode_ids[i * 2u + 1u] = tape_intern(idents, wrapped, length + 4u);
            ok = cc->mode_ids[i * 2u] != 0 && cc->mode_ids[i * 2u + 1u] != 0;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Constant expressions and initializers.

// An assignment-expression at the current token evaluated as a constant: an arithmetic constant (IMM) or an address
// constant (ADDR_GLOBAL). False, with the path left, for anything else.
static bool tape_cc_constant(TapeCC* cc, TapeValue* out)
{
    tape_cc_dead_enter(cc);
    cc->constant += 1;
    tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
    TapeValue* const v = cc->vtop;
    (void)tape_cc_decay(cc, v);
    cc->constant -= 1;
    const TapeValue value = *v;
    tape_cc_discard(cc, v);
    cc->vtop -= 1;
    tape_cc_dead_leave(cc);
    const bool ok = (value.kind == TAPE_VALUE_IMM || value.kind == TAPE_VALUE_ADDR_GLOBAL) && cc->bail == NULL;
    if (!ok)
    {
        tape_cc_bail(cc, "an expression that isn't a constant where one is needed");
    }
    *out = ok ? value : (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    return ok;
}

// An integer constant expression (a case's value, a static assertion's).
static int64_t tape_cc_constant_int(TapeCC* cc)
{
    TapeValue value;
    int64_t result = 0;
    if (tape_cc_constant(cc, &value))
    {
        if (value.kind != TAPE_VALUE_IMM || !tape_class_in(tape_cc_class(cc, value.type), BUSTER_TAPE_CLASSES_GP))
        {
            tape_cc_bail(cc, "an expression that isn't an integer constant where one is needed");
        }
        else
        {
            result = value.imm;
        }
    }
    return result;
}

// What an initializer fills: a local object at [rbp + base], or a static one at `offset` of a section.
typedef struct TapeInitTarget TapeInitTarget;
struct TapeInitTarget
{
    bool is_static;
    bool movable;              // a constant object in .rodata: an address in it moves it to .data.rel.ro
    int32_t base;
    uint32_t section;
    uint64_t offset;
    uint64_t size;             // the object's size so far (a static array without a size grows)
};

// A static object's bytes, with room up to `end` past its start.
static uint8_t* tape_cc_static_bytes(TapeCC* cc, TapeInitTarget* target, uint64_t end)
{
    TapeSectionBytes* const section = cc->compiled->sections + target->section;
    uint8_t* result = section->bytes + target->offset;
    if (end > target->size)
    {
        if (target->offset + end > section->capacity)
        {
            tape_cc_bail(cc, "a section is full");
            result = cc->compiled->scratch;
        }
        else
        {
            target->size = end;
            section->used = target->offset + end;
        }
    }
    return result;
}

// The top value stored into the sub-object of `type` at `offset` of the target, and popped.
static void tape_cc_init_store(TapeCC* cc, TapeInitTarget* target, uint32_t type, uint64_t offset, const TapeValue* constant)
{
    if (!target->is_static)
    {
        TapeValue place = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = target->base + (int32_t)offset };
        tape_cc_store(cc, &place, cc->vtop);
        cc->vtop -= 1;
    }
    else
    {
        TapeValue v = *constant;
        const uint32_t to = tape_cc_class(cc, type);
        const uint32_t from = tape_cc_class(cc, v.type);
        const uint32_t size = tape_cc_size(cc, type);
        if (v.kind == TAPE_VALUE_ADDR_GLOBAL)
        {
            if (size != 8u || !tape_class_in(to, BUSTER_TAPE_CLASSES_GP))
            {
                tape_cc_bail(cc, "an address in an initializer of an object that isn't pointer sized");
            }
            else
            {
                if (target->movable && target->section == TAPE_SECTION_RODATA)
                {
                    // The constant object has a relocation after all: it moves to .data.rel.ro.
                    TapeSectionBytes* const rodata = cc->compiled->sections + TAPE_SECTION_RODATA;
                    const uint64_t align = (target->offset & 15u) == 0 ? 16u : 8u;
                    const uint64_t moved = tape_object_reserve(cc->compiled, TAPE_SECTION_RELRO, target->size, (uint32_t)align);
                    if (moved != UINT64_MAX)
                    {
                        memcpy(cc->compiled->sections[TAPE_SECTION_RELRO].bytes + moved, rodata->bytes + target->offset, target->size);
                        memset(rodata->bytes + target->offset, 0, target->size);
                        rodata->used = target->offset;
                        target->section = TAPE_SECTION_RELRO;
                        target->offset = moved;
                    }
                }
                uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + 8u);
                memset(bytes + offset, 0, 8);
                tape_object_reloc(cc->compiled, target->section, target->offset + offset, v.sym, v.disp, R_X86_64_64);
            }
        }
        else if (to == TAPE_CLASS_BITFIELD)
        {
            const TapeType* const field = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
            if (!tape_class_in(from, BUSTER_TAPE_CLASSES_GP) || field->size > 4u)
            {
                tape_cc_bail(cc, "a bit-field initializer the path doesn't write");
            }
            else
            {
                uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + field->size);
                uint32_t unit = 0;
                memcpy(&unit, bytes + offset, field->size);
                const uint32_t mask = field->bit_width >= 32u ? 0xffffffffu : (1u << field->bit_width) - 1u;
                unit = (unit & ~(mask << field->bit_offset)) | (((uint32_t)v.imm & mask) << field->bit_offset);
                memcpy(bytes + offset, &unit, field->size);
            }
        }
        else if (!tape_class_in(to, BUSTER_TAPE_CLASSES_SCALAR) || !tape_class_in(from, BUSTER_TAPE_CLASSES_SCALAR))
        {
            tape_cc_bail(cc, "an initializer of an object that isn't scalar by a constant");
        }
        else
        {
            if (from != to)
            {
                tape_cc_convert(cc, &v, from, type);
            }
            uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + size);
            if (to == TAPE_CLASS_F32)
            {
                const float narrow = (float)tape_imm_double(v.imm);
                memcpy(bytes + offset, &narrow, 4);
            }
            else
            {
                memcpy(bytes + offset, &v.imm, size);
            }
        }
    }
}

// String literals at the current token initialize the char array of `type` at `offset`. Returns the array's
// element count (the literal's, with its NUL, for an array without a size).
static uint32_t tape_cc_init_string(TapeCC* cc, TapeInitTarget* target, uint32_t type, uint64_t offset)
{
    const TapeType* const array = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const bool flexible = (array->flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0;
    // The literal's bytes, joined, in the strings' section (a local's are copied from there).
    TapeValue literal;
    tape_cc_string_operand(cc, &literal);
    const uint32_t length = cc->types[literal.type >> BUSTER_TAPE_TYPE_SHIFT].count;
    const uint32_t count = flexible ? length : array->count;
    if (length - 1u > count)
    {
        tape_cc_bail(cc, "a string longer than the array it initializes");
    }
    else
    {
        const uint32_t copied = length < count ? length : count;
        if (target->is_static)
        {
            const uint8_t* const source = cc->compiled->sections[TAPE_SECTION_STRINGS].bytes + literal.disp;
            uint8_t* const bytes = tape_cc_static_bytes(cc, target, offset + count);
            memcpy(bytes + offset, source, copied);
            // The literal itself isn't used: the strings' section gives its bytes back.
            cc->compiled->sections[TAPE_SECTION_STRINGS].used = (uint64_t)literal.disp;
        }
        else
        {
            TapeValue place = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = target->base + (int32_t)offset };
            tape_cc_copy_record(cc, &place, &literal, copied);
            if (count > copied)
            {
                place.disp += (int32_t)copied;
                tape_cc_zero(cc, &place, count - copied);
            }
        }
    }
    return count;
}

#define BUSTER_TAPE_INIT_FRAMES 32u

typedef struct TapeInitFrame TapeInitFrame;
struct TapeInitFrame
{
    uint32_t type;
    uint64_t offset;
    uint32_t index;            // the next element or member
    uint32_t count;            // elements, or members (1 for a union)
    uint32_t high;             // the highest index initialized, plus one
    bool braced;
    bool is_array;
};

static bool tape_cc_is_char_array(const TapeCC* cc, uint32_t type)
{
    bool result = false;
    if (tape_cc_class(cc, type) == TAPE_CLASS_ARRAY)
    {
        const uint32_t element = tape_cc_class(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner);
        result = element == TAPE_CLASS_I8 || element == TAPE_CLASS_U8;
    }
    return result;
}

static void tape_cc_init_frame(const TapeCC* cc, TapeInitFrame* frame, uint32_t type, uint64_t offset, bool braced)
{
    const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    frame->type = type;
    frame->offset = offset;
    frame->index = 0;
    frame->high = 0;
    frame->braced = braced;
    frame->is_array = record->kind == TAPE_TYPE_ARRAY;
    frame->count = frame->is_array ? ((record->flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0 ? UINT32_MAX : record->count) : (record->kind == TAPE_TYPE_UNION ? (record->count != 0 ? 1u : 0u) : record->count);
}

// The sub-object a frame's cursor is at.
static void tape_cc_init_cursor(const TapeCC* cc, const TapeInitFrame* frame, uint32_t* type, uint64_t* offset)
{
    const TapeType* const record = cc->types + (frame->type >> BUSTER_TAPE_TYPE_SHIFT);
    if (frame->is_array)
    {
        *type = record->inner;
        *offset = frame->offset + (uint64_t)frame->index * tape_cc_size(cc, record->inner);
    }
    else
    {
        const TapeMember* const member = cc->members + record->first + frame->index;
        *type = member->type;
        *offset = frame->offset + member->offset;
    }
}

// The initializer at the current token (after the `=`) for an object of `type`. For an array without a size,
// `*count` receives its element count.
static void tape_cc_initializer(TapeCC* cc, TapeInitTarget* target, uint32_t type, uint32_t* count)
{
    const uint32_t cls = tape_cc_class(cc, type);
    const bool aggregate = cls == TAPE_CLASS_RECORD || cls == TAPE_CLASS_ARRAY;
    const uint32_t first = tape_cc_peek(cc, 0);
    if (count != NULL)
    {
        *count = 0;
    }
    if (tape_cc_is_char_array(cc, type) && (first == TAPE_STRING || (first == TAPE_LBRACE && tape_cc_peek(cc, 1) == TAPE_STRING)))
    {
        const bool braced = first == TAPE_LBRACE;
        cc->pos += braced;
        const uint32_t elements = tape_cc_init_string(cc, target, type, 0);
        if (count != NULL)
        {
            *count = elements;
        }
        if (braced)
        {
            (void)tape_cc_accept(cc, TAPE_COMMA);
            tape_cc_expect(cc, TAPE_RBRACE, "expected } after a string initializer");
        }
    }
    else if (first != TAPE_LBRACE || !aggregate)
    {
        // One expression, in braces or not.
        const bool braced = first == TAPE_LBRACE;
        cc->pos += braced;
        if (target->is_static)
        {
            TapeValue constant;
            if (tape_cc_constant(cc, &constant))
            {
                tape_cc_init_store(cc, target, type, 0, &constant);
            }
        }
        else
        {
            tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
            tape_cc_init_store(cc, target, type, 0, NULL);
        }
        if (braced)
        {
            (void)tape_cc_accept(cc, TAPE_COMMA);
            tape_cc_expect(cc, TAPE_RBRACE, "expected } after an initializer");
        }
    }
    else
    {
        TapeInitFrame frames[BUSTER_TAPE_INIT_FRAMES];
        uint32_t depth = 1;
        cc->pos += 1;
        tape_cc_init_frame(cc, &frames[0], type, 0, true);
        if (!target->is_static)
        {
            // Everything the list leaves out is zero.
            const TapeValue place = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = target->base };
            tape_cc_zero(cc, &place, tape_cc_size(cc, type));
        }
        else
        {
            (void)tape_cc_static_bytes(cc, target, tape_cc_size(cc, type));
        }
        while (depth != 0 && cc->bail == NULL)
        {
            const uint32_t kind = tape_cc_peek(cc, 0);
            if (kind == TAPE_RBRACE)
            {
                // The innermost braced list closes, with the lists the cursor went into without braces.
                while (!frames[depth - 1u].braced)
                {
                    depth -= 1;
                }
                if (depth == 1u && count != NULL)
                {
                    *count = frames[0].high;
                }
                depth -= 1;
                cc->pos += 1;
            }
            else if (kind == TAPE_COMMA)
            {
                cc->pos += 1;
            }
            else if (kind == TAPE_EOF)
            {
                tape_cc_bail(cc, "the unit ends inside an initializer");
            }
            else
            {
                bool designated = false;
                if (kind == TAPE_DOT || kind == TAPE_LBRACKET)
                {
                    // Designators: from the innermost braced list down.
                    while (!frames[depth - 1u].braced)
                    {
                        depth -= 1;
                    }
                    TapeInitFrame* f = frames + depth - 1u;
                    bool more = true;
                    bool first_designator = true;
                    while (more && cc->bail == NULL)
                    {
                        const uint32_t designator = tape_cc_peek(cc, 0);
                        if (designator != TAPE_DOT && designator != TAPE_LBRACKET)
                        {
                            more = false;
                        }
                        else
                        {
                            if (!first_designator)
                            {
                                // A further designator goes into the sub-object the last one named.
                                uint32_t sub_type;
                                uint64_t sub_offset;
                                tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
                                const uint32_t sub_class = tape_cc_class(cc, sub_type);
                                if ((sub_class != TAPE_CLASS_RECORD && sub_class != TAPE_CLASS_ARRAY) || depth >= BUSTER_TAPE_INIT_FRAMES)
                                {
                                    tape_cc_bail(cc, "a designator into something that isn't an aggregate");
                                }
                                else
                                {
                                    f->index += 1;
                                    if (f->index > f->high)
                                    {
                                        f->high = f->index;
                                    }
                                    tape_cc_init_frame(cc, &frames[depth], sub_type, sub_offset, false);
                                    depth += 1;
                                    f = frames + depth - 1u;
                                }
                            }
                            first_designator = false;
                            cc->pos += 1;
                            if (designator == TAPE_LBRACKET)
                            {
                                const int64_t index = tape_cc_const_int_value(cc);
                                tape_cc_expect(cc, TAPE_RBRACKET, "expected ] after a designator");
                                if (!f->is_array || index < 0 || (uint64_t)index >= f->count)
                                {
                                    tape_cc_bail(cc, "an array designator out of its array");
                                }
                                f->index = (uint32_t)index;
                            }
                            else if (tape_cc_peek(cc, 0) != TAPE_IDENT || f->is_array)
                            {
                                tape_cc_bail(cc, "a member designator that names no member");
                            }
                            else
                            {
                                const uint32_t name = cc->data[cc->pos];
                                cc->pos += 1;
                                const TapeType* const record = cc->types + (f->type >> BUSTER_TAPE_TYPE_SHIFT);
                                const TapeMemberSlot* const slot = tape_cc_member_find(cc, f->type >> BUSTER_TAPE_TYPE_SHIFT, name);
                                if (slot == NULL)
                                {
                                    tape_cc_bail(cc, "a member designator that names no member");
                                }
                                else
                                {
                                    // The direct member that is it or holds it (an anonymous record's member).
                                    uint32_t index = record->count;
                                    for (uint32_t m = 0; m < record->count && index == record->count; m += 1)
                                    {
                                        const TapeMember* const member = cc->members + record->first + m;
                                        if (member->name == name || (member->name == 0 && slot->offset >= member->offset && slot->offset < member->offset + tape_cc_size(cc, member->type)))
                                        {
                                            index = m;
                                        }
                                    }
                                    if (index == record->count || cc->members[record->first + index].name != name)
                                    {
                                        tape_cc_bail(cc, "a designator of an anonymous record's member");
                                    }
                                    f->index = index;
                                    // A union's designated member is the one initialized.
                                    f->count = record->kind == TAPE_TYPE_UNION ? index + 1u : f->count;
                                }
                            }
                        }
                    }
                    tape_cc_expect(cc, TAPE_ASSIGN, "expected = after a designator");
                    designated = true;
                }
                // The lists the cursor went into without braces and filled are left.
                while (depth > 1u && !frames[depth - 1u].braced && frames[depth - 1u].index >= frames[depth - 1u].count)
                {
                    depth -= 1;
                }
                TapeInitFrame* f = frames + depth - 1u;
                (void)designated;
                if (f->index >= f->count)
                {
                    tape_cc_bail(cc, "more initializers than the object has places");
                }
                else if (cc->bail == NULL)
                {
                    uint32_t sub_type;
                    uint64_t sub_offset;
                    tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
                    uint32_t sub_class = tape_cc_class(cc, sub_type);
                    const uint32_t token = tape_cc_peek(cc, 0);
                    if (token == TAPE_LBRACE)
                    {
                        f->index += 1;
                        if (f->index > f->high)
                        {
                            f->high = f->index;
                        }
                        if (tape_cc_is_char_array(cc, sub_type) && tape_cc_peek(cc, 1) == TAPE_STRING)
                        {
                            cc->pos += 1;
                            (void)tape_cc_init_string(cc, target, sub_type, sub_offset);
                            (void)tape_cc_accept(cc, TAPE_COMMA);
                            tape_cc_expect(cc, TAPE_RBRACE, "expected } after a string initializer");
                        }
                        else if (sub_class == TAPE_CLASS_RECORD || sub_class == TAPE_CLASS_ARRAY)
                        {
                            if (depth >= BUSTER_TAPE_INIT_FRAMES)
                            {
                                tape_cc_bail(cc, "an initializer nested too deep for the path");
                            }
                            else
                            {
                                cc->pos += 1;
                                tape_cc_init_frame(cc, &frames[depth], sub_type, sub_offset, true);
                                depth += 1;
                            }
                        }
                        else
                        {
                            // A scalar in braces.
                            cc->pos += 1;
                            if (target->is_static)
                            {
                                TapeValue constant;
                                if (tape_cc_constant(cc, &constant))
                                {
                                    tape_cc_init_store(cc, target, sub_type, sub_offset, &constant);
                                }
                            }
                            else
                            {
                                tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
                                tape_cc_init_store(cc, target, sub_type, sub_offset, NULL);
                            }
                            (void)tape_cc_accept(cc, TAPE_COMMA);
                            tape_cc_expect(cc, TAPE_RBRACE, "expected } after an initializer");
                        }
                    }
                    else if (token == TAPE_STRING && tape_cc_is_char_array(cc, sub_type))
                    {
                        f->index += 1;
                        if (f->index > f->high)
                        {
                            f->high = f->index;
                        }
                        (void)tape_cc_init_string(cc, target, sub_type, sub_offset);
                    }
                    else if (target->is_static && tape_class_in(sub_class, BUSTER_TAPE_CLASSES_INTEGER) && (token == TAPE_INT || (token == TAPE_MINUS && tape_cc_peek(cc, 1) == TAPE_INT)) &&
                             (tape_cc_peek(cc, 1u + (token == TAPE_MINUS)) == TAPE_COMMA || tape_cc_peek(cc, 1u + (token == TAPE_MINUS)) == TAPE_RBRACE))
                    {
                        // A table's entry, most of them: an integer constant for an integer, written as it is read.
                        const bool negative = token == TAPE_MINUS;
                        const int64_t value = negative ? -(int64_t)cc->data[cc->pos + 1u] : (int64_t)cc->data[cc->pos];
                        const uint32_t size = tape_class_sizes[sub_class];
                        const int64_t stored = sub_class == TAPE_CLASS_BOOL ? value != 0 : value;
                        uint8_t* const bytes = tape_cc_static_bytes(cc, target, sub_offset + size);
                        memcpy(bytes + sub_offset, &stored, size);
                        cc->pos += 1u + negative;
                        f->index += 1;
                        if (f->index > f->high)
                        {
                            f->high = f->index;
                        }
                    }
                    else
                    {
                        // An expression. A local's is compiled first: a record's value initializes a whole record.
                        TapeValue constant = { 0 };
                        bool whole = false;
                        if (target->is_static)
                        {
                            (void)tape_cc_constant(cc, &constant);
                        }
                        else
                        {
                            tape_cc_expr(cc, BUSTER_TAPE_EXPR_NO_COMMA);
                            whole = sub_class == TAPE_CLASS_RECORD && tape_cc_class(cc, cc->vtop->type) == TAPE_CLASS_RECORD;
                        }
                        // The cursor goes into aggregates down to the scalar the expression is for.
                        while ((sub_class == TAPE_CLASS_RECORD || sub_class == TAPE_CLASS_ARRAY) && !whole && cc->bail == NULL)
                        {
                            f->index += 1;
                            if (f->index > f->high)
                            {
                                f->high = f->index;
                            }
                            if (depth >= BUSTER_TAPE_INIT_FRAMES)
                            {
                                tape_cc_bail(cc, "an initializer nested too deep for the path");
                            }
                            else
                            {
                                tape_cc_init_frame(cc, &frames[depth], sub_type, sub_offset, false);
                                depth += 1;
                                f = frames + depth - 1u;
                                if (f->count == 0)
                                {
                                    tape_cc_bail(cc, "an initializer for an empty aggregate");
                                }
                                else
                                {
                                    tape_cc_init_cursor(cc, f, &sub_type, &sub_offset);
                                    sub_class = tape_cc_class(cc, sub_type);
                                    whole = !target->is_static && sub_class == TAPE_CLASS_RECORD && tape_cc_class(cc, cc->vtop->type) == TAPE_CLASS_RECORD;
                                }
                            }
                        }
                        if (cc->bail == NULL)
                        {
                            f->index += 1;
                            if (f->index > f->high)
                            {
                                f->high = f->index;
                            }
                            tape_cc_init_store(cc, target, sub_type, sub_offset, &constant);
                        }
                        else if (!target->is_static)
                        {
                            cc->vtop -= 1;
                        }
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Declarations.

// The object symbol of a name with linkage, made at its first declaration.
static uint32_t tape_cc_global_symbol(TapeCC* cc, uint32_t name, uint32_t type, const TapeSpec* spec, const TapeAttributes* attributes, bool is_function)
{
    TapeCompiled* const compiled = cc->compiled;
    uint32_t sym = cc->globals[name];
    const uint32_t flags = attributes->flags | spec->attributes.flags;
    if (sym == 0)
    {
        sym = tape_object_symbol(compiled, name, type,
                                 (uint8_t)((spec->storage == TAPE_STORAGE_STATIC ? BUSTER_TAPE_SYM_STATIC : 0) | (is_function ? BUSTER_TAPE_SYM_FUNCTION : 0)));
        if (sym == 0)
        {
            tape_cc_bail(cc, "the symbol table is full");
        }
        cc->globals[name] = sym;
    }
    else
    {
        // A later declaration: its type where it says more (an array's size, a function's parameters).
        TapeObjSym* const symbol = compiled->syms + sym;
        const uint32_t cls = tape_cc_class(cc, type);
        const bool less = (cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0) ||
                          (cls == TAPE_CLASS_FUNCTION && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_OLD_STYLE) != 0 && tape_cc_class(cc, symbol->type) == TAPE_CLASS_FUNCTION);
        if (!less)
        {
            symbol->type = type;
        }
        if (is_function != ((symbol->flags & BUSTER_TAPE_SYM_FUNCTION) != 0))
        {
            tape_cc_bail(cc, "a name declared as a function and as an object");
        }
    }
    TapeObjSym* const symbol = compiled->syms + sym;
    if ((flags & BUSTER_TAPE_ATTR_WEAK) != 0)
    {
        symbol->flags |= BUSTER_TAPE_SYM_WEAK;
    }
    if ((flags & BUSTER_TAPE_ATTR_HIDDEN) != 0)
    {
        symbol->flags |= BUSTER_TAPE_SYM_HIDDEN;
    }
    if (attributes->asm_name != 0)
    {
        symbol->name = attributes->asm_name;
    }
    return sym;
}

// A global's binding: an object another module may define is reached through the GOT in position-independent code.
static TapeValue tape_cc_global_binding(const TapeCC* cc, uint32_t sym)
{
    const TapeObjSym* const symbol = cc->compiled->syms + sym;
    const bool through_got = cc->pic && (symbol->flags & (BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_FUNCTION | BUSTER_TAPE_SYM_HIDDEN)) == 0;
    return (TapeValue){ .type = symbol->type, .kind = (uint8_t)(through_got ? TAPE_VALUE_GLOBAL_GOT : TAPE_VALUE_GLOBAL), .sym = sym };
}

// Whether an object of the type is constant: its elements' type, under any arrays, is const-qualified itself (a
// pointer to a constant isn't).
static bool tape_cc_object_const(const TapeCC* cc, uint32_t type)
{
    uint32_t element = type;
    while (tape_cc_class(cc, element) == TAPE_CLASS_ARRAY)
    {
        element = cc->types[element >> BUSTER_TAPE_TYPE_SHIFT].inner;
    }
    return (element & BUSTER_TAPE_TYPE_DEPTH) == 0 && (element & BUSTER_TAPE_TYPE_CONST) != 0;
}

// A static object defined: its place in a section, its initializer if `initialized` (the current token is past the `=`).
static void tape_cc_define_static(TapeCC* cc, uint32_t sym, uint32_t type, bool is_const, bool initialized, uint32_t wanted_align)
{
    TapeCompiled* const compiled = cc->compiled;
    const uint32_t cls = tape_cc_class(cc, type);
    const bool flexible = cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0;
    if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_F80 || cls == TAPE_CLASS_FUNCTION || cls == TAPE_CLASS_VOID || (!flexible && !tape_cc_type_complete(cc, type)) || (flexible && !initialized))
    {
        tape_cc_bail(cc, "an object of a type the path doesn't lay out (long double, an incomplete type)");
    }
    else if ((compiled->syms[sym].flags & BUSTER_TAPE_SYM_DEFINED) != 0)
    {
        tape_cc_bail(cc, "an object defined twice");
    }
    else
    {
        uint32_t align = tape_cc_align(cc, type);
        if (wanted_align > align)
        {
            align = wanted_align;
        }
        const uint64_t size = tape_cc_size(cc, type);
        if (!initialized)
        {
            // A tentative definition: .bss at the unit's end unless a later one initializes it.
            TapeObjSym* const symbol = compiled->syms + sym;
            symbol->flags |= BUSTER_TAPE_SYM_TENTATIVE;
            symbol->size = (uint32_t)size;
            symbol->align = align;
        }
        else
        {
            if (size >= 16u && align < 16u && cls == TAPE_CLASS_ARRAY)
            {
                align = 16;
            }
            const uint32_t section = is_const ? TAPE_SECTION_RODATA : TAPE_SECTION_DATA;
            const uint64_t at = tape_object_reserve(compiled, section, 0, align);
            TapeInitTarget target = { .is_static = true, .movable = is_const, .section = section, .offset = at, .size = 0 };
            uint32_t count = 0;
            if (at != UINT64_MAX)
            {
                (void)tape_cc_static_bytes(cc, &target, flexible ? 0 : size);
                tape_cc_initializer(cc, &target, type, &count);
                uint32_t final_type = type;
                if (flexible)
                {
                    final_type = tape_cc_array_of(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner, count, false);
                    (void)tape_cc_static_bytes(cc, &target, tape_cc_size(cc, final_type));
                }
                TapeObjSym* const symbol = compiled->syms + sym;
                symbol->section = (uint8_t)target.section;
                symbol->value = target.offset;
                symbol->size = (uint32_t)tape_cc_size(cc, final_type);
                symbol->type = final_type;
                symbol->flags |= BUSTER_TAPE_SYM_DEFINED;
                symbol->flags &= (uint8_t)~BUSTER_TAPE_SYM_TENTATIVE;
            }
        }
    }
}

// The elements of the braced initializer at the current token (which is its `{`), for a local array without a
// size: counted by looking ahead, the tokens kept.
static uint32_t tape_cc_count_initializers(TapeCC* cc)
{
    uint32_t count = 0;
    uint32_t depth = 0;
    uint32_t ahead = 0;
    bool pending = false;
    bool running = true;
    uint32_t outer;
    const uint32_t start = tape_cc_hold_begin(cc, &outer);
    while (running)
    {
        const uint32_t kind = tape_cc_peek(cc, ahead);
        ahead += 1;
        if (kind == TAPE_EOF)
        {
            tape_cc_bail(cc, "the unit ends inside an initializer");
            running = false;
        }
        else if (kind == TAPE_LBRACE || kind == TAPE_LPAREN || kind == TAPE_LBRACKET)
        {
            if (depth == 1u && kind == TAPE_LBRACKET && !pending)
            {
                tape_cc_bail(cc, "an array designator in the initializer of a local array without a size");
                running = false;
            }
            if (depth >= 1u)
            {
                pending = true;
            }
            depth += 1;
        }
        else if (kind == TAPE_RBRACE || kind == TAPE_RPAREN || kind == TAPE_RBRACKET)
        {
            depth -= 1;
            if (depth == 0)
            {
                count += pending;
                running = false;
            }
        }
        else if (kind == TAPE_COMMA && depth == 1u)
        {
            count += pending;
            pending = false;
        }
        else
        {
            pending = true;
        }
    }
    tape_cc_hold_end(cc, start, outer);
    return count;
}

// A declaration at the current token, at file scope or in a block. Returns false where the token starts none. A
// function's definition is read up to its body's brace and left in cc->pending_function.
// A function's static object's symbol: local, named after the object and a number the unit's others don't have.
// 0, with the path left, when the table is full.
static uint32_t tape_cc_local_static_symbol(TapeCC* cc, uint32_t name, uint32_t type)
{
    char unique[96];
    const char* const text = tape_ident_text(&cc->tape->idents, name);
    uint32_t length = tape_ident_length(&cc->tape->idents, name);
    if (length > 64u)
    {
        length = 64;
    }
    memcpy(unique, text, length);
    unique[length++] = '.';
    uint32_t number = cc->static_counter++;
    char digits[12];
    uint32_t digit_count = 0;
    do
    {
        digits[digit_count++] = (char)('0' + number % 10u);
        number /= 10u;
    } while (number != 0);
    while (digit_count != 0)
    {
        unique[length++] = digits[--digit_count];
    }
    const uint32_t sym = tape_object_symbol(cc->compiled, 0, type, BUSTER_TAPE_SYM_STATIC);
    if (sym == 0)
    {
        tape_cc_bail(cc, "the symbol table is full");
    }
    else
    {
        cc->compiled->syms[sym].name = tape_object_name(cc->compiled, unique, length);
    }
    return sym;
}

// A thread-local object defined: .tdata with its initializer, .tbss without one.
static void tape_cc_define_thread(TapeCC* cc, uint32_t sym, uint32_t type, bool initialized, uint32_t wanted_align)
{
    TapeCompiled* const compiled = cc->compiled;
    const uint32_t cls = tape_cc_class(cc, type);
    if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_F80 || cls == TAPE_CLASS_FUNCTION || cls == TAPE_CLASS_VOID || !tape_cc_type_complete(cc, type) ||
        (cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0))
    {
        tape_cc_bail(cc, "a thread-local object of a type the path doesn't lay out");
    }
    else if ((compiled->syms[sym].flags & BUSTER_TAPE_SYM_DEFINED) != 0)
    {
        tape_cc_bail(cc, "an object defined twice");
    }
    else
    {
        uint32_t align = tape_cc_align(cc, type);
        align = wanted_align > align ? wanted_align : align;
        const uint64_t size = tape_cc_size(cc, type);
        const uint32_t section = initialized ? TAPE_SECTION_TDATA : TAPE_SECTION_TBSS;
        const uint64_t at = tape_object_reserve(compiled, section, initialized ? 0u : size, align);
        if (at != UINT64_MAX)
        {
            if (initialized)
            {
                TapeInitTarget target = { .is_static = true, .movable = false, .section = section, .offset = at, .size = 0 };
                (void)tape_cc_static_bytes(cc, &target, size);
                tape_cc_initializer(cc, &target, type, NULL);
            }
            TapeObjSym* const symbol = compiled->syms + sym;
            symbol->section = (uint8_t)section;
            symbol->value = at;
            symbol->size = (uint32_t)size;
            symbol->type = type;
            symbol->flags |= BUSTER_TAPE_SYM_DEFINED;
        }
    }
}

// A declaration with _Thread_local (or __thread): objects with linkage at file scope or a block's extern ones, and a
// function's static ones. Each is bound as TAPE_VALUE_TLS, whose uses compute its address from the thread pointer
// (tape_cc_operand_ident_slow).
static __attribute__((noinline, cold)) void tape_cc_thread_declaration(TapeCC* cc, const TapeSpec* spec, bool local)
{
    bool more = tape_cc_peek(cc, 0) != TAPE_SEMI;
    while (more && cc->bail == NULL)
    {
        TapeDeclarator declarator;
        tape_cc_declarator(cc, spec->type, &declarator);
        const uint32_t name = declarator.name;
        const uint32_t type = declarator.type;
        const uint32_t wanted_align = declarator.attributes.aligned > spec->attributes.aligned ? declarator.attributes.aligned : spec->attributes.aligned;
        if (name == 0 || tape_cc_class(cc, type) == TAPE_CLASS_FUNCTION || spec->storage == TAPE_STORAGE_TYPEDEF || (local && spec->storage == TAPE_STORAGE_NONE) ||
            ((declarator.attributes.mode | spec->attributes.mode) != 0) || ((declarator.attributes.flags | spec->attributes.flags) & BUSTER_TAPE_ATTR_RODATA) != 0)
        {
            tape_cc_bail(cc, "a thread-local declaration the path doesn't make");
        }
        else
        {
            const bool local_static = local && spec->storage == TAPE_STORAGE_STATIC;
            const uint32_t sym = local_static ? tape_cc_local_static_symbol(cc, name, type) : tape_cc_global_symbol(cc, name, type, spec, &declarator.attributes, false);
            if (cc->bail == NULL)
            {
                cc->compiled->syms[sym].tls = 1;
                cc->compiled->tls = true;
                tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_TLS, .sym = sym });
                const bool initialized = tape_cc_accept(cc, TAPE_ASSIGN);
                if (local && !local_static && initialized)
                {
                    tape_cc_bail(cc, "an object with linkage defined in a block");
                }
                else if (initialized || (spec->storage != TAPE_STORAGE_EXTERN && (cc->compiled->syms[sym].flags & BUSTER_TAPE_SYM_DEFINED) == 0))
                {
                    tape_cc_define_thread(cc, sym, type, initialized, wanted_align);
                    cc->bindings[name].type = cc->compiled->syms[sym].type;
                }
            }
        }
        more = cc->bail == NULL && tape_cc_accept(cc, TAPE_COMMA);
    }
    tape_cc_expect(cc, TAPE_SEMI, "expected ; after a declaration");
}

// A typedef with a vector_size attribute: a vector of that many bytes of the declared type's elements. Its objects are
// laid out (its bytes their size and alignment), but its class is TAPE_CLASS_UNSUPPORTED: the path makes no vector code
// yet, so whatever uses a vector's value leaves it. A vector_size on anything but a typedef leaves the path too.
static __attribute__((noinline, cold)) uint32_t tape_cc_vector_typedef(TapeCC* cc, uint32_t type, const TapeSpec* spec, const TapeDeclarator* declarator)
{
    const uint32_t declared = declarator->attributes.vector_size;
    const uint32_t bytes = declared != 0 ? declared : spec->attributes.vector_size;
    const uint32_t applied = (declared != 0) + (spec->attributes.vector_size != 0);
    cc->vector_pending -= applied < cc->vector_pending ? applied : cc->vector_pending;
    uint32_t result = BUSTER_TAPE_T_UNSUPPORTED;
    const uint32_t cls = tape_cc_class(cc, type);
    const uint32_t element_size = tape_cc_size(cc, type);
    if (spec->storage != TAPE_STORAGE_TYPEDEF)
    {
        tape_cc_bail(cc, "a vector_size attribute on anything but a typedef");
    }
    else if (cls != TAPE_CLASS_UNSUPPORTED && (!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR) || cls == TAPE_CLASS_PTR || cls == TAPE_CLASS_BOOL || bytes % element_size != 0))
    {
        tape_cc_bail(cc, "a vector of elements the path doesn't make");
    }
    else
    {
        const uint32_t count = cls == TAPE_CLASS_UNSUPPORTED ? 0u : bytes / element_size;
        result = tape_cc_type_new(cc, (TapeType){ .kind = TAPE_TYPE_VECTOR, .flags = BUSTER_TAPE_TYPE_COMPLETE, .abi = BUSTER_TAPE_ABI_MEMORY, .size = bytes, .align = bytes < 64u ? bytes : 64u, .inner = type, .count = count },
                                  TAPE_CLASS_UNSUPPORTED);
    }
    return result;
}

// A static nodebug function's body (clang's intrinsic headers' functions are), set aside for its first use: its tokens from the { at the current token to
// its }, and its parameters' names (cc->param_names, the declarator's). tape_cc_deferred_run compiles it at the unit's
// end if anything referred to its symbol; clang's intrinsic headers define thousands, and a unit uses a few.
static __attribute__((noinline, cold)) void tape_cc_defer(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name)
{
    if (cc->deferred == NULL)
    {
        cc->deferred = (TapeDeferred*)tape_arena_span(cc->arena, (uint64_t)BUSTER_TAPE_DEFERRED_MAX * sizeof(TapeDeferred));
        cc->deferred_kinds = (uint8_t*)tape_arena_span(cc->arena, BUSTER_TAPE_DEFERRED_TOKENS);
        cc->deferred_data = (uint32_t*)tape_arena_span(cc->arena, (uint64_t)BUSTER_TAPE_DEFERRED_TOKENS * 4u);
        cc->deferred_names = (uint32_t*)tape_arena_span(cc->arena, (uint64_t)BUSTER_TAPE_DEFERRED_NAMES * 4u);
        cc->deferred_body_kinds = (uint8_t*)tape_arena_span(cc->arena, BUSTER_TAPE_DEFERRED_TOKENS + 2u * BUSTER_TAPE_WINDOW_PAD);
        cc->deferred_body_data = (uint32_t*)tape_arena_span(cc->arena, ((uint64_t)BUSTER_TAPE_DEFERRED_TOKENS + 2u * BUSTER_TAPE_WINDOW_PAD) * 4u);
        cc->deferred_body_pairs = (uint8_t*)tape_arena_span(cc->arena, BUSTER_TAPE_DEFERRED_TOKENS + 3u * BUSTER_TAPE_WINDOW_PAD);
        const bool ready = cc->deferred != NULL && cc->deferred_kinds != NULL && cc->deferred_data != NULL && cc->deferred_names != NULL && cc->deferred_body_kinds != NULL &&
                           cc->deferred_body_data != NULL && cc->deferred_body_pairs != NULL;
        cc->deferred_capacity = ready ? BUSTER_TAPE_DEFERRED_MAX : 0u;
        cc->deferred_token_capacity = ready ? BUSTER_TAPE_DEFERRED_TOKENS : 0u;
    }
    if (cc->deferred_count >= cc->deferred_capacity || cc->deferred_names_used + cc->param_name_count > BUSTER_TAPE_DEFERRED_NAMES)
    {
        tape_cc_bail(cc, "more inline functions than the path sets aside");
    }
    else
    {
        TapeDeferred* const deferred = cc->deferred + cc->deferred_count;
        *deferred = (TapeDeferred){ .sym = sym, .type = type, .name = name, .first = cc->deferred_used, .names_first = cc->deferred_names_used, .name_count = cc->param_name_count };
        memcpy(cc->deferred_names + cc->deferred_names_used, cc->param_names, (size_t)cc->param_name_count * 4u);
        cc->deferred_names_used += cc->param_name_count;
        cc->deferred_count += 1;
        uint32_t depth = 0;
        bool copying = true;
        while (copying && cc->bail == NULL)
        {
            const uint32_t kind = tape_cc_peek(cc, 0);
            if (kind == TAPE_EOF || cc->deferred_used >= cc->deferred_token_capacity)
            {
                tape_cc_bail(cc, kind == TAPE_EOF ? "the unit ends inside a function" : "inline functions too long for the path to set aside");
            }
            else
            {
                depth += kind == TAPE_LBRACE;
                depth -= kind == TAPE_RBRACE;
                cc->deferred_kinds[cc->deferred_used] = (uint8_t)kind;
                cc->deferred_data[cc->deferred_used] = cc->data[cc->pos];
                cc->deferred_used += 1;
                cc->pos += 1;
                copying = depth != 0;
            }
        }
        deferred->count = cc->deferred_used - deferred->first;
    }
}

static bool tape_cc_declaration(TapeCC* cc)
{
    TapeSpec spec;
    const bool local = cc->scope_depth != 0;
    if (tape_cc_peek(cc, 0) == TAPE_KW_STATIC_ASSERT)
    {
        cc->pos += 1;
        tape_cc_expect(cc, TAPE_LPAREN, "expected ( after _Static_assert");
        if (tape_cc_constant_int(cc) == 0)
        {
            tape_cc_bail(cc, "a static assertion that fails");
        }
        if (tape_cc_accept(cc, TAPE_COMMA))
        {
            while (tape_cc_peek(cc, 0) == TAPE_STRING)
            {
                cc->pos += 1;
            }
        }
        tape_cc_expect(cc, TAPE_RPAREN, "expected ) after _Static_assert");
        tape_cc_expect(cc, TAPE_SEMI, "expected ; after _Static_assert");
        return true;
    }
    if (!tape_cc_specifiers_single(cc, &spec) && !tape_cc_specifiers(cc, &spec))
    {
        return false;
    }
    if ((spec.flags & BUSTER_TAPE_SPEC_THREAD) != 0)
    {
        tape_cc_thread_declaration(cc, &spec, local);
        return true;
    }
    bool more = tape_cc_peek(cc, 0) != TAPE_SEMI;
    bool was_function = false;
    while (more && cc->bail == NULL)
    {
        TapeDeclarator declarator;
        tape_cc_declarator(cc, spec.type, &declarator);
        const uint32_t name = declarator.name;
        uint32_t type = declarator.type;
        uint32_t cls = tape_cc_class(cc, type);
        const uint32_t wanted_align = declarator.attributes.aligned > spec.attributes.aligned ? declarator.attributes.aligned : spec.attributes.aligned;
        const uint32_t mode = declarator.attributes.mode != 0 ? declarator.attributes.mode : spec.attributes.mode;
        if (__builtin_expect((mode & BUSTER_TAPE_MODE_VECTOR) != 0, 0))
        {
            type = tape_cc_vector_typedef(cc, type, &spec, &declarator);
            cls = tape_cc_class(cc, type);
        }
        else if (mode != 0 && cls != TAPE_CLASS_UNSUPPORTED)
        {
            // A mode attribute: the integer of that size with the declared type's signedness.
            static const uint8_t signed_basics[9] = { 0, TAPE_BASIC_SCHAR, TAPE_BASIC_SHORT, 0, TAPE_BASIC_INT, 0, 0, 0, TAPE_BASIC_LONG };
            if (mode > 8u || !tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) || cls == TAPE_CLASS_BOOL)
            {
                type = BUSTER_TAPE_T_UNSUPPORTED;
            }
            else
            {
                type = BUSTER_TAPE_TYPE(signed_basics[mode] + (tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) ? 0u : 1u));
            }
            cls = tape_cc_class(cc, type);
        }
        if (name == 0)
        {
            tape_cc_bail(cc, "a declaration without a name");
        }
        else if (spec.storage == TAPE_STORAGE_TYPEDEF)
        {
            if (wanted_align > tape_cc_align(cc, type) && cls == TAPE_CLASS_RECORD && tape_cc_type_complete(cc, type))
            {
                // A record type with a larger alignment of its own: a copy of the record, its members found under it too.
                TapeType copy = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT];
                copy.align = wanted_align;
                copy.size = (copy.size + wanted_align - 1u) & ~(wanted_align - 1u);
                copy.abi = copy.size > 16u ? BUSTER_TAPE_ABI_MEMORY : copy.abi;
                const uint32_t aligned = tape_cc_type_new(cc, copy, TAPE_CLASS_RECORD);
                tape_cc_members_flatten(cc, aligned >> BUSTER_TAPE_TYPE_SHIFT, type, 0);
                type = aligned | (type & BUSTER_TAPE_TYPE_CONST);
            }
            else if (wanted_align > tape_cc_align(cc, type) && cls != TAPE_CLASS_UNSUPPORTED)
            {
                tape_cc_bail(cc, "a typedef with an alignment of its own");
            }
            tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_TYPEDEF });
        }
        else if (cls == TAPE_CLASS_FUNCTION)
        {
            const uint32_t sym = tape_cc_global_symbol(cc, name, type, &spec, &declarator.attributes, true);
            if (cc->bail == NULL)
            {
                tape_cc_bind(cc, name, tape_cc_global_binding(cc, sym));
                if (tape_cc_peek(cc, 0) == TAPE_LBRACE)
                {
                    if (local || !declarator.function_params)
                    {
                        tape_cc_bail(cc, "a function defined inside a function, or through a typedef");
                    }
                    else if ((spec.flags & BUSTER_TAPE_SPEC_INLINE) != 0 && spec.storage == TAPE_STORAGE_NONE)
                    {
                        tape_cc_bail(cc, "an inline definition without static or extern");
                    }
                    else if (__builtin_expect(((spec.attributes.flags | declarator.attributes.flags) & BUSTER_TAPE_ATTR_NODEBUG) != 0, 0) && spec.storage == TAPE_STORAGE_STATIC)
                    {
                        tape_cc_defer(cc, sym, type, name);
                    }
                    else
                    {
                        // The body is the caller's to compile (tape_cc_compile): a block's declarations come here.
                        cc->pending_function = true;
                        cc->pending_sym = sym;
                        cc->pending_type = type;
                        cc->pending_name = name;
                    }
                    was_function = true;
                    more = false;
                }
            }
        }
        else if (local && spec.storage != TAPE_STORAGE_STATIC && spec.storage != TAPE_STORAGE_EXTERN)
        {
            // An automatic object: a slot of the frame.
            const bool flexible = cls == TAPE_CLASS_ARRAY && (cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].flags & BUSTER_TAPE_TYPE_FLEXIBLE) != 0;
            const bool initialized = tape_cc_accept(cc, TAPE_ASSIGN);
            if (flexible && initialized)
            {
                const uint32_t first = tape_cc_peek(cc, 0);
                uint32_t elements = 0;
                if (first == TAPE_STRING || (first == TAPE_LBRACE && tape_cc_peek(cc, 1) == TAPE_STRING && tape_cc_is_char_array(cc, type)))
                {
                    // The literals' bytes, counted over the adjacent tokens.
                    uint32_t ahead = first == TAPE_LBRACE;
                    elements = 1;
                    while (tape_cc_peek(cc, ahead) == TAPE_STRING)
                    {
                        elements += cc->tape->strings[cc->data[cc->pos + ahead]].length;
                        ahead += 1;
                    }
                }
                else if (first == TAPE_LBRACE)
                {
                    elements = tape_cc_count_initializers(cc);
                }
                else
                {
                    tape_cc_bail(cc, "an array without a size initialized by an expression");
                }
                type = tape_cc_array_of(cc, cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner, elements, false);
            }
            if (cls == TAPE_CLASS_UNSUPPORTED || cls == TAPE_CLASS_F80 || cls == TAPE_CLASS_VOID || !tape_cc_type_complete(cc, type))
            {
                tape_cc_bail(cc, "a local object of a type the path doesn't lay out (long double, an incomplete type)");
            }
            else
            {
                uint32_t align = tape_cc_align(cc, type);
                if (wanted_align > align)
                {
                    align = wanted_align;
                }
                if (align > 16u)
                {
                    tape_cc_bail(cc, "a local object aligned past the frame's alignment");
                }
                const uint32_t size = tape_cc_size(cc, type);
                cc->locals = (int32_t)(((uint32_t)cc->locals + size + align - 1u) & ~(align - 1u));
                if (cc->locals > cc->frame_max)
                {
                    cc->frame_max = cc->locals;
                }
                if (cc->temps < cc->locals)
                {
                    cc->temps = cc->locals;
                }
                const int32_t at = -cc->locals;
                tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = at });
                if (initialized)
                {
                    TapeInitTarget target = { .is_static = false, .base = at };
                    tape_cc_initializer(cc, &target, type, NULL);
                }
            }
        }
        else if (local && spec.storage == TAPE_STORAGE_STATIC)
        {
            // A function's static object: a symbol of its own, named after it.
            const uint32_t sym = tape_cc_local_static_symbol(cc, name, type);
            if (sym != 0)
            {
                tape_cc_bind(cc, name, (TapeValue){ .type = type, .kind = TAPE_VALUE_GLOBAL, .sym = sym });
                const bool initialized = tape_cc_accept(cc, TAPE_ASSIGN);
                tape_cc_define_static(cc, sym, type, tape_cc_object_const(cc, type) || ((spec.attributes.flags | declarator.attributes.flags) & BUSTER_TAPE_ATTR_RODATA) != 0, initialized, wanted_align);
                cc->bindings[name].type = cc->compiled->syms[sym].type;
            }
        }
        else
        {
            // An object with linkage.
            const uint32_t sym = tape_cc_global_symbol(cc, name, type, &spec, &declarator.attributes, false);
            if (cc->bail == NULL)
            {
                tape_cc_bind(cc, name, tape_cc_global_binding(cc, sym));
                const bool initialized = tape_cc_accept(cc, TAPE_ASSIGN);
                if (initialized || spec.storage != TAPE_STORAGE_EXTERN)
                {
                    if (local)
                    {
                        tape_cc_bail(cc, "an object with linkage defined in a block");
                    }
                    else
                    {
                        const bool tentative_again = !initialized && (cc->compiled->syms[sym].flags & (BUSTER_TAPE_SYM_DEFINED | BUSTER_TAPE_SYM_TENTATIVE)) != 0;
                        if (!tentative_again)
                        {
                            tape_cc_define_static(cc, sym, type, tape_cc_object_const(cc, type) || ((spec.attributes.flags | declarator.attributes.flags) & BUSTER_TAPE_ATTR_RODATA) != 0, initialized, wanted_align);
                        }
                        cc->bindings[name].type = cc->compiled->syms[sym].type;
                    }
                }
            }
        }
        if (more)
        {
            more = tape_cc_accept(cc, TAPE_COMMA);
        }
    }
    if (!was_function)
    {
        tape_cc_expect(cc, TAPE_SEMI, "expected ; after a declaration");
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Statements.

// A condition in parentheses at the current token: the chain of the jumps taken where it is false.
static uint32_t tape_cc_condition(TapeCC* cc)
{
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( before a condition");
    tape_cc_expr(cc, 0);
    TapeValue* const v = cc->vtop;
    const uint32_t cls = tape_cc_decay(cc, v);
    uint32_t chain = 0;
    if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR))
    {
        tape_cc_bail(cc, "a condition that isn't scalar");
    }
    else
    {
        tape_cc_to_flags(cc, v, cls);
        chain = tape_cc_flags_branch_false(cc, v);
    }
    cc->vtop -= 1;
    tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a condition");
    return chain;
}

static TapeControl* tape_cc_control_push(TapeCC* cc, uint32_t kind)
{
    static TapeControl overflow;
    TapeControl* control = &overflow;
    if (cc->control_count >= BUSTER_TAPE_CONTROL_STACK)
    {
        tape_cc_bail(cc, "statements nested too deep for the path");
    }
    else
    {
        control = cc->controls + cc->control_count;
        cc->control_count += 1;
    }
    memset(control, 0, sizeof(*control));
    control->kind = (uint8_t)kind;
    control->undo_mark = cc->undo_count;
    control->locals_mark = (uint32_t)cc->locals;
    return control;
}

static void tape_cc_expression_statement(TapeCC* cc)
{
    tape_cc_expr(cc, BUSTER_TAPE_EXPR_DISCARD);
    tape_cc_discard(cc, cc->vtop);
    cc->vtop -= 1;
}

// A switch's end: the jump over its dispatch, the dispatch (a table where the cases are dense, compares otherwise).
static void tape_cc_switch_end(TapeCC* cc, TapeControl* control)
{
    const uint32_t first = control->b;
    const uint32_t count = cc->case_count - first;
    const TapeCase* const cases = cc->cases + first;
    const int32_t slot = (int32_t)(control->c & 0xffffffu) * -1;
    const bool wide = (control->c >> 24) != 0;
    const uint32_t w = wide ? BUSTER_TAPE_X_W : 0u;
    control->break_list = tape_cc_jump(cc, control->break_list);
    tape_cc_patch_chain(cc, control->a, tape_cc_here(cc));
    int64_t low = INT64_MAX;
    int64_t high = INT64_MIN;
    for (uint32_t i = 0; i < count; i += 1)
    {
        low = cases[i].value < low ? cases[i].value : low;
        high = cases[i].value > high ? cases[i].value : high;
    }
    tape_x_rb(cc, 0x8b | w, TAPE_RAX, TAPE_RBP, slot);
    const uint64_t range = count != 0 ? (uint64_t)high - (uint64_t)low : 0;
    if (count >= 5u && range < (uint64_t)count * 4u + 8u)
    {
        // rax - low, bounded by the range; then the table of offsets from itself.
        if (low != 0)
        {
            if (low == (int64_t)(int32_t)low && -low == (int64_t)(int32_t)-low)
            {
                tape_x_alu_ri(cc, TAPE_ALU_SUB, TAPE_RAX, (int32_t)low, wide);
            }
            else
            {
                tape_x_mov_ri(cc, TAPE_R11, low, true);
                tape_x_rr(cc, 0x29 | w, TAPE_R11, TAPE_RAX);
            }
        }
        tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_RAX, (int32_t)range, wide);
        uint32_t out = tape_cc_jump_if(cc, TAPE_CC_A, 0);
        // lea rcx, [rip + table]; movsxd rax, dword [rcx + rax * 4]; add rax, rcx; jmp rax
        uint8_t* const p = cc->cp;
        p[0] = 0x48;
        p[1] = 0x8d;
        p[2] = 0x0d;
        const int32_t table_rel = 4 + 3 + 2;
        memcpy(p + 3, &table_rel, 4);
        p[7] = 0x48;
        p[8] = 0x63;
        p[9] = 0x04;
        p[10] = 0x81;
        p[11] = 0x48;
        p[12] = 0x01;
        p[13] = 0xc8;
        p[14] = 0xff;
        p[15] = 0xe0;
        cc->cp = p + 16;
        const uint32_t table = tape_cc_here(cc);
        const uint32_t entries = (uint32_t)range + 1u;
        if (cc->cp + (uint64_t)entries * 4u > cc->text_limit + BUSTER_TAPE_TEXT_MARGIN / 2u)
        {
            tape_cc_bail(cc, "a switch table past .text's room");
        }
        else
        {
            // Every entry the default's (or the end's, patched below through a chain of the holes) first.
            const uint32_t fallback = control->top != 0 ? control->top - 1u : 0;
            for (uint32_t i = 0; i < entries; i += 1)
            {
                const int32_t rel = (int32_t)(fallback - table);
                memcpy(cc->cp + (uint64_t)i * 4u, &rel, 4);
            }
            for (uint32_t i = 0; i < count; i += 1)
            {
                const int32_t rel = (int32_t)(cases[i].offset - table);
                memcpy(cc->cp + ((uint64_t)cases[i].value - (uint64_t)low) * 4u, &rel, 4);
            }
            cc->cp += (uint64_t)entries * 4u;
            if (control->top == 0)
            {
                // Without a default the holes go to the end, which is here.
                const uint32_t end = tape_cc_here(cc);
                uint8_t* const entries_at = cc->text + table;
                // The cases' own entries are told from the holes by a second pass over the cases.
                for (uint32_t i = 0; i < entries; i += 1)
                {
                    int32_t rel;
                    memcpy(&rel, entries_at + (uint64_t)i * 4u, 4);
                    if (rel == (int32_t)(0u - table))
                    {
                        rel = (int32_t)(end - table);
                        memcpy(entries_at + (uint64_t)i * 4u, &rel, 4);
                    }
                }
            }
        }
        if (control->top != 0)
        {
            tape_cc_patch_chain(cc, out, control->top - 1u);
            out = 0;
        }
        control->break_list = tape_cc_join_chains(cc, control->break_list, out);
    }
    else
    {
        for (uint32_t i = 0; i < count; i += 1)
        {
            if (cases[i].value == (int64_t)(int32_t)cases[i].value)
            {
                tape_x_alu_ri(cc, TAPE_ALU_CMP, TAPE_RAX, (int32_t)cases[i].value, wide);
            }
            else
            {
                tape_x_mov_ri(cc, TAPE_R11, cases[i].value, true);
                tape_x_rr(cc, 0x39 | w, TAPE_R11, TAPE_RAX);
            }
            tape_cc_jump_back_if(cc, TAPE_CC_E, cases[i].offset);
        }
        if (control->top != 0)
        {
            tape_cc_jump_back(cc, control->top - 1u);
        }
    }
    tape_cc_patch_chain(cc, control->break_list, tape_cc_here(cc));
    cc->case_count = first;
}

// A for statement's third expression, set aside at its head, compiled now.
static void tape_cc_replay(TapeCC* cc, uint32_t first)
{
    const uint8_t* const kinds = cc->kinds;
    const uint32_t* const data = cc->data;
    const uint8_t* const pairs = cc->pairs;
    const uint32_t pos = cc->pos;
    const uint32_t hold = cc->hold;
    cc->kinds = cc->replay_kinds + first;
    cc->data = cc->replay_data + first;
    cc->pairs = cc->replay_pairs + first;
    cc->pos = 0;
    cc->hold = UINT32_MAX;
    tape_cc_expression_statement(cc);
    if (cc->kinds[cc->pos] != TAPE_RPAREN)
    {
        tape_cc_bail(cc, "a for statement's third expression the path doesn't read");
    }
    cc->kinds = kinds;
    cc->data = data;
    cc->pairs = pairs;
    cc->pos = pos;
    cc->hold = hold;
}

// A statement ended: every control whose body it was ends too, or goes on to its next part.
static void tape_cc_statement_end(TapeCC* cc)
{
    bool closing = true;
    while (closing && cc->control_count != 0 && cc->bail == NULL)
    {
        TapeControl* const control = cc->controls + cc->control_count - 1u;
        switch (control->kind)
        {
            case TAPE_CONTROL_IF:
                if (tape_cc_peek(cc, 0) == TAPE_KW_ELSE)
                {
                    cc->pos += 1;
                    const uint32_t over = tape_cc_jump(cc, 0);
                    tape_cc_patch_chain(cc, control->a, tape_cc_here(cc));
                    control->kind = TAPE_CONTROL_ELSE;
                    control->a = over;
                    closing = false;
                }
                else
                {
                    tape_cc_patch_chain(cc, control->a, tape_cc_here(cc));
                    cc->control_count -= 1;
                }
                break;
            case TAPE_CONTROL_ELSE:
                tape_cc_patch_chain(cc, control->a, tape_cc_here(cc));
                cc->control_count -= 1;
                break;
            case TAPE_CONTROL_WHILE:
                tape_cc_jump_back(cc, control->top);
                tape_cc_patch_chain(cc, control->break_list, tape_cc_here(cc));
                cc->control_count -= 1;
                break;
            case TAPE_CONTROL_DO:
            {
                tape_cc_expect(cc, TAPE_KW_WHILE, "expected while after a do statement's body");
                tape_cc_patch_chain(cc, control->continue_list, tape_cc_here(cc));
                tape_cc_expect(cc, TAPE_LPAREN, "expected ( before a condition");
                tape_cc_expr(cc, 0);
                TapeValue* const v = cc->vtop;
                const uint32_t cls = tape_cc_decay(cc, v);
                if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR))
                {
                    tape_cc_bail(cc, "a condition that isn't scalar");
                }
                else
                {
                    tape_cc_to_flags(cc, v, cls);
                    if (v->reg == BUSTER_TAPE_CC_TRUE)
                    {
                        tape_cc_jump_back(cc, control->top);
                    }
                    else if (v->reg != BUSTER_TAPE_CC_FALSE)
                    {
                        tape_cc_jump_back_if(cc, v->reg, control->top);
                    }
                    tape_cc_patch_chain(cc, v->true_list, control->top);
                    tape_cc_patch_chain(cc, v->false_list, tape_cc_here(cc));
                }
                cc->vtop -= 1;
                tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a condition");
                tape_cc_expect(cc, TAPE_SEMI, "expected ; after a do statement");
                tape_cc_patch_chain(cc, control->break_list, tape_cc_here(cc));
                cc->control_count -= 1;
                break;
            }
            case TAPE_CONTROL_FOR:
                tape_cc_patch_chain(cc, control->continue_list, tape_cc_here(cc));
                if (control->c != 0)
                {
                    tape_cc_replay(cc, control->a);
                }
                cc->replay_used = control->b;
                tape_cc_jump_back(cc, control->top);
                tape_cc_patch_chain(cc, control->break_list, tape_cc_here(cc));
                tape_cc_scope_close(cc, control->undo_mark);
                cc->locals = (int32_t)control->locals_mark;
                cc->scope_depth -= 1;
                cc->control_count -= 1;
                break;
            case TAPE_CONTROL_SWITCH:
                tape_cc_switch_end(cc, control);
                cc->locals = (int32_t)control->locals_mark;
                cc->control_count -= 1;
                break;
            default:
                closing = false;
                break;
        }
    }
}

// The innermost loop or switch (a loop only, for continue), or NULL.
static TapeControl* tape_cc_control_find(TapeCC* cc, bool loop_only)
{
    TapeControl* found = NULL;
    for (uint32_t i = cc->control_count; i != 0 && found == NULL; i -= 1)
    {
        TapeControl* const control = cc->controls + i - 1u;
        if (control->kind == TAPE_CONTROL_WHILE || control->kind == TAPE_CONTROL_DO || control->kind == TAPE_CONTROL_FOR || (!loop_only && control->kind == TAPE_CONTROL_SWITCH))
        {
            found = control;
        }
        else if (control->kind == TAPE_CONTROL_FUNCTION)
        {
            i = 1;
        }
    }
    return found;
}

static TapeLabel* tape_cc_label(TapeCC* cc, uint32_t ident)
{
    TapeLabel* found = NULL;
    for (uint32_t i = 0; i < cc->label_count && found == NULL; i += 1)
    {
        if (cc->labels[i].ident == ident)
        {
            found = cc->labels + i;
        }
    }
    if (found == NULL)
    {
        if (cc->label_count >= cc->label_capacity)
        {
            tape_cc_bail(cc, "a function with too many labels for the path");
            found = cc->labels;
        }
        else
        {
            found = cc->labels + cc->label_count;
            cc->label_count += 1;
            *found = (TapeLabel){ .ident = ident };
        }
    }
    return found;
}

// return, with its expression if any: the value where the ABI wants it, then the frame's end.
static void tape_cc_return(TapeCC* cc)
{
    const uint32_t result_type = cc->types[cc->function_type >> BUSTER_TAPE_TYPE_SHIFT].inner;
    const uint32_t result_class = tape_cc_class(cc, result_type);
    cc->pos += 1;
    if (tape_cc_peek(cc, 0) != TAPE_SEMI)
    {
        tape_cc_expr(cc, 0);
        TapeValue* const v = cc->vtop;
        uint32_t from = tape_cc_decay(cc, v);
        if (tape_class_in(from, BUSTER_TAPE_CLASSES_WIDE128) && tape_class_in(result_class, BUSTER_TAPE_CLASSES_GP))
        {
            tape_cc_convert(cc, v, from, result_type);
            from = result_class;
        }
        if (result_class == TAPE_CLASS_VOID)
        {
            tape_cc_discard(cc, v);
        }
        else if (result_class == TAPE_CLASS_RECORD)
        {
            const TapeType* const record = cc->types + (result_type >> BUSTER_TAPE_TYPE_SHIFT);
            if (from != TAPE_CLASS_RECORD || tape_cc_size(cc, v->type) != record->size)
            {
                tape_cc_bail(cc, "a return of another type than the function's record");
            }
            else if (record->abi == BUSTER_TAPE_ABI_MEMORY)
            {
                // Copied to where the caller said; that address is the result.
                tape_cc_gp_evict(cc, TAPE_RAX);
                tape_cc_gp_take(cc, TAPE_RAX);
                tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, cc->return_slot);
                TapeValue target = { .type = result_type, .kind = TAPE_VALUE_IND, .reg = TAPE_RAX };
                tape_cc_copy_record(cc, &target, v, record->size);
                tape_cc_release(cc, v);
                tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, cc->return_slot);
            }
            else
            {
                // Its eightbytes into rax and rdx, xmm0 and xmm1, from a copy that is whole eightbytes long.
                const int32_t slot = tape_cc_temp_slot(cc, 16, 8);
                TapeValue copy = { .type = result_type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
                tape_cc_copy_record(cc, &copy, v, record->size);
                tape_cc_release(cc, v);
                const uint32_t first = tape_abi_eightbyte(record->abi, 0);
                const uint32_t second = tape_abi_eightbyte(record->abi, 1);
                uint32_t gp = 0;
                uint32_t xmm = 0;
                if (first == BUSTER_TAPE_ABI_SSE)
                {
                    tape_x_rb(cc, 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm++, TAPE_RBP, slot);
                }
                else
                {
                    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, gp++ == 0 ? TAPE_RAX : TAPE_RDX, TAPE_RBP, slot);
                }
                if (second == BUSTER_TAPE_ABI_SSE)
                {
                    tape_x_rb(cc, 0x10 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm, TAPE_RBP, slot + 8);
                }
                else if (second != 0)
                {
                    tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, gp == 0 ? TAPE_RAX : TAPE_RDX, TAPE_RBP, slot + 8);
                }
            }
        }
        else if (!tape_class_in(result_class, BUSTER_TAPE_CLASSES_SCALAR) || !tape_class_in(from, BUSTER_TAPE_CLASSES_SCALAR))
        {
            tape_cc_bail(cc, "a return of a type the path doesn't return");
        }
        else if (tape_class_in(result_class, BUSTER_TAPE_CLASSES_FLOAT))
        {
            if (from != result_class)
            {
                tape_cc_convert(cc, v, from, result_type);
            }
            tape_cc_to_xmm(cc, v, result_class);
            if (v->reg != 0)
            {
                tape_x_rr(cc, 0x28 | BUSTER_TAPE_X_0F, 0, v->reg);
            }
            cc->xmm_free |= 1u << v->reg;
        }
        else
        {
            uint32_t value_class = from;
            if (tape_class_in(from, BUSTER_TAPE_CLASSES_FLOAT) || (result_class == TAPE_CLASS_BOOL && from != TAPE_CLASS_BOOL))
            {
                tape_cc_convert(cc, v, from, result_type);
                value_class = result_class;
            }
            if (v->kind == TAPE_VALUE_FLAGS)
            {
                tape_cc_flags_to_reg(cc, v);
            }
            tape_cc_load_into(cc, v, value_class, tape_class_promote(result_class), TAPE_RAX);
        }
        cc->vtop -= 1;
    }
    tape_cc_expect(cc, TAPE_SEMI, "expected ; after return");
    tape_x_byte(cc, 0xc9);
    tape_x_byte(cc, 0xc3);
    cc->gp_free = BUSTER_TAPE_GP_TEMPS;
    cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
}

// A for statement's head: its first clause compiled, its condition, its third expression set aside.
static void tape_cc_for_head(TapeCC* cc)
{
    cc->pos += 1;
    tape_cc_expect(cc, TAPE_LPAREN, "expected ( after for");
    TapeControl* const control = tape_cc_control_push(cc, TAPE_CONTROL_FOR);
    cc->scope_depth += 1;
    const uint32_t first = tape_cc_peek(cc, 0);
    if (first == TAPE_SEMI)
    {
        cc->pos += 1;
    }
    else if (tape_cc_starts_type(cc, first, cc->data[cc->pos]) || (first >= TAPE_KW_TYPEDEF && first <= TAPE_KW_ALIGNAS))
    {
        (void)tape_cc_declaration(cc);
    }
    else
    {
        tape_cc_expression_statement(cc);
        tape_cc_expect(cc, TAPE_SEMI, "expected ; in a for statement");
    }
    cc->temps = cc->locals;
    control->top = tape_cc_here(cc);
    if (tape_cc_peek(cc, 0) != TAPE_SEMI)
    {
        tape_cc_expr(cc, 0);
        TapeValue* const v = cc->vtop;
        const uint32_t cls = tape_cc_decay(cc, v);
        if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR))
        {
            tape_cc_bail(cc, "a condition that isn't scalar");
        }
        else
        {
            tape_cc_to_flags(cc, v, cls);
            control->break_list = tape_cc_flags_branch_false(cc, v);
        }
        cc->vtop -= 1;
    }
    tape_cc_expect(cc, TAPE_SEMI, "expected ; in a for statement");
    // The third expression's tokens, to its parenthesis, set aside.
    control->a = cc->replay_used;
    control->b = cc->replay_used;
    control->c = tape_cc_peek(cc, 0) != TAPE_RPAREN;
    uint32_t depth = 0;
    bool copying = true;
    while (copying && cc->bail == NULL)
    {
        const uint32_t kind = tape_cc_peek(cc, 0);
        if (kind == TAPE_EOF || cc->replay_used + 4u >= cc->replay_capacity)
        {
            tape_cc_bail(cc, kind == TAPE_EOF ? "the unit ends inside a for statement" : "for statements' third expressions too long for the path");
        }
        else if (kind == TAPE_RPAREN && depth == 0)
        {
            copying = false;
        }
        else
        {
            depth += kind == TAPE_LPAREN;
            depth -= kind == TAPE_RPAREN;
            cc->replay_kinds[cc->replay_used] = (uint8_t)kind;
            cc->replay_data[cc->replay_used] = cc->data[cc->pos];
            cc->replay_used += 1;
            cc->pos += 1;
        }
    }
    cc->pos += 1;
    cc->replay_kinds[cc->replay_used] = TAPE_RPAREN;
    cc->replay_kinds[cc->replay_used + 1u] = TAPE_EOF;
    memset(cc->replay_kinds + cc->replay_used + 2u, TAPE_END, BUSTER_TAPE_WINDOW_PAD);
    cc->replay_used += 2;
    tape_cc_pairs_of(cc->replay_kinds + control->a, cc->replay_pairs + control->a, cc->replay_used - control->a);
}

// ---------------------------------------------------------------------------------------------------------------------
// Functions.

// The function's parameters leave their registers for the frame, and its names are bound.
static void tape_cc_parameters(TapeCC* cc, const TapeType* function)
{
    const uint32_t* const params = cc->params + function->first;
    const uint32_t result_type = function->inner;
    uint32_t gp = 0;
    uint32_t xmm = 0;
    uint32_t stack = 16;
    if (tape_cc_class(cc, result_type) == TAPE_CLASS_RECORD && cc->types[result_type >> BUSTER_TAPE_TYPE_SHIFT].abi == BUSTER_TAPE_ABI_MEMORY)
    {
        cc->locals += 8;
        cc->return_slot = -cc->locals;
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RDI, TAPE_RBP, cc->return_slot);
        gp = 1;
    }
    if (function->count != cc->param_name_count)
    {
        tape_cc_bail(cc, "a function definition whose parameters the path didn't name");
    }
    for (uint32_t i = 0; i < function->count && cc->bail == NULL; i += 1)
    {
        const uint32_t type = params[i];
        const uint32_t cls = tape_cc_class(cc, type);
        const uint32_t name = cc->param_names[i];
        const uint32_t size = tape_cc_size(cc, type);
        TapeValue binding = { .type = type, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP };
        if (cls == TAPE_CLASS_RECORD)
        {
            const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
            const uint32_t first = record->abi == BUSTER_TAPE_ABI_MEMORY ? 0u : tape_abi_eightbyte(record->abi, 0);
            const uint32_t second = record->abi == BUSTER_TAPE_ABI_MEMORY ? 0u : tape_abi_eightbyte(record->abi, 1);
            const uint32_t need_gp = (first == BUSTER_TAPE_ABI_INTEGER) + (second == BUSTER_TAPE_ABI_INTEGER);
            const uint32_t need_xmm = (first == BUSTER_TAPE_ABI_SSE) + (second == BUSTER_TAPE_ABI_SSE);
            if ((record->flags & BUSTER_TAPE_TYPE_COMPLETE) == 0)
            {
                tape_cc_bail(cc, "a parameter of an incomplete record type");
            }
            else if (first != 0 && gp + need_gp <= 6u && xmm + need_xmm <= 8u)
            {
                cc->locals = (int32_t)(((uint32_t)cc->locals + 16u + 15u) & ~15u);
                binding.disp = -cc->locals;
                if (first == BUSTER_TAPE_ABI_SSE)
                {
                    tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm++, TAPE_RBP, binding.disp);
                }
                else
                {
                    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[gp++], TAPE_RBP, binding.disp);
                }
                if (second == BUSTER_TAPE_ABI_SSE)
                {
                    tape_x_rb(cc, 0x11 | BUSTER_TAPE_X_0F | BUSTER_TAPE_X_F2, xmm++, TAPE_RBP, binding.disp + 8);
                }
                else if (second != 0)
                {
                    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[gp++], TAPE_RBP, binding.disp + 8);
                }
            }
            else
            {
                const uint32_t align = record->align > 8u ? 16u : 8u;
                stack = (stack + align - 1u) & ~(align - 1u);
                binding.disp = (int32_t)stack;
                stack += (size + 7u) & ~7u;
            }
        }
        else if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_SCALAR))
        {
            tape_cc_bail(cc, "a parameter of a type the path doesn't pass (long double, __int128)");
        }
        else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT))
        {
            if (xmm < 8u)
            {
                cc->locals = (int32_t)(((uint32_t)cc->locals + 8u + 7u) & ~7u);
                binding.disp = -cc->locals;
                tape_x_rb(cc, tape_x_store_ops[cls], xmm++, TAPE_RBP, binding.disp);
            }
            else
            {
                binding.disp = (int32_t)stack;
                stack += 8;
            }
        }
        else if (gp < 6u)
        {
            cc->locals = (int32_t)(((uint32_t)cc->locals + 8u + 7u) & ~7u);
            binding.disp = -cc->locals;
            // Eight bytes whatever the parameter's width: the caller's register holds the value extended as far
            // as its own type went, and the parameter reads its own width back.
            tape_x_rb(cc, tape_class_sizes[cls] == 8u ? 0x89u | BUSTER_TAPE_X_W : 0x89u, tape_arg_gp_regs[gp++], TAPE_RBP, binding.disp);
        }
        else
        {
            binding.disp = (int32_t)stack;
            stack += 8;
        }
        if (name != 0)
        {
            tape_cc_bind(cc, name, binding);
        }
    }
    if ((function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0)
    {
        // The register save area: the six general registers, then the eight vector ones where al says any came.
        cc->locals = (int32_t)(((uint32_t)cc->locals + 176u + 15u) & ~15u);
        cc->va_save = -cc->locals;
        for (uint32_t i = 0; i < 6u; i += 1)
        {
            tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, tape_arg_gp_regs[i], TAPE_RBP, cc->va_save + (int32_t)i * 8);
        }
        tape_x_rr(cc, 0x84, TAPE_RAX, TAPE_RAX);
        const uint32_t skip = tape_cc_jump_if(cc, TAPE_CC_E, 0);
        for (uint32_t i = 0; i < 8u; i += 1)
        {
            tape_x_rb(cc, 0x29 | BUSTER_TAPE_X_0F, i, TAPE_RBP, cc->va_save + 48 + (int32_t)i * 16);
        }
        tape_cc_patch_chain(cc, skip, tape_cc_here(cc));
        cc->va_gp = gp;
        cc->va_fp = xmm;
        cc->va_stack = stack;
    }
    if (cc->locals > cc->frame_max)
    {
        cc->frame_max = cc->locals;
    }
}

// A function's definition, from its body's `{` to its `}`.
// The kinds of `( ( void ) ( N ) )` as the eight bytes a load of them gives.
#define BUSTER_TAPE_SHAPE_VOID_CONSTANT ((uint64_t)TAPE_LPAREN | ((uint64_t)TAPE_LPAREN << 8) | ((uint64_t)TAPE_KW_VOID << 16) | ((uint64_t)TAPE_RPAREN << 24) | \
                                         ((uint64_t)TAPE_LPAREN << 32) | ((uint64_t)TAPE_INT << 40) | ((uint64_t)TAPE_RPAREN << 48) | ((uint64_t)TAPE_RPAREN << 56))
_Static_assert(BUSTER_TAPE_WINDOW_PAD >= 9u, "a statement's first nine kinds are read past the window's end");

static void tape_cc_function(TapeCC* cc, uint32_t sym, uint32_t type, uint32_t name)
{
    TapeCompiled* const compiled = cc->compiled;
    const TapeType* const function = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const uint32_t result_class = tape_cc_class(cc, function->inner);
    if ((compiled->syms[sym].flags & BUSTER_TAPE_SYM_DEFINED) != 0)
    {
        tape_cc_bail(cc, "a function defined twice");
        return;
    }
    if (result_class == TAPE_CLASS_F80 || result_class == TAPE_CLASS_UNSUPPORTED || (result_class == TAPE_CLASS_RECORD && !tape_cc_type_complete(cc, function->inner)))
    {
        tape_cc_bail(cc, "a function whose result's type the path doesn't return");
        return;
    }
    // Its place: aligned to 16, the gap filled with int3.
    while (((uintptr_t)(cc->cp - cc->text) & 15u) != 0)
    {
        *cc->cp++ = 0xcc;
    }
    const uint32_t start = tape_cc_here(cc);
    compiled->syms[sym].section = TAPE_SECTION_TEXT;
    compiled->syms[sym].value = start;
    compiled->syms[sym].flags |= BUSTER_TAPE_SYM_DEFINED;
    compiled->syms[sym].type = type;
    cc->function_type = type;
    cc->function_start = start;
    cc->locals = 0;
    cc->temps = 0;
    cc->frame_max = 0;
    cc->out_args_max = 0;
    cc->return_slot = 0;
    cc->va_save = 0;
    cc->label_count = 0;
    cc->case_count = 0;
    cc->replay_used = 0;
    cc->gp_free = BUSTER_TAPE_GP_TEMPS;
    cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
    // push rbp; mov rbp, rsp; sub rsp, frame (patched at the end).
    uint8_t* const p = cc->cp;
    p[0] = 0x55;
    p[1] = 0x48;
    p[2] = 0x89;
    p[3] = 0xe5;
    p[4] = 0x48;
    p[5] = 0x81;
    p[6] = 0xec;
    memset(p + 7, 0, 4);
    cc->cp = p + 11;
    cc->frame_patch = start + 7u;

    cc->pos += 1;
    cc->scope_depth = 1;
    TapeControl* const body = tape_cc_control_push(cc, TAPE_CONTROL_FUNCTION);
    (void)body;
    tape_cc_parameters(cc, function);

    bool running = true;
    while (running && cc->bail == NULL)
    {
        cc->temps = cc->locals;
        if (__builtin_expect(cc->cp > cc->text_limit, 0))
        {
            tape_cc_bail(cc, ".text is full");
        }
        const uint32_t kind = tape_cc_peek(cc, 0);
        bool ended = false;
        switch (kind)
        {
            case TAPE_LPAREN:
            {
                // `( ( void ) ( N ) ) ;`, what assert expands to under NDEBUG (5,422 statements of sqlite3.c, 6.8% of
                // its tokens): the expression compiler would emit nothing for it. Its first eight kinds are one
                // 64-bit compare; past the window's end they are the padding's and the general way reads on.
                uint64_t shape;
                memcpy(&shape, cc->kinds + cc->pos, 8);
                if (shape == BUSTER_TAPE_SHAPE_VOID_CONSTANT && cc->kinds[cc->pos + 8u] == TAPE_SEMI)
                {
                    cc->pos += 9;
                }
                else
                {
                    tape_cc_expression_statement(cc);
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after an expression");
                }
                ended = true;
                break;
            }
            case TAPE_LBRACE:
                (void)tape_cc_control_push(cc, TAPE_CONTROL_BLOCK);
                cc->scope_depth += 1;
                cc->pos += 1;
                break;
            case TAPE_RBRACE:
            {
                TapeControl* const control = cc->controls + cc->control_count - 1u;
                if (control->kind != TAPE_CONTROL_BLOCK && control->kind != TAPE_CONTROL_FUNCTION)
                {
                    tape_cc_bail(cc, "a } where a statement is expected");
                }
                else
                {
                    tape_cc_scope_close(cc, control->undo_mark);
                    cc->locals = (int32_t)control->locals_mark;
                    cc->scope_depth -= 1;
                    cc->control_count -= 1;
                    cc->pos += 1;
                    running = control->kind != TAPE_CONTROL_FUNCTION;
                    ended = running;
                }
                break;
            }
            case TAPE_KW_IF:
            {
                cc->pos += 1;
                const uint32_t chain = tape_cc_condition(cc);
                TapeControl* const control = tape_cc_control_push(cc, TAPE_CONTROL_IF);
                control->a = chain;
                break;
            }
            case TAPE_KW_WHILE:
            {
                cc->pos += 1;
                const uint32_t top = tape_cc_here(cc);
                const uint32_t chain = tape_cc_condition(cc);
                TapeControl* const control = tape_cc_control_push(cc, TAPE_CONTROL_WHILE);
                control->top = top;
                control->break_list = chain;
                break;
            }
            case TAPE_KW_DO:
            {
                cc->pos += 1;
                TapeControl* const control = tape_cc_control_push(cc, TAPE_CONTROL_DO);
                control->top = tape_cc_here(cc);
                break;
            }
            case TAPE_KW_FOR:
                tape_cc_for_head(cc);
                break;
            case TAPE_KW_SWITCH:
            {
                cc->pos += 1;
                tape_cc_expect(cc, TAPE_LPAREN, "expected ( after switch");
                tape_cc_expr(cc, 0);
                TapeValue* const v = cc->vtop;
                const uint32_t cls = tape_cc_decay(cc, v);
                TapeControl* const control = tape_cc_control_push(cc, TAPE_CONTROL_SWITCH);
                if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER))
                {
                    tape_cc_bail(cc, "a switch on a value that isn't an integer");
                }
                else
                {
                    // The value waits in a slot of the frame for the dispatch after the body.
                    const uint32_t promoted = tape_class_promote(cls);
                    if (v->kind == TAPE_VALUE_FLAGS)
                    {
                        tape_cc_flags_to_reg(cc, v);
                    }
                    cc->locals = (int32_t)(((uint32_t)cc->locals + 8u + 7u) & ~7u);
                    if (cc->locals > cc->frame_max)
                    {
                        cc->frame_max = cc->locals;
                    }
                    TapeValue slot = { .type = tape_class_types[promoted], .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = -cc->locals };
                    tape_cc_store(cc, &slot, v);
                    control->c = (uint32_t)cc->locals | ((uint32_t)tape_class_in(promoted, BUSTER_TAPE_CLASSES_WIDE) << 24);
                    if (cc->locals > 0xffffff)
                    {
                        tape_cc_bail(cc, "a frame too large for a switch");
                    }
                }
                cc->vtop -= 1;
                tape_cc_expect(cc, TAPE_RPAREN, "expected ) after a switch's value");
                control->a = tape_cc_jump(cc, 0);
                control->b = cc->case_count;
                break;
            }
            case TAPE_KW_CASE:
            case TAPE_KW_DEFAULT:
            {
                cc->pos += 1;
                TapeControl* control = NULL;
                for (uint32_t i = cc->control_count; i != 0 && control == NULL; i -= 1)
                {
                    if (cc->controls[i - 1u].kind == TAPE_CONTROL_SWITCH)
                    {
                        control = cc->controls + i - 1u;
                    }
                    else if (cc->controls[i - 1u].kind == TAPE_CONTROL_FUNCTION)
                    {
                        i = 1;
                    }
                }
                if (control == NULL)
                {
                    tape_cc_bail(cc, "a case outside a switch");
                }
                else if (kind == TAPE_KW_DEFAULT)
                {
                    control->top = tape_cc_here(cc) + 1u;
                }
                else
                {
                    int64_t value = tape_cc_constant_int(cc);
                    if (tape_cc_peek(cc, 0) == TAPE_ELLIPSIS)
                    {
                        tape_cc_bail(cc, "a case range");
                    }
                    if ((control->c >> 24) == 0)
                    {
                        value = (int32_t)value;
                    }
                    if (cc->case_count >= cc->case_capacity)
                    {
                        tape_cc_bail(cc, "a function with too many cases for the path");
                    }
                    else
                    {
                        cc->cases[cc->case_count] = (TapeCase){ .value = value, .offset = tape_cc_here(cc) };
                        cc->case_count += 1;
                    }
                }
                tape_cc_expect(cc, TAPE_COLON, "expected : after a case");
                break;
            }
            case TAPE_KW_BREAK:
            case TAPE_KW_CONTINUE:
            {
                cc->pos += 1;
                TapeControl* const control = tape_cc_control_find(cc, kind == TAPE_KW_CONTINUE);
                if (control == NULL)
                {
                    tape_cc_bail(cc, "a break or continue outside a loop");
                }
                else if (kind == TAPE_KW_BREAK)
                {
                    control->break_list = tape_cc_jump(cc, control->break_list);
                }
                else if (control->kind == TAPE_CONTROL_WHILE)
                {
                    tape_cc_jump_back(cc, control->top);
                }
                else
                {
                    control->continue_list = tape_cc_jump(cc, control->continue_list);
                }
                tape_cc_expect(cc, TAPE_SEMI, "expected ; after break or continue");
                ended = true;
                break;
            }
            case TAPE_KW_RETURN:
                tape_cc_return(cc);
                ended = true;
                break;
            case TAPE_KW_GOTO:
            {
                cc->pos += 1;
                if (tape_cc_peek(cc, 0) != TAPE_IDENT)
                {
                    tape_cc_bail(cc, "a goto without a label's name (a computed goto?)");
                }
                else
                {
                    TapeLabel* const label = tape_cc_label(cc, cc->data[cc->pos]);
                    cc->pos += 1;
                    if (label->offset != 0)
                    {
                        tape_cc_jump_back(cc, label->offset);
                    }
                    else
                    {
                        label->fixups = tape_cc_jump(cc, label->fixups);
                    }
                }
                tape_cc_expect(cc, TAPE_SEMI, "expected ; after goto");
                ended = true;
                break;
            }
            case TAPE_SEMI:
                cc->pos += 1;
                ended = true;
                break;
            case TAPE_IDENT:
                if (tape_cc_peek(cc, 1) == TAPE_COLON)
                {
                    TapeLabel* const label = tape_cc_label(cc, cc->data[cc->pos]);
                    if (label->offset != 0)
                    {
                        tape_cc_bail(cc, "a label defined twice");
                    }
                    label->offset = tape_cc_here(cc);
                    tape_cc_patch_chain(cc, label->fixups, label->offset);
                    label->fixups = 0;
                    cc->pos += 2;
                }
                else if (cc->bindings[cc->data[cc->pos]].kind == TAPE_VALUE_TYPEDEF)
                {
                    (void)tape_cc_declaration(cc);
                    ended = true;
                }
                else
                {
                    tape_cc_expression_statement(cc);
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after an expression");
                    ended = true;
                }
                break;
            case TAPE_KW_ATTRIBUTE:
            {
                // A statement attribute (fallthrough) with its semicolon, or a declaration's.
                TapeAttributes attributes = { 0 };
                const uint32_t hold = cc->hold;
                if (tape_cc_peek(cc, 1) == TAPE_LPAREN && tape_cc_peek(cc, 2) == TAPE_LPAREN && tape_cc_peek(cc, 3) == TAPE_IDENT &&
                    (cc->data[cc->pos + 3u] == cc->attribute_ids[14] || cc->data[cc->pos + 3u] == cc->attribute_ids[15]))
                {
                    tape_cc_attributes(cc, &attributes);
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after a statement attribute");
                }
                else
                {
                    (void)tape_cc_declaration(cc);
                }
                (void)hold;
                ended = true;
                break;
            }
            case TAPE_KW_EXTENSION:
                // Before a declaration or an expression: what follows says which.
                if (tape_cc_starts_type_at(cc, 1) || (tape_cc_peek(cc, 1) >= TAPE_KW_TYPEDEF && tape_cc_peek(cc, 1) <= TAPE_KW_STATIC_ASSERT))
                {
                    (void)tape_cc_declaration(cc);
                }
                else
                {
                    tape_cc_expression_statement(cc);
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after an expression");
                }
                ended = true;
                break;
            case TAPE_KW_ASM:
                tape_cc_bail(cc, "inline assembly");
                break;
            case TAPE_EOF:
                tape_cc_bail(cc, "the unit ends inside a function");
                break;
            default:
                if ((kind >= TAPE_KW_VOID && kind <= TAPE_KW_ALIGNAS) || kind == TAPE_KW_STATIC_ASSERT)
                {
                    (void)tape_cc_declaration(cc);
                }
                else
                {
                    tape_cc_expression_statement(cc);
                    tape_cc_expect(cc, TAPE_SEMI, "expected ; after an expression");
                }
                ended = true;
                break;
        }
        if (ended)
        {
            tape_cc_statement_end(cc);
        }
    }

    // The function's end: main returns 0 where control reaches it; then the frame's size, known at last.
    if (name == cc->id_main)
    {
        tape_x_rr(cc, 0x31, TAPE_RAX, TAPE_RAX);
    }
    tape_x_byte(cc, 0xc9);
    tape_x_byte(cc, 0xc3);
    const uint32_t frame = ((uint32_t)cc->frame_max + cc->out_args_max + 15u) & ~15u;
    memcpy(cc->text + cc->frame_patch, &frame, 4);
    for (uint32_t i = 0; i < cc->label_count; i += 1)
    {
        if (cc->labels[i].offset == 0)
        {
            tape_cc_bail(cc, "a goto to a label the function doesn't define");
        }
    }
    cc->scope_depth = 0;
    cc->control_count = 0;
    const uint32_t end = tape_cc_here(cc);
    compiled->syms[sym].size = end - start;
    if (compiled->function_count < compiled->function_capacity)
    {
        compiled->functions[compiled->function_count] = (TapeFunctionRange){ .start = start, .length = end - start };
        compiled->function_count += 1;
    }
    else
    {
        tape_cc_bail(cc, "the function table is full");
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The unit.

// The whole unit compiled into `compiled`, its object's layout made. False where the unit leaves the path, the
// reason at tape->bail.
#ifdef BUSTER_TAPE_DEBUG_STATS
static const TapeCC* tape_cc_debug_last;   // a harness's view of the tables' sizes after a compile
#endif

// A deferred body compiled (tape_cc_defer): its tokens, with the unit's end after them, read in place of the window's.
static void tape_cc_deferred_compile(TapeCC* cc, const TapeDeferred* deferred)
{
    uint8_t* const kinds = cc->deferred_body_kinds;
    uint32_t* const data = cc->deferred_body_data;
    memcpy(kinds, cc->deferred_kinds + deferred->first, deferred->count);
    memcpy(data, cc->deferred_data + deferred->first, (size_t)deferred->count * 4u);
    kinds[deferred->count] = TAPE_EOF;
    data[deferred->count] = 0;
    memset(kinds + deferred->count + 1u, TAPE_END, BUSTER_TAPE_WINDOW_PAD);
    tape_cc_pairs_of(kinds, cc->deferred_body_pairs, deferred->count + 1u);
    const uint8_t* const window_kinds = cc->kinds;
    const uint32_t* const window_data = cc->data;
    const uint8_t* const window_pairs = cc->pairs;
    const uint32_t pos = cc->pos;
    const uint32_t hold = cc->hold;
    cc->kinds = kinds;
    cc->data = data;
    cc->pairs = cc->deferred_body_pairs;
    cc->pos = 0;
    cc->hold = UINT32_MAX;
    memcpy(cc->param_names, cc->deferred_names + deferred->names_first, (size_t)deferred->name_count * 4u);
    cc->param_name_count = deferred->name_count;
    tape_cc_function(cc, deferred->sym, deferred->type, deferred->name);
    if (cc->bail == NULL && cc->kinds[cc->pos] != TAPE_EOF)
    {
        tape_cc_bail(cc, "an inline function's body the path didn't read to its end");
    }
    cc->kinds = window_kinds;
    cc->data = window_data;
    cc->pairs = window_pairs;
    cc->pos = pos;
    cc->hold = hold;
}

// The unit's end: every deferred body whose symbol something referred to, until the ones compiled refer to no more.
static __attribute__((noinline, cold)) void tape_cc_deferred_run(TapeCC* cc)
{
    bool more = true;
    while (more && cc->bail == NULL)
    {
        more = false;
        for (uint32_t i = 0; i < cc->deferred_count && cc->bail == NULL; i += 1)
        {
            TapeDeferred* const deferred = cc->deferred + i;
            if (deferred->compiled == 0 && (cc->compiled->syms[deferred->sym].flags & BUSTER_TAPE_SYM_REFERENCED) != 0)
            {
                deferred->compiled = 1;
                more = true;
                tape_cc_deferred_compile(cc, deferred);
            }
        }
    }
}

static bool tape_cc_compile(Tape* tape, TapeArena* arena, const CDirectRequest* request, TapeCompiled* compiled)
{
    TapeCC* const cc = (TapeCC*)tape_arena_span(arena, sizeof(TapeCC));
    bool ok = cc != NULL && tape_object_init(compiled, arena, &tape->idents, request == NULL || request->unwind_tables) && tape_cc_init(cc, tape, arena, request, compiled);
    if (!ok)
    {
        if (tape->bail == NULL)
        {
            tape->bail = "the generator's tables don't fit the reservation";
        }
    }
    else
    {
        bool running = true;
        while (running && cc->bail == NULL)
        {
            const uint32_t kind = tape_cc_peek(cc, 0);
            if (kind == TAPE_EOF)
            {
                running = false;
                if (cc->deferred_count != 0)
                {
                    tape_cc_deferred_run(cc);
                }
                if (cc->vector_pending != 0)
                {
                    tape_cc_bail(cc, "a vector_size attribute the path doesn't apply (on anything but a typedef)");
                }
            }
            else if (kind == TAPE_SEMI)
            {
                cc->pos += 1;
            }
            else if (kind == TAPE_KW_ASM)
            {
                tape_cc_bail(cc, "assembly at file scope");
            }
            else if (!tape_cc_declaration(cc))
            {
                if (kind == TAPE_PRAGMA_PACK)
                {
                    cc->pack = cc->data[cc->pos];
                    cc->pos += 1;
                }
                else
                {
                    tape_cc_bail(cc, "expected a declaration at file scope");
                }
            }
            else if (cc->pending_function)
            {
                cc->pending_function = false;
                tape_cc_function(cc, cc->pending_sym, cc->pending_type, cc->pending_name);
            }
        }
        compiled->sections[TAPE_SECTION_TEXT].used = (uint64_t)(cc->cp - cc->text);
#ifdef BUSTER_TAPE_DEBUG_STATS
        tape_cc_debug_last = cc;
#endif
        if (cc->bail == NULL && tape->bail != NULL)
        {
            cc->bail = tape->bail;
        }
        if (cc->bail == NULL && compiled->bail != NULL)
        {
            cc->bail = compiled->bail;
        }
        if (cc->bail == NULL && !tape_object_finish(compiled))
        {
            cc->bail = compiled->bail != NULL ? compiled->bail : "the object can't be laid out";
        }
        ok = cc->bail == NULL;
        if (!ok)
        {
            tape->bail = cc->bail;
        }
    }
    return ok;
}

#endif
