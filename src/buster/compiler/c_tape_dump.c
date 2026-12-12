// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// __builtin_dump_struct on the tape path (#4252: c_check_attested_test.c's census of CheckInput's and CheckInputReader's
// fields, in main_unit_checker.c). Included by c_tape_expr.c.
//
// Clang's BuiltinDumpStructGenerator (SemaChecking.cpp) makes `__builtin_dump_struct(p, printer, rest...)` a call of
// printer(rest..., format, operands...) a line: the record's type's name ("%s"), " {\n", then a line a field: its
// indent (two spaces a level), its type's name as its declaration spells it and its name ("%s%s %s "), a bit-field's
// width (": %zu "), then "=" and, for a field of a record type, " {\n", its fields one level deeper and "%s}\n" with its
// indent; for any other, " " and the value's format and "\n" (PrintfSpecifier::fixType's: a character pointer's
// "\"%.32s\"", another pointer's "%p", an integer's by its type, a size_t's and its kin's by their typedefs' names), or
// " *%p" and the field's address where no format fits (an array's, a 128-bit integer's). Unnamed bit-fields are skipped
// and anonymous members' fields flattened; the record's last line is "}\n". The full pipeline's c_check_program_dump.c
// has the same rules.
//
// The path makes those calls itself (no call of the expression engine or of tape_cc_call here: the call graph has no
// cycle). The record's pointer is evaluated once, as clang's is; the printer and the rest, which clang evaluates again
// for each call, once where that is the same (tape_cc_dump_scan, at the call's `(`: the printer a function's name or an
// unaddressed local's, each other argument a constant, an object's address, or an unaddressed local's value or its
// element's address). Each is kept in a slot of the frame; a line's operands are made into slots of their own, then
// loaded into the general registers and the stack's argument area, al cleared (a variadic printer's count of vector
// registers), and the printer called by its symbol or through its pointer. A member's type is spelled by the typedef
// its declaration named (TapeMember.pad, TapeSpec.named, which the plain units keep: the -g and the stream variants
// leave) over what its declarator added: pointers with their qualifiers, and arrays outside them.
//
// What leaves the unit, each with a reason: another shape of the printer or the rest; a pointer that isn't to a
// complete record; a floating field (its value would go in an XMM register) or a vector's; a type whose name the path
// doesn't spell (a function's, a pointer to an array, an unnamed record's, an enum's without a typedef); a typedef the
// member named that is out of scope; records nested deeper than BUSTER_TAPE_DUMP_DEPTH.

#ifndef BUSTER_C_TAPE_DUMP_C
#define BUSTER_C_TAPE_DUMP_C

#define BUSTER_TAPE_DUMP_DEPTH 32u     // records being dumped, one inside another
#define BUSTER_TAPE_DUMP_REST 8u       // the printer's arguments before the format
#define BUSTER_TAPE_DUMP_OPERANDS 6u   // a line's operands after the format
#define BUSTER_TAPE_DUMP_TEXT 512u     // a type's name, a format
#define BUSTER_TAPE_DUMP_STABLE 1u     // tape_cc_dump_scan's answer

// Whether the tokens from `at` to `end` (an argument's) are one the path evaluates once for every call: a constant
// (an integer, a number, a character, adjacent strings), an object's address (`&name`, then subscripts by integer
// constants and members), an unaddressed local's value, or its element's address (`&local[0]`). An unaddressed local
// (none of the function's locals' addresses taken so far) holds what it held for each of the calls.
static bool tape_cc_dump_stable(const TapeCC* cc, uint32_t at, uint32_t end)
{
    const uint8_t* const kinds = cc->kinds;
    bool stable = false;
    if (end == at + 1u && (BUSTER_TAPE_KIND_INT(kinds[at]) || kinds[at] == TAPE_NUMBER))
    {
        stable = true;
    }
    else if (end > at && kinds[at] == TAPE_STRING)
    {
        stable = true;
        for (uint32_t i = at; i < end; i += 1)
        {
            stable = stable && kinds[i] == TAPE_STRING;
        }
    }
    else if (end > at && kinds[at] == TAPE_IDENT)
    {
        // An unaddressed local's value, or an enumerator's.
        const TapeValue binding = cc->bindings[cc->data[at]];
        const bool local = binding.kind == TAPE_VALUE_LOCAL && !cc->guard_addressed && (tape_cc_own_qualifiers(binding.type) & BUSTER_TAPE_QUALIFIER_VOLATILE) == 0;
        stable = end == at + 1u && (local || binding.kind == TAPE_VALUE_IMM);
    }
    else if (end > at + 1u && kinds[at] == TAPE_AMP && kinds[at + 1u] == TAPE_IDENT)
    {
        // `&name` and its subscripts and members: an object's address, or, through a pointer local's value, its element's.
        const TapeValue binding = cc->bindings[cc->data[at + 1u]];
        const bool pointer = tape_cc_is_pointer(binding.type);
        const bool object = binding.kind == TAPE_VALUE_GLOBAL || (binding.kind == TAPE_VALUE_LOCAL && !pointer);
        const bool through = binding.kind == TAPE_VALUE_LOCAL && pointer && !cc->guard_addressed && (tape_cc_own_qualifiers(binding.type) & BUSTER_TAPE_QUALIFIER_VOLATILE) == 0;
        stable = object || (through && end > at + 2u && kinds[at + 2u] == TAPE_LBRACKET);
        uint32_t i = at + 2u;
        while (stable && i < end)
        {
            if (kinds[i] == TAPE_LBRACKET && i + 2u < end && BUSTER_TAPE_KIND_INT(kinds[i + 1u]) && kinds[i + 2u] == TAPE_RBRACKET)
            {
                i += 3u;
            }
            else if (kinds[i] == TAPE_DOT && i + 1u < end && kinds[i + 1u] == TAPE_IDENT && !through)
            {
                i += 2u;
            }
            else
            {
                stable = false;
            }
        }
    }
    return stable;
}

// The scan of __builtin_dump_struct's call as it opens (tape_cc_builtin_open_scan), from `open`, its name's `(`:
// BUSTER_TAPE_DUMP_STABLE where its printer and its other arguments are ones the path evaluates once (the record's
// pointer is evaluated once as it is), 0 otherwise or where the window ends first.
static __attribute__((noinline, cold)) uint32_t tape_cc_dump_scan(const TapeCC* cc, uint32_t open)
{
    const uint8_t* const kinds = cc->kinds;
    bool stable = kinds[open] == TAPE_LPAREN;
    uint32_t argument = 0;
    uint32_t depth = 0;
    uint32_t start = open + 1u;
    bool closed = false;
    for (uint32_t at = open; stable && !closed; at += 1u)
    {
        const uint32_t kind = kinds[at];
        if (kind == TAPE_END || kind == TAPE_EOF)
        {
            stable = false;
        }
        else if (kind == TAPE_LPAREN || kind == TAPE_LBRACKET || kind == TAPE_LBRACE)
        {
            depth += 1u;
        }
        else if ((kind == TAPE_RPAREN || kind == TAPE_RBRACKET || kind == TAPE_RBRACE) && depth > 1u)
        {
            depth -= 1u;
        }
        else if ((kind == TAPE_COMMA && depth == 1u) || kind == TAPE_RPAREN)
        {
            // An argument ends: the printer's a function's name or an unaddressed local's; another, a stable one.
            if (argument == 1u)
            {
                const TapeValue binding = cc->bindings[cc->data[start]];
                const bool function = binding.kind == TAPE_VALUE_GLOBAL && (cc->compiled->syms[binding.sym].flags & BUSTER_TAPE_SYM_FUNCTION) != 0;
                const bool local = binding.kind == TAPE_VALUE_LOCAL && !cc->guard_addressed && (tape_cc_own_qualifiers(binding.type) & BUSTER_TAPE_QUALIFIER_VOLATILE) == 0;
                stable = at == start + 1u && kinds[start] == TAPE_IDENT && (function || local);
            }
            else if (argument > 1u)
            {
                stable = tape_cc_dump_stable(cc, start, at);
            }
            argument += 1u;
            start = at + 1u;
            closed = kind == TAPE_RPAREN;
        }
    }
    return stable && argument >= 2u ? BUSTER_TAPE_DUMP_STABLE : 0u;
}

// A byte string appended to `text` (of BUSTER_TAPE_DUMP_TEXT bytes) at `*length`; false where it doesn't fit.
static bool tape_dump_append(char* text, uint32_t* length, const char* bytes, uint32_t count)
{
    const bool fits = *length + count < BUSTER_TAPE_DUMP_TEXT;
    if (fits)
    {
        memcpy(text + *length, bytes, count);
        *length += count;
        text[*length] = 0;
    }
    return fits;
}

static bool tape_dump_append_text(char* text, uint32_t* length, const char* bytes)
{
    return tape_dump_append(text, length, bytes, (uint32_t)strlen(bytes));
}

// clang's spelling of a basic type in C (TypePrinter's BuiltinType names): `_Bool` before C23 and `bool` from it; NULL for
// one the path doesn't spell.
static const char* tape_dump_basic_name(const TapeCC* cc, uint32_t basic)
{
    static const char* const names[TAPE_BASIC_COUNT] = {
        [TAPE_BASIC_VOID] = "void",
        [TAPE_BASIC_BOOL] = "_Bool",
        [TAPE_BASIC_CHAR] = "char",
        [TAPE_BASIC_SCHAR] = "signed char",
        [TAPE_BASIC_UCHAR] = "unsigned char",
        [TAPE_BASIC_SHORT] = "short",
        [TAPE_BASIC_USHORT] = "unsigned short",
        [TAPE_BASIC_INT] = "int",
        [TAPE_BASIC_UINT] = "unsigned int",
        [TAPE_BASIC_LONG] = "long",
        [TAPE_BASIC_ULONG] = "unsigned long",
        [TAPE_BASIC_LLONG] = "long long",
        [TAPE_BASIC_ULLONG] = "unsigned long long",
        [TAPE_BASIC_FLOAT] = "float",
        [TAPE_BASIC_DOUBLE] = "double",
        [TAPE_BASIC_LDOUBLE] = "long double",
        [TAPE_BASIC_INT128] = "__int128",
        [TAPE_BASIC_UINT128] = "unsigned __int128",
    };
    const char* name = basic < TAPE_BASIC_COUNT ? names[basic] : NULL;
    return basic == TAPE_BASIC_BOOL && cc->request->c23 ? "bool" : name;
}

// The qualifiers' words clang prints before a type's name (`const volatile`), each followed by a space.
static bool tape_dump_qualifiers(char* text, uint32_t* length, uint32_t qualifiers)
{
    bool fits = true;
    if ((qualifiers & BUSTER_TAPE_QUALIFIER_CONST) != 0)
    {
        fits = tape_dump_append_text(text, length, "const ");
    }
    if ((qualifiers & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0)
    {
        fits = fits && tape_dump_append_text(text, length, "volatile ");
    }
    return fits;
}

// The name of a record's type as clang's canonical type prints it, `struct tag` or `union tag`, into `text`; false for an
// unnamed one's (its scope's, which the path doesn't spell).
static bool tape_dump_record_name(const TapeCC* cc, uint32_t type, char* text, uint32_t* length)
{
    const TapeType* const record = cc->types + (type >> BUSTER_TAPE_TYPE_SHIFT);
    const bool named = (record->kind == TAPE_TYPE_STRUCT || record->kind == TAPE_TYPE_UNION) && record->tag != 0;
    return named && tape_dump_append_text(text, length, record->kind == TAPE_TYPE_STRUCT ? "struct " : "union ") &&
           tape_dump_append(text, length, tape_ident_text(cc->tape->names, record->tag), tape_ident_length(cc->tape->names, record->tag));
}

// The name of a member's type `type` as its declaration spells it, `named` the typedef its specifiers named (0: none),
// into `text` (clang's TypePrinter of the member's sugared type): the typedef's name or the base type's, with the
// qualifiers the declaration added before it, then the declarator's pointers (` *`, each with its own qualifiers) and
// arrays outside them (`[n]`). False where the path doesn't spell it: a function's type, a pointer to an array, a
// flexible array, an unnamed record's, an enum's without a typedef, or a typedef no longer in scope.
static bool tape_dump_type_name(const TapeCC* cc, uint32_t type, uint32_t named, char* text, uint32_t* length)
{
    uint32_t pointers[16];
    uint32_t pointer_count = 0;
    uint32_t arrays[8];
    uint32_t array_count = 0;
    const TapeValue typedef_binding = named != 0 ? cc->bindings[named] : (TapeValue){ .kind = TAPE_VALUE_NONE };
    bool ok = named == 0 || typedef_binding.kind == TAPE_VALUE_TYPEDEF;
    bool base = false;
    uint32_t at = type;
    while (ok && !base)
    {
        const uint32_t cls = tape_cc_class(cc, at);
        if (named != 0 && tape_cc_unqualified(at) == tape_cc_unqualified(typedef_binding.type))
        {
            base = true;
        }
        else if (tape_cc_is_pointer(at))
        {
            // (A pointer outside an array: a pointer to an array, which clang prints in parentheses.)
            ok = pointer_count < 16u && array_count == 0;
            pointers[pointer_count] = tape_cc_own_qualifiers(at);
            pointer_count += (uint32_t)ok;
            at = tape_cc_pointee(cc, at);
        }
        else if (cls == TAPE_CLASS_ARRAY)
        {
            const TapeType* const array = cc->types + (at >> BUSTER_TAPE_TYPE_SHIFT);
            ok = array_count < 8u && pointer_count == 0 && (array->flags & BUSTER_TAPE_TYPE_FLEXIBLE) == 0 && !tape_cc_is_variable(cc, at);
            arrays[array_count] = array->count;
            array_count += (uint32_t)ok;
            at = array->inner;
        }
        else
        {
            base = named == 0;
            ok = base;
        }
    }
    *length = 0;
    text[0] = 0;
    if (ok)
    {
        // The base: its own qualifiers (those the typedef doesn't hold), then its name.
        const uint32_t own = tape_cc_own_qualifiers(at) & ~(named != 0 ? tape_cc_own_qualifiers(typedef_binding.type) : 0u);
        ok = tape_dump_qualifiers(text, length, own);
        const uint32_t unqualified = tape_cc_unqualified(at);
        const uint32_t basic = unqualified >> BUSTER_TAPE_TYPE_SHIFT;
        const TapeType* const record = cc->types + basic;
        if (named != 0)
        {
            ok = ok && tape_dump_append(text, length, tape_ident_text(cc->tape->names, named), tape_ident_length(cc->tape->names, named));
        }
        else if (record->kind == TAPE_TYPE_STRUCT || record->kind == TAPE_TYPE_UNION)
        {
            ok = ok && tape_dump_record_name(cc, unqualified, text, length);
        }
        else
        {
            const char* const name = unqualified < BUSTER_TAPE_ENUM_HANDLE && record->kind == TAPE_TYPE_BASIC && (unqualified & BUSTER_TAPE_TYPE_DEPTH) == 0 ? tape_dump_basic_name(cc, basic) : NULL;
            ok = ok && name != NULL && tape_dump_append_text(text, length, name);
        }
    }
    // The pointers, innermost first, then the arrays, outermost first.
    for (uint32_t p = pointer_count; ok && p != 0; p -= 1u)
    {
        const bool after_star = *length != 0 && text[*length - 1u] == '*';
        ok = tape_dump_append_text(text, length, after_star ? "*" : " *");
        const uint32_t qualifiers = pointers[p - 1u];
        if ((qualifiers & BUSTER_TAPE_QUALIFIER_CONST) != 0)
        {
            ok = ok && tape_dump_append_text(text, length, "const");
        }
        if ((qualifiers & BUSTER_TAPE_QUALIFIER_VOLATILE) != 0)
        {
            ok = ok && tape_dump_append_text(text, length, (qualifiers & BUSTER_TAPE_QUALIFIER_CONST) != 0 ? " volatile" : "volatile");
        }
    }
    for (uint32_t a = 0; ok && a < array_count; a += 1u)
    {
        char bound[24];
        const int written = snprintf(bound, sizeof(bound), "[%u]", arrays[a]);
        ok = written > 0 && tape_dump_append(text, length, bound, (uint32_t)written);
    }
    return ok;
}

// The length modifier clang's format gives an integer member spelled by the typedef `named` (namedTypeToLengthModifier):
// z for size_t and ssize_t, t for ptrdiff_t, j for intmax_t and uintmax_t, through the typedefs that spell the whole type
// (each typedef's link to the one its specifiers named, TapeValue.sym of a plain unit's typedef binding); 0 otherwise,
// and before C99.
static char tape_dump_named_length(const TapeCC* cc, uint32_t named, uint32_t bare)
{
    char result = 0;
    uint32_t spelling = cc->request->c89 ? 0u : named;
    for (uint32_t guard = 0; result == 0 && spelling != 0 && guard < 64u; guard += 1u)
    {
        const TapeValue binding = cc->bindings[spelling];
        const bool whole = binding.kind == TAPE_VALUE_TYPEDEF && tape_cc_unqualified(binding.type) == bare;
        const char* const name = tape_ident_text(cc->tape->names, spelling);
        const uint32_t length = tape_ident_length(cc->tape->names, spelling);
        if (whole)
        {
            result = (length == 6u && memcmp(name, "size_t", 6) == 0) || (length == 7u && memcmp(name, "ssize_t", 7) == 0) ? 'z' :
                     length == 9u && memcmp(name, "ptrdiff_t", 9) == 0                                                    ? 't' :
                     (length == 8u && memcmp(name, "intmax_t", 8) == 0) || (length == 9u && memcmp(name, "uintmax_t", 9) == 0) ? 'j' : 0;
        }
        spelling = whole ? binding.sym : 0u;
    }
    return result;
}

// A field's value's format (clang's appendFormatSpecifier) for a member of `type` spelled by `named`, written to
// `format`, and the class its value is passed as (the promoted type's, a variadic argument's): 0 where none fits, whose
// field prints as " *%p" of its address; UINT32_MAX where the path leaves (a floating value, a vector's).
static uint32_t tape_dump_specifier(const TapeCC* cc, uint32_t type, uint32_t named, char* format)
{
    const uint32_t bare = tape_cc_unqualified(type);
    const uint32_t cls = tape_cc_class(cc, bare);
    const uint32_t basic = bare >> BUSTER_TAPE_TYPE_SHIFT;
    const bool enumeration = bare >= BUSTER_TAPE_ENUM_HANDLE && !tape_cc_is_pointer(bare);
    uint32_t passed = 0;
    format[0] = 0;
    if (tape_cc_is_pointer(bare))
    {
        const uint32_t pointee = tape_cc_unqualified(tape_cc_pointee(cc, bare));
        const bool string = pointee == BUSTER_TAPE_T_CHAR || pointee == BUSTER_TAPE_TYPE(TAPE_BASIC_SCHAR) || pointee == BUSTER_TAPE_TYPE(TAPE_BASIC_UCHAR);
        strcpy(format, string ? "\"%.32s\"" : "%p");
        passed = TAPE_CLASS_PTR;
    }
    else if (!enumeration && (basic == TAPE_BASIC_BOOL || basic == TAPE_BASIC_CHAR || basic == TAPE_BASIC_SCHAR || basic == TAPE_BASIC_UCHAR))
    {
        const bool is_unsigned = basic == TAPE_BASIC_UCHAR || (basic == TAPE_BASIC_CHAR && tape_cc_class(cc, BUSTER_TAPE_T_CHAR) == TAPE_CLASS_U8);
        strcpy(format, basic == TAPE_BASIC_BOOL ? "%d" : is_unsigned ? "%hhu" : "%hhd");
        passed = TAPE_CLASS_I32;
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_FLOAT) || cls == TAPE_CLASS_F80 || cls == TAPE_CLASS_RECORD)
    {
        // (A floating value goes in an XMM register, which the path's calls here don't load; a record here is a vector.)
        passed = UINT32_MAX;
    }
    else if (tape_class_in(cls, BUSTER_TAPE_CLASSES_INTEGER) && cls != TAPE_CLASS_BOOL)
    {
        const uint32_t size = tape_class_sizes[cls];
        const bool is_signed = tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED);
        // An enum's format is its underlying type's: a long long's ll, a long's l, by its basic type.
        const uint32_t underlying = enumeration ? cc->types[basic].inner >> BUSTER_TAPE_TYPE_SHIFT : basic;
        const char* const length = size == 1u ? "hh" : size == 2u ? "h" : underlying == TAPE_BASIC_LONG || underlying == TAPE_BASIC_ULONG ? "l" :
                                   underlying == TAPE_BASIC_LLONG || underlying == TAPE_BASIC_ULLONG ? "ll" : size == 8u ? "l" : "";
        const char modifier = enumeration ? 0 : tape_dump_named_length(cc, named, bare);
        snprintf(format, 16, "%%%s%c", modifier != 0 ? (char[2]){ modifier, 0 } : length, is_signed ? 'd' : 'u');
        passed = size == 8u ? TAPE_CLASS_I64 : TAPE_CLASS_I32;
    }
    return passed;
}

// A line's operand: a string of the strings' section (its literal's offset), a constant, a field's value of `type` at
// `offset` in the record (promoted to `passed`'s class), or a field's address.
typedef enum TapeDumpKind
{
    TAPE_DUMP_STRING,
    TAPE_DUMP_CONSTANT,
    TAPE_DUMP_VALUE,
    TAPE_DUMP_ADDRESS,
} TapeDumpKind;

typedef struct TapeDumpOperand TapeDumpOperand;
struct TapeDumpOperand
{
    uint64_t value;
    uint32_t type;
    uint32_t passed;
    uint8_t kind;
};

// The call state: the printer (its symbol where it is a function's, else its slot), the rest's slots, the record's
// pointer's slot, and the slots a line's arguments are made in.
typedef struct TapeDumpCall TapeDumpCall;
struct TapeDumpCall
{
    uint32_t printer_sym;
    int32_t printer_slot;
    int32_t pointer_slot;
    int32_t rest[BUSTER_TAPE_DUMP_REST];
    uint32_t rest_count;
    int32_t arguments[BUSTER_TAPE_DUMP_REST + 1u + BUSTER_TAPE_DUMP_OPERANDS];
};

// A string's literal in the strings' section: its offset.
static uint32_t tape_dump_literal(TapeCC* cc, const char* text, uint32_t length)
{
    return tape_cc_store_literal(cc, (const uint8_t*)text, length, true);
}

// The address of the string at `offset` of the strings' section into `slot`.
static void tape_dump_string_to(TapeCC* cc, uint32_t offset, int32_t slot)
{
    const uint32_t reg = tape_cc_gp_alloc(cc);
    const TapeValue string = { .type = BUSTER_TAPE_T_CHAR, .kind = TAPE_VALUE_GLOBAL, .disp = (int32_t)offset, .sym = cc->compiled->section_syms[TAPE_SECTION_STRINGS] };
    tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, reg, &string, 0);
    tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, reg, TAPE_RBP, slot);
    cc->gp_free |= 1u << reg;
}

// One line's call: printer(rest..., format, operands...), each argument made into its slot first, then loaded into its
// register or stored to the stack's argument area (the seventh on), al cleared, and the call.
static void tape_dump_line(TapeCC* cc, const TapeDumpCall* call, const char* format, const TapeDumpOperand* operands, uint32_t count)
{
    static const uint8_t registers[6] = { TAPE_RDI, TAPE_RSI, TAPE_RDX, TAPE_RCX, 8, 9 };
    uint32_t argc = 0;
    int32_t slots[BUSTER_TAPE_DUMP_REST + 1u + BUSTER_TAPE_DUMP_OPERANDS];
    for (uint32_t r = 0; r < call->rest_count; r += 1)
    {
        slots[argc++] = call->rest[r];
    }
    const int32_t format_slot = call->arguments[argc];
    tape_dump_string_to(cc, tape_dump_literal(cc, format, (uint32_t)strlen(format)), format_slot);
    slots[argc++] = format_slot;
    for (uint32_t o = 0; o < count && cc->bail == NULL; o += 1)
    {
        const TapeDumpOperand* const operand = operands + o;
        const int32_t slot = call->arguments[argc];
        if (operand->kind == TAPE_DUMP_STRING)
        {
            tape_dump_string_to(cc, (uint32_t)operand->value, slot);
        }
        else if (operand->kind == TAPE_DUMP_CONSTANT)
        {
            const TapeValue place = { .type = BUSTER_TAPE_T_ULONG, .kind = TAPE_VALUE_LOCAL, .reg = TAPE_RBP, .disp = slot };
            tape_x_mov_mi(cc, &place, (int32_t)operand->value, 8);
        }
        else
        {
            // The record's pointer, then the field's address, or its value promoted.
            const uint32_t base = tape_cc_gp_alloc(cc);
            tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, base, TAPE_RBP, call->pointer_slot);
            TapeValue field = { .type = operand->type, .kind = TAPE_VALUE_IND, .reg = (uint8_t)base, .disp = (int32_t)operand->value };
            if (operand->kind == TAPE_DUMP_ADDRESS)
            {
                tape_x_rm(cc, 0x8d | BUSTER_TAPE_X_W, base, &field, 0);
                tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, base, TAPE_RBP, slot);
                cc->gp_free |= 1u << base;
            }
            else
            {
                uint32_t cls = tape_cc_class(cc, field.type);
                if (cls == TAPE_CLASS_BITFIELD)
                {
                    tape_cc_bitfield_load(cc, &field);
                    cls = tape_cc_class(cc, field.type);
                }
                const uint32_t to = operand->passed == TAPE_CLASS_PTR ? BUSTER_TAPE_T_ULONG : operand->passed == TAPE_CLASS_I64 ? (tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) ? BUSTER_TAPE_T_LONG : BUSTER_TAPE_T_ULONG) :
                                    (tape_class_in(cls, BUSTER_TAPE_CLASSES_SIGNED) || tape_class_sizes[cls] < 4u ? BUSTER_TAPE_T_INT : BUSTER_TAPE_T_UINT);
                const uint32_t to_class = tape_cc_class(cc, to);
                if (cls == TAPE_CLASS_PTR)
                {
                    field.type = BUSTER_TAPE_T_ULONG;
                    cls = TAPE_CLASS_U64;
                }
                if (cls != to_class)
                {
                    tape_cc_convert(cc, &field, cls, to);
                }
                tape_cc_to_reg(cc, &field, to_class);
                tape_x_rb(cc, 0x89 | (tape_class_sizes[to_class] == 8u ? BUSTER_TAPE_X_W : 0u), field.reg, TAPE_RBP, slot);
                tape_cc_release(cc, &field);
            }
            cc->gp_free = BUSTER_TAPE_GP_TEMPS;
        }
        slots[argc++] = slot;
    }
    // The arguments' places, the stack's first (through rax), then the registers; al cleared; the call.
    const uint32_t stacked = argc > 6u ? argc - 6u : 0u;
    if (stacked * 8u > cc->out_args_max)
    {
        cc->out_args_max = stacked * 8u;
    }
    for (uint32_t a = 6; a < argc; a += 1)
    {
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RBP, slots[a]);
        tape_x_rb(cc, 0x89 | BUSTER_TAPE_X_W, TAPE_RAX, TAPE_RSP, (int32_t)((a - 6u) * 8u));
    }
    for (uint32_t a = 0; a < argc && a < 6u; a += 1)
    {
        tape_x_rb(cc, 0x8b | BUSTER_TAPE_X_W, registers[a], TAPE_RBP, slots[a]);
    }
    tape_x_rr(cc, 0x31, TAPE_RAX, TAPE_RAX);
    if (call->printer_sym != 0)
    {
        uint8_t* const p = cc->cp;
        p[0] = 0xe8;
        memset(p + 1, 0, 4);
        cc->cp = p + 5;
        TapeCompiled* const compiled = cc->compiled;
        const uint8_t internal = BUSTER_TAPE_SYM_STATIC | BUSTER_TAPE_SYM_FUNCTION;
        if ((compiled->syms[call->printer_sym].flags & internal) == internal)
        {
            tape_object_fixup(compiled, (uint64_t)(p + 1 - cc->text), call->printer_sym);
        }
        else
        {
            compiled->syms[call->printer_sym].flags |= BUSTER_TAPE_SYM_REFERENCED;
            tape_object_reloc(compiled, TAPE_SECTION_TEXT, (uint64_t)(p + 1 - cc->text), call->printer_sym, -4, R_X86_64_PLT32);
        }
    }
    else
    {
        // call qword [rbp + slot]
        tape_x_rb(cc, 0xff, 2, TAPE_RBP, call->printer_slot);
    }
    cc->calls += 1;
    cc->gp_free = BUSTER_TAPE_GP_TEMPS;
    cc->xmm_free = BUSTER_TAPE_XMM_TEMPS;
}

// A value of the call's (the record's pointer, a function pointer, a rest's argument) into a slot of its own: a general
// register's class alone, which the call passes as it is (a pointer, an integer of 8 bytes or fewer, promoted).
static int32_t tape_dump_keep(TapeCC* cc, TapeValue* v)
{
    const int32_t slot = tape_cc_temp_slot(cc, 8, 8);
    if (v->kind == TAPE_VALUE_FLAGS)
    {
        tape_cc_flags_to_reg(cc, v);
    }
    uint32_t cls = tape_cc_decay(cc, v);
    if (!tape_class_in(cls, BUSTER_TAPE_CLASSES_GP))
    {
        tape_cc_bail(cc, "a __builtin_dump_struct argument of a type its calls here don't pass (a floating one, a record)");
    }
    else
    {
        if (tape_class_sizes[cls] < 4u)
        {
            // (A narrower integer's promotion, an int's.)
            tape_cc_convert(cc, v, cls, BUSTER_TAPE_T_INT);
            cls = TAPE_CLASS_I32;
        }
        tape_cc_to_reg(cc, v, cls);
        tape_x_rb(cc, 0x89 | (tape_class_sizes[cls] == 8u ? BUSTER_TAPE_X_W : 0u), v->reg, TAPE_RBP, slot);
        tape_cc_release(cc, v);
    }
    v->kind = TAPE_VALUE_VOID;
    return slot;
}

// Whether the printer (`printer`, a function's designator or a pointer to one) takes the calls clang makes of it,
// printer(rest..., format, operands...) (#4252: tests/checker/generic-builtins/0186.c to 0189.c, clang's errors): a
// prototyped variadic function whose fixed parameters are the rest's, each of its argument's very type (an object
// pointer for a pointer to void, a null pointer constant for any pointer), and then the format's, a pointer to char or
// to void. Any other leaves for the full pipeline, which says what clang says.
static bool tape_dump_printer_takes(TapeCC* cc, const TapeValue* printer, const TapeValue* rest, uint32_t rest_count)
{
    const uint32_t cls = tape_cc_class(cc, printer->type);
    const uint32_t function_type = cls == TAPE_CLASS_FUNCTION ? printer->type : (cls == TAPE_CLASS_PTR ? tape_cc_pointee(cc, printer->type) : BUSTER_TAPE_T_VOID);
    const TapeType* const function = cc->types + (tape_cc_unqualified(function_type) >> BUSTER_TAPE_TYPE_SHIFT);
    bool takes = (function_type & BUSTER_TAPE_TYPE_DEPTH) == 0 && function->kind == TAPE_TYPE_FUNCTION && (function->flags & BUSTER_TAPE_TYPE_VARIADIC) != 0 &&
                 (function->flags & BUSTER_TAPE_TYPE_OLD_STYLE) == 0 && function->count == rest_count + 1u;
    for (uint32_t r = 0; takes && r < rest_count; r += 1)
    {
        const uint32_t parameter = tape_cc_unqualified(cc->params[function->first + r]);
        const uint32_t argument = tape_cc_unqualified(rest[r].type);
        const bool void_pointer = tape_cc_is_pointer(parameter) && tape_cc_unqualified(tape_cc_pointee(cc, parameter)) == BUSTER_TAPE_T_VOID;
        const bool object_pointer = tape_cc_is_pointer(argument) && tape_cc_class(cc, tape_cc_pointee(cc, argument)) != TAPE_CLASS_FUNCTION;
        const bool null = rest[r].kind == TAPE_VALUE_IMM && rest[r].imm == 0 && tape_class_in(tape_cc_class(cc, argument), BUSTER_TAPE_CLASSES_INTEGER);
        takes = parameter == argument || (void_pointer && object_pointer) || (tape_cc_is_pointer(parameter) && null);
    }
    if (takes)
    {
        const uint32_t format = tape_cc_unqualified(cc->params[function->first + rest_count]);
        const uint32_t pointee = tape_cc_is_pointer(format) ? tape_cc_unqualified(tape_cc_pointee(cc, format)) : BUSTER_TAPE_T_INT;
        takes = pointee == BUSTER_TAPE_T_VOID || pointee == BUSTER_TAPE_TYPE(TAPE_BASIC_CHAR);
    }
    return takes;
}

// __builtin_dump_struct(p, printer, rest...) (c_tape_builtins.c's late call; `scan` tape_cc_dump_scan's answer): the
// record's lines, a call each, by an explicit stack of the records being dumped.
static __attribute__((noinline, cold)) TapeValue tape_cc_builtin_dump_struct(TapeCC* cc, TapeValue* args, uint32_t argc, uint32_t scan)
{
    typedef struct
    {
        uint32_t type;        // the record's (its index in TapeCC.types)
        uint32_t index;       // its next member
        uint64_t offset;      // its place in the dumped record
        uint32_t depth;       // its fields' level
        uint32_t indent;      // its closing line's indent's literal (UINT32_MAX: the dumped record's)
        bool anonymous;       // an anonymous member's, which has no lines of its own
    } Frame;
    TapeValue result = { .type = BUSTER_TAPE_T_VOID, .kind = TAPE_VALUE_VOID };
    const uint32_t pointer_class = argc >= 2u ? tape_cc_decay(cc, args) : (uint32_t)TAPE_CLASS_VOID;
    const uint32_t record_type = pointer_class == TAPE_CLASS_PTR ? tape_cc_pointee(cc, args[0].type) : BUSTER_TAPE_T_VOID;
    const TapeType* const record = cc->types + (record_type >> BUSTER_TAPE_TYPE_SHIFT);
#if BUSTER_TAPE_DWARF || BUSTER_TAPE_STREAM
    tape_cc_bail(cc, "__builtin_dump_struct in the -g or the stream's variant, which keeps no member's spelling");
#endif
    if (scan != BUSTER_TAPE_DUMP_STABLE || argc < 2u || argc - 2u > BUSTER_TAPE_DUMP_REST)
    {
        tape_cc_bail(cc, "a __builtin_dump_struct whose printer or other arguments its calls would evaluate again");
    }
    else if (pointer_class != TAPE_CLASS_PTR || tape_cc_is_pointer(record_type) || (record->kind != TAPE_TYPE_STRUCT && record->kind != TAPE_TYPE_UNION) ||
             !tape_cc_type_complete(cc, record_type) || cc->dead != 0 || cc->constant != 0)
    {
        tape_cc_bail(cc, "a __builtin_dump_struct of something but a pointer to a complete record, or where its code isn't kept");
    }
    TapeDumpCall call = { .printer_sym = 0 };
    char header[BUSTER_TAPE_DUMP_TEXT];
    uint32_t header_length = 0;
    if (cc->bail == NULL && !tape_dump_record_name(cc, tape_cc_unqualified(record_type), header, &header_length))
    {
        tape_cc_bail(cc, "a __builtin_dump_struct of an unnamed record, whose name the path doesn't spell");
    }
    if (cc->bail == NULL && !tape_dump_printer_takes(cc, args + 1, args + 2, argc - 2u))
    {
        tape_cc_bail(cc, "a __builtin_dump_struct whose printer doesn't take its calls as clang makes them (clang's error)");
    }
    if (cc->bail == NULL)
    {
        // Every value the stack holds out of registers, then the call's own into slots.
        tape_cc_spill_all(cc, cc->values, cc->vtop);
        call.pointer_slot = tape_dump_keep(cc, args);
        TapeValue* const printer = args + 1;
        const bool function = printer->kind == TAPE_VALUE_GLOBAL && (cc->compiled->syms[printer->sym].flags & BUSTER_TAPE_SYM_FUNCTION) != 0 &&
                              tape_cc_class(cc, printer->type) == TAPE_CLASS_FUNCTION;
        if (function)
        {
            call.printer_sym = printer->sym;
            printer->kind = TAPE_VALUE_VOID;
        }
        else
        {
            call.printer_slot = tape_dump_keep(cc, printer);
        }
        call.rest_count = argc - 2u;
        for (uint32_t r = 0; r < call.rest_count && cc->bail == NULL; r += 1)
        {
            call.rest[r] = tape_dump_keep(cc, args + 2u + r);
        }
        for (uint32_t a = call.rest_count; a < sizeof(call.arguments) / sizeof(call.arguments[0]); a += 1)
        {
            call.arguments[a] = tape_cc_temp_slot(cc, 8, 8);
        }
    }
    if (cc->bail == NULL)
    {
        const TapeDumpOperand title = { .kind = TAPE_DUMP_STRING, .value = tape_dump_literal(cc, header, header_length) };
        tape_dump_line(cc, &call, "%s", &title, 1);
        tape_dump_line(cc, &call, " {\n", NULL, 0);
    }
    Frame stack[BUSTER_TAPE_DUMP_DEPTH];
    uint32_t depth = 0;
    stack[depth++] = (Frame){ .type = record_type >> BUSTER_TAPE_TYPE_SHIFT, .indent = UINT32_MAX };
    while (depth != 0 && cc->bail == NULL)
    {
        Frame* const top = stack + depth - 1u;
        const TapeType* const current = cc->types + top->type;
        if (top->index >= current->count)
        {
            const Frame done = *top;
            depth -= 1u;
            if (!done.anonymous && done.indent != UINT32_MAX)
            {
                const TapeDumpOperand indent = { .kind = TAPE_DUMP_STRING, .value = done.indent };
                tape_dump_line(cc, &call, "%s}\n", &indent, 1);
            }
            else if (!done.anonymous)
            {
                tape_dump_line(cc, &call, "}\n", NULL, 0);
            }
        }
        else
        {
            const TapeMember member = cc->members[current->first + top->index];
            top->index += 1u;
            const uint32_t type = member.type;
            const uint32_t cls = tape_cc_class(cc, type);
            const bool bits = cls == TAPE_CLASS_BITFIELD;
            const uint32_t declared = bits ? cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].inner : type;
            const TapeType* const inner = cc->types + (tape_cc_unqualified(declared) >> BUSTER_TAPE_TYPE_SHIFT);
            const bool record_kind = !tape_cc_is_pointer(declared) && !bits && (inner->kind == TAPE_TYPE_STRUCT || inner->kind == TAPE_TYPE_UNION);
            const uint64_t offset = top->offset + member.offset;
            if (member.name == 0 && record_kind)
            {
                // An anonymous struct or union: its fields at this level.
                if (depth < BUSTER_TAPE_DUMP_DEPTH)
                {
                    stack[depth++] = (Frame){ .type = tape_cc_unqualified(declared) >> BUSTER_TAPE_TYPE_SHIFT, .offset = offset, .depth = top->depth, .indent = top->indent, .anonymous = true };
                }
                else
                {
                    tape_cc_bail(cc, "a __builtin_dump_struct of records nested deeper than the path dumps");
                }
            }
            else if (member.name != 0)
            {
                const uint32_t field_depth = top->depth + 1u;
                char spaces[2u * BUSTER_TAPE_DUMP_DEPTH + 2u];
                memset(spaces, ' ', 2u * field_depth);
                const uint32_t indent = tape_dump_literal(cc, spaces, 2u * field_depth);
                char type_name[BUSTER_TAPE_DUMP_TEXT];
                uint32_t type_length = 0;
                if (!tape_dump_type_name(cc, declared, member.pad, type_name, &type_length))
                {
                    tape_cc_bail(cc, "a __builtin_dump_struct of a member whose type's name the path doesn't spell");
                }
                TapeDumpOperand operands[BUSTER_TAPE_DUMP_OPERANDS];
                uint32_t count = 0;
                operands[count++] = (TapeDumpOperand){ .kind = TAPE_DUMP_STRING, .value = indent };
                operands[count++] = (TapeDumpOperand){ .kind = TAPE_DUMP_STRING, .value = tape_dump_literal(cc, type_name, type_length) };
                operands[count++] = (TapeDumpOperand){ .kind = TAPE_DUMP_STRING,
                                                       .value = tape_dump_literal(cc, tape_ident_text(cc->tape->names, member.name), tape_ident_length(cc->tape->names, member.name)) };
                char format[64] = "%s%s %s ";
                if (bits)
                {
                    strcat(format, ": %zu ");
                    operands[count++] = (TapeDumpOperand){ .kind = TAPE_DUMP_CONSTANT, .value = cc->types[type >> BUSTER_TAPE_TYPE_SHIFT].bit_width };
                }
                strcat(format, "=");
                if (record_kind && cc->bail == NULL)
                {
                    tape_dump_line(cc, &call, format, operands, count);
                    tape_dump_line(cc, &call, " {\n", NULL, 0);
                    if (depth < BUSTER_TAPE_DUMP_DEPTH && field_depth < BUSTER_TAPE_DUMP_DEPTH)
                    {
                        stack[depth++] = (Frame){ .type = tape_cc_unqualified(declared) >> BUSTER_TAPE_TYPE_SHIFT, .offset = offset, .depth = field_depth, .indent = indent };
                    }
                    else
                    {
                        tape_cc_bail(cc, "a __builtin_dump_struct of records nested deeper than the path dumps");
                    }
                }
                else if (cc->bail == NULL)
                {
                    char specifier[16];
                    const uint32_t passed = tape_dump_specifier(cc, declared, member.pad, specifier);
                    if (passed == UINT32_MAX)
                    {
                        tape_cc_bail(cc, "a __builtin_dump_struct of a floating or a vector member, whose value goes in an XMM register");
                    }
                    else if (passed != 0)
                    {
                        strcat(format, " ");
                        strcat(format, specifier);
                        // (The member's own type, its qualifiers and a bit-field's, read as the field is.)
                        operands[count++] = (TapeDumpOperand){ .kind = TAPE_DUMP_VALUE, .value = offset, .type = type, .passed = passed };
                    }
                    else
                    {
                        strcat(format, " *%p");
                        operands[count++] = (TapeDumpOperand){ .kind = TAPE_DUMP_ADDRESS, .value = offset, .type = type };
                    }
                    strcat(format, "\n");
                    if (cc->bail == NULL)
                    {
                        tape_dump_line(cc, &call, format, operands, count);
                    }
                }
            }
        }
    }
    for (uint32_t i = 0; i < argc; i += 1)
    {
        args[i].kind = TAPE_VALUE_VOID;
    }
    return result;
}

#endif
