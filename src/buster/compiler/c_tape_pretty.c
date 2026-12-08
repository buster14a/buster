// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// __PRETTY_FUNCTION__ on the tape path (#4345): the function's signature as clang prints it in C, spelled from the
// definition's tokens at its first use in a function and kept for the rest of it. glibc's assert passes it in every C
// mode, so a unit that keeps its asserts asks once a function that has one. Included by c_tape_expr.c. Adapted from
// the direct path's printer, src/buster/compiler/c_direct_pretty.c (#3592), as it stood before be938799 removed it.
//
// The tokens: tape_cc_compile holds a file-scope declaration's tokens from its first (TapeCC.hold), and
// tape_cc_header_take, after the first declarator, copies them where a body follows and lets the window go, before an
// initializer or anything else long. A typedef's name is told from the file scope's binding while the function's
// scopes are open: the first undo record of the name since the function's own (tape_pretty_typedef).
//
// clang's PredefinedExpr::ComputeName prints the return type with the name and the parameters' types where a
// declarator's name goes (TypePrinter's placeholder), each type as written: typedef names kept, a declarator's
// parentheses kept, a parameter adjusted (an array to a pointer to its element, with the brackets' qualifiers and
// without its bound; a function typedef to a pointer to it; va_list, an array of one struct __va_list_tag, to a pointer
// to that), `(void)` for a prototype without parameters, `()` for a definition without one (before C23), and no storage
// class, function specifier or attribute: `void (*signal(int, void (*)(int)))(int)`.
//
// The unit leaves, with the reason, where this doesn't print as clang does: typeof, _Atomic, an unnamed or defined tag,
// a typedef of another array type as a parameter (clang prints the element as the typedef wrote it), a parameter
// declared as a function, an array bound that isn't an integer constant where it is printed, an attribute in a
// declarator, one in a parameter but `unused`, one that makes a type (vector_size, mode), parentheses that group
// nothing, and K&R's parameter declarations. It leaves too where the full pipeline (c_check_function_name_input.c)
// prints otherwise than clang: a definition without a prototype after a declaration with one, which clang prints `()`
// and the full pipeline with the declaration's prototype.
//
// Scalar, cold and once a function that names it: nothing here runs for a unit without it, and the copy of a
// definition's tokens (tape_cc_header_take) is the per-definition cost. The call graph has no recursion: a declarator
// is read from its name outward over its parentheses' levels, a parameter list waits in a queue until its function's
// declarator is read, and a type is printed by a stack of frames, one a parameter list being printed.

#ifndef BUSTER_C_TAPE_PRETTY_C
#define BUSTER_C_TAPE_PRETTY_C

#define BUSTER_TAPE_PRETTY_HEADER 512u      // a definition's tokens before its body (TapeCC.header_kinds)
#define BUSTER_TAPE_PRETTY_TYPES 96u        // a signature's types: its own, its parameters' and theirs
#define BUSTER_TAPE_PRETTY_DERIVATIONS 12u  // a type's pointers, arrays, functions and parentheses
#define BUSTER_TAPE_PRETTY_LEVELS 8u        // a declarator's nested parentheses
#define BUSTER_TAPE_PRETTY_POINTERS 16u     // a declarator's pointers
#define BUSTER_TAPE_PRETTY_LISTS 32u        // parameter lists
#define BUSTER_TAPE_PRETTY_FRAMES 16u       // parameter lists being printed, one inside another
#define BUSTER_TAPE_PRETTY_BYTES 4096u      // the printed signature

#define BUSTER_TAPE_PRETTY_POINTER 1u
#define BUSTER_TAPE_PRETTY_ARRAY 2u
#define BUSTER_TAPE_PRETTY_FUNCTION 3u
#define BUSTER_TAPE_PRETTY_PAREN 4u

#define BUSTER_TAPE_PRETTY_BOUND_EXPRESSION (UINT32_MAX - 1u) // an array's bound that isn't an int constant

#define BUSTER_TAPE_PRETTY_CONST 1u
#define BUSTER_TAPE_PRETTY_VOLATILE 2u
#define BUSTER_TAPE_PRETTY_RESTRICT 4u

// A derivation of a type, from its declarator's name outward: a pointer with its qualifiers, an array with its bound
// (UINT32_MAX without one, BUSTER_TAPE_PRETTY_BOUND_EXPRESSION for an expression's; a TAPE_INT's fits 31 bits) and, a
// parameter's, the qualifiers in its brackets, a function with its first parameter (a type's index, 0 for none), or a
// declarator's parentheses.
typedef struct TapePrettyDerivation TapePrettyDerivation;
struct TapePrettyDerivation
{
    uint8_t kind;
    uint8_t qualifiers;
    uint8_t prototyped;
    uint8_t variadic;
    uint32_t value;
};

// A type: its base (a keyword type's name, `struct ` and the like with a tag's name, or a typedef's name), the base's
// qualifiers and its derivations; a parameter links to the next of its list.
typedef struct TapePrettyType TapePrettyType;
struct TapePrettyType
{
    const char* keyword;
    uint32_t name;
    uint32_t next;
    uint8_t qualifiers;
    uint8_t count;
    uint8_t va_list;
    uint8_t function_typedef;
    uint8_t array_typedef;
    TapePrettyDerivation derivations[BUSTER_TAPE_PRETTY_DERIVATIONS];
};

// A parameter list read after its declarator: its function's derivation, and its tokens between the parentheses.
typedef struct TapePrettyList TapePrettyList;
struct TapePrettyList
{
    uint32_t type;
    uint32_t derivation;
    uint32_t first;
    uint32_t end;
};

// A type being printed: past its placeholder, the derivation whose text comes next, and in a function's parameter list
// the next parameter (0 after the last) and whether one has been printed.
typedef struct TapePrettyFrame TapePrettyFrame;
struct TapePrettyFrame
{
    uint32_t type;
    uint32_t derivation;
    uint32_t parameter;
    uint8_t empty;
    uint8_t in_list;
    uint8_t printed;
};

// The printer's state, the unit's from its first use (TapeCC.pretty). `reason` is why the signature isn't printed, the
// first that was found; `text` the signature once it is.
typedef struct TapePretty TapePretty;
struct TapePretty
{
    TapeCC* cc;
    const uint8_t* kinds;
    const uint32_t* data;
    uint32_t pos;
    const char* reason;
    uint32_t type_count;
    uint32_t list_count;
    uint32_t list_done;
    uint32_t length;
    TapePrettyType types[BUSTER_TAPE_PRETTY_TYPES];
    TapePrettyList lists[BUSTER_TAPE_PRETTY_LISTS];
    char proto[BUSTER_TAPE_PRETTY_BYTES];
    char text[BUSTER_TAPE_PRETTY_BYTES];
};

#define BUSTER_TAPE_PRETTY_LEAVE_SPECIFIER "__PRETTY_FUNCTION__ of a signature with a specifier the path doesn't spell as clang does (typeof, _Atomic, an unnamed or defined tag)"
#define BUSTER_TAPE_PRETTY_LEAVE_ARRAY_TYPEDEF "__PRETTY_FUNCTION__ of a signature with a typedef of an array type, whose element clang spells as the typedef wrote it"
#define BUSTER_TAPE_PRETTY_LEAVE_ATTRIBUTE "__PRETTY_FUNCTION__ of a signature with an attribute in a declarator, in a parameter, or one that makes a type"
#define BUSTER_TAPE_PRETTY_LEAVE_BOUND "__PRETTY_FUNCTION__ of a signature with an array bound that isn't an integer constant"
#define BUSTER_TAPE_PRETTY_LEAVE_PARENTHESES "__PRETTY_FUNCTION__ of a signature with parentheses that group nothing (clang keeps them)"
#define BUSTER_TAPE_PRETTY_LEAVE_FUNCTION_PARAMETER "__PRETTY_FUNCTION__ of a signature with a parameter declared as a function"
#define BUSTER_TAPE_PRETTY_LEAVE_DECLARED "__PRETTY_FUNCTION__ of a definition without a prototype declared before it (clang prints `()`, the full pipeline the declaration's)"
#define BUSTER_TAPE_PRETTY_LEAVE_SHAPE "__PRETTY_FUNCTION__ of a declaration the path doesn't read as clang's signature (K&R's parameters, an asm label)"
#define BUSTER_TAPE_PRETTY_LEAVE_SIZE "__PRETTY_FUNCTION__ of a signature larger than the spelling's tables"
#define BUSTER_TAPE_PRETTY_LEAVE_DEFERRED "__PRETTY_FUNCTION__ in a function whose body is compiled at the unit's end (an intrinsic header's)"

static void tape_pretty_fail(TapePretty* p, const char* reason)
{
    if (p->reason == NULL)
    {
        p->reason = reason;
    }
}

static uint8_t tape_pretty_kind(const TapePretty* p, uint32_t at, uint32_t end)
{
    return at < end ? p->kinds[at] : (uint8_t)TAPE_EOF;
}

// Whether the token at `at` is spelled `spelling` (a keyword's token keeps its identifier).
static bool tape_pretty_spelled(const TapePretty* p, uint32_t at, const char* spelling)
{
    const TapeIdents* const names = p->cc->tape->names;
    const uint32_t length = tape_ident_length(names, p->data[at]);
    return strlen(spelling) == length && memcmp(tape_ident_text(names, p->data[at]), spelling, length) == 0;
}

// The file scope's binding of `id` while a function's scopes are open: the binding its first shadowing in this
// function's scopes saved (the function's own record is the first, controls[0]), or the current one.
static const TapeValue* tape_pretty_typedef(const TapeCC* cc, uint32_t id)
{
    const TapeValue* binding = cc->bindings + id;
    const uint32_t first = cc->control_count != 0 ? cc->controls[0].undo_mark : cc->undo_count;
    for (uint32_t i = first; i < cc->undo_count; i += 1)
    {
        if (cc->undo[i].ident == id)
        {
            binding = &cc->undo[i].value;
            break;
        }
    }
    return binding->kind == TAPE_VALUE_TYPEDEF ? binding : NULL;
}

// The token past the bracket that closes the one at `at`, or `end` without one.
static uint32_t tape_pretty_close(const TapePretty* p, uint32_t at, uint32_t end)
{
    uint32_t depth = 0;
    uint32_t result = end;
    for (uint32_t i = at; i < end; i += 1)
    {
        const uint8_t k = p->kinds[i];
        depth += (uint32_t)(k == TAPE_LPAREN || k == TAPE_LBRACKET || k == TAPE_LBRACE);
        depth -= (uint32_t)(k == TAPE_RPAREN || k == TAPE_RBRACKET || k == TAPE_RBRACE);
        if (depth == 0)
        {
            result = i + 1u;
            break;
        }
    }
    return result;
}

// `__attribute__((...))`s at p->pos, past them. In a parameter only `unused`; elsewhere any but those that make a
// type, which clang would print.
static void tape_pretty_attributes(TapePretty* p, uint32_t end, bool parameter)
{
    while (p->reason == NULL && tape_pretty_kind(p, p->pos, end) == TAPE_KW_ATTRIBUTE)
    {
        const uint32_t open = p->pos + 1u;
        const uint32_t close = tape_pretty_close(p, open, end);
        const bool shaped = tape_pretty_kind(p, open, end) == TAPE_LPAREN && tape_pretty_kind(p, open + 1u, end) == TAPE_LPAREN && close <= end &&
                            p->kinds[close - 1u] == TAPE_RPAREN && p->kinds[close - 2u] == TAPE_RPAREN;
        if (!shaped)
        {
            tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_ATTRIBUTE);
            break;
        }
        // Each attribute's name, at the list's own depth: after `((` and after each comma there.
        uint32_t depth = 0;
        bool name_next = true;
        for (uint32_t i = open + 2u; i + 2u < close && p->reason == NULL; i += 1)
        {
            const uint8_t k = p->kinds[i];
            if (depth == 0 && name_next && (k == TAPE_IDENT || (k >= TAPE_KW_FIRST && k <= TAPE_KW_LAST)))
            {
                const bool unused = tape_pretty_spelled(p, i, "unused") || tape_pretty_spelled(p, i, "__unused__");
                const bool makes_type = tape_pretty_spelled(p, i, "vector_size") || tape_pretty_spelled(p, i, "__vector_size__") ||
                                        tape_pretty_spelled(p, i, "mode") || tape_pretty_spelled(p, i, "__mode__") ||
                                        tape_pretty_spelled(p, i, "ext_vector_type") || tape_pretty_spelled(p, i, "address_space") ||
                                        tape_pretty_spelled(p, i, "noderef") || tape_pretty_spelled(p, i, "btf_type_tag") ||
                                        tape_pretty_spelled(p, i, "annotate_type") || tape_pretty_spelled(p, i, "matrix_type");
                if ((parameter && !unused) || makes_type)
                {
                    tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_ATTRIBUTE);
                }
            }
            name_next = depth == 0 && k == TAPE_COMMA;
            depth += (uint32_t)(k == TAPE_LPAREN);
            depth -= (uint32_t)(k == TAPE_RPAREN && depth > 0);
        }
        p->pos = close;
    }
}

// A keyword type's name as clang prints it, or NULL for a combination clang would refuse or print otherwise.
static const char* tape_pretty_builtin(uint8_t keyword, uint32_t sign, bool is_short, uint32_t longs, bool is_complex, bool c23)
{
    const char* name = NULL;
    const bool sized = is_short || longs != 0;
    if (is_complex)
    {
        name = sign != 0 || is_short ? NULL :
               keyword == TAPE_KW_FLOAT && longs == 0 ? "_Complex float" :
               keyword == TAPE_KW_DOUBLE && longs == 0 ? "_Complex double" :
               keyword == TAPE_KW_DOUBLE && longs == 1 ? "_Complex long double" : NULL;
    }
    else if (keyword == TAPE_KW_VOID || keyword == TAPE_KW_BOOL || keyword == TAPE_KW_FLOAT)
    {
        name = sign != 0 || sized ? NULL : keyword == TAPE_KW_VOID ? "void" : keyword == TAPE_KW_FLOAT ? "float" : c23 ? "bool" : "_Bool";
    }
    else if (keyword == TAPE_KW_DOUBLE)
    {
        name = sign != 0 || is_short || longs > 1 ? NULL : longs == 1 ? "long double" : "double";
    }
    else if (keyword == TAPE_KW_CHAR)
    {
        name = sized ? NULL : sign == 1 ? "signed char" : sign == 2 ? "unsigned char" : "char";
    }
    else if (keyword == TAPE_KW_INT128)
    {
        name = sized ? NULL : sign == 2 ? "unsigned __int128" : "__int128";
    }
    else if (keyword == TAPE_KW_INT || keyword == 0)
    {
        const bool unsigned_type = sign == 2;
        name = keyword == 0 && sign == 0 && !sized ? NULL :
               is_short && longs != 0 ? NULL :
               is_short ? (unsigned_type ? "unsigned short" : "short") :
               longs == 0 ? (unsigned_type ? "unsigned int" : "int") :
               longs == 1 ? (unsigned_type ? "unsigned long" : "long") :
               longs == 2 ? (unsigned_type ? "unsigned long long" : "long long") : NULL;
    }
    return name;
}

// The declaration specifiers at p->pos as the base of t. A parameter's take register as their one storage class; the
// function's take static, extern, inline and _Noreturn. An identifier is a typedef's name before any type specifier
// and the declarator's after one.
static void tape_pretty_specifiers(TapePretty* p, TapePrettyType* t, uint32_t end, bool parameter)
{
    TapeCC* const cc = p->cc;
    uint32_t sign = 0;
    uint32_t longs = 0;
    bool is_short = false;
    bool is_complex = false;
    bool specified = false;
    uint8_t keyword = 0;
    bool done = false;
    while (!done && p->reason == NULL)
    {
        const uint8_t k = tape_pretty_kind(p, p->pos, end);
        const TapeValue* const typedef_binding = k == TAPE_IDENT && !specified ? tape_pretty_typedef(cc, p->data[p->pos]) : NULL;
        if (k == TAPE_KW_CONST || k == TAPE_KW_VOLATILE || k == TAPE_KW_RESTRICT)
        {
            t->qualifiers |= (uint8_t)(k == TAPE_KW_CONST ? BUSTER_TAPE_PRETTY_CONST : k == TAPE_KW_VOLATILE ? BUSTER_TAPE_PRETTY_VOLATILE : BUSTER_TAPE_PRETTY_RESTRICT);
            p->pos += 1u;
        }
        else if (k == TAPE_KW_STATIC || k == TAPE_KW_EXTERN || k == TAPE_KW_INLINE || k == TAPE_KW_NORETURN || k == TAPE_KW_REGISTER)
        {
            if (parameter != (k == TAPE_KW_REGISTER))
            {
                tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SPECIFIER);
            }
            p->pos += 1u;
        }
        else if (k == TAPE_KW_EXTENSION)
        {
            p->pos += 1u;
        }
        else if (k == TAPE_KW_ATTRIBUTE)
        {
            tape_pretty_attributes(p, end, parameter);
        }
        else if (k == TAPE_KW_SIGNED || k == TAPE_KW_UNSIGNED)
        {
            const uint32_t now = k == TAPE_KW_SIGNED ? 1u : 2u;
            if (sign != 0 && sign != now)
            {
                tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SPECIFIER);
            }
            sign = now;
            specified = true;
            p->pos += 1u;
        }
        else if (k == TAPE_KW_SHORT || k == TAPE_KW_LONG || k == TAPE_KW_COMPLEX)
        {
            is_short |= k == TAPE_KW_SHORT;
            longs += (uint32_t)(k == TAPE_KW_LONG);
            is_complex |= k == TAPE_KW_COMPLEX;
            specified = true;
            p->pos += 1u;
        }
        else if (k == TAPE_KW_VOID || k == TAPE_KW_CHAR || k == TAPE_KW_INT || k == TAPE_KW_BOOL || k == TAPE_KW_FLOAT || k == TAPE_KW_DOUBLE ||
                 k == TAPE_KW_INT128)
        {
            // (Each of these keywords has the one spelling clang prints: _Float32 and __int128_t are typedef names.)
            if (keyword != 0 || t->keyword != NULL || t->name != 0)
            {
                tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SPECIFIER);
            }
            keyword = k;
            specified = true;
            p->pos += 1u;
        }
        else if (k == TAPE_KW_STRUCT || k == TAPE_KW_UNION || k == TAPE_KW_ENUM)
        {
            // A tag by its name alone: an unnamed or defined one prints otherwise.
            const bool named = tape_pretty_kind(p, p->pos + 1u, end) == TAPE_IDENT && tape_pretty_kind(p, p->pos + 2u, end) != TAPE_LBRACE;
            if (specified || !named)
            {
                tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SPECIFIER);
            }
            t->keyword = k == TAPE_KW_STRUCT ? "struct " : k == TAPE_KW_UNION ? "union " : "enum ";
            t->name = p->data[p->pos + 1u];
            specified = true;
            p->pos += 2u;
        }
        else if (typedef_binding != NULL)
        {
            // va_list's typedefs, the array __builtin_va_list names, adjust to a pointer to its element; a typedef of
            // another array type decays to its element as clang wrote the typedef, which isn't kept here.
            const uint32_t type = typedef_binding->type;
            const bool va_list = (type >> BUSTER_TAPE_TYPE_SHIFT) == TAPE_BASIC_VA_LIST;
            const uint32_t cls = tape_cc_class(cc, type);
            t->name = p->data[p->pos];
            t->va_list = (uint8_t)va_list;
            t->function_typedef = (uint8_t)(cls == TAPE_CLASS_FUNCTION);
            t->array_typedef = (uint8_t)(cls == TAPE_CLASS_ARRAY && !va_list);
            specified = true;
            p->pos += 1u;
        }
        else if (k == TAPE_KW_TYPEOF || k == TAPE_KW_AUTO_TYPE || k == TAPE_KW_ATOMIC || k == TAPE_KW_ALIGNAS || k == TAPE_KW_THREAD_LOCAL ||
                 k == TAPE_KW_FLOAT128 || k == TAPE_KW_SMALL_FLOAT || k == TAPE_KW_TYPEDEF || k == TAPE_KW_AUTO || k == TAPE_LBRACKET)
        {
            tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SPECIFIER);
        }
        else
        {
            done = true;
        }
    }
    if (p->reason == NULL && t->keyword == NULL && t->name == 0)
    {
        t->keyword = tape_pretty_builtin(keyword, sign, is_short, longs, is_complex, cc->request != NULL && cc->request->c23);
        if (t->keyword == NULL)
        {
            tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SPECIFIER);
        }
    }
    else if (p->reason == NULL && (keyword != 0 || sign != 0 || is_short || longs != 0 || is_complex))
    {
        tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SPECIFIER);
    }
}

static void tape_pretty_derive(TapePretty* p, TapePrettyType* t, TapePrettyDerivation derivation)
{
    if (t->count < BUSTER_TAPE_PRETTY_DERIVATIONS)
    {
        t->derivations[t->count] = derivation;
        t->count += 1u;
    }
    else
    {
        tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SIZE);
    }
}

// Whether a `(` whose next token is at `at` groups a declarator: a pointer, another group, an array, or a name that
// isn't a typedef's. A specifier, a typedef's name or `)` starts a parameter list.
static bool tape_pretty_groups(const TapePretty* p, uint32_t at, uint32_t end)
{
    const uint8_t k = tape_pretty_kind(p, at, end);
    return k == TAPE_STAR || k == TAPE_LPAREN || k == TAPE_LBRACKET || (k == TAPE_IDENT && tape_pretty_typedef(p->cc, p->data[at]) == NULL);
}

// The declarator at p->pos, abstract where it names nothing: its derivations from the name outward appended to t, and
// its name into *name. Down to the name (or the place one would have), each level's pointers and the parenthesis that
// opens the next; then outward, each level's suffixes, its pointers the last written first, and its `)`. A function's
// parameter list waits in p->lists.
static void tape_pretty_declarator(TapePretty* p, uint32_t type, uint32_t end, uint32_t* name)
{
    TapePrettyType* const t = p->types + type;
    uint8_t pointers[BUSTER_TAPE_PRETTY_POINTERS];
    uint32_t pointer_count = 0;
    uint32_t level_first[BUSTER_TAPE_PRETTY_LEVELS + 1u];
    uint32_t levels = 0;
    level_first[0] = 0;
    bool descending = true;
    while (descending && p->reason == NULL)
    {
        while (p->reason == NULL && tape_pretty_kind(p, p->pos, end) == TAPE_STAR)
        {
            p->pos += 1u;
            uint8_t qualifiers = 0;
            uint8_t k = tape_pretty_kind(p, p->pos, end);
            while (k == TAPE_KW_CONST || k == TAPE_KW_VOLATILE || k == TAPE_KW_RESTRICT)
            {
                qualifiers |= (uint8_t)(k == TAPE_KW_CONST ? BUSTER_TAPE_PRETTY_CONST : k == TAPE_KW_VOLATILE ? BUSTER_TAPE_PRETTY_VOLATILE : BUSTER_TAPE_PRETTY_RESTRICT);
                p->pos += 1u;
                k = tape_pretty_kind(p, p->pos, end);
            }
            if (pointer_count == BUSTER_TAPE_PRETTY_POINTERS || k == TAPE_KW_ATTRIBUTE)
            {
                tape_pretty_fail(p, pointer_count == BUSTER_TAPE_PRETTY_POINTERS ? BUSTER_TAPE_PRETTY_LEAVE_SIZE : BUSTER_TAPE_PRETTY_LEAVE_ATTRIBUTE);
                break;
            }
            pointers[pointer_count] = qualifiers;
            pointer_count += 1u;
        }
        const uint8_t k = tape_pretty_kind(p, p->pos, end);
        if (k == TAPE_IDENT)
        {
            *name = p->data[p->pos];
            p->pos += 1u;
            descending = false;
        }
        else if (k == TAPE_LPAREN && tape_pretty_groups(p, p->pos + 1u, end))
        {
            if (levels == BUSTER_TAPE_PRETTY_LEVELS)
            {
                tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SIZE);
            }
            else
            {
                levels += 1u;
                level_first[levels] = pointer_count;
                p->pos += 1u;
            }
        }
        else
        {
            descending = false;
        }
    }
    uint32_t level = levels;
    bool ascending = true;
    while (ascending && p->reason == NULL)
    {
        bool suffix = true;
        while (suffix && p->reason == NULL)
        {
            const uint8_t k = tape_pretty_kind(p, p->pos, end);
            if (k == TAPE_LBRACKET)
            {
                const uint32_t open = p->pos;
                p->pos += 1u;
                uint8_t qualifiers = 0;
                uint8_t q = tape_pretty_kind(p, p->pos, end);
                while (q == TAPE_KW_CONST || q == TAPE_KW_VOLATILE || q == TAPE_KW_RESTRICT || q == TAPE_KW_STATIC)
                {
                    qualifiers |= (uint8_t)(q == TAPE_KW_CONST ? BUSTER_TAPE_PRETTY_CONST : q == TAPE_KW_VOLATILE ? BUSTER_TAPE_PRETTY_VOLATILE :
                                            q == TAPE_KW_RESTRICT ? BUSTER_TAPE_PRETTY_RESTRICT : 0u);
                    p->pos += 1u;
                    q = tape_pretty_kind(p, p->pos, end);
                }
                // An int constant's bound (TAPE_INT's value, decimal, octal, hexadecimal or a character's), printed as
                // its value; none prints `[]`. Anything else, a VLA's expression among them, clang prints as an
                // expression or a computed value: it is read past, and leaves where it would be printed
                // (tape_pretty_type). A parameter's own array has no bound to print: it is a pointer (tape_pretty_adjust).
                uint32_t bound = UINT32_MAX;
                const bool bounded = BUSTER_TAPE_KIND_INT(q) && tape_pretty_kind(p, p->pos + 1u, end) == TAPE_RBRACKET;
                if (bounded)
                {
                    bound = p->data[p->pos];
                    p->pos += 1u;
                }
                else if (q != TAPE_RBRACKET)
                {
                    const uint32_t close = tape_pretty_close(p, open, end);
                    if (close <= end && p->kinds[close - 1u] == TAPE_RBRACKET)
                    {
                        bound = BUSTER_TAPE_PRETTY_BOUND_EXPRESSION;
                        p->pos = close - 1u;
                    }
                }
                if (tape_pretty_kind(p, p->pos, end) != TAPE_RBRACKET)
                {
                    tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SHAPE);
                }
                p->pos += 1u;
                tape_pretty_derive(p, t, (TapePrettyDerivation){ .kind = BUSTER_TAPE_PRETTY_ARRAY, .qualifiers = qualifiers, .value = bound });
            }
            else if (k == TAPE_LPAREN)
            {
                const uint32_t close = tape_pretty_close(p, p->pos, end);
                if (close > end || p->list_count == BUSTER_TAPE_PRETTY_LISTS || p->kinds[close - 1u] != TAPE_RPAREN)
                {
                    tape_pretty_fail(p, p->list_count == BUSTER_TAPE_PRETTY_LISTS ? BUSTER_TAPE_PRETTY_LEAVE_SIZE : BUSTER_TAPE_PRETTY_LEAVE_SHAPE);
                }
                else
                {
                    p->lists[p->list_count] = (TapePrettyList){ .type = type, .derivation = t->count, .first = p->pos + 1u, .end = close - 1u };
                    p->list_count += 1u;
                    tape_pretty_derive(p, t, (TapePrettyDerivation){ .kind = BUSTER_TAPE_PRETTY_FUNCTION });
                    p->pos = close;
                }
            }
            else
            {
                suffix = false;
            }
        }
        const uint32_t level_end = level == levels ? pointer_count : level_first[level + 1u];
        for (uint32_t i = level_end; i > level_first[level] && p->reason == NULL; i -= 1)
        {
            tape_pretty_derive(p, t, (TapePrettyDerivation){ .kind = BUSTER_TAPE_PRETTY_POINTER, .qualifiers = pointers[i - 1u] });
        }
        if (level == 0)
        {
            ascending = false;
        }
        else if (tape_pretty_kind(p, p->pos, end) == TAPE_RPAREN)
        {
            p->pos += 1u;
            tape_pretty_derive(p, t, (TapePrettyDerivation){ .kind = BUSTER_TAPE_PRETTY_PAREN });
            level -= 1u;
        }
        else
        {
            tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SHAPE);
        }
    }
}

// A parameter's type as its function has it: an array to a pointer to its element with the brackets' qualifiers (the
// parentheses around it go), a typedef of a function type to a pointer to it, and va_list to a pointer to its one
// struct __va_list_tag.
static void tape_pretty_adjust(TapePretty* p, TapePrettyType* t)
{
    uint32_t first = 0;
    while (first < t->count && t->derivations[first].kind == BUSTER_TAPE_PRETTY_PAREN)
    {
        first += 1u;
    }
    if (first < t->count && t->derivations[first].kind == BUSTER_TAPE_PRETTY_ARRAY)
    {
        const uint8_t qualifiers = t->derivations[first].qualifiers;
        memmove(t->derivations + 1, t->derivations + first + 1u, (t->count - first - 1u) * sizeof(TapePrettyDerivation));
        t->count = (uint8_t)(t->count - first);
        t->derivations[0] = (TapePrettyDerivation){ .kind = BUSTER_TAPE_PRETTY_POINTER, .qualifiers = qualifiers };
    }
    else if (first < t->count && t->derivations[first].kind == BUSTER_TAPE_PRETTY_FUNCTION)
    {
        tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_FUNCTION_PARAMETER);
    }
    else if (first == t->count && t->va_list != 0)
    {
        if (first != 0 || t->qualifiers != 0)
        {
            tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SPECIFIER);
        }
        t->keyword = "struct __va_list_tag";
        t->name = 0;
        t->count = 1u;
        t->derivations[0] = (TapePrettyDerivation){ .kind = BUSTER_TAPE_PRETTY_POINTER };
    }
    else if (first == t->count && t->function_typedef != 0)
    {
        if (first != 0)
        {
            tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_PARENTHESES);
        }
        t->count = 1u;
        t->derivations[0] = (TapePrettyDerivation){ .kind = BUSTER_TAPE_PRETTY_POINTER };
    }
    else if (first == t->count && t->array_typedef != 0)
    {
        tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_ARRAY_TYPEDEF);
    }
}

// Whether every parenthesis of t groups a pointer against an array or function after it. clang keeps any other's
// (`int (*)` for `int (*p)`) and the full pipeline doesn't, so a type with one leaves the path.
static bool tape_pretty_parentheses_needed(const TapePrettyType* t, uint32_t first)
{
    bool needed = true;
    for (uint32_t i = first; i < t->count; i += 1)
    {
        if (t->derivations[i].kind == BUSTER_TAPE_PRETTY_PAREN)
        {
            const uint8_t inner = i > first ? t->derivations[i - 1u].kind : (uint8_t)0u;
            const uint8_t outer = i + 1u < t->count ? t->derivations[i + 1u].kind : (uint8_t)0u;
            needed &= inner == BUSTER_TAPE_PRETTY_POINTER && (outer == BUSTER_TAPE_PRETTY_ARRAY || outer == BUSTER_TAPE_PRETTY_FUNCTION);
        }
    }
    return needed;
}

static uint32_t tape_pretty_new(TapePretty* p)
{
    uint32_t index = 0;
    if (p->type_count < BUSTER_TAPE_PRETTY_TYPES)
    {
        index = p->type_count;
        p->type_count += 1u;
        p->types[index] = (TapePrettyType){ 0 };
    }
    else
    {
        tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SIZE);
    }
    return index;
}

// The parameter lists in the queue, each parameter's declaration in its turn (a function's in it join the queue):
// `()` is a prototype only in C23, `(void)` one without parameters, and `...` ends a list.
static void tape_pretty_lists(TapePretty* p)
{
    const bool c23 = p->cc->request != NULL && p->cc->request->c23;
    while (p->list_done < p->list_count && p->reason == NULL)
    {
        const TapePrettyList list = p->lists[p->list_done];
        p->list_done += 1u;
        TapePrettyDerivation* function = p->types[list.type].derivations + list.derivation;
        function->prototyped = (uint8_t)(list.first != list.end || c23);
        const bool void_list = list.end == list.first + 1u && p->kinds[list.first] == TAPE_KW_VOID;
        uint32_t at = void_list ? list.end : list.first;
        uint32_t last = 0;
        while (at < list.end && p->reason == NULL)
        {
            // The parameter's tokens: to the comma or the list's end at its own depth.
            uint32_t stop = at;
            uint32_t depth = 0;
            while (stop < list.end && (depth != 0 || p->kinds[stop] != TAPE_COMMA))
            {
                const uint8_t k = p->kinds[stop];
                depth += (uint32_t)(k == TAPE_LPAREN || k == TAPE_LBRACKET);
                depth -= (uint32_t)((k == TAPE_RPAREN || k == TAPE_RBRACKET) && depth > 0);
                stop += 1u;
            }
            if (p->kinds[at] == TAPE_ELLIPSIS)
            {
                function->variadic = 1u;
                if (stop != at + 1u || stop != list.end)
                {
                    tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SHAPE);
                }
            }
            else
            {
                const uint32_t parameter = tape_pretty_new(p);
                p->pos = at;
                uint32_t name = 0;
                if (p->reason == NULL)
                {
                    tape_pretty_specifiers(p, p->types + parameter, stop, true);
                    tape_pretty_declarator(p, parameter, stop, &name);
                    tape_pretty_attributes(p, stop, true);
                    tape_pretty_adjust(p, p->types + parameter);
                    if (!tape_pretty_parentheses_needed(p->types + parameter, 0))
                    {
                        tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_PARENTHESES);
                    }
                }
                if (p->pos != stop)
                {
                    tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SHAPE);
                }
                if (last == 0)
                {
                    function = p->types[list.type].derivations + list.derivation;
                    function->value = parameter;
                }
                else
                {
                    p->types[last].next = parameter;
                }
                last = parameter;
            }
            at = stop + (uint32_t)(stop < list.end);
        }
    }
}

static void tape_pretty_put(TapePretty* p, const char* text, uint32_t length)
{
    if (p->length + length < BUSTER_TAPE_PRETTY_BYTES)
    {
        memcpy(p->text + p->length, text, length);
        p->length += length;
    }
    else
    {
        tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SIZE);
    }
}

static void tape_pretty_putc(TapePretty* p, char c)
{
    tape_pretty_put(p, &c, 1u);
}

static void tape_pretty_name(TapePretty* p, uint32_t id)
{
    const TapeIdents* const names = p->cc->tape->names;
    tape_pretty_put(p, tape_ident_text(names, id), tape_ident_length(names, id));
}

// Qualifiers as clang's AppendTypeQualList writes them, with a space after them where `space`.
static void tape_pretty_qualifiers(TapePretty* p, uint8_t qualifiers, bool space)
{
    bool written = false;
    if ((qualifiers & BUSTER_TAPE_PRETTY_CONST) != 0)
    {
        tape_pretty_put(p, "const", 5u);
        written = true;
    }
    if ((qualifiers & BUSTER_TAPE_PRETTY_VOLATILE) != 0)
    {
        tape_pretty_put(p, written ? " volatile" : "volatile", written ? 9u : 8u);
        written = true;
    }
    if ((qualifiers & BUSTER_TAPE_PRETTY_RESTRICT) != 0)
    {
        tape_pretty_put(p, written ? " restrict" : "restrict", written ? 9u : 8u);
        written = true;
    }
    if (written && space)
    {
        tape_pretty_putc(p, ' ');
    }
}

static uint8_t tape_pretty_derivation_kind(const TapePrettyType* t, uint32_t i)
{
    return i < t->count ? t->derivations[i].kind : (uint8_t)0u;
}

// What TypePrinter prints of t before the placeholder: the base, then each derivation's part from the innermost out.
// Whether the placeholder is empty below a derivation follows from the one above: a pointer's and a function's inner
// type print as if it weren't.
static void tape_pretty_before(TapePretty* p, const TapePrettyType* t, bool empty)
{
    bool empties[BUSTER_TAPE_PRETTY_DERIVATIONS + 1u];
    empties[0] = empty;
    for (uint32_t i = 0; i < t->count; i += 1)
    {
        const uint8_t kind = t->derivations[i].kind;
        empties[i + 1u] = (kind == BUSTER_TAPE_PRETTY_ARRAY || kind == BUSTER_TAPE_PRETTY_PAREN) && empties[i];
    }
    tape_pretty_qualifiers(p, t->qualifiers, true);
    if (t->keyword != NULL)
    {
        tape_pretty_put(p, t->keyword, (uint32_t)strlen(t->keyword));
    }
    if (t->name != 0)
    {
        tape_pretty_name(p, t->name);
    }
    if (!empties[t->count])
    {
        tape_pretty_putc(p, ' ');
    }
    for (uint32_t i = t->count; i > 0; i -= 1)
    {
        const TapePrettyDerivation* const d = t->derivations + (i - 1u);
        const uint8_t inner = tape_pretty_derivation_kind(t, i);
        if (d->kind == BUSTER_TAPE_PRETTY_POINTER)
        {
            if (inner == BUSTER_TAPE_PRETTY_ARRAY)
            {
                tape_pretty_putc(p, '(');
            }
            tape_pretty_putc(p, '*');
            tape_pretty_qualifiers(p, d->qualifiers, !empties[i - 1u]);
        }
        else if (d->kind == BUSTER_TAPE_PRETTY_FUNCTION && !empties[i - 1u])
        {
            tape_pretty_putc(p, '(');
        }
        else if (d->kind == BUSTER_TAPE_PRETTY_PAREN && !empties[i - 1u] && inner != BUSTER_TAPE_PRETTY_FUNCTION)
        {
            tape_pretty_putc(p, '(');
        }
    }
}

static void tape_pretty_decimal(TapePretty* p, uint32_t value)
{
    char digits[10];
    uint32_t count = 0;
    uint32_t rest = value;
    do
    {
        digits[count] = (char)('0' + rest % 10u);
        count += 1u;
        rest /= 10u;
    } while (rest != 0);
    while (count > 0)
    {
        count -= 1u;
        tape_pretty_putc(p, digits[count]);
    }
}

// Prints the type `root` with a placeholder of `length` bytes: what comes before it, the placeholder, and then each
// derivation's part from the outermost in, a function's parameters each printed in a frame of its own.
static void tape_pretty_type(TapePretty* p, uint32_t root, const char* placeholder, uint32_t length)
{
    TapePrettyFrame frames[BUSTER_TAPE_PRETTY_FRAMES];
    uint32_t frame_count = 1u;
    frames[0] = (TapePrettyFrame){ .type = root, .empty = (uint8_t)(length == 0) };
    tape_pretty_before(p, p->types + root, length == 0);
    tape_pretty_put(p, placeholder, length);
    while (frame_count > 0 && p->reason == NULL)
    {
        TapePrettyFrame* const f = frames + (frame_count - 1u);
        const TapePrettyType* const t = p->types + f->type;
        if (f->in_list != 0)
        {
            const TapePrettyDerivation* const function = t->derivations + f->derivation;
            if (f->parameter != 0)
            {
                // The next parameter, in a frame of its own: its text before an empty placeholder now, the rest as
                // its frame goes.
                const uint32_t parameter = f->parameter;
                if (f->printed != 0)
                {
                    tape_pretty_put(p, ", ", 2u);
                }
                f->printed = 1u;
                f->parameter = p->types[parameter].next;
                if (frame_count == BUSTER_TAPE_PRETTY_FRAMES)
                {
                    tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SIZE);
                }
                else
                {
                    frames[frame_count] = (TapePrettyFrame){ .type = parameter, .empty = 1u };
                    frame_count += 1u;
                    tape_pretty_before(p, p->types + parameter, true);
                }
            }
            else
            {
                if (function->variadic != 0)
                {
                    tape_pretty_put(p, f->printed != 0 ? ", ..." : "...", f->printed != 0 ? 5u : 3u);
                }
                else if (f->printed == 0 && function->prototyped != 0)
                {
                    tape_pretty_put(p, "void", 4u);
                }
                tape_pretty_putc(p, ')');
                f->in_list = 0;
                f->derivation += 1u;
                f->empty = 0;
            }
        }
        else if (f->derivation == t->count)
        {
            frame_count -= 1u;
        }
        else
        {
            const TapePrettyDerivation* const d = t->derivations + f->derivation;
            const uint8_t inner = tape_pretty_derivation_kind(t, f->derivation + 1u);
            if (d->kind == BUSTER_TAPE_PRETTY_POINTER)
            {
                if (inner == BUSTER_TAPE_PRETTY_ARRAY)
                {
                    tape_pretty_putc(p, ')');
                }
                f->empty = 0;
                f->derivation += 1u;
            }
            else if (d->kind == BUSTER_TAPE_PRETTY_ARRAY)
            {
                if (d->value == BUSTER_TAPE_PRETTY_BOUND_EXPRESSION)
                {
                    tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_BOUND);
                }
                tape_pretty_putc(p, '[');
                if (d->value != UINT32_MAX)
                {
                    tape_pretty_decimal(p, d->value);
                }
                tape_pretty_putc(p, ']');
                f->derivation += 1u;
            }
            else if (d->kind == BUSTER_TAPE_PRETTY_FUNCTION)
            {
                if (f->empty == 0)
                {
                    tape_pretty_putc(p, ')');
                }
                tape_pretty_putc(p, '(');
                f->in_list = 1u;
                f->printed = 0;
                f->parameter = d->value;
            }
            else
            {
                if (f->empty == 0 && inner != BUSTER_TAPE_PRETTY_FUNCTION)
                {
                    tape_pretty_putc(p, ')');
                }
                f->derivation += 1u;
            }
        }
    }
}

// The signature of the function being compiled into p->text, from its definition's tokens (TapeCC.header_*), or its
// reason to leave into p->reason.
static void tape_pretty_spell(TapeCC* cc, TapePretty* p)
{
    p->cc = cc;
    p->kinds = cc->header_kinds;
    p->data = cc->header_data;
    p->pos = 0;
    p->reason = cc->header_missing;
    p->type_count = 1u;
    p->list_count = 0;
    p->list_done = 0;
    p->length = 0;
    const uint32_t end = cc->header_count;
    const uint32_t function = tape_pretty_new(p);
    uint32_t name = 0;
    if (p->reason == NULL)
    {
        tape_pretty_specifiers(p, p->types + function, end, false);
        tape_pretty_declarator(p, function, end, &name);
        tape_pretty_attributes(p, end, false);
        // The declaration ends at the body: K&R's parameter declarations, or an asm label, leave.
        if (p->pos != end)
        {
            tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SHAPE);
        }
        tape_pretty_lists(p);
    }
    // The function's own derivation: past the parentheses around its name, the first; its return type is the rest.
    const TapePrettyType* const t = p->types + function;
    uint32_t own = 0;
    while (own < t->count && t->derivations[own].kind == BUSTER_TAPE_PRETTY_PAREN)
    {
        own += 1u;
    }
    const bool empty_list = own < t->count && t->derivations[own].prototyped == 0;
    if (p->reason == NULL && (name != cc->pending_name || own != 0 || t->count == 0 || t->derivations[own].kind != BUSTER_TAPE_PRETTY_FUNCTION))
    {
        tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_SHAPE);
    }
    if (p->reason == NULL && !tape_pretty_parentheses_needed(t, own + 1u))
    {
        tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_PARENTHESES);
    }
    if (p->reason == NULL && empty_list && cc->header_declared != 0)
    {
        tape_pretty_fail(p, BUSTER_TAPE_PRETTY_LEAVE_DECLARED);
    }
    if (p->reason == NULL)
    {
        // The name and its parameters, each type as it is printed alone, then the return type around them.
        tape_pretty_name(p, name);
        tape_pretty_putc(p, '(');
        const TapePrettyDerivation own_function = t->derivations[own];
        bool printed = false;
        for (uint32_t parameter = own_function.value; parameter != 0 && p->reason == NULL; parameter = p->types[parameter].next)
        {
            if (printed)
            {
                tape_pretty_put(p, ", ", 2u);
            }
            printed = true;
            tape_pretty_type(p, parameter, "", 0);
        }
        if (own_function.variadic != 0)
        {
            tape_pretty_put(p, printed ? ", ..." : "...", printed ? 5u : 3u);
        }
        else if (!printed && own_function.prototyped != 0)
        {
            tape_pretty_put(p, "void", 4u);
        }
        tape_pretty_putc(p, ')');
    }
    const uint32_t returned = tape_pretty_new(p);
    if (p->reason == NULL)
    {
        const uint32_t proto_length = p->length;
        memcpy(p->proto, p->text, proto_length);
        TapePrettyType* const r = p->types + returned;
        *r = p->types[function];
        r->count = (uint8_t)(t->count - own - 1u);
        memmove(r->derivations, p->types[function].derivations + own + 1u, r->count * sizeof(TapePrettyDerivation));
        p->length = 0;
        tape_pretty_type(p, returned, p->proto, proto_length);
    }
}

// The current function's __PRETTY_FUNCTION__, as a string literal's array in .rodata.str1.1 (tape_cc_name_operand):
// spelled at its first use in the function (TapeCC.pretty_ready) and kept for the rest of it. A signature this
// doesn't spell as clang does leaves the path, with its reason.
static __attribute__((noinline, cold)) void tape_cc_pretty_function_operand(TapeCC* cc, TapeValue* out)
{
    if (cc->pretty == NULL)
    {
        cc->pretty = (TapePretty*)tape_arena_bump(cc->arena, sizeof(TapePretty), 64u);
    }
    TapePretty* const p = cc->pretty;
    if (p == NULL)
    {
        tape_cc_bail(cc, BUSTER_TAPE_PRETTY_LEAVE_SIZE);
    }
    else if (cc->pretty_ready == 0)
    {
        tape_pretty_spell(cc, p);
        cc->pretty_ready = 1;
    }
    if (p == NULL || p->reason != NULL)
    {
        tape_cc_bail(cc, p != NULL ? p->reason : BUSTER_TAPE_PRETTY_LEAVE_SIZE);
        *out = (TapeValue){ .type = BUSTER_TAPE_T_INT, .kind = TAPE_VALUE_IMM };
    }
    else
    {
        tape_cc_name_operand(cc, p->text, p->length, out);
    }
}

#endif
